/* ---------------------------------------------------------------------------------------
 * --accuracy-test: what a user sets about the solver, and how many steps a circuit takes.
 *
 * A tighter tolerance has to leave less error and a looser one take fewer steps, against an
 * answer worked out on paper. No step may be longer than the longest one set. Neither may hang
 * on how often the scope looks. And a circuit at rest may not take more steps than its screen
 * has samples: a regulator once took two million a second to stand still.
 * ------------------------------------------------------------------------------------- */

/* 1 us and 1 ms in one circuit, from rest to 10 V */
#define TWO_SPEEDS "V1 in 0 PULSE(0 10 0 1n 1n 1 2)\nR1 in a 1\nC1 a 0 1u\nR2 a b 1k\nC2 b 0 1u\n"
/* 159 kHz, and it hardly dies down */
#define RINGS "V1 in 0 PULSE(0 1 0 1n 1n 1 2)\nR1 in a 1\nL1 a b 1m\nC1 b 0 1n\n"

/* The voltage of net b of TWO_SPEEDS, t after the middle of the edge */
static double two_speeds(double t) {
    const double r1 = 1, c1 = 1e-6, r2 = 1e3, c2 = 1e-6;
    double sum = 1 / (r1 * c1) + 1 / (r2 * c1) + 1 / (r2 * c2), product = 1 / (r1 * c1 * r2 * c2);
    double fast = (sum + sqrt(sum * sum - 4 * product)) / 2, slow = product / fast;
    return 10 * (1 - (fast * exp(-slow * t) - slow * exp(-fast * t)) / (fast - slow));
}

static double ringing(double t) {
    const double r = 1, l = 1e-3, c = 1e-9;
    double a = r / (2 * l), w = sqrt(1 / (l * c) - a * a);
    return 1 - exp(-a * t) * (cos(w * t) + a / w * sin(w * t));
}

/* Runs a netlist to `span`, looking every `look` seconds. Returns the steps, or 0 if it did not run, and the largest
   difference of net b from `exact` over the last fifth. */
static unsigned long settings_run(const char *text, double tolerance, double longest, double look, double span,
                                  double (*exact)(double), double *worst) {
    char err[200] = "";
    unsigned long steps = 0;
    Circuit *c = circuit_create();
    Simulation *sim = c && netlist_build(c, text, err, sizeof err) > 0 ? simulation_create(c) : NULL;
    *worst = 0;
    if (sim) {
        if (tolerance > 0) circuit_set_tolerance(c, tolerance);
        c->longest_step = longest;
        bool ran = simulation_dc_analysis(sim);
        simulation_set_time_step(sim, look);
        for (int k = 1; ran && k * look <= span * (1 + 1e-9); k++) {
            while (ran && sim->time < k * look * (1 - 1e-12)) ran = simulation_step_toward(sim, k * look);
            if (k * look > .8 * span) *worst = fmax(*worst, fabs(net_volts(c, "b") - exact(sim->time - .5e-9)));
        }
        if (ran && !sim->accuracy_limited_steps) steps = sim->integration_steps;
        else printf("       %s after %lu steps at %g s, %lu of them without error control\n", ran ? "done" : simulation_get_error(sim),
                    (unsigned long)sim->integration_steps, sim->time, (unsigned long)sim->accuracy_limited_steps);
        simulation_free(sim);
    }
    if (c) circuit_free(c);
    return steps;
}

static int accuracy_check(bool ok, int *checks, const char *format, ...) {
    va_list args;
    va_start(args, format);
    printf("[%s] accuracy ", ok ? " OK " : "FAIL");
    vprintf(format, args);
    printf("\n");
    va_end(args);
    ++*checks;
    return !ok;
}

/* The steps per screen of a built-in circuit once it stands still, or 0 if it does not. As the app runs it. */
static double steps_at_rest(CircuitTemplateType type, double *samples) {
    Circuit *c = NULL;
    Simulation *sim = NULL;
    double low[MAX_NODES], high[MAX_NODES], td = circuit_template_scope_time_div(type), per_screen = 0;
    if (!(td > 0) || !steady_setup_template(type, &c, &sim)) return 0;
    bool ran = true;
    while (ran && sim->time < 20 * td && sim->integration_steps < 20000) ran = simulation_step(sim);
    unsigned long from = sim->integration_steps;
    double began = sim->time;
    int n = c->num_nodes;
    for (int i = 0; i < n; i++) low[i] = high[i] = c->nodes[i].voltage;
    while (ran && sim->time < began + 10 * td && sim->integration_steps < from + 4000) {
        ran = simulation_step(sim);
        for (int i = 0; i < n; i++) {
            low[i] = fmin(low[i], c->nodes[i].voltage);
            high[i] = fmax(high[i], c->nodes[i].voltage);
        }
    }
    bool still = ran && sim->time > began;
    for (int i = 0; still && i < n; i++) still = high[i] - low[i] <= 1e-3 + 1e-4 * fmax(fabs(low[i]), fabs(high[i]));
    if (still) per_screen = (sim->integration_steps - from) * 10 * td / (sim->time - began);
    *samples = 10 * td / sim->time_step;
    simulation_free(sim);
    circuit_free(c);
    return per_screen;
}

static int accuracy_test(void) {
    int checks = 0, failed = 0, resting = 0, busy = 0;

    /* The three presets, from loose to tight. The steps are the solver's own: the scope looks 20 times a period. */
    const double level[] = {TOLERANCE_FAST, TOLERANCE_USUAL, TOLERANCE_PRECISE};
    const double period = 2 * 3.14159265358979 * 1e-6;
    unsigned long steps[3], plain;
    double error[3], as_was;
    for (int i = 0; i < 3; i++) steps[i] = settings_run(RINGS, level[i], 0, period / 20, 20 * period, ringing, &error[i]);
    plain = settings_run(RINGS, 0, 0, period / 20, 20 * period, ringing, &as_was);
    failed += accuracy_check(steps[0] && steps[0] < steps[1] && steps[1] < steps[2], &checks,
                             "a ring takes %lu, %lu and %lu steps at tolerance 0.01, 0.001 and 0.0001", steps[0], steps[1], steps[2]);
    failed += accuracy_check(error[2] < .5 * error[1] && error[1] < .5 * error[0] && error[2] < .005, &checks,
                             "and is %.3g, %.3g and %.3g off after 20 periods", error[0], error[1], error[2]);
    failed += accuracy_check(plain == steps[1] && as_was == error[1], &checks, "0.001 is what a circuit has that nobody set");

    /* However seldom the scope looks, what happens between two looks is solved. */
    const double look[] = {2e-5, 2e-4, 1e-3};
    for (int i = 0; i < 3; i++) {
        double worst;
        unsigned long n = settings_run(TWO_SPEEDS, 0, 0, look[i], 4e-3, two_speeds, &worst);
        failed += accuracy_check(n && worst < 5e-3, &checks, "1 us and 1 ms in one circuit, looked at every %g s: %.2g V off 10 V in %lu steps",
                                 look[i], worst, n);
    }

    /* The longest step holds, however seldom the scope looks, and is not taken for a shortage of steps. */
    for (int i = 0; i < 3; i++) {
        double worst;
        unsigned long n = settings_run(TWO_SPEEDS, 0, 1e-6, look[i] * 5, 1e-2, two_speeds, &worst);
        failed += accuracy_check(n >= 10000 && n < 11000 && worst < 1e-3, &checks,
                                 "no step over 1 us in 10 ms, looked at every %g s: %lu steps, %.2g V off", look[i] * 5, n, worst);
    }
    {
        Circuit *c = circuit_create();
        char err[200] = "";
        int placed = netlist_build(c, TWO_SPEEDS, err, sizeof err);
        Simulation *sim = simulation_create(c);
        double free_step = simulation_scope_time_step(sim, 1e-2);
        c->longest_step = 3e-6;
        double held = simulation_scope_time_step(sim, 1e-2), finer = simulation_scope_time_step(sim, 1e-6);
        failed += accuracy_check(placed > 0 && free_step > 1e-5 && held == 3e-6 && finer < 1e-6, &checks,
                                 "the scope asks for %g s, for %g s with 3 us set, and for less when it is zoomed in", free_step, held);
        circuit_clear(c);
        failed += accuracy_check(c->longest_step == 0 && circuit_tolerance(c) == TOLERANCE_USUAL, &checks, "an empty sheet has neither set");
        simulation_free(sim);
        circuit_free(c);
    }

    /* Both come in with a netlist or a SPICE file, and are held to what the solver can do. */
    static const struct { const char *line; double tolerance, longest; } written[] = {
        {"", 1e-3, 0},
        {".option maxstep=2u\n", 1e-3, 2e-6},
        {".option reltol=1e-4 maxstep=50n\n", 1e-4, 50e-9},
        {".option reltol=1\n", 1e-2, 0},
        {".option maxstep=0\n", 1e-3, 0},
        {".option maxstep=-1u\n", 1e-3, 0},
        {".model N1 NPN(BF=100)\n.tran 10u 5m 0 2u\n", 1e-3, 2e-6},
        {".model N1 NPN(BF=100)\n.tran 10u 5m\n", 1e-3, 0},
        {".model N1 NPN(BF=100)\n.tran 10u 5m 1m\n", 1e-3, 0},
        {".model N1 NPN(BF=100)\n.tran 10u 5m 20u 9m\n", 1e-3, 0},      /* longer than the run, so it holds nothing */
        {".model N1 NPN(BF=100)\n.options maxstep=1u reltol=0.005\n.tran 5m\n", 5e-3, 1e-6},
    };
    for (size_t i = 0; i < sizeof written / sizeof *written; i++) {
        char text[400], err[200] = "", shown[80];
        snprintf(text, sizeof text, "* settings\n%s%s.end\n", TWO_SPEEDS, written[i].line);
        snprintf(shown, sizeof shown, "%.70s", written[i].line);
        for (char *at = shown; *at; at++) if (*at == '\n') *at = ' ';
        Circuit *c = circuit_create();
        int placed = netlist_build(c, text, err, sizeof err);
        failed += accuracy_check(placed > 0 && !strstr(err, "skipped") && fabs(circuit_tolerance(c) / written[i].tolerance - 1) < 1e-9 &&
                                 fabs(c->longest_step - written[i].longest) < 1e-15, &checks,
                                 "'%s' sets tolerance %g and longest step %g", shown, circuit_tolerance(c), c->longest_step);
        circuit_free(c);
    }

    /* Saved with the circuit, and taken back by undo. */
    {
        const char *path = "accuracy_test.tmp";
        Circuit *c = circuit_create(), *back = circuit_create();
        char err[200] = "";
        netlist_build(c, TWO_SPEEDS, err, sizeof err);
        circuit_push_snapshot_undo(c);
        circuit_set_tolerance(c, 3e-5);
        c->longest_step = 7e-7;
        bool kept = file_save_circuit(c, path) && file_load_circuit(back, path);
        failed += accuracy_check(kept && fabs(circuit_tolerance(back) / 3e-5 - 1) < 1e-12 && back->longest_step == 7e-7, &checks,
                                 "a saved circuit keeps tolerance %g and longest step %g", circuit_tolerance(back), back->longest_step);
        remove(path);
        circuit_undo(c);
        failed += accuracy_check(circuit_tolerance(c) == TOLERANCE_USUAL && c->longest_step == 0, &checks, "undo takes both back");
        circuit_free(c);
        circuit_free(back);
    }

    /* A circuit at rest is solved as often as its screen has samples, and no more. */
    for (int t = CIRCUIT_NONE + 1; t < CIRCUIT_TYPE_COUNT; t++) {
        const CircuitTemplateInfo *info = circuit_template_get_info((CircuitTemplateType)t);
        double samples = 0, taken = info ? steps_at_rest((CircuitTemplateType)t, &samples) : 0;
        if (!(taken > 0)) continue;
        resting++;
        if (taken <= 600) continue;
        busy++;
        printf("       %s stands still in %.0f steps a screen, of %.0f samples\n", info->name, taken, samples);
    }
    failed += accuracy_check(resting >= 20 && !busy, &checks, "%d of %d built-in circuits that stand still take over 600 steps a screen", busy, resting);

    printf("accuracy-test: %d checks, %d failed\n", checks, failed);
    return failed;
}
