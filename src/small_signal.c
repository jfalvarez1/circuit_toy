/**
 * Circuit Playground - what a circuit does with a small signal. See small_signal.h.
 *
 * Linearize at the DC solution, including BJT storage on the internal side of RB. Use explicit phasors for impedances
 * that are not affine in frequency.
 */
#include "small_signal.h"
#include "component.h"
#include "va_part.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

bool small_signal_knows(const Component *p) {
    switch (p->type) {
        case COMP_INDUCTOR: return !p->props.inductor.zero_start;
        case COMP_GROUND: case COMP_LABEL: case COMP_TEXT: case COMP_PIN: case COMP_BUS: case COMP_BUS_TAP:
        case COMP_TEST_POINT: case COMP_VOLTMETER: case COMP_AMMETER: case COMP_WATTMETER:
        /* sources */
        case COMP_DC_VOLTAGE: case COMP_DC_CURRENT: case COMP_AC_VOLTAGE: case COMP_AC_CURRENT: case COMP_BATTERY:
        case COMP_PULSE_SOURCE: case COMP_PULSE_CURRENT: case COMP_PWL_SOURCE: case COMP_SQUARE_WAVE: case COMP_TRIANGLE_WAVE:
        case COMP_SAWTOOTH_WAVE: case COMP_CLOCK: case COMP_PWM_SOURCE: case COMP_AM_SOURCE: case COMP_FM_SOURCE:
        case COMP_NOISE_SOURCE: case COMP_VCVS: case COMP_VCCS: case COMP_CCVS: case COMP_CCCS: case COMP_EXPR_SOURCE: case COMP_EXPR_CURRENT:
        /* passive parts */
        case COMP_RESISTOR: case COMP_CAPACITOR: case COMP_CAPACITOR_ELEC: case COMP_POTENTIOMETER: case COMP_THERMISTOR:
        case COMP_PHOTORESISTOR: case COMP_FUSE: case COMP_CRYSTAL: case COMP_TRANSFORMER: case COMP_TRANSFORMER_CT:
        case COMP_TOROID: case COMP_TLINE: case COMP_DELAY_LINE: case COMP_ANTENNA_TX: case COMP_ANTENNA_RX:
        case COMP_SPST_SWITCH: case COMP_SPDT_SWITCH: case COMP_DPDT_SWITCH: case COMP_PUSH_BUTTON:
        /* devices */
        case COMP_DIODE: case COMP_ZENER: case COMP_SCHOTTKY: case COMP_LED: case COMP_PHOTODIODE: case COMP_TUNNEL_DIODE:
        case COMP_VARACTOR: case COMP_NPN_BJT: case COMP_PNP_BJT: case COMP_NPN_DARLINGTON: case COMP_PNP_DARLINGTON:
        case COMP_NMOS: case COMP_PMOS: case COMP_MOS_BSIM3: case COMP_NJFET: case COMP_PJFET: case COMP_UJT:
        case COMP_OPAMP: case COMP_OPAMP_FLIPPED: case COMP_OPAMP_REAL: case COMP_OTA: case COMP_CCII_PLUS: case COMP_CCII_MINUS:
        case COMP_OPTOCOUPLER: case COMP_LM317: case COMP_7805: case COMP_TL431: case COMP_ANALOG_SWITCH:
            return true;
        case COMP_VA: return !va_integrates(p);
        case COMP_SPARK_GAP: return !p->switched;           /* an arc goes out by itself, so it has no rest to be about */
        default: return false;
    }
}

const Component *small_signal_gap(const Simulation *sim) {
    for (int i = 0; i < sim->num_parts; i++)
        if (!small_signal_knows(sim->parts[i].part)) return sim->parts[i].part;
    return NULL;
}

double small_signal_size(const Component *p) {
    if (p->type != COMP_AC_VOLTAGE) return 1;
    return p->props.ac_voltage.has_ac_magnitude ? p->props.ac_voltage.ac_magnitude : p->props.ac_voltage.amplitude;
}

Component *small_signal_input(const Circuit *c) {
    Component *idle = NULL, *other = NULL;
    for (int i = 0; i < c->num_components; i++) {
        Component *p = c->components[i];
        if (!p) continue;
        switch (p->type) {
            case COMP_AC_VOLTAGE:
                if (small_signal_size(p) != 0) return p;
                if (!idle) idle = p;
                break;
            case COMP_PULSE_SOURCE: case COMP_PWL_SOURCE: case COMP_SQUARE_WAVE: case COMP_TRIANGLE_WAVE: case COMP_SAWTOOTH_WAVE:
            case COMP_CLOCK: case COMP_PWM_SOURCE: case COMP_AM_SOURCE: case COMP_FM_SOURCE:
                if (!other) other = p;
                break;
            default: break;
        }
    }
    return other ? other : idle;
}

bool small_signal_joins(const Component *input, const Component *p) {
    if (input->type != COMP_AC_VOLTAGE || p->type != COMP_AC_VOLTAGE || small_signal_size(input) == 0) return false;
    if (input->props.ac_voltage.has_ac_magnitude && p->props.ac_voltage.has_ac_magnitude) return true;
    const double f = input->props.ac_voltage.frequency;
    return fabs(p->props.ac_voltage.frequency - f) <= 1e-9 * fabs(f);
}

void small_signal_drop_starts(Circuit *c) {
    c->zero_junctions = c->resolve_startup = false;
    for (int i = 0; i < c->num_components; i++) {
        Component *p = c->components[i];
        if (!p) continue;
        p->noise_quiet = true;
        if (p->type == COMP_CAPACITOR) {
            p->props.capacitor.voltage = 0;
            p->props.capacitor.force_zero = false;
        } else if (p->type == COMP_CAPACITOR_ELEC) p->props.capacitor_elec.voltage = 0;
        else if (p->type == COMP_INDUCTOR) p->props.inductor.zero_start = false;
        else if (p->type == COMP_LABEL) p->props.text.starts = false;
    }
}

/* ---- the parts whose admittance is not a line in frequency ---- */

/* Two ends with an admittance `own` at each and `through` between them */
typedef struct {
    int at[2];
    double own_re, own_im, through_re, through_im;
} Port;

static int row_of(const Circuit *c, const Component *p, int pin) {
    const int id = p->node_ids[pin];
    return (id > 0 && id < MAX_NODES ? c->node_map[id] : 0) - 1;
}

/* The reactive half is read off as the difference between the two matrices. */
static void stamp_port(const Port *y, Matrix *g, Matrix *dynamic) {
    for (int k = 0; k < 2; k++) {
        const int row = y->at[k], other = y->at[1-k];
        if (row < 0) continue;
        matrix_add(g, row, row, y->own_re);
        matrix_add(dynamic, row, row, y->own_re + y->own_im);
        if (other < 0) continue;
        matrix_add(g, row, other, -y->through_re);
        matrix_add(dynamic, row, other, -y->through_re - y->through_im);
    }
}

/* Whether all the noise that a part makes is in its resistances. The devices say in component_stamp what they make, a real
   transformer has rows of its own, and nothing is known about the inside of an amplifier. */
static bool only_dissipates(const Component *p) {
    switch (p->type) {
        case COMP_DIODE: case COMP_ZENER: case COMP_SCHOTTKY: case COMP_LED: case COMP_PHOTODIODE: case COMP_TUNNEL_DIODE:
        case COMP_VARACTOR: case COMP_NPN_BJT: case COMP_PNP_BJT: case COMP_NPN_DARLINGTON: case COMP_PNP_DARLINGTON:
        case COMP_NMOS: case COMP_PMOS: case COMP_MOS_BSIM3: case COMP_NJFET: case COMP_PJFET: case COMP_UJT: case COMP_OPTOCOUPLER:
        case COMP_VCVS: case COMP_VCCS: case COMP_CCVS: case COMP_CCCS: case COMP_EXPR_SOURCE: case COMP_EXPR_CURRENT:
        case COMP_OPAMP: case COMP_OPAMP_FLIPPED: case COMP_OPAMP_REAL: case COMP_OTA: case COMP_CCII_PLUS: case COMP_CCII_MINUS:
        case COMP_LM317: case COMP_7805: case COMP_TL431: case COMP_VA:
            return false;
        default: return !component_real_transformer(p);
    }
}

/* What a noise solve gathers on the way: the resistive half of all passive parts, and the currents that devices make */
typedef struct {
    int row;                    /* where the noise is asked for */
    Matrix *loss;
    NoiseCurrent *made;
    int count, room;
} NoiseTally;

static bool note_noise(NoiseTally *t, const PartNoise *p) {
    if (p->count > PART_NOISES) return false;
    if (t->count + p->count > t->room) {
        NoiseCurrent *more = realloc(t->made, (size_t)(t->count + p->count + 64) * sizeof *more);
        if (!more) return false;
        t->made = more;
        t->room = t->count + p->count + 64;
    }
    memcpy(t->made + t->count, p->at, (size_t)p->count * sizeof *p->at);
    t->count += p->count;
    return true;
}

/* What a receiver takes from the air is a source in time, and here a gain from every sender on its channel. */
static void hear(const Simulation *sim, const Component *rx, Matrix *g, Matrix *dynamic) {
    const Circuit *c = sim->circuit;
    const int channel = rx->props.antenna.channel;
    int senders = 0;
    for (int i = 0; i < sim->num_parts; i++) {
        const Component *tx = sim->parts[i].part;
        senders += tx->type == COMP_ANTENNA_TX && tx->props.antenna.channel == channel;
    }
    if (!senders || channel < 0 || channel >= WIRELESS_CHANNEL_COUNT) return;
    const double ohms = fmax(1e-9, rx->props.antenna.ideal ? 1e-6 : rx->props.antenna.r_series);
    for (int i = 0; i < sim->num_parts; i++) {
        const Component *tx = sim->parts[i].part;
        if (tx->type != COMP_ANTENNA_TX || tx->props.antenna.channel != channel) continue;
        const double gain = tx->props.antenna.gain * rx->props.antenna.gain / (senders * ohms);
        for (int out = 0; out < 2; out++) for (int in = 0; in < 2; in++) {
            const int row = row_of(c, rx, out), from = row_of(c, tx, in);
            if (row < 0 || from < 0) continue;
            const double value = out == in ? -gain : gain;
            matrix_add(g, row, from, value);
            matrix_add(dynamic, row, from, value);
        }
    }
}

static bool lossy_capacitor(const Component *p) {
    return (p->type == COMP_CAPACITOR && !p->props.capacitor.ideal) ||
           (p->type == COMP_CAPACITOR_ELEC && !p->props.capacitor_elec.ideal);
}

/* Linearize dQ/dV at DC. ESR and ESL make the admittance nonlinear
   in frequency. Its real part includes both dielectric leakage and ESR. */
static bool capacitor_admittance(const Component *p, double omega, double *re, double *im) {
    const bool wet = p->type == COMP_CAPACITOR_ELEC;
    double cap = wet ? p->props.capacitor_elec.capacitance : component_incremental_capacitance(p, p->cap_vc);
    double r = fmax(0, wet ? p->props.capacitor_elec.esr : p->props.capacitor.esr);
    double esl = wet ? 0 : fmax(0, p->props.capacitor.esl);
    double leak = wet ? p->props.capacitor_elec.leakage : p->props.capacitor.leakage;
    double s = omega * cap;
    if (!(s > 0)) return false;
    double loss_r = 0, loss_x = 0;
    for (int j = 0; j < 3 && !wet; ++j) {
        double loss = p->props.capacitor.loss_r[j], hz = p->props.capacitor.loss_hz[j];
        if (!(loss > 0 && hz > 0)) continue;
        double t = omega / (2*M_PI*hz);
        loss_r += loss / (1 + t*t);
        loss_x -= loss / (t + 1/t);
    }
    if (s < 1.0) {
        double rs = s * (r + loss_r);
        double xs = s * (omega * esl + loss_x) - 1.0;
        double z = hypot(rs, xs);
        if (!(z > 0)) return false;
        *re = (s / z) * (rs / z);
        *im = -(s / z) * (xs / z);
    } else {
        double x = omega * esl - 1.0 / s + loss_x;
        double z = hypot(r + loss_r, x);
        if (!(z > 0)) return false;
        *re = ((r + loss_r) / z) / z;
        *im = -(x / z) / z;
    }
    if (leak > 0) *re += 1/leak;
    return true;
}

static void winding_impedance(const Component *p, double current, double omega, double *r, double *x) {
    double rp = p->props.inductor.ideal ? 0 : p->props.inductor.r_parallel;
    *r = p->props.inductor.ideal ? 0 : fmax(0, p->props.inductor.dcr);
    *x = omega * component_incremental_inductance(p, current);
    if (rp > 0) {
        double z = hypot(rp, *x);
        *r += rp * (*x/z) * (*x/z);
        *x *= (rp/z) * (rp/z);
    }
}

/* With a tally the transposed system, driven where the noise is asked for: one solve gives the way there from every source. */
typedef struct {
    const Component *part;
    int pin;
    const Vector *v;            /* the answer that it is read from */
    double re, im;
    bool ok;
} PinAsk;

/* What the one part that was stamped takes out of the net of each of its pins, at the answer. Ground has no row: it gets
   what is left over. */
static void read_pin(const Circuit *c, PinAsk *ask, Matrix *g, Matrix *dynamic, Vector *drive, int n) {
    const Component *p = ask->part;
    const int wanted = row_of(c, p, ask->pin);
    int sharing = 0;
    ask->re = ask->im = 0;
    for (int k = 0; k < p->num_terminals; k++) {
        const int row = row_of(c, p, k);
        bool again = false;
        sharing += row == wanted;
        for (int j = 0; j < k; j++) again |= row_of(c, p, j) == row;
        if (row < 0 || again || (wanted >= 0 && row != wanted)) continue;
        double re = -vector_get(drive, row), im = -vector_get(drive, n + row);
        for (int j = 0; j < n; j++) {
            const double a = matrix_get(g, row, j), b = matrix_get(dynamic, row, j) - a;
            const double x = vector_get(ask->v, j), y = vector_get(ask->v, n + j);
            re += a * x - b * y;
            im += a * y + b * x;
        }
        ask->re += wanted < 0 ? -re : re;
        ask->im += wanted < 0 ? -im : im;
    }
    ask->ok = sharing == 1;
}

/* With `ask` nothing is solved: one part is stamped, and the current into one of its pins read from an answer. */
static Vector *solve(Simulation *sim, double hz, const Component *input, NoiseTally *tally, PinAsk *ask, char *why, size_t room) {
    Circuit *c = sim->circuit;
    int n = sim->solution_size, nn = c->num_matrix_nodes;
    Matrix *g = matrix_create(n, n), *dynamic = matrix_create(n, n);
    Matrix *block = matrix_create(2*n, 2*n);
    Vector *scratch = vector_create(n), *drive = vector_create(2*n), *ans = NULL;
    if (!g || !dynamic || !block || !scratch || !drive) goto done;
    double omega = 2 * M_PI * hz;
    bool driven = false;
    for (int i = 0; i < sim->num_parts; i++) {
        Component *p = sim->parts[i].part;
        if (ask && p != ask->part) continue;
        if (!small_signal_knows(p)) {
            snprintf(why, room, "Unsupported AC model: %s", p->label);
            goto done;
        }
        if (p->type == COMP_LABEL || p->type == COMP_TEXT) continue;
        Matrix *rest = tally && only_dissipates(p) ? tally->loss : g;
        if (lossy_capacitor(p)) {
            double re, im;
            double cap = p->type == COMP_CAPACITOR ? component_incremental_capacitance(p, p->cap_vc)
                                                   : p->props.capacitor_elec.capacitance;
            if (!(omega * cap > 0)) {
                snprintf(why, room, "Capacitor admittance underflow at %s", p->label);
                goto done;
            }
            if (!capacitor_admittance(p, omega, &re, &im)) {
                snprintf(why, room, "Singular lossless series resonance at %s", p->label);
                goto done;
            }
            const Port y = {{row_of(c, p, 0), row_of(c, p, 1)}, re, im, re, im};
            stamp_port(&y, rest, dynamic);
            continue;
        }
        if (p->type == COMP_DELAY_LINE) {
            /* What leaves one end arrives at the other a delay later, smaller by exp(-u), u = loss + j omega T. With all the
               waves that go back and forth added up, i0 = (coth(u) v0 - v1 / sinh(u)) / Z0. */
            const double z0 = p->props.delay_line.z0, turn = omega * p->props.delay_line.delay;
            if (!(z0 > 0)) continue;
            const double fade = p->props.delay_line.ideal ? 0 : fmax(0, p->props.delay_line.loss_db) * log(10) / 20;
            const double sh = sinh(fade), ch = cosh(fade), sn = sin(turn), cs = cos(turn);
            double size = z0 * (sh * sh + sn * sn);                 /* Z0 |sinh u|^2 */
            Port y = {{row_of(c, p, 0), row_of(c, p, 1)}, sh * ch / size, -sn * cs / size, sh * cs / size, -ch * sn / size};
            if (size < 1e-14 * z0) y = (Port){{y.at[0], y.at[1]}, 1e7 / z0, 0, copysign(1e7 / z0, cs), 0};     /* no loss and in tune, as at rest */
            stamp_port(&y, rest, dynamic);
            continue;
        }
        if (p->type == COMP_ANTENNA_RX) hear(sim, p, g, dynamic);
        bool cell = p->type == COMP_BATTERY && !p->props.battery.ideal;
        if (p->type == COMP_CRYSTAL || p->type == COMP_INDUCTOR || cell) {
            /* The series arm has both omega and 1/omega terms. Stamp
               its exact phasor impedance instead of differencing time
               steps. The ordinary AC block below reads B = dynamic - G. */
            int port[] = {c->node_map[p->node_ids[0]]-1, c->node_map[p->node_ids[1]]-1};
            int branch = nn + p->voltage_var_idx;
            double r, x, cp = 0;
            if (p->type == COMP_INDUCTOR) {
                winding_impedance(p, vector_get(sim->solution, branch), omega, &r, &x);
            } else if (cell) {
                component_battery_impedance(p, omega, &r, &x);
            } else {
                r = p->props.crystal.ideal ? 0 : p->props.crystal.rs;
                x = omega*p->props.crystal.ls - 1/(omega*p->props.crystal.cs);
                cp = p->props.crystal.cp;
            }
            matrix_add(rest, branch, branch, -r);
            matrix_add(dynamic, branch, branch, -r-x);
            for (int k = 0; k < 2; k++) {
                int node = port[k], other = port[1-k];
                if (node < 0) continue;
                double sign = k == 0 ? 1 : -1;
                matrix_add(rest, node, branch, sign);
                matrix_add(rest, branch, node, sign);
                matrix_add(dynamic, node, branch, sign);
                matrix_add(dynamic, branch, node, sign);
                matrix_add(dynamic, node, node, omega * cp);
                if (other >= 0) matrix_add(dynamic, node, other, -omega * cp);
            }
            continue;
        }
        /* G is the DC Jacobian. In the second stamp set the coefficient
           1/(theta*dt) to omega. The reactive block is the difference. */
        Component *orig = p;
        double rule = orig->storage.theta;
        Component small;
        if ((p->type == COMP_CAPACITOR &&
             (p->props.capacitor.voltage != 0 || p->props.capacitor.force_zero)) ||
            (p->type == COMP_CAPACITOR_ELEC && p->props.capacitor_elec.voltage != 0)) {
            /* An initial condition sets the transient start, not a 1 mohm DC
               short across the capacitor during small-signal AC analysis. */
            small = *p;
            if (p->type == COMP_CAPACITOR) {
                small.props.capacitor.voltage = 0;
                small.props.capacitor.force_zero = false;
            } else {
                small.props.capacitor_elec.voltage = 0;
            }
            p = &small;
        }
        p->storage.theta = 1;
        PartNoise made = {0};
        if (tally && rest == g) g_stamp_noise = &made;
        component_stamp(p, rest, scratch, c->node_map, nn, 0, sim->solution, 1e30);
        g_stamp_noise = NULL;
        if (tally && !note_noise(tally, &made)) {
            snprintf(why, room, "No room for the noise of %s", p->label);
            orig->storage.theta = rule;
            goto done;
        }
        /* The small-signal pole is linear. A full-scale slew limit does
           not belong in its Jacobian. Stamp a copy to leave state intact. */
        if (component_is_opamp(p->type) && !p->props.opamp.ideal) {
            small = *p;
            small.props.opamp.slew_rate = 0;
            small.history.hold = 0;
            small.props.opamp.trapezoidal = false;  /* extract tau via 1/dt = omega */
            small.slew_latch = small.slew_tried = 0;
            /* At its limit no input moves the output, so the row just stamped has nothing from either. It has no
               pole then: hold it there, with its pins and its output resistance live. */
            int row = nn + p->voltage_var_idx;
            bool moves = false;
            for (int k = 0; k < 2; k++) {
                int node = c->node_map[p->node_ids[k]];
                moves |= node > 0 && matrix_get(g, row, node-1) != 0;
            }
            if (p->props.opamp.f_p2 > 0) {
                int p2 = row + (p->props.opamp.i_source > 0 || p->props.opamp.i_sink > 0 ? 2 : 1);
                moves |= matrix_get(g, row, p2) != 0;
            }
            if (!moves) {
                int out = c->node_map[p->node_ids[2]];
                double at = out > 0 ? vector_get(sim->solution, out-1) : 0;
                small.history.hold = 1e30;
                small.history.release_dir = at > .5 * (p->props.opamp.vmax + p->props.opamp.vmin) ? -1 : 1;
            }
            p = &small;
        }
        g_stamp_prev_step = sim->solution;
        component_stamp(p, dynamic, scratch, c->node_map, nn, 0, sim->solution, 1/omega);
        g_stamp_prev_step = NULL;
        orig->storage.theta = rule;
        if (tally) continue;
        if (input) {
            double re = 1, im = 0;
            if (orig != input) {
                if (!small_signal_joins(input, orig)) continue;
                const double ahead = (orig->props.ac_voltage.phase - input->props.ac_voltage.phase) * M_PI / 180;
                const double times = small_signal_size(orig) / small_signal_size(input);
                re = times * cos(ahead);
                im = times * sin(ahead);
            }
            vector_add(drive, nn + orig->voltage_var_idx, re);
            vector_add(drive, n + nn + orig->voltage_var_idx, im);
            driven = true;
            continue;
        }
        if (p->type == COMP_PULSE_SOURCE && p->props.pulse_source.ac_magnitude > 0) {
            vector_add(drive, nn + p->voltage_var_idx, p->props.pulse_source.ac_magnitude);
            driven = true;
        } else if (p->type == COMP_AC_VOLTAGE) {
            vector_add(drive, nn + p->voltage_var_idx, small_signal_size(p));
            driven = true;
        } else if (p->type == COMP_AC_CURRENT) {
            int a = c->node_map[p->node_ids[0]], b = c->node_map[p->node_ids[1]];
            double mag = p->props.ac_current.has_ac_magnitude
                       ? p->props.ac_current.ac_magnitude : p->props.ac_current.amplitude;
            if (a > 0) vector_add(drive, a-1, -mag);
            if (b > 0) vector_add(drive, b-1, mag);
            driven = true;
        }
    }
    if (ask) { read_pin(c, ask, g, dynamic, drive, n); goto done; }
    if (tally) {
        vector_add(drive, tally->row, 1);
        for (int i = 0; i < n; i++) for (int j = 0; j < n; j++) {
            const double part = matrix_get(tally->loss, i, j);
            if (part != 0) matrix_add(g, i, j, part);
        }
    } else if (!driven) {
        snprintf(why, room, "No source has a signal");
        goto done;
    }
    /* (G+jB)(x+jy) = u+jv in real arithmetic. */
    for (int i = 0; i < n; i++) {
        /* A row of tiny numbers, as at a node between two small capacitors far below 1 Hz, is not an empty row, which
           is what the solver would take it for. It is brought up to 1, and what drives it with it. */
        double most = 0;
        for (int j = 0; j < n; j++) {
            int row = tally ? j : i, col = tally ? i : j;
            most = fmax(most, fmax(fabs(matrix_get(g, row, col)), fabs(matrix_get(dynamic, row, col) - matrix_get(g, row, col))));
        }
        int sh = most > 0 && most < 1e-3 ? -ilogb(most) : 0;
        if (sh > 0) {
            vector_set(drive, i, ldexp(vector_get(drive, i), sh));
            vector_set(drive, n+i, ldexp(vector_get(drive, n+i), sh));
        }
        for (int j = 0; j < n; j++) {
            int row = tally ? j : i, col = tally ? i : j;
            double gv = matrix_get(g, row, col), dv = matrix_get(dynamic, row, col);
            double a = sh > 0 ? ldexp(gv, sh) : gv;
            double b = (sh > 0 ? ldexp(dv, sh) : dv) - a;
            matrix_set(block, i, j, a);
            matrix_set(block, n+i, n+j, a);
            matrix_set(block, i, n+j, -b);
            matrix_set(block, n+i, j, b);
        }
    }
    ans = linear_solve(block, drive);
    if (!ans) snprintf(why, room, "No solution at %g Hz", hz);
done:
    matrix_free(g); matrix_free(dynamic); matrix_free(block);
    vector_free(scratch); vector_free(drive);
    return ans;
}

/* What a real transformer adds. The rows are those of stamp_transformer. The noise of a winding stands in series with it, so
   whatever a row takes from the voltage behind the winding it takes from the noise. That of the core is a current beside
   either half. */
static double transformer_noise(const Component *p, const Vector *v, int n, int k) {
    const bool tap = p->type == COMP_TRANSFORMER_CT;
    const int leaks = k + 2 + tap, turns = leaks + 1;
    const double turn = p->props.transformer.turns_ratio / (tap ? 2 : 1);
    const double leak = p->props.transformer.l_leak / p->props.transformer.l_primary;
    const double loss = p->props.transformer.r_core > 0 ? .5 / p->props.transformer.r_core : 0;
    double sum = 0;
    for (int part = 0; part < 2; part++) {
        const int at = part * n;
        const double core = vector_get(v, at + turns), near_leak = leak * vector_get(v, at + leaks) + core;
        const double first = vector_get(v, at + k) - loss * near_leak;
        const double lower = tap ? vector_get(v, at + k + 2) : 0;
        const double second = vector_get(v, at + k + 1) - lower - loss / turn * core;
        sum += first * first * component_winding_ohms(p, 0);
        sum += (second * second + lower * lower) * component_winding_ohms(p, 1);
        sum += (near_leak * near_leak + core * core) * loss;
    }
    return sum;
}

/* All of it, in V^2/Hz, once v tells how much each row's current moves the point that was asked for. The sources have nothing
   to do with each other, so their powers add. Passive parts make 4 k T times what the resistive half of their equations takes
   in from v (Twiss, 1955), where a row that is not a sum of currents counts the other way round. */
static double noise_power(const Simulation *sim, const Vector *v, double hz, const NoiseTally *t) {
    const Circuit *c = sim->circuit;
    const int n = sim->solution_size, nn = c->num_matrix_nodes;
    double loss = 0, made = 0;
    for (int i = 0; i < n; i++) {
        double all = 0;
        for (int j = 0; j < n; j++) {
            const double g = matrix_get(t->loss, i, j);
            if (g == 0) continue;
            all += g;
            if (i == j) continue;
            if (i < nn && j < nn) {             /* a conductance between two nodes, seen from both */
                const double re = vector_get(v, i) - vector_get(v, j), im = vector_get(v, n+i) - vector_get(v, n+j);
                loss -= g * (re * re + im * im) / 2;
            } else if (i >= nn && j >= nn)
                loss -= g * (vector_get(v, i) * vector_get(v, j) + vector_get(v, n+i) * vector_get(v, n+j));
        }
        const double size = vector_get(v, i) * vector_get(v, i) + vector_get(v, n+i) * vector_get(v, n+i);
        if (i >= nn) loss -= matrix_get(t->loss, i, i) * size;
        else {
            for (int j = nn; j < n; j++) all -= matrix_get(t->loss, i, j);
            loss += all * size;
        }
    }
    for (int i = 0; i < sim->num_parts; i++) {
        const Component *p = sim->parts[i].part;
        if (component_real_transformer(p)) loss += transformer_noise(p, v, n, nn + p->voltage_var_idx);
        if (p->type == COMP_NOISE_SOURCE) {
            const double re = vector_get(v, nn + p->voltage_var_idx), im = vector_get(v, n + nn + p->voltage_var_idx);
            made += (re * re + im * im) * component_noise_density(p, hz);
        }
    }
    for (int i = 0; i < t->count; i++) {
        const NoiseCurrent *m = &t->made[i];
        const int a = m->from - 1, b = m->to - 1;
        const double re = (a >= 0 ? vector_get(v, a) : 0) - (b >= 0 ? vector_get(v, b) : 0);
        const double im = (a >= 0 ? vector_get(v, n+a) : 0) - (b >= 0 ? vector_get(v, n+b) : 0);
        made += (re * re + im * im) * (m->white + (m->pink > 0 ? m->pink / pow(hz, m->fall) : 0));
    }
    return 4 * 1.380649e-23 * (g_environment.temperature + 273.15) * fmax(0, loss) + made;
}

Vector *small_signal_solve(Simulation *sim, double hz, const Component *input, char *why, size_t room) {
    return solve(sim, hz, input, NULL, NULL, why, room);
}

int small_signal_silent(const Simulation *sim, char *names, size_t room) {
    int count = 0;
    size_t used = 0;
    if (room) names[0] = '\0';
    for (int i = 0; i < sim->num_parts; i++) {
        const Component *p = sim->parts[i].part;
        switch (p->type) {
            case COMP_OPAMP: case COMP_OPAMP_FLIPPED: case COMP_OPAMP_REAL: case COMP_OTA: case COMP_CCII_PLUS: case COMP_CCII_MINUS:
            case COMP_LM317: case COMP_7805: case COMP_TL431: case COMP_VA: break;
            default: continue;
        }
        count++;
        if (count <= 3 && used < room) used += snprintf(names + used, room - used, "%s%.20s", count > 1 ? ", " : "", p->label);
    }
    if (count > 3 && used < room) snprintf(names + used, room - used, " and %d more", count - 3);
    return count;
}

bool small_signal_current(Simulation *sim, const Vector *v, double hz, const Component *p, int pin, double *re, double *im) {
    PinAsk ask = {.part = p, .pin = pin, .v = v};
    char why[100];
    solve(sim, hz, NULL, NULL, &ask, why, sizeof why);
    *re = ask.re;
    *im = ask.im;
    return ask.ok;
}

double small_signal_noise(Simulation *sim, double hz, int row, double *ohms, char *why, size_t room) {
    NoiseTally t = {.row = row, .loss = matrix_create(sim->solution_size, sim->solution_size)};
    Vector *v = t.loss ? solve(sim, hz, NULL, &t, NULL, why, room) : NULL;
    const double volts = v ? sqrt(noise_power(sim, v, hz, &t)) : NAN;
    if (v && ohms) *ohms = vector_get(v, row);
    if (v) vector_free(v);
    if (t.loss) matrix_free(t.loss);
    free(t.made);
    return volts;
}
