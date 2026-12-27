/* ---------------------------------------------------------------------------------------
 * --slope-test: the slopes that a part gives the solver are the slopes of its own currents.
 *
 * Newton's method asks each part for its current and for how that current moves with each voltage. An answer that has
 * converged does not show a wrong slope: it only took longer to find. The small-signal analysis is made of the slopes
 * alone, so there the same mistake is a wrong gain. A PNP whose base resistance falls with its current had half the
 * gain it should have, and nothing said so.
 *
 * So each part is asked twice for its current, a microvolt apart on either side of a point, and the difference is held
 * against the slope it gave there. That is done for every part of every built-in circuit, for every line of the table
 * above and for some cards with everything on them, at the operating point and under way, and at points around both.
 * Where the two sides disagree the current has a corner and no slope, and the point is passed over. An op-amp is asked
 * only where it has settled: which limit it is at is a choice made on the way there. A bipolar transistor is not asked
 * past 1 V on a junction, where its current is cut off and goes on as a straight line. One slope is left out on purpose:
 * the gate charge of a MOSFET without a card is averaged over the step, and how that average moves is not given to the
 * solver. Giving it saved no round in any of the 36 built-in circuits with such a part.
 * ------------------------------------------------------------------------------------- */

static const char *const SLOPE_DECKS[] = {
    "* bipolar cards\n"
    ".model QN NPN(IS=1f BF=150 BR=3 NF=1.02 NR=1.03 VAF=60 VAR=12 IKF=20m IKR=5m ISE=5f NE=1.6 ISC=8f NC=1.8 RB=200 RBM=20 "
    "IRB=80u RC=2 RE=.5 CJE=8p CJC=5p CJS=2p TF=.4n XTF=3 VTF=4 ITF=30m TR=30n)\n"
    ".model QP PNP(IS=1f BF=150 BR=3 NF=1.02 NR=1.03 VAF=60 VAR=12 IKF=20m IKR=5m ISE=5f NE=1.6 ISC=8f NC=1.8 RB=200 RBM=20 "
    "IRB=80u RC=2 RE=.5 CJE=8p CJC=5p CJS=2p TF=.4n XTF=3 VTF=4 ITF=30m TR=30n)\n"
    ".model QM NPN(IS=1f BF=150 RB=200 RBM=20 IKF=20m VAF=60)\n"
    ".model QO PNP(IS=1f BF=150 RB=200 RBM=20 IKF=20m VAF=60)\n"
    "VP p 0 5\nVM m 0 -5\nVB b 0 SIN(0 1 100k)\n"
    "Q1 c1 b e1 QN\nR1 p c1 1k\nR2 e1 m 4k\nQ2 c2 b e2 QP\nR3 m c2 1k\nR4 e2 p 4k\n"
    "Q3 c3 b e3 QM\nR5 p c3 1k\nR6 e3 m 4k\nQ4 c4 b e4 QO\nR7 m c4 1k\nR8 e4 p 4k\n.end\n",
    "* MOSFET cards\n"
    ".model N1 NMOS(LEVEL=1 VTO=.7 KP=100u GAMMA=.5 PHI=.6 LAMBDA=.02 TOX=20n CGSO=.3n CGDO=.3n CGBO=.2n CBD=20f CBS=20f IS=1e-15)\n"
    ".model P1 PMOS(LEVEL=1 VTO=-.7 KP=50u GAMMA=.5 PHI=.6 LAMBDA=.02 TOX=20n CGSO=.3n CGDO=.3n CGBO=.2n CBD=20f CBS=20f IS=1e-15)\n"
    ".model N3 NMOS(LEVEL=3 VTO=.7 KP=100u UO=600 TOX=20n VMAX=1e5 THETA=.1 GAMMA=0 PHI=.6)\n"
    ".model P3 PMOS(LEVEL=3 VTO=-.7 KP=50u UO=300 TOX=20n VMAX=1e5 THETA=.1 GAMMA=.4 PHI=.65 NSUB=1e15 KAPPA=.3 ETA=.1 DELTA=.5 XJ=.2u)\n"
    "VP p 0 5\nVG g 0 SIN(2.5 2.5 100k)\n"
    "M1 d1 g 0 0 N1 W=20u L=2u\nR1 p d1 5k\nM2 d2 g p p P1 W=20u L=2u\nR2 d2 0 5k\n"
    "M3 d3 g 0 0 N3 W=20u L=2u\nR3 p d3 5k\nM4 d4 g p p P3 W=20u L=2u\nR4 d4 0 5k\n.end\n",
    "* diode and JFET cards\n"
    ".model DX D(IS=1n N=1.7 RS=.5 CJO=20p VJ=.7 M=.4 TT=20n BV=6 IBV=1m NBV=1.5 IKF=50m ISR=1n NR=2)\n"
    ".model JN NJF(VTO=-2 BETA=1m LAMBDA=.02 RD=10 RS=10 CGS=5p CGD=3p IS=1f)\n"
    ".model JP PJF(VTO=-2 BETA=1m LAMBDA=.02 RD=10 RS=10 CGS=5p CGD=3p IS=1f)\n"
    "VP p 0 9\nVS s 0 SIN(0 9 100k)\nR1 s a 100\nD1 a 0 DX\n"
    "J1 d1 g 0 JN\nR2 p d1 2k\nR3 s g 100k\nJ2 d2 h p JP\nR4 d2 0 2k\nR5 s h 100k\n.end\n",
    "* op-amps at their limits\n"
    "V1 a 0 SIN(3 .5 100k)\nV2 b 0 SIN(-3 .5 100k)\nV3 c 0 SIN(.1 .2 100k)\n"
    "X1 a f1 o1 OPAMP\nR1 o1 f1 9k\nR2 f1 0 1k\nX2 b f2 o2 REAL_OPAMP\nR3 o2 f2 9k\nR4 f2 0 1k\n"
    "X3 a f3 o3 LM741\nR5 o3 f3 9k\nR6 f3 0 1k\nX4 b f4 o4 LM741\nR7 o4 f4 9k\nR8 f4 0 1k\n"
    "X5 a f5 o5 LM358\nR9 o5 f5 9k\nR10 f5 0 1k\nX6 c f6 o6 LM358\nR11 o6 f6 9k\nR12 f6 0 1k\n.end\n",
    "* bipolar avalanche and Schottky breakdown\n"
    "I1 0 c1 DC 1m\nQ1 c1 b1 0 2N3904\nR1 b1 0 100MEG\n"
    "I2 0 c2 DC 1m\nQ2 c2 b2 0 2N3904\nR2 b2 0 1k\n"
    "I3 0 c3 DC 20u\nQ3 c3 0 e3 2N3904\nR3 e3 0 100MEG\n"
    "I4 0 e4 DC 100u\nQ4 c4 0 e4 2N3904\nR4 c4 0 100MEG\n"
    "I5 c5 0 DC 1m\nQ5 c5 b5 0 GP_PNP IS 5.02f BF 150 VAF 100 BVEBO 5 BVCBO 60 IBCBO 10u AVN 12.2955\nR5 b5 0 1k\n"
    "I6 0 k6 DC 1m\nD6 0 k6 MBR1060\n"
    "V7 k7 0 DC 61\nR7 k7 a7 0.05\nD7 0 a7 MBR1060\n"
    "V8 c8 0 DC 61\nV9 b8 0 DC 0.85\nQ8 c8 b8 0 2N3904\n.end\n",
};

typedef struct { int asked, corners, wrong; double worst, stamp, slope; char where[120]; } SlopeCount;
static const char *g_slope_list;        /* the kind of part to list every wrong slope of */

typedef struct { Matrix *a; Vector *b, *x; Simulation *sim; Component *part; const int *rows; int n, pins; double dt, time; } SlopeAt;

/* The current into the part at each of its rows, and the largest term in each, which bounds how well it is known */
static void slope_currents(SlopeAt *at, double *amps, double *size) {
    int all = at->sim->solution_size;
    for (int k = 0; k < at->n; k++) {
        for (int c = 0; c < all; c++) matrix_set(at->a, at->rows[k], c, 0);
        vector_set(at->b, at->rows[k], 0);
    }
    double be = at->part->bjt_vbe_lin, bc = at->part->bjt_vbc_lin, fe = at->part->driver_be_lin, fc = at->part->driver_bc_lin;
    g_stamp_read_only = true;
    component_stamp(at->part, at->a, at->b, at->sim->circuit->node_map, at->sim->circuit->num_matrix_nodes, at->time, at->x, at->dt);
    g_stamp_read_only = false;
    at->part->bjt_vbe_lin = be; at->part->bjt_vbc_lin = bc; at->part->driver_be_lin = fe; at->part->driver_bc_lin = fc;
    for (int k = 0; k < at->n; k++) {
        double sum = -vector_get(at->b, at->rows[k]);
        size[k] = fabs(sum);
        for (int c = 0; c < all; c++) {
            double g = matrix_get(at->a, at->rows[k], c), term = g == 0 ? 0 : g * vector_get(at->x, c);
            sum += term;
            size[k] = fmax(size[k], fabs(term));
        }
        amps[k] = sum;
    }
}

enum { SLOPE_ROWS = MAX_TERMINALS + 24 };

/* A transistor takes its voltages in bounded steps from the round before. An answer is taken when they have arrived,
   so they are brought to the point first. */
static void slope_arrive(SlopeAt *at) {
    Component *p = at->part;
    if (!component_is_bipolar(p->type) && p->type != COMP_NMOS && p->type != COMP_PMOS && p->type != COMP_MOS_BSIM3) return;
    for (int round = 0; round < 400; round++) {
        g_junction_limited = false;
        component_stamp(p, at->a, at->b, at->sim->circuit->node_map, at->sim->circuit->num_matrix_nodes, at->time, at->x, at->dt);
        if (!g_junction_limited) break;
    }
    g_junction_limited = false;
}

static void slope_point(SlopeAt *at, SlopeCount *count, const char *where) {
    double here[SLOPE_ROWS], up[SLOPE_ROWS], down[SLOPE_ROWS], size[SLOPE_ROWS], more[SLOPE_ROWS], given[SLOPE_ROWS][SLOPE_ROWS];
    slope_arrive(at);
    const Component *p = at->part;
    if (component_is_bipolar(p->type) && fmax(fmax(p->bjt_vbe_lin, p->bjt_vbc_lin), fmax(p->driver_be_lin, p->driver_bc_lin)) > 1) return;
    Vector *before = g_stamp_prev_step;
    const double dt = at->dt;
    g_stamp_prev_step = NULL;
    at->dt = 1e9;
    slope_currents(at, here, size);
    g_stamp_prev_step = before;
    at->dt = dt;
    int real = component_is_bipolar(at->part->type) ? at->n : at->pins;         /* its own nodes are nets like any other */
    for (int r = 0; r < real; r++) if (!(fabs(here[r]) < 20)) return;           /* no part here is made for that */
    slope_currents(at, here, size);
    for (int r = 0; r < at->n; r++) {
        if (!isfinite(here[r])) return;
        for (int c = 0; c < at->n; c++) given[r][c] = matrix_get(at->a, at->rows[r], at->rows[c]);
    }
    for (int c = 0; c < at->n; c++) {
        double x = vector_get(at->x, at->rows[c]), h = 1e-6 * fmax(1, fabs(x));
        vector_set(at->x, at->rows[c], x + h);
        slope_currents(at, up, more);
        vector_set(at->x, at->rows[c], x - h);
        slope_currents(at, down, more);
        vector_set(at->x, at->rows[c], x);
        for (int r = 0; r < at->n; r++) {
            double slope = (up[r] - down[r]) / (2 * h), left = (here[r] - down[r]) / h, right = (up[r] - here[r]) / h;
            double most = fmax(fabs(slope), fabs(given[r][c])), unsure = 1e-9 + 2e-15 * fmax(size[r], more[r]) / h;
            count->asked++;
            if (fabs(right - left) > .01 * most + 4 * unsure) { count->corners++; continue; }
            double off = fabs(given[r][c] - slope);
            if (isfinite(slope) && off <= 2e-3 * most + unsure) continue;
            count->wrong++;
            if (g_slope_list && !_stricmp(g_slope_list, component_type_key(at->part->type))) {
                printf("%s, %s: %d by %d is %.5g, moves by %.5g; at", where, at->part->label, r + 1, c + 1, given[r][c], slope);
                for (int k = 0; k < at->n; k++) printf(" %.5g", vector_get(at->x, at->rows[k]));
                printf("\n");
            }
            if (off / most <= count->worst) continue;
            count->worst = off / most;
            count->stamp = given[r][c];
            count->slope = slope;
            snprintf(count->where, sizeof count->where, "%s, %s %d by %d", where, at->part->label, r + 1, c + 1);
        }
    }
}

/* Every part of a solved circuit, at the point it is at and at some around it */
static void slope_circuit(Simulation *sim, SlopeCount *count, const char *name, Vector *before, unsigned *seed) {
    Circuit *c = sim->circuit;
    int all = sim->solution_size;
    SlopeAt at = {matrix_create(all, all), vector_create(all), vector_create(all), sim};
    at.dt = before ? (sim->last_step_dt > 0 ? sim->last_step_dt : sim->time_step) : 1e9;
    at.time = before ? sim->time : 0;
    g_stamp_prev_step = before;
    for (int i = 0; i < sim->num_parts && at.a && at.b && at.x; i++) {
        Component *p = at.part = sim->parts[i].part;
        int rows[SLOPE_ROWS], n = 0, pins;
        if (p->type == COMP_GROUND || p->type == COMP_TEXT || p->type == COMP_LABEL || p->type == COMP_PIN) continue;
        bool skip_meyer = before && (p->type == COMP_NMOS || p->type == COMP_PMOS) && !p->props.mosfet.ideal &&
                          !p->props.mosfet.depletes && !p->props.mosfet.fixed_gate_caps && !p->props.mosfet.external_gate_caps;
        for (int t = 0; t < p->num_terminals; t++) {
            int row = p->node_ids[t] >= 0 && p->node_ids[t] < MAX_NODES ? c->node_map[p->node_ids[t]] - 1 : -1;
            bool twice = row < 0;
            for (int k = 0; k < n; k++) twice = twice || rows[k] == row;
            if (!twice && n < SLOPE_ROWS) rows[n++] = row;
        }
        pins = n;
        for (int k = 0; k < component_aux_count(p) && n < SLOPE_ROWS; k++) rows[n++] = c->num_matrix_nodes + p->voltage_var_idx + k;
        at.rows = rows;
        at.n = n;
        at.pins = pins;
        for (int point = 0; point < (component_is_opamp(p->type) ? 1 : 7); point++) {
            const double far = point == 0 ? 0 : point < 4 ? .3 : 3;
            for (int k = 0; k < all; k++) vector_set(at.x, k, vector_get(sim->solution, k));
            for (int k = 0; k < n; k++) {
                *seed = *seed * 1103515245u + 12345u;
                double any = ((*seed >> 8) & 0xffff) / 32768.0 - 1, x = vector_get(at.x, rows[k]);
                vector_set(at.x, rows[k], k < pins ? x + far * any : x * (1 + .3 * far * any));
            }
            char where[80];
            snprintf(where, sizeof where, "%.50s, %s%s", name, before ? "under way" : "at rest", point ? ", nearby" : "");
            Component kept = *p;
            if (skip_meyer) p->props.mosfet.external_gate_caps = true;
            slope_point(&at, &count[p->type], where);
            *p = kept;
        }
    }
    g_stamp_prev_step = NULL;
    matrix_free(at.a);
    vector_free(at.b);
    vector_free(at.x);
}

static bool slope_run(Circuit *c, SlopeCount *count, const char *name, double span) {
    unsigned seed = 7;
    Simulation *sim = simulation_create(c);
    bool ok = sim && simulation_dc_analysis(sim);
    if (ok) {
        slope_circuit(sim, count, name, NULL, &seed);
        if (span > 0) simulation_set_time_step(sim, span / 400);
        else simulation_auto_time_step(sim);
        simulation_start(sim);
        for (int round = 0; round < 3 && ok; round++) {
            for (int s = 0; s < 37 && ok; s++) ok = simulation_step(sim);
            if (ok && sim->prev_step_solution) slope_circuit(sim, count, name, sim->prev_step_solution, &seed);
        }
    }
    if (sim) simulation_free(sim);
    circuit_free(c);
    return ok;
}

/* The k-th line of the table of parts, with each of its nets driven by a source of its own: a sine behind 1 k, or
   pulses with edges of 5 ns behind 50 ohms */
static void net_part_bench(int k, bool sharp, char *deck, size_t size) {
    char row[700];
    size_t n = 0;
    int nets = 0;
    for (const char *s = NET_PARTS[k].line; *s && n + 8 < sizeof row; s++) {
        if (*s != '@') { row[n++] = *s; continue; }
        int net = *++s - '0';
        nets = net > nets ? net : nets;
        n += (size_t)snprintf(row + n, sizeof row - n, "n%d", net);
    }
    row[n] = 0;
    n = (size_t)snprintf(deck, size, "%s %s\n", row, NET_PARTS[k].set);
    for (int net = 1; net <= nets && n < size; net++)
        n += sharp ? (size_t)snprintf(deck + n, size - n, "V9%d a%d 0 PULSE(-3 %d %d.3u 5n 5n %du %du)\nR9%d a%d n%d 50\n", net, net,
                                      9 + 3 * (net % 2), net, 2 + 3 * net, 7 + 6 * net, net, net, net)
                   : (size_t)snprintf(deck + n, size - n, "V9%d a%d 0 SIN(%d 2 %dk)\nR9%d a%d n%d 1k\n", net, net, net % 3, 10 * net, net, net, net);
}

static int slope_test(const char *list) {
    g_slope_list = list;
    static SlopeCount count[COMP_TYPE_COUNT];
    char err[600];
    int circuits = 0, unsolved = 0, wrong = 0, kinds = 0, asked = 0, corners = 0;
    for (int t = CIRCUIT_NONE + 1; t < CIRCUIT_TYPE_COUNT; t++) {
        const CircuitTemplateInfo *info = circuit_template_get_info((CircuitTemplateType)t);
        if (!info || shard_skip(t)) continue;
        Circuit *c = circuit_create();
        if (!c || circuit_place_template(c, (CircuitTemplateType)t, 0, 0) <= 0) { circuit_free(c); continue; }
        circuits++;
        unsolved += !slope_run(c, count, info->name, 0);
    }
    for (size_t k = 0; k < sizeof SLOPE_DECKS / sizeof *SLOPE_DECKS; k++) {
        if (shard_skip((int)k)) continue;
        Circuit *c = circuit_create();
        if (!c || netlist_build(c, SLOPE_DECKS[k], err, sizeof err) < 1) { printf("[FAIL] slope: deck %d is not read: %s\n", (int)k, err); wrong++; circuit_free(c); continue; }
        char name[60];
        snprintf(name, sizeof name, "%.*s", (int)strcspn(SLOPE_DECKS[k] + 2, "\n"), SLOPE_DECKS[k] + 2);
        circuits++;
        unsolved += !slope_run(c, count, name, 10e-6);
    }
    for (int k = 0; k < (int)(sizeof NET_PARTS / sizeof *NET_PARTS); k++) {
        if (shard_skip(k)) continue;
        char deck[1200];
        net_part_bench(k, false, deck, sizeof deck);
        Circuit *c = circuit_create();
        if (!c || netlist_build(c, deck, err, sizeof err) < 1) { printf("[FAIL] slope: %s is not read: %s\n", NET_PARTS[k].line, err); wrong++; circuit_free(c); continue; }
        circuits++;
        unsolved += !slope_run(c, count, NET_PARTS[k].line, 100e-6);
    }
    for (int t = 0; t < COMP_TYPE_COUNT; t++) {
        const SlopeCount *s = &count[t];
        asked += s->asked;
        corners += s->corners;
        kinds += s->asked > 0;
        if (!s->wrong) continue;
        wrong++;
        printf("[FAIL] slope %-18s %d of %d, worst %.3g S for %.3g S: %s\n", component_type_key((ComponentType)t), s->wrong, s->asked,
               s->stamp, s->slope, s->where);
    }
    printf("slope-test: %d circuits (%d stopped early), %d kinds of part, %d slopes, %d at a corner, %d kinds with a wrong one\n",
           circuits, unsolved, kinds, asked, corners, wrong);
    return (wrong || unsolved) ? 1 : 0;
}
