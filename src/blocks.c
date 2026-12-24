/**
 * Circuit Playground - blocks. See blocks.h.
 *
 * A definition is its parts, and the number of the net that each of their pins is on. 0 is ground. Those
 * numbers belong to the definition: open_block in simulation.c gives them nets of the circuit when a block
 * is solved.
 */

#include <ctype.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "blocks.h"
#include "circuits.h"
#include "component.h"
#include "types.h"
#include "va_part.h"

/* ---- making one ---------------------------------------------------------------------------- */

bool block_define(SubCircuitDef *def, Circuit *c, bool selected) {
    float left = 1e9f, top = 1e9f, right = -1e9f, bottom = -1e9f;
    int count = 0;
    for (int i = 0; i < c->num_components; i++) {
        const Component *p = c->components[i];
        if (!p || (selected && !p->selected)) continue;
        if (p->x < left) left = p->x;
        if (p->x > right) right = p->x;
        if (p->y < top) top = p->y;
        if (p->y > bottom) bottom = p->y;
        if (p->type != COMP_PIN) count++;
    }
    if (!count) return false;

    /* Wires, names and pins that touch have made one net of several nodes, and here a net is one number. */
    circuit_build_node_map(c);
    int nets = c->num_matrix_nodes + 1, ground = 0;
    for (int i = 0; i < def->num_pins; i++) {
        int node = def->pins[i].internal_node_id;
        if (node > 0 && node < MAX_NODES && !c->node_map[node]) ground = nets;    /* a pin may lead to it */
    }
    if (ground) nets++;
    Component *part = calloc((size_t)count, sizeof *part);
    char (*name)[NET_NAME_MAX] = calloc((size_t)nets, sizeof *name);
    if (!part || !name) { free(part); free(name); return false; }

    int n = 0;
    for (int i = 0; i < c->num_components; i++) {
        const Component *p = c->components[i];
        if (!p || (selected && !p->selected) || p->type == COMP_PIN) continue;
        Component *q = &part[n++];
        *q = *p;
        component_disown(q);
        q->selected = q->highlighted = false;
        /* A ground is numbered by the sheet it was drawn on. In a block that number would make two that are
           alike differ. */
        if (q->type == COMP_GROUND) snprintf(q->label, sizeof q->label, "GND");
        q->x += 40 - left;
        q->y += 40 - top;
        for (int t = 0; t < q->num_terminals && t < MAX_TERMINALS; t++) {
            int node = q->node_ids[t], net = node > 0 && node < MAX_NODES ? c->node_map[node] : 0;
            q->node_ids[t] = net ? net : ground;
        }
    }
    bool named = false;
    for (int i = 0; i < c->num_nodes; i++) {
        const Node *node = &c->nodes[i];
        int net = node->id > 0 && node->id < MAX_NODES ? c->node_map[node->id] : 0;
        if (!net || !node->name[0]) continue;
        snprintf(name[net], NET_NAME_MAX, "%s", node->name);
        named = true;
    }
    for (int i = 0; i < def->num_pins; i++) {
        int node = def->pins[i].internal_node_id, net = node > 0 && node < MAX_NODES ? c->node_map[node] : 0;
        def->pins[i].internal_node_id = net ? net : node > 0 ? ground : -1;
    }
    if (!named) { free(name); name = NULL; }
    def->component_data = part;
    def->component_data_size = (size_t)count * sizeof *part;
    def->num_components = count;
    def->net_names = name;
    def->num_nets = named ? nets : 0;
    def->internal_width = right - left + 80;
    def->internal_height = bottom - top + 80;
    return true;
}

static bool one_of(const char *name, const char *const *list) {
    for (; *list; list++) if (!_stricmp(name, *list)) return true;
    return false;
}

/* 0 left, 1 right, 2 top, 3 bottom */
static int side_of(const char *name) {
    static const char *const up[] = {"VCC", "VDD", "V+", "VS+", "+VS", "AVDD", "DVDD", "AVCC", "DVCC", "VPOS", "VCC+", NULL};
    static const char *const down[] = {"0", "GND", "AGND", "DGND", "PGND", "GNDA", "VEE", "VSS", "V-", "VS-", "-VS",
                                       "AVSS", "DVSS", "VNEG", "VCC-", NULL};
    static const char *const out[] = {"Q", "QB", "QN", "SW", "VO", NULL};
    if (one_of(name, up)) return 2;
    if (one_of(name, down)) return 3;
    return one_of(name, out) || !_strnicmp(name, "OUT", 3) || !_strnicmp(name, "VOUT", 4);
}

void block_lay_out(SubCircuitDef *def) {
    int count[4] = {0}, longest[4] = {0}, at[4] = {0};
    for (int i = 0; i < def->num_pins; i++) count[def->pins[i].side = side_of(def->pins[i].name)]++;
    /* With nothing known about the signals, the first half goes on the left. */
    if (!count[0] || !count[1]) {
        int signals = count[0] + count[1], seen = 0;
        count[0] = (signals + 1) / 2;
        count[1] = signals - count[0];
        for (int i = 0; i < def->num_pins; i++)
            if (def->pins[i].side < 2) def->pins[i].side = seen++ >= count[0];
    }
    for (int i = 0; i < def->num_pins; i++) {
        int size = (int)strlen(def->pins[i].name);
        if (size > longest[def->pins[i].side]) longest[def->pins[i].side] = size;
    }
    /* Names keep their size on the screen when the sheet is seen from afar, so leave them half as much again. */
    int width = 40 + 12 * (longest[0] + longest[1]), step[4] = {1, 1, 1, 1};
    for (int side = 2; side < 4; side++) {
        step[side] = (12 * longest[side] + 29) / 20;
        int needs = 40 + 20 * step[side] * count[side];
        if (count[side] && needs > width) width = needs;
    }
    width = width < 100 ? 100 : (width + 19) / 20 * 20;
    /* The names of the pins above and below take a row each. */
    int rows = (count[0] > count[1] ? count[0] : count[1]) + (count[2] > 0) + (count[3] > 0);
    at[0] = at[1] = count[2] > 0;
    for (int side = 2; side < 4; side++) at[side] = ((width - 40) / 20 - step[side] * (count[side] - 1)) / 2;
    for (int i = 0; i < def->num_pins; i++) {
        SubCircuitPin *pin = &def->pins[i];
        pin->position = at[pin->side];
        at[pin->side] += step[pin->side];
    }
    def->block_width = (float)width;
    def->block_height = rows < 2 ? 60.0f : 20.0f * (float)(rows + 1);
}

/* ---- as text ------------------------------------------------------------------------------- */

typedef struct { char *s; size_t n, room; bool failed; } Text;

static void add_bytes(Text *t, const char *s, size_t n) {
    if (t->failed) return;
    if (t->n + n + 1 > t->room) {
        size_t room = 2 * (t->n + n) + 1024;
        char *bigger = realloc(t->s, room);
        if (!bigger) { t->failed = true; return; }
        t->s = bigger;
        t->room = room;
    }
    memcpy(t->s + t->n, s, n);
    t->n += n;
    t->s[t->n] = 0;
}

static void add(Text *t, const char *form, ...) {
    char line[256];
    va_list more;
    va_start(more, form);
    int n = vsnprintf(line, sizeof line, form, more);
    va_end(more);
    if (n < 0 || n >= (int)sizeof line) t->failed = true;
    else add_bytes(t, line, (size_t)n);
}

/* What could end the word, or the string it stands in, goes as % and two digits. A % alone is an empty word. */
static void add_word(Text *t, const char *s) {
    add_bytes(t, " %", *s ? 1 : 2);
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c < 128 && (isalnum(c) || strchr("_+-.,:;#~/()<>=*&|!?@$", c))) add_bytes(t, s, 1);
        else add(t, "%%%02x", c);
    }
}

static void describe(Text *t, const SubCircuitDef *def) {
    add_bytes(t, "name", 4);
    add_word(t, def->name);
    add_word(t, def->description);
    add(t, " %.9g %.9g %.9g %.9g\n", def->internal_width, def->internal_height, def->block_width, def->block_height);
    if (def->settings[0]) {
        add_bytes(t, "set", 3);
        add_word(t, def->settings);
        add_bytes(t, "\n", 1);
    }
    for (int i = 0; i < def->num_pins; i++) {
        const SubCircuitPin *pin = &def->pins[i];
        add_bytes(t, "pin", 3);
        add_word(t, pin->name);
        add(t, " %d %d %d\n", pin->internal_node_id, pin->side, pin->position);
    }
    for (int k = 1; k < def->num_nets; k++) {
        if (!def->net_names[k][0]) continue;
        add(t, "net %d", k);
        add_word(t, def->net_names[k]);
        add_bytes(t, "\n", 1);
    }
    for (int i = 0; i < def->num_components; i++) {
        Component p = ((const Component *)def->component_data)[i];
        const char *kind = component_type_key(p.type);
        component_disown(&p);
        add(t, "part %s %.9g %.9g %d", kind ? kind : "%", p.x, p.y, p.rotation);
        add_word(t, p.label);
        add_word(t, p.part);
        add(t, " %d", p.num_terminals);
        for (int k = 0; k < p.num_terminals; k++) add(t, " %d", p.node_ids[k]);
        const unsigned char *byte = (const unsigned char *)&p.props;
        size_t size = sizeof p.props;
        while (size > 1 && !byte[size - 1]) size--;         /* zeros at the end are left out */
        add_bytes(t, " ", 1);
        for (size_t k = 0; k < size; k++) {
            char hex[2] = {"0123456789abcdef"[byte[k] >> 4], "0123456789abcdef"[byte[k] & 15]};
            add_bytes(t, hex, 2);
        }
        add_bytes(t, "\n", 1);
    }
}

static bool read_word(const char **s, char *out, size_t size) {
    while (**s == ' ') (*s)++;
    size_t n = 0;
    const char *from = *s;
    for (; **s && **s != ' ' && **s != '\n'; (*s)++) {
        char c = **s;
        unsigned byte;
        if (c == '%') {
            if (!isxdigit((unsigned char)(*s)[1]) || !isxdigit((unsigned char)(*s)[2]) ||
                sscanf(*s + 1, "%2x", &byte) != 1) continue;
            c = (char)byte;
            *s += 2;
        }
        if (n + 1 < size) out[n++] = c;
    }
    out[n] = 0;
    return *s > from;
}

static bool read_int(const char **s, int *value, int low, int high) {
    char word[32], *end;
    if (!read_word(s, word, sizeof word)) return false;
    long v = strtol(word, &end, 10);
    *value = (int)v;
    return end > word && !*end && v >= low && v <= high;
}

static bool read_float(const char **s, float *value) {
    char word[40], *end;
    if (!read_word(s, word, sizeof word)) return false;
    *value = strtof(word, &end);
    return end > word && !*end && *value > -1e9f && *value < 1e9f;
}

static bool read_part(SubCircuitDef *def, const char *s) {
    char kind[48], label[MAX_LABEL_LEN], number[sizeof ((Component *)0)->part];
    float x, y;
    int rotation, pins, net[MAX_TERMINALS];
    if (!read_word(&s, kind, sizeof kind) || !read_float(&s, &x) || !read_float(&s, &y) ||
        !read_int(&s, &rotation, -3600, 3600) || !read_word(&s, label, sizeof label) ||
        !read_word(&s, number, sizeof number) || !read_int(&s, &pins, 0, MAX_TERMINALS)) return false;
    for (int k = 0; k < pins; k++) if (!read_int(&s, &net[k], -1, MAX_NODES - 1)) return false;
    ComponentProps props;
    memset(&props, 0, sizeof props);
    while (*s == ' ') s++;
    size_t size = 0;
    for (unsigned v; isxdigit((unsigned char)s[0]) && isxdigit((unsigned char)s[1]); s += 2, size++) {
        if (size == sizeof props || sscanf(s, "%2x", &v) != 1) return false;
        ((unsigned char *)&props)[size] = (unsigned char)v;
    }
    ComponentType type = component_type_from_key(kind, strlen(kind));
    Component *more = type == COMP_NONE || !size ? NULL
                    : realloc(def->component_data, (size_t)(def->num_components + 1) * sizeof(Component));
    if (!more) return false;
    def->component_data = more;
    Component *p = component_create(type, x, y);
    if (!p) return false;
    component_adopt_props(p, &props);
    p->rotation = rotation;
    snprintf(p->label, sizeof p->label, "%s", label);
    snprintf(p->part, sizeof p->part, "%s", number);
    if (type == COMP_SUBCIRCUIT || type == COMP_VA) p->num_terminals = pins < MAX_TERMINALS ? pins : MAX_TERMINALS;
    for (int k = 0; k < p->num_terminals && k < MAX_TERMINALS; k++) p->node_ids[k] = k < pins ? net[k] : 0;
    Component *q = &more[def->num_components++];
    *q = *p;
    component_disown(q);
    component_free(p);
    def->component_data_size = (size_t)def->num_components * sizeof(Component);
    return true;
}

static bool read_net(SubCircuitDef *def, const char *s) {
    int k;
    if (!read_int(&s, &k, 1, MAX_NODES - 1)) return false;
    if (k >= def->num_nets) {
        char (*more)[NET_NAME_MAX] = realloc(def->net_names, (size_t)(k + 1) * sizeof *more);
        if (!more) return false;
        memset(more + def->num_nets, 0, (size_t)(k + 1 - def->num_nets) * sizeof *more);
        def->net_names = more;
        def->num_nets = k + 1;
    }
    return read_word(&s, def->net_names[k], NET_NAME_MAX);
}

/* One line of describe(). Lines it does not know are from a later version, and may say something that
   matters, so they count as a failure too. */
static bool read_line(SubCircuitDef *def, const char *s) {
    char what[16];
    read_word(&s, what, sizeof what);
    if (!strcmp(what, "name"))
        return read_word(&s, def->name, sizeof def->name) && read_word(&s, def->description, sizeof def->description) &&
               read_float(&s, &def->internal_width) && read_float(&s, &def->internal_height) &&
               read_float(&s, &def->block_width) && read_float(&s, &def->block_height);
    if (!strcmp(what, "set")) return read_word(&s, def->settings, sizeof def->settings);
    if (!strcmp(what, "pin")) {
        if (def->num_pins >= MAX_SUBCIRCUIT_PINS) return false;
        SubCircuitPin *pin = &def->pins[def->num_pins++];
        return read_word(&s, pin->name, sizeof pin->name) && read_int(&s, &pin->internal_node_id, -1, MAX_NODES - 1) &&
               read_int(&s, &pin->side, 0, 3) && read_int(&s, &pin->position, 0, 1000);
    }
    return !strcmp(what, "net") ? read_net(def, s) : !strcmp(what, "part") && read_part(def, s);
}

/* ---- the library --------------------------------------------------------------------------- */

static void drop(SubCircuitDef *def) {
    free(def->component_data);
    free(def->net_names);
    memset(def, 0, sizeof *def);
}

int block_keep(SubCircuitDef *def) {
    SubCircuitLibrary *all = &g_subcircuit_library;
    Text mine = {0}, other = {0};
    int id = 0;
    describe(&mine, def);
    for (int i = 0; i < all->count && !id && !mine.failed; i++) {
        if (strcmp(all->defs[i].name, def->name)) continue;
        other.n = 0;
        describe(&other, &all->defs[i]);
        if (!other.failed && !strcmp(mine.s, other.s)) id = all->defs[i].id;
    }
    free(mine.s);
    free(other.s);
    if (id || all->count >= MAX_SUBCIRCUIT_DEFS) { drop(def); return id; }
    def->id = ++all->next_id;
    all->defs[all->count++] = *def;
    id = def->id;
    memset(def, 0, sizeof *def);
    return id;
}

const SubCircuitDef *block_called(const char *name) {
    for (int i = g_subcircuit_library.count - 1; i >= 0; i--) {
        const SubCircuitDef *def = &g_subcircuit_library.defs[i];
        if (!def->settings[0] && !_stricmp(def->name, name)) return def;
    }
    return NULL;
}

void block_become(Component *part, const SubCircuitDef *def) {
    part->props.subcircuit.def_id = def->id;
    snprintf(part->props.subcircuit.name, sizeof part->props.subcircuit.name, "%s", def->name);
    part->num_terminals = def->num_pins < MAX_TERMINALS ? def->num_pins : MAX_TERMINALS;
}

/* ---- with a saved circuit ------------------------------------------------------------------ */

/* The Verilog-A that parts are made of, each text once */
typedef struct { VaId *id; int count, size; } Saved;
static void save_model(Text *t, Saved *saved, const Component *part) {
    if (part->type != COMP_VA) return;
    const VaId use[2] = {part->props.va.source, part->props.va.settings};
    for (int k = 0; k < 2; k++) {
        bool there = !use[k];
        for (int i = 0; i < saved->count && !there; i++) there = saved->id[i] == use[k];
        if (there) continue;
        if (saved->count == saved->size) {
            VaId *more = realloc(saved->id, (size_t)(2 * saved->size + 8) * sizeof *more);
            if (!more) { t->failed = true; return; }
            saved->id = more;
            saved->size = 2 * saved->size + 8;
        }
        saved->id[saved->count++] = use[k];
        char *line = va_save(use[k]);
        if (line) add_bytes(t, line, strlen(line));
        free(line);
    }
}

/* What the parts in a definition need, and in the ones it is made of */
static void save_models(Text *t, Saved *saved, int id, bool *done) {
    for (int i = 0; i < g_subcircuit_library.count; i++) {
        const SubCircuitDef *def = &g_subcircuit_library.defs[i];
        if (def->id != id || done[i]) continue;
        done[i] = true;
        const Component *part = def->component_data;
        for (int k = 0; k < def->num_components; k++) {
            save_model(t, saved, &part[k]);
            if (part[k].type == COMP_SUBCIRCUIT) save_models(t, saved, part[k].props.subcircuit.def_id, done);
        }
        return;
    }
}

/* A definition goes after the ones it is made of, so that they are known when it is read. */
static void save_def(Text *t, int id, bool *done) {
    for (int i = 0; i < g_subcircuit_library.count; i++) {
        const SubCircuitDef *def = &g_subcircuit_library.defs[i];
        if (def->id != id || done[i]) continue;
        done[i] = true;
        const Component *part = def->component_data;
        for (int k = 0; k < def->num_components; k++)
            if (part[k].type == COMP_SUBCIRCUIT) save_def(t, part[k].props.subcircuit.def_id, done);
        add(t, "block %d\n", id);
        describe(t, def);
        return;
    }
}

char *blocks_save(const Circuit *c) {
    Text t = {0};
    Saved saved = {0};
    bool done[MAX_SUBCIRCUIT_DEFS] = {false};
    for (int i = 0; i < c->num_components; i++) {
        const Component *p = c->components[i];
        if (!p) continue;
        save_model(&t, &saved, p);
        if (p->type == COMP_SUBCIRCUIT) save_models(&t, &saved, p->props.subcircuit.def_id, done);
    }
    free(saved.id);
    memset(done, 0, sizeof done);
    for (int i = 0; i < c->num_components; i++)
        if (c->components[i] && c->components[i]->type == COMP_SUBCIRCUIT)
            save_def(&t, c->components[i]->props.subcircuit.def_id, done);
    if (t.failed) { free(t.s); return NULL; }
    return t.s;
}

typedef struct { int from[MAX_SUBCIRCUIT_DEFS], to[MAX_SUBCIRCUIT_DEFS], count; } Renumbered;

static int renumber(const Renumbered *r, int id) {
    for (int i = 0; i < r->count; i++) if (r->from[i] == id) return r->to[i];
    return -1;                                  /* no block has this number, so it cannot be taken for another */
}

static void finish(SubCircuitDef *def, int id, bool good, Renumbered *r) {
    if (!id || r->count >= MAX_SUBCIRCUIT_DEFS) { drop(def); return; }
    Component *part = def->component_data;
    for (int i = 0; i < def->num_components; i++)
        if (part[i].type == COMP_SUBCIRCUIT && part[i].props.subcircuit.def_id)
            part[i].props.subcircuit.def_id = renumber(r, part[i].props.subcircuit.def_id);
    int kept = good && def->num_components ? block_keep(def) : 0;
    if (!kept) drop(def);
    r->from[r->count] = id;
    r->to[r->count++] = kept ? kept : -1;
}

void blocks_load(Circuit *c, const char *text) {
    Renumbered r = {.count = 0};
    SubCircuitDef def = {0};
    int id = 0;
    bool good = true;
    for (const char *s = text; s && *s; s += strcspn(s, "\n"), s += *s == '\n') {
        if (va_load(s)) continue;
        if (strncmp(s, "block ", 6)) { good = good && read_line(&def, s); continue; }
        finish(&def, id, good, &r);
        s += 6;
        good = read_int(&s, &id, 1, INT_MAX);
    }
    finish(&def, id, good, &r);
    for (int i = 0; i < c->num_components; i++) {
        Component *p = c->components[i];
        if (!p || p->type != COMP_SUBCIRCUIT || !p->props.subcircuit.def_id) continue;
        int now = renumber(&r, p->props.subcircuit.def_id);
        if (!text) {
            /* The number is the one it had in the program that wrote the file. */
            const SubCircuitDef *same = subcircuit_find_def(p->props.subcircuit.def_id);
            const char *name = p->props.subcircuit.name;
            if (!same || (name[0] && strcmp(same->name, name))) same = block_called(name);
            now = same ? same->id : circuits_builtin_block(name);
            if (!now) now = -1;
        }
        p->props.subcircuit.def_id = now;
    }
}
