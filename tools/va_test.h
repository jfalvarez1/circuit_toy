/**
 * Circuit Playground - tests of the Verilog-A reader (veriloga.h), and a look at what is in a file.
 *
 * Every module here was written for the test. Its answers are known from the formula in it, and its slopes are
 * held against differences of the outputs themselves.
 */
#ifndef VA_TEST_H
#define VA_TEST_H

#include <stdarg.h>
#include "veriloga.h"

#define VA_MOST 64
#define VT300 (1.380649e-23 * 300.15 / 1.602176634e-19)

static int va_checks, va_fails;
static void va_say(bool good, const char *form, ...) {
    va_list list;
    va_checks++;
    va_fails += !good;
    printf("%s ", good ? " OK " : "FAIL");
    va_start(list, form);
    vprintf(form, list);
    va_end(list);
    printf("\n");
}

static char *va_own(const char *s) {
    char *t = malloc(strlen(s) + 1);
    return t ? strcpy(t, s) : NULL;
}

/* The files the tests include */
static char *va_file_called(void *context, const char *name) {
    (void)context;
    if (!strcmp(name, "wrong.inc")) return va_own("// one\n// two\n`define TWICE(x) ((x)+(x))\nreal 5;\n");
    if (!strcmp(name, "fine.inc")) return va_own("`define TWICE(x) ((x)+(x))\n");
    return NULL;
}

typedef struct { VaFile *file; VaCard *card; const VaShape *shape; double *work; char err[300]; } VaCase;

static void va_close(VaCase *c) {
    va_card_free(c->card);
    va_free(c->file);
    free(c->work);
    memset(c, 0, sizeof *c);
}

/* Read the first module of `text` and set its parameters. The reason stays in err if that does not work. */
static bool va_open(VaCase *c, const char *text, const char *given, int connected) {
    memset(c, 0, sizeof *c);
    c->file = va_read(text, "test.va", va_file_called, NULL, c->err, sizeof c->err);
    if (!c->file) return false;
    c->card = va_card(va_module(c->file, 0), given, connected, 300.15, c->err, sizeof c->err);
    if (!c->card) return false;
    c->shape = va_shape(c->card);
    c->work = calloc(va_work(c->card) + 1, sizeof(double));
    c->err[0] = 0;
    return c->work != NULL;
}

/* Gauss with pivots. False if a row has nothing left in it. */
static bool va_gauss(double *m, double *b, int n) {
    for (int k = 0; k < n; k++) {
        int best = k;
        for (int i = k + 1; i < n; i++) if (fabs(m[i * n + k]) > fabs(m[best * n + k])) best = i;
        if (!(fabs(m[best * n + k]) > 1e-30)) return false;
        for (int j = 0; j < n && best != k; j++) { double t = m[k * n + j]; m[k * n + j] = m[best * n + j]; m[best * n + j] = t; }
        double t = b[k]; b[k] = b[best]; b[best] = t;
        for (int i = k + 1; i < n; i++) {
            double f = m[i * n + k] / m[k * n + k];
            for (int j = k; j < n; j++) m[i * n + j] -= f * m[k * n + j];
            b[i] -= f * b[k];
        }
    }
    for (int k = n - 1; k >= 0; k--) {
        for (int j = k + 1; j < n; j++) b[k] -= m[k * n + j] * b[j];
        b[k] /= m[k * n + k];
    }
    return true;
}

/* With these voltages at the ports, find the rest by Newton and the current into each port. The rows are used
   just as veriloga.h says a circuit has to use them. Nothing moves, so no rate and no charging current. */
static bool va_rest(const VaCase *c, const double *volts, double *x, double *amps) {
    const VaShape *s = c->shape;
    int n = s->unknowns, p = s->ports, rows = s->rows;
    static double slope[4 * VA_MOST * VA_MOST], m[VA_MOST * VA_MOST];
    double out[4 * VA_MOST], b[VA_MOST];
    VaMoment rest = {0, VA_STATIC | VA_TRAN};
    if (s->outputs > 4 * VA_MOST) return false;
    for (int k = 0; k < n; k++) x[k] = k < p ? volts[k] : 0;
    for (int go = 0; go < 200; go++) {
        if (!va_run(c->card, c->work, x, rest, out, slope)) return false;
        memset(m, 0, sizeof m);
        memset(b, 0, sizeof b);
        for (int k = 0; k < p; k++) amps[k] = 0;
        /* f(x) + J dx = 0. The rows of the inner nodes collect what flows out of them. */
#define INTO(at, sign, o) do { \
        if ((at) >= p) { b[(at) - p] -= (sign) * out[o]; for (int j = p; j < n; j++) m[((at) - p) * rows + j - p] += (sign) * slope[(o) * n + j]; } \
        else if ((at) >= 0) amps[at] += (sign) * out[o]; } while (0)
        for (int k = 0; k < s->flows; k++) { INTO(s->flow[k].a, 1, s->flow[k].out); INTO(s->flow[k].b, -1, s->flow[k].out); }
        for (int k = 0; k < rows; k++) {
            const VaRow *r = &s->row[k];
            double *line = &m[k * rows];
            if (r->kind == VA_NODE) { line[k] += 1e-15; b[k] -= 1e-15 * x[p + k]; continue; }
            if (r->kind == VA_SOURCE || r->kind == VA_SENSE) {
                double left = r->kind == VA_SENSE ? x[p + k] : (r->a >= 0 ? x[r->a] : 0) - (r->b >= 0 ? x[r->b] : 0);
                b[k] = -(left - out[r->out]);
                if (r->kind == VA_SENSE) line[k] += 1;
                else { if (r->a >= p) line[r->a - p] += 1; if (r->b >= p) line[r->b - p] -= 1; }
                for (int j = p; j < n; j++) line[j - p] -= slope[r->out * n + j];
                if (r->a >= p) { b[r->a - p] -= x[p + k]; m[(r->a - p) * rows + k] += 1; } else if (r->a >= 0) amps[r->a] += x[p + k];
                if (r->b >= p) { b[r->b - p] += x[p + k]; m[(r->b - p) * rows + k] -= 1; } else if (r->b >= 0) amps[r->b] -= x[p + k];
            } else {
                b[k] = -(x[p + k] - (r->kind == VA_SUM && r->start >= 0 ? out[r->start] : 0));
                line[k] += 1;
                if (r->kind == VA_SUM && r->start >= 0) for (int j = p; j < n; j++) line[j - p] -= slope[r->start * n + j];
            }
        }
#undef INTO
        if (!rows) return true;
        if (!va_gauss(m, b, rows)) return false;
        double most = 0;
        for (int k = 0; k < rows; k++) {
            double step = b[k];
            if (s->row[k].kind == VA_NODE) step = fmax(-.3, fmin(.3, step));
            x[p + k] += step;
            most = fmax(most, fabs(step) / (1e-9 + 1e-9 * fabs(x[p + k])));
        }
        if (most < 1e-3) return true;
    }
    return false;
}

/* How far the slopes are from differences of the outputs, as a part of the largest slope of each output */
static double va_slopes_off(const VaCase *c, const double *at) {
    static double slope[4 * VA_MOST * VA_MOST];
    const VaShape *s = c->shape;
    int n = s->unknowns;
    double x[VA_MOST], up[4 * VA_MOST], down[4 * VA_MOST], here[4 * VA_MOST], worst = 0;
    VaMoment moment = {1e-3, VA_TRAN};
    memcpy(x, at, (size_t)n * sizeof *x);
    if (!va_run(c->card, c->work, x, moment, here, slope)) return INFINITY;
    for (int k = 0; k < s->outputs; k++) {
        double most = 1e-30;
        for (int j = 0; j < n; j++) most = fmax(most, fabs(slope[k * n + j]));
        for (int j = 0; j < n; j++) {
            double h = 1e-5 * fmax(1, fabs(at[j]));
            x[j] = at[j] + h;
            va_run(c->card, c->work, x, moment, up, NULL);
            x[j] = at[j] - h;
            va_run(c->card, c->work, x, moment, down, NULL);
            x[j] = at[j];
            worst = fmax(worst, fabs((up[k] - down[k]) / (2 * h) - slope[k * n + j]) / most);
            bool told = s->reads[k] >> j & 1;
            if (!told && slope[k * n + j] != 0) worst = INFINITY;
        }
    }
    return worst;
}

/* The current into the first port of `text`, with the others at 0 V */
static double va_amps(const char *text, const char *given, double volts, char *err, size_t size) {
    VaCase c;
    double x[VA_MOST], at[VA_MOST] = {volts}, amps[VA_MOST] = {0};
    if (size) err[0] = 0;
    bool good = va_open(&c, text, given, 99) && va_rest(&c, at, x, amps);
    if (!good && size) snprintf(err, size, "%s", c.err[0] ? c.err : "no answer");
    va_close(&c);
    return good ? amps[0] : NAN;
}

static void va_is(const char *what, const char *text, const char *given, double volts, double want) {
    char err[300];
    double got = va_amps(text, given, volts, err, sizeof err);
    va_say(fabs(got - want) <= 1e-9 * fabs(want) + 1e-18, "%-44s %.10g, should be %.10g%s%s", what, got, want, err[0] ? ": " : "", err);
}

/* `one` over and over between two texts */
static const char *va_many(const char *before, const char *one, int times, const char *after) {
    static char text[400000];
    char *at = text + snprintf(text, sizeof text, "%s", before);
    size_t n = strlen(one);
    for (int k = 0; k < times && (size_t)(at - text) + n + strlen(after) < sizeof text; k++, at += n) memcpy(at, one, n);
    strcpy(at, after);
    return text;
}

/* `functions` functions, each one long case, and the default of each asks the next function. The voltage decides
   which case it is, or it is known to be number `known`. */
static const char *va_cases(int cases, int functions, int known) {
    static char text[400000];
    size_t n = (size_t)snprintf(text, sizeof text, "module m(a);\ninout a; electrical a; integer n;\n");
    for (int f = functions; f >= 1 && n + 64 * ((size_t)cases + 4) < sizeof text; f--) {
        n += (size_t)snprintf(text + n, sizeof text - n, "analog function real f%d; input k; integer k;\nbegin case (k)\n", f);
        for (int c = 0; c < cases; c++) n += (size_t)snprintf(text + n, sizeof text - n, "%d: f%d = %d;\n", c, f, c);
        if (f < functions) n += (size_t)snprintf(text + n, sizeof text - n, "default: f%d = f%d(k);\n", f, f + 1);
        else n += (size_t)snprintf(text + n, sizeof text - n, "default: f%d = -1;\n", f);
        n += (size_t)snprintf(text + n, sizeof text - n, "endcase end\nendfunction\n");
    }
    if (known >= 0) n += (size_t)snprintf(text + n, sizeof text - n, "analog begin n = %d; ", known);
    else n += (size_t)snprintf(text + n, sizeof text - n, "analog begin n = V(a); ");
    snprintf(text + n, sizeof text - n, "I(a) <+ 1m * f1(n); end\nendmodule\n");
    return text;
}

/* `functions` functions, each a sum of `terms`, the first of them the next function */
static const char *va_sums(int terms, int functions) {
    static char text[400000];
    size_t n = (size_t)snprintf(text, sizeof text, "module m(a);\ninout a; electrical a;\n");
    for (int f = functions; f >= 1 && n + 4 * ((size_t)terms + 40) < sizeof text; f--) {
        n += (size_t)snprintf(text + n, sizeof text - n, "analog function real f%d; input x; real x;\nf%d = ", f, f);
        if (f < functions) n += (size_t)snprintf(text + n, sizeof text - n, "f%d(x)", f + 1);
        else n += (size_t)snprintf(text + n, sizeof text - n, "x");
        for (int k = 1; k < terms; k++) n += (size_t)snprintf(text + n, sizeof text - n, "+x");
        n += (size_t)snprintf(text + n, sizeof text - n, ";\nendfunction\n");
    }
    snprintf(text + n, sizeof text - n, "analog begin I(a) <+ f1(V(a)); end\nendmodule\n");
    return text;
}

/* A module that cannot be used says why, with these words in it. */
static void va_refused(const char *what, const char *text, const char *given, const char *words) {
    VaCase c;
    bool came = va_open(&c, text, given, 99);
    va_say(!came && strstr(c.err, words), "%-44s %s", what, came ? "it was taken" : c.err);
    va_close(&c);
}

#define VA_ONE(body) "module m(a);\ninout a; electrical a;\nreal x, y, z; integer i, j, k;\nanalog begin\n" body "\nend\nendmodule\n"
#define VA_TWO(more, body) "module m(a, b);\ninout a, b; electrical a, b;\n" more "\nanalog begin\n" body "\nend\nendmodule\n"

static const char VA_DIODE[] =
    "`include \"constants.vams\"\n`include \"disciplines.vams\"\n"
    "module d(a, c);\n inout a, c; electrical a, c, ai;\n"
    " (* desc=\"Saturation current\", units=\"A\" *) parameter real is = 1e-14 from (0:inf);\n"
    " (* desc=\"Series resistance\", units=\"ohm\", type=\"instance\" *) parameter real rs = 0 from [0:inf);\n"
    " parameter real n = 1 from (0:10] exclude 5, cj = 1p, vj = 0.7, m = 0.5, tt = 0;\n"
    " aliasparam js = is;\n real vd, id, q;\n"
    " analog begin\n  vd = V(ai, c);\n  id = is * (limexp(vd / (n * $vt)) - 1);\n"
    "  if (vd < vj / 2) q = cj * vj / (1 - m) * (1 - pow(1 - vd / vj, 1 - m));\n"
    "  else q = cj * vj / (1 - m) * (1 - pow(0.5, 1 - m)) + cj * pow(0.5, -m) * ((vd - vj / 2) + m / vj * pow(vd - vj / 2, 2));\n"
    "  I(ai, c) <+ id + ddt(q + tt * id) + white_noise(2 * `P_Q * id, \"shot\");\n"
    "  if (rs > 0) I(a, ai) <+ V(a, ai) / rs; else V(a, ai) <+ 0;\n end\nendmodule\n";

static const char VA_MOS[] =
    "`include \"disciplines.vams\"\n"
    "module mos(d, g, s, b);\n inout d, g, s, b; electrical d, g, s, b, di, si;\n"
    " parameter integer type = 1 from [-1:1] exclude 0;\n parameter real vto = 0.7, kp = 1m, lambda = 0.02, gamma = 0.4, phi = 0.7;\n"
    " parameter real rd = 0, rs = 0, cox = 10f;\n real vgs, vds, vbs, vth, vov, id, t, qg; integer turned;\n"
    " analog function real root;\n  input x; real x;\n  root = 0.5 * (x + sqrt(x * x + 1e-4));\n endfunction\n"
    " analog function real swap;\n  inout x, y; real x, y; real keep;\n  begin keep = x; x = y; y = keep; swap = 1; end\n endfunction\n"
    " analog begin\n  vgs = type * V(g, si); vds = type * V(di, si); vbs = type * V(b, si); turned = 0;\n"
    "  if (vds < 0) begin vgs = vgs - vds; vbs = vbs - vds; vds = -vds; turned = 1; end\n"
    "  vth = vto + gamma * (sqrt(root(phi - vbs)) - sqrt(phi));\n  vov = root(vgs - vth);\n"
    "  if (vds < vov) id = kp * (vov - vds / 2) * vds * (1 + lambda * vds);\n"
    "  else id = kp / 2 * vov * vov * (1 + lambda * vds);\n  if (turned) id = -id;\n"
    "  qg = cox * (vgs - vth);\n  I(di, si) <+ type * id;\n  I(g, si) <+ type * ddt(qg);\n"
    "  if (rd > 0) I(d, di) <+ V(d, di) / rd; else V(d, di) <+ 0;\n"
    "  if (rs > 0) I(s, si) <+ V(s, si) / rs; else V(s, si) <+ 0;\n end\nendmodule\n";

static void va_diode_test(void) {
    VaCase c;
    double x[VA_MOST], amps[VA_MOST], volts[2] = {.65, 0};
    bool good = va_open(&c, VA_DIODE, "", 99) && va_rest(&c, volts, x, amps);
    double want = 1e-14 * (exp(.65 / VT300) - 1);
    va_say(good && fabs(amps[0] / want - 1) < 1e-9, "diode at 0.65 V                              %.10g A, should be %.10g%s%s", good ? amps[0] : NAN, want,
           c.err[0] ? ": " : "", c.err);
    va_say(good && c.shape->unknowns == 3 && c.shape->rates == 1, "without a series resistance its inner node goes  %d unknowns", good ? c.shape->unknowns : 0);
    va_say(good && c.shape->noise, "it is said to have noise sources");
    if (good) {
        const VaModule *m = va_module(c.file, 0);
        VaParam is = va_param(m, 0), rs = va_param(m, 1), n = va_param(m, 2);
        va_say(!strcmp(is.name, "is") && !strcmp(is.about, "Saturation current") && !strcmp(is.units, "A") && !is.instance,
               "what the source says about a parameter       %s: %s, %s", is.name, is.about, is.units);
        va_say(!strcmp(rs.about, "Series resistance") && rs.instance && !n.about[0] && !n.instance, "and about the next, and nothing about the third");
    }
    va_close(&c);

    /* With a resistance: the drop across it and across the junction add up. */
    good = va_open(&c, VA_DIODE, "RS=10 js=2e-14 N=1.5", 99) && va_rest(&c, volts, x, amps);
    double inside = good ? x[2] : 0, id = 2e-14 * (exp(inside / (1.5 * VT300)) - 1);
    va_say(good && c.shape->unknowns == 4 && fabs(amps[0] / id - 1) < 1e-7 && fabs((.65 - inside) / 10 / amps[0] - 1) < 1e-7,
           "with 10 ohm, set without its capitals          %.10g A through both%s%s", good ? amps[0] : NAN, c.err[0] ? ": " : "", c.err);
    double worst = 0;
    for (int k = 0; good && k < 7; k++) {
        double at[4] = {-3 + .6 * k, .1, -2.9 + .6 * k, 1e-3};
        worst = fmax(worst, va_slopes_off(&c, at));
    }
    va_say(good && worst < 1e-6, "its slopes against differences                %.2g", worst);
    va_close(&c);

    va_refused("a parameter outside its range", VA_DIODE, "rs=-1", "rs is -1");
    va_refused("a parameter that is excluded", VA_DIODE, "n=5", "n cannot be 5");
    va_refused("a parameter that is not there", VA_DIODE, "nothing=5", "no parameter called nothing");
}

static void va_mos_test(void) {
    static const struct { const char *given; double v[4], want; } at[] = {
        {"", {3, 2, 0, 0}, 0}, {"", {.3, 2, 0, -1}, 0}, {"type=-1", {-3, -2, 0, 0}, 0}, {"", {0, 2, 3, 0}, 0}, {"rd=100 rs=50", {3, 2, 0, 0}, 0}};
    for (size_t k = 0; k < sizeof at / sizeof *at; k++) {
        VaCase c;
        double x[VA_MOST], amps[VA_MOST];
        bool good = va_open(&c, VA_MOS, at[k].given, 99) && va_rest(&c, at[k].v, x, amps);
        double off = NAN, worst = NAN;
        if (good) {
            /* The same formula written out in C, with the voltages the inner nodes came to */
            double type = strstr(at[k].given, "-1") ? -1 : 1, d = at[k].v[0], s = at[k].v[2];
            if (c.shape->unknowns == 7) { d = x[4]; s = x[5]; }
            double vgs = type * (at[k].v[1] - s), vds = type * (d - s), vbs = type * (at[k].v[3] - s), way = 1;
            if (vds < 0) { vgs -= vds; vbs -= vds; vds = -vds; way = -1; }
#define ROOT(u) (.5 * ((u) + sqrt((u) * (u) + 1e-4)))
            double vth = .7 + .4 * (sqrt(ROOT(.7 - vbs)) - sqrt(.7)), vov = ROOT(vgs - vth);
            double id = vds < vov ? 1e-3 * (vov - vds / 2) * vds * (1 + .02 * vds) : .5e-3 * vov * vov * (1 + .02 * vds);
#undef ROOT
            off = fabs(amps[0] / (type * way * id) - 1);
            x[c.shape->unknowns - 1] = 1e-4;
            worst = va_slopes_off(&c, x);
        }
        va_say(good && off < 1e-7 && worst < 1e-5 && c.shape->unknowns == (k == 4 ? 7 : 5), "MOSFET %-12s %4g V %4g V %4g V %4g V   off by %.2g, slopes by %.2g%s%s",
               at[k].given, at[k].v[0], at[k].v[1], at[k].v[2], at[k].v[3], off, worst, c.err[0] ? ": " : "", c.err);
        va_close(&c);
    }
}

static void va_language_test(void) {
    va_is("whole numbers divide to whole numbers", VA_ONE("i = 7; j = 2; I(a) <+ i / j;"), "", 1, 3);
    va_is("rounding to a whole number", VA_ONE("i = 2.5; j = -2.5; I(a) <+ 10 * i - j;"), "", 1, 33);
    va_is("floor() is not a whole number", VA_ONE("x = floor(5.5) / 2; I(a) <+ x;"), "", 1, 2.5);
    va_is("ceil() neither", VA_ONE("I(a) <+ ceil(4.5) / 2;"), "", 1, 2.5);
    va_is("nor pow()", VA_ONE("I(a) <+ pow(3, 2) / 2;"), "", 1, 4.5);
    va_is("but ** of whole numbers is", VA_ONE("I(a) <+ 3 ** 2 / 2;"), "", 1, 4);
    va_is("and so are abs(), min() and max()", VA_ONE("I(a) <+ abs(-7) / 2 + min(7, 9) / 2 + max(3, 1) / 2;"), "", 1, 7);
    va_is("a sign binds before **", VA_ONE("x = 3; I(a) <+ -x ** 2;"), "", 1, 9);
    va_is("** goes from left to right", VA_ONE("x = 2; I(a) <+ x ** 3 ** 2;"), "", 1, 64);
    va_is("order of the operators", VA_ONE("I(a) <+ 2.0 + 3 * 4 - 6 / 4.0 + (7 % 4) + (1 < 2 && 3 >= 3 ? 10 : 20);"), "", 1, 25.5);
    va_is("operators on bits", VA_ONE("I(a) <+ (12 & 10) + (12 | 3) * 100 + (12 ^ 10) * 10000 + (1 << 4) + (~0 + 1);"), "", 1, 61524);
    va_is("log() is to the base of 10", VA_ONE("I(a) <+ log(100.0) + 10 * ln(exp(3.0)) + 100 * log10(1000.0);"), "", 1, 332);
    va_is("$clog2()", VA_ONE("I(a) <+ $clog2(8) + 10 * $clog2(9) + 100 * $clog2(1);"), "", 1, 43);
    va_is("numbers with a letter behind", VA_ONE("I(a) <+ 1.5k + 2M / 1K + 3e2 + 1_000;"), "", 1, 4800);
    va_is("for, while and repeat", VA_ONE("x = 0; for (i = 0; i < 5; i = i + 1) x = x + i; while (x < 20) x = x + 7; repeat (3) x = x * 2; I(a) <+ x;"), "", 1, 192);
    va_is("case", VA_ONE("i = 3; case (i) 1, 2: x = 10; 3, 4: x = 20; default: x = 30; endcase case (9) 1: y = 1; default: y = 2; endcase I(a) <+ x + y;"), "", 1, 22);
    va_is("names of texts", "module m(a); inout a; electrical a; parameter string kind = \"big\" from '{\"big\", \"small\"}; analog begin if (kind == \"small\") I(a) <+ 1; else I(a) <+ 2; end endmodule",
          "kind=\"small\"", 1, 1);
    va_is("arrays", "module m(a); inout a; electrical a; real x[0:3]; integer i; analog begin for (i = 0; i < 4; i = i + 1) x[i] = i * V(a); I(a) <+ x[1] + 10 * x[3]; end endmodule", "", 2, 62);
    va_is("a parameter that follows another", "module m(a); inout a; electrical a; parameter real p = 2, q = 3 * p; localparam real r = q + 1; analog I(a) <+ r; endmodule", "p=5", 1, 16);
    va_is("without a type it is what its value is", "module m(a); inout a; electrical a; parameter x = 7; analog I(a) <+ x / 2; endmodule", "", 1, 3);
    va_is("and with another value", "module m(a); inout a; electrical a; parameter x = 7; analog I(a) <+ x / 2; endmodule", "x=7.5", 1, 3.75);
    va_is("$param_given and $simparam",
          "module m(a); inout a; electrical a; parameter real p = 2, q = 3; analog I(a) <+ $param_given(p) + 10 * $param_given(q) + 100 * $simparam(\"nothing\", 4); endmodule", "p=2", 1, 401);
    va_refused("a number that is not one", VA_ONE("I(a) <+ 3x;"), "", "is not a number");
    va_refused("a missing semicolon", VA_ONE("x = 1\ny = 2;"), "", "test.va line 6");
    va_refused("a name nobody made", VA_ONE("I(a) <+ nobody;"), "", "nobody");
    va_refused("$fatal for a parameter",
               "module m(a); inout a; electrical a; parameter real p = 2; analog begin if (p > 1) $fatal(0, \"p is too large\"); I(a) <+ p; end endmodule", "", "p is too large");

    va_is("a macro with arguments", "`define SUM(x, y) ((x) + (y))\n`define TEN 10\n" VA_ONE("I(a) <+ `SUM(`SUM(1, 2), `TEN * 2);"), "", 1, 23);
    va_is("a macro whose value has brackets", "`define A (2.0)+1\n`define B (y)\n`define C (y)+1000\n" VA_ONE("y = 5; I(a) <+ `A + 10 * `B + `C;"), "", 1, 1058);
    va_is("a macro of nothing", "`define NOTHING(x)\n`define NONE() 4\n" VA_ONE("`NOTHING(this is not Verilog)\nI(a) <+ `NONE();"), "", 1, 4);
    va_is("a macro over several lines", "`define LONG(q) x = q; \\\n   y = x * x; // no more\n" VA_ONE("`LONG(3)\nI(a) <+ y;"), "", 1, 9);
    va_is("`ifdef and its kind", "`define ONE\n`ifdef TWO\nthis is wrong\n`elsif ONE\n`define N 1\n`else\n`define N 2\n`endif\n`ifndef ONE\n`define N 3\n`endif\n" VA_ONE("I(a) <+ `N;"), "", 1, 1);
    va_is("a file inside a file", "`include \"fine.inc\"\n" VA_ONE("I(a) <+ `TWICE(4);"), "", 1, 8);
#define VA_HEAD "module m(a);\ninout a; electrical a; real x;\nanalog begin\n"
    va_refused("100000 signs", va_many(VA_HEAD "I(a) <+ ", "~", 100000, "1; end endmodule"), "", "200 deep");
    va_refused("100000 brackets", va_many(VA_HEAD "I(a) <+ ", "(", 100000, "1; end endmodule"), "", "200 deep");
    va_refused("20000 blocks", va_many(VA_HEAD, "begin ", 20000, "end endmodule"), "", "200 deep");
    va_refused("20000 loops", va_many(VA_HEAD, "while (x) ", 20000, "; end endmodule"), "", "200 deep");
    va_refused("a sum of 100000", va_many(VA_HEAD "I(a) <+ ", "1+", 100000, "1; end endmodule"), "", "in a row");
    va_is("a sum of 800", va_many(VA_HEAD "I(a) <+ ", "1+", 799, "1; end endmodule"), "", 1, 800);
    /* One thing inside another takes room on the stack, and a function is a way to put a long thing inside a long thing. */
    va_is("a case of 250 that a voltage decides", va_cases(250, 1, -1), "", 7, 7e-3);
    va_is("its last case", va_cases(250, 1, -1), "", 249, 249e-3);
    va_is("and its default", va_cases(250, 1, -1), "", 400, -1e-3);
    va_is("a case of 990 with a known choice", va_cases(990, 1, 989), "", 1, 989e-3);
    va_is("a sum of 900 in a function", va_sums(900, 1), "", 2, 1800);
    va_is("a sum of 150 in each of 4 functions", va_sums(150, 4), "", 2, 1194);
    va_refused("900 cases that a voltage decides", va_cases(900, 1, -1), "", "inside one another");
    va_refused("the same in 4 functions", va_cases(900, 4, -1), "", "inside one another");
    va_refused("known cases in 4 functions", va_cases(900, 4, 100000), "", "inside one another");
    va_refused("a sum of 900 in each of 8 functions", va_sums(900, 8), "", "inside one another");
    va_refused("a sum of 150 in each of 45 functions", va_sums(150, 45), "", "inside one another");
    va_refused("a mistake in a file inside a file", "\n\n\n`include \"wrong.inc\"\n" VA_ONE("I(a) <+ 1;"), "", "wrong.inc line 4");
    va_refused("a file that is not there", "`include \"elsewhere.inc\"\n" VA_ONE("I(a) <+ 1;"), "", "elsewhere.inc");
}

static void va_network_test(void) {
    va_is("two branches between nodes that are one",
          "module m(a, b); inout a, b; electrical a, b, x; branch (a, x) one; branch (a, x) two; analog begin V(one) <+ 0; V(two) <+ 0; I(x, b) <+ V(x, b) / 5; end endmodule", "", 10, 2);
    va_is("the current of a branch between them is known",
          "module m(a, b); inout a, b; electrical a, b, x; branch (a, x) one; branch (a, x) two; analog begin V(one) <+ 0; I(two) <+ 3; I(x, b) <+ V(x, b) / 5 + I(two); end endmodule", "", 10, 5);
    va_refused("but not that of a voltage there",
               "module m(a, b); inout a, b; electrical a, b, x; branch (a, x) one; branch (a, x) two; analog begin V(one) <+ 0; V(two) <+ 0; I(x, b) <+ I(two); end endmodule", "", "one");
    va_is("an inner node whose voltage nobody reads",
          "module m(a, b); inout a, b; electrical a, b, x; analog begin I(a, x) <+ V(a) / 1k; V(x, b) <+ 2; end endmodule", "", 3, 3e-3);
    va_is("a voltage source with a resistance", VA_TWO("", "V(a, b) <+ 2 + 10 * I(a, b);"), "", 5, .3);
    va_is("a current that another follows", VA_TWO("electrical x;", "V(a, x) <+ 0 * I(a, x); I(x) <+ V(x) / 100; I(b) <+ -3 * I(a, x); I(a) <+ 2 * I(a, x);"), "", 5, .15);
    va_is("the later of voltage and current counts", VA_TWO("", "V(a, b) <+ 4; I(a, b) <+ 1; I(a, b) <+ 2;"), "", 5, 3);
    va_is("backwards", VA_TWO("", "I(a, b) <+ 1; I(b, a) <+ V(b, a);"), "", 5, 6);

    VaCase c;
    static const char four[] = "module m(a, b, c, d); inout a, b, c, d; electrical a, b, c, d; analog I(a, b) <+ V(a, b) * ($port_connected(d) ? 2 : 1); endmodule";
    double x[VA_MOST], amps[VA_MOST], volts[4] = {1, 0, 0, 0};
    bool good = va_open(&c, four, "", 3) && va_rest(&c, volts, x, amps);
    va_say(good && amps[0] == 1, "a port that is not connected                  %g A", good ? amps[0] : NAN);
    va_close(&c);

    static const char where[] = VA_ONE("if (analysis(\"static\")) I(a) <+ 1; else I(a) <+ 2; I(a) <+ analysis(\"ac\", \"noise\") * 10 + analysis(\"tran\") * 100;");
    double out[4], none[1] = {0}, got[3] = {0};
    good = va_open(&c, where, "", 99) && c.shape->outputs == 1;
    static const int kinds[] = {VA_STATIC, VA_TRAN, VA_AC};
    for (int k = 0; good && k < 3; k++) { va_run(c.card, c.work, none, (VaMoment){0, kinds[k]}, out, NULL); got[k] = out[0]; }
    va_say(good && got[0] == 1 && got[1] == 102 && got[2] == 12, "analysis() at rest, in time and for AC        %g %g %g", got[0], got[1], got[2]);
    va_close(&c);

    good = va_open(&c, VA_ONE("I(a) <+ V(a) + $abstime;"), "", 99);
    none[0] = 3;
    if (good) va_run(c.card, c.work, none, (VaMoment){.5, VA_TRAN}, out, NULL);
    va_say(good && out[0] == 3.5, "$abstime                                      %g", good ? out[0] : NAN);
    va_close(&c);
}

/* What a voltage decides: arms, loops, and what cannot be done there */
static void va_voltage_test(void) {
    static const char arms[] = VA_ONE("x = 1; if (V(a) > 2) begin x = V(a) * V(a); y = 3; end else if (V(a) > 1) y = V(a); else y = 0; I(a) <+ x + y;");
    va_is("three arms, the first", arms, "", 3, 12);
    va_is("the second", arms, "", 1.5, 2.5);
    va_is("the third", arms, "", .5, 1);
    static const char root[] = VA_ONE("y = 1; while (abs(y * y - V(a)) > 1e-13 * V(a)) y = 0.5 * (y + V(a) / y); I(a) <+ y;");
    va_is("a loop that a voltage ends", root, "", 7, sqrt(7));
    VaCase c;
    double at[VA_MOST] = {7}, out[4], slope[4];
    bool good = va_open(&c, root, "", 99) && va_run(c.card, c.work, at, (VaMoment){0, VA_TRAN}, out, slope);
    va_say(good && fabs(slope[0] * 2 * sqrt(7) - 1) < 1e-6, "and its slope                                 %.9g, should be %.9g", good ? slope[0] : NAN, .5 / sqrt(7));
    va_close(&c);

    va_is("a loop for nothing, last in an arm", VA_ONE("x = 0; y = 0; if (V(a) > 0) begin x = V(a); y = V(a); while (y > 1) y = y - 1; end I(a) <+ x;"), "", 5, 5);
    va_is("a loop in a loop",
          VA_ONE("x = 0; y = V(a); while (y > 0) begin z = y; while (z > 0) begin x = x + 1; z = z - 1; end y = y - 1; end I(a) <+ x;"), "", 4, 10);
    good = va_open(&c, VA_ONE("x = 0; while (V(a) > 0) x = x + 1; I(a) <+ x;"), "", 99);
    bool ended = good && va_run(c.card, c.work, at, (VaMoment){0, VA_TRAN}, out, NULL);
    va_say(good && !ended, "a loop that never ends is an error%s%s", c.err[0] ? ": " : "", c.err);
    va_close(&c);
    va_is("a current that only a loop knows", VA_TWO("real x;", "x = 10; while (V(a) > x) begin I(a, b) <+ 1; x = x + 1; end"), "", 12.5, 3);
    va_is("and one that it does not get to", VA_TWO("real x;", "x = 10; while (V(a) > x) begin I(a, b) <+ 1; x = x + 1; end I(a, b) <+ V(a, b);"),
          "", 5, 5);
    va_refused("a billion rounds of nothing", VA_ONE("repeat (1e12) ; I(a) <+ 1;"), "", "too long");
    va_refused("loops in loops", VA_ONE("repeat (100000) repeat (100000) x = x + 1; I(a) <+ x;"), "", "too long");

    /* What is a whole number and what is not */
#define VA_WHOLE(more) VA_ONE("i = 0; if (V(a) > 0) i = 3; I(a) <+ (" more ") / 2;")
    va_is("a whole number halves to a whole one", VA_WHOLE("i"), "", 5, 1);
    va_is("times 1.0 it does not", VA_WHOLE("i * 1.0"), "", 5, 1.5);
    va_is("nor 1.0 times it", VA_WHOLE("1.0 * i"), "", 5, 1.5);
    va_is("nor plus 0.0", VA_WHOLE("i + 0.0"), "", 5, 1.5);
    va_is("nor minus 0.0", VA_WHOLE("i - 0.0"), "", 5, 1.5);
    va_is("nor over 1.0", VA_WHOLE("i / 1.0"), "", 5, 1.5);
    va_is("an integer starts as a whole number", VA_TWO("integer n = 2.6;", "I(a, b) <+ n;"), "", 1, 3);
#define VA_CALL(function, body) VA_TWO("integer n; real x, list[0:3];\nanalog function real f;\n" function "\nendfunction\n", body)
    va_is("a function rounds what an integer takes", VA_CALL("input k; integer k; f = k;", "I(a, b) <+ f(2.6);"), "", 1, 3);
    va_is("and hands a real number on as one", VA_CALL("input k; real k; f = k / 2;", "I(a, b) <+ f(3);"), "", 1, 1.5);
    va_is("an integer rounds what a function returns", VA_CALL("output k; real k; begin k = 2.6; f = 0; end", "x = f(n); I(a, b) <+ n;"), "", 1, 3);
    va_is("a value of a list gets it", VA_CALL("output k; real k; begin k = 2.6; f = 0; end", "x = f(list[3]); I(a, b) <+ list[3];"), "", 1, 2.6);
    va_refused("one past the end of the list", VA_CALL("output k; real k; begin k = 2.6; f = 0; end", "x = f(list[4]); I(a, b) <+ x;"), "",
               "no value number 4");
    va_is("another name for another name", VA_TWO("parameter real r = 1; aliasparam s = r; aliasparam t = s;", "I(a, b) <+ V(a, b) / r;"),
          "t=5", 5, 1);

    va_is("a voltage in both arms", VA_TWO("", "if (V(b) > 1) V(a, b) <+ 1; else V(a, b) <+ 2 + 10 * I(a, b);"), "", 5, .3);
    va_refused("a voltage in one arm only", VA_TWO("", "if (V(b) > 1) V(a, b) <+ 1;"), "", "decides");
    va_refused("even if it is nothing", VA_TWO("electrical x;", "if (V(b) > 1) V(a, x) <+ 0; I(x, b) <+ V(x, b);"), "", "decides");
    va_refused("a rate in an arm", VA_ONE("if (V(a) > 1) I(a) <+ ddt(V(a));"), "", "ddt()");
    va_refused("idt() with a reset", VA_ONE("I(a) <+ idt(V(a), 0, V(a) > 3);"), "", "idt()");
    va_is("idt() starts where it is told to", VA_ONE("I(a) <+ idt(V(a), 5);"), "", 2, 5);
    va_is("ddx()", VA_ONE("x = pow(V(a), 3); I(a) <+ ddx(x, V(a));"), "", 2, 12);

    static const struct { const char *what, *text, *words; } notes[] = {
        {"a note on what is read before it is set", VA_ONE("I(a) <+ x + V(a); x = 1;"), "x is read before"},
        {"a note on a $fatal that a voltage decides", VA_ONE("if (V(a) > 100) $fatal(0, \"too much\"); I(a) <+ V(a);"), "too much"},
        {"a note on ddx()", VA_ONE("x = pow(V(a), 3); I(a) <+ ddx(x, V(a));"), "ddx()"},
        {"no note where there is nothing to say", VA_ONE("x = 2; I(a) <+ x * V(a);"), ""}};
    for (size_t k = 0; k < sizeof notes / sizeof *notes; k++) {
        good = va_open(&c, notes[k].text, "", 99);
        va_say(good && strstr(c.shape->note, notes[k].words) && (notes[k].words[0] || !c.shape->note[0]), "%-44s %s", notes[k].what, good ? c.shape->note : c.err);
        va_close(&c);
    }
}

/* A card belongs to every part that is set the same, and two of them may be solved at once. */
static void va_share_test(void) {
    VaCase c;
    double one[VA_MOST] = {.6, 0, .55, 0}, two[VA_MOST] = {.3, .1, .2, 0}, a[8], b[8], again[8];
    VaMoment moment = {0, VA_TRAN};
    bool good = va_open(&c, VA_DIODE, "rs=10", 99);
    double *other = good ? calloc(va_work(c.card) + 1, sizeof(double)) : NULL;
    if (other) {
        va_run(c.card, c.work, one, moment, a, NULL);
        va_run(c.card, other, two, moment, b, NULL);
        va_run(c.card, c.work, one, moment, again, NULL);
        good = !memcmp(a, again, (size_t)c.shape->outputs * sizeof *a) && a[0] != b[0];
    }
    va_say(good && other, "two parts with one card");
    free(other);
    va_close(&c);
}

static int va_test(void) {
    va_checks = va_fails = 0;
    printf("va-test: device models in Verilog-A\n\n");
    va_diode_test();
    va_mos_test();
    va_language_test();
    va_network_test();
    va_voltage_test();
    va_share_test();
    printf("\nva-test: %d checks, %d failed\n", va_checks, va_fails);
    return va_fails != 0;
}

/* ---- --va-info FILE [NAME=VALUE ...] [VOLTS ...] ---- */

static char *va_whole_file(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *text = size >= 0 && size < 32 * 1024 * 1024 ? malloc((size_t)size + 1) : NULL;
    if (text) text[fread(text, 1, (size_t)size, f)] = 0;
    fclose(f);
    return text;
}

static char *va_beside(void *path, const char *name) {
    char full[1024];
    const char *cut = strrchr(path, '/'), *back = strrchr(path, '\\');
    if (back > cut) cut = back;
    snprintf(full, sizeof full, "%.*s%s", cut ? (int)(cut - (const char *)path) + 1 : 0, (const char *)path, name);
    return va_whole_file(full);
}

static int va_info(const char *path, int more, char **given) {
    char err[400] = "", set[2000] = "";
    size_t n = 0;
    double volts[VA_MOST] = {0}, x[VA_MOST], amps[VA_MOST];
    int points = 0;
    for (int k = 0; k < more; k++) {
        if (strchr(given[k], '=')) n += (size_t)snprintf(set + n, n < sizeof set ? sizeof set - n : 0, "%s ", given[k]);
        else if (points < VA_MOST) volts[points++] = atof(given[k]);
    }
    char *text = va_whole_file(path);
    VaFile *f = text ? va_read(text, path, va_beside, (void *)path, err, sizeof err) : NULL;
    if (!f) { printf("va-info: %s\n", text ? err : "cannot open the file"); free(text); return 1; }
    int bad = 0;
    for (int k = 0; k < va_modules(f); k++) {
        const VaModule *m = va_module(f, k);
        printf("module %s(", va_name(m));
        for (int i = 0; i < va_ports(m); i++) printf("%s%s", i ? ", " : "", va_port(m, i));
        printf("), %d parameters\n", va_params(m));
        VaCard *c = va_card(m, set, va_ports(m), 300.15, err, sizeof err);
        if (!c) { printf("  %s\n", err); bad = 1; continue; }
        const VaShape *s = va_shape(c);
        printf("  %d unknowns, %d of them rates. %d outputs in %d steps%s%s%s\n", s->unknowns, s->rates, s->outputs, s->steps,
               s->noise ? ". Its noise is left out" : "", s->note[0] ? ". " : "", s->note);
        VaCase one = {.card = c, .shape = s, .work = calloc(va_work(c) + 1, sizeof(double))};
        if (points && one.work && va_rest(&one, volts, x, amps)) {
            printf("  into the ports:");
            for (int i = 0; i < s->ports; i++) printf(" %.9g", amps[i]);
            printf("\n");
        } else if (points) { printf("  no answer at these voltages\n"); bad = 1; }
        free(one.work);
        va_card_free(c);
    }
    va_free(f);
    free(text);
    return bad;
}

#endif // VA_TEST_H
