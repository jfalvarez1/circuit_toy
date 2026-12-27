/* ---------------------------------------------------------------------------------------
 * --swing-test: a ring keeps its time, whatever the step.
 *
 * The trapezoidal rule keeps the energy of a swing exactly and its frequency not quite: with p radians in a step it runs
 * p^2/12 slow. That is 0.05 % at 80 steps a cycle, which nobody sees in one cycle and which is a sixth of a turn after a
 * few hundred. The solver therefore measures how fast a circuit swings and tunes the rule to it, see follow_swing.
 *
 * Every circuit here has a closed-form answer. The rings have to stay within a part of the error that the plain rule is
 * known to make, 2 sin(turns pi p^2/12), at three step sizes or more. The others have nothing to tune to: an edge, a ramp
 * and a decay have a curvature too, and following it as if it were a swing once made a plain RC a thousand times worse.
 * ------------------------------------------------------------------------------------- */

#define SWING_PI 3.14159265358979323846

/* A charged capacitor let go into a winding and a resistor in series: volts on the capacitor of 1 V at first */
static double swing_ring(double t, double r, double l, double c) {
    double s = r / (2 * l), w = sqrt(1 / (l * c) - s * s);
    return exp(-s * t) * (cos(w * t) + s / w * sin(w * t));
}

/* Amps of 0 and `top`, half of `period` each and high first, into a capacitor beside a resistor */
static double swing_square(double t, double r, double c, double top, double period) {
    double v = 0, tau = r * c;
    for (int half = 0; ; half++) {
        double end = half % 2 ? 0 : top * r, left = t - half * period / 2;
        if (left <= period / 2) return end + (v - end) * exp(-left / tau);
        v = end + (v - end) * exp(-period / 2 / tau);
    }
}

typedef struct { bool ok; double worst, last; long steps; } SwingRun;    /* last: the largest |v| in the last tenth */

/* The largest error of the capacitor C1 against the exact answer, as a part of its swing of `size` volts */
static SwingRun swing_run(const char *deck, double dt, double until, double size, double (*exact)(double)) {
    char err[200];
    SwingRun run = {0};
    Circuit *c = circuit_create();
    Component *cap = NULL;
    if (netlist_build(c, deck, err, sizeof err) > 0)
        for (int i = 0; i < c->num_components && !cap; i++)
            if (c->components[i]->type == COMP_CAPACITOR && !strcmp(c->components[i]->label, "C1")) cap = c->components[i];
    Simulation *sim = simulation_create(c);
    run.ok = cap && simulation_dc_analysis(sim);
    simulation_set_time_step(sim, dt);
    simulation_start(sim);
    if (dt > MAX_TIME_STEP) sim->time_step = dt;
    sim->retune_done = 2;
    while (run.ok && sim->time < until) {
        run.ok = simulation_step(sim);
        double v = node_v(c, cap->node_ids[0]) - node_v(c, cap->node_ids[1]);
        run.worst = larger(run.worst, fabs(v - exact(sim->time)) / size);
        if (sim->time > .9 * until) run.last = larger(run.last, fabs(v));
    }
    run.steps = (long)sim->integration_steps;
    simulation_free(sim);
    circuit_free(c);
    return run;
}

static double swing_long(double t) { return swing_ring(t, 1, 1e-3, 1e-9); }
static double swing_slow(double t) { return swing_ring(t, 1, 1, 1e-6); }
static double swing_lossy(double t) { return swing_ring(t, 100, 1e-3, 1e-9); }
/* Two like tanks joined by a third capacitor swing together at one frequency and against one another at a lower one. */
static double swing_pair(double t) { return .5 * (cos(t / sqrt(1e-3 * 1e-9)) + cos(t / sqrt(1e-3 * 1.2e-9))); }
static double swing_free(double t) { return cos(t / sqrt(1e-3 * 1e-9)); }
static double swing_saw(double t) { return swing_square(t, 1e7, 1e-11, 1e-6, 1e-5); }
static double swing_decay(double t) { return exp(-t / 1e-5); }

static int swing_test(void) {
    static const struct {
        const char *name, *deck;
        double (*exact)(double);
        double cycle, cycles, size;     /* s in a cycle, how many are run, and the volts that an error is a part of */
        double part;                    /* rings: of the plain rule's own error; the others: of `size`, whatever the step */
        bool rings;
    } TEST[] = {
        {"ring of 160 kHz, 100 cycles", "* ring\nR1 b 0 1\nL1 a b 1m\nC1 a 0 1n IC=1\n.tran 1u 1 UIC\n.end\n", swing_long, 2 * SWING_PI * 1e-6, 100, 1, .1, true},
        {"the same a thousand times slower", "* ring\nR1 b 0 1\nL1 a b 1\nC1 a 0 1u IC=1\n.tran 1u 1 UIC\n.end\n", swing_slow, 2 * SWING_PI * 1e-3, 100, 1, .1, true},
        {"two tanks that beat", "* pair\nL1 a 0 1m\nC1 a 0 1n IC=1\nL2 b 0 1m\nC2 b 0 1n\nC3 a b .1n IC=1\n.tran 1u 1 UIC\n.end\n", swing_pair, 2 * SWING_PI * 1e-6, 50, 1, .3, true},
        {"ring that dies in 10 cycles", "* lossy\nR1 b 0 100\nL1 a b 1m\nC1 a 0 1n IC=1\n.tran 1u 1 UIC\n.end\n", swing_lossy, 2 * SWING_PI * 1e-6, 10, 1, .004, false},
        {"square current into an RC", "* saw\nI1 0 a PULSE(0 1u 0 1p 1p 5u 10u)\nR1 a 0 10MEG\nC1 a 0 10p\n.tran 1u 1 UIC\n.end\n", swing_saw, 1e-5, 10, .5, 5e-5, false},
        {"decay of an RC", "* decay\nR1 a 0 10k\nC1 a 0 1n IC=1\n.tran 1u 1 UIC\n.end\n", swing_decay, 1e-5, 5, 1, 2e-3, false},
    };
    int fails = 0, runs = 0;
    for (int k = 0; k < (int)(sizeof TEST / sizeof *TEST); k++)
        for (int j = 0; j < 4; j++) {
            /* not whole numbers of steps in a cycle: a rule must not owe its answer to that */
            double a_cycle = (const double[]){81.3, 57.7, 40.9, 163.1}[j], dt = TEST[k].cycle / a_cycle;
            SwingRun run = swing_run(TEST[k].deck, dt, TEST[k].cycles * TEST[k].cycle, TEST[k].size, TEST[k].exact);
            double p = 2 * SWING_PI * TEST[k].cycles * TEST[k].cycle / (TEST[k].cycle * larger(1, (double)run.steps));
            double plain = 2 * sin(smaller(SWING_PI / 2, SWING_PI * TEST[k].cycles * p * p / 12));
            double most = TEST[k].rings ? TEST[k].part * plain : TEST[k].part;
            bool ok = run.ok && run.worst <= most;
            runs++;
            fails += !ok;
            printf("[%s] swing %-34s %5.1f samples a cycle, %6ld steps: %.2e off, may be %.2e", ok ? " OK " : "FAIL", TEST[k].name,
                   a_cycle, run.steps, run.worst, most);
            if (TEST[k].rings) printf(" (the plain rule: %.2e)", plain);
            printf("\n");
        }
    /* The plain rule keeps the height of a lossless ring for ever, so the tuned one may not lose it either. */
    for (int j = 0; j < 3; j++) {
        double cycle = 2 * SWING_PI * 1e-6, a_cycle = (const double[]){81.3, 57.7, 163.1}[j];
        SwingRun run = swing_run("* free\nL1 a 0 1m\nC1 a 0 1n IC=1\n.tran 1u 1 UIC\n.end\n", cycle / a_cycle, 1000 * cycle, 1, swing_free);
        bool ok = run.ok && fabs(run.last - 1) < 1e-3;
        runs++;
        fails += !ok;
        printf("[%s] swing %-34s %5.1f samples a cycle, %6ld steps: %.5f of its height left after 1000 cycles\n", ok ? " OK " : "FAIL",
               "ring without loss", a_cycle, run.steps, run.last);
    }
    printf("swing-test: %d runs, %d failed\n", runs, fails);
    return fails ? 1 : 0;
}
