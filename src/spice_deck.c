/**
 * Circuit Playground - SPICE files turned into the plain netlist. See spice_deck.h.
 *
 * First the file is read into blocks: the file itself and each .subckt in it, with their parameters,
 * models and part lines. Then the parts are written out from the top, going into a subcircuit at every
 * X line with the names in it marked by where they came from: R1 in X2 becomes R1.X2, and its net n5
 * becomes X2.n5. Values are worked out on the way, so the result holds only numbers.
 *
 * A model card gives the part all its parameters. Resistances in series with a device, the diodes
 * between a MOSFET's body and its channel, and a JFET's gate diodes come out as parts of their own.
 */

#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "spice_deck.h"
#include "bsim3.h"
#include "circuit.h"
#include "component.h"
#include "formula.h"
#include "transfer.h"
#include "types.h"

#define DECK_SIZE (8 * 1024 * 1024)
#define DECK_FILES 16           /* files inside files */
#define DECK_LEVELS 20          /* subcircuits inside subcircuits */
#define DECK_TOKENS 2200
#define DECK_PARTS (4 * MAX_COMPONENTS)

/* ---- what a file holds --------------------------------------------------------------------- */

typedef struct Param {
    struct Param *next;
    const char *name, *text;
    double value;
    enum { PARAM_TEXT, PARAM_BUSY, PARAM_KNOWN } state;
    bool used;
} Param;

typedef struct Func {
    struct Func *next;
    const char *name, *body, *arg[8];
    int args;
} Func;

typedef struct Model {
    struct Model *next;
    const char *name, *type, *like;     /* like: the card it starts from */
    Param *params;
    bool told;                  /* its left-out parameters have been named */
} Model;

typedef struct Line {
    struct Line *next;
    const char *text;
} Line;

typedef struct Def {
    struct Def *next, *up, *subs;
    const char *name;
    const char **port, **otherwise;     /* the net a pin gets if the user leaves it out */
    int ports, needed;
    Param *params, *last_param;
    Func *funcs;
    Model *models;
    Line *first, *last;
    bool used;                          /* by another at the outermost level */
} Def;

typedef struct NetName { struct NetName *next; const char *name, *full; } NetName;

/* One use of a block: the file itself, or a subcircuit at one X line. */
typedef struct Env {
    struct Env *home, *caller;  /* where the block was defined, and where it is used */
    const Def *def;
    Param *params;
    NetName *ports;
    const char *path;           /* "" for the file, X1 or X1.X2 inside */
    int depth;
} Env;

typedef struct Chunk { struct Chunk *next; } Chunk;

typedef struct {
    Chunk *chunks;
    size_t taken;
    char *out;
    size_t out_size, out_room;
    NetName *shortened;
    int short_names, parts, rates;
    Def root;
    NetName *globals;
    const char *left[64];
    int lefts;
    const char *maybe_title, *title;
    const char *look[MAX_PROBES];
    int looks;
    double celsius, nominal, span, step;
    bool uic, failed;
} Deck;

static void *deck_new(Deck *d, size_t size) {
    Chunk *c = d->taken + size > 8 * (size_t)DECK_SIZE ? NULL : calloc(1, sizeof *c + size);
    if (!c) { d->failed = true; return NULL; }
    c->next = d->chunks;
    d->chunks = c;
    d->taken += size;
    return c + 1;
}

static char *deck_copy(Deck *d, const char *s, size_t n) {
    char *t = deck_new(d, n + 1);
    if (t) memcpy(t, s, n);
    return t ? t : (char *)"";
}

static char *deck_text(Deck *d, const char *form, ...) {
    char text[4096];
    va_list more;
    va_start(more, form);
    vsnprintf(text, sizeof text, form, more);
    va_end(more);
    return deck_copy(d, text, strlen(text));
}

static void deck_put(Deck *d, const char *form, ...) {
    char line[8192];
    va_list more;
    va_start(more, form);
    int n = vsnprintf(line, sizeof line, form, more);
    va_end(more);
    if (n < 0 || n >= (int)sizeof line || d->out_size + (size_t)n + 1 > DECK_SIZE) { d->failed = true; return; }
    if (d->out_size + (size_t)n + 1 > d->out_room) {
        size_t room = 2 * (d->out_size + (size_t)n) + 4096;
        char *bigger = realloc(d->out, room);
        if (!bigger) { d->failed = true; return; }
        d->out = bigger;
        d->out_room = room;
    }
    memcpy(d->out + d->out_size, line, (size_t)n + 1);
    d->out_size += (size_t)n;
}

/* Name something the drawing will not have. Each thing once. */
static void leave(Deck *d, const char *form, ...) {
    char text[200];
    va_list more;
    va_start(more, form);
    vsnprintf(text, sizeof text, form, more);
    va_end(more);
    for (int k = 0; k < d->lefts; k++) if (!strcmp(d->left[k], text)) return;
    if (d->lefts < (int)(sizeof d->left / sizeof *d->left)) d->left[d->lefts++] = deck_copy(d, text, strlen(text));
}

static bool same(const char *a, const char *b) { return a && b && !_stricmp(a, b); }
static bool starts(const char *text, const char *word) {
    size_t n = strlen(word);
    return !_strnicmp(text, word, n) && (!text[n] || isspace((unsigned char)text[n]));
}

/* The shortest way to write a number that reads back the same */
static const char *digits(Deck *d, double v) {
    char text[40];
    for (int n = 6; n <= 17; n++) {
        snprintf(text, sizeof text, "%.*g", n, v);
        if (strtod(text, NULL) == v) break;
    }
    return deck_copy(d, text, strlen(text));
}

/* ---- words of a line ----------------------------------------------------------------------- */

/* Splits at blanks, commas and brackets. What stands in { } or quotes is one word, and so is '='. */
static int words(Deck *d, const char *s, const char **word, int room) {
    int n = 0;
    while (*s) {
        if (isspace((unsigned char)*s) || *s == ',' || *s == '(' || *s == ')') { s++; continue; }
        const char *from = s;
        if (*s == '=') s++;
        else if (*s == '\'' || *s == '"') {
            char quote = *s++;
            while (*s && *s != quote) s++;
            if (*s) s++;
        } else
            while (*s && !isspace((unsigned char)*s) && !strchr(",()='\"", *s)) {
                if (*s == '{') {
                    int open = 0;
                    do { open += (*s == '{') - (*s == '}'); s++; } while (*s && open > 0);
                } else s++;
            }
        if (n >= room) return -1;
        word[n++] = deck_copy(d, from, (size_t)(s - from));
    }
    return n;
}

/* ---- names --------------------------------------------------------------------------------- */

/* A name too long for the drawing gets a short one of its own. */
static const char *fit(Deck *d, const char *full, size_t room, const char *lead) {
    if (strlen(full) < room) return full;
    for (NetName *k = d->shortened; k; k = k->next) if (same(k->full, full)) return k->name;
    NetName *k = deck_new(d, sizeof *k);
    if (!k) return "";
    k->full = full;
    k->name = deck_text(d, "%s~%d", lead, ++d->short_names);
    k->next = d->shortened;
    d->shortened = k;
    return k->name;
}

static bool ground(const char *net) { return !strcmp(net, "0") || same(net, "gnd") || same(net, "gnd!"); }

static const char *net(Deck *d, const Env *e, const char *name) {
    if (!strcmp(name, "0")) return "0";
    for (NetName *p = e->ports; p; p = p->next) if (same(p->name, name)) return p->full;    /* a pin may be called GND */
    if (ground(name)) return "0";
    if (!_strnicmp(name, "$G_", 3)) return fit(d, name, NET_NAME_MAX, "");      /* the same everywhere */
    for (NetName *p = d->globals; p; p = p->next) if (same(p->name, name)) return fit(d, p->name, NET_NAME_MAX, "");
    char *clean = deck_copy(d, name, strlen(name));
    for (char *s = clean; *s; s++) if (*s == ':') *s = '.';
    return fit(d, *e->path ? deck_text(d, "%s.%s", e->path, clean) : clean, NET_NAME_MAX, "");
}

static const char *part(Deck *d, const Env *e, const char *name) {
    char lead[2] = {name[0], 0};
    return fit(d, *e->path ? deck_text(d, "%s.%s", name, e->path) : name, MAX_LABEL_LEN, lead);
}

/* A net or part that belongs to a part, as the far end of its series resistance does */
static const char *own_net(Deck *d, const char *of, const char *what) {
    return fit(d, deck_text(d, "%s#%s", of, what), NET_NAME_MAX, "");
}
static const char *own_part(Deck *d, char kind, const char *of, const char *what) {
    char lead[2] = {kind, 0};
    return fit(d, deck_text(d, "%c%s.%s", kind, what, of), MAX_LABEL_LEN, lead);
}

/* ---- values -------------------------------------------------------------------------------- */

static bool worth_or(Deck *d, const Env *e, const char *text, double *value, char *why, size_t room);
static bool worth(Deck *d, const Env *e, const char *text, double *value) { return worth_or(d, e, text, value, NULL, 0); }

static Param *given(Param *list, const char *name) {
    for (; list; list = list->next) if (same(list->name, name)) return list;
    return NULL;
}

/* A block sees its own parameters, then those around its definition, then those where it is used. */
static bool param(Deck *d, const Env *e, const char *name, double *value) {
    bool circle = false;
    for (int around = 0; around < 2; around++)
        for (const Env *at = e; at; at = around ? at->caller : at->home) {
            Param *p = given(at->params, name);
            /* In "a = a" the second one is the a of outside. */
            while (p && p->state == PARAM_BUSY) { circle = true; p = given(p->next, name); }
            if (!p) continue;
            if (p->state == PARAM_TEXT) {
                p->state = PARAM_BUSY;
                char why[120] = "";
                bool ok = worth_or(d, at, p->text, &p->value, why, sizeof why);
                p->state = ok ? PARAM_KNOWN : PARAM_TEXT;
                if (!ok) { leave(d, "%s: %s", p->name, why); return false; }
            }
            *value = p->value;
            return true;
        }
    if (circle) leave(d, "%s, which is defined by itself", name);
    return false;
}

static const Func *function(const Env *e, const char *name) {
    for (int around = 0; around < 2; around++)
        for (const Env *at = e; at; at = around ? at->caller : at->home)
            for (const Func *f = at->def->funcs; f; f = f->next) if (same(f->name, name)) return f;
    return NULL;
}

typedef struct { char *text; size_t size, room; Deck *grows; } Writer;     /* grows: get more room when it is full */
static void write_text(Writer *w, const char *s, size_t n) {
    if (w->size + n >= w->room && w->grows && w->room < DECK_SIZE / 16) {
        size_t room = 2 * (w->room + n);
        char *more = deck_new(w->grows, room);
        if (more) { memcpy(more, w->text, w->size + 1); w->text = more; w->room = room; }
    }
    if (w->size + n >= w->room) n = w->room - w->size - 1;
    memcpy(w->text + w->size, s, n);
    w->size += n;
    w->text[w->size] = 0;
}
static void write_word(Writer *w, const char *s) { write_text(w, s, strlen(s)); }

/* Rewrites a formula so that it stands on its own: parameters become numbers, the file's own functions
   are written out, and nets and parts get the names they have in the drawing. */
static void rewrite(Deck *d, const Env *e, const char *s, Writer *w, const Func *of, char **arg, int depth) {
    if (depth > 20) { leave(d, "a function that calls itself"); d->failed = true; return; }
    while (*s) {
        if (isdigit((unsigned char)*s) || (*s == '.' && isdigit((unsigned char)s[1]))) {
            double v;
            const char *end = s + 1;
            if (!formula_number(s, &v, &end)) end = s + 1;
            write_text(w, s, (size_t)(end - s));
            s = end;
            while (isspace((unsigned char)*end)) end++;         /* "0 .5" is 0.5 */
            if (isdigit((unsigned char)*end) || *end == '.') s = end;
            continue;
        }
        if (!isalpha((unsigned char)*s) && *s != '_') {
            if (*s == '{') write_text(w, "(", 1);
            else if (*s == '}') write_text(w, ")", 1);
            else if (*s != '\'' && *s != '"') write_text(w, s, 1);
            s++;
            continue;
        }
        char name[128];
        int n = 0;
        while (isalnum((unsigned char)*s) || *s == '_' || *s == '.' || *s == '$' || *s == '#')
            { if (n < (int)sizeof name - 1) name[n++] = *s; s++; }
        name[n] = 0;
        const char *open = s;
        while (isspace((unsigned char)*open)) open++;
        if (*open != '(') {
            double v;
            int k = 0;
            while (of && k < of->args && !same(of->arg[k], name)) k++;
            if (of && k < of->args) { write_text(w, "(", 1); write_word(w, arg[k]); write_text(w, ")", 1); }
            else if (same(name, "time") || same(name, "temp") || same(name, "temper")) write_word(w, name[4] ? "temp" : name);
            else if (param(d, e, name, &v)) {
                if (v < 0) write_text(w, "(", 1);
                write_word(w, digits(d, v));
                if (v < 0) write_text(w, ")", 1);
            } else write_word(w, name);
            continue;
        }
        /* A call. Take its arguments apart at the commas that are not inside brackets. */
        const char *at = open + 1, *from = at, *piece[24];
        size_t size[24];
        int pieces = 0, level = 0;
        for (;; at++) {
            if (*at == '(' || *at == '{') level++;
            else if ((*at == ')' || *at == '}') && level > 0) level--;
            else if (!*at || *at == ')' || (*at == ',' && !level)) {
                if (pieces < 24) { piece[pieces] = from; size[pieces++] = (size_t)(at - from); }
                from = at + 1;
                if (*at != ',') break;
            }
        }
        const Func *f = function(e, name);
        bool volts = same(name, "v"), amps = same(name, "i");
        if (!f && !volts && !amps) {            /* one of the formula's own */
            write_word(w, name);
            write_text(w, "(", 1);
            s = open + 1;
            continue;
        }
        s = *at ? at + 1 : at;
        if (volts || amps) {
            write_word(w, volts ? "V(" : "I(");
            for (int k = 0; k < pieces; k++) {
                char *word = deck_copy(d, piece[k], size[k]);
                while (isspace((unsigned char)*word)) word++;
                for (size_t end = strlen(word); end && isspace((unsigned char)word[end - 1]); ) word[--end] = 0;
                if (k) write_text(w, ",", 1);
                write_word(w, volts ? net(d, e, word) : part(d, e, word));
            }
            write_text(w, ")", 1);
            continue;
        }
        char *full[8] = {"", "", "", "", "", "", "", ""};
        for (int k = 0; k < pieces && k < f->args; k++) {
            Writer in = {deck_new(d, FORMULA_TEXT * 2), 0, FORMULA_TEXT * 2, d};
            if (!in.text) return;
            rewrite(d, e, deck_copy(d, piece[k], size[k]), &in, of, arg, depth + 1);
            full[k] = in.text;
        }
        write_text(w, "(", 1);
        rewrite(d, e, f->body, w, f, full, depth + 1);
        write_text(w, ")", 1);
    }
}

/* Whether a stretch of a formula says yes or no, outside its brackets. As a voltage it could be neither. */
static bool yes_or_no(const char *s, size_t n) {
    int level = 0;
    for (size_t k = 0; k < n; k++) {
        level += (s[k] == '(') - (s[k] == ')');
        if (!level && strchr("<>=!&|~?:", s[k])) return true;
    }
    return false;
}

/* Whether the piece stands at s, and is not the end of a longer name: (x) is not in abs(x). */
static bool stands_at(const char *text, const char *s, const char *piece, size_t n) {
    return !strncmp(s, piece, n) && !(s > text && (isalnum((unsigned char)s[-1]) || s[-1] == '_'));
}

/* How much of a sum fits in n characters: the whole of s up to its end, or as many of its first terms as do.
   s stands behind a bracket or a comma, or at the start. */
static size_t some_terms(const char *s, size_t n) {
    size_t fits = 0;
    int level = 0;
    for (size_t k = 0; k < n; k++) {
        bool over = !s[k] || (!level && (s[k] == ')' || strchr(",<>=!&|~?:", s[k])));
        if (over) return k;
        level += (s[k] == '(') - (s[k] == ')');
        bool number = k > 1 && toupper((unsigned char)s[k - 1]) == 'E' && (isdigit((unsigned char)s[k - 2]) || s[k - 2] == '.');
        if (!level && k && (s[k] == '+' || s[k] == '-') && !strchr("+-*/^(,", s[k - 1]) && !number) fits = k;
    }
    return fits;
}

static bool fits_a_part(const char *text) {
    Formula *f = strlen(text) < FORMULA_TEXT ? formula_parse(text, NULL, NULL, NULL, 0) : NULL;
    formula_free(f);
    return f != NULL;
}

/* Something in brackets, with a sum over its letters that is the same for the same text */
typedef struct { unsigned long long sum; const char *at; size_t n; } Group;
static int by_sum(const void *a, const void *b) {
    const Group *p = a, *q = b;
    return p->sum != q->sum ? (p->sum < q->sum ? -1 : 1) : p->n != q->n ? (p->n < q->n ? -1 : 1) : (p->at > q->at) - (p->at < q->at);
}

/* A formula with more in it than a part can hold becomes several. The piece that saves the most gets a source
   of its own, and the formula reads that voltage: something in brackets, wherever it stands, or the first
   terms of a sum. NULL if that does not help. */
static const char *in_pieces(Deck *d, const char *text, const char *whose) {
    size_t top = FORMULA_TEXT;
    for (int piece = 1; !fits_a_part(text); ) {
        const char *at = own_net(d, whose, deck_text(d, "f%d", piece)), *from = NULL;
        size_t length = strlen(text), shown = strlen(at) + 3, best = 0, most = 0;
        bool everywhere = false;
        if (piece > 200 || length > 64 * FORMULA_TEXT) return NULL;
        int groups = 0;
        for (const char *t = text; *t; t++) groups += *t == '(';
        Group *group = deck_new(d, (size_t)(groups + 1) * sizeof *group);
        if (!group) return NULL;
        groups = 0;
        for (const char *open = text; *open; open++) {
            if (open > text && *open != '(' && *open != ',') continue;
            const char *start = open;
            if (*open == '(') {
                while (start > text && (isalnum((unsigned char)start[-1]) || start[-1] == '_')) start--;
                size_t name = (size_t)(open - start), n = 0;
                if (name == 1 && strchr("vViI", *start)) { open = strchr(open, ')'); if (!open) return NULL; continue; }
                unsigned long long sum = 14695981039346656037ull;
                int level = 0;
                do {
                    level += (start[n] == '(') - (start[n] == ')');
                    sum = (sum ^ (unsigned char)start[n]) * 1099511628211ull;
                } while (start[n++] && (n <= name || level > 0) && n < top);
                if (!level && n < top && n > shown && (name || !yes_or_no(start + 1, n - 2)))
                    group[groups++] = (Group){sum, start, n};
            }
            start = open + (*open == '(' || *open == ',');
            size_t n = some_terms(start, top);
            if (n > shown && n - shown > most && memchr(start, '(', n)) { most = n - shown; from = start; best = n; }
        }
        qsort(group, (size_t)groups, sizeof *group, by_sum);
        for (int k = 0, next; k < groups; k = next) {
            for (next = k + 1; next < groups && group[next].sum == group[k].sum && group[next].n == group[k].n; ) next++;
            size_t saves = (size_t)(next - k) * (group[k].n - shown);
            if (saves > most) { most = saves; from = group[k].at; best = group[k].n; everywhere = true; }
        }
        if (!from) return NULL;
        char *part = deck_copy(d, from, best);
        if (!fits_a_part(part)) { top = best - best / 8; continue; }    /* it reads too much itself */
        Writer w = {deck_new(d, length + 64), 0, length + 64, d};
        if (!w.text) return NULL;
        for (const char *s = text; *s; ) {
            if (everywhere ? stands_at(text, s, part, best) : s == from) {
                write_word(&w, deck_text(d, "V(%s)", at));
                s += best;
            } else write_text(&w, s++, 1);
        }
        deck_put(d, "%s %s 0 VOLTS= %s\n", own_part(d, 'B', whose, deck_text(d, "f%d", piece++)), at, part);
        text = w.text;
    }
    return text;
}

/* ddt(x) and sdt(x) become parts: the current of a capacitor that x drives, and the voltage of one that x
   charges. What is left of the formula reads those. NULL if one has more to it than that. */
#define PER_SDT 1e6         /* volts for a volt-second, so that a microsecond's worth is not lost in the tolerances */
static const char *without_rates(Deck *d, const char *text, const char *whose) {
    for (const char *s = text; *s; s++) {
        if (s > text && (isalnum((unsigned char)s[-1]) || s[-1] == '_' || s[-1] == '.')) continue;
        bool rate = !_strnicmp(s, "ddt", 3), sum = !_strnicmp(s, "sdt", 3) || !_strnicmp(s, "idt", 3);
        const char *open = s + 3;
        if (!rate && !sum) continue;
        while (isspace((unsigned char)*open)) open++;
        if (*open != '(') continue;
        const char *piece[3] = {open + 1}, *at = open + 1;
        int pieces = 1;
        for (int level = 0; *at && (*at != ')' || level); at++) {
            level += (*at == '(') - (*at == ')');
            if (*at == ',' && !level && pieces < 3) piece[pieces++] = at + 1;
        }
        if (!*at || pieces > (sum ? 2 : 1)) return NULL;
        size_t n = (size_t)((pieces > 1 ? piece[1] - 1 : at) - piece[0]);
        const char *x = without_rates(d, deck_copy(d, piece[0], n), whose);
        if (!x) return NULL;
        int k = ++d->rates;
        const char *held = own_net(d, whose, deck_text(d, "rate%d", k)), *now;
        if (rate) {
            const char *far = own_net(d, whose, deck_text(d, "far%d", k)), *seen = own_part(d, 'V', whose, deck_text(d, "rate%d", k));
            deck_put(d, "%s %s 0 VOLTS= %s\n", own_part(d, 'B', whose, deck_text(d, "rate%d", k)), held, x);
            deck_put(d, "%s %s %s 0\n", seen, held, far);
            deck_put(d, "%s %s 0 1u\n", own_part(d, 'C', whose, deck_text(d, "rate%d", k)), far);
            now = deck_text(d, "(1e6*I(%s))", seen);
        } else {
            deck_put(d, "%s 0 %s AMPS= 1m*(%s)\n", own_part(d, 'B', whose, deck_text(d, "rate%d", k)), held, x);
            deck_put(d, "%s %s 0 %s IC 0\n", own_part(d, 'C', whose, deck_text(d, "rate%d", k)), held, digits(d, 1e-3 / PER_SDT));
            now = deck_text(d, "(V(%s)/%s)", held, digits(d, PER_SDT));
            if (pieces > 1) now = deck_text(d, "(%s+(%.*s))", now, (int)(at - piece[1]), piece[1]);
        }
        const char *before = deck_copy(d, text, (size_t)(s - text));
        const char *rest = without_rates(d, deck_copy(d, at + 1, strlen(at + 1)), whose);
        return rest ? deck_text(d, "%s%s%s", before, now, rest) : NULL;
    }
    return text;
}

/* NULL if it does not fit in a part or cannot be read. */
static const char *formula(Deck *d, const Env *e, const char *text, const char *whose) {
    size_t room = strlen(text) * 4 + 8 * FORMULA_TEXT;
    Writer w = {deck_new(d, room), 0, room, d};
    if (!w.text) return NULL;
    rewrite(d, e, text, &w, NULL, NULL, 0);
    const char *plain = without_rates(d, w.text, whose);
    if (!plain) { leave(d, "%s: a ddt() or sdt() with more than one input", whose); return NULL; }
    if (plain != w.text) w = (Writer){deck_copy(d, plain, strlen(plain)), strlen(plain), strlen(plain) + 1, d};
    if (!w.text) return NULL;
    char why[120];
    Formula *f = formula_parse(w.text, NULL, NULL, why, sizeof why);
    bool much = !f && strstr(why, "reads too many");
    if (!f && !much) { leave(d, "%s: %s", whose, why); return NULL; }
    formula_free(f);
    if (much || strlen(w.text) >= FORMULA_TEXT) {
        /* The blanks go first. */
        char *to = w.text;
        for (char *s = w.text; *s; s++) if (!isspace((unsigned char)*s)) *to++ = *s;
        *to = 0;
        const char *shorter = in_pieces(d, w.text, whose);
        if (!shorter) leave(d, "%s: its formula %s", whose, much ? "reads too much" : "is too long");
        return shorter;
    }
    return w.text;
}

static bool worth_or(Deck *d, const Env *e, const char *text, double *value, char *why, size_t size) {
    const char *end;
    if (formula_number(text, value, &end) && !*end) return true;
    size_t room = strlen(text) * 4 + 4 * FORMULA_TEXT;
    Writer w = {deck_new(d, room), 0, room, d};
    if (!w.text) return false;
    rewrite(d, e, text, &w, NULL, NULL, 0);
    return formula_constant(w.text, NULL, NULL, value, why, size);
}

/* ---- reading the file ---------------------------------------------------------------------- */

static Param *add_param(Deck *d, Param **list, Param **last, const char *name, const char *text) {
    Param *p = deck_new(d, sizeof *p);
    if (!p) return NULL;
    p->name = name;
    p->text = text;
    if (last && *last) (*last)->next = p;
    else if (last) *list = p;
    else { p->next = *list; *list = p; }
    if (last) *last = p;
    return p;
}

/* name=value name=value ..., where a value runs up to the next name= */
static void read_params(Deck *d, const char *s, Param **list, Param **last, Func **funcs) {
    while (*s) {
        while (isspace((unsigned char)*s) || *s == ',') s++;
        const char *name = s;
        while (*s && !isspace((unsigned char)*s) && *s != '=' && *s != '(') s++;
        const char *name_end = s;
        while (isspace((unsigned char)*s)) s++;
        Func *f = NULL;
        if (*s == '(') {                        /* f(x,y)=... */
            f = deck_new(d, sizeof *f);
            if (!f) return;
            const char *shut = strchr(s, ')');
            if (!shut) return;
            f->args = words(d, deck_copy(d, s, (size_t)(shut - s)), f->arg, 8);
            if (f->args < 0) return;
            s = shut + 1;
            while (isspace((unsigned char)*s)) s++;
        }
        if (*s == '=') s++;
        else if (!f && !*s) return;             /* the = may be left out */
        while (isspace((unsigned char)*s)) s++;
        const char *from = s;
        int level = 0;
        const char *stop = s;
        while (*s) {
            if (*s == '\'' || *s == '"') {
                char quote = *s++;
                while (*s && *s != quote) s++;
                if (*s) s++;
                stop = s;
                continue;
            }
            level += (*s == '{' || *s == '(') - (*s == '}' || *s == ')');
            if (level < 0) break;
            if ((isspace((unsigned char)*s) || *s == ',') && !level) {
                /* Another name= after the blank or comma ends this value. "a + b" goes on. */
                const char *t = s;
                while (isspace((unsigned char)*t) || *t == ',') t++;
                const char *word = t;
                while (isalnum((unsigned char)*t) || *t == '_' || *t == '.') t++;
                bool named = t > word && isalpha((unsigned char)*word);
                while (isspace((unsigned char)*t)) t++;
                if (named && *t == '=' && t[1] != '=') break;
                s++;
                continue;
            }
            s++;
            stop = s;
        }
        char *key = deck_copy(d, name, (size_t)(name_end - name)), *value = deck_copy(d, from, (size_t)(stop - from));
        if (f) {
            f->name = key;
            f->body = value;
            if (funcs) { f->next = *funcs; *funcs = f; }
        } else add_param(d, list, last, key, value);
        if (*s == ')') s++;
    }
}

static char *read_file(Deck *d, const char *folder, const char *name) {
    char path[1024];
    bool whole = name[0] == '/' || name[0] == '\\' || (name[0] && name[1] == ':');
    snprintf(path, sizeof path, "%s%s%s", whole || !folder ? "" : folder, whole || !folder ? "" : "/", name);
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *text = size > 0 && size <= DECK_SIZE ? deck_new(d, (size_t)size + 1) : NULL;
    if (text) text[fread(text, 1, (size_t)size, f)] = 0;
    fclose(f);
    return text;
}

static const char *folder_of(Deck *d, const char *folder, const char *name) {
    const char *cut = NULL;
    for (const char *s = name; *s; s++) if (*s == '/' || *s == '\\') cut = s;
    if (!cut) return folder;
    char *own = deck_copy(d, name, (size_t)(cut - name));
    bool whole = name[0] == '/' || name[0] == '\\' || name[1] == ':';
    return whole || !folder ? own : deck_text(d, "%s/%s", folder, own);
}

/* Takes the comment off the end of a line and turns the micro sign into u. */
static void clean(char *s) {
    char *to = s;
    bool quoted = false;
    for (char *from = s; *from; from++) {
        unsigned char c = (unsigned char)*from;
        if (c == '"') quoted = !quoted;
        if (!quoted && (c == ';' || (c == '$' && from > s && from[-1] == ' ' && (from[1] == ' ' || !from[1])))) break;
        if (c == 0xB5) c = 'u';
        else if (c == 0x1A) c = ' ';                /* how DOS ended a text file */
        else if ((c == 0xC2 && (unsigned char)from[1] == 0xB5) || (c == 0xCE && (unsigned char)from[1] == 0xBC)) c = 'u', from++;
        *to++ = isspace(c) ? ' ' : (char)c;
    }
    while (to > s && to[-1] == ' ') to--;
    *to = 0;
}

static void read_text(Deck *d, const char *text, const char *folder, Def **at, int depth);

/* The first name= in a line, or its end */
static const char *first_pair(const char *s) {
    const char *equals = strchr(s, '=');
    if (!equals) return s + strlen(s);
    while (equals > s && equals[-1] == ' ') equals--;
    while (equals > s && equals[-1] != ' ' && equals[-1] != ':') equals--;     /* PARAMS:k=2 */
    return equals;
}

/* The nets of V(net), as .print and its kin name them */
static void look_at(Deck *d, const char *s) {
    for (const char *v = s; *v && d->looks < MAX_PROBES; v++) {
        if (!strchr("Vv", *v) || v[1] != '(' || (v > s && isalnum((unsigned char)v[-1]))) continue;
        const char *net = v + 2 + strspn(v + 2, " \t");
        size_t n = strcspn(net, " \t,)");
        if (!n || net[n + strspn(net + n, " \t")] != ')') continue;        /* V(a,b) is not one net */
        const char *name = deck_copy(d, net, n);
        bool have = false;
        for (int k = 0; k < d->looks; k++) have = have || same(d->look[k], name);
        if (!have) d->look[d->looks++] = name;
    }
}

static void directive(Deck *d, const char *s, const char *folder, Def **at, int depth) {
    static const char *w[DECK_TOKENS];
    int n = words(d, s, w, DECK_TOKENS);
    if (n < 1) return;
    const char *rest = s + strlen(w[0]), *what = w[0];
    if (same(what, ".param") || same(what, ".params") || same(what, ".parameters") || same(what, ".csparam") ||
        same(what, ".func") || same(what, ".function")) {
        read_params(d, rest, &(*at)->params, &(*at)->last_param, &(*at)->funcs);
    } else if (same(what, ".subckt") && n >= 2) {
        Def *sub = deck_new(d, sizeof *sub);
        if (!sub) return;
        sub->name = w[1];
        sub->up = *at;
        sub->port = deck_new(d, (size_t)n * sizeof *sub->port);
        sub->otherwise = deck_new(d, (size_t)n * sizeof *sub->otherwise);
        if (!sub->port || !sub->otherwise) return;
        int k = 2;
        for (; k < n && !same(w[k], "params:") && !same(w[k], "optional:") && !(k + 1 < n && !strcmp(w[k + 1], "=")); k++)
            sub->port[sub->ports++] = w[k];
        sub->needed = sub->ports;
        if (k < n && same(w[k], "optional:")) {
            for (k++; k + 2 < n && !strcmp(w[k + 1], "="); k += 3) {
                sub->otherwise[sub->ports] = w[k + 2];
                sub->port[sub->ports++] = w[k];
            }
            const char *more = strstr(rest, "params:");
            rest = more ? more : strstr(rest, "PARAMS:") ? strstr(rest, "PARAMS:") : "";
        }
        read_params(d, first_pair(rest), &sub->params, &sub->last_param, NULL);
        sub->next = (*at)->subs;
        (*at)->subs = sub;
        *at = sub;
    } else if (same(what, ".ends") || same(what, ".eom")) {
        if ((*at)->up) *at = (*at)->up;
    } else if (same(what, ".model") && n >= 3) {
        Model *m = deck_new(d, sizeof *m);
        if (!m) return;
        int k = 3;
        m->name = w[1];
        m->type = w[2];
        if (!_strnicmp(w[2], "ako:", 4)) {
            m->like = w[2][4] ? w[2] + 4 : k < n ? w[k++] : NULL;
            bool typed = k < n && !(k + 1 < n && !strcmp(w[k + 1], "="));
            m->type = typed ? w[k++] : "";
        }
        for (; k < n; k++) {
            bool value = k + 2 < n && !strcmp(w[k + 1], "=");
            if ((!_strnicmp(w[k], "dev", 3) || !_strnicmp(w[k], "lot", 3)) && (!w[k][3] || w[k][3] == '/')) {
                k += value ? 2 : 1;             /* how much the value before it varies from part to part */
                continue;
            }
            add_param(d, &m->params, NULL, w[k], value ? w[k + 2] : "1");
            if (value) k += 2;
        }
        m->next = (*at)->models;
        (*at)->models = m;
    } else if ((same(what, ".include") || same(what, ".inc") || same(what, ".lib")) && n >= 2) {
        char *name = deck_copy(d, w[1], strlen(w[1]));
        size_t size = strlen(name);
        if (size > 1 && (name[0] == '"' || name[0] == '\'')) { name[size - 1] = 0; name++; }
        char *inside = depth < DECK_FILES ? read_file(d, folder, name) : NULL;
        if (inside) read_text(d, inside, folder_of(d, folder, name), at, depth + 1);
        else leave(d, "the file %s, which could not be opened", name);
        if (n > 2 && same(what, ".lib")) leave(d, "the choice of %s in %s", w[2], name);
    } else if (same(what, ".global")) {
        for (int k = 1; k < n; k++) {
            NetName *g = deck_new(d, sizeof *g);
            if (g) { g->name = w[k]; g->next = d->globals; d->globals = g; }
        }
    } else if (same(what, ".temp") && n >= 2) {
        const char *end;
        formula_number(w[1], &d->celsius, &end);
        if (n > 2) leave(d, "every .temp value but the first");
    } else if (same(what, ".option") || same(what, ".options")) {
        static const char *ours[] = {"trapezoidal", "zero_inductors", "external_bjt_caps", "electrical_only", "adaptive",
                                     "fixed_step", "cold_start", "zero_junctions", "neutral_plates"};
        for (int k = 1; k < n; k++) {
            bool own = false, value = k + 2 < n && !strcmp(w[k + 1], "=");
            const char *end;
            for (size_t j = 0; j < sizeof ours / sizeof *ours; j++) own = own || same(w[k], ours[j]);
            if (own) deck_put(d, ".option %s\n", w[k]);
            else if (value && same(w[k], "temp")) formula_number(w[k + 2], &d->celsius, &end);
            else if (value && same(w[k], "tnom")) formula_number(w[k + 2], &d->nominal, &end);
            else leave(d, "solver options");
            if (value) k += 2;
        }
    } else if (same(what, ".tran")) {
        double number[4], v;
        const char *end;
        int numbers = 0;
        for (int k = 1; k < n; k++) {
            if (same(w[k], "uic")) d->uic = true;
            else if (same(w[k], "startup")) leave(d, "the slow start of the supplies");
            else if (numbers < 4 && formula_number(w[k], &v, &end)) number[numbers++] = v;
        }
        if (numbers) d->span = number[numbers > 1];
        if (numbers > 1) d->step = number[0];
    } else if (same(what, ".scope")) deck_put(d, "%s\n", s);
    else {
        if (same(what, ".print") || same(what, ".plot") || same(what, ".probe") || same(what, ".save")) look_at(d, s);
        /* What only asks for an analysis or a printout changes nothing about the circuit. */
        static const char *asks[] = {".op", ".ac", ".dc", ".tf", ".print", ".plot", ".probe", ".save", ".backanno",
                                     ".title", ".width", ".nodeset", ".end", ".meas", ".measure", ".four", ".noise",
                                     ".sens", ".endl", ".pz", ".disto"};
        for (size_t k = 0; k < sizeof asks / sizeof *asks; k++) if (same(what, asks[k])) return;
        leave(d, "%s", what);
    }
}

/* The parts of the break-out library, which a file may use without a card. One of its own comes first. */
static void break_outs(Deck *d) {
    static const char *card[] = {".model Dbreak D IS=1e-14 CJO=.1p RS=.1", ".model Mbreakn NMOS", ".model Mbreakp PMOS",
                                 ".model Qbreakn NPN", ".model Qbreakp PNP", ".model Rbreak RES R=1", ".model Cbreak CAP C=1",
                                 ".model Lbreak IND L=1", ".model Sbreak VSWITCH ROFF=1e6 RON=1 VOFF=0 VON=1"};
    Def *at = &d->root;
    for (size_t k = 0; k < sizeof card / sizeof *card; k++) directive(d, card[k], NULL, &at, 0);
}

static void read_line(Deck *d, const char *s, const char *folder, Def **at, int depth) {
    if (*s == '.' && !(starts(s, ".ic") && isspace((unsigned char)s[3]))) { directive(d, s, folder, at, depth); return; }
    Line *l = deck_new(d, sizeof *l);
    if (!l) return;
    l->text = s;
    if ((*at)->last) (*at)->last->next = l;
    else (*at)->first = l;
    (*at)->last = l;
}

static void read_text(Deck *d, const char *text, const char *folder, Def **at, int depth) {
    char *held = NULL;                          /* waits for the next line, which may begin with + */
    Def *outer = *at;
    bool commands = false, begun = false;
    while (*text && !d->failed) {
        const char *end = text + strcspn(text, "\n");
        char *line = deck_copy(d, text, (size_t)(end - text));
        text = *end ? end + 1 : end;
        while (isspace((unsigned char)*line)) line++;
        if ((unsigned char)line[0] == 0xEF && (unsigned char)line[1] == 0xBB) line += 3;    /* byte order mark */
        if (*line == '*' || *line == '#' || *line == ';' || !*line) { begun = begun || *line; continue; }
        clean(line);
        if (!*line) continue;
        if (starts(line, ".control")) commands = true;
        if (commands) { commands = !starts(line, ".endc"); continue; }
        if (*line == '+' && held) {
            char *more = deck_new(d, strlen(held) + strlen(line) + 1);
            if (!more) return;
            strcpy(more, held);
            strcat(more, " ");
            strcat(more, line + 1);
            held = more;
            continue;
        }
        if (held) read_line(d, held, folder, at, depth);
        if (starts(line, ".end")) { held = NULL; break; }
        held = line;
        if (!begun && !depth && *line != '.') d->maybe_title = line;
        begun = true;
    }
    if (held) read_line(d, held, folder, at, depth);
    if (depth) *at = outer;
}

/* ---- models -------------------------------------------------------------------------------- */

typedef struct { Model *m; const Env *e; } Card;

static bool find_model(const Env *e, const char *name, Card *card) {
    for (int around = 0; around < 2; around++)
        for (const Env *at = e; at; at = around ? at->caller : at->home)
            for (Model *m = at->def->models; m; m = m->next)
                if (same(m->name, name)) {
                    Card base;
                    const char *like = m->like;
                    m->like = NULL;
                    if (like && find_model(at, like, &base)) {
                        /* Its own values first, then the other card's for the rest */
                        Param **end = &m->params;
                        while (*end) end = &(*end)->next;
                        *end = base.m->params;
                        if (!*m->type) m->type = base.m->type;
                    } else if (like) m->like = like;
                    *card = (Card){m, at};
                    return true;
                }
    return false;
}

/* A parameter of a model, and what it is if the card does not say */
static double of(Deck *d, const Card *c, const char *name, double otherwise) {
    Param *p = given(c->m->params, name);
    double v;
    if (!p) return otherwise;
    p->used = true;
    if (!_strnicmp(p->text, "inf", 3)) return INFINITY;
    if (worth(d, c->e, p->text, &v) && isfinite(v)) return v;
    leave(d, "%s of model %s", name, c->m->name);
    return otherwise;
}

/* Name the parameters nothing here has used. Those for noise and for the part's catalogue do not count. */
static void tell(Deck *d, const Card *c) {
    static const char *quiet[] = {"kf", "af", "fc", "mfg", "type", "vpk", "iave", "irms", "ipk", "vceo", "icrating", "vds",
                                  "qg", "ron", "level", "t_measured", "gdsnoi", "nlev", "ffe", "pd", "vdsmax", "version"};
    char list[160] = "";
    size_t n = 0;
    if (c->m->told) return;
    c->m->told = true;
    if (c->m->like) leave(d, "the card %s that %s starts from", c->m->like, c->m->name);
    for (const Param *p = c->m->params; p; p = p->next) {
        bool skip = p->used;
        for (size_t k = 0; k < sizeof quiet / sizeof *quiet; k++) skip = skip || same(p->name, quiet[k]);
        double v;
        skip = skip || given(c->m->params, p->name) != p;       /* said twice, the first counts */
        if (skip || (worth(d, c->e, p->text, &v) && v == 0) || n + strlen(p->name) + 2 >= sizeof list) continue;
        n += (size_t)snprintf(list + n, sizeof list - n, " %s", p->name);
    }
    if (n) leave(d, "of model %s:%s", c->m->name, list);
}

static bool known_part(const char *name, char kind) {
    for (int k = 0; k < component_part_count(); k++) {
        const PartModel *p = component_part_at(k);
        ComponentType t = p->type;
        bool fits = kind == 'D' ? t == COMP_DIODE || t == COMP_ZENER || t == COMP_SCHOTTKY || t == COMP_VARACTOR :
                    kind == 'Q' ? t == COMP_NPN_BJT || t == COMP_PNP_BJT :
                    kind == 'M' ? t == COMP_NMOS || t == COMP_PMOS : t == COMP_OPAMP;
        if (fits && same(p->part, name)) return true;
    }
    return false;
}

/* ---- the parts ----------------------------------------------------------------------------- */

typedef struct {
    Deck *d;
    const Env *e;
    const char *raw;            /* the whole line */
    const char **w;             /* its words */
    int n;
    const char *name;           /* the part's name in the drawing */
} Row;

static const char *at_net(const Row *r, int k) { return net(r->d, r->e, r->w[k]); }
static bool num(const Row *r, int k, double *v) {
    return k < r->n && strcmp(r->w[k], "=") && worth(r->d, r->e, r->w[k], v) && isfinite(*v);
}
static const char *dig(const Row *r, double v) { return digits(r->d, v); }

/* The value of name= in the line, from word k on */
static bool pair(const Row *r, int k, const char *name, double *v) {
    for (; k + 2 < r->n; k++)
        if (same(r->w[k], name) && !strcmp(r->w[k + 1], "=")) return num(r, k + 2, v);
    return false;
}

/* For a card that keeps its part at one temperature, whatever the circuit is at */
static const char *held_at(const Row *r, const Card *c) {
    return given(c->m->params, "T_ABS") ? deck_text(r->d, " T_ABS %s", dig(r, of(r->d, c, "T_ABS", 27))) : "";
}

static void resistor(const Row *r, const char *what, const char *a, const char *b, double ohms) {
    deck_put(r->d, "%s %s %s %s\n", own_part(r->d, 'R', r->name, what), a, b, dig(r, ohms));
}

static void refuse(const Row *r, const char *why) { leave(r->d, "%s, %s", r->name, why); }

static void source_formula(const Row *r, const char *name, const char *a, const char *b, bool amps, const char *text) {
    deck_put(r->d, "%s %s %s %s %s\n", name, a, b, amps ? "AMPS=" : "VOLTS=", text);
}

static void resistor_line(const Row *r) {
    double v, tc1 = 0, tc2 = 0, celsius = r->d->celsius;
    const char *a = at_net(r, 1), *b = at_net(r, 2), *text = r->w[3];
    int next = 4;
    Card c;
    if (r->n > 5 && same(text, "R") && !strcmp(r->w[4], "=")) text = r->w[5], next = 6;
    if (r->n > 4 && find_model(r->e, text, &c)) {           /* a resistor with a model card */
        if (!num(r, 4, &v)) { refuse(r, "a resistor drawn on a chip"); return; }
        v *= of(r->d, &c, "R", 1);
        tc1 = of(r->d, &c, "TC1", 0);
        tc2 = of(r->d, &c, "TC2", 0);
        celsius = of(r->d, &c, "T_ABS", celsius);
        tell(r->d, &c);
        next = 5;
    } else if (!worth(r->d, r->e, text, &v)) {
        const char *f = formula(r->d, r->e, text, r->name);
        if (!f) return;
        source_formula(r, r->name, a, b, true, deck_text(r->d, "V(%s,%s)/(%s)", a, b, f));
        return;
    }
    for (int k = next; k + 2 < r->n; k++)
        if (same(r->w[k], "TC") && !strcmp(r->w[k + 1], "=")) {
            num(r, k + 2, &tc1);
            if (k + 3 < r->n && !(k + 4 < r->n && !strcmp(r->w[k + 4], "="))) num(r, k + 3, &tc2);
        }
    pair(r, next, "TC1", &tc1);
    pair(r, next, "TC2", &tc2);
    double many = 1, warm = celsius - r->d->nominal;
    pair(r, next, "M", &many);
    v *= (1 + tc1 * warm + tc2 * warm * warm) / many;
    if (v == 0) { leave(r->d, "%s is 0 ohms and became 1 milliohm", r->name); v = 1e-3; }
    if (v < 0) source_formula(r, r->name, a, b, true, deck_text(r->d, "V(%s,%s)/(%s)", a, b, dig(r, v)));
    else deck_put(r->d, "%s %s %s %s\n", r->name, a, b, dig(r, v));
}

/* The line of the winding with this name in the same block */
static bool winding(const Row *r, const char *name, Row *out, const char **w) {
    for (const Line *l = r->e->def->first; l; l = l->next) {
        size_t n = strlen(name);
        if (_strnicmp(l->text, name, n) || !isspace((unsigned char)l->text[n])) continue;
        *out = *r;
        out->raw = l->text;
        out->w = w;
        out->n = words(r->d, l->text, w, 32);
        out->name = part(r->d, r->e, name);
        return out->n >= 4;
    }
    return false;
}

/* Windings with nothing leaking between them, k=1, are one winding with ideal transformers on it. */
static bool tight(const Row *r, const char *text, const char **w, int *n) {
    double k;
    *n = words(r->d, text, w, 32);
    return *n >= 4 && worth(r->d, r->e, w[*n - 1], &k) && fabs(k) == 1;
}

static void storage_line(const Row *r) {
    Deck *d = r->d;
    bool cap = r->name[0] == 'C' || r->name[0] == 'c';
    const char *a = at_net(r, 1), *b = at_net(r, 2);
    double v, start, series = 0, self = 0, across = 0, beside = 0, many = 1;
    int from = 3;
    if (r->n > 5 && same(r->w[3], cap ? "C" : "L") && !strcmp(r->w[4], "=")) from = 5;
    Card c;
    if (r->n > 4 && find_model(r->e, r->w[3], &c)) {
        if (!num(r, 4, &v)) { refuse(r, "whose size is that of a chip"); return; }
        double off = d->celsius - of(d, &c, "TNOM", d->nominal);
        v *= of(d, &c, cap ? "C" : "L", 1) * (1 + off * (of(d, &c, "TC1", 0) + off * of(d, &c, "TC2", 0)));
        tell(d, &c);
        from = 4;
    } else if (!num(r, from, &v)) {
        refuse(r, cap ? "a capacitor given as a formula" : "an inductor given as a formula");
        return;
    }
    pair(r, from, "RSER", &series);
    pair(r, from, "LSER", &self);
    pair(r, from, "RPAR", &across);
    pair(r, from, "CPAR", &beside);
    pair(r, from, "M", &many);
    bool ic = pair(r, from, "IC", &start);
    if (cap) {
        char extra[200] = "";
        size_t n = 0;
        if (ic) n += (size_t)snprintf(extra + n, sizeof extra - n, " IC %s", dig(r, start));
        if (series > 0) n += (size_t)snprintf(extra + n, sizeof extra - n, " RSER %s", dig(r, series / many));
        if (self > 0) n += (size_t)snprintf(extra + n, sizeof extra - n, " LSER %s", dig(r, self / many));
        if (across > 0) n += (size_t)snprintf(extra + n, sizeof extra - n, " RPAR %s", dig(r, across / many));
        if (!(v * many > 0)) { if (v) refuse(r, "whose value is negative"); return; }
        deck_put(d, "%s %s %s %s%s\n", r->name, a, b, dig(r, v * many), extra);
        if (beside > 0) deck_put(d, "%s %s %s %s\n", own_part(d, 'C', r->name, "par"), a, b, dig(r, beside * many));
        return;
    }
    if (ic && start != 0) leave(d, "%s's starting current", r->name);
    if (!(v > 0)) { refuse(r, "whose value is not above zero"); return; }
    const char *inner = b;
    if (series > 0) {
        inner = own_net(d, r->name, "r");
        resistor(r, "ser", inner, b, series / many);
    }
    if (across > 0) resistor(r, "par", a, b, across / many);
    if (beside > 0) deck_put(d, "%s %s %s %s\n", own_part(d, 'C', r->name, "par"), a, b, dig(r, beside * many));
    /* The windings after the first of a tight set are drawn as transformers at the K line. */
    for (const Line *l = r->e->def->first; l; l = l->next) {
        const char *w[32];
        int n;
        if ((l->text[0] != 'K' && l->text[0] != 'k') || !tight(r, l->text, w, &n)) continue;
        for (int k = 2; k < n - 1; k++) if (same(w[k], r->w[0])) return;
    }
    deck_put(d, "%s %s %s %s\n", r->name, a, inner, dig(r, v / many));
}

static void coupling_line(const Row *r) {
    const char *w[32], *w1[32], *w2[32];
    int n;
    double k, l1, l2, series;
    if (!tight(r, r->raw, w, &n)) {
        if (n != 4 || !num(r, 3, &k)) { refuse(r, "loose coupling of more than two windings"); return; }
        deck_put(r->d, "%s %s %s %s\n", r->name, part(r->d, r->e, w[1]), part(r->d, r->e, w[2]), dig(r, k));
        return;
    }
    worth(r->d, r->e, w[n - 1], &k);
    Row first, other;
    if (!winding(r, w[1], &first, w1) || !num(&first, 3, &l1) || !(l1 > 0)) { refuse(r, "a winding is missing"); return; }
    for (int j = 2; j < n - 1; j++) {
        if (!winding(r, w[j], &other, w2) || !num(&other, 3, &l2) || !(l2 > 0)) { refuse(r, "a winding is missing"); return; }
        const char *a = at_net(&first, 1), *b = at_net(&first, 2), *p = at_net(&other, 1), *s = at_net(&other, 2);
        if (pair(&first, 4, "RSER", &series) && series > 0) b = own_net(r->d, first.name, "r");
        if (pair(&other, 4, "RSER", &series) && series > 0) s = own_net(r->d, other.name, "r");
        deck_put(r->d, "%s %s %s %s %s TRANSFORMER %s\n", fit(r->d, deck_text(r->d, "X%s", other.name), MAX_LABEL_LEN, "X"),
                 a, b, k > 0 ? p : s, k > 0 ? s : p, dig(r, sqrt(l2 / l1)));
    }
}

/* A waveform as a formula of time, for the ones no part has */
static const char *wave_formula(const Row *r, const char *wave, const double *v, int n, double span) {
    Deck *d = r->d;
    double x[7] = {0};
    for (int k = 0; k < n && k < 7; k++) x[k] = v[k];
    if (same(wave, "SIN")) {
        double f = n > 2 && x[2] > 0 ? x[2] : 1 / span;
        const char *in = x[3] != 0 ? deck_text(d, "(time-%s)", dig(r, x[3])) : "time";
        const char *phase = x[5] != 0 ? deck_text(d, "%+.17g*pi/180", x[5]) : "";
        const char *fade = x[4] != 0 ? deck_text(d, "*exp(-%s*%s)", in, dig(r, x[4])) : "";
        const char *run = deck_text(d, "sin(2*pi*%s*%s%s)%s", dig(r, f), in, phase, fade);
        double still = sin(x[5] * M_PI / 180);
        if (n > 6 && x[6] > 0)
            run = deck_text(d, "if(time<%s,%s,%s)", dig(r, x[3] + x[6] / f), run, dig(r, still));
        if (x[3] > 0) run = deck_text(d, "if(time<%s,%s,%s)", dig(r, x[3]), dig(r, still), run);
        return deck_text(d, "%s%+.17g*%s", dig(r, x[0]), x[1], run);
    }
    if (same(wave, "EXP") && n >= 2) {
        double t1 = n > 2 ? x[2] : 0, tau1 = n > 3 && x[3] > 0 ? x[3] : d->step, t2 = n > 4 ? x[4] : t1 + d->step,
               tau2 = n > 5 && x[5] > 0 ? x[5] : d->step;
        if (!(tau1 > 0) || !(tau2 > 0)) return NULL;
        return deck_text(d, "%s+(%s)*(if(time<%s,0,1-exp(-(time-%s)/%s))-if(time<%s,0,1-exp(-(time-%s)/%s)))",
                         dig(r, x[0]), dig(r, x[1] - x[0]), dig(r, t1), dig(r, t1), dig(r, tau1), dig(r, t2), dig(r, t2),
                         dig(r, tau2));
    }
    if (same(wave, "SFFM") && n >= 2)
        return deck_text(d, "%s+(%s)*sin(2*pi*%s*time+(%s)*sin(2*pi*%s*time))", dig(r, x[0]), dig(r, x[1]),
                         dig(r, n > 2 && x[2] > 0 ? x[2] : 1 / span), dig(r, x[3]), dig(r, n > 4 && x[4] > 0 ? x[4] : 1 / span));
    return NULL;
}

/* The points of a PWL from word k on, into v[]. "+1u" is a time after the last one, and the times between REPEAT
   and ENDREPEAT count from where that begins. *from is where the part that repeats for ever starts, or -1.
   Returns the word after it, or -1 if it cannot be read. */
static int corner_points(const Row *r, int k, double *v, int *count, double *from) {
    double unit = 1, size = 1, begins = 0, last = 0, turns = 0;
    int n = 0, loop = -1;
    *from = -1;
    for (; k < r->n; k++) {
        const char *s = r->w[k];
        double t, y;
        if (k + 2 < r->n && !strcmp(r->w[k + 1], "=")) {
            if (same(s, "TIME_SCALE_FACTOR")) { if (!num(r, k + 2, &unit)) return -1; }
            else if (same(s, "VALUE_SCALE_FACTOR")) { if (!num(r, k + 2, &size)) return -1; }
            else break;
            k += 2;
        } else if (same(s, "REPEAT")) {
            if (loop >= 0 || *from >= 0 || k + 1 >= r->n) return -1;
            if (same(r->w[++k], "FOREVER")) turns = 0;
            else if (!same(r->w[k], "FOR") || !num(r, ++k, &turns) || !(turns >= 1)) return -1;
            loop = n;
            begins = last;
        } else if (same(s, "ENDREPEAT")) {
            if (loop < 0 || n == loop || !(last > begins)) return -1;
            int points = n - loop;
            double period = last - begins;
            if (turns == 0) *from = begins;
            for (int j = 1; j < (int)turns; j++) {
                if (n + points > DECK_TOKENS) return -1;
                for (int i = 0; i < points; i += 2, n += 2) {
                    v[n] = v[loop + i] + j * period;
                    v[n + 1] = v[loop + i + 1];
                }
            }
            last = v[n - 2];
            begins = 0;
            loop = -1;
        } else if (num(r, k, &t) && num(r, k + 1, &y)) {
            t = t * unit + (*s == '+' ? last : begins);
            y *= size;
            k++;
            last = t;
            if (n && v[n - 2] == t && v[n - 1] == y) continue;
            if (n + 2 > DECK_TOKENS || *from >= 0) return -1;
            v[n++] = t;
            v[n++] = y;
        } else break;
    }
    *count = n;
    return loop >= 0 ? -1 : k;
}

/* Corner points. A drawn source holds 32, so a longer list becomes several sources that add up. */
static void corners_line(const Row *r, const char *a, const char *b, bool amps, const double *v, int n, double from_again) {
    enum { HOLD = 32 };
    Deck *d = r->d;
    double base = 0;
    if (from_again >= 0) {
        if (n > 2 * HOLD) { refuse(r, "a repeating waveform of more than 32 points"); return; }
        const char *at = amps ? own_net(d, r->name, "wave") : a;
        deck_put(d, "%s %s %s PWL", amps ? own_part(d, 'V', r->name, "wave") : r->name, at, amps ? "0" : b);
        for (int k = 0; k < n; k++) deck_put(d, " %s", dig(r, v[k]));
        deck_put(d, " REPEAT %s\n", dig(r, from_again));
        if (amps) source_formula(r, r->name, a, b, true, deck_text(d, "V(%s)", at));
        return;
    }
    for (int from = 0, k = 0; from < n / 2; k++) {
        int to = from + HOLD < n / 2 ? from + HOLD : n / 2;
        bool last = to == n / 2;
        const char *name = k ? own_part(d, amps ? 'I' : 'V', r->name, deck_text(d, "%d", k + 1)) : r->name;
        const char *end = amps || last ? b : own_net(d, r->name, deck_text(d, "%d", k + 1));
        size_t room = 64 * (size_t)HOLD;
        Writer w = {deck_new(d, room), 0, room};
        if (!w.text) return;
        for (int j = from; j < to; j++) {
            write_word(&w, amps ? "," : " ");
            write_word(&w, dig(r, v[2 * j]));
            write_word(&w, amps ? "," : " ");
            write_word(&w, dig(r, v[2 * j + 1] - base));
        }
        if (amps) {
            if (w.size + 12 >= FORMULA_TEXT) { refuse(r, "a current with too many corner points"); return; }
            source_formula(r, name, a, b, true, deck_text(d, "table(time%s)", w.text));
        } else deck_put(d, "%s %s %s PWL%s\n", name, a, end, w.text);
        if (last) break;
        a = amps ? a : end;
        base = v[2 * to - 1];
        from = to - 1;
    }
}

/* The size of a current for an AC analysis, in a source that is off otherwise */
static void beside_ac(const Row *r, const char *a, const char *b, double size) {
    deck_put(r->d, "%s %s %s SIN 0 0 1000 AC %s\n", own_part(r->d, 'I', r->name, "ac"), a, b, dig(r, size));
}

static void source_line(const Row *r) {
    static const char *waves[] = {"SIN", "SINE", "PULSE", "PWL", "EXP", "SFFM"};
    static double v[DECK_TOKENS];
    Deck *d = r->d;
    bool amps = r->name[0] == 'I' || r->name[0] == 'i';
    const char *a = at_net(r, 1), *b = at_net(r, 2), *wave = NULL;
    double dc = 0, ac = 0, phase = 0, series = 0, beside = 0, again = -1;
    bool has_ac = false;
    int n = 0;
    for (int k = 3; k < r->n; k++) {
        const char *s = r->w[k];
        bool is_wave = false;
        for (size_t j = 0; j < sizeof waves / sizeof *waves; j++) is_wave = is_wave || same(s, waves[j]);
        if (k + 1 < r->n && !strcmp(r->w[k + 1], "=")) {
            if (same(s, "RSER")) num(r, k + 2, &series);
            else if (same(s, "CPAR")) num(r, k + 2, &beside);
            else if (same(s, "DC")) num(r, k + 2, &dc);
            else if (same(s, "AC")) has_ac = num(r, k + 2, &ac);
            else leave(d, "%s of %s", s, r->name);
            k += 2;
        } else if (same(s, "DC")) { if (num(r, k + 1, &dc)) k++; }
        else if (same(s, "AC")) {
            has_ac = true;
            ac = 1;
            if (num(r, k + 1, &ac)) k++;
            if (num(r, k + 1, &phase)) k++;
        } else if (is_wave) {
            wave = same(s, "SINE") ? "SIN" : s;
            if (same(wave, "PWL")) {
                k = corner_points(r, k + 1, v, &n, &again) - 1;
                if (k < 0) { refuse(r, "whose waveform could not be read"); return; }
            } else while (k + 1 < r->n && !(k + 2 < r->n && !strcmp(r->w[k + 2], "=")) && num(r, k + 1, &v[n])) k++, n++;
        } else if (same(s, "TRI")) {            /* this program's own */
            deck_put(d, "%s %s %s", r->name, a, b);
            for (int j = 3; j < r->n; j++) deck_put(d, " %s", r->w[j]);
            deck_put(d, "\n");
            return;
        } else if (!num(r, k, &dc)) {
            const char *f = strpbrk(s, "({[+-*/") ? formula(d, r->e, s, r->name) : NULL;
            if (f) { source_formula(r, r->name, a, b, amps, f); return; }
            leave(d, "%s of %s", s, r->name);
        }
    }
    if (phase != 0) leave(d, "the AC phase of %s", r->name);
    if (series > 0 && !amps) {
        const char *inner = own_net(d, r->name, "r");
        resistor(r, "ser", inner, a, series);
        a = inner;
    }
    if (beside > 0) deck_put(d, "%s %s %s %s\n", own_part(d, 'C', r->name, "par"), a, b, dig(r, beside));
    double span = d->span > 0 ? d->span : 1e-3;
    const char *magnitude = has_ac ? deck_text(d, " AC %s", dig(r, ac)) : "";
    if (!wave) {
        /* The size for an AC analysis is not a sine in the time domain. */
        if (has_ac) deck_put(d, "%s %s %s SIN %s 0 1000%s\n", r->name, a, b, dig(r, dc), magnitude);
        else deck_put(d, "%s %s %s DC %s\n", r->name, a, b, dig(r, dc));
        return;
    }
    if (same(wave, "PULSE") && n >= 2) {
        double edge = d->step > 0 ? d->step : 1e-9, on = n > 5 && v[5] > 0 ? v[5] : 1e6;
        double x[7] = {v[0], v[1], n > 2 ? v[2] : 0, n > 3 && v[3] > 0 ? v[3] : edge, n > 4 && v[4] > 0 ? v[4] : edge, on,
                       n > 6 && v[6] > 0 ? v[6] : 1e6 + on};
        if (n > 7 && v[7] > 0) leave(d, "the number of pulses of %s", r->name);
        if (amps && has_ac) beside_ac(r, a, b, ac);
        deck_put(d, "%s %s %s PULSE", r->name, a, b);
        for (int k = 0; k < 7; k++) deck_put(d, " %s", dig(r, x[k]));
        deck_put(d, "%s\n", amps ? "" : magnitude);
        return;
    }
    if (same(wave, "SIN") && n >= 2 && !(n > 3 && v[3]) && !(n > 4 && v[4]) && !(n > 5 && v[5]) && !(n > 6 && v[6])) {
        deck_put(d, "%s %s %s SIN %s %s %s%s\n", r->name, a, b, dig(r, v[0]), dig(r, v[1]),
                 dig(r, n > 2 && v[2] > 0 ? v[2] : 1 / span), magnitude);
        return;
    }
    if (has_ac) {
        /* The part that draws this waveform has no size for an AC analysis. One that does nothing else has. */
        const char *inner = amps ? a : own_net(d, r->name, "ac");
        if (amps) beside_ac(r, a, b, ac);
        else deck_put(d, "%s %s %s SIN 0 0 1000%s\n", own_part(d, 'V', r->name, "ac"), a, inner, magnitude);
        a = inner;
    }
    if (same(wave, "PWL") && n >= 2) { corners_line(r, a, b, amps, v, n, again); return; }
    const char *f = wave_formula(r, wave, v, n, span);
    if (f) source_formula(r, r->name, a, b, amps, f);
    else refuse(r, "whose waveform could not be read");
}

/* POLY: c0 + c1 x1 + c2 x2 + ... + c x1 x1 + c x1 x2 + ..., the terms of each degree in order */
static const char *polynomial(const Row *r, char **x, int inputs, int from) {
    size_t room = 4 * FORMULA_TEXT;
    Writer w = {deck_new(r->d, room), 0, room, r->d};
    if (!w.text) return NULL;
    int count = 0, pick[8] = {0}, degree = 0;
    for (int k = from; k < r->n && !(k + 1 < r->n && !strcmp(r->w[k + 1], "=")); k++) count++;
    write_word(&w, "0");
    for (int k = 0; k < count; k++) {
        double c;
        if (!num(r, from + k, &c)) return NULL;
        if (count == 1 && inputs == 1) degree = 1;          /* a single number is the gain, not the constant */
        if (c != 0) {
            write_word(&w, deck_text(r->d, "%+.17g", c));
            for (int j = 0; j < degree; j++) { write_text(&w, "*", 1); write_word(&w, x[pick[j]]); }
        }
        /* the next term */
        int j = degree - 1;
        while (j >= 0 && pick[j] == inputs - 1) j--;
        if (j < 0) {
            if (++degree > 8) return NULL;
            for (j = 0; j < degree; j++) pick[j] = 0;
        } else for (int up = ++pick[j]; ++j < degree; ) pick[j] = up;
    }
    return in_pieces(r->d, w.text, r->name);
}

/* A net that shows what `x`, which a source drives, was `delay` seconds ago */
static const char *later(const Row *r, const char *x, const char *what, double delay) {
    const char *late = own_net(r->d, r->name, what);
    deck_put(r->d, "%s %s %s 1k %s\n", own_part(r->d, 'T', r->name, what), x, late, dig(r, delay));
    resistor(r, what, late, "0", 1e3);
    return late;
}

/* ---- a source given by its transfer function ------------------------------------------------ */

/* y = H(s) x as parts, so that it follows the same rules and the same error control as the rest of the circuit.
   Every state is the voltage of a capacitor that a sum of voltages charges. With time counted in units of 1/w,
   where w is about the fastest rate in H, all of them are about as large as y:
       z1' = w (z2 - a1 q + b1 x),  z2' = w (z3 - a2 q + b2 x)  ...  zn' = w (b_n x - a_n q),   q = z1 + b0 x
   Each delay is a line that x drives. If there is one more power of s above than below, that part of y is the
   current of a capacitor: y = q + e x'. */
#define STATE_SIEMENS 1e-3
static void transfer_source(const Row *r, const char *a, const char *b, bool amps, const char *input, const char *text) {
    Deck *d = r->d;
    size_t room = strlen(text) * 4 + 8 * FORMULA_TEXT;
    Writer w = {deck_new(d, room), 0, room, d};
    if (!w.text) return;
    rewrite(d, r->e, text, &w, NULL, NULL, 0);
    Transfer t;
    char why[80];
    if (!transfer_parse(w.text, &t, why, sizeof why)) { refuse(r, deck_text(d, "whose transfer function %s", why)); return; }
    const char *in = formula(d, r->e, input, r->name);
    if (!in) return;

    const char *x[TRANSFER_PATHS], *first = own_net(d, r->name, "in");
    source_formula(r, own_part(d, 'B', r->name, "in"), first, "0", false, in);
    for (int k = 0; k < t.paths; k++) {
        x[k] = t.path[k].delay > 0 ? later(r, first, deck_text(d, "late%d", k + 1), t.path[k].delay) : first;
    }

    int n = t.order;
    double fast = 0;
    for (int i = 0; i < n; i++) fast = fmax(fast, pow(fabs(t.under[i]), 1. / (n - i)));
    for (int k = 0; k < t.paths && !(fast > 0) && n; k++) fast = fmax(fast, pow(fabs(t.path[k].over[0]), 1. / n));
    if (!(fast > 0)) fast = 1;

    const char *y = n ? deck_text(d, "V(%s)", own_net(d, r->name, "z1")) : "0";
    double rise[TRANSFER_PATHS], direct[TRANSFER_PATHS];
    for (int k = 0; k < t.paths; k++) {
        double *over = t.path[k].over;
        rise[k] = over[n + 1];
        for (int i = n; i > 0; i--) over[i] -= rise[k] * t.under[i - 1];
        direct[k] = over[n];
        if (direct[k] != 0) y = deck_text(d, "%s+(%s)*V(%s)", y, dig(r, direct[k]), x[k]);
        if (rise[k] == 0) continue;
        const char *what = deck_text(d, "rise%d", k + 1), *far = own_net(d, r->name, what), *seen = own_part(d, 'V', r->name, what);
        deck_put(d, "%s %s %s 0\n", seen, x[k], far);
        deck_put(d, "%s %s 0 %s\n", own_part(d, 'C', r->name, what), far, dig(r, fabs(rise[k])));
        y = deck_text(d, "%s%sI(%s)", y, rise[k] > 0 ? "+" : "-", seen);
    }
    for (int j = 1; j <= n; j++) {
        const char *state = own_net(d, r->name, deck_text(d, "z%d", j)), *sum = "0";
        double unit = pow(fast, j), back = t.under[n - j] / unit;
        if (j < n) sum = deck_text(d, "V(%s)", own_net(d, r->name, deck_text(d, "z%d", j + 1)));
        if (back != 0) sum = deck_text(d, "%s-(%s)*V(%s)", sum, dig(r, back), own_net(d, r->name, "z1"));
        for (int k = 0; k < t.paths; k++) {
            double gain = t.path[k].over[n - j] / unit - back * direct[k];
            if (gain != 0) sum = deck_text(d, "%s+(%s)*V(%s)", sum, dig(r, gain), x[k]);
        }
        if (strlen(sum) + 16 >= FORMULA_TEXT) { refuse(r, "whose transfer function is too long"); return; }
        const char *what = deck_text(d, "z%d", j);
        source_formula(r, own_part(d, 'B', r->name, what), "0", state, true, deck_text(d, "%s*(%s)", dig(r, STATE_SIEMENS), sum));
        deck_put(d, "%s %s 0 %s\n", own_part(d, 'C', r->name, what), state, dig(r, STATE_SIEMENS / fast));
    }
    source_formula(r, r->name, a, b, amps, y);
}

/* What follows LAPLACE: {input} = {H(s)}, with or without the = and the braces */
static bool transfer_pair(const Row *r, const char **input, const char **text) {
    const char *s = r->raw;
    for (; *s; s++) if (!_strnicmp(s, "laplace", 7) && s > r->raw && isspace((unsigned char)s[-1])) break;
    if (!*s) return false;
    s += 7;
    s += strspn(s, " \t=");
    const char *from = s;
    int level = 0;
    for (; *s; s++) {
        level += (*s == '{' || *s == '(') - (*s == '}' || *s == ')');
        if (!level && (*s == '=' || (s > from && s[-1] == '}' && isspace((unsigned char)*s)))) break;
        if (!level && *s == '}') { s++; break; }
    }
    *input = deck_copy(r->d, from, (size_t)(s - from));
    s += strspn(s, " \t=");
    *text = s;
    return **input && *s;
}

/* E and G read voltages, F and H currents. E and H give a voltage, G and F a current. */
static void controlled_line(const Row *r) {
    Deck *d = r->d;
    char kind = (char)toupper((unsigned char)r->name[0]);
    bool volts_in = kind == 'E' || kind == 'G', amps = kind == 'G' || kind == 'F';
    const char *a = at_net(r, 1), *b = at_net(r, 2), *f = NULL;
    double gain;
    int each = volts_in ? 2 : 1;
    const char *input, *ratio;
    if (r->n > 4 && same(r->w[3], "LAPLACE")) {
        if (transfer_pair(r, &input, &ratio)) transfer_source(r, a, b, amps, input, ratio);
        else refuse(r, "whose transfer function could not be read");
        return;
    }
    if (volts_in && r->n > 7 && same(r->w[5], "LAPLACE") && !strcmp(r->w[6], "=")) {       /* E1 a b c d Laplace=H(s) */
        Param *list = NULL, *last = NULL;
        read_params(d, first_pair(r->raw), &list, &last, NULL);
        transfer_source(r, a, b, amps, deck_text(d, "V(%s,%s)", r->w[3], r->w[4]), list->text);
        return;                 /* window=, nfft= and mtol= steer a method that is not used here */
    }
    if (r->n > 4 && (same(r->w[3], "VALUE") || same(r->w[3], "VOL") || same(r->w[3], "CUR"))) {
        Param *list = NULL, *last = NULL;
        read_params(d, first_pair(r->raw), &list, &last, NULL);
        f = formula(d, r->e, r->w[4][0] == '=' && list ? list->text : r->w[4], r->name);
    } else if (r->n > 6 && same(r->w[3], "TABLE")) {
        int k = !strcmp(r->w[4], "=") ? 5 : 4;
        const char *in = formula(d, r->e, r->w[k++], r->name);
        if (!in) return;
        if (k < r->n && !strcmp(r->w[k], "=")) k++;
        /* One formula has room for a few dozen points. A longer table becomes several that each add their own
           stretch of the curve, voltages in series and currents side by side. */
        double x, y, x0 = 0, y0 = 0;
        const char *from = a, *name = r->name;
        for (int piece = 1; num(r, k, &x) && num(r, k + 1, &y); piece++) {
            Writer w = {deck_new(d, FORMULA_TEXT), 0, FORMULA_TEXT};
            if (!w.text) return;
            write_word(&w, "table(");
            write_word(&w, in);
            if (piece > 1) write_word(&w, deck_text(d, ",%s,0", dig(r, x0)));
            bool more = false;
            for (; num(r, k, &x) && num(r, k + 1, &y); k += 2) {
                const char *point = deck_text(d, ",%s,%s", dig(r, x), dig(r, y - y0));
                more = w.size + strlen(point) + 2 > FORMULA_TEXT;
                if (more) break;
                write_word(&w, point);
                x0 = x;
            }
            if (more && w.size < strlen(in) + 32) break;        /* no room for even one */
            if (more) y0 = (num(r, k - 1, &y), y);
            write_text(&w, ")", 1);
            const char *to = more && !amps ? own_net(d, r->name, deck_text(d, "t%d", piece)) : b;
            source_formula(r, name, from, to, amps, w.text);
            if (!more) return;
            if (!amps) from = to;
            name = own_part(d, 'B', r->name, deck_text(d, "t%d", piece + 1));
        }
    } else if (r->n > 5 && same(r->w[3], "POLY") && num(r, 4, &gain) && gain >= 1 && gain <= 20 &&
               r->n > 5 + each * (int)gain) {
        char *x[20];
        int inputs = (int)gain, k = 5;
        for (int j = 0; j < inputs; j++, k += each)
            x[j] = volts_in ? deck_text(d, "V(%s,%s)", at_net(r, k), at_net(r, k + 1))
                            : deck_text(d, "I(%s)", part(d, r->e, r->w[k]));
        f = polynomial(r, x, inputs, k);
    } else if (r->n > 3 + each && num(r, 3 + each, &gain)) {
        if (kind == 'G') {
            double many = 1;
            pair(r, 5, "M", &many);
            deck_put(d, "%s %s %s %s %s %s\n", r->name, a, b, at_net(r, 3), at_net(r, 4), dig(r, gain * many));
            return;
        }
        f = volts_in ? deck_text(d, "%s*V(%s,%s)", dig(r, gain), at_net(r, 3), at_net(r, 4))
                     : deck_text(d, "%s*I(%s)", dig(r, gain), part(d, r->e, r->w[3]));
    }
    if (!f) { refuse(r, same(r->w[3], "FREQ") ? "a source given by a table of its frequency response"
                                              : "whose value could not be read"); return; }
    source_formula(r, r->name, a, b, amps, f);
}

static void formula_line(const Row *r) {
    Param *list = NULL, *last = NULL;
    read_params(r->d, first_pair(r->raw), &list, &last, NULL);
    const char *a = at_net(r, 1), *b = at_net(r, 2);
    bool done = false;
    const Param *ratio = given(list, "LAPLACE");
    for (Param *p = list; p; p = p->next) {
        bool amps = same(p->name, "I"), ohms = same(p->name, "R");
        if (ratio && !done && (amps || same(p->name, "V"))) {
            transfer_source(r, a, b, amps, p->text, ratio->text);
            return;
        }
        if (!done && (amps || ohms || same(p->name, "V"))) {
            const char *f = formula(r->d, r->e, p->text, r->name);
            if (!f) return;
            if (ohms) f = deck_text(r->d, "V(%s,%s)/(%s)", a, b, f);
            source_formula(r, r->name, a, b, amps || ohms, f);
            done = true;
        } else leave(r->d, "%s of %s", p->name, r->name);
    }
    if (!done) refuse(r, "whose formula could not be read");
}

static void switch_line(const Row *r) {
    Deck *d = r->d;
    bool by_current = toupper((unsigned char)r->name[0]) == 'W';
    int at = by_current ? 4 : 5;
    Card c;
    if (r->n <= at || !find_model(r->e, r->w[at], &c)) { refuse(r, "a switch with no model"); return; }
    const char *a = at_net(r, 1), *b = at_net(r, 2), *seen;
    seen = by_current ? deck_text(d, "I(%s)", part(d, r->e, r->w[3]))
                      : deck_text(d, "V(%s,%s)", at_net(r, 3), at_net(r, 4));
    double on = of(d, &c, "RON", 1), off = of(d, &c, "ROFF", 1e6), up, down;
    bool ramp = given(c.m->params, by_current ? "ION" : "VON") || same(c.m->type, "VSWITCH") || same(c.m->type, "ISWITCH");
    if (given(c.m->params, by_current ? "IT" : "VT") && !given(c.m->params, by_current ? "ION" : "VON")) ramp = false;
    if (ramp) {
        up = of(d, &c, by_current ? "ION" : "VON", by_current ? 1e-3 : 1);
        down = of(d, &c, by_current ? "IOFF" : "VOFF", 0);
    } else {
        double middle = of(d, &c, by_current ? "IT" : "VT", 0), half = of(d, &c, by_current ? "IH" : "VH", 0);
        ramp = half < 0;
        up = middle + fabs(half);
        down = middle - fabs(half);
    }
    double wait = of(d, &c, "TD", 0);
    tell(d, &c);
    if (!(on > 0) || !(off > 0)) { refuse(r, "whose resistance is not above zero"); return; }
    if (wait > 0) {             /* it acts on what the control was a while ago */
        const char *now = own_net(d, r->name, "now");
        source_formula(r, own_part(d, 'B', r->name, "now"), now, "0", false, seen);
        seen = deck_text(d, "V(%s)", later(r, now, "late", wait));
    }
    if (ramp && up != down) {
        /* Between the two levels the resistance goes from one value to the other along a smooth curve. */
        const char *x = deck_text(d, "limit((%s-(%s))/(%s),-0.5,0.5)", seen, dig(r, (up + down) / 2), dig(r, up - down));
        source_formula(r, r->name, a, b, true,
                       deck_text(d, "V(%s,%s)*exp(-(%s)-(%s)*%s*(1.5-2*%s^2))", a, b, dig(r, .5 * log(on * off)),
                                 dig(r, log(on / off)), x, x));
        return;
    }
    const char *control = by_current ? "" : at_net(r, 3);
    double shift = down > 0 ? 0 : 1 - down;
    if (by_current || !ground(at_net(r, 4)) || shift != 0 || wait > 0) {
        control = own_net(d, r->name, "c");
        source_formula(r, own_part(d, 'B', r->name, "ctl"), control, "0", false, deck_text(d, "%s+%s", seen, dig(r, shift)));
    }
    deck_put(d, "%s %s %s %s ANALOG_SWITCH VON %s VOFF %s RON %s ROFF %s\n",
             fit(d, deck_text(d, "X%s", r->name), MAX_LABEL_LEN, "X"), a, b, control, dig(r, up + shift), dig(r, down + shift),
             dig(r, on), dig(r, off));
}

/* The junction diode of a model card, `size` times as big */
/* What a value is multiplied by at the temperature of the file: 1 + t1 dT + t2 dT^2 */
static double warm(Deck *d, const Card *c, const char *t1, const char *t2) {
    double off = d->celsius - of(d, c, "TNOM", d->nominal);
    return 1 + off * (of(d, c, t1, 0) + (t2 ? off * of(d, c, t2, 0) : 0));
}

static void diode(const Row *r, const char *name, const char *a, const char *k, const Card *c, double size) {
    Deck *d = r->d;
    double bv = of(d, c, "BV", INFINITY), ikf = of(d, c, "IKF", INFINITY);
    if (!isfinite(ikf)) ikf = of(d, c, "IK", INFINITY);
    ikf *= warm(d, c, "TIKF", NULL);
    deck_put(d, "%s %s %s DIODE IS %s N %s CJO %s VJ %s M %s TT %s EG %s XTI %s TNOM %s", name, a, k,
             dig(r, fmax(1e-300, size * of(d, c, "IS", 1e-14))), dig(r, of(d, c, "N", 1)),
             dig(r, size * of(d, c, given(c->m->params, "CJ0") ? "CJ0" : "CJO", 0)),
             dig(r, of(d, c, given(c->m->params, "PB") ? "PB" : "VJ", 1)), dig(r, fmin(.99, of(d, c, "M", .5))),
             dig(r, of(d, c, "TT", 0)), dig(r, of(d, c, "EG", 1.11)), dig(r, fmax(1e-9, of(d, c, "XTI", 3))),
             dig(r, of(d, c, "TNOM", d->nominal)));
    if (!isfinite(bv)) of(d, c, "IBV", 0);
    if (isfinite(bv) && bv > 0)
        deck_put(d, " BV %s IBV %s NBV %s", dig(r, bv), dig(r, size * of(d, c, "IBV", 1e-10)), dig(r, of(d, c, "NBV", 1)));
    double soft = of(d, c, "IBVL", 0), slope = of(d, c, "NBVL", 1), t1 = of(d, c, "TBV1", 0), t2 = of(d, c, "TBV2", 0);
    if (isfinite(bv) && bv > 0 && soft > 0) deck_put(d, " IBVL %s NBVL %s", dig(r, size * soft), dig(r, slope));
    if (isfinite(bv) && bv > 0 && (t1 != 0 || t2 != 0)) deck_put(d, " TBV1 %s TBV2 %s", dig(r, t1), dig(r, t2));
    if (isfinite(ikf) && ikf > 0) deck_put(d, " IKF %s", dig(r, size * ikf));
    double isr = of(d, c, "ISR", 0);
    if (isr > 0) deck_put(d, " ISR %s NR %s", dig(r, size * isr), dig(r, of(d, c, "NR", 2)));
    deck_put(d, "%s\n", held_at(r, c));
}

/* A straight line that starts at u = 0, or bends into it over `soft` volts */
static const char *corner(const Row *r, const char *u, double soft, double ohms) {
    if (!(soft > 0)) return deck_text(r->d, "max(0,%s)/%s", u, dig(r, ohms));
    return deck_text(r->d, "(min(max(0,%s),%s)**2/%s+max(0,%s-%s))/%s", u, dig(r, soft), dig(r, 2 * soft), u, dig(r, soft),
                     dig(r, ohms));
}

static double times(const Row *r, int k) {
    double area = 1, many = 1, v;
    if (num(r, k, &v)) area = v;
    pair(r, k, "AREA", &area);
    pair(r, k, "M", &many);
    return area * many > 0 ? area * many : 1;
}

static void diode_line(const Row *r) {
    Deck *d = r->d;
    Card c;
    const char *a = at_net(r, 1), *k = at_net(r, 2);
    if (r->n < 4) return;
    double size = times(r, 4), v;
    if (!find_model(r->e, r->w[3], &c)) {
        static const char *ours[] = {"DIODE", "ZENER", "SCHOTTKY", "VARACTOR"};
        bool own = known_part(r->w[3], 'D');
        for (size_t j = 0; j < sizeof ours / sizeof *ours; j++) own = own || same(ours[j], r->w[3]);
        if (!own) leave(d, "model %s, so %s is an ordinary diode", r->w[3], r->name);
        deck_put(d, "%s %s %s %s", r->name, a, k, own ? r->w[3] : "DIODE");
        for (int j = 4; own && j < r->n; j++) if (strcmp(r->w[j], "=")) deck_put(d, " %s", num(r, j, &v) ? dig(r, v) : r->w[j]);
        deck_put(d, "\n");
        return;
    }
    if (given(c.m->params, "RON") && !given(c.m->params, "IS")) {
        /* Straight lines: off, on past Vfwd, and on backwards past Vrev */
        double ron = of(d, &c, "RON", 1), roff = of(d, &c, "ROFF", 1e12), fwd = of(d, &c, "VFWD", 0);
        double rev = of(d, &c, "VREV", INFINITY), rrev = of(d, &c, "RREV", ron);
        double soft = of(d, &c, "EPSILON", 0), rsoft = of(d, &c, "REVEPSILON", 0);
        const char *f = deck_text(d, "V(%s,%s)/%s+%s", a, k, dig(r, roff),
                                  corner(r, deck_text(d, "V(%s,%s)-%s", a, k, dig(r, fwd)), soft, ron));
        if (isfinite(rev)) f = deck_text(d, "%s-%s", f, corner(r, deck_text(d, "-V(%s,%s)-%s", a, k, dig(r, rev)), rsoft, rrev));
        source_formula(r, r->name, a, k, true, f);
        tell(d, &c);
        return;
    }
    double rs = of(d, &c, "RS", 0) / size * warm(d, &c, "TRS1", "TRS2");
    const char *inner = a;
    if (rs > 0) {
        inner = own_net(d, r->name, "a");
        resistor(r, "s", a, inner, rs);
    }
    diode(r, r->name, inner, k, &c, size);
    tell(d, &c);
}

static void bjt_line(const Row *r) {
    Deck *d = r->d;
    Card c;
    int at = 4;
    if (r->n > 5 && !find_model(r->e, r->w[4], &c) && !known_part(r->w[4], 'Q') &&
        (find_model(r->e, r->w[5], &c) || known_part(r->w[5], 'Q'))) at = 5;
    if (r->n <= at) return;
    const char *col = at_net(r, 1), *b = at_net(r, 2), *e = at_net(r, 3), *under = at == 5 ? at_net(r, 4) : "0";
    if (!find_model(r->e, r->w[at], &c)) {
        if (!known_part(r->w[at], 'Q') && _strnicmp(r->w[at], "EM_", 3) && !same(r->w[at], "Q2N2222") &&
            !same(r->w[at], "NPN") && !same(r->w[at], "PNP"))
            leave(d, "model %s, so %s is an ordinary transistor", r->w[at], r->name);
        deck_put(d, "%s %s %s %s %s\n", r->name, col, b, e, r->w[at]);
        return;
    }
    bool pnp = same(c.m->type, "PNP") || same(c.m->type, "LPNP");
    if (!pnp && !same(c.m->type, "NPN")) { refuse(r, "whose model is not a transistor"); return; }
    double size = times(r, at + 1), rb = of(d, &c, "RB", 0) / size, rc = of(d, &c, "RC", 0) / size, re = of(d, &c, "RE", 0) / size;
    double is = of(d, &c, "IS", 1e-16), cjs = of(d, &c, given(c.m->params, "CCS") ? "CCS" : "CJS", 0) * size;
    double cjc = size * of(d, &c, "CJC", 0), within = fmin(1, fmax(0, of(d, &c, "XCJC", 1)));
    double vjc = of(d, &c, given(c.m->params, "PC") ? "PC" : "VJC", .75);
    double mjc = of(d, &c, given(c.m->params, "MC") ? "MC" : "MJC", .33);
    bool outer = within < 1 && cjc > 0 && rb > 0;       /* part of CJC sits outside RB */
    const char *pin = b;
    rb *= warm(d, &c, "TRB1", "TRB2");
    rc *= warm(d, &c, "TRC1", "TRC2");
    re *= warm(d, &c, "TRE1", "TRE2");
    if (re > 0) { const char *in = own_net(d, r->name, "e"); resistor(r, "e", in, e, re); e = in; }
    if (rc > 0 && (!(rb > 0) || outer || cjs > 0)) { const char *in = own_net(d, r->name, "c"); resistor(r, "c", col, in, rc); col = in; rc = 0; }
    double vaf = of(d, &c, given(c.m->params, "VA") ? "VA" : "VAF", 0), var = of(d, &c, given(c.m->params, "VB") ? "VB" : "VAR", 0);
    double ikf = of(d, &c, given(c.m->params, "IK") ? "IK" : "IKF", 0), ikr = of(d, &c, "IKR", 0);
    double ise = of(d, &c, "ISE", 0), isc = of(d, &c, "ISC", 0);
    if (given(c.m->params, "C2")) ise = is * of(d, &c, "C2", 0);
    if (given(c.m->params, "C4")) isc = is * of(d, &c, "C4", 0);
#define FIN(x) (isfinite(x) ? (x) : 0)
    deck_put(d, "%s %s %s %s %s IS %s BF %s NF %s BR %s NR %s VAF %s VAR %s IKF %s IKR %s ISE %s NE %s ISC %s NC %s",
             r->name, col, b, e, pnp ? "GP_PNP" : "GP_NPN", dig(r, size * is), dig(r, of(d, &c, "BF", 100)),
             dig(r, of(d, &c, "NF", 1)), dig(r, of(d, &c, "BR", 1)), dig(r, of(d, &c, "NR", 1)), dig(r, FIN(vaf)),
             dig(r, FIN(var)), dig(r, size * FIN(ikf)), dig(r, size * FIN(ikr)), dig(r, size * ise), dig(r, of(d, &c, "NE", 1.5)),
             dig(r, size * isc), dig(r, of(d, &c, "NC", 2)));
    deck_put(d, " RB %s RBM %s RC %s CJE %s VJE %s MJE %s CJC %s VJC %s MJC %s TF %s XTF %s VTF %s ITF %s TR %s EG %s XTI %s "
             "XTB %s TNOM %s", dig(r, rb), dig(r, of(d, &c, "RBM", rb * size) / size), dig(r, rc),
             dig(r, size * of(d, &c, "CJE", 0)), dig(r, of(d, &c, given(c.m->params, "PE") ? "PE" : "VJE", .75)),
             dig(r, of(d, &c, given(c.m->params, "ME") ? "ME" : "MJE", .33)), dig(r, outer ? within * cjc : cjc),
             dig(r, vjc), dig(r, mjc), dig(r, of(d, &c, "TF", 0)),
             dig(r, of(d, &c, "XTF", 0)), dig(r, FIN(of(d, &c, "VTF", 0))), dig(r, size * FIN(of(d, &c, "ITF", 0))),
             dig(r, of(d, &c, "TR", 0)), dig(r, of(d, &c, "EG", 1.11)), dig(r, of(d, &c, "XTI", 3)), dig(r, of(d, &c, "XTB", 0)),
             dig(r, of(d, &c, "TNOM", d->nominal)));
    double irb = of(d, &c, "IRB", 0), nk = of(d, &c, "NK", 0);
    if (isfinite(irb) && irb > 0) deck_put(d, " IRB %s", dig(r, size * irb));
    if (nk > 0) deck_put(d, " NK %s", dig(r, nk));
    deck_put(d, "\n");
    /* Without a saturation current a junction only stores */
    if (outer)
        deck_put(d, "%s %s %s DIODE IS 0 N 1 CJO %s VJ %s M %s TNOM %s\n", own_part(d, 'D', r->name, "bx"),
                 pnp ? col : pin, pnp ? pin : col, dig(r, (1 - within) * cjc), dig(r, vjc), dig(r, mjc), dig(r, d->nominal));
    if (cjs > 0) {
        bool side = same(c.m->type, "LPNP");
        const char *of_net = side ? b : col;
        deck_put(d, "%s %s %s DIODE IS %s N %s CJO %s VJ %s M %s TNOM %s\n", own_part(d, 'D', r->name, "sub"),
                 pnp && !side ? of_net : under, pnp && !side ? under : of_net,
                 dig(r, size * of(d, &c, "ISS", 0)), dig(r, of(d, &c, "NS", 1)), dig(r, cjs),
                 dig(r, of(d, &c, given(c.m->params, "PS") ? "PS" : "VJS", .75)),
                 dig(r, of(d, &c, given(c.m->params, "MS") ? "MS" : "MJS", 0)), dig(r, d->nominal));
    } else {
        of(d, &c, "VJS", 0);
        of(d, &c, "MJS", 0);
    }
    tell(d, &c);
}

/* A diode between body and channel, from the MOSFET card's own parameters */
static void body_diode(const Row *r, const Card *c, const char *what, const char *body, const char *other, bool p,
                       double cj, double size) {
    deck_put(r->d, "%s %s %s DIODE IS %s N %s CJO %s VJ %s M %s TT %s TNOM %s", own_part(r->d, 'D', r->name, what),
             p ? other : body, p ? body : other, dig(r, size * of(r->d, c, "IS", 1e-14)), dig(r, of(r->d, c, "N", 1)),
             dig(r, cj), dig(r, of(r->d, c, "PB", .8)), dig(r, of(r->d, c, "MJ", .5)), dig(r, of(r->d, c, "TT", 0)),
             dig(r, of(r->d, c, "TNOM", r->d->nominal)));
    deck_put(r->d, "%s\n", held_at(r, c));
}

/* A diode that BSIM3 puts between the body and one end of the channel. A tiny one is left out, since it
   holds less than an attofarad and conducts nothing. */
static void bsim_junction(const Row *r, const Card *c, const char *what, bool p, const char *body, const char *other,
                          double is, double cj, double vj, double mj) {
    if (!strcmp(body, other) || (!(is > 0) && !(cj > 1e-18))) return;
    deck_put(r->d, "%s %s %s DIODE IS %s N %s XTI %s CJO %s VJ %s M %s TNOM %s\n", own_part(r->d, 'D', r->name, what),
             p ? other : body, p ? body : other, dig(r, is), dig(r, of(r->d, c, "NJ", 1)), dig(r, of(r->d, c, "XTI", 3)),
             dig(r, cj), dig(r, vj), dig(r, mj), dig(r, of(r->d, c, "TNOM", r->d->nominal)));
}

static void bsim_line(const Row *r, const Card *c, int at, bool p) {
    static const char *const quiet[] = {"NOIMOD", "NOIA", "NOIB", "NOIC", "EM", "EF", "ELM", "PARAMCHK", "STIMOD", "BINUNIT",
                                        "LMIN", "LMAX", "WMIN", "WMAX", "LREF", "WREF", "VGSMAX", "VDSMAX", "VBSMAX", "ACM",
                                        "ETA", "LDD", "NSS"};       /* the last three are of other levels */
    Deck *d = r->d;
    Bsim3Card card;
    bsim3_defaults(&card);
    card.TNOM = d->nominal;
    double w = of(d, c, "W", 100e-6), l = of(d, c, "L", 100e-6), many = 1;
    pair(r, at + 1, "M", &many);
    pair(r, at + 1, "W", &w);
    pair(r, at + 1, "L", &l);
    for (const Param *q = c->m->params; q; q = q->next) {
        double *field = given(c->m->params, q->name) == q ? bsim3_value(&card, q->name) : NULL;
        if (field) *field = of(d, c, q->name, *field);
    }
    double wide, thin;
    bsim3_size(&card, w, l, &wide, &thin);
    if (!(many > 0) || !(wide > 0) || !(thin > 0)) { refuse(r, "whose channel has no size"); return; }
    /* LVTH0, WVTH0 and PVTH0 bend VTH0 with the size, and so on. The size is in microns unless BINUNIT says otherwise. */
    double unit = of(d, c, "BINUNIT", 1) == 1 ? 1e-6 : 1;
    for (const Param *q = c->m->params; q; q = q->next) {
        char by = (char)toupper((unsigned char)*q->name);
        if ((by != 'L' && by != 'W' && by != 'P') || bsim3_value(&card, q->name) || given(c->m->params, q->name) != q) continue;
        double *field = bsim3_value(&card, q->name + 1);
        if (field && *field != BSIM3_UNSET)
            *field += of(d, c, q->name, 0) * (by == 'W' ? unit / wide : by == 'L' ? unit / thin : unit * unit / (wide * thin));
    }
    for (size_t k = 0; k < sizeof quiet / sizeof *quiet; k++) of(d, c, quiet[k], 0);
    double version = of(d, c, "VERSION", 3.2);
    if (version < 3.2) leave(d, "the differences of BSIM3 version %g, solved as 3.2, in model %s", version, c->m->name);

    const char *dr = at_net(r, 1), *g = at_net(r, 2), *s = at_net(r, 3), *b = at == 5 ? at_net(r, 4) : s;
    const char *top = dr, *low = s;
    double sheet = of(d, c, "RSH", 0), across[2] = {1, 1};
    pair(r, at + 1, "NRD", &across[0]);
    pair(r, at + 1, "NRS", &across[1]);
    double rd = of(d, c, "RD", 0) + sheet * across[0], rs = of(d, c, "RS", 0) + sheet * across[1];
    double rg = of(d, c, "RG", 0), rb = of(d, c, "RB", 0), leak = of(d, c, "RDS", 0);
    if (rd > 0) { top = own_net(d, r->name, "d"); resistor(r, "d", dr, top, rd / many); }
    if (rs > 0) { low = own_net(d, r->name, "s"); resistor(r, "s", low, s, rs / many); }
    if (rg > 0) { const char *in = own_net(d, r->name, "g"); resistor(r, "g", g, in, rg / many); g = in; }
    if (rb > 0) { const char *in = own_net(d, r->name, "b"); resistor(r, "b", b, in, rb / many); b = in; }
    if (leak > 0) resistor(r, "ds", dr, s, leak / many);

    deck_put(d, "%s %s %s %s %s %s W %s L %s M %s", r->name, top, g, low, b, p ? "BSIM3P" : "BSIM3N", dig(r, w), dig(r, l), dig(r, many));
    Bsim3Card plain;
    bsim3_defaults(&plain);
    for (int k = 0; bsim3_name(k); k++) {
        double v = *bsim3_value(&card, bsim3_name(k));
        if (v != *bsim3_value(&plain, bsim3_name(k))) deck_put(d, " %s %s", bsim3_name(k), dig(r, v));
    }
    deck_put(d, "\n");

    /* Each end of the channel sits in a well of its own: a floor, an outer edge, and an edge along the gate. */
    double js = of(d, c, "JS", 1e-4), jsw = of(d, c, "JSW", 0), cj = of(d, c, "CJ", 5e-4), side = of(d, c, "CJSW", 5e-10);
    double pb = of(d, c, "PB", 1), mj = of(d, c, "MJ", .5), pbsw = of(d, c, "PBSW", 1), mjsw = of(d, c, "MJSW", .33);
    double along = of(d, c, "CJSWG", side), pbg = of(d, c, "PBSWG", pbsw), mjg = of(d, c, "MJSWG", mjsw);
    of(d, c, "XTI", 3);
    of(d, c, "NJ", 1);
    of(d, c, "IS", 0);
    for (int k = 0; k < 2; k++) {
        const char *end = k ? low : top;
        double area = 0, edge = 0, is, floor;
        pair(r, at + 1, k ? "AS" : "AD", &area);
        pair(r, at + 1, k ? "PS" : "PD", &edge);
        is = area > 0 || edge > 0 ? js * area + jsw * edge : of(d, c, "IS", 1e-14);
        floor = given(c->m->params, k ? "CBS" : "CBD") ? of(d, c, k ? "CBS" : "CBD", 0) : cj * area;
        bsim_junction(r, c, k ? "bs" : "bd", p, b, end, is * many, floor * many, pb, mj);
        bsim_junction(r, c, k ? "bsw" : "bdw", p, b, end, 0, side * fmax(0, edge - wide) * many, pbsw, mjsw);
        bsim_junction(r, c, k ? "bsg" : "bdg", p, b, end, 0, along * fmin(edge, wide) * many, pbg, mjg);
    }
    tell(d, c);
}

static bool own_fet(const char *name) {
    static const char *ours[] = {"NMOS", "PMOS", "NMOS_10M", "PMOS_20M", "POWER_NMOS", "POWER_PMOS", "BS250"};
    for (size_t j = 0; j < sizeof ours / sizeof *ours; j++) if (same(ours[j], name)) return true;
    return false;
}

static void mosfet_line(const Row *r) {
    Deck *d = r->d;
    Card c;
    int at = 4;
    if (r->n > 5 && (same(r->w[5], "BSIM3N") || same(r->w[5], "BSIM3P") || same(r->w[5], "GATEN") || same(r->w[5], "GATEP"))) {
        double x;
        deck_put(d, "%s %s %s %s %s %s", r->name, at_net(r, 1), at_net(r, 2), at_net(r, 3), at_net(r, 4), r->w[5]);
        for (int j = 6; j < r->n; j++) if (strcmp(r->w[j], "=")) deck_put(d, " %s", num(r, j, &x) ? dig(r, x) : r->w[j]);
        deck_put(d, "\n");
        return;
    }
    if (r->n > 5 && find_model(r->e, r->w[5], &c)) at = 5;
    else if (r->n > 5 && !find_model(r->e, r->w[4], &c) && known_part(r->w[5], 'M')) at = 5;
    if (r->n <= at) return;
    const char *dr = at_net(r, 1), *g = at_net(r, 2), *s = at_net(r, 3), *b = at == 5 ? at_net(r, 4) : s;
    const char *top = dr, *low = s;
    double w = 100e-6, l = 100e-6, many = 1, v;
    if (!find_model(r->e, r->w[at], &c)) {
        if (!known_part(r->w[at], 'M') && !own_fet(r->w[at]))
            leave(d, "model %s, so %s is an ordinary MOSFET", r->w[at], r->name);
        deck_put(d, "%s %s %s %s %s", r->name, dr, g, s, r->w[at]);
        for (int j = at + 1; j < r->n; j++) if (strcmp(r->w[j], "=")) deck_put(d, " %s", num(r, j, &v) ? dig(r, v) : r->w[j]);
        deck_put(d, "\n");
        if (strcmp(b, s)) leave(d, "the separate body of %s", r->name);
        return;
    }
    bool power = same(c.m->type, "VDMOS"), p = same(c.m->type, "PMOS") || (power && of(d, &c, "PCHAN", 0) > 0);
    double level = of(d, &c, "LEVEL", 1);
    /* LEVEL 8 is BSIM3 or BSIM4, depending on who numbers them. The second has TOXE and versions from 4 on. */
    bool third = level == 7 || level == 49 || level == 53 ||
                 (level == 8 && of(d, &c, "VERSION", 3.2) < 4 && !given(c.m->params, "TOXE"));
    if (third && (p || same(c.m->type, "NMOS"))) {
        bsim_line(r, &c, at, p);
        return;
    }
    if ((!power && !p && !same(c.m->type, "NMOS")) || (!power && !(level >= 1 && level <= 3))) {
        refuse(r, deck_text(d, "whose model %s is of a kind not built here (level %g)", c.m->name, level));
        return;
    }
    pair(r, at + 1, "M", &many);
    w = of(d, &c, "W", w);
    l = of(d, &c, "L", l);
    pair(r, at + 1, "W", &w);
    pair(r, at + 1, "L", &l);
    l -= 2 * of(d, &c, "LD", 0);
    if (power) w = l = 1e-6;
    if (!(l > 0) || !(w > 0)) { refuse(r, "whose channel has no size"); return; }
    double tox = of(d, &c, "TOX", level > 1 ? 1e-7 : 0), kp = of(d, &c, "KP", power ? 1 : 2e-5);
    const char *mobility = given(c.m->params, "U0") ? "U0" : "UO";
    if (!given(c.m->params, "KP") && given(c.m->params, mobility) && tox > 0)
        kp = of(d, &c, mobility, 600) * 1e-4 * 3.9 * 8.854187817e-12 / tox;
    double vto = of(d, &c, given(c.m->params, "VTH0") ? "VTH0" : "VTO", 0);
    double rd = of(d, &c, "RD", 0) / many, rs = of(d, &c, "RS", 0) / many, rg = of(d, &c, "RG", 0) / many;
    double sheet = of(d, &c, "RSH", 0), squares = 0;
    if (sheet > 0) {
        if (!(rd > 0) && pair(r, at + 1, "NRD", &squares)) rd = sheet * squares / many;
        if (!(rs > 0) && pair(r, at + 1, "NRS", &squares)) rs = sheet * squares / many;
    }
    if (rd > 0) { top = own_net(d, r->name, "d"); resistor(r, "d", dr, top, rd); }
    if (rs > 0) { low = own_net(d, r->name, "s"); resistor(r, "s", low, s, rs); }
    if (rg > 0) { const char *in = own_net(d, r->name, "g"); resistor(r, "g", g, in, rg); g = in; }
    if (power) b = low;
    double gamma = of(d, &c, "GAMMA", 0), phi = of(d, &c, "PHI", .6), doping = of(d, &c, "NSUB", 0);
    if (doping > 1.45e10 && tox > 0 && !power) {
        /* What the card does not say follows from the doping (1/cm3). */
        double vt = 8.617333262e-5 * (of(d, &c, "TNOM", d->nominal) + 273.15);
        if (!given(c.m->params, "PHI")) phi = fmax(.1, 2 * vt * log(doping / 1.45e10));
        if (!given(c.m->params, "GAMMA"))
            gamma = sqrt(2 * 11.7 * 8.854214871e-12 * 1.6021918e-19 * doping * 1e6) * tox / (3.9 * 8.854214871e-12);
    }
    if (!(phi > 0)) phi = .6;
    if (given(c.m->params, "KP")) of(d, &c, mobility, 0);       /* KP has the mobility in it */
    const char *gate = g;
    if (gamma > 0 && strcmp(b, low)) {
        /* A body away from the source moves the threshold. A voltage in series with the gate does the same. Where the
           body is above the source, the root goes on as a straight line to zero, or as a hyperbola in LEVEL 3. */
        const char *back = p ? deck_text(d, "V(%s)-max(V(%s),V(%s))", b, low, top)
                             : deck_text(d, "min(V(%s),V(%s))-V(%s)", low, top, b);
        gate = own_net(d, r->name, "b");
        source_formula(r, own_part(d, 'B', r->name, "body"), gate, g, false,
                       level == 3 ? deck_text(d, "%s*(sqrt(%s+max(0,%s))+%s*(1/(1-min(0,%s)/%s)-2))", dig(r, p ? gamma : -gamma),
                                              dig(r, phi), back, dig(r, sqrt(phi)), back, dig(r, 2 * phi)) :
                       deck_text(d, "%s*(sqrt(%s+max(0,%s))+max(%s,min(0,%s)/%s)-%s)", dig(r, p ? gamma : -gamma), dig(r, phi),
                                 back, dig(r, -sqrt(phi)), back, dig(r, 2 * sqrt(phi)), dig(r, sqrt(phi))));
    }
    double area, cgs = of(d, &c, "CGSO", 0) * w, cgd = of(d, &c, "CGDO", 0) * w, cgd0 = 0;
    deck_put(d, "%s %s %s %s %s W %s L %s KP %s VTH %s LAMBDA %s TNOM %s", r->name, top, gate, low, p ? "PMOS" : "NMOS",
             dig(r, w * many), dig(r, l), dig(r, kp), dig(r, vto), dig(r, level == 3 && !power ? 0 : of(d, &c, "LAMBDA", 0)),
             dig(r, of(d, &c, "TNOM", d->nominal)));
    double theta = of(d, &c, "THETA", 0), leak = of(d, &c, "RDS", 0);
    if (theta > 0) deck_put(d, " THETA %s", dig(r, theta));
    if (level == 3 && !power) {
        double top = of(d, &c, "VMAX", 0), eta = of(d, &c, "ETA", 0), speed = of(d, &c, mobility, 600) * 1e-4;
        if (top > 0) deck_put(d, " VSATL %s", dig(r, l * top / speed));
        if (gamma > 0) deck_put(d, " FBODY %s", dig(r, gamma / (4 * sqrt(phi))));
        if (eta > 0 && tox > 0) deck_put(d, " SIGMA %s", dig(r, eta * 8.15e-22 / (3.9 * 8.854214871e-12 / tox * l * l * l)));
        if (!(doping > 0)) of(d, &c, "KAPPA", 0);       /* it lengthens a region that has no size without a doping */
    } else if (!power) { of(d, &c, "VMAX", 0); of(d, &c, "ETA", 0); }
    if (given(c.m->params, "VTO") || given(c.m->params, "VTH0")) of(d, &c, "TPG", 0);   /* only for a VTO left out */
    if (power) {
        cgs = of(d, &c, "CGS", 0);
        cgd0 = of(d, &c, "CGDMAX", 0);
        cgd = of(d, &c, "CGDMIN", 0);
        v = of(d, &c, "A", 1);
        deck_put(d, " VTOTC %s", dig(r, of(d, &c, "VTOTC", 0)));
        if (of(d, &c, "RTHETAJA", 0) > 0) {
            static const char *heat[] = {"C1", "R1", "C2", "R2", "C3", "R3", "C4", "R4", "C5", "R5", "C6", "R6",
                                         "IMULT", "IEXPONENT", "TJMAX"};
            for (size_t j = 0; j < sizeof heat / sizeof *heat; j++) of(d, &c, heat[j], 0);
            if (!c.m->told) leave(d, "the thermal network of %s", c.m->name);
        }
        double soft = of(d, &c, "KSUBTHRES", 0), wide = of(d, &c, "MTRIODE", 1);
        if (soft > 0) deck_put(d, " KSUBTHRES %s", dig(r, soft));
        if (wide != 1 && wide > 0) deck_put(d, " MTRIODE %s", dig(r, wide));
    }
    double cgb = power ? 0 : of(d, &c, "CGBO", 0) * l;
    bool apart = !power && strcmp(b, low) && (tox > 0 || cgb > 0);      /* its body gets a part of the gate's charge */
    if (!apart) cgs += cgb;
    if (apart) deck_put(d, " CGS 0 CGD 0");
    else if (tox > 0 && !power)
        deck_put(d, " TOX %s CGSO %s CGDO %s GAMMA %s PHI %s", dig(r, tox), dig(r, cgs / w), dig(r, cgd / w), dig(r, gamma), dig(r, phi));
    else deck_put(d, " CGS %s CGD %s", dig(r, cgs * many), dig(r, cgd * many));
    if (gamma > 0 && !power && !(tox > 0) && !strcmp(b, low)) deck_put(d, " GAMMA %s PHI %s", dig(r, gamma), dig(r, phi));
    if (power && cgd0 > cgd) deck_put(d, " CGD0 %s ACGD %s", dig(r, cgd0 * many), dig(r, v));
    deck_put(d, "%s\n", held_at(r, &c));
    if (apart)
        deck_put(d, "%s %s %s %s %s %s W %s L %s M %s TOX %s VTO %s GAMMA %s PHI %s CGSO %s CGDO %s CGBO %s\n",
                 own_part(d, 'M', r->name, "gate"), top, g, low, b, p ? "GATEP" : "GATEN", dig(r, w), dig(r, l), dig(r, many),
                 dig(r, tox > 0 ? tox : 1), dig(r, vto), dig(r, gamma), dig(r, phi), dig(r, cgs / w), dig(r, cgd / w), dig(r, cgb / l));
    if (power) {
        /* One diode from source to drain, with a card of its own */
        const char *in = low;
        double rb = of(d, &c, "RB", 0) / many;
        if (rb > 0) { in = own_net(d, r->name, "k"); resistor(r, "b", low, in, rb); }
        diode(r, own_part(d, 'D', r->name, "body"), p ? dr : in, p ? in : dr, &c, many);
        if (leak > 0) resistor(r, "ds", dr, s, leak / many);
        tell(d, &c);
        return;
    }
    if (leak > 0) resistor(r, "ds", dr, s, leak / many);
    of(d, &c, "IS", 0);
    double under = of(d, &c, "RB", 0) / many;
    if (under > 0 && (strcmp(b, top) || strcmp(b, low))) {
        const char *in = own_net(d, r->name, "k");
        resistor(r, "b", b, in, under);
        b = in;
    }
    double cj = of(d, &c, "CJ", 0), side = of(d, &c, "CJSW", 0), ad = 0, as = 0, pd = 0, ps = 0, js = of(d, &c, "JS", 0);
    pair(r, at + 1, "AD", &ad); pair(r, at + 1, "AS", &as); pair(r, at + 1, "PD", &pd); pair(r, at + 1, "PS", &ps);
    double cbd = given(c.m->params, "CBD") ? of(d, &c, "CBD", 0) : cj * ad + side * pd;
    double cbs = given(c.m->params, "CBS") ? of(d, &c, "CBS", 0) : cj * as + side * ps;
    of(d, &c, "MJSW", 0);
    if (js > 0 && ad * as > 0) leave(d, "of model %s: JS", c.m->name);
    area = many;
    if (strcmp(b, top)) body_diode(r, &c, "bd", b, top, p, cbd * many, area);
    if (strcmp(b, low)) body_diode(r, &c, "bs", b, low, p, cbs * many, area);
    tell(d, &c);
}

static void jfet_line(const Row *r) {
    Deck *d = r->d;
    Card c;
    if (r->n < 5 || !find_model(r->e, r->w[4], &c) || (!same(c.m->type, "NJF") && !same(c.m->type, "PJF"))) {
        refuse(r, "a JFET with no model");
        return;
    }
    bool p = same(c.m->type, "PJF");
    double size = times(r, 5), vto = of(d, &c, "VTO", -2), beta = of(d, &c, "BETA", 1e-4) * size;
    double off = d->celsius - of(d, &c, "TNOM", d->nominal);
    vto += off * of(d, &c, "VTOTC", 0);
    beta *= pow(1.01, off * of(d, &c, "BETATCE", 0));
    double rd = of(d, &c, "RD", 0) / size, rs = of(d, &c, "RS", 0) / size;
    const char *dr = at_net(r, 1), *g = at_net(r, 2), *s = at_net(r, 3);
    if (rd > 0) { const char *in = own_net(d, r->name, "d"); resistor(r, "d", dr, in, rd); dr = in; }
    if (rs > 0) { const char *in = own_net(d, r->name, "s"); resistor(r, "s", in, s, rs); s = in; }
    bool on = vto < 0;
    deck_put(d, "%s %s %s %s %s %s %s %s %s LAMBDA %s\n", r->name, dr, g, s, p ? "PJF" : "NJF", on ? "IDSS" : "BETA",
             dig(r, on ? beta * vto * vto : beta), on ? "VP" : "VTO", dig(r, vto), dig(r, of(d, &c, "LAMBDA", 0)));
    for (int k = 0; k < 2; k++) {
        const char *other = k ? s : dr;
        deck_put(d, "%s %s %s DIODE IS %s N %s CJO %s VJ %s M %s TNOM %s", own_part(d, 'D', r->name, k ? "gs" : "gd"),
                 p ? other : g, p ? g : other, dig(r, size * of(d, &c, "IS", 1e-14)), dig(r, of(d, &c, "N", 1)),
                 dig(r, size * of(d, &c, k ? "CGS" : "CGD", 0)), dig(r, of(d, &c, "PB", 1)), dig(r, of(d, &c, "M", .5)),
                 dig(r, of(d, &c, "TNOM", d->nominal)));
        double isr = size * of(d, &c, "ISR", 0), nr = of(d, &c, "NR", 2), xti = of(d, &c, "XTI", 3);
        if (isr > 0) deck_put(d, " ISR %s NR %s", dig(r, isr), dig(r, nr));
        if (xti > 0) deck_put(d, " XTI %s", dig(r, xti));
        deck_put(d, "\n");
    }
    tell(d, &c);
}

static void line_line(const Row *r) {
    double z0 = 0, td = 0, f = 0, nl = .25;
    if (r->n < 6) { refuse(r, "whose ports are not complete"); return; }
    if (!pair(r, 5, "Z0", &z0)) pair(r, 5, "ZO", &z0);
    if (!pair(r, 5, "TD", &td) && pair(r, 5, "F", &f) && f > 0) { pair(r, 5, "NL", &nl); td = nl / f; }
    if (!(z0 > 0) || !(td > 0)) { refuse(r, "whose impedance or delay is missing"); return; }
    if (!ground(at_net(r, 2)) || !ground(at_net(r, 4))) { refuse(r, "a line whose shield is not grounded"); return; }
    deck_put(r->d, "%s %s %s %s %s\n", r->name, at_net(r, 1), at_net(r, 3), dig(r, z0), dig(r, td));
}

static void expand(Deck *d, const Env *e);

/* The word after the name of the subcircuit that an X line uses */
static int block_word(const char **w, int n) {
    int end = 1;
    while (end < n && !same(w[end], "params:") && !(end + 1 < n && !strcmp(w[end + 1], "="))) end++;
    return end;
}

static void block_line(const Row *r) {
    Deck *d = r->d;
    int end = block_word(r->w, r->n);
    if (end < 3) { refuse(r, "which names no subcircuit"); return; }
    const char *called = r->w[end - 1];
    const Def *def = NULL;
    const Env *home = NULL;
    for (int around = 0; around < 2 && !def; around++)
        for (const Env *at = r->e; at && !def; at = around ? at->caller : at->home)
            for (const Def *s = at->def->subs; s && !def; s = s->next) if (same(s->name, called)) def = s, home = at;
    if (!def) {
        /* One of this program's own, as X1 a b c OPAMP. The reader says so if it is not. */
        double v;
        deck_put(d, "%s", r->name);
        int nets = end - 2;
        for (int k = 2; k < end; k++) if (known_part(r->w[k], 'X') || (k > 2 && num(r, k, &v) && isalpha((unsigned char)r->w[k - 1][0]) &&
                                          !isalpha((unsigned char)r->w[k][0]))) { nets = k - 1; break; }
        for (int k = 1; k < r->n; k++) {
            if (!strcmp(r->w[k], "=")) continue;
            deck_put(d, " %s", k <= nets ? at_net(r, k) : num(r, k, &v) ? dig(r, v) : r->w[k]);
        }
        deck_put(d, "\n");
        return;
    }
    if (end - 2 < def->needed || end - 2 > def->ports) {
        refuse(r, deck_text(d, "which connects %d nets to the %d pins of %s", end - 2, def->ports, def->name));
        return;
    }
    if (r->e->depth >= DECK_LEVELS) { leave(d, "%s, a subcircuit inside itself", def->name); return; }
    Env *in = deck_new(d, sizeof *in);
    if (!in) return;
    in->home = (Env *)home;
    in->caller = (Env *)r->e;
    in->def = def;
    in->depth = r->e->depth + 1;
    in->path = *r->e->path ? deck_text(d, "%s.%s", r->e->path, r->w[0]) : r->w[0];
    for (int k = 0; k < def->ports; k++) {
        NetName *p = deck_new(d, sizeof *p);
        if (!p) return;
        p->name = def->port[k];
        p->full = k < end - 2 ? at_net(r, k + 1) : net(d, home, def->otherwise[k]);
        p->next = in->ports;
        in->ports = p;
    }
    for (const Param *p = def->params; p; p = p->next) add_param(d, &in->params, NULL, p->name, p->text);
    Param *list = NULL, *last = NULL;
    read_params(d, first_pair(r->raw), &list, &last, NULL);
    for (const Param *p = list; p; p = p->next) {
        double v;
        bool ok = worth(d, r->e, p->text, &v);
        if (!ok) { leave(d, "%s of %s", p->name, r->name); continue; }
        if (same(p->name, "M") && !given(def->params, "M")) { if (v != 1) leave(d, "M=%g of %s", v, r->name); continue; }
        Param *q = add_param(d, &in->params, NULL, p->name, p->text);
        if (q) { q->value = v; q->state = PARAM_KNOWN; }
    }
    expand(d, in);
}

/* .ic V(net)=value ... */
static void start_line(const Row *r) {
    for (int k = 1; k < r->n; k++) {
        double v;
        bool amps = same(r->w[k], "I");
        if ((amps || same(r->w[k], "V")) && k + 1 < r->n) k++;
        const char *name = r->w[k];
        if (k + 1 < r->n && !strcmp(r->w[k + 1], "=")) k++;
        if (amps || !num(r, ++k, &v)) leave(r->d, "the start of %s", part(r->d, r->e, name));
        else if (!ground(net(r->d, r->e, name))) deck_put(r->d, ".ic %s %s\n", net(r->d, r->e, name), dig(r, v));
    }
}

static void expand(Deck *d, const Env *e) {
    for (const Line *l = e->def->first; l && !d->failed; l = l->next) {
        if (l->text == d->title) continue;
        if (++d->parts > DECK_PARTS) { leave(d, "everything after part %d", DECK_PARTS); return; }
        const char *few[96], **w = few;
        int n = words(d, l->text, few, 96);
        if (n < 0) {
            w = deck_new(d, DECK_TOKENS * sizeof *w);
            n = w ? words(d, l->text, w, DECK_TOKENS) : -1;
            if (n < 0) { leave(d, "%.20s..., a line with too much on it", l->text); continue; }
        }
        Row r = {d, e, l->text, w, n, part(d, e, w[0])};
        int kind = toupper((unsigned char)w[0][0]);
        if (kind == '.') { d->parts--; start_line(&r); continue; }
        if (n < (kind == 'B' || kind == 'V' || kind == 'I' || kind == 'X' ? 3 : 4)) { refuse(&r, "a line that is cut short"); continue; }
        switch (kind) {
            case 'R': resistor_line(&r); break;
            case 'C': case 'L': storage_line(&r); break;
            case 'K': coupling_line(&r); break;
            case 'V': case 'I': source_line(&r); break;
            case 'E': case 'G': case 'F': case 'H': controlled_line(&r); break;
            case 'B': formula_line(&r); break;
            case 'S': case 'W': switch_line(&r); break;
            case 'D': diode_line(&r); break;
            case 'Q': bjt_line(&r); break;
            case 'M': mosfet_line(&r); break;
            case 'J': jfet_line(&r); break;
            case 'T': line_line(&r); break;
            case 'X': block_line(&r); break;
            default: refuse(&r, "a kind of part not built here"); break;
        }
    }
}

/* ---- the whole ----------------------------------------------------------------------------- */

/* SPICE takes the first line for a title whatever it says. People also paste parts with no title above
   them, so a first line that is a complete part is one. */
static bool is_part(Deck *d, const Env *e, const char *line) {
    const char *w[96];
    int n = words(d, line, w, 96), kind = toupper((unsigned char)line[0]);
    double v;
    if (n < 3 || !strchr("RCLKVIEGFHBDQMJSWTX", kind)) return false;
    if (strchr("RCL", kind)) return n > 3 && (worth(d, e, w[3], &v) || strchr(line, '='));
    if (strchr("VI", kind)) {
        static const char *start[] = {"DC", "AC", "SIN", "SINE", "PULSE", "PWL", "EXP", "SFFM", "TRI"};
        for (size_t k = 0; n > 3 && k < sizeof start / sizeof *start; k++) if (same(w[3], start[k])) return true;
        return n > 3 && worth(d, e, w[3], &v);
    }
    if (strchr("DQMJSW", kind)) {
        Card c;
        for (int k = 3; k < n; k++) if (find_model(e, w[k], &c) || known_part(w[k], (char)kind)) return true;
        return n > 3 && isdigit((unsigned char)w[0][1]);
    }
    if (kind == 'B') return strchr(line, '=') != NULL;
    return n > 3 && (isdigit((unsigned char)w[0][1]) || worth(d, e, w[n - 1], &v));
}

/* Whether anything in the text is SPICE's and not part of the plain form */
static bool translate(const char *text) {
    static const char *plain[] = {".option", ".scope", ".end", ".title"};
    for (const char *s = text; *s; s += strcspn(s, "\n"), s += *s == '\n') {
        while (*s == ' ' || *s == '\t' || *s == '\r') s++;
        size_t n = strcspn(s, "\n;");
        if (*s == '*' || *s == '#' || !n) continue;
        if (*s == '+' || memchr(s, '{', n)) return true;
        if (*s == '.') {
            bool ours = false;
            for (size_t k = 0; k < sizeof plain / sizeof *plain; k++) ours = ours || starts(s, plain[k]);
            if (!ours) return true;
        }
        int blanks = 0;
        for (size_t k = 1; k < n; k++) blanks += isspace((unsigned char)s[k]) && !isspace((unsigned char)s[k - 1]);
        if (strchr("FHJSWfhjsw", *s) && isdigit((unsigned char)s[1]) && blanks >= 4) return true;
        if ((*s == 'B' || *s == 'b') && blanks >= 2 && memchr(s, '=', n)) return true;
        for (size_t k = 1; k + 5 <= n && strchr("CDLMQRScdlmqrs", *s); k++) {       /* D1 a 0 Dbreak */
            size_t end = k + 5 + (k + 5 < n && strchr("NPnp", s[k + 5]));
            if (!_strnicmp(s + k, "break", 5) && isspace((unsigned char)s[k - 2 + (k == 1)]) &&
                (end >= n || isspace((unsigned char)s[end]))) return true;
        }
        if (strchr("EGeg", *s) && blanks >= 3) {      /* E1 out 0 POLY(1) a 0 ... */
            const char *way = s;
            for (int k = 0; k < 3; k++) { way += strcspn(way, " \t"); way += strspn(way, " \t"); }
            static const char *form[] = {"poly", "value", "table", "laplace"};
            for (int k = 0; k < 4; k++)
                if (!_strnicmp(way, form[k], strlen(form[k])) && !isalnum((unsigned char)way[strlen(form[k])])) return true;
        }
    }
    return false;
}

static Deck *deck_open(const char *text, const char *folder) {
    Deck *d = calloc(1, sizeof *d);
    if (!d) return NULL;
    d->celsius = d->nominal = 27;
    Def *at = &d->root;
    break_outs(d);
    read_text(d, text, folder, &at, 0);
    if (at != &d->root) leave(d, "an .ends for %s", at->name);
    return d;
}

/* Hands over what was written, and says what was not. */
static char *deck_take(Deck *d, SpiceDeck *deck) {
    deck_put(d, "\n");
    memset(deck, 0, sizeof *deck);
    deck->celsius = d->celsius;
    deck->span = d->span;
    size_t n = 0;
    for (int k = 0; k < d->lefts && n + 8 < sizeof deck->left_out; k++) {
        size_t room = sizeof deck->left_out - n;
        if (strlen(d->left[k]) + 8 > room) { snprintf(deck->left_out + n, room, "; ..."); break; }
        n += (size_t)snprintf(deck->left_out + n, room, "%s%s", k ? "; " : "", d->left[k]);
    }
    char *out = d->out;
    if (d->failed) { free(out); out = NULL; }
    d->out = NULL;
    d->out_size = d->out_room = 0;
    return out;
}

static void deck_close(Deck *d) {
    free(d->out);
    for (Chunk *c = d->chunks; c; ) { Chunk *next = c->next; free(c); c = next; }
    free(d);
}

char *spice_deck_read(const char *text, const char *folder, SpiceDeck *deck) {
    memset(deck, 0, sizeof *deck);
    Deck *d = text && translate(text) ? deck_open(text, folder) : NULL;
    if (!d) return NULL;
    Env top = {.def = &d->root, .params = d->root.params, .path = ""};
    if (d->maybe_title && !is_part(d, &top, d->maybe_title)) d->title = d->maybe_title;
    if (d->uic) deck_put(d, ".option cold_start\n.option zero_inductors\n");
    expand(d, &top);
    char *out = deck_take(d, deck);
    size_t used = 0;
    for (int k = 0; k < d->looks; k++) {
        const char *name = net(d, &top, d->look[k]);
        if (used + strlen(name) + 2 > sizeof deck->look_at) break;
        used += (size_t)snprintf(deck->look_at + used, sizeof deck->look_at - used, " %s", name);
    }
    deck_close(d);
    return out;
}

/* ---- one subcircuit of a file -------------------------------------------------------------- */

struct SpiceFile {
    Deck *deck;
    const Def **block;                  /* the outermost ones, in the order of the file */
    int blocks, lefts;
};

static void mark_used(Deck *d, const Def *in, const Def *outer) {
    for (const Line *l = in->first; l; l = l->next) {
        const char *w[96];
        int n = toupper((unsigned char)l->text[0]) == 'X' ? words(d, l->text, w, 96) : 0, end = block_word(w, n);
        if (end < 3) continue;
        for (Def *s = d->root.subs; s; s = s->next) if (s != outer && same(s->name, w[end - 1])) s->used = true;
    }
    for (const Def *s = in->subs; s; s = s->next) mark_used(d, s, outer);
}

SpiceFile *spice_file_open(const char *text, const char *folder) {
    SpiceFile *f = calloc(1, sizeof *f);
    if (!f || !(f->deck = deck_open(text, folder))) { free(f); return NULL; }
    Deck *d = f->deck;
    for (const Def *s = d->root.subs; s; s = s->next) f->blocks++;
    f->block = calloc((size_t)f->blocks + 1, sizeof *f->block);
    if (!f->block) { spice_file_close(f); return NULL; }
    int k = f->blocks;                  /* the last one read is the first in the list */
    for (const Def *s = d->root.subs; s; s = s->next) { f->block[--k] = s; mark_used(d, s, s); }
    f->lefts = d->lefts;
    return f;
}

void spice_file_close(SpiceFile *f) {
    if (!f) return;
    deck_close(f->deck);
    free((void *)f->block);
    free(f);
}

static bool mentions(const Def *def, const char *name) {
    size_t n = strlen(name);
    for (const Line *l = def->first; l; l = l->next)
        for (const char *s = l->text; *s; s++) if (!_strnicmp(s, name, n)) return true;
    return false;
}

/* The net of a pin is named after it. A pin called GND is not the ground, and gets a name that is not the
   ground's. */
static const char *pin_net(Deck *d, const Def *def, int k) {
    const char *name = def->port[k];
    if (!strcmp(name, "0") || (!ground(name) && strlen(name) < NET_NAME_MAX)) return name;
    name = deck_text(d, "pin%d", k + 1);
    while (*name && mentions(def, name) && strlen(name) + 1 < NET_NAME_MAX) name = deck_text(d, "%s_", name);
    return name;
}

bool spice_file_block(SpiceFile *f, int k, SpiceBlock *b) {
    memset(b, 0, sizeof *b);
    if (k < 0 || k >= f->blocks) return false;
    const Def *def = f->block[k];
    snprintf(b->name, sizeof b->name, "%s", def->name);
    b->used = def->used;
    b->pins = def->ports;
    for (int i = 0; i < def->ports && i < MAX_SUBCIRCUIT_PINS; i++) {
        snprintf(b->pin[i], sizeof b->pin[i], "%s", def->port[i]);
        snprintf(b->net[i], sizeof b->net[i], "%s", pin_net(f->deck, def, i));
    }
    return true;
}

char *spice_file_inside(SpiceFile *f, int k, SpiceDeck *deck) {
    Deck *d = f->deck;
    const Def *def = f->block[k];
    Env file = {.def = &d->root, .params = d->root.params, .path = ""};
    Env in = {.home = &file, .def = def, .path = ""};
    Chunk *before = d->chunks;
    size_t taken = d->taken;
    NetName *shortened = d->shortened;
    d->failed = false;
    for (int i = 0; i < def->ports; i++) {
        NetName *p = deck_new(d, sizeof *p);
        if (!p) break;
        p->name = def->port[i];
        p->full = pin_net(d, def, i);
        p->next = in.ports;
        in.ports = p;
    }
    for (const Param *p = def->params; p; p = p->next) add_param(d, &in.params, NULL, p->name, p->text);
    d->lefts = f->lefts;                /* what the file as a whole lacks, and not what the last block did */
    d->parts = 0;
    d->out_size = 0;
    expand(d, &in);
    char *out = deck_take(d, deck);
    /* What it took to write this one out is of no use to the next. */
    while (d->chunks != before) { Chunk *next = d->chunks->next; free(d->chunks); d->chunks = next; }
    d->taken = taken;
    d->shortened = shortened;
    d->lefts = f->lefts;
    return out;
}
