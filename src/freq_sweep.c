/**
 * Circuit Playground - the response of a circuit over frequency. See simulation.h.
 *
 * All of it happens on copies of the circuit. The one on the sheet goes on being drawn, and nothing of it has to be put
 * back afterwards.
 */
#include "simulation.h"
#include "small_signal.h"
#include "circuit.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct FreqSweep {
    Circuit *circuit;           /* as it was when the sweep was asked for. It is copied again to be run */
    Simulation *report;         /* whose freq_ fields say how far it is and what it found */
    SweepAsk ask;
    int input;                  /* the place of the source among the parts, -1 for none */
    bool adaptive;
};

#define FLOOR_DB -240.0         /* nothing at all */
#define NO_NOISE_DB -400.0
#define STEPS_PER_CYCLE 100
#define MIN_CYCLES 8
#define MAX_CYCLES 600

static bool refuse(Simulation *report, const char *why) {
    snprintf(report->freq_note, sizeof report->freq_note, "%s", why);
    return false;
}

static double frequency_of(const SweepAsk *ask, int i) {
    if (ask->points < 2) return ask->start;
    const double from = log10(ask->start), to = log10(ask->stop);
    return pow(10.0, from + i * (to - from) / (ask->points - 1));
}

static void keep(FreqSweep *s, int point, int output, double re, double im) {
    const double size = hypot(re, im);
    s->report->freq_db[output][point] = size > 1e-12 ? 20.0 * log10(size) : FLOOR_DB;
    s->report->freq_deg[output][point] = size > 1e-12 ? atan2(im, re) * 180.0 / M_PI : 0.0;
}

/* The copy at its operating point, or NULL */
static Simulation *at_rest(FreqSweep *s, Circuit *c) {
    Simulation *sim = simulation_create(c);
    if (!sim) return NULL;
    /* From rest, as after Reset: an arc or a charge in the circuit on the sheet is not part of the answer. What has burnt
       stays burnt. */
    bool *burnt = calloc(MAX(1, c->num_components), sizeof *burnt);
    for (int i = 0; burnt && i < c->num_components; i++) if (c->components[i]) burnt[i] = c->components[i]->thermal.failed;
    simulation_reset(sim);
    for (int i = 0; burnt && i < c->num_components; i++) if (burnt[i]) c->components[i]->thermal.failed = true;
    free(burnt);
    sim->adaptive_enabled = s->adaptive;
    if (simulation_dc_analysis(sim) && sim->dc_converged) return sim;
    char why[160];
    snprintf(why, sizeof why, "No operating point: %.120s", sim->error_msg[0] ? sim->error_msg : "it does not settle");
    refuse(s->report, why);
    simulation_free(sim);
    return NULL;
}

/* ---- in phasors ---- */

static bool solve_all(FreqSweep *s) {
    Simulation *r = s->report;
    Circuit *c = circuit_copy(s->circuit);
    if (!c) return refuse(r, "Out of memory");
    small_signal_drop_starts(c);
    Simulation *sim = at_rest(s, c);
    const Component *gap = sim ? small_signal_gap(sim) : NULL;
    if (gap) {
        const Component *in = s->circuit->components[s->input];
        const char *name = component_get_info(gap->type)->name;
        if (in->type == COMP_AC_VOLTAGE)
            snprintf(r->freq_note, sizeof r->freq_note, "%s has no small-signal model, so the response is measured at %g V.",
                     name, in->props.ac_voltage.amplitude);
        else
            snprintf(r->freq_note, sizeof r->freq_note, "%s has no small-signal model. Use a sine source to measure the response.", name);
        if (s->ask.only_small && in->type == COMP_AC_VOLTAGE)
            snprintf(r->freq_note, sizeof r->freq_note, "%s has no small-signal model. Update measures the response through time.", name);
        else r->freq_method = SWEEP_STEPPED;
        if (s->ask.points_stepped > 0 && r->freq_method == SWEEP_STEPPED)
            r->freq_sweep_total = s->ask.points = MIN(s->ask.points_stepped, MAX_FREQ_POINTS);
    }
    bool ok = sim && !gap;
    for (int i = 0; ok && i < s->ask.points && !r->freq_sweep_cancel; i++) {
        char why[160] = "";
        const double hz = frequency_of(&s->ask, i);
        r->freq_sweep_progress = i;
        Vector *v = small_signal_solve(sim, hz, c->components[s->input], why, sizeof why);
        if (!v) {
            r->freq_points_failed++;
            refuse(r, why);
            continue;
        }
        const int at = r->freq_response_count;
        r->freq_hz[at] = hz;
        for (int k = 0; k < s->ask.outputs; k++) {
            const int id = s->ask.node[k], row = id >= 0 && id < MAX_NODES ? c->node_map[id] - 1 : -1;
            keep(s, at, k, row >= 0 ? vector_get(v, row) : 0, row >= 0 ? vector_get(v, sim->solution_size + row) : 0);
        }
        r->freq_response_count = at + 1;
        vector_free(v);
    }
    if (sim) simulation_free(sim);
    circuit_free(c);
    return ok && r->freq_response_count > 0;
}

/* ---- the noise ---- */

static bool noise_all(FreqSweep *s) {
    Simulation *r = s->report;
    Circuit *c = circuit_copy(s->circuit);
    if (!c) return refuse(r, "Out of memory");
    small_signal_drop_starts(c);
    Simulation *sim = at_rest(s, c);
    const Component *gap = sim ? small_signal_gap(sim) : NULL;
    if (gap) snprintf(r->freq_note, sizeof r->freq_note, "%s has no small-signal model, so there is no noise to show.", component_get_info(gap->type)->name);
    const bool ok = sim && !gap;
    for (int i = 0; ok && i < s->ask.points && !r->freq_sweep_cancel; i++) {
        char why[160] = "";
        const double hz = frequency_of(&s->ask, i);
        const int at = r->freq_response_count;
        bool all = true;
        r->freq_sweep_progress = i;
        for (int k = 0; all && k < s->ask.outputs && !r->freq_sweep_cancel; k++) {
            const int id = s->ask.node[k], row = id >= 0 && id < MAX_NODES ? c->node_map[id] - 1 : -1;
            const double volts = row >= 0 ? small_signal_noise(sim, hz, row, NULL, why, sizeof why) : 0;
            all = isfinite(volts);
            r->freq_db[k][at] = volts > 1e-20 ? 20 * log10(volts) : NO_NOISE_DB;
            r->freq_deg[k][at] = 0;
        }
        if (r->freq_sweep_cancel) break;
        if (!all) {
            r->freq_points_failed++;
            refuse(r, why);
            continue;
        }
        r->freq_hz[at] = hz;
        r->freq_response_count = at + 1;
    }
    char names[100];
    if (ok && !r->freq_note[0] && small_signal_silent(sim, names, sizeof names))
        snprintf(r->freq_note, sizeof r->freq_note, "This is without the noise of %s. The model has none.", names);
    if (sim) simulation_free(sim);
    circuit_free(c);
    return ok && r->freq_response_count > 0;
}

/* Between two points the density is taken for a power of the frequency, which it is wherever one source leads. */
double simulation_noise_total(const Simulation *sim, int output) {
    double sum = 0;
    if (!sim || sim->freq_method != SWEEP_NOISE || output < 0 || output >= sim->freq_outputs) return 0;
    for (int i = 1; i < sim->freq_response_count; i++) {
        const double f0 = sim->freq_hz[i-1], width = log(sim->freq_hz[i] / f0);
        const double from = pow(10, sim->freq_db[output][i-1] / 10), to = pow(10, sim->freq_db[output][i] / 10);
        if (!(width > 0)) continue;
        const double power = log(to / from) + width;            /* of the density times the frequency, over this piece */
        sum += from * f0 * width * (fabs(power) > 1e-9 ? expm1(power) / power : 1);
    }
    return sqrt(sum);
}

/* ---- by stepping through time ---- */

/* One output, demodulated against the source one cycle at a time. That rejects the bias and the harmonics, and the ratio of
   one change to the next tells a slow build-up from a response that has settled. */
typedef struct {
    double re, im, dc;
    double was_re, was_im, was_dc, was_dre, was_dim, was_d;
    double sin_sum, cos_sum, sum;
} Lock;

static bool lock_settles(Lock *k, int cycle, int steps, double size) {
    const double scale = 2.0 / steps;
    k->re = scale * k->sin_sum;
    k->im = scale * k->cos_sum;
    k->dc = k->sum / steps;
    k->sin_sum = k->cos_sum = k->sum = 0;
    const double mag = hypot(k->re, k->im), dre = k->re - k->was_re, dim = k->im - k->was_im, d = hypot(dre, dim);
    bool ok = false;
    if (cycle >= 2) {
        double rest = d;
        bool decaying = true;
        if (k->was_d > 1e-15 && d > 1e-15) {
            const double over = 1.0 / (k->was_d * k->was_d);
            const double lre = (dre * k->was_dre + dim * k->was_dim) * over;
            const double lim = (dim * k->was_dre - dre * k->was_dim) * over;
            const double ratio = hypot(lre, lim);
            if (ratio >= 0.9995) decaying = false;
            else rest = d * ratio / fmax(1e-3, hypot(1.0 - lre, -lim));
        }
        const double tol = 0.005 * mag + 1e-6 * size + 1e-12;
        const double dc_tol = 0.01 * (mag + fabs(k->dc)) + 1e-6 * size + 1e-9;
        ok = cycle >= MIN_CYCLES - 1 && (decaying || d <= 1e-6 * size) && d <= tol && rest <= tol &&
             fabs(k->dc - k->was_dc) <= dc_tol;
    }
    k->was_dre = dre; k->was_dim = dim; k->was_d = d;
    k->was_re = k->re; k->was_im = k->im; k->was_dc = k->dc;
    return ok;
}

/* The response at one frequency, from the operating point. The source keeps its amplitude. */
static bool step_point(FreqSweep *s, double hz, Lock *lock) {
    Circuit *c = circuit_copy(s->circuit);
    if (!c) return refuse(s->report, "Out of memory");
    small_signal_drop_starts(c);
    Component *in = c->components[s->input];
    for (int i = 0; i < c->num_components; i++) {
        Component *p = c->components[i];
        if (!p || (p != in && !small_signal_joins(in, p))) continue;
        p->highlighted = true;              /* it joins, by the frequency that it has before this */
    }
    for (int i = 0; i < c->num_components; i++) {
        Component *p = c->components[i];
        if (!p || !p->highlighted) continue;
        p->highlighted = false;
        p->props.ac_voltage.frequency = hz;
        p->props.ac_voltage.frequency_sweep.enabled = p->props.ac_voltage.amplitude_sweep.enabled = false;
    }
    Simulation *sim = at_rest(s, c);
    if (!sim) {
        circuit_free(c);
        return false;
    }

    /* Each cycle ends on a step. */
    const double period = 1.0 / hz;
    int steps = STEPS_PER_CYCLE;
    if (period / steps < MIN_TIME_STEP) steps = (int)fmax(4, period / MIN_TIME_STEP + 0.5);
    else if (period / steps > MAX_TIME_STEP) steps = (int)fmax(4, ceil(period / MAX_TIME_STEP));
    const double dt = fmax(period / steps, MIN_TIME_STEP);
    sim->time_step = sim->dt_target = sim->dt_actual = dt;
    sim->retune_done = 2;

    const double size = fabs(in->props.ac_voltage.amplitude), ahead = in->props.ac_voltage.phase * M_PI / 180.0;
    int settled = 0;
    bool ok = true;
    for (int cycle = 0; ok && cycle < MAX_CYCLES && settled < 3 && !s->report->freq_sweep_cancel; cycle++) {
        for (int i = 0; ok && i < steps; i++) {
            sim->time_step = dt;
            ok = simulation_step(sim);
            const double angle = 2.0 * M_PI * hz * sim->time + ahead, sine = sin(angle), cosine = cos(angle);
            for (int k = 0; ok && k < s->ask.outputs; k++) {
                const double v = simulation_get_node_voltage(sim, s->ask.node[k]);
                lock[k].sin_sum += v * sine;
                lock[k].cos_sum += v * cosine;
                lock[k].sum += v;
            }
        }
        if (!ok) break;
        bool all = true;
        for (int k = 0; k < s->ask.outputs; k++) all &= lock_settles(&lock[k], cycle, steps, size);
        settled = all ? settled + 1 : 0;
    }
    simulation_free(sim);
    circuit_free(c);
    return ok;
}

static bool step_all(FreqSweep *s) {
    Simulation *r = s->report;
    const Component *in = s->circuit->components[s->input];
    if (in->type != COMP_AC_VOLTAGE)
        return r->freq_note[0] ? false : refuse(r, "Measuring the response takes a sine source.");
    const double size = in->props.ac_voltage.amplitude;
    if (!(fabs(size) > 1e-12)) return refuse(r, "The source has no amplitude to measure with.");
    for (int i = 0; i < s->ask.points && !r->freq_sweep_cancel; i++) {
        Lock lock[MAX_PROBES] = {0};
        const double hz = frequency_of(&s->ask, i);
        r->freq_sweep_progress = i;
        const bool ok = step_point(s, hz, lock);
        if (r->freq_sweep_cancel) break;
        /* Nothing to report for a point that did not run. Dropped rather than stored with a placeholder: a gap in a Bode
           plot is read as a gap, where -120 dB is read as a measurement. */
        if (!ok) {
            r->freq_points_failed++;
            continue;
        }
        const int at = r->freq_response_count;
        r->freq_hz[at] = hz;
        for (int k = 0; k < s->ask.outputs; k++) keep(s, at, k, lock[k].re / size, lock[k].im / size);
        r->freq_response_count = at + 1;
    }
    return !r->freq_sweep_cancel;
}

/* ---- the sweep ---- */

static int net_of(const Circuit *c, int id) {
    return id > 0 && id < MAX_NODES ? c->node_map[id] : 0;
}

int freq_sweep_probes(const Circuit *c, SweepAsk *ask) {
    const Component *in = small_signal_input(c);
    const int hot = in ? net_of(c, in->node_ids[0]) : 0, cold = in ? net_of(c, in->node_ids[1]) : 0;
    int about = 0, best = 0;
    ask->outputs = MIN(c->num_probes, MAX_PROBES);
    for (int i = 0; i < ask->outputs; i++) {
        ask->node[i] = c->probes[i].node_id;
        const int net = net_of(c, ask->node[i]);
        /* the far end of the source carries its current, which says more than the input does */
        const int good = net <= 0 || net == hot ? 0 : net == cold ? 1 : 2;
        if (good >= best && good) about = i, best = good;
    }
    return about;
}

void freq_sweep_range(const Circuit *c, double *start, double *stop) {
    const Component *in = small_signal_input(c);
    double hz = 1000;
    const SweepConfig *sweep = in ? component_frequency_sweep(in, &hz) : NULL;
    if (sweep && sweep->enabled && sweep->start_value > 0 && sweep->end_value > 0) hz = sqrt(sweep->start_value * sweep->end_value);
    if (in) switch (in->type) {
        case COMP_CLOCK:        hz = in->props.clock.frequency; break;
        case COMP_PWM_SOURCE:   hz = in->props.pwm_source.frequency; break;
        /* one that comes once: by how long it lasts */
        case COMP_PULSE_SOURCE: hz = 1 / fmin(in->props.pulse_source.period > 0 ? in->props.pulse_source.period : INFINITY,
                                              10 * (in->props.pulse_source.pulse_width + in->props.pulse_source.rise_time)); break;
        default: break;
    }
    if (!isfinite(hz)) hz = 1000;
    const double middle = CLAMP(floor(log10(hz > 0 ? hz : 1000) + .5), 1, 7);
    *start = pow(10, middle - 2);
    *stop = pow(10, middle + 2);
}

FreqSweep *freq_sweep_begin(Simulation *sim, const SweepAsk *ask) {
    if (!sim || !ask) return NULL;
    sim->freq_note[0] = '\0';
    sim->freq_response_count = sim->freq_points_failed = sim->freq_sweep_progress = 0;
    sim->freq_sweep_running = sim->freq_sweep_complete = sim->freq_sweep_cancel = false;
    sim->freq_method = ask->method;
    sim->freq_outputs = 0;
    FreqSweep *s = NULL;
    if (!sim->circuit) refuse(sim, "No circuit");
    else if (ask->method != SWEEP_NOISE && !small_signal_input(sim->circuit)) refuse(sim, "Add a sine source. The response is measured from it.");
    else if (ask->outputs < 1 && sim->circuit->num_probes < 1)
        refuse(sim, ask->method == SWEEP_NOISE ? "Add a probe. The noise is worked out there." : "Add a probe. The response is measured there.");
    else if (!(ask->start > 0) || !(ask->stop >= ask->start) || ask->points < 1) refuse(sim, "The frequencies run the wrong way.");
    else if (!(s = calloc(1, sizeof *s)) || !(s->circuit = circuit_copy(sim->circuit))) refuse(sim, "Out of memory");
    if (!s || !s->circuit) {
        free(s);
        return NULL;
    }
    s->ask = *ask;
    s->ask.points = MIN(ask->points, MAX_FREQ_POINTS);
    s->ask.outputs = MIN(ask->outputs, MAX_PROBES);
    s->report = sim;
    s->adaptive = sim->adaptive_enabled;
    const Component *in = small_signal_input(s->circuit);
    while (in && s->circuit->components[s->input] != in) s->input++;
    if (!in) s->input = -1;
    sim->freq_about = 0;
    if (s->ask.outputs < 1) {
        circuit_build_node_map(s->circuit);
        sim->freq_about = freq_sweep_probes(s->circuit, &s->ask);
    }
    sim->freq_outputs = s->ask.outputs;
    memcpy(sim->freq_output_node, s->ask.node, sizeof sim->freq_output_node);
    snprintf(sim->freq_input, sizeof sim->freq_input, "%s", in && ask->method != SWEEP_NOISE ? in->label : "");
    sim->freq_sweep_total = s->ask.points;
    sim->freq_sweep_running = true;
    return s;
}

bool freq_sweep_run(FreqSweep *s) {
    Simulation *r = s->report;
    bool ok = r->freq_method == SWEEP_SMALL && solve_all(s);
    if (r->freq_method == SWEEP_STEPPED) ok = step_all(s);
    if (r->freq_method == SWEEP_NOISE) ok = noise_all(s);
    const Component *burnt = NULL;
    for (int i = 0; i < s->circuit->num_components && !burnt; i++)
        if (s->circuit->components[i] && s->circuit->components[i]->thermal.failed) burnt = s->circuit->components[i];
    if (ok && burnt && !r->freq_note[0])
        snprintf(r->freq_note, sizeof r->freq_note, "%s has burnt out, and this is the response without it. Reset mends it.", burnt->label);
    r->freq_sweep_complete = ok && !r->freq_sweep_cancel;
    r->freq_sweep_running = false;
    return r->freq_sweep_complete;
}

void freq_sweep_end(FreqSweep *s) {
    if (!s) return;
    circuit_free(s->circuit);
    free(s);
}

bool simulation_freq_sweep(Simulation *sim, const SweepAsk *ask) {
    FreqSweep *s = freq_sweep_begin(sim, ask);
    if (!s) return false;
    const bool ok = freq_sweep_run(s);
    freq_sweep_end(s);
    return ok;
}

int simulation_get_freq_response(Simulation *sim, int output, FreqResponsePoint *points, int max_points) {
    if (!sim || !points || output < 0 || output >= sim->freq_outputs) return 0;
    const int count = MIN(sim->freq_response_count, max_points);
    for (int i = 0; i < count; i++)
        points[i] = (FreqResponsePoint){sim->freq_hz[i], sim->freq_db[output][i], sim->freq_deg[output][i]};
    return count;
}

void simulation_cancel_freq_sweep(Simulation *sim) {
    if (sim) sim->freq_sweep_cancel = true;
}
