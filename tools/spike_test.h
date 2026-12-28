/* ---------------------------------------------------------------------------------------
 * --spike-test: no spike the solver has solved goes missing from the record of the scope.
 *
 * The solver takes the steps a spike needs, and the record keeps one value per sample, or one in many. A pulse shorter
 * than that used to be solved to a millivolt and thrown away. So the lowest and the highest value of every probe go
 * along with each point, and they are held here against the pulse itself, whose height is known, and against every
 * accepted step, one by one: at six sample lengths, in a record that keeps one sample in seven, in one that is thinned
 * after the fact, and in a cycle that is shown again without solving.
 * ------------------------------------------------------------------------------------- */

/* 10 V for 100 ns, and the 5 V kick of a small capacitor both ways. The last one is worked out below. Nobody watches the
   two delays in a row. They are there because one alone is followed exactly, and then no step is ever taken back. */
#define SPIKE_DECK "V1 in 0 PULSE(0 10 333.3u 10n 10n 100n 1)\nR1 in a 50\nC1 a 0 10p\nR2 a 0 1meg\n" \
                   "R4 in d 1k\nC4 d 0 10p\nR5 d e 1k\nC5 e 0 10p\n" \
                   "V2 step 0 PULSE(0 5 222.2u 10n 10n 200.05u 1)\nC2 step b 1n\nR3 b 0 100\n"
static const double spike_kick = 5 * 10 * (1 - 0.90483741803595957);     /* 5 V in 10 ns into 100 ns: 5 tau/tr (1 - exp(-tr/tau)) */

static int spike_check(bool ok, int *checks, const char *format, ...) {
    va_list args;
    va_start(args, format);
    printf("[%s] spike ", ok ? " OK " : "FAIL");
    vprintf(format, args);
    printf("\n");
    va_end(args);
    ++*checks;
    return !ok;
}

static Simulation *spike_start(Circuit *c, const char *deck, const char *const *nets, int probes, double look, double keep) {
    char err[200] = "";
    if (!c || netlist_build(c, deck, err, sizeof err) <= 0) { printf("       %s\n", err); return NULL; }
    while (c->num_probes) circuit_remove_probe(c, c->probes[0].id);
    for (int p = 0; p < probes; p++)
        for (int i = 0; i < c->num_nodes; i++)
            if (!_stricmp(c->nodes[i].name, nets[p])) { circuit_add_probe(c, c->nodes[i].id, 0, 0); break; }
    Simulation *sim = c->num_probes == probes ? simulation_create(c) : NULL;
    if (!sim) return NULL;
    sim->lean_currents = true;
    simulation_set_time_step(sim, look);
    simulation_set_history_span(sim, keep * MAX_HISTORY * look);
    if (!simulation_dc_analysis(sim)) { printf("       %s\n", simulation_get_error(sim)); simulation_free(sim); return NULL; }
    c->topology_dirty = false;
    simulation_start(sim);
    sim->retune_done = 2;       /* the sample stays as long as it was asked to be */
    return sim;
}

/* The lowest and the highest in the whole record of a probe */
static ProbeRange spike_record(Simulation *sim, int probe, int *points) {
    static ProbeRange r[MAX_HISTORY];
    int n = simulation_get_ranges(sim, probe, r, MAX_HISTORY);
    ProbeRange all = n ? r[0] : (ProbeRange){0};
    for (int i = 1; i < n; i++) probe_range_join(&all, &r[i]);
    if (points) *points = n;
    return all;
}

/* The record of one run next to every step that was accepted, taken down here. Every point has to say what the steps
   since the point before it did, neither more nor less, and when. */
static int spike_against_steps(double look, double keep, int *checks) {
    static const char *nets[] = { "a", "b" };
    static double times[MAX_HISTORY], values[MAX_HISTORY];
    static ProbeRange said[MAX_HISTORY], done[MAX_HISTORY][2];
    Circuit *c = circuit_create();
    Simulation *sim = spike_start(c, SPIKE_DECK, nets, 2, look, keep);
    bool ran = sim != NULL;
    int points = 0, wrong = 0, missing = 0;
    bool fresh = true;
    while (ran && sim->time < 600e-6 && points < MAX_HISTORY) {
        ran = simulation_step_part(sim);
        for (int p = 0; ran && p < 2; p++) {
            double v = c->probes[p].voltage;
            ProbeRange now = { v, v, sim->time, sim->time };
            if (fresh) done[points][p] = now;
            else probe_range_join(&done[points][p], &now);
        }
        fresh = false;
        if (sim->history_count > points) { points++; fresh = true; }
    }
    ProbeRange top[2] = {{0}};
    const double flat = 1.2e-7;             /* the top of the pulse, all of which is as high to the last few digits */
    for (int p = 0; ran && p < 2; p++) {
        int n = simulation_get_ranges(sim, p, said, MAX_HISTORY);
        simulation_get_history(sim, p, times, values, MAX_HISTORY);
        if (n != points) missing++;
        for (int i = 0; i < n && i < points; i++)
            wrong += fabs(said[i].low - done[i][p].low) > 1e-6 || fabs(said[i].high - done[i][p].high) > 1e-6 ||
                     (done[i][p].high > 1 && fabs(said[i].high_at - done[i][p].high_at) > flat) || values[i] < said[i].low || values[i] > said[i].high;
        top[p] = spike_record(sim, p, NULL);
    }
    int fails = spike_check(ran && !missing && !wrong && points > 2 && sim->total_step_rejections > 0, checks,
                            "sample %-6g one in %-2g kept: %d points, %d of them not what the accepted steps did (%d steps were rejected)",
                            look, keep, points, wrong, ran ? sim->total_step_rejections : 0);
    fails += spike_check(ran && fabs(top[0].high - 10 * 1e6 / (1e6 + 50)) < .01 && fabs(top[1].high - spike_kick) < .01 && fabs(top[1].low + spike_kick) < .01,
                         checks, "sample %-6g one in %-2g kept: 100 ns of 10 V show as %.4g V, a kick of %.4g V as %.4g and %.4g V",
                         look, keep, top[0].high, spike_kick, top[1].high, top[1].low);
    if (sim) simulation_free(sim);
    if (c) circuit_free(c);
    return fails;
}

/* Seven spikes of 1 to 7 V, a prime number of samples apart, in a record that is thinned while it runs. Every
   point has to show the highest of those since the point before it, wherever they fall among the points that go. */
static int spike_thinned(int every, int stop, int *checks) {
    enum { SPIKES = 7 };                    /* a source has room for 32 corners */
    char deck[1200] = "V1 a 0 PWL(0 0";
    size_t at = strlen(deck);
    const double look = 1e-6;
    for (int k = 1; k <= SPIKES; k++) {
        double t = (17 * k + .4) * look;
        at += (size_t)snprintf(deck + at, sizeof deck - at, " %.10g 0 %.10g %d %.10g %d %.10g 0", t, t + 5e-9, k, t + 1e-8, k, t + 1.5e-8);
    }
    snprintf(deck + at, sizeof deck - at, ")\nR1 a 0 1k\n");
    static const char *nets[] = { "a" };
    static ProbeRange r[MAX_HISTORY];
    static double times[MAX_HISTORY], values[MAX_HISTORY];
    Circuit *c = circuit_create();
    Simulation *sim = spike_start(c, deck, nets, 1, look, 1);
    bool ran = sim != NULL;
    for (int k = 0; ran && k < 200; k++) {
        if (k == stop) simulation_set_history_span(sim, .999 * every * MAX_HISTORY * look);
        ran = simulation_step(sim);
    }
    int n = ran ? simulation_get_ranges(sim, 0, r, MAX_HISTORY) : 0, wrong = 0, seen = 0;
    simulation_get_history(sim, 0, times, values, MAX_HISTORY);
    for (int i = 0; i < n; i++) {
        double top = 0;
        for (int k = 1; k <= SPIKES; k++) {
            double t = (17 * k + .4) * look;
            if (t <= times[i] && (!i || t > times[i - 1])) { top = k; seen++; }
        }
        wrong += fabs(r[i].high - top) > 1e-3;
    }
    int fails = spike_check(ran && !wrong && seen == SPIKES && n < 200, checks,
                            "thinned to one in %-2d after %3d samples: %d of %d points do not show the highest of the %d spikes before them",
                            every, stop, wrong, n, seen);
    if (sim) simulation_free(sim);
    if (c) circuit_free(c);
    return fails;
}

/* A cycle with a pulse that no sample falls on, shown again without solving, next to a twin that is solved. */
static int spike_replayed(const char *what, const char *deck, double look, int every, long burst, int *checks) {
    static const char *nets[] = { "a" };
    static ProbeRange ra[MAX_HISTORY], rb[MAX_HISTORY];
    Circuit *ca = circuit_create(), *cb = circuit_create();
    Simulation *sa = spike_start(ca, deck, nets, 1, look, 1), *sb = spike_start(cb, deck, nets, 1, look, 1);
    SteadyCache cache;
    steady_init(&cache);
    unsigned int flow = 0;
    bool ran = sa && sb;
    long done = 0;
    for (; ran && done < 40000 && !steady_is_locked(&cache); done++) {
        steady_prepare_frame(&cache, ca, sa, true);
        ran = simulation_step(sa) && simulation_step(sb);
        if (ran) steady_observe_sample(&cache, ca, sa);
    }
    bool locked = ran && steady_is_locked(&cache);
    int na = 0, nb = 0, off = 0, cycle = locked ? cache.N : 0;
    double low = 1e300, high = 0;       /* the lowest top of a point, and the highest */
    if (locked) {
        /* some way into a point, as it is when the app comes to it */
        sa->history_decimate_factor = sb->history_decimate_factor = every;
        for (int two = 0; two < 2; two++) { simulation_clear_history(two ? sb : sa); (two ? sb : sa)->history_decimate_counter = 0; }
        long all = 40 * burst;
        for (long k = 0; ran && k < all; k += burst) {
            ran = steady_prepare_frame(&cache, ca, sa, true) && steady_replay(&cache, ca, sa, burst, false, 1.0 / 60, &flow) == burst;
            for (long i = 0; ran && i < burst; i++) ran = simulation_step(sb);
        }
        /* and solved again from the middle of a point, which has to end as if nothing had been skipped */
        if (ran) steady_wake(&cache, ca, sa, false);
        for (int i = 0; ran && i < 2 * every; i++) ran = simulation_step(sa) && simulation_step(sb);
        na = simulation_get_ranges(sa, 0, ra, MAX_HISTORY);
        nb = simulation_get_ranges(sb, 0, rb, MAX_HISTORY);
        for (int i = 0; i < na && i < nb; i++) {
            double apart = ra[i].high_at - rb[i].high_at;
            if (every > cycle) apart = remainder(apart, cycle * look);      /* of two equal pulses either will do */
            off += fabs(ra[i].high - rb[i].high) > .02 || fabs(ra[i].low - rb[i].low) > .02 || (rb[i].high > 5 && fabs(apart) > 1.2e-7);
            low = fmin(low, ra[i].high);
            high = fmax(high, ra[i].high);
        }
    }
    int fails = spike_check(ran && locked && na == nb && na > 3 && !off && (every < cycle ? high : low) > 9.9, checks,
                            "%s, sample %-6g one in %-3d kept, %4ld at a time: %s after %ld samples, %d of %d points differ from the %d of the twin, %.4g V high",
                            what, look, every, burst, locked ? "shown again" : "still solved", done, off, na, nb, high);
    steady_free(&cache);
    if (sa) simulation_free(sa);
    if (sb) simulation_free(sb);
    if (ca) circuit_free(ca);
    if (cb) circuit_free(cb);
    return fails;
}

/* A coil whose current is cut off. With a way on for the current it kicks to I times R, which is a spike like any other
   and belongs in the record. With none its voltage is whatever the length of one step makes of it, and that is a length
   the solver picks. So the height has to come out the same at every sample length, or it is not a height. */
static int spike_cut_off(const char *what, const char *deck, double high, double within, int *checks) {
    static const char *nets[] = { "b" };
    static const double looks[] = { 2e-7, 1e-6, 5e-6, 2e-5 };
    int fails = 0;
    for (int k = 0; k < (int)(sizeof looks / sizeof looks[0]); k++) {
        Circuit *c = circuit_create();
        Simulation *sim = spike_start(c, deck, nets, 1, looks[k], 1);
        bool ran = sim != NULL;
        double step = 0;            /* the highest at the end of any step, which is not the same thing */
        while (ran && sim->time < 90e-6) {
            ran = simulation_step_part(sim);
            if (ran) step = fmax(step, c->probes[0].voltage);
        }
        const ProbeRange all = ran ? spike_record(sim, 0, NULL) : (ProbeRange){0};
        fails += spike_check(ran && fabs(all.high - high) <= within * high && ran && fabs(sim->probe_max[0] - all.high) < 1e-9, checks,
                             "%s, sample %-6g %.4g V high, not %.4g, where a step ended at %.4g", what, looks[k], all.high, high, step);
        if (sim) simulation_free(sim);
        if (c) circuit_free(c);
    }
    return fails;
}

/* A spike can be as short as the step the solver takes to get over a jump, and that step gets longer with the sample. The
   height of such a spike is the circuit's all the same, as a source sets how long it takes. A corner may come a millionth
   of a sample early, and a sample that is more than 1e5 times as long as the spike is not asked for it. */
static int spike_short(const char *what, const char *deck, double high, double rise, double within, int *checks) {
    static const char *nets[] = { "a" };
    static const double looks[] = { 1e-6, 1e-5, 5e-5, 1e-4 };
    int fails = 0;
    for (int k = 0; k < (int)(sizeof looks / sizeof looks[0]); k++) {
        Circuit *c = circuit_create();
        Simulation *sim = spike_start(c, deck, nets, 1, looks[k], 1);
        bool ran = sim != NULL;
        while (ran && sim->time < 3e-3) ran = simulation_step(sim);
        const ProbeRange all = ran ? spike_record(sim, 0, NULL) : (ProbeRange){0};
        fails += spike_check(ran && fabs(all.high - high) <= (within + 1e-6 * looks[k] / rise) * high, checks, "%s, sample %-6g %.4g V high, worked out %.4g", what, looks[k], all.high, high);
        if (sim) simulation_free(sim);
        if (c) circuit_free(c);
    }
    return fails;
}

/* Circuits where something jumps and an R and a C answer in microseconds. The sample is the one the app takes for the
   time base, and it is not cut down to that R times C any more. So the answer lies between two samples, and it has to
   stand in the record at the height that can be worked out, whatever the time base. */
static int spike_at_time_base(const char *what, const char *deck, double low, double high, int *checks) {
    static const char *nets[] = { "a" };
    static const double time_divs[] = { 1e-3, 5e-3, 20e-3 };
    int fails = 0;
    for (int k = 0; k < (int)(sizeof time_divs / sizeof time_divs[0]); k++) {
        Circuit *c = circuit_create();
        Simulation *sim = spike_start(c, deck, nets, 1, 1e-5, 1);
        bool ran = sim != NULL;
        double look = 0;
        if (ran) {
            look = simulation_scope_time_step(sim, time_divs[k]);
            simulation_set_time_step(sim, look);
        }
        while (ran && sim->time < 30e-3) ran = simulation_step(sim);
        const ProbeRange all = ran ? spike_record(sim, 0, NULL) : (ProbeRange){0};
        const double off = .005 * (high - low);
        fails += spike_check(ran && look >= time_divs[k] / 50 && fabs(all.low - low) < off && fabs(all.high - high) < off, checks,
                             "%s, %g s a division, sample %-5g from %.4g to %.4g V, worked out %.4g to %.4g, in %lu steps",
                             what, time_divs[k], look, all.low, all.high, low, high, ran ? (unsigned long)sim->integration_steps : 0);
        if (sim) simulation_free(sim);
        if (c) circuit_free(c);
    }
    return fails;
}

static int spike_test(void) {
    int fails = 0, checks = 0;
    static const double looks[] = { 1e-7, 1e-6, 3e-6, 1e-5, 5e-5, 2e-4 };
    for (int k = 0; k < (int)(sizeof looks / sizeof looks[0]); k++) fails += spike_against_steps(looks[k], 1, &checks);
    fails += spike_against_steps(1e-6, 7, &checks);
    fails += spike_against_steps(3e-6, 13, &checks);

    static const int thins[][2] = { { 2, 60 }, { 3, 61 }, { 5, 118 }, { 7, 119 }, { 7, 54 }, { 40, 100 } };
    for (int k = 0; k < (int)(sizeof thins / sizeof thins[0]); k++) fails += spike_thinned(thins[k][0], thins[k][1], &checks);

    const char *pulses = "V1 in 0 PULSE(0 10 33.3u 10n 10n 100n 1m)\nR1 in a 50\nR2 a 0 1meg\n";
    fails += spike_replayed("a pulse a cycle", pulses, 1e-5, 1, 7, &checks);
    fails += spike_replayed("a pulse a cycle", pulses, 1e-5, 3, 65, &checks);
    fails += spike_replayed("a pulse a cycle", pulses, 5e-6, 7, 100, &checks);
    fails += spike_replayed("a pulse a cycle", pulses, 2e-5, 1, 333, &checks);
    fails += spike_replayed("a pulse a cycle", pulses, 2e-5, 120, 1000, &checks);

    #define SPIKE_COIL "V1 in 0 5\nR1 in a .5\nL1 a b 1u\nS1 b out ctl 0 SM\nR2 out 0 5\nVC ctl 0 PULSE(5 0 50.05u 1n 1n 1 2)\n.model SM SW(VT=2.5 RON=.1 ROFF=1e12)\n"
    fails += spike_cut_off("a coil cut off, 100 ohm across it", SPIKE_COIL "R3 b 0 100\n", 100 * 5 / (.5 + 1 / (1 / 5.1 + 1 / 100.)), .05, &checks);
    fails += spike_cut_off("a coil cut off, and no way on", SPIKE_COIL, 5, .01, &checks);
    /* 2 % of it are steps of the solver swinging about 5 V, which are its answer and go in */
    fails += spike_cut_off("a coil with a current forced into it", "VR r 0 PULSE(0 2 0 100.1u 1n 1 2)\nB1 0 b I=IF(V(r)>1,.1,0)\nL1 b c 1u\nR1 c 0 50\n", 5, .03, &checks);

    fails += spike_short("up in 1 ns and down in 1 ns", "V1 a 0 PWL(0 0 333.3u 0 333.301u 5 333.302u 0)\nR1 a 0 1k\n", 5, 1e-9, 1e-6, &checks);
    fails += spike_short("a coil whose current rises in 1 ns", "I1 0 a PWL(0 0 333.3u 0 333.301u .1)\nL1 a b 1u\nR1 b 0 50\n", 1e-6 * .1 / 1e-9 + 5, 1e-9, .03, &checks);

    fails += spike_at_time_base("a switch into an empty capacitor", "V1 in 0 12\nR1 in a 10m\nS1 a b ctl 0 SM\nC1 b 0 10u\nR2 b 0 1k\n"
                                "VC ctl 0 PULSE(0 5 21.111m 1n 1n 10 100)\n.model SM SW(VT=2.5 RON=50m ROFF=1e9)\n", 10, 12, &checks);
    fails += spike_at_time_base("a step through a small capacitor", "V1 in 0 PWL(0 0 21.111m 0 21.11101m 5)\nC1 in a 10n\nR1 a 0 1k\n", 0, 5, &checks);
    fails += spike_at_time_base("a formula that leaps", "VR r 0 PWL(0 0 40m 4)\nB1 in 0 V=IF(V(r)>2.1111,5,0)\nC1 in a 10n\nR1 a 0 1k\n", 0, 5, &checks);

    /* What is wiped is gone, from the sample and the point that were under way too. */
    static const char *nets[] = { "a", "b" };
    Circuit *c = circuit_create();
    Simulation *sim = spike_start(c, SPIKE_DECK, nets, 2, 5e-5, 9);
    bool ran = sim != NULL;
    while (ran && sim->time < 340e-6) ran = simulation_step(sim);
    bool under_way = ran && sim->point_open && sim->point_range[0].high > 9;
    if (ran) simulation_clear_history(sim);
    while (ran && sim->history_count < 3) ran = simulation_step(sim);
    fails += spike_check(under_way && ran && spike_record(sim, 0, NULL).high < 1, &checks, "a cleared record forgets the point that was under way");
    if (sim) simulation_free(sim);
    if (c) circuit_free(c);

    /* The corners of the line between two points: what lies outside them, in the order it came. */
    double t[2], v[2];
    ProbeRange r = { -3, 8, 1.5, 1.25 };
    bool both = probe_range_corners(&r, 1, 0, 2, 5, t, v) == 2 && t[0] == 1.25 && v[0] == 8 && t[1] == 1.5 && v[1] == -3;
    r = (ProbeRange){ 0, 5, 1, 2 };
    bool none = probe_range_corners(&r, 1, 0, 2, 5, t, v) == 0;
    r = (ProbeRange){ 0, 6, 1, .5 };
    bool held = probe_range_corners(&r, 1, 0, 2, 5, t, v) == 1 && t[0] == 1 && v[0] == 6;
    fails += spike_check(both && none && held, &checks, "a line turns at what lies outside its two ends, in the order it came, and at nothing else");
    printf("\nspike-test: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
