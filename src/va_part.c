/**
 * Circuit Playground - parts whose equations are a Verilog-A module. See va_part.h.
 */

#include <ctype.h>
#include <float.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <pthread.h>
#endif

#include "va_part.h"
#include "types.h"

/* ---- the library ------------------------------------------------------------------------------ */

typedef struct { char *name, *text; } Extra;
typedef struct { VaId id; char called[64]; char *text; Extra *extra; int extras; VaFile *file; } Source;
typedef struct { VaId id; char *text; } Settings;
typedef struct { VaId key; const VaModule *module; char *given; int ports; double kelvin; VaCard *card; } Made;

static Source *g_source;
static Settings *g_settings;
static Made *g_made;
static int g_sources, g_sets, g_mades;

/* A frequency sweep has a thread of its own. */
#ifdef _WIN32
static SRWLOCK g_lock = SRWLOCK_INIT;
static void lock(void) { AcquireSRWLockExclusive(&g_lock); }
static void unlock(void) { ReleaseSRWLockExclusive(&g_lock); }
#else
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static void lock(void) { pthread_mutex_lock(&g_lock); }
static void unlock(void) { pthread_mutex_unlock(&g_lock); }
#endif

static VaId mark(VaId h, const void *what, size_t size) {
    const unsigned char *p = what;
    for (size_t k = 0; k < size; k++) h = (h ^ p[k]) * 1099511628211ull;
    return h;
}
#define MARK 14695981039346656037ull
static VaId mark_text(VaId h, const char *s) { return mark(h, s, strlen(s) + 1); }

static char *own(const char *s) {
    size_t n = strlen(s) + 1;
    char *t = malloc(n);
    return t ? memcpy(t, s, n) : NULL;
}

/* Room for one more in an array of n. The arrays grow by doubling. */
static bool room(void **list, int n, size_t each) {
    if (n & (n - 1) || (n && n < 4)) return true;
    void *more = realloc(*list, (size_t)(n ? 2 * n : 4) * each);
    if (more) *list = more;
    return more != NULL;
}

static void drop_extras(Extra *extra, int n) {
    for (int k = 0; k < n; k++) { free(extra[k].name); free(extra[k].text); }
    free(extra);
}

/* Remember what a text includes, because the file it came from may not be there next time. */
typedef struct { VaOpen open; void *context; Extra *extra; int extras; } Opening;
static char *open_and_keep(void *context, const char *name) {
    Opening *o = context;
    for (int k = 0; k < o->extras; k++) if (!strcmp(o->extra[k].name, name)) return own(o->extra[k].text);
    char *text = o->open ? o->open(o->context, name) : NULL;
    if (!text) return NULL;
    if (room((void **)&o->extra, o->extras, sizeof *o->extra)) {
        Extra e = {own(name), own(text)};
        if (e.name && e.text) o->extra[o->extras++] = e;
        else { free(e.name); free(e.text); }
    }
    return text;
}

static Source *source_of(VaId id) {
    for (int k = 0; k < g_sources; k++) if (g_source[k].id == id) return &g_source[k];
    return NULL;
}

/* Takes over the extras. */
static VaId keep(const char *text, const char *called, Opening *o, char *err, size_t err_size) {
    VaFile *file = va_read(text, called, open_and_keep, o, err, err_size);
    if (file && err_size) err[0] = 0;
    VaId id = mark_text(MARK, text);
    for (int k = 0; k < o->extras; k++) id = mark_text(mark_text(id, o->extra[k].name), o->extra[k].text);
    if (!id) id = 1;
    lock();
    char *copy = NULL;
    Source *had = file ? source_of(id) : NULL;
    if (had) {
        /* Asked for again, it counts as the latest. */
        Source it = *had;
        memmove(had, had + 1, (size_t)(&g_source[g_sources] - had - 1) * sizeof *had);
        g_source[g_sources - 1] = it;
    } else if (file && (copy = own(text)) && room((void **)&g_source, g_sources, sizeof *g_source)) {
        Source *s = &g_source[g_sources++];
        *s = (Source){.id = id, .text = copy, .extra = o->extra, .extras = o->extras, .file = file};
        snprintf(s->called, sizeof s->called, "%s", called);
        file = NULL;
        copy = NULL;
        o->extra = NULL;
        o->extras = 0;
    } else {
        if (file && err_size) snprintf(err, err_size, "out of memory");
        id = 0;
    }
    unlock();
    free(copy);
    va_free(file);
    drop_extras(o->extra, o->extras);
    return id;
}

VaId va_keep(const char *text, const char *called, VaOpen open, void *context, char *err, size_t err_size) {
    Opening o = {.open = open, .context = context};
    return keep(text, called, &o, err, err_size);
}

static char *whole_file(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *text = size >= 0 && size < 32L * 1024 * 1024 ? malloc((size_t)size + 1) : NULL;
    if (text) text[fread(text, 1, (size_t)size, f)] = 0;
    fclose(f);
    return text;
}

static const char *file_part(const char *path) {
    const char *cut = strrchr(path, '/'), *back = strrchr(path, '\\');
    if (back > cut) cut = back;
    return cut ? cut + 1 : path;
}

/* An included file stands next to the one that includes it. */
static char *beside(void *path, const char *name) {
    char full[1024];
    snprintf(full, sizeof full, "%.*s%s", (int)(file_part(path) - (const char *)path), (const char *)path, name);
    return whole_file(full);
}

VaId va_keep_file(const char *path, char *err, size_t err_size) {
    char *text = whole_file(path);
    if (!text) { snprintf(err, err_size, "cannot open %s", file_part(path)); return 0; }
    VaId id = va_keep(text, file_part(path), beside, (void *)path, err, err_size);
    free(text);
    return id;
}

VaId va_keep_settings(const char *settings) {
    if (!settings || !settings[0]) return 0;
    VaId id = mark_text(MARK, settings);
    lock();
    bool there = false;
    for (int k = 0; k < g_sets; k++) there |= g_settings[k].id == id;
    if (!there) {
        char *copy = own(settings);
        if (copy && room((void **)&g_settings, g_sets, sizeof *g_settings)) g_settings[g_sets++] = (Settings){id, copy};
        else { free(copy); id = 0; }
    }
    unlock();
    return id;
}

const char *va_settings(VaId id) {
    const char *text = "";
    lock();
    for (int k = 0; k < g_sets; k++) if (g_settings[k].id == id) text = g_settings[k].text;
    unlock();
    return text;
}

const VaModule *va_kept_at(VaId source, int k) {
    lock();
    const Source *s = source_of(source);
    const VaFile *f = s ? s->file : NULL;
    unlock();
    return f && k >= 0 && k < va_modules(f) ? va_module(f, k) : NULL;
}

/* A part has room for so much of the name of its module. */
#define NAME_ROOM (sizeof ((Component *)0)->props.va.module - 1)

const VaModule *va_kept(VaId source, const char *module) {
    const VaModule *m;
    for (int k = 0; (m = va_kept_at(source, k)) != NULL; k++) if (!_strnicmp(va_name(m), module, NAME_ROOM)) return m;
    return NULL;
}

const VaModule *va_find(const char *module, VaId *source) {
    for (int k = g_sources - 1; k >= 0; k--) {
        const VaModule *m = va_kept(g_source[k].id, module);
        if (!m) continue;
        if (source) *source = g_source[k].id;
        return m;
    }
    return NULL;
}

bool va_has(const VaModule *module, const char *param) {
    if (va_compiled_takes(module, param)) return true;
    for (int k = 0; k < va_params(module); k++) if (!_stricmp(va_param(module, k).name, param)) return true;
    return false;
}

const char *va_source_name(VaId source) {
    lock();
    const Source *s = source_of(source);
    unlock();
    return s ? s->called : "";
}

/* ---- the part --------------------------------------------------------------------------------- */

#define VA(p) ((p)->props.va)
#define LEAK 1e-15       /* from an inner node to ground, so that one that nothing holds has a voltage (S) */

void va_become(Component *part, VaId source, const VaModule *module, int ports) {
    VA(part).source = source;
    snprintf(VA(part).module, sizeof VA(part).module, "%s", va_name(module));
    part->va.card = NULL;
    part->num_terminals = ports < MAX_TERMINALS ? ports : MAX_TERMINALS;
}

bool va_ready(Component *part, char *err, size_t err_size) {
    double kelvin = g_environment.temperature + 273.15;
    VaId key = mark(MARK, &VA(part).source, sizeof(VaId));
    key = mark(mark(key, &VA(part).settings, sizeof(VaId)), &kelvin, sizeof kelvin);
    key = mark(key, &part->num_terminals, sizeof part->num_terminals);
    key = mark_text(mark_text(key, VA(part).module), VA(part).given);
    if (part->va.card && part->va.key == key) return true;
    part->va.card = NULL;
    part->va.start.n = 0;
    const VaModule *m = va_kept(VA(part).source, VA(part).module);
    if (!m) {
        snprintf(err, err_size, "%s: there is no Verilog-A module called %s", part->label, VA(part).module);
        return false;
    }
    /* What the part itself says comes last, and counts. */
    const char *shared = va_settings(VA(part).settings);
    size_t size = strlen(shared) + strlen(VA(part).given) + 2;
    char *given = malloc(size), why[300] = "out of memory";
    if (given) snprintf(given, size, "%s %s", shared, VA(part).given);
    lock();
    const VaCard *card = NULL;
    for (int k = 0; given && k < g_mades && !card; k++)
        if (g_made[k].key == key && g_made[k].module == m && g_made[k].ports == part->num_terminals &&
            g_made[k].kelvin == kelvin && !strcmp(g_made[k].given, given)) card = g_made[k].card;
    if (!card && given) {
        VaCard *fresh = va_card(m, given, part->num_terminals, kelvin, why, sizeof why);
        if (fresh && room((void **)&g_made, g_mades, sizeof *g_made)) {
            g_made[g_mades++] = (Made){key, m, given, part->num_terminals, kelvin, fresh};
            given = NULL;
            card = fresh;
        } else va_card_free(fresh);
    }
    unlock();
    free(given);
    if (!card) {
        snprintf(err, err_size, "%s: %s", part->label, why);
        return false;
    }
    part->va.card = card;
    part->va.key = key;
    return true;
}

const char *va_note(const Component *part) {
    const char *note = part->va.card ? va_shape(part->va.card)->note : NULL;
    return note ? note : "";
}

int va_rows(const Component *part) { return part->va.card ? va_shape(part->va.card)->rows : 0; }
int va_rates(const Component *part) { return part->va.card ? va_shape(part->va.card)->rates : 0; }

static int row_of(const Component *part, int kind, int i) {
    const VaShape *s = part->va.card ? va_shape(part->va.card) : NULL;
    for (int k = 0; s && k < s->rows; k++) if ((int)s->row[k].kind == kind && !i--) return k;
    return -1;
}
int va_rate_row(const Component *part, int i) { return row_of(part, VA_RATE, i); }
int va_inner_row(const Component *part, int i) { return row_of(part, VA_NODE, i); }
bool va_integrates(const Component *part) { return row_of(part, VA_SUM, 0) >= 0; }

/* Pairs of pins with a current between them that is not one of charge. As many as it returns, two at most. */
int va_leaks(const Component *part, int pair[2][2]) {
    const VaShape *s = part->va.card ? va_shape(part->va.card) : NULL;
    int n = 0;
    for (int k = 0; s && k < s->flows && n < 2; k++) {
        const VaFlow *f = &s->flow[k];
        if (f->a < 0 || f->b < 0 || f->a >= s->ports || f->b >= s->ports) continue;
        /* A current that only depends on rates is one of charge. */
        unsigned long long volts = s->reads[f->out];
        for (int i = 0; i < s->rows; i++) if (s->row[i].kind == VA_RATE) volts &= ~(1ull << (s->ports + i));
        if (!volts) continue;
        pair[n][0] = f->a;
        pair[n++][1] = f->b;
    }
    return n;
}

/* The pins that charge i depends on, a bit for each */
unsigned long long va_charged(const Component *part, int i) {
    int k = va_rate_row(part, i);
    if (k < 0) return 0;
    const VaShape *s = va_shape(part->va.card);
    return s->reads[s->row[k].out] & (s->ports < 64 ? (1ull << s->ports) - 1 : ~0ull);
}

typedef struct { Matrix *A; Vector *b; const int *at; const double *x; int n; } Into;

/* `share` of an output and its slopes, on the left of row r */
static void left(const Into *t, int r, double share, double value, const double *slope) {
    if (r < 0) return;
    for (int j = 0; j < t->n; j++) {
        if (slope[j] == 0) continue;
        if (t->at[j] >= 0) matrix_add(t->A, r, t->at[j], share * slope[j]);
        value -= slope[j] * t->x[j];
    }
    vector_add(t->b, r, -share * value);
}

/* What was stored when the step began, from the unknowns there. Every turn of Newton's method needs it, and it is the same
   throughout a step. */
static bool stored_at(Component *part, double *space, const double *was, double time, double *before) {
    const VaShape *s = va_shape(part->va.card);
    VaKept *kept = &part->va.start;
    size_t size = (size_t)s->unknowns * sizeof *was;
    bool fits = s->unknowns <= VA_KEEPS, known = kept->n == s->unknowns && kept->time == time && !memcmp(kept->at, was, size);
    if (!known) {
        kept->n = 0;
        if (!va_stored(part->va.card, space, was, time, before) || !all_numbers(before, s->outputs)) return false;
        if (!fits) return true;
        memcpy(kept->at, was, size);
    }
    for (int k = 0, i = 0; k < s->rows; k++) {
        if (s->row[k].kind != VA_RATE && s->row[k].kind != VA_SUM) continue;
        double *mine = &before[s->row[k].out], *keep = &kept->out[i++];
        if (known) *mine = *keep; else *keep = *mine;
    }
    kept->time = time;
    kept->n = s->unknowns;
    return true;
}

void va_stamp(Component *part, Matrix *A, Vector *b, const int *n, int first, const Vector *trial, double dt, double time,
              double theta) {
    const VaCard *card = part->va.card;
    if (!card) return;
    const VaShape *s = va_shape(card);
    int ports = s->ports, all = s->unknowns, outs = s->outputs;
    bool moves = g_stamp_prev_step && dt > 0, limited = false;
    int at[VA_UNKNOWNS];
    double x[VA_UNKNOWNS], was[VA_UNKNOWNS], some[2048];
    for (int k = 0; k < all; k++) {
        at[k] = k < ports ? n[k] - 1 : first + k - ports;
        x[k] = trial && at[k] >= 0 ? vector_get((Vector *)trial, at[k]) : 0;
        was[k] = moves && at[k] >= 0 ? vector_get(g_stamp_prev_step, at[k]) : 0;
    }
    size_t work = va_work(card), need = work + (size_t)outs * (size_t)(all + 2);
    double *space = need > sizeof some / sizeof *some ? malloc(need * sizeof *space) : some;
    if (!space) { g_junction_limited = true; return; }
    double *out = space + work, *before = out + outs, *slope = before + outs;

    VaMoment now = {time, moves ? VA_TRAN : VA_STATIC | VA_TRAN, g_stamp_read_only ? NULL : part->held, &limited};
    bool good = va_run(card, space, x, now, out, slope);
    bool stores = moves && (s->rates || s->sums);
    good = good && all_numbers(out, outs) && all_numbers(slope, outs * all) && (!stores || stored_at(part, space, was, time - dt, before));
    /* Without equations there is no solution, and the step is tried again shorter. */
    if (!good || limited) g_junction_limited = true;
    if (!good) { if (space != some) free(space); return; }

    Into to = {A, b, at, x, all};
    double many = VA(part).many;
    for (int k = 0; k < s->flows; k++) {
        const VaFlow *f = &s->flow[k];
        if (f->a >= 0) left(&to, at[f->a], many, out[f->out], slope + (size_t)f->out * all);
        if (f->b >= 0) left(&to, at[f->b], -many, out[f->out], slope + (size_t)f->out * all);
    }
    int rate = 0;
    for (int k = 0; k < s->rows; k++) {
        const VaRow *q = &s->row[k];
        int r = first + k;
        const double *by = q->out >= 0 ? slope + (size_t)q->out * all : NULL;
        switch (q->kind) {
            case VA_NODE:
                matrix_add(A, r, r, many * LEAK);
                break;
            case VA_SOURCE: case VA_SENSE: {
                const int end[2] = {q->a >= 0 ? at[q->a] : -1, q->b >= 0 ? at[q->b] : -1};
                for (int e = 0; e < 2; e++) {
                    if (end[e] < 0) continue;
                    matrix_add(A, end[e], r, e ? -many : many);
                    if (q->kind == VA_SOURCE) matrix_add(A, r, end[e], e ? -1 : 1);
                }
                if (q->kind == VA_SENSE) matrix_add(A, r, r, 1);
                left(&to, r, -1, out[q->out], by);
                break;
            }
            case VA_RATE: {
                matrix_add(A, r, r, 1);
                double g = moves ? 1 / (theta * dt) : 0, blur = 0;
                if (moves) {
                    left(&to, r, -g, out[q->out], by);
                    vector_add(b, r, -g * before[q->out] - (1 - theta) / theta * was[ports + k]);
                    for (int j = 0; j < all; j++) blur += fabs(by[j]) * 1e-6 * (1 + fabs(x[j]));
                }
                if (rate < STORAGE_RATES && !g_stamp_read_only) part->va.blur[rate] = g * blur;
                rate++;
                break;
            }
            case VA_SUM:
                matrix_add(A, r, r, 1);
                if (moves) {
                    left(&to, r, -theta * dt, out[q->out], by);
                    vector_add(b, r, was[ports + k] + (1 - theta) * dt * before[q->out]);
                } else if (q->start >= 0) left(&to, r, -1, out[q->start], slope + (size_t)q->start * all);
                break;
        }
    }
    if (space != some) free(space);
}

void va_pin_place(int pins, int k, float *dx, float *dy) {
    int down = (pins + 1) / 2, side = k >= down;
    *dx = side ? 60.0f : -60.0f;
    *dy = 20.0f * (float)((side ? k - down : k) - (down - 1) / 2);
}

/* ---- with a saved circuit --------------------------------------------------------------------- */

typedef struct { char *s; size_t n, size; bool failed; } Text;

static void put(Text *t, const char *s, size_t n) {
    if (t->n + n + 1 > t->size) {
        size_t size = 2 * (t->n + n + 1);
        char *more = t->failed ? NULL : realloc(t->s, size);
        if (!more) { t->failed = true; return; }
        t->s = more;
        t->size = size;
    }
    memcpy(t->s + t->n, s, n);
    t->n += n;
    t->s[t->n] = 0;
}

/* A word starts with = and has nothing in it that ends one, or a line, or a string in the file it goes into. */
static void put_word(Text *t, const char *s) {
    put(t, " =", 2);
    for (; *s; s++) {
        char hex[4];
        if (*s > ' ' && *s < 127 && !strchr("%\"\\", *s)) { put(t, s, 1); continue; }
        snprintf(hex, sizeof hex, "%%%02x", (unsigned char)*s);
        put(t, hex, 3);
    }
}

static char *get_word(const char **s) {
    while (**s == ' ') (*s)++;
    if (**s != '=') return NULL;
    size_t n = strcspn(++*s, " \r\n"), k = 0;
    char *word = malloc(n + 1);
    for (const char *end = *s + n; word && *s < end; (*s)++) {
        unsigned byte = 0;
        if (**s == '%' && end - *s > 2 && sscanf(*s + 1, "%2x", &byte) == 1 && byte) { word[k++] = (char)byte; *s += 2; }
        else word[k++] = **s;
    }
    if (word) word[k] = 0;
    return word;
}

char *va_save(VaId id) {
    Text t = {0};
    lock();
    const Source *s = source_of(id);
    if (s) {
        put(&t, "verilog", 7);
        put_word(&t, s->called);
        put_word(&t, s->text);
        for (int k = 0; k < s->extras; k++) { put_word(&t, s->extra[k].name); put_word(&t, s->extra[k].text); }
        put(&t, "\n", 1);
    }
    for (int k = 0; k < g_sets; k++) {
        if (g_settings[k].id != id) continue;
        put(&t, "settings", 8);
        put_word(&t, g_settings[k].text);
        put(&t, "\n", 1);
    }
    unlock();
    if (t.failed) { free(t.s); return NULL; }
    return t.s;
}

bool va_load(const char *line) {
    char err[200];
    if (!strncmp(line, "settings =", 10)) {
        line += 9;
        char *text = get_word(&line);
        if (text) va_keep_settings(text);
        free(text);
        return true;
    }
    if (strncmp(line, "verilog =", 9)) return false;
    line += 8;
    char *called = get_word(&line), *text = get_word(&line);
    Opening o = {0};
    for (;;) {
        Extra e = {get_word(&line), NULL};
        if (!e.name) break;
        e.text = get_word(&line);
        if (!e.text || !room((void **)&o.extra, o.extras, sizeof *o.extra)) { free(e.name); free(e.text); break; }
        o.extra[o.extras++] = e;
    }
    if (called && text) keep(text, called, &o, err, sizeof err);
    else drop_extras(o.extra, o.extras);
    free(called);
    free(text);
    return true;
}

void va_forget(void) {
    lock();
    for (int k = 0; k < g_mades; k++) { va_card_free(g_made[k].card); free(g_made[k].given); }
    for (int k = 0; k < g_sets; k++) free(g_settings[k].text);
    for (int k = 0; k < g_sources; k++) {
        va_free(g_source[k].file);
        free(g_source[k].text);
        drop_extras(g_source[k].extra, g_source[k].extras);
    }
    free(g_made);
    free(g_settings);
    free(g_source);
    g_made = NULL;
    g_settings = NULL;
    g_source = NULL;
    g_mades = g_sets = g_sources = 0;
    unlock();
}
