/* ---------------------------------------------------------------------------------------
 * --shortcut-test: the solver's shortcuts change nothing but the time it takes.
 *
 * A step skips the parts that have nothing to do in it. Which those are is written down by hand, in list_part() and in
 * what it asks: who stores something, who switches, whose stamp is a straight line, whose heat needs a current. A kind
 * of part that is missing there still runs. It only loses a round, a moment of its past or its heat, and no answer
 * says so. A new kind of part starts out missing.
 *
 * So every built-in circuit, and every kind of part a netlist can place on two benches, is run twice: the way the app
 * does it, and with every part asked every time (Simulation.no_shortcuts). Steps, solutions, temperatures and currents
 * have to be the same to the last bit. The second bench has sharp pulses, because a step that is taken back or a switch
 * that is thrown is where a forgotten part shows.
 * ------------------------------------------------------------------------------------- */

typedef struct { double *value; size_t count, room; bool ok; } ShortcutLog;

static void shortcut_note(ShortcutLog *log, double value) {
    if (log->count == log->room) {
        size_t room = 2 * log->room + 4096;
        double *more = realloc(log->value, room * sizeof *more);
        if (!more) { log->ok = false; return; }
        log->value = more;
        log->room = room;
    }
    log->value[log->count++] = value;
}

enum { SHORTCUT_SAMPLES = 320, SHORTCUT_BURST = 16, SHORTCUT_STEPS = 12000 };

static void shortcut_run(Circuit *c, double span, bool plain, ShortcutLog *log) {
    Simulation *sim = simulation_create(c);
    log->ok = sim != NULL;
    if (sim) {
        sim->no_shortcuts = plain;
        sim->lean_currents = !plain;
    }
    if (sim && simulation_dc_analysis(sim)) {
        if (span > 0) simulation_set_time_step(sim, span / 400);
        else simulation_auto_time_step(sim);
        simulation_start(sim);
        bool going = true;
        for (int s = 0; going && s < SHORTCUT_SAMPLES && sim->integration_steps < SHORTCUT_STEPS; s++) {
            if (!plain && s % SHORTCUT_BURST == 0) simulation_hold_parts(sim, true);
            going = simulation_step(sim);
            if (!plain && (s + 1) % SHORTCUT_BURST == 0) simulation_hold_parts(sim, false);
            shortcut_note(log, (double)sim->integration_steps);
            shortcut_note(log, sim->time);
            for (int k = 0; k < sim->solution_size; k++) shortcut_note(log, vector_get(sim->solution, k));
            for (int k = 0; k < c->num_components; k++) shortcut_note(log, c->components[k]->thermal.temperature);
            if (!going || (s + 1) % (span > 0 ? 1 : SHORTCUT_BURST)) continue;
            simulation_compute_terminal_currents(sim);
            for (int k = 0; k < c->num_components; k++)
                for (int t = 0; t < c->components[k]->num_terminals; t++) shortcut_note(log, c->components[k]->terminal_current[t]);
        }
        simulation_hold_parts(sim, false);
    }
    if (sim) simulation_free(sim);
}

/* 0 alike, 1 not, -1 when there was nothing to run */
static int shortcut_pair(Circuit *way[2], double span, const char *name, size_t *held) {
    ShortcutLog log[2] = {{0}};
    int unlike = -1;
    if (way[0] && way[1]) {
        for (int plain = 0; plain < 2; plain++) shortcut_run(way[plain], span, plain, &log[plain]);
        size_t n = log[0].count < log[1].count ? log[0].count : log[1].count, at = 0;
        while (at < n && !memcmp(&log[0].value[at], &log[1].value[at], sizeof(double))) at++;
        unlike = !log[0].ok || !log[1].ok || at < n || log[0].count != log[1].count;
        if (!n && !unlike) unlike = -1;
        if (unlike == 1)
            printf("[FAIL] shortcut %-40.40s number %u of %u is %.17g, and %.17g with every part asked (%u numbers)\n", name,
                   (unsigned)at, (unsigned)log[0].count, at < n ? log[0].value[at] : NAN, at < n ? log[1].value[at] : NAN,
                   (unsigned)log[1].count);
        *held += n;
    }
    for (int k = 0; k < 2; k++) {
        free(log[k].value);
        circuit_free(way[k]);
    }
    return unlike;
}

static int shortcut_test(const char *only) {
    int pairs = 0, unlike = 0, idle = 0;
    size_t held = 0;
    char err[600];
    for (int t = CIRCUIT_NONE + 1; t < CIRCUIT_TYPE_COUNT; t++) {
        const CircuitTemplateInfo *info = circuit_template_get_info((CircuitTemplateType)t);
        if (!info || shard_skip(t) || (only && _stricmp(only, info->name))) continue;
        Circuit *way[2];
        for (int k = 0; k < 2; k++) {
            way[k] = circuit_create();
            if (way[k] && circuit_place_template(way[k], (CircuitTemplateType)t, 0, 0) <= 0) {
                circuit_free(way[k]);
                way[k] = NULL;
            }
        }
        int got = shortcut_pair(way, 0, info->name, &held);
        pairs++;
        unlike += got == 1;
        idle += got < 0;
    }
    int decks = (int)(sizeof SLOPE_DECKS / sizeof *SLOPE_DECKS), lines = (int)(sizeof NET_PARTS / sizeof *NET_PARTS);
    for (int k = 0; k < decks + 2 * lines; k++) {
        const int line = (k - decks) / 2;
        const bool sharp = k >= decks && (k - decks) % 2;
        const char *name = k < decks ? SLOPE_DECKS[k] + 2 : NET_PARTS[line].line;
        char deck[1200], shown[60];
        snprintf(shown, sizeof shown, "%.*s%s", (int)strcspn(name, "\n"), name, sharp ? ", pulses" : "");
        if (shard_skip(k) || (only && _stricmp(only, shown))) continue;
        if (k >= decks) net_part_bench(line, sharp, deck, sizeof deck);
        Circuit *way[2];
        for (int w = 0; w < 2; w++) {
            way[w] = circuit_create();
            if (way[w] && netlist_build(way[w], k < decks ? SLOPE_DECKS[k] : deck, err, sizeof err) < 1) {
                circuit_free(way[w]);
                way[w] = NULL;
            }
        }
        int got = shortcut_pair(way, k < decks ? 10e-6 : sharp ? 500e-6 : 100e-6, shown, &held);
        pairs++;
        unlike += got == 1;
        idle += got < 0;
    }
    printf("shortcut-test: %d circuits run both ways, %.3g numbers held against each other, %d circuits unlike, %d that did not run\n",
           pairs, (double)held, unlike, idle);
    return (unlike || idle || !pairs) ? 1 : 0;
}
