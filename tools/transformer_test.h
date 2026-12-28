/* ---------------------------------------------------------------------------------------
 * --transformer-test: a transformer magnetizes, leaks and saturates as measured ones do.
 *
 * What is measured: three 1 kVA, 120 V, 1:1 units (IEEE Trans. Power Delivery 27(4), 2012, doi 10.1109/TPWRD.2012.2208229),
 * each with its open- and short-circuit test and with the first peak when it is switched on at the zero of the mains.
 * Their inductances here are worked out from the volts, amps and watts of those tests at 60 Hz, and the core loss is the
 * open-circuit watts less what the winding itself takes of them. The saturation current puts the knee where the paper's
 * saturated line starts. The rest is from data sheets: three flyback parts of Coilcraft (TA7608-AL, ZD2024-AE and
 * ZC1649-AE), a 120 VA toroid of Talema (0120P2-2-012), and a C10 current transformer whose saturation was timed.
 *
 * Every case runs at three step sizes, because flux is what adds up from step to step.
 * ------------------------------------------------------------------------------------- */

#define XF_PI 3.14159265358979323846

typedef struct {
    Circuit *c;
    Simulation *sim;
    Component *x;
    bool ok;
} Xf;

static Xf xf_open(const char *deck, double dt) {
    Xf f = { circuit_create() };
    char err[300] = "";
    f.ok = netlist_build(f.c, deck, err, sizeof err) > 0 && !strstr(err, "skipped");
    if (!f.ok) printf("       the netlist: %s\n", err);
    for (int i = 0; i < f.c->num_components; i++) {
        ComponentType t = f.c->components[i]->type;
        if (t == COMP_TRANSFORMER || t == COMP_TRANSFORMER_CT) f.x = f.c->components[i];
    }
    f.sim = simulation_create(f.c);
    f.ok = f.ok && f.x && simulation_dc_analysis(f.sim);
    simulation_start(f.sim);
    f.sim->time_step = dt;
    f.sim->retune_done = 2;
    return f;
}
static void xf_close(Xf *f) { simulation_free(f->sim); circuit_free(f->c); }
static bool xf_step(Xf *f, double until) {
    return f->ok && f->sim->time < until - 1e-3 * f->sim->time_step && (f->ok = simulation_step(f->sim));
}
static double xf_v(const Xf *f, const char *net) {
    for (int i = 0; i < f->c->num_nodes; i++) if (!_stricmp(f->c->nodes[i].name, net)) return f->c->nodes[i].voltage;
    return NAN;
}

static int xf_say(int *total, bool ok, const char *what) {
    ++*total;
    printf("%s transformer  %s\n", ok ? " OK " : "[FAIL]", what);
    return !ok;
}
static bool xf_near(double is, double should, double share) { return fabs(is - should) <= share * fabs(should); }

/* Over the last `cycles` of 60 Hz: volts across the primary, amps into it and watts, all through 0.1 ohm from a to p */
typedef struct { double volts, amps, watts; } XfMeter;
static XfMeter xf_meter(Xf *f, double from, int cycles) {
    XfMeter m = {0};
    long n = 0;
    while (xf_step(f, from)) { }
    while (xf_step(f, from + cycles / 60.)) {
        double v = xf_v(f, "p"), i = (xf_v(f, "a") - v) / .1;
        m.volts += v * v;
        m.amps += i * i;
        m.watts += v * i;
        n++;
    }
    if (n) m = (XfMeter){ sqrt(m.volts / n), sqrt(m.amps / n), m.watts / n };
    return m;
}

/* The settings of the three measured units */
static const struct {
    const char *name, *set;
    double open_v, open_a, open_w, short_v, short_a, short_w, inrush, within;
} XF_UNITS[] = {
    /* The two whose windings lie less evenly are further from any model with one path for the flux: the paper's own are
       2 and 11 % off, and its other ones up to 73 %. */
    {"toroid", "LP=1.0721 LLK=.197m RP=.277 RS=.3 RCORE=1415.5 ISAT=.4359 MU=3393", 120.04, .30886, 10.18, 5.08, 8.73, 43.986, 254.5, .02},
    {"standard", "LP=59.925m LLK=.578m RP=.251 RS=.324 RCORE=452 ISAT=8.262 MU=59.93", 120.18, 5.3297, 39.08, 5.15, 8.38, 40.351, 123.7, .15},
    {"sector-wound toroid", "LP=1.3913 LLK=7.319m RP=.306 RS=.305 RCORE=1074.8 ISAT=.3289 MU=3005", 120.19, .254976, 13.44, 24.73, 8.75, 46.871, 201.4, .12},
};

static int xf_units(int *total) {
    static const double steps[] = { 20e-6, 50e-6, 100e-6 };
    char deck[500], say[240];
    int fails = 0;
    for (size_t u = 0; u < sizeof XF_UNITS / sizeof *XF_UNITS; u++) {
        for (int j = 0; j < 3; j++) {
            /* Voltage on at its crest, where the flux has no head start */
            snprintf(deck, sizeof deck, "B1 a 0 V=if(time>0,%.8g*cos(376.991118*time),0)\nRs a p .1\nX1 p 0 s 0 TRANSFORMER 1 %s\nRl s 0 1G\n",
                     sqrt(2) * XF_UNITS[u].open_v, XF_UNITS[u].set);
            Xf f = xf_open(deck, steps[j]);
            XfMeter m = xf_meter(&f, .2, 6);
            snprintf(say, sizeof say, "%s open, steps of %.0f us: %.4f A and %.2f W at %.2f V, measured %.4f A and %.2f W", XF_UNITS[u].name,
                     1e6 * steps[j], m.amps, m.watts, m.volts, XF_UNITS[u].open_a, XF_UNITS[u].open_w);
            fails += xf_say(total, f.ok && xf_near(m.amps, XF_UNITS[u].open_a, .02) && xf_near(m.watts, XF_UNITS[u].open_w, .02), say);
            xf_close(&f);

            snprintf(deck, sizeof deck, "B1 a 0 V=if(time>0,%.8g*cos(376.991118*time),0)\nRs a p .1\nX1 p 0 s 0 TRANSFORMER 1 %s\nRl s 0 1u\n",
                     sqrt(2) * XF_UNITS[u].short_v, XF_UNITS[u].set);
            f = xf_open(deck, steps[j]);
            m = xf_meter(&f, .1, 6);
            /* The 0.1 ohm takes its share of these few volts, so it is what a volt drives that is held against the test */
            double amps = m.amps * XF_UNITS[u].short_v / m.volts, watts = m.watts * pow(XF_UNITS[u].short_v / m.volts, 2);
            snprintf(say, sizeof say, "%s shorted, steps of %.0f us: %.3f A and %.2f W at %.2f V, measured %.3f A and %.2f W", XF_UNITS[u].name,
                     1e6 * steps[j], amps, watts, XF_UNITS[u].short_v, XF_UNITS[u].short_a, XF_UNITS[u].short_w);
            fails += xf_say(total, f.ok && xf_near(amps, XF_UNITS[u].short_a, .01) && xf_near(watts, XF_UNITS[u].short_w, .01), say);
            xf_close(&f);

            /* Switched on where the voltage is zero, the flux goes to twice its crest and the core saturates */
            snprintf(deck, sizeof deck, "V1 a 0 SIN(0 169.7056 60)\nRs a p .1444\nX1 p 0 s 0 TRANSFORMER 1 %s\nRl s 0 1G\n", XF_UNITS[u].set);
            f = xf_open(deck, steps[j]);
            double first = 0, second = 0;
            while (xf_step(&f, 1 / 60.)) first = fmax(first, (xf_v(&f, "a") - xf_v(&f, "p")) / .1444);
            while (xf_step(&f, 2 / 60.)) second = fmax(second, (xf_v(&f, "a") - xf_v(&f, "p")) / .1444);
            snprintf(say, sizeof say, "%s switched on, steps of %.0f us: first peak %.1f A, measured %.1f A, the next %.1f A", XF_UNITS[u].name,
                     1e6 * steps[j], first, XF_UNITS[u].inrush, second);
            fails += xf_say(total, f.ok && xf_near(first, XF_UNITS[u].inrush, XF_UNITS[u].within) && second < first, say);
            xf_close(&f);
        }
    }
    return fails;
}

/* A battery does not get through. The secondary starts at what the turns make of it and falls with L over R, where R is the
   primary's resistance beside the load as the primary sees it. */
static int xf_battery(int *total) {
    static const double steps[] = { 10e-6, 50e-6, 200e-6 };
    const double r1 = 2, load = 32, n = 2, l = .02, seen = load / (n * n), r = r1 * seen / (r1 + seen), tau = l / r;
    char say[200];
    int fails = 0;
    for (int tap = 0; tap < 2; tap++) for (int j = 0; j < 3; j++) {
        Xf f = xf_open(tap ? "V1 a 0 PULSE(0 10 0 1n 1n 9 10)\nX1 a 0 s 0 z TRANSFORMER_CT 2 LP=.02 RP=2\nR1 s z 32\n"
                           : "V1 a 0 PULSE(0 10 0 1n 1n 9 10)\nX1 a 0 s 0 TRANSFORMER 2 LP=.02 RP=2\nR1 s 0 32\n", steps[j]);
        double worst = 0, start = 10 * n * seen / (r1 + seen), last = 0;
        while (xf_step(&f, 12 * tau)) {
            last = xf_v(&f, "s") - (tap ? xf_v(&f, "z") : 0);
            worst = fmax(worst, fabs(last - start * exp(-f.sim->time / tau)));
        }
        snprintf(say, sizeof say, "%sa battery on the primary, steps of %.0f us: %.2f %% off the exponential, %.2g V left at the end",
                 tap ? "tapped, " : "", 1e6 * steps[j], 100 * worst / start, last);
        fails += xf_say(total, f.ok && worst < .005 * start && fabs(last) < 1e-3, say);
        xf_close(&f);
    }
    return fails;
}

/* What a bridge measures on the primary: a little sine on top of a current that is there all the time */
static double xf_inductance(const char *part, double bias, double dt, double hz) {
    char deck[400];
    const double w = 2 * XF_PI * hz;
    snprintf(deck, sizeof deck, "I1 0 a SIN(%.8g 1m %.8g)\n%s\n", bias, hz, part);
    Xf f = xf_open(deck, dt);
    double sine = 0, cosine = 0;
    long n = 0;
    while (xf_step(&f, 3 / hz)) { }
    while (xf_step(&f, 7 / hz)) {
        sine += xf_v(&f, "a") * sin(w * f.sim->time);
        cosine += xf_v(&f, "a") * cos(w * f.sim->time);
        n++;
    }
    double x = f.ok && n ? 2 * cosine / n / 1e-3 : NAN;
    xf_close(&f);
    return x / w;
}

/* The named parts against their data sheets. L0 is the nominal inductance, and at the saturation current 30 % of it is gone.
   The other points are read off the printed curves of two of them, as a share of what the curve starts at. */
static int xf_curves(int *total) {
    static const struct {
        const char *name;
        double l0;
        struct { double amps, share; } at[7];
        double within;
    } parts[] = {
        {"TA7608-AL", 2e-6, {{0, 1}, {4.25, .7}}, .01},
        {"ZD2024-AE", 40e-6, {{0, 1}, {1, .995}, {2, .983}, {3, .958}, {3.4, .911}, {3.8, .7}, {3.9, .64}}, .06},
        {"ZC1649-AE", 31.4e-6, {{0, 1}, {1, .985}, {1.8, .913}, {2.3, .7}, {2.6, .402}, {2.8, .297}, {3.2, .204}}, .09},
    };
    char say[300];
    int fails = 0;
    for (size_t p = 0; p < sizeof parts / sizeof *parts; p++) for (int j = 0; j < 3; j++) {
        double worst = 0, hz = 20e3, dt = (double[]){ 1 / hz / 200, 1 / hz / 100, 1 / hz / 50 }[j];
        size_t w = (size_t)snprintf(say, sizeof say, "%s, %d steps a cycle, %% of %.3g uH:", parts[p].name, (int)(1 / hz / dt + .5), 1e6 * parts[p].l0);
        for (int k = 0; k < 7 && parts[p].at[k].share > 0; k++) {
            char deck[200];
            snprintf(deck, sizeof deck, "X1 a 0 s 0 %s\nR1 s 0 1G", parts[p].name);
            double share = xf_inductance(deck, parts[p].at[k].amps, dt, hz) / parts[p].l0;
            worst = isfinite(share) ? fmax(worst, fabs(share - parts[p].at[k].share)) : INFINITY;
            w += (size_t)snprintf(say + w, sizeof say - w, " %.1f/%.1f at %.3g A", 100 * share, 100 * parts[p].at[k].share, parts[p].at[k].amps);
        }
        fails += xf_say(total, worst < parts[p].within, say);
    }
    return fails;
}

/* A C10 current transformer of 150:5, 51 mohm of winding, on 36 mohm, with 1420 A fully offset through its window. Its data
   sheet gives 18 V at 10 A of exciting current. Its secondary was seen to collapse 10.13 ms into the fault, and the two
   models it was held against said 10.75 and 11.13 ms, which is the furthest this one may be off. The knee is at the flux
   of those 18 V, 0.0675 Vs. Its inductance below that is not published. The 0.15 mH here is a guess, and 0.04 to 0.6 mH
   with the knee at the same flux move the answer from 10.86 to 11.03 ms. */
static int xf_current(int *total) {
    static const double steps[] = { 10e-6, 25e-6, 50e-6 };
    char say[200];
    int fails = 0;
    for (int j = 0; j < 3; j++) {
        Xf f = xf_open("B1 0 a I=1420*1.41421356*(exp(-time/.03)-cos(376.991118*time))\n"
                       "X1 a 0 s 0 TRANSFORMER 30 LP=.15m RS=51m ISAT=11.95 MU=1500\nR1 s 0 36m\n", steps[j]);
        double at = 0, before = 0;
        while (xf_step(&f, 16e-3)) {
            double t = f.sim->time, due = 1420 / 30. * sqrt(2) * (exp(-t / .03) - cos(376.991118 * t));
            double amps = -xf_v(&f, "s") / 36e-3;
            if (t < 8e-3) before = fmax(before, fabs(fabs(amps) - fabs(due)) / 134);
            if (!at && t > 2e-3 && fabs(amps) < .9 * fabs(due)) at = t;
        }
        snprintf(say, sizeof say, "current transformer, steps of %.0f us: true to %.1f %% for 8 ms, lost at %.2f ms, seen at 10.13 ms",
                 1e6 * steps[j], 100 * before, 1e3 * at);
        fails += xf_say(total, f.ok && before < .03 && fabs(at - 10.13e-3) <= 1.0e-3, say);
        xf_close(&f);
    }
    return fails;
}

/* Two halves of a secondary on a rated load, against the data sheet of a 120 VA toroid: 115 V in, twice 12 V at 5 A out,
   13.42 V each with no load, 0.73 W in the iron and 15.2 W in the copper. Its resistances of about 4 and twice 0.1336 ohm
   are at 25 C and lose 12.25 W. Under load they are set 1.24 times as high here, to lose the 15.2 W, which is what copper
   some 60 K warmer has. So the volts are what this checks, and the watts under load are put in. */
static int xf_tapped(int *total) {
    static const double steps[] = { 20e-6, 50e-6, 100e-6 };
    char deck[400], say[240];
    int fails = 0;
    for (int j = 0; j < 3; j++) for (int loaded = 0; loaded < 2; loaded++) {
        snprintf(deck, sizeof deck, "B1 a 0 V=if(time>0,162.6346*cos(376.991118*time),0)\nRs a p .1\n"
                 "X1 p 0 s 0 z TRANSFORMER_CT .2334 LP=20 RP=%g RS=%g RCORE=18.1k\nR1 s 0 %s\nR2 0 z %s\n", loaded ? 4.96 : 4,
                 loaded ? .3313 : .2672, loaded ? "2.4" : "1MEG", loaded ? "2.4" : "1MEG");
        Xf f = xf_open(deck, steps[j]);
        double up = 0, low = 0, in = 0, out = 0;
        long n = 0;
        while (xf_step(&f, .1)) { }
        while (xf_step(&f, .2)) {
            double s = xf_v(&f, "s"), z = -xf_v(&f, "z"), p = xf_v(&f, "p");
            up += s * s;
            low += z * z;
            in += p * (xf_v(&f, "a") - p) / .1;
            out += (s * s + z * z) / (loaded ? 2.4 : 1e6);
            n++;
        }
        up = sqrt(up / n), low = sqrt(low / n), in /= n, out /= n;
        snprintf(say, sizeof say, "tapped 120 VA, steps of %.0f us, %s: %.3f and %.3f V of %.2f, %.2f W lost of %.2f", 1e6 * steps[j],
                 loaded ? "loaded" : "open", up, low, loaded ? 12. : 13.42, in - out, loaded ? 15.93 : .73);
        fails += xf_say(total, f.ok && fabs(up - low) < 1e-3 && (loaded ? xf_near(up, 12, .015) && xf_near(in - out, 15.93, .03)
                                                                       : xf_near(up, 13.42, .003) && xf_near(in - out, .73, .03)), say);
        xf_close(&f);
    }
    /* Direct current that leaves by the tap in two equal parts does not magnetize. In one half alone it does. */
    for (int one = 0; one < 2; one++) for (int j = 0; j < 3; j++) {
        const double hz = 20e3, dt = (double[]){ 1 / hz / 200, 1 / hz / 100, 1 / hz / 50 }[j];
        snprintf(deck, sizeof deck, "X1 a 0 s ct z TRANSFORMER_CT 2 LP=1m ISAT=1 MU=100\nV1 ct 0 10\nI2 s 0 %d\nI3 z 0 1", !one);
        double share = xf_inductance(deck, 0, dt, hz) / 1e-3;
        snprintf(say, sizeof say, "tapped, %d steps a cycle, 1 A of DC in %s: the inductance is at %.1f %%", (int)(1 / hz / dt + .5),
                 one ? "one half" : "each half", 100 * share);
        fails += xf_say(total, fabs(share - (one ? .7 : 1)) < .005, say);
    }
    return fails;
}

/* What goes in and does not come out is what the part says it turns into heat, saturated or not */
static int xf_energy(int *total) {
    static const double steps[] = { 10e-6, 25e-6, 50e-6 };
    char say[200];
    int fails = 0;
    for (int j = 0; j < 3; j++) {
        Xf f = xf_open("V1 a 0 SIN(0 100 60)\nRs a p .1\nX1 p 0 s 0 TRANSFORMER .5 LP=.1 LLK=1m RP=1 RS=.3 RCORE=500 ISAT=3 MU=50\nR1 s 0 5\n", steps[j]);
        double in = 0, out = 0, heat = 0, crest = 0;
        long n = 0;
        while (xf_step(&f, .5)) { }
        while (xf_step(&f, .6)) {
            double p = xf_v(&f, "p"), s = xf_v(&f, "s"), i = (xf_v(&f, "a") - p) / .1;
            in += p * i;
            out += s * s / 5;
            heat += f.x->thermal.power_dissipated;
            crest = fmax(crest, fabs(i));
            n++;
        }
        in /= n, out /= n, heat /= n;
        snprintf(say, sizeof say, "energy, steps of %.0f us, saturating to %.1f A: %.3f W in, %.3f out, %.3f lost and %.3f shown as heat",
                 1e6 * steps[j], crest, in, out, in - out, heat);
        fails += xf_say(total, f.ok && in - out > 1 && xf_near(heat, in - out, .01), say);
        xf_close(&f);
    }
    return fails;
}

/* An ideal one is what a textbook calls that: turns and nothing else, at any frequency down to none */
static int xf_ideal(int *total) {
    char say[200];
    int fails = 0;
    for (int tap = 0; tap < 2; tap++) {
        Xf f = xf_open(tap ? "V1 a 0 10\nRs a p 1\nX1 p 0 s 0 z TRANSFORMER_CT .5\nR1 s z 1\n" : "V1 a 0 10\nRs a p 1\nX1 p 0 s 0 TRANSFORMER .5\nR1 s 0 1\n", 1e-3);
        double v = xf_v(&f, "s") - (tap ? xf_v(&f, "z") : 0), due = 10 * 4 / 5. / 2;       /* 1 ohm looks like 4 */
        snprintf(say, sizeof say, "ideal%s: %.6f V, by its turns %.6f V", tap ? ", tapped" : "", v, due);
        fails += xf_say(total, f.ok && xf_near(v, due, 1e-5), say);
        xf_close(&f);
    }
    return fails;
}

/* Small signals, by phasors. With nothing on the secondary and no leakage the core is L beside RCORE. And whatever a
   network of resistances and stores of energy holds, its noise at a net is that of the resistance one sees there (Nyquist):
   a loss without its noise, or with too much of it, shows. */
static Vector *ac_point(Simulation *sim, double hz, int noise_node);
static double passive_noise(Simulation *sim, Vector *v, double hz);

static int xf_net(const Xf *f, const char *net) {
    for (int i = 0; i < f->c->num_nodes; i++) if (!_stricmp(f->c->nodes[i].name, net)) return f->c->nodes[i].id;
    return 0;
}

static int xf_small(int *total) {
    char say[220];
    int fails = 0;
    for (int tap = 0; tap < 2; tap++) for (double hz = 100; hz < 2e6; hz *= 100) {
        const double w = 2 * M_PI * hz, L = 1e-3, rc = 2e3, ohms = 51;
        Xf f = xf_open(tap ? "V1 a 0 AC 1\nRs a p 50\nX1 p 0 s 0 z TRANSFORMER_CT 2 LP=1m RP=1 RS=4 RCORE=2k\nR1 s 0 1e9\nR2 z 0 1e9\n"
                           : "V1 a 0 AC 1\nRs a p 50\nX1 p 0 s 0 TRANSFORMER 2 LP=1m RP=1 RS=4 RCORE=2k\nR1 s 0 1e9\n", 1e-3);
        Vector *v = f.ok ? ac_point(f.sim, hz, -1) : NULL;
        int at = f.ok ? f.c->node_map[xf_net(&f, "s")] - 1 : -1, n = f.ok ? f.sim->solution_size : 0;
        double g = 1 / rc, b = -1 / (w * L), m = g * g + b * b, re = g / m, im = -b / m;          /* the core, in ohms */
        double due = (tap ? 1 : 2) * hypot(re, im) / hypot(re + ohms, im);
        double got = v && at >= 0 ? hypot(vector_get(v, at), vector_get(v, n + at)) : -1;
        snprintf(say, sizeof say, "small signal%s, %g Hz: %.6f V for 1 V, by hand %.6f V", tap ? ", tapped" : "", hz, got, due);
        fails += xf_say(total, xf_near(got, due, 1e-4), say);
        if (v) vector_free(v);
        xf_close(&f);

        f = xf_open(tap ? "V1 a 0 0\nRs a p 50\nX1 p 0 s 0 z TRANSFORMER_CT 2 LP=1m LLK=20u RP=30 RS=80 RCORE=2k\nR1 s 0 1k\nR2 z 0 300\n"
                        : "V1 a 0 0\nRs a p 50\nX1 p 0 s 0 TRANSFORMER 2 LP=1m LLK=20u RP=30 RS=80 RCORE=2k\nR1 s 0 1k\n", 1e-3);
        at = f.ok ? f.c->node_map[xf_net(&f, "s")] - 1 : -1;
        v = at >= 0 ? ac_point(f.sim, hz, at) : NULL;
        due = v ? sqrt(4 * 1.380649e-23 * (g_environment.temperature + 273.15) * vector_get(v, at)) : 1;
        got = v ? passive_noise(f.sim, v, hz) : -1;
        snprintf(say, sizeof say, "noise%s, %g Hz: %.4g V in 1 Hz, of its %.4g ohm %.4g V", tap ? ", tapped" : "", hz, got, v ? vector_get(v, at) : 0, due);
        fails += xf_say(total, xf_near(got, due, 1e-6), say);
        if (v) vector_free(v);
        xf_close(&f);
    }
    return fails;
}

static int transformer_test(void) {
    int fails = 0, total = 0;
    printf("transformer-test: against measured units and data sheets\n\n");
    fails += xf_units(&total);
    fails += xf_battery(&total);
    fails += xf_curves(&total);
    fails += xf_current(&total);
    fails += xf_tapped(&total);
    fails += xf_energy(&total);
    fails += xf_ideal(&total);
    fails += xf_small(&total);
    printf("\ntransformer-test: %d checks, %d failed\n", total, fails);
    return fails ? 1 : 0;
}
