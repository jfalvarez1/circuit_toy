/**
 * Circuit Playground - the .meas lines of a netlist. See measure.h.
 */
#include "measure.h"
#include "types.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MOST_IN_A_ROW 50        /* results that need one another */
#define PARTS_OF_ONE 60         /* halvings of an interval of frequencies */

/* ---- the text of a line --------------------------------------------------------------------- */

typedef enum { KEY_WHEN, KEY_AT, KEY_TRIG, KEY_TARG, KEY_VAL, KEY_TD, KEY_RISE, KEY_FALL, KEY_CROSS, KEY_FROM, KEY_TO, KEYS } Key;
static const char *const KEY[KEYS] = {"when", "at", "trig", "targ", "val", "td", "rise", "fall", "cross", "from", "to"};
static const char *const OF[] = {"", "tran", "ac", "noise", "op", "dc"};
static const struct { const char *word; MeasureKind kind; } KIND[] = {
    {"find", MEASURE_FIND}, {"deriv", MEASURE_DERIV}, {"when", MEASURE_WHEN}, {"param", MEASURE_PARAM}, {"avg", MEASURE_AVG},
    {"rms", MEASURE_RMS}, {"integ", MEASURE_INTEG}, {"max", MEASURE_MAX}, {"min", MEASURE_MIN}, {"pp", MEASURE_PP},
    {"max_at", MEASURE_MAX_AT}, {"min_at", MEASURE_MIN_AT}, {"trig", MEASURE_SPAN}, {"targ", MEASURE_SPAN},
    {"derivative", MEASURE_DERIV}, {"integral", MEASURE_INTEG},
};

static bool in_word(char c) { return isalnum((unsigned char)c) || c == '_' || c == '.' || c == '$' || c == '#' || c == ':'; }

static const char *skip(const char *s) {
    while (isspace((unsigned char)*s)) s++;
    return s;
}

/* The word at s, and what comes after it */
static const char *take_word(const char *s, char *word, size_t room) {
    size_t n = 0;
    s = skip(s);
    while (isalnum((unsigned char)*s) || *s == '_' || *s == '.' || *s == '$' || *s == '#') { if (n + 1 < room) word[n++] = *s; s++; }
    word[n] = 0;
    return s;
}

/* The next of the words above that stands outside all brackets, or the end of the text. `after` is where what belongs to
   it begins. */
static const char *next_key(const char *s, Key *key, const char **after) {
    int level = 0;
    char quote = 0;
    for (const char *from = s; *s; s++) {
        if (quote) { if (*s == quote) quote = 0; continue; }
        if (*s == '\'' || *s == '"') { quote = *s; continue; }
        level += (*s == '(' || *s == '{' || *s == '[') - (*s == ')' || *s == '}' || *s == ']');
        if (level || !isalpha((unsigned char)*s) || (s > from && in_word(s[-1]))) continue;
        for (int k = 0; k < KEYS; k++) {
            const size_t n = strlen(KEY[k]);
            if (_strnicmp(s, KEY[k], n) || in_word(s[n]) || *skip(s + n) == '(') continue;
            *key = (Key)k;
            *after = skip(s + n);
            if (**after == '=' && (*after)[1] != '=') *after = skip(*after + 1);
            return s;
        }
    }
    *key = KEYS;
    *after = s;
    return s;
}

/* Copies a stretch of text without the blanks, the quotes and the braces around it. par('...') is what it holds. */
static bool put(char *to, size_t room, const char *s, size_t n) {
    size_t used = 0;
    while (n && isspace((unsigned char)*s)) { s++; n--; }
    while (n && (isspace((unsigned char)s[n - 1]) || s[n - 1] == ',')) n--;
    for (size_t k = 0; k < n; k++) {
        const char c = s[k] == '{' ? '(' : s[k] == '}' ? ')' : s[k];
        if (c == '\'' || c == '"') continue;
        if (k + 3 < n && !_strnicmp(s + k, "par(", 4) && !(k && in_word(s[k - 1]))) { k += 2; continue; }
        if (used + 1 >= room) return false;
        to[used++] = c;
    }
    to[used] = 0;
    return true;
}

/* The = that stands by itself outside all brackets, or NULL */
static const char *equals(const char *s, size_t n) {
    int level = 0;
    for (size_t k = 0; k < n; k++) {
        level += (s[k] == '(' || s[k] == '{') - (s[k] == ')' || s[k] == '}');
        if (level || s[k] != '=') continue;
        if (k + 1 < n && s[k + 1] == '=') { k++; continue; }
        if (k && strchr("<>!", s[k - 1])) continue;
        return s + k;
    }
    return NULL;
}

/* Ic(Q1) is the current into the pin C of Q1, for which our formulas have no word: it becomes I(Q1#c) */
static bool pin_currents(char *text, size_t room) {
    for (char *s = text; *s; s++) {
        if (toupper((unsigned char)*s) != 'I' || !isalpha((unsigned char)s[1]) || s[2] != '(' || (s > text && in_word(s[-1]))) continue;
        char *shut = strchr(s, ')');
        if (!shut || strchr("FM", toupper((unsigned char)s[1]))) continue;  /* if( and im( */
        const size_t used = strlen(text);
        if (used + 2 >= room) return false;
        const char pin = s[1];
        memmove(shut + 1, shut, used - (size_t)(shut - text) + 1);          /* one letter goes and two come */
        memmove(s + 1, s + 2, (size_t)(shut - s) - 2);
        shut[-1] = '#';
        shut[0] = (char)tolower((unsigned char)pin);
    }
    return true;
}

bool measure_each(Measure *m, bool (*change)(void *context, char *text, size_t room), void *context) {
    struct { char *text; size_t room; } part[] = {
        {m->what, sizeof m->what}, {m->start.at, sizeof m->start.at}, {m->start.left, sizeof m->start.left}, {m->start.right, sizeof m->start.right},
        {m->start.after, sizeof m->start.after}, {m->start.count, sizeof m->start.count}, {m->stop.at, sizeof m->stop.at},
        {m->stop.left, sizeof m->stop.left}, {m->stop.right, sizeof m->stop.right}, {m->stop.after, sizeof m->stop.after},
        {m->stop.count, sizeof m->stop.count}, {m->from, sizeof m->from}, {m->to, sizeof m->to},
    };
    for (size_t k = 0; k < sizeof part / sizeof *part; k++) {
        if (!*part[k].text || !_stricmp(part[k].text, "last")) continue;
        if (!change(context, part[k].text, part[k].room)) return false;
    }
    return true;
}

static bool pins(void *context, char *text, size_t room) { (void)context; return pin_currents(text, room); }

static bool no(char *why, size_t room, const char *form, const char *what) {
    if (why && room) snprintf(why, room, form, what);
    return false;
}

bool measure_parse(const char *line, Measure *m, char *why, size_t room) {
    memset(m, 0, sizeof *m);
    char word[64];
    const char *s = take_word(line, word, sizeof word), *more;
    for (int k = MEASURE_TRAN; k <= MEASURE_DC; k++) {
        char next[64];
        if (_stricmp(word, OF[k])) continue;
        more = take_word(s, next, sizeof next);
        if (!*next || !*skip(more)) break;
        m->of = (MeasureOf)k;
        memcpy(word, next, sizeof word);
        s = more;
        break;
    }
    if (!*word) return no(why, room, "%s", "a measurement needs a name");
    if (strlen(word) >= sizeof m->name) return no(why, room, "the name %s is too long", word);
    strcpy(m->name, word);
    more = take_word(s, word, sizeof word);
    size_t kind = 0;
    while (kind < sizeof KIND / sizeof *KIND && _stricmp(word, KIND[kind].word)) kind++;
    if (kind == sizeof KIND / sizeof *KIND) {
        if (*word) return no(why, room, "there is no measurement %s", word);
        return no(why, room, "%s does not say what to measure", m->name);
    }
    m->kind = KIND[kind].kind;
    const char *long_one = "%s has too long a formula";
    if (m->kind == MEASURE_PARAM) {
        more = skip(more);
        if (*more == '=' && more[1] != '=') more++;
        if (!put(m->what, sizeof m->what, more, strlen(more))) return no(why, room, long_one, m->name);
        if (!*m->what) return no(why, room, "%s has no formula", m->name);
        return pin_currents(m->what, sizeof m->what) || no(why, room, long_one, m->name);
    }
    if (m->kind == MEASURE_WHEN || m->kind == MEASURE_SPAN) more = skip(s);      /* the word is one of those below too */
    Key key, next;
    const char *after, *end = next_key(more, &key, &after);
    if (!put(m->what, sizeof m->what, more, (size_t)(end - more))) return no(why, room, long_one, m->name);
    MeasureMark *mark = NULL;
    while (key < KEYS) {
        const char *text = after;
        const char *stop = next_key(text, &next, &after);
        const size_t n = (size_t)(stop - text);
        bool fits = true;
        switch (key) {
            case KEY_WHEN: case KEY_TRIG: case KEY_TARG: {
                mark = key == KEY_TARG ? &m->stop : &m->start;
                if (mark->set) return no(why, room, "%s says the same thing twice", m->name);
                mark->set = true;
                const char *is = equals(text, n);
                fits = put(mark->left, sizeof mark->left, text, is ? (size_t)(is - text) : n);
                if (is) fits = fits && put(mark->right, sizeof mark->right, is + 1, (size_t)(stop - is) - 1);
                break;
            }
            case KEY_AT:
                if (!mark) { mark = &m->start; mark->set = true; }
                fits = put(mark->at, sizeof mark->at, text, n);
                break;
            case KEY_VAL:
                if (!mark) return no(why, room, "%s has a VAL that belongs to nothing", m->name);
                fits = put(mark->right, sizeof mark->right, text, n);
                break;
            case KEY_TD: fits = mark ? put(mark->after, sizeof mark->after, text, n) : put(m->from, sizeof m->from, text, n); break;
            case KEY_RISE: case KEY_FALL: case KEY_CROSS:
                if (!mark) return no(why, room, "%s counts crossings of nothing", m->name);
                mark->way = key == KEY_RISE ? PASS_RISE : key == KEY_FALL ? PASS_FALL : PASS_ANY;
                fits = put(mark->count, sizeof mark->count, text, n);
                break;
            case KEY_FROM: fits = put(m->from, sizeof m->from, text, n); break;
            case KEY_TO: fits = put(m->to, sizeof m->to, text, n); break;
            default: break;
        }
        if (!fits) return no(why, room, long_one, m->name);
        key = next;
    }
    for (int k = 0; k < 2; k++) {
        const MeasureMark *one = k ? &m->stop : &m->start;
        if (one->set && !*one->at && (!*one->left || !*one->right)) return no(why, room, "%s does not say what meets what", m->name);
    }
    const bool bare = m->kind == MEASURE_WHEN || m->kind == MEASURE_SPAN;
    if (!bare && !*m->what) return no(why, room, "%s does not say what of", m->name);
    if (m->kind == MEASURE_WHEN && (!m->start.set || *m->start.at)) return no(why, room, "%s has no condition", m->name);
    if ((m->kind == MEASURE_FIND || m->kind == MEASURE_DERIV) && !m->start.set && m->of != MEASURE_OP && m->of != MEASURE_ANY)
        return no(why, room, "%s does not say where: AT or WHEN", m->name);
    return measure_each(m, pins, NULL) || no(why, room, long_one, m->name);
}

static void add(char *line, size_t room, const char *before, const char *text) {
    const size_t n = strlen(line);
    if (n + 1 < room) snprintf(line + n, room - n, "%s%s", before, text);
}

static void write_mark(const MeasureMark *mark, char *line, size_t room, const char *word) {
    if (!mark->set) return;
    if (*mark->at) {
        if (!strcmp(word, " when")) word = "";
        add(line, room, word, " at=");
        add(line, room, mark->at, "");
    } else {
        add(line, room, word, " ");
        add(line, room, mark->left, "=");
        add(line, room, mark->right, "");
        static const char *const way[] = {" cross=", " rise=", " fall="};
        if (*mark->count) add(line, room, way[mark->way], mark->count);
        else if (mark->way != PASS_ANY) add(line, room, way[mark->way], "1");
    }
    if (*mark->after) add(line, room, " td=", mark->after);
}

static void write_rest(const Measure *m, char *line, size_t room) {
    size_t kind = 0;
    while (KIND[kind].kind != m->kind) kind++;
    *line = 0;
    if (m->kind != MEASURE_WHEN && m->kind != MEASURE_SPAN) {
        add(line, room, KIND[kind].word, " ");
        add(line, room, m->what, "");
    }
    const bool span = m->kind == MEASURE_SPAN || m->stop.set || (m->start.set && m->kind != MEASURE_FIND && m->kind != MEASURE_DERIV && m->kind != MEASURE_WHEN);
    write_mark(&m->start, line, room, span ? " trig" : " when");
    write_mark(&m->stop, line, room, " targ");
    if (*m->from) add(line, room, " from=", m->from);
    if (*m->to) add(line, room, " to=", m->to);
}

void measure_write(const Measure *m, char *line, size_t room) {
    char rest[MEASURE_LINE];
    write_rest(m, rest, sizeof rest);
    snprintf(line, room, "%s%s%s %s", OF[m->of], m->of ? " " : "", m->name, skip(rest));
}

int measure_count(const char *lines) {
    int n = 0;
    for (const char *s = lines; s && *s; s += *s == '\n') { n += *s != '\n'; s += strcspn(s, "\n"); }
    return n;
}

/* The k-th line */
static bool line_of(const char *lines, int k, char *line, size_t room) {
    for (const char *s = lines; s && *s; s += *s == '\n') {
        const size_t n = strcspn(s, "\n");
        if (n && !k--) { snprintf(line, room, "%.*s", (int)n, s); return n < room; }
        s += n;
    }
    return false;
}

/* ---- values with a phase -------------------------------------------------------------------- */

typedef struct { double re, im; bool phased; } Pair;     /* phased: it has a size, whatever its phase is just now */
typedef struct All All;
static bool result_of(All *all, const char *name, Pair *value);
static bool named(const All *all, const char *name);

typedef struct {
    const char *at;
    All *all;
    const MeasureData *data;
    const double *re, *im;      /* the columns at one place */
    double x;
    char *why;
    size_t room;
    bool failed;
    int depth;
} Reader;

static Pair pair_sum(Reader *r);

static Pair fail_pair(Reader *r, const char *form, const char *what) {
    if (!r->failed) no(r->why, r->room, form, what);
    r->failed = true;
    return (Pair){0, 0, false};
}

static Pair times(Pair a, Pair b) { return (Pair){a.re * b.re - a.im * b.im, a.re * b.im + a.im * b.re, a.phased || b.phased}; }
static Pair over(Pair a, Pair b) {
    const double size = b.re * b.re + b.im * b.im;
    return (Pair){(a.re * b.re + a.im * b.im) / size, (a.im * b.re - a.re * b.im) / size, a.phased || b.phased};
}
static Pair to_the(Pair a, Pair b) {
    if (!a.im && !b.im && (a.re >= 0 || b.re == floor(b.re))) return (Pair){pow(a.re, b.re), 0, a.phased || b.phased};
    const double size = hypot(a.re, a.im), turn = atan2(a.im, a.re);
    if (size == 0) return (Pair){0, 0, true};
    const Pair e = times(b, (Pair){log(size), turn, true});
    return (Pair){exp(e.re) * cos(e.im), exp(e.re) * sin(e.im), true};
}

static int column(const MeasureData *data, bool current, const char *a, const char *b) {
    for (int k = 0; k < data->inputs; k++)
        if (data->input[k].current == current && !_stricmp(data->input[k].a, a) && !_stricmp(data->input[k].b, b)) return k;
    return -1;
}

/* What is missing is named as it was written */
static bool missing(const FormulaInput *in, char *why, size_t room) {
    char part[FORMULA_NAME], said[3 * FORMULA_NAME + 40];
    snprintf(part, sizeof part, "%s", in->a);
    char *pin = strchr(part, '#');
    if (pin) *pin++ = 0;
    if (in->current) snprintf(said, sizeof said, "there is no current I%s(%s) to read here", pin ? pin : "", part);
    else if (*in->b) snprintf(said, sizeof said, "there is no net %s or no net %s", in->a, in->b);
    else snprintf(said, sizeof said, "there is no net %s", in->a);
    return no(why, room, "%s", said);
}

static Pair pair_call(Reader *r, const char *name) {
    static const struct { const char *name; int does; } CALL[] = {
        {"mag", 0}, {"abs", 0}, {"m", 0}, {"ph", 1}, {"phase", 1}, {"p", 1}, {"re", 2}, {"real", 2}, {"r", 2}, {"im", 3}, {"imag", 3}, {"img", 3},
        {"db", 4}, {"sqrt", 5}, {"exp", 6}, {"ln", 7}, {"log", 7}, {"log10", 8}, {"conj", 9}, {"square", 10}, {"pow", 11}, {"max", 12}, {"min", 13},
        {"sin", 14}, {"cos", 15}, {"tan", 16}, {"atan", 17}, {"arctan", 17},
    };
    if (!_stricmp(name, "v") || !_stricmp(name, "i")) {
        FormulaInput in = {.current = tolower((unsigned char)*name) == 'i'};
        const char *shut = strchr(r->at, ')'), *comma = shut ? memchr(r->at, ',', (size_t)(shut - r->at)) : NULL;
        if (!shut) return fail_pair(r, "%s", "a bracket is missing");
        const char *stop = comma ? comma : shut;
        if (!put(in.a, sizeof in.a, r->at, (size_t)(stop - r->at)) || (comma && !put(in.b, sizeof in.b, comma + 1, (size_t)(shut - comma) - 1)))
            return fail_pair(r, "%s", "a name is too long");
        r->at = shut + 1;
        if (!r->data->points) return fail_pair(r, "%s", "a voltage or a current is read at some moment: use FIND with AT or WHEN");
        const int k = column(r->data, in.current, in.a, in.b);
        if (k < 0 || !r->data->re[k]) {
            if (!r->failed) missing(&in, r->why, r->room);
            r->failed = true;
            return (Pair){0, 0, false};
        }
        return (Pair){r->re[k], r->im ? r->im[k] : 0, r->im != NULL};
    }
    size_t k = 0;
    while (k < sizeof CALL / sizeof *CALL && _stricmp(name, CALL[k].name)) k++;
    if (k == sizeof CALL / sizeof *CALL) return fail_pair(r, "there is no function %s()", name);
    const int does = CALL[k].does;
    const Pair a = pair_sum(r);
    Pair b = {0, 0, false};
    r->at = skip(r->at);
    if (does >= 11 && does <= 13) {
        if (*r->at != ',') return fail_pair(r, "%s() needs two values", name);
        r->at++;
        b = pair_sum(r);
        r->at = skip(r->at);
    }
    if (*r->at != ')') return fail_pair(r, "%s", "a bracket is missing");
    r->at++;
    const double size = hypot(a.re, a.im), turn = atan2(a.im, a.re);
    switch (does) {
        case 0: return (Pair){size, 0, false};
        case 1: return (Pair){turn * 180 / M_PI, 0, false};
        case 2: return (Pair){a.re, 0, false};
        case 3: return (Pair){a.im, 0, false};
        case 4: return (Pair){20 * log10(size), 0, false};
        case 5: return to_the(a, (Pair){.5, 0, false});
        case 6: return (Pair){exp(a.re) * cos(a.im), a.im ? exp(a.re) * sin(a.im) : 0, a.phased};
        case 7: return (Pair){log(size), a.im || a.re < 0 ? turn : 0, a.phased || a.re < 0};
        case 8: return (Pair){log10(size), a.im || a.re < 0 ? turn / log(10) : 0, a.phased || a.re < 0};
        case 9: return (Pair){a.re, -a.im, a.phased};
        case 10: return times(a, a);
        case 11: return to_the(a, b);
        case 12: return (Pair){fmax(a.re, b.re), 0, false};
        case 13: return (Pair){fmin(a.re, b.re), 0, false};
        case 14: return (Pair){sin(a.re), 0, false};
        case 15: return (Pair){cos(a.re), 0, false};
        case 16: return (Pair){tan(a.re), 0, false};
        default: return (Pair){atan(a.re), 0, false};
    }
}

static Pair pair_one(Reader *r) {
    r->at = skip(r->at);
    if (r->failed || ++r->depth > 200) return fail_pair(r, "%s", "too many brackets");
    Pair v = {0, 0, false};
    if (*r->at == '-' || *r->at == '+') {
        const bool minus = *r->at++ == '-';
        v = pair_one(r);
        if (minus) v = (Pair){-v.re, -v.im, v.phased};
        r->depth--;
        return v;
    }
    if (*r->at == '(') {
        r->at++;
        v = pair_sum(r);
        r->at = skip(r->at);
        if (*r->at != ')') return fail_pair(r, "%s", "a bracket is missing");
        r->at++;
    } else if (isdigit((unsigned char)*r->at) || *r->at == '.') {
        const char *end;
        if (!formula_number(r->at, &v.re, &end)) return fail_pair(r, "'%.40s' is not a number", r->at);
        r->at = end;
    } else if (isalpha((unsigned char)*r->at) || *r->at == '_') {
        char name[64];
        r->at = take_word(r->at, name, sizeof name);
        if (*skip(r->at) == '(') { r->at = skip(r->at) + 1; v = pair_call(r, name); }
        else if (!_stricmp(name, "frequency") || !_stricmp(name, "freq") || !_stricmp(name, "hertz") || !_stricmp(name, "time")) v.re = r->x;
        else if (!_stricmp(name, "pi")) v.re = M_PI;
        else if (!_stricmp(name, "temp") && !named(r->all, name)) v.re = r->data->celsius;
        else if (!result_of(r->all, name, &v)) return fail_pair(r, "%s", r->why && *r->why ? r->why : name);
    } else return fail_pair(r, "'%.40s' cannot be read", r->at);
    r->at = skip(r->at);
    const bool star = r->at[0] == '*' && r->at[1] == '*';
    if (*r->at == '^' || star) {
        r->at += star ? 2 : 1;
        v = to_the(v, pair_one(r));
    }
    r->depth--;
    return v;
}

static Pair pair_product(Reader *r) {
    Pair v = pair_one(r);
    for (;;) {
        r->at = skip(r->at);
        const char c = *r->at;
        if (r->failed || (c != '*' && c != '/')) return v;
        r->at++;
        const Pair w = pair_one(r);
        v = c == '*' ? times(v, w) : over(v, w);
    }
}

static Pair pair_sum(Reader *r) {
    Pair v = pair_product(r);
    for (;;) {
        r->at = skip(r->at);
        const char c = *r->at;
        if (r->failed || (c != '+' && c != '-')) return v;
        r->at++;
        const Pair w = pair_product(r);
        const bool phased = v.phased || w.phased;
        v = c == '+' ? (Pair){v.re + w.re, v.im + w.im, phased} : (Pair){v.re - w.re, v.im - w.im, phased};
    }
}

/* ---- working them out ----------------------------------------------------------------------- */

struct All {
    const char *lines;
    int count;
    const MeasureData *data;
    int sets;
    MeasureResult *out;
    enum { TO_DO, BUSY, DONE } *state;
    bool phased;                /* a result with a phase was asked for */
    int deep;                   /* results that wait for the one that is worked out */
    char why[120];
};

static void work(All *all, int k);

static int place_of(const All *all, const char *name) {
    int k = 0;
    while (k < all->count && _stricmp(all->out[k].name, name)) k++;
    return k;
}
static bool named(const All *all, const char *name) { return place_of(all, name) < all->count; }

static bool result_of(All *all, const char *name, Pair *value) {
    const int k = place_of(all, name);
    if (k == all->count) return no(all->why, sizeof all->why, "%s has no value", name);
    if (all->state[k] == BUSY) return no(all->why, sizeof all->why, "%s goes round in a circle", name);
    if (all->state[k] == TO_DO && all->deep >= MOST_IN_A_ROW) return no(all->why, sizeof all->why, "it needs %s and too many others in a row", name);
    all->deep++;
    work(all, k);
    all->deep--;
    if (!all->out[k].ok) return no(all->why, sizeof all->why, "it needs %s, which failed", name);
    *value = (Pair){all->out[k].value, all->out[k].phasor ? all->out[k].im : 0, all->out[k].phasor};
    all->phased = all->phased || all->out[k].phasor;
    return true;
}

static bool look_up(void *context, const char *name, double *value) {
    const All *all = context;
    Pair v;
    if (!_stricmp(name, "temp") && all->sets && !named(all, name)) { *value = all->data[0].celsius; return true; }
    if (!result_of(context, name, &v)) return false;
    *value = v.re;
    return true;
}

/* A number, or a formula of numbers and other results */
static bool constant(All *all, const char *text, double *value, char *why, size_t room) {
    char said[120] = "";
    *all->why = 0;
    if (formula_constant(text, look_up, all, value, said, sizeof said)) return true;
    return no(why, room, "%s", *all->why ? all->why : said);
}

/* A formula over the axis of one analysis */
typedef struct {
    All *all;
    const MeasureData *data;
    const char *text;
    Formula *f;                 /* NULL where values have a phase */
    int from[FORMULA_INPUTS];   /* the column of each of its inputs */
    int inputs;
    double *re, *im;            /* columns at one place, while it is worked out there */
    char *why;
    size_t room;
    bool failed;
} Course;

static Pair course_read(Course *c, const double *re, const double *im, double x) {
    if (c->f) {
        double in[FORMULA_INPUTS];
        for (int k = 0; k < c->inputs; k++) in[k] = re[c->from[k]];
        const double y = formula_value(c->f, in, x, c->data->celsius, NULL);
        if (!isfinite(y) && !c->failed) { c->failed = true; no(c->why, c->room, "%s has no finite value everywhere", c->text); }
        return (Pair){y, 0, false};
    }
    Reader r = {.at = c->text, .all = c->all, .data = c->data, .re = re, .im = im, .x = x, .why = c->all->why, .room = sizeof c->all->why};
    *c->all->why = 0;
    Pair v = pair_sum(&r);
    if (!r.failed && *skip(r.at)) fail_pair(&r, "'%.40s' cannot be read", r.at);
    if (!r.failed && !(isfinite(v.re) && isfinite(v.im))) fail_pair(&r, "%s has no finite value everywhere", c->text);
    if (r.failed && !c->failed) { c->failed = true; no(c->why, c->room, "%s", c->all->why); }
    return v;
}

static Pair course_point(Course *c, int i) {
    for (int k = 0; k < c->data->inputs; k++) {
        c->re[k] = c->data->re[k] ? c->data->re[k][i] : 0;
        c->im[k] = c->data->im && c->data->im[k] ? c->data->im[k][i] : 0;
    }
    return course_read(c, c->re, c->im, c->data->x[i]);
}

/* The interval that x is in, as the number of its first point */
static int interval(const MeasureData *d, double x) {
    int lo = 0, hi = d->points - 1;
    while (hi - lo > 1) { const int mid = (lo + hi) / 2; if (d->x[mid] <= x) lo = mid; else hi = mid; }
    return lo;
}

static Pair course_at(Course *c, double x) {
    const MeasureData *d = c->data;
    if (d->points < 2 || x <= d->x[0]) return course_point(c, 0);
    if (x >= d->x[d->points - 1]) return course_point(c, d->points - 1);
    const int i = interval(d, x);
    if (x == d->x[i]) return course_point(c, i);
    if (d->between && d->between(d->context, x, c->re, c->im)) return course_read(c, c->re, c->im, x);
    const Pair a = course_point(c, i), b = course_point(c, i + 1);
    const double part = (x - d->x[i]) / (d->x[i + 1] - d->x[i]);
    return (Pair){a.re + part * (b.re - a.re), a.im + part * (b.im - a.im), a.phased};
}

static bool course_open(Course *c, All *all, const MeasureData *data, const char *text, char *why, size_t room) {
    memset(c, 0, sizeof *c);
    c->all = all;
    c->data = data;
    c->text = text;
    c->why = why;
    c->room = room;
    c->re = calloc(2 * (size_t)MAX(1, data->inputs), sizeof *c->re);
    if (!c->re) return no(why, room, "%s", "out of memory");
    c->im = c->re + MAX(1, data->inputs);
    if (data->im) return true;
    char said[120] = "";
    *all->why = 0;
    c->f = formula_parse(text, look_up, all, said, sizeof said);
    if (!c->f) return no(why, room, "%s", *all->why ? all->why : said);
    const FormulaInput *in;
    c->inputs = formula_inputs(c->f, &in);
    for (int k = 0; k < c->inputs; k++) {
        c->from[k] = column(data, in[k].current, in[k].a, in[k].b);
        if (c->from[k] < 0 || !data->re[c->from[k]]) return missing(&in[k], why, room);
    }
    return true;
}

static void course_close(Course *c) {
    formula_free(c->f);
    free(c->re);
}

/* How far apart the two sides are. They meet where it is 0. */
static double apart(Course *left, Course *right, double x) { return course_at(left, x).re - course_at(right, x).re; }

/* Where between two points of the axis they meet. NAN if one of them only jumps to the other side, as a phase does that goes on
   at 180 degrees after -180: however close the two points come, the sides stay as far apart. */
static double meeting(Course *left, Course *right, double x0, double d0, double x1, double d1) {
    const MeasureData *d = left->data;
    if (d1 == 0) return x1;
    if (d0 == 0) return x0;
    if (!d->between) return x0 + (x1 - x0) * d0 / (d0 - d1);
    const double before = fabs(d0 - d1);
    for (int k = 0; k < PARTS_OF_ONE && x1 - x0 > 1e-13 * x1; k++) {
        double x = x0 + (x1 - x0) * d0 / (d0 - d1);
        if (k % 3 == 2 || !(x > x0 && x < x1)) x = .5 * (x0 + x1);
        const double y = apart(left, right, x);
        if (y == 0) return x;
        if ((y > 0) == (d0 > 0)) { x0 = x; d0 = y; } else { x1 = x; d1 = y; }
    }
    if (fabs(d0 - d1) > .5 * before) return NAN;
    return x0 + (x1 - x0) * d0 / (d0 - d1);
}

/* Going up counts where a value reaches the other from below or leaves it upward, whichever is first, and going down the
   same way round. One that only touches does both. */
static bool mark_place(All *all, const MeasureMark *mark, const MeasureData *data, double *place, char *why, size_t room) {
    if (*mark->at) {
        if (!constant(all, mark->at, place, why, room)) return false;
        const double end = data->x[data->points - 1], slack = 1e-9 * fabs(end);
        if (*place < data->x[0] - slack || *place > end + slack) {
            char said[64];
            snprintf(said, sizeof said, "%.6g is outside the run", *place);
            return no(why, room, "%s", said);
        }
        *place = CLAMP(*place, data->x[0], end);
        return true;
    }
    double after = data->x[0], count = 1;
    const bool last = !_stricmp(mark->count, "last");
    if (*mark->after && !constant(all, mark->after, &after, why, room)) return false;
    if (*mark->count && !last && !constant(all, mark->count, &count, why, room)) return false;
    if (count < 1 || count != floor(count)) return no(why, room, "'%.40s' is not a number of times", mark->count);
    Course left, right;
    bool ok = course_open(&left, all, data, mark->left, why, room);
    ok = course_open(&right, all, data, mark->right, why, room) && ok;
    bool found = false;
    if (ok) {
        int side = 0, seen = 0, i = 0;
        double x0 = MAX(after, data->x[0]), d0 = apart(&left, &right, x0);
        side = (d0 > 0) - (d0 < 0);
        while (i < data->points && data->x[i] <= x0) i++;
        for (; i < data->points && !left.failed && !right.failed; i++) {
            const double x1 = data->x[i], d1 = course_point(&left, i).re - course_point(&right, i).re;
            double at = 0;
            int way = 0;
            if (side >= 0 && d1 <= 0 && d0 > 0) { way = -1; at = meeting(&left, &right, x0, d0, x1, d1); }
            else if (side <= 0 && d1 >= 0 && d0 < 0) { way = 1; at = meeting(&left, &right, x0, d0, x1, d1); }
            else if (d0 == 0 && d1 > 0 && side <= 0) { way = 1; at = x0; }
            else if (d0 == 0 && d1 < 0 && side >= 0) { way = -1; at = x0; }
            if (way) {
                side = way;
                if (!isnan(at) && (mark->way == PASS_ANY || (mark->way == PASS_RISE) == (way > 0))) {
                    *place = at;
                    found = last || ++seen == (int)count;
                    if (found && !last) break;
                }
            }
            x0 = x1;
            d0 = d1;
        }
        if (left.failed || right.failed) ok = false;
        else if (!found) {
            char said[120];
            snprintf(said, sizeof said, "%.40s=%.40s %s", mark->left, mark->right, count > 1 ? "does not happen that often" : "does not happen");
            no(why, room, "%s", said);
        }
    }
    course_close(&left);
    course_close(&right);
    return ok && found;
}

/* How steep it is at x. Each interval has its slope in its middle, and between two middles it goes from one to the other. */
static Pair slope_of(Course *c, int i) {
    const MeasureData *d = c->data;
    const Pair a = course_point(c, i), b = course_point(c, i + 1);
    return (Pair){(b.re - a.re) / (d->x[i + 1] - d->x[i]), (b.im - a.im) / (d->x[i + 1] - d->x[i]), a.phased};
}
static Pair slope_at(Course *c, double x) {
    const MeasureData *d = c->data;
    if (d->points < 2) return (Pair){0, 0, false};
    const int i = interval(d, x);
    const double here = .5 * (d->x[i] + d->x[i + 1]);
    const Pair s = slope_of(c, i);
    const int j = x < here ? i - 1 : i + 1;
    if (j < 0 || j + 1 >= d->points) return s;
    const double part = (x - here) / (.5 * (d->x[j] + d->x[j + 1]) - here);
    const Pair t = slope_of(c, j);
    return (Pair){s.re + (t.re - s.re) * part, s.im + (t.im - s.im) * part, s.phased};
}

static double size_of(Pair v) { return v.phased ? hypot(v.re, v.im) : v.re; }

/* What a stretch of the axis comes to */
static bool over_stretch(Course *c, MeasureResult *r, double a, double b) {
    const MeasureData *d = c->data;
    double x0 = a, area = 0, square = 0;
    Pair y0 = course_at(c, a), top = y0, low = y0;
    double top_at = a, low_at = a;
    int i = 0;
    while (i < d->points && d->x[i] <= a) i++;
    for (bool end = b <= a; !end && !c->failed; i++) {
        end = i >= d->points || d->x[i] >= b;
        const double x1 = end ? b : d->x[i];
        const Pair y1 = end ? course_at(c, b) : course_point(c, i);
        const double s0 = size_of(y0), s1 = size_of(y1);
        area += .5 * (s0 + s1) * (x1 - x0);
        square += (s0 * s0 + s0 * s1 + s1 * s1) / 3 * (x1 - x0);
        if (size_of(y1) > size_of(top)) { top = y1; top_at = x1; }
        if (size_of(y1) < size_of(low)) { low = y1; low_at = x1; }
        x0 = x1;
        y0 = y1;
    }
    if (c->failed) return false;
    const double length = b - a;
    Pair v = {0, 0, false};
    switch (r->kind) {
        case MEASURE_AVG: v.re = length > 0 ? area / length : size_of(y0); break;
        case MEASURE_RMS: v.re = length > 0 ? sqrt(square / length) : fabs(size_of(y0)); break;
        case MEASURE_INTEG: v.re = d->of == MEASURE_NOISE ? sqrt(square) : area; break;     /* noise adds up as power */
        case MEASURE_MAX: v = top; r->at = top_at; break;
        case MEASURE_MIN: v = low; r->at = low_at; break;
        case MEASURE_MAX_AT: v.re = top_at; break;
        case MEASURE_MIN_AT: v.re = low_at; break;
        default: v.re = size_of(top) - size_of(low); break;
    }
    r->value = v.re;
    r->im = v.im;
    r->phasor = v.im != 0;
    return true;
}

static const MeasureData *data_for(const All *all, MeasureOf of) {
    for (int k = 0; k < all->sets; k++) if ((all->data[k].points > 0 || all->data[k].failed) && (of == MEASURE_ANY || all->data[k].of == of)) return &all->data[k];
    return NULL;
}

static bool work_out(All *all, const Measure *m, MeasureResult *r) {
    char *why = r->why;
    const size_t room = sizeof r->why;
    if (m->kind == MEASURE_PARAM) {
        all->phased = false;
        *all->why = 0;
        if (formula_constant(m->what, look_up, all, &r->value, why, room) && !all->phased) { *why = 0; return true; }
        /* It may read something with a phase, or use a function that only those have. An operating point has one moment,
           so there it may read the circuit as well. */
        const MeasureData none = {.celsius = all->sets ? all->data[0].celsius : 27}, *op = data_for(all, MEASURE_OP);
        double *at = op && !op->failed ? calloc((size_t)op->inputs + 1, sizeof *at) : NULL;
        for (int k = 0; at && k < op->inputs; k++) at[k] = op->re[k] ? op->re[k][0] : 0;
        Reader reader = {.at = m->what, .all = all, .data = at ? op : &none, .re = at, .why = all->why, .room = sizeof all->why};
        *all->why = 0;
        const Pair v = pair_sum(&reader);
        if (!reader.failed && *skip(reader.at)) fail_pair(&reader, "'%.40s' cannot be read", reader.at);
        if (!reader.failed && !(isfinite(v.re) && isfinite(v.im))) fail_pair(&reader, "%s is not a finite number", m->what);
        free(at);
        if (reader.failed) { if (*all->why) no(why, room, "%s", all->why); return false; }
        *why = 0;
        r->value = v.re;
        r->im = v.im;
        r->phasor = v.im != 0;
        return true;
    }
    const MeasureData *d = data_for(all, m->of);
    static const char *const RUN[] = {"no analysis has run", "it needs a .tran", "it needs an .ac", "it needs a .noise", "it needs an .op", "a .dc is not run here"};
    if (!d) return no(why, room, "%s", RUN[m->of]);
    if (d->failed) return no(why, room, "%s", d->failed);
    r->of = d->of;
    double a = d->x[0], b = d->x[d->points - 1];
    if (m->kind == MEASURE_FIND || m->kind == MEASURE_DERIV) {
        double x = a;
        if (m->start.set ? !mark_place(all, &m->start, d, &x, why, room) : d->points > 1 && !no(why, room, "%s", "it does not say where: AT or WHEN")) return false;
        Course c;
        bool ok = course_open(&c, all, d, m->what, why, room);
        if (ok) {
            const Pair v = m->kind == MEASURE_FIND ? course_at(&c, x) : slope_at(&c, x);
            r->value = v.re;
            r->im = v.im;
            r->phasor = v.im != 0;
        }
        ok = ok && !c.failed;
        if (d->points > 1) r->at = x;
        course_close(&c);
        return ok;
    }
    if (m->kind == MEASURE_WHEN) return mark_place(all, &m->start, d, &r->value, why, room);
    if (m->start.set && !mark_place(all, &m->start, d, &a, why, room)) return false;
    if (m->stop.set && !mark_place(all, &m->stop, d, &b, why, room)) return false;
    if (*m->from && !constant(all, m->from, &a, why, room)) return false;
    if (*m->to && !constant(all, m->to, &b, why, room)) return false;
    r->from = a;
    r->to = b;
    if (m->kind == MEASURE_SPAN) { r->value = b - a; return true; }
    if (a > b) { const double t = a; a = b; b = t; }
    if (a > d->x[d->points - 1] || b < d->x[0]) return no(why, room, "%s", "nothing of that stretch is in the run");
    a = MAX(a, d->x[0]);
    b = MIN(b, d->x[d->points - 1]);
    r->from = a;                /* what it was worked out over */
    r->to = b;
    Course c;
    const bool ok = course_open(&c, all, d, m->what, why, room) && over_stretch(&c, r, a, b);
    course_close(&c);
    return ok;
}

static void work(All *all, int k) {
    if (all->state[k] != TO_DO) return;
    all->state[k] = BUSY;
    MeasureResult *r = &all->out[k];
    char *line = malloc(MEASURE_LINE);
    Measure *m = malloc(sizeof *m);
    r->value = r->im = 0;
    r->from = r->to = r->at = NAN;
    const bool phased = all->phased;
    r->ok = line && m && line_of(all->lines, k, line, MEASURE_LINE) && measure_parse(line, m, r->why, sizeof r->why) && work_out(all, m, r);
    all->phased = phased;
    if (r->ok && !(isfinite(r->value) && isfinite(r->im))) { r->ok = false; no(r->why, sizeof r->why, "%s", "it is not a finite number"); }
    if (r->ok) *r->why = 0;
    free(line);
    free(m);
    all->state[k] = DONE;
}

void measure_all(const char *lines, const MeasureData *data, int sets, MeasureResult *out) {
    All all = {.lines = lines, .count = measure_count(lines), .data = data, .sets = sets, .out = out};
    memset(out, 0, (size_t)all.count * sizeof *out);
    all.state = calloc((size_t)MAX(1, all.count), sizeof *all.state);
    char *line = malloc(MEASURE_LINE), *rest = malloc(MEASURE_LINE);
    Measure *m = malloc(sizeof *m);
    for (int k = 0; k < all.count && line && rest && m; k++) {      /* every name first: one may be used before its line */
        MeasureResult *r = &out[k];
        const bool ok = line_of(lines, k, line, MEASURE_LINE) && measure_parse(line, m, r->why, sizeof r->why);
        snprintf(r->name, sizeof r->name, "%s", *m->name ? m->name : "?");
        r->of = m->of;
        r->kind = m->kind;
        if (!ok) continue;
        write_rest(m, rest, MEASURE_LINE);
        snprintf(r->what, sizeof r->what, "%s", skip(rest));
    }
    for (int k = 0; k < all.count && all.state; k++) work(&all, k);
    free(all.state);
    free(line);
    free(rest);
    free(m);
}

/* ---- what they read ------------------------------------------------------------------------- */

typedef struct { FormulaInput *list; int count, room; } Wanted;

/* Finds V(...) and I(...) in the text itself, so that a formula with a function we do not have is still looked through */
static bool want(void *context, char *text, size_t size) {
    Wanted *w = context;
    (void)size;
    for (const char *s = text; *s; s++) {
        const char c = (char)tolower((unsigned char)*s);
        if ((c != 'v' && c != 'i') || (s > text && in_word(s[-1])) || *skip(s + 1) != '(') continue;
        FormulaInput in = {.current = c == 'i'};
        const char *open = skip(s + 1) + 1, *shut = strchr(open, ')');
        if (!shut) return true;
        const char *comma = memchr(open, ',', (size_t)(shut - open)), *stop = comma ? comma : shut;
        if (!put(in.a, sizeof in.a, open, (size_t)(stop - open)) || (comma && !put(in.b, sizeof in.b, comma + 1, (size_t)(shut - comma) - 1))) continue;
        int k = 0;
        while (k < MIN(w->count, w->room) && !(w->list[k].current == in.current && !_stricmp(w->list[k].a, in.a) && !_stricmp(w->list[k].b, in.b))) k++;
        if (k < MIN(w->count, w->room)) continue;
        if (w->count < w->room) w->list[w->count] = in;
        w->count++;
    }
    return true;
}

int measure_inputs(const char *lines, MeasureOf of, FormulaInput *list, int room) {
    Wanted w = {list, 0, room};
    char *line = malloc(MEASURE_LINE);
    Measure *m = malloc(sizeof *m);
    const int count = measure_count(lines);
    for (int k = 0; k < count && line && m; k++)
        if (line_of(lines, k, line, MEASURE_LINE) && measure_parse(line, m, NULL, 0) && (m->of == of || m->of == MEASURE_ANY || of == MEASURE_ANY))
            measure_each(m, want, &w);
    free(line);
    free(m);
    return w.count;
}
