/**
 * Circuit Playground - device models written in Verilog-A. See veriloga.h.
 *
 * A source file is read once into a tree. Setting the parameters of a module runs that tree with everything
 * they decide worked out on the spot: which arm of an `if` is taken, how often a loop goes round, which inner
 * nodes are one. What depends on a voltage is written down as a list of steps, and only that list runs while a
 * circuit is solved. Each step also works out its slope against every unknown, so Newton gets exact
 * derivatives however the model was written.
 *
 * ddt(q) is an unknown of its own, the rate of q, with a row that says so. The model can use it like any other
 * number, and since what the row integrates is q itself, charge is conserved whatever way the voltages went.
 */

#include <ctype.h>
#include <math.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "formula.h"
#include "types.h"
#include "veriloga.h"

#define UNKNOWNS VA_UNKNOWNS
#define ROUNDS 1000000              /* of a loop whose end the parameters decide */
#define ALL_ROUNDS 5000000          /* of all of them together, as one can stand in another */
#define DEEPEST 1200                /* of what is inside something else while a card is made, see inside() */
#define TURNS 10000                 /* of one that ends on a voltage */
#define BUCKETS 1024

/* ---- memory, words and errors --------------------------------------------------------------- */

typedef struct Chunk { struct Chunk *next; size_t used, size; } Chunk;
typedef struct { Chunk *chunk; } Arena;

/* Where to go when something is wrong, and what to say. The number of a line has the file it is in on top. */
#define LINES 10000000
typedef struct { jmp_buf out; char *err; size_t size; const char *const *file; } Stop;

#define HEAD ((sizeof(Chunk) + 15) & ~(size_t)15)

static void fail(Stop *stop, int line, const char *form, ...) {
    size_t n = 0;
    if (stop->size && line) n = (size_t)snprintf(stop->err, stop->size, "%s line %d: ", stop->file[line / LINES], line % LINES);
    va_list list;
    va_start(list, form);
    if (n < stop->size) vsnprintf(stop->err + n, stop->size - n, form, list);
    va_end(list);
    longjmp(stop->out, 1);
}

static void *take(Arena *a, Stop *stop, size_t n) {
    n = (n + 15) & ~(size_t)15;
    if (!a->chunk || a->chunk->used + n > a->chunk->size) {
        size_t size = n > 60000 ? n : 60000;
        Chunk *c = calloc(1, HEAD + size);
        if (!c) fail(stop, 0, "out of memory");
        c->size = size;
        c->next = a->chunk;
        a->chunk = c;
    }
    void *p = (char *)a->chunk + HEAD + a->chunk->used;
    a->chunk->used += n;
    return p;
}

static void drop(Arena *a) {
    while (a->chunk) {
        Chunk *next = a->chunk->next;
        free(a->chunk);
        a->chunk = next;
    }
}

/* Room for one more in a list that grows */
static void *more(Arena *a, Stop *stop, void *old, size_t each, int n, int *size) {
    if (n < *size) return old;
    *size = n < 16 ? 16 : 2 * n;
    void *p = take(a, stop, each * (size_t)*size);
    if (n) memcpy(p, old, each * (size_t)n);
    return p;
}

/* ---- the tree ------------------------------------------------------------------------------- */

typedef enum {
    X_NUMBER, X_TEXT, X_NAME, X_DO, X_CALL, X_SYSTEM, X_PORT,
    S_NOTHING, S_SET, S_GIVE, S_IF, S_WHILE, S_REPEAT, S_BLOCK, S_TASK
} Kind;

typedef struct Decl Decl;
typedef struct Node {
    Kind kind;
    int op, word, line;             /* op: a FormulaOp. word: a name or a text */
    int tall;                       /* the most operations one inside another */
    double num;
    bool whole;                     /* an integer */
    struct Node *a, *b, *c, *next;
    Decl *decl;
} Node;

struct Decl {
    int word;
    bool whole, in, out;
    Node *low, *high, *start;
    Decl *next;
};

typedef struct Range { bool outside, open_low, open_high; Node *low, *high; struct Range *next; } Range;
typedef struct { int word, about, units, same_as; bool whole, typed, text, local, instance; Node *value; Range *range; int line; } Param;
typedef struct { int word; bool port, ground; } Net;
typedef struct { int word, a, b; } Branch;          /* a and b are nets, b is -1 for ground */
typedef struct { int word; bool whole; Decl *args, *locals; Node *body; } Function;

struct VaModule {
    const VaFile *file;
    int word;
    Net *net;           int nets, net_room, ports;
    Param *param;       int params, param_room;
    Branch *branch;     int branches, branch_room;
    Function *function; int functions, function_room;
    Decl *decl, *last_decl;
    Node *body, *last;              /* what is under `analog`, in order */
    int compiled;                   /* the word after (* compiled = *) plus one, or 0 */
};

struct VaFile {
    Arena arena;
    const char **word;
    int words, word_room, *after, after_room, bucket[BUCKETS];      /* bucket and after hold a word's number + 1 */
    VaModule **module;
    int modules, module_room;
    int *access, accesses, access_room;     /* words in pairs: how a discipline calls its potential and its flow */
    const char *source[64];                 /* the header that is built in, the file, and what it includes */
    int sources;
};

/* ---- from text to tokens -------------------------------------------------------------------- */

typedef enum { T_STOP, T_NAME, T_SYSTEM, T_NUMBER, T_TEXT, T_SIGN, T_TICK, T_BREAK } TokenKind;
typedef struct { TokenKind kind; int line, word; double num; bool whole, glued; } Token;    /* word: T_SIGN has its code. glued: no
                                                                                               blank before it */
typedef struct { Token *t; int n, room; } Tokens;
typedef struct { bool set; int args, *arg; Tokens body; } Macro;     /* args is -1 for one without brackets */

typedef struct {
    Stop stop;
    VaFile *f;
    Arena scratch;
    VaOpen open;
    void *context;
    Macro **macro;                  /* by word */
    int macro_room;
    Tokens all;
    int at, depth, skipping, ifs;   /* ifs: how many `ifdef we are in, skipping: the outermost false one, or 0 */
    bool taken[64];                 /* whether that `ifdef has had its true part */
    int about, units;               /* what the last (* *) said */
    bool instance;
    int compiled;                   /* and the word it gave for a compiled model plus one, or 0 */
    VaModule *m;
} Reader;

#define SIGN(a, b) ((a) | (b) << 8)

static int word_of(Reader *r, const char *s, size_t n) {
    VaFile *f = r->f;
    unsigned h = 2166136261u;
    for (size_t i = 0; i < n; i++) h = (h ^ (unsigned char)s[i]) * 16777619u;
    int *head = &f->bucket[h % BUCKETS];
    for (int k = *head; k; k = f->after[k - 1])
        if (!strncmp(f->word[k - 1], s, n) && !f->word[k - 1][n]) return k - 1;
    f->word = more(&f->arena, &r->stop, (void *)f->word, sizeof *f->word, f->words, &f->word_room);
    f->after = more(&f->arena, &r->stop, f->after, sizeof *f->after, f->words, &f->after_room);
    char *copy = take(&f->arena, &r->stop, n + 1);
    memcpy(copy, s, n);
    f->word[f->words] = copy;
    f->after[f->words] = *head;
    return (*head = ++f->words) - 1;
}

static int find_word(const VaFile *f, const char *s) {
    unsigned h = 2166136261u;
    for (const char *p = s; *p; p++) h = (h ^ (unsigned char)*p) * 16777619u;
    for (int k = f->bucket[h % BUCKETS]; k; k = f->after[k - 1]) if (!strcmp(f->word[k - 1], s)) return k - 1;
    return -1;
}

static void add_token(Reader *r, Tokens *to, Token t) {
    to->t = more(&r->scratch, &r->stop, to->t, sizeof t, to->n, &to->room);
    to->t[to->n++] = t;
}

static bool name_char(char c) { return isalnum((unsigned char)c) || c == '_' || c == '$'; }

static double scale_of(char c) {
    switch (c) {
        case 'T': return 1e12;  case 'G': return 1e9;   case 'M': return 1e6;   case 'K': case 'k': return 1e3;
        case 'm': return 1e-3;  case 'u': return 1e-6;  case 'n': return 1e-9;  case 'p': return 1e-12;
        case 'f': return 1e-15; case 'a': return 1e-18; default: return 0;
    }
}

static int source_called(Reader *r, const char *name) {
    VaFile *f = r->f;
    int most = (int)(sizeof f->source / sizeof *f->source) - 1, k = 0;
    while (k < f->sources && strcmp(f->source[k], name)) k++;
    if (k < f->sources) return k;
    if (k > most) { f->source[most] = "an included file"; return most; }
    char *copy = take(&f->arena, &r->stop, strlen(name) + 1);
    strcpy(copy, name);
    f->source[f->sources++] = copy;
    return k;
}

/* A `define goes on to the end of its line, so there and only there the end of a line is a token. */
static Tokens split(Reader *r, const char *s, const char *called) {
    static const char pairs[][3] = {"<+", "<=", ">=", "==", "!=", "&&", "||", "**", "<<", ">>", "~^", "^~", "(*", "*)"};
    Tokens to = {0};
    int line = source_called(r, called) * LINES + 1;
    const char *end = NULL;
    bool define = false;
    for (;;) {
        while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\f' || *s == '\v') s++;
        Token t = {.line = line, .glued = s == end};
        if (*s == '\\' && (s[1] == '\n' || (s[1] == '\r' && s[2] == '\n'))) { s += s[1] == '\r' ? 3 : 2; line++; continue; }
        if (*s == '\n' || !*s) {
            if (define) { t.kind = T_BREAK; add_token(r, &to, t); define = false; }
            if (!*s) break;
            s++; line++;
            continue;
        }
        if (s[0] == '/' && s[1] == '/') {
            while (*s && *s != '\n') s++;
            const char *stop = s;
            while (stop[-1] == '\r' || stop[-1] == ' ' || stop[-1] == '\t') stop--;
            if (define && *s && stop[-1] == '\\') { s++; line++; }
            continue;
        }
        if (s[0] == '/' && s[1] == '*') {
            for (s += 2; *s && !(s[0] == '*' && s[1] == '/'); s++) line += *s == '\n';
            if (!*s) fail(&r->stop, t.line, "a comment that never ends");
            s += 2;
            continue;
        }
        const char *from = s;
        if (*s == '"') {
            for (s++; *s && *s != '"' && *s != '\n'; s++) if (*s == '\\' && s[1]) s++;
            if (*s != '"') fail(&r->stop, line, "a text that never ends");
            t.kind = T_TEXT;
            t.word = word_of(r, from + 1, (size_t)(s++ - from - 1));
        } else if (*s == '`' || *s == '$' || isalpha((unsigned char)*s) || *s == '_') {
            t.kind = *s == '`' ? T_TICK : *s == '$' ? T_SYSTEM : T_NAME;
            if (t.kind != T_NAME) from = ++s;
            while (name_char(*s)) s++;
            t.word = word_of(r, from, (size_t)(s - from));
            if (t.kind == T_TICK && !strcmp(r->f->word[t.word], "define")) define = true;
        } else if (*s == '\\') {
            for (from = ++s; *s && !isspace((unsigned char)*s);) s++;
            t.kind = T_NAME;
            t.word = word_of(r, from, (size_t)(s - from));
        } else if (isdigit((unsigned char)*s) || (*s == '.' && isdigit((unsigned char)s[1]))) {
            char digits[80];
            int n = 0;
            t.whole = true;
            for (; isdigit((unsigned char)*s) || *s == '_' || *s == '.'; s++) {
                if (*s == '.') t.whole = false;
                if (*s != '_' && n < 60) digits[n++] = *s;
            }
            const char *e = s + 1 + (s[0] && (s[1] == '+' || s[1] == '-'));
            if ((*s == 'e' || *s == 'E') && isdigit((unsigned char)*e)) {
                t.whole = false;
                for (digits[n++] = 'e', s++; s < e || isdigit((unsigned char)*s); s++) if (n < 78) digits[n++] = *s;
            }
            digits[n] = 0;
            t.kind = T_NUMBER;
            t.num = strtod(digits, NULL);
            double scale = t.whole || !strchr(digits, 'e') ? scale_of(*s) : 0;
            if (scale > 0 && !name_char(s[1])) { t.num *= scale; t.whole = false; s++; }
            else if (name_char(*s) || *s == '\'') fail(&r->stop, line, "%s%c is not a number", digits, *s);
        } else {
            t.kind = T_SIGN;
            t.word = *s++;
            for (size_t k = 0; k < sizeof pairs / sizeof *pairs; k++)
                if (from[0] == pairs[k][0] && from[1] == pairs[k][1]) { t.word = SIGN(from[0], from[1]); s = from + 2; break; }
        }
        add_token(r, &to, t);
        end = s;
    }
    return to;
}

/* ---- the lines that start with ` ------------------------------------------------------------- */

/* The two headers every model includes. The numbers are those of the SI since 2019. */
static const char CONSTANTS[] =
    "`define M_E 2.7182818284590452354\n`define M_LOG2E 1.4426950408889634074\n`define M_LOG10E 0.43429448190325182765\n"
    "`define M_LN2 0.69314718055994530942\n`define M_LN10 2.30258509299404568402\n`define M_PI 3.14159265358979323846\n"
    "`define M_TWO_PI 6.28318530717958647693\n`define M_PI_2 1.57079632679489661923\n`define M_PI_4 0.78539816339744830962\n"
    "`define M_1_PI 0.31830988618379067154\n`define M_2_PI 0.63661977236758134308\n"
    "`define M_2_SQRTPI 1.12837916709551257390\n`define M_SQRT2 1.41421356237309504880\n"
    "`define M_SQRT1_2 0.70710678118654752440\n`define P_Q 1.602176634e-19\n`define P_C 2.99792458e8\n"
    "`define P_K 1.380649e-23\n`define P_H 6.62607015e-34\n`define P_EPS0 8.8541878128e-12\n"
    "`define P_U0 1.25663706212e-6\n`define P_CELSIUS0 273.15\n";
static const char DISCIPLINES[] =
    "nature Voltage; access=V; endnature nature Current; access=I; endnature nature Charge; access=Q; endnature "
    "nature Flux; access=Phi; endnature nature Magneto_Motive_Force; access=MMF; endnature "
    "nature Temperature; access=Temp; endnature nature Power; access=Pwr; endnature "
    "nature Position; access=Pos; endnature nature Velocity; access=Vel; endnature nature Force; access=F; endnature "
    "nature Angle; access=Theta; endnature nature Angular_Velocity; access=Omega; endnature "
    "nature Angular_Force; access=Tau; endnature "
    "discipline electrical; potential Voltage; flow Current; enddiscipline "
    "discipline voltage; potential Voltage; enddiscipline discipline current; flow Current; enddiscipline "
    "discipline magnetic; potential Magneto_Motive_Force; flow Flux; enddiscipline "
    "discipline thermal; potential Temperature; flow Power; enddiscipline "
    "discipline kinematic; potential Position; flow Force; enddiscipline "
    "discipline kinematic_v; potential Velocity; flow Force; enddiscipline "
    "discipline rotational; potential Angle; flow Angular_Force; enddiscipline "
    "discipline rotational_omega; potential Angular_Velocity; flow Angular_Force; enddiscipline ";

static Macro *macro_of(Reader *r, int word) {
    if (word >= r->macro_room) {
        int room = 2 * word + 256;
        Macro **p = take(&r->scratch, &r->stop, (size_t)room * sizeof *p);
        if (r->macro_room) memcpy(p, r->macro, (size_t)r->macro_room * sizeof *p);
        r->macro = p;
        r->macro_room = room;
    }
    if (!r->macro[word]) r->macro[word] = take(&r->scratch, &r->stop, sizeof(Macro));
    return r->macro[word];
}

static bool is_sign(const Token *t, int code) { return t->kind == T_SIGN && t->word == code; }

static void expand(Reader *r, const Token *t, int n);

static void include(Reader *r, const char *name, int line) {
    const char *file = name;
    for (const char *p = name; *p; p++) if (*p == '/' || *p == '\\') file = p + 1;
    if (!strncmp(file, "constant", 8) || !strcmp(file, "const.h")) {
        Tokens t = split(r, CONSTANTS, r->f->source[0]);
        expand(r, t.t, t.n);
        return;
    }
    if (!strncmp(file, "discipline", 10)) return;       /* read already */
    char *text = r->open ? r->open(r->context, name) : NULL;
    if (!text) fail(&r->stop, line, "it needs the file %s, which is not there", name);
    char *kept = take(&r->scratch, &r->stop, strlen(text) + 1);
    strcpy(kept, text);
    free(text);
    Tokens t = split(r, kept, file);
    expand(r, t.t, t.n);
}

/* Add the tokens to those of the file, with macros replaced and `ifdef and its kind obeyed. */
static void expand(Reader *r, const Token *t, int n) {
    if (++r->depth > 60) fail(&r->stop, n ? t->line : 0, "a macro or a file inside itself");
    for (int i = 0; i < n; i++) {
        if (t[i].kind != T_TICK) {
            if (!r->skipping && t[i].kind != T_BREAK) add_token(r, &r->all, t[i]);
            continue;
        }
        const char *what = r->f->word[t[i].word];
        int line = t[i].line;
        const Token *next = i + 1 < n ? &t[i + 1] : NULL;
        if (!strcmp(what, "ifdef") || !strcmp(what, "ifndef") || !strcmp(what, "elsif")) {
            if (!next || next->kind != T_NAME) fail(&r->stop, line, "`%s without a name", what);
            bool yes = macro_of(r, next->word)->set == (what[2] != 'n');
            i++;
            if (what[0] == 'i') {
                if (++r->ifs >= 64) fail(&r->stop, line, "`ifdef inside `ifdef, 64 deep");
                r->taken[r->ifs] = yes || r->skipping;
                if (!yes && !r->skipping) r->skipping = r->ifs;
            } else {
                if (!r->ifs) fail(&r->stop, line, "`elsif without `ifdef");
                yes = macro_of(r, next->word)->set;
                if (r->skipping == r->ifs && yes && !r->taken[r->ifs]) { r->skipping = 0; r->taken[r->ifs] = true; }
                else if (!r->skipping) r->skipping = r->ifs;
            }
        } else if (!strcmp(what, "else")) {
            if (!r->ifs) fail(&r->stop, line, "`else without `ifdef");
            if (r->skipping == r->ifs && !r->taken[r->ifs]) { r->skipping = 0; r->taken[r->ifs] = true; }
            else if (!r->skipping) r->skipping = r->ifs;
        } else if (!strcmp(what, "endif")) {
            if (!r->ifs) fail(&r->stop, line, "`endif without `ifdef");
            if (r->skipping == r->ifs) r->skipping = 0;
            r->ifs--;
        } else if (!strcmp(what, "define")) {
            int end = i + 1;
            while (end < n && t[end].kind != T_BREAK) end++;
            if (!r->skipping) {
                if (!next || next->kind != T_NAME) fail(&r->stop, line, "`define without a name");
                Macro *m = macro_of(r, next->word);
                *m = (Macro){.set = true, .args = -1};
                int k = i + 2, room = 0;
                /* An argument list has its bracket right behind the name. */
                if (k < end && is_sign(&t[k], '(') && t[k].glued) {
                    m->args = 0;
                    for (k++; k < end && t[k].kind == T_NAME; k++) {
                        m->arg = more(&r->scratch, &r->stop, m->arg, sizeof *m->arg, m->args, &room);
                        m->arg[m->args++] = t[k].word;
                        if (k + 1 < end && is_sign(&t[k + 1], ',')) k++;
                    }
                    if (k == end || !is_sign(&t[k], ')')) fail(&r->stop, line, "the arguments of `%s are not a list of names", r->f->word[next->word]);
                    k++;
                }
                for (; k < end; k++) add_token(r, &m->body, t[k]);
            }
            i = end;
        } else if (r->skipping) {
            continue;
        } else if (!strcmp(what, "undef")) {
            if (next && next->kind == T_NAME) { macro_of(r, next->word)->set = false; i++; }
        } else if (!strcmp(what, "include")) {
            if (!next || next->kind != T_TEXT) fail(&r->stop, line, "`include without a file");
            include(r, r->f->word[next->word], line);
            i++;
        } else if (!strcmp(what, "default_discipline") || !strcmp(what, "timescale") || !strcmp(what, "begin_keywords") ||
                   !strcmp(what, "default_transition")) {
            while (i + 1 < n && t[i + 1].line == line) i++;
        } else if (!strcmp(what, "resetall") || !strcmp(what, "end_keywords")) {
            continue;
        } else {
            Macro *m = macro_of(r, t[i].word);
            if (!m->set) fail(&r->stop, line, "`%s is not defined", what);
            Tokens full = {0};
            if (m->args < 0) full = m->body;
            else {
                if (!next || !is_sign(next, '(')) fail(&r->stop, line, "`%s needs its arguments", what);
                int from[64], to[64], got = 0, deep = 0, k = i + 2;
                from[0] = k;
                for (;; k++) {
                    if (k >= n) fail(&r->stop, line, "the arguments of `%s never end", what);
                    if (t[k].kind != T_SIGN) continue;
                    int c = t[k].word;
                    bool closes = c == ')' && !deep;
                    if (closes || (c == ',' && !deep)) {
                        if (got == 63) fail(&r->stop, line, "too many arguments for `%s", what);
                        to[got++] = k;
                        from[got] = k + 1;
                        if (closes) break;
                    } else if (c == '(' || c == '[' || c == '{' || c == SIGN('(', '*')) deep++;
                    else if (c == ')' || c == ']' || c == '}' || c == SIGN('*', ')')) deep--;
                }
                i = k;
                if (!m->args && from[0] == to[0]) got = 0;
                if (got != m->args) fail(&r->stop, line, "`%s takes %d arguments and got %d", what, m->args, got);
                for (k = 0; k < m->body.n; k++) {
                    int a = 0;
                    while (a < got && !(m->body.t[k].kind == T_NAME && m->body.t[k].word == m->arg[a])) a++;
                    if (a == got) add_token(r, &full, m->body.t[k]);
                    else for (int j = from[a]; j < to[a]; j++) add_token(r, &full, t[j]);
                }
            }
            for (int k = 0, first = r->all.n; k < 1; k++) {
                expand(r, full.t, full.n);
                while (first < r->all.n) r->all.t[first++].line = line;
            }
        }
    }
    r->depth--;
}

/* ---- from tokens to the tree ----------------------------------------------------------------- */

static Token *now(Reader *r) { return &r->all.t[r->at]; }
static Token *ahead(Reader *r, int n) { return &r->all.t[r->at + n < r->all.n ? r->at + n : r->all.n - 1]; }

static const char *spell(Reader *r, const Token *t, char *room) {
    if (t->kind == T_STOP) return "the end of the file";
    if (t->kind == T_NUMBER) { snprintf(room, 32, "%g", t->num); return room; }
    if (t->kind != T_SIGN) return r->f->word[t->word];
    snprintf(room, 32, "%c%c", t->word & 255, t->word >> 8);
    return room;
}

static bool sign(Reader *r, int code) {
    if (!is_sign(now(r), code)) return false;
    r->at++;
    return true;
}

static void need(Reader *r, int code) {
    char a[32];
    if (!sign(r, code)) fail(&r->stop, now(r)->line, "%c%c should be where %s is", code & 255, code >> 8 ? code >> 8 : ' ', spell(r, now(r), a));
}

static bool is_word(Reader *r, const Token *t, const char *s) { return t->kind == T_NAME && !strcmp(r->f->word[t->word], s); }
static bool word(Reader *r, const char *s) {
    if (!is_word(r, now(r), s)) return false;
    r->at++;
    return true;
}

static int name(Reader *r) {
    char a[32];
    if (now(r)->kind != T_NAME) fail(&r->stop, now(r)->line, "a name should be where %s is", spell(r, now(r), a));
    return r->all.t[r->at++].word;
}

static Node *new_node(Reader *r, Kind kind) {
    Node *n = take(&r->f->arena, &r->stop, sizeof *n);
    n->kind = kind;
    n->line = now(r)->line;
    return n;
}

static Node *expression(Reader *r);

static Node *arguments(Reader *r) {
    Node *first = NULL, **end = &first;
    if (sign(r, ')')) return NULL;
    do {
        Node *n;
        if (is_sign(now(r), ',') || is_sign(now(r), ')')) { n = new_node(r, X_NUMBER); n->whole = true; }     /* left out */
        else if (is_sign(now(r), '<') && ahead(r, 1)->kind == T_NAME && is_sign(ahead(r, 2), '>')) {
            n = new_node(r, X_PORT);
            r->at++;
            n->word = name(r);
            r->at++;
        } else n = expression(r);
        *end = n;
        end = &n->next;
    } while (sign(r, ','));
    need(r, ')');
    return first;
}

/* Everything that walks the tree calls itself, so a tree has a height. */
#define TALLEST 1000
static void on_top(Reader *r, Node *n, const Node *below) {
    if (below && below->tall >= n->tall) n->tall = below->tall + 1;
    if (n->tall > TALLEST) fail(&r->stop, n->line, "a formula with more than %d operations in a row", TALLEST);
}

static Node *twig(Reader *r, int op, Node *a, Node *b, Node *c) {
    Node *n = new_node(r, X_DO);
    n->op = op;
    n->a = a; n->b = b; n->c = c;
    on_top(r, n, a);
    on_top(r, n, b);
    on_top(r, n, c);
    return n;
}

static void deeper(Reader *r) {
    if (++r->depth > 200) fail(&r->stop, now(r)->line, "brackets, signs or blocks 200 deep");
}

/* Operators on whole numbers only, after those of formula.h */
enum { BIT_AND = F_OPS, BIT_OR, BIT_XOR, BIT_SAME, BIT_NOT, SHIFT_LEFT, SHIFT_RIGHT, UNEQUAL };

/* A value, without its sign */
static Node *atom(Reader *r) {
    Token *t = now(r);
    char a[32];
    Node *n;
    if (sign(r, '(')) {
        n = expression(r);
        need(r, ')');
    } else if (t->kind == T_NUMBER) {
        n = new_node(r, X_NUMBER);
        n->num = t->num;
        n->whole = t->whole;
        r->at++;
    } else if (t->kind == T_TEXT) {
        n = new_node(r, X_TEXT);
        n->word = t->word;
        r->at++;
    } else if (t->kind == T_SYSTEM || t->kind == T_NAME) {
        n = new_node(r, t->kind == T_SYSTEM ? X_SYSTEM : X_NAME);
        n->word = t->word;
        r->at++;
        if (sign(r, '(')) {
            if (n->kind == X_NAME) n->kind = X_CALL;
            n->a = arguments(r);
        } else if (n->kind == X_NAME && sign(r, '[')) {
            n->a = expression(r);
            need(r, ']');
        }
        for (const Node *k = n->a; k; k = k->next) on_top(r, n, k);
    } else fail(&r->stop, t->line, "a value should be where %s is", spell(r, t, a));
    return n;
}

static Node *signed_atom(Reader *r) {
    int op = sign(r, '-') ? F_NEG : sign(r, '!') ? F_NOT : sign(r, '~') ? BIT_NOT : sign(r, '+') ? F_ADD : -1;
    if (op < 0) return atom(r);
    deeper(r);
    Node *n = signed_atom(r);
    r->depth--;
    return op == F_ADD ? n : twig(r, op, n, NULL, NULL);
}

/* Unlike elsewhere, -a**b is (-a)**b here, and a**b**c is (a**b)**c. */
static Node *power(Reader *r) {
    Node *a = signed_atom(r);
    while (sign(r, SIGN('*', '*'))) a = twig(r, F_POW, a, signed_atom(r), NULL);
    return a;
}

/* Binary operators, those that bind least first */
static const struct { int code, op, level; } BINARY[] = {
    {SIGN('|', '|'), F_OR, 1}, {SIGN('&', '&'), F_AND, 2}, {'|', BIT_OR, 3}, {'^', BIT_XOR, 4}, {SIGN('~', '^'), BIT_SAME, 4},
    {SIGN('^', '~'), BIT_SAME, 4}, {'&', BIT_AND, 5}, {SIGN('=', '='), F_SAME, 6}, {SIGN('!', '='), UNEQUAL, 6},
    {'<', F_LESS, 7}, {'>', F_LESS, -7}, {SIGN('<', '='), F_LESS_EQ, 7}, {SIGN('>', '='), F_LESS_EQ, -7},
    {SIGN('<', '<'), SHIFT_LEFT, 8}, {SIGN('>', '>'), SHIFT_RIGHT, 8}, {'+', F_ADD, 9}, {'-', F_SUB, 9},
    {'*', F_MUL, 10}, {'/', F_DIV, 10}, {'%', F_MOD, 10},
};

static Node *binary(Reader *r, int level) {
    Node *a = power(r);
    for (;;) {
        size_t k = 0;
        while (k < sizeof BINARY / sizeof *BINARY && !is_sign(now(r), BINARY[k].code)) k++;
        if (k == sizeof BINARY / sizeof *BINARY || abs(BINARY[k].level) < level) return a;
        r->at++;
        Node *b = binary(r, abs(BINARY[k].level) + 1);
        a = BINARY[k].level < 0 ? twig(r, BINARY[k].op, b, a, NULL) : twig(r, BINARY[k].op, a, b, NULL);
    }
}

static Node *expression(Reader *r) {
    deeper(r);
    Node *a = binary(r, 1);
    if (sign(r, '?')) {
        Node *b = expression(r);
        need(r, ':');
        a = twig(r, F_IF, a, b, expression(r));
    }
    r->depth--;
    return a;
}

static void no_attributes(Reader *r) {
    r->about = r->units = -1;
    r->instance = false;
    r->compiled = 0;
}

/* (* desc="Channel length", units="m", type="instance" *) */
static void attributes(Reader *r) {
    if (is_sign(now(r), SIGN('(', '*'))) no_attributes(r);
    while (sign(r, SIGN('(', '*'))) {
        while (!sign(r, SIGN('*', ')'))) {
            const Token *key = now(r), *value = is_sign(ahead(r, 1), '=') && ahead(r, 2)->kind == T_TEXT ? ahead(r, 2) : NULL;
            if (key->kind == T_STOP) fail(&r->stop, key->line, "(* without *)");
            if (value && is_word(r, key, "desc")) r->about = value->word;
            if (value && is_word(r, key, "units")) r->units = value->word;
            if (value && is_word(r, key, "type")) r->instance = !strcmp(r->f->word[value->word], "instance");
            if (value && is_word(r, key, "compiled")) r->compiled = value->word + 1;
            r->at++;
        }
    }
}

/* real x, y[0:3], z = 1; */
static void variables(Reader *r, bool whole, Decl **end) {
    do {
        attributes(r);
        Decl *d = take(&r->f->arena, &r->stop, sizeof *d);
        d->word = name(r);
        d->whole = whole;
        if (sign(r, '[')) {
            d->low = expression(r);
            need(r, ':');
            d->high = expression(r);
            need(r, ']');
        }
        if (sign(r, '=')) d->start = expression(r);
        *end = d;
        end = &d->next;
    } while (sign(r, ','));
    need(r, ';');
}

static bool type_name(Reader *r, bool *whole) {
    *whole = is_word(r, now(r), "integer") || is_word(r, now(r), "genvar");
    if (!*whole && !is_word(r, now(r), "real") && !is_word(r, now(r), "string") && !is_word(r, now(r), "realtime")) return false;
    r->at++;
    return true;
}

static Node *statement(Reader *r);

static Node *block(Reader *r) {
    Node *n = new_node(r, S_BLOCK), **end = &n->b;
    Decl **last = &n->decl;
    if (sign(r, ':')) name(r);
    while (!word(r, "end")) {
        bool whole;
        attributes(r);
        if (now(r)->kind == T_STOP) fail(&r->stop, n->line, "a begin without its end");
        if (word(r, "parameter") || word(r, "localparam")) fail(&r->stop, now(r)->line, "a parameter inside a block");
        if (type_name(r, &whole)) {
            variables(r, whole, last);
            while (*last) last = &(*last)->next;
            continue;
        }
        *end = statement(r);
        end = &(*end)->next;
    }
    return n;
}

static Node *assignment(Reader *r) {
    Node *n = new_node(r, S_SET);
    n->word = name(r);
    if (sign(r, '[')) { n->a = expression(r); need(r, ']'); }
    need(r, '=');
    n->b = expression(r);
    return n;
}

static Node *one_statement(Reader *r);
static Node *statement(Reader *r) {
    deeper(r);
    Node *n = one_statement(r);
    r->depth--;
    return n;
}

static Node *one_statement(Reader *r) {
    attributes(r);
    Node *n;
    if (sign(r, ';')) return new_node(r, S_NOTHING);
    if (sign(r, '@')) {
        /* What a model does at the first step it does at every one, so that it can depend on nothing old. */
        int line = now(r)->line;
        bool every = !sign(r, '(');
        if (every) fail(&r->stop, line, "an event without brackets");
        for (int deep = 1; deep;) {
            Token *t = now(r);
            if (is_word(r, t, "cross") || is_word(r, t, "timer") || is_word(r, t, "above") || is_word(r, t, "final_step"))
                fail(&r->stop, line, "@(%s) is not supported", r->f->word[t->word]);
            if (t->kind == T_STOP) fail(&r->stop, line, "an event that never ends");
            deep += is_sign(t, '(') - is_sign(t, ')');
            r->at++;
        }
        return statement(r);
    }
    if (word(r, "begin")) return block(r);
    if (word(r, "if")) {
        n = new_node(r, S_IF);
        need(r, '(');
        n->a = expression(r);
        need(r, ')');
        n->b = statement(r);
        attributes(r);
        if (word(r, "else")) n->c = statement(r);
        return n;
    }
    if (word(r, "while") || word(r, "repeat")) {
        n = new_node(r, is_word(r, ahead(r, -1), "while") ? S_WHILE : S_REPEAT);
        need(r, '(');
        n->a = expression(r);
        need(r, ')');
        n->b = statement(r);
        return n;
    }
    if (word(r, "for") || word(r, "generate")) {
        n = new_node(r, S_BLOCK);
        need(r, '(');
        n->b = assignment(r);
        need(r, ';');
        Node *loop = n->b->next = new_node(r, S_WHILE);
        loop->a = expression(r);
        need(r, ';');
        Node *step = assignment(r);
        need(r, ')');
        loop->b = new_node(r, S_BLOCK);
        loop->b->b = statement(r);
        loop->b->b->next = step;
        return n;
    }
    if (word(r, "case") || word(r, "casex") || word(r, "casez")) {
        need(r, '(');
        Node *of = expression(r), *other = NULL, *first = NULL, **end = &first;
        int cases = 0;
        need(r, ')');
        while (!word(r, "endcase")) {
            attributes(r);
            if (++cases > TALLEST) fail(&r->stop, now(r)->line, "more than %d cases", TALLEST);
            if (word(r, "default")) { sign(r, ':'); other = statement(r); continue; }
            Node *test = NULL;
            do {
                Node *same = twig(r, F_SAME, of, expression(r), NULL);
                test = test ? twig(r, F_OR, test, same, NULL) : same;
            } while (sign(r, ','));
            need(r, ':');
            n = new_node(r, S_IF);
            n->a = test;
            n->b = statement(r);
            *end = n;
            end = &n->c;
        }
        *end = other;
        return first ? first : other ? other : new_node(r, S_NOTHING);
    }
    if (now(r)->kind == T_SYSTEM) {
        n = new_node(r, S_TASK);
        n->word = r->all.t[r->at++].word;
        if (sign(r, '(')) n->a = arguments(r);
        need(r, ';');
        return n;
    }
    if (now(r)->kind == T_NAME && is_sign(ahead(r, 1), '(')) {
        n = new_node(r, S_GIVE);
        n->word = name(r);
        r->at++;
        n->a = arguments(r);
        if (is_sign(now(r), ':')) fail(&r->stop, n->line, "an indirect assignment, %s(...) : ..., is not supported", r->f->word[n->word]);
        need(r, SIGN('<', '+'));
        n->b = expression(r);
        need(r, ';');
        return n;
    }
    n = assignment(r);
    need(r, ';');
    return n;
}

/* ---- modules --------------------------------------------------------------------------------- */

static int net_of(Reader *r, int w, bool make) {
    VaModule *m = r->m;
    for (int k = 0; k < m->nets; k++) if (m->net[k].word == w) return k;
    if (!make) fail(&r->stop, now(r)->line, "there is no node called %s", r->f->word[w]);
    m->net = more(&r->f->arena, &r->stop, m->net, sizeof *m->net, m->nets, &m->net_room);
    m->net[m->nets] = (Net){.word = w};
    return m->nets++;
}

static int discipline_of(const VaFile *f, int w) {
    for (int k = 0; k < f->accesses; k += 3) if (f->access[k] == w) return k;
    return -1;
}

static void net_names(Reader *r) {
    if (is_sign(now(r), '[')) fail(&r->stop, now(r)->line, "a group of nodes under one name is not supported");
    do {
        attributes(r);
        net_of(r, name(r), true);
        if (is_sign(now(r), '[')) fail(&r->stop, now(r)->line, "a group of nodes under one name is not supported");
    } while (sign(r, ','));
}

static void parameters(Reader *r, bool local) {
    bool whole = false, typed = false, text = false;
    if (is_word(r, now(r), "string")) text = true;
    typed = type_name(r, &whole);
    do {
        attributes(r);
        VaModule *m = r->m;
        m->param = more(&r->f->arena, &r->stop, m->param, sizeof *m->param, m->params, &m->param_room);
        Param *p = &m->param[m->params++];
        *p = (Param){.line = now(r)->line, .same_as = -1, .local = local, .about = r->about, .units = r->units, .instance = r->instance};
        p->word = name(r);
        if (is_sign(now(r), '[')) fail(&r->stop, p->line, "%s, a parameter with several values, is not supported", r->f->word[p->word]);
        need(r, '=');
        p->value = expression(r);
        p->text = text || (!typed && p->value->kind == X_TEXT);
        p->whole = whole;
        p->typed = typed;
        Range **end = &p->range;
        while (is_word(r, now(r), "from") || is_word(r, now(r), "exclude")) {
            Range *q = take(&r->f->arena, &r->stop, sizeof *q);
            q->outside = word(r, "exclude");
            if (!q->outside) r->at++;
            if (is_sign(now(r), '{') || is_sign(now(r), '\'')) {        /* a list of allowed texts */
                while (!sign(r, '}')) { if (now(r)->kind == T_STOP) need(r, '}'); r->at++; }
                continue;
            }
            if (is_sign(now(r), '(') || is_sign(now(r), '[')) {
                int mark = r->at;
                q->open_low = is_sign(now(r), '(');
                r->at++;
                q->low = expression(r);
                if (sign(r, ':')) {
                    q->high = expression(r);
                    q->open_high = sign(r, ')');
                    if (!q->open_high) need(r, ']');
                } else {
                    r->at = mark;
                    q->low = q->high = expression(r);
                    q->open_low = q->open_high = false;
                }
            } else q->low = q->high = expression(r);
            *end = q;
            end = &q->next;
        }
    } while (sign(r, ','));
    attributes(r);
    if (!is_sign(now(r), ')')) need(r, ';');
}

static void function(Reader *r) {
    VaModule *m = r->m;
    m->function = more(&r->f->arena, &r->stop, m->function, sizeof *m->function, m->functions, &m->function_room);
    Function f = {0};
    type_name(r, &f.whole);
    f.word = name(r);
    need(r, ';');
    Decl **args = &f.args, **locals = &f.locals;
    Node **end = &f.body;
    while (!word(r, "endfunction")) {
        attributes(r);
        bool whole, in = word(r, "input"), out = !in && word(r, "output"), both = !in && !out && word(r, "inout");
        if (now(r)->kind == T_STOP) fail(&r->stop, now(r)->line, "the function %s never ends", r->f->word[f.word]);
        if (in || out || both) {
            type_name(r, &whole);
            Decl **from = args;
            variables(r, false, args);
            for (; *args; args = &(*args)->next) { (*args)->in = in || both; (*args)->out = out || both; }
            args = from;
            while (*args) args = &(*args)->next;
        } else if (type_name(r, &whole)) {
            Decl *list = NULL;
            variables(r, whole, &list);
            while (list) {
                /* The type of an argument comes on a line of its own. */
                Decl *next = list->next, *a = f.args;
                while (a && a->word != list->word) a = a->next;
                list->next = NULL;
                if (a) a->whole = whole;
                else { *locals = list; locals = &list->next; }
                list = next;
            }
        } else {
            *end = statement(r);
            end = &(*end)->next;
        }
    }
    m->function[m->functions++] = f;
}

static void module(Reader *r) {
    VaFile *f = r->f;
    VaModule *m = r->m = take(&f->arena, &r->stop, sizeof *m);
    m->file = f;
    m->compiled = r->compiled;
    r->compiled = 0;
    m->word = name(r);
    int start = now(r)->line;
    if (sign(r, '#')) {
        need(r, '(');
        while (word(r, "parameter")) parameters(r, false);
        need(r, ')');
    }
    if (sign(r, '(') && !sign(r, ')')) {
        do {
            attributes(r);
            if (word(r, "inout") || word(r, "input") || word(r, "output")) {}
            if (now(r)->kind == T_NAME && ahead(r, 1)->kind == T_NAME) r->at++;     /* its discipline */
            if (is_sign(now(r), '[')) fail(&r->stop, start, "a group of nodes under one name is not supported");
            m->net[net_of(r, name(r), true)].port = true;
            attributes(r);
        } while (sign(r, ','));
        need(r, ')');
    }
    m->ports = m->nets;
    need(r, ';');
    Decl **vars = &m->decl;
    Node **end = &m->body, *early = NULL, **early_end = &early;
    while (!word(r, "endmodule")) {
        no_attributes(r);
        attributes(r);
        Token *t = now(r);
        char a[32];
        bool whole;
        if (t->kind == T_STOP) fail(&r->stop, start, "the module %s never ends", f->word[m->word]);
        if (sign(r, ';')) continue;
        if (word(r, "parameter")) parameters(r, false);
        else if (word(r, "localparam")) parameters(r, true);
        else if (word(r, "aliasparam")) {
            m->param = more(&f->arena, &r->stop, m->param, sizeof *m->param, m->params, &m->param_room);
            Param *p = &m->param[m->params++];
            *p = (Param){.line = t->line, .about = -1, .units = -1};
            p->word = name(r);
            need(r, '=');
            int of = name(r);
            for (p->same_as = 0; m->param[p->same_as].word != of; p->same_as++)
                if (p->same_as >= m->params - 2) fail(&r->stop, t->line, "there is no parameter called %s", f->word[of]);
            if (m->param[p->same_as].same_as >= 0) p->same_as = m->param[p->same_as].same_as;
            need(r, ';');
        } else if (type_name(r, &whole)) {
            variables(r, whole, vars);
            while (*vars) vars = &(*vars)->next;
        } else if (word(r, "inout") || word(r, "input") || word(r, "output")) {
            if (now(r)->kind == T_NAME && ahead(r, 1)->kind == T_NAME) r->at++;
            net_names(r);
            need(r, ';');
        } else if (word(r, "ground")) {
            if (now(r)->kind == T_NAME && ahead(r, 1)->kind == T_NAME) r->at++;
            do m->net[net_of(r, name(r), true)].ground = true; while (sign(r, ','));
            need(r, ';');
        } else if (word(r, "branch")) {
            need(r, '(');
            if (is_sign(now(r), '<')) fail(&r->stop, t->line, "a branch through a port is not supported");
            int p = net_of(r, name(r), false), q = sign(r, ',') ? net_of(r, name(r), false) : -1;
            need(r, ')');
            do {
                m->branch = more(&f->arena, &r->stop, m->branch, sizeof *m->branch, m->branches, &m->branch_room);
                m->branch[m->branches++] = (Branch){name(r), p, q};
            } while (sign(r, ','));
            need(r, ';');
        } else if (word(r, "analog")) {
            if (word(r, "function")) function(r);
            else if (word(r, "initial")) { *early_end = statement(r); early_end = &(*early_end)->next; }
            else { *end = statement(r); end = &(*end)->next; }
        } else if (t->kind == T_NAME && discipline_of(f, t->word) >= 0) {
            r->at++;
            net_names(r);
            need(r, ';');
        } else if (t->kind == T_NAME && (ahead(r, 1)->kind == T_NAME || is_sign(ahead(r, 1), '#')))
            fail(&r->stop, t->line, "%s, a part inside a module, is not supported", spell(r, t, a));
        else fail(&r->stop, t->line, "%s is not understood here", spell(r, t, a));
    }
    if (early) { *early_end = m->body; m->body = early; }
    f->module = more(&f->arena, &r->stop, f->module, sizeof *f->module, f->modules, &f->module_room);
    f->module[f->modules++] = m;
}

/* nature Voltage; access = V; endnature   discipline electrical; potential Voltage; flow Current; enddiscipline */
static void natures(Reader *r, int (*known)[2], int *n) {
    VaFile *f = r->f;
    while (now(r)->kind != T_STOP) {
        attributes(r);
        if (word(r, "nature")) {
            int w = name(r);
            while (!word(r, "endnature")) {
                if (now(r)->kind == T_STOP) fail(&r->stop, 0, "a nature that never ends");
                if (word(r, "access") && sign(r, '=') && *n < 64) { known[*n][0] = w; known[(*n)++][1] = name(r); }
                else r->at++;
            }
        } else if (word(r, "discipline")) {
            int w = name(r), way[2] = {-1, -1};
            while (!word(r, "enddiscipline")) {
                if (now(r)->kind == T_STOP) fail(&r->stop, 0, "a discipline that never ends");
                int k = word(r, "potential") ? 0 : word(r, "flow") ? 1 : -1;
                if (k < 0 || now(r)->kind != T_NAME) { r->at++; continue; }
                int of = name(r);
                for (int i = 0; i < *n; i++) if (known[i][0] == of) way[k] = known[i][1];
            }
            for (int k = 0; k < 3; k++) {
                f->access = more(&f->arena, &r->stop, f->access, sizeof *f->access, f->accesses, &f->access_room);
                f->access[f->accesses++] = k ? way[k - 1] : w;
            }
        } else if (word(r, "module") || word(r, "macromodule")) module(r);
        else {
            char a[32];
            fail(&r->stop, now(r)->line, "%s is not understood here", spell(r, now(r), a));
        }
    }
}

VaFile *va_read(const char *text, const char *called, VaOpen open, void *context, char *err, size_t err_size) {
    VaFile *f = calloc(1, sizeof *f);
    Reader *r = calloc(1, sizeof *r);
    int (*known)[2] = calloc(64, sizeof *known), natures_known = 0;
    if (err_size) snprintf(err, err_size, "out of memory");
    if (!f || !r || !known) { free(f); free(r); free(known); return NULL; }
    r->f = f;
    r->open = open;
    r->context = context;
    r->stop = (Stop){.err = err, .size = err_size, .file = f->source};
    if (setjmp(r->stop.out)) {
        drop(&r->scratch);
        free(r);
        free(known);
        va_free(f);
        return NULL;
    }
    const char *source[] = {DISCIPLINES, text}, *names[] = {"the built-in header", called};
    for (int k = 0; k < 2; k++) {
        Tokens t = split(r, source[k], names[k]);
        r->all.n = r->at = r->depth = 0;
        expand(r, t.t, t.n);
        if (r->ifs) fail(&r->stop, 0, "%s has an `ifdef without its `endif", names[k]);
        add_token(r, &r->all, (Token){.kind = T_STOP, .line = t.n ? t.t[t.n - 1].line : 1});
        natures(r, known, &natures_known);
    }
    if (!f->modules) fail(&r->stop, 0, "%s has no module in it", called);
    drop(&r->scratch);
    free(r);
    free(known);
    return f;
}

void va_free(VaFile *f) {
    if (!f) return;
    drop(&f->arena);
    free(f);
}

int va_modules(const VaFile *f) { return f->modules; }
const VaModule *va_module(const VaFile *f, int k) { return f->module[k]; }
const char *va_name(const VaModule *m) { return m->file->word[m->word]; }
int va_ports(const VaModule *m) { return m->ports; }
const char *va_port(const VaModule *m, int k) { return m->file->word[m->net[k].word]; }
int va_params(const VaModule *m) { return m->params; }
VaParam va_param(const VaModule *m, int k) {
    const Param *p = &m->param[k];
    const char *const *w = m->file->word;
    return (VaParam){.name = w[p->word], .about = p->about >= 0 ? w[p->about] : "", .units = p->units >= 0 ? w[p->units] : "",
                     .instance = p->instance, .text = p->text};
}

/* ---- setting the parameters ------------------------------------------------------------------ */

typedef enum { V_NUMBER, V_STEP, V_TEXT } ValueKind;
typedef struct { ValueKind kind; bool whole, unset; int at; double num; } Value;    /* at: the step's register, or a text */

/* Steps beyond those of formula.h. The first gives the voltage from unknown a to unknown b, where -1 is ground. */
enum { V_ACROSS = F_OPS, V_COPY, V_SLOPE, V_UNLESS, V_GOTO, V_KIND };
/* What a step takes is a register, or -(k + 1) for constant k. V_SLOPE is how fast a moves with unknown b.
   V_UNLESS goes b steps further if a is 0, and V_GOTO always does. V_KIND is whether the analysis is one of a. */
typedef struct { int op, d, a, b, c; } Step;
typedef struct { Step *s; int n, room; } Code;

typedef enum { B_NONE, B_VAR, B_PARAM, B_NET, B_BRANCH, B_FUNCTION } BindKind;
typedef struct { BindKind kind; int at, low, count; bool whole; } Bind;
typedef struct { int word; Bind was; } Hidden;
typedef struct { int var; Value v; } Change;
typedef struct { int a, b, word, sum; bool flow, potential, sensed; } Path;     /* word: -1 for one without a name */
typedef struct { bool sum; Value of, start; } Rate;

typedef struct {
    Stop stop;
    Arena arena;
    const VaModule *m;
    const VaFile *f;
    Value *param;
    bool *given;
    int connected, line;
    double kelvin;
    char *note;
    size_t note_size;
    bool noise;

    Bind *bind;                                     /* what each word means now */
    Hidden *hidden;     int hides, hidden_room;
    Value *var;         int vars, var_room;
    int *stamp, *slot, stamp_room, slot_room, stamps;       /* for joining two arms, by variable */
    int rounds;             /* of all loops so far */
    int deep;               /* how much is inside something else just now */
    Change *log;        int logs, log_room;
    Code *code, main;
    int regs, dynamic, calls;                       /* dynamic: how many arms we are in that a voltage chooses */
    double *constant;   int constants, constant_room;
    Step *seen;         int seens, seen_room, *link, link_room, bucket[BUCKETS];    /* steps that need no repeating */

    /* What the last round found, and what this one does */
    int *joined, *place;                            /* for each net: the one it is part of, and its unknown */
    bool *used;
    Path *old;          int olds;
    Path *path;         int paths, path_room;
    int *path_place, rate_place, old_rates;
    Rate *rate;         int rates, rate_room;
    const char *last_words;
} Run;

/* Something to know about the module that is no reason to refuse it. Said once. */
static void remark(Run *r, const char *form, ...) {
    char text[200];
    va_list list;
    va_start(list, form);
    vsnprintf(text, sizeof text, form, list);
    va_end(list);
    size_t n = strlen(r->note);
    if (!strstr(r->note, text) && n + strlen(text) + 3 < r->note_size) snprintf(r->note + n, r->note_size - n, "%s%s", n ? ". " : "", text);
}

static Value number(double x, bool whole) { return (Value){.kind = V_NUMBER, .num = x, .whole = whole}; }
static bool same(Value a, Value b) {
    if (a.kind != b.kind || a.whole != b.whole) return false;
    return a.kind == V_NUMBER ? !memcmp(&a.num, &b.num, sizeof a.num) : a.at == b.at;
}

static int operand(Run *r, Value v) {
    if (v.kind == V_STEP) return v.at;
    if (v.kind == V_TEXT) fail(&r->stop, r->line, "a text where a number should be");
    for (int k = r->constants - 1; k >= 0; k--) if (!memcmp(&r->constant[k], &v.num, sizeof v.num)) return -(k + 1);
    r->constant = more(&r->arena, &r->stop, r->constant, sizeof *r->constant, r->constants, &r->constant_room);
    r->constant[r->constants++] = v.num;
    return -r->constants;
}

static void emit(Run *r, Code *c, Step s) {
    c->s = more(&r->arena, &r->stop, c->s, sizeof s, c->n, &c->room);
    c->s[c->n++] = s;
}

/* A step whose result only depends on what it takes, done once however often the source asks for it */
static Value put_step(Run *r, Step s, bool whole) {
    unsigned h = ((unsigned)s.op * 31u + (unsigned)s.a * 7919u + (unsigned)s.b * 104729u + (unsigned)s.c * 1299709u) % BUCKETS;
    for (int k = r->bucket[h]; k; k = r->link[k - 1]) {
        const Step *q = &r->seen[k - 1];
        if (q->op == s.op && q->a == s.a && q->b == s.b && q->c == s.c) return (Value){.kind = V_STEP, .at = q->d, .whole = whole};
    }
    s.d = r->regs++;
    emit(r, r->code, s);
    r->seen = more(&r->arena, &r->stop, r->seen, sizeof s, r->seens, &r->seen_room);
    r->link = more(&r->arena, &r->stop, r->link, sizeof *r->link, r->seens, &r->link_room);
    r->seen[r->seens] = s;
    r->link[r->seens] = r->bucket[h];
    r->bucket[h] = ++r->seens;
    return (Value){.kind = V_STEP, .at = s.d, .whole = whole};
}

static void forget(Run *r, int mark) {
    while (r->seens > mark) {
        const Step *s = &r->seen[--r->seens];
        unsigned h = ((unsigned)s->op * 31u + (unsigned)s->a * 7919u + (unsigned)s->b * 104729u + (unsigned)s->c * 1299709u) % BUCKETS;
        r->bucket[h] = r->link[r->seens];
    }
}

static bool is(Value v, double x) { return v.kind == V_NUMBER && v.num == x; }

/* 3 + 0.0 is the same number as 3 and no longer a whole one, which a division after it has to know. */
static Value as(Value v, bool whole) { v.whole = whole; return v; }

static Value put(Run *r, FormulaOp op, Value a, Value b, bool whole) {
    int takes = formula_takes(op);
    if (a.kind == V_TEXT || (takes > 1 && b.kind == V_TEXT)) fail(&r->stop, r->line, "a text where a number should be");
    if (a.kind == V_NUMBER && (takes < 2 || b.kind == V_NUMBER)) {
        double skip[3];
        return number(formula_math(op, a.num, takes < 2 ? 0 : b.num, 0, &skip[0], &skip[1], &skip[2]), whole);
    }
    switch (op) {
        case F_ADD: if (is(a, 0)) return as(b, whole); if (is(b, 0)) return as(a, whole); break;
        case F_SUB: if (is(b, 0)) return as(a, whole); if (is(a, 0)) return put(r, F_NEG, b, b, whole); break;
        case F_MUL:
            if (is(a, 0) || is(b, 0)) return number(0, whole);
            if (is(a, 1)) return as(b, whole);
            if (is(b, 1)) return as(a, whole);
            if (is(a, -1)) return put(r, F_NEG, b, b, whole);
            if (is(b, -1)) return put(r, F_NEG, a, a, whole);
            break;
        case F_DIV: if (is(a, 0)) return number(0, whole); if (is(b, 1)) return as(a, whole); break;
        case F_POW:
            if (is(b, 0)) return number(1, whole);
            if (is(b, 1)) return as(a, whole);
            if (is(b, 2)) return put(r, F_MUL, a, a, whole);
            break;
        case F_AND: if (is(a, 0) || is(b, 0)) return number(0, true); break;
        case F_OR: if ((a.kind == V_NUMBER && a.num != 0) || (b.kind == V_NUMBER && b.num != 0)) return number(1, true); break;
        default: break;
    }
    return put_step(r, (Step){.op = op, .a = operand(r, a), .b = takes > 1 ? operand(r, b) : 0}, whole);
}

static Value put1(Run *r, FormulaOp op, Value a, bool whole) { return put(r, op, a, number(0, false), whole); }

/* As a variable holds it: an integer rounds what it gets, and a real number stays one. */
static Value stored(Run *r, Value v, bool whole) {
    if (v.kind == V_TEXT) return v;
    return as(whole && !v.whole ? put1(r, F_ROUND, v, true) : v, whole);
}

static void set(Run *r, int var, Value v) {
    if (r->dynamic) {
        r->log = more(&r->arena, &r->stop, r->log, sizeof *r->log, r->logs, &r->log_room);
        r->log[r->logs++] = (Change){var, r->var[var]};
    }
    r->var[var] = v;
}

static int new_vars(Run *r, int n) {
    int first = r->vars;
    while (n-- > 0) {
        r->var = more(&r->arena, &r->stop, r->var, sizeof *r->var, r->vars, &r->var_room);
        r->stamp = more(&r->arena, &r->stop, r->stamp, sizeof *r->stamp, r->vars, &r->stamp_room);
        r->slot = more(&r->arena, &r->stop, r->slot, sizeof *r->slot, r->vars, &r->slot_room);
        r->stamp[r->vars] = 0;
        r->var[r->vars++] = number(0, false);
    }
    return first;
}

static void hide(Run *r, int word, Bind now) {
    r->hidden = more(&r->arena, &r->stop, r->hidden, sizeof *r->hidden, r->hides, &r->hidden_room);
    r->hidden[r->hides++] = (Hidden){word, r->bind[word]};
    r->bind[word] = now;
}
static void unhide(Run *r, int mark) {
    while (r->hides > mark) { r->hides--; r->bind[r->hidden[r->hides].word] = r->hidden[r->hides].was; }
}

static Value eval(Run *r, const Node *n);
static void perform(Run *r, const Node *s);

/* A formula inside a formula, a case after a case, a function that asks a function: the card is made by functions
   that call themselves, and each call takes room on the stack. The parts of a file are short enough one by one, but a
   function puts a long one inside a long one. `by` is about how much room it is, in calls of eval(). */
static void inside(Run *r, int line, int by) {
    if ((r->deep += by) > DEEPEST) fail(&r->stop, line, "too much inside one another: cases, ifs, functions and formulas");
}

static double fixed(Run *r, const Node *n) {
    Value v = eval(r, n);
    if (v.kind != V_NUMBER) fail(&r->stop, r->line, "a number that a voltage decides, where it has to be fixed");
    return v.num;
}

static void declare(Run *r, const Decl *d) {
    for (; d; d = d->next) {
        int low = d->low ? (int)fixed(r, d->low) : 0, high = d->high ? (int)fixed(r, d->high) : 0;
        if (high < low) { int t = low; low = high; high = t; }
        if (high - low > 100000) fail(&r->stop, r->line, "%s has too many values", r->f->word[d->word]);
        Value start = d->start ? stored(r, eval(r, d->start), d->whole) : number(0, d->whole);
        start.unset = !d->start;
        int at = new_vars(r, high - low + 1);
        for (int k = at; k < r->vars; k++) r->var[k] = start;
        hide(r, d->word, (Bind){B_VAR, at, low, high - low + 1, d->whole});
    }
}

/* ---- arms and loops that a voltage decides ---- */

/* Run one arm into code of its own and undo what it did to the variables. Returns what they had become. */
static Change *arm(Run *r, const Node *n, bool expression_only, Code *code, Value *result, int *changes) {
    Code *outer = r->code;
    int mark = r->logs, seen = r->seens, vars = r->vars, id;
    r->code = code;
    r->dynamic++;
    if (expression_only) *result = eval(r, n);
    else if (n) perform(r, n);
    r->dynamic--;
    r->code = outer;
    forget(r, seen);
    id = ++r->stamps;
    Change *list = take(&r->arena, &r->stop, (size_t)(r->logs - mark + 1) * sizeof *list);
    *changes = 0;
    for (int k = r->logs - 1; k >= mark; k--) {
        int v = r->log[k].var;
        if (v >= vars || r->stamp[v] == id) continue;
        r->stamp[v] = id;
        list[(*changes)++] = (Change){v, r->var[v]};
    }
    while (r->logs > mark) { r->logs--; r->var[r->log[r->logs].var] = r->log[r->logs].v; }
    return list;
}

static Value join(Run *r, Code *a, Value va, Code *b, Value vb) {
    if (same(va, vb)) return va;
    int d = r->regs++;
    emit(r, a, (Step){.op = V_COPY, .d = d, .a = operand(r, va)});
    emit(r, b, (Step){.op = V_COPY, .d = d, .a = operand(r, vb)});
    return (Value){.kind = V_STEP, .at = d, .whole = va.whole && vb.whole};
}

static void fork(Run *r, Value test, const Code *yes, const Code *no) {
    if (!yes->n && !no->n) return;
    emit(r, r->code, (Step){.op = V_UNLESS, .a = operand(r, test), .b = yes->n + (no->n > 0)});
    for (int k = 0; k < yes->n; k++) emit(r, r->code, yes->s[k]);
    if (no->n) emit(r, r->code, (Step){.op = V_GOTO, .b = no->n});
    for (int k = 0; k < no->n; k++) emit(r, r->code, no->s[k]);
}

/* Which branches are voltages so far, and which are currents. An arm adds to them, and the other arm starts from
   what was there before. */
static Path *paths_now(Run *r) {
    Path *p = take(&r->arena, &r->stop, ((size_t)r->paths + 1) * sizeof *p);
    if (r->paths) memcpy(p, r->path, (size_t)r->paths * sizeof *p);
    return p;
}

static Value choose(Run *r, Value test, const Node *a, const Node *b, bool expression_only) {
    Code yes = {0}, no = {0};
    Value va = {0}, vb = {0}, result = {0};
    int na, nb, before = r->paths, line = r->line;
    inside(r, line, 3);
    const Path *was = expression_only ? NULL : paths_now(r);
    Change *ca = arm(r, a, expression_only, &yes, &va, &na);
    int then = r->paths;
    const Path *first = expression_only ? NULL : paths_now(r);
    for (int k = 0; first && k < then; k++) {
        r->path[k].flow = k < before && was[k].flow;
        r->path[k].potential = k < before && was[k].potential;
    }
    Change *cb = arm(r, b, expression_only, &no, &vb, &nb);
    for (int k = 0; first && k < r->paths; k++) {
        Path *p = &r->path[k];
        if (p->potential != (k < then && first[k].potential)) fail(&r->stop, line, "a voltage decides whether there is a voltage source between two nodes");
        p->flow = p->flow || (k < then && first[k].flow);
    }
    int id = ++r->stamps, outs = 0;
    Change *out = take(&r->arena, &r->stop, (size_t)(na + nb + 1) * sizeof *out);
    for (int k = 0; k < nb; k++) { r->stamp[cb[k].var] = id; r->slot[cb[k].var] = k; }
    for (int k = 0; k < na; k++) {
        int v = ca[k].var;
        bool both = r->stamp[v] == id;
        out[outs++] = (Change){v, join(r, &yes, ca[k].v, &no, both ? cb[r->slot[v]].v : r->var[v])};
        r->stamp[v] = 0;
    }
    for (int k = 0; k < nb; k++) {
        int v = cb[k].var;
        if (r->stamp[v] == id) out[outs++] = (Change){v, join(r, &yes, r->var[v], &no, cb[k].v)};
    }
    if (expression_only) result = join(r, &yes, va, &no, vb);
    fork(r, test, &yes, &no);
    for (int k = 0; k < outs; k++) set(r, out[k].var, out[k].v);
    r->deep -= 3;
    return result;
}

static Value truth(Run *r, const Node *n) {
    Value v = eval(r, n);
    if (v.kind == V_TEXT) fail(&r->stop, n->line, "a text where a number should be");
    return v;
}

static void another_round(Run *r, const Node *s) {
    if (++r->rounds > ALL_ROUNDS) fail(&r->stop, s->line, "loops that go on for too long");
}

static void loop(Run *r, const Node *s) {
    Value test;
    for (int k = 0;; k++) {
        test = truth(r, s->a);
        if (test.kind != V_NUMBER) break;
        if (test.num == 0) return;
        if (k == ROUNDS) fail(&r->stop, s->line, "a loop that never ends");
        another_round(r, s);
        perform(r, s->b);
    }
    /* A voltage decides when it ends. Everything the loop touches gets a register of its own for good. What it
       touches can grow once those are no longer known numbers, so look again until it does not. */
    Change *list;
    const Path *was = paths_now(r);
    int before = r->paths;
    inside(r, s->line, 3);
    int n = 0, *reg = NULL, *var = NULL, regs = 0, room = 0, room2 = 0;
    Value skip;
    for (bool grew = true; grew;) {
        Code trial = {0};
        int known = r->paths;
        list = arm(r, s->b, false, &trial, &skip, &n);
        grew = r->paths > known;            /* what a new branch adds up is not in the list yet */
        for (int k = 0; k < n; k++) {
            int i = 0;
            while (i < regs && var[i] != list[k].var) i++;
            if (i < regs) continue;
            grew = true;
            reg = more(&r->arena, &r->stop, reg, sizeof *reg, regs, &room);
            var = more(&r->arena, &r->stop, var, sizeof *var, regs, &room2);
            var[regs] = list[k].var;
            reg[regs] = r->regs++;
            Value was = r->var[var[regs]];
            emit(r, r->code, (Step){.op = V_COPY, .d = reg[regs], .a = operand(r, was)});
            set(r, var[regs], (Value){.kind = V_STEP, .at = reg[regs], .whole = was.whole && list[k].v.whole});
            regs++;
        }
    }
    Code head = {0}, body = {0};
    int none;
    arm(r, s->a, true, &head, &test, &none);
    list = arm(r, s->b, false, &body, &skip, &n);
    for (int k = 0; k < r->paths; k++)
        if (r->path[k].potential && !(k < before && was[k].potential))
            fail(&r->stop, s->line, "a voltage decides whether there is a voltage source between two nodes");
    int first = r->regs;
    r->regs += n;
    for (int k = 0; k < n; k++) emit(r, &body, (Step){.op = V_COPY, .d = first + k, .a = operand(r, list[k].v)});
    for (int k = 0; k < n; k++) {
        int i = 0;
        while (i < regs && var[i] != list[k].var) i++;
        if (i == regs) fail(&r->stop, s->line, "a loop that does something else every time");
        emit(r, &body, (Step){.op = V_COPY, .d = reg[i], .a = first + k});
    }
    for (int k = 0; k < head.n; k++) emit(r, r->code, head.s[k]);
    emit(r, r->code, (Step){.op = V_UNLESS, .a = operand(r, test), .b = body.n + 1});
    for (int k = 0; k < body.n; k++) emit(r, r->code, body.s[k]);
    emit(r, r->code, (Step){.op = V_GOTO, .b = -(head.n + body.n + 2)});
    r->deep -= 3;
}

/* ---- nodes, voltages and currents ---- */

static int root(const Run *r, int net) {
    while (net >= 0 && r->joined[net] != net) net = r->joined[net];
    return net >= 0 && r->m->net[net].ground ? -1 : net;
}

static Value across(Run *r, int a, int b) {
    a = root(r, a);
    b = root(r, b);
    if (a == b) return number(0, false);
    if (a >= 0) r->used[a] = true;
    if (b >= 0) r->used[b] = true;
    return put_step(r, (Step){.op = V_ACROSS, .a = a < 0 ? -1 : r->place[a], .b = b < 0 ? -1 : r->place[b]}, false);
}

/* What stands in the brackets of V() and I(): a branch, or one or two nodes. Backwards is one that runs from
   b to a. */
static int path_of(Run *r, const Node *args, bool *backwards) {
    int a = -1, b = -1, w = -1;
    *backwards = false;
    if (!args || (args->next && args->next->next)) fail(&r->stop, r->line, "one or two nodes should be in the brackets");
    for (const Node *n = args; n; n = n->next) {
        Bind k = n->kind == X_NAME && !n->a ? r->bind[n->word] : (Bind){0};
        if (k.kind == B_BRANCH && n == args && !n->next) { w = n->word; a = r->m->branch[k.at].a; b = r->m->branch[k.at].b; }
        else if (k.kind == B_NET) { if (n == args) a = k.at; else b = k.at; }
        else fail(&r->stop, r->line, "%s is not a node", n->kind == X_NAME ? r->f->word[n->word] : "that");
    }
    for (int k = 0; k < r->paths; k++) {
        const Path *p = &r->path[k];
        if (p->word != w) continue;
        if (p->a == a && p->b == b) return k;
        if (w < 0 && p->a == b && p->b == a) { *backwards = true; return k; }
    }
    r->path = more(&r->arena, &r->stop, r->path, sizeof *r->path, r->paths, &r->path_room);
    r->path[r->paths] = (Path){.a = a, .b = b, .word = w, .sum = new_vars(r, 1)};
    return r->paths++;
}

/* 0 for a potential, 1 for a flow, -1 for a word that is neither */
static int access_of(const Run *r, int word) {
    for (int k = 0; k < r->f->accesses; k += 3) for (int i = 0; i < 2; i++) if (r->f->access[k + 1 + i] == word) return i;
    return -1;
}

static Value unknown(Run *r, int at) { return put_step(r, (Step){.op = V_ACROSS, .a = at, .b = -1}, false); }

static Value probe(Run *r, const Node *n, int way) {
    if (n->a && n->a->kind == X_PORT) return number(0, false);     /* only reported, never part of a model */
    bool backwards;
    int k = path_of(r, n->a, &backwards);
    if (!way) return backwards ? across(r, r->path[k].b, r->path[k].a) : across(r, r->path[k].a, r->path[k].b);
    r->path[k].sensed = true;
    Value v = unknown(r, k < r->olds ? r->path_place[k] : 0);
    return backwards ? put1(r, F_NEG, v, false) : v;
}

static void give(Run *r, const Node *s) {
    int way = access_of(r, s->word);
    if (way < 0) fail(&r->stop, s->line, "%s is not a voltage or a current", r->f->word[s->word]);
    bool backwards;
    int k = path_of(r, s->a, &backwards);
    Value v = eval(r, s->b);
    r->line = s->line;
    if (v.kind == V_TEXT) fail(&r->stop, s->line, "a text where a number should be");
    Path *p = &r->path[k];
    bool *mine = way ? &p->flow : &p->potential, *other = way ? &p->potential : &p->flow;
    if (*other) {
        /* The later of the two counts. */
        if (r->dynamic) fail(&r->stop, s->line, "a branch that a voltage turns from a current into a voltage");
        *other = false;
        set(r, p->sum, number(0, false));
    }
    *mine = true;
    if (!way && root(r, p->a) == root(r, p->b)) {
        if (!is(v, 0)) fail(&r->stop, s->line, "a voltage between two nodes that are one");
        return;
    }
    set(r, p->sum, put(r, backwards ? F_SUB : F_ADD, r->var[p->sum], v, false));
}

static Value rate_of(Run *r, const Node *n, bool sum) {
    if (!n->a) fail(&r->stop, n->line, "%s() of nothing", sum ? "idt" : "ddt");
    if (sum && n->a->next && n->a->next->next) fail(&r->stop, n->line, "idt() with something that sets it back is not supported");
    Value v = eval(r, n->a), start = sum && n->a->next ? eval(r, n->a->next) : number(0, false);
    if (!sum && v.kind == V_NUMBER) return number(0, false);
    if (r->dynamic) fail(&r->stop, n->line, "%s() where a voltage decides whether it counts", sum ? "idt" : "ddt");
    int k = 0;
    while (k < r->rates && !(r->rate[k].sum == sum && same(r->rate[k].of, v) && same(r->rate[k].start, start))) k++;
    if (k == r->rates) {
        r->rate = more(&r->arena, &r->stop, r->rate, sizeof *r->rate, r->rates, &r->rate_room);
        r->rate[r->rates++] = (Rate){sum, v, start};
    }
    return unknown(r, k < r->old_rates ? r->rate_place + k : 0);
}

/* ---- expressions ---- */

static Value user_function(Run *r, const Node *n, const Function *f) {
    enum { ARGS = 64 };
    Value in[ARGS];
    bool whole[ARGS] = {0};
    int target[ARGS], count = 0, hidden = r->hides;
    if (++r->calls > 50) fail(&r->stop, n->line, "%s calls itself", r->f->word[f->word]);
    inside(r, n->line, 8);
    const Decl *d = f->args;
    for (const Node *a = n->a; a; a = a->next, d = d->next, count++) {
        if (!d || count == ARGS) fail(&r->stop, n->line, "too many arguments for %s", r->f->word[f->word]);
        target[count] = -1;
        if (d->out) {
            Bind b = a->kind == X_NAME ? r->bind[a->word] : (Bind){0};
            if (b.kind != B_VAR) fail(&r->stop, n->line, "%s has nowhere to put %s", r->f->word[f->word], r->f->word[d->word]);
            int at = a->a ? (int)fixed(r, a->a) - b.low : 0;
            if (at < 0 || at >= b.count) fail(&r->stop, n->line, "%s has no value number %d", r->f->word[a->word], at + b.low);
            target[count] = b.at + at;
            whole[count] = b.whole;
        }
        in[count] = d->in ? stored(r, eval(r, a), d->whole) : number(0, d->whole);
        r->line = n->line;
    }
    if (d) fail(&r->stop, n->line, "too few arguments for %s", r->f->word[f->word]);
    int first = new_vars(r, count + 1), k = 0;
    for (d = f->args; d; d = d->next, k++) {
        r->var[first + k] = in[k];
        hide(r, d->word, (Bind){B_VAR, first + k, 0, 1, d->whole});
    }
    r->var[first + count].whole = f->whole;
    hide(r, f->word, (Bind){B_VAR, first + count, 0, 1, f->whole});
    declare(r, f->locals);
    perform(r, f->body);
    unhide(r, hidden);
    for (k = 0; k < count; k++) if (target[k] >= 0) set(r, target[k], stored(r, r->var[first + k], whole[k]));
    r->calls--;
    r->deep -= 8;
    return r->var[first + count];
}

static const struct { const char *name; int op; } FUNCTIONS[] = {
    {"abs", F_ABS}, {"fabs", F_ABS}, {"sqrt", F_SQRT}, {"exp", F_EXP}, {"limexp", F_EXP}, {"ln", F_LN}, {"log", F_LOG10}, {"log10", F_LOG10},
    {"sin", F_SIN}, {"cos", F_COS}, {"tan", F_TAN}, {"asin", F_ASIN}, {"acos", F_ACOS}, {"atan", F_ATAN}, {"atan2", F_ATAN2},
    {"sinh", F_SINH}, {"cosh", F_COSH}, {"tanh", F_TANH}, {"asinh", F_ASINH}, {"acosh", F_ACOSH}, {"atanh", F_ATANH},
    {"hypot", F_HYPOT}, {"floor", F_FLOOR}, {"ceil", F_CEIL}, {"pow", F_POW}, {"min", F_MIN}, {"max", F_MAX},
};

/* Two more kinds of analysis() that follow from those of veriloga.h: an operating point for its own sake, and
   the one a transient starts from */
enum { IN_DC = 2, IN_START = 16 };

static Value builtin(Run *r, const Node *n) {
    const char *s = r->f->word[n->word];
    if (*s == '$') s++;
    for (size_t k = 0; k < sizeof FUNCTIONS / sizeof *FUNCTIONS; k++) {
        if (strcmp(s, FUNCTIONS[k].name)) continue;
        int op = FUNCTIONS[k].op, want = formula_takes(op), got = 0;
        for (const Node *a = n->a; a; a = a->next) got++;
        if (got != want) fail(&r->stop, n->line, "%s() takes %d values and got %d", s, want, got);
        Value a = eval(r, n->a), b = want > 1 ? eval(r, n->a->next) : number(0, false);
        r->line = n->line;
        return put(r, op, a, b, a.whole && (want < 2 || b.whole) && (op == F_ABS || op == F_MIN || op == F_MAX));
    }
    if (!strcmp(s, "clog2") && n->a) {
        int bits = 0;
        for (double x = fixed(r, n->a) - 1; x >= 1; x = floor(x / 2)) bits++;
        return number(bits, true);
    }
    if (!strcmp(s, "ddt")) return rate_of(r, n, false);
    if (!strcmp(s, "idt")) return rate_of(r, n, true);
    if (!strcmp(s, "ddx")) {
        const Node *by = n->a ? n->a->next : NULL;
        if (!by || by->kind != X_CALL || access_of(r, by->word)) fail(&r->stop, n->line, "ddx() needs a voltage to go by");
        Value v = eval(r, n->a);
        bool backwards;
        int net = r->path[path_of(r, by->a, &backwards)].a, at = root(r, net);
        if (v.kind != V_STEP || at < 0) return number(0, false);
        r->used[at] = true;
        remark(r, "it uses ddx(), whose own slope is taken as 0");
        return put_step(r, (Step){.op = V_SLOPE, .a = v.at, .b = r->place[at]}, false);
    }
    if (!strcmp(s, "white_noise") || !strcmp(s, "flicker_noise") || !strncmp(s, "noise_table", 11)) {
        r->noise = true;
        return number(0, false);
    }
    if (!strcmp(s, "analysis")) {
        static const struct { const char *name; int kind; } KINDS[] = {
            {"static", VA_STATIC}, {"dc", IN_DC}, {"tran", VA_TRAN}, {"ac", VA_AC}, {"ic", IN_START}};
        int kinds = 0;
        for (const Node *a = n->a; a; a = a->next)
            for (size_t k = 0; k < sizeof KINDS / sizeof *KINDS; k++)
                if (a->kind == X_TEXT && !strcmp(r->f->word[a->word], KINDS[k].name)) kinds |= KINDS[k].kind;
        return kinds ? put_step(r, (Step){.op = V_KIND, .a = kinds}, true) : number(0, true);
    }
    fail(&r->stop, n->line, "%s() is not supported", s);
    return number(0, false);
}

static Value system_value(Run *r, const Node *n) {
    const char *s = r->f->word[n->word];
    if (!strcmp(s, "temperature")) return number(r->kelvin, false);
    if (!strcmp(s, "vt")) {
        Value t = n->a ? eval(r, n->a) : number(r->kelvin, false);
        return put(r, F_MUL, t, number(1.380649e-23 / 1.602176634e-19, false), false);
    }
    if (!strcmp(s, "abstime") || !strcmp(s, "realtime")) return put_step(r, (Step){.op = F_TIME}, false);
    if (!strcmp(s, "mfactor")) return number(1, false);         /* the stamp counts the devices */
    if (!strcmp(s, "limit")) { if (!n->a) fail(&r->stop, n->line, "$limit() of nothing"); return eval(r, n->a); }
    if (!strcmp(s, "param_given") || !strcmp(s, "port_connected")) {
        Bind b = n->a && n->a->kind == X_NAME ? r->bind[n->a->word] : (Bind){0};
        if (b.kind == B_PARAM) return number(r->given[b.at], true);
        if (b.kind == B_NET) return number(b.at < r->connected, true);
        fail(&r->stop, n->line, "$%s() needs a name", s);
    }
    if (!strcmp(s, "simparam")) {
        static const struct { const char *name; double value; } KNOWN[] = {
            /* No conductance is put across junctions here, and a model that adds one gets next to nothing. */
            {"gmin", 1e-15}, {"tnom", 27}, {"scale", 1}, {"shrink", 0}, {"sourceScaleFactor", 1}, {"imax", 1}, {"imelt", 1}};
        const char *what = n->a && n->a->kind == X_TEXT ? r->f->word[n->a->word] : "";
        for (size_t k = 0; k < sizeof KNOWN / sizeof *KNOWN; k++) if (!strcmp(what, KNOWN[k].name)) return number(KNOWN[k].value, false);
        if (n->a && n->a->next) return eval(r, n->a->next);
        fail(&r->stop, n->line, "$simparam(\"%s\") is not known", what);
    }
    if (!strcmp(s, "xposition") || !strcmp(s, "yposition") || !strcmp(s, "angle")) return number(0, false);
    if (!strcmp(s, "hflip") || !strcmp(s, "vflip")) return number(1, false);
    return builtin(r, n);
}

static Value value(Run *r, const Node *n);

static Value eval(Run *r, const Node *n) {
    inside(r, n->line, 1);
    Value v = value(r, n);
    r->deep--;
    return v;
}

static Value value(Run *r, const Node *n) {
    r->line = n->line;
    switch (n->kind) {
        case X_NUMBER: return number(n->num, n->whole);
        case X_TEXT: return (Value){.kind = V_TEXT, .at = n->word};
        case X_NAME: {
            Bind b = r->bind[n->word];
            if (b.kind == B_PARAM && !n->a) return r->param[b.at];
            if (b.kind == B_VAR) {
                int k = n->a ? (int)fixed(r, n->a) - b.low : 0;
                if (k < 0 || k >= b.count) fail(&r->stop, n->line, "%s has no value number %d", r->f->word[n->word], k + b.low);
                Value v = r->var[b.at + k];
                if (v.unset) remark(r, "%s is read before it is set, as 0", r->f->word[n->word]);
                v.unset = false;
                return v;
            }
            if (!strcmp(r->f->word[n->word], "inf")) return number(HUGE_VAL, false);
            fail(&r->stop, n->line, "there is no variable called %s", r->f->word[n->word]);
            break;
        }
        case X_CALL: {
            Bind b = r->bind[n->word];
            if (b.kind == B_FUNCTION) return user_function(r, n, &r->m->function[b.at]);
            int way = access_of(r, n->word);
            return way >= 0 ? probe(r, n, way) : builtin(r, n);
        }
        case X_SYSTEM: return system_value(r, n);
        case X_DO: break;
        default: fail(&r->stop, n->line, "that is not a value");
    }
    Value a = eval(r, n->a);
    r->line = n->line;
    if (n->op == F_IF) {
        if (a.kind == V_NUMBER) return eval(r, a.num != 0 ? n->b : n->c);
        return choose(r, a, n->b, n->c, true);
    }
    if (n->op == F_AND && is(a, 0)) return number(0, true);
    if (n->op == F_OR && a.kind == V_NUMBER && a.num != 0) return number(1, true);
    Value b = n->b ? eval(r, n->b) : number(0, true);
    r->line = n->line;
    if ((n->op == F_SAME || n->op == UNEQUAL) && a.kind == V_TEXT && b.kind == V_TEXT) return number((a.at == b.at) == (n->op == F_SAME), true);
    if (n->op == UNEQUAL) return put1(r, F_NOT, put(r, F_SAME, a, b, true), true);
    if (n->op >= F_OPS) {
        if (a.kind != V_NUMBER || b.kind != V_NUMBER) fail(&r->stop, n->line, "an operator on bits, of something a voltage decides");
        long long x = (long long)a.num, y = (long long)b.num;
        long long z = n->op == BIT_AND ? x & y : n->op == BIT_OR ? x | y : n->op == BIT_XOR ? x ^ y : n->op == BIT_SAME ? ~(x ^ y) :
                      n->op == BIT_NOT ? ~x : y < 0 || y > 31 ? 0 : n->op == SHIFT_LEFT ? x << y : x >> y;
        return number((double)z, true);
    }
    bool whole = a.whole && b.whole, logic = n->op >= F_LESS && n->op <= F_NOT;
    if (n->op == F_DIV && whole) return put1(r, F_TRUNC, put(r, F_DIV, a, b, false), true);
    if (n->op == F_POW && whole) return put1(r, F_TRUNC, put(r, F_POW, a, b, false), true);
    return put(r, n->op, a, b, whole || logic);
}

/* ---- statements ---- */

static void task(Run *r, const Node *s) {
    const char *t = r->f->word[s->word];
    const char *says = s->a && s->a->kind == X_TEXT ? r->f->word[s->a->word] :
                       s->a && s->a->next && s->a->next->kind == X_TEXT ? r->f->word[s->a->next->word] : NULL;
    bool ends = !strcmp(t, "fatal") || !strcmp(t, "finish") || !strcmp(t, "stop");
    if (r->dynamic) {
        if (ends) remark(r, "at some voltages it would stop%s%s", says ? ", saying: " : "", says ? says : "");
        return;
    }
    if (ends)
        fail(&r->stop, 0, "%s says: %s", va_name(r->m), says ? says : r->last_words ? r->last_words : "it cannot work like this");
    if (says) r->last_words = says;
    if (says && (!strcmp(t, "warning") || !strcmp(t, "error"))) remark(r, "it says: %s", says);
}

static void perform(Run *r, const Node *s) {
    inside(r, s ? s->line : r->line, 1);
    for (; s; s = s->next) {
        r->line = s->line;
        switch (s->kind) {
            case S_NOTHING: break;
            case S_BLOCK: {
                int mark = r->hides;
                declare(r, s->decl);
                perform(r, s->b);
                unhide(r, mark);
                break;
            }
            case S_SET: {
                Bind b = r->bind[s->word];
                if (b.kind != B_VAR) fail(&r->stop, s->line, "there is no variable called %s", r->f->word[s->word]);
                int k = s->a ? (int)fixed(r, s->a) - b.low : 0;
                if (k < 0 || k >= b.count) fail(&r->stop, s->line, "%s has no value number %d", r->f->word[s->word], k + b.low);
                Value v = eval(r, s->b);
                r->line = s->line;
                set(r, b.at + k, stored(r, v, b.whole));
                break;
            }
            case S_GIVE: give(r, s); break;
            case S_IF: {
                Value v = truth(r, s->a);
                if (v.kind == V_NUMBER) perform(r, v.num != 0 ? s->b : s->c);
                else choose(r, v, s->b, s->c, false);
                break;
            }
            case S_WHILE: loop(r, s); break;
            case S_REPEAT:
                for (double k = fixed(r, s->a); k >= 1; k--) { another_round(r, s); perform(r, s->b); }
                break;
            case S_TASK: task(r, s); break;
            default: fail(&r->stop, s->line, "that is not a statement");
        }
    }
    r->deep--;
}

/* ---- parameters ---- */

static int param_called(const Run *r, const char *s, size_t n) {
    int found = -1;
    for (int k = 0; k < r->m->params; k++) {
        const char *w = r->f->word[r->m->param[k].word];
        if (!strncmp(w, s, n) && !w[n]) return k;
        if (!_strnicmp(w, s, n) && !w[n]) found = found == -1 ? k : -2;     /* SPICE does not tell W from w */
    }
    return found;
}

static void check_range(Run *r, const Param *p, Value v) {
    bool need_one = false, in_one = false;
    if (v.kind != V_NUMBER) return;
    for (const Range *q = p->range; q; q = q->next) {
        double low = fixed(r, q->low), high = fixed(r, q->high);
        bool in = (q->open_low ? v.num > low : v.num >= low) && (q->open_high ? v.num < high : v.num <= high);
        if (q->outside && in) fail(&r->stop, 0, "%s cannot be %g", r->f->word[p->word], v.num);
        if (!q->outside) { need_one = true; in_one = in_one || in; }
    }
    if (!need_one || in_one) return;
    const Range *q = p->range;
    while (q->outside) q = q->next;
    fail(&r->stop, 0, "%s is %g and has to be from %g to %g", r->f->word[p->word], v.num, fixed(r, q->low), fixed(r, q->high));
}

static void set_params(Run *r, const char *given) {
    const VaModule *m = r->m;
    r->param = take(&r->arena, &r->stop, (size_t)(m->params + 1) * sizeof *r->param);
    r->given = take(&r->arena, &r->stop, (size_t)(m->params + 1));
    for (const char *s = given ? given : ""; *(s += strspn(s, " \t\r\n,"));) {
        size_t n = strcspn(s, "= \t");
        const char *v = s + n;
        v += strspn(v, " \t");
        int k = param_called(r, s, n);
        if (*v != '=') fail(&r->stop, 0, "%.*s has no value", (int)n, s);
        if (k == -1) fail(&r->stop, 0, "%s has no parameter called %.*s", va_name(m), (int)n, s);
        if (k == -2) fail(&r->stop, 0, "%s has several parameters called %.*s, apart from capitals", va_name(m), (int)n, s);
        if (m->param[k].same_as >= 0) k = m->param[k].same_as;
        if (m->param[k].local) fail(&r->stop, 0, "%.*s cannot be set", (int)n, s);
        v++;
        v += strspn(v, " \t");
        Value x = {0};
        if (*v == '"') {
            size_t len = strcspn(++v, "\"");
            char text[256];
            snprintf(text, sizeof text, "%.*s", (int)len, v);
            x = (Value){.kind = V_TEXT, .at = find_word(r->f, text)};      /* -1 is no text the module knows */
            v += len + (v[len] == '"');
        } else {
            if (!formula_number(v, &x.num, &v)) fail(&r->stop, 0, "the value of %.*s is not a number", (int)n, s);
        }
        if (m->param[k].text != (x.kind == V_TEXT)) fail(&r->stop, 0, "%.*s needs a %s", (int)n, s, m->param[k].text ? "text" : "number");
        r->param[k] = x;
        r->given[k] = true;
        s = v;
    }
    for (int k = 0; k < m->params; k++) {
        const Param *p = &m->param[k];
        if (p->same_as >= 0) { r->param[k] = r->param[p->same_as]; r->given[k] = r->given[p->same_as]; }
        else {
            if (!r->given[k]) r->param[k] = eval(r, p->value);
            if (r->param[k].kind == V_STEP) fail(&r->stop, p->line, "%s depends on a voltage", r->f->word[p->word]);
            if (r->param[k].kind == V_NUMBER) {
                /* Without a type, it is a whole number if its value is one. */
                double *num = &r->param[k].num;
                bool whole = p->typed ? p->whole : p->value->kind != X_NUMBER || p->value->whole;
                if (p->typed && whole) *num = round(*num);
                else if (!p->typed) whole = whole && *num == round(*num) && (r->given[k] || r->param[k].whole);
                r->param[k].whole = whole;
            }
            check_range(r, p, r->param[k]);
        }
        r->bind[p->word] = (Bind){.kind = B_PARAM, .at = k};
    }
}

/* ---- the finished list ------------------------------------------------------------------------ */

/* A step as it runs. What it takes and gives are places in one array, constants first. na and nb say how many
   slopes a and b have, and n how many the result has. */
typedef struct { short op; unsigned char na, nb, n; int d, a, b; } Do;

struct VaCard {
    VaShape shape;
    char note[600];
    Do *step;
    int steps, constants, places, width;
    double *constant;
    int *out;
    unsigned char *out_width;
    unsigned long long *reads;
    VaRow *row;
    VaFlow *flow;
    bool slopes;                            /* a step needs one, whether or not the caller does */
    const VaCompiled *compiled;             /* for a model that is built in: its code, and the model it made */
    void *model;
};

void va_card_free(VaCard *c) {
    if (!c) return;
    if (c->compiled) c->compiled->free(c->model);
    free(c->step); free(c->constant); free(c->out); free(c->out_width);
    free(c->reads); free(c->row); free(c->flow);
    free(c);
}

const VaShape *va_shape(const VaCard *c) { return &c->shape; }

static bool jumps(int op) { return op == V_UNLESS || op == V_GOTO; }
static int step_takes(int op) { return op == V_ACROSS || op == V_GOTO || op == V_KIND || op == F_TIME ? 0 : op >= F_OPS ? 1 : formula_takes(op); }

/* Drop the steps that nothing asks for. */
static void prune(Run *r, Code *c, const int *out, int outs) {
    bool *need = take(&r->arena, &r->stop, (size_t)r->regs + 1), *keep = take(&r->arena, &r->stop, (size_t)c->n + 1);
    int *live = take(&r->arena, &r->stop, ((size_t)c->n + 1) * sizeof *live), *moved = take(&r->arena, &r->stop, ((size_t)c->n + 1) * sizeof *moved);
    for (int k = 0; k < outs; k++) if (out[k] >= 0) need[out[k]] = true;
    for (bool again = true; again;) {
        again = false;
        for (int i = c->n - 1; i >= 0; i--) {
            const Step *s = &c->s[i];
            if (keep[i] || jumps(s->op) || !need[s->d]) continue;
            keep[i] = again = true;
            int takes = step_takes(s->op);
            if (takes > 0 && s->a >= 0) need[s->a] = true;
            if (takes > 1 && s->b >= 0) need[s->b] = true;
        }
        for (int i = 0; i < c->n; i++) live[i + 1] = live[i] + (keep[i] && !jumps(c->s[i].op));
        for (int i = 0; i < c->n; i++) {
            const Step *s = &c->s[i];
            if (s->op != V_UNLESS || keep[i]) continue;
            int end = i + 1 + s->b;
            const Step *last = &c->s[end - 1];
            if (last->op == V_GOTO && last->b > 0) end += last->b;
            if (live[end] == live[i + 1]) continue;
            keep[i] = again = true;
            /* The jump at the end is ours if it goes to our other arm, or back to before us. Otherwise it is that of
               a loop inside. */
            int to = (int)(last - c->s) + 1 + last->b;
            if (last->op == V_GOTO && (last->b > 0 || to <= i)) keep[last - c->s] = true;
            if (s->a >= 0) need[s->a] = true;
        }
    }
    int n = 0;
    for (int i = 0; i < c->n; i++) { moved[i] = n; n += keep[i]; }
    moved[c->n] = n;
    for (int i = 0; i < c->n; i++) {
        if (!keep[i]) continue;
        Step s = c->s[i];
        if (jumps(s.op)) s.b = moved[i + 1 + s.b] - moved[i] - 1;
        c->s[moved[i]] = s;
    }
    c->n = n;
}

static int width_of(unsigned long long mask) {
    int n = 0;
    while (mask) { n++; mask >>= 1; }
    return n;
}

static VaCard *finish(Run *r, const int *out, int outs, int unknowns) {
    Code *c = &r->main;
    prune(r, c, out, outs);
    /* What each register can depend on. A loop feeds its results back, so go on until nothing changes. */
    unsigned long long *mask = take(&r->arena, &r->stop, ((size_t)r->regs + 1) * sizeof *mask);
    for (bool again = true; again;) {
        again = false;
        for (int i = 0; i < c->n; i++) {
            const Step *s = &c->s[i];
            unsigned long long m = 0;
            if (jumps(s->op) || s->op == V_SLOPE || s->op == V_KIND || s->op == F_TIME || (s->op >= F_LESS && s->op <= F_NOT) ||
                (s->op >= F_FLOOR && s->op <= F_TRUNC)) continue;
            if (s->op == V_ACROSS) m = (s->a >= 0 ? 1ull << s->a : 0) | (s->b >= 0 ? 1ull << s->b : 0);
            else {
                if (s->a >= 0) m |= mask[s->a];
                if (step_takes(s->op) > 1 && s->b >= 0) m |= mask[s->b];
            }
            if ((mask[s->d] | m) != mask[s->d]) { mask[s->d] |= m; again = true; }
        }
    }
    /* Registers share places when their lives do not overlap. */
    int *first = take(&r->arena, &r->stop, ((size_t)r->regs + 1) * sizeof *first), *last = take(&r->arena, &r->stop, ((size_t)r->regs + 1) * sizeof *last);
    int *place = take(&r->arena, &r->stop, ((size_t)r->regs + 1) * sizeof *place), *idle = take(&r->arena, &r->stop, ((size_t)r->regs + 1) * sizeof *idle);
    for (int k = 0; k < r->regs; k++) first[k] = -1;
    for (int i = 0; i < c->n; i++) {
        const Step *s = &c->s[i];
        int takes = step_takes(s->op);
        if (takes > 0 && s->a >= 0) last[s->a] = i;
        if (takes > 1 && s->b >= 0) last[s->b] = i;
        if (!jumps(s->op)) { if (first[s->d] < 0) first[s->d] = i; last[s->d] = i; }
    }
    for (int i = c->n - 1; i >= 0; i--) {
        if (c->s[i].op != V_GOTO || c->s[i].b >= 0) continue;
        int top = i + 1 + c->s[i].b;
        for (int k = 0; k < r->regs; k++) if (first[k] >= 0 && first[k] < top && last[k] >= top && last[k] < i) last[k] = i;
    }
    for (int k = 0; k < outs; k++) if (out[k] >= 0) last[out[k]] = c->n;
    int *ends = take(&r->arena, &r->stop, ((size_t)c->n + 1) * sizeof *ends), *chain = take(&r->arena, &r->stop, ((size_t)r->regs + 1) * sizeof *chain);
    for (int k = 0; k < r->regs; k++) if (first[k] >= 0) { chain[k] = ends[last[k]]; ends[last[k]] = k + 1; }
    int places = 0, idles = 0, width = 0;
    for (int i = 0; i < c->n; i++) {
        const Step *s = &c->s[i];
        if (!jumps(s->op) && first[s->d] == i) {
            place[s->d] = idles ? idle[--idles] : places++;
            int w = width_of(mask[s->d]);
            if (w > width) width = w;
        }
        for (int k = ends[i]; k; k = chain[k - 1]) idle[idles++] = place[k - 1];
    }

    VaCard *card = calloc(1, sizeof *card);
    if (!card) fail(&r->stop, 0, "out of memory");
    card->steps = c->n;
    card->constants = r->constants;
    card->places = places + r->constants;
    card->width = width ? width : 1;
    card->step = calloc((size_t)c->n + 1, sizeof *card->step);
    card->constant = calloc((size_t)r->constants + 1, sizeof(double));
    card->out = calloc((size_t)outs + 1, sizeof(int));
    card->out_width = calloc((size_t)outs + 1, 1);
    card->reads = calloc((size_t)outs + 1, sizeof *card->reads);
    if (!card->step || !card->constant || !card->out || !card->out_width || !card->reads) {
        va_card_free(card);
        fail(&r->stop, 0, "out of memory");
    }
    if (r->constants) memcpy(card->constant, r->constant, (size_t)r->constants * sizeof(double));
    /* An exponential in a loop is a different one every time round, so what it was last says nothing. */
    bool *loops = take(&r->arena, &r->stop, (size_t)c->n + 1);
    for (int i = 0; i < c->n; i++)
        for (int k = i + 1 + c->s[i].b; c->s[i].op == V_GOTO && c->s[i].b < 0 && k < i; k++) loops[k] = true;
    int holds = 0;
#define PLACE(k) ((k) < 0 ? -(k) - 1 : place[k] + r->constants)
#define WIDTH(k) ((unsigned char)((k) < 0 ? 0 : width_of(mask[k])))
    for (int i = 0; i < c->n; i++) {
        const Step *s = &c->s[i];
        Do *d = &card->step[i];
        int takes = step_takes(s->op);
        d->op = (short)s->op;
        d->a = takes > 0 ? PLACE(s->a) : s->a;
        d->b = takes > 1 ? PLACE(s->b) : s->b;
        d->na = takes > 0 ? WIDTH(s->a) : 0;
        d->nb = takes > 1 ? WIDTH(s->b) : 0;
        if (!jumps(s->op)) { d->d = PLACE(s->d); d->n = WIDTH(s->d); }
        if (s->op == V_SLOPE) card->slopes = true;
        if (s->op == F_EXP) d->b = d->na && !loops[i] && holds < VA_HOLDS ? ++holds : 0;    /* which one, from 1 */
    }
    for (int k = 0; k < outs; k++) {
        card->out[k] = PLACE(out[k]);
        card->out_width[k] = WIDTH(out[k]);
        card->reads[k] = out[k] < 0 ? 0 : mask[out[k]];
    }
    card->shape = (VaShape){.unknowns = unknowns, .outputs = outs, .reads = card->reads, .steps = c->n, .holds = holds};
    return card;
}

/* d = pa a + pb b, for slopes that may be fewer than the result has */
static void mix(double *restrict d, int n, const double *restrict a, int na, double pa, const double *restrict b, int nb, double pb) {
    int both = na < nb ? na : nb, i = 0;
    for (; i < both; i++) d[i] = pa * a[i] + pb * b[i];
    for (; i < na; i++) d[i] = pa * a[i];
    for (; i < nb; i++) d[i] = pb * b[i];
    for (; i < n; i++) d[i] = 0;
}

/* Near the largest number there is. ln(1 + exp(x)) has to come out as x for a gate far above its threshold. */
#define EXP_MOST 700.0

/* How far an exponential may go now, see VaHold */
static double hold_back(VaHold *h, double a) {
    double from = fmax(h->last, 0), at = a;
    if (a > from + 2) {
        h->times = h->times && a > .9 * h->asked ? h->times < 30 ? h->times + 1 : 30 : 1;
        at = fmin(a, from + ldexp(log1p(a - from), h->times - 1));
    } else h->times = 0;
    h->asked = (float)a;
    h->last = (float)at;
    return at;
}

/* The values come first, and then as many slopes for each as any of them has. */
size_t va_work(const VaCard *card) { return (size_t)card->places * (size_t)(card->width + 1); }

bool va_stored(const VaCard *card, double *work, const double *x, double time, double *out) {
    if (card->compiled && card->compiled->stored) return card->compiled->stored(card->model, x, out);
    return va_run(card, work, x, (VaMoment){time, VA_TRAN, NULL, NULL}, out, NULL);
}

bool va_run(const VaCard *card, double *work, const double *x, VaMoment moment, double *out, double *slope) {
    if (card->compiled) return card->compiled->run(card->model, x, moment, out, slope);
    double *v = work, *s = work + card->places;
    int w = card->width, turns = 0;
    bool slopes = slope || card->slopes, still = moment.analysis & VA_STATIC, moves = moment.analysis & VA_TRAN;
    int kinds = moment.analysis | (still ? moves ? IN_START : IN_DC : 0);
    memcpy(v, card->constant, (size_t)card->constants * sizeof *v);
    for (int i = 0; i < card->steps; i++) {
        const Do *q = &card->step[i];
        double a = 0, b = 0, pa = 1, pb = 0, skip;
        switch (q->op) {
            case V_UNLESS: if (v[q->a] == 0) i += q->b; continue;
            case V_GOTO: if (q->b < 0 && ++turns > TURNS) return false; i += q->b; continue;
            case V_ACROSS: {
                v[q->d] = (q->a >= 0 ? x[q->a] : 0) - (q->b >= 0 ? x[q->b] : 0);
                if (!slopes) continue;
                double *d = s + (size_t)q->d * w;
                for (int k = 0; k < q->n; k++) d[k] = 0;
                if (q->a >= 0) d[q->a] = 1;
                if (q->b >= 0) d[q->b] = -1;
                continue;
            }
            case V_KIND: v[q->d] = (kinds & q->a) != 0; continue;
            case F_TIME: v[q->d] = moment.time; continue;
            case V_SLOPE: v[q->d] = q->b < q->na ? s[(size_t)q->a * w + q->b] : 0; continue;
            case V_COPY: v[q->d] = v[q->a]; break;
            case F_EXP: {
                a = v[q->a];
                double at = q->b && moment.hold ? hold_back(&moment.hold[q->b - 1], a) : a;
                if (at != a && moment.held) *moment.held = true;
                at = fmin(at, EXP_MOST);
                pa = exp(at);
                v[q->d] = pa * (1 + a - at);
                break;
            }
            case F_ADD: v[q->d] = v[q->a] + v[q->b]; pb = 1; break;
            case F_SUB: v[q->d] = v[q->a] - v[q->b]; pb = -1; break;
            case F_MUL: a = v[q->a]; b = v[q->b]; v[q->d] = a * b; pa = b; pb = a; break;
            default:
                a = v[q->a];
                b = v[q->b];
                v[q->d] = formula_math(q->op, a, b, 0, &pa, &pb, &skip);
        }
        if (slopes && q->n)
            mix(s + (size_t)q->d * w, q->n, s + (size_t)q->a * w, q->na, pa, s + (size_t)q->b * w, q->nb, pb);
    }
    int n = card->shape.unknowns;
    for (int k = 0; k < card->shape.outputs; k++) {
        out[k] = v[card->out[k]];
        if (!slope) continue;
        const double *from = s + (size_t)card->out[k] * w;
        for (int j = 0; j < n; j++) slope[k * n + j] = j < card->out_width[k] ? from[j] : 0;
    }
    return true;
}

/* ---- making a card ---------------------------------------------------------------------------- */

/* Go through the module once, with the unknowns where the last round found they are needed. */
static void round_of(Run *r) {
    const VaModule *m = r->m;
    r->vars = r->logs = r->seens = r->regs = r->rates = r->hides = r->main.n = r->constants = r->calls = r->deep = 0;
    memset(r->bucket, 0, sizeof r->bucket);
    memset(r->used, 0, (size_t)m->nets);
    r->code = &r->main;
    r->note[0] = 0;
    r->noise = false;
    for (int k = 0; k < r->paths; k++) {
        r->path[k].flow = r->path[k].potential = r->path[k].sensed = false;
        r->path[k].sum = new_vars(r, 1);
    }
    declare(r, m->decl);
    perform(r, m->body);
    unhide(r, 0);
}

static VaCard *make(Run *r, const char *given) {
    const VaModule *m = r->m;
    r->bind = take(&r->arena, &r->stop, (size_t)r->f->words * sizeof *r->bind);
    r->joined = take(&r->arena, &r->stop, ((size_t)m->nets + 1) * sizeof(int));
    r->place = take(&r->arena, &r->stop, ((size_t)m->nets + 1) * sizeof(int));
    r->used = take(&r->arena, &r->stop, (size_t)m->nets + 1);
    r->code = &r->main;
    for (int k = 0; k < m->functions; k++) r->bind[m->function[k].word] = (Bind){.kind = B_FUNCTION, .at = k};
    for (int k = 0; k < m->nets; k++) { r->bind[m->net[k].word] = (Bind){.kind = B_NET, .at = k}; r->joined[k] = k; }
    for (int k = 0; k < m->branches; k++) r->bind[m->branch[k].word] = (Bind){.kind = B_BRANCH, .at = k};
    set_params(r, given);

    int ports = r->connected, unknowns = 0;
    for (int go = 0;; go++) {
        if (go == 12) fail(&r->stop, 0, "%s keeps changing which of its nodes are one", va_name(m));
        round_of(r);
        /* An inner node that a voltage of nothing ties to another is that other. */
        bool changed = r->paths != r->olds || r->rates != r->old_rates;
        for (int k = 0; k < r->olds; k++) {
            const Path *p = &r->path[k], *q = &r->old[k];
            changed = changed || p->flow != q->flow || p->potential != q->potential || p->sensed != q->sensed;
            int a = root(r, p->a), b = root(r, p->b);
            if (!p->potential || p->sensed || a == b || !is(r->var[p->sum], 0)) continue;
            if (a < ports) { int t = a; a = b; b = t; }                     /* a is the one to go */
            if (a < ports || (b >= 0 && m->net[a].ground)) continue;
            r->joined[a] = b >= 0 ? b : a;
            if (b < 0) continue;
            changed = true;
        }
        /* A node that something flows into is one, whether or not the module looks at its voltage. */
        for (int k = 0; k < r->paths; k++) {
            const Path *p = &r->path[k];
            int a = root(r, p->a), b = root(r, p->b);
            if (a == b || !(p->potential || p->sensed || (p->flow && !is(r->var[p->sum], 0)))) continue;
            if (a >= 0) r->used[a] = true;
            if (b >= 0) r->used[b] = true;
        }
        /* Lay the unknowns out again: ports, inner nodes, currents, rates. */
        unknowns = ports;
        for (int k = 0; k < m->nets; k++) {
            int at = k < ports ? k : r->used[k] && root(r, k) == k ? unknowns++ : -1;
            changed = changed || r->place[k] != at;
            r->place[k] = at;
        }
        r->path_place = take(&r->arena, &r->stop, ((size_t)r->paths + 1) * sizeof(int));
        for (int k = 0; k < r->paths; k++) {
            const Path *p = &r->path[k];
            bool one = root(r, p->a) == root(r, p->b);
            r->path_place[k] = p->sensed || (p->potential && !one) ? unknowns++ : -1;
        }
        r->old = take(&r->arena, &r->stop, ((size_t)r->paths + 1) * sizeof *r->old);
        if (r->paths) memcpy(r->old, r->path, (size_t)r->paths * sizeof *r->old);
        r->olds = r->paths;
        r->rate_place = unknowns;
        r->old_rates = r->rates;
        unknowns += r->rates;
        if (unknowns > UNKNOWNS) fail(&r->stop, 0, "%s has %d unknowns, and %d is the most", va_name(m), unknowns, UNKNOWNS);
        if (!changed) break;
    }

    int *out = take(&r->arena, &r->stop, ((size_t)r->paths + 2 * (size_t)r->rates + 1) * sizeof(int)), outs = 0, rows = 0, flows = 0;
    VaRow row[UNKNOWNS];
    VaFlow *flow = take(&r->arena, &r->stop, ((size_t)r->paths + 1) * sizeof *flow);
    for (int k = 0; k < m->nets; k++) if (r->place[k] >= ports) row[rows++] = (VaRow){VA_NODE, r->place[k], -1, -1, -1};
    for (int k = 0; k < r->paths; k++) {
        const Path *p = &r->path[k];
        int a = root(r, p->a), b = root(r, p->b);
        Value sum = r->var[p->sum];
        a = a < 0 ? -1 : r->place[a];
        b = b < 0 ? -1 : r->place[b];
        if (p->sensed && !p->flow && a == b)
            fail(&r->stop, 0, "%s asks for the current of a branch whose ends are one node", va_name(m));
        if (r->path_place[k] >= 0) {
            row[rows++] = (VaRow){p->flow ? VA_SENSE : VA_SOURCE, a, b, outs, -1};
            out[outs++] = operand(r, sum);
        } else if (p->flow && a != b && !is(sum, 0)) {
            flow[flows++] = (VaFlow){a, b, outs};
            out[outs++] = operand(r, sum);
        }
    }
    for (int k = 0; k < r->rates; k++) {
        const Rate *q = &r->rate[k];
        row[rows++] = (VaRow){q->sum ? VA_SUM : VA_RATE, -1, -1, outs, q->sum ? outs + 1 : -1};
        out[outs++] = operand(r, q->of);
        if (q->sum) out[outs++] = operand(r, q->start);
    }
    VaCard *c = finish(r, out, outs, unknowns);
    c->row = calloc((size_t)rows + 1, sizeof *c->row);
    c->flow = calloc((size_t)flows + 1, sizeof *c->flow);
    if (!c->row || !c->flow) { va_card_free(c); fail(&r->stop, 0, "out of memory"); }
    memcpy(c->row, row, (size_t)rows * sizeof *row);
    if (flows) memcpy(c->flow, flow, (size_t)flows * sizeof *flow);
    snprintf(c->note, sizeof c->note, "%s", r->note);
    c->shape.ports = ports;
    c->shape.rows = rows;
    c->shape.row = c->row;
    c->shape.flows = flows;
    c->shape.flow = c->flow;
    for (int k = 0; k < r->rates; k++) r->rate[k].sum ? c->shape.sums++ : c->shape.rates++;
    c->shape.noise = r->noise;
    c->shape.note = c->note;
    return c;
}

/* The models that are compiled in, for the modules that stand for them */
static const VaCompiled *const COMPILED[] = {&va_bsim4};

static const VaCompiled *compiled_of(const VaModule *m) {
    const char *name = m->compiled ? m->file->word[m->compiled - 1] : "";
    for (size_t k = 0; k < sizeof COMPILED / sizeof *COMPILED; k++) if (!strcmp(COMPILED[k]->name, name)) return COMPILED[k];
    return NULL;
}

bool va_compiled_takes(const VaModule *m, const char *param) {
    const VaCompiled *code = compiled_of(m);
    return code && code->takes && code->takes(param);
}

static VaCard *compiled_card(const VaModule *m, const char *given, int connected, double kelvin, char *err, size_t err_size) {
    const char *name = m->file->word[m->compiled - 1];
    const VaCompiled *code = compiled_of(m);
    VaCard *card = code ? calloc(1, sizeof *card) : NULL;
    if (!code) snprintf(err, err_size, "no model called %s is built into this program", name);
    else if (!card) snprintf(err, err_size, "out of memory");
    if (!card) return NULL;
    card->model = code->make(given, connected < m->ports ? connected : m->ports, kelvin, &card->shape, err, err_size);
    if (!card->model) { free(card); return NULL; }
    card->compiled = code;
    return card;
}

VaCard *va_card(const VaModule *m, const char *given, int connected, double kelvin, char *err, size_t err_size) {
    if (m->compiled) return compiled_card(m, given, connected, kelvin, err, err_size);
    Run *r = calloc(1, sizeof *r);
    char note[600] = "";
    if (err_size) snprintf(err, err_size, "out of memory");
    if (!r) return NULL;
    r->m = m;
    r->f = m->file;
    r->connected = connected < m->ports ? connected : m->ports;
    r->kelvin = kelvin;
    r->note = note;
    r->note_size = sizeof note;
    r->stop = (Stop){.err = err, .size = err_size, .file = m->file->source};
    VaCard *volatile card = NULL;
    if (!setjmp(r->stop.out)) card = make(r, given);
    drop(&r->arena);
    free(r);
    return card;
}
