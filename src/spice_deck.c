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
#include "blocks.h"
#include "bsim3.h"
#include "circuit.h"
#include "component.h"
#include "formula.h"
#include "logic.h"
#include "netlist.h"
#include "transfer.h"
#include "types.h"
#include "va_part.h"
#include "level3_va.h"
#include "bsim4_part.h"
#include "bsim4_va.h"

#define DECK_SIZE (8 * 1024 * 1024)
#define DECK_FILES 16           /* files inside files */
#define DECK_LEVELS 20          /* subcircuits inside subcircuits */
#define DECK_NEST 200           /* .subckt lines before an .ends */
#define DECK_TOKENS 2200
#define DECK_PARTS (4 * MAX_COMPONENTS)

/* ---- what a file holds --------------------------------------------------------------------- */

typedef struct Param {
    struct Param *next;
    const char *name, *text;
    double value;
    enum { PARAM_TEXT, PARAM_BUSY, PARAM_KNOWN } state;
    bool used;
    bool warm;                  /* its text leans on the temperature, so its value is the one at the nominal one */
    bool loose, asked;          /* set by the user for a name the file never defines, and whether anything read it */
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
    bool kept;                  /* written out for another simulator, or not one of the file's own */
    bool busy;                  /* its other card is being looked for */
} Model;

/* A card written out for another simulator */
typedef struct Kept { struct Kept *next; const char *name, *text; } Kept;

typedef struct Line {
    struct Line *next;
    const char *text;
} Line;

typedef struct Def {
    struct Def *next, *up, *subs;
    const char *name;
    const char **port, **otherwise;     /* the net a pin gets if the user leaves it out */
    int ports, needed, deep;
    Param *params, *last_param;
    Func *funcs;
    Model *models;
    Line *first, *last;
    bool used;                          /* by another at the outermost level */
    bool locked;                        /* its inside, or a part of it, is encrypted */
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

enum { DECK_VOLTS = 256 };

typedef struct {
    Chunk *chunks;
    size_t taken;
    char *out;
    size_t out_size, out_room;
    NetName *shortened;
    int short_names, parts, rates;
    Def root;
    NetName *globals;
    const char **left;
    int lefts, left_room;
    const char *maybe_title, *title;
    bool library;               /* it has subcircuits, and nothing beside them that could be read */
    const char *look[MAX_PROBES];
    int looks;
    double celsius, nominal, span, step;
    double reltol;              /* what its .options hold a step to, 0 if they do not say */
    double longest;             /* and the longest step they allow */
    int fixed;                  /* a value that has to be a number is being worked out */
    int warmed;                 /* how often such a value took the temperature, to tell which parameters lean on it */
    bool has_temp;              /* the file sets a temperature or holds something worked out at one */
    bool uic, failed, laplace;
    bool stepped;               /* a .step went into the new file */
    bool has_zero;              /* a part of it is on net 0 or gnd, so a net called ground is another one */
    SpiceKind to;               /* for another simulator */
    Param *sets;                /* what the user wants parameters of the file to be */
    bool sets_for_block;        /* they are for the one block that is written out, see spice_file_open_set */
    const char *refused;        /* the first of them that cannot be as given, and why */
    const char *unread;         /* those for a name the file never defines that the block did not read either */
    const char *twice;          /* the first name among them that is set more than once */
    Line *asks, *last_ask;      /* its .tran, .ac, .noise, .dc, .op, .meas and .step lines */
    Param *results;             /* while a formula of a .meas is read, the names of the others */
    const char *own;            /* and its own */
    const char *tran;           /* its .tran line */
    Kept *kept;
    Param *stands;              /* parts whose current is that of another one, by name */
    Param *tight;               /* tightly coupled secondary windings folded into transformers */
    Param *xmap;                /* fitted X-prefixed names back to their original switch/winding name */
    NetName *volts[DECK_VOLTS]; /* the nets that a part other than a digital one is on */
    struct Logic *logic, *last_logic;   /* the digital parts, which are written when every net is known */
    int quiet;                  /* while this is set, to name a net is not to put a part on it */
    bool high, power, earth;    /* the digital parts need a net that is always 1, their 5 V, its return */
    bool fed_power, fed_earth;  /* a source of the file is on that 5 V, or on its return */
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
    va_list more, again;
    va_start(more, form);
    va_copy(again, more);
    int n = vsnprintf(NULL, 0, form, more);
    va_end(more);
    char *text = n < 0 ? NULL : deck_new(d, (size_t)n + 1);
    if (text) vsnprintf(text, (size_t)n + 1, form, again);
    va_end(again);
    return text ? text : (char *)"";
}

static void deck_add(Deck *d, const char *text, size_t n) {
    if (d->out_size + n + 1 > DECK_SIZE) { d->failed = true; return; }
    if (d->out_size + n + 1 > d->out_room) {
        size_t room = 2 * (d->out_size + n) + 4096;
        char *bigger = realloc(d->out, room);
        if (!bigger) { d->failed = true; return; }
        d->out = bigger;
        d->out_room = room;
    }
    memcpy(d->out + d->out_size, text, n);
    d->out_size += n;
    d->out[d->out_size] = 0;
}

static void deck_put(Deck *d, const char *form, ...) {
    char line[8192];
    va_list more;
    va_start(more, form);
    int n = vsnprintf(line, sizeof line, form, more);
    va_end(more);
    if (n < 0 || n >= (int)sizeof line) { d->failed = true; return; }
    deck_add(d, line, (size_t)n);
}

/* Name something the drawing will not have. Each thing once. */
static void leave(Deck *d, const char *form, ...) {
    va_list more, again;
    va_start(more, form);
    va_copy(again, more);
    int n = vsnprintf(NULL, 0, form, more);
    va_end(more);
    char *text = n < 0 ? NULL : deck_new(d, (size_t)n + 1);
    if (text) vsnprintf(text, (size_t)n + 1, form, again);
    va_end(again);
    if (!text) return;
    for (int k = 0; k < d->lefts; k++) if (!strcmp(d->left[k], text)) return;
    if (d->lefts == d->left_room) {
        int room = d->left_room ? 2 * d->left_room : 64;
        const char **list = realloc((void *)d->left, (size_t)room * sizeof *list);
        if (!list) { d->failed = true; return; }
        d->left = list;
        d->left_room = room;
    }
    d->left[d->lefts++] = text;
}

static bool same(const char *a, const char *b) { return a && b && !_stricmp(a, b); }
#define LOCKED_FILE "<Binary File>"         /* how a library begins that is encrypted as a whole */
#define LOCK_BEGINS "$CDNENCSTART"          /* the marks around an encrypted part of a file */
#define LOCK_ENDS   "$CDNENCFINISH"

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
    if (d->to) room = FORMULA_NAME;         /* only a formula sets a limit there */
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

static bool ground(const char *net) { return !strcmp(net, "0") || same(net, "gnd") || same(net, "gnd!") || same(net, "ground"); }

static unsigned net_hash(const char *s) {
    unsigned h = 5381;
    for (; *s; s++) h = h * 33 ^ (unsigned)tolower((unsigned char)*s);
    return h;
}

/* Note that a part which works in volts is on a net. A digital part asks afterwards. */
static const char *on(Deck *d, const char *full) {
    if (d->quiet || d->to) return full;
    if (!strcmp(full, "$D_HI")) { d->high = true; return full; }       /* always 1, whatever is on it */
    NetName **slot = &d->volts[net_hash(full) % DECK_VOLTS];
    for (const NetName *k = *slot; k; k = k->next) if (same(k->name, full)) return full;
    NetName *k = deck_new(d, sizeof *k);
    if (!k) return full;
    k->name = full;
    k->next = *slot;
    *slot = k;
    return full;
}

static const char *net(Deck *d, const Env *e, const char *name) {
    if (!strcmp(name, "0")) return on(d, "0");
    for (NetName *p = e->ports; p; p = p->next) if (same(p->name, name)) return on(d, p->full);     /* a pin may be called GND */
    const bool other_ground = d->has_zero && same(name, "ground");
    if (ground(name) && !other_ground) return on(d, "0");
    if (!_strnicmp(name, "$G_", 3)) return on(d, fit(d, name, NET_NAME_MAX, ""));       /* the same everywhere */
    if (!d->to && same(name, "$D_HI")) return on(d, "$D_HI");                           /* so are a 1 and a 0 */
    if (!d->to && (same(name, "$D_LO") || same(name, "$D_X"))) return on(d, "0");
    for (NetName *p = d->globals; p; p = p->next) if (same(p->name, name)) return on(d, fit(d, p->name, NET_NAME_MAX, ""));
    char *clean = deck_copy(d, other_ground && !d->to && !*e->path ? "ground#net" : name, strlen(name) + (other_ground && !d->to && !*e->path ? 4 : 0));
    for (char *s = clean; *s; s++) if (*s == ':') *s = '.';
    return on(d, fit(d, *e->path ? deck_text(d, "%s.%s", e->path, clean) : clean, NET_NAME_MAX, ""));
}

static const char *part(Deck *d, const Env *e, const char *name) {
    const char *col = strrchr(name, ':');
    if (col && col[1]) {
        char *pre = deck_copy(d, name, (size_t)(col - name));
        for (char *s = pre; *s; s++) if (*s == ':') *s = '.';
        const char *leaf = col + 1;
        char lead[2] = {leaf[0], 0};
        const char *full = *e->path ? deck_text(d, "%s.%s", e->path, pre) : pre;
        return fit(d, deck_text(d, "%s.%s", leaf, full), MAX_LABEL_LEN, lead);
    }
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

/* PSpice refuses a net that only capacitors and current sources reach. 1e15 ohms change nothing. */
static void anchor(Deck *d, const char *whose, const char *what, const char *net) {
    if (d->to == SPICE_PSPICE) deck_put(d, "%s %s 0 1e15\n", own_part(d, 'R', whose, what), net);
}

/* ---- values -------------------------------------------------------------------------------- */

static bool worth_or(Deck *d, const Env *e, const char *text, double *value, char *why, size_t room);
static bool worth(Deck *d, const Env *e, const char *text, double *value) { return worth_or(d, e, text, value, NULL, 0); }

static Param *given(Param *list, const char *name) {
    for (; list; list = list->next) if (same(list->name, name)) return list;
    return NULL;
}

/* A block sees its own parameters, then those around its definition, then those where it is used. `where` gets
   the block the parameter was found in. */
static Param *param_in(Deck *d, const Env *e, const char *name, const Env **where) {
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
                int before = d->warmed;
                bool ok = worth_or(d, at, p->text, &p->value, why, sizeof why);
                p->state = ok ? PARAM_KNOWN : PARAM_TEXT;
                p->warm = ok && d->warmed != before;
                if (!ok) { leave(d, "%s: %s", p->name, why); return NULL; }
            } else if (p->warm) d->warmed++;        /* what is worked out from it leans on the temperature too */
            if (where) *where = at;
            p->asked = true;
            return p;
        }
    if (circle) leave(d, "%s, which is defined by itself", name);
    return NULL;
}

static bool param(Deck *d, const Env *e, const char *name, double *value) {
    const Param *p = param_in(d, e, name, NULL);
    if (p) *value = p->value;
    return p != NULL;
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
    if (w->size + n >= w->room) {
        if (w->grows) w->grows->failed = true;
        n = w->room - w->size - 1;
    }
    memcpy(w->text + w->size, s, n);
    w->size += n;
    w->text[w->size] = 0;
}
static void write_word(Writer *w, const char *s) { write_text(w, s, strlen(s)); }

/* Rewrites a formula so that it stands on its own: parameters become numbers, the file's own functions
   are written out, and nets and parts get the names they have in the drawing. */
/* A name in a measurement that is the one of another measurement */
static bool result_called(const Deck *d, const char *name) {
    if (!d->results || same(name, d->own)) return false;
    for (const Param *p = d->results; p; p = p->next) if (same(p->name, name)) return true;
    return false;
}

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
            Param *p;
            const Env *home = e;
            int k = 0;
            while (of && k < of->args && !same(of->arg[k], name)) k++;
            if (of && k < of->args) { write_text(w, "(", 1); write_word(w, arg[k]); write_text(w, ")", 1); }
            else if (!of && result_called(d, name)) write_word(w, name);
            /* Where only a number will do, the temperature is the nominal one and not the one the file runs at:
               makers' files count on a gain, a resistance or a .model parameter being worked out once, before
               any temperature is set. */
            else if (d->fixed && (same(name, "temp") || same(name, "temper"))) {
                write_word(w, deck_text(d, "(%s)", digits(d, d->nominal)));
                d->warmed++;
            }
            else if (same(name, "time")) write_word(w, name);
            else if (same(name, "temp") || same(name, "temper")) {
                write_word(w, "temp");
                d->has_temp = true;
            }
            else if (d->laplace && same(name, "s")) write_word(w, "s");
            else if ((p = param_in(d, e, name, &home)) != NULL) {
                if (p->warm && !d->fixed) {     /* in a formula it follows the temperature, so its text goes in */
                    p->state = PARAM_BUSY;      /* in "a = a" the second one is the a of outside */
                    Param *results = d->results;
                    d->results = NULL;
                    write_text(w, "(", 1);
                    rewrite(d, home, p->text, w, NULL, NULL, depth + 1);
                    write_text(w, ")", 1);
                    d->results = results;
                    p->state = PARAM_KNOWN;
                } else {
                    if (p->value < 0) write_text(w, "(", 1);
                    write_word(w, digits(d, p->value));
                    if (p->value < 0) write_text(w, ")", 1);
                }
            }
            /* Makers' files count on these two without defining them. VT follows the temperature in a formula,
               and is the one at the nominal temperature in a number. */
            else if (same(name, "vt")) {
                write_word(w, d->fixed ? digits(d, 8.617333262e-5 * (d->nominal + 273.15)) : "(8.617333262e-5*(temp+273.15))");
                d->warmed += d->fixed != 0;
                d->has_temp = true;
            }
            else if (same(name, "gmin")) write_word(w, "1e-12");
            else write_word(w, name);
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
            deck_put(d, "%s %s 0 %s%s\n", own_part(d, 'C', whose, deck_text(d, "rate%d", k)), held, digits(d, 1e-3 / PER_SDT),
                     d->to ? "" : " IC 0");
            anchor(d, whose, deck_text(d, "rate%d", k), held);
            if (d->to) deck_put(d, ".ic %s 0\n", held);        /* it starts from nothing with or without UIC */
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
    if (!plain) { leave(d, "%s: a ddt() with more than one input, or an sdt()/idt() with more than two", whose); return NULL; }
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
    d->fixed++;
    rewrite(d, e, text, &w, NULL, NULL, 0);
    d->fixed--;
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

/* How many more bytes the letter that starts here has as UTF-8, if all of them are there; else 0 */
static int utf8_more(const unsigned char *s) {
    int more = *s >= 0xC2 && *s < 0xE0 ? 1 : *s >= 0xE0 && *s < 0xF0 ? 2 : *s >= 0xF0 && *s < 0xF5 ? 3 : 0;
    for (int k = 1; k <= more; k++) if (s[k] < 0x80 || s[k] >= 0xC0) return 0;
    return more;
}

/* Takes the comment off the end of a line, and turns the micro sign into u and a space that does not break into a
   space. Files that went through a word processor have such spaces between their words: the byte A0, or C2 A0 as
   UTF-8, or C3 82 C2 A0 where a UTF-8 file was read as Latin-1 and written as UTF-8 again. A0 is also a later byte
   of other letters as UTF-8, and those stay whole. */
static void clean(char *s) {
    char *to = s;
    bool quoted = false;
    for (char *from = s; *from; from++) {
        unsigned char c = (unsigned char)*from;
        const unsigned char *next = (const unsigned char *)from + 1;
        if (c == '"') quoted = !quoted;
        if (!quoted && (c == ';' || (c == '$' && from > s && from[-1] == ' ' && (from[1] == ' ' || !from[1])))) break;
        if (c == 0xB5) c = 'u';
        else if (c == 0x1A) c = ' ';                /* how DOS ended a text file */
        else if ((c == 0xC2 && (unsigned char)from[1] == 0xB5) || (c == 0xCE && (unsigned char)from[1] == 0xBC)) c = 'u', from++;
        else if (c == 0xC3 && next[0] == 0x82 && next[1] == 0xC2 && next[2] == 0xA0) c = ' ', from += 3;
        else if (c == 0xC2 && next[0] == 0xA0) c = ' ', from++;
        else if (c == 0xA0) c = ' ';
        else {
            int more = utf8_more((const unsigned char *)from);
            if (more) {                             /* a letter of several bytes, kept whole */
                memmove(to, from, (size_t)more + 1);
                to += more + 1, from += more;
                continue;
            }
        }
        *to++ = isspace(c) ? ' ' : (char)c;
    }
    while (to > s && to[-1] == ' ') to--;
    *to = 0;
}

static bool read_text(Deck *d, const char *text, const char *folder, Def **at, int depth, const char *section);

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

/* What a text in Verilog-A includes stands next to it. */
typedef struct { Deck *d; const char *folder; } Beside;
static char *open_beside(void *context, const char *name) {
    const Beside *b = context;
    const char *text = read_file(b->d, b->folder, name);
    char *own = text ? malloc(strlen(text) + 1) : NULL;
    return own ? strcpy(own, text) : NULL;
}

static void verilog_file(Deck *d, const char *folder, const char *name) {
    char *text = read_file(d, folder, name), why[300];
    if (!text) { leave(d, "the file %s, which could not be opened", name); return; }
    const char *called = name;
    for (const char *s = name; *s; s++) if (*s == '/' || *s == '\\') called = s + 1;
    Beside b = {d, folder_of(d, folder, name)};
    if (!va_keep(text, called, open_beside, &b, why, sizeof why)) leave(d, "the models in %s: %s", called, why);
}

static void ask(Deck *d, const char *s) {
    Line *l = deck_new(d, sizeof *l);
    if (!l) return;
    l->text = s;
    if (d->last_ask) d->last_ask->next = l;
    else d->asks = l;
    d->last_ask = l;
}

static void directive(Deck *d, const char *s, const char *folder, Def **at, int depth) {
    const char **w = deck_new(d, DECK_TOKENS * sizeof *w);
    if (!w) return;
    int n = words(d, s, w, DECK_TOKENS);
    if (n < 1) return;
    const char *rest = s + strlen(w[0]), *what = w[0];
    if (same(what, ".param") || same(what, ".params") || same(what, ".parameters") || same(what, ".csparam") ||
        same(what, ".func") || same(what, ".function")) {
        read_params(d, rest, &(*at)->params, &(*at)->last_param, &(*at)->funcs);
    } else if (same(what, ".subckt") && n >= 2) {
        Def *sub = deck_new(d, sizeof *sub);
        if (!sub) return;
        sub->deep = (*at)->deep + 1;
        if (sub->deep > DECK_NEST) { leave(d, "%s, %d subcircuits deep", w[1], sub->deep); d->failed = true; return; }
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
            const char *more = NULL;
            for (const char *p = rest; *p; p++)
                if (!_strnicmp(p, "params:", 7) && (p == rest || isspace((unsigned char)p[-1]))) { more = p; break; }
            rest = more ? more : "";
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
        d->has_temp = true;
    } else if ((same(what, ".include") || same(what, ".inc") || same(what, ".lib") || same(what, ".hdl") ||
                same(what, ".ahdl_include")) && n >= 2) {
        char *name = deck_copy(d, w[1], strlen(w[1]));
        size_t size = strlen(name);
        if (size > 1 && (name[0] == '"' || name[0] == '\'')) { name[size - 1] = 0; name++; }
        if (same(what, ".hdl") || same(what, ".ahdl_include")) { verilog_file(d, folder, name); return; }
        const char *section = (n > 2 && same(what, ".lib")) ? w[2] : NULL;
        char *inside = depth < DECK_FILES ? read_file(d, folder, name) : NULL;
        if (inside) {
            if (!read_text(d, inside, folder_of(d, folder, name), at, depth + 1, section) && section)
                leave(d, "the section %s in %s", section, name);
        } else leave(d, "the file %s, which could not be opened", name);
    } else if (same(what, ".global")) {
        for (int k = 1; k < n; k++) {
            NetName *g = deck_new(d, sizeof *g);
            if (g) { g->name = w[k]; g->next = d->globals; d->globals = g; }
        }
    } else if (same(what, ".temp") && n >= 2) {
        const char *end;
        formula_number(w[1], &d->celsius, &end);
        d->has_temp = true;
        if (n > 2 && d->to) leave(d, "every .temp value but the first");
        else if (n > 2) ask(d, deck_text(d, ".step temp list%s", rest));
    } else if (same(what, ".option") || same(what, ".options")) {
        static const char *ours[] = {"trapezoidal", "zero_inductors", "external_bjt_caps", "electrical_only", "adaptive",
                                     "fixed_step", "cold_start", "zero_junctions", "neutral_plates"};
        for (int k = 1; k < n; k++) {
            bool own = false, value = k + 2 < n && !strcmp(w[k + 1], "=");
            const char *end;
            for (size_t j = 0; j < sizeof ours / sizeof *ours; j++) own = own || same(w[k], ours[j]);
            if (own && d->to) leave(d, "the setting %s, which only this program has", w[k]);
            else if (own) deck_put(d, ".option %s\n", w[k]);
            else if (value && same(w[k], "temp")) { formula_number(w[k + 2], &d->celsius, &end); d->has_temp = true; }
            else if (value && same(w[k], "tnom")) { formula_number(w[k + 2], &d->nominal, &end); d->has_temp = true; }
            else if (value && same(w[k], "reltol")) {
                double v;
                if (formula_number(w[k + 2], &v, &end) && v > 0) {
                    d->reltol = v;              /* for another simulator it is written with the other commands */
                    deck_put(d, ".option reltol=%s\n", digits(d, v));
                } else leave(d, "solver options");
            }
            else if (value && same(w[k], "maxstep")) {
                double v;
                if (formula_number(w[k + 2], &v, &end) && v > 0) {
                    d->longest = v;             /* for another simulator it goes on the .tran line */
                    deck_put(d, ".option maxstep=%s\n", digits(d, v));
                } else leave(d, "solver options");
            }
            else leave(d, "solver options");
            if (value) k += 2;
        }
    } else if (same(what, ".tran")) {
        for (int k = 1; k < n; k++) {
            if (same(w[k], "uic")) d->uic = true;
            else if (same(w[k], "startup")) leave(d, "the slow start of the supplies");
        }
        d->tran = s;
        if (d->to) ask(d, s);
    } else if (same(what, ".scope")) deck_put(d, "%s\n", s);
    else {
        if (same(what, ".print") || same(what, ".plot") || same(what, ".probe") || same(what, ".save")) look_at(d, s);
        const bool measure = same(what, ".meas") || same(what, ".measure");
        if (measure && !d->to) look_at(d, s);
        if (measure || same(what, ".step") || same(what, ".ac") || same(what, ".op") || (d->to ? same(what, ".dc") : same(what, ".noise"))) {
            ask(d, s);
            return;
        }
        if (d->to && !same(what, ".print") && !same(what, ".plot") && !same(what, ".probe") && !same(what, ".save") &&
                 !same(what, ".backanno") && !same(what, ".title") && !same(what, ".width") && !same(what, ".end")) {
            leave(d, "%s", what);
            return;
        }
        /* What only asks for a printout is not missed. For the others somebody would wait. */
        static const char *prints[] = {".print", ".plot", ".probe", ".save", ".backanno", ".title", ".width", ".end", ".endl"};
        for (size_t k = 0; k < sizeof prints / sizeof *prints; k++) if (same(what, prints[k])) return;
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
    for (Model *m = at->models; m; m = m->next) m->kept = true;
    d->has_temp = false;
}

/* An = by itself after the name of a part only separates: "R1 = a b 1k" is "R1 a b 1k". */
static const char *name_alone(Deck *d, const char *s) {
    const char *at = s + strcspn(s, " ");
    while (*at == ' ') at++;
    if (*at != '=' || (at[1] && at[1] != ' ')) return s;
    char *copy = deck_copy(d, s, strlen(s));
    if (copy) copy[at - s] = ' ';
    return copy ? copy : s;
}

static void read_line(Deck *d, const char *s, const char *folder, Def **at, int depth) {
    if (*s == '.' && !(starts(s, ".ic") && isspace((unsigned char)s[3]))) { directive(d, s, folder, at, depth); return; }
    Line *l = deck_new(d, sizeof *l);
    if (!l) return;
    l->text = name_alone(d, s);
    if ((*at)->last) (*at)->last->next = l;
    else (*at)->first = l;
    (*at)->last = l;
}

static bool read_text(Deck *d, const char *text, const char *folder, Def **at, int depth, const char *section) {
    char *held = NULL;                          /* waits for the next line, which may begin with + */
    Def *outer = *at;
    bool commands = false, begun = false, locked = false;
    bool in_section = section == NULL, found = section == NULL;
    if (starts(text + strspn(text, "\r\n"), LOCKED_FILE)) {
        leave(d, "an encrypted file. Only the program it was encrypted for can read it");
        return true;
    }
    while (*text && !d->failed) {
        const char *end = text + strcspn(text, "\n");
        char *line = deck_copy(d, text, (size_t)(end - text));
        text = *end ? end + 1 : end;
        while (isspace((unsigned char)*line)) line++;
        if ((unsigned char)line[0] == 0xEF && (unsigned char)line[1] == 0xBB && (unsigned char)line[2] == 0xBF) line += 3;    /* byte order mark */
        /* Encrypted text can begin with the letter of a part, so none of it may be read as lines of a circuit */
        if (!_strnicmp(line, LOCK_BEGINS, sizeof LOCK_BEGINS - 1)) {         /* also with _ADV2 and the like behind it */
            if (held && in_section) read_line(d, held, folder, at, depth);
            held = NULL;
            locked = true;
            if (!in_section) continue;
            if (*at == &d->root) leave(d, "an encrypted part of the file");
            else (*at)->locked = true;
            continue;
        }
        if (locked) { locked = _strnicmp(line, LOCK_ENDS, sizeof LOCK_ENDS - 1) != 0; continue; }
        if (*line == '*' || *line == '#' || *line == ';' || !*line) { begun = begun || *line; continue; }
        clean(line);
        if (!*line) continue;
        if (starts(line, ".control")) commands = true;
        if (commands) {
            const char *file = line + strcspn(line, " ");
            if (starts(line, "pre_osdi") || starts(line, "osdi"))
                leave(d, "the compiled model%s. Its source can be read with .hdl", file);
            commands = !starts(line, ".endc");
            continue;
        }
        if (starts(line, ".endl")) {
            if (held && in_section) read_line(d, held, folder, at, depth);
            held = NULL;
            if (section) in_section = false;
            continue;
        }
        if (section && !in_section) {
            if (starts(line, ".lib")) {
                const char *lw[4];
                int ln = words(d, line, lw, 4);
                if (ln == 2) {
                    char *sec = deck_copy(d, lw[1], strlen(lw[1]));
                    size_t slen = strlen(sec);
                    if (slen > 1 && (sec[0] == '"' || sec[0] == '\'')) { sec[slen - 1] = 0; sec++; }
                    if (same(sec, section)) { in_section = true; found = true; }
                }
            }
            held = NULL;
            continue;
        }
        if (*line == '+' && held) {
            char *more = deck_new(d, strlen(held) + strlen(line) + 1);
            if (!more) return found;
            /* Between the brackets of a formula blanks do not count, so a name that a file cuts in two at the end
               of a line is still one name. Two names side by side mean nothing in a formula. */
            const char *rest = line + 1;
            int open = 0;
            for (const char *s = held; *s; s++) open += (*s == '{') - (*s == '}');
            size_t n = strlen(held);
            while (*rest == ' ') rest++;
            bool one = open > 0 && n && (isalnum((unsigned char)held[n - 1]) || held[n - 1] == '_') &&
                       (isalnum((unsigned char)*rest) || *rest == '_');
            strcpy(more, held);
            if (!one) strcat(more, " ");
            strcat(more, one ? rest : line + 1);
            held = more;
            continue;
        }
        if (held) read_line(d, held, folder, at, depth);
        if (starts(line, ".end")) { held = NULL; break; }
        held = line;
        if (!begun && !depth && *line != '.') d->maybe_title = line;
        begun = true;
    }
    if (held && in_section) read_line(d, held, folder, at, depth);
    if (depth) *at = outer;
    return found;
}

/* ---- models -------------------------------------------------------------------------------- */

typedef struct { Model *m; const Env *e; } Card;

static bool find_model(const Env *e, const char *name, Card *card) {
    for (int around = 0; around < 2; around++)
        for (const Env *at = e; at; at = around ? at->caller : at->home)
            for (Model *m = at->def->models; m; m = m->next)
                if (same(m->name, name) && !m->busy) {
                    Card base;
                    const char *like = m->like;
                    m->like = NULL;
                    m->busy = true;             /* AKO:QX in a card called QX means the other one */
                    bool based = like && find_model(at, like, &base);
                    m->busy = false;
                    /* Its own values first, then the other card's for the rest */
                    Param **end = &m->params, *last = NULL;
                    while (*end) last = *end, end = &last->next;
                    for (const Param *p = based && last ? base.m->params : NULL; p; p = p->next) if (p == last) { based = false; break; }
                    if (based) {
                        *end = base.m->params;
                        if (!*m->type) m->type = base.m->type;
                    } else if (like) m->like = like;
                    *card = (Card){m, at};
                    return true;
                }
    return false;
}

/* What cards can say, and what else they call it */
enum { CARD_D, CARD_Q, CARD_J, CARD_M1, CARD_M2, CARD_M3, CARD_V, CARD_OTHER };
static const struct { int kind; const char *from, *to; } ALSO[] = {
    {CARD_D, "cj0", "cjo"}, {CARD_D, "cj", "cjo"}, {CARD_D, "pb", "vj"}, {CARD_D, "ik", "ikf"}, {CARD_Q, "va", "vaf"},
    {CARD_Q, "vb", "var"}, {CARD_Q, "ik", "ikf"}, {CARD_Q, "ccs", "cjs"}, {CARD_Q, "pc", "vjc"}, {CARD_Q, "pe", "vje"},
    {CARD_Q, "ps", "vjs"}, {CARD_Q, "mc", "mjc"}, {CARD_Q, "me", "mje"}, {CARD_Q, "ms", "mjs"}, {CARD_J, "vt0", "vto"},
    {CARD_M1, "vt0", "vto"}, {CARD_M1, "vth0", "vto"}, {CARD_M1, "u0", "uo"}, {CARD_V, "vt0", "vto"}, {CARD_V, "vth0", "vto"},
    {CARD_V, "cj0", "cjo"}, {CARD_OTHER, "t_measured", "tnom"}, {CARD_OTHER, "tref", "tnom"},
};

/* The usual one of two names */
static const char *usual(const char *name, int kind) {
    if (kind == CARD_M2 || kind == CARD_M3) kind = CARD_M1;
    for (size_t k = 0; k < sizeof ALSO / sizeof *ALSO; k++)
        if ((ALSO[k].kind == kind || ALSO[k].kind == CARD_OTHER) && same(ALSO[k].from, name)) return ALSO[k].to;
    return name;
}

/* What the card says of a parameter under any of its names, or NULL */
static Param *said(const Card *c, const char *name) {
    Param *p = given(c->m->params, name);
    for (size_t k = 0; !p && k < sizeof ALSO / sizeof *ALSO; k++) if (same(ALSO[k].to, name)) p = given(c->m->params, ALSO[k].from);
    return p;
}

/* A parameter of a model, and what it is if the card does not say */
static double of(Deck *d, const Card *c, const char *name, double otherwise) {
    Param *p = said(c, name);
    double v;
    if (!p) return otherwise;
    p->used = true;
    if (!_strnicmp(p->text, "inf", 3)) return INFINITY;
    if (worth(d, c->e, p->text, &v) && isfinite(v)) return v;
    leave(d, "%s of model %s", name, c->m->name);
    return otherwise;
}

/* Name the parameters nothing here has used. Those for the part's catalogue do not count, nor what only bends a noise that is
   named already. */
static void tell(Deck *d, const Card *c) {
    d->has_temp = true;
    static const char *quiet[] = {"af", "fc", "mfg", "type", "vpk", "iave", "irms", "ipk", "vceo", "icrating", "vds",
                                  "qg", "ron", "level", "gdsnoi", "nlev", "ffe", "pd", "vdsmax", "version"};
    const char *list = "";
    if (c->m->told) return;
    c->m->told = true;
    if (c->m->like) leave(d, "the card %s that %s starts from", c->m->like, c->m->name);
    for (const Param *p = c->m->params; p; p = p->next) {
        bool skip = p->used;
        for (size_t k = 0; k < sizeof quiet / sizeof *quiet; k++) skip = skip || same(p->name, quiet[k]);
        double v;
        skip = skip || given(c->m->params, p->name) != p;       /* said twice, the first counts */
        if (skip || (worth(d, c->e, p->text, &v) && v == 0)) continue;
        size_t n = strlen(list) + strlen(p->name) + 2;
        char *more = deck_new(d, n);
        if (more) snprintf(more, n, "%s %s", list, p->name), list = more;
    }
    if (*list) leave(d, "of model %s:%s", c->m->name, list);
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
/* Whether word k stands before an =. Then it is a name, whatever the file calls its parameters and its models. */
static bool before_equals(const Row *r, int k) { return k + 1 < r->n && !strcmp(r->w[k + 1], "="); }

/* A line in this program's own form: its nets by their full names, and what follows up to word `at` as it stands. After
   that come `bare` numbers, and then names and values in turn, an = between them or not. The values are worked out. */
static void own_words(const Row *r, int nets, int at, int bare) {
    bool value = false;
    double v;
    deck_put(r->d, "%s", r->name);
    for (int k = 1; k < r->n; k++) {
        const char *w = r->w[k];
        if (!strcmp(w, "=")) { value = true; continue; }
        if (k <= nets) { deck_put(r->d, " %s", at_net(r, k)); continue; }
        bool name = k <= at || before_equals(r, k) || (!value && k > at + bare && (isalpha((unsigned char)w[0]) || w[0] == '_'));
        deck_put(r->d, " %s", !name && num(r, k, &v) ? dig(r, v) : w);
        value = name && k > at && !same(w, "PARAMS:");
    }
    deck_put(r->d, "\n");
}

static bool has_word(const char *list, const char *name);

/* The same for a D, Q, J or M line whose part is word `at`. SPICE lets a size, a temperature and a way to start follow
   any of them, `spice` having their names. No part of this program takes those, so they are named and left out. */
static void own_device(const Row *r, int nets, int at, const char *spice) {
    Deck *d = r->d;
    Row own = *r;
    const char **w = deck_new(d, (size_t)r->n * sizeof *w);
    double size = 1, v;
    if (!w) return;
    own.w = w;
    own.n = 0;
    for (int k = 0; k <= nets; k++) w[own.n++] = r->w[k];
    w[own.n++] = r->w[at];
    for (int k = at + 1; k < r->n; k++) {
        const char *name = r->w[k];
        int value = before_equals(r, k) ? k + 2 : k + 1;
        if (k == at + 1 && value == k + 1 && (!(isalpha((unsigned char)name[0]) || name[0] == '_') || value == r->n) && num(r, k, &v)) {
            size *= v;
            continue;
        }
        if (!has_word(spice, name)) {
            w[own.n++] = name;
            if (value > k + 1) w[own.n++] = "=";
            if (value < r->n) w[own.n++] = r->w[value];
            k = value;
        } else if (same(name, "OFF")) leave(d, "OFF of %s", r->name);
        else if ((same(name, "AREA") || same(name, "M")) && num(r, value, &v)) { size *= v; k = value; }
        else {
            leave(d, "%s of %s", name, r->name);
            k = value;
            while (same(name, "IC") && k + 1 < r->n && !before_equals(r, k + 1) && num(r, k + 1, &v)) k++;      /* IC=.7,5 */
        }
    }
    if (size != 1) leave(d, "the size %g of %s", size, r->name);
    own_words(&own, nets, nets + 1, 0);
}

/* The value of name= in the line, from word k on */
static bool pair(const Row *r, int k, const char *name, double *v) {
    for (; k + 2 < r->n; k++)
        if (same(r->w[k], name) && !strcmp(r->w[k + 1], "=")) return num(r, k + 2, v);
    return false;
}

/* For a card or instance that keeps its part at one temperature, whatever the circuit is at */
static const char *held_at(const Row *r, const Card *c) {
    double inst = r->d->celsius, dtemp = 0;
    if (pair(r, 4, "TEMP", &inst)) return deck_text(r->d, " T_ABS %s", dig(r, inst));
    if (pair(r, 4, "DTEMP", &dtemp) && dtemp != 0) return deck_text(r->d, " T_ABS %s", dig(r, r->d->celsius + dtemp));
    return given(c->m->params, "T_ABS") ? deck_text(r->d, " T_ABS %s", dig(r, of(r->d, c, "T_ABS", 27))) : "";
}

/* ---- for another simulator --------------------------------------------------------------------- */

/* What a card can say: in all three of them, and besides that in ngspice, LTspice and PSpice. From their manuals and
   from asking them. Whatever else is on a card is left out and named, since they would skip it or stop there. */
#define MOS_BOTH "vto kp gamma phi rd rs rsh cbd cbs is js pb cj mj cjsw mjsw cgso cgdo cgbo fc tox nsub nss tpg ld uo tnom kf af l w"
#define MOS_MORE "rg rb rds jssw n tt wd"
static const char *const KNOWS[][4] = {
    [CARD_D] = {"is n rs ikf isr nr xti eg cjo vj m fc tt bv ibv nbv trs1 trs2 kf af tnom", "tcv vp ns cjsw vjsw mjsw",
                "tbv1 tbv2 ibvl nbvl tikf vp ns cjsw vjsw mjsw", "tbv1 tbv2 ibvl nbvl tikf"},
    [CARD_Q] = {"is bf nf vaf ikf ise ne br nr var ikr isc nc nk rb rbm irb re rc cje vje mje cjc vjc mjc xcjc cjs vjs mjs fc tf "
                "xtf vtf itf ptf tr eg xtb xti trb1 trb2 trc1 trc2 tre1 tre2 trm1 trm2 iss ns qco rco vo gamma quasimod kf af "
                "tnom cn d vg", "subs", "xcjc2 bvcbo bvbe", "xcjc2"},
    [CARD_J] = {"vto beta lambda rd rs cgs cgd pb n is xti vtotc betatce fc kf af tnom", "b eg", "m isr nr alpha vk",
                "m isr nr alpha vk"},
    [CARD_M1] = {MOS_BOTH " lambda", "", MOS_MORE, MOS_MORE " pbsw nlev gdsnoi"},
    [CARD_M2] = {MOS_BOTH " lambda delta uexp ucrit vmax xj neff nfs", "", MOS_MORE, MOS_MORE " pbsw nlev gdsnoi utra"},
    [CARD_M3] = {MOS_BOTH " vmax xj nfs eta delta theta kappa", "wd", MOS_MORE, MOS_MORE " pbsw nlev gdsnoi"},
    [CARD_V] = {"", "vto kp phi lambda theta rd rs rg rds rb tnom kf af rq vq mtriode vtotc bex trd1 trd2 trs1 trs2 trb1 trb2 "
                "trg1 trg2 subshift ksubthres tksubthres1 tksubthres2 bv ibv nbv n tt eg xti is vj vp cjo m fc cgdmin cgdmax a cgs",
                "vto kp phi lambda theta rd rs rg rds rb tnom kf af mtriode vtotc bex trd1 trd2 trs1 trs2 trb1 trb2 trg1 trg2 "
                "subthres ksubthres tksubthres1 tksubthres2 bv ibv nbv n tt eg xti is vj vp cjo m fc cgdmin cgdmax a cgs coxp", ""},
};
static const char *const SIMULATOR[] = {"this program", "ngspice", "LTspice", "PSpice"};

static bool has_word(const char *list, const char *name) {
    size_t n = strlen(name);
    for (const char *s = list; *s; s += strcspn(s, " "), s += *s == ' ')
        if (!_strnicmp(s, name, n) && (s[n] == ' ' || !s[n])) return true;
    return false;
}

/* Writes a finished card unless it is there already, and gives the name it goes by. The same name can stand for one card
   in this subcircuit and for another in the next. */
static const char *keep_text(Deck *d, const char *name, char lead, const char *text) {
    char *plain = deck_text(d, "%c%s", lead, name);
    for (char *s = plain; *s; s++) if (!isalnum((unsigned char)*s)) *s = '_';
    if (!(d->to == SPICE_PSPICE && isdigit((unsigned char)plain[1]))) plain++;      /* there a name starts with a letter */
    const char *own = plain;
    for (int again = 2; ; again++) {
        const Kept *k = d->kept;
        while (k && !same(k->name, own)) k = k->next;
        if (!k) break;
        if (!strcmp(k->text, text)) return own;
        own = deck_text(d, "%s_%d", plain, again);
    }
    Kept *k = deck_new(d, sizeof *k);
    if (!k) return "";
    *k = (Kept){d->kept, own, text};
    d->kept = k;
    deck_put(d, "=.\t.model %s ", own);
    deck_add(d, text, strlen(text));
    deck_put(d, "\n");
    return own;
}

typedef struct { const char *name, *more; } CardUse;        /* more: what the part's own line has to say for it */

static CardUse keep_card(Deck *d, const Card *c, int kind) {
    CardUse use = {c->m->name, ""};
    SpiceKind to = d->to;
    size_t room = 4096;
    Writer w = {deck_new(d, room), 0, room, d};
    if (!w.text) return use;
    const char *type = c->m->type, *lacks = "", *baked = "", *letter = "DQJMMMMM";
    double off = d->celsius - of(d, c, "TNOM", d->nominal), v;
    int count = 0;
    for (const Param *p = c->m->params; p; p = p->next) count++;
    const Param **list = deck_new(d, (size_t)(count + 1) * sizeof *list);
    if (!list) return use;
    for (const Param *p = c->m->params; p; p = p->next) list[--count] = p;      /* back in the order of the file */
    c->m->kept = true;
    if (kind == CARD_Q && same(type, "LPNP") && to == SPICE_NGSPICE) write_word(&w, "PNP(SUBS=-1");
    else { write_word(&w, type); write_word(&w, "("); }
    for (char *s = w.text; *s; s++) *s = (char)toupper((unsigned char)*s);
    if (kind == CARD_M1) {
        double level = of(d, c, "LEVEL", 1);
        bool eight = level == 8, fourth = level == 14 || level == 54 ||
                                          (eight && (of(d, c, "VERSION", 3.2) >= 4 || given(c->m->params, "TOXE")));
        if (level == 2) kind = CARD_M2;
        else if (level == 3) kind = CARD_M3;
        else if (level != 1) {
            kind = CARD_OTHER;
            if (fourth) level = to == SPICE_PSPICE ? 8 : 14;
            else if (eight || level == 7 || level == 49 || level == 53) level = to == SPICE_PSPICE ? 7 : 8;
            else if (level != 4) leave(d, "what level %g is in model %s: each simulator has its own numbers", level, c->m->name);
        }
        if (level != 1) write_word(&w, deck_text(d, "LEVEL=%s", digits(d, level)));
    }
    double bv = kind == CARD_D ? of(d, c, "BV", 0) : 0, ibv = kind == CARD_D ? of(d, c, "IBV", 1e-10) : 0;
    bool faint = bv > 0 && isfinite(bv) && ibv > 0 && ibv < 1e-6;
    if (kind <= CARD_J && of(d, c, "LEVEL", 1) > 1) leave(d, "level %g of model %s", of(d, c, "LEVEL", 1), c->m->name);
    for (const Param *p; (p = *list); list++) {
        if (given(c->m->params, p->name) != p || same(p->name, "LEVEL")) continue;      /* said twice, one counts */
        const char *name = usual(p->name, kind), *value = p->text;
        v = 0;
        if (name != p->name && given(c->m->params, name)) continue;
        bool number = !_strnicmp(p->text, "inf", 3) ? false : worth(d, c->e, p->text, &v) && isfinite(v);
        if (!_strnicmp(p->text, "inf", 3)) continue;        /* what it is without the parameter */
        if (number) value = digits(d, v);
        if (same(name, "tnom")) name = to == SPICE_PSPICE ? "t_measured" : "tnom";
        else if (!_strnicmp(name, "t_", 2) && to != SPICE_PSPICE) {
            if (same(name, "t_abs")) use.more = deck_text(d, " TEMP=%s", value);
            else if (same(name, "t_rel_global") && v != 0)
                use.more = to == SPICE_NGSPICE ? deck_text(d, " DTEMP=%s", value) : deck_text(d, " TEMP=%s", digits(d, d->celsius + v));
            else if (v != 0) lacks = deck_text(d, "%s %s", lacks, p->name);
            continue;
        } else if (kind == CARD_V && (same(name, "nchan") || same(name, "pchan"))) {
            if (v != 0) write_word(&w, deck_text(d, "%s%s", w.text[w.size - 1] == '(' ? "" : " ", name));
            continue;
        } else if (kind == CARD_Q && (same(name, "c2") || same(name, "c4"))) {
            value = digits(d, v * of(d, c, "IS", 1e-16));
            name = same(name, "c2") ? "ise" : "isc";
        } else if (kind == CARD_D && to == SPICE_NGSPICE && same(name, "tbv1")) {
            if (!(bv > 0) || v == 0) continue;
            name = "tcv";                       /* there it is volts per degree, and downwards */
            value = digits(d, -bv * v);
        } else if (kind == CARD_D && to == SPICE_NGSPICE && same(name, "ibv") && faint) continue;
        else if (kind == CARD_D && to == SPICE_NGSPICE && same(name, "bv") && (faint || of(d, c, "TBV2", 0) != 0)) {
            /* ngspice raises a small IBV to what leaks through the junction at BV, so the voltage is given at 1 mA. */
            double more = faint ? of(d, c, "NBV", 1) * 8.617333262e-5 * (d->celsius + 273.15) * log(1e-3 / ibv) : 0;
            value = digits(d, bv * (1 + of(d, c, "TBV2", 0) * off * off) + more);
            if (of(d, c, "TBV2", 0) != 0) baked = deck_text(d, "%s TBV2", baked);
            if (faint) baked = deck_text(d, "%s IBV", baked);
        } else if (kind == CARD_D && to == SPICE_NGSPICE && same(name, "ikf") && of(d, c, "TIKF", 0) != 0) {
            value = digits(d, v * (1 + of(d, c, "TIKF", 0) * off));
            baked = deck_text(d, "%s TIKF", baked);
        } else if (kind == CARD_D && to == SPICE_NGSPICE && (same(name, "tbv2") || same(name, "tikf"))) continue;
        else if (kind != CARD_OTHER && !has_word(KNOWS[kind][0], name) && !has_word(KNOWS[kind][to], name) &&
                 !(to == SPICE_PSPICE && !_strnicmp(name, "t_", 2))) {
            static const char *catalogue[] = {"mfg", "type", "vpk", "iave", "irms", "ipk", "diss", "vceo", "icrating", "vds", "ron",
                                              "qg", "level", "version", "pd", "vdsmax", "ffe", "nlev", "gdsnoi", "fc"};
            bool skip = number && v == 0;
            for (size_t k = 0; k < sizeof catalogue / sizeof *catalogue; k++) skip = skip || same(name, catalogue[k]);
            /* The other levels' parameters do nothing here. */
            for (int k = CARD_M1; kind >= CARD_M1 && kind <= CARD_M3 && k <= CARD_M3; k++) skip = skip || has_word(KNOWS[k][0], name);
            /* These become parts, or a narrower channel. */
            bool fet = kind >= CARD_M1 && kind <= CARD_M3;
            skip = skip || (fet && has_word("rg rb rds wd", name));
            if (!skip) lacks = deck_text(d, "%s %s", lacks, p->name);
            continue;
        }
        if (!number && !(value[0] && isalnum((unsigned char)value[0]))) { lacks = deck_text(d, "%s %s", lacks, p->name); continue; }
        char *big = deck_copy(d, name, strlen(name));
        for (char *s = big; *s; s++) *s = (char)toupper((unsigned char)*s);
        if (w.text[w.size - 1] != '(') write_word(&w, " ");
        write_word(&w, big);
        write_word(&w, "=");
        write_word(&w, value);
    }
    if (faint && to == SPICE_NGSPICE) write_word(&w, " IBV=0.001");
    write_word(&w, ")");
    if (*lacks) leave(d, "of model %s:%s, not in %s", c->m->name, lacks, SIMULATOR[to]);
    size_t before = d->out_size;
    use.name = keep_text(d, c->m->name, letter[kind], w.text);
    if (kind == CARD_D && to == SPICE_NGSPICE && d->out_size > before && of(d, c, "IKF", INFINITY) < 1e3)
        deck_put(d, "=*\t* %s: ngspice has an equation of its own for the bend at IKF\n", use.name);
    if (*baked && d->out_size > before) deck_put(d, "=*\t* %s holds for %g C only:%s worked out\n", use.name, d->celsius, baked);
    return use;
}

/* A switch with a threshold and a hysteresis. One that turns on in between, smoothly, is a card only in PSpice. */
static const char *keep_switch(Deck *d, const char *name, double on, double off, bool ramp, double one, double two) {
    const char *ohms = deck_text(d, "RON=%s ROFF=%s", digits(d, on), digits(d, off));
    return keep_text(d, name, 'S', deck_text(d, ramp ? "%s(%s VON=%s VOFF=%s)" : "%s(%s VT=%s VH=%s)",
                                             d->to == SPICE_PSPICE ? "VSWITCH" : "SW", ohms, digits(d, one), digits(d, two)));
}

/* The nets of words from to to of a line, with blanks in front */
static const char *some_nets(const Row *r, int from, int to) {
    const char *all = "";
    for (int k = from; k <= to; k++) all = deck_text(r->d, "%s %s", all, at_net(r, k));
    return all;
}

/* The name=value pairs of a line from word k on that `takes` names, worked out. The others are named and left out. */
static const char *some_pairs(const Row *r, int k, const char *takes, const char *but) {
    const char *all = "";
    double v;
    for (; k < r->n; k++) {
        bool value = k + 2 < r->n && !strcmp(r->w[k + 1], "=");
        if (value && has_word(but, r->w[k])) { k += 2; continue; }
        if (value && has_word(takes, r->w[k]) && num(r, k + 2, &v)) all = deck_text(r->d, "%s %s=%s", all, r->w[k], dig(r, v));
        else if (value || !num(r, k, &v)) leave(r->d, "%s of %s", r->w[k], r->name);
        if (value) k += 2;
    }
    return all;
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
    if (r->n > 5 && same(text, "R") && !strcmp(r->w[4], "=")) {
        Param *list = NULL, *last = NULL;
        read_params(r->d, first_pair(r->raw), &list, &last, NULL);
        const Param *rp = given(list, "R");
        text = rp ? rp->text : r->w[5];
        next = 6;
    }
    if (r->n > 4 && find_model(r->e, text, &c)) {           /* a resistor with a model card */
        if (!num(r, 4, &v)) { refuse(r, "a resistor drawn on a chip"); return; }
        v *= of(r->d, &c, "R", 1);
        tc1 = of(r->d, &c, "TC1", 0);
        tc2 = of(r->d, &c, "TC2", 0);
        celsius = of(r->d, &c, "T_ABS", celsius);
        tell(r->d, &c);
        next = 5;
    } else if (!worth(r->d, r->e, text, &v)) {
        double many = 1;
        pair(r, next, "M", &many);
        if (!(many > 0)) { leave(r->d, "the size %g of %s", many, r->name); many = 1; }
        const char *f = formula(r->d, r->e, text, r->name);
        if (!f) return;
        const char *expr = many != 1 ? deck_text(r->d, "(%s)*V(%s,%s)/(%s)", dig(r, many), a, b, f)
                                     : deck_text(r->d, "V(%s,%s)/(%s)", a, b, f);
        source_formula(r, r->name, a, b, true, expr);
        return;
    } else if (r->n > next && !before_equals(r, next) && find_model(r->e, r->w[next], &c)) {
        /* The card's own R is for a line with no value, and only its temperature counts here. */
        tc1 = of(r->d, &c, "TC1", 0);
        tc2 = of(r->d, &c, "TC2", 0);
        celsius = of(r->d, &c, "T_ABS", celsius);
        tell(r->d, &c);
        next++;
    }
    for (int k = next; k + 2 < r->n; k++)
        if (same(r->w[k], "TC") && !strcmp(r->w[k + 1], "=")) {
            num(r, k + 2, &tc1);
            if (k + 3 < r->n && !(k + 4 < r->n && !strcmp(r->w[k + 4], "="))) num(r, k + 3, &tc2);
        }
    pair(r, next, "TC1", &tc1);
    pair(r, next, "TC2", &tc2);
    if (tc1 != 0 || tc2 != 0) r->d->has_temp = true;
    double many = 1, dtemp = 0;
    pair(r, next, "M", &many);
    if (!pair(r, next, "TEMP", &celsius) && pair(r, next, "DTEMP", &dtemp)) celsius += dtemp;
    double warm = celsius - r->d->nominal;
    if (r->d->to && v != 0 && celsius == r->d->celsius) {
        const char *with_heat = tc1 == 0 && tc2 == 0 ? "" : deck_text(r->d, r->d->to == SPICE_NGSPICE ? " TC1=%s TC2=%s" : " TC=%s,%s",
                                                                      dig(r, tc1), dig(r, tc2));
        deck_put(r->d, "=%s %s %s\t%s%s\n", r->name, a, b, dig(r, v / many), with_heat);
        return;
    }
    v *= (1 + tc1 * warm + tc2 * warm * warm) / many;
    if (v == 0) { leave(r->d, "%s is 0 ohms and became 1 milliohm", r->name); v = 1e-3; }
    if (v < 0) source_formula(r, r->name, a, b, true, deck_text(r->d, "V(%s,%s)/(%s)", a, b, dig(r, v)));
    else deck_put(r->d, "%s %s %s %s\n", r->name, a, b, dig(r, v));
}

/* Whoever reads the current of `name` gets that of `of`, a voltage source. */
static void stand_in(Deck *d, const char *name, const char *of) { add_param(d, &d->stands, NULL, name, of); }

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

/* The windings that this one shares some of its field with, and how much, from every K line that is not a tight one */
static int partners(const Row *r, const char *name, const char **other, double *k, int most) {
    int count = 0;
    for (const Line *l = r->e->def->first; l; l = l->next) {
        const char *w[32];
        int n, here = 0;
        double share;
        if ((l->text[0] != 'K' && l->text[0] != 'k') || tight(r, l->text, w, &n) || n < 4 || !worth(r->d, r->e, w[n - 1], &share)) continue;
        for (int j = 1; j < n - 1; j++) if (same(w[j], name)) here = j;
        for (int j = 1; here && j < n - 1 && count < most; j++) if (j != here) { other[count] = w[j]; k[count++] = share; }
    }
    return count;
}

/* Two windings are a transformer. When one of them has a third for company, each is a coil in series with a source
   that adds what the others induce in it. */
static bool crowded(const Row *r, const char *name) {
    const char *other[32], *more[32];
    double k[32];
    int n = partners(r, name, other, k, 32);
    return n > 1 || (n == 1 && partners(r, other[0], more, k, 32) > 1);
}

/* Effective inductance of a winding (honoring L=, model cards, and M=). */
static bool winding_value(const Row *coil, double *val) {
    int from = (coil->n > 5 && same(coil->w[3], "L") && !strcmp(coil->w[4], "=")) ? 5 : 3;
    double v, many = 1;
    Card c;
    if (from == 3 && coil->n > 4 && find_model(coil->e, coil->w[3], &c)) {
        if (!num(coil, 4, &v)) return false;
        double off = coil->d->celsius - of(coil->d, &c, "TNOM", coil->d->nominal);
        v *= of(coil->d, &c, "L", 1) * (1 + off * (of(coil->d, &c, "TC1", 0) + off * of(coil->d, &c, "TC2", 0)));
        from = 4;
    } else if (!num(coil, from, &v)) return false;
    else if (coil->n > from + 1 && !before_equals(coil, from + 1) && find_model(coil->e, coil->w[from + 1], &c)) {
        double off = coil->d->celsius - of(coil->d, &c, "TNOM", coil->d->nominal);
        v *= (1 + off * (of(coil->d, &c, "TC1", 0) + off * of(coil->d, &c, "TC2", 0)));
        from++;
    }
    if (!(v > 0)) return false;
    pair(coil, from + 1, "M", &many);
    if (!(many > 0)) return false;
    *val = v / many;
    return true;
}

/* Check the connected coupling group containing `seed` for duplicate pairs and physical passivity (PSD/PD). */
static const char *coupling_problem(const Row *r, const char *seed) {
    const char *node[32];
    int count = 1;
    node[0] = seed;
    bool grew = true;
    while (grew) {
        grew = false;
        for (const Line *l = r->e->def->first; l; l = l->next) {
            const char *w[32];
            double share;
            if (l->text[0] != 'K' && l->text[0] != 'k') continue;
            int n = words(r->d, l->text, w, 32);
            if (n < 4 || !worth(r->d, r->e, w[n - 1], &share)) continue;
            bool touches = false;
            for (int j = 1; j < n - 1 && !touches; j++)
                for (int i = 0; i < count; i++) if (same(w[j], node[i])) { touches = true; break; }
            if (!touches) continue;
            for (int j = 1; j < n - 1; j++) {
                int i = 0;
                while (i < count && !same(w[j], node[i])) i++;
                if (i == count) {
                    if (count >= 32) return "coupled to too many others";
                    node[count++] = w[j];
                    grew = true;
                }
            }
        }
    }
    Row probe;
    const char *pw[32];
    for (int i = 0; i < count; i++)
        if (!winding(r, node[i], &probe, pw)) return NULL;
    double mat[32][32] = {{0}};
    bool seen[32][32] = {{0}};
    bool has_tight = false;
    for (int i = 0; i < count; i++) mat[i][i] = 1.0;
    for (const Line *l = r->e->def->first; l; l = l->next) {
        const char *w[32];
        double share;
        if (l->text[0] != 'K' && l->text[0] != 'k') continue;
        int n = words(r->d, l->text, w, 32);
        if (n < 4 || !worth(r->d, r->e, w[n - 1], &share)) continue;
        bool touches = false;
        for (int j = 1; j < n - 1 && !touches; j++)
            for (int i = 0; i < count; i++) if (same(w[j], node[i])) { touches = true; break; }
        if (!touches) continue;
        if (fabs(share) == 1) has_tight = true;
        for (int a = 1; a < n - 1; a++) {
            int ia = 0;
            while (ia < count && !same(w[a], node[ia])) ia++;
            for (int b = a + 1; b < n - 1; b++) {
                int ib = 0;
                while (ib < count && !same(w[b], node[ib])) ib++;
                if (ia == ib || seen[ia][ib]) return "a duplicate coupling pair";
                seen[ia][ib] = seen[ib][ia] = true;
                mat[ia][ib] = mat[ib][ia] = share;
            }
        }
    }
    /* Diagonal-pivoted Cholesky (Schur complement) checks K >= 0 (K > 0 when no tight k=1). */
    for (int p = 0; p < count; p++) {
        int q = p;
        for (int i = p + 1; i < count; i++) if (mat[i][i] > mat[q][q]) q = i;
        double piv = mat[q][q];
        if (piv < -1e-9) return "a non-physical coupling matrix";
        if (piv <= 1e-9) {
            if (!has_tight) return "a non-physical coupling matrix";
            for (int i = p; i < count; i++)
                for (int j = p; j < count; j++)
                    if (fabs(mat[i][j]) > 1e-7) return "a non-physical coupling matrix";
            break;
        }
        if (q != p) {
            for (int i = 0; i < count; i++) { double t = mat[p][i]; mat[p][i] = mat[q][i]; mat[q][i] = t; }
            for (int i = 0; i < count; i++) { double t = mat[i][p]; mat[i][p] = mat[i][q]; mat[i][q] = t; }
        }
        piv = mat[p][p];
        for (int i = p + 1; i < count; i++) {
            double f = mat[i][p] / piv;
            for (int j = i; j < count; j++) {
                mat[i][j] -= f * mat[j][p];
                mat[j][i] = mat[i][j];
            }
        }
    }
    return NULL;
}

/* With v = L di/dt across another coil, M di/dt = k sqrt(L1/L2) v. */
static void crowded_line(const Row *r, const char *a, const char *b, double own) {
    Deck *d = r->d;
    const char *other[32], *w[32], *sum = "";
    double k[32], size;
    const char *far = own_net(d, r->name, "m");
    int n = partners(r, r->w[0], other, k, 32);
    for (int j = 0; j < n; j++) {
        Row coil;
        if (!winding(r, other[j], &coil, w) || !winding_value(&coil, &size)) {
            refuse(r, "a winding is missing");
            return;
        }
        sum = deck_text(d, "%s%s(%s)*V(%s,%s)", sum, j ? "+" : "", dig(r, k[j] * sqrt(own / size)), at_net(&coil, 1),
                        own_net(d, coil.name, "m"));
    }
    deck_put(d, "%s %s %s %s\n", r->name, a, far, dig(r, own));
    if (strlen(sum) >= FORMULA_TEXT) refuse(r, "coupled to too many others");
    else source_formula(r, own_part(d, 'B', r->name, "m"), far, b, false, sum);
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
        double inst_celsius = d->celsius, inst_dtemp = 0;
        if (!pair(r, 5, "TEMP", &inst_celsius) && pair(r, 5, "DTEMP", &inst_dtemp)) inst_celsius += inst_dtemp;
        double off = inst_celsius - of(d, &c, "TNOM", d->nominal);
        v *= of(d, &c, cap ? "C" : "L", 1) * (1 + off * (of(d, &c, "TC1", 0) + off * of(d, &c, "TC2", 0)));
        tell(d, &c);
        from = 4;
    } else if (!num(r, from, &v)) {
        refuse(r, cap ? "a capacitor given as a formula" : "an inductor given as a formula");
        return;
    } else if (r->n > from + 1 && !before_equals(r, from + 1) && find_model(r->e, r->w[from + 1], &c)) {
        double inst_celsius = d->celsius, inst_dtemp = 0;
        if (!pair(r, from + 2, "TEMP", &inst_celsius) && pair(r, from + 2, "DTEMP", &inst_dtemp)) inst_celsius += inst_dtemp;
        double off = inst_celsius - of(d, &c, "TNOM", d->nominal);
        v *= of(d, &c, cap ? "C" : "L", 1) * (1 + off * (of(d, &c, "TC1", 0) + off * of(d, &c, "TC2", 0)));
        tell(d, &c);
        from++;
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
        if (d->to) {                /* what it loses energy in as parts of its own */
            if (across > 0) resistor(r, "par", a, b, across / many);
            if (series > 0) { const char *in = own_net(d, r->name, "r"); resistor(r, "ser", a, in, series / many); a = in; }
            if (self > 0) {
                const char *in = own_net(d, r->name, "l");
                deck_put(d, "%s %s %s %s\n", own_part(d, 'L', r->name, "ser"), a, in, dig(r, self / many));
                a = in;
            }
            *extra = 0;
            if (ic) snprintf(extra, sizeof extra, " IC %s", dig(r, start));
        }
        deck_put(d, "%s %s %s %s%s\n", r->name, a, b, dig(r, v * many), extra);
        if (d->to) a = at_net(r, 1);
        if (beside > 0) deck_put(d, "%s %s %s %s\n", own_part(d, 'C', r->name, "par"), a, b, dig(r, beside * many));
        return;
    }
    if (ic && start != 0 && !d->to && !d->uic) leave(d, "%s's starting current, which counts only with UIC", r->name);
    if (!(v > 0)) { refuse(r, "whose value is not above zero"); return; }
    const char *inner = b;
    if (series > 0) {
        inner = own_net(d, r->name, "r");
        resistor(r, "ser", inner, b, series / many);
    }
    if (across > 0) resistor(r, "par", a, b, across / many);
    if (beside > 0) deck_put(d, "%s %s %s %s\n", own_part(d, 'C', r->name, "par"), a, b, dig(r, beside * many));
    if (d->to) {
        deck_put(d, "%s %s %s %s%s\n", r->name, a, inner, dig(r, v / many), ic ? deck_text(d, " IC %s", dig(r, start)) : "");
        return;
    }
    if (ic && start != 0 && d->uic) {       /* the same as one that starts from nothing beside a steady current */
        const char *from_a = own_net(d, r->name, "i"), *all = own_part(d, 'V', r->name, "all");
        deck_put(d, "%s %s %s 0\n", all, a, from_a);
        deck_put(d, "%s %s %s DC %s\n", own_part(d, 'I', r->name, "ic"), from_a, inner, dig(r, start));
        stand_in(d, r->name, all);
        a = from_a;
    }
    if (!coupling_problem(r, r->w[0])) {
        if (crowded(r, r->w[0])) { crowded_line(r, a, inner, v / many); return; }
        /* The windings after the first of a tight set are drawn as transformers at the K line. */
        for (const Line *l = r->e->def->first; l; l = l->next) {
            const char *w[32];
            int n;
            if ((l->text[0] != 'K' && l->text[0] != 'k') || !tight(r, l->text, w, &n)) continue;
            for (int k = 2; k < n - 1; k++) if (same(w[k], r->w[0])) return;
        }
    }
    deck_put(d, "%s %s %s %s\n", r->name, a, inner, dig(r, v / many));
}

static void coupling_line(const Row *r) {
    const char *w[32], *w1[32], *w2[32];
    int n;
    double k, l1, l2, series;
    if (r->d->to) {
        if (r->n < 4 || !num(r, r->n - 1, &k)) { refuse(r, "whose coupling could not be read"); return; }
        for (int i = 1; i < r->n - 1; i++)
            for (int j = i + 1; j < r->n - 1; j++)
                deck_put(r->d, "%s %s %s %s\n", r->n == 4 ? r->name : own_part(r->d, 'K', r->name, deck_text(r->d, "%d_%d", i, j)),
                         part(r->d, r->e, r->w[i]), part(r->d, r->e, r->w[j]), dig(r, k));
        return;
    }
    if (!tight(r, r->raw, w, &n)) {
        if (n < 4 || !num(r, n - 1, &k) || !(fabs(k) < 1)) { refuse(r, "whose coupling could not be read"); return; }
        const char *bad = coupling_problem(r, w[1]);
        if (bad) { refuse(r, bad); return; }
        for (int j = 1; j < n - 1; j++) if (!winding(r, w[j], &(Row){0}, w1)) { refuse(r, "a winding is missing"); return; }
        if (crowded(r, w[1])) return;
        deck_put(r->d, "%s %s %s %s\n", r->name, part(r->d, r->e, w[1]), part(r->d, r->e, w[2]), dig(r, k));
        return;
    }
    const char *bad = coupling_problem(r, w[1]);
    if (bad) { refuse(r, bad); return; }
    worth(r->d, r->e, w[n - 1], &k);
    Row first, other;
    if (!winding(r, w[1], &first, w1) || !winding_value(&first, &l1)) { refuse(r, "a winding is missing"); return; }
    for (int j = 2; j < n - 1; j++) {
        if (!winding(r, w[j], &other, w2) || !winding_value(&other, &l2)) { refuse(r, "a winding is missing"); return; }
        const char *a = at_net(&first, 1), *b = at_net(&first, 2), *p = at_net(&other, 1), *s = at_net(&other, 2);
        if (pair(&first, 4, "RSER", &series) && series > 0) b = own_net(r->d, first.name, "r");
        if (pair(&other, 4, "RSER", &series) && series > 0) s = own_net(r->d, other.name, "r");
        const char *xname = fit(r->d, deck_text(r->d, "X%s", other.name), MAX_LABEL_LEN, "X");
        deck_put(r->d, "%s %s %s %s %s TRANSFORMER %s\n", xname,
                 a, b, k > 0 ? p : s, k > 0 ? s : p, dig(r, sqrt(l2 / l1)));
        add_param(r->d, &r->d->tight, NULL, other.name, k > 0 ? "3" : "4");
        if (strcmp(xname + 1, other.name) != 0) add_param(r->d, &r->d->xmap, NULL, xname, other.name);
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

/* Every simulator has these waveforms, so they stay what they are. False for the one that needs a formula. */
static bool keep_source(const Row *r, const char *a, const char *b, const char *steady, const char *wave, const double *v,
                        int n, double again, double span) {
    Deck *d = r->d;
    double x[8] = {0};
    size_t room = 1024;
    Writer w = {deck_new(d, room), 0, room, d};
    if (!w.text) return true;
    bool forever = false;
    double start = again;
    for (int k = 0; k < n && k < 8; k++) x[k] = v[k];
    double tick = d->step > 0 ? d->step : 1e-9;
    int count = 0;
    if (same(wave, "PULSE") && n >= 2) {
        x[3] = x[3] > 0 ? x[3] : tick;
        x[4] = x[4] > 0 ? x[4] : tick;
        x[5] = x[5] > 0 ? x[5] : 1e6;
        x[6] = x[6] > 0 ? x[6] : 1e6 + x[5];
        count = 7;
        if (x[7] > 0 && d->to == SPICE_LTSPICE) count = 8;
        else if (x[7] > 0) leave(d, "the number of pulses of %s", r->name);
    } else if (same(wave, "SIN") && n >= 2) {
        if (!(x[2] > 0)) x[2] = 1 / span;
        count = x[6] > 0 ? 7 : n > 3 ? 6 : 3;
        if (count == 7 && d->to != SPICE_LTSPICE) {         /* so many cycles and no more */
            if (*steady == 'D') leave(d, "the DC value of %s, whose waveform is a formula now", r->name);
            return false;
        }
    } else if (same(wave, "EXP") && n >= 2) {
        if (n < 5) x[4] = x[2] + tick;
        x[3] = x[3] > 0 ? x[3] : tick;
        x[5] = x[5] > 0 ? x[5] : tick;
        count = 6;
    } else if (same(wave, "SFFM") && n >= 2) {
        x[2] = x[2] > 0 ? x[2] : 1 / span;
        x[4] = x[4] > 0 ? x[4] : 1 / span;
        count = 5;
    } else if (same(wave, "PWL") && n >= 2) forever = again >= 0;
    else { refuse(r, "whose waveform could not be read"); return true; }
    write_word(&w, steady);
    write_word(&w, *steady ? " " : "");
    write_word(&w, same(wave, "SIN") && d->to == SPICE_LTSPICE ? "SINE(" : forever && d->to != SPICE_NGSPICE ? "PWL" : deck_text(d, "%s(", wave));
    for (int k = 0; k < count; k++) write_word(&w, deck_text(d, "%s%s", k ? " " : "", dig(r, x[k])));
    if (!forever || d->to == SPICE_NGSPICE) again = n > 0 ? INFINITY : 0;
    bool round = false;
    for (int k = 0; !count && k < n; k += 2) {
        if (!round && v[k] >= again) {
            write_word(&w, d->to == SPICE_LTSPICE ? " REPEAT FOREVER (" : " REPEAT FOREVER");
            round = true;
        }
        double t = round ? v[k] - again : v[k];
        write_word(&w, deck_text(d, forever && d->to == SPICE_PSPICE ? " (%s,%s)" : " %s %s", dig(r, t), dig(r, v[k + 1])));
    }
    write_word(&w, !forever ? ")" : d->to == SPICE_NGSPICE ? deck_text(d, ") r=%s", dig(r, start)) :
                   d->to == SPICE_LTSPICE ? ") ENDREPEAT" : " ENDREPEAT");
    deck_put(d, "=%s %s %s\t", r->name, a, b);
    deck_add(d, w.text, w.size);
    deck_put(d, "\n");
    return true;
}

static void source_line(const Row *r) {
    static const char *waves[] = {"SIN", "SINE", "PULSE", "PWL", "EXP", "SFFM"};
    static double v[DECK_TOKENS];
    Deck *d = r->d;
    bool amps = r->name[0] == 'I' || r->name[0] == 'i';
    const char *a = at_net(r, 1), *b = at_net(r, 2), *wave = NULL;
    double dc = 0, ac = 0, phase = 0, series = 0, beside = 0, again = -1, late = 0;
    bool has_ac = false, has_dc = false;
    int n = 0;
    for (int k = 3; k < r->n; k++) {
        const char *s = r->w[k];
        bool is_wave = false;
        for (size_t j = 0; j < sizeof waves / sizeof *waves; j++) is_wave = is_wave || same(s, waves[j]);
        if (k + 1 < r->n && !strcmp(r->w[k + 1], "=")) {
            if (same(s, "RSER")) num(r, k + 2, &series);
            else if (same(s, "CPAR")) num(r, k + 2, &beside);
            else if (same(s, "DC")) has_dc = num(r, k + 2, &dc);
            else if (same(s, "AC")) has_ac = num(r, k + 2, &ac);
            else if (wave && same(wave, "PWL") && same(s, "R") && num(r, k + 2, &again)) again = again >= 0 ? again : -1;
            else if (wave && same(wave, "PWL") && same(s, "TD") && num(r, k + 2, &late)) {
                for (int j = 0; j < n; j += 2) v[j] += late;
            }
            else leave(d, "%s of %s", s, r->name);
            k += 2;
        } else if (same(s, "DC")) { if (num(r, k + 1, &dc)) { has_dc = true; k++; } }
        else if (same(s, "AC")) {
            has_ac = true;
            ac = 1;
            if (num(r, k + 1, &ac)) k++;
            if (num(r, k + 1, &phase)) k++;
        } else if (is_wave) {
            if (wave) { refuse(r, "with two waveforms"); return; }
            wave = same(s, "SINE") ? "SIN" : s;
            if (same(wave, "PWL")) {
                k = corner_points(r, k + 1, v, &n, &again) - 1;
                if (k < 0) { refuse(r, "whose waveform could not be read"); return; }
            } else while (k + 1 < r->n && !(k + 2 < r->n && !strcmp(r->w[k + 2], "=")) && num(r, k + 1, &v[n])) k++, n++;
        } else if (same(s, "TRI")) {            /* this program's own */
            if (d->to) { refuse(r, "whose triangle wave is this program's own"); return; }
            deck_put(d, "%s %s %s", r->name, a, b);
            for (int j = 3; j < r->n; j++) deck_put(d, " %s", r->w[j]);
            deck_put(d, "\n");
            return;
        } else if (num(r, k, &dc)) {
            has_dc = true;
        } else {
            const char *f = strpbrk(s, "({[+-*/") ? formula(d, r->e, s, r->name) : NULL;
            if (f) { source_formula(r, r->name, a, b, amps, f); return; }
            leave(d, "%s of %s", s, r->name);
        }
    }
    if (wave && same(wave, "PULSE") && n > 6 && v[6] < 0) { refuse(r, "its period cannot be negative"); return; }
    if (!d->to && wave && has_dc) {
        double w0 = same(wave, "PWL") ? (n >= 2 ? v[1] : 0) : (n >= 1 ? v[0] : 0);
        if (fabs(dc - w0) > 1e-12) leave(d, "the DC value of %s, which differs from its waveform", r->name);
    }
    if (again >= 0) again += late;
    if (phase != 0 && !d->to) leave(d, "the AC phase of %s", r->name);
    if (series > 0 && !amps) {
        const char *inner = own_net(d, r->name, "r");
        resistor(r, "ser", inner, a, series);
        a = inner;
    }
    if (beside > 0) deck_put(d, "%s %s %s %s\n", own_part(d, 'C', r->name, "par"), a, b, dig(r, beside));
    double span = d->span > 0 ? d->span : 1e-3;
    const char *magnitude = has_ac ? deck_text(d, " AC %s", dig(r, ac)) : "";
    if (d->to) {
        const char *sweep = !has_ac ? "" : deck_text(d, "%s%s", magnitude, phase != 0 ? deck_text(d, " %s", dig(r, phase)) : "");
        const char *steady = wave && dc == 0 ? sweep + (*sweep == ' ') : deck_text(d, "DC %s%s", dig(r, dc), sweep);
        if (!wave) { deck_put(d, "=%s %s %s\t%s\n", r->name, a, b, steady); return; }
        if (keep_source(r, a, b, steady, wave, v, n, again, span)) return;
    }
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
        if (d->to) deck_put(d, "=%s %s %s\tDC 0%s%s\n", own_part(d, amps ? 'I' : 'V', r->name, "ac"), a, amps ? b : inner, magnitude,
                            phase != 0 ? deck_text(d, " %s", dig(r, phase)) : "");
        else if (amps) beside_ac(r, a, b, ac);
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
    int count = 0, pick[20] = {0}, degree = 0;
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
            if (++degree > 20) return NULL;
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
    bool was_laplace = d->laplace;
    d->laplace = true;
    rewrite(d, r->e, text, &w, NULL, NULL, 0);
    d->laplace = was_laplace;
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
        anchor(d, r->name, what, state);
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
    } else if ((r->n > 6 && same(r->w[3], "TABLE")) ||
               (volts_in && r->n > 7 && same(r->w[5], "TABLE"))) {
        bool four_node = volts_in && r->n > 7 && same(r->w[5], "TABLE");
        int k = four_node ? (!strcmp(r->w[6], "=") ? 7 : 6) : (!strcmp(r->w[4], "=") ? 5 : 4);
        const char *in = four_node ? deck_text(d, "V(%s,%s)", at_net(r, 3), at_net(r, 4))
                                   : formula(d, r->e, r->w[k++], r->name);
        if (!in) return;
        if (!four_node && k < r->n && !strcmp(r->w[k], "=")) k++;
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
        double many = 1;
        if (amps) {
            pair(r, 4 + each, "M", &many);
            if (!(many > 0)) { leave(d, "the size %g of %s", many, r->name); many = 1; }
        } else if (pair(r, 4 + each, "M", &many) && many != 1) {
            leave(d, "M=%g of %s", many, r->name);
        }
        if (kind == 'G') {
            deck_put(d, "%s %s %s %s %s %s\n", r->name, a, b, at_net(r, 3), at_net(r, 4), dig(r, gain * many));
            return;
        }
        f = volts_in ? deck_text(d, "%s*V(%s,%s)", dig(r, gain), at_net(r, 3), at_net(r, 4))
                     : deck_text(d, "%s*I(%s)", dig(r, gain * many), part(d, r->e, r->w[3]));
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
    double on = of(d, &c, "RON", 1), off = of(d, &c, "ROFF", 1e6), up, down, middle, half;
    bool ramp = given(c.m->params, by_current ? "ION" : "VON") || same(c.m->type, "VSWITCH") || same(c.m->type, "ISWITCH");
    if (given(c.m->params, by_current ? "IT" : "VT") && !given(c.m->params, by_current ? "ION" : "VON")) ramp = false;
    if (ramp) {
        up = of(d, &c, by_current ? "ION" : "VON", by_current ? 1e-3 : 1);
        down = of(d, &c, by_current ? "IOFF" : "VOFF", 0);
        middle = up;
        half = 0;
    } else {
        middle = of(d, &c, by_current ? "IT" : "VT", 0);
        half = of(d, &c, by_current ? "IH" : "VH", 0);
        ramp = half < 0;
        up = middle + fabs(half);
        down = middle - fabs(half);
    }
    double wait = of(d, &c, "TD", 0);
    tell(d, &c);
    c.m->kept = true;
    if (!d->to && r->n > at + 1 && same(r->w[at + 1], "ON")) leave(d, "the ON state of %s", r->name);
    if (!(on > 0) || !(off > 0)) { refuse(r, "whose resistance is not above zero"); return; }
    if (wait > 0) {             /* it acts on what the control was a while ago */
        const char *now = own_net(d, r->name, "now");
        source_formula(r, own_part(d, 'B', r->name, "now"), now, "0", false, seen);
        seen = deck_text(d, "V(%s)", later(r, now, "late", wait));
    }
    if (d->to && !(ramp && up != down && (d->to != SPICE_PSPICE || by_current || wait > 0))) {
        const char *nets = by_current ? "" : some_nets(r, 3, 4);
        if (by_current || wait > 0) {
            const char *control = own_net(d, r->name, "c");
            source_formula(r, own_part(d, 'B', r->name, "ctl"), control, "0", false, seen);
            nets = deck_text(d, " %s 0", control);
        }
        const char *name = deck_text(d, "%s%s", toupper((unsigned char)r->name[0]) == 'S' ? "" : "S", r->name);
        bool slope = ramp && up != down;
        const char *card = keep_switch(d, c.m->name, on, off, slope, slope ? up : middle, slope ? down : fabs(half));
        deck_put(d, "=%s%s%s\t%s\n", name, some_nets(r, 1, 2), nets, card);
        return;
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
    const char *xname = fit(d, deck_text(d, "X%s", r->name), MAX_LABEL_LEN, "X");
    deck_put(d, "%s %s %s %s ANALOG_SWITCH VON %s VOFF %s RON %s ROFF %s\n",
             xname, a, b, control, dig(r, up + shift), dig(r, down + shift),
             dig(r, on), dig(r, off));
    if (strcmp(xname + 1, r->name) != 0) add_param(d, &d->xmap, NULL, xname, r->name);
}

/* Flicker noise: KF I^AF / f. M devices side by side share the current, and each makes its own. An AREA does not count. */
static void flicker_words(const Row *r, const Card *c) {
    double kf = of(r->d, c, "KF", 0), af = of(r->d, c, "AF", 1), many = 1;
    pair(r, 4, "M", &many);
    if (kf > 0 && isfinite(kf) && af >= 0 && many > 0)
        deck_put(r->d, " KF %s AF %s", dig(r, kf * pow(many, 1 - af)), dig(r, fmax(1e-9, af)));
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
             dig(r, size * of(d, c, "CJO", 0)),
             dig(r, of(d, c, "VJ", 1)), dig(r, fmin(.99, of(d, c, "M", .5))),
             dig(r, of(d, c, "TT", 0)), dig(r, of(d, c, "EG", 1.11)), dig(r, of(d, c, "XTI", 3)),
             dig(r, of(d, c, "TNOM", d->nominal)));
    if (!isfinite(bv)) of(d, c, "IBV", 0);
    if (isfinite(bv) && bv > 0)
        deck_put(d, " BV %s IBV %s NBV %s", dig(r, bv), dig(r, size * of(d, c, "IBV", 1e-10)), dig(r, of(d, c, "NBV", 1)));
    double soft = of(d, c, "IBVL", 0), slope = of(d, c, "NBVL", 1), t1 = of(d, c, "TBV1", 0), t2 = of(d, c, "TBV2", 0);
    if (bv > 0 && isfinite(bv)) t1 -= of(d, c, "TCV", 0) / bv;
    if (isfinite(bv) && bv > 0 && soft > 0) deck_put(d, " IBVL %s NBVL %s", dig(r, size * soft), dig(r, slope));
    if (isfinite(bv) && bv > 0 && (t1 != 0 || t2 != 0)) deck_put(d, " TBV1 %s TBV2 %s", dig(r, t1), dig(r, t2));
    if (isfinite(ikf) && ikf > 0) deck_put(d, " IKF %s", dig(r, size * ikf));
    double isr = of(d, c, "ISR", 0);
    if (isr > 0) deck_put(d, " ISR %s NR %s", dig(r, size * isr), dig(r, of(d, c, "NR", 2)));
    if (same(c->m->type, "D")) flicker_words(r, c);       /* on the card of a MOSFET it is the channel's */
    deck_put(d, "%s\n", held_at(r, c));
}

/* A straight line that starts at u = 0, or bends into it over `soft` volts */
static const char *corner(const Row *r, const char *u, double soft, double ohms) {
    if (!(soft > 0)) return deck_text(r->d, "max(0,%s)/%s", u, dig(r, ohms));
    return deck_text(r->d, "(min(max(0,%s),%s)**2/%s+max(0,%s-%s))/%s", u, dig(r, soft), dig(r, 2 * soft), u, dig(r, soft),
                     dig(r, ohms));
}

/* ngspice takes a bare number for the name of a model, and its AREA leaves IBV as it is. */
static const char *size_word(const Row *r, double size) {
    if (size == 1) return "";
    return deck_text(r->d, r->d->to == SPICE_NGSPICE ? " M=%s" : " %s", dig(r, size));
}

static double times(const Row *r, int k) {
    double area = 1, many = 1, v;
    if (!before_equals(r, k) && num(r, k, &v)) area = v;
    pair(r, k, "AREA", &area);
    pair(r, k, "M", &many);
    if (area * many > 0) return area * many;
    leave(r->d, "the size %g of %s", area * many, r->name);
    return 1;
}

static void diode_line(const Row *r) {
    Deck *d = r->d;
    Card c;
    const char *a = at_net(r, 1), *k = at_net(r, 2);
    if (r->n < 4) return;
    bool card = find_model(r->e, r->w[3], &c);
    if (!card && !d->to) {
        if (netlist_own_name('D', r->w[3])) { own_device(r, 2, 3, "area pj off ic temp dtemp"); return; }
        leave(d, "model %s, so %s is an ordinary diode", r->w[3], r->name);
        deck_put(d, "%s %s %s DIODE\n", r->name, a, k);
        return;
    }
    double size = times(r, 4);
    if (!card) {
        leave(d, "model %s, which the file does not have", r->w[3]);
        deck_put(d, "=%s %s %s\t%s%s\n", r->name, a, k, r->w[3], size_word(r, size));
        return;
    }
    if (given(c.m->params, "RON") && !given(c.m->params, "IS")) {
        /* Straight lines: off, on past Vfwd, and on backwards past Vrev */
        double many = 1;
        pair(r, 4, "M", &many);         /* its area changes nothing */
        if (!(many > 0)) many = 1;
        double ron = of(d, &c, "RON", 1) / many, roff = of(d, &c, "ROFF", 1e12) / many, fwd = of(d, &c, "VFWD", 0);
        double rev = of(d, &c, "VREV", INFINITY), rrev = of(d, &c, "RREV", ron * many) / many;
        double soft = of(d, &c, "EPSILON", 0), rsoft = of(d, &c, "REVEPSILON", 0);
        const char *f = deck_text(d, "V(%s,%s)/%s+%s", a, k, dig(r, roff),
                                  corner(r, deck_text(d, "V(%s,%s)-%s", a, k, dig(r, fwd)), soft, ron));
        if (isfinite(rev)) f = deck_text(d, "%s-%s", f, corner(r, deck_text(d, "-V(%s,%s)-%s", a, k, dig(r, rev)), rsoft, rrev));
        source_formula(r, r->name, a, k, true, f);
        tell(d, &c);
        return;
    }
    if (d->to) {
        CardUse use = keep_card(d, &c, CARD_D);
        deck_put(d, "=%s %s %s\t%s%s%s\n", r->name, a, k, use.name, size_word(r, size), use.more);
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
    if (r->n > 5 && !before_equals(r, 5) && !find_model(r->e, r->w[4], &c) && !netlist_own_name('Q', r->w[4]) &&
        (find_model(r->e, r->w[5], &c) || netlist_own_name('Q', r->w[5]))) at = 5;
    if (r->n <= at) return;
    const char *col = at_net(r, 1), *b = at_net(r, 2), *e = at_net(r, 3), *under = at == 5 ? at_net(r, 4) : "0";
    if (d->to) {
        bool have = find_model(r->e, r->w[at], &c);
        if (have && !same(c.m->type, "NPN") && !same(c.m->type, "PNP") && !same(c.m->type, "LPNP")) {
            refuse(r, "whose model is not a transistor");
            return;
        }
        if (!have) leave(d, "model %s, which the file does not have", r->w[at]);
        CardUse use = have ? keep_card(d, &c, CARD_Q) : (CardUse){r->w[at], ""};
        double size = times(r, at + 1);
        const char *under_it = at < 5 ? "" : d->to == SPICE_PSPICE && !isdigit((unsigned char)under[0]) ? deck_text(d, " [%s]", under)
                                                                                                   : deck_text(d, " %s", under);
        deck_put(d, "=%s%s%s\t%s%s%s\n", r->name, some_nets(r, 1, 3), under_it, use.name,
                 size_word(r, size), use.more);
        return;
    }
    if (!find_model(r->e, r->w[at], &c)) {
        if (!netlist_own_name('Q', r->w[at])) leave(d, "model %s, so %s is an ordinary transistor", r->w[at], r->name);
        own_device(r, 3, at, "area areab areac m off ic temp dtemp");
        return;
    }
    bool pnp = same(c.m->type, "PNP") || same(c.m->type, "LPNP");
    if (!pnp && !same(c.m->type, "NPN")) { refuse(r, "whose model is not a transistor"); return; }
    double size = times(r, at + 1), rb = of(d, &c, "RB", 0) / size, rc = of(d, &c, "RC", 0) / size, re = of(d, &c, "RE", 0) / size;
    double is = of(d, &c, "IS", 1e-16), cjs = of(d, &c, "CJS", 0) * size;
    double cjc = size * of(d, &c, "CJC", 0), within = fmin(1, fmax(0, of(d, &c, "XCJC", 1)));
    double vjc = of(d, &c, "VJC", .75);
    double mjc = fmax(1e-9, of(d, &c, "MJC", .33)), tnom = of(d, &c, "TNOM", d->nominal);
    bool outer = within < 1 && cjc > 0 && rb > 0;       /* part of CJC sits outside RB */
    const char *pin = b;
    rb *= warm(d, &c, "TRB1", "TRB2");
    rc *= warm(d, &c, "TRC1", "TRC2");
    re *= warm(d, &c, "TRE1", "TRE2");
    if (re > 0) { const char *in = own_net(d, r->name, "e"); resistor(r, "e", in, e, re); e = in; }
    if (rc > 0 && (!(rb > 0) || outer || cjs > 0)) { const char *in = own_net(d, r->name, "c"); resistor(r, "c", col, in, rc); col = in; rc = 0; }
    double vaf = of(d, &c, "VAF", 0), var = of(d, &c, "VAR", 0);
    double ikf = of(d, &c, "IKF", 0), ikr = of(d, &c, "IKR", 0);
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
             dig(r, size * of(d, &c, "CJE", 0)), dig(r, of(d, &c, "VJE", .75)),
             dig(r, fmax(1e-9, of(d, &c, "MJE", .33))), dig(r, outer ? within * cjc : cjc),
             dig(r, vjc), dig(r, mjc), dig(r, of(d, &c, "TF", 0)),
             dig(r, of(d, &c, "XTF", 0)), dig(r, FIN(of(d, &c, "VTF", 0))), dig(r, size * FIN(of(d, &c, "ITF", 0))),
             dig(r, of(d, &c, "TR", 0)), dig(r, of(d, &c, "EG", 1.11)), dig(r, of(d, &c, "XTI", 3)), dig(r, of(d, &c, "XTB", 0)),
             dig(r, of(d, &c, "TNOM", d->nominal)));
    double irb = of(d, &c, "IRB", 0), nk = of(d, &c, "NK", 0);
    if (isfinite(irb) && irb > 0) deck_put(d, " IRB %s", dig(r, size * irb));
    if (nk > 0) deck_put(d, " NK %s", dig(r, nk));
    flicker_words(r, &c);
    deck_put(d, "\n");
    double inst_t, inst_dt;
    if (pair(r, at + 1, "TEMP", &inst_t) && fabs(inst_t - d->celsius) > 1e-6) leave(d, "TEMP=%g of %s", inst_t, r->name);
    if (pair(r, at + 1, "DTEMP", &inst_dt) && inst_dt != 0) leave(d, "DTEMP=%g of %s", inst_dt, r->name);
    /* Without a saturation current a junction only stores */
    if (outer)
        deck_put(d, "%s %s %s DIODE IS 0 N 1 CJO %s VJ %s M %s TNOM %s\n", own_part(d, 'D', r->name, "bx"),
                 pnp ? col : pin, pnp ? pin : col, dig(r, (1 - within) * cjc), dig(r, vjc), dig(r, mjc), dig(r, tnom));
    if (cjs > 0) {
        bool side = same(c.m->type, "LPNP");
        const char *of_net = side ? b : col;
        deck_put(d, "%s %s %s DIODE IS %s N %s CJO %s VJ %s M %s TNOM %s\n", own_part(d, 'D', r->name, "sub"),
                 pnp && !side ? of_net : under, pnp && !side ? under : of_net,
                 dig(r, size * of(d, &c, "ISS", 0)), dig(r, of(d, &c, "NS", 1)), dig(r, cjs),
                 dig(r, of(d, &c, "VJS", .75)),
                 dig(r, of(d, &c, "MJS", 0)), dig(r, tnom));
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

/* A BSIM4 transistor is one part, and its card goes to the model as it is written (bsim4_part.h). All
   transistors of a card share its text. What the card says that BSIM4 has no name for is left out and named. */
static void bsim4_line(const Row *r, const Card *c, int at, bool p) {
    Deck *d = r->d;
    char why[160];
    VaId text = va_keep(BSIM4_TEXT, "bsim4.va", NULL, NULL, why, sizeof why);
    double many = 1, v;
    const char *own = "";
    for (int k = at + 1; k + 2 < r->n; k++) {
        if (strcmp(r->w[k + 1], "=")) continue;
        if (!num(r, k + 2, &v) || !(same(r->w[k], "M") || bsim4_knows(r->w[k]))) leave(d, "%s of %s", r->w[k], r->name);
        else if (same(r->w[k], "M")) many = v;
        else own = deck_text(d, "%s %s=%s", own, r->w[k], dig(r, v));
        k += 2;
    }
    size_t size = 96 + strlen(own), used;
    for (const Param *q = c->m->params; q; q = q->next) size += strlen(q->name) + strlen(q->text) + 32;
    char *card = text ? malloc(size) : NULL;
    if (!card) { refuse(r, "for which there is no room"); return; }
    used = (size_t)snprintf(card, size, "TYPE=%d TNOM=%s", p ? -1 : 1, dig(r, of(d, c, "TNOM", d->nominal)));
    for (Param *q = c->m->params; q; q = q->next) {
        /* The channel is that of NMOS or PMOS: a TYPE beside it is for a reader */
        if (given(c->m->params, q->name) != q || same(q->name, "LEVEL") || same(q->name, "TNOM") || same(q->name, "TYPE") || !bsim4_knows(q->name)) continue;
        if (same(q->name, "VERSION")) {         /* 4.8.3 is a name and no number */
            size_t n = strspn(q->text, "0123456789.");
            if (n && !q->text[n]) used += (size_t)snprintf(card + used, size - used, " VERSION=%s", q->text);
            q->used = true;
            continue;
        }
        v = of(d, c, q->name, NAN);                                      /* names what it cannot read, all but "inf" */
        if (isinf(v)) leave(d, "%s of model %s", q->name, c->m->name);
        if (isfinite(v)) used += (size_t)snprintf(card + used, size - used, " %s=%s", q->name, dig(r, v));
    }
    if (strlen(own) >= sizeof ((Component *)0)->props.va.given) {       /* more than a part has room for: a card of its own */
        snprintf(card + used, size - used, "%s", own);
        own = "";
    }
    if (!(many > 0)) refuse(r, "of which there are none");
    else deck_put(d, "%s %s %s %s %s VA %s FROM %llx SET %llx%s M %s\n", own_part(d, 'N', r->name, "va"), at_net(r, 1), at_net(r, 2),
                  at_net(r, 3), at_net(r, at == 5 ? 4 : 3), BSIM4_MODULE, text, va_keep_settings(card), own, dig(r, many));
    free(card);
    tell(d, c);
}

static void keep_mosfet(const Row *r, int at) {
    Deck *d = r->d;
    Card c;
    if (!find_model(r->e, r->w[at], &c)) {
        leave(d, "model %s, which the file does not have", r->w[at]);
        deck_put(d, "=%s%s\t%s%s\n", r->name, some_nets(r, 1, at - 1), r->w[at],
                 some_pairs(r, at + 1, "l w ad as pd ps nrd nrs m", ""));
        return;
    }
    bool power = same(c.m->type, "VDMOS");
    if (!power && !same(c.m->type, "NMOS") && !same(c.m->type, "PMOS")) { refuse(r, "whose model is not a MOSFET"); return; }
    if (power && d->to == SPICE_PSPICE) { refuse(r, "a VDMOS transistor, which PSpice does not have"); return; }
    double level = power ? 0 : of(d, &c, "LEVEL", 1), w = 0, l = 0;
    const char *dr = at_net(r, 1), *g = at_net(r, 2), *s = at_net(r, 3), *b = at == 5 ? at_net(r, 4) : s;
    const char *takes = d->to == SPICE_NGSPICE ? "l w ad as pd ps nrd nrs m" : "l w ad as pd ps nrd nrs nrg nrb m";
    const char *pairs = some_pairs(r, at + 1, takes, "");
    if (d->to == SPICE_NGSPICE && level >= 1 && level <= 3) {       /* its cards do not have these */
        double many = 1, x, narrow = level < 3 ? of(d, &c, "WD", 0) : 0;
        pair(r, at + 1, "M", &many);
        if ((x = of(d, &c, "RDS", 0)) > 0 && isfinite(x)) resistor(r, "ds", dr, s, x / many);
        if ((x = of(d, &c, "RG", 0)) > 0) { const char *in = own_net(d, r->name, "g"); resistor(r, "g", g, in, x / many); g = in; }
        if ((x = of(d, &c, "RB", 0)) > 0) { const char *in = own_net(d, r->name, "b"); resistor(r, "b", b, in, x / many); b = in; }
        if (of(d, &c, "RSH", 0) > 0)    /* one square each where the line does not say, and nothing in the others */
            for (int k = 0; k < 2; k++) if (!pair(r, at + 1, k ? "NRS" : "NRD", &x)) pairs = deck_text(d, "%s %s=0", pairs, k ? "NRS" : "NRD");
        if (narrow != 0) {
            const char *squares = strstr(pairs, " NRD=0") ? strstr(pairs, " NRD=0") : strstr(pairs, " NRS=0");
            w = of(d, &c, "W", 1e-4);
            pair(r, at + 1, "W", &w);
            pair(r, at + 1, "L", &l);
            pairs = deck_text(d, " W=%s%s", dig(r, w - 2 * narrow), some_pairs(r, at + 1, takes, "w"));
            if (squares && !strstr(pairs, squares)) pairs = deck_text(d, "%s%s", pairs, squares);
        }
    }
    CardUse use = keep_card(d, &c, power ? CARD_V : CARD_M1);
    deck_put(d, "=%s %s %s %s%s%s\t%s%s%s\n", r->name, dr, g, s, power ? "" : " ", power ? "" : b, use.name, pairs, use.more);
}

/* The threshold and the surface potential of a card for `tnom` at another temperature, both in celsius. The potential
   follows the band gap of silicon, and the threshold follows the potential and the gap. */
static double warm_threshold(double vto, double gamma, double *phi, double tnom, double celsius, bool p) {
    double hot = celsius + 273.15, cold = tnom + 273.15, ratio = hot / cold;
    double before = 1.16 - 7.02e-4 * cold * cold / (cold + 1108), gap = 1.16 - 7.02e-4 * hot * hot / (hot + 1108);
    double now = fmax(.01, (*phi - before) * ratio + gap - 3 * 8.617333262e-5 * hot * log(ratio));
    double shift = gamma * (sqrt(now) - sqrt(*phi)) + (now - *phi) / 2;
    *phi = now;
    return vto + (p ? -shift : shift) + (before - gap) / 2;
}

static void mosfet_line(const Row *r) {
    Deck *d = r->d;
    Card c;
    int at = 4;
    if (r->n > 5 && (same(r->w[5], "BSIM3N") || same(r->w[5], "BSIM3P") || same(r->w[5], "GATEN") || same(r->w[5], "GATEP"))) {
        own_words(r, 4, 5, 0);
        return;
    }
    if (r->n > 5 && !before_equals(r, 5) && find_model(r->e, r->w[5], &c)) at = 5;
    else if (r->n > 5 && !find_model(r->e, r->w[4], &c) && !netlist_own_name('M', r->w[4]) && netlist_own_name('M', r->w[5])) at = 5;
    if (r->n <= at) return;
    if (d->to) { keep_mosfet(r, at); return; }
    const char *dr = at_net(r, 1), *g = at_net(r, 2), *s = at_net(r, 3), *b = at == 5 ? at_net(r, 4) : s;
    const char *top = dr, *low = s;
    double w = 100e-6, l = 100e-6, many = 1, steep = 1;
    if (!find_model(r->e, r->w[at], &c)) {
        if (!netlist_own_name('M', r->w[at])) leave(d, "model %s, so %s is an ordinary MOSFET", r->w[at], r->name);
        own_device(r, 3, at, "ad as pd ps nrd nrs nrg nrb m off ic temp dtemp");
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
    if ((level == 14 || level == 54 || level == 8) && (p || same(c.m->type, "NMOS"))) {
        bsim4_line(r, &c, at, p);
        return;
    }
    if ((!power && !p && !same(c.m->type, "NMOS")) || (!power && !(level >= 1 && level <= 3))) {
        refuse(r, deck_text(d, "whose model %s is of a kind not built here (level %g)", c.m->name, level));
        return;
    }
    if (level == 2 && !power) leave(d, "what is special to LEVEL=2 in model %s: it is worked as LEVEL=1", c.m->name);
    pair(r, at + 1, "M", &many);
    w = of(d, &c, "W", w);
    l = of(d, &c, "L", l);
    pair(r, at + 1, "W", &w);
    pair(r, at + 1, "L", &l);
    double under_gate = of(d, &c, "LD", 0);
    l -= 2 * under_gate;
    w -= 2 * of(d, &c, "WD", 0);
    if (power) w = l = 1e-6;
    if (!(l > 0) || !(w > 0)) { refuse(r, "whose channel has no size"); return; }
    double tox = of(d, &c, "TOX", level > 1 ? 1e-7 : 0), kp = of(d, &c, "KP", power ? 1 : 2e-5);
    const char *mobility = "UO";
    if (!given(c.m->params, "KP") && said(&c, mobility) && tox > 0)
        kp = of(d, &c, mobility, 600) * 1e-4 * 3.9 * 8.854187817e-12 / tox;
    double vto = of(d, &c, "VTO", 0);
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
    double tnom = of(d, &c, "TNOM", d->nominal), slope = 0, wet = phi;
    double inst_celsius = d->celsius, inst_dtemp = 0;
    if (!pair(r, at + 1, "TEMP", &inst_celsius) && pair(r, at + 1, "DTEMP", &inst_dtemp)) inst_celsius += inst_dtemp;
    if (!power) {               /* the part has a slope for it, taken from here to the temperature of the file */
        double to = fabs(inst_celsius - tnom) > 1 ? inst_celsius : tnom + 1;
        slope = (warm_threshold(vto, gamma, &wet, tnom, to, p) - vto) / (to - tnom);
        if (p) slope = -slope;
        if (to != inst_celsius) wet = phi;
    }
    const char *gate = g;
    /* A body of its own, a doping, the depth of the wells, the edges of a narrow channel or the current below the threshold */
    VaId whole = 0;
    if (level == 3 && !power && ((gamma > 0 && strcmp(b, low)) || (doping > 0 && (of(d, &c, "KAPPA", .2) > 0 || of(d, &c, "XJ", 0) > 0)) ||
                                 of(d, &c, "DELTA", 0) != 0 || of(d, &c, "NFS", 0) > 0)) {
        char why[160];
        whole = va_keep(LEVEL3_TEXT, "level3.va", NULL, NULL, why, sizeof why);
    }
    if (whole) {
        static const struct { const char *name; double usual; } same_name[] = {
            {"VMAX", 0}, {"THETA", 0}, {"ETA", 0}, {"KAPPA", .2}, {"DELTA", 0}, {"XJ", 0}, {"NSUB", 0}, {"NFS", 0}};
        const char *card = deck_text(d, "TYPE=%d LD=%s KP=%s VTO=%s GAMMA=%s PHI=%s TOX=%s UO=%s TNOM=%s", p ? -1 : 1,
                                     dig(r, under_gate), dig(r, kp), dig(r, vto), dig(r, gamma), dig(r, phi), dig(r, tox),
                                     dig(r, of(d, &c, mobility, 600)), dig(r, of(d, &c, "TNOM", d->nominal)));
        for (size_t j = 0; j < sizeof same_name / sizeof *same_name; j++) {
            double x = of(d, &c, same_name[j].name, same_name[j].usual);
            if (x != same_name[j].usual) card = deck_text(d, "%s %s=%s", card, same_name[j].name, dig(r, x));
        }
        deck_put(d, "%s %s %s %s %s VA %s FROM %llx SET %llx W %s L %s M %s%s\n", own_part(d, 'N', r->name, "va"), top, g, low, b,
                 LEVEL3_MODULE, whole, va_keep_settings(card), dig(r, w), dig(r, l), dig(r, many), held_at(r, &c));
    }
    if (!whole && gamma > 0 && strcmp(b, low)) {
        /* A body away from the source moves the threshold. A voltage in series with the gate does the same. Where the
           body is above the source, the root goes on as a straight line to zero. */
        const char *back = p ? deck_text(d, "V(%s)-max(V(%s),V(%s))", b, low, top)
                             : deck_text(d, "min(V(%s),V(%s))-V(%s)", low, top, b);
        gate = own_net(d, r->name, "b");
        source_formula(r, own_part(d, 'B', r->name, "body"), gate, g, false,
                       deck_text(d, "%s*(sqrt(%s+max(0,%s))+max(%s,min(0,%s)/%s)-%s)", dig(r, p ? gamma : -gamma), dig(r, wet),
                                 back, dig(r, -sqrt(wet)), back, dig(r, 2 * sqrt(wet)), dig(r, sqrt(wet))));
    }
    double area, cgs = of(d, &c, "CGSO", 0) * w, cgd = of(d, &c, "CGDO", 0) * w, cgd0 = 0;
    double theta = of(d, &c, "THETA", 0), leak = of(d, &c, "RDS", 0);
    if (!whole) {
        deck_put(d, "%s %s %s %s %s W %s L %s KP %s VTH %s LAMBDA %s TNOM %s", r->name, top, gate, low, p ? "PMOS" : "NMOS",
                 dig(r, w * many), dig(r, l), dig(r, kp), dig(r, vto),
                 dig(r, level == 3 && !power ? 0 : of(d, &c, "LAMBDA", 0)), dig(r, of(d, &c, "TNOM", d->nominal)));
        if (theta > 0) deck_put(d, " THETA %s", dig(r, theta));
        if (!power) deck_put(d, " VTOTC %s", dig(r, slope));
    }
    if (whole) of(d, &c, "LAMBDA", 0);
    else if (level == 3 && !power) {
        double top = of(d, &c, "VMAX", 0), eta = of(d, &c, "ETA", 0), speed = of(d, &c, mobility, 600) * 1e-4;
        if (top > 0) deck_put(d, " VSATL %s", dig(r, l * top / speed));
        if (gamma > 0) deck_put(d, " FBODY %s", dig(r, gamma / (4 * sqrt(wet))));
        if (eta > 0 && tox > 0) deck_put(d, " SIGMA %s", dig(r, eta * 8.15e-22 / (3.9 * 8.854214871e-12 / tox * l * l * l)));
        if (!(doping > 0)) { of(d, &c, "KAPPA", 0); of(d, &c, "XJ", 0); }     /* no doping, no size of what they change */
    } else if (!power) { of(d, &c, "VMAX", 0); of(d, &c, "ETA", 0); }
    if (said(&c, "VTO")) of(d, &c, "TPG", 0);   /* only for a VTO left out */
    if (power) {
        cgs = of(d, &c, "CGS", 0);
        cgd0 = of(d, &c, "CGDMAX", 0);
        cgd = of(d, &c, "CGDMIN", 0);
        steep = of(d, &c, "A", 1);
        double vtotc = of(d, &c, "VTOTC", 0);
        deck_put(d, " VTOTC %s", dig(r, p ? -vtotc : vtotc));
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
    bool apart = whole || (!power && strcmp(b, low) && (tox > 0 || cgb > 0));   /* its body gets a part of the gate's charge */
    if (!apart) cgs += cgb;
    if (whole) ;
    else if (apart) deck_put(d, " CGS 0 CGD 0");
    else if (tox > 0 && !power)
        deck_put(d, " TOX %s CGSO %s CGDO %s GAMMA %s PHI %s", dig(r, tox), dig(r, cgs / w), dig(r, cgd / w), dig(r, gamma), dig(r, wet));
    else deck_put(d, " CGS %s CGD %s", dig(r, cgs * many), dig(r, cgd * many));
    if (!whole && gamma > 0 && !power && !(tox > 0) && !strcmp(b, low)) deck_put(d, " GAMMA %s PHI %s", dig(r, gamma), dig(r, wet));
    if (power && cgd0 > cgd) deck_put(d, " CGD0 %s ACGD %s", dig(r, cgd0 * many), dig(r, steep));
    if (!whole && !power) {
        /* It counts for each area of gate. Where TOX is not in the line, the part has an oxide of 10 nm of its own. */
        double kf = of(d, &c, "KF", 0), af = of(d, &c, "AF", 1);
        if (kf > 0 && isfinite(kf) && af >= 0)
            deck_put(d, " KF %s AF %s", dig(r, !apart && tox > 0 ? kf : kf * (tox > 0 ? tox : 1e-7) / 1e-8), dig(r, fmax(1e-9, af)));
    }
    if (!whole) deck_put(d, "%s\n", held_at(r, &c));
    if (apart)
        deck_put(d, "%s %s %s %s %s %s W %s L %s M %s TOX %s VTO %s GAMMA %s PHI %s CGSO %s CGDO %s CGBO %s\n",
                 own_part(d, 'M', r->name, "gate"), top, g, low, b, p ? "GATEP" : "GATEN", dig(r, w), dig(r, l), dig(r, many),
                 dig(r, tox > 0 ? tox : 1), dig(r, vto + (p ? -slope : slope) * (d->celsius - tnom)), dig(r, gamma), dig(r, wet), dig(r, cgs / w), dig(r, cgd / w), dig(r, cgb / l));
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
    if (!d->to && r->n > 4 && !find_model(r->e, r->w[4], &c) && (same(r->w[4], "NJF") || same(r->w[4], "PJF"))) {
        own_device(r, 3, 4, "area m off ic temp dtemp");
        return;
    }
    if (r->n < 5 || !find_model(r->e, r->w[4], &c) || (!same(c.m->type, "NJF") && !same(c.m->type, "PJF"))) {
        refuse(r, "a JFET with no model");
        return;
    }
    if (d->to) {
        CardUse use = keep_card(d, &c, CARD_J);
        deck_put(d, "=%s%s\t%s%s%s\n", r->name, some_nets(r, 1, 3), use.name, size_word(r, times(r, 5)), use.more);
        return;
    }
    bool p = same(c.m->type, "PJF");
    double size = times(r, 5), vto = of(d, &c, "VTO", -2), beta = of(d, &c, "BETA", 1e-4) * size;
    double inst_celsius = d->celsius, inst_dtemp = 0;
    if (!pair(r, 5, "TEMP", &inst_celsius) && pair(r, 5, "DTEMP", &inst_dtemp)) inst_celsius += inst_dtemp;
    double off = inst_celsius - of(d, &c, "TNOM", d->nominal);
    vto += off * of(d, &c, "VTOTC", 0);
    beta *= pow(1.01, off * of(d, &c, "BETATCE", 0));
    double rd = of(d, &c, "RD", 0) / size, rs = of(d, &c, "RS", 0) / size;
    const char *dr = at_net(r, 1), *g = at_net(r, 2), *s = at_net(r, 3);
    if (rd > 0) { const char *in = own_net(d, r->name, "d"); resistor(r, "d", dr, in, rd); dr = in; }
    if (rs > 0) { const char *in = own_net(d, r->name, "s"); resistor(r, "s", in, s, rs); s = in; }
    bool on = vto < 0;
    deck_put(d, "%s %s %s %s %s %s %s %s %s LAMBDA %s BARE 1", r->name, dr, g, s, p ? "PJF" : "NJF", on ? "IDSS" : "BETA",
             dig(r, on ? beta * vto * vto : beta), on ? "VP" : "VTO", dig(r, vto), dig(r, of(d, &c, "LAMBDA", 0)));
    flicker_words(r, &c);
    deck_put(d, "\n");
    for (int k = 0; k < 2; k++) {
        const char *other = k ? s : dr;
        deck_put(d, "%s %s %s DIODE IS %s N %s CJO %s VJ %s M %s TNOM %s", own_part(d, 'D', r->name, k ? "gs" : "gd"),
                 p ? other : g, p ? g : other, dig(r, size * of(d, &c, "IS", 1e-14)), dig(r, of(d, &c, "N", 1)),
                 dig(r, size * of(d, &c, k ? "CGS" : "CGD", 0)), dig(r, of(d, &c, "PB", 1)), dig(r, of(d, &c, "M", .5)),
                 dig(r, of(d, &c, "TNOM", d->nominal)));
        double isr = size * of(d, &c, "ISR", 0), nr = of(d, &c, "NR", 2), xti = of(d, &c, "XTI", 3);
        if (isr > 0) deck_put(d, " ISR %s NR %s", dig(r, isr), dig(r, nr));
        deck_put(d, " XTI %s", dig(r, xti));
        deck_put(d, "\n");
    }
    tell(d, &c);
}

static void line_line(const Row *r) {
    double z0 = 0, td = 0, f = 0, nl = .25, v;
    int ic = 1;
    while (ic < r->n && !(same(r->w[ic], "IC") && (before_equals(r, ic) || ic == r->n - 2))) ic++;
    bool own = r->n == 5 || (ic == 5 && r->n == (before_equals(r, 5) ? 8 : 7));
    /* T1 near far 50 5n, and an IC after that: this program's own way, whose two ends share a return */
    own = own && num(r, 3, &z0) && num(r, 4, &td) && z0 > 0 && td > 0;
    if (!own || r->d->to) {
        bool some = false;
        for (int k = before_equals(r, ic) ? ic + 2 : ic + 1; k < r->n && !before_equals(r, k) && num(r, k, &v); k++) some = some || v != 0;
        if (some) leave(r->d, "IC of %s", r->name);
    }
    if (own) {
        if (r->d->to) deck_put(r->d, "=%s %s 0 %s 0\tZ0=%s TD=%s\n", r->name, at_net(r, 1), at_net(r, 2), dig(r, z0), dig(r, td));
        else own_words(r, 2, 2, 2);
        return;
    }
    if (r->n < 6) { refuse(r, "whose ports are not complete"); return; }
    if (!pair(r, 5, "Z0", &z0)) pair(r, 5, "ZO", &z0);
    if (!pair(r, 5, "TD", &td) && pair(r, 5, "F", &f) && f > 0) { pair(r, 5, "NL", &nl); td = nl / f; }
    if (!(z0 > 0) || !(td > 0)) { refuse(r, "whose impedance or delay is missing"); return; }
    if (r->d->to) {
        deck_put(r->d, "=%s%s\tZ0=%s TD=%s\n", r->name, some_nets(r, 1, 4), dig(r, z0), dig(r, td));
        return;
    }
    if (!ground(at_net(r, 2)) || !ground(at_net(r, 4))) { refuse(r, "a line whose shield is not grounded"); return; }
    deck_put(r->d, "%s %s %s %s %s\n", r->name, at_net(r, 1), at_net(r, 3), dig(r, z0), dig(r, td));
}

/* The word after the name of the subcircuit that an X line uses */
static int block_word(const char **w, int n) {
    int end = 1;
    while (end < n && !same(w[end], "params:") && !(end + 1 < n && !strcmp(w[end + 1], "="))) end++;
    return end;
}

/* N1 d g s b CARD W=1u, or with the module itself in place of a card. X, M, Q, D and J lines can use one, too.
   False if there is no Verilog-A in this line. */
static bool module_line(const Row *r, int kind) {
    Deck *d = r->d;
    const VaModule *m = NULL;
    VaId in = 0;
    Card c = {0};
    int at = 2;
    double v;
    /* The BSIM4 MOSFET is built in. Its module is there for whoever names it and has none of that name. */
    for (int k = 2; k + 1 < r->n; k++) {
        char why[160];
        if (same(r->w[k], "VA") && same(r->w[k + 1], BSIM4_MODULE) && !va_find(BSIM4_MODULE, &in))
            va_keep(BSIM4_TEXT, "bsim4.va", NULL, NULL, why, sizeof why);
    }
    while (at + 1 < r->n && !(same(r->w[at], "VA") && (m = va_find(r->w[at + 1], &in)) != NULL)) at++;     /* our own way */
    bool pairs = m != NULL;
    if (!m) {
        /* A net can have the name of a module or a card, so this starts from the end. Other lines can have an area there. */
        int least = strchr("NX", kind) ? 2 : kind == 'D' ? 3 : 4;
        for (at = block_word(r->w, r->n) - 1; at >= least; at--) {
            if (find_model(r->e, r->w[at], &c)) {
                if (!(m = va_find(c.m->type, &in))) return false;
                break;
            }
            if (!strchr("NX", kind)) continue;
            m = va_find(r->w[at], &in);
            break;
        }
    }
    if (!m) return false;
    if (at - 1 > va_ports(m)) {
        refuse(r, deck_text(d, "which connects %d nets to the %d pins of %s", at - 1, va_ports(m), va_name(m)));
        return true;
    }
    if (d->to) {
        if (d->to != SPICE_NGSPICE) {
            refuse(r, deck_text(d, "whose model %s is in Verilog-A, which %s does not read", va_name(m), SIMULATOR[d->to]));
            return true;
        }
        Writer w = {deck_new(d, 4096), 0, 4096, d};
        if (!w.text) return true;
        write_word(&w, deck_text(d, "%s(", va_name(m)));
        for (Param *p = c.m ? c.m->params : NULL; p; p = p->next) {
            if (given(c.m->params, p->name) != p) continue;
            write_word(&w, deck_text(d, "%s%s=%s", w.text[w.size - 1] == '(' ? "" : " ", p->name,
                                     worth(d, c.e, p->text, &v) ? digits(d, v) : p->text));
        }
        write_word(&w, ")");
        if (c.m) c.m->kept = true;
        const char *card = keep_text(d, c.m ? c.m->name : va_name(m), 'N', w.text);
        deck_put(d, "=%s%s\t%s", kind == 'N' ? r->name : own_part(d, 'N', r->name, "va"), some_nets(r, 1, at - 1), card);
        for (int k = pairs ? at + 2 : at + 1; k < r->n; k += 2) {
            const char *name = r->w[k];
            if (k + 1 < r->n && !strcmp(r->w[k + 1], "=")) k++;
            else if (!pairs) { if (!same(name, "params:")) leave(d, "%s of %s", name, r->name); k--; continue; }
            if (k + 1 < r->n) deck_put(d, " %s=%s", name, num(r, k + 1, &v) ? dig(r, v) : r->w[k + 1]);
        }
        deck_put(d, "\n");
        leave(d, "the source of %s: compile %s with OpenVAF and load it with pre_osdi", va_name(m), va_source_name(in));
        return true;
    }
    deck_put(d, "%s", kind == 'N' ? r->name : own_part(d, 'N', r->name, "va"));
    for (int k = 1; k < at; k++) deck_put(d, " %s", at_net(r, k));
    deck_put(d, " VA %s FROM %llx", va_name(m), in);
    if (c.m) {
        Writer w = {deck_new(d, 4096), 0, 4096, d};
        if (!w.text) return true;
        for (Param *p = c.m->params; p; p = p->next) {
            if (given(c.m->params, p->name) != p || !va_has(m, p->name)) continue;      /* said twice, the first counts */
            p->used = true;
            write_word(&w, w.size ? " " : "");
            write_word(&w, p->name);
            write_word(&w, "=");
            write_word(&w, worth(d, c.e, p->text, &v) ? digits(d, v) : p->text);
        }
        if (w.size) deck_put(d, " SET %llx", va_keep_settings(w.text));
        tell(d, &c);
    }
    for (int k = pairs ? at + 2 : at + 1; k < r->n; k += 2) {
        const char *name = r->w[k];
        if (k + 1 < r->n && !strcmp(r->w[k + 1], "=")) k++;
        else if (!pairs) { if (!same(name, "params:")) leave(d, "%s of %s", name, r->name); k--; continue; }
        if (k + 1 >= r->n) break;
        if (same(name, "FROM") || same(name, "SET")) continue;
        if (same(name, "M") || va_has(m, name)) deck_put(d, " %s %s", name, num(r, k + 1, &v) ? dig(r, v) : r->w[k + 1]);
        else leave(d, "%s of %s", name, r->name);
    }
    deck_put(d, "\n");
    return true;
}

static void expand(Deck *d, const Env *e);

/* A digital part waits until the whole circuit has been read, see the digital parts of a model file below. */
typedef struct Logic { struct Logic *next; Row row; } Logic;

static void logic_wait(const Row *r, const char *name, const char **w, int n) {
    Deck *d = r->d;
    Logic *l = deck_new(d, sizeof *l);
    const char **own = deck_new(d, (size_t)n * sizeof *own);
    if (!l || !own) return;
    memcpy(own, w, (size_t)n * sizeof *own);
    l->row = *r;
    l->row.w = own;
    l->row.n = n;
    l->row.name = name;
    if (d->last_logic) d->last_logic->next = l;
    else d->logic = l;
    d->last_logic = l;
}

/* The gate blocks that such a file calls without holding them. AND2 to AND8, NAN2, OR2, NOR2 and so on take
   their inputs and then the output, as BUF, INV and XOR do. DFF takes data, the clock and its two outputs. An R
   or an S after it adds a clear or a preset that acts when low, after the clock and in that order; an H after
   those makes them act when high; and DFFC has a clock enable after the clock. The supply and the ground may
   follow the pins. None of them has a delay. */
typedef struct { const char *kind; int inputs; bool flop, enable, clear, preset, high; } GateBlock;

static bool gate_named(const char *called, GateBlock *g) {
    static const struct { const char *lead, *kind; } many[] = {{"AND", "AND"}, {"NAN", "NAND"}, {"NOR", "NOR"}, {"OR", "OR"}};
    memset(g, 0, sizeof *g);
    if (netlist_own_name('X', called) || block_called(called)) return false;       /* one of this program's, or of the user's */
    if (same(called, "BUF") || same(called, "INV")) { g->kind = same(called, "BUF") ? "BUF" : "INV"; g->inputs = 1; return true; }
    if (same(called, "XOR")) { g->kind = "XOR"; g->inputs = 2; return true; }
    if (!_strnicmp(called, "DFF", 3)) {
        const char *s = called + 3;
        if (toupper((unsigned char)*s) == 'C') g->enable = true, s++;
        if (toupper((unsigned char)*s) == 'R') g->clear = true, s++;
        if (toupper((unsigned char)*s) == 'S') g->preset = true, s++;
        if (toupper((unsigned char)*s) == 'H' && (g->clear || g->preset)) g->high = true, s++;
        g->flop = !*s;
        return g->flop;
    }
    for (int k = 0; k < 4; k++) {
        size_t n = strlen(many[k].lead);
        const char *s = called + n;
        if (_strnicmp(called, many[k].lead, n) || !isdigit((unsigned char)*s) || s[strspn(s, "0123456789")]) continue;
        g->inputs = atoi(s);
        g->kind = many[k].kind;
        return g->inputs >= 2 && g->inputs <= LOGIC_CELL_INPUTS;
    }
    return false;
}

static bool gate_block(const Row *r, const char *called, int nets) {
    Deck *d = r->d;
    GateBlock g;
    if (!gate_named(called, &g)) return false;
    const char *kind = g.kind;
    int inputs = g.inputs;
    bool flop = g.flop, enable = g.enable, clear = g.clear, preset = g.preset, high = g.high;
    int pins = flop ? 4 + enable + clear + preset : inputs + 1;
    if (nets != pins && nets != pins + 2) return false;
    const char *power = nets > pins ? r->w[pins + 1] : "$G_DPWR", *ground = nets > pins ? r->w[pins + 2] : "$G_DGND";
    const char *w[8 + LOGIC_CELL_INPUTS];
    int n = 0;
    if (!flop) {
        w[n++] = r->w[0];
        w[n++] = kind;
        if (inputs > 1 && strcmp(kind, "XOR")) w[n++] = deck_text(d, "%d", inputs);
        w[n++] = power;
        w[n++] = ground;
        for (int k = 1; k <= pins; k++) w[n++] = r->w[k];
        w[n++] = "D_PLD_GATE";
        w[n++] = "IO_PLD";
        logic_wait(r, own_part(d, 'U', r->name, "g"), w, n);
        return true;
    }
    int at = 2;
    const char *clock = r->w[at++], *low[2] = {"$D_HI", "$D_HI"};           /* clear, preset */
    if (enable) {
        const char *gated = deck_text(d, "%s.CLKO", r->w[0]);
        const char *gate[] = {r->w[0], "AND", "2", power, ground, clock, r->w[at++], gated, "D_PLD_GATE", "IO_PLD"};
        logic_wait(r, own_part(d, 'U', r->name, "c"), gate, 10);
        clock = gated;
    }
    for (int k = 0; k < 2; k++) {
        if (!(k ? preset : clear)) continue;
        low[k] = r->w[at++];
        if (!high) continue;
        const char *turned = deck_text(d, "%s.%s", r->w[0], k ? "SBAR" : "RBAR");
        const char *turn[] = {r->w[0], "INV", power, ground, low[k], turned, "D_PLD_GATE", "IO_PLD"};
        logic_wait(r, own_part(d, 'U', r->name, k ? "s" : "r"), turn, 8);
        low[k] = turned;
    }
    const char *ff[] = {r->w[0], "DFF", "1", power, ground, low[1], low[0], clock, r->w[1], r->w[at], r->w[at + 1], "D_PLD_EFF", "IO_PLD"};
    logic_wait(r, own_part(d, 'U', r->name, "f"), ff, 13);
    return true;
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
        /* One of this program's own, as X1 a b c OPAMP, or of the user's. The reader says so if it is not. */
        double v;
        int at = netlist_part_at(r->w, r->n);
        if (d->to) {
            if (at) called = r->w[at];
            leave(d, "subcircuit %s, which the file does not have", called);
            deck_put(d, "=%s%s\t%s", r->name, some_nets(r, 1, at ? at - 1 : end - 2), called);
            for (int k = at ? at + 1 : end; k + 2 < r->n; k++)
                if (!strcmp(r->w[k + 1], "=")) deck_put(d, " %s=%s", r->w[k], num(r, k + 2, &v) ? dig(r, v) : r->w[k + 2]), k += 2;
            deck_put(d, "\n");
            return;
        }
        if (gate_block(r, called, end - 2)) return;
        if (!at) {      /* the last word that is none of the numbers after it. A net can be a number, too. */
            at = end - 1;
            while (at > 2 && num(r, at, &v) && !isalpha((unsigned char)r->w[at][0])) at--;
        }
        own_words(r, at - 1, at, at + 1 < r->n ? netlist_bare(r->w[at], r->w[at + 1]) : 0);
        return;
    }
    if (def->locked) {
        refuse(r, deck_text(d, "because the inside of %s is encrypted. Ask its maker for an open version", def->name));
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
        d->quiet++;             /* a pin is not a part: what is on its net is said inside */
        p->full = k < end - 2 ? at_net(r, k + 1) : net(d, home, def->otherwise[k]);
        d->quiet--;
        p->next = in->ports;
        in->ports = p;
    }
    for (const Param *p = def->params; p; p = p->next) add_param(d, &in->params, NULL, p->name, p->text);
    Param *list = NULL, *last = NULL;
    read_params(d, first_pair(r->raw), &list, &last, NULL);
    for (const Param *p = list; p; p = p->next) {
        double v;
        int before = d->warmed;
        bool ok = worth(d, r->e, p->text, &v);
        if (!ok) { leave(d, "%s of %s", p->name, r->name); continue; }
        if (same(p->name, "M") && !given(def->params, "M")) { if (v != 1) leave(d, "M=%g of %s", v, r->name); continue; }
        Param *q = add_param(d, &in->params, NULL, p->name, p->text);
        if (q) {
            q->value = v;
            q->state = PARAM_KNOWN;
            if (d->warmed != before) {
                size_t room = strlen(p->text) * 4 + 4 * FORMULA_TEXT;
                Writer w = {deck_new(d, room), 0, room, d};
                if (w.text) {
                    rewrite(d, r->e, p->text, &w, NULL, NULL, 0);
                    q->text = w.text;
                    q->warm = true;
                }
            }
        }
    }
    expand(d, in);
}

/* ---- the digital parts of a model file ------------------------------------------------------ */

/* A model file writes a gate as U1 AND(2) power ground in in out timing io, a flip-flop as U1 DFF(1) power ground
   preset clear clock d q qbar timing io, and a source of ones and zeros as U1 STIM(1,1) power ground out io 0 0
   +10n 1. Each becomes one or two logic cells, see logic.h. A net that only such parts are on carries 0 V or 1 V.
   On a net that other parts are on too, an input reads the levels of the DOUTPUT card and an output is the
   resistances of the DINPUT card that the bridge blocks of its I/O model name. Such a part therefore waits until
   the whole circuit has been read. */

/* The analog side of a digital part: the levels its inputs read, and the ohms of its output to ground and to the
   supply at 0 and then at 1 */
typedef struct { double low, high, r[4]; bool reads, drives; } Bridge;

static const char *bare(Deck *d, const char *text) {           /* without its quotes */
    while (isspace((unsigned char)*text)) text++;
    size_t n = strlen(text);
    while (n && isspace((unsigned char)text[n - 1])) n--;
    if (n >= 2 && (*text == '"' || *text == '\'') && text[n - 1] == *text) text++, n -= 2;
    return deck_copy(d, text, n);
}

static const Def *find_block(const Env *e, const char *name, const Env **home) {
    for (int around = 0; around < 2; around++)
        for (const Env *at = e; at; at = around ? at->caller : at->home)
            for (const Def *s = at->def->subs; s; s = s->next) if (same(s->name, name)) { *home = at; return s; }
    return NULL;
}

/* The state of a DINPUT or DOUTPUT card that is called "0" or "1", -1 if it has none */
static int card_state(Deck *d, const Card *c, const char *called) {
    for (int k = 0; k < 20; k++) {
        Param *p = given(c->m->params, deck_text(d, "s%dname", k));
        if (p && same(bare(d, p->text), called)) return k;
    }
    return -1;
}

/* The bridges that every such file can count on without holding them: a 5 V logic family that reads 0 below
   0.8 V and 1 above 2 V and drives 0.09 V behind 7 ohms and 3.5 V behind 140 ohms, and a stimulus that is
   half an ohm from either rail */
static bool usual_bridge(const char *name, bool out, Bridge *b) {
    static const double family[4] = {7.13, 389, 467, 200}, stimulus[4] = {.5, 1e3, 1e3, .5};
    if (!out && (same(name, "AtoD_STD") || same(name, "AtoD_STD_NX") || same(name, "AtoDDEFAULT"))) {
        b->low = .8;
        b->high = 2;
        return true;
    }
    if (out && (same(name, "DtoA_STD") || same(name, "DtoADEFAULT") || same(name, "DtoA_STM"))) {
        memcpy(b->r, same(name, "DtoA_STM") ? stimulus : family, sizeof b->r);
        return true;
    }
    return false;
}

/* What an I/O model makes of the inputs or of the output of a part. NULL, or why it cannot be read. */
static const char *bridge_read(const Row *r, const char *io, int level, bool out, Bridge *b) {
    Deck *d = r->d;
    Card card = {0}, state = {0};
    const char *name;
    if (find_model(r->e, io, &card)) {
        Param *p = given(card.m->params, deck_text(d, "%s%d", out ? "DtoA" : "AtoD", level));
        name = p ? bare(d, p->text) : out ? "DtoADEFAULT" : "AtoDDEFAULT";
    } else if (same(io, "IO_STD")) name = out ? "DtoA_STD" : "AtoD_STD";
    else if (same(io, "IO_PLD")) name = out ? "DtoADEFAULT" : "AtoDDEFAULT";
    else if (same(io, "IO_STM") && out) name = "DtoA_STM";
    else return deck_text(d, "whose I/O model %s is not in the file", io);
    const Env *home = NULL;
    const Def *def = find_block(r->e, name, &home);
    if (!def) return usual_bridge(name, out, b) ? NULL : deck_text(d, "whose bridge %s is not in the file", name);
    const char *model = NULL;
    for (const Line *l = def->first; l; l = l->next) {
        const char *w[48];
        int kind = toupper((unsigned char)l->text[0]), n = words(d, l->text, w, 48);
        if (kind == '.' || kind == 'C') continue;           /* the fraction of a picofarad it adds is left out */
        if (kind != (out ? 'N' : 'O') || model || n <= (out ? 4 : 3))
            return deck_text(d, "whose bridge %s holds more than its one part", name);
        model = w[out ? 4 : 3];
    }
    bool found = false;
    if (!model) return deck_text(d, "whose bridge %s names no card", name);
    for (Model *m = def->models; m && !found; m = m->next) if (same(m->name, model)) state = (Card){m, home}, found = true;
    if (!(found || find_model(home, model, &state))) return deck_text(d, "whose bridge %s names no card", name);
    int zero = card_state(d, &state, "0"), one = card_state(d, &state, "1");
    if (zero < 0 || one < 0) return deck_text(d, "whose card %s has no state for 0 or for 1", state.m->name);
    if (out) {
        const char *const end[4] = {"rlo", "rhi", "rlo", "rhi"};
        for (int k = 0; k < 4; k++) b->r[k] = fmin(1e12, fmax(1e-3, of(d, &state, deck_text(d, "s%d%s", k < 2 ? zero : one, end[k]), 1e3)));
    } else {
        b->low = of(d, &state, deck_text(d, "s%dvhi", zero), .8);
        b->high = of(d, &state, deck_text(d, "s%dvlo", one), 2);
        if (!isfinite(b->low) || !isfinite(b->high)) return deck_text(d, "whose card %s gives no level for 0 or for 1", state.m->name);
        if (b->low > b->high) b->low = b->high = (b->low + b->high) / 2;
    }
    return NULL;
}

static bool on_volts(const Deck *d, const char *full) {
    for (const NetName *k = d->volts[net_hash(full) % DECK_VOLTS]; k; k = k->next) if (same(k->name, full)) return true;
    return false;
}

/* The net of a pin of a digital part. $D_HI is always 1, $D_LO and $D_X are read as 0, and $D_NC goes nowhere. */
static const char *digital_net(const Row *r, const char *word, const char *spare) {
    Deck *d = r->d;
    if (same(word, "$D_HI")) return "$D_HI";
    if (same(word, "$D_LO") || same(word, "$D_X")) return "0";
    if (same(word, "$D_NC")) return own_net(d, r->name, spare);
    return net(d, r->e, word);
}

typedef struct {
    const char *name, *kind, *in[LOGIC_CELL_INPUTS], *out;
    int inputs;
    double t[4];                /* TR, TF, TSR and TSF of the cell */
} Cell;

typedef struct {
    const Row *r;
    const char *io, *power, *ground;
    int level;
    Bridge b;
} Digital;

/* Write the cells of one part, or say why it cannot be made. */
static bool cells_put(Digital *g, const Cell *cell, int cells) {
    Deck *d = g->r->d;
    static const char *const word[4] = {"TR", "TF", "TSR", "TSF"};
    for (int pass = 0; pass < 2; pass++)
        for (int c = 0; c < cells; c++) {
            unsigned mask = 0;
            for (int k = 0; k < cell[c].inputs; k++) if (strcmp(cell[c].in[k], "0") && on_volts(d, cell[c].in[k])) mask |= 1u << k;
            bool volts = on_volts(d, cell[c].out);
            if (!pass) {
                const char *why = NULL;
                if (mask && !g->b.reads && !(why = bridge_read(g->r, g->io, g->level, false, &g->b))) g->b.reads = true;
                if (!why && volts && !g->b.drives && !(why = bridge_read(g->r, g->io, g->level, true, &g->b))) g->b.drives = true;
                if (why) { refuse(g->r, why); return false; }
                continue;
            }
            deck_put(d, "%s %s %s", cell[c].name, g->power, g->ground);
            for (int k = 0; k < cell[c].inputs; k++) {
                deck_put(d, " %s", cell[c].in[k]);
                d->high = d->high || !strcmp(cell[c].in[k], "$D_HI");
            }
            deck_put(d, " %s %s", cell[c].out, cell[c].kind);
            for (int k = 0; k < 4; k++) if (cell[c].t[k] > 0) deck_put(d, " %s %s", word[k], digits(d, cell[c].t[k]));
            if (mask) deck_put(d, " VIN %u LOW %s HIGH %s", mask, digits(d, g->b.low), digits(d, g->b.high));
            if (volts) deck_put(d, " VOUT 1 R0L %s R0H %s R1L %s R1H %s", digits(d, g->b.r[0]), digits(d, g->b.r[1]),
                                digits(d, g->b.r[2]), digits(d, g->b.r[3]));
            deck_put(d, "\n");
            d->power = d->power || same(g->power, "$G_DPWR");
            d->earth = d->earth || same(g->ground, "$G_DGND");
        }
    return true;
}

/* A delay of a timing card: its typical one, or the least or the greatest if the line asks for that */
static double card_delay(const Row *r, const Card *c, const char *name, int pick) {
    Deck *d = r->d;
    const char *asked = deck_text(d, "%s%s", name, pick == 1 ? "MN" : pick == 3 ? "MX" : "TY");
    if (!said(c, asked)) {
        static const char *const other[3] = {"MN", "TY", "MX"};
        for (int k = 0; k < 3; k++)
            if (said(c, deck_text(d, "%s%s", name, other[k]))) leave(d, "%s of model %s, which gives another of its three", asked, c->m->name);
        return 0;
    }
    return fmax(0, of(d, c, asked, 0));
}

static double line_option(const Row *r, int from, const char *name, double otherwise) {
    double v;
    for (int k = from; k + 2 < r->n; k++)
        if (same(r->w[k], name) && !strcmp(r->w[k + 1], "=") && num(r, k + 2, &v)) return v;
    return otherwise;
}

/* The ones and zeros of a stimulus: 0 0 +10n 1, with LABEL=name ... time GOTO name n TIMES or REPEAT FOREVER ...
   ENDREPEAT around what goes round. A time without a + is counted from the start. When it comes round again,
   such a time is as long after the step before it as it was the first time, but the first step of the round
   happens at once. After a GOTO that is so even for a time with a +. Written as corners of a source, at most
   32 of them. A change is two corners at one moment: a one or a zero has no slope, and a ramp would be followed
   point by point like any other. */
static const char *stimulus(const Row *r, int from, const char *name, const char *at) {
    enum { STEPS = 16 };
    Deck *d = r->d;
    struct { double wait; int value; bool fixed; } step[STEPS];     /* value -1: the end of what goes round */
    int steps = 0, round = -1, times = 0, loops = 0;
    const char *label = NULL;
    bool jumps = false;                                             /* it goes round with a GOTO */
    double clock = 0, v;
    bool open = false;
    for (int k = from; k < r->n; k++) {
        const char *w = r->w[k];
        if (same(w, "LABEL") && k + 2 < r->n && !strcmp(r->w[k + 1], "=")) { round = steps; label = r->w[k + 2]; k += 2; loops++; jumps = true; continue; }
        if (same(w, "REPEAT") && k + 1 < r->n) {
            if (same(r->w[k + 1], "FOREVER")) times = -1, k += 1;
            else if (k + 2 < r->n && num(r, k + 1, &v) && v >= 1 && v <= 1000 && same(r->w[k + 2], "TIMES")) times = (int)v - 1, k += 2;
            else return "whose stimulus is not read here";
            round = steps;
            open = true;
            loops++;
            continue;
        }
        if (steps == STEPS) return "whose stimulus has more steps than are read here";
        if (same(w, "ENDREPEAT")) {
            if (!open) return "whose stimulus is not read here";
            open = false;
            step[steps].wait = 0;
            step[steps].fixed = false;
            step[steps++].value = -1;
            continue;
        }
        size_t n = strlen(w);
        bool more = *w == '+';
        if (n && (w[n - 1] == 'c' || w[n - 1] == 'C') && isdigit((unsigned char)w[n > 1 ? n - 2 : 0])) return "whose stimulus counts in cycles";
        if (!worth(d, r->e, w + more, &v) || !isfinite(v) || k + 1 >= r->n) return "whose stimulus is not read here";
        step[steps].wait = more ? v : v - clock;
        step[steps].fixed = !more;
        clock = more ? clock + v : v;
        if (step[steps].wait < 0) return "whose stimulus goes back in time";
        const char *what = r->w[++k];
        if (same(what, "GOTO")) {
            if (round < 0 || open || !label || k + 3 >= r->n || !same(r->w[k + 1], label) || !num(r, k + 2, &v) || v < -1 || v > 1000 ||
                !same(r->w[k + 3], "TIMES")) return "whose stimulus is not read here";
            times = (int)v;
            step[steps++].value = -1;
            k += 3;
        } else if (!strcmp(what, "0") || !strcmp(what, "1")) step[steps++].value = *what - '0';
        else return "whose stimulus has a state that is neither 0 nor 1";
    }
    int back = -1, ends = 0;
    for (int k = 0; k < steps; k++) if (step[k].value < 0) back = k, ends++;
    if (open || loops > 1 || ends > 1 || (back >= 0 && back != steps - 1) || (back < 0 && loops)) return "whose stimulus is not read here";

    /* Play it: all of it once, then what goes round as often as it says, or twice more if that is for ever */
    enum { CHANGES = 14 };
    double when[CHANGES], now = 0, turn[2] = {0, 0};
    int to[CHANGES], changes = 0, level = 0, first = -1, turns = 0;
    bool again = false;
    for (int k = 0, left = times; k < steps; k++) {
        if (!(again && k == round && (jumps || step[k].fixed))) now += step[k].wait;
        if (step[k].value < 0) {
            if (times < 0 && turns < 2) turn[turns++] = now;
            if (times < 0 ? turns < 2 : left-- > 0) k = round - 1, again = true;
            continue;
        }
        if (now <= 0 && first < 0) { level = step[k].value; continue; }
        if (first < 0) first = level;
        if (step[k].value == level) continue;
        if (changes == CHANGES) return "whose stimulus has more steps than are read here";
        if (changes && now - when[changes - 1] <= 0) { level = to[changes - 1] = step[k].value; continue; }
        when[changes] = now;
        level = to[changes++] = step[k].value;
    }
    if (first < 0) first = level;
    if (times < 0 && !(turn[1] > turn[0])) return "whose stimulus goes round in no time";
    if (!changes) { deck_put(d, "%s %s 0 DC %d\n", name, at, first); return NULL; }
    if (when[changes - 1] <= turn[0]) times = 0;            /* it stands still once it goes round */
    deck_put(d, "%s %s 0 PWL 0 %d", name, at, first);
    level = first;
    for (int k = 0; k < changes; k++) {
        const char *at_it = digits(d, when[k]);
        deck_put(d, " %s %d %s %d", at_it, level, at_it, to[k]);
        level = to[k];
    }
    if (times < 0) {
        /* What goes round is the second round, from its start to its end. A change at the very start of a
           round is the first thing in it, and the round ends on the level it started with. */
        int start = first;
        for (int k = 0; k < changes; k++) if (when[k] <= turn[0]) start = to[k];
        if (when[changes - 1] < turn[1]) {
            const char *end = digits(d, turn[1]);
            if (level != start) deck_put(d, " %s %d", end, level);
            deck_put(d, " %s %d", end, start);
        }
        deck_put(d, " REPEAT %s", digits(d, turn[0]));
    }
    deck_put(d, "\n");
    return NULL;
}

/* The kinds of digital part that are read: the word of each, the cell it becomes, the card its delays are on,
   whether it is a gate, a flip-flop or a stimulus, how many numbers stand in its brackets and its data pins */
enum { DIGITAL_GATE, DIGITAL_FLOP, DIGITAL_STIM };
typedef struct { const char *word, *cell, *card; int shape, numbers, data; } DigitalKind;
static const DigitalKind DIGITAL[] = {
    {"BUF", "BUF", "UGATE", DIGITAL_GATE, 0, 1}, {"INV", "INV", "UGATE", DIGITAL_GATE, 0, 1},
    {"XOR", "XOR", "UGATE", DIGITAL_GATE, 0, 2}, {"NXOR", "XNOR", "UGATE", DIGITAL_GATE, 0, 2},
    {"AND", "AND", "UGATE", DIGITAL_GATE, 1, 0}, {"NAND", "NAND", "UGATE", DIGITAL_GATE, 1, 0},
    {"OR", "OR", "UGATE", DIGITAL_GATE, 1, 0}, {"NOR", "NOR", "UGATE", DIGITAL_GATE, 1, 0},
    {"DFF", "DFF", "UEFF", DIGITAL_FLOP, 1, 1}, {"JKFF", "JKFF", "UEFF", DIGITAL_FLOP, 1, 2},
    {"DLTCH", "LATCH", "UGFF", DIGITAL_FLOP, 1, 1}, {"SRFF", "SR", "UGFF", DIGITAL_FLOP, 1, 2},
    {"STIM", NULL, NULL, DIGITAL_STIM, 2, 0},
};
enum { DIGITALS = sizeof DIGITAL / sizeof *DIGITAL };

/* U1 AND(2) ... and U1 STIM(1,1) ...: a digital part as a model file writes it, with its kind second */
static bool digital_start(const char *s, size_t n) {
    size_t k = strcspn(s, " \t"), len = 0;
    if (k >= n) return false;
    k += strspn(s + k, " \t");
    while (k + len < n && (isalnum((unsigned char)s[k + len]) || s[k + len] == '_')) len++;
    if (!len) return false;
    if (k + len < n && s[k + len] == '(') return true;
    for (int i = 0; i < DIGITALS; i++) if (strlen(DIGITAL[i].word) == len && !_strnicmp(s + k, DIGITAL[i].word, len)) return true;
    return false;
}

/* Where the kind of one of this program's own cells stands in a U line, 0 if the line is not one: after the
   supply, ground, one to eight inputs and the output, with pairs of a name and a value behind it. `w` gets the
   words without their = signs. A net called like a kind does not make a model file's line one of these. */
static int own_cell(const char *const *from, int count, const char **w, int cap, int *n) {
    *n = 0;
    for (int k = 0; k < count && *n < cap; k++) if (strcmp(from[k], "=")) w[(*n)++] = from[k];
    for (int k = 0; k < DIGITALS && *n > 1; k++) if (same(w[1], DIGITAL[k].word)) return 0;
    for (int k = 5; k < *n && k <= 4 + LOGIC_CELL_INPUTS; k++) {
        bool invert;
        int kind = (*n - k) % 2 == 1 ? logic_cell_named(w[k], &invert) : -1, takes = logic_cell_takes(kind);
        if (kind >= 0 && (!takes || takes == k - 4)) return k;
    }
    return 0;
}

static void digital_line(const Row *r) {
    enum { GATE = DIGITAL_GATE, FLOP = DIGITAL_FLOP, STIM = DIGITAL_STIM, KNOWN = DIGITALS, FLOPS = 4 };
    const DigitalKind *known = DIGITAL;
    Deck *d = r->d;
    int which = 0, k = 2;
    double number[2] = {1, 1};
    if (r->n < 2) { refuse(r, "a line that is cut short"); return; }
    while (which < KNOWN && !same(r->w[1], known[which].word)) which++;
    if (which == KNOWN) { refuse(r, deck_text(d, "a digital part of a kind not built here, %s", r->w[1])); return; }
    for (int i = 0; i < known[which].numbers; i++, k++)
        if (!num(r, k, &number[i]) || number[i] != floor(number[i]) || number[i] < 1 || number[i] > 64) { refuse(r, "a line that is cut short"); return; }
    int shape = known[which].shape, many = shape == FLOP ? (int)number[0] : 1;
    int inputs = shape == GATE ? (known[which].numbers ? (int)number[0] : known[which].data) : 0;
    int pins = shape == GATE ? inputs + 1 : shape == FLOP ? 3 + (known[which].data + 2) * many : 1;
    int after = k + 2 + pins + (shape == STIM ? 1 : 2);        /* past the names of its models */
    if (after > r->n) { refuse(r, "a line that is cut short"); return; }
    if (inputs > LOGIC_CELL_INPUTS) { refuse(r, "a gate with more inputs than a cell has"); return; }
    if (many > FLOPS) { refuse(r, "more flip-flops in one part than are read here"); return; }
    if (shape == STIM && (number[0] != 1 || number[1] != 1)) { refuse(r, "a stimulus of more than one bit"); return; }
    const char **pin = r->w + k + 2;
    double asked = line_option(r, after, "IO_LEVEL", 0);
    int level = asked >= 1 && asked <= 4 ? (int)asked : 1;
    Digital g = {.r = r, .io = r->w[after - 1], .power = net(d, r->e, r->w[k]), .ground = net(d, r->e, r->w[k + 1]),
                 .level = level};
    Cell cell[2 * FLOPS] = {{0}};
    int cells = 0;
    if (shape == STIM) {
        const char *out = digital_net(r, pin[0], "nc"), *inside = on_volts(d, out) ? own_net(d, r->name, "d") : out;
        int from = after;
        while (from + 2 < r->n && !strcmp(r->w[from + 1], "=") && !same(r->w[from], "LABEL")) from += 3;    /* IO_LEVEL=0 TIMESTEP=1n */
        size_t mark = d->out_size;
        bool power = d->power, earth = d->earth;
        cell[0] = (Cell){.name = r->name, .kind = "BUF", .in = {inside}, .out = out, .inputs = 1};
        if (inside != out && !cells_put(&g, cell, 1)) return;
        const char *why = stimulus(r, from, own_part(d, 'V', r->name, "s"), inside);    /* writes nothing if it cannot */
        if (why) {
            d->out_size = mark;
            if (d->out) d->out[mark] = 0;
            d->power = power;
            d->earth = earth;
            refuse(r, why);
        }
        return;
    }
    /* A file may leave out the three timing models that have no delay at all. */
    static Model none = {.name = "", .type = ""};
    Card timing = {0};
    const char *model = r->w[after - 2];
    if (!find_model(r->e, model, &timing)) {
        if (!same(model, "D_PLD_GATE") && !same(model, "D_PLD_EFF") && !same(model, "D_PLD_GFF")) {
            refuse(r, deck_text(d, "whose timing model %s is not in the file", model));
            return;
        }
        timing = (Card){&none, r->e};
    } else if (!same(timing.m->type, known[which].card)) {
        refuse(r, deck_text(d, "whose timing model %s is a %s and not a %s", model, timing.m->type, known[which].card));
        return;
    }
    asked = line_option(r, after, "MNTYMXDLY", 0);
    int pick = asked == 1 ? 1 : asked == 3 ? 3 : 2;
    if (shape == GATE) {
        cell[0] = (Cell){.name = r->name, .kind = known[which].cell, .out = digital_net(r, pin[inputs], "nc"), .inputs = inputs,
                         .t = {card_delay(r, &timing, "TPLH", pick), card_delay(r, &timing, "TPHL", pick)}};
        for (int i = 0; i < inputs; i++) cell[0].in[i] = digital_net(r, pin[i], "nc");
        cells = 1;
    } else {
        bool edge = !strcmp(known[which].card, "UEFF");
        const char *own = edge ? "TPCLKQ" : said(&timing, "TPDQLHTY") || said(&timing, "TPDQHLTY") ? "TPDQ" : "TPGQ";
        double t[4] = {card_delay(r, &timing, deck_text(d, "%sLH", own), pick), card_delay(r, &timing, deck_text(d, "%sHL", own), pick),
                       card_delay(r, &timing, "TPPCQLH", pick), card_delay(r, &timing, "TPPCQHL", pick)};
        int data = known[which].data;
        for (int i = 0; i < many; i++)
            for (int side = 0; side < 2; side++) {
                const char *out = pin[3 + (data + side) * many + i];
                if (same(out, "$D_NC")) continue;
                Cell *c = &cell[cells++];
                const char *tag = many > 1 ? deck_text(d, "%s%d", side ? "n" : "q", i + 1) : "n";
                c->name = side || many > 1 ? own_part(d, 'U', r->name, tag) : r->name;
                c->kind = side ? deck_text(d, "%sN", known[which].cell) : known[which].cell;
                c->out = digital_net(r, out, "nc");
                c->inputs = 3 + data;
                for (int j = 0; j < 3; j++) c->in[j] = digital_net(r, pin[j], "nc");
                for (int j = 0; j < data; j++) c->in[3 + j] = digital_net(r, pin[3 + j * many + i], "nc");
                memcpy(c->t, t, sizeof t);
            }
    }
    cells_put(&g, cell, cells);
}

/* U1 vcc gnd a b y NAND TR 27n: one of this program's own logic cells, see netlist.c. Its kind stands after
   the supply, ground, one to eight inputs and the output, and pairs of a name and a value follow it. Any other
   U line is a digital part of a model file, and waits. */
static void logic_line(const Row *r) {
    Deck *d = r->d;
    const char *w[4 + LOGIC_CELL_INPUTS + 2 + 24];
    int n = 0, at = own_cell(r->w, r->n, w, (int)(sizeof w / sizeof *w), &n);
    if (d->to) { refuse(r, "a kind of part not built here"); return; }
    if (!at) { logic_wait(r, r->name, r->w, r->n); return; }
    d->quiet++;                 /* its line says itself what its nets carry */
    deck_put(d, "%s", r->name);
    for (int k = 1; k < at; k++) deck_put(d, " %s", net(d, r->e, w[k]));
    d->quiet--;
    deck_put(d, " %s", w[at]);
    for (int k = at + 1; k + 1 < n; k += 2) {
        double v;
        if (worth(d, r->e, w[k + 1], &v)) deck_put(d, " %s %s", w[k], dig(r, v));
        else leave(d, "%s of %s", w[k], r->name);
    }
    deck_put(d, "\n");
}

/* .ic V(net)=value ... */
static void start_line(const Row *r) {
    for (int k = 1; k < r->n; k++) {
        double v;
        bool amps = same(r->w[k], "I"), volts = same(r->w[k], "V");
        if ((amps || volts) && k + 1 < r->n) k++;
        const char *name = r->w[k], *other = NULL;
        if (volts && k + 2 < r->n && strcmp(r->w[k + 1], "=") && !strcmp(r->w[k + 2], "="))
            other = r->w[++k];
        if (k + 1 < r->n && !strcmp(r->w[k + 1], "=")) k++;
        bool ok = ++k < r->n && num(r, k, &v);
        if (amps) {
            leave(r->d, "the start of %s", part(r->d, r->e, name));
        } else if (other) {
            const char *na = net(r->d, r->e, name), *nb = net(r->d, r->e, other);
            if (ok && ground(nb) && !ground(na)) deck_put(r->d, ".ic %s %s\n", na, dig(r, v));
            else if (ok && ground(na) && !ground(nb)) deck_put(r->d, ".ic %s %s\n", nb, dig(r, -v));
            else leave(r->d, "the differential start of %s and %s", na, nb);
        } else if (!ok) {
            leave(r->d, "the start of %s", part(r->d, r->e, name));
        } else if (!ground(net(r->d, r->e, name))) {
            deck_put(r->d, ".ic %s %s\n", net(r->d, r->e, name), dig(r, v));
        }
    }
}

static void expand(Deck *d, const Env *e);
/* A whole circuit: its parts, then the digital ones, which had to wait for the rest, and what they lean on. `pins`
   are the nets that reach the outside, where anything may be on them. */
static void expand_whole(Deck *d, const Env *e) {
    memset(d->volts, 0, sizeof d->volts);
    d->logic = d->last_logic = NULL;
    d->high = d->power = d->earth = d->fed_power = d->fed_earth = false;
    d->quiet = 0;
    for (const NetName *p = e->ports; p; p = p->next) on(d, p->full);
    expand(d, e);
    d->quiet++;
    for (const Logic *l = d->logic; l && !d->failed; l = l->next) digital_line(&l->row);
    d->quiet--;
    if (d->high) deck_put(d, "%s $D_HI 0 1\n", own_part(d, 'V', "logic", "one"));
    if (d->power && !d->fed_power) {                        /* the 5 V that such parts have unless the file gives it */
        deck_put(d, "%s $G_DPWR $G_DGND 5\n", own_part(d, 'V', "logic", "supply"));
        d->earth = true;
    }
    if (d->earth && !d->fed_earth) deck_put(d, "%s $G_DGND 0 0\n", own_part(d, 'V', "logic", "ground"));
    d->logic = d->last_logic = NULL;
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
        /* Vendors leave a $ or a row of dashes between the subcircuits of a library. */
        if (d->library && e->def == &d->root && l->text[0] != '.' && (n < 3 || !isalpha((unsigned char)l->text[0]))) { d->parts--; continue; }
        if (!n) { leave(d, "%.20s, a line that names no part", l->text); continue; }
        Row r = {d, e, l->text, w, n, part(d, e, w[0])};
        int kind = toupper((unsigned char)w[0][0]);
        if (kind == '.') { d->parts--; start_line(&r); continue; }
        if (n < (kind == 'B' || kind == 'V' || kind == 'I' || kind == 'X' ? 3 : 4)) { refuse(&r, "a line that is cut short"); continue; }
        if (strchr("NXMQDJ", kind) && module_line(&r, kind)) continue;
        if (strchr("VEH", kind) && !d->to) {            /* a source on the 5 V of the digital parts, or on its return */
            d->quiet++;
            for (int k = 1; k <= 2; k++) {
                const char *at = net(d, e, w[k]);
                d->fed_power = d->fed_power || same(at, "$G_DPWR");
                d->fed_earth = d->fed_earth || same(at, "$G_DGND");
            }
            d->quiet--;
        }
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
            case 'N': refuse(&r, "whose model is not in any Verilog-A file read with .hdl"); break;
            case 'U': logic_line(&r); break;
            default: refuse(&r, "a kind of part not built here"); break;
        }
    }
}

/* ---- the whole ----------------------------------------------------------------------------- */

/* Whether a part in this block, or in one inside it, has net 0 or gnd among its first two */
static bool names_zero(const Def *def) {
    for (const Line *l = def->first; l; l = l->next) {
        const char *s = l->text;
        if (!isalpha((unsigned char)*s)) continue;
        s += strcspn(s, " \t,()");
        for (int k = 0; k < 2 && *s; k++) {
            s += strspn(s, " \t,()");
            size_t n = strcspn(s, " \t,()=");
            if ((n == 1 && *s == '0') || (n == 3 && !_strnicmp(s, "gnd", 3)) || (n == 4 && !_strnicmp(s, "gnd!", 4))) return true;
            s += n;
        }
    }
    for (const Def *sub = def->subs; sub; sub = sub->next) if (names_zero(sub)) return true;
    return false;
}

/* Whether the first nets of a line, all but one, are the ground or stand in another line of the circuit, too */
static bool joined(const Deck *d, const char *line, const char *const *w, int nets) {
    int found = 0;
    for (int k = 1; k <= nets; k++) {
        size_t n = strlen(w[k]);
        bool there = ground(w[k]);
        for (const Line *l = d->root.first; l && !there; l = l->next) {
            const char *s = l->text;
            if (s == line || *s == '.') continue;
            for (s += strcspn(s, " \t"); *s && !there; s += strcspn(s, " \t,()=")) {
                s += strspn(s, " \t,()=");
                there = !_strnicmp(s, w[k], n) && (!s[n] || strchr(" \t,()=", s[n]));
            }
        }
        found += there;
    }
    return found >= nets - 1;
}

/* SPICE takes the first line for a title whatever it says. People also paste parts with no title above
   them, so a first line that is a complete part is one. */
static bool is_part(Deck *d, const Env *e, const char *line) {
    const char *few[96], **w = few;
    int n = words(d, line, few, 96), kind = toupper((unsigned char)line[0]);
    double v;
    if (n < 0) {
        w = deck_new(d, DECK_TOKENS * sizeof *w);
        n = w ? words(d, line, w, DECK_TOKENS) : 0;
    }
    if (n < 3 || !strchr("RCLKVIEGFHBDQMJSWTXNU", kind)) return false;
    /* "Diode clipper with 1N4148" has the words of a part, but the rest of the circuit knows nothing of its nets. */
    if (!isdigit((unsigned char)w[0][1]) && !strchr("KU", kind) && !joined(d, line, w, strchr("QMJ", kind) && n > 3 ? 3 : 2)) return false;
    if (kind == 'U') {
        const char *own[4 + LOGIC_CELL_INPUTS + 2 + 24];
        int count;
        return digital_start(line, strlen(line)) || own_cell(w, n, own, (int)(sizeof own / sizeof *own), &count) > 0;
    }
    if (strchr("RCL", kind)) return n > 3 && (worth(d, e, w[3], &v) || strchr(line, '='));
    if (strchr("VI", kind)) {
        static const char *start[] = {"DC", "AC", "SIN", "SINE", "PULSE", "PWL", "EXP", "SFFM", "TRI"};
        for (size_t k = 0; n > 3 && k < sizeof start / sizeof *start; k++) if (same(w[3], start[k])) return true;
        return n > 3 && worth(d, e, w[3], &v);
    }
    if (strchr("DQMJSW", kind)) {
        Card c;
        int first = kind == 'D' ? 3 : strchr("SW", kind) ? 3 : 4, last = kind == 'D' ? 3 : kind == 'J' ? 4 : 5;
        for (int k = first; k <= last && k < n; k++) if (!(k + 1 < n && !strcmp(w[k + 1], "=")) && find_model(e, w[k], &c)) return true;
        return netlist_part_at(w, n) > 0 || (n > 3 && isdigit((unsigned char)w[0][1]));
    }
    if (kind == 'X') {
        int end = block_word(w, n);
        const Env *home;
        if (netlist_part_at(w, n) || (end > 2 && find_block(e, w[end - 1], &home))) return true;
    }
    if (kind == 'B') return strchr(line, '=') != NULL;
    return n > 3 && (isdigit((unsigned char)w[0][1]) || worth(d, e, w[n - 1], &v));
}

/* Whether anything in the text is SPICE's and not part of the plain form */
/* Two K lines about the same winding are three windings or more. */
static bool shared_winding(const char *text) {
    char seen[64][MAX_LABEL_LEN];
    int count = 0;
    for (const char *s = text; *s; s += strcspn(s, "\n"), s += *s == '\n') {
        while (*s == ' ' || *s == '\t') s++;
        if (*s != 'K' && *s != 'k') continue;
        char word[3][MAX_LABEL_LEN] = {""};
        if (sscanf(s, "%31s %31s %31s", word[0], word[1], word[2]) != 3) continue;
        for (int j = 1; j < 3; j++) {
            for (int k = 0; k < count; k++) if (same(seen[k], word[j])) return true;
        }
        for (int j = 1; j < 3 && count < 64; j++) strcpy(seen[count++], word[j]);
    }
    return false;
}

/* Whether a source has a waveform that the plain form does not take: EXP, SFFM, SINE, or a SIN with more than an
   offset, an amplitude and a frequency. The first three words are the part and its nets, whatever they spell. */
static bool wave_beyond(const char *s, size_t n) {
    int word = 0, values = -1;          /* values: those of a SIN so far, -1 before it */
    for (size_t k = 0; k < n; ) {
        while (k < n && (isspace((unsigned char)s[k]) || s[k] == '(' || s[k] == ')' || s[k] == ',')) {
            if (s[k] == ')' && values >= 0) return values > 3;
            k++;
        }
        size_t from = k;
        while (k < n && !isspace((unsigned char)s[k]) && s[k] != '(' && s[k] != ')' && s[k] != ',') k++;
        size_t len = k - from;
        if (!len) break;
        if (word++ < 3) continue;
        if (values >= 0) {
            if (len == 2 && !_strnicmp(s + from, "ac", 2)) break;
            values++;
        } else if ((len == 3 && !_strnicmp(s + from, "exp", 3)) ||
                   (len == 4 && (!_strnicmp(s + from, "sffm", 4) || !_strnicmp(s + from, "sine", 4))) ||
                   (len == 3 && !_strnicmp(s + from, "pwl", 3) && (*s == 'I' || *s == 'i'))) return true;
        else if (len == 6 && !_strnicmp(s + from, "repeat", 6)) {
            size_t j = k;
            while (j < n && isspace((unsigned char)s[j])) j++;
            if ((j + 7 <= n && !_strnicmp(s + j, "forever", 7) && (j + 7 == n || !isalnum((unsigned char)s[j + 7]))) ||
                (j + 3 <= n && !_strnicmp(s + j, "for", 3) && (j + 3 == n || !isalnum((unsigned char)s[j + 3]))))
                return true;
        }
        else if (len == 3 && !_strnicmp(s + from, "sin", 3)) values = 0;
    }
    return values > 3;
}

static bool plain_option_line(const char *s, size_t n) {
    static const char *ours[] = {"trapezoidal", "zero_inductors", "external_bjt_caps", "electrical_only", "adaptive",
                                 "fixed_step", "cold_start", "zero_junctions", "neutral_plates"};
    if (n <= 7 || _strnicmp(s, ".option", 7) || !isspace((unsigned char)s[7])) return false;
    const char *p = s + 7, *end = s + n;
    int seen = 0;
    while (p < end) {
        while (p < end && isspace((unsigned char)*p)) p++;
        if (p >= end) break;
        const char *from = p;
        while (p < end && !isspace((unsigned char)*p)) p++;
        size_t len = (size_t)(p - from);
        bool ok = (len > 7 && !_strnicmp(from, "reltol=", 7)) || (len > 8 && !_strnicmp(from, "maxstep=", 8));
        for (size_t j = 0; !ok && j < sizeof ours / sizeof *ours; j++)
            ok = len == strlen(ours[j]) && !_strnicmp(from, ours[j], len);
        if (!ok) return false;
        seen++;
    }
    return seen > 0;
}

/* Whether the first line, n long, is a part all the same: a value or a source's word after two nets that are the
   ground or stand in another line, too. The converter looks closer; this keeps plain files out of it. */
static bool plain_part(const char *line, size_t n) {
    const char *at[4], *end = line + n, *s = line;
    size_t len[4];
    for (int k = 0; k < 4; k++) {
        while (s < end && isspace((unsigned char)*s)) s++;
        at[k] = s;
        while (s < end && !isspace((unsigned char)*s)) s++;
        len[k] = (size_t)(s - at[k]);
        if (!len[k]) return false;
    }
    if (!strchr("RCLVIEGrclvieg", *line)) return false;
    const char *last = end;
    while (last > line && !isspace((unsigned char)last[-1])) last--;
    if (!isdigit((unsigned char)*last) && !isdigit((unsigned char)*at[3]) && !strchr("+-.", *last)) return false;
    for (int k = 1; k < 3; k++) {
        bool there = len[k] == 1 && *at[k] == '0';
        for (const char *l = end; *l && !there; ) {
            l += strcspn(l, "\n");
            l += *l == '\n';
            for (const char *w = l + strcspn(l, " \t\r\n"); *w && *w != '\n' && !there; ) {
                w += strspn(w, " \t\r");
                size_t wide = strcspn(w, " \t\r\n");
                there = wide == len[k] && !_strnicmp(w, at[k], wide);
                w += wide;
            }
        }
        if (!there) return false;
    }
    return true;
}

static bool translate(const char *text) {
    static const char *plain[] = {".scope", ".end", ".title"};
    if ((unsigned char)text[0] == 0xEF && (unsigned char)text[1] == 0xBB && (unsigned char)text[2] == 0xBF) text += 3;
    bool has_end = false, first_seen = false, first_title_like = false;
    for (const char *s = text; *s; s += strcspn(s, "\n"), s += *s == '\n') {
        while (*s == ' ' || *s == '\t' || *s == '\r') s++;
        size_t n = strcspn(s, "\n;");
        while (n && isspace((unsigned char)s[n - 1])) n--;
        if (*s == '*' || *s == '#' || !n) continue;
        if (*s == '+' || memchr(s, '{', n)) return true;
        if (!_strnicmp(s, LOCK_BEGINS, sizeof LOCK_BEGINS - 1) || starts(s, LOCKED_FILE)) return true;
        if (*s == '.') {
            if (starts(s, ".end")) has_end = true;
            bool ours = plain_option_line(s, n);
            for (size_t k = 0; !ours && k < sizeof plain / sizeof *plain; k++) ours = starts(s, plain[k]);
            if (!ours) return true;
        }
        int blanks = 0;
        for (size_t k = 1; k < n; k++) blanks += isspace((unsigned char)s[k]) && !isspace((unsigned char)s[k - 1]);
        if (!first_seen) {
            first_seen = true;
            if (*s != '.' && (!strchr("RCLVIEDGMQJXUTrclviedgmqjxut", *s) || !isdigit((unsigned char)s[1])))
                first_title_like = !plain_part(s, n);
        }
        for (size_t k = 1; k < n; k++)
            if (s[k] == '$' && isspace((unsigned char)s[k - 1]) && (k + 1 == n || isspace((unsigned char)s[k + 1])))
                return true;
        if (strchr("FHfh", *s) && isalnum((unsigned char)s[1]) && blanks >= 4) return true;
        if (strchr("JSWjsw", *s) && isdigit((unsigned char)s[1]) && blanks >= 4) return true;
        if (strchr("Tt", *s) && blanks >= 4 && memchr(s, '=', n)) return true;
        if (strchr("Ll", *s) && blanks >= 3) {
            for (size_t k = 1; k + 3 <= n; k++)
                if (isspace((unsigned char)s[k - 1]) && !_strnicmp(s + k, "ic=", 3)) return true;
        }
        if ((*s == 'B' || *s == 'b') && blanks >= 2 && memchr(s, '=', n)) return true;
        if ((*s == 'K' || *s == 'k') && blanks >= 3) {
            if (blanks > 3) return true;
            const char *last = s + n;
            while (last > s && !isspace((unsigned char)last[-1])) last--;
            char *endp = NULL;
            double kv = strtod(last, &endp);
            if (!endp || endp == last || fabs(kv) >= 1.0) return true;
        }
        if (strchr("Rr", *s) && blanks >= 3) {
            const char *val = s;
            for (int k = 0; k < 3; k++) { val += strcspn(val, " \t"); val += strspn(val, " \t"); }
            if (val < s + n && (*val == '-' || memchr(val, '=', (size_t)((s + n) - val)))) return true;
        }
        if (strchr("VIvi", *s)) {
            if (wave_beyond(s, n)) return true;     /* V1 a 0 SIN(0 1 1k 0 0 90) */
            for (size_t k = 1; k + 5 <= n; k++)
                if (isspace((unsigned char)s[k - 1]) && (!_strnicmp(s + k, "rser=", 5) || !_strnicmp(s + k, "cpar=", 5)))
                    return true;
        }
        if ((*s == 'U' || *s == 'u') && digital_start(s, n)) return true;
        if ((*s == 'X' || *s == 'x') && blanks >= 2) {          /* X1 a b y AND2: a gate block that no file has to hold */
            size_t from = n;
            char called[16];
            GateBlock g;
            while (from && !isspace((unsigned char)s[from - 1])) from--;
            if (n - from < sizeof called) {
                memcpy(called, s + from, n - from);
                called[n - from] = 0;
                if (gate_named(called, &g)) return true;
            }
        }
        const char *close = memchr(s, ')', n);          /* V1 a 0 PWL(0 0 1u 1) r=0 */
        for (const char *k = close; k && k + 3 < s + n; k++)
            if (isspace((unsigned char)*k) && (!_strnicmp(k + 1, "r=", 2) || !_strnicmp(k + 1, "td=", 3))) return true;
        for (size_t k = 1; k + 5 <= n && strchr("CDLMQRScdlmqrs", *s); k++) {       /* D1 a 0 Dbreak */
            size_t end = k + 5 + (k + 5 < n && strchr("NPnp", s[k + 5]));
            if (!_strnicmp(s + k, "break", 5) && isspace((unsigned char)s[k - 2 + (k == 1)]) &&
                (end >= n || isspace((unsigned char)s[end]))) return true;
        }
        if (strchr("EGeg", *s) && blanks >= 3) {      /* E1 out 0 POLY(1) a 0 ... or E1 out 0 in 0 LAPLACE=... */
            static const char *form[] = {"poly", "value", "table", "laplace"};
            const char *way = s;
            for (int tok_idx = 0; tok_idx <= 5 && way < s + n; tok_idx++) {
                if (tok_idx == 3 || tok_idx == 5) {
                    for (int k = 0; k < 4; k++) {
                        size_t fl = strlen(form[k]);
                        if ((size_t)((s + n) - way) >= fl && !_strnicmp(way, form[k], fl) &&
                            (way + fl >= s + n || !isalnum((unsigned char)way[fl]))) return true;
                    }
                }
                way += strcspn(way, " \t");
                way += strspn(way, " \t");
            }
        }
    }
    return (has_end && first_title_like) || shared_winding(text);
}

/* ---- .tran, .step and .meas ---------------------------------------------------------------- */

/* .tran STEP STOP START LONGEST. Without `e` only what is written as a number counts. */
static double read_tran(Deck *d, const Env *e) {
    const char *w[32], *end;
    int n = d->tran ? words(d, d->tran, w, 32) : 0, numbers = 0;
    double number[4] = {0}, v;
    for (int k = 1; k < n && numbers < 4; k++) {
        if (same(w[k], "uic") || same(w[k], "startup")) continue;
        if (e ? worth(d, e, w[k], &v) : formula_number(w[k], &v, &end)) number[numbers++] = v;
    }
    if (numbers) d->span = number[numbers > 1];
    if (numbers > 1) d->step = number[0];
    /* One as long as the run holds nothing. */
    if (numbers > 3 && number[3] > 0 && number[3] < d->span) deck_put(d, ".option maxstep=%s\n", digits(d, number[3]));
    return numbers > 2 ? number[2] : 0;
}

typedef struct {
    enum { STEP_PARAM, STEP_TEMP, STEP_SOURCE, STEP_CARD } what;
    const char *item, *param, *name;
    double *value;
    int count;
} Axis;

static int by_size(const void *a, const void *b) {
    const double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

static Line *source_called(Deck *d, const char *name) {
    const char *w[4];
    for (Line *l = d->root.first; l; l = l->next)
        if (strchr("VvIi", *l->text) && !_strnicmp(l->text, name, strlen(name)) && words(d, l->text, w, 4) != 0 && same(w[0], name)) return l;
    return NULL;
}

/* The line of a source with another DC value, or NULL if it has a waveform or a formula */
static const char *source_at(Deck *d, const char *text, const char *value) {
    static const char *const waves[] = {"SIN", "SINE", "PULSE", "PWL", "EXP", "SFFM", "TRI"};
    const char **w = deck_new(d, DECK_TOKENS * sizeof *w), *end;
    const int n = w ? words(d, text, w, DECK_TOKENS) : 0;
    double v;
    if (n < 3) return NULL;
    char *to = deck_text(d, "%s %s %s DC %s", w[0], w[1], w[2], value);
    for (int k = 3; k < n; k++) {
        for (size_t j = 0; j < sizeof waves / sizeof *waves; j++) if (same(w[k], waves[j])) return NULL;
        if (k + 2 < n && !strcmp(w[k + 1], "=")) {
            if (same(w[k], "value") || same(w[k], "table")) return NULL;
            if (!same(w[k], "DC")) to = deck_text(d, "%s %s=%s", to, w[k], w[k + 2]);
            k += 2;
        } else if (same(w[k], "DC")) k++;
        else if (same(w[k], "AC")) {
            to = deck_text(d, "%s AC", to);
            for (int j = 0; j < 2 && k + 1 < n && (*w[k + 1] == '{' || formula_number(w[k + 1], &v, &end)); j++) to = deck_text(d, "%s %s", to, w[++k]);
        }
    }
    return to;
}

static Model *card_called(Deck *d, const char *name) {
    for (Model *m = d->root.models; m; m = m->next) if (same(m->name, name)) return m;
    return NULL;
}

/* .step [lin|dec|oct] WHAT FROM TO BY, or .step WHAT list A B C. WHAT is param NAME, temp, a source, or a kind of card with
   its name and one of its parameters, D DM(IS). */
static bool step_line(Deck *d, const Env *e, const char *text, Axis *a) {
    const char **w = deck_new(d, DECK_TOKENS * sizeof *w);
    const int n = w ? words(d, text, w, DECK_TOKENS) : 0;
    char way = 'l';
    double v;
    int k = 1;
    memset(a, 0, sizeof *a);
#define WAY(s) (same(s, "lin") || same(s, "dec") || same(s, "oct"))
    if (k < n && WAY(w[k])) way = (char)tolower((unsigned char)*w[k++]);
    if (n - k < 2) return false;
    if (same(w[k], "param")) { a->what = STEP_PARAM; a->name = a->item = w[k + 1]; k += 2; }
    else if (same(w[k], "temp")) { a->what = STEP_TEMP; a->name = "temp"; k++; }
    else if (strchr("VvIi", *w[k]) && (same(w[k + 1], "list") || WAY(w[k + 1]) || worth(d, e, w[k + 1], &v))) {
        a->what = STEP_SOURCE;
        a->name = a->item = w[k++];
        const Line *l = source_called(d, a->item);
        if (!l) { leave(d, "%s: the file has no source %s beside its subcircuits", text, a->item); return true; }
        if (!source_at(d, l->text, "0")) { leave(d, "%s: only the steady value of a source can be stepped, and %s has a waveform", text, a->item); return true; }
    } else {
        if (n - k < 4) return false;
        a->what = STEP_CARD;
        a->item = w[k + 1];
        a->param = w[k + 2];
        a->name = deck_text(d, "%s(%s)", a->item, a->param);
        if (!card_called(d, a->item)) { leave(d, "%s: the file has no model %s beside its subcircuits", text, a->item); return true; }
        k += 3;
    }
    bool list = false;
    if (k < n && WAY(w[k])) way = (char)tolower((unsigned char)*w[k++]);
    else if (k < n && same(w[k], "list")) { list = true; k++; }
#undef WAY
    const int given_values = n - k;
    if (given_values < 1 || (!list && given_values != 3)) return false;
    double *value = deck_new(d, (size_t)given_values * sizeof *value);
    if (!value) return false;
    for (int j = 0; j < given_values; j++) if (!worth(d, e, w[k + j], &value[j])) return false;
    int count = given_values;
    if (!list) {
        const double from = fmin(value[0], value[1]), to = fmax(value[0], value[1]), by = fabs(value[2]);
        if (to > from && !(by > 0)) return false;
        if (way != 'l' && !(from > 0)) return false;
        const double many = to > from ? way == 'l' ? (to - from) / by : by * log(to / from) / log(way == 'o' ? 2 : 10) : 0;
        if (!(many < STUDY_RUNS)) { leave(d, "%s: more than %d runs", text, STUDY_RUNS); return true; }
        const int whole = (int)ceil(many - 1e-9);           /* the end is one of them, whether it fits or not */
        count = whole + 1;
        value = deck_new(d, (size_t)count * sizeof *value);
        if (!value) return false;
        for (int j = 0; j < count; j++) value[j] = j == whole ? to : way == 'l' ? from + j * by : from * pow(way == 'o' ? 2 : 10, j / by);
    }
    qsort(value, (size_t)count, sizeof *value, by_size);
    for (int j = 0; j < count; j++) if (!a->count || value[j] != value[a->count - 1]) value[a->count++] = value[j];
    a->value = value;
    return true;
}

/* The file as it is in one run */
static void step_to(Deck *d, const Axis *a, double v) {
    const char *text = digits(d, v);
    if (a->what == STEP_PARAM) add_param(d, &d->root.params, NULL, a->item, text);
    else if (a->what == STEP_CARD) add_param(d, &card_called(d, a->item)->params, NULL, a->param, text);
    else if (a->what == STEP_SOURCE) {
        Line *l = source_called(d, a->item);
        l->text = source_at(d, l->text, text);
    } else { d->celsius = v; d->has_temp = true; }
}

typedef struct { Deck *d; const Env *e; Param *results; const char *own; } Resolve;

/* The names of all measurements */
static Param *results_of(Deck *d) {
    Param *list = NULL;
    Measure *m = deck_new(d, sizeof *m);
    for (const Line *l = d->asks; l && m; l = l->next)
        if (!_strnicmp(l->text, ".meas", 5) && measure_parse(l->text + strcspn(l->text, " \t"), m, NULL, 0)) add_param(d, &list, NULL, deck_text(d, "%s", m->name), "");
    return list;
}

/* The formula of a measurement in the terms of the drawing. A part that is drawn under another name is read under that one. */
static bool resolve(void *context, char *text, size_t room) {
    const Resolve *r = context;
    Deck *d = r->d;
    Writer w = {deck_new(d, FORMULA_TEXT * 2), 0, FORMULA_TEXT * 2, d};
    if (!w.text) return false;
    d->quiet++;
    d->results = r->results;
    d->own = r->own;
    rewrite(d, r->e, text, &w, NULL, NULL, 0);
    d->results = NULL;
    d->quiet--;
    size_t n = 0;
    for (const char *s = w.text; *s; ) {
        const Param *x = NULL;
        if (toupper((unsigned char)*s) == 'I' && s[1] == '(' && !(s > w.text && (isalnum((unsigned char)s[-1]) || s[-1] == '_'))) {
            const size_t name = strcspn(s + 2, "#)");
            for (x = d->xmap; x && !(strlen(x->text) == name && !_strnicmp(x->text, s + 2, name)); x = x->next) {}
            if (x) {
                n += (size_t)snprintf(text + n, n < room ? room - n : 0, "I(%s", x->name);
                s += 2 + name;
                continue;
            }
        }
        if (n + 1 < room) text[n] = *s;
        n++;
        s++;
    }
    if (n >= room) return false;
    text[n] = 0;
    return true;
}

static bool sweep_words(Deck *d, const Env *e, const char *const *w, int n, Writer *to) {
    double v[3];
    if (n != 4 || !(same(w[0], "dec") || same(w[0], "oct") || same(w[0], "lin"))) return false;
    for (int k = 0; k < 3; k++) if (!worth(d, e, w[k + 1], &v[k])) return false;
    write_word(to, deck_text(d, "%s %d %s %s\n", w[0], (int)v[0], digits(d, v[1]), digits(d, v[2])));
    return true;
}

/* What is to be measured, and what it takes to do so, as the lines of a Study. NULL if there is nothing. */
static const char *asks_of(Deck *d, const Env *e, double start) {
    Writer to = {deck_new(d, 4096), 0, 4096, d};
    Resolve with = {d, e, results_of(d), ""};
    bool steps = false, wanted[MEASURE_DC + 1] = {false}, other = false;
    const char *ac = NULL, *noise = NULL, **w = deck_new(d, DECK_TOKENS * sizeof *w);
    Measure *m = deck_new(d, sizeof *m);
    char *line = deck_new(d, MEASURE_LINE);
    if (!to.text || !w || !m || !line) return NULL;
    int measures = 0;
    for (const Line *l = d->asks; l; l = l->next) {
        const size_t n = strcspn(l->text, " \t");
        char why[120] = "";
        steps = steps || starts(l->text, ".step");
        if (starts(l->text, ".ac")) ac = l->text;
        else if (starts(l->text, ".noise")) noise = l->text;
        if (_strnicmp(l->text, ".meas", 5)) continue;
        if (!measure_parse(l->text + n, m, why, sizeof why)) { leave(d, "%s: %s", l->text, why); continue; }
        with.own = m->name;
        if (!measure_each(m, resolve, &with)) { leave(d, "%s: a formula in it is too long", l->text); continue; }
        measure_write(m, line, MEASURE_LINE);
        write_word(&to, deck_text(d, "meas %s\n", line));
        wanted[m->of] = true;
        measures++;
    }
    const bool time = d->span > 0;
    if (wanted[MEASURE_ANY] && !time) { wanted[MEASURE_AC] |= ac != NULL; wanted[MEASURE_NOISE] |= !ac && noise; }
    if (measures || steps) {
        if (time) write_word(&to, deck_text(d, "tran %s %s\n", digits(d, d->span), digits(d, start)));
        if (ac && (wanted[MEASURE_AC] || (steps && !time))) {
            const int n = words(d, ac, w, DECK_TOKENS);
            write_word(&to, "ac ");
            other = true;
            if (!sweep_words(d, e, w + 1, n - 1, &to)) { leave(d, "%s, whose frequencies cannot be read", ac); write_word(&to, "\n"); }
            ac = NULL;
        }
        if (noise && wanted[MEASURE_NOISE]) {
            const int n = words(d, noise, w, DECK_TOKENS);
            int k = 0;
            while (k < n && !(same(w[k], "dec") || same(w[k], "oct") || same(w[k], "lin"))) k++;
            d->quiet++;
            write_word(&to, "noise ");
            if ((k == 4 || k == 5) && same(w[1], "V")) write_word(&to, deck_text(d, "%s %s %s ", net(d, e, w[2]), k == 5 ? net(d, e, w[3]) : "0", part(d, e, w[k - 1])));
            else k = n;
            d->quiet--;
            other = true;
            if (!sweep_words(d, e, w + k, n - k, &to)) { leave(d, "%s, which cannot be read", noise); write_word(&to, "\n"); }
            d->has_temp = true;                 /* it goes with the temperature, whatever else is in the file */
            noise = NULL;
        }
        if (wanted[MEASURE_OP] || (!time && !other)) write_word(&to, "op\n");
    }
    if (ac) leave(d, "%s (Bode does that)", ".ac");
    if (noise) leave(d, "%s (Bode does that)", ".noise");
    return measures || steps ? to.text : NULL;
}

/* Of a file that is only looked into nothing is run, so these are named. */
static void leave_asks(Deck *d) {
    static const char *const what[] = {".ac", ".noise", ".meas", ".measure", ".step"};
    for (const Line *l = d->asks; l && !d->to; l = l->next)
        for (size_t k = 0; k < sizeof what / sizeof *what; k++)
            if (starts(l->text, what[k]) && strcspn(l->text, " \t") == strlen(what[k])) leave(d, k < 2 ? "%s (Bode does that)" : "%s", what[k]);
}

static double g_run_at = -1000;         /* below absolute zero: the file's own */
void spice_deck_run_at(double celsius) { g_run_at = celsius; }

static Deck *deck_open(const char *text, const char *folder, SpiceKind to) {
    Deck *d = calloc(1, sizeof *d);
    if (!d) return NULL;
    d->to = to;
    d->celsius = d->nominal = 27;
    Def *at = &d->root;
    break_outs(d);
    read_text(d, text, folder, &at, 0, NULL);
    /* Of two .param lines with one name the last counts, as it does inside a block. */
    Param *rev = NULL;
    for (Param *p = d->root.params, *next; p; p = next) { next = p->next; p->next = rev; rev = p; }
    d->root.params = rev;
    d->root.last_param = NULL;
    d->has_zero = names_zero(&d->root);
    if (g_run_at > -273.15) { d->celsius = g_run_at; d->has_temp = true; }
    if (at != &d->root) leave(d, "an .ends for %s", at->name);
    return d;
}

/* Where the formula of a line of the plain form begins, or NULL */
static const char *formula_of(const char *line, const char *end) {
    for (const char *s = line; s < end; s++) {
        if (*s != '=') continue;
        return (s - line > 5 && !strncmp(s - 5, "VOLTS", 5)) || (s - line > 4 && !strncmp(s - 4, "AMPS", 4)) ? s + 1 : NULL;
    }
    return NULL;
}

/* The part whose current is read at `s`, or NULL */
static const char *current_at(Deck *d, const char *s) {
    if (toupper((unsigned char)*s) != 'I' || s[1] != '(' || isalnum((unsigned char)s[-1]) || s[-1] == '_' || s[-1] == '.') return NULL;
    size_t n = strcspn(s + 2, "),\n");
    return s[2 + n] == ')' ? deck_copy(d, s + 2, n) : NULL;
}

/* A formula can read the current of a voltage source or a coil and of nothing else, but files ask for that of a
   resistor or a diode as well. Such a part gets a source of 0 V in series with its first pin. */
static void read_currents(Deck *d) {
    bool asked = false;
    if (d->to || d->failed || !d->out_size) return;
    const char *text = deck_copy(d, d->out, d->out_size), *end;
    for (const char *line = text; *line; line = end + (*end == '\n')) {
        end = line + strcspn(line, "\n");
        const char *s = formula_of(line, end), *name;
        for (; s && s < end; s++) {
            if (!(name = current_at(d, s))) continue;
            asked = true;
            if ((!strchr("VLvl", *name) || given(d->tight, name)) && !given(d->stands, name)) stand_in(d, name, "");
        }
    }
    if (!asked || !d->stands) return;
    d->out_size = 0;
    for (const char *line = text; *line; line = end + (*end == '\n')) {
        end = line + strcspn(line, "\n");
        const char *name = deck_copy(d, line, strcspn(line, " \n")), *at = line, *f = formula_of(line, end);
        Param *p = given(d->stands, name);
        if (!p && *name == 'X') {
            Param *xm = given(d->xmap, name);
            p = given(d->stands, xm ? xm->text : name + 1);         /* a switch, S1, or tight winding L2, is called X... */
        }
        if (p && !*p->text) {
            Param *tw = given(d->tight, p->name);
            if (tw && *name == 'X') {
                int slot = *tw->text == '4' ? 4 : 3;
                const char *tok = line;
                for (int t = 0; t < slot && tok < end; t++) {
                    tok += strcspn(tok, " \n");
                    while (tok < end && *tok == ' ') tok++;
                }
                size_t n = strcspn(tok, " \n");
                const char *in = own_net(d, p->name, "amps");
                p->text = own_part(d, 'V', p->name, "amps");
                deck_put(d, "%s %.*s %s 0\n", p->text, (int)n, tok, in);
                deck_add(d, line, (size_t)(tok - line));
                deck_add(d, in, strlen(in));
                at = tok + n;
            } else {
                const char *net_at = line + strlen(name) + 1, *in = own_net(d, p->name, "amps");
                size_t n = strcspn(net_at, " \n");
                if (f && f[-2] == 'S' && f[-3] == 'T') p->text = p->name;   /* VOLTS=, which has a current of its own */
                else {
                    p->text = own_part(d, 'V', p->name, "amps");
                    deck_put(d, "%s %.*s %s 0\n%s %s", p->text, (int)n, net_at, in, name, in);
                    at = net_at + n;
                }
            }
        }
        deck_add(d, at, (size_t)(end - at));
        deck_add(d, "\n", 1);
    }
    text = deck_copy(d, d->out, d->out_size);
    d->out_size = 0;
    for (const char *line = text; *line; line = end + (*end == '\n')) {
        end = line + strcspn(line, "\n");
        const char *f = formula_of(line, end), *from = line, *name;
        size_t start = d->out_size;
        for (const char *s = f; s && s < end; s++) {
            Param *p = (name = current_at(d, s)) ? given(d->stands, name) : NULL;
            if (!p || !*p->text) continue;
            deck_add(d, from, (size_t)(s + 2 - from));
            deck_add(d, p->text, strlen(p->text));
            s = from = s + 2 + strlen(name);
        }
        if (from != line && d->out_size - start + (size_t)(end - from) - (size_t)(f - line) >= FORMULA_TEXT)
            leave(d, "%.*s, whose formula is too long", (int)strcspn(line, " "), line);
        deck_add(d, from, (size_t)(end - from));
        deck_add(d, "\n", 1);
    }
}

/* Hands over what was written, and says what was not. */
static char *deck_take(Deck *d, SpiceDeck *deck) {
    read_currents(d);
    d->stands = NULL;
    deck_put(d, "\n");
    memset(deck, 0, sizeof *deck);
    deck->celsius = d->celsius;
    deck->spice_temp = d->has_temp || d->warmed > 0;
    deck->span = d->span;
    if (d->refused) snprintf(deck->refused, sizeof deck->refused, "%s", d->refused);
    if (d->unread) snprintf(deck->unread, sizeof deck->unread, "%s", d->unread);
    d->refused = d->unread = NULL;
    size_t n = 0, size = 1;
    for (int k = 0; k < d->lefts; k++) size += strlen(d->left[k]) + 1;
    deck->left_out = d->lefts ? malloc(size) : NULL;
    if (deck->left_out) {
        deck->lefts = d->lefts;
        for (int k = 0; k < d->lefts; k++) n += (size_t)snprintf(deck->left_out + n, size - n, "%s%s", k ? "\n" : "", d->left[k]);
    } else if (d->lefts) d->failed = true;
    deck->failed = d->failed;
    char *out = d->out;
    if (d->failed) { free(out); out = NULL; }
    d->out = NULL;
    d->out_size = d->out_room = 0;
    return out;
}

static void deck_close(Deck *d) {
    free(d->out);
    free((void *)d->left);
    for (Chunk *c = d->chunks; c; ) { Chunk *next = c->next; free(c); c = next; }
    free(d);
}

void spice_deck_done(SpiceDeck *deck) {
    free(deck->left_out);
    free(deck->asks);
    for (int k = 0; k < deck->steps; k++) free(deck->step[k].value);
    deck->left_out = deck->asks = NULL;
    deck->lefts = deck->steps = 0;
}

void spice_deck_left(const SpiceDeck *deck, char *out, size_t size) {
    if (!out || !size) return;
    out[0] = 0;
    size_t used = 0;
    const char *at = deck->left_out;
    for (int k = 0; at && k < deck->lefts; k++) {
        size_t n = strcspn(at, "\n"), after = k + 1 < deck->lefts ? sizeof "; and 1000000 more" : 1;
        if (used + 2 + n + after > size) {
            snprintf(out + used, size - used, "%s%d more", k ? "; and " : "", deck->lefts - k);
            return;
        }
        used += (size_t)snprintf(out + used, size - used, "%s%.*s", k ? "; " : "", (int)n, at);
        at += n + (at[n] == '\n');
    }
}

char *spice_deck_read(const char *text, const char *folder, SpiceDeck *deck) { return spice_deck_read_run(text, folder, NULL, deck); }

char *spice_deck_read_run(const char *text, const char *folder, const double *pick, SpiceDeck *deck) {
    memset(deck, 0, sizeof *deck);
    if (text && (unsigned char)text[0] == 0xEF && (unsigned char)text[1] == 0xBB && (unsigned char)text[2] == 0xBF) text += 3;
    Deck *d = text && translate(text) ? deck_open(text, folder, SPICE_HERE) : NULL;
    if (!d) return NULL;
    Env top = {.def = &d->root, .params = d->root.params, .path = ""};
    if (d->maybe_title && !is_part(d, &top, d->maybe_title)) d->title = d->maybe_title;
    if (d->uic) deck_put(d, ".option cold_start\n.option zero_inductors\n");
    Axis axis[STUDY_AXES];
    int axes = 0, runs = 1;
    for (const Line *l = d->asks; l; l = l->next) {
        if (!starts(l->text, ".step")) continue;
        if (axes == STUDY_AXES) leave(d, "%s: only %d of them go together", l->text, STUDY_AXES);
        else if (!step_line(d, &top, l->text, &axis[axes])) leave(d, "%s, which cannot be read", l->text);
        else if (axis[axes].count && runs * axis[axes].count > STUDY_RUNS) leave(d, "%s: more than %d runs", l->text, STUDY_RUNS);
        else if (axis[axes].count) runs *= axis[axes++].count;
    }
    /* A parameter that was worked out for those lines may hang on one that is stepped. */
    for (Param *p = d->root.params; p && axes; p = p->next) { p->state = PARAM_TEXT; p->warm = false; }
    for (int k = 0; k < axes; k++) step_to(d, &axis[k], pick ? pick[k] : axis[k].value[0]);
    top.params = d->root.params;
    const double start = read_tran(d, &top);
    expand_whole(d, &top);
    const char *asks = asks_of(d, &top, start);
    char *out = deck_take(d, deck);
    if (out && asks && (deck->asks = malloc(strlen(asks) + 1)) != NULL) strcpy(deck->asks, asks);
    for (int k = 0; k < axes && deck->asks; k++) {
        SpiceStep *s = &deck->step[k];
        snprintf(s->name, sizeof s->name, "%s", axis[k].name);
        s->value = malloc((size_t)axis[k].count * sizeof *s->value);
        if (!s->value) break;
        memcpy(s->value, axis[k].value, (size_t)axis[k].count * sizeof *s->value);
        s->count = axis[k].count;
        deck->steps++;
    }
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

/* The bridge between a digital part and a net of volts is read by the parts that use it. It is not a block to
   place. */
static bool is_bridge(const Def *def) {
    for (const Line *l = def->first; l; l = l->next) {
        int kind = toupper((unsigned char)l->text[0]);
        for (const char *s = l->text; (kind == 'O' || kind == 'N') && *s; s++) if (!_strnicmp(s, "DGTLNET", 7)) return true;
    }
    return false;
}

static SpiceFile *file_open(const char *text, const char *folder, SpiceKind to) {
    SpiceFile *f = calloc(1, sizeof *f);
    if (!f || !(f->deck = deck_open(text, folder, to))) { free(f); return NULL; }
    Deck *d = f->deck;
    read_tran(d, NULL);
    leave_asks(d);
    for (const Def *s = d->root.subs; s; s = s->next) f->blocks++;
    f->block = calloc((size_t)f->blocks + 1, sizeof *f->block);
    if (!f->block) { spice_file_close(f); return NULL; }
    int k = f->blocks;                  /* the last one read is the first in the list */
    for (const Def *s = d->root.subs; s; s = s->next) { f->block[--k] = s; mark_used(d, s, s); }
    for (Def *s = d->root.subs; s; s = s->next) s->used = s->used || is_bridge(s);
    f->lefts = d->lefts;
    return f;
}

SpiceFile *spice_file_open(const char *text, const char *folder) { return file_open(text, folder, SPICE_HERE); }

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
    size_t room = d->to ? FORMULA_NAME : NET_NAME_MAX;
    if (!strcmp(name, "0") || (!ground(name) && strlen(name) < room)) return name;
    name = deck_text(d, "pin%d", k + 1);
    while (*name && mentions(def, name) && strlen(name) + 1 < NET_NAME_MAX) name = deck_text(d, "%s_", name);
    return name;
}

int spice_file_beside(SpiceFile *f) {
    Deck *d = f->deck;
    Env top = {.def = &d->root, .params = d->root.params, .path = ""};
    const char *w[96];
    int count = 0;
    for (const Line *l = d->root.first; l; l = l->next) {
        if (!isalpha((unsigned char)l->text[0]) || (l->text == d->maybe_title && !is_part(d, &top, l->text))) continue;
        int n = words(d, l->text, w, 96);
        count += n < 0 || n > 2;
    }
    return count;
}

bool spice_file_block(SpiceFile *f, int k, SpiceBlock *b) {
    memset(b, 0, sizeof *b);
    if (k < 0 || k >= f->blocks) return false;
    const Def *def = f->block[k];
    snprintf(b->name, sizeof b->name, "%s", def->name);
    b->used = def->used;
    b->locked = def->locked;
    b->pins = def->ports;
    for (int i = 0; i < def->ports && i < MAX_SUBCIRCUIT_PINS; i++) {
        snprintf(b->pin[i], sizeof b->pin[i], "%s", def->port[i]);
        snprintf(b->net[i], sizeof b->net[i], "%s", pin_net(f->deck, def, i));
    }
    size_t n = 0;
    for (const Param *p = def->params; p; p = p->next) {
        int more = snprintf(b->params + n, sizeof b->params - n, "%s%s=%s", n ? " " : "", p->name, p->text);
        if (more < 0 || (size_t)more >= sizeof b->params - n) { b->params[n] = 0; break; }     /* as many as fit */
        n += (size_t)more;
    }
    return true;
}

/* A parameter the user set that cannot be as set. The caller hears of the first. */
static void refuse_set(Deck *d, const char *why) {
    if (!why) return;
    if (!d->refused) d->refused = why;
    leave(d, "%s", why);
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
    for (const Param *p = d->sets; p; p = p->next) if (given(def->params, p->name)) add_param(d, &in.params, NULL, p->name, p->text);
    d->lefts = f->lefts;                /* what the file as a whole lacks, and not what the last block did */
    d->parts = 0;
    d->out_size = 0;
    Kept *kept = d->kept;
    if (d->to) {
        d->kept = NULL;                 /* the cards of a subcircuit are its own */
        deck_put(d, "=.subckt %s", def->name);
        for (int i = 0; i < def->ports; i++) deck_put(d, " %s", pin_net(d, def, i));
        deck_put(d, "\n");
        const char *fixed = "";
        double v;
        int lefts = d->lefts;
        for (const Param *p = def->params; p; p = p->next)
            if (param(d, &in, p->name, &v)) fixed = deck_text(d, "%s %s=%s", fixed, p->name, digits(d, v));
        d->lefts = lefts;               /* one that has no value matters only where it is used */
        if (*fixed) deck_put(d, "=*\t* Written for%s\n", fixed);
    }
    if (d->sets_for_block) {
        if (d->twice) refuse_set(d, deck_text(d, "%s is set twice", d->twice));
        /* Each has to come to a number here, where the block's own parameters can be read. */
        for (const Param *p = d->sets; p; p = p->next) {
            double v;
            if (!param(d, &in, p->name, &v))
                refuse_set(d, deck_text(d, "%s=%s: that is no value that can be worked out", p->name, p->text));
        }
        for (Param *p = d->root.params; p; p = p->next) p->asked = false;
    }
    expand_whole(d, &in);
    if (d->sets_for_block)
        for (const Param *p = d->root.params; p; p = p->next)
            if (p->loose && !p->asked && !given(def->params, p->name))
                d->unread = deck_text(d, "%s %s", d->unread ? d->unread : "", p->name);
    d->kept = kept;
    char *out = deck_take(d, deck);
    /* What it took to write this one out is of no use to the next. */
    while (d->chunks != before) { Chunk *next = d->chunks->next; free(d->chunks); d->chunks = next; }
    memset(d->volts, 0, sizeof d->volts);
    d->taken = taken;
    d->shortened = shortened;
    d->lefts = f->lefts;
    return out;
}

SpiceFile *spice_file_open_for(const char *text, const char *folder, SpiceKind to, const char *sets) {
    SpiceFile *f = file_open(text, folder, to);
    if (!f || !sets) return f;
    Deck *d = f->deck;
    Param *last = NULL;
    read_params(d, sets, &d->sets, &last, NULL);
    for (const Param *p = d->sets; p; p = p->next) {
        bool known = given(d->root.params, p->name) != NULL;
        if (known) add_param(d, &d->root.params, NULL, p->name, p->text);
        for (int k = 0; k < f->blocks; k++) known = known || given(f->block[k]->params, p->name);
        if (!known) leave(d, "the setting %s: no parameter of the file has that name", p->name);
    }
    f->lefts = d->lefts;
    return f;
}

SpiceFile *spice_file_open_set(const char *text, const char *folder, const char *sets) {
    SpiceFile *f = file_open(text, folder, SPICE_HERE);
    if (!f || !sets) return f;
    Deck *d = f->deck;
    Param *last = NULL;
    d->sets_for_block = true;
    const char *mine = deck_copy(d, sets, strlen(sets));
    if (mine) read_params(d, mine, &d->sets, &last, NULL);
    for (const Param *p = d->sets; p && !d->twice; p = p->next)     /* which of two values is meant is not ours to say */
        for (const Param *q = p->next; q && !d->twice; q = q->next)
            if (same(q->name, p->name)) d->twice = p->name;
    /* Each also stands before the file's own of that name, or alone where the file has none: the block may read
       a name that its maker left to the circuit around it. */
    for (const Param *p = d->sets; p; p = p->next) {
        Param *over = add_param(d, &d->root.params, NULL, p->name, p->text);
        if (over) over->loose = !given(over->next, p->name);
    }
    return f;
}

/* .dc NAME FROM TO STEP, for two of them at most, or NAME LIST and values, with LIN, DEC or OCT before the name.
   NULL if the new file has nothing that can be swept like that: its parameters are numbers. */
static const char *sweep_line(Deck *d, const Env *e, const char **w, int n) {
    Writer out = {deck_new(d, 256), 0, 256, d};
    bool list = false;
    int due = 0;                            /* numbers still to come */
    double v;
    if (!out.text) return NULL;
    for (int k = 1; k < n; k++) {
        bool number = due > 0 && worth(d, e, w[k], &v);
        bool way = !number && (same(w[k], "dec") || same(w[k], "oct") || same(w[k], "list"));
        if (!number && same(w[k], "lin")) continue;
        if (way && d->to == SPICE_NGSPICE) return NULL;
        if (way && same(w[k], "list")) { list = true; due = n; }
        else if (number) due--;
        else if (!way) {
            const char *line = deck_text(d, "\n=%s ", w[k]);
            size_t size = strlen(line);
            bool there = same(w[k], "temp");
            if (due > 0 && !list) return NULL;
            for (const char *s = strchr("VvIi", *w[k]) ? d->out : NULL; s && !there; s = strchr(s + 1, '\n'))
                there = !_strnicmp(s, line, size) || (s == d->out && !_strnicmp(s, line + 1, size - 1));
            if (!there) return NULL;
            list = false;
            due = 3;
        }
        write_word(&out, " ");
        write_word(&out, number ? digits(d, v) : w[k]);
    }
    return out.size && (list || due == 0) ? out.text : NULL;
}

/* A measurement goes on in this program's words. spice_out.c knows the names and the words of the other one. */
static void ask_measure(Deck *d, const Env *e, const char *text) {
    Measure *m = deck_new(d, sizeof *m);
    char *line = deck_new(d, MEASURE_LINE), why[120] = "";
    if (!m || !line) return;
    Resolve with = {d, e, results_of(d), m->name};
    if (!measure_parse(text + strcspn(text, " \t"), m, why, sizeof why)) leave(d, "%s: %s", text, why);
    else if (!measure_each(m, resolve, &with)) leave(d, "%s: a formula in it is too long", text);
    else { measure_write(m, line, MEASURE_LINE); deck_put(d, "=.m\t%s\n", line); }
}

static void ask_step(Deck *d, const Env *e, const char *text) {
    Axis a;
    const int before = d->lefts;
    if (!step_line(d, e, text, &a)) { leave(d, "%s, which cannot be read", text); return; }
    if (d->lefts != before || !a.count) return;
    if (d->to == SPICE_NGSPICE) { leave(d, "%s, which it does not know", text); return; }
    if (a.what != STEP_TEMP && a.what != STEP_SOURCE) { leave(d, "%s, because every value is worked out in the new file", text); return; }
    if (d->to == SPICE_PSPICE && d->stepped) { leave(d, "%s, because it takes only one .step", text); return; }
    d->stepped = true;
    deck_put(d, "=.\t.step %s list", a.what == STEP_TEMP ? "temp" : a.item);
    for (int k = 0; k < a.count; k++) deck_put(d, " %s", digits(d, a.value[k]));
    deck_put(d, "\n");
}

/* A line that asks for an analysis, with its numbers worked out */
static void ask_line(Deck *d, const Env *e, const char *text) {
    if (!_strnicmp(text, ".meas", 5)) { ask_measure(d, e, text); return; }
    if (starts(text, ".step")) { ask_step(d, e, text); return; }
    const char *w[64];
    int n = words(d, text, w, 64), numbers = 0;
    double v, first[4] = {0};
    bool tran = n > 0 && same(w[0], ".tran");
    if (n < 1) return;
    for (int k = 1; tran && k < n; k++) if (numbers < 4 && worth(d, e, w[k], &v)) first[numbers++] = v;
    if (tran && !numbers) { leave(d, "%s, which names no time", text); return; }
    if (same(w[0], ".dc")) {
        const char *sweep = sweep_line(d, e, w, n);
        if (sweep) deck_put(d, "=.\t%s%s\n", w[0], sweep);
        else leave(d, "%s, which only a source or the temperature can do in the new file", text);
        return;
    }
    double span = first[numbers > 1];
    deck_put(d, "=.\t%s", w[0]);
    if (tran) deck_put(d, " %s %s", digits(d, numbers > 1 && first[0] > 0 ? first[0] : span / 1000), digits(d, span));
    if (tran && d->longest > 0) {
        if (numbers < 4 || !(first[3] > 0) || first[3] > d->longest) first[3] = d->longest;
        numbers = 4;
        d->longest = 0;
    }
    for (int k = 2; tran && k < numbers; k++) deck_put(d, " %s", digits(d, first[k]));
    for (int k = 1; k < n; k++) {
        bool number = worth(d, e, w[k], &v);
        if (tran && number) continue;
        if (tran && !number && !same(w[k], "uic")) { if (!same(w[k], "startup")) leave(d, "%s on its .tran line", w[k]); continue; }
        deck_put(d, " %s", number ? digits(d, v) : w[k]);
    }
    deck_put(d, "\n");
}

char *spice_file_main(SpiceFile *f, SpiceDeck *deck, int *parts) {
    Deck *d = f->deck;
    Env top = {.def = &d->root, .params = d->root.params, .path = ""};
    if (d->maybe_title && !is_part(d, &top, d->maybe_title)) d->title = d->maybe_title;
    d->lefts = f->lefts;
    d->out_size = 0;
    d->parts = 0;
    if (d->celsius != 27) deck_put(d, "=.\t.temp %s\n", digits(d, d->celsius));
    if (d->nominal != 27) deck_put(d, "=.\t.options tnom=%s\n", digits(d, d->nominal));
    if (d->reltol > 0) deck_put(d, "=.\t.options reltol=%s\n", digits(d, d->reltol));
    d->library = d->root.subs != NULL;
    for (const Line *l = d->root.first; l && d->library; l = l->next) d->library = !is_part(d, &top, l->text);
    expand_whole(d, &top);
    *parts = d->parts;
    for (const Line *l = d->asks; l; l = l->next) ask_line(d, &top, l->text);
    if (d->longest > 0) leave(d, "maxstep, which goes on a .tran line, and there is none");
    if (d->looks) deck_put(d, ".look");
    for (int k = 0; k < d->looks; k++) deck_put(d, " %s", net(d, &top, d->look[k]));
    if (d->looks) deck_put(d, "\n");
    return deck_take(d, deck);
}

char *spice_file_cards(SpiceFile *f, SpiceDeck *deck) {
    static const struct { const char *type; int kind; } made[] = {
        {"D", CARD_D}, {"NPN", CARD_Q}, {"PNP", CARD_Q}, {"LPNP", CARD_Q}, {"NJF", CARD_J}, {"PJF", CARD_J}, {"NMOS", CARD_M1},
        {"PMOS", CARD_M1}, {"VDMOS", CARD_V},
    };
    Deck *d = f->deck;
    Env top = {.def = &d->root, .params = d->root.params, .path = ""};
    d->lefts = f->lefts;
    d->out_size = 0;
    int n = 0;
    for (const Model *m = d->root.models; m; m = m->next) n++;
    Model **list = deck_new(d, (size_t)(n + 1) * sizeof *list);
    if (!list) return NULL;
    int at = n;
    for (Model *m = d->root.models; m; m = m->next) list[--at] = m;         /* back in the order of the file */
    for (int k = 0; k < n; k++) {
        Card c;
        if (list[k]->kept || !find_model(&top, list[k]->name, &c) || c.m->kept) continue;
        int kind = CARD_OTHER;
        for (size_t j = 0; j < sizeof made / sizeof *made; j++) if (same(made[j].type, c.m->type)) kind = made[j].kind;
        if (c.m->told) continue;        /* a resistor's or a switch's, which has gone into the parts */
        if (kind == CARD_OTHER || (kind == CARD_V && d->to == SPICE_PSPICE))
            leave(d, "model %s, of a kind (%s) that is not written out for %s", c.m->name, c.m->type, SIMULATOR[d->to]);
        else keep_card(d, &c, kind);
    }
    return deck_take(d, deck);
}
