/**
 * Circuit Playground - tests of parts whose equations are in Verilog-A (va_part.h), as a circuit uses them.
 *
 * Next to every module that stores something stands the built-in part that does the same, in the same circuit and
 * so with the same steps. The rest have answers that can be worked out here.
 */
#ifndef VA_PART_TEST_H
#define VA_PART_TEST_H

#include "va_part.h"

static const char VA_KIT[] =
    "`include \"disciplines.vams\"\n"
    "module va_res(a, b); inout a, b; electrical a, b; parameter real r = 1k from (0:inf); analog I(a, b) <+ V(a, b) / r; endmodule\n"
    "module va_cap(a, b); inout a, b; electrical a, b; parameter real c = 1n; analog I(a, b) <+ ddt(c * V(a, b)); endmodule\n"
    "module va_coil(a, b); inout a, b; electrical a, b; parameter real l = 1m; analog V(a, b) <+ l * ddt(I(a, b)); endmodule\n"
    "module va_area(a, y); inout a, y; electrical a, y; parameter real k = 1, start = 0; analog V(y) <+ idt(k * V(a), start); endmodule\n"
    "module va_dio(a, c); inout a, c; electrical a, c, ai; parameter real is = 1e-14 from (0:inf), n = 1, rs = 0, cj = 0;\n"
    " analog begin I(ai, c) <+ is * (exp(V(ai, c) / (n * $vt)) - 1) + ddt(cj * V(ai, c));\n"
    "  if (rs > 0) I(a, ai) <+ V(a, ai) / rs; else V(a, ai) <+ 0; end endmodule\n"
    /* The current of a gate that turns a channel on, whose exponential gets as large as the gate is high */
    "module va_soft(d, g, s); inout d, g, s; electrical d, g, s; parameter real k = 1m, vth = 1; real v;\n"
    " analog begin v = 2 * $vt * ln(1 + exp((V(g, s) - vth) / (2 * $vt))); I(d, s) <+ k * v * v * tanh(V(d, s)); end endmodule\n"
    "module va_wide(p1, p2, p3, p4, p5, p6, p7, p8, p9, p10, p11, p12, p13, p14, p15, p16, p17, p18, p19, p20, p21, p22, p23, p24);\n"
    " inout p1, p2, p3, p4, p5, p6, p7, p8, p9, p10, p11, p12, p13, p14, p15, p16, p17, p18, p19, p20, p21, p22, p23, p24;\n"
    " electrical p1, p2, p3, p4, p5, p6, p7, p8, p9, p10, p11, p12, p13, p14, p15, p16, p17, p18, p19, p20, p21, p22, p23, p24;\n"
    " analog begin I(p1) <+ V(p1) / 1k; I(p2) <+ V(p2) / 2k; I(p13) <+ V(p13) / 3k; I(p24) <+ V(p24) / 4k; end endmodule\n"
    /* Two of these push one another over. With both inside, they need an unknown more for the current. */
    "module va_ways(a, b); inout a, b; electrical a, b; parameter real short = 0;\n"
    " analog if (short > 0) V(a, b) <+ 0; else I(a, b) <+ V(a, b) / 1k; endmodule\n";

typedef struct { Circuit *c; Simulation *s; int placed; char err[300]; } VaBench;

static void va_bench_close(VaBench *b) {
    if (b->s) simulation_free(b->s);
    if (b->c) circuit_free(b->c);
    memset(b, 0, sizeof *b);
}

static bool va_bench_rest(VaBench *b) {
    if (b->s) simulation_free(b->s);
    b->s = simulation_create(b->c);
    if (simulation_dc_analysis(b->s) && b->s->dc_converged) return true;
    snprintf(b->err, sizeof b->err, "%s", b->s->error_msg);
    return false;
}

static bool va_bench(VaBench *b, const char *net) {
    memset(b, 0, sizeof *b);
    b->c = circuit_create();
    b->placed = netlist_build(b->c, net, b->err, sizeof b->err);
    if (b->placed <= 0 || strstr(b->err, "skipped")) return false;
    b->err[0] = 0;
    return va_bench_rest(b);
}

static double va_volts(const VaBench *b, const char *net) {
    for (int i = 0; i < b->c->num_nodes; i++) {
        const Node *n = &b->c->nodes[i];
        if (_stricmp(n->name, net)) continue;
        int row = b->c->node_map[n->id];
        return row > 0 ? vector_get(b->s->solution, row - 1) : 0;
    }
    return NAN;
}

static Component *va_called(const VaBench *b, const char *label) {
    for (int i = 0; i < b->c->num_components; i++) if (!_stricmp(b->c->components[i]->label, label)) return b->c->components[i];
    return NULL;
}

/* Run it and see how far two nets ever are from each other */
static double va_apart(VaBench *b, const char *one, const char *two, double step, int samples, double *most) {
    double gap = 0;
    simulation_set_time_step(b->s, step);
    b->s->adaptive_enabled = b->s->no_relaxing = true;
    *most = 0;
    for (int k = 0; k < samples; k++) {
        if (!simulation_step(b->s)) { snprintf(b->err, sizeof b->err, "%s", b->s->error_msg); return INFINITY; }
        gap = fmax(gap, fabs(va_volts(b, one) - va_volts(b, two)));
        *most = fmax(*most, fabs(va_volts(b, one)));
    }
    return gap;
}

/* The voltage of a diode behind r at `from`, by halving */
static double va_diode_at(double from, double r, double is, double nvt) {
    double lo = -fabs(from), hi = fabs(from);
    for (int k = 0; k < 200; k++) {
        double v = (lo + hi) / 2;
        if ((from - v) / r > is * (exp(v / nvt) - 1)) lo = v; else hi = v;
    }
    return (lo + hi) / 2;
}

static void va_rest_test(void) {
    VaBench b;
    double vt = 1.380649e-23 * (g_environment.temperature + 273.15) / 1.602176634e-19;
    static const struct { double volts, ohms, many; const char *net; } D[] = {
        {5, 1e3, 1, "V1 in 0 5\nR1 in a 1k\nN1 a 0 VA va_dio IS 1e-14\n"},
        {500, 1, 1, "V1 in 0 500\nR1 in a 1\nN1 a 0 VA va_dio IS 1e-14\n"},
        {-5, 1e3, 1, "V1 in 0 -5\nR1 in a 1k\nN1 a 0 VA va_dio IS 1e-14\n"},
        {5, 1e3, 3, "V1 in 0 5\nR1 in a 1k\nN1 a 0 VA va_dio M 3 IS 1e-14\n"},
    };
    for (int k = 0; k < 4; k++) {
        bool good = va_bench(&b, D[k].net);
        double got = good ? va_volts(&b, "a") : NAN, want = va_diode_at(D[k].volts, D[k].ohms, D[k].many * 1e-14, vt);
        va_say(good && fabs(got - want) < 1e-8, "%g of a diode behind %g ohm at %g V: %.9f V, %.9f by halving  %s", D[k].many, D[k].ohms, D[k].volts, got, want, b.err);
        va_bench_close(&b);
    }
    /* 30 V on the gate is exp(560). Nothing in the circuit gives way to it. */
    bool good = va_bench(&b, "V1 g 0 30\nV2 in 0 10\nR1 in d 10\nN1 d g 0 VA va_soft K 1m\n");
    double v = good ? va_volts(&b, "d") : NAN, vov = 29, amps = 1e-3 * vov * vov * tanh(v);
    va_say(good && fabs((10 - v) / 10 - amps) < 1e-8, "a gate far above its threshold: %.6f V, %.6f A in and %.6f A down  %s", v, (10 - v) / 10, amps, b.err);
    va_bench_close(&b);

    good = va_bench(&b, "V1 a 0 10\nN1 a m VA va_res R 3k\nN2 m 0 VA va_res\n");
    Component *r = good ? va_called(&b, "N1") : NULL;
    if (good) simulation_step(b.s);
    va_say(good && fabs(va_volts(&b, "m") - 2.5) < 1e-7 && r && fabs(r->terminal_current[0] - 2.5e-3) < 1e-9 && fabs(r->terminal_current[1] + 2.5e-3) < 1e-9,
           "currents into the pins: %.6g and %.6g A", r ? r->terminal_current[0] : NAN, r ? r->terminal_current[1] : NAN);
    va_bench_close(&b);

    static char net[2000];
    int used = snprintf(net, sizeof net, "V1 in 0 12\nR1 in n1 1k\nR2 in n2 1k\nR13 in n13 1k\nR24 in n24 1k\nN1");
    for (int k = 1; k <= 24; k++) used += snprintf(net + used, sizeof net - used, " n%d", k);
    snprintf(net + used, sizeof net - used, " VA va_wide\nN2 0 0 0 VA va_soft\nN3 in 0 VA va_res\n");
    good = va_bench(&b, net);
    va_say(good && fabs(va_volts(&b, "n1") - 6) < 1e-6 && fabs(va_volts(&b, "n2") - 8) < 1e-6 && fabs(va_volts(&b, "n13") - 9) < 1e-6 && fabs(va_volts(&b, "n24") - 9.6) < 1e-6,
           "24 pins stay apart: %.6g %.6g %.6g %.6g V  %s", va_volts(&b, "n1"), va_volts(&b, "n2"), va_volts(&b, "n13"), va_volts(&b, "n24"), b.err);
    va_bench_close(&b);
}

static void va_move_test(void) {
    /* The charges of a Verilog-A part follow the plain trapezoidal rule, as a transistor's do. A built-in tank does so,
       too, in steps of less than 0.01 rad (SWING_LEAST), and the tanks are compared there. A built-in capacitor that only a
       resistor feeds does better (--relax-test), and here goes by the rule they share. */
    static const struct { const char *what, *net; double step, allowed; int samples; } M[] = {
        {"a capacitor", "V1 in 0 PULSE(0 5 1u 10n 10n 5u 10u)\nR1 in a 1k\nC1 a 0 1n\nR2 in b 1k\nN1 b 0 VA va_cap C 1n\n", 1e-7, 1e-6, 400},
        {"a coil", "V1 in 0 PULSE(0 5 1u 10n 10n 5u 10u)\nR1 in a 1k\nL1 a 0 1m\nR2 in b 1k\nN1 b 0 VA va_coil L 1m\n", 1e-7, 1e-6, 400},
        {"a tank of both", "I1 0 a PULSE(0 1m 0 10n 10n 1u 1)\nC1 a 0 1n\nL1 a 0 1m\nI2 0 b PULSE(0 1m 0 10n 10n 1u 1)\nN1 b 0 VA va_cap C 1n\nN2 b 0 VA va_coil L 1m\n", 5e-9, 1e-4, 20000},
    };
    VaBench b;
    for (int k = 0; k < 3; k++) {
        double most = 0, gap = va_bench(&b, M[k].net) ? va_apart(&b, "a", "b", M[k].step, M[k].samples, &most) : INFINITY;
        va_say(gap < M[k].allowed * most && most > .1, "%s goes as the built-in one: %.2g V apart of %.3g V  %s", M[k].what, gap, most, b.err);
        va_bench_close(&b);
    }
    /* The integral of 2 sin(wt) is 2/w (1 - cos wt). */
    bool good = va_bench(&b, "V1 a 0 SIN(0 2 1k)\nR1 a 0 1k\nN1 a y VA va_area K 1000 START 0.5\nR2 y 0 1k\n");
    double worst = good ? fabs(va_volts(&b, "y") - .5) : INFINITY, w = 2 * M_PI * 1e3;
    if (good) { simulation_set_time_step(b.s, 1e-5); b.s->adaptive_enabled = true; }
    for (int k = 0; good && k < 300; k++) {
        good = simulation_step(b.s);
        worst = fmax(worst, fabs(va_volts(&b, "y") - .5 - 2e3 / w * (1 - cos(w * b.s->time))));
    }
    va_say(good && worst < 1e-3, "an integral of three periods: off by %.2g V of 0.637  %s", worst, b.err);
    va_bench_close(&b);
}

static bool va_holds(const char *path, const char *words) {
    static char text[400000];
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    size_t n = fread(text, 1, sizeof text - 1, f), len = strlen(words);
    fclose(f);
    for (size_t k = 0; k + len <= n; k++) if (!memcmp(text + k, words, len)) return true;
    return false;
}

static void va_keep_kit(void) {
    char err[300] = "";
    VaId id = va_keep(VA_KIT, "kit.va", NULL, NULL, err, sizeof err);
    va_say(id != 0, "the modules are read  %s", err);
}

static void va_file_test(void) {
    static const char *const NAMES[] = {"va_part_test.circ", "va_part_test.json"};
    VaBench b, again;
    for (int k = 0; k < 2; k++) {
        va_forget();
        va_keep_kit();
        VaId set = va_keep_settings("IS=1e-12 N=1.5");
        char net[300];
        snprintf(net, sizeof net, "V1 in 0 5\nR1 in a 1k\nN1 a 0 VA va_dio SET %llx N 2\nR2 in d 100\nN2 d in 0 VA va_soft K 10m\n", set);
        bool good = va_bench(&b, net);
        double a = good ? va_volts(&b, "a") : NAN, d = good ? va_volts(&b, "d") : NAN;
        double vt = 1.380649e-23 * (g_environment.temperature + 273.15) / 1.602176634e-19;
        va_say(good && fabs(a - va_diode_at(5, 1e3, 1e-12, 2 * vt)) < 1e-8, "what a part says itself counts over what it shares: %.6f V  %s", a, b.err);
        good = good && file_save_circuit(b.c, NAMES[k]);
        va_bench_close(&b);
        /* As a new start of the program finds it */
        va_forget();
        memset(&again, 0, sizeof again);
        again.c = circuit_create();
        good = good && file_load_circuit(again.c, NAMES[k]) && va_bench_rest(&again);
        double a2 = good ? va_volts(&again, "a") : NAN, d2 = good ? va_volts(&again, "d") : NAN;
        va_say(good && a == a2 && d == d2 && va_holds(NAMES[k], "va_soft"), "saved as %s and loaded: %.6f and %.6f V, were %.6f and %.6f  %s", strrchr(NAMES[k], '.'), a2, d2, a, d, again.err);
        va_bench_close(&again);
        remove(NAMES[k]);
    }
}

static void va_trouble_test(void) {
    VaBench b;
    bool good = va_bench(&b, "V1 a 0 5\nN7 a 0 VA va_res OHMS 5\n");
    va_say(!good && strstr(b.err, "N7") && strstr(b.err, "OHMS"), "a parameter that is not there: %s", b.err);
    va_bench_close(&b);
    good = va_bench(&b, "V1 a 0 5\nN7 a 0 VA va_res R -5\n");
    va_say(!good && strstr(b.err, "N7"), "a value outside its range: %s", b.err);
    va_bench_close(&b);
    good = va_bench(&b, "V1 a 0 5\nR1 a 0 1k\nN7 a 0 VA va_nothing\n");
    va_say(!good && strstr(b.err, "N7"), "a module that is not there: %s", b.err);
    va_bench_close(&b);

    /* Other settings while it runs: the program lays the unknowns out again, and until then nothing is torn. */
    good = va_bench(&b, "V1 in 0 5\nR1 in a 1k\nN1 a 0 VA va_ways\n");
    Component *p = good ? va_called(&b, "N1") : NULL;
    good = p && fabs(va_volts(&b, "a") - 2.5) < 1e-7;
    if (good) {
        simulation_step(b.s);
        b.c->topology_dirty = false;
        snprintf(p->props.va.given, sizeof p->props.va.given, "short=1");
        good = simulation_step(b.s) && b.c->topology_dirty && fabs(va_volts(&b, "a") - 2.5) < 1e-7;
        good = good && va_bench_rest(&b) && fabs(va_volts(&b, "a")) < 1e-9;
    }
    va_say(good, "other settings with one unknown more: %.3g V  %s", va_volts(&b, "a"), b.err);
    va_bench_close(&b);

    /* Another value and a new start from the same voltages: nothing of the charge that was there may be left. */
    good = va_bench(&b, "V1 in 0 5\nR1 in a 1k\nN1 a 0 VA va_cap C 1n\n");
    p = good ? va_called(&b, "N1") : NULL;
    good = false;
    for (int k = 0; p && k < 2; k++) {
        b.s->adaptive_enabled = false;
        simulation_set_time_step(b.s, 1e-11);
        good = simulation_step_part(b.s) && fabs(va_volts(&b, "a") - 5) < 1e-6;
        if (!good || k) break;
        snprintf(p->props.va.given, sizeof p->props.va.given, "c=2n");
        good = va_bench_rest(&b);
    }
    va_say(good, "a charged capacitor twice as large in the next run: %.6f V of 5  %s", va_volts(&b, "a"), b.err);
    va_bench_close(&b);

    double was = g_environment.temperature, cold, hot;
    good = va_bench(&b, "V1 in 0 5\nR1 in a 1k\nN1 a 0 VA va_dio\n");
    cold = good ? va_volts(&b, "a") : NAN;
    g_environment.temperature = 100;
    good = good && va_bench_rest(&b);
    hot = good ? va_volts(&b, "a") : NAN;
    double want = va_diode_at(5, 1e3, 1e-14, 1.380649e-23 * 373.15 / 1.602176634e-19);
    g_environment.temperature = was;
    va_say(good && fabs(hot - want) < 1e-8 && hot != cold, "at 100 C: %.6f V, %.6f by halving", hot, want);
    va_bench_close(&b);
}

static int va_part_test(void) {
    va_checks = va_fails = 0;
    printf("va-part-test: parts whose equations are in Verilog-A\n\n");
    va_forget();
    va_keep_kit();
    va_rest_test();
    va_move_test();
    va_trouble_test();
    va_file_test();
    va_forget();
    printf("\nva-part-test: %d checks, %d failed\n", va_checks, va_fails);
    return va_fails != 0;
}

#endif // VA_PART_TEST_H
