/**
 * Circuit Playground - transfer functions written as text. See transfer.h.
 */
#include "transfer.h"
#include "formula.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#define ROOM (2 * TRANSFER_ORDER + 2)       /* while it is worked out, before common powers of s go */

/* A sum of delayed polynomials over one polynomial. Factors of 1, s, s^2 ... */
typedef struct {
    int paths;
    double delay[TRANSFER_PATHS];
    double over[TRANSFER_PATHS][ROOM];
    double under[ROOM];
} Ratio;

typedef struct { const char *at; const char *why; int depth; } Reader;

static void sum(Reader *r, Ratio *out);

static int degree(const double *p) {
    int k = ROOM - 1;
    while (k > 0 && p[k] == 0) k--;
    return k;
}

static void times(Reader *r, const double *a, const double *b, double *out) {
    double both[ROOM] = {0};
    int m = degree(a), n = degree(b);
    if (m + n >= ROOM) { r->why = "has too high a power of s"; return; }
    for (int i = 0; i <= m; i++) for (int j = 0; j <= n; j++) both[i + j] += a[i] * b[j];
    memcpy(out, both, sizeof both);
}

static void number(Ratio *x, double v) {
    memset(x, 0, sizeof *x);
    x->paths = 1;
    x->over[0][0] = v;
    x->under[0] = 1;
}

/* True if there is no s in it */
static bool plain(const Ratio *x, double *v) {
    if (x->paths != 1 || x->delay[0] != 0 || degree(x->over[0]) || degree(x->under)) return false;
    *v = x->over[0][0] / x->under[0];
    return true;
}

static void add_path(Reader *r, Ratio *x, double delay, const double *over) {
    int k = 0;
    while (k < x->paths && x->delay[k] != delay) k++;
    if (k == x->paths) {
        if (k == TRANSFER_PATHS) { r->why = "has too many delays"; return; }
        x->paths++;
        x->delay[k] = delay;
        memset(x->over[k], 0, sizeof x->over[k]);
    }
    for (int i = 0; i < ROOM; i++) x->over[k][i] += over[i];
}

static void plus(Reader *r, Ratio *a, const Ratio *b, double sign) {
    bool alike = !memcmp(a->under, b->under, sizeof a->under);
    Ratio out = {0};
    memcpy(out.under, a->under, sizeof out.under);
    if (!alike) times(r, a->under, b->under, out.under);
    for (int k = 0; k < a->paths && !r->why; k++) {
        double p[ROOM];
        memcpy(p, a->over[k], sizeof p);
        if (!alike) times(r, p, b->under, p);
        add_path(r, &out, a->delay[k], p);
    }
    for (int k = 0; k < b->paths && !r->why; k++) {
        double p[ROOM];
        memcpy(p, b->over[k], sizeof p);
        if (!alike) times(r, p, a->under, p);
        for (int i = 0; i < ROOM; i++) p[i] *= sign;
        add_path(r, &out, b->delay[k], p);
    }
    *a = out;
}

static void multiply(Reader *r, Ratio *a, const Ratio *b) {
    Ratio out = {0};
    times(r, a->under, b->under, out.under);
    for (int j = 0; j < a->paths && !r->why; j++)
        for (int k = 0; k < b->paths && !r->why; k++) {
            double p[ROOM] = {0};
            times(r, a->over[j], b->over[k], p);
            add_path(r, &out, a->delay[j] + b->delay[k], p);
        }
    *a = out;
}

static void divide(Reader *r, Ratio *a, const Ratio *b) {
    if (b->paths != 1) { r->why = "divides by a sum of delays"; return; }
    if (!degree(b->over[0]) && b->over[0][0] == 0) { r->why = "divides by zero"; return; }
    Ratio turned = {0};
    turned.paths = 1;
    turned.delay[0] = -b->delay[0];
    memcpy(turned.over[0], b->under, sizeof turned.under);
    memcpy(turned.under, b->over[0], sizeof turned.under);
    multiply(r, a, &turned);
}

static void skip(Reader *r) { while (isspace((unsigned char)*r->at)) r->at++; }

static bool take(Reader *r, char c) {
    skip(r);
    if (*r->at != c) return false;
    r->at++;
    return true;
}

/* A number, s, a name, a call or something in brackets */
static void atom(Reader *r, Ratio *out) {
    number(out, 0);
    skip(r);
    double v;
    const char *end;
    if (take(r, '(')) {
        if (++r->depth > 60) { r->why = "has too many brackets"; return; }
        sum(r, out);
        r->depth--;
        if (!r->why && !take(r, ')')) r->why = "has a bracket that does not close";
        return;
    }
    if (isdigit((unsigned char)*r->at) || *r->at == '.') {
        if (!formula_number(r->at, &v, &end)) { r->why = "has a number that cannot be read"; return; }
        r->at = end;
        number(out, v);
        return;
    }
    if (!isalpha((unsigned char)*r->at) && *r->at != '_') { r->why = "ends too early"; return; }
    const char *from = r->at;
    while (isalnum((unsigned char)*r->at) || *r->at == '_') r->at++;
    size_t n = (size_t)(r->at - from);
    skip(r);
    bool call = *r->at == '(';
    if (!call && n == 1 && (*from == 's' || *from == 'S')) { out->over[0][1] = 1; return; }
    if (call && n == 3 && !_strnicmp(from, "exp", 3)) {
        Ratio x;
        atom(r, &x);
        if (r->why) return;
        if (x.paths != 1 || x.delay[0] != 0 || degree(x.under) || degree(x.over[0]) > 1) {
            r->why = "has an exp() that is not a delay";
            return;
        }
        number(out, exp(x.over[0][0] / x.under[0]));
        out->delay[0] = -x.over[0][1] / x.under[0];
        return;
    }
    if (call) {                 /* any other function, of numbers only */
        int open = 0;
        do { open += (*r->at == '(') - (*r->at == ')'); r->at++; } while (*r->at && open > 0);
    }
    char text[FORMULA_TEXT], why[80];
    n = (size_t)(r->at - from);
    if (n >= sizeof text) { r->why = "is too long"; return; }
    memcpy(text, from, n);
    text[n] = 0;
    if (!formula_constant(text, NULL, NULL, &v, why, sizeof why)) {
        r->why = "is not a ratio of polynomials in s";
        return;
    }
    number(out, v);
}

static void power(Reader *r, Ratio *out);
static void factor(Reader *r, Ratio *out) {
    bool less = false;
    for (bool minus; (minus = take(r, '-')) || take(r, '+'); ) less ^= minus;
    power(r, out);
    if (less) for (int k = 0; k < out->paths; k++) for (int i = 0; i < ROOM; i++) out->over[k][i] = -out->over[k][i];
}

static void power(Reader *r, Ratio *out) {
    atom(r, out);
    skip(r);
    bool raised = !r->why && (*r->at == '^' || (r->at[0] == '*' && r->at[1] == '*'));
    if (!raised) return;
    r->at += *r->at == '^' ? 1 : 2;
    Ratio by, base = *out;
    double n, v;
    if (++r->depth > 60) { r->why = "has too many powers"; return; }
    factor(r, &by);
    r->depth--;
    if (r->why) return;
    if (!plain(&by, &n)) { r->why = "has s in a power"; return; }
    if (plain(&base, &v)) { number(out, pow(v, n)); return; }
    if (n != floor(n) || fabs(n) > ROOM) { r->why = "has a power of s that is not a whole number"; return; }
    number(out, 1);
    for (int k = 0; k < (int)fabs(n) && !r->why; k++) {
        if (n > 0) multiply(r, out, &base);
        else divide(r, out, &base);
    }
}

static void product(Reader *r, Ratio *out) {
    factor(r, out);
    while (!r->why) {
        Ratio next;
        bool by = take(r, '*');
        if (!by && !take(r, '/')) return;
        factor(r, &next);
        if (r->why) return;
        if (by) multiply(r, out, &next);
        else divide(r, out, &next);
    }
}

static void sum(Reader *r, Ratio *out) {
    product(r, out);
    while (!r->why) {
        Ratio next;
        bool more = take(r, '+');
        if (!more && !take(r, '-')) return;
        product(r, &next);
        if (!r->why) plus(r, out, &next, more ? 1 : -1);
    }
}

bool transfer_parse(const char *text, Transfer *t, char *err, size_t err_size) {
    Reader r = {text, NULL, 0};
    Ratio x;
    memset(t, 0, sizeof *t);
    sum(&r, &x);
    skip(&r);
    if (!r.why && *r.at) r.why = "has something left over at its end";

    /* A path that came to nothing */
    int kept = 0;
    for (int k = 0; !r.why && k < x.paths; k++) {
        if (!degree(x.over[k]) && x.over[k][0] == 0) continue;
        if (kept != k) {
            x.delay[kept] = x.delay[k];
            memcpy(x.over[kept], x.over[k], sizeof x.over[k]);
        }
        kept++;
    }
    /* A power of s above and below the line */
    while (!r.why && kept && x.under[0] == 0) {
        double above = 0;
        bool all = true;
        for (int k = 0; k < kept; k++) { above += x.over[k][0]; all = all && x.over[k][0] == 0; }
        if (!all) {
            if (above == 0) r.why = "is 0/0 for a constant input";
            break;
        }
        memmove(x.under, x.under + 1, (ROOM - 1) * sizeof(double));
        x.under[ROOM - 1] = 0;
        for (int k = 0; k < kept; k++) {
            memmove(x.over[k], x.over[k] + 1, (ROOM - 1) * sizeof(double));
            x.over[k][ROOM - 1] = 0;
        }
    }
    if (!r.why) {
        t->order = degree(x.under);
        double lead = x.under[t->order];
        if (t->order > TRANSFER_ORDER) r.why = "has too high a power of s";
        else if (lead == 0 || !isfinite(lead)) r.why = "divides by zero";
        for (int i = 0; !r.why && i <= t->order; i++) {
            t->under[i] = x.under[i] / lead;
            if (!isfinite(t->under[i])) r.why = "has a factor out of range";
        }
        t->paths = kept;
        for (int k = 0; !r.why && k < kept; k++) {
            t->path[k].delay = x.delay[k];
            if (x.delay[k] < 0) r.why = "looks into the future";
            else if (degree(x.over[k]) > t->order + 1) r.why = "has a second derivative in it";
            for (int i = 0; !r.why && i <= t->order + 1; i++) {
                t->path[k].over[i] = x.over[k][i] / lead;
                if (!isfinite(t->path[k].over[i])) r.why = "has a factor out of range";
            }
        }
    }
    if (r.why && err && err_size) snprintf(err, err_size, "%s", r.why);
    return !r.why;
}
