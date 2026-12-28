/**
 * Circuit Playground - Simulation Engine Implementation
 */

#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <float.h>
#include <stdio.h>
#include <ctype.h>
#include "simulation.h"
#include "crew.h"
#include "sketch.h"
#include "component.h"
#include "logic.h"
#include "va_part.h"

// External subcircuit library
extern SubCircuitLibrary g_subcircuit_library;

/* Trial solves and flow probes must never spend the fuse's energy budget. */
static void advance_fuse(Component *p, const Vector *now, int a, int b, double dt, double end) {
    if (p->props.fuse.blown) { p->props.fuse.current = 0; return; }
    double v = (a > 0 ? vector_get(now, a-1) : 0) - (b > 0 ? vector_get(now, b-1) : 0);
    double amps = fabs(v / p->props.fuse.resistance);
    p->props.fuse.current = amps;
    if (amps <= p->props.fuse.rating) {
        if (!p->props.fuse.ideal) p->props.fuse.i2t_accumulated *= exp(-.1 * dt);
        return;
    }
    if (!p->props.fuse.ideal) {
        p->props.fuse.i2t_accumulated += amps * amps * dt;
        if (p->props.fuse.i2t_accumulated < p->props.fuse.i2t) return;
    }
    p->props.fuse.blown = true;
    p->props.fuse.blow_time = end;
}

#define PEAK_STEPS 256.0
#define SEEN_OF_NET 1e-9
#define SEEN_OF_ALL 1e-9

/* The same number always goes in the same drawer out of 64 */
static inline int drawer_of(double value) {
    unsigned long long bits;
    memcpy(&bits, &value, sizeof bits);
    return (int)((bits * 0x9E3779B97F4A7C15ull) >> 58);
}

/* All peaks take the same step, and many have the same time constant. */
static inline double peak_fade_factor(double dt, double tau) {
    static PER_THREAD struct PeakFade { double dt, tau, part; } fade[64];
    if (!(dt > 0 && tau > 0)) return 1.0;
    struct PeakFade *f = &fade[drawer_of(tau)];
    if (f->dt != dt || f->tau != tau) *f = (struct PeakFade){dt, tau, exp(-smaller(40.0, dt / (PEAK_STEPS * tau)))};
    return f->part;
}

/* ---- several cores ----
   What is done for one part or one row and touches nothing but that is shared out. Each share is a run of parts, always
   the same one, and what comes of it for all (a largest error, whether a junction was held back) is put together after. */
typedef struct Hand {
    Matrix A;                       /* the ones of the solve, with a tape of its own */
    Vector b;
    StampTape tape;
    struct { int part, from, count; } *odd; /* parts whose notes need new places, and where on the tape they are */
    int num_odd, odd_room;
    int *left, num_left, left_room;         /* parts that cannot be shared */
    int *touched, num_touched, touched_room;
    int at_odd, at_left;                    /* how far next_left() has come with them */
    unsigned long asked, again;
    double worst;
    int bits;
    bool limited, lost;
    Matrix *read_A;
    Vector *read_b;
    char apart[128];
} Hand;

typedef struct { Simulation *sim; void (*work)(Simulation *sim, int h, const void *with); const void *with; StampMood mood; } Shared;

/* Instead of the number of a share: all there is, for one thread, or the parts that no share has taken */
enum { SHARE_ALL = -1, SHARE_REST = -2 };
/* Fewer parts than this are done sooner than another thread has begun. And see keep_pace() */
enum { SHARE_FROM = 64, SHARES_EACH = 4, TRY_STEPS = 8, TRY_TURNS = 16, KEEP_PACE_FOR = 4096 };

static PER_THREAD int g_who;            /* the thread at work, 0 for the one that has the simulation */
static void do_share(void *of, int h, int who) {
    const Shared *s = of;
    g_who = who;
    component_take_mood(s->mood);
    s->work(s->sim, h, s->with);
}

static void share_out(Simulation *sim, void (*work)(Simulation *sim, int h, const void *with), const void *with) {
    if (sim->hands < 2) {
        work(sim, SHARE_ALL, with);
        return;
    }
    Shared s = {sim, work, with, component_mood()};
    crew_do(sim->crew, do_share, &s);
}

/* A loop over parts, of which `rest` cannot be shared */
static void share_parts(Simulation *sim, int rest, void (*work)(Simulation *sim, int h, const void *with), const void *with) {
    share_out(sim, work, with);
    if (sim->hands > 1 && rest) work(sim, SHARE_REST, with);
}

static inline bool in_share(int shares, int h) { return h == SHARE_ALL || (shares != SHARES_NOTHING) == (h != SHARE_REST); }

/* What a share leaves for the others, and all of those one after another */
static Hand *hand_of(Simulation *sim, int h) { return &sim->hand[h == SHARE_REST ? CREW_SHARES : h == SHARE_ALL ? 0 : h]; }
static Hand *each_hand(Simulation *sim, int k) {
    return k < sim->hands ? &sim->hand[k] : k == sim->hands && k > 1 ? &sim->hand[CREW_SHARES] : NULL;
}

/* The h-th of equal shares of n */
static void even_share(const Simulation *sim, int n, int h, int *from, int *to) {
    *from = h < 0 ? 0 : (int)((long long)n * h / sim->hands);
    *to = h < 0 ? n : (int)((long long)n * (h + 1) / sim->hands);
}

static int first_from(const int *list, int n, int part) {
    int low = 0;
    while (low < n) {
        int mid = (low + n) / 2;
        if (list[mid] < part) low = mid + 1;
        else n = mid;
    }
    return low;
}

/* Where in a list of parts, in their order, share h begins and ends */
static void list_share(const Simulation *sim, const int *list, int n, int h, int *from, int *to) {
    *from = h > 0 ? first_from(list, n, sim->cut[h]) : 0;
    *to = h >= 0 && h < sim->hands - 1 ? first_from(list, n, sim->cut[h + 1]) : n;
}

/* The same of the components on the sheet, which are all the parts there are if none is a block */
static void sheet_share(const Simulation *sim, int h, int *from, int *to) {
    if (h < 0 || sim->num_parts != sim->circuit->num_components) even_share(sim, sim->circuit->num_components, h, from, to);
    else *from = sim->cut[h], *to = sim->cut[h + 1];
}

static void free_hands(Simulation *sim) {
    crew_stop(sim->crew);
    for (int h = 0; sim->hand && h <= CREW_SHARES; h++) {
        Hand *hand = &sim->hand[h];
        free(hand->tape.note);
        free(hand->odd);
        free(hand->left);
        free(hand->touched);
        matrix_free(hand->read_A);
        vector_free(hand->read_b);
    }
    free(sim->hand);
    sim->crew = NULL;
    sim->hand = NULL;
    sim->shares = sim->hands = 1;
}

static int rest_of(const Simulation *sim, const int *list, int n, int least) {
    int rest = 0;
    for (int i = 0; i < n; i++) rest += component_shares(sim->parts[list[i]].part) < least;
    return rest;
}

/* Whether this step is for one thread: every other turn while the two ways are timed, and then what was quicker */
static bool alone_now(const Simulation *sim) { return sim->pace.turn < TRY_TURNS ? sim->pace.turn % 2 == 0 : sim->pace.alone; }

/* Whenever the parts are listed: cut them into shares of about the same work. */
static void cut_shares(Simulation *sim) {
    const int wanted = smaller(sim->cores ? sim->cores : crew_usual(), CREW_MOST);
    const bool shared = wanted > 1 && !sim->no_crew && sim->hand && (sim->share_small || sim->num_parts >= SHARE_FROM);
    if (shared && crew_hands(sim->crew) != wanted) {
        crew_stop(sim->crew);
        sim->crew = crew_start(wanted, smaller(CREW_SHARES, wanted * SHARES_EACH));
        sim->no_crew = !sim->crew;
    }
    sim->shares = shared && sim->crew ? crew_shares(sim->crew) : 1;
    sim->hands = !sim->cores && alone_now(sim) ? 1 : sim->shares;
    if (sim->shares < 2) return;
    long all = 0, so_far = 0;
    for (int pass = 0, h = 1; pass < 2; pass++) {
        for (int i = 0; i < sim->num_parts; i++) {
            int weight = 2;
            switch (sim->parts[i].part->type) {         /* in tenths of a microsecond a step, more or less */
                case COMP_EXPR_SOURCE: case COMP_EXPR_CURRENT: weight = 12; break;
                case COMP_DIODE: case COMP_ZENER: case COMP_SCHOTTKY: weight = 24; break;
                case COMP_CAPACITOR: case COMP_CAPACITOR_ELEC: weight = 10; break;
                default: break;
            }
            if (!pass) {
                all += weight;
                continue;
            }
            while (h < sim->shares && so_far >= all * h / sim->shares) sim->cut[h++] = i;
            so_far += weight;
        }
        while (pass && h < sim->shares) sim->cut[h++] = sim->num_parts;
    }
    sim->cut[0] = 0;
    sim->cut[sim->shares] = sim->num_parts;
    sim->rest_storage = rest_of(sim, sim->storage_idx, sim->num_storage, SHARES_BUT_FORMULA);
    sim->rest_snap = rest_of(sim, sim->snap_idx, sim->num_snap, SHARES_BUT_FORMULA);
    sim->rest_heat = rest_of(sim, sim->heat_idx, sim->num_heat, SHARES_ALL);
    sim->rest_sheet = 0;
    for (int i = 0; i < sim->circuit->num_components; i++) {
        const Component *c = sim->circuit->components[i];
        sim->rest_sheet += c && component_shares(c) == SHARES_NOTHING;
    }
}

/* Whether other threads are of any use hangs on the circuit, on the processor and on what else it has to do. So one
   thread and all of them take turns of a few steps each, both are timed, and the quicker way is kept for a while. More
   threads take more of the processor, and have to be a tenth quicker to be taken up. One time in ten a few steps
   mislead, and the first of a run are like no others: a choice that is new is soon looked at again. Whatever comes of
   it, the answers are the same. */
static void keep_pace(Simulation *sim, double took, int steps) {
    const bool trying = sim->pace.turn < TRY_TURNS;
    if (trying) sim->pace.each[sim->pace.turn % 2] += took / TRY_STEPS;
    sim->pace.steps += steps;
    if (sim->pace.steps < (trying ? TRY_STEPS : sim->pace.keep)) return;
    sim->pace.steps = 0;
    if (++sim->pace.turn == TRY_TURNS) {
        const bool first = !sim->pace.keep, was = first || sim->pace.alone;
        sim->pace.alone = !(sim->pace.each[1] < (was ? .9 : 1) * sim->pace.each[0]);
        sim->pace.keep = first || sim->pace.alone != was ? KEEP_PACE_FOR / 16 : smaller(KEEP_PACE_FOR, 2 * sim->pace.keep);
    }
    if (sim->pace.turn > TRY_TURNS) sim->pace.turn = 0;
    if (!sim->pace.turn) sim->pace.each[0] = sim->pace.each[1] = 0;
    sim->hands = alone_now(sim) ? 1 : sim->shares;
}

static void fade_peak(Simulation *sim, double *peak, double *tau, double now, double dt) {
    double fade = peak_fade_factor(dt, *tau);
    (void)sim;
    double decayed = fade * *peak;
    if (now >= decayed) {
        if (now > 2.0 * decayed || !(*tau > 0)) *tau = dt;
        else if (dt > *tau) *tau = dt;
        *peak = now;
    } else {
        *peak = decayed;
        if (now >= 0.5 * decayed && dt > *tau) *tau = dt;
    }
}

/* How fast the circuit swings, for component_storage_tune. With r the rates of all that stores energy, capacitor
   currents and winding voltages, and |r|^2 the sum of r^2/C and r^2/L, an undamped swing of any shape has
   w^2 = |r''|^2 / |r'|^2. In a decay r'' lies along r' and in a swing at right angles to it, and that is taken off.
   An edge has a curvature too, and one that says nothing about what follows. Only a swing keeps to its frequency, so
   the rule is left alone until one has held, measured in every step, for a whole cycle. */
#define SWING_HOLDS .05             /* how far it may wander from where it was, as a part */
#define SWING_RETUNE .005           /* and before the rule is changed, which means a new matrix */
#define SWING_LEAST .01             /* rad in a step: below this the plain rule is right to 1e-5 */

/* What is left of the damping in the filter that finds the drift. It goes in steps, a quarter each time that the swing has
   lasted twice as long, because every change means a new matrix. All of it together stays finite. */
static double swing_fade(const Swing *s) {
    double fade = 1;
    for (double turned = 20; s->turned > turned && fade > 1e-12; turned *= 2) fade /= 4;
    return fade;
}

static void follow_swing(Simulation *sim, double dt, double last_dt, double before_dt) {
    Swing *s = &sim->swing;
    double bend = 0, slope = 0, both = 0, noise = 0;
    double off = larger(sim->solved_to[0], larger(sim->solved_to[1], sim->solved_to[2]));
    double lately = (dt + last_dt) / 2, before = (last_dt + before_dt) / 2;     /* between the middles of the steps */
    bool seen = last_dt > 0 && before_dt > 0;
    for (int si = 0; si < sim->num_storage && seen; si++) {
        const Component *c = sim->parts[sim->storage_idx[si]].part;
        double weight = component_storage_weight(c);
        if (!(weight > 0)) continue;
        seen = c->storage.averages == 3;
        const double *r = c->storage.average;
        double a = (r[0] - r[1]) / lately, b = (r[1] - r[2]) / before;
        double r2 = 2 * (a - b) / (lately + before), r1 = (a * before + b * lately) / (lately + before);
        bend += weight * r2 * r2;
        slope += weight * r1 * r1;
        both += weight * r1 * r2;
        /* What the solver may be off by does to a rate: all of it to a winding's, 2C/dt of it to a capacitor's */
        noise += c->type == COMP_INDUCTOR ? weight * off * off : 4 * off * off / (weight * dt * dt);
    }
    seen = seen && slope > 0 && bend * lately * lately * before * before > 100 * noise;
    if (seen) {
        /* After an edge the averages are about the edge for a long time, and their ratio stands still like a swing's. */
        if (!(slope > .01 * s->slope)) *s = (Swing){.tuned = s->tuned};
        double part = s->slope > 0 ? CLAMP(.16 * s->w * dt, .02, 1) : 1;
        s->bend += part * (bend - s->bend);
        s->slope += part * (slope - s->slope);
        s->both += part * (both - s->both);
        double w2 = (s->bend - 2 * s->both * s->both / s->slope) / s->slope, h = sqrt(lately * before);
        s->w = w2 > 0 ? 2 * atan(h * sqrt(w2) / 2) / h : 0;     /* from differences back to slopes */
    }
    if (!seen || !(s->w > 0) || !(fabs(s->w - s->kept) <= SWING_HOLDS * s->kept)) {
        s->kept = seen ? s->w : 0;
        s->turned = 0;
    } else s->turned += s->w * dt;

    double was = s->tuned, p = s->w * dt;
    s->tuned = s->turned > 2 * M_PI && p > SWING_LEAST && p < 1 ? s->w : 0;
    if (s->tuned > 0 && fabs(s->tuned - was) <= SWING_RETUNE * was) s->tuned = was;
    if (!(s->tuned > 0)) return;
    for (int si = 0; si < sim->num_storage; si++) {
        Component *c = sim->parts[sim->storage_idx[si]].part;
        if (was > 0) component_storage_drift(c, dt, was / s->tuned);
        else c->storage.drift[0] = c->storage.drift[1] = c->storage.drift_d = 0;
    }
}

/* Commit storage once, after acceptance. */
static void advance_capacitor(Simulation *sim, Component *comp, const Vector *now, const Vector *prev,
                              int n0, int n1, double dt) {
    double vn = (n0 > 0 ? vector_get(now, n0 - 1) : 0) - (n1 > 0 ? vector_get(now, n1 - 1) : 0);
    double vp = (n0 > 0 ? vector_get(prev, n0 - 1) : 0) - (n1 > 0 ? vector_get(prev, n1 - 1) : 0);
    CapCompanion cc = component_cap_companion(comp, dt, true, vp, vn);
    double was = comp->trap_i_prev;
    comp->history.vc_was[1] = comp->history.vc_was[0];
    comp->history.vc_was[0] = comp->cap_vc;
    fade_peak(sim, &comp->history.vc_peak, &comp->history.vc_tau, fabs(comp->cap_vc), dt);
    if (cc.Geq > 0) comp->cap_vc = cc.vc;
    comp->trap_i_prev = cc.G * vn - cc.Ieq;
    if (comp->type == COMP_CAPACITOR && comp->props.capacitor.esl > 0) {
        comp->history.esl_v = comp->props.capacitor.esl * (comp->trap_i_prev - was) / dt;
        comp->history.esl_dt = dt;
    }
    if (comp->type == COMP_CAPACITOR) {
        for (int j = 0; j < 3; ++j)
            comp->history.loss_v[j] = cc.loss_e[j] + cc.loss_r[j] * comp->trap_i_prev;
    }
}

/* Every Foster section sees the same conduction power. Sum the
   temperature rises, never the capacitances. Exact for constant
   power even when the time step spans several fast time constants. */
static void advance_junction(Component *c, double dt) {
    double power = larger(0, c->props.mosfet.op_id * c->props.mosfet.op_vds);
    double rise = 0, total_r = 0;
    for (int j = 0; j < THERMAL_POLES; ++j) {
        ThermalPole p = c->props.mosfet.poles[j];
        if (!(p.r > 0 && p.c > 0)) break;
        double *v = &c->history.rise[j];
        *v += (power*p.r - *v) * -expm1(-dt/(p.r*p.c));
        rise += *v;
        total_r += p.r;
    }
    c->thermal.temperature = g_environment.temperature + rise;
    c->thermal.power_dissipated = power;
    c->thermal.thermal_resistance = total_r;
}

#define CAP_ANTENNA_TX     (1u << 0)
#define CAP_OPAMP          (1u << 1)
#define CAP_SWITCH         (1u << 2)
#define CAP_PHASE          (1u << 3)
#define CAP_MOTOR          (1u << 4)
#define CAP_BATTERY        (1u << 5)
#define CAP_RELAY          (1u << 6)
#define CAP_SWEEP          (1u << 7)
#define CAP_MCU            (1u << 8)
#define CAP_SPARK_GAP      (1u << 9)
#define CAP_TOROID         (1u << 10)
#define CAP_TLINE          (1u << 11)
#define CAP_DELAY_LINE     (1u << 12)
#define CAP_CRYSTAL        (1u << 13)
#define CAP_CAP_ADV        (1u << 14)
#define CAP_FUSE           (1u << 15)
#define CAP_THYRISTOR      (1u << 16)
#define CAP_CORE           (1u << 17)
#define CAP_LAMP           (1u << 18)
#define CAP_MOS_HEAT_BLOCK (1u << 19)
#define CAP_EXPR           (1u << 20)
#define CAP_NEXT_EDGE      (1u << 21)
#define CAP_STEP_LIMIT     (1u << 22)
#define CAP_CUR_SRC        (1u << 23)
#define CAP_HIDDEN_ERR     (1u << 24)
#define CAP_FORCED_COIL    (1u << 25)
#define CAP_BLOCKS         (1u << 26)
#define CAP_HEAT_READ      (1u << 27)
#define CAP_WATCH_CURRENT  (1u << 28)
#define CAP_METERS         (1u << 29)
#define CAP_AMMETER        (1u << 30)
#define CAP_THERMAL        (1u << 31)

static bool full_step_currents(const Component *tc) {
    return tc->thermal.max_temperature > 0 &&
           tc->type != COMP_RESISTOR && tc->type != COMP_LAMP && tc->type != COMP_LED;
}

static bool heat_reads_currents(const Component *c);

static bool part_switches(const Component *c) {
    if (logic_inputs(c) > 0) return true;
    switch (c->type) {
        case COMP_ANALOG_SWITCH: return !c->props.analog_switch.manual;
        case COMP_SPDT_DRIVEN: case COMP_DPDT_DRIVEN: case COMP_555_TIMER: case COMP_SPARK_GAP:
        case COMP_MONOSTABLE: case COMP_VCO:
        case COMP_NOT_GATE: case COMP_BUFFER: case COMP_SCHMITT_INV: case COMP_SCHMITT_BUF:
        case COMP_AND_GATE: case COMP_NAND_GATE: case COMP_OR_GATE: case COMP_NOR_GATE:
        case COMP_XOR_GATE: case COMP_XNOR_GATE: return true;
        default: return false;
    }
}

static bool part_stores(const Component *c) {
    switch (c->type) {
        case COMP_CAPACITOR: case COMP_CAPACITOR_ELEC: case COMP_TOROID:
        case COMP_INDUCTOR: case COMP_CRYSTAL: case COMP_TLINE: case COMP_VA:
        case COMP_OPAMP: case COMP_OPAMP_FLIPPED: case COMP_OPAMP_REAL: case COMP_OTA:
        case COMP_NPN_BJT: case COMP_PNP_BJT: case COMP_NPN_DARLINGTON: case COMP_PNP_DARLINGTON:
        case COMP_NMOS: case COMP_PMOS: case COMP_MOS_BSIM3:
        case COMP_NJFET: case COMP_PJFET: case COMP_UJT:
        case COMP_DIODE: case COMP_ZENER: case COMP_SCHOTTKY: case COMP_LED:
        case COMP_PHOTODIODE: case COMP_VARACTOR: case COMP_TUNNEL_DIODE:
        case COMP_OPTOCOUPLER:
            return true;
        case COMP_TRANSFORMER: case COMP_TRANSFORMER_CT:
            return !c->props.transformer.ideal;
        default:
            return c->charges > 0;
    }
}

/* True when a part's transient component_stamp (with g_stamp_prev_step != NULL) never reads
   the Newton iterate `prev_solution`. When every part on the sheet is linear and !sim->seals,
   A and b on iteration 0 are already exact and iteration 1 would repeat the identical solve. */
static bool part_is_linear(const Component *p) {
    switch (p->type) {
        case COMP_GROUND: case COMP_TEXT: case COMP_LABEL: case COMP_PIN: case COMP_TEST_POINT:
        case COMP_RESISTOR: case COMP_POTENTIOMETER: case COMP_PHOTORESISTOR: case COMP_THERMISTOR:
        case COMP_CAPACITOR_ELEC: case COMP_TOROID: case COMP_CRYSTAL: case COMP_TLINE:
        case COMP_DELAY_LINE: case COMP_SPARK_GAP: case COMP_SPST_SWITCH: case COMP_SPDT_SWITCH: case COMP_PUSH_BUTTON:
        case COMP_SPDT_DRIVEN: case COMP_DPDT_DRIVEN:
        case COMP_DC_VOLTAGE: case COMP_AC_VOLTAGE: case COMP_PULSE_SOURCE: case COMP_PWM_SOURCE:
        case COMP_SQUARE_WAVE: case COMP_TRIANGLE_WAVE: case COMP_SAWTOOTH_WAVE: case COMP_CLOCK:
        case COMP_NOISE_SOURCE: case COMP_PWL_SOURCE: case COMP_SOURCE_3PH:
        case COMP_ARB_SOURCE: case COMP_VADC_SOURCE: case COMP_AM_SOURCE: case COMP_FM_SOURCE:
        case COMP_BATTERY: case COMP_DC_CURRENT: case COMP_AC_CURRENT: case COMP_PULSE_CURRENT:
        case COMP_VCVS: case COMP_VCCS: case COMP_CCCS: case COMP_CCVS:
        case COMP_VOLTMETER: case COMP_AMMETER: case COMP_WATTMETER:
        case COMP_FUSE: case COMP_RELAY: case COMP_DC_MOTOR:
        case COMP_LOGIC_INPUT: case COMP_LOGIC_OUTPUT:
        case COMP_NOT_GATE: case COMP_AND_GATE: case COMP_OR_GATE: case COMP_NAND_GATE:
        case COMP_NOR_GATE: case COMP_XOR_GATE: case COMP_XNOR_GATE: case COMP_BUFFER:
        case COMP_SCHMITT_INV: case COMP_SCHMITT_BUF: case COMP_LOGIC_CELL:
            return true;
        case COMP_CAPACITOR:
            return p->props.capacitor.ideal || !(p->props.capacitor.v_half > 0);
        case COMP_INDUCTOR:
            return p->props.inductor.ideal || !(p->props.inductor.i_sat > 0);
        case COMP_TRANSFORMER: case COMP_TRANSFORMER_CT:
            return p->props.transformer.ideal || !(p->props.transformer.i_sat > 0);
        case COMP_ANALOG_SWITCH:
            return !p->props.analog_switch.at_zero;
        default:
            return false;
    }
}

static bool part_stamps(const Circuit *c, const Component *comp) {
    switch (comp->type) {
        case COMP_TEXT: case COMP_PIN: case COMP_SUBCIRCUIT:
            return false;
        case COMP_GROUND: case COMP_LABEL: case COMP_TEST_POINT:
            return comp->node_ids[0] > 0 && comp->node_ids[0] < MAX_NODES &&
                   c->node_map[comp->node_ids[0]] > 0;
        default:
            return true;
    }
}

static Matrix *matrix_for(const Simulation *sim, int size) {
    Matrix *A = matrix_create(size, size);
    if (A) A->whole = sim->no_shortcuts;
    return A;
}

static bool push_index(int **arr, int *count, int *cap, int idx) {
    if (*count == *cap) {
        int next = 2 * (*cap) + 32;
        int *more = realloc(*arr, (size_t)next * sizeof *more);
        if (!more) return false;
        *arr = more;
        *cap = next;
    }
    (*arr)[(*count)++] = idx;
    return true;
}

static Vector *sim_vec_get(Simulation *sim, int n, bool zero) {
    while (!sim->no_shortcuts && sim->spare_vec_count > 0) {
        Vector *v = sim->spare_vec[--sim->spare_vec_count];
        if (v->size == n) {
            if (zero) memset(v->data, 0, 2 * (size_t)n * sizeof(double));
            return v;
        }
        vector_free(v);
    }
    return vector_create(n);
}

static void sim_vec_put(Simulation *sim, Vector *v) {
    if (!v) return;
    if (!sim->no_shortcuts && v->size == sim->solution_size && sim->spare_vec_count < 6) {
        sim->spare_vec[sim->spare_vec_count++] = v;
    } else {
        vector_free(v);
    }
}

/* Record what a component's companion state is as this step's solve begins, so that reading a
   terminal current back afterwards - which re-stamps with g_stamp_read_only set, after the state
   has been advanced - reproduces the stamp that actually happened. */
static void snapshot_companion_state(Component *comp) {
    if (!comp) return;
    switch (comp->type) {
        case COMP_CAPACITOR:
            comp->trap_i_solve = comp->trap_i_prev;
            comp->cap_vc_solve = comp->cap_vc;
            if (!comp->props.capacitor.ideal) comp->history_solve = comp->history;
            break;
        case COMP_CAPACITOR_ELEC:
            comp->trap_i_solve = comp->trap_i_prev;
            comp->cap_vc_solve = comp->cap_vc;
            if (!comp->props.capacitor_elec.ideal) comp->history_solve = comp->history;
            break;
        case COMP_TOROID:
        case COMP_CRYSTAL:
            comp->trap_i_solve = comp->trap_i_prev;
            comp->cap_vc_solve = comp->cap_vc;
            break;
        case COMP_INDUCTOR:
            if (!comp->props.inductor.ideal && comp->props.inductor.i_coerc > 0)
                comp->history_solve = comp->history;
            break;
        case COMP_LAMP:
            comp->history_solve = comp->history;
            break;
        case COMP_OPAMP: case COMP_OPAMP_FLIPPED: case COMP_OPAMP_REAL:
            comp->history_solve = comp->history;
            for (int k = 0; k < DEVICE_CHARGES; k++) comp->charge_solve[k] = comp->storage.rate[k][0];
            break;
        case COMP_NMOS: case COMP_PMOS:
            if (component_mos_self_heating(comp)) comp->history_solve = comp->history;
            for (int k = 0; k < DEVICE_CHARGES; k++) comp->charge_solve[k] = comp->storage.rate[k][0];
            break;
        case COMP_SCR: case COMP_TRIAC: case COMP_DIAC:
            comp->latch_solve = comp->latch;
            break;
        case COMP_FUSE:
            comp->fuse_open_solve = comp->props.fuse.blown;
            break;
        case COMP_DC_MOTOR:
            comp->state_w_solve = comp->props.dc_motor.omega;
            comp->state_i_solve = comp->props.dc_motor.current;
            break;
        case COMP_RELAY:
            comp->state_i_solve = comp->props.relay.i_coil;
            break;
        default:
            if (comp->type == COMP_ANALOG_SWITCH && comp->props.analog_switch.at_zero)
                comp->latch_solve = comp->latch;
            if (part_stores(comp))
                for (int k = 0; k < DEVICE_CHARGES; k++) comp->charge_solve[k] = comp->storage.rate[k][0];
            break;
    }
    if (part_switches(comp)) component_switch_move(comp, SWITCH_BEGIN);
}

static void simulation_set_error(Simulation *sim, const char *msg);
static void rest(Component *comp);

/* ---- What there is to solve ----
   A block is solved as the parts inside it. Those stand on the sheet's nets where the block has a pin, and
   everywhere else on net numbers that no node on the sheet has. */
/* A number for where a part is, so that two parts alike by name still differ. `outer` and `block` are the place
   and the name of the block it is in (NULL on the sheet), `before` how many parts of its kind and name come
   before it there. 0 only for the first of a name on the sheet. */
static unsigned long long place_of(unsigned long long outer, const char *block, int before) {
    if (!block && !before) return 0;
    unsigned long long h = outer ^ 0xCBF29CE484222325ull;
    for (const char *s = block ? block : ""; *s; s++)
        h = (h ^ (unsigned long long)toupper((unsigned char)*s)) * 0x100000001B3ull;
    h = (h ^ (unsigned long long)(before + 1) ^ (block ? 0x100u : 0u)) * 0x100000001B3ull;
    return h ? h : 1;
}

static bool list_part(Simulation *sim, Component *part, Component *block, Component *face, bool fresh) {
    if (part->type == COMP_SUBCIRCUIT) {
        Component *inner = NULL;
        int n = component_subcircuit_instance(part, &inner);
        for (int i = 0; i < n; i++) if (!list_part(sim, &inner[i], part, face, fresh)) return false;
        return true;
    }
    if (sim->num_parts == sim->parts_size) {
        int size = 2 * sim->parts_size + 64;
        void *more = realloc(sim->parts, size * sizeof *sim->parts);
        if (!more) {
            simulation_set_error(sim, "Memory allocation failed");
            return false;
        }
        sim->parts = more;
        sim->parts_size = size;
    }
    if (part->type == COMP_VA) {
        const VaCard *card = part->va.card;
        unsigned long long key = part->va.key;
        int rows = va_rows(part), rates = va_rates(part);
        char why[300];
        if (!va_ready(part, why, sizeof why)) {
            simulation_set_error(sim, why);
            return false;
        }
        /* Other settings can take other unknowns, and those are only laid out for an operating point. */
        if (!fresh && card && (va_rows(part) != rows || va_rates(part) != rates)) {
            part->va.card = card;
            part->va.key = key;
            sim->circuit->topology_dirty = true;
        }
    }
    const bool all = sim->no_shortcuts;
    int idx = sim->num_parts;
    int role = component_role(part);
    sim->parts[idx].part = part;
    sim->parts[idx].block = block;
    sim->parts[idx].role = role;
    sim->parts[idx].face = face;
    sim->num_parts++;

    if (part->type == COMP_LOGIC_CELL) sim->cells.any = true;
    if (block) sim->caps |= CAP_BLOCKS;
    if (!block && part->thermal.max_temperature > 0) sim->caps |= CAP_THERMAL;

    if (all || part_stamps(sim->circuit, part)) {
        if (!push_index(&sim->stamp_idx, &sim->num_stamp, &sim->stamp_size, idx)) return false;
    }
    const bool formula = part->type == COMP_EXPR_SOURCE || part->type == COMP_EXPR_CURRENT;
    if ((role & PART_DRIVES) && (all || !formula || component_formula_paces(part))) {
        if (!push_index(&sim->timed_idx, &sim->num_timed, &sim->timed_size, idx)) return false;
    }
    bool sw = all || part_switches(part);
    bool st = (role & PART_KEEPS) && (all || part_stores(part));
    if (st) {
        if (!push_index(&sim->storage_idx, &sim->num_storage, &sim->storage_size, idx)) return false;
    }
    if (all || !part_is_linear(part)) sim->linear_step = false;
    if (sw) {
        sim->caps |= CAP_SWITCH;
        if ((role & PART_KEEPS) && !push_index(&sim->switch_idx, &sim->num_switch, &sim->switch_size, idx))
            return false;
    }
    bool heat = heat_reads_currents(part);
    if (!block && heat && part->thermal.max_temperature > 0) sim->caps |= CAP_HEAT_READ;
    if (!block && part->watch_current) sim->caps |= CAP_WATCH_CURRENT;
    if (all || heat || part->watch_current) {
        if (!push_index(&sim->heat_idx, &sim->num_heat, &sim->heat_size, idx)) return false;
    }

    double sweep_still;
    const SweepConfig *sweep = component_frequency_sweep(part, &sweep_still);
    if (sweep && sweep->enabled) sim->caps |= CAP_SWEEP;

    bool needs_snap = st || sw;
    switch (part->type) {
        case COMP_ANTENNA_TX: sim->caps |= CAP_ANTENNA_TX; break;
        case COMP_OPAMP: case COMP_OPAMP_FLIPPED: case COMP_OPAMP_REAL:
            sim->caps |= CAP_OPAMP;
            if (!part->props.opamp.ideal && part->props.opamp.crossover_i > 0) sim->caps |= CAP_HIDDEN_ERR;
            break;
        case COMP_VCO: case COMP_PLL: sim->caps |= CAP_PHASE; break;
        case COMP_DC_MOTOR: sim->caps |= CAP_MOTOR; needs_snap = true; break;
        case COMP_BATTERY: sim->caps |= CAP_BATTERY; break;
        case COMP_RELAY: sim->caps |= CAP_RELAY; needs_snap = true; break;
        case COMP_MCU: sim->caps |= CAP_MCU; break;
        case COMP_SPARK_GAP: sim->caps |= CAP_SPARK_GAP; break;
        case COMP_TOROID: sim->caps |= CAP_TOROID | CAP_CAP_ADV; break;
        case COMP_TLINE: sim->caps |= CAP_TLINE; break;
        case COMP_DELAY_LINE: sim->caps |= CAP_DELAY_LINE; break;
        case COMP_CRYSTAL: sim->caps |= CAP_CRYSTAL | CAP_HIDDEN_ERR; break;
        case COMP_CAPACITOR:
            sim->caps |= CAP_CAP_ADV;
            if (!part->props.capacitor.ideal && (part->props.capacitor.esr > 0 || part->props.capacitor.esl > 0))
                sim->caps |= CAP_HIDDEN_ERR;
            break;
        case COMP_CAPACITOR_ELEC:
            sim->caps |= CAP_CAP_ADV;
            if (!part->props.capacitor_elec.ideal && part->props.capacitor_elec.esr > 0)
                sim->caps |= CAP_HIDDEN_ERR;
            break;
        case COMP_INDUCTOR:
            if (!part->props.inductor.ideal) {
                if (part->props.inductor.dcr > 0) sim->caps |= CAP_HIDDEN_ERR;
                if (part->props.inductor.i_coerc > 0 && part->props.inductor.i_sat > 0) {
                    sim->caps |= CAP_CORE;
                    if (!(part->props.inductor.r_parallel > 0)) sim->caps |= CAP_FORCED_COIL;
                }
            }
            break;
        case COMP_TRANSFORMER: case COMP_TRANSFORMER_CT:
            if (!part->props.transformer.ideal) sim->caps |= CAP_HIDDEN_ERR;
            break;
        case COMP_FUSE: sim->caps |= CAP_FUSE; needs_snap = true; break;
        case COMP_SCR: case COMP_TRIAC: case COMP_DIAC:
            sim->caps |= CAP_THYRISTOR; needs_snap = true; break;
        case COMP_ANALOG_SWITCH:
            if (part->props.analog_switch.at_zero) { sim->caps |= CAP_THYRISTOR; needs_snap = true; }
            break;
        case COMP_LAMP: sim->caps |= CAP_LAMP | CAP_HIDDEN_ERR; needs_snap = true; break;
        case COMP_VA: sim->caps |= CAP_HIDDEN_ERR; break;
        case COMP_NPN_BJT: case COMP_PNP_BJT: case COMP_NPN_DARLINGTON: case COMP_PNP_DARLINGTON:
            if (part->props.bjt.tf > 0 || part->props.bjt.tr > 0 ||
                part->props.bjt.cje > 0 || part->props.bjt.cjc > 0)
                sim->caps |= CAP_HIDDEN_ERR;
            break;
        case COMP_EXPR_SOURCE:
            sim->caps |= CAP_EXPR | CAP_NEXT_EDGE | CAP_STEP_LIMIT;
            break;
        case COMP_EXPR_CURRENT:
            sim->caps |= CAP_CUR_SRC | CAP_EXPR | CAP_NEXT_EDGE | CAP_STEP_LIMIT;
            break;
        case COMP_SQUARE_WAVE: case COMP_CLOCK: case COMP_TRIANGLE_WAVE: case COMP_SAWTOOTH_WAVE:
        case COMP_PULSE_SOURCE: case COMP_PWL_SOURCE:
            sim->caps |= CAP_NEXT_EDGE | CAP_STEP_LIMIT;
            break;
        case COMP_DC_CURRENT: case COMP_VCCS: case COMP_CCCS:
            sim->caps |= CAP_CUR_SRC;
            break;
        case COMP_PULSE_CURRENT:
            sim->caps |= CAP_CUR_SRC | CAP_NEXT_EDGE | CAP_STEP_LIMIT;
            break;
        case COMP_AC_CURRENT:
            sim->caps |= CAP_CUR_SRC | CAP_STEP_LIMIT;
            break;
        case COMP_AC_VOLTAGE: case COMP_SOURCE_3PH: case COMP_NOISE_SOURCE:
            sim->caps |= CAP_STEP_LIMIT;
            break;
        case COMP_VOLTMETER: case COMP_LOGIC_OUTPUT: case COMP_WATTMETER:
            if (!block) sim->caps |= CAP_METERS;
            break;
        case COMP_AMMETER:
            if (!block) sim->caps |= CAP_METERS | CAP_AMMETER;
            break;
        default: break;
    }
    if (block && component_mos_self_heating(part)) sim->caps |= CAP_MOS_HEAT_BLOCK;
    if ((role & PART_KEEPS) && needs_snap) {
        if (!push_index(&sim->snap_idx, &sim->num_snap, &sim->snap_size, idx)) return false;
    }
    bool hidden = false;
    switch (part->type) {
        case COMP_INDUCTOR:
            hidden = !part->props.inductor.ideal && part->props.inductor.dcr > 0;
            break;
        case COMP_TRANSFORMER: case COMP_TRANSFORMER_CT:
            hidden = !part->props.transformer.ideal;
            break;
        case COMP_CRYSTAL: case COMP_VA: case COMP_LAMP:
            hidden = true;
            break;
        case COMP_CAPACITOR:
            hidden = !part->props.capacitor.ideal &&
                     (part->props.capacitor.esr > 0 || part->props.capacitor.esl > 0);
            break;
        case COMP_CAPACITOR_ELEC:
            hidden = !part->props.capacitor_elec.ideal && part->props.capacitor_elec.esr > 0;
            break;
        case COMP_OPAMP: case COMP_OPAMP_FLIPPED: case COMP_OPAMP_REAL:
            hidden = !part->props.opamp.ideal && part->props.opamp.crossover_i > 0;
            break;
        case COMP_NPN_BJT: case COMP_PNP_BJT: case COMP_NPN_DARLINGTON: case COMP_PNP_DARLINGTON:
            hidden = part->props.bjt.tf > 0 || part->props.bjt.tr > 0 ||
                     part->props.bjt.cje > 0 || part->props.bjt.cjc > 0;
            break;
        default: break;
    }
    if ((role & PART_KEEPS) && (all || hidden)) {
        if (!push_index(&sim->hidden_err_idx, &sim->num_hidden_err, &sim->hidden_err_size, idx))
            return false;
    }
    return true;
}

static int island_find(int *par, int x) {
    while (par[x] != x) {
        par[x] = par[par[x]];
        x = par[x];
    }
    return x;
}

static void island_unite(int *par, int a, int b) {
    a = island_find(par, a);
    b = island_find(par, b);
    if (a != b) par[b] = a;
}

static void build_islands(Simulation *sim) {
    if (!sim || !sim->circuit || sim->solution_size <= 0) {
        if (sim) sim->num_islands = 0;
        return;
    }
    Circuit *c = sim->circuit;
    int M = sim->solution_size;
    int nn = c->num_matrix_nodes;
    int stack_par[256], stack_map[256];
    int *par = (M <= 256) ? stack_par : malloc((size_t)M * sizeof(int));
    int *map = (M <= 256) ? stack_map : malloc((size_t)M * sizeof(int));
    if (!par || !map) {
        if (par && par != stack_par) free(par);
        if (map && map != stack_map) free(map);
        sim->num_islands = 1;
        return;
    }
    for (int i = 0; i < M; i++) { par[i] = i; map[i] = -1; }

    int ant_rep[16];
    for (int ch = 0; ch < 16; ch++) ant_rep[ch] = -1;

    for (int i = 0; i < sim->num_parts; i++) {
        Component *p = sim->parts[i].part;
        if (!p) continue;
        int first = -1;
        for (int t = 0; t < p->num_terminals; t++) {
            int nid = p->node_ids[t];
            int row = (nid > 0 && nid < MAX_NODES) ? c->node_map[nid] - 1 : -1;
            if (row >= 0 && row < M) {
                if (first < 0) first = row;
                else island_unite(par, first, row);
            }
        }
        if (p->voltage_var_idx >= 0) {
            int aux = component_aux_count(p);
            for (int k = 0; k < aux; k++) {
                int row = nn + p->voltage_var_idx + k;
                if (row >= 0 && row < M) {
                    if (first < 0) first = row;
                    else island_unite(par, first, row);
                }
            }
        }
        if (p->type == COMP_EXPR_SOURCE || p->type == COMP_EXPR_CURRENT) {
            const Formula *f = component_its_formula(p);
            if (f) {
                const FormulaInput *in;
                int n = formula_inputs(f, &in);
                for (int k = 0; k < n; k++) {
                    for (int s = 0; s < 2; s++) {
                        int row = p->formula_row[k][s] - 1;
                        if (row >= 0 && row < M) {
                            if (first < 0) first = row;
                            else island_unite(par, first, row);
                        }
                    }
                }
            }
        }
        if ((p->type == COMP_ANTENNA_TX || p->type == COMP_ANTENNA_RX) && first >= 0) {
            int ch = p->props.antenna.channel;
            if (ch >= 0 && ch < 16) {
                if (ant_rep[ch] < 0) ant_rep[ch] = first;
                else island_unite(par, ant_rep[ch], first);
            }
        }
    }

    int ni = 0;
    for (int r = 0; r < M; r++) {
        int root = island_find(par, r);
        if (map[root] < 0) map[root] = ni++;
    }

    if (ni <= 1) {
        sim->num_islands = ni;
        if (par != stack_par) free(par);
        if (map != stack_map) free(map);
        return;
    }

    if (M > sim->row_island_cap) {
        int *ri = realloc(sim->row_island, (size_t)M * sizeof(int));
        if (!ri) {
            sim->num_islands = 1;
            if (par != stack_par) free(par);
            if (map != stack_map) free(map);
            return;
        }
        sim->row_island = ri;
        sim->row_island_cap = M;
    }
    if (ni > sim->island_cap) {
        int *ir = realloc(sim->island_rows, (size_t)ni * sizeof(int));
        double *it = realloc(sim->island_top, (size_t)ni * sizeof(double));
        double *is = realloc(sim->island_solved_to, (size_t)ni * 4 * sizeof(double));
        double *iw = realloc(sim->island_work, (size_t)ni * 6 * sizeof(double));
        if (ir) sim->island_rows = ir;
        if (it) sim->island_top = it;
        if (is) sim->island_solved_to = is;
        if (iw) sim->island_work = iw;
        if (!ir || !it || !is || !iw) {
            sim->num_islands = 1;
            if (par != stack_par) free(par);
            if (map != stack_map) free(map);
            return;
        }
        sim->island_cap = ni;
    }

    bool changed = (ni != sim->num_islands || M != sim->row_island_size);
    for (int g = 0; g < ni; g++) sim->island_rows[g] = 0;
    for (int r = 0; r < M; r++) {
        int g = map[island_find(par, r)];
        if (!changed && sim->row_island[r] != g) changed = true;
        sim->row_island[r] = g;
        sim->island_rows[g]++;
    }
    sim->num_islands = ni;
    sim->row_island_size = M;
    if (changed) simulation_sync_islands(sim);

    if (par != stack_par) free(par);
    if (map != stack_map) free(map);
}

void simulation_sync_islands(Simulation *sim) {
    if (!sim || sim->num_islands <= 1) return;
    int ni = sim->num_islands;
    for (int g = 0; g < ni; g++) {
        sim->island_top[g] = 0;
        for (int j = 0; j < 4; j++) sim->island_solved_to[g * 4 + j] = sim->solved_to[j];
    }
    if (sim->most && sim->circuit) {
        int nn = sim->circuit->num_matrix_nodes;
        if (nn > sim->most->size) nn = sim->most->size;
        if (nn > sim->row_island_size) nn = sim->row_island_size;
        for (int i = 0; i < nn; i++) {
            int g = sim->row_island[i];
            sim->island_top[g] = larger(sim->island_top[g], sim->most->data[i]);
        }
    }
}

static inline int part_row(const Circuit *c, const Component *p, int t) {
    int id = p->node_ids[t];
    return id > 0 && id < MAX_NODES ? c->node_map[id] : 0;
}

/* Does the part fix the voltage between two of its pins, `*first` and the one after, whatever is drawn from it? A sine is
   left out: it never stands still, and for what follows one the trapezoidal rule is the better. */
static bool fixes_voltage(const Component *p, int *first) {
    *first = 0;
    switch (p->type) {
        case COMP_DC_VOLTAGE: return p->props.dc_voltage.ideal || !(p->props.dc_voltage.r_series > 0);
        case COMP_SQUARE_WAVE: case COMP_TRIANGLE_WAVE: case COMP_SAWTOOTH_WAVE: case COMP_CLOCK:
        case COMP_PULSE_SOURCE: case COMP_PWL_SOURCE: return true;
        case COMP_EXPR_SOURCE: return p->props.expr_source.ideal || !(p->props.expr_source.r_series > 0);
        case COMP_VCVS: *first = 2; return p->props.controlled_source.ideal;
        default: return false;
    }
}

static bool only_stores(const Component *p) {
    return p->type == COMP_CAPACITOR && p->props.capacitor.ideal && !p->props.capacitor.trapezoidal && p->props.capacitor.capacitance > 0;
}

/* Find the nets that relax: see component_storage_begin. */
static bool find_relaxing(Simulation *sim) {
    const Circuit *c = sim->circuit;
    int nets = c->num_matrix_nodes, first;
    bool any = false;
    sim->num_relax = 0;
    for (int si = 0; si < sim->num_storage && !any; si++) any = only_stores(sim->parts[sim->storage_idx[si]].part);
    if (!any || sim->no_relaxing) return true;
    if (nets >= sim->relax_size) {
        struct RelaxNet *more = realloc(sim->relax, (size_t)(nets + 64) * sizeof *more);
        if (!more) return false;
        sim->relax = more;
        sim->relax_size = nets + 64;
    }
    struct RelaxNet *net = sim->relax;
    memset(net, 0, (size_t)(nets + 1) * sizeof *net);
    net[0].held = true;
    for (bool more = true; more; ) {        /* a source can stand on another */
        more = false;
        for (int si = 0; si < sim->num_stamp; si++) {
            const Component *p = sim->parts[sim->stamp_idx[si]].part;
            if (p->voltage_var_idx < 0 || !fixes_voltage(p, &first)) continue;
            int a = part_row(c, p, first), b = part_row(c, p, first + 1);
            if (net[a].held != net[b].held) net[a].held = net[b].held = more = true;
        }
    }
    for (int si = 0; si < sim->num_stamp; si++) {
        const Component *p = sim->parts[sim->stamp_idx[si]].part;
        const bool resistor = p->type == COMP_RESISTOR, capacitor = only_stores(p), source = fixes_voltage(p, &first);
        for (int t = 0; t < p->num_terminals; t++) {
            /* The pins a source is told by draw nothing. */
            if (source && t != first && t != first + 1) continue;
            struct RelaxNet *n = &net[part_row(c, p, t)];
            if (n->held || n->other) continue;
            int from = resistor || capacitor ? part_row(c, p, 1 - t) : 0;
            if (!(resistor || capacitor) || !net[from].held) {
                n->other = true;
                continue;
            }
            int k = 0;
            while (k < n->feeds && n->from[k] != from) k++;
            if (k == RELAX_FEEDS) {
                n->other = true;
                continue;
            }
            if (k == n->feeds) n->from[n->feeds++] = from;
            double g = !resistor ? 0 : p->thermal.failed ? BURNED_SIEMENS : 1 / component_resistance(p), f = resistor ? 0 : p->props.capacitor.capacitance;
            n->share[k] += g;
            n->shift[k] += f;
            n->siemens += g;
            n->farads += f;
        }
    }
    for (int i = 1; i <= nets; i++) {
        struct RelaxNet *n = &net[i];
        if (n->held || n->other || !(n->siemens > 0) || !(n->farads > 0)) continue;
        for (int k = 0; k < n->feeds; k++) {
            n->share[k] /= n->siemens;
            n->shift[k] /= n->farads;
        }
        if (!push_index(&sim->relax_idx, &sim->num_relax, &sim->relax_idx_size, i)) return false;
    }
    return true;
}

/* What such a net is on its way to, or with `shift` what its capacitors stand on, in one solution */
static double relax_sum(const struct RelaxNet *n, const double *weight, const Vector *x) {
    double sum = 0;
    for (int k = 0; k < n->feeds; k++) if (n->from[k]) sum += weight[k] * x->data[n->from[k] - 1];
    return sum;
}

/* Which of them go by the exponential in the next step. For one that has caught up with a driver that bends all the time,
   the drawn sine of a formula say, the trapezoidal rule leaves less. */
static void choose_relaxing(Simulation *sim, bool restart) {
    const bool known = !restart && sim->smooth_steps >= 2 && sim->older_solution && sim->last_step_dt > 0 && sim->before_last_dt > 0;
    for (int r = 0; r < sim->num_relax; r++) {
        struct RelaxNet *n = &sim->relax[sim->relax_idx[r]];
        n->fitted = true;
        if (!known) continue;
        const Vector *x[] = {sim->solution, sim->prev_step_solution, sim->older_solution};
        double to[3], at[3];
        for (int j = 0; j < 3; j++) {
            to[j] = relax_sum(n, n->share, x[j]) - relax_sum(n, n->shift, x[j]);
            at[j] = x[j]->data[sim->relax_idx[r] - 1] - relax_sum(n, n->shift, x[j]);
        }
        double driver = (to[0] - to[1]) / sim->last_step_dt - (to[1] - to[2]) / sim->before_last_dt;
        double net = (at[0] - at[1]) / sim->last_step_dt - (at[1] - at[2]) / sim->before_last_dt;
        n->fitted = !(fabs(net - driver) < .5 * fabs(driver));
    }
}

static double relaxing(const Simulation *sim, const Component *p) {
    if (!sim->num_relax || !only_stores(p)) return 0;
    for (int t = 0; t < 2; t++) {
        const struct RelaxNet *n = &sim->relax[part_row(sim->circuit, p, t)];
        if (n->fitted) return n->siemens / n->farads;
    }
    return 0;
}

/* Made afresh for every sample, because the sheet may have changed in between. `fresh`: nothing is laid out yet. */
static bool list_parts(Simulation *sim, bool fresh) {
    sim->num_parts = 0;
    sim->num_stamp = sim->num_storage = sim->num_snap = sim->num_heat = 0;
    sim->num_switch = sim->num_hidden_err = sim->num_timed = 0;
    sim->kept_listed = false;
    sim->caps = 0;
    sim->linear_step = true;
    sim->cells.any = sim->cells.listed = sim->cells.on = false;
    for (int i = 0; i < sim->circuit->num_components; i++) {
        Component *part = sim->circuit->components[i];
        if (part && !list_part(sim, part, NULL, part, fresh)) return false;
    }
    if (!(sim->caps & CAP_ANTENNA_TX)) memset(&g_wireless, 0, sizeof g_wireless);
    if (sim->no_shortcuts) sim->caps |= ~CAP_BLOCKS;        /* that one is no shortcut: it says how currents are read */
    sim->num_relax = 0;
    if (!fresh && sim->solution_size > 0) {
        build_islands(sim);
        if (!find_relaxing(sim)) return false;
    }
    cut_shares(sim);
    return true;
}

static int next_part(const Simulation *sim, int i, int role) {
    while (i < sim->num_parts && !(sim->parts[i].role & role)) i++;
    return i;
}
#define EACH_PART(sim, i, role) \
    for (int i = next_part(sim, 0, role); i < (sim)->num_parts; i = next_part(sim, i + 1, role))

typedef struct { int next; bool used[MAX_NODES]; } SpareNets;

static int spare_net(Circuit *c, SpareNets *spare) {
    while (spare->next < MAX_NODES && spare->used[spare->next]) spare->next++;
    if (spare->next >= MAX_NODES) return -1;
    c->node_map[spare->next] = ++c->num_matrix_nodes;
    return spare->next++;
}


static bool open_block(Simulation *sim, Component *block, SpareNets *spare, int depth) {
    char why[200];
    const char *name = block->props.subcircuit.name;
    const SubCircuitDef *def = subcircuit_find_def(block->props.subcircuit.def_id);
    if (!block->props.subcircuit.def_id) return true;       /* an empty box */
    if (!def || !def->component_data) {
        snprintf(why, sizeof why, "%s: nothing is known about what is inside block %s", block->label, name);
        simulation_set_error(sim, why);
        return false;
    }
    if (depth >= SUBCIRCUIT_MAX_DEPTH) {
        snprintf(why, sizeof why, "Block %s contains itself, or is more than %d blocks deep", def->name, depth);
        simulation_set_error(sim, why);
        return false;
    }
    bool fresh = component_subcircuit_instance(block, NULL) != def->num_components ||
                 block->props.subcircuit.inst_def_id != def->id;
    const Component *drawn = def->component_data;
    Component *part = NULL;
    int *net = malloc(MAX_NODES * sizeof *net);             /* by the number a net has in the definition */
    bool ok = net && component_open_block(block, def);
    int n = ok ? component_subcircuit_instance(block, &part) : 0;
    for (int i = 0; ok && i < MAX_NODES; i++) net[i] = -1;
    for (int i = 0; ok && i < def->num_pins && i < block->num_terminals; i++) {
        int inside = def->pins[i].internal_node_id;
        if (inside > 0 && inside < MAX_NODES) net[inside] = block->node_ids[i] > 0 ? block->node_ids[i] : 0;
    }
    for (int i = 0; i < n; i++) {
        int inside = drawn[i].node_ids[0];
        if (drawn[i].type == COMP_GROUND && inside > 0 && inside < MAX_NODES && net[inside] < 0) net[inside] = 0;
    }
    for (int i = 0; i < n && ok; i++) {
        if (fresh) rest(&part[i]);
        part[i].noise_quiet = block->noise_quiet;
        if (part[i].type == COMP_NOISE_SOURCE || part[i].type == COMP_SUBCIRCUIT) {
            int before = 0;
            for (int k = 0; k < i; k++) before += part[k].type == part[i].type && !_stricmp(part[k].label, part[i].label);
            part[i].noise_place = place_of(block->noise_place, block->label, before);
        }
        for (int t = 0; t < part[i].num_terminals && t < MAX_TERMINALS; t++) {
            int inside = drawn[i].node_ids[t];
            part[i].node_ids[t] = 0;
            if (inside <= 0 || inside >= MAX_NODES) continue;
            if (net[inside] < 0) net[inside] = spare_net(sim->circuit, spare);
            if (net[inside] < 0) ok = false;
            else part[i].node_ids[t] = net[inside];
        }
    }
    free(net);
    if (!ok) {
        snprintf(why, sizeof why, "%s: there is no room for the nets inside block %s", block->label, def->name);
        simulation_set_error(sim, why);
        return false;
    }
    for (int i = 0; i < n; i++)
        if (part[i].type == COMP_SUBCIRCUIT && !open_block(sim, &part[i], spare, depth + 1)) return false;
    return true;
}

/* After the sheet's own nets have been counted: the ones inside its blocks, and the list of all parts. */
static bool open_blocks(Simulation *sim) {
    Circuit *c = sim->circuit;
    SpareNets *spare = NULL;
    bool ok = true;
    for (int i = 0; i < c->num_components; i++) {           /* a pasted part has the name of the one it was copied from */
        Component *p = c->components[i];
        if (!p || (p->type != COMP_NOISE_SOURCE && p->type != COMP_SUBCIRCUIT)) continue;
        int before = 0;
        for (int k = 0; k < i; k++)
            before += c->components[k] && c->components[k]->type == p->type && !_stricmp(c->components[k]->label, p->label);
        p->noise_place = place_of(0, NULL, before);
    }
    for (int i = 0; i < c->num_components && ok; i++) {
        if (!c->components[i] || c->components[i]->type != COMP_SUBCIRCUIT) continue;
        if (!spare) {
            spare = calloc(1, sizeof *spare);
            if (!spare) return false;
            spare->next = 1;
            for (int k = 0; k < c->num_nodes; k++)
                if (c->nodes[k].id >= 0 && c->nodes[k].id < MAX_NODES) spare->used[c->nodes[k].id] = true;
        }
        ok = open_block(sim, c->components[i], spare, 0);
    }
    free(spare);
    return ok && list_parts(sim, true);
}

/* The current into a pin of a block is what the parts on that net inside draw. */
static double drawn_inside(Component *block, int net) {
    Component *part = NULL;
    int n = component_subcircuit_instance(block, &part);
    double sum = 0;
    for (int i = 0; i < n; i++) {
        if (part[i].type == COMP_SUBCIRCUIT) sum += drawn_inside(&part[i], net);
        else for (int t = 0; t < part[i].num_terminals && t < MAX_TERMINALS; t++)
            if (part[i].node_ids[t] == net) sum += part[i].terminal_current[t];
    }
    return sum;
}

/* Thyristors at the operating point. With no solution they are switched off, otherwise any with
   enough gate drive latch. Returns true if one did. */
static bool thyristor_operating_point(Component *comp, const Vector *solution, const int *map) {
    if (solution) return component_thyristor_accept(comp, solution, map, 0);
    component_thyristor_reset(comp);
    return false;
}

// GMIN - minimum conductance added from each node to ground
// This stabilizes floating nodes and prevents singular matrices
// Equivalent to 1 TΩ resistance to ground
#define GMIN 1e-12

/* Set from NEWTON_TRACE in the environment, read once. Off unless asked for, and it writes to
   stderr so it never lands in the middle of a suite's stdout. */
static int g_newton_trace = -1;
static int newton_trace_on(void) {
    if (g_newton_trace < 0) {
        const char *e = getenv("NEWTON_TRACE");
        g_newton_trace = (e && *e && *e != '0') ? 1 : 0;
    }
    return g_newton_trace;
}

/* An ohm of series resistance beside a node that only leakage currents hold
   leaves the KCL sum there with fewer digits than CONVERGENCE_TOL needs, and
   Newton then wanders by nanovolts for ever. True when x already satisfies
   every equation, freshly linearized at x itself, to within the rounding of
   its own terms. No further iteration can improve on that. */
static bool solved_to_rounding(const Matrix *A, const Vector *b, const Vector *x) {
    int n = b->size;
    if (A->used) return matrix_holds(A, b, x, 8 * DBL_EPSILON);
    const double *ac = A->cell;
    const double *xd = x->data;
    for (int i = 0; i < n; i++) {
        double sum = -b->data[i], size = fabs(sum);
        const double *row = ac + 2 * (size_t)i * (size_t)n;
        for (int j = 0; j < n; j++) {
            double a = row[2 * j];
            if (a != 0.0) {
                double term = a * xd[j];
                sum += term;
                size += fabs(term);
            }
        }
        if (!(fabs(sum) <= 8 * DBL_EPSILON * size)) return false;
    }
    return true;
}

/* Rounding may only excuse a correction this small. */
#define ROUNDING_STEP 1e-6

/* A chain of high gain turns the last digit of its input into nanovolts at its output. The corrections then
   stop shrinking and go nowhere: five in a row, each small, none under a quarter of the first, and all of them
   together no further than two of it. A slow approach adds up to more than that. */
typedef struct { Vector *from; double first; int count; } Dither;

/* The largest change between two answers, where a large value may change by more */
static double change_of(const Vector *x, const Vector *from) {
    double most = 0;
    for (int i = 0; i < x->size; i++) most = larger(most, fabs(x->data[i] - from->data[i]) / (1 + 5 * fabs(x->data[i])));
    return most;
}

static bool only_dither(Dither *d, const Vector *x, const Vector *last) {
    double step = change_of(x, last);
    if (!(step < ROUNDING_STEP) || !d->from || step < .25 * d->first) {
        vector_free(d->from);
        d->from = step < ROUNDING_STEP ? vector_clone((Vector *)x) : NULL;
        d->first = step;
        d->count = 0;
        return false;
    }
    if (++d->count < 5) return false;
    if (change_of(x, d->from) <= 2 * d->first) return true;
    d->count = 0;
    vector_free(d->from);
    d->from = NULL;
    return false;
}

// Forward declarations
static void simulation_clamp_opamps(Simulation *sim, double dt);

/* A step may leave an error of half a percent of what a net carries. A net that swings passes through zero, so what counts
   is its peak. The peak fades on the time scale at which it happened (PEAK_STEPS of its own step length), so a damped
   ringing tail is not chased after its amplitude has fallen away, while a quiet pause spanning many time constants forgets
   an earlier large pulse in a handful of long steps. Below a billionth of the most a net or any net ever carried, nothing
   is followed: a ring would otherwise be stepped until it is lost in rounding. */
static void fade_share(Simulation *sim, int h, const void *with) {
    const double dt = *(const double *)with;
    int from, to;
    even_share(sim, sim->solution->size, h, &from, &to);
    for (int i = from; i < to; i++) {
        double now = fabs(sim->solution->data[i]);
        fade_peak(sim, &sim->peak->data[i], &sim->peak_tau->data[i], now, dt);
        sim->most->data[i] = larger(sim->most->data[i], now);
    }
}

static void remember_peaks(Simulation *sim, double dt) {
    const Vector *x = sim->solution;
    if (!x || x->size <= 0) return;
    if (!sim->peak || sim->peak->size != x->size) {
        vector_free(sim->peak);
        vector_free(sim->peak_tau);
        vector_free(sim->most);
        sim->peak = vector_create(x->size);
        sim->peak_tau = vector_create(x->size);
        sim->most = vector_create(x->size);
        sim->top = 0;
    }
    if (!sim->peak || !sim->peak_tau || !sim->most) return;
    bool multi = sim->num_islands > 1 && sim->row_island_size == x->size;
    share_out(sim, fade_share, &dt);
    for (int i = 0; i < x->size; i++) {
        double now = fabs(x->data[i]);
        if (i < sim->circuit->num_matrix_nodes) {
            sim->top = larger(sim->top, now);
            if (multi) {
                int g = sim->row_island[i];
                sim->island_top[g] = larger(sim->island_top[g], now);
            }
        }
    }
}

static void forget_peaks(Simulation *sim) {
    vector_free(sim->peak);
    vector_free(sim->peak_tau);
    vector_free(sim->most);
    sim->peak = sim->peak_tau = sim->most = NULL;
    sim->top = 0;
    memset(sim->solved_to, 0, sizeof sim->solved_to);
    if (sim->num_islands > 1 && sim->island_top && sim->island_solved_to) {
        memset(sim->island_top, 0, (size_t)sim->num_islands * sizeof(double));
        memset(sim->island_solved_to, 0, (size_t)sim->num_islands * 4 * sizeof(double));
    }
}

/* Nothing that came before counts any more. */
static void forget_steps(Simulation *sim) {
    if (sim->older_solution) vector_free(sim->older_solution);
    sim->older_solution = NULL;
    sim->smooth_steps = 0;
}

Simulation *simulation_create(Circuit *circuit) {
    Simulation *sim = calloc(1, sizeof(Simulation));
    if (!sim) return NULL;

    sim->circuit = circuit;
    sim->cores = sim->shares = sim->hands = 1;
    sim->hand = calloc(CREW_SHARES + 1, sizeof *sim->hand);
    if (!sim->hand) {
        free(sim);
        return NULL;
    }
    sim->state = SIM_STOPPED;
    sim->time = 0;
    sim->time_step = DEFAULT_TIME_STEP;
    sim->history_target_span = 0.1;  // until the scope says otherwise
    sim->speed = 1.0;

    sim->adaptive_enabled = circuit && circuit->adaptive_capture;
    sim->dt_target = DEFAULT_TIME_STEP;
    sim->dt_actual = DEFAULT_TIME_STEP;
    sim->error_estimate = 0.0;
    sim->step_rejections = 0;
    sim->total_step_rejections = 0;
    sim->adaptive_factor = 1.0;
    sim->min_accepted_dt = INFINITY;

    return sim;
}


/* ---- the programmable block ------------------------------------------------------------ */

/* Compiled sketches are cached against the source text, so editing the code recompiles and
   nothing else does. A hash rather than a full compare only because it runs every step. */
static unsigned long mcu_hash(const char *s) {
    unsigned long h = 5381;
    while (*s) h = h * 33u + (unsigned char)*s++;
    return h;
}


/* Throw away compiled sketches for blocks that are no longer on the sheet.

   The cache has a fixed number of slots and is keyed by component id. Component ids climb for
   the life of a session and the Simulation is created once and reset per circuit, so without
   this every block a session ever saw held a slot for ever: twelve blocks filled eight slots and
   the next one got no program at all - pins left as inputs, code never run, and its panel still
   reporting that it had compiled, because that flag was set in a previous life.

   Same shape as the node ids that stopped the gallery drawing wires. A bounded resource, growth
   that never unwinds, and a failure that says nothing. */
static void mcu_forget_absent(Simulation *sim) {
    int kept = 0;
    for (int i = 0; i < sim->mcu_count; i++) {
        bool still_here = false;
        for (int k = 0; k < sim->num_parts && !still_here; k++) {
            Component *c = sim->parts[k].part;
            if (c && c->type == COMP_MCU && c->id == sim->mcu[i].comp_id) still_here = true;
        }
        if (still_here) {
            if (kept != i) sim->mcu[kept] = sim->mcu[i];
            kept++;
        } else {
            sketch_free((Sketch *)sim->mcu[i].sketch);
            sim->mcu[i].sketch = NULL;
        }
    }
    sim->mcu_count = kept;
}

static Sketch *mcu_program(Simulation *sim, Component *comp) {
    unsigned long h = mcu_hash(comp->props.mcu.source);
    for (int i = 0; i < sim->mcu_count; i++) {
        if (sim->mcu[i].comp_id != comp->id) continue;
        if (sim->mcu[i].src_hash == h) return (Sketch *)sim->mcu[i].sketch;
        sketch_free((Sketch *)sim->mcu[i].sketch);          /* the code was edited */
        sim->mcu[i].sketch = NULL;
        char err[96] = "";
        Sketch *sk = sketch_compile(comp->props.mcu.source, err, sizeof err);
        sim->mcu[i].sketch = sk;
        sim->mcu[i].src_hash = h;
        comp->props.mcu.compiled = (sk != NULL);
        snprintf(comp->props.mcu.status, sizeof comp->props.mcu.status, "%s", sk ? "" : err);
        if (sk) sketch_set_vcc(sk, comp->props.mcu.vcc);
        return sk;
    }
    if (sim->mcu_count >= MCU_MAX_BLOCKS) {
        mcu_forget_absent(sim);                    /* blocks that have gone give their slots back */
        if (sim->mcu_count >= MCU_MAX_BLOCKS) return NULL;   /* genuinely that many on one sheet */
    }
    char err[96] = "";
    Sketch *sk = sketch_compile(comp->props.mcu.source, err, sizeof err);
    sim->mcu[sim->mcu_count].comp_id = comp->id;
    sim->mcu[sim->mcu_count].sketch = sk;
    sim->mcu[sim->mcu_count].src_hash = h;
    sim->mcu_count++;
    comp->props.mcu.compiled = (sk != NULL);
    snprintf(comp->props.mcu.status, sizeof comp->props.mcu.status, "%s", sk ? "" : err);
    if (sk) sketch_set_vcc(sk, comp->props.mcu.vcc);
    return sk;
}

/* Terminal k of the block is Arduino pin number this. D2..D13 then A0, A1 - which are 14 and 15
   to the language, exactly as they are on the board. */
static int mcu_pin_number(int terminal) {
    if (terminal < 0 || terminal >= MCU_GND_PIN) return -1;
    return (terminal < 12) ? terminal + 2 : SKETCH_A0 + (terminal - 12);
}

/* Run every block forward to the time just reached, and leave each pin at the level it is
   driving. Called once per ACCEPTED step and never from inside Newton: a sketch must see a step
   once, and Newton stamps the same step many times over. */
static void mcu_advance(Simulation *sim, double t) {
    Circuit *circuit = sim->circuit;
    for (int i = 0; i < sim->num_parts; i++) {
        Component *comp = sim->parts[i].part;
        if (!comp || comp->type != COMP_MCU) continue;
        Sketch *sk = mcu_program(sim, comp);
        if (!sk) {
            for (int k = 0; k < MCU_GND_PIN; k++) {
                comp->props.mcu.pin_drive[k] = 0;
                comp->props.mcu.pin_level[k] = 0;
            }
            continue;
        }
        /* What the pins are sitting at, measured against the block's own ground pin - a block
           wired to a rail that is not zero still reads its inputs correctly. */
        int gnd = circuit->node_map[comp->node_ids[MCU_GND_PIN]];
        double vg = (gnd > 0 && sim->solution) ? vector_get(sim->solution, gnd - 1) : 0.0;
        for (int k = 0; k < MCU_GND_PIN; k++) {
            int pn = mcu_pin_number(k);
            int m = circuit->node_map[comp->node_ids[k]];
            double v = (m > 0 && sim->solution) ? vector_get(sim->solution, m - 1) : 0.0;
            sketch_set_pin_voltage(sk, pn, v - vg);
        }
        sketch_set_vcc(sk, comp->props.mcu.vcc);
        sketch_advance(sk, t);

        const char *rt = sketch_error(sk);
        if (rt) snprintf(comp->props.mcu.status, sizeof comp->props.mcu.status, "%s", rt);
        else {
            /* A delay finer than one solver step cannot mean what it says: it expires inside a
               step and the pin toggles once per step instead. Say so rather than round it away
               in silence, which is the same principle as the time-step warnings elsewhere - a
               number that is quietly wrong is worse than one that is loudly approximate. */
            double fine = sketch_shortest_delay(sk);
            double dt = sim->time_step > 0 ? sim->time_step : 0;
            if (fine > 0 && dt > 0 && fine < dt) {
                snprintf(comp->props.mcu.status, sizeof comp->props.mcu.status,
                         "delay of %.3g s is finer than the %.3g s step - it lasts one step",
                         fine, dt);
            } else {
                const char *pr = sketch_last_print(sk);
                if (pr) snprintf(comp->props.mcu.status, sizeof comp->props.mcu.status, "%s", pr);
            }
        }

        for (int k = 0; k < MCU_GND_PIN; k++) {
            int pn = mcu_pin_number(k);
            SketchPinMode mode = sketch_pin_mode(sk, pn);
            if (rt) { comp->props.mcu.pin_drive[k] = 0; comp->props.mcu.pin_level[k] = 0; continue; }
            if (mode == SKETCH_PIN_OUTPUT) {
                double duty = sketch_pin_duty(sk, pn);
                comp->props.mcu.pin_drive[k] = 1;
                if (sketch_pin_is_pwm(sk, pn) && comp->props.mcu.pwm_hz > 0) {
                    /* analogWrite is a square wave, not a level. Showing the average would draw
                       a straight line where the scope should show the switching that an RC or a
                       motor winding is actually averaging - and it is the switching that makes
                       a PWM circuit behave the way it does. */
                    double period = 1.0 / comp->props.mcu.pwm_hz;
                    double phase = (t / period) - floor(t / period);
                    comp->props.mcu.pin_level[k] = (phase < duty) ? 1.0 : 0.0;
                } else {
                    comp->props.mcu.pin_level[k] = duty;
                }
            } else {
                comp->props.mcu.pin_drive[k] = (mode == SKETCH_PIN_INPUT_PULLUP) ? 2 : 0;
                comp->props.mcu.pin_level[k] = 0;
            }
        }
    }
}

void simulation_clear_preview(Simulation *sim) {
    free(sim->preview);
    free(sim->preview_range);
    sim->preview = NULL;
    sim->preview_range = NULL;
    sim->preview_steps = sim->preview_probes = 0;
    sim->preview_coarse = false;
}

double *simulation_preview_channel(const Simulation *sim, int probe) {
    if (!sim || !sim->preview || probe < 0 || probe >= sim->preview_probes ||
        !sim->circuit || sim->circuit->num_probes != sim->preview_probes) return NULL;
    return sim->preview + (probe + 1) * sim->preview_steps;
}

const ProbeRange *simulation_preview_range(const Simulation *sim, int probe) {
    return simulation_preview_channel(sim, probe) && sim->preview_range ? sim->preview_range + probe * sim->preview_steps : NULL;
}

void simulation_free(Simulation *sim) {
    if (!sim) return;
    simulation_clear_preview(sim);
    free_hands(sim);

    if (sim->solution) {
        vector_free(sim->solution);
    }
    if (sim->prev_solution) {
        vector_free(sim->prev_solution);
    }
    if (sim->prev_step_solution) vector_free(sim->prev_step_solution);
    forget_steps(sim);
    forget_peaks(sim);
    if (sim->last_linearization) vector_free(sim->last_linearization);
    if (sim->last_matrix) matrix_free(sim->last_matrix);
    for (int i = 0; i < sim->spare_vec_count; i++) vector_free(sim->spare_vec[i]);
    if (sim->readc_A) matrix_free(sim->readc_A);
    if (sim->readc_b) vector_free(sim->readc_b);
    free(sim->dense_lu);
    free(sim->parts);
    free(sim->stamp_idx);
    free(sim->timed_idx);
    free(sim->kept);
    free(sim->notes.note);
    free(sim->tape_now.note);
    free(sim->sums.from);
    free(sim->sums.share);
    free(sim->sums.share_of);
    free(sim->sums.touched);
    free(sim->sums.is_touched);
    free(sim->sums.right);
    free(sim->read_row);
    free(sim->leak_row);
    free(sim->kept_x);
    free(sim->storage_idx);
    free(sim->snap_idx);
    free(sim->heat_idx);
    free(sim->switch_idx);
    free(sim->hidden_err_idx);
    free(sim->relax);
    free(sim->relax_idx);
    free(sim->row_island);
    free(sim->island_rows);
    free(sim->island_top);
    free(sim->island_solved_to);
    free(sim->island_work);
    free(sim->cells.reads);
    free(sim->cells.out);
    free(sim->cells.inputs);
    free(sim->cells.mark);
    free(sim->cells.diag);
    free(sim->cells.rhs);
    for (int i = 0; i < sim->mcu_count; i++) sketch_free((Sketch *)sim->mcu[i].sketch);

    free(sim);
}

void simulation_start(Simulation *sim) {
    if (sim && sim->circuit && !sim->adaptive_override) sim->adaptive_enabled = sim->circuit->adaptive_capture;
    if (sim) { sim->retune_countdown = 600; sim->retune_done = 0; sim->retune_looks = 0; }
    if (sim) {
        sim->state = SIM_RUNNING;
    }
}

void simulation_pause(Simulation *sim) {
    if (sim) {
        sim->state = SIM_PAUSED;
    }
}

void simulation_stop(Simulation *sim) {
    if (sim) {
        sim->state = SIM_STOPPED;
    }
}

/* Everything a part remembers of a run, forgotten (fuses, capacitors, etc.) */
static void rest(Component *comp) {
    // Clear memory before the next operating point reads it. Clearing it
    // after DC lets the previous run choose the new initial conditions.
    memset(comp->terminal_current, 0, sizeof comp->terminal_current);
    comp->flow = (FlowState){0};
    comp->thermal.temperature = comp->thermal.ambient_temperature;
    comp->thermal.power_dissipated = comp->thermal.mean_power = comp->thermal.damage = 0.0;
    comp->thermal.failure_time = -1.0;
    comp->thermal.failed = comp->thermal.smoke_active = false;
    comp->thermal.num_smoke = 0;
    comp->sweep_phase = 0.0;
    comp->trap_i_prev = comp->trap_i_solve = 0.0;
    comp->storage = (StorageRule){ .known = 1 };
    if (comp->type == COMP_VA) memset(comp->held, 0, sizeof comp->held);
    comp->cap_vc = comp->cap_vc_solve = 0.0;
    comp->history = comp->history_solve = (DeviceHistory){0};
    comp->tline_ic_prev[0] = comp->tline_ic_prev[1] = 0.0;
    comp->sat_last_rail = comp->sat_flips = comp->sat_left = comp->sat_left_at = comp->slew_latch = comp->slew_tried = 0;
    comp->varactor_cap = 0;
    comp->mos_vds_lin = comp->mos_body_lin = comp->bjt_vbe_lin = comp->bjt_vbc_lin = 0.0;
    comp->driver_be_lin = comp->driver_bc_lin = 0;
    component_switch_move(comp, SWITCH_OFF);
    switch (comp->type) {
        case COMP_LED:
            comp->props.led.current = 0.0;
            break;
        case COMP_RESISTOR:
            comp->props.resistor.power_dissipated = 0.0;
            break;
        case COMP_AMMETER:
            comp->props.ammeter.reading = 0.0;
            comp->props.ammeter.integral = comp->props.ammeter.elapsed = comp->props.ammeter.mean = 0.0;
            comp->props.ammeter.has_mean = false;
            break;
        case COMP_VOLTMETER: case COMP_WATTMETER:
            comp->props.voltmeter.reading = 0.0;
            break;
        case COMP_SUBCIRCUIT:
            subcircuit_release_instance(comp);
            break;
        case COMP_MCU:
            memset(comp->props.mcu.pin_drive, 0, sizeof comp->props.mcu.pin_drive);
            memset(comp->props.mcu.pin_level, 0, sizeof comp->props.mcu.pin_level);
            break;
        case COMP_DELAY_LINE:
            comp->props.delay_line.head = comp->props.delay_line.count = 0;
            comp->props.delay_line.quiet[0] = comp->props.delay_line.quiet[1] = comp->props.delay_line.bias;
            break;
        case COMP_555_TIMER:
            comp->props.timer_555.output = false;
            break;
        case COMP_SCR:
        case COMP_TRIAC:
        case COMP_DIAC:
            component_thyristor_reset(comp);
            break;
        case COMP_FUSE:
            // Reset fuse to intact state
            comp->props.fuse.blown = false;
            comp->props.fuse.i2t_accumulated = 0.0;
            comp->props.fuse.current = 0.0;
            comp->props.fuse.blow_time = -1.0;
            break;

        case COMP_INDUCTOR:
            // Reset inductor current
            comp->props.inductor.current = 0.0;
            break;

        /* The relay's coil current and the motor's rotor are advanced once per accepted
           step now, and the stamps only read them - so these fields ARE the initial
           condition of the next run. Before that change the relay recomputed i_coil from
           the node voltages on every stamp and the motor drove omega to its steady state
           within one step, so a stale value corrected itself. Without this, Reset
           restarts a motor at full speed with its relay already pulled in. */
        case COMP_RELAY:
            comp->props.relay.i_coil = 0.0;
            comp->props.relay.energized = false;
            break;

        case COMP_DC_MOTOR:
            comp->props.dc_motor.omega = 0.0;
            comp->props.dc_motor.current = 0.0;
            comp->props.dc_motor.v_bemf = 0.0;
            break;

        case COMP_BATTERY:
            // A charging demo may intentionally start with a partly depleted pack.
            comp->props.battery.charge_state = 1.0 - CLAMP(comp->props.battery.initial_depth, 0.0, 1.0);
            comp->props.battery.charge_coulombs = comp->props.battery.capacity_mah * 3.6 *
                                                 comp->props.battery.charge_state;
            comp->props.battery.current_draw = 0.0;
            comp->props.battery.sag_v[0] = comp->props.battery.sag_v[1] = 0;
            comp->props.battery.discharged = false;
            break;

        case COMP_7SEG_DISPLAY: case COMP_14SEG_DISPLAY: {
            SegmentLeds s;
            component_segments(comp, &s);
            memset(s.amps, 0, (size_t)s.leds * sizeof *s.amps);
            if (comp->type == COMP_7SEG_DISPLAY) comp->props.seven_seg.segments = 0;
            break;
        }
        case COMP_HEX_DISPLAY: case COMP_BCD_DISPLAY: comp->props.digit_display.segments = 0; break;

        case COMP_LED_ARRAY:
            // Reset LED Array - repair all burned out segments
            for (int seg = 0; seg < 8; seg++) {
                comp->props.led_array.failed[seg] = false;
                comp->props.led_array.currents[seg] = 0.0;
            }
            break;

        default:
            break;
    }
}

void simulation_reset(Simulation *sim) {
    if (!sim) return;
    simulation_clear_preview(sim);

    sim->state = SIM_STOPPED;
    sim->time = 0;

    if (sim->solution) {
        vector_free(sim->solution);
        sim->solution = NULL;
    }
    if (sim->prev_solution) {
        vector_free(sim->prev_solution);
        sim->prev_solution = NULL;
        if (sim->prev_step_solution) vector_free(sim->prev_step_solution);
        sim->prev_step_solution = NULL;
        if (sim->last_linearization) vector_free(sim->last_linearization);
        sim->last_linearization = NULL;
    }
    sim->integration_steps = sim->accuracy_limited_steps = 0;
    sim->min_accepted_dt = INFINITY;

    simulation_clear_history(sim);
    sim->history_decimate_counter = 0;
    sim->history_decimate_factor = 0;  // 0 means "not yet calculated" - will be set when dt is valid
    sim->has_error = false;
    sim->error_msg[0] = '\0';

    sim->has_short_circuit = sim->has_open_circuit = false;
    sim->short_circuit_count = sim->open_circuit_count = 0;
    sim->iteration_count = 0;
    sim->converged = false;
    sim->unconverged_steps = 0;
    sim->stuck = false;

    // Reset adaptive time-stepping state
    forget_steps(sim);
    forget_peaks(sim);
    sim->last_step_dt = 0;
    sim->swing = (Swing){0};
    sim->restart_storage = sim->mid_sample = sim->settle_switches = sim->settle_corner = false;
    sim->switch_by = sim->jump_by = sim->events_from = sim->events = 0;
    sim->jump_taken = false;
    sim->after_jump_dt = 0;
    sim->last_event = -INFINITY;
    sim->before_last_dt = 0;
    sim->dt_actual = sim->time_step;
    sim->dt_target = sim->time_step;
    sim->error_estimate = 0.0;
    sim->step_rejections = 0;
    sim->total_step_rejections = 0;
    sim->adaptive_factor = 1.0;

    // Rewind the compiled sketches as well as the pins they drive.
    for (int i = 0; i < sim->mcu_count; i++) sketch_reset((Sketch *)sim->mcu[i].sketch);

    // Reset node voltages and component state
    if (sim->circuit) {
        for (int i = 0; i < sim->circuit->num_wires; i++) {
            sim->circuit->wires[i].current = 0.0;
            sim->circuit->wires[i].flow = (FlowState){0};
        }
        for (int i = 0; i < sim->circuit->num_nodes; i++) {
            sim->circuit->nodes[i].voltage = 0;
        }
        for (int i = 0; i < sim->circuit->num_probes; i++) {
            sim->circuit->probes[i].voltage = 0;
        }

        for (int i = 0; i < sim->circuit->num_components; i++)
            if (sim->circuit->components[i]) rest(sim->circuit->components[i]);
    }
    sim->num_parts = sim->num_stamp = sim->num_storage = sim->num_snap = sim->num_heat = 0;
    sim->num_switch = sim->num_hidden_err = 0;
    sim->num_islands = sim->row_island_size = 0;
    sim->caps = 0;
    sim->linear_step = false;
    sim->parts_held = false;
    if (sim->dense_lu) sim->dense_lu->valid = false;
}

static void simulation_set_error(Simulation *sim, const char *msg) {
    if (sim) {
        strncpy(sim->error_msg, msg, sizeof(sim->error_msg) - 1);
        sim->error_msg[sizeof(sim->error_msg) - 1] = '\0';
        sim->has_error = true;
    }
}

// NOTE: The BFS function nodes_connected_via_wires was removed because it caused
// false positives in short circuit detection for parallel resistor circuits.
// The union-find based node_map check is sufficient and more accurate.

// Detect short circuits: voltage sources with both terminals at same node
// Returns true if a short circuit was detected
static bool simulation_detect_short_circuit(Simulation *sim) {
    if (!sim || !sim->circuit) return false;

    Circuit *circuit = sim->circuit;
    sim->has_short_circuit = false;
    sim->short_circuit_count = 0;

    for (int i = 0; i < sim->num_parts; i++) {
        Component *comp = sim->parts[i].part;
        if (!comp) continue;

        // Check voltage sources (DC, AC, battery) for shorted terminals
        bool is_voltage_source = (comp->type == COMP_DC_VOLTAGE ||
                                   comp->type == COMP_AC_VOLTAGE ||
                                   comp->type == COMP_BATTERY);

        if (is_voltage_source && comp->num_terminals >= 2) {
            int n0 = comp->node_ids[0];
            int n1 = comp->node_ids[1];
            bool is_shorted = false;

            // Method 1: Check if both terminals map to the same node via node_map
            if (n0 >= 0 && n1 >= 0 && n0 < MAX_NODES && n1 < MAX_NODES) {
                int mapped0 = circuit->node_map[n0];
                int mapped1 = circuit->node_map[n1];

                // Short circuit if both terminals at same node (including both at ground)
                if (mapped0 == mapped1) {
                    is_shorted = true;
                }
            }

            // Note: Method 2 (BFS through wires) was removed because it caused false positives
            // for valid parallel resistor circuits. The node_map check above should be sufficient
            // since it uses union-find which properly handles transitive wire connections.

            if (is_shorted) {
                // Short circuit detected!
                sim->has_short_circuit = true;
                if (sim->short_circuit_count < 8) {
                    sim->short_circuit_comp_ids[sim->short_circuit_count++] = sim->parts[i].face->id;
                }
            }
        }
    }

    return sim->has_short_circuit;
}

// Detect open circuit current sources by checking for excessive node voltages
// An open current source has no path for current, causing voltage to go to infinity
static bool simulation_detect_open_current_source(Simulation *sim, Vector *solution, bool transient) {
    if (!sim || !sim->circuit) return false;

    Circuit *circuit = sim->circuit;
    sim->has_open_circuit = false;
    sim->open_circuit_count = 0;
    const double OPEN_VOLTAGE_THRESHOLD = 1e6;  // Only probe Thevenin load path past 1 MV
    Vector *tr_probe = NULL;
    bool tr_probed = false;

    // Check all nodes for excessive voltage
    bool above = false;
    for (int i = 0; i < solution->size; i++) above |= fabs(solution->data[i]) > OPEN_VOLTAGE_THRESHOLD;
    for (int i = 0; above && i < circuit->num_nodes; i++) {
        Node *node = &circuit->nodes[i];
        if (node->id <= 0 || node->id >= MAX_NODES) continue;

        int row = circuit->node_map[node->id] - 1;
        if (row < 0 || row >= (int)solution->size) continue;
        if (fabs(vector_get(solution, row)) > OPEN_VOLTAGE_THRESHOLD) {
            /* A high voltage across a real high-value load (e.g. 1 mA into 2 Gohm = 2 MV) is valid;
               only flag when the node has no conducting return path other than GMIN (~330 Gohm). */
            bool floating = true;
            if (!transient && sim->dc_converged && row + 1 < MAX_NODES) {
                floating = sim->dc_weak[row + 1] != 0;
            } else if (transient && sim->last_matrix) {
                if (!tr_probed) {
                    tr_probed = true;
                    int msz = sim->last_matrix->rows, nn = circuit->num_matrix_nodes;
                    Vector *rhs = vector_create(msz);
                    if (rhs) {
                        for (int r = 0; r < nn && r < msz; r++) vector_set(rhs, r, GMIN * 1.0);
                        tr_probe = linear_solve(sim->last_matrix, rhs);
                        vector_free(rhs);
                    }
                }
                if (tr_probe && row < tr_probe->size)
                    floating = !(fabs(vector_get(tr_probe, row)) < 0.05);
            }
            if (!floating) continue;
            // Excessive voltage - find current sources connected to this node
            for (int j = 0; j < sim->num_parts; j++) {
                Component *comp = sim->parts[j].part;
                if (!comp) continue;

                /* Now that dc_weak / tr_probe confirms the node has no conducting return path
                   other than GMIN (~50 Gohm+), check ideal current sources in both DC and
                   transient so a resistor burning out under load is caught cleanly instead of
                   running away past 1e15 V, while legitimate loaded HV sources keep solving.
                   An AC current source behind an opened grid breaker (e.g. an inverter trip)
                   stays allowed below 1e15 V in transient so the rest of the grid keeps running. */
                bool is_controlled_cur = comp->type == COMP_VCCS || comp->type == COMP_CCCS;
                bool is_current_source = comp->type == COMP_PULSE_CURRENT ||
                                         comp->type == COMP_DC_CURRENT ||
                                         comp->type == COMP_EXPR_CURRENT ||
                                         (comp->type == COMP_AC_CURRENT &&
                                          (!transient || fabs(vector_get(solution, row)) > 1e15)) ||
                                         is_controlled_cur;

                if (is_current_source && comp->num_terminals >= (is_controlled_cur ? 4 : 2)) {
                    // Check if this current source's output pins are connected to the high-voltage node
                    int n0 = comp->node_ids[is_controlled_cur ? 2 : 0];
                    int n1 = comp->node_ids[is_controlled_cur ? 3 : 1];

                    if (n0 == node->id || n1 == node->id) {
                        // Open circuit current source detected!
                        sim->has_open_circuit = true;
                        if (sim->open_circuit_count < 8) {
                            // Check if not already added
                            bool already_added = false;
                            for (int k = 0; k < sim->open_circuit_count; k++) {
                                if (sim->open_circuit_comp_ids[k] == sim->parts[j].face->id) {
                                    already_added = true;
                                    break;
                                }
                            }
                            if (!already_added) {
                                sim->open_circuit_comp_ids[sim->open_circuit_count++] = sim->parts[j].face->id;
                            }
                        }
                    }
                }
            }
        }
    }

    if (tr_probe) vector_free(tr_probe);
    return sim->has_open_circuit;
}

// Detect excessive current indicating a short circuit (e.g., no resistance in path)
// Check ammeter readings after simulation converges - current > 100A indicates short
// Also identify voltage sources connected to high-current ammeters
static bool simulation_detect_excessive_current(Simulation *sim) {
    if (!sim || !sim->circuit) return false;

    Circuit *circuit = sim->circuit;
    const double SHORT_CURRENT_THRESHOLD = 100.0;  // 100A threshold for short detection

    // First pass: find ammeters with excessive current
    for (int i = 0; i < circuit->num_components; i++) {
        Component *comp = circuit->components[i];
        if (!comp) continue;

        if (comp->type == COMP_AMMETER) {
            double current = fabs(comp->props.ammeter.reading);

            if (current > SHORT_CURRENT_THRESHOLD) {
                // Excessive current detected - this is a short circuit
                sim->has_short_circuit = true;

                // Add the ammeter to the short circuit list
                if (sim->short_circuit_count < 8) {
                    sim->short_circuit_comp_ids[sim->short_circuit_count++] = comp->id;
                }

                // Find voltage sources in the circuit and add them too
                // (they're the source of the excessive current)
                for (int j = 0; j < circuit->num_components; j++) {
                    Component *src = circuit->components[j];
                    if (!src) continue;

                    bool is_voltage_source = (src->type == COMP_DC_VOLTAGE ||
                                               src->type == COMP_AC_VOLTAGE ||
                                               src->type == COMP_BATTERY);

                    if (is_voltage_source && sim->short_circuit_count < 8) {
                        // Check if this source isn't already in the list
                        bool already_added = false;
                        for (int k = 0; k < sim->short_circuit_count; k++) {
                            if (sim->short_circuit_comp_ids[k] == src->id) {
                                already_added = true;
                                break;
                            }
                        }
                        if (!already_added) {
                            sim->short_circuit_comp_ids[sim->short_circuit_count++] = src->id;
                        }
                    }
                }
            }
        }
    }

    return sim->has_short_circuit;
}

/* A floating DAC plate has a conserved charge, not a DC leakage path.
   Only when requested, set sum(C * (Vplate - Vother)) = 0 on the isolated
   plate row. Do not load the driven bottom plates. Recheck connectivity
   on every solve so editing the circuit can remove the constraint. */
/* The row of a net in the solution, counted from 1, 0 for ground, -1 if there is no such net. A Label or
   a test point standing on a wire names it too. Inside a block its own nets come first. */
static int net_row(const Simulation *sim, const Component *block, const char *name) {
    const Circuit *c = sim->circuit;
    const SubCircuitDef *def = block ? subcircuit_find_def(block->props.subcircuit.def_id) : NULL;
    for (int k = 1; def && k < def->num_nets; k++) {
        if (_stricmp(def->net_names[k], name)) continue;
        for (int i = 0; i < def->num_pins && i < block->num_terminals; i++)
            if (def->pins[i].internal_node_id == k) return block->node_ids[i] > 0 ? c->node_map[block->node_ids[i]] : 0;
        const Component *drawn = def->component_data, *part = block->props.subcircuit.inst_data;
        for (int i = 0; i < block->props.subcircuit.inst_count; i++)
            for (int t = 0; t < drawn[i].num_terminals && t < MAX_TERMINALS; t++)
                if (drawn[i].node_ids[t] == k) return c->node_map[part[i].node_ids[t]];
    }
    for (int i = 0; !block && i < c->num_nodes; i++)
        if (c->nodes[i].name[0] && !_stricmp(c->nodes[i].name, name)) return c->node_map[c->nodes[i].id];
    for (int i = 0; i < sim->num_parts; i++) {
        const Component *p = sim->parts[i].part;
        if (sim->parts[i].block != block) continue;
        const char *called = p->type == COMP_LABEL ? p->props.text.text : p->type == COMP_TEST_POINT ? p->label : "";
        if (called[0] && !_stricmp(called, name)) return c->node_map[p->node_ids[0]];
    }
    if (block) return net_row(sim, NULL, name);
    return !strcmp(name, "0") || !_stricmp(name, "gnd") ? 0 : -1;
}

/* The row that holds the current through a part, from its first terminal to its second. */
static int branch_row(const Simulation *sim, const Component *block, const char *name) {
    for (int i = 0; i < sim->num_parts; i++) {
        const Component *p = sim->parts[i].part;
        if (sim->parts[i].block != block || _stricmp(p->label, name)) continue;
        switch (p->type) {
            case COMP_DC_VOLTAGE: case COMP_AC_VOLTAGE: case COMP_ARB_SOURCE: case COMP_SQUARE_WAVE:
            case COMP_TRIANGLE_WAVE: case COMP_SAWTOOTH_WAVE: case COMP_NOISE_SOURCE: case COMP_CLOCK:
            case COMP_VADC_SOURCE: case COMP_AM_SOURCE: case COMP_FM_SOURCE: case COMP_BATTERY:
            case COMP_PULSE_SOURCE: case COMP_PWM_SOURCE: case COMP_PWL_SOURCE: case COMP_EXPR_SOURCE:
            case COMP_INDUCTOR:
                return sim->circuit->num_matrix_nodes + p->voltage_var_idx + 1;
            default: return -1;
        }
    }
    return block ? branch_row(sim, NULL, name) : -1;
}

/* Say where the equations contradict each other: `row` counts from 1. */
static void say_blocked(Simulation *sim, int row) {
    const Circuit *c = sim->circuit;
    char why[200];
    snprintf(why, sizeof why, "Matrix solver failed");
    for (int i = 0; row > 0 && i < c->num_nodes; i++)
        if (c->node_map[c->nodes[i].id] == row && c->nodes[i].name[0])
            snprintf(why, sizeof why, "The equations have no solution at net %s", c->nodes[i].name);
    for (int i = 0; row > c->num_matrix_nodes && i < sim->num_parts; i++) {
        const Component *p = sim->parts[i].part, *block = sim->parts[i].block;
        int first = c->num_matrix_nodes + p->voltage_var_idx + 1, count = component_aux_count(p);
        if (count > 0 && row >= first && row < first + count)
            snprintf(why, sizeof why, "The equations have no solution for the current through %s%s%s", p->label,
                     block ? " in " : "", block ? block->label : "");
    }
    simulation_set_error(sim, why);
}

/* Tell a formula source where to find what its formula reads. */
static bool connect_formula(const Simulation *sim, int i, char *why, size_t size) {
    Component *p = sim->parts[i].part;
    const Component *block = sim->parts[i].block;
    if (p->type != COMP_EXPR_SOURCE && p->type != COMP_EXPR_CURRENT) return true;
    char text[FORMULA_TEXT], reason[120];
    component_formula(p, text);
    p->formula_slot = (short)formula_slot(text);
    const char *same;
    const Formula *f = formula_in_slot(p->formula_slot, &same);
    if (!f) {
        formula_free(formula_parse(text, NULL, NULL, reason, sizeof reason));
        snprintf(why, size, "%s: %s", p->label, reason);
        return false;
    }
    const FormulaInput *in;
    int n = formula_inputs(f, &in);
    for (int k = 0; k < n; k++) {
        int a = in[k].current ? branch_row(sim, block, in[k].a) : net_row(sim, block, in[k].a);
        int b = in[k].b[0] ? net_row(sim, block, in[k].b) : 0;
        if (a < 0 || b < 0) {
            snprintf(why, size, in[k].current ? "%s: I(%s) needs a voltage source or an inductor of that name"
                                              : "%s: there is no net called %s", p->label, a < 0 ? in[k].a : in[k].b);
            return false;
        }
        p->formula_row[k][0] = (short)a;
        p->formula_row[k][1] = (short)b;
    }
    return true;
}

static void stamp_neutral_plates(const Simulation *sim, Matrix *A) {
    const Circuit *c = sim->circuit;
    /* One for each node of the matrix. Not on the stack: a sweep solves on a thread, whose stack can be small. */
    const int nodes = c->num_matrix_nodes + 1;
    double *totals = calloc((size_t)nodes, sizeof *totals);
    if (!totals) return;
    for (int i = 0; i < sim->num_parts; i++) {
        Component *p = sim->parts[i].part;
        for (int j = 0; j < p->num_terminals; j++) {
            int id = p->node_ids[j];
            if (id < 0 || id >= MAX_NODES) continue;
            int node = c->node_map[id];
            if (node <= 0 || node >= nodes || totals[node] < 0) continue;
            if (p->type == COMP_OPAMP && j < 2) continue;
            if (p->type == COMP_CAPACITOR && p->props.capacitor.neutral_plates &&
                p->props.capacitor.ideal && !p->props.capacitor.force_zero &&
                p->props.capacitor.voltage == 0 && p->props.capacitor.capacitance > 0)
                totals[node] += p->props.capacitor.capacitance;
            else
                totals[node] = -1;
        }
    }
    for (int i = 0; i < sim->num_parts; i++) {
        Component *p = sim->parts[i].part;
        if (p->type != COMP_CAPACITOR || !p->props.capacitor.neutral_plates) continue;
        for (int j = 0; j < 2; j++) {
            int a = c->node_map[p->node_ids[j]], b = c->node_map[p->node_ids[1-j]];
            if (a <= 0 || a >= nodes || totals[a] <= 0 || a == b) continue;
            double w = p->props.capacitor.capacitance / totals[a];
            matrix_add(A, a-1, a-1, w);
            if (b > 0) matrix_add(A, a-1, b-1, -w);
        }
    }
    free(totals);
}

static void reset_trial_limits(Component *c);

/* ---- The second way to an operating point ----

   Plain Newton can go round for ever when a circuit has high gain and hard limits. Then the circuit is let
   settle by itself: a capacitor on every node and an inductor in every branch, all of them discharged, and
   implicit steps that grow while they are easy and shrink when they are not. As the steps grow without bound
   the extra parts vanish, and what is left has to satisfy the same test as always. A circuit that will not
   settle is tried once more from the other end: every node tied to ground, and the ties let go bit by bit.
   Last comes a resistor across every junction, let go in the same way. A long chain of amplifiers has only one
   answer while its transistors are little more than resistors, and that one can be followed. */
typedef struct {
    Simulation *sim;
    int size, nodes, branches;
    bool neutral;
    int spent, budget;
    double bridge;      /* siemens across every junction, 0 except on that last way */
    bool falls;         /* letting go of a balance: amplifiers are held by their own voltage and run free */
    Vector *tip;        /* a balance that could not be left. It solves the circuit, but nothing holds it there. */
} Settling;
typedef enum { WAY_SETTLE, WAY_TIES, WAY_BRIDGES, WAYS } Way;

/* The rows of an amplifier: its equation, and the voltage inside it that its pole delays. Behind a limited output
   that has a row of its own. */
static bool is_amplifier(const Component *p) {
    return p->type == COMP_OPAMP || p->type == COMP_OPAMP_FLIPPED || p->type == COMP_OPAMP_REAL;
}
static int pin_row(const Circuit *c, const Component *p, int pin);
static int amplifier_drive(const Settling *w, const Component *p) {
    bool dynamic = !p->props.opamp.ideal && p->props.opamp.gain > 0 && p->props.opamp.gbw > 0;
    bool limited = dynamic && (p->props.opamp.i_source > 0 || p->props.opamp.i_sink > 0);
    return limited ? w->nodes + p->voltage_var_idx + 1 : pin_row(w->sim->circuit, p, 2);
}

/* Hold that voltage to where it was. What comes before the output resistance is the pin and the drop across it. */
static void hold_amplifiers(const Settling *w, Matrix *A, Vector *b, const Vector *was, double g) {
    for (int i = 0; i < w->sim->num_parts; i++) {
        const Component *p = w->sim->parts[i].part;
        int drive = is_amplifier(p) ? amplifier_drive(w, p) : -1, row = w->nodes + p->voltage_var_idx;
        if (drive < 0) continue;
        double pull = g * larger(1, p->props.opamp.gain), behind = matrix_get(A, row, row);
        matrix_add(A, row, drive, pull);
        matrix_add(A, row, row, pull * behind);
        if (b) vector_add(b, row, pull * (vector_get((Vector *)was, drive) + behind * vector_get((Vector *)was, row)));
    }
}

/* Hold every unknown to where it was: `g` siemens at a node, `g` ohms in a branch. The nodes inside a transistor,
   behind its resistances, come among the branches. They have conductance to themselves, which no branch has. */
static void hold_back(const Settling *w, Matrix *A, Vector *b, const Vector *was, double g) {
    bool *own = w->falls ? calloc(w->size, sizeof *own) : NULL;     /* rows that are held in another way */
    for (int i = 0; own && i < w->sim->num_parts; i++)
        if (is_amplifier(w->sim->parts[i].part) && amplifier_drive(w, w->sim->parts[i].part) >= 0)
            own[w->nodes + w->sim->parts[i].part->voltage_var_idx] = true;
    if (own) hold_amplifiers(w, A, b, was, g);
    for (int k = 0; k < w->size; k++) {
        double pull = g;
        if (own && own[k]) continue;
        if (k >= w->nodes && k < w->nodes + w->branches && !(matrix_get(A, k, k) > 0)) {
            double both = 0;                /* which way round this branch counts its current */
            for (int n = 0; n < w->nodes; n++) both += matrix_get(A, n, k) * matrix_get(A, k, n);
            pull = both > 0 ? -g : both < 0 ? g : 0;
        }
        matrix_add(A, k, k, pull);
        vector_add(b, k, pull * vector_get((Vector *)was, k));
    }
    free(own);
    /* The charge in a unijunction's bar counts in volts for milliamps, and has to follow the nodes around it. Free to
       leap, it takes the part past its peak in no time, and there is nothing on the way to hold on to. */
    for (int i = 0; i < w->sim->num_parts; i++) {
        const Component *p = w->sim->parts[i].part;
        if (p->type != COMP_UJT) continue;
        int k = w->nodes + p->voltage_var_idx + 2;
        matrix_add(A, k, k, 1e4 * g);
        vector_add(b, k, 1e4 * g * vector_get((Vector *)was, k));
    }
}

/* Nets that are told where to start are held there until time runs, as if by a strong source. */
#define START_HOLD 1e6

/* The row of the net that this part holds, or -1 */
static int start_row(const Circuit *c, const Component *p) {
    if (p->type != COMP_LABEL || !p->props.text.starts || p->start_overruled) return -1;
    int id = p->node_ids[0];
    return id > 0 && id < MAX_NODES ? c->node_map[id] - 1 : -1;
}

static void stamp_starts(const Simulation *sim, Matrix *A, Vector *b) {
    for (int i = 0; i < sim->num_parts; i++) {
        const Component *p = sim->parts[i].part;
        int row = start_row(sim->circuit, p);
        if (row < 0) continue;
        matrix_add(A, row, row, START_HOLD);
        vector_add(b, row, START_HOLD * p->props.text.start);
    }
}

/* Only an ideal source can keep a net away from its start against more than a kiloampere, and it will do the same
   once time runs. Such a start is given up, or the source would seem to deliver all that current. */
static bool starts_give_way(const Simulation *sim, const Vector *x) {
    bool any = false;
    for (int i = 0; i < sim->num_parts; i++) {
        Component *p = sim->parts[i].part;
        int row = start_row(sim->circuit, p);
        if (row < 0 || !(fabs(vector_get((Vector *)x, row) - p->props.text.start) * START_HOLD > 1e3)) continue;
        any = p->start_overruled = true;
    }
    return any;
}

/* The pins between which this part leaks when it blocks, as many pairs as it returns */
static int leaky_pins(const Component *p, int pair[2][2]) {
    int from = 0;
    switch (p->type) {
        case COMP_NPN_BJT: case COMP_PNP_BJT: case COMP_NPN_DARLINGTON: case COMP_PNP_DARLINGTON:
            pair[0][0] = pair[1][0] = 0;
            pair[0][1] = 1;
            pair[1][1] = 2;
            return 2;
        case COMP_NMOS: case COMP_PMOS:
            if (p->props.mosfet.ideal || !(p->props.mosfet.body_rs > 0)) return 0;
            from = 1;       /* not the gate */
            break;
        case COMP_MOS_BSIM3:
            if (p->props.bsim3.gate_only) return 0;
            from = 1;       /* not the gate */
            break;
        case COMP_NJFET: case COMP_PJFET:
            from = 1;       /* not the gate */
            break;
        case COMP_DIODE: case COMP_ZENER: case COMP_SCHOTTKY: case COMP_LED: case COMP_VARACTOR: case COMP_TUNNEL_DIODE:
        case COMP_PHOTODIODE:
            if (p->thermal.failed) return 0;
            break;
        case COMP_VA: return va_leaks(p, pair);
        default: return 0;
    }
    pair[0][0] = from;
    pair[0][1] = from + 1;
    return 1;
}

static int pin_row(const Circuit *c, const Component *p, int pin) {
    int id = p->node_ids[pin];
    return id > 0 && id < MAX_NODES ? c->node_map[id] - 1 : -1;
}

/* sim->sealed: held by the circuit, held by nothing but leakage, taken elsewhere by that leakage */
enum { SEAL_HELD = 1, SEAL_LEAKAGE = 2, SEAL_MOVED = 4, SEAL_PACED = 8 };

/* Reverse current grows a little with the voltage. Without that, two equal diodes that block in a row could
   divide the voltage between them in any way at all. It is for finding the place only: a junction can leak less
   than this, and what it does leak then has to decide. */
#define SHARE 1e-15

/* Every node leaks to ground through GMIN, so that one nothing else reaches has an answer. At a sealed node the
   leak only steadies Newton and carries no current. Where only leakage holds the node that would take Newton a
   volt at a time, and as time runs the node is held to where the step began instead. */
static void hold_sealed(const Simulation *sim, Vector *b, const Vector *x, const Vector *was, int node) {
    if (sim->sealed[node]) vector_add(b, node, GMIN * vector_get(sim->sealed[node] & SEAL_LEAKAGE ? was : x, node));
}

static void leak_between(Matrix *A, int one, int two, double share) {
    if (one >= 0) matrix_add(A, one, one, share);
    if (two >= 0) matrix_add(A, two, two, share);
    if (one >= 0 && two >= 0) {
        matrix_add(A, one, two, -share);
        matrix_add(A, two, one, -share);
    }
}

static void stamp_leak(const Simulation *sim, Matrix *A, Vector *b, const Vector *x, const Vector *was, int nodes,
                       double leak) {
    for (int i = 0; i < nodes; i++) {
        matrix_add(A, i, i, leak);
        if (sim->seals && x) hold_sealed(sim, b, x, was, i);
    }
    for (int k = 0; sim->seals && x && k < sim->num_parts; k++) {
        const Component *p = sim->parts[k].part;
        int pair[2][2];
        for (int j = leaky_pins(p, pair) - 1; j >= 0; j--)
            leak_between(A, pin_row(sim->circuit, p, pair[j][0]), pin_row(sim->circuit, p, pair[j][1]), sim->share);
    }
}

static void bridge(const Settling *w, Matrix *A, const Component *p, int from, int to, double g);

/* Broadcast every TX antenna into g_wireless before stamping so RX never depends on placement order. */
static void wireless_collect(const Simulation *sim, const Vector *prev_solution) {
    memset(&g_wireless, 0, sizeof g_wireless);
    if (!prev_solution) return;
    const Circuit *c = sim->circuit;
    for (int i = 0; i < sim->num_parts; i++) {
        Component *comp = sim->parts[i].part;
        if (comp->type != COMP_ANTENNA_TX) continue;
        int n0 = (comp->node_ids[0] >= 0 && comp->node_ids[0] < MAX_NODES) ? c->node_map[comp->node_ids[0]] : 0;
        int n1 = (comp->node_ids[1] >= 0 && comp->node_ids[1] < MAX_NODES) ? c->node_map[comp->node_ids[1]] : 0;
        double v1 = (n0 > 0) ? vector_get((Vector *)prev_solution, n0 - 1) : 0.0;
        double v2 = (n1 > 0) ? vector_get((Vector *)prev_solution, n1 - 1) : 0.0;
        double v_diff = (v1 - v2) * comp->props.antenna.gain;
        int ch = comp->props.antenna.channel;
        if (ch >= 0 && ch < WIRELESS_CHANNEL_COUNT) {
            g_wireless.voltage[ch] += v_diff;
            g_wireless.tx_count[ch]++;
        }
    }
}

static bool stamp_operating_point(const Settling *w, Matrix *A, Vector *b, Vector *x) {
    const Simulation *sim = w->sim;
    Circuit *c = sim->circuit;
    if (!A || !b) return false;
    wireless_collect(sim, x);
    g_junction_limited = false;
    component_run_free(w->falls);
    for (int i = 0; i < sim->num_parts; i++)
        component_stamp(sim->parts[i].part, A, b, c->node_map, w->nodes, 0, x, 1e9);
    component_run_free(false);
    for (int i = 0; w->bridge > 0 && i < sim->num_parts; i++) {
        int pair[2][2];
        for (int j = leaky_pins(sim->parts[i].part, pair) - 1; j >= 0; j--)
            bridge(w, A, sim->parts[i].part, pair[j][0], pair[j][1], w->bridge);
    }
    if (w->neutral) stamp_neutral_plates(sim, A);
    stamp_starts(sim, A, b);
    stamp_leak(sim, A, b, x, x, w->nodes, GMIN);
    return true;
}

/* Newton from *x, held to `was` by g. Returns the iterations it took, or 0. A net that only leakage holds takes up
   to `reach` corrections at a time: as many as it needs if they go on shrinking the way they did. */
static int settle_newton(Settling *w, Vector **x, const Vector *was, double g, bool fresh, int limit, double reach) {
    Simulation *sim = w->sim;
    for (int i = 0; i < sim->num_parts; i++) reset_trial_limits(sim->parts[i].part);
    component_solve_begin();
    Dither dither = {0};
    Vector *push = vector_create(w->size);      /* the correction before this one */
    Vector *pace = reach > 1 ? vector_create(w->size) : NULL, *moved = vector_create(w->size);
    double stride = 1, step = INFINITY;
    int took = 0;
    for (int iter = 1; push && moved && iter <= limit && !took; iter++) {
        component_iteration_begin(step);
        Matrix *A = matrix_for(w->sim, w->size);
        Vector *b = vector_create(w->size), *next = NULL;
        bool rounding = false;
        w->spent++;
        if (stamp_operating_point(w, A, b, fresh && iter == 1 ? NULL : *x)) {
            if (g > 0) hold_back(w, A, b, was, g);
            else rounding = iter > 1 && solved_to_rounding(A, b, *x);
            next = linear_solve(A, b);
        }
        matrix_free(A);
        vector_free(b);
        if (!next) break;
        int worst = 0;
        step = 0;
        bool close = true, sound = true;
        for (int i = 0; i < w->size; i++) {
            double v = vector_get(next, i), d = fabs(v - vector_get(*x, i));
            sound = sound && isfinite(v);
            if (d > step) step = d, worst = i;
            close = close && d < 1e-6 + 1e-6 * fabs(v);
        }
        if (newton_trace_on() && iter > limit - 4)
            fprintf(stderr, "    settling: g %.3g, iteration %d moves row %d by %.3g to %.9g%s\n", g, iter, worst, step,
                    vector_get(next, worst), g_junction_limited ? ", limited" : "");
        if (!sound) { vector_free(next); break; }
        if (!g_junction_limited && ((g > 0 || w->bridge > 0 ? close : step < (rounding ? ROUNDING_STEP : CONVERGENCE_TOL)) ||
                                    only_dither(&dither, next, *x))) took = iter;
        /* Back where it came from: go only part of the way until it stops turning round. The test above is
           always on the whole correction. */
        double now = vector_get(next, worst) - vector_get(*x, worst), then = vector_get(push, worst);
        stride = now * then < 0 && fabs(now) > .5 * fabs(then) ? larger(stride / 2, 1. / 64) : smaller(1, 1.5 * stride);
        for (int i = 0; i < w->size; i++) {
            double from = vector_get(*x, i), d = vector_get(next, i) - from, before = vector_get(push, i), go = stride;
            if (pace && i < w->nodes && sim->sealed[i] & (SEAL_LEAKAGE | SEAL_PACED) && iter > 1) {
                double had = larger(1, vector_get(pace, i)), by = vector_get(moved, i), less = before - d;
                double most = d * before < 0 ? larger(1, had / 2) : smaller(reach, 4 * had);
                go = less * by > 0 ? CLAMP(by / less, 1, most) : most;
                double max_jump = larger(10.0, 0.5 * fabs(from));
                if (go > 1 && fabs(d) > 0 && fabs(go * d) > max_jump) go = larger(1, max_jump / fabs(d));
                vector_set(pace, i, go);
            }
            vector_set(push, i, d);
            if (!took && go != 1) vector_set(next, i, from + go * d);
            vector_set(moved, i, vector_get(next, i) - from);
        }
        vector_free(*x);
        *x = next;
    }
    vector_free(push);
    vector_free(pace);
    vector_free(moved);
    vector_free(dither.from);
    return took;
}

static void bridge(const Settling *w, Matrix *A, const Component *p, int from, int to, double g) {
    int one = pin_row(w->sim->circuit, p, from), two = pin_row(w->sim->circuit, p, to);
    if (one >= 0) matrix_add(A, one, one, g);
    if (two >= 0) matrix_add(A, two, two, g);
    if (one >= 0 && two >= 0) {
        matrix_add(A, one, two, -g);
        matrix_add(A, two, one, -g);
    }
}

/* Hold only what takes time to change: the voltage of capacitors, of junctions, between gate and channel and inside
   amplifiers, and the current of inductors. Returns how many of them there are. */
static int hold_stores(const Settling *w, Matrix *A, double g) {
    int stores = 0;
    hold_amplifiers(w, A, NULL, NULL, g);
    for (int i = 0; i < w->sim->num_parts; i++) {
        const Component *p = w->sim->parts[i].part;
        int pair[2][2], pairs = leaky_pins(p, pair);
        for (int j = 0; j < pairs; j++, stores++) bridge(w, A, p, pair[j][0], pair[j][1], g);
        switch (p->type) {
            case COMP_CAPACITOR: case COMP_CAPACITOR_ELEC:
                bridge(w, A, p, 0, 1, g);
                stores++;
                break;
            case COMP_NMOS: case COMP_PMOS: case COMP_MOS_BSIM3: case COMP_NJFET: case COMP_PJFET:
                bridge(w, A, p, 0, 2, g);
                stores++;
                break;
            case COMP_VA:
                for (int k = 0; k < va_rates(p); k++) {
                    unsigned long long pins = va_charged(p, k);
                    for (int one = -1, pin = 0; pin < p->num_terminals; pin++) {
                        if (!(pins >> pin & 1)) continue;
                        if (one >= 0) bridge(w, A, p, one, pin, g);
                        one = pin;
                        stores++;
                    }
                }
                break;
            case COMP_UJT:      /* the charge in its bar, its third row */
                matrix_add(A, w->nodes + p->voltage_var_idx + 2, w->nodes + p->voltage_var_idx + 2, g);
                stores++;
                break;
            case COMP_OPAMP: case COMP_OPAMP_FLIPPED: case COMP_OPAMP_REAL:
                stores += amplifier_drive(w, p) >= 0;
                break;
            case COMP_INDUCTOR:
                matrix_add(A, w->nodes + p->voltage_var_idx, w->nodes + p->voltage_var_idx, -g);
                stores++;
                break;
            case COMP_TRANSFORMER: case COMP_TRANSFORMER_CT:       /* the flux of either half of its core */
                for (int half = 0; half < 2 && !p->props.transformer.ideal; half++) {
                    int k = w->nodes + p->voltage_var_idx;
                    matrix_add(A, k + half, k + component_aux_count(p) - 2 + half, -g);
                    stores++;
                }
                break;
            default: break;
        }
    }
    return stores;
}

/* The sign of the determinant when every unknown is held to where it is by g, or only what the circuit stores */
typedef enum { HOLD_ALL, HOLD_STORES } Hold;
static int sign_held(const Settling *w, Vector *x, double g, Hold what) {
    Matrix *A = matrix_for(w->sim, w->size);
    Vector *b = vector_create(w->size);
    int sign = 0;
    if (stamp_operating_point(w, A, b, x) && (g <= 0 || what == HOLD_ALL || hold_stores(w, A, g))) {
        if (g > 0 && what == HOLD_ALL) hold_back(w, A, b, x, g);
        sign = matrix_sign(A);
    }
    matrix_free(A);
    vector_free(b);
    return sign;
}

/* A pencil can balance on its tip. Whatever capacitors and inductors a circuit of transistors has, a balance whose
   equations have the opposite determinant to the held-back ones runs away from itself (Green and Willson, 1992).
   Models made of controlled sources can have loops between them that take no time at all. There a capacitor at
   every net would find instability where there is none, so what the circuit itself stores has to agree, if it
   stores anything. */
static bool balanced_on_its_tip(const Settling *way_here, Vector *x) {
    Settling fall = *way_here, *w = &fall;
    fall.falls = true;
    int now = sign_held(w, x, 0, HOLD_ALL);
    return now * sign_held(w, x, 1e6, HOLD_ALL) < 0 && now * sign_held(w, x, 1e6, HOLD_STORES) <= 0;
}

/* A latch that starts out even ends up balanced on its tip, and there every way above stays. Held back by some g
   the sign changes: that is how fast the circuit runs away, and what is singular there is the direction it takes.
   A small push that way, and it falls. No step may be so long that it would lead back to the tip, which shows in
   the sign again. An amplifier goes the way it would have gone from rest, when nothing else decides. */
static bool fall_off(Settling *way_here, Vector **solution, Vector *tip) {
    Settling fall = *way_here, *w = &fall;
    fall.falls = true;
    int firm = sign_held(w, tip, 1e9, HOLD_ALL);
    double fast = 1e9, slow = 0;
    for (double g = 1e8; g > 1e-15 && !slow; g /= 10) {
        if (sign_held(w, tip, g, HOLD_ALL) == firm) fast = g;
        else slow = g;
    }
    if (!slow || !firm) return false;
    for (int i = 0; i < 24; i++) {
        double g = sqrt(slow * fast);
        if (sign_held(w, tip, g, HOLD_ALL) == firm) fast = g;
        else slow = g;
    }
    Vector *way = vector_create(w->size), *x = vector_create(w->size), *was = vector_create(w->size);
    bool found = false;
    for (int i = 0; way && i < w->size; i++) vector_set(way, i, sin(i + 1.));   /* anything uneven */
    for (int k = 0; k < 3 && way; k++) {
        Matrix *A = matrix_for(w->sim, w->size);
        Vector *b = vector_create(w->size), *pull = vector_create(w->size), *next = NULL;
        if (pull && stamp_operating_point(w, A, b, tip)) {
            hold_back(w, A, pull, way, fast);
            next = linear_solve(A, pull);
        }
        double most = 0;
        for (int i = 0; next && i < w->nodes; i++) most = larger(most, fabs(vector_get(next, i)));
        if (most > 0 && isfinite(most)) for (int i = 0; i < w->size; i++) vector_set(next, i, vector_get(next, i) / most);
        else {
            vector_free(next);
            next = NULL;
        }
        matrix_free(A);
        vector_free(b);
        vector_free(pull);
        vector_free(way);
        way = next;
    }
    double lean = 0, most_lean = 0;
    for (int i = 0; way && i < w->sim->num_parts; i++) {
        const Component *p = w->sim->parts[i].part;
        int drive = is_amplifier(p) ? amplifier_drive(w, p) : -1;
        double by = drive < 0 ? 0 : vector_get(way, drive) * vector_get(tip, drive);
        lean += by;
        most_lean += fabs(by);
    }
    int side = lean > 1e-6 * most_lean ? -1 : 1;
    for (int tries = 0; way && x && was && tries < 2 && !found; tries++, side = -side) {
        for (int i = 0; i < w->size; i++) {
            vector_set(was, i, vector_get(tip, i) + side * .01 * vector_get(way, i));
            vector_set(x, i, vector_get(was, i));
        }
        double g = 2 * fast;
        for (int steps = 0, lost = 0; steps < 200 && lost < 20 && !found; steps++) {
            int took = settle_newton(w, &x, was, g, false, 25, 1);
            if (newton_trace_on()) fprintf(stderr, "  falling: g %8.3g %s\n", g, took ? "held" : "lost");
            if (!took) {
                for (int i = 0; i < w->size; i++) vector_set(x, i, vector_get(was, i));
                g *= 4;
                lost++;
                continue;
            }
            double moved = 0;
            for (int i = 0; i < w->size; i++) {
                moved = larger(moved, fabs(vector_get(x, i) - vector_get(was, i)));
                vector_set(was, i, vector_get(x, i));
            }
            if ((moved < 1e-3 || g < 1e-9) && sign_held(w, x, 0, HOLD_ALL) == firm) {
                Vector *last = vector_clone(x);
                found = last && settle_newton(w, &last, NULL, 0, false, 2 * MAX_ITERATIONS, 1) && !balanced_on_its_tip(w, last);
                if (found) {
                    vector_free(*solution);
                    *solution = last;
                } else vector_free(last);
            }
            g /= took < 6 ? 8 : took < 12 ? 3 : 1.5;
            while (!found && g < 1e9 && sign_held(w, x, g, HOLD_ALL) != firm) g *= 2;
        }
    }
    vector_free(way);
    vector_free(x);
    vector_free(was);
    way_here->spent = fall.spent;
    return found;
}

/* How far does the leak at every node move each of them, and how far would it if they were at 1 V? A node that
   moves with it is held by nothing else and keeps it. Between two gigohms it is a quarter of a percent, and it
   goes. Next to a junction it goes too, however far it moves the node: reverse currents of picoamps settle where
   that node is, and the leak would drown them. If there is no such place, a current source into a diode that
   blocks for example, the leak stays there after all. It also stays at a capacitor that only leakage reaches.
   Picoamps would take hours or years to charge that, so it starts empty. */
static void seal_nodes(Settling *w, Vector **solution) {
    Simulation *sim = w->sim;
    Matrix *A = matrix_for(w->sim, w->size);
    Vector *b = vector_create(w->size), *leak = vector_create(w->size), *shift = NULL, *unit = NULL;
    if (leak && stamp_operating_point(w, A, b, *solution)) {
        for (int i = 0; i < w->nodes; i++) vector_set(leak, i, GMIN * vector_get(*solution, i));
        shift = linear_solve(A, leak);
        for (int i = 0; i < w->nodes; i++) vector_set(leak, i, GMIN);
        unit = linear_solve(A, leak);
    }
    memset(sim->sealed, 0, sizeof sim->sealed);
    for (int k = 0; shift && unit && k < sim->num_parts; k++) {
        int pair[2][2];
        for (int j = 2 * leaky_pins(sim->parts[k].part, pair) - 1; j >= 0; j--) {
            int row = pin_row(sim->circuit, sim->parts[k].part, pair[j / 2][j % 2]);
            if (row >= 0) sim->sealed[row] = SEAL_LEAKAGE;
        }
    }
    for (int k = 0; k < sim->num_parts; k++) {
        const Component *p = sim->parts[k].part;
        if (p->type != COMP_CAPACITOR && p->type != COMP_CAPACITOR_ELEC) continue;
        for (int j = 0; j < 2; j++) {
            int row = pin_row(sim->circuit, p, j);
            if (row >= 0) sim->sealed[row] = 0;
        }
    }
    bool leakage = false, held = false;
    for (int i = 0; shift && unit && i < w->nodes; i++) {
        double by = fabs(vector_get(shift, i)), v = fabs(vector_get(*solution, i)), one = fabs(vector_get(unit, i));
        bool shows = by > 1e-5 * v + 1e-9 || one > 1e-5;
        if (by < .25 * v || one < .25) sim->sealed[i] = SEAL_HELD | (sim->sealed[i] ? SEAL_PACED : 0);
        held |= shows && sim->sealed[i] & SEAL_HELD;
        leakage |= shows && sim->sealed[i] == SEAL_LEAKAGE;
    }
    for (int all = 1; all >= 0 && !sim->seals; all--) {
        if (!(all ? leakage : held)) continue;
        for (int i = 0; !all && i < w->nodes; i++) sim->sealed[i] &= SEAL_HELD | SEAL_PACED;
        sim->seals = true;
        sim->share = SHARE;
        Vector *x = vector_clone(*solution);
        if (x && settle_newton(w, &x, NULL, 0, false, 2 * MAX_ITERATIONS, 1e9)) {
            Vector *bare = vector_clone(x);
            sim->share = 0;
            bool bare_ok = bare && settle_newton(w, &bare, NULL, 0, false, 2 * MAX_ITERATIONS, 1e9);
            if (bare_ok) {
                vector_free(x);
                x = bare;
            } else {
                vector_free(bare);
                sim->share = SHARE;
            }
            for (int i = 0; bare_ok && i < w->nodes; i++)
                if (sim->sealed[i] == SEAL_LEAKAGE && fabs(vector_get(x, i) - vector_get(*solution, i)) > 1e-3)
                    sim->sealed[i] |= SEAL_MOVED;
            vector_free(*solution);
            *solution = x;
        } else {
            vector_free(x);
            sim->seals = false;
        }
    }
    matrix_free(A);
    vector_free(b);
    vector_free(leak);
    vector_free(shift);
    vector_free(unit);
}

static bool settle_operating_point(Settling *w, Vector **solution, Way way) {
    bool leash = way != WAY_SETTLE;
    Vector *x = vector_create(w->size), *was = vector_create(w->size), *held = vector_create(w->size);
    double g = way == WAY_BRIDGES ? .01 : 1, tried = INFINITY, least = INFINITY;
    bool fell = false;
    double held_at = INFINITY, ease = 8;        /* on the leash: the last tie that held, and how much to let go */
    bool found = false, fresh = true;
    int lost = 0;               /* since the last step that got further than any before */
    w->spent = 0;
    w->budget = (int)CLAMP(3e5 / w->size, 400, 3000);
    while (x && was && held && !found && w->spent < w->budget && g < 1e9 && lost < 40) {
        w->bridge = way == WAY_BRIDGES ? g : 0;
        int took = settle_newton(w, &x, leash ? held : was, w->bridge > 0 ? 0 : g, fresh, 25, 1);
        w->bridge = 0;
        if (newton_trace_on())
            fprintf(stderr, "  settling %d: g %8.3g %s after %d\n", way, g, took ? "held" : "lost", w->spent);
        if (!took) {
            for (int i = 0; i < w->size; i++) vector_set(x, i, vector_get(was, i));
            if (leash && isfinite(held_at)) {
                ease = sqrt(ease);
                if (ease < 1.001) break;
                g = held_at / ease;
            } else g *= 8;
            lost++;
            fresh = false;
            continue;
        }
        fresh = false;
        if (g < least) least = g, lost = 0;
        double moved = 0;
        for (int i = 0; i < w->size; i++) {
            moved = larger(moved, fabs(vector_get(x, i) - vector_get(was, i)));
            vector_set(was, i, vector_get(x, i));
        }
        if ((moved < 1e-3 || g < 1e-9) && g < tried / 30) {
            tried = g;
            Vector *last = vector_clone(x);
            found = last && settle_newton(w, &last, NULL, 0, false, 2 * MAX_ITERATIONS, 1);
            if (found && balanced_on_its_tip(w, last)) {
                found = false;
                if (newton_trace_on()) fprintf(stderr, "  settling %d: on its tip at g %.3g\n", way, g);
                if (!fell) found = fall_off(w, solution, last);
                fell = true;
                vector_free(found ? last : w->tip);
                if (!found) w->tip = last;
            } else if (found) {
                vector_free(*solution);
                *solution = last;
            } else {
                vector_free(last);
            }
        }
        if (g < 1e-15) break;
        if (leash) {
            ease = CLAMP(took < 6 ? ease * ease : took < 12 ? ease : sqrt(ease), 1.01, 8);
            held_at = g;
            g /= ease;
        } else g /= took < 6 ? 8 : took < 12 ? 3 : 1.5;
    }
    vector_free(x);
    vector_free(was);
    vector_free(held);
    return found;
}

bool simulation_dc_analysis(Simulation *sim) {
    if (!sim || !sim->circuit) {
        simulation_set_error(sim, "No circuit");
        return false;
    }

    Circuit *circuit = sim->circuit;
    if (sim->freq_sweep_running) crew_mistake("the solver");        /* the sweep is at it, in a thread of its own */

    if (circuit->num_components == 0) {
        simulation_set_error(sim, "No components in circuit");
        return false;
    }

    // Check for ground
    bool has_ground = false;
    for (int i = 0; i < circuit->num_components; i++) {
        if (circuit->components[i]->type == COMP_GROUND) {
            has_ground = true;
            // Set the ground node
            Node *gnd_node = circuit_get_node(circuit, circuit->components[i]->node_ids[0]);
            if (gnd_node) {
                circuit_set_ground(circuit, gnd_node->id);
            }
            break;
        }
    }

    if (!has_ground) {
        simulation_set_error(sim, "No ground reference in circuit");
        return false;
    }

    // Build node map
    circuit_build_node_map(circuit);
    if (!open_blocks(sim)) return false;

    /* A latch is history. The operating point starts without any and fires what its gates fire. */
    const bool first_pass = !sim->dc_thyristor_pass && !sim->dc_relay_pass && !sim->dc_mcu_pass;
    if (first_pass) matrix_forget_circuit();
    if (first_pass)
        for (int i = 0; i < sim->num_parts; i++) {
            sim->parts[i].part->start_overruled = false;
            thyristor_operating_point(sim->parts[i].part, NULL, NULL);
            component_switch_move(sim->parts[i].part, SWITCH_OFF);
        }

    // Check for short circuits before proceeding
    if (simulation_detect_short_circuit(sim)) {
        simulation_set_error(sim, "SHORT! Voltage source terminals shorted");
        return false;
    }

    int num_nodes = circuit->num_matrix_nodes;
    if (num_nodes == 0) {
        simulation_set_error(sim, "No nodes to solve");
        return false;
    }
    sim->seals = false;

    // Count voltage variables
    int num_volt_vars = 0;
    for (int i = 0; i < sim->num_parts; i++) {
        Component *comp = sim->parts[i].part;
        int aux = component_aux_count(comp);   // 1 for most, 3 for a three-phase source
        if (aux > 0) {
            comp->voltage_var_idx = num_volt_vars;
            num_volt_vars += aux;
        }
    }

    for (int i = 0; i < sim->num_parts; i++) {
        char why[200];
        if (!connect_formula(sim, i, why, sizeof why)) {
            simulation_set_error(sim, why);
            return false;
        }
    }

    int matrix_size = num_nodes + num_volt_vars;
    sim->solution_size = matrix_size;

    // Iterative solution for nonlinear components
    Vector *solution = vector_create(matrix_size);
    if (!solution) {
        simulation_set_error(sim, "Memory allocation failed");
        return false;
    }

    bool converged = false;
    int blocked = 0;            /* where the last iteration found no solution at all */
    double start_leak = 0;
    int dc_limit = MAX_ITERATIONS;
    double previous_correction = INFINITY;
    bool neutral_plates = false;
    for (int i = 0; i < sim->num_parts; i++) {
        Component *p = sim->parts[i].part;
        if (p->type == COMP_CAPACITOR && p->props.capacitor.neutral_plates) neutral_plates = true;
    }

    for (int i = 0; i < sim->num_parts; i++) reset_trial_limits(sim->parts[i].part);
    component_solve_begin();
    bool turns = false;
    double max_diff = INFINITY;
    Dither dither = {0};
    for (int iter = 0; iter < dc_limit; iter++) {
        if (component_iteration_begin(max_diff) && !turns) {
            turns = true;
            dc_limit += MAX_ITERATIONS;
        }
        Matrix *A = matrix_for(sim, matrix_size);
        Vector *b = vector_create(matrix_size);

        if (!A || !b) {
            matrix_free(A);
            vector_free(b);
            vector_free(solution);
            vector_free(dither.from);
            simulation_set_error(sim, "Memory allocation failed");
            return false;
        }

        // Collect all TX antenna channels before stamping so RX is order-independent
        Vector *prev_sol = (iter == 0) ? NULL : solution;
        wireless_collect(sim, prev_sol);

        g_junction_limited = false;
        // Stamp all components
        // Use large dt for DC analysis so capacitors → open circuit, inductors → short circuit
        double dc_dt = 1e9;  // Very large dt for steady-state DC behavior
        for (int i = 0; i < sim->num_parts; i++) {
            // Pass NULL for first iteration so components use initial guess instead of zeros
            component_stamp(sim->parts[i].part, A, b,
                           circuit->node_map, num_nodes,
                           0, prev_sol, dc_dt);
        }

        if (neutral_plates) stamp_neutral_plates(sim, A);
        stamp_starts(sim, A, b);

        // Add GMIN (minimum conductance) from each node to ground
        // This stabilizes floating nodes and prevents singular matrices
        stamp_leak(sim, A, b, NULL, NULL, num_nodes, GMIN + start_leak);

        // Solve
        bool rounding = iter > 0 && solved_to_rounding(A, b, solution);
        Vector *new_solution = linear_solve(A, b);
        blocked = A->blocked;
        matrix_free(A);
        vector_free(b);

        if (!new_solution) break;
        blocked = 0;

        /* The mirror-load two-cycle was a missing BJT Early-effect derivative,
           fixed in component_stamp. The rejected continuation experiments are recorded
           in docs/ROADMAP.md; ordinary Newton remains the DC solve path. */

        // Check convergence
        max_diff = 0;
        int max_row = -1;
        for (int i = 0; i < matrix_size; i++) {
            double diff = fabs(vector_get(new_solution, i) - vector_get(solution, i));
            if (diff > max_diff) { max_diff = diff; max_row = i; }
        }

        /* NEWTON_TRACE=1 prints the step size and where it lands, per iteration.
         *
         * Written because two separate diagnoses of a non-converging circuit were made from
         * reading the code rather than watching it, and both were wrong. The distinction the
         * residual cannot make is between an iteration that is DIVERGING, one that is
         * OSCILLATING between two points, and one that is creeping - and those three want
         * different fixes. This is the cheapest way to tell them apart. */
        if (newton_trace_on()) {
            double v = (max_row >= 0) ? vector_get(new_solution, max_row) : 0.0;
            fprintf(stderr, "  newton %3d: max step %12.6g at row %3d, which is now %12.6g\n",
                    iter, max_diff, max_row, v);
        }

        // A current-fed MOS mirror looks open in the first linearization. Avoid
        // using a megavolt gate bias as the next linearization point. Repeat
        // with a temporary shunt, then remove it *before* checking convergence.
        if (iter == 0 && max_row < num_nodes && max_diff > 1e6) {
            vector_free(new_solution);
            start_leak = 1e-3;
            dc_limit += 150;
            continue;
        }
        if (start_leak > 0 && max_diff > 0.2) {
            for (int j = 0; j < num_nodes; j++) {
                double before = vector_get(solution, j);
                double change = vector_get(new_solution, j) - before;
                vector_set(new_solution, j, before + CLAMP(change, -0.2, 0.2));
            }
        }
        bool rattles = !(start_leak > 0) && only_dither(&dither, new_solution, solution);
        vector_free(solution);
        solution = new_solution;

        if (start_leak > 0) {
            if (max_diff < 1e-4 || iter % 25 == 0)
                start_leak = start_leak > 1e-7 ? start_leak * 0.1 : 0;
            continue;
        }
        /* Around cutoff the junction conductance floor can turn the
           final corrections into a slowly shrinking sequence. Give a
           decreasing, already small correction one bounded extension.
           Require the same tolerance and limiter release as before. */
        if (iter + 1 == dc_limit && dc_limit <= 2 * MAX_ITERATIONS &&
            max_diff < 1e-4 && max_diff < previous_correction)
            dc_limit += MAX_ITERATIONS;
        previous_correction = max_diff;
        /* An ideal source may have fixed all node voltages while the
           junction limiter is still approaching the actual bias. */
        if (!g_junction_limited && (max_diff < (rounding ? ROUNDING_STEP : CONVERGENCE_TOL) || rattles)) {
            if (starts_give_way(sim, solution)) {
                dc_limit = iter + 1 + MAX_ITERATIONS;
                continue;
            }
            converged = true;
            break;
        }
    }
    vector_free(dither.from);

    if (!converged) {
        Settling w = {sim, matrix_size, num_nodes, num_volt_vars, neutral_plates, 0, 0, 0};
        for (Way way = WAY_SETTLE; !converged && way < WAYS; way++) converged = settle_operating_point(&w, &solution, way);
        if (!converged && w.tip) {              /* no way led to a better answer */
            vector_free(solution);
            solution = w.tip;
            w.tip = NULL;
            converged = true;
        }
        vector_free(w.tip);
        if (!converged && blocked) {
            vector_free(solution);
            say_blocked(sim, blocked);
            return false;
        }
    } else {
        Settling w = {sim, matrix_size, num_nodes, num_volt_vars, neutral_plates, 0, 0, 0};
        Vector *tip = balanced_on_its_tip(&w, solution) ? vector_clone(solution) : NULL;
        if (tip) {
            bool found = fall_off(&w, &solution, tip);
            if (newton_trace_on()) fprintf(stderr, "  newton found a balance, %s\n", found ? "left it" : "kept it");
            vector_free(tip);
        }
    }

    if (converged) {
        Settling w = {sim, matrix_size, num_nodes, num_volt_vars, neutral_plates, 0, 0, 0};
        seal_nodes(&w, &solution);
    }

    sim->dc_converged = converged;
    if (!converged) {
        // Still use the solution, but warn
        simulation_set_error(sim, "Warning: solution may not have converged");
    }

    /* How far this answer is from actually solving.
     *
     * The test above asks how far the last Newton STEP moved. That is not the same question as
     * whether the equations hold, and the two come apart precisely where it matters: against a
     * near-singular Jacobian Newton stalls, takes tiny steps, and is declared converged a long
     * way from any root. A netlist came back "converged" with a 354 A Kirchhoff error.
     *
     * Measured from the solver's own stamps at its own final answer - one more pass, the same
     * component_stamp calls, r = A*x - b - rather than by re-stamping each part separately
     * afterwards. That distinction matters: a separate re-stamp is a second instrument and will
     * disagree for any part whose internal branch it does not reproduce, which is a fault in the
     * instrument and not in the solve. This cannot disagree; it is the solve's own arithmetic.
     *
     * Recorded only. Nothing yet refuses an answer on it - that decision needs the number first,
     * across every template, which is what --residual-test now reads. */
    sim->dc_residual = 0.0;
    if (solution && solution->size == matrix_size) {
        Matrix *A = matrix_for(sim, matrix_size);
        Vector *b = vector_create(matrix_size);
        if (A && b) {
            wireless_collect(sim, solution);
            double dc_dt = 1e9;
            g_stamp_read_only = true;
            for (int i = 0; i < sim->num_parts; i++)
                component_stamp(sim->parts[i].part, A, b, circuit->node_map, num_nodes,
                                0, solution, dc_dt);
            g_stamp_read_only = false;
            if (neutral_plates) stamp_neutral_plates(sim, A);
            stamp_starts(sim, A, b);
            stamp_leak(sim, A, b, solution, solution, num_nodes, GMIN);
            for (int r = 0; r < matrix_size; r++) {        /* node rows: these are Kirchhoff */
                double acc = 0.0;
                if (r >= num_nodes && !(matrix_get(A, r, r) > 0)) continue;    /* a branch. A node inside a part counts */
                for (int cc = 0; cc < matrix_size; cc++) {
                    double a = matrix_get(A, r, cc);
                    if (a != 0.0) acc += a * vector_get(solution, cc);
                }
                double resid = fabs(acc - vector_get(b, r));
                if (isfinite(resid) && resid > sim->dc_residual) sim->dc_residual = resid;
                else if (!isfinite(resid)) sim->dc_residual = 1e30;
            }

            /* Which of these voltages the circuit sets, and which only GMIN does.
               The same linearised system solved twice, once as stamped and once with every
               node's GMIN leak pulled to +1 V instead of to ground. A node the circuit holds
               moves by GMIN times its Thevenin resistance - a microvolt behind a megohm, a
               millivolt behind a gigohm. A node nothing but GMIN reaches moves the whole volt,
               because it was never anywhere except where the leak put it. A quarter of the
               way is the line, which is a node held through more than about 330 Gohm: nothing
               a measurement could tell from open. An open switch contact, its 1 Tohm splitting
               the volt with GMIN's 1 Tohm, is over it, and for any purpose a reader has an
               open contact is floating. A node whose junctions' own leakage took it somewhere
               else once GMIN's was lifted is not. */
            sim->dc_floating_count = 0;
            memset(sim->dc_floating, 0, sizeof sim->dc_floating);
            memset(sim->dc_weak, 0, sizeof sim->dc_weak);
            bool has_cur_src = false;
            for (int i = 0; !has_cur_src && i < sim->num_parts; i++) {
                ComponentType t = sim->parts[i].part->type;
                if (t == COMP_DC_CURRENT || t == COMP_PULSE_CURRENT ||
                    t == COMP_AC_CURRENT || t == COMP_EXPR_CURRENT ||
                    t == COMP_VCCS || t == COMP_CCCS) has_cur_src = true;
            }
            bool need_open = false;
            if (has_cur_src) {
                for (int r = 0; !need_open && r < num_nodes; r++)
                    if (fabs(vector_get(solution, r)) > 1e6) need_open = true;
            }
            if (sim->want_floating || need_open) {
                Vector *rhs_leak = vector_create(matrix_size);
                Vector *dx = NULL;
                if (rhs_leak) {
                    for (int r = 0; r < num_nodes; r++) vector_set(rhs_leak, r, GMIN * 1.0);
                    dx = linear_solve(A, rhs_leak);
                    vector_free(rhs_leak);
                }
                if (dx) {
                    for (int r = 0; r < num_nodes && r + 1 < MAX_NODES; r++) {
                        double moved = fabs(vector_get(dx, r));
                        bool sealed = sim->seals && (sim->sealed[r] & SEAL_MOVED);
                        if (!(moved < 0.05) && !sealed) sim->dc_weak[r + 1] = 1;
                        if (!(moved < 0.25) && !sealed) {
                            sim->dc_floating[r + 1] = 1;
                            if (sim->want_floating) sim->dc_floating_count++;
                        }
                    }
                    vector_free(dx);
                }
            }
        }
        matrix_free(A);
        vector_free(b);
    }

    // Store solution
    if (sim->solution) vector_free(sim->solution);
    if (sim->prev_solution) vector_free(sim->prev_solution);

    sim->solution = solution;
    sim->prev_solution = vector_clone(solution);
    if (sim->prev_step_solution) vector_free(sim->prev_step_solution);
    sim->prev_step_solution = NULL;
    forget_steps(sim);
    build_islands(sim);
    forget_peaks(sim);
    remember_peaks(sim, 0);
    sim->last_step_dt = 0;
    sim->swing = (Swing){0};
    sim->restart_storage = sim->mid_sample = sim->settle_switches = sim->settle_corner = false;
    sim->switch_by = sim->jump_by = sim->events_from = sim->events = 0;
    sim->jump_taken = false;
    sim->after_jump_dt = 0;
    sim->last_event = -INFINITY;
    sim->before_last_dt = 0;

    // Apply post-solve clamping as safety net
    simulation_clamp_opamps(sim, 0.0);   /* operating point: no slew limit yet */

    /* The relay's coil current and armature, seeded from the operating point. The advance that
       maintains them runs only on an accepted transient step, so without this the DC result says
       the coil carries V/R while props.relay.i_coil is still zero and the contacts are open -
       an operating point that contradicts its own solve, and the initial condition the transient
       then starts from. */
    bool armature_moved = false;
    for (int i = 0; i < sim->num_parts; i++) {
        Component *comp = sim->parts[i].part;
        if (!comp || comp->type != COMP_RELAY) continue;
        double R_coil = comp->props.relay.r_coil;
        if (!(R_coil > 0)) continue;
        int a = circuit->node_map[comp->node_ids[0]], b2 = circuit->node_map[comp->node_ids[1]];
        double v0 = (a > 0) ? vector_get(sim->solution, a - 1) : 0;
        double v1 = (b2 > 0) ? vector_get(sim->solution, b2 - 1) : 0;
        double I = (v0 - v1) / R_coil;
        comp->props.relay.i_coil = I;
        bool now = fabs(I) >= comp->props.relay.i_pickup;
        if (now != comp->props.relay.energized) armature_moved = true;
        comp->props.relay.energized = now;
    }

    /* And if one moved, solve again. Seeding the state was only half of it: the voltages above
       were computed with the contacts where they used to be, so an operating point that ends
       with a relay newly energized is describing a circuit that no longer exists - which is how
       an over-current trip could report itself tripped and its load still drawing current.

       Three passes is the cap. A protection whose contact removes the very current that closed
       it never settles, because there is no operating point to find: that is a relaxation
       oscillator and the transient is where it belongs. Stopping leaves the last consistent
       pair rather than looping. */
    if (armature_moved && sim->dc_relay_pass < 3) {
        sim->dc_relay_pass++;
        bool again = simulation_dc_analysis(sim);
        sim->dc_relay_pass--;
        return again;
    }

    /* The same for a thyristor whose gate is driven: solve again with it conducting. */
    bool fired = false;
    for (int i = 0; i < sim->num_parts; i++)
        fired |= thyristor_operating_point(sim->parts[i].part, sim->solution, circuit->node_map);
    if (fired) {
        sim->dc_thyristor_pass++;
        bool again = simulation_dc_analysis(sim);
        sim->dc_thyristor_pass--;
        return again;
    }

    // Capacitors carry no current at the operating point; swept sources restart their phase
    for (int i = 0; i < sim->num_parts; i++) {
        Component *cc_ = sim->parts[i].part;
        for (int clocked = 0; clocked < 2; clocked++)       /* no arc at an operating point: that has it open */
            component_switch_throw(cc_, sim->solution, circuit->node_map, clocked, false, -1);
        component_switch_move(cc_, SWITCH_ACCEPT);
        if (cc_->type == COMP_CAPACITOR || cc_->type == COMP_CAPACITOR_ELEC ||
            cc_->type == COMP_TOROID || cc_->type == COMP_CRYSTAL) {
            /* with no current flowing, the capacitor (or a crystal's motional Cs) holds the
               whole terminal voltage - unless it has been given an initial condition, which is
               what a converter template uses to start its transfer and output capacitors where
               they will settle instead of ringing its way there over several milliseconds */
            int a_ = circuit->node_map[cc_->node_ids[0]];
            int b_ = (cc_->type == COMP_TOROID) ? 0 : circuit->node_map[cc_->node_ids[1]];
            double ic_ = (cc_->type == COMP_CAPACITOR)      ? cc_->props.capacitor.voltage :
                         (cc_->type == COMP_CAPACITOR_ELEC) ? cc_->props.capacitor_elec.voltage : 0.0;
            bool force_zero = cc_->type == COMP_CAPACITOR && cc_->props.capacitor.force_zero;
            cc_->cap_vc = (ic_ != 0.0 || force_zero) ? ic_
                        : ((a_ > 0) ? vector_get(solution, a_ - 1) : 0) - ((b_ > 0) ? vector_get(solution, b_ - 1) : 0);
            cc_->cap_vc_solve = cc_->cap_vc;
        }
        if (cc_->type == COMP_BATTERY && !cc_->props.battery.ideal) {       /* it has had this load for ever */
            cc_->props.battery.current_draw = -vector_get(solution, num_nodes + cc_->voltage_var_idx);
            component_battery_sag(cc_, 1e30, cc_->props.battery.current_draw);
        }
        sim->parts[i].part->trap_i_prev = 0.0;
        sim->parts[i].part->storage = (StorageRule){ .known = 1 };
        sim->parts[i].part->tline_ic_prev[0] = sim->parts[i].part->tline_ic_prev[1] = 0.0;
        cc_->history = cc_->history_solve = (DeviceHistory){0};
        component_opamp_accept(cc_, solution, circuit->node_map, circuit->num_matrix_nodes, 0);
        component_core_accept(cc_, solution, circuit->node_map, circuit->num_matrix_nodes, 0);
        component_lamp_accept(cc_, solution, circuit->node_map, circuit->num_matrix_nodes, 0);
        if (cc_->type == COMP_SPARK_GAP) component_switch_move(cc_, SWITCH_OFF);
        if (cc_->type == COMP_DELAY_LINE) {
            int a_ = circuit->node_map[cc_->node_ids[0]], b_ = circuit->node_map[cc_->node_ids[1]];
            delay_line_start(cc_, a_ > 0 ? vector_get(solution, a_ - 1) : 0, b_ > 0 ? vector_get(solution, b_ - 1) : 0);
        }
        sim->parts[i].part->sweep_phase = 0.0;
    }

    // Update circuit voltages, meter readings and the current-flow display
    /* Let the programmable blocks run their setup() at the operating point, so the pins start
       where the code puts them rather than all floating. The block is a source once setup() has
       set a pin to OUTPUT, so this changes the bias - and it is solved again below for exactly
       the reason the relay is: an operating point that contradicts the state it just produced
       is the fault this program has already had once. */
    {
        bool any_mcu = false;
        for (int i = 0; i < sim->num_parts; i++)
            if (sim->parts[i].part && sim->parts[i].part->type == COMP_MCU) any_mcu = true;
        if (any_mcu) {
            unsigned char before[MCU_MAX_BLOCKS][MCU_PINS];
            int nb = 0;
            for (int i = 0; i < sim->num_parts && nb < MCU_MAX_BLOCKS; i++) {
                Component *c2 = sim->parts[i].part;
                if (!c2 || c2->type != COMP_MCU) continue;
                memcpy(before[nb++], c2->props.mcu.pin_drive, MCU_PINS);
            }
            mcu_advance(sim, 0.0);
            bool moved = false;
            int nb2 = 0;
            for (int i = 0; i < sim->num_parts && nb2 < nb; i++) {
                Component *c2 = sim->parts[i].part;
                if (!c2 || c2->type != COMP_MCU) continue;
                if (memcmp(before[nb2++], c2->props.mcu.pin_drive, MCU_PINS) != 0) moved = true;
            }
            if (moved && sim->dc_mcu_pass < 3) {
                sim->dc_mcu_pass++;
                bool again = simulation_dc_analysis(sim);
                sim->dc_mcu_pass--;
                return again;
            }
        }
    }

    circuit_update_voltages(circuit, solution);
    circuit_update_meter_readings(circuit);
    simulation_update_flow_display(sim);
    /* Make the operating point visible before the first transient step. */
    for (int i = 0; i < circuit->num_components; ++i) {
        Component *part = circuit->components[i];
        if (component_is_bipolar(part->type) && part->thermal.max_temperature > 0)
            part->thermal.power_dissipated = larger(0, part->props.bjt.op_heat);
    }

    /* The two checks below read the answer. An iteration that never settled is not one. */
    if (!converged) {
        bool open = simulation_detect_open_current_source(sim, sim->solution, false);
        sim->has_error = false;
        if (open) simulation_set_error(sim, "No operating point was found. A current source may have no load path.");
        return !open;
    }

    // Check for excessive current indicating short circuit (after meter readings updated)
    if (simulation_detect_excessive_current(sim)) {
        simulation_set_error(sim, "Short circuit: excessive current (>100A) detected!");
        return false;
    }

    // Check for open circuit current sources (excessive voltage)
    if (simulation_detect_open_current_source(sim, sim->solution, false)) {
        simulation_set_error(sim, "Open circuit: current source has no load path!");
        return false;
    }

    sim->has_error = false;
    return true;
}

// Helper function to perform a single Newton-Raphson solve iteration
// Returns the new solution vector, or NULL on failure
/* A limit chosen by Newton is local to one trial. A latched slew direction
   must not survive into recovery. */
static void reset_trial_limits(Component *c) {
    c->sat_last_rail = c->sat_flips = c->sat_left = c->sat_left_at = c->slew_latch = c->slew_tried = 0;
}

/* ---- cells among cells -----------------------------------------------------------------------------------
   A model file can hold a thousand gates that only read and drive each other. Between two edges of its clock
   none of them has anything to say, and at an edge a few have. So what such cells add to the matrix is added
   once a row and not once a cell, and a cell whose inputs stand as they stood when the step began is not asked
   whether it switches. Both leave the answer as it was, to the last digit or the one before it.
   sim->plain_cells takes both out, for the tests that say so. */
#define CELL_SETTLED 1      /* when the step began it had read what stood at its inputs */
#define CELL_WOKEN 2        /* asked to switch since then: asked every time for the rest of the step */

/* Room for every part and every matrix row */
static bool cells_room(Simulation *sim, int rows) {
    if (sim->cells.parts < sim->num_parts) {
        size_t parts = (size_t)sim->num_parts + 64;
        void *reads = realloc(sim->cells.reads, parts * LOGIC_CELL_INPUTS * sizeof *sim->cells.reads);
        if (reads) sim->cells.reads = reads;
        void *out = realloc(sim->cells.out, parts * sizeof *sim->cells.out);
        if (out) sim->cells.out = out;
        void *inputs = realloc(sim->cells.inputs, parts);
        if (inputs) sim->cells.inputs = inputs;
        void *mark = realloc(sim->cells.mark, parts);
        if (mark) sim->cells.mark = mark;
        if (!reads || !out || !inputs || !mark) return false;
        sim->cells.parts = (int)parts;
    }
    if (sim->cells.rows < rows) {
        void *diag = realloc(sim->cells.diag, (size_t)rows * sizeof *sim->cells.diag);
        if (diag) sim->cells.diag = diag;
        void *rhs = realloc(sim->cells.rhs, (size_t)rows * sizeof *sim->cells.rhs);
        if (rhs) sim->cells.rhs = rhs;
        if (!diag || !rhs) return false;
        sim->cells.rows = rows;
    }
    return true;
}

/* Once for a list of parts: which cells are summed, what they add to the diagonal, and what each cell that
   reads only cells reads. */
static bool cells_list(Simulation *sim) {
    if (sim->cells.listed) return true;
    int rows = sim->solution_size;
    if (!sim->cells.any || rows <= 0 || !cells_room(sim, rows)) return false;
    const int *map = sim->circuit->node_map;
    memset(sim->cells.diag, 0, (size_t)rows * sizeof *sim->cells.diag);
    sim->cells.summed = 0;
    for (int i = 0; i < sim->num_parts; i++) {
        const Component *part = sim->parts[i].part;
        int *reads = sim->cells.reads + (size_t)i * LOGIC_CELL_INPUTS, out = 0;
        bool sums = component_cell_among(part, map, rows, sim->cells.diag, &out);
        sim->cells.out[i] = sums ? out : -1;
        sim->cells.summed += sums;
        int inputs = component_cell_reads(part, map, reads);
        for (int k = 0; k < inputs; k++)
            if (reads[k] > rows) inputs = 0;
        sim->cells.inputs[i] = (unsigned char)inputs;
    }
    sim->cells.on = false;
    sim->cells.listed = true;
    return true;
}

/* For one solve: what the summed cells put on the right-hand side as they are switched now. How many cells
   are summed, and so are not to be stamped one by one. */
static int sum_cells(Simulation *sim) {
    if (sim->plain_cells || !g_stamp_prev_step || g_stamp_read_only || !cells_list(sim) || !sim->cells.summed) return 0;
    memset(sim->cells.rhs, 0, (size_t)sim->solution_size * sizeof *sim->cells.rhs);
    for (int i = 0; i < sim->num_parts; i++)
        if (sim->cells.out[i] > 0 && sim->parts[i].part->switched) sim->cells.rhs[sim->cells.out[i] - 1] += CELL_DRIVE;
    return sim->cells.summed;
}

/* At the start of a step: which cells have read what stands at their inputs, and so could sleep through it */
static void cells_begin(Simulation *sim) {
    sim->cells.on = false;
    const Vector *x = sim->solution;
    if (sim->plain_cells || !x || !cells_list(sim) || x->size != sim->solution_size) return;
    for (int i = 0; i < sim->num_parts; i++) {
        int inputs = sim->cells.inputs[i];
        sim->cells.mark[i] = 0;
        if (!inputs) continue;
        const int *reads = sim->cells.reads + (size_t)i * LOGIC_CELL_INPUTS;
        unsigned in = 0;
        for (int k = 0; k < inputs; k++)
            if (reads[k] > 0 && x->data[reads[k] - 1] - LOGIC_CELL_LEVEL >= 0) in |= 1u << k;
        if (in == sim->parts[i].part->logic.in) sim->cells.mark[i] = CELL_SETTLED;
    }
    sim->cells.from = x;
    sim->cells.on = true;
}

/* Has part i nothing to say about the answer `to`? Only a settled cell that has not been switched since the
   step began, whose inputs stand in `to` as they stood then, and only while the answer the step began with is
   the one `to` follows. What a cell last read changes only when it is switched. */
static bool cell_sleeps(Simulation *sim, int i, const Vector *to) {
    if (!sim->cells.on || sim->cells.mark[i] != CELL_SETTLED) return false;
    const Vector *from = sim->cells.from;
    if ((from != sim->solution && from != sim->prev_step_solution) || to->size != from->size) return false;
    const int *reads = sim->cells.reads + (size_t)i * LOGIC_CELL_INPUTS;
    for (int k = 0, inputs = sim->cells.inputs[i]; k < inputs; k++)
        if (reads[k] > 0 && to->data[reads[k] - 1] != from->data[reads[k] - 1]) return false;
    sim->cells_passed++;
    return true;
}

static void cell_wake(Simulation *sim, int i) {
    if (sim->cells.on) sim->cells.mark[i] = (unsigned char)(sim->cells.mark[i] | CELL_WOKEN);
}

/* ---- only what changed ----
   In every round of every step each part was asked what it adds to the matrix, and most gave the answer of the round
   before: those that read nothing Newton moves, and those whose voltages have not moved by a single bit. So what a part
   adds is written down, number by number, and it is only asked again when something it goes by has changed. The
   matrix is not emptied either. Every entry is a sum of such numbers in the order of the parts, and the sums in which
   none of them changed stay as they are. The others are added up again from the first number to the last, so that all are
   the same to the last bit as if every part had been asked. --shortcut-test holds that against a run in which it is. */
enum { KEEP_NOTHING, KEEP_ROUNDS, KEEP_STEPS };     /* for the rounds of one step, or for as long as the parts stay listed */
enum { KEEP_FROM = 16 };        /* so many parts. Fewer are asked again in less time than their numbers are compared in. */

static int keeps_stamp(const Component *p) {
    switch (p->type) {
        case COMP_RESISTOR: return KEEP_STEPS;
        case COMP_DC_VOLTAGE: return p->props.dc_voltage.voltage_sweep.enabled ? KEEP_ROUNDS : KEEP_STEPS;
        case COMP_EXPR_SOURCE: case COMP_EXPR_CURRENT: return component_formula_timed(p) ? KEEP_ROUNDS : KEEP_STEPS;
        case COMP_DIODE: case COMP_ZENER: case COMP_SCHOTTKY: case COMP_LED: return KEEP_ROUNDS;
        default: return part_is_linear(p) ? KEEP_ROUNDS : KEEP_NOTHING;
    }
}

static bool goes_by(Simulation *sim, struct KeptStamp *k, int row) {
    if (row < 0) return true;
    k->num_reads++;
    return push_index(&sim->read_row, &sim->num_read_rows, &sim->read_rows_size, row);
}

/* Write down what each part goes by, and between which rows junctions leak. False without the memory for it. */
static bool list_kept(Simulation *sim) {
    const int n = sim->num_stamp + 1;
    /* The parts are listed anew for every sample. If they are the same ones their notes stay in their places, and each
       is asked once whether it still adds the same. Now and then all begin afresh, so that old places are not kept. */
    bool same = sim->num_kept == n && ++sim->kept_lists % 256;
    sim->num_kept = 0;
    if (sim->kept_size < n) {
        void *more = realloc(sim->kept, (size_t)n * sizeof *sim->kept);
        if (!more) return false;
        sim->kept = more;
        sim->kept_size = n;
    }
    if (sim->kept_rows < sim->solution_size) {
        void *more = realloc(sim->kept_x, (size_t)sim->solution_size * (sizeof(double) + 1));
        if (!more) return false;
        sim->kept_x = more;
        sim->kept_rows = sim->solution_size;
        memset(sim->kept_x, 0, (size_t)sim->solution_size * sizeof(double));
    }
    sim->num_read_rows = sim->num_leak_rows = 0;
    for (int si = 0; si < n; si++) {
        const Component *p = si < n - 1 ? sim->parts[sim->stamp_idx[si]].part : NULL;
        struct KeptStamp *k = &sim->kept[si];
        same = same && k->part == p;
        k->part = p;
        k->reads = sim->num_read_rows;
        k->num_reads = 0;
        k->keeps = p ? keeps_stamp(p) : KEEP_STEPS;
        k->ask = true;
        if (!p || k->keeps == KEEP_NOTHING || part_is_linear(p)) continue;
        if (p->type == COMP_EXPR_SOURCE || p->type == COMP_EXPR_CURRENT) {
            for (int in = 0; in < FORMULA_INPUTS; in++)
                for (int side = 0; side < 2; side++) if (!goes_by(sim, k, p->formula_row[in][side] - 1)) return false;
        } else for (int pin = 0; pin < p->num_terminals; pin++) if (!goes_by(sim, k, pin_row(sim->circuit, p, pin))) return false;
    }
    for (int i = 0; sim->seals && i < sim->num_parts; i++) {
        const Component *p = sim->parts[i].part;
        int pair[2][2];
        for (int j = leaky_pins(p, pair) - 1; j >= 0; j--)
            for (int side = 0; side < 2; side++)
                if (!push_index(&sim->leak_row, &sim->num_leak_rows, &sim->leak_rows_size, pin_row(sim->circuit, p, pair[j][side])))
                    return false;
    }
    if (!same) sim->kept_laid = 0;
    sim->num_kept = n;
    return sim->kept_listed = true;
}

/* A round begins at x: mark what moved since the last one */
static const unsigned char *see_moved(Simulation *sim, const Vector *x) {
    unsigned char *moved = (unsigned char *)(sim->kept_x + x->size);
    if (!sim->num_read_rows) return moved;
    for (int i = 0; i < x->size; i++) {
        unsigned long long now, then;
        memcpy(&now, &x->data[i], sizeof now);
        memcpy(&then, &sim->kept_x[i], sizeof then);
        moved[i] = now != then;
    }
    memcpy(sim->kept_x, x->data, (size_t)x->size * sizeof(double));
    return moved;
}

static inline int sum_of(const Simulation *sim, int place) { return place >= 0 ? sim->solution_size + place : ~place; }

/* Note n is now this number */
static inline void set_note(Simulation *sim, int n, double value) {
    StampNote *had = &sim->notes.note[n];
    unsigned long long now, then;
    memcpy(&now, &value, sizeof now);
    memcpy(&then, &had->value, sizeof then);
    if (now == then) return;
    had->value = value;
    if (!sim->sums.ready) return;
    int sum = sum_of(sim, had->place);
    sim->sums.share[sim->sums.share_of[n]] = value;
    if (sim->sums.is_touched[sum]) return;
    sim->sums.is_touched[sum] = 1;
    sim->sums.touched[sim->sums.num_touched++] = sum;
}

/* tape_now is what k adds, and in other places than before. Its notes get room for the old places as well as the new ones,
   each in its order. A part that goes back and forth between the two then stays in its places. */
static bool more_places(Simulation *sim, struct KeptStamp *k) {
    const StampTape *now = &sim->tape_now;
    StampTape *all = &sim->notes;
    while (all->room < all->count + k->count + now->count) {
        int was = all->room;
        stamp_tape_grow(all);
        if (all->room == was) return false;
    }
    const StampNote *old = all->note + k->from;
    StampNote *out = all->note + all->count;
    int n = 0, at = 0;
    for (int i = 0; i < now->count; i++) {
        int there = at;
        while (there < k->count && old[there].place != now->note[i].place) there++;
        if (there < k->count) {
            while (at < there) out[n++] = (StampNote){old[at++].place, 0};
            at++;
        }
        out[n++] = now->note[i];
    }
    while (at < k->count) out[n++] = (StampNote){old[at++].place, 0};
    k->from = all->count;
    k->count = n;
    all->count += n;
    sim->sums.ready = false;
    return true;
}

/* tape_now is what k adds. Where it adds nothing this time a zero stands, which changes no sum. */
static bool take_notes(Simulation *sim, struct KeptStamp *k) {
    const StampTape *now = &sim->tape_now;
    if (now->lost) return false;
    int n = k->from;
    const int end = n + k->count;
    for (int i = 0; i < now->count; i++, n++) {
        while (n < end && sim->notes.note[n].place != now->note[i].place) set_note(sim, n++, 0);
        if (n == end) return more_places(sim, k);
        set_note(sim, n, now->note[i].value);
    }
    while (n < end) set_note(sim, n++, 0);
    return true;
}

static bool more_room(void *list, int count, size_t size) {
    void **at = list, *more = realloc(*at, (size_t)count * size);
    if (more) *at = more;
    return more != NULL;
}

/* Put the numbers of each sum side by side, in the order of the parts */
static bool lay_out_sums(Simulation *sim, const Matrix *A) {
    const int count = A->rows + matrix_entries(A);
    if (sim->sums.room < count) {
        int room = count + count / 4;
        sim->sums.room = 0;
        if (!more_room(&sim->sums.from, room + 1, sizeof(int)) || !more_room(&sim->sums.touched, room, sizeof(int)) ||
            !more_room(&sim->sums.is_touched, room, 1)) return false;
        sim->sums.room = room;
    }
    if (sim->sums.notes_room < sim->notes.room) {
        sim->sums.notes_room = 0;
        if (!more_room(&sim->sums.share, sim->notes.room, sizeof(double)) || !more_room(&sim->sums.share_of, sim->notes.room, sizeof(int)))
            return false;
        sim->sums.notes_room = sim->notes.room;
    }
    if (sim->sums.right_room < A->rows) {
        sim->sums.right_room = 0;
        if (!more_room(&sim->sums.right, 2 * A->rows, sizeof(double))) return false;
        sim->sums.right_room = A->rows;
    }
    int *from = sim->sums.from, *next = sim->sums.touched;
    memset(from, 0, (size_t)(count + 1) * sizeof *from);
    for (int si = 0; si < sim->num_kept; si++)
        for (int n = sim->kept[si].from, end = n + sim->kept[si].count; n < end; n++) from[sum_of(sim, sim->notes.note[n].place) + 1]++;
    for (int i = 0; i < count; i++) from[i + 1] += from[i];
    memcpy(next, from, (size_t)count * sizeof *next);
    for (int si = 0; si < sim->num_kept; si++)
        for (int n = sim->kept[si].from, end = n + sim->kept[si].count; n < end; n++) {
            int at = next[sum_of(sim, sim->notes.note[n].place)]++;
            sim->sums.share_of[n] = at;
            sim->sums.share[at] = sim->notes.note[n].value;
        }
    memset(sim->sums.is_touched, 0, (size_t)count);
    sim->sums.num_touched = 0;
    sim->sums.count = count;
    return sim->sums.ready = true;
}

static inline void add_up(Simulation *sim, Matrix *A, int sum) {
    double all = 0, low = 0;
    const double *share = sim->sums.share;
    for (int i = sim->sums.from[sum], end = sim->sums.from[sum + 1]; i < end; i++) add_exact(&all, &low, share[i]);
    if (sum < A->rows) {
        sim->sums.right[sum] = all;
        sim->sums.right[A->rows + sum] = low;
    } else {
        A->cell[2 * (sum - A->rows)] = all;
        A->cell[2 * (sum - A->rows) + 1] = low;
    }
}

typedef struct { const Matrix *A; const Vector *b; Vector *x; const unsigned char *moved; double dt; bool first; } AskRound;

/* As set_note(), for a share */
static inline void hand_note(Simulation *sim, Hand *hand, int n, double value) {
    StampNote *had = &sim->notes.note[n];
    unsigned long long now, then;
    memcpy(&now, &value, sizeof now);
    memcpy(&then, &had->value, sizeof then);
    if (now == then) return;
    had->value = value;
    sim->sums.share[sim->sums.share_of[n]] = value;
    hand->touched[hand->num_touched++] = sum_of(sim, had->place);
}

/* As take_notes(), for what a share has on its tape from `held` on. False if it needs other places. */
static bool hand_notes(Simulation *sim, Hand *hand, const struct KeptStamp *k, int held) {
    int n = k->from;
    const int end = n + k->count;
    for (int i = held; i < hand->tape.count; i++, n++) {
        while (n < end && sim->notes.note[n].place != hand->tape.note[i].place) hand_note(sim, hand, n++, 0);
        if (n == end) return false;
        hand_note(sim, hand, n, hand->tape.note[i].value);
    }
    while (n < end) hand_note(sim, hand, n++, 0);
    return true;
}

static void ask_share(Simulation *sim, int h, const void *with) {
    const AskRound *ask = with;
    Hand *hand = &sim->hand[h];
    int from, to, held = 0;
    list_share(sim, sim->stamp_idx, sim->num_stamp, h, &from, &to);
    hand->num_odd = hand->num_left = hand->num_touched = 0;
    hand->at_odd = hand->at_left = 0;
    hand->limited = hand->lost = hand->tape.lost = false;
    hand->asked = hand->again = 0;
    hand->A = *ask->A;
    hand->b = *ask->b;
    hand->A.tape = hand->b.tape = &hand->tape;
    hand->A.lent = true;
    const Circuit *circuit = sim->circuit;
    for (int si = from; si < to; si++) {
        struct KeptStamp *k = &sim->kept[si];
        if (!k->ask && (k->keeps == KEEP_STEPS || (k->keeps == KEEP_ROUNDS && !ask->first))) {
            bool still = true;
            for (const int *r = sim->read_row + k->reads, *end = r + k->num_reads; still && r < end; r++) still = !ask->moved[*r];
            if (still) {
                hand->asked++;
                hand->again++;
                continue;
            }
        }
        Component *part = sim->parts[sim->stamp_idx[si]].part;
        const int shares = component_shares(part);
        if (shares == SHARES_NOTHING || (shares == SHARES_BUT_FORMULA && !component_formula_known(part))) {
            hand->lost |= !push_index(&hand->left, &hand->num_left, &hand->left_room, si);
            continue;
        }
        if (hand->touched_room < hand->num_touched + k->count) {
            int room = 2 * (hand->num_touched + k->count) + 256;
            int *more = realloc(hand->touched, (size_t)room * sizeof *more);
            if (!more) {
                hand->lost = true;
                return;
            }
            hand->touched = more;
            hand->touched_room = room;
        }
        hand->asked++;
        hand->tape.count = held;
        g_junction_limited = false;
        component_stamp(part, &hand->A, &hand->b, (int *)circuit->node_map, circuit->num_matrix_nodes, sim->time + ask->dt, ask->x, ask->dt);
        k->ask = g_junction_limited;
        hand->limited |= g_junction_limited;
        if (hand_notes(sim, hand, k, held)) continue;
        if (hand->num_odd == hand->odd_room) {
            int room = 2 * hand->odd_room + 16;
            void *more = realloc(hand->odd, (size_t)room * sizeof *hand->odd);
            if (!more) {
                hand->lost = true;
                return;
            }
            hand->odd = more;
            hand->odd_room = room;
        }
        hand->odd[hand->num_odd].part = si;
        hand->odd[hand->num_odd].from = held;
        hand->odd[hand->num_odd++].count = hand->tape.count - held;
        held = hand->tape.count;
    }
    hand->lost |= hand->tape.lost;
}

/* Put together what the shares have found. False without the memory for it. */
static bool gather_notes(Simulation *sim, bool *limited) {
    bool noted = true;
    for (int h = 0; h < sim->hands; h++) {
        Hand *hand = &sim->hand[h];
        *limited |= hand->limited;
        noted = noted && !hand->lost;
        sim->stamps_asked += hand->asked;
        sim->stamps_again += hand->again;
        for (int i = 0; i < hand->num_touched; i++) {
            int sum = hand->touched[i];
            if (sim->sums.is_touched[sum]) continue;
            sim->sums.is_touched[sum] = 1;
            sim->sums.touched[sim->sums.num_touched++] = sum;
        }
    }
    return noted;
}

/* A part whose numbers go to places that its share could not give out */
static bool note_odd(Simulation *sim, Matrix *A, const Hand *hand, int i) {
    const StampTape own = sim->tape_now;
    sim->tape_now = (StampTape){hand->tape.note + hand->odd[i].from, hand->odd[i].count, hand->odd[i].count, false};
    for (int n = 0; n < sim->tape_now.count; n++) {
        int *place = &sim->tape_now.note[n].place;
        if (*place < -A->rows) *place = matrix_note(A, -*place - A->rows - 1);
    }
    const bool noted = take_notes(sim, &sim->kept[hand->odd[i].part]);
    sim->tape_now = own;
    return noted;
}

/* The next part that could not be shared, and the leak at the end. Those that only lacked a place in the matrix are noted
   on the way: places are given out in the order of the parts, as when one thread goes through them, because the order of
   the elimination follows from it. */
static int next_left(Simulation *sim, Matrix *A, int si, bool *noted) {
    for (int h = 0; h < sim->hands; h++) {
        Hand *hand = &sim->hand[h];
        while (*noted && hand->at_odd < hand->num_odd &&
               (hand->at_left == hand->num_left || hand->odd[hand->at_odd].part < hand->left[hand->at_left]))
            *noted = note_odd(sim, A, hand, hand->at_odd++);
        if (hand->at_left < hand->num_left) return hand->left[hand->at_left++];
    }
    return si < sim->num_kept - 1 ? sim->num_kept - 1 : sim->num_kept;
}

static void sums_share(Simulation *sim, int h, const void *with) {
    int from, to;
    even_share(sim, sim->sums.num_touched, h, &from, &to);
    for (int i = from; i < to; i++) add_up(sim, (Matrix *)with, sim->sums.touched[i]);
}

/* The matrix and its right-hand side at x. False without the memory for it, and then both have to be filled anew. */
static bool fill_changed(Simulation *sim, Matrix *A, Vector *b, Vector *x, double dt, bool first) {
    const Circuit *circuit = sim->circuit;
    const int leak = sim->num_kept - 1;
    const unsigned char *moved = see_moved(sim, x);
    if (sim->kept_laid != A->laid) {                /* the places of the notes are those of another matrix */
        sim->kept_laid = A->laid;
        sim->notes.count = 0;
        sim->sums.ready = false;
        for (int si = 0; si <= leak; si++) sim->kept[si].count = sim->kept[si].from = 0, sim->kept[si].ask = true;
    }
    bool limited = false, noted = true;
    const bool shared = sim->hands > 1 && sim->sums.ready;
    if (shared) {
        AskRound ask = {A, b, x, moved, dt, first};
        share_out(sim, ask_share, &ask);
        noted = gather_notes(sim, &limited);
    }
    A->tape = b->tape = &sim->tape_now;
    for (int si = shared ? next_left(sim, A, -1, &noted) : 0; si <= leak && noted; si = shared ? next_left(sim, A, si, &noted) : si + 1) {
        struct KeptStamp *k = &sim->kept[si];
        sim->stamps_asked++;
        if (!k->ask && (k->keeps == KEEP_STEPS || (k->keeps == KEEP_ROUNDS && !first))) {
            bool still = true;
            for (const int *r = sim->read_row + k->reads, *end = r + k->num_reads; still && r < end; r++) still = !moved[*r];
            if (still) {
                sim->stamps_again++;
                continue;
            }
        }
        sim->tape_now.count = 0;
        sim->tape_now.lost = false;
        g_junction_limited = false;
        if (si < leak)
            component_stamp(sim->parts[sim->stamp_idx[si]].part, A, b, (int *)circuit->node_map, circuit->num_matrix_nodes, sim->time + dt, x, dt);
        else {
            for (int i = 0; i < circuit->num_matrix_nodes; i++) matrix_add(A, i, i, GMIN);
            for (int j = 0; j < sim->num_leak_rows; j += 2) leak_between(A, sim->leak_row[j], sim->leak_row[j + 1], sim->share);
        }
        noted = take_notes(sim, k);
        k->ask = g_junction_limited;                /* it was not taken at x, and Newton is not done with it */
        limited |= g_junction_limited;
    }
    A->tape = b->tape = NULL;
    g_junction_limited = limited;
    const bool laid = sim->sums.ready && sim->sums.count == A->rows + matrix_entries(A);
    if (!noted || (!laid && !lay_out_sums(sim, A))) {
        sim->kept_listed = false;
        sim->num_kept = 0;
        return false;
    }
    if (laid && A->filled && A->filled == sim->kept_fill) {
        int entries = 0;
        share_out(sim, sums_share, A);
        for (int i = 0; i < sim->sums.num_touched; i++) {
            int sum = sim->sums.touched[i];
            sim->sums.is_touched[sum] = 0;
            if (sum >= A->rows) sim->sums.touched[entries++] = sum - A->rows;
        }
        matrix_refilled(A, sim->sums.touched, entries);
    } else {
        for (int sum = 0; sum < sim->sums.count; sum++) add_up(sim, A, sum);
        memset(sim->sums.is_touched, 0, (size_t)sim->sums.count);
        matrix_refilled(A, NULL, 0);
    }
    sim->sums.num_touched = 0;
    sim->kept_fill = A->filled;
    memcpy(b->data, sim->sums.right, 2 * (size_t)A->rows * sizeof(double));
    for (int i = 0; sim->seals && i < circuit->num_matrix_nodes; i++) hold_sealed(sim, b, x, sim->solution, i);
    return true;
}

/* What every part adds in one round, less the logic cells that sum_cells() has summed */
static void stamp_parts(Simulation *sim, Matrix *A, Vector *b, Vector *x, double dt, bool summed) {
    const Circuit *circuit = sim->circuit;
    g_junction_limited = false;
    for (int si = 0; si < sim->num_stamp; si++) {
        int i = sim->stamp_idx[si];
        if (summed && sim->cells.out[i] >= 0) continue;
        component_stamp(sim->parts[i].part, A, b, (int *)circuit->node_map, circuit->num_matrix_nodes, sim->time + dt, x, dt);
    }
}

static Vector *simulation_solve_step(Simulation *sim, double dt) {
    Circuit *circuit = sim->circuit;
    int num_nodes = circuit->num_matrix_nodes;
    int matrix_size = sim->solution_size;

    sim->converged = false;
    sim->iteration_count = 0;
    Vector *current_solution = sim_vec_get(sim, matrix_size, false);
    if (!current_solution) return NULL;
    memcpy(current_solution->data, sim->solution->data, 2 * (size_t)matrix_size * sizeof(double));
    /* Start from where the last two steps were heading. While nothing jumps, a line through them ends closer to
       the answer than the last point is, and the first correction is then a small one. */
    const Vector *before_it = sim->prev_step_solution;
    if (before_it && before_it->size == matrix_size && sim->last_step_dt > 0 && sim->smooth_steps >= 2 &&
        dt <= 4 * sim->last_step_dt) {
        double ratio = dt / sim->last_step_dt;
        for (int i = 0; i < matrix_size; i++)
            current_solution->data[i] += ratio * (sim->solution->data[i] - before_it->data[i]);
    }

    if (sim->caps & CAP_OPAMP) {
        EACH_PART(sim, i, PART_KEEPS)
            reset_trial_limits(sim->parts[i].part);
    }

    Vector *b = sim_vec_get(sim, matrix_size, false);
    if (!b) {
        sim_vec_put(sim, current_solution);
        return NULL;
    }

    if (!sim->dense_lu && !sim->no_shortcuts && matrix_size > 0 && matrix_size <= 32)
        sim->dense_lu = calloc(1, sizeof *sim->dense_lu);
    bool linear = sim->linear_step && !sim->seals;
    int summed = sim->cells.any ? sum_cells(sim) : 0;
    int limit = MAX_ITERATIONS;
    bool extended = false;      /* the last iteration needed extended precision */
    double max_diff = INFINITY;
    Dither dither = {0};
    bool multi = sim->num_islands > 1 && sim->row_island_size == matrix_size;
    int ni = multi ? sim->num_islands : 0;
    double *isl_diff = multi ? sim->island_work : NULL;
    double *isl_last = multi ? isl_diff + ni : NULL;
    double *isl_reach = multi ? isl_last + ni : NULL;
    double *isl_volts = multi ? isl_reach + ni : NULL;
    double *isl_piv = multi ? isl_volts + ni : NULL;
    double *isl_there = multi ? isl_piv + ni : NULL;        /* it settled in an earlier round, and still is */
    if (multi) for (int g = 0; g < ni; g++) isl_last[g] = INFINITY, isl_there[g] = 0;
    component_solve_begin();
    for (int iter = 0; iter < limit; iter++) {
        component_iteration_begin(max_diff);
        Matrix *A = sim->last_matrix;
        if (!A || A->rows != matrix_size || A->cols != matrix_size) {
            matrix_free(A);
            A = matrix_for(sim, matrix_size);
            sim->last_matrix = A;
        }
        if (!A) {
            sim_vec_put(sim, b);
            sim_vec_put(sim, current_solution);
            vector_free(dither.from);
            return NULL;
        }

        // Collect all TX antenna channels before stamping so RX is order-independent
        if (sim->caps & CAP_ANTENNA_TX) wireless_collect(sim, current_solution);

        const bool changed = !sim->no_shortcuts && !summed && (sim->num_stamp >= KEEP_FROM || sim->keep_small) && (sim->kept_listed || list_kept(sim)) &&
                             fill_changed(sim, A, b, current_solution, dt, iter == 0);
        if (!changed) {
            matrix_reset(A);
            vector_zero(b);
            stamp_parts(sim, A, b, current_solution, dt, summed > 0);
        }
        if (summed) {
            for (int row = 0; row < matrix_size; row++) {
                if (sim->cells.diag[row] != 0) matrix_add(A, row, row, sim->cells.diag[row]);
                if (sim->cells.rhs[row] != 0) vector_add(b, row, sim->cells.rhs[row]);
            }
            sim->cells_summed += (unsigned long)summed;
        }

        if (changed) {
            /* with the leak to ground */
        } else if (!sim->seals && !A->used) {
            double *cell = A->cell;
            int stride = 2 * (matrix_size + 1);
            for (int i = 0; i < num_nodes; i++)
                add_exact(&cell[i * stride], &cell[i * stride + 1], GMIN);
        } else
            stamp_leak(sim, A, b, current_solution, sim->solution, num_nodes, GMIN);

        /* On stiff networks solving directly for x loses small current
           changes to cancellation. Once the operating point is close,
           solve A*dx = b - A*x instead. The linearization and convergence
           tolerance stay the same. */
        bool increment = iter >= 3;
        bool rounding = false;
        if (increment) {
            rounding = solved_to_rounding(A, b, current_solution);
            if (extended)
                matrix_residual(A, b, current_solution);
            else {
                for (int i = 0; i < matrix_size; i++) {
                    double rhs = b->data[i];
                    if (A->used) {
                        for (int j = 0; j < matrix_size; j++) {
                            double a = MAT(A, i * matrix_size + j);
                            if (a != 0) rhs = fma(-a, current_solution->data[j], rhs);
                        }
                    } else {
                        const double *row = A->cell + 2 * (size_t)i * (size_t)matrix_size;
                        for (int j = 0; j < matrix_size; j++) {
                            double a = row[2 * j];
                            if (a != 0) rhs = fma(-a, current_solution->data[j], rhs);
                        }
                    }
                    vector_set(b, i, rhs);
                }
            }
        }
        Vector *new_solution = sim_vec_get(sim, matrix_size, false);
        bool solved_ok = new_solution && linear_solve_cached(A, b, new_solution, sim->dense_lu);
        if (increment && solved_ok)
            for (int i = 0; i < matrix_size; i++)
                new_solution->data[i] += current_solution->data[i];
        extended = A->extended;

        if (!solved_ok) {
            sim_vec_put(sim, new_solution);
            sim_vec_put(sim, b);
            sim_vec_put(sim, current_solution);
            vector_free(dither.from);
            return NULL;
        }

        // Check convergence
        double last_diff = max_diff, reach = 0, volts = 0;
        max_diff = 0;
        int worst = 0;
        if (multi) {
            for (int g = 0; g < ni; g++) isl_diff[g] = isl_reach[g] = isl_volts[g] = 0;
        }
        for (int i = 0; i < matrix_size; i++) {
            double nv = new_solution->data[i];
            double diff = fabs(nv - current_solution->data[i]);
            if (!(diff < INFINITY)) {                   /* not finite, without a call to ask */
                sim_vec_put(sim, new_solution);
                sim_vec_put(sim, b);
                sim_vec_put(sim, current_solution);
                vector_free(dither.from);
                return NULL;
            }
            if (diff > max_diff) { max_diff = diff; worst = i; }
            double size = larger(fabs(nv), fabs(sim->solution->data[i]));
            reach = larger(reach, size);
            if (i < num_nodes) volts = larger(volts, size);
            if (multi) {
                int g = sim->row_island[i];
                if (diff > isl_diff[g]) isl_diff[g] = diff;
                if (size > isl_reach[g]) isl_reach[g] = size;
                if (i < num_nodes && size > isl_volts[g]) isl_volts[g] = size;
            }
        }

        // Keep the linearization point of this solve: the display-side terminal currents
        // are evaluated there so they satisfy KCL exactly for the solved voltages.
        if (sim->last_linearization) sim_vec_put(sim, sim->last_linearization);
        sim->last_linearization = current_solution;
        current_solution = new_solution;

        sim->iteration_count = iter + 1;
        /* In a strictly linear circuit with no sealed nodes, A and b do not depend on the iterate,
           so iteration 1 would solve the exact same system and get max_diff = 0. Match solved_to[0]
           exactly for both the iter-0 early-exit and iter-1 cases. */
        if (linear && !g_junction_limited) {
            if (multi) {
                for (int g = 0; g < ni; g++) isl_piv[g] = 1.0;
                if (!A->used && !A->extended && A->col_pivot) {
                    for (int col = 0; col < matrix_size; col++) {
                        int g = sim->row_island[col];
                        isl_piv[g] = smaller(isl_piv[g], A->col_pivot[col]);
                    }
                }
                double max_st = 0;
                for (int g = 0; g < ni; g++) {
                    double eg = isl_reach[g] > 0 ? smaller(CONVERGENCE_TOL, 1e-6 * isl_reach[g]) : CONVERGENCE_TOL;
                    double tg = (isl_diff[g] < eg) ? isl_diff[g] : 0.0;
                    double st = tg + smaller(2e-4, sim->island_rows[g] * DBL_EPSILON * isl_volts[g] / isl_piv[g] +
                                                   DBL_EPSILON * isl_volts[g]);
                    sim->island_solved_to[g * 4] = st;
                    if (st > max_st) max_st = st;
                }
                for (int i = 0; i < matrix_size; i++) {
                    int g = sim->row_island[i];
                    double eg = isl_reach[g] > 0 ? smaller(CONVERGENCE_TOL, 1e-6 * isl_reach[g]) : CONVERGENCE_TOL;
                    if (isl_diff[g] >= eg) {
                        sim->last_linearization->data[i] = current_solution->data[i];
                        sim->last_linearization->low[i] = current_solution->low[i];
                    }
                }
                sim->solved_to[0] = max_st;
            } else {
                double enough_lin = reach > 0 ? smaller(CONVERGENCE_TOL, 1e-6 * reach) : CONVERGENCE_TOL;
                double to_go_lin = (max_diff < enough_lin) ? max_diff : 0.0;
                if (max_diff >= enough_lin)
                    memcpy(sim->last_linearization->data, current_solution->data, 2 * (size_t)matrix_size * sizeof(double));
                sim->solved_to[0] = to_go_lin + smaller(2e-4, matrix_size * DBL_EPSILON * volts / A->pivot + DBL_EPSILON * volts);
            }
            sim->converged = true;
            break;
        }
        /* Corrections that shrink by the same share every time leave max_diff * share / (1 - share) still to
           go, and Newton's shrink faster than that. Once that is under the tolerance, another iteration would
           only confirm it. The last correction has to be a small one itself, so that every part was looked at
           close to the answer, and the half steps further down do not count. */
        if (multi) {
            bool all_ok = true;
            for (int g = 0; g < ni; g++) isl_piv[g] = 1.0;
            if (!A->used && !A->extended && A->col_pivot) {
                for (int col = 0; col < matrix_size; col++) {
                    int g = sim->row_island[col];
                    isl_piv[g] = smaller(isl_piv[g], A->col_pivot[col]);
                }
            }
            /* What is left of the corrections of each circuit counts from the round in which it settled. The rounds
               that another one still needs after that are not its own, and it takes the steps it would take alone. */
            for (int g = 0; g < ni; g++) {
                bool sh = iter > 0 && isl_diff[g] < isl_last[g];
                double tg = sh ? isl_diff[g] * isl_diff[g] / (isl_last[g] - isl_diff[g]) : isl_diff[g];
                double eg = isl_reach[g] > 0 ? smaller(CONVERGENCE_TOL, 1e-6 * isl_reach[g]) : CONVERGENCE_TOL;
                bool sg = sh && iter + 1 < MAX_ITERATIONS && isl_diff[g] < ROUNDING_STEP && tg < eg;
                bool there = sg || isl_diff[g] < (rounding ? ROUNDING_STEP : eg);
                if (!there || !isl_there[g])
                    sim->island_solved_to[g * 4] = tg + smaller(2e-4, sim->island_rows[g] * DBL_EPSILON *
                                                                (increment ? isl_diff[g] : isl_volts[g]) / isl_piv[g] +
                                                                DBL_EPSILON * isl_volts[g]);
                isl_there[g] = there;
                all_ok = all_ok && there;
            }
            if (!g_junction_limited && !all_ok && iter > 0 && !increment && max_diff < ROUNDING_STEP) {
                rounding = solved_to_rounding(A, b, sim->last_linearization);
                if (rounding) all_ok = true;
            }
            if (!g_junction_limited && (all_ok || only_dither(&dither, current_solution, sim->last_linearization))) {
                double max_st = 0;
                for (int g = 0; g < ni; g++) max_st = larger(max_st, sim->island_solved_to[g * 4]);
                sim->solved_to[0] = max_st;
                sim->converged = true;
                break;
            }
            memcpy(isl_last, isl_diff, (size_t)ni * sizeof(double));
        } else {
            bool shrinks = iter > 0 && max_diff < last_diff;
            double to_go = shrinks ? max_diff * max_diff / (last_diff - max_diff) : max_diff;
            /* A circuit that carries less than a millivolt is solved to a millionth of what it carries. */
            double enough = reach > 0 ? smaller(CONVERGENCE_TOL, 1e-6 * reach) : CONVERGENCE_TOL;
            bool settled = shrinks && iter + 1 < MAX_ITERATIONS && max_diff < ROUNDING_STEP && to_go < enough;
            if (!g_junction_limited && !settled && iter > 0 && !increment &&
                max_diff >= enough && max_diff < ROUNDING_STEP)
                rounding = solved_to_rounding(A, b, sim->last_linearization);
            if (!g_junction_limited && (settled || max_diff < (rounding ? ROUNDING_STEP : enough) ||
                                        only_dither(&dither, current_solution, sim->last_linearization))) {
                /* What is left of Newton's corrections, and what elimination loses where pivots cancel. The second is a
                   bound, far above what is really lost, so it may not hide more than a fifth of a millivolt. */
                sim->solved_to[0] = to_go + smaller(2e-4, matrix_size * DBL_EPSILON * (increment ? max_diff : volts) / A->pivot +
                                                              DBL_EPSILON * volts);
                sim->converged = true;
                break;
            }
        }
        /* Strongly voltage-dependent charge can alternate either side
           of the root. Give small stalled steps one bounded pass at
           half relaxation. Judge convergence on the full correction,
           and only ever return an undamped final linear solve. */
        if (iter + 1 == MAX_ITERATIONS && (max_diff < 1e-3 || sim->adaptive_enabled))
            limit = 2 * MAX_ITERATIONS;
        if (iter + 1 >= MAX_ITERATIONS && iter + 1 < limit) {
            for (int i = 0; i < matrix_size; ++i)
                current_solution->data[i] = 0.5 * (current_solution->data[i] + sim->last_linearization->data[i]);
        }
        if (iter + 1 == limit && newton_trace_on())
            fprintf(stderr, "  transient t=%.12g dt=%.6g: iteration limit at %s %d (%.12g), last change %.6g\n",
                    sim->time, dt, worst < num_nodes ? "node" : "aux", worst, vector_get(new_solution, worst), max_diff);
    }

    sim_vec_put(sim, b);
    vector_free(dither.from);
    return current_solution;
}

/* At a node shared only by an ideal current drive and one winding,
   current is the prescribed state. The algebraic voltage can jump
   at a slope change or a play boundary no matter how small dt is.
   Never substitute current if another branch can shape that voltage. */
static const Component *forced_winding(const Simulation *sim, int row) {
    const Circuit *c = sim->circuit;
    const Component *coil = NULL;
    bool driven = false;
    for (int i = 0; i < sim->num_parts; ++i) {
        const Component *p = sim->parts[i].part;
        for (int t = 0; t < p->num_terminals; ++t) {
            int id = p->node_ids[t];
            if (id < 0 || id >= MAX_NODES || c->node_map[id] != row+1) continue;
            if (p->type == COMP_INDUCTOR && !coil && p->voltage_var_idx >= 0 &&
                !p->props.inductor.ideal && p->props.inductor.i_coerc > 0 && p->props.inductor.i_sat > 0 &&
                !(p->props.inductor.r_parallel > 0)) coil = p;
            else if (p->type == COMP_PULSE_CURRENT || p->type == COMP_AC_CURRENT ||
                     (p->type == COMP_DC_CURRENT && p->props.dc_current.ideal)) driven = true;
            else return NULL;
        }
    }
    return driven ? coil : NULL;
}

/* What the last few accepted steps say about a trial one */
typedef struct {
    double dt, last, before;    /* lengths of the trial step and of the two before it */
    bool smooth;                /* nothing has jumped over the last three points */
    bool damped;                /* the trial step is backward Euler */
    double solved_to;           /* how far off each of the points may be */
} StepHistory;

/* Some unknown's error over the trial step, in units of what is allowed. A line through the last two points
   shows the error of a first-order method, and a parabola through the last three that of a second-order one.
   The second is the smaller of the two, so it is held to a fifth of the scale. It grows with the cube of the
   step where the first grows with the square, and the power makes the two alike for choosing the next step. */
#define SUDDEN 20       /* times the error allowed, a tenth of the level at a node */
/* For a damped step the line shows the error itself. Damped steps can come one after the other where a
   transistor turns on, and all their errors point the same way, so each gets only this much of the scale. */
#define DAMPED_SHARE .05
static double error_of(const StepHistory *h, const double v[4], double scale) {
    if (!(scale > 0)) return 0;      /* It has always been zero */
    double ratio = h->dt / h->last, off = 2 * h->solved_to;
    if (ratio > 1e3) ratio = 0;      /* The last step was an instant, and its slope says nothing */
    double line = fabs((v[0] - v[1]) - ratio * (v[1] - v[2]));
    line = larger(0, line - (1 + ratio) * off) * h->dt / (h->dt + h->last) / scale;
    if (h->damped && ratio > 0) return line / DAMPED_SHARE;
    if (!h->smooth) return line;
    double now = (v[0] - v[1]) / h->dt, then = (v[1] - v[2]) / h->last, first = (v[2] - v[3]) / h->before;
    double bend = fabs((now - then) / (h->dt + h->last) - (then - first) / (h->last + h->before));
    bend = larger(0, bend - off / h->last * (1 / h->dt + 1 / h->before)) / (h->dt + h->last + h->before);
    /* Both estimates spread a change over the steps before it. After much longer ones, a jump inside this
       step looks like a gentle bend. So look at how far it is from where the curve was going, too. */
    double sudden = bend * h->dt * (h->dt + h->last) * (h->dt + h->last + h->before) / (SUDDEN * scale);
    if (sudden > 1) return larger(sudden, line);
    return line <= 1 ? line : smaller(line, pow(4. / 3 * bend * h->dt * h->dt * h->dt / (.2 * scale), 2. / 3));
}

static double step_error(const Simulation *sim, const StepHistory *h, double trial, int k, int minus, double scale) {
    const Vector *back[3] = {sim->solution, sim->prev_step_solution, h->smooth ? sim->older_solution : NULL};
    double v[4] = {trial};
    for (int j = 0; j < 3; j++)
        if (back[j]) v[j+1] = (k >= 0 ? back[j]->data[k] : 0) - (minus >= 0 ? back[j]->data[minus] : 0);
    return error_of(h, v, scale);
}

/* What a step may leave on an unknown */
static double allowed_with(const Simulation *sim, int k, double now, double floor) {
    bool known = sim->peak && sim->most && k < sim->peak->size;
    double lately = larger(larger(fabs(sim->solution->data[k]), fabs(now)), known ? .2 * sim->peak->data[k] : 0);
    return .005 * lately + (known ? SEEN_OF_NET * sim->most->data[k] : 0) + floor;
}

static inline double island_top_of(const Simulation *sim, int row) {
    if (sim->num_islands > 1 && row >= 0 && row < sim->row_island_size)
        return sim->island_top[sim->row_island[row]];
    return sim->top;
}

static inline StepHistory island_rough(const Simulation *sim, const StepHistory *h, const StepHistory *fallback, int row) {
    if (sim->num_islands <= 1 || row < 0 || row >= sim->row_island_size) return *fallback;
    StepHistory r = *h;
    int g = sim->row_island[row];
    const double *st = sim->island_solved_to + g * 4;
    for (int i = 0; i < (h->smooth ? 4 : 3); i++) r.solved_to = larger(r.solved_to, st[i]);
    return r;
}

static double allowed(const Simulation *sim, int k, double now) {
    return allowed_with(sim, k, now, SEEN_OF_ALL * island_top_of(sim, k));
}

/* The error on a net that relaxes, in the same units. The step is exact but for what its driver does beside the straight line. */
static double relax_error(const StepHistory *h, const Simulation *sim, const Vector *trial, const struct RelaxNet *n, bool restart, double scale) {
    if (!(scale > 0)) return 0;
    const double z = n->siemens / n->farads * h->dt;
    double moved = 0, then = 0;
    for (int k = 0; k < n->feeds; k++) {
        if (!n->from[k]) continue;
        double weight = n->share[k] - n->shift[k], now = sim->solution->data[n->from[k] - 1];
        moved += weight * (trial->data[n->from[k] - 1] - now);
        then += weight * (now - sim->prev_step_solution->data[n->from[k] - 1]);
    }
    if (restart) return fabs(moved) * component_relax_miss(z, true) / (DAMPED_SHARE * scale);
    double ratio = h->dt / h->last;
    if (sim->smooth_steps < 1 || ratio > 1e3) return 0;     /* the drivers are looked at themselves */
    double beside = larger(0, fabs(moved - ratio * then) - 2 * (1 + ratio) * h->solved_to) * h->dt / (h->dt + h->last);
    return pow(8. / 3 * 2 * beside * component_relax_miss(z, false) / (.2 * scale), 2. / 3);
}

/* The error of what a part keeps behind its own resistance: the current of a winding, the voltage on a capacitor or
   on the one inside a crystal. Between nets that sources hold it shows nowhere else. It counts like the net that
   would be there if the resistance were drawn beside the part. */
static double hidden_error(const Simulation *sim, const StepHistory *h, const StepHistory *rough_all,
                           const Component *p, const Vector *trial, double tol) {
    const Circuit *c = sim->circuit;
    const double *was = p->history.vc_was;
    int k = c->num_matrix_nodes + p->voltage_var_idx;
    if (component_real_transformer(p)) {
        double worst = 0;
        for (int i = 0; i < component_aux_count(p) - 2; i++) {
            const double ohms = component_winding_ohms(p, i);
            StepHistory amps = island_rough(sim, h, rough_all, k + i);
            amps.solved_to /= ohms;
            worst = larger(worst, step_error(sim, &amps, trial->data[k + i], k + i, -1,
                                             tol * allowed_with(sim, k + i, trial->data[k + i], SEEN_OF_ALL * island_top_of(sim, k + i) / ohms)));
        }
        return worst;
    }
    if (p->type == COMP_INDUCTOR && !p->props.inductor.ideal && p->props.inductor.dcr > 0 && p->voltage_var_idx >= 0) {
        StepHistory amps = island_rough(sim, h, rough_all, k);
        amps.solved_to /= p->props.inductor.dcr;
        return step_error(sim, &amps, trial->data[k], k, -1,
                          tol * allowed_with(sim, k, trial->data[k], SEEN_OF_ALL * island_top_of(sim, k) / p->props.inductor.dcr));
    }
    if (p->type == COMP_CRYSTAL && p->props.crystal.cs > 0 && p->voltage_var_idx >= 0) {
        StepHistory rk = island_rough(sim, h, rough_all, k);
        double next = p->cap_vc + h->dt / (2 * p->props.crystal.cs) * (trial->data[k] + sim->solution->data[k]);
        double v[] = {next, p->cap_vc, was[0], was[1]};
        return error_of(&rk, v, tol * (SEEN_OF_ALL * island_top_of(sim, k) + .005 * larger(larger(fabs(next), fabs(p->cap_vc)), .2 * p->history.vc_peak)));
    }
    bool behind = p->type == COMP_CAPACITOR ? !p->props.capacitor.ideal && (p->props.capacitor.esr > 0 || p->props.capacitor.esl > 0)
                : p->type == COMP_CAPACITOR_ELEC && !p->props.capacitor_elec.ideal && p->props.capacitor_elec.esr > 0;
    if (!behind || p->node_ids[0] < 0 || p->node_ids[1] < 0) return 0;
    int n[] = {c->node_map[p->node_ids[0]], c->node_map[p->node_ids[1]]};
    int rep = n[0] > 0 ? n[0] - 1 : (n[1] > 0 ? n[1] - 1 : -1);
    StepHistory rc = island_rough(sim, h, rough_all, rep);
    double now = 0, then = 0;
    for (int j = 0; j < 2; j++) {
        if (n[j] <= 0) continue;
        now += (j ? -1 : 1) * trial->data[n[j]-1];
        then += (j ? -1 : 1) * sim->solution->data[n[j]-1];
    }
    CapCompanion cc = component_cap_companion(p, h->dt, true, then, now);
    if (!(cc.Geq > 0)) return 0;
    double v[] = {cc.vc, p->cap_vc, was[0], was[1]};
    return error_of(&rc, v, tol * (SEEN_OF_NET * larger(fabs(now), fabs(then)) + SEEN_OF_ALL * island_top_of(sim, rep) +
                                   .005 * larger(larger(fabs(cc.vc), fabs(p->cap_vc)), .2 * p->history.vc_peak)));
}

typedef struct { const Vector *trial; StepHistory h, rough; double tol; } ErrorShare;

static void error_share(Simulation *sim, int share, const void *with) {
    const ErrorShare *s = with;
    const Vector *trial = s->trial;
    const StepHistory h = s->h, rough = s->rough;
    const double tol = s->tol;
    double worst = 0;
    int from, to;
    even_share(sim, sim->circuit->num_matrix_nodes, share, &from, &to);
    for (int i = from; i < to; ++i) {
        double b = sim->solution->data[i], c = trial->data[i];
        StepHistory ri = island_rough(sim, &h, &rough, i);
        if (sim->num_relax && sim->relax[i+1].fitted) {
            worst = larger(worst, relax_error(&ri, sim, trial, &sim->relax[i+1], sim->relax_restart, tol * allowed(sim, i, c)));
            continue;
        }
        double err = step_error(sim, &ri, c, i, -1, tol * allowed(sim, i, c));
        if (err > 1 && (sim->caps & CAP_FORCED_COIL)) {
            const Component *coil = forced_winding(sim, i);
            if (coil) {
                int k = sim->circuit->num_matrix_nodes + coil->voltage_var_idx;
                b = sim->solution->data[k];
                c = trial->data[k];
                double band = smaller(coil->props.inductor.i_coerc, coil->props.inductor.i_sat);
                double scale = tol * .005 * (band + larger(fabs(b), fabs(c)));
                /* Still resolve the narrowest feature of the loop. */
                err = larger(step_error(sim, &h, c, k, -1, scale), fabs(c-b) / (.1 * band));
            }
        }
        worst = larger(worst, err);
    }
    hand_of(sim, share)->worst = worst;
}

static double simulation_estimate_error(Simulation *sim, const Vector *trial, double dt, bool damped) {
    if (!sim->prev_step_solution || !(sim->last_step_dt > 0)) return 0;
    StepHistory h = {dt, sim->last_step_dt, sim->before_last_dt,
                     sim->older_solution && sim->smooth_steps >= 2 && sim->before_last_dt > 0, damped, 0};
    StepHistory rough = h;          /* for the nets, where the solver's own error can show */
    for (int i = 0; i < (h.smooth ? 4 : 3); i++) rough.solved_to = larger(rough.solved_to, sim->solved_to[i]);
    /* `.option reltol` scales what a step may leave; what resolves a feature (a hysteresis loop, a crossover)
       stays as it is. Without the option the factor is 1 and every scale below is what it was, to the bit. */
    double worst = 0, tol = sim->circuit->step_tolerance > 0 ? sim->circuit->step_tolerance : 1;
    share_out(sim, error_share, &(ErrorShare){trial, h, rough, tol});
    for (int i = 0; i < sim->hands; i++) worst = larger(worst, sim->hand[i].worst);
    const Circuit *circuit = sim->circuit;
    for (int hi = 0; hi < sim->num_hidden_err; hi++) {
        const Component *p = sim->parts[sim->hidden_err_idx[hi]].part;
        worst = larger(worst, hidden_error(sim, &h, &rough, p, trial, tol));
        /* A grounded output has zero voltage error even during a rapid
           current reversal. Resolve curvature on the class AB current
           scale and prevent a single step from jumping the crossover. */
        if (component_is_opamp(p->type) &&
            !p->props.opamp.ideal && p->props.opamp.crossover_i > 0 && p->voltage_var_idx >= 0) {
            int k = circuit->num_matrix_nodes + p->voltage_var_idx;
            double b = sim->solution->data[k], c = trial->data[k];
            double scale = p->props.opamp.crossover_i + smaller(fabs(b), fabs(c));
            worst = larger(worst, larger(step_error(sim, &h, c, k, -1, tol * .005 * scale), fabs(c-b) / (.25 * scale)));
        }
        /* Internal parasitic lead nodes of a Verilog-A model (behind R_S, R_D, R_G, R_B) sit on
           the scale of that device's own terminals, so microvolt substrate kicks on a 1.8 V ring
           are not chased to nanovolts while small-signal VA circuits still scale down cleanly. */
        if (p->type == COMP_VA) {
            double va_pin_peak = 0;
            for (int t = 0; t < p->num_terminals; t++) {
                int nid = p->node_ids[t];
                int row = (nid > 0 && nid < MAX_NODES) ? circuit->node_map[nid] - 1 : -1;
                if (row >= 0 && row < trial->size) {
                    va_pin_peak = larger(va_pin_peak, fabs(trial->data[row]));
                    va_pin_peak = larger(va_pin_peak, fabs(sim->solution->data[row]));
                    if (sim->peak && row < sim->peak->size)
                        va_pin_peak = larger(va_pin_peak, sim->peak->data[row]);
                }
            }
            for (int j = 0, r; (r = va_inner_row(p, j)) >= 0; j++) {
                int k = circuit->num_matrix_nodes + p->voltage_var_idx + r;
                StepHistory rk = island_rough(sim, &h, &rough, k);
                double floor = larger(SEEN_OF_ALL * island_top_of(sim, k), .005 * .1 * va_pin_peak);
                worst = larger(worst, step_error(sim, &rk, trial->data[k], k, -1,
                                                 tol * allowed_with(sim, k, trial->data[k], floor)));
            }
        }
        /* A lamp's filament heats in a tenth of a second and its resistance follows it fourteenfold, with no
           node voltage to show for it when the lamp sits across a source. A step may move it by 1 %. */
        if (p->type == COMP_LAMP && p->node_ids[0] >= 0 && p->node_ids[1] >= 0) {
            int plus = circuit->node_map[p->node_ids[0]], minus = circuit->node_map[p->node_ids[1]];
            double across = (plus > 0 ? trial->data[plus-1] : 0) - (minus > 0 ? trial->data[minus-1] : 0);
            worst = larger(worst, component_lamp_trial(p, across, dt) / (.01 * tol));
        }
        /* A common-mode swing can hide a sharp change in Vbe or Vbc.
           Measure the intrinsic base and collector, behind any series
           resistance, on the thermal voltage scale of each junction. */
        if (!component_is_bipolar(p->type)) continue;
        if (p->props.bjt.tf <= 0 && p->props.bjt.tr <= 0 &&
            p->props.bjt.cje <= 0 && p->props.bjt.cjc <= 0) continue;
        if (p->node_ids[0] < 0) continue;
        int inner = p->props.bjt.rb > 0 && !p->props.bjt.ideal ?
                    circuit->num_matrix_nodes + p->voltage_var_idx + 1 : 0;
        int base = inner ? inner : circuit->node_map[p->node_ids[0]];
        for (int j = 1; j <= 2; ++j) {
            if (p->node_ids[j] < 0) continue;
            int pin = j == 1 && inner && p->props.bjt.rc > 0 ? inner + 1 : circuit->node_map[p->node_ids[j]];
            double b = (base > 0 ? sim->solution->data[base-1] : 0) -
                       (pin > 0 ? sim->solution->data[pin-1] : 0);
            double c = (base > 0 ? trial->data[base-1] : 0) - (pin > 0 ? trial->data[pin-1] : 0);
            worst = larger(worst, step_error(sim, &h, c, base - 1, pin - 1, tol * (5e-5 + 2e-4 * larger(fabs(b), fabs(c)))));
        }
    }
    return worst;
}

#define MARGINS 64      /* comparisons of one formula that are followed */

/* The step to take when a jump is `due` away: to just short of it, or across it if that is all that is left. */
static double jump_aim(double due, double width) {
    return due <= 1.5 * width ? larger(due + .5 * width, width) : due - .5 * width;
}

/* Where in a trial step the first comparison of a formula turned over, as a share of the step, or 2 if none did.
   What it reads has jumped with it by the end of the step, so this is only roughly where. */
static double jump_in_trial(const Simulation *sim, const Vector *trial, double dt) {
    if (!(sim->caps & CAP_EXPR)) return 2;
    double first = 2, from[MARGINS], to[MARGINS];
    EACH_PART(sim, i, PART_DRIVES) {
        const Component *p = sim->parts[i].part;
        int n = component_margins(p, sim->solution, sim->time, from, MARGINS);
        if (!n || component_margins(p, trial, sim->time + dt, to, MARGINS) != n) continue;
        for (int k = 0; k < n; k++) {
            if ((from[k] > 0) == (to[k] > 0) || !isfinite(from[k]) || !isfinite(to[k])) continue;
            double all = fabs(from[k]) + fabs(to[k]);
            first = smaller(first, all > 0 ? fabs(from[k]) / all : 0);
        }
    }
    return first;
}

/* In how long the first comparison turns over if each goes on as it did over the last step, which has to have been
   a smooth one. INFINITY if none is on its way there. */
static double jump_due(const Simulation *sim) {
    double due = INFINITY, then[MARGINS], now[MARGINS];
    if (!(sim->caps & CAP_EXPR) || !sim->prev_step_solution || !(sim->last_step_dt > 0) || sim->smooth_steps < 1) return due;
    EACH_PART(sim, i, PART_DRIVES) {
        const Component *p = sim->parts[i].part;
        int n = component_margins(p, sim->solution, sim->time, now, MARGINS);
        if (!n || component_margins(p, sim->prev_step_solution, sim->time - sim->last_step_dt, then, MARGINS) != n)
            continue;
        for (int k = 0; k < n; k++) {
            if ((then[k] > 0) != (now[k] > 0) || !(fabs(now[k]) < fabs(then[k]))) continue;
            due = smaller(due, fabs(now[k]) * sim->last_step_dt / (fabs(then[k]) - fabs(now[k])));
        }
    }
    return due;
}

/* Stop at the next change of slope even when an entire pulse fits
   between output samples. Resolve the ramp itself with smaller steps.
   Ignore a boundary already reached to within roundoff. */
static double adaptive_step_limit(const Simulation *sim, double limit) {
    if (!(sim->caps & CAP_STEP_LIMIT)) return larger(MIN_INTERNAL_STEP, limit);
    double now = sim->time;
    double eps = larger(1e-6 * MIN_INTERNAL_STEP, 16 * DBL_EPSILON * fabs(now));
    for (int ti = 0; ti < sim->num_timed; ti++) {
        Component *p = sim->parts[sim->timed_idx[ti]].part;
        limit = smaller(limit, component_longest_step(p, now));
        if (p->type == COMP_PULSE_SOURCE || p->type == COMP_PULSE_CURRENT) {
            double period = p->props.pulse_source.period;
            if (!(period > 0) || p->props.pulse_source.v_high == p->props.pulse_source.v_low) continue;
            double t = now - p->props.pulse_source.delay;
            if (t < -eps) { limit = smaller(limit, -t); continue; }
            t = fmod(larger(0, t), period);
            if (period - t <= eps) t = 0;
            double rise = larger(0, p->props.pulse_source.rise_time);
            double fall = larger(0, p->props.pulse_source.fall_time);
            double width = p->props.pulse_source.pulse_width;
            if (p->type == COMP_PULSE_CURRENT || p->props.pulse_source.spice_timing) width += rise;
            else {
                rise = smaller(rise, width * .5);
                if (period > width) fall = smaller(fall, (period - width) * .5);
            }
            limit = smaller(limit, period - t);
            if (t + eps < rise) limit = smaller(limit, smaller(rise - t, rise / 24));
            else if (t + eps < width) limit = smaller(limit, width - t);
            else if (t + eps < width + fall) limit = smaller(limit, smaller(width + fall - t, fall / 24));
        } else if (p->type == COMP_PWL_SOURCE) {
            int n = p->props.pwl_source.num_points;
            double period, from = p->props.pwl_source.repeat_from, t = component_pwl_time(p, now, &period);
            if (period > 0) {
                if (from + period - t <= eps) t = from;
                limit = smaller(limit, from + period - t);
            }
            for (int j = 0; j < n; ++j) {
                double next = p->props.pwl_source.times[j];
                if (next <= t + eps) continue;
                limit = smaller(limit, next - t);
                if (j && p->props.pwl_source.values[j] != p->props.pwl_source.values[j-1])
                    limit = smaller(limit, (next - p->props.pwl_source.times[j-1]) / 24);
                break;
            }
        }
    }
    return larger(MIN_INTERNAL_STEP, limit);
}

/* The 25 C package rating sets Rth. Derate the available dissipation
   above 25 C without changing Rth a second time as ambient rises. */
static double bjt_rating_25(const Component *c) {
    return c->props.bjt.power_rating > 0 ? c->props.bjt.power_rating : .625;
}

double simulation_bjt_limit(const Component *c) {
    if (c->props.bjt.power_rating < 0) return -1;
    double max_t = c->thermal.max_temperature;
    double ambient = g_environment.temperature;
    double fraction = ambient > 25 && max_t > 25 ? larger(0, (max_t-ambient)/(max_t-25)) : 1;
    return bjt_rating_25(c) * fraction;
}

double simulation_terminal_power(Circuit *circuit, const Component *c) {
    double power = 0;
    for (int k = 0; k < c->num_terminals; k++) {
        Node *nk = circuit_get_node(circuit, c->node_ids[k]);
        if (nk) power += nk->voltage * c->terminal_current[k];
    }
    return power;
}

static double bjt_rb_power(const Component *c) {
    double ib = c->terminal_current[0];
    double rb = c->props.bjt.op_rb > 0 && (c->props.bjt.rbm > 0 || c->props.bjt.irb > 0) ?
                c->props.bjt.op_rb : c->props.bjt.rb;
    return c->props.bjt.ideal ? 0 : rb * ib * ib;
}

void simulation_record_bjt_power(const Simulation *sim, BjtPowerWindow *window) {
    double dt = sim->last_step_dt;
    window->duration += dt;
    for (int i = 0; i < sim->circuit->num_components; i++) {
        const Component *c = sim->circuit->components[i];
        if (component_is_bipolar(c->type) && c->thermal.max_temperature > 0) {
            /* Energy held by the junctions is neither lost nor a peak.
               Charging them must not flag a reactive load or a startup. */
            double watts = c->props.bjt.op_heat;
            window->energy[i] += watts * dt;
            window->peak[i] = larger(window->peak[i], watts);
            window->base_energy[i] += c->props.bjt.op_base_heat * dt;
            window->base_charge[i] += fabs(c->terminal_current[0]) * dt;
            window->rb_energy[i] += bjt_rb_power(c) * dt;
        }
    }
}

static bool bjt_report(Circuit *circuit, const BjtPowerWindow *window, bool rated, char *msg, size_t size) {
    if (window && !(window->duration > 0)) return false;
    /* Rank overloads by fraction of rating and unclassified readings
       by watts. A generic transistor has no implicit package threshold. */
    typedef struct { const Component *part; double watts, limit, score; int index; } Alert;
    Alert top[2] = {0};
    int count = 0;
    for (int i = 0; i < circuit->num_components; i++) {
        const Component *c = circuit->components[i];
        if (!component_is_bipolar(c->type)) continue;
        double limit = simulation_bjt_limit(c);
        if (rated != (limit >= 0)) continue;
        double power = window ? window->energy[i] / window->duration : c->props.bjt.op_heat;
        if (!(power > (rated ? limit : 0))) continue;
        count++;
        Alert a = {c, power, limit, rated ? power/larger(limit, 1e-15) : power, i};
        for (int j = 0; j < 2; j++) {
            if (!top[j].part || a.score > top[j].score) {
                if (j == 0) top[1] = top[0];
                top[j] = a;
                break;
            }
        }
    }
    if (!count) return false;
    int n = snprintf(msg, size, "BJT %s", rated ? "OVERLOAD" : "DISSIPATION");
    for (int j = 0; j < 2 && top[j].part && n >= 0 && (size_t)n < size; j++) {
        const Alert *a = &top[j];
        const char *label = a->part->label[0] ? a->part->label : "transistor";
        char basis[32] = "rating unknown";
        if (rated) snprintf(basis, sizeof basis, "> %.3g W", a->limit);
        n += snprintf(msg+n, size-n, "%s%s %.3g W%s %s", j ? ", " : "  ", label, a->watts,
                      window ? " mean" : "", basis);
        if (window && n >= 0 && (size_t)n < size)
            n += snprintf(msg+n, size-n, " (peak %.3g W)", window->peak[a->index]);
        double base = window ? window->base_energy[a->index] / window->duration
                             : a->part->props.bjt.op_base_heat;
        if (base > .5 * a->watts && n >= 0 && (size_t)n < size) {
            double ib = window ? window->base_charge[a->index] / window->duration
                               : fabs(a->part->terminal_current[0]);
            n += snprintf(msg+n, size-n, " (%sbase %.3g mA)", window ? "mean " : "", 1000*ib);
            double rb = window ? window->rb_energy[a->index] / window->duration : bjt_rb_power(a->part);
            if (rb > 0 && n >= 0 && (size_t)n < size)
                n += snprintf(msg+n, size-n, " incl. %.3g W in Rb", rb);
        }
    }
    if (count > 2 && n >= 0 && (size_t)n < size) snprintf(msg+n, size-n, " (+%d)", count-2);
    return true;
}

bool simulation_bjt_overload(Circuit *circuit, char *msg, size_t size) {
    return bjt_report(circuit, NULL, true, msg, size);
}

bool simulation_bjt_mean_overload(Circuit *circuit, const BjtPowerWindow *window, char *msg, size_t size) {
    return bjt_report(circuit, window, true, msg, size);
}

bool simulation_bjt_unrated(Circuit *circuit, const BjtPowerWindow *window, char *msg, size_t size) {
    return bjt_report(circuit, window, false, msg, size);
}

/* The watts a part stands for good: its own rating wherever it has one, and one by its type where it has none.
   1e12 is a part without a limit. */
double simulation_heat_rating(const Component *c) {
    switch (c->type) {
        case COMP_RESISTOR:
            /* An HP load is a power-system model, not a part on a bench: it carries
               kiloamps by construction and render.c already exempts it from the warning. */
            return c->props.resistor.high_power ? 1e12 : c->props.resistor.power_rating > 0 ? c->props.resistor.power_rating : 0.25;
        case COMP_LAMP:
            if (!c->props.lamp.ideal) return 1e12;          /* its filament's temperature is the limit */
            return c->props.lamp.power_rating > 0 ? c->props.lamp.power_rating : 0.5;
        case COMP_NPN_BJT: case COMP_NPN_DARLINGTON:
        case COMP_PNP_BJT: case COMP_PNP_DARLINGTON:
            return simulation_bjt_limit(c);
        case COMP_LED:
            return 0.1;                                     /* 100 mW, typical */
        case COMP_DIODE:
            return component_diode_watts(c);
        case COMP_INDUCTOR: case COMP_TRANSFORMER: case COMP_TRANSFORMER_CT:
            return 1e12;                                    /* what a winding stands depends on a frame nobody named */
        default:
            return 0.5;
    }
}

/* expm1(-dt / tau). Most parts warm up at the same pace, so the last ones worked out are kept. */
static double settled_part(double dt, double tau) {
    static PER_THREAD struct { double dt, tau, part; } kept[64];
    int k = drawer_of(tau);
    if (kept[k].dt != dt || kept[k].tau != tau) {
        kept[k].dt = dt;
        kept[k].tau = tau;
        kept[k].part = expm1(-dt / tau);
    }
    return kept[k].part;
}

// Update thermal state for all components - calculates temperature rise and damage
/* `dt` seconds at a power that holds still. False for a part without a package to judge it by. */
static bool warm_up(Component *c, double power, double dt) {
    /* A rating limits heat, and what a part is made of evens heat out. On top of the 1 A it carries for good,
       a 1N4001 takes 30 A for a half-cycle. Judged on each peak, a diode with 36 mW in it on average was
       destroyed for want of half a watt. A tenth of a second fits both that and the 1 A a 1N4148 takes for
       a second. */
    const double evens_out = 0.1;
    if (c->thermal.mean_power != power)
        c->thermal.mean_power += (c->thermal.mean_power - power) * settled_part(dt, evens_out);

    /* Keep measuring power for a generic netlist transistor. Without
       a package there is no basis for a temperature or failure time. */
    bool bjt = component_is_bipolar(c->type);
    if (bjt && c->props.bjt.power_rating < 0) return false;
    if (bjt) c->thermal.thermal_resistance = (c->thermal.max_temperature-25)/bjt_rating_25(c);

    // Calculate temperature change using thermal model
    // dT/dt = (P - (T - T_ambient) / R_thermal) / C_thermal
    double thermal_resistance = c->thermal.thermal_resistance;
    double thermal_mass = c->thermal.thermal_mass;
    // Use global environment temperature for ambient
    double ambient = g_environment.temperature;

    if (component_mos_self_heating(c)) {
        advance_junction(c, dt);
    } else if (thermal_mass > 0 && thermal_resistance > 0) {
        /* Exact for heat that holds still over the step. Taken one slope at a time, a megawatt part with its
           small thermal resistance overshot further with each step and melted at a fifth of its rating. */
        const double settles = larger(thermal_mass * thermal_resistance, evens_out);
        double diff_t = c->thermal.temperature - ambient - power * thermal_resistance;
        if (diff_t != 0.0)
            c->thermal.temperature += diff_t * settled_part(dt, settles);

        // Clamp to reasonable range
        if (c->thermal.temperature < ambient) {
            c->thermal.temperature = ambient;
        }
    }

    if (c->type == COMP_LAMP && component_lamp_kelvin(c) > 0) c->thermal.temperature = component_lamp_kelvin(c) - 273.15;
    return true;
}

/* Only a part that heat_share() has a model for ever has a mean power. */
void simulation_replay_heat(Component *c, double watts, double dt) {
    if (c->thermal.mean_power > 0 && !c->thermal.failed && !component_mos_self_heating(c)) warm_up(c, watts, dt);
}

static void heat_share(Simulation *sim, int h, const void *with) {
    Circuit *circuit = sim->circuit;
    const double dt = *(const double *)with;
    Hand *hand = hand_of(sim, h);
    int from, to;
    sheet_share(sim, h, &from, &to);
    hand->num_left = 0;
    for (int i = from; i < to; i++) {
        Component *c = circuit->components[i];
        if (!c || !in_share(component_shares(c), h)) continue;

        // Skip components without thermal modeling
        if (c->thermal.max_temperature <= 0) continue;

        /* What the part is actually dissipating, right now.

           Every branch of this switch used to read c->thermal.power_dissipated and the bottom of
           the loop then wrote the same field back - so the value it damaged parts on was the one
           it had computed from itself, which is zero and stays zero. Nothing has ever burned.
           The overload WARNING worked the whole time, because render.c reads
           props.resistor.power_dissipated, which circuit_update_voltages computes properly every
           step; the two were simply different fields and only one of them was ever filled in.

           These read what circuit_update_voltages has just left fresh, which is why they do not
           use terminal currents: those are recovered by re-stamping every device and are only
           computed when the flow display asks, so at this point in a step they can be a frame
           old. Voltage across a part and its own resistance are current. */
        double power = 0.0;
        switch (c->type) {
            case COMP_RESISTOR:
                power = c->props.resistor.power_dissipated;
                break;
            case COMP_LAMP: {
                Node *a = circuit_get_node(circuit, c->node_ids[0]);
                Node *b = circuit_get_node(circuit, c->node_ids[1]);
                double R = component_lamp_ohms(c);
                if (a && b && R > 0) { double v = a->voltage - b->voltage; power = v * v / R; }
                /* A filament is judged by its own temperature, against the 3695 K tungsten melts at: cold, it
                   draws many times its rating for a moment, and that is no overload. */
                c->thermal.max_temperature = c->props.lamp.ideal ? 150.0 : 3695.0 - 273.15;
                break;
            }
            /* Conduction only, like the MOSFET below. Clipping terminal power at zero kept the
               energy that charges a junction and dropped the energy it gives back. This is read
               out with the terminal currents, which are recovered by re-stamping each device -
               so the caller refreshes them when a part like this is on the sheet. */
            case COMP_NPN_BJT: case COMP_NPN_DARLINGTON:
            case COMP_PNP_BJT: case COMP_PNP_DARLINGTON:
                power = larger(0, c->props.bjt.op_heat);
                break;
            case COMP_NMOS:
            case COMP_PMOS:
                power = larger(0, c->props.mosfet.op_id * c->props.mosfet.op_vds);
                break;
            case COMP_MOS_BSIM3:
                power = larger(0, c->props.bsim3.op_heat);
                break;
            case COMP_CAPACITOR:
            case COMP_CAPACITOR_ELEC: {
                bool ceramic = c->type == COMP_CAPACITOR;
                if (ceramic ? c->props.capacitor.ideal : c->props.capacitor_elec.ideal) break;
                double r = ceramic ? c->props.capacitor.esr : c->props.capacitor_elec.esr;
                double leak = ceramic ? c->props.capacitor.leakage : c->props.capacitor_elec.leakage;
                power = c->trap_i_prev * c->trap_i_prev * larger(0, r);
                if (ceramic) for (int j = 0; j < 3; ++j) {
                    double v = c->history.loss_v[j], loss = c->props.capacitor.loss_r[j];
                    if (loss > 0) power += v*v / loss;
                }
                Node *a = circuit_get_node(circuit, c->node_ids[0]);
                Node *b = circuit_get_node(circuit, c->node_ids[1]);
                if (leak > 0 && a && b) {
                    double v = a->voltage - b->voltage;
                    power += v*v / leak;
                }
                break;
            }
            case COMP_INDUCTOR: {
                if (c->props.inductor.ideal) continue;
                Node *a = circuit_get_node(circuit, c->node_ids[0]);
                Node *b = circuit_get_node(circuit, c->node_ids[1]);
                if (!a || !b) continue;
                double amps = c->terminal_current[0], r = larger(0, c->props.inductor.dcr);
                double vm = a->voltage - b->voltage - amps*r;
                power = amps*amps*r;
                if (c->props.inductor.i_coerc > 0) power += c->history.core.watts;
                if (c->props.inductor.r_parallel > 0)
                    power += vm*vm/c->props.inductor.r_parallel;
                /* No winding power rating is specified. Report copper
                   and core watts without imposing a generic failure limit. */
                c->thermal.power_dissipated = power;
                continue;
            }
            case COMP_TRANSFORMER: case COMP_TRANSFORMER_CT: {      /* like a winding: watts, and no limit to them */
                if (c->props.transformer.ideal) continue;
                const double amps[] = {c->terminal_current[0], c->terminal_current[2], -c->terminal_current[4]};
                double volts[4] = {0};
                for (int t = 0; t < 4; t++) {
                    Node *end = circuit_get_node(circuit, c->node_ids[t]);
                    if (end) volts[t] = end->voltage;
                }
                c->thermal.power_dissipated = component_transformer_heat(c, amps, volts[0] - volts[1], volts[2] - volts[3]);
                continue;
            }
            case COMP_LED: {
                /* Its own current, recomputed from the converged solution one function earlier,
                   times the drop across it. */
                Node *a = circuit_get_node(circuit, c->node_ids[0]);
                Node *b = circuit_get_node(circuit, c->node_ids[1]);
                if (a && b) power = fabs((a->voltage - b->voltage) * c->props.led.current);
                break;
            }
            case COMP_DIODE:
            case COMP_ZENER:
            case COMP_SCHOTTKY:
                power = larger(0, c->thermal.conduction);
                break;
            default:
                continue;  // No thermal model for this component
        }

        // Skip if already failed
        if (c->thermal.failed) {
            // Update smoke particles
            if (c->thermal.smoke_active) {
                for (int s = 0; s < c->thermal.num_smoke; s++) {
                    SmokeParticle *p = &c->thermal.smoke[s];
                    // Move particle upward with some randomness
                    p->vy -= 0.5f * (float)dt;  // Gravity affects rising smoke
                    p->x += p->vx * (float)dt;
                    p->y += p->vy * (float)dt;
                    p->life -= (float)dt * 0.5f;  // Decay over ~2 seconds
                    p->alpha = (uint8_t)(p->life * 200);
                    p->size += (float)dt * 2.0f;  // Expand as it rises
                }
                // Remove dead particles
                int alive = 0;
                for (int s = 0; s < c->thermal.num_smoke; s++) {
                    if (c->thermal.smoke[s].life > 0) {
                        if (alive != s) {
                            c->thermal.smoke[alive] = c->thermal.smoke[s];
                        }
                        alive++;
                    }
                }
                c->thermal.num_smoke = alive;
                if (alive == 0) {
                    c->thermal.smoke_active = false;
                }
            }
            continue;
        }

        // Store power for thermal visualization
        c->thermal.power_dissipated = power;

        if (!warm_up(c, power, dt)) continue;
        const bool bjt = component_is_bipolar(c->type), self_heating = component_mos_self_heating(c);

        /* The part's OWN rating wherever it has one, and only a per-type default where it does
           not. This was a flat 0.25 W for every resistor no matter what its rating said, which
           put the damage model and the overload warning on different numbers: render.c has
           always divided by props.resistor.power_rating, so a 5 W resistor at 1 W drew no
           warning and accumulated damage anyway, and a part explicitly rated for the job burned
           because the model never looked. A rating is the number the user set; the default is
           what to assume when they have not. */
        const double power_rating = simulation_heat_rating(c);

        // Accumulate damage if over temperature or power limit
        double damage_rate = 0.0;

        /* Thermal resistance follows the rating, because that is what a rating MEANS: the power
           at which the part reaches its maximum temperature in still air. R_th = (T_max - T_amb)
           / P_rated gives 520 C/W for a quarter-watt through-hole resistor and 1.3 C/W for a
           100 W part, which are the right orders for a bare part and a heatsinked one.

           A fixed 100 C/W for everything meant the rating and the temperature limit disagreed:
           a part explicitly rated 100 W still cooked at 10 W, because it was being cooled like a
           quarter-watt part. Now a part at exactly its rating sits at exactly its limit, and the
           two ways of being overloaded agree with each other by construction. */
        if (!self_heating && !bjt && power_rating > 0 && power_rating < 1e11 &&
            c->thermal.max_temperature > c->thermal.ambient_temperature) {
            double r_th = (c->thermal.max_temperature - c->thermal.ambient_temperature) / power_rating;
            if (r_th > 0 && isfinite(r_th)) c->thermal.thermal_resistance = r_th;
        }

        // Temperature-based damage
        if (c->thermal.temperature > c->thermal.max_temperature) {
            double over_temp = c->thermal.temperature - c->thermal.max_temperature;
            damage_rate = over_temp / 50.0;  // Full damage in ~50°C over limit
        }

        // Power-based damage (exceeding rated power)
        if (!self_heating && power_rating > 0 && c->thermal.mean_power > power_rating * c->thermal.damage_threshold) {
            double over_power = (c->thermal.mean_power - power_rating) / power_rating;
            damage_rate = larger(damage_rate, over_power * 0.5);  // Scale with overpower
        }

        /* An electrolytic's own limit is a voltage. Past it, the same rule as past a power rating: the share
           it is over, halved, each second. Which way it then fails is not modelled: it is marked and smokes,
           and goes on as a capacitor. Reverse voltage is not judged. */
        if (c->type == COMP_CAPACITOR_ELEC && c->props.capacitor_elec.max_voltage > 0) {
            const Node *plus = circuit_get_node(circuit, c->node_ids[0]), *minus = circuit_get_node(circuit, c->node_ids[1]);
            double over = plus && minus ? fabs(plus->voltage - minus->voltage) / c->props.capacitor_elec.max_voltage - 1 : 0;
            if (over > 0) damage_rate = larger(damage_rate, over * 0.5);
        }

        // Accumulate damage over time
        if (damage_rate > 0) {
            c->thermal.damage += damage_rate * dt;

            // Component fails when damage reaches 1.0
            if (c->thermal.damage >= 1.0) {
                push_index(&hand->left, &hand->num_left, &hand->left_room, i);
            }
        }
    }
}

/* Returns whether a part has burned out in this step. */
static bool thermal_update_components(Simulation *sim, double dt, double sim_time) {
    bool burned = false;
    sim->hand[CREW_SHARES].num_left = 0;
    share_parts(sim, sim->rest_sheet, heat_share, &dt);
    for (int last = -1;;) {                     /* in the order of the parts, because the smoke is drawn by lot */
        int next = sim->circuit->num_components;
        const Hand *hand;
        for (int k = 0; (hand = each_hand(sim, k)) != NULL; k++)
            for (int i = 0; i < hand->num_left; i++) if (hand->left[i] > last && hand->left[i] < next) next = hand->left[i];
        if (next == sim->circuit->num_components) break;
        last = next;
        Component *c = sim->circuit->components[next];
        c->thermal.damage = 1.0;
        c->thermal.failed = burned = true;
        c->thermal.failure_time = sim_time;
        c->thermal.smoke_active = true;

        // Spawn initial smoke particles
        c->thermal.num_smoke = MAX_SMOKE_PARTICLES;
        for (int s = 0; s < MAX_SMOKE_PARTICLES; s++) {
            SmokeParticle *p = &c->thermal.smoke[s];
            p->x = (float)(rand() % 20 - 10);  // Random offset
            p->y = (float)(rand() % 10 - 5);
            p->vx = (float)(rand() % 20 - 10) * 0.5f;
            p->vy = (float)(rand() % 10 + 10) * -2.0f;  // Rise upward
            p->life = 1.0f + (float)(rand() % 50) / 100.0f;
            p->size = 3.0f + (float)(rand() % 5);
            p->alpha = 200;
        }
    }
    return burned;
}

// Post-solve hard clamping for opamp outputs
// This clamps opamp outputs to their rail voltages after the solver completes.
// Unlike soft clamping during matrix assembly, this approach:
// 1. Lets the solver work without numerical instability
// 2. Hard clamps outputs regardless of how far they've diverged
// 3. Works correctly for high-gain positive feedback circuits (oscillators)
static void simulation_clamp_opamps(Simulation *sim, double dt) {
    Circuit *circuit = sim->circuit;
    Vector *solution = sim->solution;
    if (!circuit || !solution) return;

    // Voltage-source auxiliary variables live after all node voltages
    int num_nodes = circuit->num_matrix_nodes;

    EACH_PART(sim, i, PART_KEEPS) {
        Component *comp = sim->parts[i].part;

        // All VCVS-style op-amp models: ideal, flipped-symbol and realistic
        if (!component_is_opamp(comp->type)) continue;

        // Output is terminal 2 for every op-amp symbol. node_ids[] holds circuit node IDs;
        // the solution vector is indexed by matrix index, so map through node_map.
        int out_id = comp->node_ids[2];
        if (out_id < 0 || out_id >= MAX_NODES) continue;
        int out_idx = circuit->node_map[out_id];
        if (out_idx <= 0) continue;  // Unconnected or ground

        // Get rail voltages from opamp properties
        double vmax = comp->props.opamp.vmax;
        double vmin = comp->props.opamp.vmin;
        if (!(vmax > vmin)) continue;  // Rails not configured

        // Get the opamp's voltage variable index (VCVS auxiliary variable)
        // This is stored after all nodes in the solution vector
        int volt_var_idx = num_nodes + comp->voltage_var_idx;
        if (comp->voltage_var_idx < 0 || volt_var_idx >= solution->size) continue;
        if (out_idx - 1 >= solution->size) continue;

        double v_out_var = vector_get(solution, out_idx - 1);
        // The auxiliary unknown is current. Only the node is a voltage.
        double clamped_value = v_out_var;  // Use voltage variable as source of truth
        if (v_out_var > vmax) {
            clamped_value = vmax;
        } else if (v_out_var < vmin) {
            clamped_value = vmin;
        }

        /* The slew-rate limit lives in the stamp (opamp_slew_pin), so the solved node and its
           branch currents stay consistent; here we only carry the output forward. */
        /* A finite-output-resistance driver has already limited its internal
           source. Never overwrite a pin driven by another branch. */
        if (clamped_value != v_out_var && (comp->props.opamp.ideal || comp->props.opamp.r_out <= 0))
            vector_set(solution, out_idx - 1, clamped_value);
        comp->props.opamp.prev_output = clamped_value;   // one update per accepted solve; the stamp slews from it
        // Keep the slew decision for readback until the next solve.
    }
}

/* ---- What happens between two samples ----
 *
 * The solver steps as finely as a spike needs and the record keeps one value per sample, or one in many. So the lowest
 * and the highest of every probe go along with it. They cost a comparison or two per probe and accepted step.
 */
void probe_range_join(ProbeRange *range, const ProbeRange *other) {
    if (other->low < range->low) { range->low = other->low; range->low_at = other->low_at; }
    if (other->high > range->high) { range->high = other->high; range->high_at = other->high_at; }
}

ProbeRange probe_range_over(const double *times, const double *values, const ProbeRange *ranges, int n) {
    ProbeRange all = {0};
    for (int i = 0; i < n; i++) {
        const double at = times ? times[i] : 0;
        const ProbeRange point = { values[i], values[i], at, at };
        if (i) probe_range_join(&all, &point);
        else all = point;
        if (ranges) probe_range_join(&all, &ranges[i]);
    }
    return all;
}

/* A switch that cuts off a coil makes megavolts for a few picoseconds, across a contact that no arc jumps here. They are
   recorded, drawn and measured. But a scale made for them shows nothing else, so from a kilovolt up, a peak twenty times
   what any sample reaches is left to run off the screen: the rest could be less than a tenth of a division high. */
ProbeRange probe_range_to_fit(const double *values, const ProbeRange *ranges, int n) {
    ProbeRange all = probe_range_over(NULL, values, NULL, n);
    const double most = larger(1e3, 20 * larger(fabs(all.low), fabs(all.high)));
    for (int i = 0; ranges && i < n; i++) {
        if (ranges[i].low >= -most) all.low = smaller(all.low, ranges[i].low);
        if (ranges[i].high <= most) all.high = larger(all.high, ranges[i].high);
    }
    return all;
}

int probe_range_corners(const ProbeRange *range, double t0, double v0, double t1, double v1, double t[2], double v[2]) {
    int n = 0;
    if (range->low < smaller(v0, v1)) { t[n] = CLAMP(range->low_at, t0, t1); v[n++] = range->low; }
    if (range->high > larger(v0, v1)) { t[n] = CLAMP(range->high_at, t0, t1); v[n++] = range->high; }
    if (n == 2 && t[1] < t[0]) {
        double at = t[0], was = v[0];
        t[0] = t[1]; v[0] = v[1];
        t[1] = at; v[1] = was;
    }
    return n;
}

static void note_value(Simulation *sim, int p, double v, double at) {
    ProbeRange *r = &sim->sample_range[p];
    if (v < r->low) { r->low = v; r->low_at = at; }
    if (v > r->high) { r->high = v; r->high_at = at; }
    if (v < sim->probe_min[p]) sim->probe_min[p] = v;
    if (v > sim->probe_max[p]) sim->probe_max[p] = v;
}

/* Called once for every accepted step, and for no rejected one.
   The instant in which something jumps is a step whose length we picked, not one the circuit asked for. Where a switch
   cuts off a coil that has no other way on for its current, the voltage in that instant is L times the current over the
   length, 40 kV in one run and 170 kV in the next. So what an instant gives counts only if the step after it bears it
   out, by keeping at least half of the change. A kick that dies away through a resistor does. If it does not, and is
   as short, it may hold a rest of the same impulse and has to be borne out in turn. A step that is as short because a
   source turns a corner at its end, or because its error asked for it, counts as it is. */
static double event_width(const Simulation *sim);
static void note_probes(Simulation *sim) {
    const Circuit *c = sim->circuit;
    const bool first = sim->integration_steps == 1;
    const bool inside = !first && sim->mid_sample, brief = sim->last_step_dt <= 2.001 * event_width(sim);
    for (int p = 0; p < c->num_probes; ++p) {
        const double v = c->probes[p].voltage;
        if (!sim->sample_open) sim->sample_range[p] = (ProbeRange){ INFINITY, -INFINITY, sim->time, sim->time };
        if (first) { sim->probe_min[p] = INFINITY; sim->probe_max[p] = -INFINITY; }
        const bool held = sim->doubt_open[p] && fabs(sim->probe_doubt[p] - v) <= fabs(v - sim->probe_seen[p]);
        if (held) {
            note_value(sim, p, sim->probe_doubt[p], sim->doubt_at);
            sim->probe_seen[p] = sim->probe_doubt[p];
        }
        sim->doubt_open[p] = inside && (sim->step_picked || (sim->doubt_open[p] && !held && brief));
        if (sim->doubt_open[p]) sim->probe_doubt[p] = v;
        else {
            note_value(sim, p, v, sim->time);
            sim->probe_seen[p] = v;
        }
    }
    sim->sample_open = sim->mid_sample;
    sim->doubt_at = sim->time;
}

void simulation_join_point(Simulation *sim, const ProbeRange *ranges) {
    for (int p = 0; p < MAX_PROBES; p++) {
        if (sim->point_open) probe_range_join(&sim->point_range[p], &ranges[p]);
        else sim->point_range[p] = ranges[p];
    }
    sim->point_open = true;
}

void simulation_record_point(Simulation *sim, double time, const double *values, const ProbeRange *ranges) {
    int at = (sim->history_start + sim->history_count) % MAX_HISTORY;
    sim->history[at].time = time;
    for (int p = 0; p < MAX_PROBES; p++) {
        sim->history[at].values[p] = values[p];
        sim->history_range[at][p] = ranges ? ranges[p] : (ProbeRange){ values[p], values[p], time, time };
    }
    if (sim->history_count < MAX_HISTORY) sim->history_count++;
    else sim->history_start = (sim->history_start + 1) % MAX_HISTORY;
    sim->point_open = false;
}

void simulation_clear_history(Simulation *sim) {
    sim->history_count = sim->history_start = 0;
    sim->sample_open = sim->point_open = false;
    memset(sim->doubt_open, 0, sizeof sim->doubt_open);
}

/* Keeps one recorded point in `every`. What the others saw goes to the next one that stays, or to the one to come. */
static bool thin_history(Simulation *sim, int every) {
    int kept = (sim->history_count + every - 1) / every, n = 0;
    HistoryPoint *points = malloc((size_t)kept * sizeof *points);
    ProbeRange (*ranges)[MAX_PROBES] = malloc((size_t)kept * sizeof *ranges);
    if (!points || !ranges) { free(points); free(ranges); return false; }
    ProbeRange seen[MAX_PROBES];
    for (int i = 0; i < sim->history_count; i++) {
        int at = (sim->history_start + i) % MAX_HISTORY;
        if (i % every == 1) memcpy(seen, sim->history_range[at], sizeof seen);
        else if (i) for (int p = 0; p < MAX_PROBES; p++) probe_range_join(&seen[p], &sim->history_range[at][p]);
        if (i % every) continue;
        points[n] = sim->history[at];
        memcpy(ranges[n++], i ? seen : sim->history_range[at], sizeof seen);
    }
    if ((sim->history_count - 1) % every) simulation_join_point(sim, seen);
    memcpy(sim->history, points, (size_t)n * sizeof *points);
    memcpy(sim->history_range, ranges, (size_t)n * sizeof *ranges);
    free(points);
    free(ranges);
    sim->history_start = 0;
    sim->history_count = n;
    return true;
}

// Decimation factor that makes MAX_HISTORY samples cover history_target_span, limited so the
// fastest fixed-frequency source still gets >= 20 recorded samples per cycle.
static int simulation_compute_decimation(Simulation *sim) {
    Circuit *circuit = sim->circuit;
    double raw_span = MAX_HISTORY * sim->time_step;
    int factor = 1;
    if (sim->history_target_span > raw_span && sim->time_step > 0) {
        factor = (int)ceil(sim->history_target_span / raw_span);
        if (factor < 1) factor = 1;
        if (factor > 1000000) factor = 1000000;
    }

    double max_freq = 0;
    for (int i = 0; i < circuit->num_components; i++) {
        Component *c = circuit->components[i];
        if (!c) continue;
        double freq = 0;
        const SweepConfig *sweep = component_frequency_sweep(c, &freq);
        if (sweep && sweep->enabled) freq = larger(freq, larger(sweep->start_value, sweep->end_value));
        if (freq > max_freq) max_freq = freq;
    }
    if (max_freq > 0) {
        double max_effective_dt = (1.0 / max_freq) / 20.0;
        int max_decimate = (int)(max_effective_dt / sim->time_step);
        if (max_decimate < 1) max_decimate = 1;
        if (factor > max_decimate) factor = max_decimate;
    }
    return factor;
}

void simulation_set_history_span(Simulation *sim, double span_seconds) {
    if (!sim || !sim->circuit || span_seconds <= 0) return;
    if (fabs(span_seconds - sim->history_target_span) < 1e-15) return;
    sim->history_target_span = span_seconds;
    if (sim->history_decimate_factor > 0 && sim->time_step >= MIN_TIME_STEP &&
        simulation_compute_decimation(sim) != sim->history_decimate_factor) {
        sim->history_prev_factor = sim->history_decimate_factor;
        sim->history_decimate_factor = 0;   // recompute on the next step, keeping what is recorded
    }
}

// ---------------------------------------------------------------------------
// Current-flow display support
// ---------------------------------------------------------------------------

/* One part at a time is stamped here. A large matrix knows its entries, and they are all that part's. */
static void clear_row(Matrix *A, Vector *b, int row) {
    if (row < 0 || row >= A->rows) return;
    if (A->used) matrix_zero(A);
    else {
        memset(A->cell + 2 * (size_t)row * A->cols, 0, 2 * (size_t)A->cols * sizeof(double));
    }
    vector_set(b, row, 0.0);
}

/* The current that leaves a node into whatever is stamped on its row. */
static double row_current(const Matrix *A, const Vector *b, const Vector *x, int row) {
    int first = row * A->cols;
    double sum = -b->data[row];
    if (A->used) {
        for (int e = 0; e < A->uses; e++) {
            int j = A->used[e] - first;
            if (j >= 0 && j < A->cols) sum += A->cell[2 * e] * x->data[j];
        }
        return sum;
    }
    const double *a = A->cell + 2 * first;      /* a[2j] is column j */
    for (int j = 0; j < A->cols; j++)
        if (a[2 * j] != 0.0) sum += a[2 * j] * x->data[j];
    return sum;
}

/* Only the resistive paths of a transistor or a diode make heat: the series
   resistances, the junction currents and the transport current.
   Stamp those alone, at the linearization of the accepted step, and sum
   voltage times residual over the device's rows including the intrinsic nodes.
   Terminal power also carries junction charge. That energy can return,
   and between ideal sources its rate grows without limit as dt shrinks. */
static void junction_read_heat(const Simulation *sim, Component *c, Matrix *A, Vector *b, Vector *lin) {
    Circuit *circuit = sim->circuit;
    bool diode = c->num_terminals == 2;
    int nodes = circuit->num_matrix_nodes, row[5];   /* base, collector, emitter, intrinsic base and collector */
    for (int k = 0; k < 3; k++) {
        int id = k < c->num_terminals ? c->node_ids[k] : -1;
        row[k] = (id >= 0 && id < MAX_NODES) ? circuit->node_map[id] - 1 : -1;
    }
    int inner = diode ? 0 : component_aux_count(c);
    for (int k = 0; k < 2; k++) row[3+k] = k < inner ? nodes + c->voltage_var_idx + k : -1;
    for (int k = 0; k < 5; k++) clear_row(A, b, row[k]);
    Vector *previous = g_stamp_prev_step;
    g_stamp_prev_step = NULL;    /* no stored charge, as at an operating point */
    g_stamp_read_only = true;
    component_stamp(c, A, b, circuit->node_map, nodes, 0, lin, 1e9);
    g_stamp_read_only = false;
    g_stamp_prev_step = previous;

    double v[5] = {0}, amps[5] = {0}, heat = 0, sum = 0;
    for (int k = 0; k < 5; k++) {
        if (row[k] < 0) continue;
        v[k] = vector_get(sim->solution, row[k]);
        bool shared = false;
        for (int j = 0; j < k; j++) shared = shared || row[j] == row[k];
        if (shared) continue;
        amps[k] = row_current(A, b, sim->solution, row[k]);
        heat += v[k] * amps[k];
        sum += amps[k];
    }
    if (diode) { c->thermal.conduction = heat; return; }
    c->props.bjt.op_heat = heat;
    /* A tied base shares its residual with the other pin. The combined
       current still gives correct total watts but not the base's part. */
    if (row[0] == row[1] || row[0] == row[2]) c->props.bjt.op_base_heat = 0;
    else {
        if (row[0] < 0) amps[0] = -sum;
        c->props.bjt.op_base_heat = (v[0] - v[2]) * amps[0] + (row[3] < 0 ? 0 : (v[3] - v[2]) * amps[3]);
    }
}

// Re-stamp each component alone at the converged solution and read its KCL residual:
//   r = A_k * x - b_k  ->  r[node row] = current leaving that node into the component.
// Storage elements use prev_step_solution as their memory, so the capacitor current is the
// true C*dv/dt of the last step. Aux (voltage-source) rows are ignored; a single grounded
// terminal gets the negated sum of the others (charge conservation).
//
// `sheet` leaves out what is inside the blocks. A model of hundreds of parts would take as long to
// read as to solve, and nothing in it burns.
/* Parts whose heat or recorded power comes from what the readout of their currents finds: the ones
   heat_share() has a model for, less those it heats from their voltage alone */
/* Parts whose power in heat_share() depends on what read_currents() computes
   (op_heat, thermal.conduction, or non-ideal inductor terminal_current[0]). Capacitors read
   trap_i_prev and MOSFETs already refresh op_id/op_vds/op_heat during the final Newton stamp. */
static bool heat_reads_currents(const Component *c) {
    switch (c->type) {
        case COMP_NPN_BJT: case COMP_PNP_BJT: case COMP_NPN_DARLINGTON: case COMP_PNP_DARLINGTON:
            return true;
        case COMP_DIODE: case COMP_ZENER: case COMP_SCHOTTKY:
            return c->thermal.max_temperature > 0;
        case COMP_INDUCTOR:
            return !c->props.inductor.ideal && c->thermal.max_temperature > 0;
        case COMP_TRANSFORMER: case COMP_TRANSFORMER_CT:
            return !c->props.transformer.ideal && c->thermal.max_temperature > 0;
        default:
            return false;
    }
}

typedef struct { Matrix *A; Vector *b; double time, dt; bool sheet, heated; } ReadShare;

static void read_range(Simulation *sim, Matrix *A, Vector *b, const ReadShare *s, int h, int from, int to) {
    Circuit *circuit = sim->circuit;
    const int M = sim->solution_size, num_nodes = circuit->num_matrix_nodes;
    const double stamp_time = s->time, dt = s->dt;
    const bool sheet = s->sheet, heated = s->heated;
    for (int li = from; li < to; li++) {
        int i = heated ? sim->heat_idx[li] : li;
        Component *comp = sim->parts[i].part;
        if (sheet && sim->parts[i].block) continue;
        if (h != SHARE_ALL && (component_shares(comp) == SHARES_ALL) != (h != SHARE_REST)) continue;
        if (heated && !heat_reads_currents(comp) && !comp->watch_current) continue;
        /* The pins it has, and the two that a reader of a part with two ends takes without asking. Nothing below
           writes past a part's own pins. */
        for (int t = 0; t < comp->num_terminals || t < 2; t++) comp->terminal_current[t] = 0.0;
        int held = sim->prev_step_solution ? -1 : start_row(circuit, comp);
        if (held >= 0) comp->terminal_current[0] = START_HOLD * (vector_get(sim->solution, held) - comp->props.text.start);
        if (comp->type == COMP_GROUND || comp->type == COMP_TEXT || comp->type == COMP_LABEL ||
            comp->type == COMP_PIN || comp->num_terminals < 2)
            continue;

        if ((comp->type == COMP_CAPACITOR || comp->type == COMP_CAPACITOR_ELEC) && sim->prev_step_solution) {
            double i_cap = comp->trap_i_prev;
            double leak = (comp->type == COMP_CAPACITOR) ? (comp->props.capacitor.ideal ? 0 : comp->props.capacitor.leakage)
                                                         : (comp->props.capacitor_elec.ideal ? 0 : comp->props.capacitor_elec.leakage);
            if (leak > 0) {
                int a_ = circuit->node_map[comp->node_ids[0]], b_ = circuit->node_map[comp->node_ids[1]];
                double v_ = ((a_ > 0) ? vector_get(sim->solution, a_ - 1) : 0) - ((b_ > 0) ? vector_get(sim->solution, b_ - 1) : 0);
                i_cap += v_ / leak;
            }
            comp->terminal_current[0] = i_cap;
            comp->terminal_current[1] = -i_cap;
            continue;
        }
        if (component_real_transformer(comp)) {
            const double *amps = sim->solution->data + num_nodes + comp->voltage_var_idx;
            const bool tap = comp->type == COMP_TRANSFORMER_CT;
            comp->terminal_current[0] = amps[0];
            comp->terminal_current[1] = -amps[0];
            comp->terminal_current[2] = amps[1];
            comp->terminal_current[3] = (tap ? amps[2] : 0) - amps[1];
            if (tap) comp->terminal_current[4] = -amps[2];
            continue;
        }
        if (comp->type == COMP_TLINE && sim->prev_step_solution) {
            // series current from the auxiliary variable plus the shunt-capacitor current at each end
            int r = num_nodes + comp->voltage_var_idx;
            double i_s = (r < M) ? vector_get(sim->solution, r) : 0.0;
            comp->terminal_current[0] = i_s + comp->tline_ic_prev[0];
            comp->terminal_current[1] = -i_s + comp->tline_ic_prev[1];
            continue;
        }

        /* The current of a source is one of the unknowns, and that of a resistor needs no more than Ohm. One
           that has burned is open, which its stamp knows. */
        bool source = comp->type == COMP_DC_VOLTAGE || comp->type == COMP_EXPR_SOURCE ||
                      comp->type == COMP_INDUCTOR;
        int one = pin_row(circuit, comp, 0), two = pin_row(circuit, comp, 1);
        if ((source || comp->type == COMP_RESISTOR) && one != two && !comp->thermal.failed) {
            double amps = source ? vector_get(sim->solution, num_nodes + comp->voltage_var_idx) :
                ((one >= 0 ? vector_get(sim->solution, one) : 0) - (two >= 0 ? vector_get(sim->solution, two) : 0)) /
                component_resistance(comp);
            comp->terminal_current[0] = amps;
            comp->terminal_current[1] = -amps;
            continue;
        }

        /* Rows this component can touch: its terminals, and its own auxiliary rows. */
        int rows[MAX_TERMINALS]; int nrows = 0;
        for (int t = 0; t < comp->num_terminals && nrows < MAX_TERMINALS; t++) {
            int id = comp->node_ids[t];
            int idx = (id >= 0 && id < MAX_NODES) ? circuit->node_map[id] : 0;
            if (idx > 0) rows[nrows++] = idx - 1;
        }
        int naux = component_aux_count(comp);
        for (int k = 0; k < nrows; k++) clear_row(A, b, rows[k]);
        for (int k = 0; k < naux; k++) {
            int r = num_nodes + comp->voltage_var_idx + k;
            if (r >= 0 && r < M) clear_row(A, b, r);
        }

        Vector *lin = (sim->last_linearization && sim->last_linearization->size == M)
                      ? sim->last_linearization : sim->solution;
        bool is_diode_heat = comp->type == COMP_DIODE || comp->type == COMP_ZENER || comp->type == COMP_SCHOTTKY;

        double be_lin = comp->bjt_vbe_lin, bc_lin = comp->bjt_vbc_lin;
        double driver_be = comp->driver_be_lin, driver_bc = comp->driver_bc_lin;
        g_stamp_read_only = true;    /* reading a current out, not advancing the circuit */
        component_stamp(comp, A, b, circuit->node_map, num_nodes, stamp_time, lin, dt);
        g_stamp_read_only = false;

        int ground_t = -1, ground_count = 0; double sum = 0.0;
        double diode_heat = 0.0;
        for (int t = 0; t < comp->num_terminals; t++) {
            int id = comp->node_ids[t];
            int idx = (id >= 0 && id < MAX_NODES) ? circuit->node_map[id] : 0;
            if (idx <= 0) { ground_t = t; ground_count++; continue; }
            // Terminals tied to the same matrix node (e.g. diode-connected BJT) share one row:
            // the row residual is the total current into the device from that node, so credit
            // it to the first such terminal only.
            int dup = 0;
            for (int u = 0; u < t; u++) {
                int id2 = comp->node_ids[u];
                int idx2 = (id2 >= 0 && id2 < MAX_NODES) ? circuit->node_map[id2] : 0;
                if (idx2 == idx) { dup = 1; break; }
            }
            if (dup) continue;
            double r = row_current(A, b, sim->solution, idx - 1);
            comp->terminal_current[t] = r;
            if (is_diode_heat) diode_heat += vector_get(sim->solution, idx - 1) * r;
            sum += r;
        }
        if (ground_count == 1) comp->terminal_current[ground_t] = -sum;

        if (component_is_bipolar(comp->type)) {
            /* Linearize the second stamp exactly like the first. */
            comp->bjt_vbe_lin = be_lin;
            comp->bjt_vbc_lin = bc_lin;
            comp->driver_be_lin = driver_be;
            comp->driver_bc_lin = driver_bc;
            junction_read_heat(sim, comp, A, b, lin);
        } else if (is_diode_heat) {
            if (comp->charges == 0) comp->thermal.conduction = diode_heat;
            else junction_read_heat(sim, comp, A, b, lin);
        }

        for (int k = 0; k < nrows; k++) clear_row(A, b, rows[k]);
        for (int k = 0; k < naux; k++) {
            int r = num_nodes + comp->voltage_var_idx + k;
            if (r >= 0 && r < M) clear_row(A, b, r);
        }
    }

}

static void read_share(Simulation *sim, int h, const void *with) {
    const ReadShare *s = with;
    Hand *hand = &sim->hand[g_who];
    int from, to;
    list_share(sim, sim->heat_idx, sim->num_heat, h, &from, &to);
    read_range(sim, g_who ? hand->read_A : s->A, g_who ? hand->read_b : s->b, s, h, from, to);
}

/* `listed`: the parts were listed for the step this is read after, and the sheet has not changed since. */
static void read_currents(Simulation *sim, bool sheet, bool heated, bool listed) {
    if (!sim || !sim->circuit || !sim->solution) return;
    Circuit *circuit = sim->circuit;
    int M = sim->solution_size;
    int num_nodes = circuit->num_matrix_nodes;
    if (M <= 0 || sim->solution->size != M || (!sheet && !listed && !sim->parts_held && !list_parts(sim, false))) return;

    if (!sim->readc_A || sim->readc_A->rows != M || sim->readc_A->cols != M) {
        matrix_free(sim->readc_A);
        sim->readc_A = matrix_create_scratch(M, M);
    }
    if (!sim->readc_b || sim->readc_b->size != M) {
        vector_free(sim->readc_b);
        sim->readc_b = vector_create(M);
    }
    Matrix *A = sim->readc_A;
    Vector *b = sim->readc_b;
    if (!A || !b) return;

    double dt = (sim->last_step_dt > 0) ? sim->last_step_dt : sim->time_step;
    /* DC's large pseudo-step opens storage elements; it is not elapsed time. Reading
       a sine current at time - 1e9 introduced microamps of argument-reduction error. */
    double stamp_time = sim->prev_step_solution ? sim->time : 0.0;
    if (!sim->prev_step_solution) dt = 1e9;      // DC operating point: storage elements idle
    g_stamp_prev_step = sim->prev_step_solution;
    g_stamp_zero_junctions = circuit->zero_junctions && sim->prev_step_solution && sim->integration_steps == 1;

    ReadShare s = {A, b, stamp_time, dt, sheet, heated};
    bool room = heated;
    for (int who = 1; heated && sim->hands > 1 && who < crew_hands(sim->crew); who++) {
        Hand *hand = &sim->hand[who];
        if (!hand->read_A || hand->read_A->rows != M) {
            matrix_free(hand->read_A);
            vector_free(hand->read_b);
            hand->read_A = matrix_create_scratch(M, M);
            hand->read_b = vector_create(M);
        }
        room = room && hand->read_A && hand->read_b;
    }
    if (room) share_parts(sim, sim->rest_heat, read_share, &s);
    else read_range(sim, A, b, &s, SHARE_ALL, 0, heated ? sim->num_heat : sim->num_parts);

    g_stamp_prev_step = NULL;
    g_stamp_zero_junctions = false;
    /* The pins of the blocks, so that the flow display does not stop at their edge. What goes into a
       single grounded pin is what comes out of the others. */
    for (int i = 0; !sheet && i < circuit->num_components; i++) {
        Component *block = circuit->components[i];
        if (!block || block->type != COMP_SUBCIRCUIT) continue;
        double sum = 0;
        int grounded = 0, last = 0;
        for (int t = 0; t < block->num_terminals && t < MAX_TERMINALS; t++) {
            int id = block->node_ids[t];
            bool seen = false;
            for (int u = 0; u < t; u++) seen |= block->node_ids[u] == id;
            block->terminal_current[t] = seen ? 0 : drawn_inside(block, id);
            if (id > 0 && id < MAX_NODES && circuit->node_map[id] > 0) sum += block->terminal_current[t];
            else grounded++, last = t;
        }
        if (grounded == 1) block->terminal_current[last] = -sum;
    }
}

void simulation_compute_terminal_currents(Simulation *sim) { read_currents(sim, false, false, false); }

void simulation_update_flow_display(Simulation *sim) {
    if (!sim || !sim->circuit) return;
    simulation_compute_terminal_currents(sim);
    circuit_update_wire_currents(sim->circuit);
}

/* A sample that was left half done is finished first, unless the samples have become shorter since. */
static bool step_on(Simulation *sim, double deadline);

/* A step, in which no part has to look whether the text of its formula is still the one it knows */
static bool step_held(Simulation *sim, double deadline) {
    component_hold_formulas(true);
    bool ok = step_on(sim, deadline);
    component_hold_formulas(false);
    return ok;
}

int simulation_interval_steps(const Simulation *sim, int most) {
    double longest = sim->circuit->longest_step;
    return longest > 0 ? most + (int)smaller(1.5 * sim->time_step / longest, 1e9) : most;
}

static double sample_end(const Simulation *sim) {
    double end = sim->time + sim->time_step;
    return sim->mid_sample && sim->sample_end > sim->time && sim->sample_end < end ? sim->sample_end : end;
}

bool simulation_step(Simulation *sim) {
    if (!sim) return false;
    return simulation_advance_sample(sim, sample_end(sim), NULL);
}

bool simulation_step_part(Simulation *sim) {
    if (!sim) return false;
    if (!sim->mid_sample) sim->step_rejections = 0;
    sim->sample_end = sample_end(sim);
    if (!simulation_step_toward(sim, sim->sample_end)) return false;
    if (!sim->mid_sample || sim->sample_steps < simulation_interval_steps(sim, MAX_INTERVAL_STEPS)) return true;
    simulation_set_error(sim, "Adaptive step budget exceeded. Reduce the sampling interval.");
    return false;
}

bool simulation_advance_sample(Simulation *sim, double end, BjtPowerWindow *power) {
    if (!sim || !sim->circuit || !(end > sim->time)) return false;
    sim->step_rejections = 0;
    sim->sample_end = end;
    for (int i = 0, most = simulation_interval_steps(sim, MAX_INTERVAL_STEPS); i < most; ++i) {
        if (!(i ? step_held(sim, end) : simulation_step_toward(sim, end))) return false;
        if (power) simulation_record_bjt_power(sim, power);
        if (!sim->mid_sample) return true;
    }
    simulation_set_error(sim, "Adaptive step budget exceeded. Reduce the sampling interval.");
    return false;
}

/* Set the parts that would echo their jump to take the step damped. */
static bool damp_jumps(Simulation *sim) {
    Circuit *c = sim->circuit;
    Vector *rhs = vector_create(sim->solution_size);
    if (!rhs) return false;
    EACH_PART(sim, i, PART_KEEPS)
        component_storage_feed(sim->parts[i].part, c->node_map, c->num_matrix_nodes, rhs);
    Vector *response = linear_solve(sim->last_matrix, rhs);
    bool damped = false;
    EACH_PART(sim, i, PART_KEEPS)
        if (component_storage_damp(sim->parts[i].part, c->node_map, c->num_matrix_nodes, response)) damped = true;
    vector_free(rhs);
    if (response) vector_free(response);
    return damped;
}

/* How closely the moment a part switches is placed, and how long the switching itself takes. */
static double event_width(const Simulation *sim) {
    return larger(larger(MIN_INTERNAL_STEP, 1e-5 * sim->time_step), 256 * DBL_EPSILON * fabs(sim->time));
}

/* A part with no hysteresis that switches itself straight back would do so for ever. After 16 of those
   in one sample, the rest of the sample is one step, with the switching left to its end. A switching some
   time after the last one, or by a gate with a delay, is not that and counts for less. */
#define EVENTS_PER_SAMPLE 512
#define PROMPT_EVENT 32
#define PROMPT_WIDTHS 64
/* Rounds for parts that switch each other to agree. The later ones move one part at a time, which is
   what settles two gates that hold each other. They take turns: were it always the first in the list that
   moves, one that its own switching turns back would go to and fro and leave the others no turn. */
#define SETTLE_ROUNDS 96
#define SETTLE_TOGETHER 32

static int switch_crossings(Simulation *sim, const Vector *trial, double *first) {
    if (sim->num_switch == 0) return 0;
    int found = 0;
    for (int si = 0; si < sim->num_switch; si++) {
        int i = sim->switch_idx[si];
        if (cell_sleeps(sim, i, trial)) continue;
        found += component_switch_crossings(sim->parts[i].part, sim->solution, trial,
                                            sim->circuit->node_map, first);
    }
    return found;
}

/* Does an oscillator flip before the end of the step, and before *first? */
static bool phase_edges(const Simulation *sim, const Vector *trial, double dt, double *first) {
    if (!(sim->caps & CAP_PHASE)) return false;
    double edge = INFINITY;
    EACH_PART(sim, i, PART_KEEPS)
        edge = smaller(edge, component_phase_edge(sim->parts[i].part, sim->solution, trial,
                                               sim->circuit->node_map, dt));
    *first = smaller(*first, edge);
    return edge <= 1;
}

/* Nothing is clocked until the gates have settled. Otherwise a flip-flop whose clock comes through a gate
   would see data that the same edge has just changed.
   With `turn` only one part is thrown, the first after *turn that wants to be, and *turn is then that part. */
static void throw_switches(Simulation *sim, const Vector *solution, int *turn, double now) {
    bool thrown = false;
    int parts = sim->num_parts, start = turn ? *turn + 1 : 0;
    for (int clocked = 0; clocked < 2 && !thrown; clocked++)
        for (int k = 0; k < parts && !(turn && thrown); k++) {
            int i = (start + k) % parts;
            if (!(sim->parts[i].role & PART_KEEPS)) continue;
            /* With no time to wait in, every cell is given its output at once, and every cell is asked. */
            if (now >= 0 && cell_sleeps(sim, i, solution)) continue;
            cell_wake(sim, i);
            if (!component_switch_throw(sim->parts[i].part, solution, sim->circuit->node_map, clocked, turn != NULL, now))
                continue;
            thrown = true;
            if (turn) *turn = i;
        }
}

static void move_switches(const Simulation *sim, SwitchMove move) {
    for (int si = 0; si < sim->num_switch; si++)
        component_switch_move(sim->parts[sim->switch_idx[si]].part, move);
}

void simulation_hold_parts(Simulation *sim, bool hold) {
    if (!sim) return;
    if (hold) {
        if (!sim->parts_held) {
            if (sim->solution && sim->circuit) list_parts(sim, false);
            component_hold_formulas(true);
            sim->parts_held = true;
        }
    } else if (sim->parts_held) {
        sim->parts_held = false;
        component_hold_formulas(false);
    }
}

static bool step_at_pace(Simulation *sim, double deadline) {
    if (sim->cores || sim->shares < 2) return step_on(sim, deadline);
    const double began = crew_clock();
    const unsigned long long steps = sim->integration_steps;
    const bool ok = step_on(sim, deadline);
    if (sim->shares > 1) keep_pace(sim, crew_clock() - began, (int)(sim->integration_steps - steps));
    return ok;
}

bool simulation_step_toward(Simulation *sim, double deadline) {
    if (!sim || !sim->circuit || !(deadline > sim->time)) return false;
    if (sim->preview) simulation_clear_preview(sim);

    // Ensure we have a solution (run DC analysis if needed)
    if (!sim->solution) {
        if (!simulation_dc_analysis(sim)) {
            return false;
        }
        // Initialize adaptive state after DC analysis
        sim->dt_target = sim->time_step;
        sim->dt_actual = sim->time_step;
    }

    if (sim->parts_held) return step_at_pace(sim, deadline);
    component_hold_formulas(true);              /* listing the parts asks for the formulas as well */
    bool ok = list_parts(sim, false) && step_at_pace(sim, deadline);
    component_hold_formulas(false);
    return ok;
}

typedef struct { double dt, last_dt; Vector *trial; bool restart; } StepShare;

static void snapshot_share(Simulation *sim, int h, const void *with) {
    int from, to;
    (void)with;
    list_share(sim, sim->snap_idx, sim->num_snap, h, &from, &to);
    for (int si = from; si < to; si++) {
        Component *part = sim->parts[sim->snap_idx[si]].part;
        if (in_share(component_shares(part), h)) snapshot_companion_state(part);
    }
}

static void storage_share(Simulation *sim, int h, const void *with) {
    const StepShare *s = with;
    int from, to;
    list_share(sim, sim->storage_idx, sim->num_storage, h, &from, &to);
    for (int si = from; si < to; si++) {
        Component *part = sim->parts[sim->storage_idx[si]].part;
        if (!in_share(component_shares(part), h)) continue;
        double relaxes = relaxing(sim, part);
        component_storage_begin(part, s->dt, s->last_dt, relaxes > 0 ? sim->relax_restart : s->restart, relaxes);
        if (sim->swing.tuned > 0) component_storage_tune(part, s->dt, sim->swing.tuned, swing_fade(&sim->swing));
    }
}

static void jumped_share(Simulation *sim, int h, const void *with) {
    const StepShare *s = with;
    int from, to, bits = 0;
    list_share(sim, sim->storage_idx, sim->num_storage, h, &from, &to);
    for (int si = from; si < to; si++) {
        Component *part = sim->parts[sim->storage_idx[si]].part;
        if (in_share(component_shares(part), h))
            bits |= component_storage_jumped(part, s->trial, sim->solution, sim->circuit->node_map, sim->circuit->num_matrix_nodes,
                                             s->dt, s->last_dt, sim->before_last_dt);
    }
    hand_of(sim, h)->bits = bits;
}

/* What is stored moves on to the end of the step, sim->solution */
static void accept_share(Simulation *sim, int h, const void *with) {
    const StepShare *s = with;
    const Circuit *circuit = sim->circuit;
    int from, to;
    list_share(sim, sim->storage_idx, sim->num_storage, h, &from, &to);
    if (sim->caps & CAP_CAP_ADV) for (int si = from; si < to; si++) {
        Component *comp = sim->parts[sim->storage_idx[si]].part;
        if (comp->type != COMP_CAPACITOR && comp->type != COMP_CAPACITOR_ELEC && comp->type != COMP_TOROID) continue;
        if (!in_share(component_shares(comp), h)) continue;
        int n0 = circuit->node_map[comp->node_ids[0]], n1 = (comp->type == COMP_TOROID) ? 0 : circuit->node_map[comp->node_ids[1]];
        advance_capacitor(sim, comp, sim->solution, sim->prev_step_solution, n0, n1, s->dt);
    }
    for (int si = from; si < to; si++) {
        Component *part = sim->parts[sim->storage_idx[si]].part;
        if (in_share(component_shares(part), h)) component_storage_accept(part, sim->solution, circuit->node_map, circuit->num_matrix_nodes);
    }
}

static void nets_share(Simulation *sim, int h, const void *with) {
    int from, to;
    (void)with;
    even_share(sim, sim->circuit->num_nodes, h, &from, &to);
    circuit_update_nets(sim->circuit, sim->solution, from, to);
}

static void shown_share(Simulation *sim, int h, const void *with) {
    int from, to;
    (void)with;
    sheet_share(sim, h, &from, &to);
    circuit_update_shown(sim->circuit, from, to);
}

/* The parts on the sheet are those of the last step. */
static bool step_on(Simulation *sim, double deadline) {
    if (!(deadline > sim->time)) return false;
    Circuit *circuit = sim->circuit;

    /* Readback and rejection re-stamp using the start of this step.
       Snapshot after DC has seeded all storage, before the first trial. */
    share_parts(sim, sim->rest_snap, snapshot_share, NULL);
    if (sim->cells.any) cells_begin(sim);

    double remaining = deadline - sim->time;
    /* Without adaptive steps a sample is one step, unless something jumps inside it. */
    bool split = sim->adaptive_enabled || !circuit->fixed_steps;
    bool rest = sim->mid_sample && !sim->adaptive_enabled;
    double dt = rest ? remaining : sim->time_step;
    double whole = sim->adaptive_enabled ? remaining : dt;     /* what is left of this sample */
    /* A signal far faster than the samples would take thousands of steps in each. Unless adaptive steps were
       asked for, give up on it part of the way and say so. */
    if (!sim->mid_sample) {
        sim->sample_steps = 0;
        if (sim->stuck) sim->dt_actual = sim->time_step;
    }
    /* Nor do shorter steps help a circuit that has no solution here, or parts that chase each other. */
    bool lost = sim->mid_sample && (sim->stuck || sim->events >= EVENTS_PER_SAMPLE);
    /* A sample that would be done within a quarter more gets those steps. */
    int easy = simulation_interval_steps(sim, EASY_INTERVAL_STEPS), more = easy + EASY_INTERVAL_STEPS / 4 - sim->sample_steps;
    double offer = smaller(dt, sim->dt_actual);
    if (circuit->longest_step > 0) offer = smaller(offer, circuit->longest_step);
    bool control = sim->adaptive_enabled && !lost &&
                   (circuit->adaptive_asked || sim->sample_steps < easy ||
                    (more > 0 && remaining <= more * sim->dt_actual));
    if (sim->adaptive_enabled && !control) {
        if (!sim->stuck) ++sim->accuracy_limited_steps;
        dt = remaining;
    } else if (sim->adaptive_enabled) {
        double limit = adaptive_step_limit(sim, offer);
        /* A DC solution constrains the explicit capacitor terminals but
           cannot resolve the first redistribution of stored PN charge. */
        if (!sim->integration_steps && circuit->resolve_startup) {
            /* A warm junction already holds its bias charge. Beginning
               at the finest internal step there magnifies cancellation
               in the small change of that charge divided by dt. */
            limit = circuit->zero_junctions ? MIN_INTERNAL_STEP : smaller(limit, MIN_TIME_STEP);
        }
        /* The last few steps of a sample in equal parts: as many as full ones and a sliver to the sample's end
           would be, and none of them short. A step much shorter than the one before throws the rates of all
           that stores. */
        if (limit == offer && limit < remaining && remaining < 8 * limit)
            limit = larger(MIN_INTERNAL_STEP, remaining / ceil(remaining / limit - 1e-9));
        dt = smaller(limit, remaining);
        /* Avoid leaving a sliver below the supported time resolution. */
        if (remaining - dt <= 16 * DBL_EPSILON * fabs(deadline)) dt = remaining;
        else if (remaining - dt < MIN_INTERNAL_STEP)
            dt = remaining >= 2 * MIN_INTERNAL_STEP ? remaining * .5 : remaining;
    }
    /* End the step where a source turns a corner, or where a part is known to switch. Straight after
       either, take an instant for the circuit to change over. The same at the start: a
       capacitor given a voltage carries a current just after t = 0 that no operating point knows. */
    double width = event_width(sim);
    if (!sim->mid_sample || !(sim->time >= sim->events_from && sim->time < sim->events_from + sim->time_step)) {
        sim->events_from = sim->time;
        sim->events = 0;
    }
    bool place = split && sim->time_step > 16 * width;
    bool starting = !sim->integration_steps && !circuit->resolve_startup && !circuit->zero_junctions;
    bool settle = place && (sim->settle_switches || sim->settle_corner || starting);
    bool locate = place && sim->events < EVENTS_PER_SAMPLE;
    bool cut = false, instant = false;
    double corner = INFINITY;
    if (place) {
        if (sim->caps & CAP_NEXT_EDGE) for (int ti = 0; ti < sim->num_timed; ti++)
            corner = smaller(corner, component_next_edge(sim->parts[sim->timed_idx[ti]].part, sim->time, sim->time_step, width));
        double stop = corner;
        if (locate) for (int si = 0; si < sim->num_switch; si++) stop = smaller(stop, component_switch_due(sim->parts[sim->switch_idx[si]].part));
        if (locate && sim->switch_by > sim->time + .1 * width) stop = smaller(stop, sim->switch_by);
        stop = settle ? smaller(stop - sim->time, sim->settle_corner ? 2 * width : width) : stop - sim->time;
        if (stop < dt) {
            /* What is left of the sample after the stop is taken along if it is too short to be a step. The
               moment before a jump that falls on the end of a sample is as wide as the shortest step, give or
               take the rounding of two times, and is not: a step that ran on to the jump would hold it. */
            dt = whole - stop < .5 * MIN_INTERNAL_STEP ? whole : larger(stop, MIN_INTERNAL_STEP);
            cut = true;
            instant = dt <= 2 * width;
        } else if (settle && dt <= 2 * width) {
            /* Short already, for another reason: a corner of its own at the end of it, say. It is still the
               instant that follows a corner, and says as little about how fast the circuit is. */
            instant = true;
        }
    }
    /* A step from here to sim->jump_by was refused because it held a jump. End this one just short of where a
       comparison turns over, and take the jump itself in a step as short as a jump is taken to be. Where nothing
       says when, halve what lies between. */
    bool closing = false;
    if (sim->jump_by > 0) {
        double gap = sim->jump_by - sim->time;
        if (!place || !control || !(gap > .1 * width) || gap > remaining) sim->jump_by = 0;
        else {
            double due = jump_due(sim);
            double aim = due < gap ? jump_aim(due, width) : gap <= 2 * width ? larger(gap, width) : larger(width, .5 * gap);
            if (aim < dt) {
                dt = aim;
                closing = true;
            }
        }
    }
    /* What follows a jump is fast at first, and much the same from one jump to the next. */
    bool after = sim->jump_taken && control && !settle && !closing;
    if (after && sim->after_jump_dt > 0 && sim->after_jump_dt < dt) dt = larger(sim->after_jump_dt, 2 * width);
    double dt_new = dt;
    int misses = 0;             /* trials from here in which a comparison turned over */
    int retries = 0, tries = 0, rounds = 0;
    int turn = -1;              /* the part thrown last, where they are thrown one at a time */
    bool switching = false;     /* a part switches at the end of this step */
    double last_dt = sim->prev_step_solution ? sim->last_step_dt : 0;
    double begun = 0;           /* the dt the integration rules were chosen for */
    double cut_dt = 0, cut_miss = 0;    /* the last trial that went past a switching, and by how much */
    int jumps = 0;
    bool damped = false;        /* the whole circuit is */
    for (;;) {
        if (begun != dt) {
            bool rst = sim->restart_storage || settle || damped;
            /* Before the first step of a run no rate is known, and a capacitor given a voltage does have one. */
            sim->relax_restart = rst || !(last_dt > 0);
            if (sim->num_relax) choose_relaxing(sim, sim->relax_restart);
            share_parts(sim, sim->rest_storage, storage_share, &(StepShare){dt, last_dt, NULL, rst});
            move_switches(sim, SWITCH_RESTORE);
            begun = dt;
            jumps = rounds = 0;
        }
        /* The trial solver owns a separate vector. The accepted solution
           and storage history are advanced only after the step passes. */
        g_stamp_prev_step = sim->solution;
        g_stamp_zero_junctions = circuit->zero_junctions && !sim->integration_steps;
        Vector *trial_solution = simulation_solve_step(sim, dt);
        g_stamp_prev_step = NULL;
        g_stamp_zero_junctions = false;
        /* The parts that switch were held as they were. If one should have switched, bring the end of
           the step back to that moment, accept it, and switch the part there. The estimate assumes a
           straight line. How far it moved from one trial to the next shows the way to where it stops
           moving. A look that is still far out after that cuts harder. */
        double first = 1;
        switching = false;
        bool usable = trial_solution && (sim->converged || !sim->adaptive_enabled);
        int crossed = usable ? switch_crossings(sim, trial_solution, &first) : 0;
        bool flips = usable && locate && !settle && phase_edges(sim, trial_solution, dt, &first);
        if (crossed || flips) {
            if (locate && !settle) {
                if (dt * (1 - first) > width) {
                    sim->switch_by = sim->time + dt;
                    double miss = dt * (1 - first), aim = dt - miss;
                    if (tries && cut_miss > miss)
                        aim = larger(.125 * aim, dt - miss * (cut_dt - dt) / (cut_miss - miss));
                    if (tries++ > 2 && first < .75) aim = smaller(aim, .125 * dt * first);
                    cut_dt = dt;
                    cut_miss = miss;
                    dt = larger(width, smaller(aim, dt - miss) + .5 * width);
                    cut = true;
                    sim_vec_put(sim, trial_solution);
                    continue;
                }
                switching = true;
            } else if (rounds < SETTLE_ROUNDS) {
                /* No time passes here, or not enough to divide. Switch and solve the same step again. */
                /* Logic with no operating point, a ring of inverters say, starts with everything settled
                   but the last gate. Its delay begins here. */
                bool astable = starting && !sim->dc_converged && rounds + 1 < SETTLE_ROUNDS;
                throw_switches(sim, trial_solution, rounds++ >= SETTLE_TOGETHER ? &turn : NULL,
                               astable ? -1 : settle ? sim->time : sim->time + dt);
                jumps = 0;
                sim_vec_put(sim, trial_solution);
                continue;
            } else sim->events = EVENTS_PER_SAMPLE;     /* they chase each other: one round a step */
        }
        /* Close in on a jump, so that little is lost by not knowing where in the step it was. If it would
           swing, take that step damped. */
        if (trial_solution && sim->converged && jumps < 4 && sim->num_storage > 0) {
            int jumped = 0;
            const Hand *hand;
            sim->hand[CREW_SHARES].bits = 0;
            share_parts(sim, sim->rest_storage, jumped_share, &(StepShare){dt, last_dt, trial_solution, false});
            for (int k = 0; (hand = each_hand(sim, k)) != NULL; k++) jumped |= hand->bits;
            bool narrow = split && dt > sim->time_step / 8 && dt >= 8 * MIN_INTERNAL_STEP;
            /* With one step a sample, only for a jump that no coarsely drawn waveform could be. */
            bool closer = narrow && (jumped & (sim->adaptive_enabled ? STORAGE_WAS_SMOOTH : STORAGE_LOUD));
            bool rings = jumped && !damped && damp_jumps(sim);
            if (closer || rings) {
                double cost = rings && split && control ? simulation_estimate_error(sim, trial_solution, dt, true) : 0;
                sim_vec_put(sim, trial_solution);
                jumps++;
                if (closer || narrow) dt /= 8;
                else if (cost > 1) dt = larger(smaller(dt, MIN_INTERNAL_STEP), dt * larger(.125, .8 / sqrt(cost)));
                if (rings && split) {
                    damped = true;
                    begun = 0;
                }
                continue;
            }
        }
        double error = control && trial_solution && !instant ? simulation_estimate_error(sim, trial_solution, dt, damped) : 0;
        /* What still jumps in a step this short jumps in any. Take it, and go on from the other side. */
        bool leapt = place && error > 1 && dt <= 2 * width;
        if (leapt) {
            instant = true;
            error = 0;
        }
        sim->error_estimate = error;
        bool unstable = !trial_solution || !sim->converged;
        if (control && (unstable || error > 1) && dt >= 2 * MIN_INTERNAL_STEP && retries < (sim->stuck ? 3 : 16)) {
            /* Did a comparison turn over in it? Then the next one ends short of that. */
            double first = !unstable && place ? jump_in_trial(sim, trial_solution, dt) : 2;
            if (trial_solution) sim_vec_put(sim, trial_solution);
            double shrink = unstable ? .5 : larger(.2, .8 / sqrt(error));
            if (first <= 1) {
                double due = jump_due(sim);
                if (!(due < dt)) due = first * dt;
                sim->jump_by = sim->time + dt;
                shrink = smaller(misses > 3 ? .125 : misses ? .5 : 1, jump_aim(due, width) / dt);
                misses++;
                closing = true;
            } else if (!unstable && closing) {
                sim->jump_by = sim->time + dt;
                shrink = ++misses > 3 ? .125 : .5;
            }
            dt = larger(MIN_INTERNAL_STEP, smaller(remaining - MIN_INTERNAL_STEP, dt * shrink));
            if (place && !unstable && dt < width) dt = width;     /* short enough to call it a jump */
            retries++;
            sim->step_rejections++;
            sim->total_step_rejections++;
            continue;
        }
        if (!trial_solution) {
            simulation_set_error(sim, "Matrix solver failed");
            return false;
        }
        ++sim->sample_steps;
        if (sim->adaptive_enabled) {
            if (error > 1) ++sim->accuracy_limited_steps;
            double growth = error < .01 ? 2.0 : CLAMP(.9 / sqrt(error), .5, 2.0);
            double proposal = dt * growth;
            /* A short last step just to meet the output clock is not
               evidence of a fast circuit. Preserve the useful step size. */
            if (instant || closing || (error < .25 && (dt == remaining || cut) && !retries))
                proposal = larger(proposal, sim->dt_actual);
            dt_new = CLAMP(proposal, MIN_INTERNAL_STEP, sim->time_step);
        }
        if (leapt || sim->time + dt >= sim->jump_by - .1 * width) sim->jump_by = 0;
        if (after) {
            if (!instant && !cut && error > 0) sim->after_jump_dt = dt * CLAMP(.9 / sqrt(error), .5, 8.);
            sim->jump_taken = false;
        }
        if (leapt) sim->jump_taken = true;
        sim->step_picked = dt <= 2.001 * width && (leapt || closing || (settle && (sim->settle_switches || sim->time + dt < corner - .1 * width)));

        /* An unloaded pulse or a current source whose load just burned open can push a
           floating node past 1 MV. Test the candidate before it enters the scope. */
        if ((sim->caps & CAP_CUR_SRC) &&
            simulation_detect_open_current_source(sim, trial_solution, true)) {
            sim_vec_put(sim, trial_solution);
            simulation_set_error(sim, "Excessive voltage at current source: check the load path");
            return false;
        }

        sim->stuck = !sim->converged;
        if (sim->stuck) sim->unconverged_steps++;
        // Accept the step; keep the old solution as the previous-step state
        if (sim->older_solution) sim_vec_put(sim, sim->older_solution);
        sim->older_solution = sim->prev_step_solution;
        sim->prev_step_solution = sim->solution;
        sim->solution = trial_solution;
        for (int i = 3; i > 0; i--) sim->solved_to[i] = sim->solved_to[i-1];
        if (sim->num_islands > 1 && sim->island_solved_to) {
            for (int g = 0; g < sim->num_islands; g++) {
                double *st = sim->island_solved_to + g * 4;
                for (int i = 3; i > 0; i--) st[i] = st[i-1];
            }
        }
        remember_peaks(sim, dt);
        /* A slope from before a corner or a jump says nothing about the step after it. */
        bool turned = place && sim->time + dt >= corner - .1 * width;
        bool jumped = !place || settle || jumps || sim->restart_storage || turned || leapt || sim->stuck;
        sim->smooth_steps = jumped ? 0 : sim->smooth_steps + 1;

        /* A circuit that makes its own frequency gets its step from the display until it has run
           long enough to be measured - about twenty samples a cycle, which draws a waveform
           perfectly well and times one badly. Where the period is set by when a threshold is
           crossed rather than by an R and a C, the step quantises the crossing: the Function
           Generator and the Triangle/Square generator ran 10 % fast that way and the Ring
           Oscillator 9.4 %, and every audit agreed with them because the audits used a finer step
           than the app did.
           So once there is enough history to measure, look, and tighten to the hundred samples a
           cycle a circuit with a real source would have been given. Twice at most, and only ever
           finer: a measurement must not be able to coarsen the step that produced it, or the two
           chase each other. Counted in whole samples, because those are what the history holds. */
        if (dt >= whole && sim->retune_done < 2 && sim->retune_looks < 60 && --sim->retune_countdown <= 0) {
            sim->retune_countdown = 600;
            sim->retune_looks++;
            double want = simulation_accuracy_time_step(sim);
            /* A fifth finer at least, or it is not worth the steps it costs. Nothing to measure
               yet is not an answer - a crystal takes a thousand times longer to start than a
               comparator, and giving up the first time the history is still flat would leave
               exactly the slow oscillators unrefined. The look budget ends it instead. */
            if (want > 0 && want < sim->time_step * 0.8) {
                sim->retune_done++;
                simulation_set_time_step(sim, want);
            }
        }

        /* A motor's rotor and its armature current, advanced once here rather than once per
           Newton iteration inside the stamp. Explicit Euler on the mechanical side, using the
           torque from the current at the start of the step, which is what the stamp assumed when
           it was doing this itself - the difference is only that it now happens once. */
        if (sim->caps & CAP_MOTOR) EACH_PART(sim, i, PART_KEEPS) {
            Component *comp = sim->parts[i].part;
            if (!comp || comp->type != COMP_DC_MOTOR) continue;
            double R_a = comp->props.dc_motor.r_armature;
            double L_a = comp->props.dc_motor.l_armature;
            double kv = comp->props.dc_motor.kv, kt = comp->props.dc_motor.kt;
            double J = comp->props.dc_motor.j_rotor, b_f = comp->props.dc_motor.b_friction;
            double T_load = comp->props.dc_motor.torque_load;
            if (!(J > 0) || !(dt > 0)) continue;
            double omega_prev = comp->props.dc_motor.omega;
            double I_prev = comp->props.dc_motor.current;
            double V_bemf = kv * omega_prev;
            double Req = R_a + L_a / dt;

            int a = circuit->node_map[comp->node_ids[0]], b2 = circuit->node_map[comp->node_ids[1]];
            double v1 = (a > 0) ? vector_get(sim->solution, a - 1) : 0;
            double v2 = (b2 > 0) ? vector_get(sim->solution, b2 - 1) : 0;
            double I_new = (Req > 0) ? (v1 - v2 - V_bemf) / Req + I_prev * L_a / (Req * dt) : 0;

            /* Semi-implicit. The torque is taken from the current this step has just
                produced, and the friction from the new speed rather than the old.

                Explicitly - torque from I_prev, back-EMF from omega_prev - the current and the
                speed each lag the other by a whole step, and a two-step lag inside a feedback
                loop does not damp, it rings: on a bench with no periodic source to shorten the
                step, the armature current alternated sign and doubled every step until it
                overflowed. Using I_new closes half the loop inside the step, and backward Euler
                on the friction term removes the dt < 2J/b limit outright. Both reduce to the
                same equations as dt goes to zero, so nothing that was already converged moves. */
            /* The load is a drag: it works against the motion, whichever way that is, and holds the rotor until the
               motor's torque exceeds it. Below 0 it is something that drives the shaft forwards. */
            double push = J * omega_prev + dt * kt * I_new, drag = dt * T_load;
            if (drag > 0) push = push > drag ? push - drag : push < -drag ? push + drag : 0;
            else push -= drag;
            double omega_new = push / (J + dt * b_f);
            comp->props.dc_motor.omega = omega_new;
            comp->props.dc_motor.current = I_new;
        }

        /* A battery's remaining charge. Integrated once per accepted step, from the accepted
           solution, for the same reason as the two below: it used to be counted inside the stamp
           and the DC operating point's 1e9 pseudo-step emptied it before the run began. */
        if (sim->caps & CAP_BATTERY) EACH_PART(sim, i, PART_KEEPS) {
            Component *comp = sim->parts[i].part;
            if (!comp || comp->type != COMP_BATTERY) continue;
            if (comp->props.battery.ideal) continue;
            int vi = circuit->num_matrix_nodes + comp->voltage_var_idx;
            if (vi < 0 || vi >= sim->solution_size || !(dt > 0)) continue;
            // The auxiliary current enters the positive terminal. A charging
            // rail supplies positive current, a load draws negative current.
            double into_pack = vector_get(sim->solution, vi);
            component_battery_sag(comp, dt, -into_pack);
            comp->props.battery.current_draw = -into_pack;
            double cap_mah = comp->props.battery.capacity_mah;
            if (!(cap_mah > 0)) continue;
            if (into_pack > 0 && !(component_battery_charge_voltage(comp->props.battery.chemistry) > 0)) continue;
            if (into_pack <= 0 && comp->props.battery.discharged) continue;
            double capacity = cap_mah * 3.6;
            double charge = comp->props.battery.charge_coulombs + into_pack * dt;
            comp->props.battery.charge_coulombs = CLAMP(charge, 0.0, capacity);
            comp->props.battery.charge_state = comp->props.battery.charge_coulombs / capacity;
            comp->props.battery.discharged = comp->props.battery.charge_state < 0.01;
        }

        /* A relay's coil current, and the pull-in/drop-out decision made from it - once per
           accepted step, for the same reason as the motor above it. Hysteresis belongs here too:
           energizing is a decision about a step's converged current, not about a Newton iterate. */
        if (sim->caps & CAP_RELAY) EACH_PART(sim, i, PART_KEEPS) {
            Component *comp = sim->parts[i].part;
            if (!comp || comp->type != COMP_RELAY) continue;
            double R_coil = comp->props.relay.r_coil;
            double L_coil = comp->props.relay.l_coil;
            if (!(R_coil > 0)) continue;
            int a = circuit->node_map[comp->node_ids[0]], b2 = circuit->node_map[comp->node_ids[1]];
            double v0 = (a > 0) ? vector_get(sim->solution, a - 1) : 0;
            double v1 = (b2 > 0) ? vector_get(sim->solution, b2 - 1) : 0;
            double V_coil = v0 - v1;
            double I_new;
            if (comp->props.relay.ideal || L_coil < 1e-9 || !(dt > 0)) {
                I_new = V_coil / R_coil;
            } else {
                double R_eq = R_coil + L_coil / dt;
                I_new = (V_coil + (L_coil / dt) * comp->props.relay.i_coil) / R_eq;
            }
            comp->props.relay.i_coil = I_new;
            double I_abs = fabs(I_new);
            if (!comp->props.relay.energized && I_abs >= comp->props.relay.i_pickup)
                comp->props.relay.energized = true;
            else if (comp->props.relay.energized && I_abs <= comp->props.relay.i_dropout)
                comp->props.relay.energized = false;
        }

        if (sim->caps & CAP_SWEEP) EACH_PART(sim, i, PART_KEEPS) {
            Component *comp = sim->parts[i].part;
            double still;
            const SweepConfig *sweep = component_frequency_sweep(comp, &still);
            if (sweep && sweep->enabled) {
                comp->sweep_phase += component_sweep_turn(comp, sim->time + dt, dt);
                if (comp->sweep_phase > 1e6) comp->sweep_phase = fmod(comp->sweep_phase, 2.0 * M_PI);
            }
        }

        /* The programmable blocks: from the accepted solution, never inside Newton. A sketch must see each step once - it counts
           milliseconds and toggles pins, and running it per Newton iterate would make delay(500)
           mean whatever the solver's convergence happened to cost that step. */
        if (sim->caps & CAP_MCU) mcu_advance(sim, sim->time);

        if (sim->caps & CAP_TOROID) EACH_PART(sim, i, PART_KEEPS) {
            Component *comp = sim->parts[i].part;
            if (comp->type != COMP_TOROID) continue;
            int n0 = circuit->node_map[comp->node_ids[0]];
            comp->props.toroid.voltage = (n0 > 0) ? vector_get(sim->solution, n0 - 1) : 0;
        }

        // Transmission-line shunt capacitor state (theta method, see the TLINE stamp)
        if (sim->caps & CAP_TLINE) EACH_PART(sim, i, PART_KEEPS) {
            Component *comp = sim->parts[i].part;
            if (comp->type != COMP_TLINE) continue;
            double R, L, Cend; tline_params(comp, &R, &L, &Cend);
            if (Cend <= 0) { comp->tline_ic_prev[0] = comp->tline_ic_prev[1] = 0; continue; }
            double th = comp->storage.theta, Geq = Cend / (th * dt);
            for (int e = 0; e < 2; e++) {
                int nn = circuit->node_map[comp->node_ids[e]];
                double vn = (nn > 0) ? vector_get(sim->solution, nn - 1) : 0, vp = (nn > 0) ? vector_get(sim->prev_step_solution, nn - 1) : 0;
                comp->tline_ic_prev[e] = Geq * (vn - vp) - (1 - th) / th * comp->tline_ic_prev[e];
            }
        }

        /* Trapezoidal capacitor state: i_new = (2C/dt)(v_new - v_prev) - i_prev. */
        bool switched = false;
        if (sim->caps & (CAP_FUSE | CAP_MOS_HEAT_BLOCK | CAP_OPAMP | CAP_CORE | CAP_LAMP | CAP_THYRISTOR)) {
            EACH_PART(sim, sub, PART_KEEPS) {
                Component *p = sim->parts[sub].part;
                if ((sim->caps & CAP_FUSE) && p->type == COMP_FUSE && p->node_ids[0] >= 0 && p->node_ids[1] >= 0)
                    advance_fuse(p, sim->solution, circuit->node_map[p->node_ids[0]],
                                 circuit->node_map[p->node_ids[1]], dt, sim->time + dt);
                /* A loose one is kept warm with the other parts that can burn. */
                if ((sim->caps & CAP_MOS_HEAT_BLOCK) && sim->parts[sub].block && component_mos_self_heating(p))
                    advance_junction(p, dt);
                if (sim->caps & CAP_OPAMP)
                    component_opamp_accept(p, sim->solution, circuit->node_map, circuit->num_matrix_nodes, dt);
                if (sim->caps & CAP_CORE)
                    component_core_accept(p, sim->solution, circuit->node_map, circuit->num_matrix_nodes, dt);
                if (sim->caps & CAP_LAMP)
                    component_lamp_accept(p, sim->solution, circuit->node_map, circuit->num_matrix_nodes, dt);
                if (sim->caps & CAP_THYRISTOR)
                    switched |= component_thyristor_accept(p, sim->solution, circuit->node_map, dt);
            }
        }
        move_switches(sim, SWITCH_ACCEPT);
        if (sim->caps & CAP_PHASE) EACH_PART(sim, i, PART_KEEPS)
            component_phase_accept(sim->parts[i].part, sim->prev_step_solution, sim->solution, circuit->node_map, dt);
        if (sim->caps & CAP_SPARK_GAP) EACH_PART(sim, i, PART_KEEPS)
            component_arc_accept(sim->parts[i].part, sim->prev_step_solution, sim->solution, circuit->node_map, sim->time + dt, dt);
        bool followed = false;
        for (int si = 0; si < sim->num_switch; si++)
            followed |= component_switch_follow(sim->parts[sim->switch_idx[si]].part, sim->time + dt, width);
        if (switching) throw_switches(sim, sim->solution, NULL, sim->time + dt);
        if (switching) {
            double end = sim->time + dt;
            /* With one step a sample there is no error control to follow what comes between, so 16 will do. */
            bool prompt = !sim->adaptive_enabled || end - sim->last_event < PROMPT_WIDTHS * width;
            sim->events += prompt ? PROMPT_EVENT : 1;
            sim->last_event = end;
        } else sim->events += followed;
        switching |= followed;
        sim->settle_switches = switching;
        sim->settle_corner = (turned && !instant) || leapt;
        sim->restart_storage = switched || switching;

        /* Delay line: record what each end launched into the cable this step. The far end
           will read it back one propagation delay from now, which is the whole model - so this
           has to happen once per ACCEPTED step, with the solution that was accepted.
             i_k = (v_k - E_k) / Z0 is the current flowing into the line at port k, where E_k is
           the wave that arrived there; the launched wave is v_k + Z0 i_k. */
        if (sim->caps & CAP_DELAY_LINE) EACH_PART(sim, i, PART_KEEPS) {
            Component *comp = sim->parts[i].part;
            if (comp->type != COMP_DELAY_LINE) continue;
            double z0 = comp->props.delay_line.z0, td = comp->props.delay_line.delay;
            if (z0 <= 0) continue;
            int m0 = (comp->node_ids[0] >= 0 && comp->node_ids[0] < MAX_NODES) ? circuit->node_map[comp->node_ids[0]] : 0;
            int m1 = (comp->node_ids[1] >= 0 && comp->node_ids[1] < MAX_NODES) ? circuit->node_map[comp->node_ids[1]] : 0;
            double v0 = (m0 > 0 && m0 - 1 < (int)sim->solution->size) ? vector_get(sim->solution, m0 - 1) : 0.0;
            double v1 = (m1 > 0 && m1 - 1 < (int)sim->solution->size) ? vector_get(sim->solution, m1 - 1) : 0.0;
            double e0 = (td > 0) ? delay_line_history(comp, 1, sim->time + dt - td) : 0.0;
            double e1 = (td > 0) ? delay_line_history(comp, 0, sim->time + dt - td) : 0.0;
            if (!comp->props.delay_line.ideal && comp->props.delay_line.loss_db > 0) {
                double a = pow(10.0, -comp->props.delay_line.loss_db / 20.0);
                e0 *= a; e1 *= a;
            }
            double ends_before[2] = {v0, v1}, into[2];
            if (comp->props.delay_line.count == 0) {
                ends_before[0] = m0 > 0 ? vector_get(sim->prev_step_solution, m0 - 1) : 0.0;
                ends_before[1] = m1 > 0 ? vector_get(sim->prev_step_solution, m1 - 1) : 0.0;
            }
            delay_line_currents(comp, sim->time + dt, dt, ends_before, v0, v1, into);
            double i0 = into[0], i1 = into[1];
            /* The first step needs a sample at its start as well, or an edge launched during it
               would arrive as a jump. */
            if (comp->props.delay_line.count == 0 && td > 0) {
                double s0 = m0 > 0 ? vector_get(sim->prev_step_solution, m0 - 1) : 0.0;
                double s1 = m1 > 0 ? vector_get(sim->prev_step_solution, m1 - 1) : 0.0;
                /* nothing recorded yet, so e0 and e1 are what had always been arriving */
                delay_line_record(comp, sim->time, s0, (s0 - e0) / z0, s1, (s1 - e1) / z0);
            }
            comp->terminal_current[0] = i0;
            comp->terminal_current[1] = i1;
            /* the accepted solution belongs to the END of the step; sim->time is still at its start */
            delay_line_record(comp, sim->time + dt, v0, i0, v1, i1);
        }

        /* Crystal: the motional capacitor's voltage and the holder capacitor's current, both
           carried forward from the arm current the solve just produced. */
        if (sim->caps & CAP_CRYSTAL) EACH_PART(sim, i, PART_KEEPS) {
            Component *comp = sim->parts[i].part;
            if (comp->type != COMP_CRYSTAL) continue;
            int idx = circuit->num_matrix_nodes + comp->voltage_var_idx;
            if (idx >= (int)sim->solution->size) continue;
            double i_now = vector_get(sim->solution, idx);
            double i_was = vector_get(sim->prev_step_solution, idx);
            double Cs = comp->props.crystal.cs;
            comp->history.vc_was[1] = comp->history.vc_was[0];
            comp->history.vc_was[0] = comp->cap_vc;
            fade_peak(sim, &comp->history.vc_peak, &comp->history.vc_tau, fabs(comp->cap_vc), dt);
            if (Cs > 0) comp->cap_vc += (dt / (2.0 * Cs)) * (i_now + i_was);   /* trapezoidal */
            double Cp = comp->props.crystal.cp;
            if (Cp > 0) {
                int a2 = circuit->node_map[comp->node_ids[0]], b2 = circuit->node_map[comp->node_ids[1]];
                double vn = ((a2 > 0) ? vector_get(sim->solution, a2 - 1) : 0)
                          - ((b2 > 0) ? vector_get(sim->solution, b2 - 1) : 0);
                double vp = ((a2 > 0) ? vector_get(sim->prev_step_solution, a2 - 1) : 0)
                          - ((b2 > 0) ? vector_get(sim->prev_step_solution, b2 - 1) : 0);
                double th = comp->storage.theta;
                comp->trap_i_prev = (Cp / (th * dt)) * (vn - vp) - (1 - th) / th * comp->trap_i_prev;
            }
        }
        share_parts(sim, sim->rest_storage, accept_share, &(StepShare){dt, 0, NULL, false});
        follow_swing(sim, dt, sim->last_step_dt, sim->before_last_dt);
        sim->before_last_dt = sim->last_step_dt;

        // Apply post-solve clamping as safety net (valid approach for educational simulators)
        // This prevents any remaining numerical drift from pushing outputs beyond rails
        if (sim->caps & CAP_OPAMP) simulation_clamp_opamps(sim, dt);

        break;
    }

    ++sim->integration_steps;
    sim->min_accepted_dt = smaller(sim->min_accepted_dt, dt);

    // Update for next step in place when sizes match
    if (sim->prev_solution && sim->prev_solution->size == sim->solution->size) {
        memcpy(sim->prev_solution->data, sim->solution->data, 2 * (size_t)sim->solution->size * sizeof(double));
    } else {
        if (sim->prev_solution) vector_free(sim->prev_solution);
        sim->prev_solution = vector_clone(sim->solution);
    }

    // The display re-stamps the accepted step, even after adaptive stepping
    // or the timebase controls have chosen a different dt for the next one.
    sim->last_step_dt = dt;
    sim->dt_actual = dt;
    if (sim->adaptive_enabled) {
        sim->dt_actual = dt_new;  // Use new dt for next step
        sim->adaptive_factor = dt / sim->dt_target;
    } else {
        sim->adaptive_factor = 1.0;
    }

    bool inside = dt < whole;
    sim->time = (sim->adaptive_enabled || rest) && !inside ? deadline : sim->time + dt;
    sim->mid_sample = inside;

    // Update circuit voltages and meter readings (wire flow display is refreshed per frame)
    share_out(sim, nets_share, NULL);
    circuit_update_probes(circuit);
    share_out(sim, shown_share, NULL);
    if (sim->caps & CAP_METERS) circuit_update_meter_readings(circuit);
    if (!sim->freq_sweep_running) note_probes(sim);

    /* In lean mode (interactive UI and headless traces), refresh currents only for parts whose
       thermal model reads them (BJTs, diodes, non-ideal inductors) or parts with watch_current.
       In non-lean mode, keep full per-step readout whenever any non-R/lamp/LED part has thermal
       tracking so callers that read terminal_current directly after simulation_step see fresh values. */
    sim->step_has_currents = false;
    bool want_currents = sim->lean_currents
        ? ((sim->caps & (CAP_HEAT_READ | CAP_WATCH_CURRENT)) != 0)
        : ((sim->caps & CAP_HEAT_READ) != 0);
    if (!want_currents && !sim->lean_currents) {
        for (int i = 0; i < circuit->num_components; i++) {
            Component *tc = circuit->components[i];
            if (tc && full_step_currents(tc)) { want_currents = true; break; }
        }
    }
    if (want_currents) {
        bool blocks = (sim->caps & CAP_BLOCKS) != 0;
        read_currents(sim, blocks, sim->lean_currents, true);
        sim->step_has_currents = !blocks && !sim->lean_currents;
    }

    if (sim->caps & CAP_AMMETER) circuit_accumulate_meters(circuit, dt);

    // Update thermal state for all components (magic smoke simulation)
    /* A part that burns out jumps like one that switches. The list of parts may be held, and what it says of the nets that
       relax is no longer so. */
    if ((sim->caps & CAP_THERMAL) && thermal_update_components(sim, dt, sim->time)) {
        sim->restart_storage = true;
        if (!find_relaxing(sim)) sim->num_relax = 0;
        sim->kept_listed = false;
    }

    if (inside || sim->freq_sweep_running) return true;  // History and FFTs stay on the requested sample clock.

    // History decimation: keep MAX_HISTORY samples spanning what the scope wants to show
    // (sim->history_target_span), but never fewer than ~20 samples per cycle of the fastest
    // fixed-frequency source. Recomputed only when the factor is invalidated (0), because
    // changing decimation mid-run makes sample spacing inconsistent.
    /* >= MIN_TIME_STEP, not a hard 1e-9: a step below the old floor would leave the factor at
       zero forever and nothing would ever be recorded, which is a blank scope. */
    if (sim->history_decimate_factor == 0 && sim->time_step >= MIN_TIME_STEP) {
        int prev = sim->history_prev_factor;
        sim->history_decimate_factor = simulation_compute_decimation(sim);
        sim->history_prev_factor = 0;

        /* Widening the scope's time/div asks for a coarser spacing, and this used to throw the
           recorded history away and start again - so the trace vanished and came back as the
           buffer refilled, which is what a wider T+ looked like from the front. Every sample
           carries its own timestamp, so the samples already recorded are still good: thin them
           to the new spacing and keep them. Only a finer spacing, which cannot be reconstructed
           from coarse samples, starts over. */
        int keep_every = (prev > 0 && sim->history_decimate_factor > prev)
                             ? sim->history_decimate_factor / prev : 0;
        // Finer spacing than what is recorded: start over so all samples share one spacing
        bool keep = keep_every == 1 || (keep_every > 1 && (sim->history_count < 2 || thin_history(sim, keep_every)));
        if (!keep) simulation_clear_history(sim);
        sim->history_decimate_counter = 0;
    }
    simulation_join_point(sim, sim->sample_range);

    // Skip history recording until decimation is calculated (factor > 0)
    if (sim->history_decimate_factor == 0) {
        return true;  // Continue simulation, but don't record invalid samples
    }

    // Record history only every N samples (decimation)
    sim->history_decimate_counter++;
    if (sim->history_decimate_counter >= sim->history_decimate_factor) {
        sim->history_decimate_counter = 0;

        double values[MAX_PROBES] = {0};
        for (int i = 0; i < circuit->num_probes && i < MAX_PROBES; i++) values[i] = circuit->probes[i].voltage;
        simulation_record_point(sim, sim->time, values, sim->point_range);
    }

    return true;
}

void simulation_set_speed(Simulation *sim, double speed) {
    if (sim) {
        sim->speed = CLAMP(speed, 0.1, 100.0);
    }
}

void simulation_set_time_step(Simulation *sim, double dt) {
    if (sim) {
        double new_dt = CLAMP(dt, MIN_TIME_STEP, MAX_TIME_STEP);
        if (new_dt != sim->time_step) {
            // Sample spacing changes: re-derive history decimation on the next step
            sim->history_decimate_factor = 0;
        }
        sim->time_step = new_dt;
        // Also update target for adaptive stepping
        sim->dt_target = sim->time_step;
        sim->dt_actual = sim->time_step;
    }
}

// Adaptive time-stepping control
void simulation_enable_adaptive(Simulation *sim, bool enable) {
    if (sim) {
        sim->adaptive_override = true;
        sim->adaptive_enabled = enable;
        if (!enable) {
            // Reset to fixed stepping
            sim->dt_actual = sim->time_step;
            sim->adaptive_factor = 1.0;
        }
    }
}

bool simulation_is_adaptive_enabled(Simulation *sim) {
    return sim ? sim->adaptive_enabled : false;
}

double simulation_get_adaptive_factor(Simulation *sim) {
    return sim ? sim->adaptive_factor : 1.0;
}

int simulation_get_step_rejections(Simulation *sim) {
    return sim ? sim->step_rejections : 0;
}

double simulation_get_error_estimate(Simulation *sim) {
    return sim ? sim->error_estimate : 0.0;
}

/* Two node ids on the same net? Uses the solver's own node map, which has already merged wires and
   coincident terminals, and falls back to identity if it has not been built. */
static bool nets_equal(Circuit *c, int a, int b) {
    if (a == b) return true;
    if (!c || a < 0 || b < 0 || a >= MAX_NODES || b >= MAX_NODES) return false;
    return c->node_map[a] == c->node_map[b];
}

/* The fastest natural time constant in the circuit, or 0 if nothing here has one.

   The step rule above asks only what the SOURCES do. That is fine until a circuit's own dynamics
   are faster than anything driving it: Hot-Plug Inrush charges 1 mF through 50 mohm of connector -
   a 50 us event - from a DC rail through a switch, so there is no frequency and no pulse width
   anywhere in the netlist to notice. The step came from the display rule at ~125 us and stepped
   straight over the inrush the template is named after, and the rail sag it reported moved 8 % when
   the step was divided by eight.

   The resistance a capacitor works against is, properly, the Thevenin resistance seen at its
   terminals, which needs a solve of its own. What is used instead is the smallest series
   resistance sharing a net with it. "Shares a net with" is not "is in series with", so this is an
   approximation, and the shape of the rule at the call site - only where no source sets the pace,
   only where the circuit has not measured its own period, and never for a circuit that can
   resonate - is entirely about keeping that approximation somewhere it cannot do harm.

   Nets, not node ids, because a template joins its parts with wires and two ids on one net are the
   same piece of copper. node_map is built by the time anything asks for a step. */
/* What a part looks like as a series resistance, or 0 if it is not one.

   Not only COMP_RESISTOR. Hot-Plug Inrush is the case that proves it: its "50 mohm of connector"
   is an analog switch's r_on and its supply's is a source r_series, so a scan for resistors found
   nothing but the load and concluded the circuit was slow. The parasitic resistances ARE the
   circuit here - they are the only thing between 12 V and an empty capacitor. */
static double component_series_ohms(const Component *r) {
    if (!r) return 0;
    switch (r->type) {
        case COMP_RESISTOR:       return r->props.resistor.resistance;
        case COMP_ANALOG_SWITCH:  return r->props.analog_switch.ideal ? 0 : r->props.analog_switch.r_on;
        case COMP_DC_VOLTAGE:     return r->props.dc_voltage.ideal ? 0 : r->props.dc_voltage.r_series;
        case COMP_AC_VOLTAGE:     return r->props.ac_voltage.ideal ? 0 : r->props.ac_voltage.r_series;
        default:                  return 0;
    }
}

static double circuit_fastest_time_constant(Circuit *c) {
    if (!c) return 0;

    /* Nothing at all for a circuit that can resonate. R times C is the scale on which a capacitor
       settles; it is not the scale on which an LC tank or a crystal does anything, and the two are
       often orders apart. Guessing an RC for an oscillator and stepping to it broke Colpitts,
       Hartley and Pierce outright - the tank's own period is the only right answer there, and the
       measured-period rule above is what supplies it. The circuits this rule exists for - a
       hot-plug, a switched charge transfer, an RC that settles - have no inductor in them. */
    for (int i = 0; i < c->num_components; i++) {
        Component *k = c->components[i];
        if (!k) continue;
        if (k->type == COMP_INDUCTOR || k->type == COMP_CRYSTAL ||
            component_is_transformer(k->type)) return 0;
    }

    double best = 0;
    for (int i = 0; i < c->num_components; i++) {
        Component *s = c->components[i];
        if (!s || s->type != COMP_CAPACITOR) continue;
        double val = s->props.capacitor.capacitance;
        if (!(val > 0)) continue;

        double r_small = 0;
        for (int j = 0; j < c->num_components; j++) {
            Component *r = c->components[j];
            if (!r) continue;
            double rv = component_series_ohms(r);
            if (!(rv > 0)) continue;
            int touches = 0;
            for (int a = 0; a < 2 && !touches; a++)
                for (int b = 0; b < 2 && !touches; b++)
                    if (nets_equal(c, s->node_ids[a], r->node_ids[b])) touches = 1;
            if (!touches) continue;
            if (r_small <= 0 || rv < r_small) r_small = rv;
        }

        double tau = (r_small > 0) ? r_small * val : 0;
        if (tau > 0 && (best <= 0 || tau < best)) best = tau;
    }
    return best;
}

/* Set by --no-rc-step. Only so the before and after can be measured on one binary; the rule is
   on in every build that ships. */
bool g_rc_step_disabled = false;

double simulation_accuracy_time_step(Simulation *sim) {
    if (!sim || !sim->circuit) return DEFAULT_TIME_STEP;

    // Find the highest frequency signal in the circuit
    double max_freq = 0;
    /* ...and the narrowest thing any stimulus actually does, which a frequency does not describe */
    double min_pulse = 0;

    for (int i = 0; i < sim->circuit->num_components; i++) {
        Component *c = sim->circuit->components[i];
        if (!c) continue;

        double freq = 0;
        switch (c->type) {
            case COMP_AC_VOLTAGE: case COMP_SQUARE_WAVE: case COMP_TRIANGLE_WAVE: case COMP_SAWTOOTH_WAVE: {
                // Instantaneous sweep frequency: dt follows the sweep (re-synced whenever
                // the tracked time/div steps), instead of paying for the top end all the time
                const SweepConfig *sweep = component_frequency_sweep(c, &freq);
                if (sweep->enabled) freq = sweep_get_value(sweep, freq, sim->time);
                break;
            }
            case COMP_SOURCE_3PH:
                freq = c->props.source_3ph.frequency;
                break;
            case COMP_PULSE_CURRENT:
            case COMP_PULSE_SOURCE: {
                // repetitive pulses count as a periodic source (start-up kicks with a huge period do not)
                if (c->props.pulse_source.period > 0 && c->props.pulse_source.period < 10.0) freq = 1.0 / c->props.pulse_source.period;
                /* but the pulse itself has to be sampled however rarely it comes round */
                double pw = c->props.pulse_source.pulse_width;
                if (pw > 0 && (min_pulse <= 0 || pw < min_pulse)) min_pulse = pw;
                break;
            }
            default:
                break;
        }

        if (freq > max_freq) {
            max_freq = freq;
        }
    }

    // Calculate time step to ensure smooth waveform visualization
    // More samples per period = smoother sine waves (avoiding triangular appearance)
    double dt;
    if (max_freq > 0) {
        double period = 1.0 / max_freq;

        // Use progressively more samples at higher frequencies for smooth curves
        // With trapezoidal integration 100 samples per period keeps the amplitude and
        // phase error well under 1%; the old 200-300 tiers only made high-frequency
        // circuits crawl in real time.
        if (max_freq <= 100) {
            dt = period / 50.0;
        } else {
            dt = period / 100.0;
        }
    } else {
        // No periodic source at all (DC, kick-started oscillators): nothing here constrains dt,
        // so let the scope's time/div rule decide (it used to force the 100 ns default, which
        // made DC and pulse-only circuits crawl through 2 million steps per screen).
        dt = MAX_TIME_STEP;

        /* ...except that a circuit with no source may still have a frequency: it makes its own.
           A relaxation oscillator, a ring, an LC tank - nothing in the netlist says how fast, so
           the step fell through to the display's rule, which is about twenty samples a division.
           Twenty samples a cycle is enough to draw a waveform and not nearly enough to time one:
           when the period is set by *when a threshold is crossed* rather than by an RC, the step
           quantises the crossing, and the Function Generator and the Triangle/Square generator
           were both shown running 10 % fast, the Ring Oscillator 9.4 %. The audits agreed with
           them, because the audits used a finer step than the app did.

           The period cannot be known before the circuit runs. It can be measured once it has, so
           measure it, and hold the step to the hundred samples a cycle a known source would get.
           Only ever tightening: a measurement that came out slow must not be able to coarsen the
           step that produced it, which is how a loop like this oscillates. */
        double self_period = 0;
        for (int p = 0; p < sim->circuit->num_probes && p < MAX_PROBES; p++) {
            SignalCharacter sc;
            simulation_characterise(sim, p, &sc);
            if (sc.cls != SIGNAL_PERIODIC || sc.period <= 0) continue;
            if (self_period <= 0 || sc.period < self_period) self_period = sc.period;
        }
        if (self_period > 0) {
            double self_dt = self_period / 100.0;
            if (self_dt < dt) dt = self_dt;
        }

        /* And ten samples across the circuit's own fastest natural time constant - see
           circuit_fastest_time_constant for what that is and why a scan for resistors is not
           enough to find it.

           Only in this branch, where there is no periodic source. That is not timidity, it is the
           measurement: applied to every circuit the rule tightens the step on templates whose pace
           is already set by a source, because a non-ideal source carries a default 1 mohm and a
           power supply's 1000 uF against 1 mohm is a 1 us time constant. Resolving that on a 60 Hz
           circuit means a 100 ns step where 333 us would do - three thousand times the work to
           resolve a start-up transient nobody is looking at. The audit battery went from 224
           seconds to over fifteen minutes and was still running.

           When a source sets the pace, the source and display rules already give a step that
           resolves what is on screen. When nothing does - a DC circuit, a hot-plug, a switched
           charge transfer - the circuit's own dynamics are the only thing there is, and they were
           being ignored entirely. */
        /* ...and only if the circuit has not already told us its period by running. An LC or
           crystal oscillator IS its own source, and the measurement above is a far better answer
           than any guess from an R and a C: applied to those, this rule broke Colpitts, Hartley
           and Pierce outright. The reason is the same approximation that makes it useful on a
           hot-plug - "shares a net with" is not "is in series with" - and on an oscillator with a
           1 M bias resistor touching the tank it collapses the step to the floor and the thing
           never starts. Measured period first; this only where there is none.

           Only without error control. With it a step is as long as its error allows, whatever the
           sample, and the record keeps the lowest and the highest between two samples: the 200 A
           of a hot-plug come and go inside one and stand on the scope at their height. The rule
           had that circuit take a million steps a second, and a regulator at rest two million for
           the sake of its 100 nF. */
        if (!sim->adaptive_enabled && !g_rc_step_disabled && self_period <= 0) {
            double tau = circuit_fastest_time_constant(sim->circuit);
            if (tau > 0) {
                double dt_rc = tau / 10.0;
                if (dt_rc < dt) dt = dt_rc;
            }
        }
    }

    /* Five samples across the narrowest pulse, however rare that pulse is. The relaxation
       oscillator is started by a single 20 us kick with a hundred-second period: it counts as no
       frequency at all, the step came out at 50 us, and the kick fell between two samples. It
       only ever started because the first sample happened to land on its leading edge.
       With error control no pulse is stepped over, and the scope shows its height whatever the
       sample. The rule stays all the same: the average, the RMS and the duty of a pulse are read
       from the samples, and some of those have to fall on it. */
    if (min_pulse > 0) {
        double dt_pulse = min_pulse / 5.0;
        if (dt_pulse < dt) dt = dt_pulse;
    }


    /* A motor's electromechanical loop. Current makes torque, torque makes speed, speed makes
       back-EMF - and that loop is advanced between steps rather than solved as one, so a step
       longer than the loop's own time constant does not merely lose accuracy, it oscillates.
       J*R/(kt*kv) is the standard electromechanical time constant and a tenth of it resolves the
       loop with margin.

       Nothing bounded the step for a motor before this. Every motor template has a periodic
       source in it, which sets a short step for its own reasons and hid the problem completely;
       put a motor on a DC supply with nothing else and the step went to the 10 ms ceiling. */
    for (int i = 0; sim && sim->circuit && i < sim->circuit->num_components; i++) {
        Component *m = sim->circuit->components[i];
        // A spark-excited resonator has no RF source to set the solver rate.
        // Use the same resolution as the measured Tesla discharge tests.
        if (m && m->type == COMP_TOROID && dt > 1e-7) dt = 1e-7;
        if (!m || m->type != COMP_DC_MOTOR) continue;
        double Jm = m->props.dc_motor.j_rotor;
        double Rm = m->props.dc_motor.r_armature;
        double ktm = m->props.dc_motor.kt, kvm = m->props.dc_motor.kv;
        if (!(Jm > 0) || !(ktm > 0) || !(kvm > 0)) continue;
        if (!(Rm > 0)) Rm = 1e-3;
        double tau_em = Jm * Rm / (ktm * kvm);
        if (tau_em > 0 && tau_em / 10.0 < dt) dt = tau_em / 10.0;
    }

    // Clamp to valid range
    return CLAMP(dt, MIN_TIME_STEP, MAX_TIME_STEP);
}

double simulation_auto_time_step(Simulation *sim) {
    if (!sim || !sim->circuit) return DEFAULT_TIME_STEP;
    double dt = simulation_accuracy_time_step(sim), longest = sim->circuit->longest_step;
    if (longest > 0) dt = smaller(dt, longest);
    simulation_set_time_step(sim, dt);
    return dt;
}

double simulation_scope_time_step(Simulation *sim, double scope_time_div) {
    if (!sim || scope_time_div <= 0) return DEFAULT_TIME_STEP;
    double display_dt = scope_time_div / 20.0;         // ~20 samples per division (200 per screen)
    double accuracy_dt = simulation_accuracy_time_step(sim);
    double dt = display_dt < accuracy_dt ? display_dt : accuracy_dt;
    dt = CLAMP(dt, MIN_TIME_STEP, MAX_TIME_STEP);

    // Snap down to the 1-2-5 series, then clamp
    double decade = pow(10.0, floor(log10(dt)));
    double m = dt / decade;
    double snapped = (m >= 5.0) ? 5.0 : (m >= 2.0) ? 2.0 : 1.0;
    dt = snapped * decade;
    if (sim->circuit && sim->circuit->longest_step > 0) dt = smaller(dt, sim->circuit->longest_step);
    return CLAMP(dt, MIN_TIME_STEP, MAX_TIME_STEP);
}

double simulation_get_node_voltage(Simulation *sim, int node_id) {
    if (!sim || !sim->circuit) return 0;

    Node *node = circuit_get_node(sim->circuit, node_id);
    return node ? node->voltage : 0;
}

double simulation_get_probe_voltage(Simulation *sim, int probe_idx) {
    if (!sim || !sim->circuit || probe_idx < 0 || probe_idx >= sim->circuit->num_probes) {
        return 0;
    }
    return sim->circuit->probes[probe_idx].voltage;
}

int simulation_get_history(Simulation *sim, int probe_idx,
                           double *times, double *values, int max_points) {
    if (!sim || probe_idx < 0 || probe_idx >= MAX_PROBES) return 0;
    // Also check against actual number of probes in circuit to avoid stale data
    if (sim->circuit && probe_idx >= sim->circuit->num_probes) return 0;

    int count = MIN(sim->history_count, max_points);

    for (int i = 0; i < count; i++) {
        int idx = (sim->history_start + sim->history_count - count + i) % MAX_HISTORY;
        times[i] = sim->history[idx].time;
        values[i] = sim->history[idx].values[probe_idx];
    }

    return count;
}

int simulation_get_ranges(Simulation *sim, int probe_idx, ProbeRange *ranges, int max_points) {
    if (!sim || probe_idx < 0 || probe_idx >= MAX_PROBES || (sim->circuit && probe_idx >= sim->circuit->num_probes)) return 0;
    int count = MIN(sim->history_count, max_points);
    for (int i = 0; i < count; i++)
        ranges[i] = sim->history_range[(sim->history_start + sim->history_count - count + i) % MAX_HISTORY][probe_idx];
    return count;
}

/* See the comment in simulation.h. The classification is made from the recorded history rather
   than from the netlist on purpose: what a circuit is doing is a property of the run, and a
   template that has quietly stopped oscillating should be reported as static, not excused because
   its netlist contains a crystal. */
void simulation_characterise(Simulation *sim, int probe_idx, SignalCharacter *out) {
    if (!out) return;
    memset(out, 0, sizeof *out);
    out->cls = SIGNAL_STATIC;
    if (!sim) return;

    static double th[MAX_HISTORY], tv[MAX_HISTORY];
    int n = simulation_get_history(sim, probe_idx, th, tv, MAX_HISTORY);
    out->samples = n;
    if (n < 4) return;

    double lo = tv[0], hi = tv[0], sum = 0;
    for (int i = 0; i < n; i++) {
        if (tv[i] < lo) lo = tv[i];
        if (tv[i] > hi) hi = tv[i];
        sum += tv[i];
    }
    double span = hi - lo;
    out->amplitude = span / 2.0;
    out->dc = sum / n;

    /* "Does not move" has to be relative to the size of the thing: a 5 V rail wobbling by a
       millivolt is static, and a millivolt signal swinging by a millivolt is not. */
    double scale = fabs(hi) > fabs(lo) ? fabs(hi) : fabs(lo);
    /* Relative to the size of the thing, and never below a microvolt in absolute terms. The
       X-Y Plotter idles at about 1e-10 V of solver residue, which is not a signal by any measure
       this program can display, and calling it one made its class depend on the time step. */
    if (span <= 1e-6 * (scale + 1e-12) + 1e-6) return;

    /* Rising crossings of the mid-level, interpolated, and the intervals between them. A periodic
       signal has intervals that agree; a sweep or a staircase has intervals that march. */
    double mid = 0.5 * (lo + hi);
    static double xt[MAX_HISTORY];
    int nx = 0;
    for (int i = 1; i < n && nx < MAX_HISTORY; i++) {
        if (tv[i - 1] < mid && tv[i] >= mid) {
            double d = tv[i] - tv[i - 1];
            double frac = (d != 0.0) ? (mid - tv[i - 1]) / d : 0.0;
            xt[nx++] = th[i - 1] + frac * (th[i] - th[i - 1]);
        }
    }
    out->cycles = nx > 0 ? nx - 1 : 0;

    if (nx < 3) {
        out->cls = SIGNAL_ONESHOT;      /* it moved, and crossed its own middle once or not at all */
    } else {
        /* Judge the settled part, not the start-up. An oscillator building up has intervals that
           genuinely disagree - it is changing - and reading the whole record at once made the
           Hartley and the Clapp come out "stepped" at one step and "periodic" at another, which
           is a statement about where the run happened to stop rather than about the circuit. Take
           a provisional period from the median interval, use it to find where the envelope stopped
           changing, and judge from the crossings after that. Every circuit settles at its own rate;
           this is how a suite asks each one on its own terms rather than on a fixed schedule. */
        static double iv[MAX_HISTORY];
        for (int i = 1; i < nx; i++) iv[i - 1] = xt[i] - xt[i - 1];
        int niv = nx - 1;
        for (int i = 1; i < niv; i++) {          /* insertion sort: niv is small and nearly sorted */
            double k = iv[i]; int j = i - 1;
            while (j >= 0 && iv[j] > k) { iv[j + 1] = iv[j]; j--; }
            iv[j + 1] = k;
        }
        double prov = iv[niv / 2];

        double t_from = th[0];
        if (prov > 0) {
            double w = 3.0 * prov;
            double f_lo = 1e300, f_hi = -1e300;
            for (int i = n - 1; i >= 0 && th[n - 1] - th[i] <= w; i--) {
                if (tv[i] < f_lo) f_lo = tv[i];
                if (tv[i] > f_hi) f_hi = tv[i];
            }
            double tol = 0.02 * (f_hi - f_lo) + 1e-12;
            for (int i = 0; i < n; i++) {
                double w_lo = 1e300, w_hi = -1e300;
                for (int j = i; j < n && th[j] - th[i] <= w; j++) {
                    if (tv[j] < w_lo) w_lo = tv[j];
                    if (tv[j] > w_hi) w_hi = tv[j];
                }
                if (fabs(w_lo - f_lo) <= tol && fabs(w_hi - f_hi) <= tol) { t_from = th[i]; break; }
            }
        }
        out->settle_time = t_from;

        int s0 = 0;
        while (s0 < nx && xt[s0] < t_from) s0++;
        if (nx - s0 < 3) s0 = 0;        /* nothing settled to speak of: judge what there is */

        double mean_iv = (xt[nx - 1] - xt[s0]) / (double)(nx - 1 - s0);
        double worst = 0;
        for (int i = s0 + 1; i < nx; i++) {
            double e = fabs((xt[i] - xt[i - 1]) - mean_iv);
            if (e > worst) worst = e;
        }
        /* 5 % of the mean interval: loose enough for an adaptive step landing crossings on
           different samples, tight enough that a sweep does not pass as periodic. */
        if (mean_iv > 0 && worst <= 0.05 * mean_iv) {
            out->cls = SIGNAL_PERIODIC;
            out->period = mean_iv;
            out->frequency = 1.0 / mean_iv;
        } else {
            out->cls = SIGNAL_STEPPED;
        }

        /* the amplitude and level of the settled part, which is what a reader means by them */
        double slo = 1e300, shi = -1e300, ssum = 0; int sn = 0;
        for (int i = 0; i < n; i++) {
            if (th[i] < t_from) continue;
            if (tv[i] < slo) slo = tv[i];
            if (tv[i] > shi) shi = tv[i];
            ssum += tv[i]; sn++;
        }
        if (sn > 1) { out->amplitude = (shi - slo) / 2.0; out->dc = ssum / sn; }
    }

    /* When it settled: the first moment from which the envelope already looks like the envelope at
       the end. A few cycles make the comparison window for something periodic, a tenth of the
       record for anything else. This is what a suite should wait for instead of a fixed number of
       divisions - a crystal taking milliseconds to start and an RC taking microseconds both get
       what they need, and neither holds up the run. */
    {
        double w = (out->cls == SIGNAL_PERIODIC && out->period > 0)
                   ? 3.0 * out->period : (th[n - 1] - th[0]) / 10.0;
        if (w <= 0) { out->settle_time = th[n - 1]; return; }

        double f_lo = 1e300, f_hi = -1e300;
        for (int i = n - 1; i >= 0 && th[n - 1] - th[i] <= w; i--) {
            if (tv[i] < f_lo) f_lo = tv[i];
            if (tv[i] > f_hi) f_hi = tv[i];
        }
        double tol = 0.02 * (f_hi - f_lo) + 1e-12;
        out->settle_time = th[n - 1];
        for (int i = 0; i < n; i++) {
            double w_lo = 1e300, w_hi = -1e300;
            for (int j = i; j < n && th[j] - th[i] <= w; j++) {
                if (tv[j] < w_lo) w_lo = tv[j];
                if (tv[j] > w_hi) w_hi = tv[j];
            }
            if (fabs(w_lo - f_lo) <= tol && fabs(w_hi - f_hi) <= tol) { out->settle_time = th[i]; break; }
        }
    }
}

const char *simulation_get_error(Simulation *sim) {
    return sim ? sim->error_msg : "No simulation";
}

void simulation_clear_error(Simulation *sim) {
    if (sim) {
        sim->has_error = false;
        sim->error_msg[0] = '\0';
    }
}
