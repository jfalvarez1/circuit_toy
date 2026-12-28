/**
 * Circuit Playground - arithmetic written as text. See formula.h for what it reads.
 *
 * The text becomes a list of steps, each using only the results of steps before it. The value comes
 * from running down the list. The slopes come from running back up it, which costs about the same
 * again however many inputs there are, and gives the exact derivative Newton needs.
 */

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "formula.h"
#include "crew.h"
#include "types.h"

#define STEPS 1024
#define POINTS 512
#define CORNERS 512

typedef struct {
    unsigned char op, args;     /* args: how many of a, b and c are steps */
    short a, b, c;              /* steps it takes. F_INPUT: a is the input. F_TABLE: b, c the points */
    double value;
} FormulaStep;

typedef struct { double at; bool jump; } FormulaCorner;

struct Formula {
    FormulaStep *step;
    double *point;              /* x and y in turn */
    FormulaCorner *corner;      /* rising */
    double frequency;
    int steps, points, corners, inputs;
    bool timed;                 /* reads the time */
    FormulaInput input[FORMULA_INPUTS];
};

typedef struct {
    const char *at, *start;
    Formula *f;
    FormulaLookup find;
    void *context;
    char *err;
    size_t err_size;
    int depth;
    bool failed;
} Parser;

/* ---- numbers ------------------------------------------------------------------------------- */

bool formula_number(const char *text, double *value, const char **end) {
    /* strtod also reads "inf", "nan" and 0x1p3, none of which is a number in a netlist. */
    const char *p = text;
    if (*p == '+' || *p == '-') p++;
    if (!isdigit((unsigned char)*p) && !(*p == '.' && isdigit((unsigned char)p[1]))) return false;
    if (*p == '0' && (p[1] == 'x' || p[1] == 'X')) return false;
    char *stop = NULL;
    double v = strtod(text, &stop), scale = 1, under = 1;   /* 50/1e6 is exactly rounded and 50*1e-6 is not */
    const char *s = stop;
    if (!_strnicmp(s, "meg", 3)) scale = 1e6, s += 3;
    else if (!_strnicmp(s, "mil", 3)) scale = 25.4e-6, s += 3;
    else switch (tolower((unsigned char)*s)) {
        case 't': scale = 1e12; s++; break;
        case 'g': scale = 1e9; s++; break;
        case 'k': scale = 1e3; s++; break;
        case 'm': under = 1e3; s++; break;
        case 'u': under = 1e6; s++; break;
        case 'n': under = 1e9; s++; break;
        case 'p': under = 1e12; s++; break;
        case 'f': under = 1e15; s++; break;
        case 'r': s++; break;
        default: break;
    }
    v = v * scale / under;
    if (s > stop && isdigit((unsigned char)*s)) {       /* 4k7 */
        double tenth = 0.1, more = 0;
        for (; isdigit((unsigned char)*s); s++, tenth *= 0.1) more += (*s - '0') * tenth;
        v += copysign(more * scale / under, v);
    }
    while (isalpha((unsigned char)*s)) s++;             /* the unit in 10uF */
    *value = v;
    if (end) *end = s;
    return isfinite(v);
}

/* ---- the arithmetic ------------------------------------------------------------------------ */

/* Growth that would overflow carries on as a straight line, so that Newton can still come back. */
#define EXP_TOP 230.0
static double grow(double x) { return x > EXP_TOP ? exp(EXP_TOP) * (1 + x - EXP_TOP) : exp(x); }
static double away(double x) { return fabs(x) < 1e-30 ? copysign(1e-30, x) : x; }

static double table_at(const double *p, int n, double x, double *slope) {
    double s = 0, y;
    if (x <= p[0]) y = p[1];
    else if (x >= p[2 * n - 2]) y = p[2 * n - 1];
    else {
        int lo = 0, hi = n - 1;
        while (hi - lo > 1) {
            int mid = (lo + hi) / 2;
            if (p[2 * mid] <= x) lo = mid;
            else hi = mid;
        }
        s = (p[2 * hi + 1] - p[2 * lo + 1]) / (p[2 * hi] - p[2 * lo]);
        y = p[2 * lo + 1] + s * (x - p[2 * lo]);
    }
    if (slope) *slope = s;
    return y;
}

double formula_math(FormulaOp op, double a, double b, double c, double *da, double *db, double *dc) {
    *da = *db = *dc = 0;
    switch (op) {
        case F_ADD: *da = 1; *db = 1; return a + b;
        case F_SUB: *da = 1; *db = -1; return a - b;
        case F_MUL: *da = b; *db = a; return a * b;
        case F_DIV: b = away(b); *da = 1 / b; *db = -a / b / b; return a / b;
        case F_MOD: b = away(b); *da = 1; *db = -trunc(a / b); return fmod(a, b);
        case F_POW: {
            /* A negative number to a fractional power has no real value. The dialects give zero. */
            if (a < 0 && b != floor(b)) return 0;
            double y = pow(a, b);
            if (a != 0) { *da = b * pow(a, b - 1); if (a > 0) *db = y * log(a); }
            else if (b >= 1) *da = b == 1 ? 1 : 0;
            else if (b < 0) return grow(EXP_TOP);
            return y;
        }
        case F_PWR: case F_PWRS: {
            double m = fabs(a), y = m > 0 ? pow(m, b) : b > 0 ? 0 : b == 0 ? 1 : grow(EXP_TOP);
            double sign = a < 0 ? -1 : 1;
            double d = m > 0 ? b * pow(m, b - 1) : b == 1 ? 1 : 0;
            *da = op == F_PWRS ? d : d * sign;
            if (m > 0) *db = y * log(m) * (op == F_PWRS ? sign : 1);
            return op == F_PWRS ? y * sign : y;
        }
        case F_NEG: *da = -1; return -a;
        case F_LESS: return a < b;
        case F_LESS_EQ: return a <= b;
        case F_SAME: return a == b;
        case F_AND: return a != 0 && b != 0;
        case F_OR: return a != 0 || b != 0;
        case F_NOT: return a == 0;
        case F_IF: if (a != 0) { *db = 1; return b; } *dc = 1; return c;
        case F_ABS: *da = a < 0 ? -1 : 1; return fabs(a);
        case F_SQRT: if (a <= 0) return 0; *da = .5 / sqrt(fmax(a, 1e-18)); return sqrt(a);
        case F_EXP: *da = grow(fmin(a, EXP_TOP)); return grow(a);
        case F_LN: a = fmax(a, 1e-300); *da = 1 / a; return log(a);
        case F_LOG10: a = fmax(a, 1e-300); *da = 1 / (a * log(10)); return log10(a);
        case F_SIN: *da = cos(a); return sin(a);
        case F_COS: *da = -sin(a); return cos(a);
        case F_TAN: { double t = tan(a); *da = 1 + t * t; return t; }
        case F_ASIN: a = fmin(1, fmax(-1, a)); *da = 1 / sqrt(fmax(1e-12, 1 - a * a)); return asin(a);
        case F_ACOS: a = fmin(1, fmax(-1, a)); *da = -1 / sqrt(fmax(1e-12, 1 - a * a)); return acos(a);
        case F_ATAN: *da = 1 / (1 + a * a); return atan(a);
        case F_ATAN2: {
            double r = a * a + b * b;
            if (r > 0) { *da = b / r; *db = -a / r; }
            return atan2(a, b);
        }
        case F_SINH: { double u = grow(a), v = grow(-a); *da = .5 * (u + v); return .5 * (u - v); }
        case F_COSH: { double u = grow(a), v = grow(-a); *da = .5 * (u - v); return .5 * (u + v); }
        case F_TANH: { double t = tanh(a); *da = 1 - t * t; return t; }
        case F_ASINH: *da = 1 / sqrt(a * a + 1); return asinh(a);
        case F_ACOSH: a = fmax(1, a); *da = 1 / sqrt(fmax(1e-12, a * a - 1)); return acosh(a);
        case F_ATANH: a = fmin(1 - 1e-15, fmax(1e-15 - 1, a)); *da = 1 / (1 - a * a); return atanh(a);
        case F_HYPOT: { double r = hypot(a, b); if (r > 0) { *da = a / r; *db = b / r; } return r; }
        case F_SGN: return (a > 0) - (a < 0);
        case F_STEP: return a > 0;
        case F_RAMP: *da = a > 0; return fmax(0, a);
        case F_FLOOR: return floor(a);
        case F_CEIL: return ceil(a);
        case F_ROUND: return round(a);
        case F_TRUNC: return trunc(a);
        case F_MIN: if (a <= b) { *da = 1; return a; } *db = 1; return b;
        case F_MAX: if (a >= b) { *da = 1; return a; } *db = 1; return b;
        case F_LIMIT:                                   /* the middle one of the three */
            if (b > c) { double t = b; b = c; c = t; if (a < b) { *dc = 1; return b; } if (a > c) { *db = 1; return c; } }
            else { if (a < b) { *db = 1; return b; } if (a > c) { *dc = 1; return c; } }
            *da = 1;
            return a;
        default: return 0;
    }
}

/* One step's result from the ones it takes. The slopes against them go to da, db and dc. */
static double work(const Formula *f, const FormulaStep *s, double a, double b, double c,
                   double *da, double *db, double *dc) {
    if (s->op != F_TABLE) return formula_math(s->op, a, b, c, da, db, dc);
    *da = *db = *dc = 0;
    return table_at(f->point + 2 * s->b, s->c, a, da);
}

int formula_takes(FormulaOp op) {
    if (op <= F_TEMP) return 0;
    switch (op) {
        case F_NEG: case F_NOT: case F_ABS: case F_SQRT: case F_EXP: case F_LN: case F_LOG10: case F_SIN:
        case F_COS: case F_TAN: case F_ASIN: case F_ACOS: case F_ATAN: case F_SINH: case F_COSH: case F_TANH:
        case F_ASINH: case F_ACOSH: case F_ATANH:
        case F_SGN: case F_STEP: case F_RAMP: case F_FLOOR: case F_CEIL: case F_ROUND: case F_TRUNC:
        case F_TABLE: return 1;
        case F_IF: case F_LIMIT: return 3;
        default: return 2;
    }
}

int formula_size(const Formula *f) { return f->steps; }

FormulaNode formula_node(const Formula *f, int k) {
    const FormulaStep *s = &f->step[k];
    bool table = s->op == F_TABLE;
    return (FormulaNode){(FormulaOp)s->op, s->a, s->b, s->c, s->value, table ? f->point + 2 * s->b : NULL, table ? s->c : 0};
}

double formula_value(const Formula *f, const double *input, double time, double celsius, double *slope) {
    double v[STEPS], d[STEPS][3], back[STEPS];
    for (int k = 0; k < f->steps; k++) {
        const FormulaStep *s = &f->step[k];
        int n = s->args;
        switch (s->op) {
            case F_NUMBER: v[k] = s->value; break;
            case F_INPUT: v[k] = input ? input[s->a] : 0; break;
            case F_TIME: v[k] = time; break;
            case F_TEMP: v[k] = celsius; break;
            default:
                v[k] = work(f, s, v[s->a], n > 1 ? v[s->b] : 0, n > 2 ? v[s->c] : 0, &d[k][0], &d[k][1], &d[k][2]);
        }
    }
    double y = v[f->steps - 1];
    if (!slope) return y;
    for (int k = 0; k < f->inputs; k++) slope[k] = 0;
    memset(back, 0, (size_t)f->steps * sizeof *back);
    back[f->steps - 1] = 1;
    for (int k = f->steps - 1; k >= 0; k--) {
        const FormulaStep *s = &f->step[k];
        /* The branch if() did not take may hold a division by zero. Nothing of it counts. */
        if (back[k] == 0) continue;
        if (s->op == F_INPUT) { slope[s->a] += back[k]; continue; }
        int n = s->args, arg[3] = {s->a, s->b, s->c};
        for (int j = 0; j < n; j++)
            if (d[k][j] != 0) back[arg[j]] += back[k] * d[k][j];
    }
    return y;
}

int formula_margins(const Formula *f, const double *input, double time, double celsius, double *margin, int room) {
    double v[STEPS], da, db, dc;
    int found = 0;
    for (int k = 0; k < f->steps && found < room; k++) {
        const FormulaStep *s = &f->step[k];
        int n = s->args;
        switch (s->op) {
            case F_NUMBER: v[k] = s->value; break;
            case F_INPUT: v[k] = input ? input[s->a] : 0; break;
            case F_TIME: v[k] = time; break;
            case F_TEMP: v[k] = celsius; break;
            default:
                v[k] = work(f, s, v[s->a], n > 1 ? v[s->b] : 0, n > 2 ? v[s->c] : 0, &da, &db, &dc);
        }
        if (s->op == F_LESS || s->op == F_LESS_EQ) margin[found++] = v[s->b] - v[s->a];
        else if (s->op == F_STEP || s->op == F_SGN) margin[found++] = v[s->a];
    }
    return found;
}

/* ---- reading the text ---------------------------------------------------------------------- */

static short fail(Parser *p, const char *why, const char *what) {
    if (!p->failed && p->err && p->err_size)
        snprintf(p->err, p->err_size, "%s%s%.40s%s", why, what ? " '" : "", what ? what : "", what ? "'" : "");
    p->failed = true;
    return 0;
}

static short put(Parser *p, FormulaOp op, short a, short b, short c, double value) {
    Formula *f = p->f;
    if (p->failed) return 0;
    if (f->steps >= STEPS) return fail(p, "the formula is too long", NULL);
    int n = formula_takes(op);
    FormulaStep s = {(unsigned char)op, (unsigned char)n, a, b, c, value};
    short arg[3] = {a, b, c};
    bool fixed = n > 0;
    for (int k = 0; k < n; k++) fixed = fixed && f->step[arg[k]].op == F_NUMBER;
    if (fixed) {
        double x, y, z;
        s.value = work(f, &s, f->step[a].value, n > 1 ? f->step[b].value : 0, n > 2 ? f->step[c].value : 0, &x, &y, &z);
        s.op = F_NUMBER;
        s.args = 0;
    }
    f->step[f->steps] = s;
    return (short)f->steps++;
}

static void blanks(Parser *p) {
    while (isspace((unsigned char)*p->at)) p->at++;
}
static bool taken(Parser *p, const char *word) {
    blanks(p);
    size_t n = strlen(word);
    if (strncmp(p->at, word, n)) return false;
    p->at += n;
    return true;
}

static short ternary(Parser *p);

static const struct { const char *name; FormulaOp op; } CALLS[] = {
    {"abs", F_ABS}, {"sqrt", F_SQRT}, {"exp", F_EXP}, {"ln", F_LN}, {"log", F_LN}, {"log10", F_LOG10},
    {"sin", F_SIN}, {"cos", F_COS}, {"tan", F_TAN}, {"asin", F_ASIN}, {"acos", F_ACOS}, {"atan", F_ATAN},
    {"arcsin", F_ASIN}, {"arccos", F_ACOS}, {"arctan", F_ATAN}, {"atan2", F_ATAN2}, {"sinh", F_SINH},
    {"cosh", F_COSH}, {"tanh", F_TANH}, {"asinh", F_ASINH}, {"acosh", F_ACOSH}, {"atanh", F_ATANH}, {"hypot", F_HYPOT}, {"sgn", F_SGN}, {"u", F_STEP}, {"stp", F_STEP},
    {"uramp", F_RAMP}, {"floor", F_FLOOR}, {"ceil", F_CEIL}, {"round", F_ROUND}, {"nint", F_ROUND},
    {"int", F_TRUNC}, {"pow", F_POW}, {"pwr", F_PWR}, {"pwrs", F_PWRS}, {"min", F_MIN}, {"max", F_MAX},
    {"limit", F_LIMIT}, {"if", F_IF}, {"table", F_TABLE}, {"tbl", F_TABLE}, {"pwl", F_TABLE},
};
static const struct { const char *name; double value; } NUMBERS[] = {
    {"pi", M_PI}, {"kelvin", -273.15}, {"boltz", 1.380649e-23}, {"echarge", 1.602176634e-19},
};

bool formula_reserved(const char *name, bool call) {
    if (call) {
        for (size_t k = 0; k < sizeof CALLS / sizeof *CALLS; k++) if (!_stricmp(name, CALLS[k].name)) return true;
        return !_stricmp(name, "v") || !_stricmp(name, "i");
    }
    for (size_t k = 0; k < sizeof NUMBERS / sizeof *NUMBERS; k++) if (!_stricmp(name, NUMBERS[k].name)) return true;
    return !_stricmp(name, "time") || !_stricmp(name, "temp");
}

/* A net or a part, up to a comma or the closing bracket. */
static bool net_name(Parser *p, char *out) {
    blanks(p);
    int n = 0;
    while (*p->at && *p->at != ',' && *p->at != ')' && !isspace((unsigned char)*p->at)) {
        if (n >= FORMULA_NAME - 1) { fail(p, "a net name is too long in", p->start); return false; }
        out[n++] = *p->at++;
    }
    out[n] = 0;
    blanks(p);
    return n > 0;
}

static short reading(Parser *p, bool current) {
    FormulaInput in = {.current = current};
    if (!net_name(p, in.a)) return fail(p, current ? "I() needs a part" : "V() needs a net", NULL);
    if (*p->at == ',') {
        p->at++;
        if (current || !net_name(p, in.b)) return fail(p, "a net is missing in", p->start);
    }
    if (*p->at++ != ')') { p->at--; return fail(p, "a bracket is missing in", p->start); }
    Formula *f = p->f;
    int k = 0;
    while (k < f->inputs && (f->input[k].current != current || _stricmp(f->input[k].a, in.a) ||
                             _stricmp(f->input[k].b, in.b))) k++;
    if (k == f->inputs) {
        if (k == FORMULA_INPUTS) return fail(p, "the formula reads too many voltages and currents", NULL);
        f->input[f->inputs++] = in;
    }
    return put(p, F_INPUT, (short)k, 0, 0, 0);
}

static bool add_point(Parser *p, int *n, double x, double y) {
    Formula *f = p->f;
    if (f->points >= POINTS) { fail(p, "table() has too many points", NULL); return false; }
    double *q = f->point + 2 * f->points++;
    q[0] = x; q[1] = y;
    ++*n;
    return true;
}

/* Two values at one place are a jump. It gets a width too small to notice, and stays below `next`. */
static bool add_jump(Parser *p, int *n, double x, double y, double next) {
    double at = x + fmin(fmax(1e-15, 1e-9 * fabs(x)), (next - x) / 2);
    return at <= x || add_point(p, n, at, y);
}

/* A table is read in the order of its points: the first one at or above x ends the line that x is on, and the one
   before it in the list begins it. So a point that is no higher than an earlier one is never an end, only a beginning. */
static short table(Parser *p) {
    Formula *f = p->f;
    short x = ternary(p);
    int first = f->points, n = 0;
    double top = 0, high = 0, px = 0, py = 0;       /* the last point that rose, and the last one of the list */
    bool behind = false;
    while (!p->failed && taken(p, ",")) {
        /* The points are numbers, so their steps are not kept. */
        int keep = f->steps;
        short a = ternary(p);
        if (!p->failed && !taken(p, ",")) return fail(p, "table() has a point with no value", NULL);
        short b = ternary(p);
        if (p->failed) return 0;
        if (f->step[a].op != F_NUMBER || f->step[b].op != F_NUMBER) return fail(p, "the points of table() must be numbers", NULL);
        double at = f->step[a].value, value = f->step[b].value;
        f->steps = keep;
        if (!n || at > top) {
            double start = behind ? py + (value - py) * (top - px) / (at - px) : high;
            if (start != high && !add_jump(p, &n, top, start, at)) return 0;
            if (!add_point(p, &n, at, value)) return 0;
            top = at; high = value;
            behind = false;
        } else behind = true;
        px = at; py = value;
    }
    if (n < 1) return fail(p, "table() needs points", NULL);
    if (behind && py != high && !add_jump(p, &n, top, py, INFINITY)) return 0;
    return put(p, F_TABLE, x, (short)first, (short)n, 0);
}

static short call(Parser *p, const char *name) {
    if (!_stricmp(name, "v")) return reading(p, false);
    if (!_stricmp(name, "i")) return reading(p, true);
    int op = -1;
    for (size_t k = 0; k < sizeof CALLS / sizeof *CALLS; k++) if (!_stricmp(name, CALLS[k].name)) op = (int)CALLS[k].op;
    if (op < 0) return fail(p, "no function is called", name);
    short out;
    if (op == F_TABLE) out = table(p);
    else {
        short arg[3] = {0};
        int want = formula_takes(op), n = 0;
        do {
            short next = ternary(p);
            if (n < 3) arg[n] = next;
            if (++n > 2 && want == 2 && (op == F_MIN || op == F_MAX)) {     /* these take any number */
                arg[0] = put(p, (FormulaOp)op, arg[0], arg[1], 0, 0);
                arg[1] = next;
                n = 2;
            }
        } while (!p->failed && taken(p, ","));
        if (!p->failed && n != want) return fail(p, "wrong number of values for", name);
        out = put(p, (FormulaOp)op, arg[0], arg[1], arg[2], 0);
    }
    if (!p->failed && !taken(p, ")")) return fail(p, "a bracket is missing in", p->start);
    return out;
}

static short atom(Parser *p) {
    blanks(p);
    if (p->failed) return 0;
    char open = *p->at;
    if (open == '(' || open == '{') {
        p->at++;
        if (++p->depth > 100) return fail(p, "too many brackets in", p->start);
        short in = ternary(p);
        p->depth--;
        if (!p->failed && !taken(p, open == '(' ? ")" : "}")) return fail(p, "a bracket is missing in", p->start);
        return in;
    }
    double value;
    if (isdigit((unsigned char)open) || open == '.') {
        if (!formula_number(p->at, &value, &p->at)) return fail(p, "not a number:", p->at);
        return put(p, F_NUMBER, 0, 0, 0, value);
    }
    if (!isalpha((unsigned char)open) && open != '_') return fail(p, "a value is missing in", p->start);
    char name[64];
    int n = 0;
    while (isalnum((unsigned char)*p->at) || *p->at == '_' || *p->at == '.' || *p->at == '$') {
        if (n >= (int)sizeof name - 1) return fail(p, "a name is too long in", p->start);
        name[n++] = *p->at++;
    }
    name[n] = 0;
    if (taken(p, "(")) {
        if (++p->depth > 100) return fail(p, "too many brackets in", p->start);
        short out = call(p, name);
        p->depth--;
        return out;
    }
    if (p->find && p->find(p->context, name, &value)) return put(p, F_NUMBER, 0, 0, 0, value);
    if (!_stricmp(name, "time") || !_stricmp(name, "t")) return put(p, F_TIME, 0, 0, 0, 0);
    if (!_stricmp(name, "temp")) return put(p, F_TEMP, 0, 0, 0, 0);
    for (size_t k = 0; k < sizeof NUMBERS / sizeof *NUMBERS; k++)
        if (!_stricmp(name, NUMBERS[k].name)) return put(p, F_NUMBER, 0, 0, 0, NUMBERS[k].value);
    return fail(p, "nothing is called", name);
}

static short sign(Parser *p);
static short power(Parser *p) {
    short a = atom(p);
    if (!p->failed && (taken(p, "**") || taken(p, "^"))) return put(p, F_POW, a, sign(p), 0, 0);
    return a;
}
static short sign(Parser *p) {
    blanks(p);
    if (++p->depth > 100) return fail(p, "too many signs in", p->start);
    short out;
    if (taken(p, "-")) out = put(p, F_NEG, sign(p), 0, 0, 0);
    else if (taken(p, "+")) out = sign(p);
    else if ((*p->at == '!' && p->at[1] != '=') || *p->at == '~') { p->at++; out = put(p, F_NOT, sign(p), 0, 0, 0); }
    else out = power(p);
    p->depth--;
    return out;
}
static short product(Parser *p) {
    short a = sign(p);
    while (!p->failed) {
        if (taken(p, "*")) a = put(p, F_MUL, a, sign(p), 0, 0);
        else if (taken(p, "/")) a = put(p, F_DIV, a, sign(p), 0, 0);
        else if (taken(p, "%")) a = put(p, F_MOD, a, sign(p), 0, 0);
        else break;
    }
    return a;
}
static short sum(Parser *p) {
    short a = product(p);
    while (!p->failed) {
        if (taken(p, "+")) a = put(p, F_ADD, a, product(p), 0, 0);
        else if (taken(p, "-")) a = put(p, F_SUB, a, product(p), 0, 0);
        else break;
    }
    return a;
}
static short compare(Parser *p) {
    short a = sum(p);
    while (!p->failed) {
        if (taken(p, "<=")) a = put(p, F_LESS_EQ, a, sum(p), 0, 0);
        else if (taken(p, ">=")) { short b = sum(p); a = put(p, F_LESS_EQ, b, a, 0, 0); }
        else if (taken(p, "<")) a = put(p, F_LESS, a, sum(p), 0, 0);
        else if (taken(p, ">")) { short b = sum(p); a = put(p, F_LESS, b, a, 0, 0); }
        else if (taken(p, "==")) a = put(p, F_SAME, a, sum(p), 0, 0);
        else if (taken(p, "!=")) a = put(p, F_NOT, put(p, F_SAME, a, sum(p), 0, 0), 0, 0, 0);
        else break;
    }
    return a;
}
static short both(Parser *p) {
    short a = compare(p);
    while (!p->failed && (taken(p, "&&") || taken(p, "&"))) a = put(p, F_AND, a, compare(p), 0, 0);
    return a;
}
static short either(Parser *p) {
    short a = both(p);
    while (!p->failed && (taken(p, "||") || taken(p, "|"))) a = put(p, F_OR, a, both(p), 0, 0);
    return a;
}
static short ternary(Parser *p) {
    if (++p->depth > 100) return fail(p, "too many brackets in", p->start);
    short a = either(p);
    if (!p->failed && taken(p, "?")) {
        short b = ternary(p);
        if (!p->failed && !taken(p, ":")) return fail(p, "a ':' is missing in", p->start);
        a = put(p, F_IF, a, b, ternary(p), 0);
    }
    p->depth--;
    return a;
}

/* ---- corners in time ----------------------------------------------------------------------- */

static int rising(const void *a, const void *b) {
    double x = ((const FormulaCorner *)a)->at, y = ((const FormulaCorner *)b)->at;
    return (x > y) - (x < y);
}

/* Which steps are a straight line in time, at + by t, and where the ones that turn a corner do so. */
static bool find_corners(Formula *f) {
    double at[STEPS], by[STEPS];
    FormulaCorner *found = malloc(CORNERS * sizeof *found);
    bool line[STEPS];
    int n = 0;
    if (!found) return false;
    for (int k = 0; k < f->steps; k++) {
        const FormulaStep *s = &f->step[k];
        at[k] = by[k] = 0;
        line[k] = true;
        int a = s->a, b = s->b, args = formula_takes(s->op);
        bool la = args > 0 && line[a], lb = args > 1 && line[b];
        double at0[3] = {0}, by0[3] = {0};      /* the lines whose zero is a corner of this step */
        int zeros = 0;
        bool jump = false;
        switch (s->op) {
            case F_NUMBER: at[k] = s->value; continue;
            case F_TIME: by[k] = 1; continue;
            case F_ADD: case F_SUB: {
                double way = s->op == F_ADD ? 1 : -1;
                line[k] = la && lb;
                if (line[k]) { at[k] = at[a] + way * at[b]; by[k] = by[a] + way * by[b]; }
                continue;
            }
            case F_NEG: line[k] = la; if (la) { at[k] = -at[a]; by[k] = -by[a]; } continue;
            case F_MUL:
                line[k] = la && lb && (by[a] == 0 || by[b] == 0);
                if (line[k]) { at[k] = at[a] * at[b]; by[k] = at[a] * by[b] + by[a] * at[b]; }
                continue;
            case F_DIV:
                line[k] = la && lb && by[b] == 0 && at[b] != 0;
                if (line[k]) { at[k] = at[a] / at[b]; by[k] = by[a] / at[b]; }
                continue;
            case F_SIN: case F_COS:
                if (la) f->frequency = fmax(f->frequency, fabs(by[a]) / (2 * M_PI));
                break;
            case F_LESS: case F_LESS_EQ: case F_SAME: case F_MIN: case F_MAX:
                jump = s->op != F_MIN && s->op != F_MAX;
                if (la && lb) { at0[0] = at[a] - at[b]; by0[0] = by[a] - by[b]; zeros = 1; }
                break;
            case F_LIMIT:
                if (la && lb) { at0[0] = at[a] - at[b]; by0[0] = by[a] - by[b]; zeros = 1; }
                if (la && line[s->c]) { at0[zeros] = at[a] - at[s->c]; by0[zeros++] = by[a] - by[s->c]; }
                break;
            case F_ABS: case F_SGN: case F_STEP: case F_RAMP:
                jump = s->op == F_SGN || s->op == F_STEP;
                if (la) { at0[0] = at[a]; by0[0] = by[a]; zeros = 1; }
                break;
            case F_TABLE:
                if (la && by[a] != 0)
                    for (int j = 0; j < s->c && n < CORNERS; j++)
                        found[n++] = (FormulaCorner){(f->point[2 * (s->b + j)] - at[a]) / by[a], false};
                break;
            default: break;
        }
        line[k] = false;
        for (int j = 0; j < zeros && n < CORNERS; j++)
            if (by0[j] != 0) found[n++] = (FormulaCorner){-at0[j] / by0[j], jump};
    }
    qsort(found, (size_t)n, sizeof *found, rising);
    for (int k = 0; k < n; k++) {
        if (!isfinite(found[k].at) || found[k].at < 0) continue;
        if (f->corners && found[k].at <= found[f->corners - 1].at) found[f->corners - 1].jump |= found[k].jump;
        else found[f->corners++] = found[k];
    }
    f->corner = found;
    return true;
}

double formula_next_corner(const Formula *f, double now, bool *jump) {
    int lo = 0, hi = f->corners;
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if (f->corner[mid].at > now) hi = mid;
        else lo = mid + 1;
    }
    if (jump) *jump = lo < f->corners && f->corner[lo].jump;
    return lo < f->corners ? f->corner[lo].at : INFINITY;
}

double formula_frequency(const Formula *f) { return f->frequency; }

/* ---- the outside --------------------------------------------------------------------------- */

void formula_free(Formula *f) {
    if (!f) return;
    free(f->step);
    free(f->point);
    free(f->corner);
    free(f);
}

int formula_inputs(const Formula *f, const FormulaInput **list) {
    if (list) *list = f->input;
    return f->inputs;
}

Formula *formula_parse(const char *text, FormulaLookup find, void *context, char *err, size_t err_size) {
    if (err && err_size) err[0] = 0;
    Formula *f = calloc(1, sizeof *f);
    if (f) {
        f->step = malloc(STEPS * sizeof *f->step);
        f->point = malloc(2 * POINTS * sizeof *f->point);
    }
    if (!f || !f->step || !f->point) {
        formula_free(f);
        return NULL;
    }
    Parser p = {.at = text, .start = text, .f = f, .find = find, .context = context, .err = err, .err_size = err_size};
    short last = ternary(&p);
    blanks(&p);
    if (!p.failed && *p.at) fail(&p, "cannot read", p.at);
    if (!p.failed) {
        /* The answer has to be the last step. It is not if the last thing read was dropped. */
        f->steps = last + 1;
        for (int k = 0; k < f->steps; k++) f->timed = f->timed || f->step[k].op == F_TIME;
        find_corners(f);
        FormulaStep *fit = realloc(f->step, (size_t)f->steps * sizeof *fit);
        if (fit) f->step = fit;
    }
    if (p.failed || !f->corner) {
        formula_free(f);
        return NULL;
    }
    return f;
}

bool formula_constant(const char *text, FormulaLookup find, void *context, double *value, char *err, size_t err_size) {
    Formula *f = formula_parse(text, find, context, err, err_size);
    if (!f) return false;
    bool ok = f->step[f->steps - 1].op == F_NUMBER;
    if (ok) *value = f->step[f->steps - 1].value;
    else if (err && err_size) snprintf(err, err_size, "'%.40s' is not a fixed number", text);
    formula_free(f);
    return ok && isfinite(*value);
}

#define SHARED 4096
static struct { char *text; Formula *f; size_t length; } g_shared[SHARED];
static int g_shared_count;
static unsigned g_shared_age;

bool formula_reads_time(const Formula *f) { return f->timed; }
unsigned formula_store_age(void) { return g_shared_age; }

int formula_slot(const char *text) {
    crew_only_one("the store of formulas");
    unsigned hash = 2166136261u;
    for (const char *s = text; *s; s++) hash = (hash ^ (unsigned char)*s) * 16777619u;
    if (g_shared_count > SHARED / 2) {
        for (int k = 0; k < SHARED; k++) {
            free(g_shared[k].text);
            formula_free(g_shared[k].f);
            g_shared[k].text = NULL;
            g_shared[k].f = NULL;
        }
        g_shared_count = 0;
        g_shared_age++;
    }
    int k = (int)(hash % SHARED);
    while (g_shared[k].text && strcmp(g_shared[k].text, text)) k = (k + 1) % SHARED;
    if (!g_shared[k].text) {
        size_t n = strlen(text) + 1;
        g_shared[k].text = malloc(n);
        if (!g_shared[k].text) return 0;
        memcpy(g_shared[k].text, text, n);
        g_shared[k].length = n - 1;
        g_shared[k].f = formula_parse(text, NULL, NULL, NULL, 0);
        g_shared_count++;
    }
    return k + 1;
}

const Formula *formula_in_slot(int slot, const char **text) {
    *text = slot > 0 && slot <= SHARED ? g_shared[slot - 1].text : NULL;
    return *text ? g_shared[slot - 1].f : NULL;
}

size_t formula_slot_length(int slot) {
    return slot > 0 && slot <= SHARED && g_shared[slot - 1].text ? g_shared[slot - 1].length : 0;
}

const Formula *formula_shared(const char *text) {
    return formula_in_slot(formula_slot(text), &text);
}
