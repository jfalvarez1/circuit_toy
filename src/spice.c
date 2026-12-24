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

/* Returns the id of the block, or 0 with the reason in `why`. `note` gets what is missing in it. */
static int import_one(SpiceFile *file, int k, const SpiceBlock *b, Message *why, Note *note) {
    if (b->pins > MAX_SUBCIRCUIT_PINS) {
        say(why, "it has %d pins and a block can have %d", b->pins, MAX_SUBCIRCUIT_PINS);
        return 0;
    }
    SpiceDeck deck;
    char said[256] = "";
    char *plain = spice_file_inside(file, k, &deck);
    Circuit *c = plain ? circuit_create() : NULL;
    int parts = c ? netlist_build_inside(c, plain, said, sizeof said) : 0;
    SubCircuitDef def = {0};
    int id = 0;
    if (!plain || !c) say(why, "there is no memory for it");
    else if (parts <= 0 && deck.lefts) say_left(why, &deck);
    else if (parts <= 0) say(why, "there are no parts in it");
    else if (c->num_components >= MAX_COMPONENTS) say(why, "it has more than the %d parts there is room for", MAX_COMPONENTS);
    else {
        snprintf(def.name, sizeof def.name, "%s", b->name);
        snprintf(def.description, sizeof def.description, "SPICE model");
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
        if (import_one(file, k, &b, &w, &note[done])) {
            if (done < 5) say(&called, "%s%s", done ? ", " : "", b.name);
            else if (done == 5) say(&called, ", ...");
            done++;
        } else if (!failed++) say(&reason, "%s: %s", b.name, why);
    }
    int beside = spice_file_beside(file);
    spice_file_close(file);
    if (!count) say(&m, "there is no .subckt in it. Load opens a whole circuit");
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
    return done;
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
