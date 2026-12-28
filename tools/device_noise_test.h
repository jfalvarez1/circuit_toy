/* The noise that the parts of a circuit make, see small_signal_noise. Part of --noise-test. */
#define NOISE_K 1.380649e-23
#define NOISE_Q 1.602176634e-19
#define NOISE_PI 3.14159265358979323846

typedef struct { double volts, ohms, level; } NoiseSeen;

/* Volts per root hertz at a node, the resistance seen there and its steady voltage. False with the reason in `why`. */
static bool noise_seen(Circuit *c, int node, double hz, NoiseSeen *at, char *why, size_t room) {
    small_signal_drop_starts(c);
    Simulation *sim = simulation_create(c);
    bool ok = sim && simulation_dc_analysis(sim) && sim->dc_converged;
    if (!ok) snprintf(why, room, "no steady state");
    const int row = ok ? c->node_map[node] - 1 : -1;
    if (row >= 0) {
        at->level = vector_get(sim->solution, row);
        at->volts = small_signal_noise(sim, hz, row, &at->ohms, why, room);
        ok = isfinite(at->volts);
    } else *at = (NoiseSeen){0};
    if (sim) simulation_free(sim);
    return ok;
}

/* These put out more power than goes into their pins, or carry it one way only, so nothing holds them to a balance. A Noise
   Source is there to be louder than heat, and noise_in_all has its level. */
static bool noise_gives_power(ComponentType t) {
    switch (t) {
        case COMP_VCVS: case COMP_VCCS: case COMP_CCVS: case COMP_CCCS: case COMP_EXPR_SOURCE: case COMP_EXPR_CURRENT:
        case COMP_OPAMP: case COMP_OPAMP_FLIPPED: case COMP_OPAMP_REAL: case COMP_OTA: case COMP_CCII_PLUS: case COMP_CCII_MINUS:
        case COMP_LM317: case COMP_7805: case COMP_TL431: case COMP_ANTENNA_TX: case COMP_ANTENNA_RX:
        case COMP_NOISE_SOURCE: return true;
        default: return t == COMP_VA;                                                           /* empty without its module */
    }
}

/* Where nothing is powered, the noise at any point is that of the resistance seen there, 4 k T Re Z, whatever the parts are
   (Nyquist, 1928). Every kind of part with a small-signal model is held to it between equal loads, at each of its pins. Too
   little noise from a part shows, and so does too much. */
static int noise_parts_at_rest(int *checks) {
    static const double load[] = {1, 1e3, 1e6, 1e9}, hertz[] = {1, 1e3, 1e6};
    const EnvironmentState room = g_environment;
    int fails = 0, known = 0;
    double most = 0;
    g_environment.light_level = 0;              /* light is power */
    for (int t = COMP_NONE + 1; t < COMP_TYPE_COUNT; t++) {
        Component *probe = component_create((ComponentType)t, 0, 0);
        const int pins = probe ? probe->num_terminals : 0;
        const bool skip = !probe || !small_signal_knows(probe) || noise_gives_power((ComponentType)t) || !pins || pins > MAX_PROBES;
        component_free(probe);
        if (skip) continue;
        double worst = 0, bad[4] = {0};
        char why[160] = "";
        bool ran = true;
        for (int k = 0; ran && k < 4 * 3 * pins; k++) {
            const double ohms = load[k % 4], hz = hertz[k / 4 % 3];
            const int pin = k / 12;
            g_environment.temperature = k % 2 ? 25 : 90;
            Circuit *c = circuit_create();
            Component *p = component_create((ComponentType)t, 0, 0), *ground = component_create(COMP_GROUND, 0, 900);
            circuit_add_component(c, p);
            circuit_add_component(c, ground);
            const int zero = ground->node_ids[0] = circuit_create_node(c, 0, 900);
            for (int j = 0; j < pins; j++) {
                Component *r = component_create(COMP_RESISTOR, 200.0f * (j + 1), 450);
                circuit_add_component(c, r);
                r->props.resistor.resistance = ohms;
                r->node_ids[0] = p->node_ids[j] = circuit_create_node(c, 200.0f * (j + 1), 300);
                r->node_ids[1] = zero;
            }
            NoiseSeen at = {0};
            ran = noise_seen(c, p->node_ids[pin], hz, &at, why, sizeof why);
            const double law = 4 * NOISE_K * (g_environment.temperature + 273.15);
            const double off = fabs(at.volts * at.volts / law - at.ohms) / fmax(fabs(at.ohms), 1e-9 * ohms);
            if (off > worst) worst = off, bad[0] = pin, bad[1] = ohms, bad[2] = hz, bad[3] = at.volts * at.volts / law / at.ohms;
            circuit_free(c);
        }
        ++*checks;
        known++;
        most = fmax(most, worst);
        if (ran && worst < 1e-5) continue;      /* 1 G ohm beside joined pins leaves no more digits */
        fails++;
        if (!ran) printf("FAIL noise at rest, %s: %s\n", component_get_info((ComponentType)t)->name, why);
        else printf("FAIL noise at rest, %s: pin %g with %g ohm at %g Hz has %.6g of the noise power of the resistance there\n",
                    component_get_info((ComponentType)t)->name, bad[0], bad[1], bad[2], bad[3]);
    }
    g_environment = room;
    printf("%s noise at rest: %d kinds of part, %d wrong, the others within %.2g of 4 k T Re Z\n", fails ? "FAIL" : " OK ", known, fails,
           fails ? 0 : most);
    return fails;
}

/* A channel that a gate holds open and that carries no current is a resistor, and still at rest. */
static int noise_channels_at_rest(int *checks) {
    static const char *const deck[][2] = {
        {"a JFET", "J1 d 0 0 NJF IDSS=10m VP=-2 LAMBDA=.02\nR1 d 0 1k\n"},
        {"a P-channel JFET", "J1 d 0 0 PJF IDSS=10m VP=2 LAMBDA=.02\nR1 d 0 1k\n"},
        {"a MOSFET", "V1 g 0 3\nM1 d g 0 NMOS W 10u L 1u KP 100u VTH 1 LAMBDA .02\nR1 d 0 1k\n"},
        {"a P-channel MOSFET", "V1 g 0 -3\nM1 d g 0 PMOS W 10u L 1u KP 100u VTH -1 LAMBDA .02\nR1 d 0 1k\n"},
        {"a power MOSFET with a triode factor", "V1 g 0 4\nM1 d g 0 NMOS W 1u L 1u KP 2 VTH 2 LAMBDA .01 MTRIODE .4 KSUBTHRES .1\nR1 d 0 1\n"},
        {"a MOSFET of level 3", "V1 g 0 3\nM1 d g 0 NMOS W 10u L 1u KP 100u VTH 1 LAMBDA 0 THETA .1 VSATL .5 FBODY .2 SIGMA .05\nR1 d 0 1k\n"},
        {"a named MOSFET", "V1 g 0 10\nM1 d g 0 IRF540N\nR1 d 0 .02\n"},
        {"a BSIM3 transistor", "V1 g 0 2\nM1 d g 0 0 BSIM3N W 10u L 1u M 1\nR1 d 0 1k\n"},
        {"a P-channel BSIM3 transistor", "V1 g 0 -2\nM1 d g 0 0 BSIM3P W 10u L 1u M 2\nR1 d 0 1k\n"},
    };
    int fails = 0;
    for (int i = 0; i < (int)(sizeof deck / sizeof *deck); i++) {
        char why[160] = "";
        Circuit *c = circuit_create();
        NoiseSeen at = {0};
        int net = -1;
        const int placed = netlist_build(c, deck[i][1], why, sizeof why);
        for (int k = 0; placed > 0 && k < c->num_nodes; k++) if (!strcmp(c->nodes[k].name, "d")) net = c->nodes[k].id;
        const bool ran = net >= 0 && !strstr(why, "skipped") && !strstr(why, "not known") && noise_seen(c, net, 1, &at, why, sizeof why);
        const double loads = strstr(deck[i][1], "R1 d 0 1k") ? 1000 : strstr(deck[i][1], ".02\n") ? .02 : 1;
        const double part = at.volts * at.volts / (4 * NOISE_K * (g_environment.temperature + 273.15));
        /* The channel has to be there: it takes a good part of the load's resistance away. */
        const bool ok = ran && at.ohms < .97 * loads && fabs(part / at.ohms - 1) < 1e-5;
        ++*checks;
        fails += !ok;
        printf("%s noise at rest, %s: %.6g ohm there, and the noise of %.6g ohm%s%s\n", ok ? " OK " : "FAIL", deck[i][0], at.ohms, part,
               ran ? "" : ". ", ran ? "" : why);
        circuit_free(c);
    }
    return fails;
}

/* A junction with a current through it: each charge crosses by itself, 2 q I (Schottky, 1918), and near 0 V they cross both
   ways, 2 q I coth(V / 2 VT), which is again the noise of its resistance at 0 V. */
static int noise_junctions(int *checks) {
    static const struct { const char *what; ComponentType type; double amps; } bench[] = {
        {"a diode, forward", COMP_DIODE, 1e-3}, {"a diode at 1 uA", COMP_DIODE, 1e-6}, {"an LED", COMP_LED, 1e-3},
        {"a Schottky diode", COMP_SCHOTTKY, 1e-3}, {"a Schottky diode at 1 nA", COMP_SCHOTTKY, 1e-9},
        {"a Schottky diode in breakdown", COMP_SCHOTTKY, -1e-3},
        {"a Zener diode, forward", COMP_ZENER, 1e-3}, {"a Zener diode in breakdown", COMP_ZENER, -5e-3},
        {"a photodiode in the dark, forward", COMP_PHOTODIODE, 1e-6}, {"a varactor, forward", COMP_VARACTOR, 1e-6},
        {"a tunnel diode below its peak", COMP_TUNNEL_DIODE, 1e-4},
    };
    const EnvironmentState room = g_environment;
    g_environment.light_level = 0;
    int fails = 0;
    for (int i = 0; i < (int)(sizeof bench / sizeof *bench); i++) {
        Circuit *c = circuit_create();
        Component *p = component_create(bench[i].type, 0, 0), *s = component_create(COMP_DC_CURRENT, 200, 0), *ground = component_create(COMP_GROUND, 0, 900);
        circuit_add_component(c, p);
        circuit_add_component(c, s);
        circuit_add_component(c, ground);
        if (p->type == COMP_ZENER) p->props.zener.ideal = false;
        if (p->type == COMP_SCHOTTKY) p->props.schottky.ideal = false, p->props.schottky.bv = 40, p->props.schottky.ibv = 1e-4;
        const int zero = ground->node_ids[0] = circuit_create_node(c, 0, 900), top = circuit_create_node(c, 0, 100);
        p->node_ids[0] = s->node_ids[1] = top;
        p->node_ids[1] = s->node_ids[0] = zero;
        s->props.dc_current.current = bench[i].amps;
        NoiseSeen at = {0};
        char why[160] = "";
        const bool ran = noise_seen(c, top, 1, &at, why, sizeof why);
        const double x = at.level * NOISE_Q / (2 * NOISE_K * (g_environment.temperature + 273.15));
        const double want = sqrt(2 * NOISE_Q * bench[i].amps / tanh(x)) * at.ohms;
        const bool ok = ran && fabs(at.volts / want - 1) < 1e-4;
        ++*checks;
        fails += !ok;
        printf("%s noise of %s, %.4g V: %.6g V/rtHz, by 2 q I it is %.6g%s%s\n", ok ? " OK " : "FAIL", bench[i].what, at.level, at.volts, want,
               ran ? "" : ". ", ran ? "" : why);
        circuit_free(c);
    }
    g_environment = room;
    return fails;
}

/* All the noise on a capacitor is kT/C, whatever the resistance that makes it, and on an inductor's current kT/L. */
static int noise_in_all(int *checks) {
    static const struct { const char *what, *deck; double hz0, hz1, volts2, rms; } bench[] = {
        {"1 kohm and 1 nF", "R1 out 0 1k\nC1 out 0 1n\n", 1, 1e9, 1 / 1e-9},
        {"1 Mohm and 1 nF", "R1 out 0 1meg\nC1 out 0 1n\n", 1e-3, 1e6, 1 / 1e-9},
        {"10 nF that rings with 1 mH", "R1 out a 100\nL1 a 0 1m\nC1 out 0 10n\n", 1, 1e9, 1 / 10e-9},
        {"100 ohm behind 1 uH, across 100 ohm", "R1 out a 100\nL1 a 0 1u\nR2 out 0 100\n", 1, 1e11, 0},
        /* a source of noise: all of it is its RMS, half of that behind a divider, and RMS sqrt(pi/2 fc / B) behind a filter */
        {"a Noise Source of 2 V", "X1 out 0 NOISE_SOURCE AMP=2 BW=1MEG SEED=5\nR1 out 0 1k\n", 1, 1e9, 0, 2},
        {"a Noise Source of 2 V, halved", "X1 a 0 NOISE_SOURCE AMP=2 BW=50k SEED=5\nR1 a out 1k\nR2 out 0 1k\n", .1, 1e8, 0, 1},
        {"a Noise Source of 2 V behind a filter", "X1 a 0 NOISE_SOURCE AMP=2 BW=10MEG SEED=5\nR1 a out 1k\nC1 out 0 1u\n", .01, 1e9, 0,
         2 * .005},                      /* fc = 1 / (2 pi 1 ms), so pi/2 fc / B = 1 / (4 ms 10 MHz) = .005^2 */
    };
    int fails = 0;
    for (int i = 0; i < (int)(sizeof bench / sizeof *bench); i++) {
        char why[160] = "";
        Circuit *c = circuit_create();
        const int placed = netlist_build(c, bench[i].deck, why, sizeof why);
        Simulation *sim = placed > 0 ? simulation_create(c) : NULL;
        int net = -1;
        for (int k = 0; placed > 0 && k < c->num_nodes; k++) if (!strcmp(c->nodes[k].name, "out")) net = c->nodes[k].id;
        const SweepAsk ask = {.start = bench[i].hz0, .stop = bench[i].hz1, .points = 800, .outputs = 1, .node = {net}, .method = SWEEP_NOISE};
        const bool ran = sim && net >= 0 && simulation_freq_sweep(sim, &ask) && sim->freq_response_count == 800;
        const double got = ran ? simulation_noise_total(sim, 0) : 0, kt = NOISE_K * (g_environment.temperature + 273.15);
        /* The last one is 4 k T Re Z, with Z = 100 (100 + s L) / (200 + s L), from 50 ohm up to 100 ohm. */
        const double corner = 200 / (2 * NOISE_PI * 1e-6), span = bench[i].hz1 - bench[i].hz0;
        const double want = bench[i].rms > 0 ? bench[i].rms : sqrt(bench[i].volts2 > 0 ? kt * bench[i].volts2 : 4 * kt * (100 * span - 50 * corner * (atan(bench[i].hz1 / corner) - atan(bench[i].hz0 / corner))));
        const bool ok = ran && fabs(got / want - 1) < 2e-3;
        ++*checks;
        fails += !ok;
        printf("%s all the noise of %s: %.6g V rms, by the formula %.6g%s%s\n", ok ? " OK " : "FAIL", bench[i].what, got, want, ran ? "" : ". ", ran ? "" : sim ? sim->freq_note : why);
        if (sim) simulation_free(sim);
        circuit_free(c);
    }
    return fails;
}

/* A Noise Source stands at its mean while a circuit is at rest, so what is worked out around that does not hang on the seed.
   Here its voltage is in series with a diode, whose current would follow it. */
static int noise_at_rest(int *checks) {
    static const char *deck[] = {"V1 a 0 SIN .65 1m 1k\nX1 b a NOISE_SOURCE AMP=.1 BW=1MEG SEED=%d\nR1 b out 100\nD1 out 0 1N4148\n",
                                 ".subckt hum p m\nX1 p m NOISE_SOURCE AMP=.1 BW=1MEG SEED=%d\n.ends\nV1 a 0 SIN .65 1m 1k\nX2 b a hum\nR1 b out 100\nD1 out 0 1N4148\n"};
    int fails = 0;
    for (int i = 0; i < 2; i++) for (int m = 0; m < SWEEP_METHODS; m++) {
        double got[3] = {NAN, NAN, NAN};
        char why[256] = "";
        for (int k = 0; k < 3; k++) {
            char text[400];
            snprintf(text, sizeof text, deck[i], 7 * k + 1);
            Circuit *c = circuit_create();
            const int placed = netlist_build(c, text, why, sizeof why);
            Simulation *sim = placed > 0 ? simulation_create(c) : NULL;
            int net = -1;
            for (int j = 0; placed > 0 && j < c->num_nodes; j++) if (!strcmp(c->nodes[j].name, "out")) net = c->nodes[j].id;
            const SweepAsk ask = {.start = 1000, .stop = 1e4, .points = 2, .outputs = 1, .node = {net}, .method = (SweepMethod)m};
            if (sim && net >= 0 && simulation_freq_sweep(sim, &ask) && sim->freq_response_count == 2) got[k] = sim->freq_db[0][0];
            else if (sim) snprintf(why, sizeof why, "%s", sim->freq_note);
            if (sim) simulation_free(sim);
            circuit_free(c);
        }
        const bool ok = fabs(got[1] - got[0]) < 1e-6 && fabs(got[2] - got[0]) < 1e-6;
        ++*checks;
        fails += !ok;
        printf("%s %s with a Noise Source%s: %.6f, %.6f and %.6f dB with three seeds%s%s\n", ok ? " OK " : "FAIL",
               m == SWEEP_NOISE ? "the noise" : m == SWEEP_SMALL ? "the response" : "the stepped response", i ? " in a block" : "", got[0], got[1], got[2],
               isfinite(got[0]) ? "" : ". ", isfinite(got[0]) ? "" : why);
    }
    return fails;
}

/* Noise that is left out is said to be. */
static int noise_is_named(int *checks) {
    static const struct { const char *what, *deck, *says; } bench[] = {
        {"an op-amp", "V1 in 0 SIN 0 1 1k\nR1 in n 1k\nR2 n out 10k\nX1 0 n out OPAMP\n", "without the noise of X1"},
        {"a circuit of resistors", "V1 in 0 SIN 0 1 1k\nR1 in out 1k\nR2 out 0 10k\n", ""},
        {"KF on a card that has no use for it", "V1 out 0 10\nV2 g 0 3\nM1 out g 0 X\n.model X VDMOS(VTO=2 KP=2 KF=1e-18)\n", "KF"},
    };
    int fails = 0;
    for (int i = 0; i < (int)(sizeof bench / sizeof *bench); i++) {
        char why[256] = "";
        Circuit *c = circuit_create();
        const int placed = netlist_build(c, bench[i].deck, why, sizeof why);
        Simulation *sim = placed > 0 ? simulation_create(c) : NULL;
        int net = -1;
        for (int k = 0; placed > 0 && k < c->num_nodes; k++) if (!strcmp(c->nodes[k].name, "out")) net = c->nodes[k].id;
        const SweepAsk ask = {.start = 10, .stop = 1e5, .points = 5, .outputs = 1, .node = {net}, .method = SWEEP_NOISE};
        const bool ran = sim && net >= 0 && simulation_freq_sweep(sim, &ask);
        const char *said = !strcmp(bench[i].says, "KF") ? why : sim ? sim->freq_note : "";
        const bool ok = ran && (bench[i].says[0] ? strstr(said, bench[i].says) != NULL : !said[0]);
        ++*checks;
        fails += !ok;
        printf("%s %s: \"%s\"\n", ok ? " OK " : "FAIL", bench[i].what, said);
        if (sim) simulation_free(sim);
        circuit_free(c);
    }
    return fails;
}

/* Circuits whose noise can be written down, at 27 C, or at 25 C for a JFET, whose settings hold there. `power` is in V^2/Hz. */
static int noise_laws(int *checks) {
    const EnvironmentState room = g_environment;
    const double kt4 = 4 * NOISE_K * 300.15, cool4 = 4 * NOISE_K * 298.15, q2 = 2 * NOISE_Q, vt = 8.617333262e-5 * 300.15;
    /* a base at 10 uA, held still by 1 F behind RB = 1k, and a gain of 100 */
    const double rpi = vt / 10e-6, held = rpi / (rpi + 1000), gm = 1e-3 / vt;
    /* a channel of 5 mA/V^2, 2 V open and with 1 V across it, and 100 ohm */
    const double half_open = (5e-3 * (2. / 3) * (4 + 2 + 1) / 3 + 1. / 100) / ((.01 + 5e-3) * (.01 + 5e-3));
    const double cox = 3.9 * 8.8541878128e-12 / 20e-9;
    /* two transistors of 1 mA side by side, each with half of the base current */
    const double pair_flicker = 2 * 1e-15 * pow(10e-6, 1.4) / 10;
    const struct { const char *what, *deck, *net; double hz, power; } law[] = {
        {"a diode that leaks 1 uA", "V1 b 0 5\nR1 b k 100k\nD1 0 k DIODE IS 1u N 1 TNOM 27\n", "k", 10, (q2 * 1e-6 + kt4 / 1e5) * 1e10},
        {"a diode in breakdown", "I1 0 a 1m\nD1 0 a DIODE IS 1e-14 N 1 BV 5 IBV 1u NBV 1 TNOM 27\n", "a", 10, q2 * 1e-3 * vt * vt * 1e6},
        {"flicker noise of a diode", "I1 0 a 1m\nD1 a 0 DIODE IS 1e-14 N 1 TNOM 27 KF 1e-16 AF 1.2\n", "a", 10,
         (q2 * 1e-3 + 1e-16 * pow(1e-3, 1.2) / 10) * vt * vt * 1e6},
        {"a transistor's base and collector current", "V1 v 0 5\nR1 v c 1k\nI1 0 b 10u\nQ1 c b 0 GP_NPN IS 1e-15 BF 100 TNOM 27\n", "c", 10,
         (1e4 * q2 * 10e-6 + q2 * 1e-3 + kt4 / 1000) * 1e6},
        {"flicker noise of a base current", "V1 v 0 5\nR1 v c 1k\nI1 0 b 10u\nQ1 c b 0 GP_NPN IS 1e-15 BF 100 TNOM 27 KF 1e-15 AF 1.1\n", "c", 10,
         (1e4 * (q2 * 10e-6 + 1e-15 * pow(10e-6, 1.1) / 10) + q2 * 1e-3 + kt4 / 1000) * 1e6},
        {"flicker noise of a diode with an area, from a card", "I1 0 a 1m\nD1 a 0 X AREA=3\n.model X D(IS=1e-14 KF=1e-16 AF=1.2)\n", "a", 10,
         (q2 * 1e-3 + 1e-16 * pow(1e-3, 1.2) / 10) * vt * vt * 1e6},
        {"flicker noise of three diodes, from a card", "I1 0 a 3m\nD1 a 0 X M=3\n.model X D(IS=1e-14 KF=1e-16 AF=1.2)\n", "a", 10,
         (q2 * 3e-3 + 3e-16 * pow(1e-3, 1.2) / 10) * vt * vt / 9e-6},
        {"flicker noise of two transistors, from a card", "V1 v 0 5\nR1 v c 1k\nI1 0 b 20u\nQ1 c b 0 X M=2\n.model X NPN(IS=1e-15 BF=100 KF=1e-15 AF=1.4)\n", "c", 10,
         (1e4 * (q2 * 20e-6 + pair_flicker) + q2 * 2e-3 + kt4 / 1000) * 1e6},
        {"flicker noise of a MOSFET, from a card", "V1 v 0 10\nV2 g 0 2\nR1 v d 100\nM1 d g 0 0 X W=1u L=.5u M=2\n.model X NMOS(KP=2.5m VTO=1 TOX=20n KF=1e-25 AF=1.4)\n", "d", 10,
         (kt4 * (2. / 3) * 10e-3 + 1e-25 * 1e-4 / (cox * 1e-12 * pow(10, 1.4)) + kt4 / 100) * 1e4},
        {"a PNP transistor", "V1 0 v 5\nR1 v c 1k\nI1 b 0 10u\nQ1 c b 0 GP_PNP IS 1e-15 BF 100 TNOM 27\n", "c", 10,
         (1e4 * q2 * 10e-6 + q2 * 1e-3 + kt4 / 1000) * 1e6},
        {"a base resistance", "V1 v 0 5\nR1 v c 1k\nI1 0 b 10u\nC1 b 0 1\nQ1 c b 0 GP_NPN IS 1e-15 BF 100 RB 1k TNOM 27\n", "c", 1000,
         ((kt4 * 1000 + q2 * 10e-6 * 1e6) * held * held * gm * gm + q2 * 1e-3 + kt4 / 1000) * 1e6},
        {"a JFET in saturation", "V1 v 0 10\nR1 v d 100\nJ1 d 0 0 NJF IDSS=10m VP=-2 LAMBDA=0\n", "d", 10, (cool4 * (2. / 3) * 10e-3 + cool4 / 100) * 1e4},
        {"flicker noise of a JFET", "V1 v 0 10\nR1 v d 100\nJ1 d 0 0 NJF IDSS=10m VP=-2 LAMBDA=0 KF=1e-18 AF=1\n", "d", 10,
         (cool4 * (2. / 3) * 10e-3 + 1e-18 * 10e-3 / 10 + cool4 / 100) * 1e4},
        {"a JFET that is half open", "V1 v 0 1.75\nR1 v d 100\nJ1 d 0 0 NJF IDSS=10m VP=-2 LAMBDA=0\n", "d", 10, cool4 * half_open},
        {"a MOSFET in saturation", "V1 v 0 10\nV2 g 0 2\nR1 v d 100\nM1 d g 0 NMOS W 1u L 1u KP 10m VTH 1 LAMBDA 0 TNOM 27\n", "d", 10, (kt4 * (2. / 3) * 10e-3 + kt4 / 100) * 1e4},
        {"flicker noise of a MOSFET", "V1 v 0 10\nV2 g 0 2\nR1 v d 100\nM1 d g 0 NMOS W 2u L .5u KP 2.5m VTH 1 LAMBDA 0 TNOM 27 TOX 20n KF 1e-25 AF 1.4\n", "d", 10,
         (kt4 * (2. / 3) * 10e-3 + 1e-25 * 1e-4 / (cox * 1e-12 * pow(10, 1.4)) + kt4 / 100) * 1e4},
        {"a MOSFET that is half open", "V1 v 0 1.75\nV2 g 0 3\nR1 v d 100\nM1 d g 0 NMOS W 1u L 1u KP 5m VTH 1 LAMBDA 0 TNOM 27\n", "d", 10, kt4 * half_open},
    };
    int fails = 0;
    for (int i = 0; i < (int)(sizeof law / sizeof *law); i++) {
        char why[160] = "";
        Circuit *c = circuit_create();
        NoiseSeen at = {0};
        int net = -1;
        g_environment.temperature = strstr(law[i].deck, "NJF") ? 25 : 27;
        const int placed = netlist_build(c, law[i].deck, why, sizeof why);
        for (int k = 0; placed > 0 && k < c->num_nodes; k++) if (!strcmp(c->nodes[k].name, law[i].net)) net = c->nodes[k].id;
        const bool ran = net >= 0 && !strstr(why, "skipped") && noise_seen(c, net, law[i].hz, &at, why, sizeof why);
        const double want = sqrt(law[i].power);
        const bool ok = ran && fabs(at.volts / want - 1) < 1e-4;
        ++*checks;
        fails += !ok;
        printf("%s %s: %.6g V/rtHz at %g Hz, by the formula %.6g%s%s\n", ok ? " OK " : "FAIL", law[i].what, at.volts, law[i].hz, want,
               ran ? "" : ". ", ran ? "" : why);
        circuit_free(c);
    }
    g_environment = room;
    return fails;
}
