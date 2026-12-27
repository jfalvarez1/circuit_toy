/* ---------------------------------------------------------------------------------------
 * --settled-test: a circuit the app has stopped solving is one that had nothing left to do.
 *
 * Once a circuit repeats itself the app shows the recorded cycle instead of solving on (src/steady.c). One cycle that
 * looks like the one before does not mean that: a filter that needs six hundred cycles changes by a six-hundredth of
 * what is left in each, a big capacitor behind a big resistor hardly moves in a sample, and an oscillator starts from
 * next to nothing. Stopped there, they never arrive.
 *
 * So every built-in circuit, and one bench for each way to be slow, runs twice: as the app shows it, and solved all the
 * way. They are compared long after the app has stopped solving, not just after it. What a part has warmed up to is
 * compared too, since the heat overlay shows it.
 * ------------------------------------------------------------------------------------- */

typedef struct {
    const char *name, *deck;
    double dt, span;            /* the span is long enough for a circuit stopped too early to be plainly wrong */
    bool stops;                 /* it does settle within the span, so the app should stop solving it */
} SettledBench;

static const SettledBench settled_benches[] = {
    { "a capacitor that empties in hours",
      "slow\nC1 a 0 1m\nR1 a 0 10meg\n.ic V(a)=5\n.end\n", 1e-2, 1000, false },
    { "a supply filter that takes 500 cycles",
      "filter\nV1 in 0 SIN(5 1 50)\nR1 in out 10k\nC1 out 0 1m\n.ic V(out)=4.5\n.end\n", 2e-4, 20, false },
    { "an oscillator that starts from a nanovolt",
      "starts\nG1 0 a a 0 1.1m\nR1 a 0 1k\nC1 a 0 1u\nL1 a 0 10m\nD1 a 0 DX\nD2 0 a DX\n"
      ".model DX D(IS=1e-14)\n.ic V(a)=1n\n.end\n", 1e-5, 1, false },
    { "one beside a running source",
      "starts\nV1 s 0 SIN(0 1 1k)\nR2 s 0 1k\nG1 0 a a 0 1.1m\nR1 a 0 1k\nC1 a 0 1u\nL1 a 0 10m\nD1 a 0 DX\nD2 0 a DX\n"
      ".model DX D(IS=1e-14)\n.ic V(a)=1n\n.end\n", 1e-5, 1, false },
    { "a charge pump that gains a little each time",
      "pumps\nI1 0 a PULSE(-1m 1m 0 1u 1u 504u 1m)\nC1 a 0 100u\n.ic V(a)=2\n.end\n", 1e-5, 1, false },
    { "a filter that is done after ten cycles",
      "done\nV1 in 0 SIN(5 1 50)\nR1 in out 1k\nC1 out 0 20u\n.ic V(out)=0\n.end\n", 2e-4, 6, true },
    { "a resistor that is still warming up",
      "warms\nV1 a 0 5\nR1 a 0 100\n.end\n", 1e-3, 20, true },
};

typedef struct { double low, high, sum, last; } SettledRange;

static void settled_look(SettledRange *r, int n, const Simulation *sim) {
    for (int k = 0; k < n; k++) {
        double v = vector_get(sim->solution, k);
        if (v < r[k].low) r[k].low = v;
        if (v > r[k].high) r[k].high = v;
        r[k].sum += v;
        r[k].last = v;
    }
}

/* Runs both until `samples` are done and says how far apart they are over the last `look` of them. An edge falls
 * between two samples, now nearer to one and now to the other, so a circuit that is solved all the way does not repeat
 * itself exactly. What it differs from its own cycle before is no fault of the recording. */
static int settled_compare(const char *name, Circuit *ca, Simulation *sa, Circuit *cb, Simulation *sb,
                           long wait, long samples, bool must_stop, bool bench, int *stopped) {
    SteadyCache cache;
    steady_init(&cache);
    unsigned int flow = 0;
    long done = 0, stopped_at = -1;
    while (done < wait && !steady_is_locked(&cache)) {
        steady_prepare_frame(&cache, ca, sa, true);
        if (cache.status == STEADY_INELIGIBLE) break;
        if (!simulation_step(sa) || !simulation_step(sb)) break;
        steady_observe_sample(&cache, ca, sa);
        done++;
    }
    int bad = 0;
    if (steady_is_locked(&cache)) {
        stopped_at = done;
        bool cycles = cache.mode == STEADY_MODE_AUTO_OSC;
        long end = bench ? samples : done + samples, look = 2L * cache.N > 200 ? 2L * cache.N : 200;
        if (end < done + look) end = done + look;
        int n = sa->solution_size;
        SettledRange *ra = malloc((size_t)n * sizeof *ra), *rb = malloc((size_t)n * sizeof *rb);
        double worst = 0;
        int where = -1;
        for (int k = 0; ra && rb && k < n; k++) ra[k] = rb[k] = (SettledRange){ 1e300, -1e300, 0, 0 };
        const int cycle = cache.N;
        double *apart = calloc((size_t)n, sizeof *apart), *own = calloc((size_t)n, sizeof *own);
        double *before = calloc((size_t)n * (size_t)cycle, sizeof *before);
        long solved = 0;
        bool ran = ra && rb && apart && own && before;
        while (ran && done < end) {
            long burst = done < end - look ? end - look - done : 1;
            if (burst > 1000) burst = 1000;
            /* the app asks this once a frame, and solves on for a while when it says no */
            long moved = 0;
            if (steady_prepare_frame(&cache, ca, sa, true))
                moved = steady_replay(&cache, ca, sa, burst, false, 1.0 / 60, &flow);
            for (; ran && moved < burst; moved++) {
                ran = simulation_step(sa);
                if (cache.status == STEADY_OBSERVING) steady_observe_sample(&cache, ca, sa);
            }
            for (long k = 0; ran && k < burst; k++, solved++) {
                ran = simulation_step(sb);
                double *then = &before[(size_t)(solved % cycle) * (size_t)n];
                for (int r = 0; r < n; r++) {
                    double v = vector_get(sb->solution, r);
                    if (solved >= cycle) own[r] = larger(own[r], fabs(v - then[r]));
                    then[r] = v;
                }
            }
            done += burst;
            if (!ran || done <= end - look) continue;
            settled_look(ra, n, sa);
            settled_look(rb, n, sb);
            for (int k = 0; k < n; k++) apart[k] = larger(apart[k], fabs(ra[k].last - rb[k].last));
        }
        for (int k = 0; ran && k < n; k++) {
            double size = larger(larger(fabs(rb[k].low), fabs(rb[k].high)), 1e-3);
            /* a free-running oscillator may be at another point of its cycle, so its size and middle are compared */
            double off = !cycles ? larger(apart[k] - 2 * own[k], 0)
                       : larger(fabs((ra[k].high - ra[k].low) - (rb[k].high - rb[k].low)), fabs(ra[k].sum - rb[k].sum) / look);
            if (off / size > worst) { worst = off / size; where = k; }
        }
        double warmer = 0;
        for (int k = 0; ran && k < ca->num_components && k < cb->num_components; k++)
            warmer = larger(warmer, fabs(ca->components[k]->thermal.temperature - cb->components[k]->thermal.temperature));
        bad = !ran || worst > (cycles ? 0.02 : 2e-3) || warmer > 1;
        if (bad || bench)
            printf("%s settled %-44s stopped after %ld of %ld samples, then %.2g of its size off (row %d, %.6g for %.6g), "
                   "%.3g K\n", bad ? "FAIL" : " OK ", name, stopped_at, end, worst, where,
                   where >= 0 ? ra[where].last : 0, where >= 0 ? rb[where].last : 0, warmer);
        free(ra); free(rb); free(apart); free(own); free(before);
    } else if (must_stop || bench) {
        bad = must_stop;
        printf("%s settled %-44s solved all the way\n", bad ? "FAIL" : " OK ", name);
    }
    *stopped += stopped_at >= 0;
    steady_free(&cache);
    return bad;
}

static Simulation *settled_start(Circuit *c, double dt) {
    Simulation *sim = simulation_create(c);
    if (!sim) return NULL;
    sim->lean_currents = true;
    simulation_set_time_step(sim, dt);
    simulation_set_history_span(sim, 1000 * dt);
    if (!simulation_dc_analysis(sim)) { simulation_free(sim); return NULL; }
    c->topology_dirty = false;
    simulation_start(sim);
    return sim;
}

static int settled_test(const char *only) {
    int seen = 0, stopped = 0, fails = 0, templates = 0;
    for (int k = 0; k < (int)(sizeof settled_benches / sizeof settled_benches[0]); k++) {
        const SettledBench *b = &settled_benches[k];
        if (seen++ % g_shard_n != g_shard_i || (only && !strstr(b->name, only))) continue;
        Circuit *c[2] = { circuit_create(), circuit_create() };
        Simulation *s[2] = { NULL, NULL };
        char err[256] = "";
        for (int i = 0; i < 2; i++)
            if (c[i] && netlist_build(c[i], b->deck, err, sizeof err) > 0) s[i] = settled_start(c[i], b->dt);
        long samples = lround(b->span / b->dt);
        int quiet = 0;
        if (!s[0] || !s[1]) { fails++; printf("FAIL settled %s: did not start (%s)\n", b->name, err); }
        else fails += settled_compare(b->name, c[0], s[0], c[1], s[1], samples - 400, samples, b->stops, true, &quiet);
        for (int i = 0; i < 2; i++) { if (s[i]) simulation_free(s[i]); if (c[i]) circuit_free(c[i]); }
    }
    for (int t = CIRCUIT_NONE + 1; t < CIRCUIT_TYPE_COUNT; t++) {
        const CircuitTemplateInfo *info = circuit_template_get_info((CircuitTemplateType)t);
        if (!info || seen++ % g_shard_n != g_shard_i || (only && !strstr(info->name, only))) continue;
        Circuit *c[2] = { NULL, NULL };
        Simulation *s[2] = { NULL, NULL };
        templates++;
        if (steady_setup_template((CircuitTemplateType)t, &c[0], &s[0]) &&
            steady_setup_template((CircuitTemplateType)t, &c[1], &s[1]))
            fails += settled_compare(info->name, c[0], s[0], c[1], s[1], 20000, 20000, false, false, &stopped);
        for (int i = 0; i < 2; i++) if (s[i]) { simulation_free(s[i]); circuit_free(c[i]); }
    }
    printf("settled-test: %d of %d circuits stopped solving, %d wrong\n", stopped, templates, fails);
    return fails ? 1 : 0;
}
