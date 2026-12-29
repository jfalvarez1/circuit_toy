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
#include "label.h"
#include "study.h"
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

/* ---- its inside, drawn ---------------------------------------------------------------------- */

/* The sheet as squares of the grid. A wire goes from the middle of one to the middle of the next. */
typedef struct {
    int net;                    /* whose wire or pin is here; 0 nobody's */
    int tree;                   /* which connected piece of that net */
    int next;                   /* the next square of that net, or -1 */
    unsigned char ways;         /* the wires that leave it: 1 right, 2 down, 4 left, 8 up */
    bool shut, pin;             /* under a part; a pin */
} Square;
typedef struct { int state, next; } Entry;
typedef struct {
    Square *at;
    int wide, high;
    float left, top;
    int *first;                 /* of each net's squares, or -1 */
    int *own;                   /* room for the squares of one net */
    int *cost;                  /* of each square and the way it is entered, during a search */
    unsigned char *from;
    Entry *entry;
    int room;
    long effort;                /* entries made in all searches so far */
} Board;

enum { BEND = 4, WAY_MAX = 110, NAMED_MAX = 70 };       /* a corner costs as much as four squares; a wire dearer than this is a
                                                           name instead, and the second is for a net that has a name of its own */
static const int go_x[4] = {1, 0, -1, 0}, go_y[4] = {0, 1, 0, -1};

static Square *square_at(const Board *b, float x, float y) {
    int i = (int)((x - b->left) / GRID_SIZE + .5f), j = (int)((y - b->top) / GRID_SIZE + .5f);
    return i < 0 || j < 0 || i >= b->wide || j >= b->high ? NULL : &b->at[j * b->wide + i];
}

static void take_square(Board *b, int square, int net) {
    b->at[square].net = net;
    if (net <= 0) return;
    b->at[square].next = b->first[net];
    b->first[net] = square;
}

static int by_number(const void *a, const void *b) { return *(const int *)a - *(const int *)b; }

/* The squares of a net, or of one piece of it, or only its pins, from the top down */
static int squares_of(const Board *b, int net, int tree, bool pins, int *out) {
    int n = 0;
    for (int k = b->first[net]; k >= 0; k = b->at[k].next)
        if ((!tree || b->at[k].tree == tree) && (!pins || b->at[k].pin)) out[n++] = k;
    qsort(out, (size_t)n, sizeof *out, by_number);
    return n;
}

static bool add_entry(Board *b, int *used, int *head, int state) {
    if (*used == b->room) {
        int room = b->room ? 2 * b->room : 4096;
        Entry *more = realloc(b->entry, (size_t)room * sizeof *more);
        if (!more) return false;
        b->entry = more;
        b->room = room;
    }
    b->entry[*used] = (Entry){state, *head};
    *head = (*used)++;
    return true;
}

/* The cheapest way from one piece of a net to another pin or piece of it. False if there is none. */
static bool lead_wire(Board *b, int net, int tree, int most) {
    enum { FROM_TREE = 4, UNSEEN = 5, EFFORT = 4000000, SHORT_WAY = 14 };
    int used = 0, head[WAY_MAX + 1], found = -1, *cost = b->cost;
    unsigned char *from = b->from;
    if (b->effort > EFFORT) most = SHORT_WAY;       /* hundreds of parts: names do for all but the nearest pins */
    for (int k = 0; k <= WAY_MAX; k++) head[k] = -1;
    for (int k = 0, n = squares_of(b, net, tree, false, b->own); k < n; k++)
        for (int s = 4 * b->own[k]; s < 4 * b->own[k] + 4; s++) {
            if (!add_entry(b, &used, &head[0], s)) break;
            cost[s] = 0;
            from[s] = FROM_TREE;
        }
    for (int now = 0; now <= most && found < 0; now++)
        while (head[now] >= 0 && found < 0) {
            int s = b->entry[head[now]].state, sq = s / 4, x = sq % b->wide, y = sq / b->wide;
            head[now] = b->entry[head[now]].next;
            if (cost[s] != now) continue;       /* reached for less already */
            if (from[s] != FROM_TREE && b->at[sq].net == net) { found = s; break; }
            for (int d = 0; d < 4; d++) {
                int nx = x + go_x[d], ny = y + go_y[d];
                if (nx < 0 || ny < 0 || nx >= b->wide || ny >= b->high || d == (s % 4 + 2) % 4 || (from[s] == FROM_TREE && d != s % 4)) continue;
                const Square *to = &b->at[ny * b->wide + nx];
                if ((to->net && to->net != net) || (to->net == net && to->tree == tree) || (to->shut && !to->pin)) continue;
                int more = now + 1 + (d == s % 4 ? 0 : BEND), t = 4 * (ny * b->wide + nx) + d;
                for (int k = 0; k < 4; k++) {           /* not right beside a part or somebody else's wire */
                    int bx = nx + go_x[k], by = ny + go_y[k];
                    if (bx < 0 || by < 0 || bx >= b->wide || by >= b->high) continue;
                    const Square *beside = &b->at[by * b->wide + bx];
                    if (beside->shut || (beside->net && beside->net != net)) { more++; break; }
                }
                if (more > most || more >= cost[t] || !add_entry(b, &used, &head[more], t)) continue;
                cost[t] = more;
                from[t] = (unsigned char)(s % 4);
            }
        }
    for (int s = found; s >= 0 && from[s] != FROM_TREE;) {
        int d = s % 4, sq = s / 4, before = sq - go_x[d] - go_y[d] * b->wide;
        b->at[sq].ways |= (unsigned char)(1 << (d + 2) % 4);
        b->at[before].ways |= (unsigned char)(1 << d);
        if (!b->at[before].net) take_square(b, before, net);
        b->at[before].tree = tree;
        s = 4 * before + from[s];
        if (from[s] == FROM_TREE || from[s] == UNSEEN) break;
    }
    if (found >= 0) {           /* the two pieces are one now */
        int other = b->at[found / 4].tree;
        for (int k = b->first[net]; k >= 0; k = b->at[k].next) if (b->at[k].tree == other) b->at[k].tree = tree;
    }
    for (int k = 0; k < used; k++) { cost[b->entry[k].state] = WAY_MAX + 1; from[b->entry[k].state] = UNSEEN; }
    b->effort += used;
    return found >= 0;
}

typedef struct { int net, pins, span; } NetToDraw;
static int shorter_first(const void *a, const void *b) {
    const NetToDraw *p = a, *q = b;
    return p->span != q->span ? (p->span > q->span) - (p->span < q->span) : (p->net > q->net) - (p->net < q->net);
}

static const char *net_word(const SubCircuitDef *def, int net) {
    if (net > 0 && net < def->num_nets && def->net_names[net][0]) return def->net_names[net];
    for (int p = 0; net > 0 && p < def->num_pins; p++) if (def->pins[p].internal_node_id == net) return def->pins[p].name;
    return "";
}

void block_draw_wires(Circuit *c, const SubCircuitDef *def, int (*net)[MAX_TERMINALS]) {
    enum { ROUND = 80 };        /* room to go round the outermost parts */
    float left = 1e9f, top = 1e9f, right = -1e9f, bottom = -1e9f, x, y;
    int nets = 1, pins = 0;
    for (int i = 0; i < c->num_components; i++)
        for (int t = 0; t < c->components[i]->num_terminals; t++, pins++) {
            component_get_terminal_pos(c->components[i], t, &x, &y);
            left = x < left ? x : left; right = x > right ? x : right;
            top = y < top ? y : top; bottom = y > bottom ? y : bottom;
            if (net[i][t] >= nets) nets = net[i][t] + 1;
        }
    if (!pins) return;
    Board b = {.left = left - ROUND, .top = top - ROUND, .wide = (int)(right - left + 2 * ROUND) / GRID_SIZE + 1, .high = (int)(bottom - top + 2 * ROUND) / GRID_SIZE + 1};
    const size_t squares = (size_t)b.wide * (size_t)b.high;
    b.at = calloc(squares, sizeof *b.at);
    b.first = malloc((size_t)nets * sizeof *b.first);
    b.own = malloc(squares * sizeof *b.own);
    b.cost = malloc(4 * squares * sizeof *b.cost);
    b.from = malloc(4 * squares);
    NetToDraw *todo = calloc((size_t)nets, sizeof *todo);
    float (*box)[4] = calloc((size_t)nets, sizeof *box);
    int *pin = malloc((size_t)pins * sizeof *pin);
    if (!b.at || !b.first || !b.own || !b.cost || !b.from || !todo || !box || !pin) goto done;
    for (int k = 0; k < nets; k++) b.first[k] = -1;
    for (size_t k = 0; k < 4 * squares; k++) { b.cost[k] = WAY_MAX + 1; b.from[k] = 5; }

    /* What is in the way: the parts, and the leads out to their pins */
    for (int i = 0; i < c->num_components; i++) {
        const Component *p = c->components[i];
        float edge[4];
        if (!component_symbol_box(p, edge)) continue;
        for (int j = (int)((edge[1] - 4 - b.top) / GRID_SIZE); j <= (int)((edge[3] + 4 - b.top) / GRID_SIZE); j++)
            for (int k = (int)((edge[0] - 4 - b.left) / GRID_SIZE); k <= (int)((edge[2] + 4 - b.left) / GRID_SIZE); k++) {
                float u = b.left + (float)k * GRID_SIZE, v = b.top + (float)j * GRID_SIZE;
                Square *s = u > edge[0] - 4 && u < edge[2] + 4 && v > edge[1] - 4 && v < edge[3] + 4 ? square_at(&b, u, v) : NULL;
                if (s) s->shut = true;
            }
        for (int t = 0; t < p->num_terminals; t++) {
            component_get_terminal_pos((Component *)p, t, &x, &y);
            float to_x = x < edge[0] ? edge[0] : x > edge[2] ? edge[2] : x, to_y = y < edge[1] ? edge[1] : y > edge[3] ? edge[3] : y;
            for (float u = x < to_x ? x : to_x; u <= (x < to_x ? to_x : x); u += GRID_SIZE)
                for (float v = y < to_y ? y : to_y; v <= (y < to_y ? to_y : y); v += GRID_SIZE) {
                    Square *s = square_at(&b, u, v);
                    if (s) s->shut = true;
                }
        }
    }
    int tree = 0;
    for (int k = 0; k < nets; k++) { todo[k].net = k; box[k][0] = box[k][1] = 1e9f; box[k][2] = box[k][3] = -1e9f; }
    for (int i = 0; i < c->num_components; i++)
        for (int t = 0; t < c->components[i]->num_terminals; t++) {
            int n = net[i][t];
            component_get_terminal_pos(c->components[i], t, &x, &y);
            Square *s = square_at(&b, x, y);
            if (!s) continue;
            s->pin = true;
            if (s->net) continue;
            take_square(&b, (int)(s - b.at), n > 0 ? n : -1);       /* the ground and pins that go nowhere take no wire, but nobody crosses them */
            s->tree = ++tree;
            if (n <= 0) continue;
            todo[n].pins++;
            box[n][0] = x < box[n][0] ? x : box[n][0]; box[n][2] = x > box[n][2] ? x : box[n][2];
            box[n][1] = y < box[n][1] ? y : box[n][1]; box[n][3] = y > box[n][3] ? y : box[n][3];
        }
    for (int k = 0; k < nets; k++) todo[k].span = todo[k].pins > 1 ? (int)(box[k][2] - box[k][0] + box[k][3] - box[k][1]) : 0;
    qsort(todo, (size_t)nets, sizeof *todo, shorter_first);

    for (int k = 0; k < nets; k++) {
        const int n = todo[k].pins > 1 ? squares_of(&b, todo[k].net, 0, true, pin) : 0;
        for (int i = 0; i < n; i++) while (lead_wire(&b, todo[k].net, b.at[pin[i]].tree, net_word(def, todo[k].net)[0] ? NAMED_MAX : WAY_MAX)) { }
    }

    /* As wires, from pin, corner or branch to the next */
    for (int i = 0; i < b.wide * b.high; i++)
        for (int d = 0; d < 2; d++) {
            #define ENDS_HERE(s) ((s)->pin || ((s)->ways != 5 && (s)->ways != 10))
            if (!(b.at[i].ways & (1 << d)) || !ENDS_HERE(&b.at[i])) continue;
            int step = d ? b.wide : 1, to = i + step;
            while (!ENDS_HERE(&b.at[to])) to += step;
            #undef ENDS_HERE
            int from_node = circuit_find_or_create_node(c, b.left + GRID_SIZE * (float)(i % b.wide), b.top + GRID_SIZE * (float)(i / b.wide), .5f);
            int to_node = circuit_find_or_create_node(c, b.left + GRID_SIZE * (float)(to % b.wide), b.top + GRID_SIZE * (float)(to / b.wide), .5f);
            circuit_add_wire(c, from_node, to_node);
        }

    /* A name on each piece of a net that is in pieces, and once on a net that has a pin or a name of its own */
    for (int k = 0; k < nets; k++) {
        const int n = todo[k].net;
        bool pieces = false;
        const char *name = net_word(def, n);
        if (n <= 0 || !todo[k].pins) continue;
        const int count = squares_of(&b, n, 0, true, pin);
        for (int i = 1; i < count; i++) pieces = pieces || b.at[pin[i]].tree != b.at[pin[0]].tree;
        if (!pieces && !name[0]) continue;
        for (int i = 0; i < count; i++) {
            const int piece = b.at[pin[i]].tree;
            if (piece < 0) continue;            /* named already */
            int best = pin[i], least = 9;
            for (int j = i; j < count; j++) {   /* where fewest wires leave */
                if (b.at[pin[j]].tree != piece) continue;
                int leave = 0;
                for (int d = 0; d < 4; d++) leave += b.at[pin[j]].ways >> d & 1;
                if (leave < least) { least = leave; best = pin[j]; }
            }
            Node *node = circuit_get_node(c, circuit_find_or_create_node(c, b.left + GRID_SIZE * (float)(best % b.wide), b.top + GRID_SIZE * (float)(best / b.wide), .5f));
            if (node && name[0]) snprintf(node->name, sizeof node->name, "%s", name);
            else if (node) snprintf(node->name, sizeof node->name, "n%d", n);
            for (int j = i; j < count; j++) if (b.at[pin[j]].tree == piece) b.at[pin[j]].tree = -piece;
        }
    }
    for (int i = 0; i < c->num_components; i++)         /* the ground of the whole circuit */
        for (int t = 0; t < c->components[i]->num_terminals; t++) {
            Node *node = net[i][t] == 0 && c->components[i]->type != COMP_GROUND ? circuit_get_node(c, c->components[i]->node_ids[t]) : NULL;
            if (node) snprintf(node->name, sizeof node->name, "0");
        }
    c->topology_dirty = true;
done:
    free(b.at); free(b.first); free(b.own); free(b.cost); free(b.from); free(b.entry); free(todo); free(box); free(pin);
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
    Component *as = c->study ? malloc(sizeof *as) : NULL;       /* and what the runs of a .step give to it */
    t.failed = t.failed || (c->study && !as);
    for (int i = 0; as && i < c->num_components; i++) for (int r = 0; c->components[i]->type == COMP_VA && r < c->study->runs; r++)
        if (study_part_in_run(c, r, c->components[i], as)) save_model(&t, &saved, as);
    free(as);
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
