/**
 * Circuit Playground - SPICE models as blocks. See spice.h.
 *
 * Each subcircuit is written out in the plain netlist form, built on a sheet of its own by the same reader
 * that builds a whole circuit, and then turned into a block like any selection.
 */

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "blocks.h"
#include "netlist.h"
#include "spice.h"
#include "spice_deck.h"

bool spice_parse_value(const char *text, double *out) {
    if (!text || !*text) return false;
    char *end = NULL;
    double v = strtod(text, &end);
    if (end == text) return false;
    while (*end && isspace((unsigned char)*end)) end++;

    /* Suffixes, longest first: MEG is mega and M is milli, which is the classic way to get a
       value wrong by nine orders of magnitude. */
    if (!_strnicmp(end, "MEG", 3))      v *= 1e6,   end += 3;
    else if (!_strnicmp(end, "MIL", 3)) v *= 25.4e-6, end += 3;
    else if (*end == 'T' || *end == 't') v *= 1e12,  end++;
    else if (*end == 'G' || *end == 'g') v *= 1e9,   end++;
    else if (*end == 'K' || *end == 'k') v *= 1e3,   end++;
    else if (*end == 'M' || *end == 'm') v *= 1e-3,  end++;
    else if (*end == 'U' || *end == 'u') v *= 1e-6,  end++;
    else if (*end == 'N' || *end == 'n') v *= 1e-9,  end++;
    else if (*end == 'P' || *end == 'p') v *= 1e-12, end++;
    else if (*end == 'F' || *end == 'f') v *= 1e-15, end++;
    /* trailing unit text ("Ohm", "F", "H") is decoration and is ignored */
    *out = v;
    return true;
}

/* With more subcircuits than this in a file, the ones that only serve the others stay out of the palette. If
   one of the rest is named like the file, it is what the file is for. */
#define EVERY_BLOCK 8

typedef struct { char *text; size_t size, room; } Message;

static void say(Message *m, const char *form, ...) {
    if (!m->text || m->size + 1 >= m->room) return;
    va_list more;
    va_start(more, form);
    int n = vsnprintf(m->text + m->size, m->room - m->size, form, more);
    va_end(more);
    m->size = n < 0 ? m->size : m->size + (size_t)n < m->room ? m->size + (size_t)n : m->room - 1;
}

/* What there is to say about one that came in */
typedef struct { char name[64], said[256]; SpiceDeck deck; } Note;

static void say_left(Message *m, const SpiceDeck *deck) {
    if (!m->text || m->size + 1 >= m->room) return;
    spice_deck_left(deck, m->text + m->size, m->room - m->size);
    m->size += strlen(m->text + m->size);
}

/* The node of the net a pin is on. A net that only a formula reads has no part on it, and gets a node here. */
static int pin_node(Circuit *c, const char *net) {
    for (int i = 0; i < c->num_nodes; i++) if (!_stricmp(c->nodes[i].name, net)) return c->nodes[i].id;
    int id = circuit_create_node(c, -1000.0f - 100.0f * (float)c->num_nodes, -1000.0f);
    Node *node = circuit_get_node(c, id);
    if (node) snprintf(node->name, sizeof node->name, "%s", net);
    return node ? id : -1;
}

/* The files that blocks came from, for as long as the program runs, so that one can be made again with other
   parameters. A block is found by the name it has in My Circuits. */
typedef struct { char *text, *folder; int users; } Source;
typedef struct { char name[32], block[64], params[512]; Source *source; } From;
static From g_from[MAX_SUBCIRCUIT_DEFS];
static int g_froms;

static void source_drop(Source *s) {
    if (!s || --s->users) return;
    free(s->text);
    free(s->folder);
    free(s);
}

static void remember(const SpiceBlock *b, Source *source, const SpiceDeck *deck) {
    if (!source || !source->text) return;
    char name[sizeof g_from[0].name];
    snprintf(name, sizeof name, "%s", b->name);
    int at = 0;
    while (at < g_froms && _stricmp(g_from[at].name, name)) at++;
    if (at == g_froms && g_froms == MAX_SUBCIRCUIT_DEFS) {          /* the oldest makes room */
        source_drop(g_from[0].source);
        memmove(g_from, g_from + 1, (size_t)--g_froms * sizeof *g_from);
        at = g_froms;
    }
    if (at < g_froms) source_drop(g_from[at].source);
    else g_froms++;
    From *f = &g_from[at];
    memset(f, 0, sizeof *f);
    snprintf(f->name, sizeof f->name, "%s", name);
    snprintf(f->block, sizeof f->block, "%s", b->name);
    f->source = source;
    source->users++;
    size_t n = (size_t)snprintf(f->params, sizeof f->params, "%s", b->params);
    /* A name it uses that nothing in the file defines is for the user to set. */
    static const char mark[] = "nothing is called '";
    for (const char *at_mark = deck->left_out; at_mark && (at_mark = strstr(at_mark, mark)) != NULL; ) {
        const char *word = at_mark + sizeof mark - 1, *end = strchr(word, '\'');
        if (!end) break;
        char one[80];
        int size = snprintf(one, sizeof one, " %.*s=?", (int)(end - word), word);
        bool there = size > 1 && size < (int)sizeof one && strstr(f->params, one + 1) != NULL;
        if (size > 1 && size < (int)sizeof one && !there && n + (size_t)size < sizeof f->params) {
            memcpy(f->params + n, one + !n, (size_t)size + 1 - !n);
            n += (size_t)size - !n;
        }
        at_mark = end;
    }
}

static const From *from_of(const SubCircuitDef *def) {
    for (int i = 0; def && i < g_froms; i++) if (!_stricmp(g_from[i].name, def->name)) return &g_from[i];
    return NULL;
}

const char *spice_block_params(const SubCircuitDef *def) {
    const From *from = from_of(def);
    return from ? from->params : "";
}

void spice_forget(void) {
    for (int i = 0; i < g_froms; i++) source_drop(g_from[i].source);
    g_froms = 0;
}

/* Whether NAME=? is among a block's parameters: a name its file uses and never defines */
static bool left_open(const char *params, const char *name, size_t n) {
    for (const char *s = params; s && *s; ) {
        while (*s == ' ') s++;
        size_t size = strcspn(s, " ");
        if (size == n + 2 && !_strnicmp(s, name, n) && !strncmp(s + n, "=?", 2)) return true;
        s += size;
    }
    return false;
}

/* Returns the id of the block, or 0 with the reason in `why`. `note` gets what is missing in it. `settings` is
   what its parameters were set to, NULL for a block as the file gives it, and `open` its parameters as
   spice_block_params gives them. */
static int import_one(SpiceFile *file, int k, const SpiceBlock *b, Message *why, Note *note, const char *settings,
                      const char *open) {
    if (b->locked) {
        say(why, "its inside is encrypted. Ask its maker for an open version");
        return 0;
    }
    if (b->pins > MAX_SUBCIRCUIT_PINS) {
        say(why, "it has %d pins and a block can have %d", b->pins, MAX_SUBCIRCUIT_PINS);
        return 0;
    }
    SpiceDeck deck;
    char said[256] = "";
    char *plain = spice_file_inside(file, k, &deck);
    /* A parameter that cannot be as it was set: its value does not work out, or it is for a name that the file
       never defines, the block did not read, and the block as the file gives it did not ask for either. */
    char unknown[64] = "";
    for (const char *s = plain ? deck.unread : ""; *s && !unknown[0]; ) {
        while (*s == ' ') s++;
        size_t n = strcspn(s, " ");
        if (n && !left_open(open, s, n)) snprintf(unknown, sizeof unknown, "%.*s", (int)n, s);
        s += n;
    }
    bool refused = plain && (deck.refused[0] || unknown[0]);
    Circuit *c = plain && !refused ? circuit_create() : NULL;
    int parts = c ? netlist_build_inside(c, plain, said, sizeof said) : 0;
    SubCircuitDef def = {0};
    int id = 0;
    if (refused && deck.refused[0]) say(why, "%s", deck.refused);
    else if (refused) say(why, "%s: nothing in %s is called that", unknown, b->name);
    else if (!plain || !c) say(why, "there is no memory for it");
    else if (parts <= 0 && deck.lefts) say_left(why, &deck);
    else if (parts <= 0) say(why, "there are no parts in it");
    else if (c->num_components >= MAX_COMPONENTS) say(why, "it has more than the %d parts there is room for", MAX_COMPONENTS);
    else {
        snprintf(def.name, sizeof def.name, "%s", b->name);
        snprintf(def.description, sizeof def.description, "SPICE model");
        snprintf(def.settings, sizeof def.settings, "%s", settings ? settings : "");
        def.num_pins = b->pins;
        for (int i = 0; i < b->pins; i++) {
            snprintf(def.pins[i].name, sizeof def.pins[i].name, "%s", b->pin[i]);
            def.pins[i].internal_node_id = pin_node(c, b->net[i]);
        }
        block_lay_out(&def);
        if (!block_define(&def, c, false)) say(why, "there is no memory for it");
        else if (!(id = block_keep(&def))) say(why, "My Circuits is full, it holds %d blocks", MAX_SUBCIRCUIT_DEFS);
        else {
            const char *more = strchr(said, ',');           /* after "placed 12 parts" */
            snprintf(note->name, sizeof note->name, "%s", b->name);
            snprintf(note->said, sizeof note->said, "%s", more ? more + 2 : "");
            note->deck = deck;
            memset(&deck, 0, sizeof deck);
        }
    }
    if (c) circuit_free(c);
    free(plain);
    spice_deck_done(&deck);
    return id;
}

static int import_all(const char *text, const char *folder, const char *called_like, char *err, size_t err_size) {
    if (err && err_size) err[0] = 0;
    Message m = {err, 0, err_size};
    SpiceFile *file = text ? spice_file_open(text, folder) : NULL;
    if (!file) { say(&m, "no netlist"); return -1; }
    Source *source = calloc(1, sizeof *source);
    if (source) {
        source->users = 1;
        source->text = _strdup(text);
        source->folder = folder ? _strdup(folder) : NULL;
    }

    SpiceBlock b;
    int count = 0, outer = 0, done = 0, failed = 0, main_one = -1;
    while (spice_file_block(file, count, &b)) {
        if (!b.used && !_stricmp(b.name, called_like)) main_one = count;
        outer += !b.used;
        count++;
    }
    bool every = count <= EVERY_BLOCK || !outer;
    if (every) main_one = -1;
    char names[128] = "", first[256] = "";
    Message called = {names, 0, sizeof names}, reason = {first, 0, sizeof first};
    Note *note = calloc((size_t)count + 1, sizeof *note);
    for (int k = 0; note && k < count; k++) {
        spice_file_block(file, k, &b);
        if (!every && (main_one >= 0 ? k != main_one : b.used)) continue;
        char why[200] = "";
        Message w = {why, 0, sizeof why};
        if (import_one(file, k, &b, &w, &note[done], NULL, NULL)) {
            remember(&b, source, &note[done].deck);
            if (done < 5) say(&called, "%s%s", done ? ", " : "", b.name);
            else if (done == 5) say(&called, ", ...");
            done++;
        } else if (!failed++) say(&reason, "%s: %s", b.name, why);
    }
    int beside = spice_file_beside(file);
    spice_file_close(file);
    if (!count && !strncmp(text + strspn(text, "\r\n"), "<Binary File>", 13)) say(&m, "the file is encrypted. Only the program it was encrypted for can read it");
    else if (!count) say(&m, "there is no .subckt in it. Load opens a whole circuit");
    if (done) say(&m, "%d block%s in My Circuits: %s", done, done == 1 ? "" : "s", names);
    if (failed > 1) say(&m, "%s%d could not be made, the first %s", done ? ". " : "", failed, first);
    else if (failed) say(&m, "%s%s", done ? ". Not " : "", first);
    if (main_one >= 0 && outer > 1) say(&m, ". %d more in the file %s not part of it", outer - 1, outer > 2 ? "are" : "is");
    if (count && beside) say(&m, ". %d line%s beside the blocks not taken. Load opens a whole circuit", beside, beside == 1 ? "" : "s");
    for (int k = 0; note && k < done; k++) {
        if (note[k].said[0]) say(&m, ". %s: %s", note[k].name, note[k].said);
        if (note[k].deck.lefts) {
            say(&m, ". Left out of %s: ", note[k].name);
            say_left(&m, &note[k].deck);
        }
        spice_deck_done(&note[k].deck);
    }
    free(note);
    source_drop(source);
    return done;
}

int spice_block_with(const SubCircuitDef *def, const char *settings, char *err, size_t err_size) {
    if (err && err_size) err[0] = 0;
    Message m = {err, 0, err_size};
    if (!def) return 0;
    while (settings && isspace((unsigned char)*settings)) settings++;
    size_t n = settings ? strlen(settings) : 0;
    while (n && isspace((unsigned char)settings[n - 1])) n--;
    const SubCircuitDef *plain = n ? NULL : block_called(def->name);
    if (plain) return plain->id;                                    /* as the file gives it */
    char sets[sizeof def->settings];
    if (n >= sizeof sets) { say(&m, "Too long. %d characters fit", (int)sizeof sets - 1); return 0; }
    snprintf(sets, sizeof sets, "%.*s", (int)n, settings ? settings : "");
    const From *from = from_of(def);
    if (!from) { say(&m, "Open the file of %s again to set its parameters", def->name); return 0; }
    Source *source = from->source;
    char called[sizeof from->block], open[sizeof from->params];
    snprintf(called, sizeof called, "%s", from->block);
    snprintf(open, sizeof open, "%s", from->params);
    source->users++;
    SpiceFile *file = spice_file_open_set(source->text, source->folder, sets);
    SpiceBlock *b = file ? malloc(sizeof *b) : NULL;
    int id = 0, k = 0;
    while (b && spice_file_block(file, k, b) && _stricmp(b->name, called)) k++;
    if (!b) say(&m, "there is no memory for it");
    else if (!spice_file_block(file, k, b)) say(&m, "%s is not in its file", def->name);
    else {
        Note note = {0};
        id = import_one(file, k, b, &m, &note, sets, open);
        spice_deck_done(&note.deck);
    }
    free(b);
    if (file) spice_file_close(file);
    source_drop(source);
    return id;
}

bool spice_block_set(Component *part, const char *settings, char *err, size_t err_size) {
    const SubCircuitDef *def = part && part->type == COMP_SUBCIRCUIT ? subcircuit_find_def(part->props.subcircuit.def_id) : NULL;
    if (!def) { if (err && err_size) snprintf(err, err_size, "That is no block"); return false; }
    int id = spice_block_with(def, settings, err, err_size);
    if (id) part->props.subcircuit.def_id = id;
    return id != 0;
}

int spice_import_text(const char *text, char *err, size_t err_size) {
    return import_all(text, NULL, "", err, err_size);
}

int spice_import_file(const char *path, char *err, size_t err_size) {
    FILE *f = path ? fopen(path, "rb") : NULL;
    if (!f) { if (err) snprintf(err, err_size, "cannot open %s", path ? path : "(null)"); return -1; }
    fseek(f, 0, SEEK_END);
    long len = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *buf = len > 0 && len <= 8 * 1024 * 1024 ? malloc((size_t)len + 1) : NULL;
    if (!buf) {
        fclose(f);
        if (err) snprintf(err, err_size, "%s is empty or too large", path);
        return -1;
    }
    buf[fread(buf, 1, (size_t)len, f)] = 0;
    fclose(f);
    char folder[1024] = ".";
    const char *cut = path;
    for (const char *s = path; *s; s++) if (*s == '/' || *s == '\\') cut = s;
    if (cut > path && (size_t)(cut - path) < sizeof folder)
        snprintf(folder, sizeof folder, "%.*s", (int)(cut - path), path);
    char name[64];
    if (*cut == '/' || *cut == '\\') cut++;
    snprintf(name, sizeof name, "%s", cut);
    char *dot = strrchr(name, '.');
    if (dot) *dot = 0;
    int n = import_all(buf, folder, name, err, err_size);
    free(buf);
    return n;
}
