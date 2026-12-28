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
 *
 * What a part adds to the matrix is kept while nothing it goes by has changed, and a large matrix keeps the rows that
 * come out as before. The app keeps nothing for a handful of parts, where it would cost more than it saves. Those
 * circuits are run a third time, and there it is kept all the same (Simulation.keep_small). Three circuits of some 150 unknowns are there for that, with diodes,
 * transistors and formulas in them. In the last a resistor burns out half-way through a burst of samples.
 *
 * And all of them are run with the work shared between three threads (Simulation.cores), however small they are. Which
 * thread comes to a part first is another matter every time, so a mistake there need not show in one run. What only one
 * thread may touch therefore reports it when a share touches it at all, see crew_only_one().
 * ------------------------------------------------------------------------------------- */

enum { WAY_APP, WAY_PLAIN, WAY_KEPT, WAY_SHARED, WAYS };
typedef struct { double *value; size_t count, room; bool ok; unsigned long asked, again, rows; int burnt, hands; } ShortcutLog;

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

static void shortcut_run(Circuit *c, double span, int way, ShortcutLog *log) {
    const bool plain = way == WAY_PLAIN;
    Simulation *sim = simulation_create(c);
    const unsigned long long rows = matrix_rows_kept();
    log->ok = sim != NULL;
    if (sim) {
        sim->no_shortcuts = plain;
        sim->keep_small = way == WAY_KEPT || way == WAY_SHARED;
        sim->share_small = way == WAY_SHARED;
        sim->cores = way == WAY_SHARED ? 3 : 1;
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
    if (sim) {
        log->asked = sim->stamps_asked;
        log->again = sim->stamps_again;
        log->hands = sim->hands;
        const Matrix *m = sim->last_matrix;         /* and its places, in the order in which they were given out */
        for (int k = 0; m && m->used && k < m->uses; k++) shortcut_note(log, m->used[k]);
        log->rows = (unsigned long)(matrix_rows_kept() - rows);
        for (int k = 0; k < c->num_components; k++) log->burnt += c->components[k]->thermal.failed;
        simulation_free(sim);
    }
}

/* 24 cells of a net that a resistor and a capacitor slow down, a diode that charges a capacitor from it, a formula of
   the two, and a transistor that formula drives. Beside them a diode right across a source: its voltage is what the
   source says from the second round on, while its current is still being limited and has to be asked for again. And a
   formula whose value is beyond all numbers for the first 20 us: only then does it go by its input, and needs a place in
   the matrix that nobody has given out yet. The last kind divides by nought there instead, which is a division by 1e-30:
   numbers so far apart show in the last digit which order a circuit was solved in. A timer, which stays with the first
   thread, and two formulas, one before it and one after it, need new places in the same round: when the timer's supply
   comes up. They get them in the order of the deck, whoever is done first. */
enum { LARGE_SINE, LARGE_PULSES, LARGE_BURNS, LARGE_KINDS, LARGE_JUMPS = LARGE_KINDS };
static void shortcut_large(int kind, char *text, size_t room) {
    int n = snprintf(text, room, "* %s\n.model DX D(IS=1n RS=2 N=1.8 CJO=4p TT=5n)\n.model QX NPN(IS=1f BF=150 CJE=8p CJC=5p TF=.4n)\n"
                     ".model MX NMOS(VTO=.6 KP=2m)\n.model DJ D(IS=1n N=1.8)\nVdd vdd 0 5\nBj j 0 V=if(sin(4e5*time)>.1,1,-1)\nDj j 0 DJ\n"
                     "Bq q 0 V=V(n3)%s\nRq q 0 1k\n"
                     "Bs vs 0 V=5*(time>5u)\nB1t t1 0 V=V(n2)*(1+1e300*(V(vs)<.5))**2\nR1t t1 0 1k\n"
                     "Xt vs 0 n4 n4 to TIMER_555\nRt to 0 1k\nB2t t2 0 V=V(n5)*(1+1e300*(V(vs)<.5))**2\nR2t t2 0 1k\n"
                     "Vin n0 0 %s\n",
                     kind == LARGE_SINE ? "large, sine" : kind == LARGE_PULSES ? "large, pulses" : "large, a resistor burns out",
                     kind == LARGE_JUMPS ? "/(time>20u)" : "*(1+1e300*(time<20u))**2",
                     kind == LARGE_SINE ? "SIN(0 3 50k)" : "PULSE(-1 3 2u 10n 10n 6u 15u)");
    if (kind == LARGE_BURNS) n += snprintf(text + n, room - n, "Vb hot 0 10k\nRb hot cold 2\nRc cold 0 1\nRd cold n0x 1k\nCd n0x 0 1n\n");
    for (int k = 1; k <= 24 && n < (int)room; k++) {
        n += snprintf(text + n, room - n, "R%dn n%d n%d 200\nC%dn n%d 0 100p\nD%d n%d d%d DX\nC%dd d%d 0 1n\nR%dd d%d 0 20k\n"
                      "B%d e%d 0 V=tanh(V(n%d)-V(d%d))%s\nR%dm vdd m%d 10k\n", k, k - 1, k, k, k, k, k, k, k, k, k, k, k, k, k, k,
                      k % 5 ? "" : "*sin(6e5*time)", k, k);
        n += snprintf(text + n, room - n, k % 2 ? "M%d m%d e%d 0 0 MX\n" : "R%db e%d b%d 10k\nQ%d m%d b%d 0 QX\n", k, k, k, k, k, k);
    }
}

/* 0 alike, 1 not, -1 when there was nothing to run */
static int shortcut_ways(Circuit *way[WAYS], double span, const char *name, size_t *held, ShortcutLog *sum) {
    ShortcutLog log[WAYS] = {{0}};
    const ShortcutLog *plain = &log[WAY_PLAIN];
    int unlike = -1;
    if (way[WAY_APP] && way[WAY_PLAIN] && way[WAY_KEPT] && way[WAY_SHARED]) {
        shortcut_run(way[WAY_PLAIN], span, WAY_PLAIN, &log[WAY_PLAIN]);
        for (int w = WAY_APP; w < WAYS; w++) {
            if (w == WAY_PLAIN || (w == WAY_KEPT && log[WAY_APP].asked)) continue;
            ShortcutLog *this = &log[w];
            shortcut_run(way[w], span, w, this);
            size_t n = this->count < plain->count ? this->count : plain->count, at = 0;
            while (at < n && !memcmp(&this->value[at], &plain->value[at], sizeof(double))) at++;
            bool other = !this->ok || !plain->ok || at < n || this->count != plain->count;
            if (other)
                printf("[FAIL] shortcut %-40.40s number %u of %u is %.17g%s, and %.17g with every part asked (%u numbers)\n", name,
                       (unsigned)at, (unsigned)this->count, at < n ? this->value[at] : NAN,
                       w == WAY_KEPT ? " with all kept" : w == WAY_SHARED ? " with three threads" : "",
                       at < n ? plain->value[at] : NAN, (unsigned)plain->count);
            if (n && (this->hands > 1) != (w == WAY_SHARED)) {
                printf("[FAIL] shortcut %-40.40s was cut into %d shares\n", name, this->hands);
                other = true;
            }
            if (other || n) unlike = unlike == 1 || other;
            *held += n;
            if (w == WAY_SHARED) continue;
            sum->asked += this->asked;
            sum->again += this->again;
            sum->rows += this->rows;
        }
        if (plain->again || plain->rows) {
            printf("[FAIL] shortcut %-40.40s something was kept with every part asked: %lu stamps, %lu rows\n", name, plain->again, plain->rows);
            unlike = 1;
        }
        sum->burnt = log[WAY_APP].burnt;
    }
    for (int w = 0; w < WAYS; w++) {
        free(log[w].value);
        circuit_free(way[w]);
    }
    return unlike;
}

/* The small solver uses its last factors again when it is told that no entry changed, and looks at those it is told of.
   Of a matrix that was emptied and filled in between, or that it has not seen, it is told nothing and has to look at all. */
static int shortcut_small_solver(void) {
    static DenseLU lu;
    Matrix *A = matrix_create(2, 2);
    Vector *b = vector_create(2), *x = vector_create(2);
    const int first = 0;
    int wrong = 0;
    for (int way = 0; A && b && x && way < 6; way++) {
        const double diagonal = way == 5 ? 8 : 1 << way;        /* 1 and 2 emptied, 4 told nothing, 8 told, 16 emptied, 8 told nothing */
        if (way == 3) A->cell[0] = diagonal;
        else {
            matrix_reset(A);
            for (int i = 0; i < 2; i++) matrix_add(A, i, i, diagonal);
        }
        if (way == 2 || way == 5) matrix_refilled(A, NULL, 0);
        if (way == 3) matrix_refilled(A, &first, 1);
        vector_zero(b);
        for (int i = 0; i < 2; i++) vector_add(b, i, 1);
        const double other = way == 3 ? 4 : diagonal;
        if (linear_solve_cached(A, b, x, &lu) && x->data[0] == 1 / diagonal && x->data[1] == 1 / other) continue;
        printf("[FAIL] shortcut the small solver, matrix %d: %g and %g instead of %g and %g\n", way, x->data[0], x->data[1],
               1 / diagonal, 1 / other);
        wrong++;
    }
    if (!A || !b || !x) wrong++;
    matrix_free(A);
    vector_free(b);
    vector_free(x);
    return wrong;
}

/* The store of formulas is emptied when it is half full. With 2100 different ones that happens in every round, and a part
   may find that its formula is gone. Then it has to be put back, which only one thread may do. Whoever looks where the
   formula was before finds nothing there, or another one: this circuit was once taken for 430 that have nothing to do
   with each other. */
static int shortcut_many_formulas(void) {
    enum { FORMULAS = 2100, SAMPLES = 4 };
    static const char *const NAMES[] = {"with every part asked", "with one thread", "with three threads"};
    const size_t room = 64 * FORMULAS;
    char *deck = malloc(room), err[600] = "";
    double *first = NULL;
    int size = 0, wrong = 0;
    for (int way = 0; deck && way < 3; way++) {
        int n = snprintf(deck, room, "* many\nV1 a 0 SIN(0 1 50k)\nR1 a b 1k\nC1 b 0 1n\n");
        for (int k = 1; k <= FORMULAS; k++) n += snprintf(deck + n, room - n, "B%d f%d 0 V=%d*V(b)+time\n", k, k, k);
        Circuit *c = circuit_create();
        Simulation *sim = c && netlist_build(c, deck, err, sizeof err) > 0 ? simulation_create(c) : NULL;
        if (sim) sim->no_shortcuts = !way, sim->cores = way == 2 ? 3 : 1;
        bool ok = sim && simulation_dc_analysis(sim);
        if (ok) simulation_set_time_step(sim, 1e-7), simulation_start(sim);
        for (int s = 0; ok && s < SAMPLES; s++) ok = simulation_step(sim);
        int at = 0;
        if (ok && !way) {
            size = sim->solution_size;
            first = malloc((size_t)size * sizeof *first);
            if (first) memcpy(first, sim->solution->data, (size_t)size * sizeof *first);
        }
        ok = ok && first && sim->solution_size == size && (sim->hands > 1) == (way == 2);
        while (ok && at < size && !memcmp(&first[at], &sim->solution->data[at], sizeof *first)) at++;
        if (!ok || at < size) {
            printf("[FAIL] shortcut %d formulas %s: ", FORMULAS, NAMES[way]);
            if (ok) printf("unknown %d of %d is %.17g instead of %.17g\n", at, size, sim->solution->data[at], first[at]);
            else printf("%d unknowns, %d shares  %s\n", sim ? sim->solution_size : 0, sim ? sim->hands : 0, err);
            wrong++;
        }
        simulation_free(sim);
        circuit_free(c);
    }
    free(first);
    free(deck);
    return wrong;
}

/* What a circuit gives, and how many places its matrix has, does not hang on what ran before it: the circuit itself, which
   ends with the order that served its last steps, or one with as many unknowns and other connections. The formula goes by
   a division that jumps, so the best order changes on the way and the last digit shows which one was used. */
static int shortcut_history(void) {
    enum { SAMPLES = 100, RUNS = 4 };
    ShortcutLog log[2] = {{0}};
    int places = 0, wrong = 0, size = 0;
    for (int run = 0; run < RUNS; run++) {
        const bool other = run == 2;
        log[1].count = 0;
        log[0].ok = log[1].ok = true;
        char deck[24000], err[600] = "";
        if (!other) {
            shortcut_large(LARGE_JUMPS, deck, sizeof deck);
        } else {
            int n = snprintf(deck, sizeof deck, "* star\nV1 n0 0 SIN(0 1 50k)\n");
            for (int k = 1; k <= size - 2; k++)
                n += snprintf(deck + n, sizeof deck - n, "R%d n%d n0 %d\nC%d n%d 0 1n\nRX%d n%d n%d 10k\n", k, k, 100 + k, k, k, k, k,
                              k > 7 ? k - 7 : k + 7);
        }
        Circuit *c = circuit_create();
        Simulation *sim = c && netlist_build(c, deck, err, sizeof err) > 0 ? simulation_create(c) : NULL;
        bool ok = sim && simulation_dc_analysis(sim);
        if (ok) simulation_set_time_step(sim, 2.5e-7), simulation_start(sim);
        if (!run) size = ok ? sim->solution_size : 0;
        ok = ok && sim->solution_size == size;
        for (int s = 0; ok && s < SAMPLES; s++) {
            ok = simulation_step(sim);
            for (int k = 0; k < sim->solution_size && !other; k++) shortcut_note(&log[run > 0], sim->solution->data[k]);
        }
        const int now = ok && sim->last_matrix ? matrix_entries(sim->last_matrix) : 0;
        if (!run) places = now;
        size_t at = 0;
        while (run && !other && at < log[0].count && at < log[1].count && !memcmp(&log[0].value[at], &log[1].value[at], sizeof(double))) at++;
        ok = ok && now && log[0].ok && log[1].ok && log[0].count;
        if (!ok || (run && !other && (now != places || at < log[0].count || log[0].count != log[1].count))) {
            printf("[FAIL] shortcut the same circuit after %s: %d places in its matrix instead of %d, number %u of %u is another  %s\n",
                   run == 1 ? "itself" : "another", now, places, (unsigned)at, (unsigned)log[0].count, err);
            wrong++;
        }
        simulation_free(sim);
        circuit_free(c);
    }
    free(log[0].value);
    free(log[1].value);
    return wrong;
}

static int shortcut_test(const char *only) {
    int pairs = 0, unlike = 0, idle = 0;
    size_t held = 0;
    char err[600];
    ShortcutLog sum = {0};
    for (int t = CIRCUIT_NONE + 1; t < CIRCUIT_TYPE_COUNT; t++) {
        const CircuitTemplateInfo *info = circuit_template_get_info((CircuitTemplateType)t);
        if (!info || shard_skip(t) || (only && _stricmp(only, info->name))) continue;
        Circuit *way[WAYS];
        for (int k = 0; k < WAYS; k++) {
            way[k] = circuit_create();
            if (way[k] && circuit_place_template(way[k], (CircuitTemplateType)t, 0, 0) <= 0) {
                circuit_free(way[k]);
                way[k] = NULL;
            }
        }
        int got = shortcut_ways(way, 0, info->name, &held, &sum);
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
        Circuit *way[WAYS];
        for (int w = 0; w < WAYS; w++) {
            way[w] = circuit_create();
            if (way[w] && netlist_build(way[w], k < decks ? SLOPE_DECKS[k] : deck, err, sizeof err) < 1) {
                circuit_free(way[w]);
                way[w] = NULL;
            }
        }
        int got = shortcut_ways(way, k < decks ? 10e-6 : sharp ? 500e-6 : 100e-6, shown, &held, &sum);
        pairs++;
        unlike += got == 1;
        idle += got < 0;
    }
    for (int kind = 0; kind < LARGE_KINDS; kind++) {
        static char deck[12000];
        shortcut_large(kind, deck, sizeof deck);
        char shown[60];
        snprintf(shown, sizeof shown, "%.*s", (int)strcspn(deck + 2, "\n"), deck + 2);
        if (shard_skip(kind) || (only && _stricmp(only, shown))) continue;
        Circuit *way[WAYS];
        bool whole = true;
        for (int w = 0; w < WAYS; w++) {
            way[w] = circuit_create();
            err[0] = 0;
            whole = whole && way[w] && netlist_build(way[w], deck, err, sizeof err) > 0 && !strstr(err, "skipped");
            for (int i = 0; kind == LARGE_BURNS && way[w] && i < way[w]->num_components; i++)      /* no netlist rates one */
                if (!strcmp(way[w]->components[i]->label, "Rb")) way[w]->components[i]->props.resistor.power_rating = .25;
        }
        if (!whole) printf("[FAIL] shortcut %s: %s\n", shown, err);
        const ShortcutLog before = sum;
        int got = shortcut_ways(way, 100e-6, shown, &held, &sum);
        const unsigned long asked = sum.asked - before.asked, again = sum.again - before.again, rows = sum.rows - before.rows;
        /* Half of the parts are resistors, and half of the rows are no transistor's. */
        bool kept = 2 * again > asked && rows > 0, burnt = (kind == LARGE_BURNS) == (sum.burnt > 0);
        if (!kept || !burnt)
            printf("[FAIL] shortcut %s: %lu of %lu stamps were added again and %lu rows kept, %d parts burnt out\n", shown, again, asked,
                   rows, sum.burnt);
        pairs++;
        unlike += got == 1 || !whole || !kept || !burnt;
        idle += got < 0;
    }
    if (!only && !shard_skip(0)) unlike += shortcut_small_solver();
    if (!only && !shard_skip(1)) unlike += shortcut_many_formulas();
    if (!only && !shard_skip(2)) unlike += shortcut_history();
    const char *what = NULL;
    const int mistakes = crew_mistakes(&what);
    if (mistakes) printf("[FAIL] shortcut %s was touched %d times by threads that share the work\n", what, mistakes);
    unlike += mistakes > 0;
    printf("shortcut-test: %d circuits run every way, %.3g numbers held against each other, %d circuits unlike, %d that did not run; "
           "%lu of %lu stamps added again, %lu rows kept\n", pairs, (double)held, unlike, idle, sum.again, sum.asked, sum.rows);
    return (unlike || idle || !pairs) ? 1 : 0;
}
