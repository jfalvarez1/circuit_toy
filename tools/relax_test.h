/* ---------------------------------------------------------------------------------------
 * --relax-test: delays made of one resistor and one capacitor, against the exact answer.
 *
 * What a capacitor does behind a resistor is known on paper for every driver that stands
 * still or moves in a straight line. So the length of a step may not show in the answer, not
 * even where one step spans many time constants, and an edge has to take fewer steps than the
 * trapezoidal rule needs. A driver that bends, a sine, may not come out worse for it.
 * ------------------------------------------------------------------------------------- */

#define RELAX_TAU 1e-9      /* 1 ohm and 1 nF in every circuit below */
/* One pulse each. A source that repeats would have the solver look a hundred times a period. */
#define RELAX_PULSE "PULSE(0 1 10n 10p 10p 60n 1)"
#define RELAX_RAMP "PULSE(0 1 10n 20n 20n 60n 1)"

/* Behind a ramp from 0 to 1 that starts at t = 0 and takes `rise` */
static double relax_ramp(double t, double rise) {
    double sum = 0;
    for (int i = 0; i < 2; i++) {
        double x = t - i * rise;
        if (x > 0) sum += (i ? -1 : 1) * (x + RELAX_TAU * expm1(-x / RELAX_TAU));
    }
    return sum / rise;
}

static double relax_pulse(double t) { return relax_ramp(t - 10e-9, 10e-12) - relax_ramp(t - 70.01e-9, 10e-12); }
static double relax_slope(double t) { return relax_ramp(t - 10e-9, 20e-9) - relax_ramp(t - 90e-9, 20e-9); }

/* The other end of the capacitor goes along half as high: the voltage across it, and that end */
static double relax_lifted(double t) {
    return .5 * relax_slope(t) + .5 * (fmax(0, fmin(1, (t - 10e-9) / 20e-9)) - fmax(0, fmin(1, (t - 90e-9) / 20e-9)));
}

static double relax_decay(double t) { return exp(-t / RELAX_TAU); }
static double relax_sine(double t) {
    const double w = 2 * 3.14159265358979323846 * 10e6, x = w * RELAX_TAU;
    return (sin(w * t) - x * cos(w * t) + x * exp(-t / RELAX_TAU)) / (1 + x * x);
}

/* Runs a netlist to `span`, looking every `look` seconds. Returns the steps, or 0 if it did not run. `found` is the largest
   difference of net b from `exact` at any look. With `exact` NULL it is when net b set out from 0 for 1, told from where it is
   once it is halfway. `plain`: without the rule under test. */
static unsigned long relax_run(const char *text, bool plain, double tolerance, double look, double span, double (*exact)(double),
                               double *found) {
    char err[200] = "";
    unsigned long steps = 0;
    Circuit *c = circuit_create();
    Simulation *sim = c && netlist_build(c, text, err, sizeof err) > 0 ? simulation_create(c) : NULL;
    *found = 0;
    if (sim) {
        if (tolerance > 0) circuit_set_tolerance(c, tolerance);
        sim->no_relaxing = plain;
        bool ran = simulation_dc_analysis(sim);
        simulation_set_time_step(sim, look);
        for (int k = 1; ran && k * look <= span * (1 + 1e-9); k++) {
            while (ran && sim->time < k * look * (1 - 1e-12)) {
                ran = simulation_step_toward(sim, k * look);
                double now = net_volts(c, "b");
                if (!exact && !*found && now > .5) *found = sim->time + RELAX_TAU * log1p(-now);
            }
            if (exact) *found = fmax(*found, fabs(net_volts(c, "b") - exact(sim->time)));
        }
        if (ran && !sim->accuracy_limited_steps) steps = sim->integration_steps;
        else printf("       %s after %lu steps at %g s, %lu of them without error control\n", ran ? "done" : simulation_get_error(sim),
                    (unsigned long)sim->integration_steps, sim->time, (unsigned long)sim->accuracy_limited_steps);
        simulation_free(sim);
    } else printf("       %s\n", err);
    if (c) circuit_free(c);
    return steps;
}

/* Net b sits halfway between 100 V and ground until its lower resistor burns. Then it rises with twice the time constant.
   Returns the largest difference from that, in volts, or a negative number if nothing burned. */
static double relax_burn(double look, bool held) {
    char err[200] = "";
    double worst = -1, burned = 0;
    Circuit *c = circuit_create();
    Simulation *sim = c && netlist_build(c, "V1 a 0 100\nR1 a b 2\nR2 b 0 2\nC1 b 0 1m\n", err, sizeof err) > 0 ? simulation_create(c) : NULL;
    if (sim) {
        Component *lower = NULL;
        for (int i = 0; i < c->num_components; i++) {
            Component *p = c->components[i];
            if (p && p->type == COMP_RESISTOR && !strcmp(p->label, "R2")) lower = p;
        }
        if (lower) lower->props.resistor.power_rating = .25;        /* a netlist gives none */
        bool ran = lower && simulation_dc_analysis(sim);
        simulation_set_time_step(sim, look);
        simulation_start(sim);
        if (held) simulation_hold_parts(sim, true);
        for (int k = 0; ran && k < 200000 && !(burned && sim->time > burned + 20e-3); k++) {
            ran = simulation_step(sim);
            if (burned) worst = fmax(worst, fabs(net_volts(c, "b") - (100 - 50 * exp(-(sim->time - burned) / 2e-3))));
            else if (lower->thermal.failed) burned = sim->time;
        }
        if (held) simulation_hold_parts(sim, false);
        if (!ran) worst = -1;
        simulation_free(sim);
    }
    if (c) circuit_free(c);
    return worst;
}

static int relax_check(bool ok, int *checks, const char *format, ...) {
    va_list args;
    va_start(args, format);
    printf("[%s] relax ", ok ? " OK " : "FAIL");
    vprintf(format, args);
    printf("\n");
    va_end(args);
    ++*checks;
    return !ok;
}

static int relax_test(void) {
    int checks = 0, failed = 0;
    /* From a tenth of the time constant to ten of them */
    const double look[] = {.1e-9, .7e-9, 2.5e-9, 10e-9}, span = 200e-9;
    static const struct { const char *name, *net; double (*exact)(double); double off; } delay[] = {
        {"behind a pulse", "V1 a 0 " RELAX_PULSE "\nR1 a b 1\nC1 b 0 1n\n", relax_pulse, 1e-5},
        {"behind a slope", "V1 a 0 " RELAX_RAMP "\nR1 a b 1\nC1 b 0 1n\n", relax_slope, 1e-7},
        {"behind a formula", "V1 a 0 " RELAX_RAMP "\nRa a 0 1k\nE1 c 0 VALUE={V(a)}\nR1 c b 1\nC1 b 0 1n\n", relax_slope, 1e-7},
        {"between two sources", "V1 a 0 " RELAX_RAMP "\nV2 c 0 " RELAX_RAMP "\nR1 a b 2\nR2 c b 2\nC1 b 0 .4n\nC2 0 b .6n\n", relax_slope, 1e-7},
        {"on a source that stands on another", "V1 a d " RELAX_RAMP "\nV2 d 0 DC 0\nR1 a b 1\nC1 b 0 1n\n", relax_slope, 1e-7},
        {"on a net that moves", "V1 a 0 " RELAX_RAMP "\nV2 d 0 PULSE(0 .5 10n 20n 20n 60n 1)\nR1 a b 1\nC1 b d 1n\n", relax_lifted, 1e-7},
        {"behind a leaky pair", "V1 a 0 PULSE(0 2 10n 20n 20n 60n 1)\nR1 a b 2\nR2 b 0 2\nC1 b 0 1n\n", relax_slope, 1e-7},
    };
    for (int d = 0; d < (int)(sizeof delay / sizeof *delay); d++) {
        double off[4], most = 0, before;
        unsigned long steps[4], fewest = 1;
        for (int i = 0; i < 4; i++) {
            steps[i] = relax_run(delay[d].net, false, 0, look[i], span, delay[d].exact, &off[i]);
            most = fmax(most, off[i]);
            if (!steps[i]) fewest = 0;
        }
        unsigned long plain = relax_run(delay[d].net, true, 0, look[3], span, delay[d].exact, &before);
        failed += relax_check(fewest && most < delay[d].off, &checks, "%s, looked at every 0.1, 0.7, 2.5 and 10 time constants: %.1e, %.1e, %.1e and %.1e V off",
                              delay[d].name, off[0], off[1], off[2], off[3]);
        /* The slopes themselves take 48, the four corners and the looks some more */
        failed += relax_check(steps[3] && steps[3] <= 140 && 10 * steps[3] < 7 * plain, &checks, "%s: %lu steps for one pulse, %lu without the rule",
                              delay[d].name, steps[3], plain);
    }

    /* Nothing drives this one but the voltage it was given, and the first step has no earlier rate to go by. */
    for (int i = 0; i < 4; i++) {
        double off;
        unsigned long n = relax_run("* decay\nR1 b 0 1\nC1 b 0 1n IC=1\n.tran 1u 1 UIC\n.end\n", false, 0, look[i], 20e-9, relax_decay, &off);
        failed += relax_check(n && off < 1e-6, &checks, "a decay, looked at every %g time constants: %.1e V off in %lu steps", look[i] / RELAX_TAU, off, n);
    }

    /* The tolerance changes nothing where nothing is left to improve. */
    double loose, tight;
    unsigned long few = relax_run(delay[1].net, false, TOLERANCE_FAST, look[3], span, relax_slope, &loose);
    unsigned long many = relax_run(delay[1].net, false, TOLERANCE_PRECISE, look[3], span, relax_slope, &tight);
    failed += relax_check(few && many <= few + 24 && loose < 1e-7 && tight < 1e-7, &checks,
                          "a slope at tolerance 0.01 and 0.0001: %lu and %lu steps, %.1e and %.1e V off", few, many, loose, tight);

    /* A sine never stands still. Whoever draws it, the rule makes neither the answer worse nor the work more. */
    static const char *const sine[] = {"V1 a 0 SIN(0 1 10meg)\nR1 a b 1\nC1 b 0 1n\n",
                                       "V1 a 0 SIN(0 1 10meg)\nRa a 0 1k\nE1 c 0 VALUE={V(a)}\nR1 c b 1\nC1 b 0 1n\n"};
    for (int s = 0; s < 2; s++) for (int i = 0; i < 3; i++) {
        double before, after;
        unsigned long a = relax_run(sine[s], true, 0, look[i], span, relax_sine, &before);
        unsigned long b = relax_run(sine[s], false, 0, look[i], span, relax_sine, &after);
        /* A method of the second order leaves a quarter of the error in twice the steps. */
        failed += relax_check(a && b && b <= a && after * b * b < 1.1 * before * a * a, &checks,
                              "a sine %s, looked at every %g time constants: %.1e V off in %lu steps, %.1e in %lu without the rule",
                              s ? "from a formula" : "from a source", look[i] / RELAX_TAU, after, b, before, a);
    }

    /* A gate that waits for the delay, and a second delay behind the gate. The gate has to turn ln 2 time constants after the edge. */
    for (int i = 0; i < 4; i++) {
        static const char gate[] = "V1 a 0 " RELAX_PULSE "\nR1 a c 1\nC1 c 0 1n\nE1 d 0 VALUE={IF(V(c)>.5,1,0)}\nR2 d b 1\nC2 b 0 1n\n";
        double before, after, due = 10e-9 + 5e-12 + log(2) * RELAX_TAU;
        unsigned long a = relax_run(gate, true, 0, look[i], 20e-9, NULL, &before);
        unsigned long b = relax_run(gate, false, 0, look[i], 20e-9, NULL, &after);
        failed += relax_check(a && b && fabs(after - due) < fmax(5e-12, 1.5 * fabs(before - due)), &checks,
                              "a gate behind a delay, looked at every %g time constants: %.1f ps late in %lu steps, %.1f in %lu without the rule",
                              look[i] / RELAX_TAU, (after - due) * 1e12, b, (before - due) * 1e12, a);
    }

    /* A resistor that burns changes what the net relaxes to, also in the middle of a run through one list of parts. */
    for (int i = 0; i < 3; i++) for (int held = 0; held < 2; held++) {
        double off = relax_burn(.5e-3 * (1 << i), held);
        failed += relax_check(off >= 0 && off < .1, &checks, "a resistor burns, looked at every %g time constants%s: %.1e V off of 100",
                              .25 * (1 << i), held ? ", in one run" : "", off);
    }

    printf("relax-test: %d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
