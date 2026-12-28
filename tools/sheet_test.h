/* ---------------------------------------------------------------------------------------
 * --sheet-test: parts with a data sheet that are more than one junction or one gate, as they
 * come out of the palette, each against the figures of its sheet at three points or more.
 *
 * MPSA14 and MMBTA64 (onsemi), 2N2646, LM13700, CD4046B, a BSIM3 card, a small motor, Zener diodes,
 * power MOSFETs, the NE555's output and a spark gap in air. What oscillates or times is run at several step sizes, and the answers have to
 * agree with each other as well as with the sheet.
 * ------------------------------------------------------------------------------------- */

/* What holds a pin: 'v' a voltage, behind some ohms if there are any, 'i' a current into the pin, 0 nothing */
typedef struct { char kind; double value, ohm; } PinHold;
typedef struct {
    Circuit *c;
    Simulation *sim;
    Component *part, *hold[5];
    int node[5], zero;
} SheetRig;

static double sheet_volts(const SheetRig *r, int pin) {
    int row = r->c->node_map[r->node[pin]];
    return row > 0 ? vector_get(r->sim->solution, row - 1) : 0;
}

/* The current into a pin that a source holds */
static double sheet_amps(const SheetRig *r, int pin) {
    const Component *h = r->hold[pin];
    return h && h->type == COMP_DC_VOLTAGE ? -vector_get(r->sim->solution, r->c->num_matrix_nodes + h->voltage_var_idx) : NAN;
}

static void sheet_close(SheetRig *r) {
    if (r->sim) simulation_free(r->sim);
    circuit_free(r->c);
    memset(r, 0, sizeof *r);
}

static bool sheet_open(SheetRig *r, ComponentType type, const PinHold *hold, void (*set)(Component *)) {
    memset(r, 0, sizeof *r);
    Circuit *c = r->c = circuit_create();
    Component *part = r->part = c ? pt_add(c, type, 1000, 1000, 0) : NULL, *ground = c ? pt_add(c, COMP_GROUND, 0, 0, 0) : NULL;
    if (!part || !ground) return false;
    if (set) set(part);
    r->zero = ground->node_ids[0] = pt_node(c, 0, -20);
    for (int k = 0; k < part->num_terminals; k++) {
        float x = 2000 + 100.0f * k;
        int pin = part->node_ids[k] = r->node[k] = pt_node(c, x, 0);
        if (!hold[k].kind) continue;
        if (hold[k].kind == 'v' && hold[k].ohm > 0) {
            Component *ohm = pt_add(c, COMP_RESISTOR, x, 300, 0);
            if (!ohm) return false;
            ohm->props.resistor.resistance = hold[k].ohm;
            ohm->node_ids[1] = pin;
            pin = ohm->node_ids[0] = pt_node(c, x, 600);
        }
        Component *h = r->hold[k] = pt_add(c, hold[k].kind == 'i' ? COMP_DC_CURRENT : COMP_DC_VOLTAGE, x, 900, 0);
        if (!h) return false;
        if (hold[k].kind == 'i') h->props.dc_current.current = -hold[k].value;      /* it takes its current in at + */
        else h->props.dc_voltage.voltage = hold[k].value;
        h->node_ids[0] = pin;
        h->node_ids[1] = r->zero;
    }
    return true;
}

static bool sheet_solve(SheetRig *r) {
    r->sim = simulation_create(r->c);
    return r->sim && simulation_dc_analysis(r->sim) && r->sim->dc_converged;
}

/* Two-terminal part between a pin (or a net of its own, -1) and ground */
static Component *sheet_across(SheetRig *r, ComponentType type, int a, int b) {
    Component *p = pt_add(r->c, type, 3000 + 100.0f * r->c->num_components, 1500, 0);
    if (!p) return NULL;
    p->node_ids[0] = a;
    p->node_ids[1] = b;
    return p;
}

static int g_sheet_total, g_sheet_fails;
static void sheet_say(const char *what, double got, double want, double within, const char *why) {
    bool good = fabs(got - want) <= within;
    g_sheet_total++;
    g_sheet_fails += !good;
    printf("%s sheet %-15s %11.5g  for %-9.5g %s\n", good ? " OK " : "FAIL", what, got, want, why);
}

/* ---- At rest ---- */
typedef struct {
    ComponentType type;
    PinHold hold[5];
    char read;                      /* 'v' the volts from pin a to pin b, or to ground from past its pins, 'i' the current into pin a, 'h' the one into a over the one into b */
    int a, b;
    double want, within;
    const char *why;
    double celsius;                 /* 0 for 25 */
} SheetCheck;

enum { DB, DC, DE };                /* a Darlington's pins */
#define NPN_ON(amps)  {{'v', 0}, {'v', 3.8}, {'i', -(amps)}}            /* about 5 V from collector to emitter */
#define PNP_ON(amps)  {{'v', 0}, {'v', -3.8}, {'i', amps}}
#define NPN_SAT(amps) {{'i', (amps) / 1000}, {'i', amps}, {'v', 0}}     /* a thousand times the base current */
#define PNP_SAT(amps) {{'i', -(amps) / 1000}, {'i', -(amps)}, {'v', 0}}

enum { UE, UB2, UB1 };              /* a unijunction's */
enum { OM, OP, OO, OB };            /* an OTA's: -, +, out, bias */
enum { TV, TG, TT, TH, TO };        /* a 555's: supply, ground, trigger, threshold, out */
#define TIMER_HIGH(volts, amps) {{'v', volts}, {'v', 0}, {'v', 0}, {'v', 0}, {'i', -(amps)}}
#define TIMER_LOW(volts, amps)  {{'v', volts}, {'v', 0}, {'v', volts}, {'v', volts}, {'i', amps}}

static const SheetCheck sheet_checks[] = {
    /* NE555 (TI, SLFS022): figure 5-4 and the table for the output that is high, figures 5-1 to 5-3 for the one that is
       low. Where the table and the figures differ, on the low side, these are the figures. */
    {COMP_555_TIMER, TIMER_HIGH(15, 1e-3),  'v', TV, TO, 1.30, .03, "NE555: supply to output that is high, 1 mA"},
    {COMP_555_TIMER, TIMER_HIGH(5, 10e-3),  'v', TV, TO, 1.40, .03, "at 10 mA, on 5 V"},
    {COMP_555_TIMER, TIMER_HIGH(15, 10e-3), 'v', TV, TO, 1.40, .03, "at 10 mA, on 15 V"},
    {COMP_555_TIMER, TIMER_HIGH(15, 50e-3), 'v', TV, TO, 1.51, .03, "at 50 mA"},
    {COMP_555_TIMER, TIMER_HIGH(5, .1),     'v', TV, TO, 1.65, .06, "at 100 mA, 1.61 in the figure and 1.7 in the table"},
    {COMP_555_TIMER, TIMER_HIGH(15, .2),    'v', TV, TO, 2.5,  .1,  "at 200 mA (table)"},
    {COMP_555_TIMER, TIMER_HIGH(15, 10e-3), 'v', TV, TO, 1.69, .05, "at 10 mA, -55 C", -55},
    {COMP_555_TIMER, TIMER_HIGH(15, .1),    'v', TV, TO, 1.83, .05, "at 100 mA, -55 C", -55},
    {COMP_555_TIMER, TIMER_HIGH(15, 10e-3), 'v', TV, TO, 1.01, .03, "at 10 mA, 125 C", 125},
    {COMP_555_TIMER, TIMER_HIGH(15, .1),    'v', TV, TO, 1.33, .04, "at 100 mA, 125 C", 125},
    {COMP_555_TIMER, TIMER_LOW(5, 5e-3),    'v', TO, TG, .028, .006, "NE555: output that is low, 5 mA on 5 V"},
    {COMP_555_TIMER, TIMER_LOW(5, 20e-3),   'v', TO, TG, .100, .02, "at 20 mA"},
    {COMP_555_TIMER, TIMER_LOW(5, 40e-3),   'v', TO, TG, .233, .03, "at 40 mA"},
    {COMP_555_TIMER, TIMER_LOW(5, 80e-3),   'v', TO, TG, 1.58, .06, "at 80 mA, past what its transistor carries"},
    {COMP_555_TIMER, TIMER_LOW(10, 10e-3),  'v', TO, TG, .041, .006, "at 10 mA on 10 V"},
    {COMP_555_TIMER, TIMER_LOW(10, 50e-3),  'v', TO, TG, .206, .03, "at 50 mA"},
    {COMP_555_TIMER, TIMER_LOW(15, 10e-3),  'v', TO, TG, .037, .006, "at 10 mA on 15 V"},
    {COMP_555_TIMER, TIMER_LOW(15, 50e-3),  'v', TO, TG, .178, .03, "at 50 mA"},
    {COMP_555_TIMER, TIMER_LOW(15, 90e-3),  'v', TO, TG, .414, .05, "at 90 mA"},
    {COMP_555_TIMER, TIMER_LOW(15, .2),     'v', TO, TG, 2.5,  .15, "at 200 mA (table)"},
    {COMP_555_TIMER, TIMER_LOW(5, 20e-3),   'v', TO, TG, .125, .03, "at 20 mA on 5 V, 125 C", 125},
    {COMP_555_TIMER, TIMER_LOW(15, 50e-3),  'v', TO, TG, .225, .03, "at 50 mA on 15 V, 125 C", 125},
    /* MPSA14, figures 3 to 9 */
    {COMP_NPN_DARLINGTON, NPN_ON(1e-3),  'v', DB, DE, 1.11, 0.03, "MPSA14: base to emitter at 1 mA, 5 V"},
    {COMP_NPN_DARLINGTON, NPN_ON(10e-3), 'v', DB, DE, 1.22, 0.03, "at 10 mA"},
    {COMP_NPN_DARLINGTON, NPN_ON(0.1),   'v', DB, DE, 1.35, 0.03, "at 100 mA"},
    {COMP_NPN_DARLINGTON, NPN_ON(10e-3), 'v', DB, DE, 0.76, 0.03, "at 10 mA and 125 C", 125},
    {COMP_NPN_DARLINGTON, NPN_ON(10e-3), 'v', DB, DE, 1.50, 0.03, "at 10 mA and -40 C", -40},
    {COMP_NPN_DARLINGTON, NPN_ON(1e-3),  'h', DC, DB, 102e3, 15e3, "current gain at 1 mA"},
    {COMP_NPN_DARLINGTON, NPN_ON(10e-3), 'h', DC, DB, 102e3, 15e3, "at 10 mA"},
    {COMP_NPN_DARLINGTON, NPN_ON(0.1),   'h', DC, DB, 102e3, 15e3, "at 100 mA"},
    {COMP_NPN_DARLINGTON, NPN_ON(10e-3), 'h', DC, DB, 177e3, 44e3, "at 10 mA and 125 C", 125},
    {COMP_NPN_DARLINGTON, NPN_ON(10e-3), 'h', DC, DB, 45e3,  11e3, "at 10 mA and -40 C", -40},
    {COMP_NPN_DARLINGTON, NPN_SAT(1e-3), 'v', DC, DE, 0.63, 0.05, "saturated at 1 mA: a junction and a saturated transistor"},
    {COMP_NPN_DARLINGTON, NPN_SAT(10e-3),'v', DC, DE, 0.69, 0.05, "at 10 mA"},
    {COMP_NPN_DARLINGTON, NPN_SAT(0.1),  'v', DC, DE, 0.77, 0.05, "at 100 mA"},
    {COMP_NPN_DARLINGTON, NPN_SAT(0.1),  'v', DB, DE, 1.40, 0.05, "and its base, at 100 mA"},
    {COMP_NPN_DARLINGTON, {{'v', 0.7}, {'v', 5}, {'v', 0}}, 'i', DC, DE, 0, 1e-6, "off at one junction's drop"},
    /* MMBTA64, figures 1 to 5 */
    {COMP_PNP_DARLINGTON, PNP_ON(1e-3),  'v', DE, DB, 1.15, 0.03, "MMBTA64: emitter to base at 1 mA, 5 V"},
    {COMP_PNP_DARLINGTON, PNP_ON(10e-3), 'v', DE, DB, 1.25, 0.03, "at 10 mA"},
    {COMP_PNP_DARLINGTON, PNP_ON(0.1),   'v', DE, DB, 1.40, 0.03, "at 100 mA"},
    {COMP_PNP_DARLINGTON, PNP_ON(1e-3),  'h', DC, DB, 20e3, 3e3,  "current gain at 1 mA"},
    {COMP_PNP_DARLINGTON, PNP_ON(10e-3), 'h', DC, DB, 36e3, 5.4e3,"at 10 mA"},
    {COMP_PNP_DARLINGTON, PNP_ON(0.1),   'h', DC, DB, 40e3, 6e3,  "at 100 mA"},
    {COMP_PNP_DARLINGTON, PNP_ON(1e-3),  'h', DC, DB, 88e3, 22e3, "at 1 mA and 125 C", 125},
    {COMP_PNP_DARLINGTON, PNP_ON(10e-3), 'h', DC, DB, 125e3, 31e3,"at 10 mA and 125 C", 125},
    {COMP_PNP_DARLINGTON, PNP_ON(10e-3), 'h', DC, DB, 7.8e3, 2e3, "at 10 mA and -55 C", -55},
    {COMP_PNP_DARLINGTON, PNP_SAT(1e-3), 'v', DE, DC, 0.69, 0.05, "saturated at 1 mA"},
    {COMP_PNP_DARLINGTON, PNP_SAT(10e-3),'v', DE, DC, 0.75, 0.05, "at 10 mA"},
    {COMP_PNP_DARLINGTON, PNP_SAT(30e-3),'v', DE, DC, 0.79, 0.05, "at 30 mA"},
    /* 2N2646 */
    {COMP_UJT, {{0}, {'v', 3}, {'v', 0}},             'i', UB2, 0, 3 / 7e3, 0.01e-3, "2N2646: 7k from base to base"},
    {COMP_UJT, {{0}, {'v', -3}, {'v', 0}},            'i', UB2, 0, -3 / 7e3, 0.01e-3, "the other way round"},
    {COMP_UJT, {{0}, {'v', 3}, {'v', 0}},             'i', UB2, 0, 3 / 8.75e3, 0.01e-3, "0.5 % more for each degree: 8.75k at 75 C", 75},
    {COMP_UJT, {{'v', 6}, {'v', 10}, {'v', 0}},       'i', UE, 0, 0, 12e-6, "its emitter takes nothing at 6 V of 10, below the peak"},
    {COMP_UJT, {{'i', 50e-3}, {'v', 10}, {'v', 0}},   'v', UE, UB1, 3.5, 0.2, "fired: 50 mA into it at 3.5 V, 10 V from base to base"},
    {COMP_UJT, {{'i', 50e-3}, {'v', 10}, {'v', 0}},   'i', UB2, 0, 15e-3, 1e-3, "and 15 mA from the other base"},
    /* LM13700 between +15 V and -15 V, 500 uA into its bias pin. An output's current is into the pin */
    {COMP_OTA, {{'v', -0.5}, {'v', 0.5}, {'v', 0}, {'i', 500e-6}}, 'i', OO, 0, -500e-6, 15e-6, "LM13700: all of its bias current comes out"},
    {COMP_OTA, {{'v', 0.5}, {'v', -0.5}, {'v', 0}, {'i', 500e-6}}, 'i', OO, 0, 500e-6, 15e-6, "or goes in"},
    {COMP_OTA, {{'v', -0.5}, {'v', 0.5}, {'v', 0}, {'i', 5e-6}},   'i', OO, 0, -5e-6, 0.15e-6, "5 uA of it"},
    {COMP_OTA, {{'v', -0.5e-3}, {'v', 0.5e-3}, {'v', 0}, {'i', 500e-6}}, 'i', OO, 0, -9.73e-6, 0.3e-6, "9.7 mS: q/2kT for each ampere of bias"},
    {COMP_OTA, {{'v', -0.5e-3}, {'v', 0.5e-3}, {'v', 0}, {'i', 50e-6}},  'i', OO, 0, -0.973e-6, 0.03e-6, "a tenth of it at 50 uA"},
    {COMP_OTA, {{'v', -0.5e-3}, {'v', 0.5e-3}, {'v', 0}, {'i', 500e-6}}, 'i', OO, 0, -7.29e-6, 0.3e-6, "and less when it is hot, 125 C", 125},
    {COMP_OTA, {{'v', -25e-3}, {'v', 25e-3}, {'v', 0}, {'i', 500e-6}},   'i', OO, 0, -375e-6, 11e-6, "50 mV: tanh(50/51.4) of the bias"},
    {COMP_OTA, {{'v', -0.5}, {'v', 0.5}, {'v', 0, 1e6}, {'i', 500e-6}},  'v', OO, OO + 10, 14.2, 0.15, "up to 14.2 V into 1M"},
    {COMP_OTA, {{'v', 0.5}, {'v', -0.5}, {'v', 0, 1e6}, {'i', 500e-6}},  'v', OO, OO + 10, -14.4, 0.15, "and down to -14.4 V"},
    {COMP_OTA, {{'v', -0.5}, {'v', 0.5}, {'v', 0}, {0}},                 'i', OO, 0, 0, 1e-9, "nothing at all without bias"},
    {COMP_OTA, {{'v', 0}, {'v', 0}, {'v', 0}, {'i', 10e-6}},  'v', OB, OB + 10, -15 + 1.23, 0.05, "its bias pin, two junctions above -15 V: 10 uA"},
    {COMP_OTA, {{'v', 0}, {'v', 0}, {'v', 0}, {'i', 100e-6}}, 'v', OB, OB + 10, -15 + 1.35, 0.05, "100 uA"},
    {COMP_OTA, {{'v', 0}, {'v', 0}, {'v', 0}, {'i', 1e-3}},   'v', OB, OB + 10, -15 + 1.48, 0.05, "1 mA"},
    {COMP_OTA, {{'v', 0}, {'v', 0}, {'v', 0}, {'i', 500e-6}}, 'i', OP, 0, 2e-6, 0.5e-6, "2 uA into each input"},
};
#undef NPN_ON
#undef PNP_ON
#undef NPN_SAT
#undef PNP_SAT

static void sheet_at_rest(void) {
    for (size_t i = 0; i < sizeof sheet_checks / sizeof *sheet_checks; i++) {
        const SheetCheck *s = &sheet_checks[i];
        SheetRig r;
        g_environment.temperature = s->celsius ? s->celsius : 25;
        double got = NAN;
        if (sheet_open(&r, s->type, s->hold, NULL) && sheet_solve(&r))
            got = s->read == 'v' ? sheet_volts(&r, s->a) - (s->b < r.part->num_terminals ? sheet_volts(&r, s->b) : 0)
                : s->read == 'i' ? sheet_amps(&r, s->a) : sheet_amps(&r, s->a) / sheet_amps(&r, s->b);
        sheet_say(component_get_info(s->type)->name, got, s->want, s->within, s->why);
        sheet_close(&r);
    }
    g_environment.temperature = 25;
}

/* ---- A Darlington's gain at 100 MHz, which times 100 MHz is what its sheet calls fT ---- */
static double darlington_ft(ComponentType type, double amps) {
    double sign = type == COMP_NPN_DARLINGTON ? 1 : -1, base = NAN, gain = NAN;
    SheetRig r;
    PinHold biased[4] = {{'v', 0}, {'v', sign * 3.8}, {'i', -sign * amps}};
    if (sheet_open(&r, type, biased, NULL) && sheet_solve(&r)) base = sheet_amps(&r, DB);
    sheet_close(&r);
    PinHold driven[4] = {{0}, {'v', sign * 5}, {'v', 0}};
    if (isfinite(base) && sheet_open(&r, type, driven, NULL)) {
        Component *in = sheet_across(&r, COMP_AC_CURRENT, r.zero, r.node[DB]);
        if (in) {
            in->props.ac_current.offset = base;
            in->props.ac_current.amplitude = 1;
            in->props.ac_current.phase = 0;
        }
        if (in && sheet_solve(&r)) {
            char why[160] = "";
            Vector *v = small_signal_solve(r.sim, 100e6, NULL, why, sizeof why);
            int row = r.c->num_matrix_nodes + r.hold[DC]->voltage_var_idx;
            if (v) gain = hypot(vector_get(v, row), vector_get(v, r.sim->solution_size + row));
            vector_free(v);
        }
    }
    sheet_close(&r);
    return gain * 100e6;
}

/* ---- The unijunction's curve and what is built on it ---- */
static double ujt_emitter(double amps, double vbb, double rb2) {
    PinHold hold[4] = {{'i', amps}, {'v', vbb, rb2}, {'v', 0}};
    SheetRig r;
    double volts = sheet_open(&r, COMP_UJT, hold, NULL) && sheet_solve(&r) ? sheet_volts(&r, UE) : NAN;
    sheet_close(&r);
    return volts;
}

/* Where the emitter's voltage turns, between two currents: at the peak (way 1) or the valley (way -1) */
static double ujt_turns(double vbb, double rb2, double low, double high, int way, double *volts) {
    const double golden = 0.6180339887;
    double a = log(low), b = log(high);
    for (int i = 0; i < 40; i++) {
        double x = b - golden * (b - a), y = a + golden * (b - a);
        if (way * ujt_emitter(exp(x), vbb, rb2) > way * ujt_emitter(exp(y), vbb, rb2)) b = y;
        else a = x;
    }
    *volts = ujt_emitter(exp((a + b) / 2), vbb, rb2);
    return exp((a + b) / 2);
}

/* The relaxation oscillator: r from 20 V to the emitter, 10 nF from there to ground. Gives its period, 0 for one that
   stands still, and the voltages it goes between. */
static double ujt_period(double ohms, double step, double run, double *lowest, double *highest) {
    PinHold hold[4] = {{'v', 20, ohms}, {'v', 20}, {'v', 0}};
    SheetRig r;
    double first = 0, last = 0, was = 0;
    int fired = 0;
    *lowest = INFINITY;
    *highest = -INFINITY;
    bool ok = sheet_open(&r, COMP_UJT, hold, NULL);
    Component *cap = ok ? sheet_across(&r, COMP_CAPACITOR, r.node[UE], r.zero) : NULL;
    if (cap) {
        cap->props.capacitor.capacitance = 10e-9;
        cap->props.capacitor.force_zero = true;
    }
    ok = cap && (r.sim = simulation_create(r.c)) && simulation_dc_analysis(r.sim);
    if (ok) {
        simulation_set_time_step(r.sim, step);
        simulation_start(r.sim);
    }
    while (ok && r.sim->time < run) {
        ok = simulation_step(r.sim);
        double v = sheet_volts(&r, UE);
        if (was > 8 && v <= 8) {
            last = r.sim->time - r.sim->time_step * (8 - v) / (was - v);
            if (!fired++) first = last;
        }
        if (fired && v < *lowest) *lowest = v;
        if (fired && v > *highest) *highest = v;
        was = v;
    }
    if (!fired) *lowest = *highest = was;
    sheet_close(&r);
    return !ok ? NAN : fired > 1 ? (last - first) / (fired - 1) : 0;
}

static void sheet_unijunction(void) {
    double peak[3], valley, at;
    for (int k = 0; k < 3; k++) ujt_turns(10 * (k + 1), 0, 1e-9, 1e-4, 1, &peak[k]);
    sheet_say("UJT", (peak[1] - peak[0]) / 10, 0.655, 0.005, "2N2646: the peak rises by 0.655 of the volts between its bases, 10 to 20 V");
    sheet_say("UJT", (peak[2] - peak[1]) / 10, 0.655, 0.005, "and 20 to 30 V");
    at = ujt_turns(25, 0, 1e-9, 1e-4, 1, &peak[0]);
    sheet_say("UJT", at * 1e6, 1, 0.5, "uA at the peak, 25 V");
    at = ujt_turns(20, 100, 1e-3, 50e-3, -1, &valley);
    sheet_say("UJT", at * 1e3, 6, 1, "mA in the valley, 20 V behind 100 ohm");
    double low, high, period[4];
    static const double step[] = {10e-6, 3e-6, 1e-6, 0.3e-6};
    for (int k = 0; k < 4; k++) period[k] = ujt_period(100e3, step[k], 20e-3, &low, &high) * 1e3;
    sheet_say("UJT", period[3], 1.064, 0.05, "ms: 100k and 10 nF oscillate at RC ln(1 / (1 - 0.655))");
    for (int k = 0; k < 3; k++) {
        char why[80];
        snprintf(why, sizeof why, "the same with a step of %g us as with 0.3", step[k] * 1e6);
        sheet_say("UJT", period[k], period[3], 0.005 * period[3], why);
    }
    sheet_say("UJT", ujt_period(1e3, 1e-6, 5e-3, &low, &high), 0, 0, "with 1k it stays on: more than the valley current goes in");
    sheet_say("UJT", ujt_period(47e6, 1e-3, 5, &low, &high), 0, 0, "with 47M it never fires: less than the peak current goes in");
}

/* ---- An amplifier with its output on its - input ---- */
typedef enum { FOLLOW, FOLLOW_BEHIND_1M, TIMES_101_LOW, TIMES_101_HIGH } Loop;
static bool amp_open(SheetRig *r, ComponentType type, Loop loop, const PinHold *plus, double amps) {
    PinHold hold[4] = {{0}, *plus, {0}, {amps > 0 ? 'i' : 0, amps}};
    if (!sheet_open(r, type, hold, NULL)) return false;
    if (loop == FOLLOW) {
        r->part->node_ids[OM] = r->node[OM] = r->node[OO];
        return true;
    }
    Component *back = sheet_across(r, COMP_RESISTOR, r->node[OM], r->node[OO]);
    if (back) back->props.resistor.resistance = loop == FOLLOW_BEHIND_1M ? 1e6 : loop == TIMES_101_LOW ? 1e3 : 100e3;
    if (loop == FOLLOW_BEHIND_1M) return back != NULL;
    Component *down = sheet_across(r, COMP_RESISTOR, r->node[OM], r->zero);
    if (down) down->props.resistor.resistance = loop == TIMES_101_LOW ? 10 : 1e3;
    return back && down;
}

static double amp_rests(Loop loop, double volts, double ohms) {
    PinHold plus = {'v', volts, ohms};
    SheetRig r;
    double out = amp_open(&r, COMP_OPAMP_REAL, loop, &plus, 0) && sheet_solve(&r) ? sheet_volts(&r, OO) : NAN;
    sheet_close(&r);
    return out;
}

/* Its gain for a small signal at one frequency. farads from the output to ground */
static double amp_gain(ComponentType type, Loop loop, double amps, double farads, double hz) {
    PinHold plus = {0};
    SheetRig r;
    double gain = NAN;
    bool ok = amp_open(&r, type, loop, &plus, amps);
    Component *in = ok ? sheet_across(&r, COMP_AC_VOLTAGE, r.node[OP], r.zero) : NULL;
    Component *cap = in && farads > 0 ? sheet_across(&r, COMP_CAPACITOR, r.node[OO], r.zero) : NULL;
    if (cap) cap->props.capacitor.capacitance = farads;
    if (in) {
        in->props.ac_voltage.amplitude = 1;
        in->props.ac_voltage.offset = 0;
        if (sheet_solve(&r)) {
            char why[160] = "";
            Vector *v = small_signal_solve(r.sim, hz, NULL, why, sizeof why);
            int row = r.c->node_map[r.node[OO]] - 1;
            if (v) gain = hypot(vector_get(v, row), vector_get(v, r.sim->solution_size + row));
            vector_free(v);
        }
    }
    sheet_close(&r);
    return gain;
}

/* How fast a follower goes from -5 V to 5 V, in V/us between -3 V and 3 V */
static double amp_slews(ComponentType type, double amps, double farads, double step) {
    PinHold plus = {0};
    SheetRig r;
    double from = 0, to = 0, was = -5;
    bool ok = amp_open(&r, type, FOLLOW, &plus, amps);
    Component *in = ok ? sheet_across(&r, COMP_SQUARE_WAVE, r.node[OP], r.zero) : NULL;
    Component *cap = in && farads > 0 ? sheet_across(&r, COMP_CAPACITOR, r.node[OO], r.zero) : NULL;
    if (cap) cap->props.capacitor.capacitance = farads;
    if (in) {
        in->props.square_wave.frequency = 5e3;
        in->props.square_wave.phase = 180;
    }
    ok = in && sheet_solve(&r);
    if (ok) {
        simulation_set_time_step(r.sim, step);
        simulation_start(r.sim);
    }
    while (ok && r.sim->time < 199e-6) {
        ok = simulation_step(r.sim);
        double v = sheet_volts(&r, OO);
        if (was < -3 && v >= -3) from = r.sim->time - r.sim->time_step * (v + 3) / (v - was);
        if (was < 3 && v >= 3) to = r.sim->time - r.sim->time_step * (v - 3) / (v - was);
        was = v;
    }
    sheet_close(&r);
    return ok && to > from ? 6e-6 / (to - from) : NAN;
}

/* The time constant with which a follower settles after a step of 40 mV, which is too small to slew (ns) */
static double amp_settles(ComponentType type, double step) {
    PinHold plus = {0};
    SheetRig r;
    bool ok = amp_open(&r, type, FOLLOW, &plus, 0);
    Component *in = ok ? sheet_across(&r, COMP_SQUARE_WAVE, r.node[OP], r.zero) : NULL;
    if (in) {
        in->props.square_wave.frequency = 100e3;
        in->props.square_wave.amplitude = 0.02;
        in->props.square_wave.phase = 180;
    }
    if (ok) r.part->props.opamp.ideal = false;
    ok = in && sheet_solve(&r);
    if (ok) {
        simulation_set_time_step(r.sim, step);
        simulation_start(r.sim);
    }
    double end = ok ? component_get_info(type)->default_props.opamp.voffset + 0.02 : 0, t[2] = {0}, left[2] = {0};
    for (int k = 0; ok && k < 2; k++) {
        while (ok && r.sim->time < 5.1e-6 + 0.3e-6 * k) ok = simulation_step(r.sim);
        t[k] = r.sim->time;
        left[k] = end - sheet_volts(&r, OO);
    }
    sheet_close(&r);
    return ok && left[0] > left[1] && left[1] > 0 ? (t[1] - t[0]) / log(left[0] / left[1]) * 1e9 : NAN;
}

static void sheet_amplifiers(void) {
    /* Real Op-Amp: 1 mV, 100 nA, gain 100 000 and 1 MHz, 0.5 V/us, 75 ohm, 80 dB, +-15 V less 1.5 V */
    sheet_say("Real Op-Amp", amp_rests(FOLLOW, 0, 0) * 1e3, 1, 0.02, "mV out of a follower at 0 V: its offset");
    sheet_say("Real Op-Amp", amp_rests(TIMES_101_LOW, 0, 0) * 1e3, 101, 1, "mV with a gain of 101");
    sheet_say("Real Op-Amp", amp_rests(TIMES_101_HIGH, 0, 0) * 1e3, 111, 1, "mV with 100k and 1k for 1k and 10: 100 nA by 100k more");
    sheet_say("Real Op-Amp", amp_rests(FOLLOW, 0, 1e6) * 1e3, -98, 2, "mV with its + input behind 1M: 100 nA by 1M, less the offset");
    sheet_say("Real Op-Amp", amp_rests(FOLLOW, 10, 0) - 10, 1.9e-3, 0.02e-3, "at 10 V: 1 mV for 80 dB more, and 0.1 mV less for the gain");
    sheet_say("Real Op-Amp", amp_rests(FOLLOW, -10, 0) + 10, 0.1e-3, 0.02e-3, "at -10 V the other way round");
    static const double load[] = {1e3, 300, 75}, down[] = {12.558, 10.8, 6.75};
    for (int k = 0; k < 3; k++) {
        PinHold hold[4] = {{'v', 0}, {'v', 1}, {'v', 0, load[k]}};
        SheetRig r;
        char why[80];
        snprintf(why, sizeof why, "13.5 V behind 75 ohm into %g", load[k]);
        double out = sheet_open(&r, COMP_OPAMP_REAL, hold, NULL) && sheet_solve(&r) ? sheet_volts(&r, OO) : NAN;
        sheet_say("Real Op-Amp", out, down[k], 0.01, why);
        sheet_close(&r);
    }
    sheet_say("Real Op-Amp", amp_gain(COMP_OPAMP_REAL, FOLLOW, 0, 0, 1e6), 0.7071, 0.01, "a follower at 1 MHz");
    sheet_say("Real Op-Amp", amp_gain(COMP_OPAMP_REAL, FOLLOW, 0, 0, 100e3), 0.995, 0.002, "and at 100 kHz");
    for (int k = 0; k < 3; k++) {
        static const double at[] = {10e-9, 20e-9, 40e-9};
        char why[80];
        snprintf(why, sizeof why, "ns to settle a follower: 1 / (2 pi 1 MHz), in steps of %g ns", at[k] * 1e9);
        sheet_say("Real Op-Amp", amp_settles(COMP_OPAMP_REAL, at[k]), 159.2, 2, why);
        sheet_say("Op-Amp", amp_settles(COMP_OPAMP, at[k]), 159.2, 2, why);
    }
    sheet_say("Real Op-Amp", amp_gain(COMP_OPAMP_REAL, TIMES_101_LOW, 0, 0, 9.217e3), 71.34, 0.5, "a gain of 101 at 1 MHz / 101 less what 1010 ohm takes from 75");
    static const double step[] = {1e-6, 0.3e-6, 0.1e-6};
    for (int k = 0; k < 3; k++) {
        char why[80];
        snprintf(why, sizeof why, "V/us, with a step of %g us", step[k] * 1e6);
        sheet_say("Real Op-Amp", amp_slews(COMP_OPAMP_REAL, 0, 0, step[k]), 0.5, 0.005, why);
    }
    /* A filter that its bias current tunes: gm / (2 pi C), with gm = q I / 2kT.
       The LM13700 has a 2 MHz internal open-loop pole (TI SNOSBW2F Table 6.4), so closed-loop
       gain at fc is 1 / hypot(1 - fc / 2 MHz, 1), peaking slightly at 155 kHz. */
    sheet_say("OTA", amp_gain(COMP_OTA, FOLLOW, 10e-6, 10e-9, 3.097e3), 1.0 / hypot(1.0 - 3.097e3 / 2e6, 1.0), 0.01, "10 uA and 10 nF: a low pass at 3.1 kHz");
    sheet_say("OTA", amp_gain(COMP_OTA, FOLLOW, 100e-6, 10e-9, 30.97e3), 1.0 / hypot(1.0 - 30.97e3 / 2e6, 1.0), 0.01, "at 31 kHz with 100 uA");
    sheet_say("OTA", amp_gain(COMP_OTA, FOLLOW, 500e-6, 10e-9, 154.9e3), 1.0 / hypot(1.0 - 154.9e3 / 2e6, 1.0), 0.01, "at 155 kHz with 500 uA");
    for (int k = 0; k < 3; k++) {
        char why[80];
        snprintf(why, sizeof why, "V/us: 1 mA into 10 nF, with a step of %g us", step[k] * 1e6);
        sheet_say("OTA", amp_slews(COMP_OTA, 1e-3, 10e-9, step[k]), 0.1, 0.002, why);
    }
}

/* ---- The phase-locked loop ---- */
typedef struct { double hz, late, locked; } PllSeen;    /* at the end: its frequency, how far behind its input in turns, how much of the time LOCK is high */
enum { PI_IN, PI_FB, PI_OUT, PI_LOCK };

static double pll_behind(const SheetRig *r, double hz, double ahead);

/* A square wave of `hz` into it, 0 for none, and a flip-flop in the way back if it is to double */
static PllSeen pll_runs(double hz, bool doubles, double seconds, double step) {
    static const PinHold hold[4] = {{0}};
    PllSeen seen = {NAN, NAN, NAN};
    SheetRig r;
    bool ok = sheet_open(&r, COMP_PLL, hold, NULL);
    Component *in = ok ? sheet_across(&r, COMP_SQUARE_WAVE, r.node[PI_IN], r.zero) : NULL, *half = NULL;
    if (in) {
        in->props.square_wave.amplitude = hz > 0 ? 2.5 : 1e-6;
        in->props.square_wave.offset = hz > 0 ? 2.5 : 0;
        in->props.square_wave.frequency = hz > 0 ? hz : 1;
        if (doubles) half = pt_add(r.c, COMP_T_FLIPFLOP, 4000, 2000, 0);
        if (half) {
            half->node_ids[0] = r.node[PI_OUT];
            half->node_ids[1] = r.node[PI_FB];
            half->node_ids[2] = pt_node(r.c, 4500, 2000);
        } else r.part->node_ids[PI_FB] = r.node[PI_OUT];
    }
    ok = in && (half || !doubles) && (r.sim = simulation_create(r.c)) && simulation_dc_analysis(r.sim);
    if (ok) {
        simulation_set_time_step(r.sim, step);
        simulation_start(r.sim);
    }
    double was = 0, first = 0, last = 0, high = 0, watched = 0;
    int edges = 0;
    while (ok && r.sim->time < seconds) {
        ok = simulation_step(r.sim);
        double v = sheet_volts(&r, PI_OUT);
        if (r.sim->time > 0.8 * seconds) {
            if (was < 2.5 && v >= 2.5) {
                last = r.sim->time - r.sim->time_step * (v - 2.5) / (v - was);
                if (!edges++) first = last;
            }
            high += sheet_volts(&r, PI_LOCK) > 2.5;
            watched++;
        }
        was = v;
    }
    if (ok && edges > 1) {
        seen.hz = (edges - 1) / (last - first);
        seen.late = pll_behind(&r, hz, 0);
        seen.locked = high / watched;
    }
    sheet_close(&r);
    return seen;
}

/* How far its output is behind an input of `hz` that began to rise `ahead` turns before time began, in turns from -0.5
   to 0.5. Its output rises halfway through its oscillator's turn. */
static double pll_behind(const SheetRig *r, double hz, double ahead) {
    double turns = r->sim->time * hz + ahead - (r->part->sweep_phase / (2 * M_PI) - 0.5);
    return turns - floor(turns + 0.5);
}

static double g_sheet_zeta;
static void set_loop(Component *c) {
    component_set_setting(c, 3, 100);               /* the loop's frequency */
    component_set_setting(c, 4, g_sheet_zeta);
}

/* Its input moves on by a tenth of a turn. How far it goes past that before it comes back, as a part of the tenth */
static double pll_overshoots(double zeta, double step, double *moment) {
    static const PinHold hold[4] = {{0}};
    const double hz = 5050, move = 0.1;             /* halfway from 100 Hz to 10 kHz, where it is driven up as hard as down */
    SheetRig r;
    double worst = 0, moved = 0;
    g_sheet_zeta = zeta;
    bool ok = sheet_open(&r, COMP_PLL, hold, set_loop);
    Component *in = ok ? sheet_across(&r, COMP_SQUARE_WAVE, r.node[PI_IN], r.zero) : NULL;
    if (in) {
        in->props.square_wave.amplitude = in->props.square_wave.offset = 2.5;
        in->props.square_wave.frequency = hz;
        r.part->node_ids[PI_FB] = r.node[PI_OUT];
    }
    ok = in && (r.sim = simulation_create(r.c)) && simulation_dc_analysis(r.sim);
    if (ok) {
        simulation_set_time_step(r.sim, step);
        simulation_start(r.sim);
    }
    while (ok && r.sim->time < 0.32) {
        ok = simulation_step(r.sim);
        double t = r.sim->time;
        if (!moved && t > 0.3 && fmod(t * hz, 1) > 0.2 && fmod(t * hz, 1) < 0.3) {
            in->props.square_wave.phase = 360 * move;
            moved = t;
        }
        if (moved) {
            double late = pll_behind(&r, hz, move);
            if (late < worst) {
                worst = late;
                *moment = t - moved;
            }
        }
    }
    sheet_close(&r);
    return ok ? -worst / move : NAN;
}

static void sheet_loop(void) {
    static const double in[] = {1e3, 5e3, 9e3};
    for (int k = 0; k < 3; k++) {
        char why[80];
        PllSeen s = pll_runs(in[k], false, 0.5, 5e-6);
        snprintf(why, sizeof why, "CD4046B: follows %g kHz, anywhere from 100 Hz to 10 kHz", in[k] / 1e3);
        sheet_say("PLL", s.hz, in[k], 1e-4 * in[k], why);
        sheet_say("PLL", s.late, 0, 0.005, "in step with it");
        sheet_say("PLL", s.locked, 1, 0.02, "and LOCK is high");
    }
    PllSeen above = pll_runs(15e3, false, 0.6, 5e-6), none = pll_runs(0, false, 0.5, 5e-6), twice = pll_runs(2e3, true, 0.5, 5e-6);
    sheet_say("PLL", above.hz, 10e3, 50, "with 15 kHz it goes to the end of its range");
    sheet_say("PLL", above.locked < 0.5, 1, 0, "and LOCK is low most of the time");
    sheet_say("PLL", none.hz, 100, 0.5, "with no signal it goes to the other end");
    sheet_say("PLL", twice.hz, 4e3, 0.4, "with a flip-flop in the way back it doubles 2 kHz");
    static const double zeta[] = {0.3, 0.5, 0.7}, past[] = {0.451, 0.298, 0.210}, step[] = {10e-6, 3e-6, 1e-6};
    double at = 0, over[3];
    for (int k = 0; k < 3; k++) {
        char why[90];
        snprintf(why, sizeof why, "its input jumps: past it by exp(-2 z acos(z) / sqrt(1 - z^2)), z = %g", zeta[k]);
        sheet_say("PLL", pll_overshoots(zeta[k], 3e-6, &at), past[k], 0.03, why);
        if (zeta[k] == 0.5) sheet_say("PLL", at * 1e3, 3.85, 0.3, "ms until then, at a loop frequency of 100 Hz");
    }
    for (int k = 0; k < 3; k++) over[k] = pll_overshoots(0.5, step[k], &at);
    sheet_say("PLL", over[0], over[2], 0.005, "the same with a step of 10 us as with 1");
    sheet_say("PLL", over[1], over[2], 0.005, "and with 3 us");
}

/* ---- The BSIM3 transistor ----
   There is no data sheet for a card with nothing in it. These are the numbers of another implementation of BSIM3v3.2,
   which shares no code with this one, for the part as placed: every value of the card at its default, 10 um by 1 um. */
enum { MG, MD, MS, MB };
static void set_p(Component *c) { c->props.bsim3.pmos = true; }
static void set_short(Component *c) { bsim3_resize(c, 10e-6, 0.35e-6); }
static void set_wide(Component *c) { bsim3_resize(c, 50e-6, 1e-6); }

static void sheet_bsim3(void) {
    static const struct { double g, d, s, b, celsius; void (*set)(Component *); double want; const char *why; } at[] = {
        {1.7, 3,   0, 0,  25,  NULL,      9.132934046e-08,            "BSIM3v3.2 with its defaults, 10 um by 1 um: just below threshold"},
        {3,   0.1, 0, 0,  25,  NULL,      9.189365765e-05,  "0.1 V from drain to source"},
        {3,   3,   0, 0,  25,  NULL,      3.311453134e-04,  "3 V: saturated"},
        {3,   3,   0, -2, 25,  NULL,      5.896703211e-05,  "its body at -2 V"},
        {5,   5,   0, 0,  25,  NULL,      1.644556650e-03,  "5 V on gate and drain"},
        {3,   0,   3, 0,  25,  NULL,      -3.311453134e-04, "drain and source the other way round"},
        {3,   3,   0, 0,  125, NULL,      2.151838242e-04,  "at 125 C"},
        {3,   3,   0, 0,  25,  set_short, 9.369855231e-04,  "0.35 um long"},
        {3,   3,   0, 0,  25,  set_wide,  1.821768232e-03,  "50 um wide"},
        {-3,  -3,  0, 0,  25,  set_p,     -1.322663808e-04, "a P channel"},
    };
    for (size_t i = 0; i < sizeof at / sizeof *at; i++) {
        PinHold hold[4] = {{'v', at[i].g}, {'v', at[i].d}, {'v', at[i].s}, {'v', at[i].b}};
        SheetRig r;
        g_environment.temperature = at[i].celsius;
        double amps = sheet_open(&r, COMP_MOS_BSIM3, hold, at[i].set) && sheet_solve(&r) ? sheet_amps(&r, MD) : NAN;
        /* the solver puts 1e-12 S across a transistor, which is 3 pA here */
        sheet_say("BSIM3", amps, at[i].want, 1e-5 * fabs(at[i].want) + 5e-12, at[i].why);
        sheet_close(&r);
    }
    g_environment.temperature = 25;
    static const struct { double g, d, want; const char *why; } charge[] = {
        {-3, 0, 28.5135, "fF at its gate, off at -3 V"}, {3, 0, 27.8442, "on at 3 V"}, {3, 3, 24.6496, "and saturated"},
    };
    for (size_t i = 0; i < sizeof charge / sizeof *charge; i++) {
        PinHold hold[4] = {{0}, {'v', charge[i].d}, {'v', 0}, {'v', 0}};
        SheetRig r;
        double farads = NAN;
        Component *in = sheet_open(&r, COMP_MOS_BSIM3, hold, NULL) ? sheet_across(&r, COMP_AC_VOLTAGE, r.node[MG], r.zero) : NULL;
        if (in) {
            in->props.ac_voltage.amplitude = 1;
            in->props.ac_voltage.offset = charge[i].g;
            if (sheet_solve(&r)) {
                char why[160] = "";
            Vector *v = small_signal_solve(r.sim, 1e6, NULL, why, sizeof why);
                int row = r.c->num_matrix_nodes + in->voltage_var_idx;
                if (v) farads = hypot(vector_get(v, row), vector_get(v, r.sim->solution_size + row)) / (2 * M_PI * 1e6);
                vector_free(v);
            }
        }
        sheet_say("BSIM3", farads * 1e15, charge[i].want, 1e-3 * charge[i].want, charge[i].why);
        sheet_close(&r);
    }
}

/* ---- What a part shows, and what a file of before these models holds ---- */
static void sheet_shown(void) {
    static const struct { ComponentType type; PinHold hold[4]; int pins; const char *why; } at[] = {
        {COMP_UJT,            {{'v', 8}, {'v', 10}, {'v', 0}},                3, "the current it shows at each pin is the one in the wire, fired"},
        {COMP_UJT,            {{'v', 1}, {'v', 10}, {'v', 0}},                3, "and at rest"},
        {COMP_OTA,            {{'v', 0}, {'v', 0.02}, {'v', 1}, {'v', -13.6}}, 4, "the current it shows at each pin is the one in the wire"},
        {COMP_NPN_DARLINGTON, {{'v', 1.2}, {'v', 5}, {'v', 0}},               3, "the current it shows at each pin is the one in the wire"},
        {COMP_PNP_DARLINGTON, {{'v', -1.2}, {'v', -5}, {'v', 0}},             3, "the current it shows at each pin is the one in the wire"},
    };
    for (size_t i = 0; i < sizeof at / sizeof *at; i++) {
        SheetRig r;
        double off = NAN;
        if (sheet_open(&r, at[i].type, at[i].hold, NULL) && sheet_solve(&r)) {
            off = 0;
            for (int k = 0; k < at[i].pins; k++) {
                double wire = sheet_amps(&r, k);
                double by = fabs(r.part->terminal_current[k] - wire) / (1e-8 + fabs(wire));      /* the solver leaks a few pA of its own */
                if (by > 1e-3) printf("     pin %d shows %.9g A, and the wire has %.9g\n", k, r.part->terminal_current[k], wire);
                off = fmax(off, by);
            }
        }
        sheet_say(component_get_info(at[i].type)->name, off, 0, 1e-3, at[i].why);
        sheet_close(&r);
    }
    static const ComponentType old_types[] = {COMP_UJT, COMP_PLL, COMP_NPN_DARLINGTON, COMP_PNP_DARLINGTON, COMP_OTA, COMP_OPAMP_REAL};
    for (size_t i = 0; i < sizeof old_types / sizeof *old_types; i++) {
        ComponentType type = old_types[i];
        Component *p = component_create(type, 0, 0);
        const ComponentProps *today = &component_get_info(type)->default_props;
        ComponentProps old;
        memset(&old, 0, sizeof old);
        if (type == COMP_PLL) old.controlled_source.gain = 1, old.controlled_source.ideal = true;
        else if (type == COMP_OPAMP_REAL) old = *today, old.opamp.trapezoidal = false;
        else if (type == COMP_OTA) old.opamp.gain = 1000, old.opamp.vmax = 12, old.opamp.vmin = -12, old.opamp.ideal = true;
        else old.bjt.bf = type == COMP_UJT ? 50 : 10000, old.bjt.is = 1e-14, old.bjt.ideal = true;
        bool good = p != NULL;
        if (p) {
            component_adopt_props(p, &old);
            good = type == COMP_UJT ? p->props.ujt.eta == today->ujt.eta && p->props.ujt.a1 == today->ujt.a1
                 : type == COMP_PLL ? p->props.pll.fmax == today->pll.fmax && p->props.pll.fn == today->pll.fn
                 : type == COMP_OPAMP_REAL ? p->props.opamp.trapezoidal
                 : type == COMP_OTA ? p->props.opamp.vmax == 12 && p->props.opamp.vmin == -12
                 : p->props.bjt.bf == today->bjt.bf && p->props.bjt.tnom == today->bjt.tnom;
            /* one of today keeps what was typed on it */
            if (type == COMP_UJT || type == COMP_PLL) {
                good = good && component_set_setting(p, 0, 0.5);
                ComponentProps now = p->props;
                component_adopt_props(p, &now);
                good = good && component_setting(p, 0) == 0.5;
            }
            component_free(p);
        }
        sheet_say(component_get_info(type)->name, good, 1, 0, type == COMP_OPAMP_REAL ? "a file of before it settled alike at any step" : "a file of before it had a model");
    }
}

/* The Mabuchi RE-260RA-18130 at 3 V: 6900 r/min and 0.095 A without a load, 4.70 mNm and 1.40 A when it is held, and
   5470 r/min, 0.36 A and 0.97 mNm at its best efficiency. The first two settle the winding, both constants and the
   friction of its brushes. The third is what the model has to find by itself. */
static void small_motor(Component *m) {
    m->props.dc_motor.r_armature = 3 / 1.40;
    m->props.dc_motor.l_armature = 1e-4;
    m->props.dc_motor.kt = 4.70e-3 / (1.40 - .095);
    m->props.dc_motor.kv = (3 - .095 * 3 / 1.40) / (6900 * 2 * SWING_PI / 60);
    m->props.dc_motor.j_rotor = 1e-7;
    m->props.dc_motor.b_friction = 1e-12;
    m->props.dc_motor.torque_load = 4.70e-3 / (1.40 - .095) * .095;
}

/* Speed (r/min) and amps after `until` seconds at `volts`, with a load beside the friction */
static bool motor_run(double volts, double load, double dt, double until, double *rpm, double *amps) {
    SheetRig r;
    PinHold hold[4] = {{'v', volts}, {'v', 0}};
    bool ok = sheet_open(&r, COMP_DC_MOTOR, hold, small_motor);
    if (ok) {
        r.part->props.dc_motor.torque_load += load;
        r.sim = simulation_create(r.c);
        ok = r.sim && simulation_dc_analysis(r.sim);
        simulation_start(r.sim);
        simulation_set_time_step(r.sim, dt);
        r.sim->retune_done = 2;
        while (ok && r.sim->time < until) ok = simulation_step(r.sim);
        *rpm = r.part->props.dc_motor.omega * 60 / (2 * SWING_PI);
        *amps = r.part->props.dc_motor.current;
    }
    sheet_close(&r);
    return ok;
}

static void sheet_motor(void) {
    double rpm, amps;
    char why[100];
    static const double steps[] = {2e-5, 2e-4, 1e-3};
    for (int j = 0; j < 3; j++) for (int way = 1; way >= -1; way -= 2) {
        bool ok = motor_run(3 * way, 0, steps[j], .5, &rpm, &amps);
        snprintf(why, sizeof why, "r/min at %d V without a load, steps of %g ms", 3 * way, 1e3 * steps[j]);
        sheet_say("DC Motor", ok ? rpm : NAN, 6900 * way, 35, why);
        ok = motor_run(3 * way, .97e-3, steps[j], .5, &rpm, &amps);
        snprintf(why, sizeof why, "r/min at %d V and 0.97 mNm", 3 * way);
        sheet_say("DC Motor", ok ? rpm : NAN, 5470 * way, 82, why);
        sheet_say("DC Motor", ok ? amps : NAN, .36 * way, .011, "A there");
        ok = motor_run(3 * way, 4.75e-3, steps[j], .5, &rpm, &amps);
        sheet_say("DC Motor", ok && rpm == 0 ? amps : NAN, 1.40 * way, .014, "A when it is held, and it stands still");
    }
    /* the friction is 0.095 A's worth, which takes 0.20 V */
    bool ok = motor_run(.18, 0, 2e-4, .5, &rpm, &amps);
    sheet_say("DC Motor", ok ? rpm : NAN, 0, 0, "r/min at 0.18 V: too little to start it");
    ok = motor_run(-.25, 0, 2e-4, .5, &rpm, &amps);
    sheet_say("DC Motor", ok && rpm < -50 && rpm > -200, 1, 0, "at -0.25 V it turns");

    /* Let go, it slows by J dw/dt = -b w - T and stops after (J/b) ln(1 + b w0 / T). It does not turn back. */
    for (int j = 0; j < 3; j++) {
        SheetRig r;
        PinHold hold[4] = {{'i', 0}, {'v', 0}};
        double stop = NAN;
        ok = sheet_open(&r, COMP_DC_MOTOR, hold, small_motor);
        if (ok) {
            r.part->props.dc_motor.b_friction = 1e-7;
            r.sim = simulation_create(r.c);
            ok = r.sim && simulation_dc_analysis(r.sim);
            simulation_start(r.sim);
            simulation_set_time_step(r.sim, steps[j]);
            r.sim->retune_done = 2;
            r.part->props.dc_motor.omega = j == 1 ? -700 : 700;
            while (ok && r.sim->time < .5) {
                ok = simulation_step(r.sim);
                if (r.part->props.dc_motor.omega == 0) { if (isnan(stop)) stop = r.sim->time; }
                else if (!isnan(stop)) { stop = NAN; break; }
            }
        }
        double friction = 4.70e-3 / (1.40 - .095) * .095, want = log(1 + 1e-7 * 700 / friction);
        snprintf(why, sizeof why, "s until it stands, let go at %d rad/s, steps of %g ms", j == 1 ? -700 : 700, 1e3 * steps[j]);
        sheet_say("DC Motor", ok ? stop : NAN, want, .02 * want, why);
        sheet_close(&r);
    }
}

/* Volts across a Zener that carries `amps` at `celsius` */
static double zener_volts_at(const char *part, double vz, double amps, double celsius) {
    SheetRig r;
    PinHold hold[4] = {{'v', 0}, {'i', amps}};
    bool ok = sheet_open(&r, COMP_ZENER, hold, NULL);
    double v = NAN;
    if (ok) {
        if (part) component_apply_part(r.part, part);
        else r.part->props.zener.vz = vz;
        g_environment.temperature = celsius;
        r.sim = simulation_create(r.c);
        if (r.sim && simulation_dc_analysis(r.sim)) v = sheet_volts(&r, 1);
        g_environment.temperature = 25;
    }
    sheet_close(&r);
    return v;
}

static void sheet_zeners(void) {
    /* the lowest and the highest temperature coefficient of each type, % per K (Vishay BZX55 at 5 mA, BZX85 at 45 mA) */
    static const struct { const char *part; double vz, amps, low, high; } types[] = {
        {NULL, 2.4, 5e-3, -.09, -.06}, {NULL, 3.3, 5e-3, -.08, -.05}, {NULL, 3.9, 5e-3, -.08, -.05}, {NULL, 4.7, 5e-3, -.05, .02},
        {NULL, 5.1, 5e-3, -.02, .02}, {NULL, 6.2, 5e-3, .03, .06}, {NULL, 8.2, 5e-3, .03, .08}, {NULL, 12, 5e-3, .03, .11},
        {NULL, 24, 5e-3, .04, .12}, {NULL, 51, 2.5e-3, .04, .12}, {"1N4733A", 5.1, 49e-3, -.01, .04},
    };
    static const double celsius[] = {0, 75, 125};
    char why[100];
    for (size_t k = 0; k < sizeof types / sizeof *types; k++) for (int t = 0; t < 3; t++) {
        double from = zener_volts_at(types[k].part, types[k].vz, types[k].amps, 25), to = zener_volts_at(types[k].part, types[k].vz, types[k].amps, celsius[t]);
        snprintf(why, sizeof why, "%% per K of %.4g V, from 25 to %g C", types[k].vz, celsius[t]);
        sheet_say(types[k].part ? types[k].part : "Zener Diode", 100 * (to / from - 1) / (celsius[t] - 25), (types[k].low + types[k].high) / 2,
                  (types[k].high - types[k].low) / 2, why);
    }
}

/* A coil that is let go through a power MOSFET with its gate at the source. The drain goes up until the part breaks
   down, and holds there until the coil is empty. */
static void sheet_avalanche(void) {
    /* the rating and its temperature coefficient (V, V/K), of the Infineon sheets */
    static const struct { const char *part; ComponentType type; double volts, tc; } types[] = {
        {"IRF540N", COMP_NMOS, 100, .12}, {"IRLZ44N", COMP_NMOS, 55, .070}, {"IRF9540N", COMP_PMOS, 100, .11},
    };
    static const struct { double henry, amps, dt; } coils[] = {
        {1.5e-3, 11, 2e-7}, {1.5e-3, 11, 1e-6}, {1.5e-3, 11, 5e-6}, {.5e-3, 8, 1e-6}, {5e-3, 4, 1e-6},
    };
    char why[120], deck[400], err[200];
    for (int typed = 40; typed <= 160; typed *= 2) {
        SheetRig r;
        PinHold hold[4] = {{'v', 0}, {'i', 250e-6}, {'v', 0}};
        bool ok = sheet_open(&r, COMP_NMOS, hold, NULL) && component_apply_part(r.part, "IRF540N");
        if (ok) component_set_breakdown(r.part, typed);
        if (ok) r.sim = simulation_create(r.c);
        ok = ok && r.sim && simulation_dc_analysis(r.sim);
        sheet_say("IRF540N", ok ? sheet_volts(&r, 1) : NAN, typed, .01, "V at 250 uA with that typed on it");
        sheet_close(&r);
    }
    for (int k = 0; k < 3; k++) {
        double way = types[k].type == COMP_PMOS ? -1 : 1, at[3];
        for (int t = 0; t < 3; t++) {
            SheetRig r;
            PinHold hold[4] = {{'v', 0}, {'i', way * 250e-6}, {'v', 0}};
            bool ok = sheet_open(&r, types[k].type, hold, NULL) && component_apply_part(r.part, types[k].part);
            g_environment.temperature = 25 + 50 * t;
            if (ok) r.sim = simulation_create(r.c);
            at[t] = ok && r.sim && simulation_dc_analysis(r.sim) ? way * sheet_volts(&r, 1) : NAN;
            g_environment.temperature = 25;
            sheet_close(&r);
        }
        sheet_say(types[k].part, at[0] >= types[k].volts && at[0] < 1.3 * types[k].volts, 1, 0, "at 250 uA it holds more than its rating");
        for (int t = 1; t < 3; t++) {
            snprintf(why, sizeof why, "V/K, from 25 to %d C", 25 + 50 * t);
            sheet_say(types[k].part, (at[t] - at[0]) / (50 * t), types[k].tc, .002, why);
        }
        for (size_t j = 0; j < sizeof coils / sizeof *coils; j++) {
            Circuit *c = circuit_create();
            Component *m = NULL;
            snprintf(deck, sizeof deck, "* coil\nV1 dd 0 %g\nL1 dd d %g IC=%g\nVG g 0 0\nM1 d g 0 0 X\n.model X %s\n.tran 1u 1 UIC\n.end\n",
                     25 * way, coils[j].henry, coils[j].amps * way, way > 0 ? "NMOS" : "PMOS");
            if (netlist_build(c, deck, err, sizeof err) > 0)
                for (int i = 0; i < c->num_components && !m; i++) if (c->components[i]->type == types[k].type) m = c->components[i];
            bool ok = m && component_apply_part(m, types[k].part);
            Simulation *sim = simulation_create(c);
            ok = ok && simulation_dc_analysis(sim);
            simulation_start(sim);
            simulation_set_time_step(sim, coils[j].dt);
            sim->retune_done = 2;
            double volts = 0, held = 0, last = 0, hot = 0;
            while (ok && sim->time < 5e-3) {
                ok = simulation_step(sim);
                double v = way * node_v(c, m->node_ids[1]);
                if (v < 1.05 * types[k].volts) { if (held > 0) break; }
                else { volts += v * (sim->time - last); held += sim->time - last; }
                hot = larger(hot, m->thermal.temperature - 25);
                last = sim->time;
            }
            volts = held > 0 ? volts / held : 0;
            /* the part takes the coil's energy as a falling ramp of heat, V I (1 - t / T), through each pole of its sheet */
            double rise = 0;
            for (int i = 1; ok && held > 0 && i <= 50; i++) {
                double t = held * i / 50, now = 0;
                for (int p = 0; p < THERMAL_POLES; p++) {
                    ThermalPole q = m->props.mosfet.poles[p];
                    double tau = q.r * q.c;
                    if (tau > 0) now += q.r * volts * coils[j].amps * (-expm1(-t / tau) * (1 + tau / held) - t / held);
                }
                rise = larger(rise, now);
            }
            snprintf(why, sizeof why, "%g mH at %g A: V held, of the rating, steps of %g us", 1e3 * coils[j].henry, coils[j].amps, 1e6 * coils[j].dt);
            sheet_say(types[k].part, ok ? volts / types[k].volts : NAN, 1.3, .1, why);
            double want = coils[j].henry * coils[j].amps / (volts - 25);
            sheet_say(types[k].part, ok ? 1e6 * held : NAN, 1e6 * want, 1e6 * larger(.02 * want, 2 * coils[j].dt), "us until the coil is empty");
            sheet_say(types[k].part, ok ? hot : NAN, rise, .1 * rise, "K hotter at the most");
            simulation_free(sim);
            circuit_free(c);
        }
    }
}

/* An NE555 on 15 V that charges and empties 1 uF through 1k from its output. The charge begins at 8.6 mA and ends at
   3.6, where the sheet's output is 1.37 V (+- .02) under the supply, and the discharge goes from 10 mA to 5, where it
   is 3.8 ohm above ground. So the two times are R C ln(8.63 / 3.63) and (R + 3.8) C ln 2. */
static void sheet_timer(void) {
    const double up = 1e-3 * log(8.63 / 3.63), down = 1.0038e-3 * log(2);
    char why[100];
    for (int k = 0; k < 3; k++) {
        const double dt = (const double[]){1e-6, 5e-6, 20e-6}[k];
        Circuit *c = circuit_create();
        char err[200];
        bool ok = netlist_build(c, "V1 v 0 15\nX1 v 0 c c o TIMER_555\nR1 o c 1k\nC1 c 0 1u IC=0\n.tran 1u 1 UIC\n", err, sizeof err) > 0;
        Component *cap = NULL;
        for (int i = 0; i < c->num_components; i++) if (c->components[i]->type == COMP_CAPACITOR) cap = c->components[i];
        Simulation *sim = simulation_create(c);
        ok = ok && cap && simulation_dc_analysis(sim);
        simulation_start(sim);
        simulation_set_time_step(sim, dt);
        sim->retune_done = 2;
        double was = 0, before = 0, at[2] = {0}, took[2] = {0};
        int turns = 0;
        while (ok && turns < 7 && sim->time < 15e-3) {
            ok = simulation_step(sim);
            double v = node_v(c, cap->node_ids[0]);
            /* it passes 7.5 V, half way, going up and going down: the time from one to the next is half of each */
            for (int way = 0; way < 2; way++) if (way ? was > 7.5 && v <= 7.5 : was < 7.5 && v >= 7.5) {
                double now = before + (sim->time - before) * (7.5 - was) / (v - was);
                if (at[1 - way] > 0) took[way] = now - at[1 - way];
                at[way] = now;
                turns++;
            }
            was = v; before = sim->time;
        }
        /* from 7.5 V up to 10 and back down to 7.5, and the other half */
        const double over = 1e-3 * log((13.63 - 7.5) / 3.63) + 1.0038e-3 * log(10 / 7.5);
        snprintf(why, sizeof why, "us above half the supply, 1k and 1 uF from the output, %g us steps", 1e6 * dt);
        sheet_say("555 Timer", 1e6 * took[1], 1e6 * over, 1e6 * .008 * over, why);
        snprintf(why, sizeof why, "us below it, %g us steps", 1e6 * dt);
        sheet_say("555 Timer", 1e6 * took[0], 1e6 * (up + down - over), 1e6 * .008 * (up + down - over), why);
        simulation_free(sim);
        circuit_free(c);
    }
}

/* The volts at which a gap that is raised slowly fires */
static double gap_fires(double mm, double celsius, double most) {
    SheetRig r;
    PinHold hold[5] = {{'v', 0, 1e6}, {'v', 0}};
    bool ok = sheet_open(&r, COMP_SPARK_GAP, hold, NULL);
    double at = NAN;
    if (ok) {
        g_environment.temperature = celsius;
        r.part->props.spark_gap.gap_mm = mm;
        r.sim = simulation_create(r.c);
        ok = simulation_dc_analysis(r.sim);
        simulation_start(r.sim);
        simulation_set_time_step(r.sim, 1e-6);
        for (int k = 1; ok && k <= 1000 && isnan(at); k++) {
            r.hold[0]->props.dc_voltage.voltage = most * k / 1000;
            ok = simulation_step(r.sim);
            if (r.part->props.spark_gap.conducting) at = most * k / 1000;
        }
        g_environment.temperature = 25;
    }
    sheet_close(&r);
    return at;
}

/* IEC 60052, table 2: the peak voltage at which a gap between spheres fires in air of 20 C and 101.3 kPa, for the
   spheres that are large beside it. The standard gives it to 3 %, and has it go with the density of the air. */
static void sheet_gap(void) {
    static const struct { double mm, kv; } table[] = {
        {.5, 2.8}, {1, 4.7}, {2, 8.0}, {3, 11.2}, {5, 17.4}, {10, 31.7}, {20, 59.0}, {50, 138}, {100, 266}, {200, 510},
    };
    char why[100];
    for (size_t k = 0; k < sizeof table / sizeof *table; k++) {
        snprintf(why, sizeof why, "kV fire %g mm of air at 20 C (IEC 60052)", table[k].mm);
        sheet_say("Spark Gap", gap_fires(table[k].mm, 20, 1.3e3 * table[k].kv) / 1e3, table[k].kv, .03 * table[k].kv, why);
    }
    for (int k = 0; k < 3; k++) {
        const double celsius = (const double[]){0, 40, 60}[k], want = 31.7 * 293.15 / (273.15 + celsius);
        snprintf(why, sizeof why, "kV fire 10 mm of it at %g C", celsius);
        sheet_say("Spark Gap", gap_fires(10, celsius, 1.3e3 * want) / 1e3, want, .03 * want, why);
    }
    /* No distance is short enough to break down at less than the 327 V of air's Paschen curve. */
    sheet_say("Spark Gap", gap_fires(.005, 20, 500), 327, 2, "V fire 5 um, the least there is for air");
}

static int sheet_test(void) {
    const EnvironmentState was = g_environment;
    g_environment.temperature = 25;
    g_sheet_total = g_sheet_fails = 0;
    printf("sheet-test: parts as placed, each against its data sheet\n\n");
    sheet_at_rest();
    static const struct { ComponentType type; double amps, want; const char *why; } fast[] = {
        {COMP_NPN_DARLINGTON, 1e-3,  100e6, "MPSA14: fT at 1 mA, from the gain at 100 MHz"},
        {COMP_NPN_DARLINGTON, 10e-3, 260e6, "at 10 mA"},
        {COMP_NPN_DARLINGTON, 40e-3, 350e6, "at 40 mA"},
        {COMP_PNP_DARLINGTON, 1e-3,  53e6,  "MMBTA64: fT at 1 mA"},
        {COMP_PNP_DARLINGTON, 10e-3, 230e6, "at 10 mA"},
        {COMP_PNP_DARLINGTON, 40e-3, 340e6, "at 40 mA"},
    };
    for (size_t i = 0; i < sizeof fast / sizeof *fast; i++)
        sheet_say(component_get_info(fast[i].type)->name, darlington_ft(fast[i].type, fast[i].amps), fast[i].want, 0.2 * fast[i].want, fast[i].why);
    sheet_unijunction();
    sheet_amplifiers();
    sheet_loop();
    sheet_bsim3();
    sheet_motor();
    sheet_zeners();
    sheet_avalanche();
    sheet_timer();
    sheet_gap();
    sheet_shown();
    g_environment = was;
    printf("\nsheet-test: %d checks, %d failed\n", g_sheet_total, g_sheet_fails);
    return g_sheet_fails ? 1 : 0;
}
