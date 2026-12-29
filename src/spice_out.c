/**
 * Circuit Playground - SPICE files written for another simulator. See spice_out.h.
 *
 * spice_deck.c hands over two sorts of lines. One that starts with '=' is SPICE already, with its nets before a tab:
 * only its names may need changing. The rest are this program's plain form, a formula source for the most part, and
 * are spelled out here. A formula is written from its steps and not from its text, since the same text means
 * different things to different programs.
 */

#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "spice_out.h"
#include "formula.h"
#include "measure.h"

static const char *const PROGRAM[] = {"Circuit Playground", "ngspice", "LTspice", "PSpice"};

/* ---- text that grows ----------------------------------------------------------------------- */

typedef struct { char *text; size_t size, room; bool failed; } Text;

static void add_some(Text *t, const char *s, size_t n) {
    if (t->failed) return;
    if (t->size + n + 1 > t->room) {
        size_t room = 2 * (t->size + n) + 256;
        char *bigger = realloc(t->text, room);
        if (!bigger) { t->failed = true; return; }
        t->text = bigger;
        t->room = room;
    }
    memcpy(t->text + t->size, s, n);
    t->size += n;
    t->text[t->size] = 0;
}

static void add(Text *t, const char *s) { add_some(t, s, strlen(s)); }

static void addf(Text *t, const char *form, ...) {
    char some[512];
    va_list more;
    va_start(more, form);
    int n = vsnprintf(some, sizeof some, form, more);
    va_end(more);
    if (n < 0 || n >= (int)sizeof some) t->failed = true;
    else add_some(t, some, (size_t)n);
}

/* The shortest way to write a number that reads back the same */
static void add_number(Text *t, double v) {
    char s[40];
    if (!isfinite(v)) v = isnan(v) ? 0 : copysign(1e300, v);
    for (int digits = 6; digits <= 17; digits++) {
        snprintf(s, sizeof s, "%.*g", digits, v);
        if (strtod(s, NULL) == v) break;
    }
    add(t, s);
}

/* ---- names --------------------------------------------------------------------------------- */

/* Nets and parts keep their names as far as every program can read them. X1.R3#ser has to become X1_R3_ser, and must
   not meet another net that was called that from the start. */
#define CHAINS 4096
typedef struct { char *from, *to; int after_from, after_to, part; } Name;
typedef struct { Name *name; int count, room; int from[CHAINS], to[CHAINS]; bool failed; } Names;

static unsigned chain(const char *s) {
    unsigned h = 5381;
    for (; *s; s++) h = h * 33 ^ (unsigned)tolower((unsigned char)*s);
    return h % CHAINS;
}

static void names_clear(Names *n) {
    for (int k = 0; k < n->count; k++) { free(n->name[k].from); free(n->name[k].to); }
    n->count = 0;
    memset(n->from, 0, sizeof n->from);         /* 0 ends a chain, so the k-th name goes by k + 1 */
    memset(n->to, 0, sizeof n->to);
}

static Name *name_find(const Names *n, const char *from) {
    for (int k = n->from[chain(from)]; k; k = n->name[k - 1].after_from)
        if (!_stricmp(n->name[k - 1].from, from)) return &n->name[k - 1];
    return NULL;
}

static bool name_taken(const Names *n, const char *to) {
    for (int k = n->to[chain(to)]; k; k = n->name[k - 1].after_to) if (!_stricmp(n->name[k - 1].to, to)) return true;
    return false;
}

static bool name_clean(const char *s, char lead) {
    if (lead && toupper((unsigned char)*s) != lead) return false;
    for (; *s; s++) if (!(isalnum((unsigned char)*s) && (unsigned char)*s < 128) && *s != '_') return false;
    return true;
}

/* What `from` is called in the new file. `lead` is the letter a part of its kind has to start with, 0 for a net. */
static const char *name_of(Names *n, const char *from, char lead) {
    const Name *known = name_find(n, from);
    if (known) return known->to;
    if (n->count == n->room) {
        int room = 2 * n->room + 64;
        Name *bigger = realloc(n->name, (size_t)room * sizeof *bigger);
        if (!bigger) { n->failed = true; return "0"; }
        n->name = bigger;
        n->room = room;
    }
    size_t length = strlen(from);
    char *own = malloc(length + 1), *to = malloc(length + 16);
    if (!own || !to) { free(own); free(to); n->failed = true; return "0"; }
    memcpy(own, from, length + 1);
    size_t at = 0;
    if (lead && toupper((unsigned char)*from) != lead) to[at++] = lead;
    for (const char *s = from; *s; s++) {
        unsigned char c = (unsigned char)*s;
        to[at++] = c < 128 && isalnum(c) ? (char)c : c == '+' ? 'p' : c == '-' ? 'n' : '_';
    }
    to[at] = 0;
    for (int again = 2; name_taken(n, to); again++) snprintf(to + at, 12, "_%d", again);
    unsigned f = chain(own), t = chain(to);
    n->name[n->count] = (Name){own, to, n->from[f], n->to[t], -1};
    n->from[f] = n->to[t] = ++n->count;
    return to;
}

/* ---- what is being written ----------------------------------------------------------------- */

/* Functions that the other program lacks, or has under a name that means something else there. The ones a section uses
   are written at its top. */
enum { H_TRUNC, H_MOD, H_ROUND, H_POW, H_ATAN2, H_ASINH, H_ACOSH, H_ATANH, H_HYPOT, H_LIMIT, HELPERS };
#define ROOT "sqrt(a*a + b*b)"
#define NEAREST "sgn(a)*floor(abs(a) + 0.5)"
#define MIDDLE "min(max(a, min(b, c)), max(b, c))"
static const struct { const char *head, *body[4]; } HELPER[HELPERS] = {
    [H_TRUNC] = {"cp_trunc(a)", {0, "(a < 0 ? ceil(a) : floor(a))", "int(a)", "if(a < 0, ceil(a), floor(a))"}},
    [H_MOD] = {"cp_mod(a,b)", {0, "a - b*(a/b < 0 ? ceil(a/b) : floor(a/b))", "a - b*int(a/b)",
                                "a - b*if(a/b < 0, ceil(a/b), floor(a/b))"}},
    [H_ROUND] = {"cp_round(a)", {0, NEAREST, NEAREST, NEAREST}},
    [H_POW] = {"cp_pow(a,b)", {0, "pow(a, b)", "pow(a, b)",
                                "if(a >= 0, pwr(a, b), if(b == floor(b), if(b/2 == floor(b/2), 1, -1)*pwr(a, b), 0))"}},
    [H_ATAN2] = {"cp_atan2(a,b)",
                 {0, "(b > 0 ? atan(a/b) : (b < 0 ? (a < 0 ? atan(a/b) - 3.141592653589793 : atan(a/b) + 3.141592653589793)"
                     " : 1.5707963267948966*sgn(a)))", "atan2(a, b)", "atan2(a, b)"}},
    [H_ASINH] = {"cp_asinh(a)", {0, "asinh(a)", "asinh(a)", "sgn(a)*log(abs(a) + sqrt(a*a + 1))"}},
    [H_ACOSH] = {"cp_acosh(a)", {0, "acosh(a)", "acosh(a)", "log(max(1, a) + sqrt(max(0, a*a - 1)))"}},
    [H_ATANH] = {"cp_atanh(a)", {0, "atanh(a)", "atanh(a)", "0.5*log((1 + a)/(1 - a))"}},
    [H_HYPOT] = {"cp_hypot(a,b)", {0, ROOT, ROOT, ROOT}},
    [H_LIMIT] = {"cp_middle(a,b,c)", {0, MIDDLE, MIDDLE, MIDDLE}},
};

typedef struct {
    SpiceKind to;
    Text out, body, line, left;
    int lefts;
    Names *nets, *parts;
    bool used[HELPERS];
    int runs;                   /* the analyses that the file asks for, a bit each */
    bool looked;                /* there is a .probe with names */
} Out;

static void leave(Out *o, const char *form, ...) {
    char what[600];
    va_list more;
    va_start(more, form);
    vsnprintf(what, sizeof what, form, more);
    va_end(more);
    for (char *s = what; *s; s++) if (*s == '\n') *s = ' ';
    size_t n = strlen(what);
    for (const char *s = o->left.text; s && *s; s += strcspn(s, "\n"), s += *s == '\n')
        if (strcspn(s, "\n") == n && !memcmp(s, what, n)) return;
    if (o->lefts++) add(&o->left, "\n");
    add(&o->left, what);
}

/* Adds a line to `t`, carried on below at a blank where it gets long. */
#define WIDE 100
static void add_line(Text *t, const char *s, const char *carry) {
    size_t left = strlen(s), in = 0;
    while (left + in > WIDE) {
        size_t cut = WIDE - in;
        while (cut > 0 && s[cut] != ' ') cut--;
        if (!cut) for (cut = WIDE - in; cut < left && s[cut] != ' '; ) cut++;
        if (cut >= left) break;
        add_some(t, s, cut);
        add(t, "\n");
        add(t, carry);
        s += cut + 1;
        left -= cut + 1;
        in = strlen(carry);
    }
    add(t, s);
    add(t, "\n");
}

/* Puts the line made up so far into the section. */
static void finish(Out *o) {
    if (o->line.size) add_line(&o->body, o->line.text, "+ ");
    if (o->line.text) o->line.text[0] = 0;
    o->line.size = 0;
}

/* ---- formulas ------------------------------------------------------------------------------ */

/* How tightly what was written holds together, so that brackets go only where they are needed */
enum { SUM = 1, PRODUCT, ATOM };

static const char *seen_through(Out *o, const char *part);
static void condition(Out *o, const Formula *f, int k);

static void value(Out *o, const Formula *f, int k, int least);

static void arguments(Out *o, const Formula *f, const char *name, const int *step, int n) {
    add(&o->line, name);
    add(&o->line, "(");
    for (int j = 0; j < n; j++) {
        if (j) add(&o->line, ", ");
        value(o, f, step[j], SUM);
    }
    add(&o->line, ")");
}

static void helper(Out *o, const Formula *f, int which, const int *step, int n) {
    char name[24];
    size_t length = strcspn(HELPER[which].head, "(");
    snprintf(name, sizeof name, "%.*s", (int)length, HELPER[which].head);
    o->used[which] = true;
    arguments(o, f, name, step, n);
}

static void reading(Out *o, const FormulaInput *in) {
    Text *t = &o->line;
    if (in->current) { add(t, "I("); add(t, seen_through(o, in->a)); add(t, ")"); return; }
    const char *a = name_of(o->nets, in->a, 0), *b = in->b[0] ? name_of(o->nets, in->b, 0) : "0";
    if (!strcmp(a, b)) { add(t, "0"); return; }
    if (!strcmp(a, "0")) { add(t, "(-V("); add(t, b); add(t, "))"); return; }
    add(t, "V(");
    add(t, a);
    if (strcmp(b, "0")) { add(t, ","); add(t, b); }
    add(t, ")");
}

/* Writes the choice between two texts that are already known, or opens one between two steps. */
static void choice(Out *o, const Formula *f, int test, int yes, int no) {
    Text *t = &o->line;
    bool marks = o->to == SPICE_NGSPICE;        /* it has no if() */
    add(t, marks ? "(" : "if(");
    condition(o, f, test);
    add(t, marks ? " ? " : ", ");
    if (yes < 0) add(t, "1");
    else value(o, f, yes, SUM);
    add(t, marks ? " : " : ", ");
    if (no < 0) add(t, "0");
    else value(o, f, no, SUM);
    add(t, ")");
}

static void lookup(Out *o, const Formula *f, const FormulaNode *n) {
    Text *t = &o->line;
    const double *p = n->point;
    int count = n->points;
    if (count == 1) { add(t, "("); add_number(t, p[1]); add(t, ")"); return; }
    if (o->to == SPICE_NGSPICE) {               /* its own goes on in a straight line past the last points */
        add(t, "pwl(min(max(");
        value(o, f, n->a, SUM);
        add(t, ", ");
        add_number(t, p[0]);
        add(t, "), ");
        add_number(t, p[2 * count - 2]);
        add(t, ")");
    } else {
        add(t, "table(");
        value(o, f, n->a, SUM);
    }
    for (int k = 0; k < 2 * count; k++) { add(t, k % 2 ? "," : ", "); add_number(t, p[k]); }
    add(t, ")");
}

static bool fixed(const Formula *f, int k, double *v) {
    FormulaNode n = formula_node(f, k);
    *v = n.value;
    return n.op == F_NUMBER;
}

static void value(Out *o, const Formula *f, int k, int least) {
    static const char *const CALL[F_OPS][4] = {
        [F_ABS] = {0, "abs", "abs", "abs"}, [F_EXP] = {0, "exp", "exp", "exp"}, [F_LN] = {0, "ln", "ln", "log"},
        [F_LOG10] = {0, "log10", "log10", "log10"}, [F_SIN] = {0, "sin", "sin", "sin"}, [F_COS] = {0, "cos", "cos", "cos"},
        [F_TAN] = {0, "tan", "tan", "tan"}, [F_ASIN] = {0, "asin", "asin", "asin"}, [F_ACOS] = {0, "acos", "acos", "acos"},
        [F_ATAN] = {0, "atan", "atan", "atan"}, [F_ATAN2] = {0, 0, "atan2", "atan2"}, [F_SINH] = {0, "sinh", "sinh", "sinh"},
        [F_COSH] = {0, "cosh", "cosh", "cosh"}, [F_TANH] = {0, "tanh", "tanh", "tanh"}, [F_ASINH] = {0, "asinh", "asinh", 0},
        [F_ACOSH] = {0, "acosh", "acosh", 0}, [F_ATANH] = {0, "atanh", "atanh", 0}, [F_SGN] = {0, "sgn", "sgn", "sgn"},
        [F_STEP] = {0, "u", "u", "stp"}, [F_RAMP] = {0, "uramp", "uramp", 0}, [F_FLOOR] = {0, "floor", "floor", "floor"},
        [F_CEIL] = {0, "ceil", "ceil", "ceil"}, [F_TRUNC] = {0, 0, "int", 0}, [F_MIN] = {0, "min", "min", "min"},
        [F_MAX] = {0, "max", "max", "max"}, [F_POW] = {0, "pow", "pow", 0}, [F_PWR] = {0, 0, "pwr", "pwr"},
        [F_PWRS] = {0, 0, "pwrs", "pwrs"},
    };
    FormulaNode n = formula_node(f, k);
    SpiceKind to = o->to;
    Text *t = &o->line;
    int step[3] = {n.a, n.b, n.c}, takes = formula_takes(n.op);
    double x, y;
    int level = n.op == F_ADD || n.op == F_SUB || n.op == F_NEG || (n.op == F_NUMBER && n.value < 0) ? SUM :
                n.op == F_MUL || n.op == F_DIV ? PRODUCT : ATOM;
    if (level < least) add(t, "(");
    if (CALL[n.op][to]) arguments(o, f, CALL[n.op][to], step, takes);
    else switch (n.op) {
        case F_NUMBER: add_number(t, n.value); break;
        case F_INPUT: { const FormulaInput *list; formula_inputs(f, &list); reading(o, &list[n.a]); break; }
        case F_TIME: add(t, "time"); break;
        case F_TEMP: add(t, to == SPICE_NGSPICE ? "temper" : "temp"); break;
        case F_ADD: case F_SUB: value(o, f, n.a, SUM); add(t, n.op == F_ADD ? " + " : " - "); value(o, f, n.b, PRODUCT); break;
        case F_MUL: case F_DIV: value(o, f, n.a, PRODUCT); add(t, n.op == F_MUL ? "*" : "/"); value(o, f, n.b, ATOM); break;
        case F_NEG: add(t, "-"); value(o, f, n.a, PRODUCT); break;
        case F_LESS: case F_LESS_EQ: case F_SAME: case F_AND: case F_OR: case F_NOT: choice(o, f, k, -1, -1); break;
        case F_IF:
            if (fixed(f, n.a, &x)) value(o, f, x != 0 ? n.b : n.c, ATOM);
            else choice(o, f, n.a, n.b, n.c);
            break;
        case F_SQRT:                            /* nothing below zero, where the others stop or give NaN */
            add(t, "sqrt(max(0, ");
            value(o, f, n.a, SUM);
            add(t, "))");
            break;
        case F_RAMP: add(t, "max(0, "); value(o, f, n.a, SUM); add(t, ")"); break;
        case F_PWR: add(t, "pow(abs("); value(o, f, n.a, SUM); add(t, "), "); value(o, f, n.b, SUM); add(t, ")"); break;
        case F_PWRS:                            /* its pwr() is this one, but only there */
            add(t, "sgn(");
            value(o, f, n.a, SUM);
            add(t, ")*pow(abs(");
            value(o, f, n.a, SUM);
            add(t, "), ");
            value(o, f, n.b, SUM);
            add(t, ")");
            break;
        case F_POW:                             /* pwr() there drops the sign and pwrs() keeps it */
            if (fixed(f, n.b, &x) && x == floor(x)) arguments(o, f, fmod(x, 2) != 0 ? "pwrs" : "pwr", step, 2);
            else helper(o, f, H_POW, step, 2);
            break;
        case F_LIMIT:
            if (fixed(f, n.b, &x) && fixed(f, n.c, &y)) {
                add(t, "min(max(");
                value(o, f, n.a, SUM);
                add(t, ", ");
                add_number(t, fmin(x, y));
                add(t, "), ");
                add_number(t, fmax(x, y));
                add(t, ")");
            } else helper(o, f, H_LIMIT, step, 3);
            break;
        case F_TABLE: lookup(o, f, &n); break;
        case F_MOD: helper(o, f, H_MOD, step, 2); break;
        case F_ATAN2: helper(o, f, H_ATAN2, step, 2); break;
        case F_ASINH: helper(o, f, H_ASINH, step, 1); break;
        case F_ACOSH: helper(o, f, H_ACOSH, step, 1); break;
        case F_ATANH: helper(o, f, H_ATANH, step, 1); break;
        case F_HYPOT: helper(o, f, H_HYPOT, step, 2); break;
        case F_ROUND: helper(o, f, H_ROUND, step, 1); break;
        case F_TRUNC: helper(o, f, H_TRUNC, step, 1); break;
        default: o->line.failed = true; break;
    }
    if (level < least) add(t, ")");
}

/* Something that is true or not. Outside if() PSpice has no such thing. */
static void condition(Out *o, const Formula *f, int k) {
    FormulaNode n = formula_node(f, k);
    Text *t = &o->line;
    bool words = o->to == SPICE_NGSPICE;
    switch (n.op) {
        case F_LESS: case F_LESS_EQ: case F_SAME:
            value(o, f, n.a, SUM);
            add(t, n.op == F_LESS ? " < " : n.op == F_SAME ? " == " : " <= ");
            value(o, f, n.b, SUM);
            break;
        case F_AND: case F_OR:
            add(t, "(");
            condition(o, f, n.a);
            add(t, n.op == F_AND ? words ? ") && (" : ") & (" : words ? ") || (" : ") | (");
            condition(o, f, n.b);
            add(t, ")");
            break;
        case F_NOT:
            add(t, o->to == SPICE_PSPICE ? "~(" : "!(");
            condition(o, f, n.a);
            add(t, ")");
            break;
        default: value(o, f, k, SUM); add(t, " != 0"); break;
    }
}

/* ---- the lines of a section ---------------------------------------------------------------- */

typedef struct {
    char *name, *net, *rest;    /* net: the first of them, each ended by a zero */
    int nets;
    char lead;                  /* the letter it needs */
    Formula *formula;
    const FormulaInput *input;  /* the one thing a plain controlled source reads */
    double gain;
    bool kept, amps, read;      /* read: some formula wants its current */
} Part;

static const char *next_word(const char *s) { return s + strlen(s) + 1; }

/* The first word of what is at *s, cut off there, or NULL at the end */
static char *cut_word(char **s) {
    char *from = *s + strspn(*s, " ");
    if (!*from) return NULL;
    char *end = from + strcspn(from, " ");
    *s = end + (*end != 0);
    *end = 0;
    return from;
}

/* gain * V(a,b) or gain * I(x) and nothing else is a part that all of them have. */
static void look_for_gain(Part *p) {
    const FormulaInput *list;
    FormulaNode n = formula_node(p->formula, formula_size(p->formula) - 1);
    int at = -1;
    p->gain = 1;
    if (n.op == F_INPUT) at = n.a;
    else if (n.op == F_MUL && fixed(p->formula, n.a, &p->gain)) {
        n = formula_node(p->formula, n.b);
        if (n.op == F_INPUT) at = n.a;
    }
    formula_inputs(p->formula, &list);
    if (at >= 0) p->input = &list[at];
}

/* Takes a line apart. False for one that is no part. */
static bool take_part(Out *o, char *line, Part *p) {
    char err[120];
    memset(p, 0, sizeof *p);
    p->kept = *line == '=';
    if (*line == '.' || !strncmp(line, "=.", 2) || !strncmp(line, "=*", 2)) return false;
    char *at = line + p->kept;
    p->rest = p->kept ? strchr(at, '\t') : NULL;
    if (p->rest) *p->rest++ = 0;
    p->name = cut_word(&at);
    if (!p->name) return false;
    p->lead = (char)toupper((unsigned char)*p->name);
    p->net = at;
    if (p->kept) {
        char *to = p->net;                      /* the nets one after another, whatever was between them */
        for (char *w; (w = cut_word(&at)); p->nets++) { size_t n = strlen(w) + 1; memmove(to, w, n); to += n; }
        return true;
    }
    if (!cut_word(&at) || !cut_word(&at)) return false;
    p->nets = 2;
    p->rest = at;
    bool volts = !strncmp(at, "VOLTS=", 6);
    p->amps = !strncmp(at, "AMPS=", 5);
    if (!volts && !p->amps) return true;
    p->rest = at + (volts ? 6 : 5);
    p->formula = formula_parse(p->rest, NULL, NULL, err, sizeof err);
    if (!p->formula) { leave(o, "%s: %s", p->name, err); return false; }
    look_for_gain(p);
    if (p->input) p->lead = p->input->current ? p->amps ? 'F' : 'H' : p->amps ? 'G' : 'E';
    else p->lead = o->to != SPICE_PSPICE ? 'B' : p->amps ? 'G' : 'E';
    return true;
}

static Part *section_part;      /* those of the section being written, by the number in the table of names */

/* The source whose current a formula reads: the part itself, or the one put in series with it. Only a voltage source has
   a current that all of them can read. */
static const char *seen_through(Out *o, const char *part) {
    const Name *n = name_find(o->parts, part);
    if (!n || n->part < 0) { leave(o, "the current of %s, which is not there", part); return name_of(o->parts, part, 'V'); }
    if (section_part[n->part].lead == 'V') return n->to;
    char sense[300];
    snprintf(sense, sizeof sense, "V%.250s#amps", part);
    return name_of(o->parts, sense, 'V');
}

static void add_nets(Out *o, const Part *p) {
    const char *net = p->net;
    for (int k = 0; k < p->nets; k++, net = next_word(net)) {
        bool under = *net == '[';               /* the substrate of a PSpice transistor */
        char bare[300];
        snprintf(bare, sizeof bare, "%.*s", (int)(strlen(net) - 2 * under), net + under);
        add(&o->line, under ? " [" : " ");
        if (!k && p->read && p->lead != 'V') {
            char inner[300];
            snprintf(inner, sizeof inner, "%.250s#amps", p->name);
            add(&o->line, name_of(o->nets, inner, 0));
        } else add(&o->line, name_of(o->nets, bare, 0));
        if (under) add(&o->line, "]");
    }
}

static void write_part(Out *o, Part *p) {
    Text *t = &o->line;
    const char *name = name_of(o->parts, p->name, p->lead);
    if (p->read && p->lead != 'V' && p->nets) {
        char inner[300];
        snprintf(inner, sizeof inner, "%.250s#amps", p->name);
        add(t, seen_through(o, p->name));
        addf(t, " %s ", name_of(o->nets, p->net, 0));
        add(t, name_of(o->nets, inner, 0));
        add(t, " 0");
        finish(o);
    }
    add(t, name);
    if (!p->kept && p->lead == 'K') {           /* its two words are parts */
        const char *one = p->net, *two = next_word(one);
        addf(t, " %s", name_of(o->parts, one, 'L'));
        addf(t, " %s %s", name_of(o->parts, two, 'L'), p->rest);
        finish(o);
        return;
    }
    if (!p->kept && p->lead == 'T') {           /* a line with both its shields on the ground */
        const char *one = p->net, *two = next_word(one);
        char *at = p->rest;
        const char *z0 = cut_word(&at), *td = cut_word(&at);
        addf(t, " %s 0", name_of(o->nets, one, 0));
        addf(t, " %s 0 Z0=%s TD=%s", name_of(o->nets, two, 0), z0 ? z0 : "50", td ? td : "0");
        finish(o);
        return;
    }
    add_nets(o, p);
    if (p->kept) { if (p->rest && *p->rest) { add(t, " "); add(t, p->rest); } }
    else if (p->input) {
        if (p->input->current) addf(t, " %s ", seen_through(o, p->input->a));
        else {
            addf(t, " %s", name_of(o->nets, p->input->a, 0));
            addf(t, " %s ", p->input->b[0] ? name_of(o->nets, p->input->b, 0) : "0");
        }
        add_number(t, p->gain);
    } else if (p->formula) {
        add(t, o->to == SPICE_PSPICE ? " VALUE={" : p->amps ? " I=" : " V=");
        value(o, p->formula, formula_size(p->formula) - 1, SUM);
        if (o->to == SPICE_PSPICE) add(t, "}");
    } else {
        char *at = p->rest;
        const char *first = cut_word(&at);
        add(t, " ");
        if (p->lead == 'G') {                   /* two more nets and the gain */
            const char *second = cut_word(&at), *gain = cut_word(&at);
            addf(t, "%s ", name_of(o->nets, first ? first : "0", 0));
            addf(t, "%s %s", name_of(o->nets, second ? second : "0", 0), gain ? gain : "0");
        } else {
            add(t, first ? first : "0");
            const char *word = cut_word(&at), *start = cut_word(&at);
            if (word && !_stricmp(word, "IC") && start) addf(t, " IC=%s", start);
            else if (word) leave(o, "%s of %s", word, p->name);
        }
        if (p->lead == 'L' && o->to == SPICE_LTSPICE) add(t, " Rser=0");        /* a milliohm if nothing is said */
    }
    finish(o);
}

/* A line that is no part */
/* The nets that the file asks to see. LTspice keeps them all, and so does PSpice if it is not told which. */
static void write_looks(Out *o, char *at) {
    static const char *const run[] = {"tran", "ac", "dc"};
    if (o->to == SPICE_LTSPICE) return;
    for (int k = 0; k < 3; k++) {
        if (o->to == SPICE_NGSPICE && !(o->runs & 1 << k)) continue;
        if (o->to == SPICE_NGSPICE) { add(&o->line, ".print "); add(&o->line, run[k]); }
        else add(&o->line, ".probe");
        for (const char *s = at + strspn(at, " "); *s; s += strcspn(s, " "), s += strspn(s, " ")) {
            char name[300];
            snprintf(name, sizeof name, "%.*s", (int)strcspn(s, " "), s);
            add(&o->line, o->to == SPICE_NGSPICE ? " v(" : " V([");
            add(&o->line, name_of(o->nets, name, 0));
            add(&o->line, o->to == SPICE_NGSPICE ? ")" : "])");
        }
        finish(o);
        if (o->to == SPICE_PSPICE) { o->looked = true; break; }
    }
}

/* ---- measurements -------------------------------------------------------------------------- */

#define WORD "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_"
typedef struct { Out *o; bool one_alone; const char *lacks; } Retell;

/* A formula with the names of the new file. They do not change its functions, which every program calls the same here. */
static bool retell(void *context, char *text, size_t room) {
    Retell *r = context;
    Text to = {0};
    for (const char *s = text; *s; ) {
        const char kind = (char)toupper((unsigned char)*s);
        const bool begins = s == text || !(isalnum((unsigned char)s[-1]) || s[-1] == '_');
        const size_t n = begins && (kind == 'V' || kind == 'I') && s[1] == '(' ? strcspn(s + 2, ")") : 0;
        char name[2][200] = {"", ""};
        if (!n || s[2 + n] != ')' || n >= sizeof name[0]) {
            const size_t word = begins && isalpha((unsigned char)*s) && !(s > text && s[-1] == '.') ? strspn(s, WORD) : 0;
            if (word && s[word + strspn(s + word, " ")] != '(' && r->one_alone && _strnicmp(s, "time", word > 4 ? word : 4)) {
                r->lacks = "one measurement can use another there only with PARAM";
                break;
            }
            add_some(&to, s, word ? word : 1);
            s += word ? word : 1;
            continue;
        }
        const size_t first = strcspn(s + 2, kind == 'V' ? ",)" : "#)");
        snprintf(name[0], sizeof name[0], "%.*s", (int)first, s + 2);
        if (first < n) snprintf(name[1], sizeof name[1], "%.*s", (int)(n - first - 1), s + 3 + first);
        s += 3 + n;
        if (kind == 'V') {
            const char *a = name_of(r->o->nets, name[0], 0), *b = name[1][0] ? name_of(r->o->nets, name[1], 0) : NULL;
            const bool two = b && r->o->to == SPICE_NGSPICE;
            add(&to, two ? "(V(" : "V(");
            add(&to, a);
            if (b) { add(&to, two ? ")-V(" : ","); add(&to, b); }
            add(&to, two ? "))" : ")");
            continue;
        }
        const Name *part = name_find(r->o->parts, name[0]);
        if (!part) r->lacks = "the current of a part that the new file does not have";
        else if (r->o->to == SPICE_NGSPICE && toupper((unsigned char)part->to[0]) != 'V') r->lacks = "the current of a part that is no voltage source";
        else { add(&to, "I"); add(&to, name[1]); add(&to, "("); add(&to, part->to); add(&to, ")"); }
        if (r->lacks) break;
    }
    if (to.failed) r->o->line.failed = true;
    else if (!r->lacks && to.size < room) memcpy(text, to.text ? to.text : "", to.size + 1);
    const bool fits = to.size < room;
    free(to.text);
    return fits && !r->lacks;
}

/* ngspice reads one voltage as it is, and more than that only inside par() */
static void one_value(Text *t, const char *s) {
    char *end;
    double v;
    (void)strtod(s, &end);
    if (*end && formula_constant(s, NULL, NULL, &v, NULL, 0)) { add_number(t, v); return; }      /* an event there needs a number */
    const size_t n = toupper((unsigned char)*s) == 'V' || toupper((unsigned char)*s) == 'I' ? strcspn(s, ")") : 0;
    const bool alone = !*end || (n && s[1] == '(' && !s[n + (s[n] != 0)]);
    add(t, alone ? "" : "par('");
    add(t, s);
    add(t, alone ? "" : "')");
}

static void one_mark(Text *t, const char *word, const MeasureMark *m, bool val) {
    static const char *const way[] = {" cross=", " rise=", " fall="};
    if (!m->set) return;
    add(t, " ");
    if (*m->at) { add(t, *word == 'w' ? "" : word); add(t, " at="); add(t, m->at); return; }
    add(t, word);
    add(t, " ");
    one_value(t, m->left);
    add(t, val ? " val=" : "=");
    one_value(t, m->right);
    if (*m->count || m->way != PASS_ANY) { add(t, way[m->way]); add(t, *m->count ? m->count : "1"); }
    if (*m->after) { add(t, " td="); add(t, m->after); }
}

/* What keeps it from being said in ngspice, or NULL. Over frequency it takes the real part where this program takes the size. */
static const char *not_there(const Out *o, const Measure *m) {
    if (m->of != MEASURE_TRAN && !(m->of == MEASURE_ANY && o->runs & 1)) return "only what is measured over time means the same there";
    if (m->kind == MEASURE_DERIV) return "it has no slope at a moment";
    if (m->kind != MEASURE_SPAN && m->stop.set) return "it has no window between two events";
    if (m->kind == MEASURE_SPAN && (strpbrk(m->start.right, "VvIi") || strpbrk(m->stop.right, "VvIi"))) return "an event there is a crossing of a fixed level";
    return NULL;
}

static void write_measure(Out *o, const char *line) {
    static const char *const word[] = {"find", "deriv", "when", "param", "avg", "rms", "integ", "max", "min", "pp", "max_at", "min_at", "trig"};
    Text *t = &o->line;
    Measure *m = malloc(sizeof *m);
    char why[120] = "", said[MEASURE_LINE];
    Retell r = {.o = o};
    if (!m) { t->failed = true; return; }
    if (!measure_parse(line, m, why, sizeof why)) { leave(o, ".meas %s: %s", line, why); goto done; }
    const char *lacks = o->to == SPICE_PSPICE ? "measurements are not written for it" : NULL;
    if (o->to == SPICE_LTSPICE && (m->kind == MEASURE_MAX_AT || m->kind == MEASURE_MIN_AT)) lacks = "it has no word for the place of a peak";
    if (o->to == SPICE_NGSPICE) { lacks = not_there(o, m); r.one_alone = m->kind != MEASURE_PARAM; }
    if (!lacks && !measure_each(m, retell, &r)) lacks = r.lacks ? r.lacks : "a formula in it is too long";
    if (lacks) { leave(o, ".meas %s: %s", line, lacks); goto done; }
    add(t, ".meas ");
    if (o->to == SPICE_LTSPICE) { measure_write(m, said, sizeof said); add(t, said); }
    else {
        addf(t, "tran %s", m->name);
        if (m->kind == MEASURE_PARAM) { add(t, " param='"); add(t, m->what); add(t, "'"); }
        else if (m->kind != MEASURE_WHEN && m->kind != MEASURE_SPAN) { addf(t, " %s ", word[m->kind]); one_value(t, m->what); }
        one_mark(t, m->kind == MEASURE_SPAN ? "trig" : "when", &m->start, m->kind == MEASURE_SPAN);
        one_mark(t, "targ", &m->stop, true);
        if (*m->from) { add(t, " from="); add(t, m->from); }
        if (*m->to) { add(t, " to="); add(t, m->to); }
    }
    finish(o);
done:
    free(m);
}

static void write_other(Out *o, char *line) {
    Text *t = &o->line;
    if (!strncmp(line, "=.m\t", 4)) { write_measure(o, line + 4); return; }
    if (!strncmp(line, ".look ", 6)) { write_looks(o, line + 6); return; }
    if (!strncmp(line, "=.\t.tran", 8)) o->runs |= 1;
    if (!strncmp(line, "=.\t.ac", 6)) o->runs |= 2;
    if (!strncmp(line, "=.\t.dc", 6)) o->runs |= 4;
    if (!strncmp(line, "=*\t", 3)) add_line(&o->body, line + 3, "* ");
    else if (!strncmp(line, "=.\t", 3)) {
        if (strncmp(line + 3, ".dc ", 4) && strncmp(line + 3, ".step ", 6)) add(t, line + 3);
        else {                                  /* names the sources that it steps */
            char *at = line + 3;
            for (char *w; (w = cut_word(&at)); ) {
                const Name *n = name_find(o->parts, w);
                if (t->size) add(t, " ");
                add(t, n ? n->to : w);
            }
        }
        finish(o);
    } else if (!strncmp(line, ".ic ", 4)) {
        char *at = line + 4;
        const char *net = cut_word(&at), *start = cut_word(&at);
        if (net && start) { add(t, ".ic V("); add(t, name_of(o->nets, net, 0)); addf(t, ")=%s", start); finish(o); }
    } else if (!strncmp(line, ".option ", 8)) leave(o, "the setting %s, which only this program has", line + 8);
}

/* Everything between .subckt and .ends, or the circuit itself */
static void write_section(Out *o, char *text) {
    int lines = 1, parts = 0;
    for (const char *s = text; *s; s++) lines += *s == '\n';
    char **line = malloc((size_t)lines * sizeof *line);
    Part *part = calloc((size_t)lines, sizeof *part);
    int *which = malloc((size_t)lines * sizeof *which);
    char *head = NULL;
    if (!line || !part || !which) { o->out.failed = true; goto done; }
    names_clear(o->nets);
    names_clear(o->parts);
    memset(o->used, 0, sizeof o->used);
    lines = 0;
    for (char *s = text; *s; ) {
        char *end = s + strcspn(s, "\n");
        bool last = !*end;
        *end = 0;
        if (*s && !strncmp(s, "=.subckt ", 9)) head = s + 1;
        else if (*s) {
            bool other = *s == '.' || !strncmp(s, "=.", 2) || !strncmp(s, "=*", 2);
            which[lines] = -1;
            if (other) line[lines++] = s;
            else if (take_part(o, s, &part[parts])) { which[lines] = parts++; line[lines++] = s; }
        }
        s = end + !last;
    }
    section_part = part;

    /* Names that can stay as they are go first, and the others make way for them. */
    name_of(o->nets, "0", 0);
    for (int pass = 0; pass < 2; pass++) {
        char *at = head;
        for (char *w = head ? strchr(head, ' ') : NULL; w && *w; w = at) {      /* the pins, after .subckt and the name */
            at = w + 1 + strcspn(w + 1, " ");
            char pin[300];
            snprintf(pin, sizeof pin, "%.*s", (int)(at - w - 1), w + 1);
            if (w != strchr(head, ' ') && (pass || name_clean(pin, 0))) name_of(o->nets, pin, 0);
        }
        for (int k = 0; k < parts; k++) {
            Part *p = &part[k];
            const char *net = p->net;
            if (pass || name_clean(p->name, p->lead)) {
                name_of(o->parts, p->name, p->lead);
                Name *n = name_find(o->parts, p->name);
                if (n && n->part < 0) n->part = k;
            }
            for (int j = 0; j < p->nets && (p->kept || p->lead != 'K'); j++, net = next_word(net))
                if (*net != '[' && name_clean(net, 0)) name_of(o->nets, net, 0);
        }
    }
    for (int k = 0; k < parts; k++) {
        const FormulaInput *list;
        int n = part[k].formula ? formula_inputs(part[k].formula, &list) : 0;
        for (int j = 0; j < n; j++) {
            const Name *seen = list[j].current ? name_find(o->parts, list[j].a) : NULL;
            if (seen && seen->part >= 0) part[seen->part].read = true;
        }
    }

    for (int k = 0; k < lines; k++) {
        if (which[k] >= 0) write_part(o, &part[which[k]]);
        else write_other(o, line[k]);
    }
    if (head) {
        char *at = head;
        for (int k = 0; ; k++) {
            char *w = cut_word(&at);
            if (!w) break;
            if (k) add(&o->line, " ");
            add(&o->line, k < 2 ? w : name_of(o->nets, w, 0));
        }
        if (o->line.size) add_line(&o->out, o->line.text, "+ ");
        o->line.size = 0;
    }
    for (int k = 0; k < HELPERS; k++) {
        if (!o->used[k]) continue;
        add(&o->line, ".func ");
        add(&o->line, HELPER[k].head);
        add(&o->line, " {");
        add(&o->line, HELPER[k].body[o->to]);
        add(&o->line, "}");
        add_line(&o->out, o->line.text, "+ ");
        o->line.size = 0;
    }
    if (o->body.size) add_some(&o->out, o->body.text, o->body.size);
    o->body.size = 0;
    if (head) add(&o->out, ".ends\n");
done:
    for (int k = 0; part && k < parts; k++) formula_free(part[k].formula);
    section_part = NULL;
    free(line);
    free(part);
    free(which);
}

/* ---- the whole file ------------------------------------------------------------------------ */

static void take_lefts(Out *o, SpiceDeck *deck) {
    const char *s = deck->left_out;
    for (int k = 0; s && k < deck->lefts; k++) {
        size_t n = strcspn(s, "\n");
        leave(o, "%.*s", (int)(n < 590 ? n : 590), s);
        s += n + (s[n] == '\n');
    }
    spice_deck_done(deck);
}

/* Whether there is a part in it, and not only cards, remarks and commands */
static bool has_part(const char *plain) {
    for (const char *s = plain; *s; s += strcspn(s, "\n"), s += *s == '\n')
        if (*s != '\n' && *s != '.' && *s != '*' && !(*s == '=' && (s[1] == '.' || s[1] == '*'))) return true;
    return false;
}

char *spice_convert(const char *text, const char *folder, SpiceKind to, const char *sets, SpiceDeck *left) {
    memset(left, 0, sizeof *left);
    if (!text || to < SPICE_NGSPICE || to > SPICE_PSPICE) return NULL;
    SpiceFile *file = spice_file_open_for(text, folder, to, sets);
    Out o = {.to = to, .nets = calloc(1, sizeof(Names)), .parts = calloc(1, sizeof(Names))};
    Text all = {0};
    SpiceDeck deck;
    SpiceBlock block;
    int parts = 0;
    bool something = false, lost = !file || !o.nets || !o.parts;
    char *plain = lost ? NULL : spice_file_main(file, &deck, &parts);
    lost = lost || !plain;
    if (plain) {
        left->celsius = deck.celsius;
        left->span = deck.span;
        /* A library with a word or two between its subcircuits is one all the same, and says what they were. */
        if (!has_part(plain) && spice_file_block(file, 0, &block)) parts = 0;
        take_lefts(&o, &deck);
        if (parts) { write_section(&o, plain); something = true; }
        free(plain);
    }
    if (!lost && !parts) {
        for (int k = 0; spice_file_block(file, k, &block); k++) {
            if (block.used) continue;
            plain = spice_file_inside(file, k, &deck);
            if (!plain) { lost = true; break; }
            take_lefts(&o, &deck);
            if (something) add(&o.out, "\n");
            write_section(&o, plain);
            free(plain);
            something = true;
        }
        plain = lost ? NULL : spice_file_cards(file, &deck);
        if (plain) {
            take_lefts(&o, &deck);
            if (strstr(plain, "=.\t")) {
                if (something) add(&o.out, "\n");
                write_section(&o, plain);
                something = true;
            }
            free(plain);
        }
    }
    if (something && !lost) {
        add(&all, "* Written by Circuit Playground for ");
        add(&all, PROGRAM[to]);
        add(&all, "\n");
        for (const char *s = o.left.text; s && *s; ) {
            size_t n = strcspn(s, "\n");
            o.line.size = 0;
            add(&o.line, "* Left out: ");
            add_some(&o.line, s, n);
            if (o.line.text) add_line(&all, o.line.text, "*   ");
            s += n + (s[n] == '\n');
        }
        if (o.out.size) add_some(&all, o.out.text, o.out.size);
        if (parts) { if (to == SPICE_PSPICE && !o.looked) add(&all, ".probe\n"); add(&all, ".end\n"); }
    }
    lost = lost || all.failed || o.out.failed || o.body.failed || o.line.failed || o.left.failed || (o.nets && o.nets->failed) ||
           (o.parts && o.parts->failed);
    left->left_out = o.left.text;
    left->lefts = o.lefts;
    if (file) spice_file_close(file);
    if (o.nets) { names_clear(o.nets); free(o.nets->name); }
    if (o.parts) { names_clear(o.parts); free(o.parts->name); }
    free(o.nets);
    free(o.parts);
    free(o.out.text);
    free(o.body.text);
    free(o.line.text);
    if (lost || !something) { free(all.text); return NULL; }
    return all.text;
}

/* ---- from the command line ----------------------------------------------------------------- */

static char *whole_file(const char *name) {
    FILE *f = fopen(name, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *text = size >= 0 ? malloc((size_t)size + 1) : NULL;
    if (text) text[fread(text, 1, (size_t)size, f)] = 0;
    fclose(f);
    return text;
}

/* The same file, though it may be spelled another way */
static bool one_file(const char *a, const char *b) {
#ifdef _WIN32
    char x[1024], y[1024];
    return _fullpath(x, a, sizeof x) && _fullpath(y, b, sizeof y) && !_stricmp(x, y);
#else
    char *x = realpath(a, NULL), *y = realpath(b, NULL);
    bool same = x && y && !strcmp(x, y);
    free(x);
    free(y);
    return same;
#endif
}

int spice_convert_file(const char *in, const char *out, SpiceKind to, const char *sets, SpiceDeck *left, char *why, size_t size) {
    memset(left, 0, sizeof *left);
    *why = 0;
    if (out && one_file(in, out)) { snprintf(why, size, "The new file would replace the one that is read."); return 1; }
    char *text = whole_file(in);
    if (!text) { snprintf(why, size, "Cannot read %s.", in); return 1; }
    char folder[1024];
    size_t cut = 0;
    for (size_t k = 0; in[k]; k++) if (in[k] == '/' || in[k] == '\\') cut = k;
    snprintf(folder, sizeof folder, "%.*s", (int)cut, in);
    char *made = spice_convert(text, cut ? folder : NULL, to, sets, left);
    free(text);
    if (!made) { snprintf(why, size, "There is nothing in %s to write.", in); return 1; }
    FILE *f = out ? fopen(out, "wb") : stdout;
    size_t n = strlen(made);
    bool ok = f && fwrite(made, 1, n, f) == n;
    if (out && f && fclose(f)) ok = false;
    free(made);
    if (!ok) { snprintf(why, size, "Cannot write %s.", out ? out : "the text"); return 1; }
    return left->lefts ? 3 : 0;
}

int spice_convert_command(int argc, char **argv) {
    const char *in = NULL, *out = NULL;
    SpiceKind to = SPICE_NGSPICE;
    bool loss = false;
    Text sets = {0};
    int code = 1;
    for (int k = 0; k < argc; k++) {
        const char *s = argv[k];
        if (!strcmp(s, "--allow-loss")) loss = true;
        else if (!strcmp(s, "-o") && k + 1 < argc) out = argv[++k];
        else if (!strcmp(s, "--to") && k + 1 < argc) {
            const char *name = argv[++k];
            to = SPICE_HERE;
            for (int j = SPICE_NGSPICE; j <= SPICE_PSPICE; j++) if (!_stricmp(name, PROGRAM[j])) to = (SpiceKind)j;
            if (to == SPICE_HERE) { fprintf(stderr, "Cannot write for %s. Use ngspice, ltspice or pspice.\n", name); goto done; }
        } else if (in && strchr(s, '=')) { add(&sets, s); add(&sets, " "); }
        else if (!in) in = s;
        else { fprintf(stderr, "What is %s?\n", s); goto done; }
    }
    if (!in) {
        fprintf(stderr, "Usage: --convert FILE [--to ngspice|ltspice|pspice] [-o NEW] [--allow-loss] [NAME=VALUE ...]\n");
        goto done;
    }
    SpiceDeck left;
    char why[1200];
    code = spice_convert_file(in, out, to, sets.text, &left, why, sizeof why);
    for (const char *s = left.left_out; s && *s; ) {
        size_t n = strcspn(s, "\n");
        fprintf(stderr, "Left out: %.*s\n", (int)n, s);
        s += n + (s[n] == '\n');
    }
    if (*why) fprintf(stderr, "%s\n", why);
    if (code == 3 && loss) code = 0;
    spice_deck_done(&left);
done:
    free(sets.text);
    return code;
}
