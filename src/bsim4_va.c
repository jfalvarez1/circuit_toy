/**
 * Circuit Playground - the BSIM4 MOSFET laid out the way a Verilog-A part is, so that the solver needs to know
 * nothing new. See bsim4_va.h for the module that stands for it and bsim4_part.h for the model.
 *
 * The unknowns are the four pins, then the nodes inside the transistor, then for every node that holds charge
 * the rate at which that charge changes. Into each node but the source flows what the model says plus that rate,
 * and all of it comes out of the source: the model's currents add up to nothing, and so do its charges.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "veriloga.h"
#include "bsim4_part.h"

enum { SOURCE = 2 };

typedef struct {
    Bsim4 *b;
    int nodes, rates, outputs;
    int rate_of[BSIM4_MOST];                    /* which rate is that of a node's charge, or -1 */
    VaRow row[2 * BSIM4_MOST];
    VaFlow flow[BSIM4_MOST];
    unsigned long long reads[2 * BSIM4_MOST];
} Model;

/* The model keeps where its junctions were in the room a Verilog-A part has for its exponentials. */
_Static_assert(VA_HOLDS * sizeof(VaHold) >= BSIM4_LAST * sizeof(double), "a part has no room for where BSIM4 was");
_Static_assert(2 * BSIM4_MOST <= VA_UNKNOWNS, "BSIM4 has more unknowns than a part can have");

static void unmake(void *model) {
    Model *m = model;
    if (m) bsim4_free(m->b);
    free(m);
}

static void *make(const char *given, int connected, double kelvin, VaShape *shape, char *err, size_t err_size) {
    if (connected < BSIM4_PINS) {
        snprintf(err, err_size, "a BSIM4 transistor has a drain, a gate, a source and a body, and all four are to be connected");
        return NULL;
    }
    Model *m = calloc(1, sizeof *m);
    if (!m) { snprintf(err, err_size, "out of memory"); return NULL; }
    m->b = bsim4_make(given, kelvin, err, err_size);
    if (!m->b) { free(m); return NULL; }
    int n = m->nodes = bsim4_nodes(m->b), rows = 0;
    for (int k = BSIM4_PINS; k < n; k++) m->row[rows++] = (VaRow){VA_NODE, -1, -1, -1, -1};
    for (int k = 0, flow = 0; k < n; k++) {
        m->rate_of[k] = -1;
        if (k == SOURCE) continue;
        m->reads[flow] = bsim4_flows(m->b, k);
        if (bsim4_holds(m->b, k)) {
            int rate = m->rates++, out = n - 1 + rate;
            m->rate_of[k] = rate;
            m->reads[out] = bsim4_holds(m->b, k);
            m->reads[flow] |= 1ull << (n + rate);
            m->row[rows++] = (VaRow){VA_RATE, -1, -1, out, -1};
        }
        m->flow[flow] = (VaFlow){k, SOURCE, flow};
        flow++;
    }
    m->outputs = n - 1 + m->rates;
    *shape = (VaShape){.ports = BSIM4_PINS, .rows = rows, .unknowns = BSIM4_PINS + rows, .row = m->row, .flows = n - 1,
                       .outputs = m->outputs, .rates = m->rates, .flow = m->flow, .reads = m->reads, .steps = 4000,
                       .noise = true, .note = bsim4_note(m->b)};
    return m;
}

static bool run(void *model, const double *x, VaMoment moment, double *out, double *slope) {
    Model *m = model;
    int n = m->nodes, all = n + m->rates;
    double i[BSIM4_MOST], q[BSIM4_MOST], g[BSIM4_MOST * BSIM4_MOST], c[BSIM4_MOST * BSIM4_MOST], last[BSIM4_LAST];
    bool limited = false;
    if (moment.hold) memcpy(last, moment.hold, sizeof last);
    if (!bsim4_point(m->b, x, moment.hold ? last : NULL, &limited, i, g, q, c, NULL)) return false;
    if (moment.hold) memcpy(moment.hold, last, sizeof last);
    if (limited && moment.held) *moment.held = true;
    if (slope) memset(slope, 0, (size_t)m->outputs * (size_t)all * sizeof *slope);
    for (int k = 0, flow = 0; k < n; k++) {
        if (k == SOURCE) continue;
        int rate = m->rate_of[k];
        out[flow] = i[k] + (rate >= 0 ? x[n + rate] : 0);
        if (slope) {
            memcpy(slope + (size_t)flow * all, g + (size_t)k * n, (size_t)n * sizeof *slope);
            if (rate >= 0) slope[(size_t)flow * all + n + rate] = 1;
        }
        if (rate >= 0) {
            out[n - 1 + rate] = q[k];
            if (slope) memcpy(slope + (size_t)(n - 1 + rate) * all, c + (size_t)k * n, (size_t)n * sizeof *slope);
        }
        flow++;
    }
    return true;
}

static bool stored(void *model, const double *x, double *out) {
    Model *m = model;
    double q[BSIM4_MOST];
    if (!bsim4_charge(m->b, x, q)) return false;
    for (int k = 0; k < m->outputs; k++) out[k] = 0;
    for (int k = 0; k < m->nodes; k++)
        if (m->rate_of[k] >= 0) out[m->nodes - 1 + m->rate_of[k]] = q[k];
    return true;
}

/* M is not one of the model's names but the solver's: so many of the whole part side by side. */
static bool takes(const char *name) { return bsim4_knows(name); }

const VaCompiled va_bsim4 = {"bsim4", make, unmake, run, stored, takes};
