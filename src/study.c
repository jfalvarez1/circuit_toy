/**
 * Circuit Playground - the runs of a .step and what is measured in them. See study.h.
 */
#include "study.h"
#include "circuit.h"
#include "component.h"
#include "crew.h"
#include "simulation.h"
#include "small_signal.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define USUAL_POINTS 4000
#define FEWEST_POINTS 50
#define SHORTEST_STEP (4 * MIN_INTERNAL_STEP)
#define LONGEST_RUN 1e7         /* seconds */
#define MOST_KEPT (256u * 1024 * 1024 / sizeof(double))         /* numbers of one run */
#define WORDS ((int)(sizeof(ComponentProps) / 8))

/* ---- keeping it ----------------------------------------------------------------------------- */

static char *copy_text(const char *text) {
    const size_t n = text ? strlen(text) + 1 : 1;
    char *to = malloc(n);
    if (to) memcpy(to, text ? text : "", n);
    return to;
}

Study *study_new(const char *asks) {
    Study *s = calloc(1, sizeof *s);
    if (s && !(s->asks = copy_text(asks))) { free(s); return NULL; }
    return s;
}

void study_free(Study *s) {
    if (!s) return;
    for (int k = 0; k < s->runs; k++) { free(s->run[k].asks); free(s->run[k].word); }
    free(s->run);
    free(s->asks);
    free(s);
}

/* Room for one more run, which is filled with a copy of `like` */
static StudyRun *new_run(Study *s, const StudyRun *like) {
    if (s->runs >= STUDY_RUNS) return NULL;
    StudyRun *list = realloc(s->run, (size_t)(s->runs + 1) * sizeof *list);
    if (!list) return NULL;
    s->run = list;
    StudyRun *r = &list[s->runs];
    *r = *like;
    r->asks = like->asks ? copy_text(like->asks) : NULL;
    r->word = like->words ? malloc((size_t)like->words * sizeof *r->word) : NULL;
    if ((like->asks && !r->asks) || (like->words && !r->word)) { free(r->asks); free(r->word); return NULL; }
    if (like->words) memcpy(r->word, like->word, (size_t)like->words * sizeof *r->word);
    s->runs++;
    return r;
}

Study *study_copy(const Study *from) {
    Study *to = from ? study_new(from->asks) : NULL;
    if (!to) return NULL;
    to->axes = from->axes;
    memcpy(to->axis, from->axis, sizeof to->axis);
    for (int k = 0; k < from->runs; k++) if (!new_run(to, &from->run[k])) { study_free(to); return NULL; }
    return to;
}

/* The words of a part's values that hold an address of this program and nothing that could be put into another part */
static bool address(ComponentType type, int at) {
    const ComponentProps *p = NULL;
#define HOLDS(field) (at >= (int)((size_t)&p->field / 8) && at <= (int)(((size_t)&p->field + sizeof p->field - 1) / 8))
    if (type == COMP_DELAY_LINE) return HOLDS(delay_line.hist) || HOLDS(delay_line.hist_t) || HOLDS(delay_line.cap) || HOLDS(delay_line.head) ||
                                        HOLDS(delay_line.count);
    if (type == COMP_SUBCIRCUIT) return HOLDS(subcircuit.inst_data) || HOLDS(subcircuit.inst_count) || HOLDS(subcircuit.inst_def_id);
    return false;
}

/* What a part is, which no run changes: the program looks things up by it */
static bool nature(ComponentType type, int at) {
    const ComponentProps *p = NULL;
    if (type == COMP_LOGIC_CELL) return HOLDS(logic_cell.kind) || HOLDS(logic_cell.inputs);
    if (type == COMP_ARB_SOURCE) return HOLDS(arb_source.table);
#undef HOLDS
    return false;
}

static unsigned long long word_at(const Component *p, int at) {
    unsigned long long w;
    memcpy(&w, (const char *)&p->props + 8 * (size_t)at, 8);
    return w;
}

/* A part whose values hold text: half of an old one and half of a new one would be neither. */
static bool has_text(ComponentType type) { return type == COMP_EXPR_SOURCE || type == COMP_VA; }

/* A part that the netlist gives no name, as a ground or the label of a net, gets one with a number, which goes on from circuit to circuit. */
static bool counted(const Component *p) {
    const char *kind = component_get_info(p->type)->short_name;
    const size_t n = strlen(kind);
    return !strncmp(p->label, kind, n) && p->label[n] && !p->label[n + strspn(p->label + n, "0123456789")];
}
static bool same_name(const Component *a, const Component *b) { return !strcmp(a->label, b->label) || ((a->type == COMP_GROUND || a->type == COMP_LABEL) && counted(a) && counted(b)); }

bool study_add_run(Study *s, const Circuit *first, const Circuit *other, const StudyRun *like, char *why, size_t room) {
    StudyRun run = *like;
    bool same = first->num_components == other->num_components;
    int *twin = calloc(MAX_NODES, sizeof *twin), have = 0;
    run.word = NULL;
    run.words = 0;
    if (!twin) { snprintf(why, room, "out of memory"); return false; }
    for (int i = 0; same && i < first->num_components; i++) {
        const Component *a = first->components[i], *b = other->components[i];
        same = a->type == b->type && a->num_terminals == b->num_terminals && same_name(a, b);
        for (int k = 0; same && k < a->num_terminals; k++) {
            const int from = a->node_ids[k], to = b->node_ids[k];
            if (from < 0 || from >= MAX_NODES) continue;
            same = !twin[from] || twin[from] == to + 1;
            twin[from] = to + 1;
        }
        if (same && a->thermal.max_temperature != b->thermal.max_temperature) {
            snprintf(why, room, "it changes how much heat %s stands", a->label);
            free(twin);
            free(run.word);
            return false;
        }
        for (int at = 0; same && at < WORDS; at++) {
            const unsigned long long was = word_at(a, at), is = word_at(b, at);
            if (was == is || address(a->type, at)) continue;
            if (nature(a->type, at)) { same = false; break; }
            if (run.words == have) {
                have = have ? 2 * have : 8;
                StudyWord *more = realloc(run.word, (size_t)have * sizeof *more);
                if (!more) { snprintf(why, room, "out of memory"); free(run.word); free(twin); return false; }
                run.word = more;
            }
            run.word[run.words++] = (StudyWord){a->id, at, was, is};
        }
    }
    free(twin);
    if (!same) snprintf(why, room, "it changes which parts there are, and not only their values");
    const bool ok = same && new_run(s, &run);
    if (same && !ok) snprintf(why, room, s->runs >= STUDY_RUNS ? "only %d runs are kept" : "out of memory", STUDY_RUNS);
    free(run.word);
    return ok;
}

/* ---- in a file ------------------------------------------------------------------------------ */

typedef struct { char *text; size_t size, room; bool failed; } Text;
static void say(Text *t, const char *line) {
    const size_t n = strlen(line);
    if (t->size + n + 1 > t->room) {
        const size_t room = 2 * (t->room + n + 1);
        char *more = t->failed ? NULL : realloc(t->text, room);
        if (!more) { t->failed = true; return; }
        t->text = more;
        t->room = room;
    }
    memcpy(t->text + t->size, line, n + 1);
    t->size += n;
}

static void say_asks(Text *t, const char *asks) {
    for (const char *s = asks; *s; s += *s == '\n') {
        const size_t n = strcspn(s, "\n");
        char *line = n ? malloc(n + 20) : NULL;
        if (line) { sprintf(line, "study ask %.*s\n", (int)n, s); say(t, line); }
        free(line);
        s += n;
    }
}

char *study_save(const Circuit *c) {
    const Study *s = c->study;
    if (!s) return NULL;
    Text t = {0};
    char line[400];
    say_asks(&t, s->asks);
    for (int k = 0; k < s->axes; k++) { snprintf(line, sizeof line, "study axis %s\n", s->axis[k]); say(&t, line); }
    for (int k = 0; k < s->runs; k++) {
        const StudyRun *r = &s->run[k];
        size_t n = (size_t)snprintf(line, sizeof line, "study run %d %.17g %.17g", r->warm, r->celsius, r->longest);
        for (int j = 0; j < s->axes; j++) n += (size_t)snprintf(line + n, sizeof line - n, " %.17g", r->value[j]);
        snprintf(line + n, sizeof line - n, "\n");
        say(&t, line);
        if (r->asks) { say(&t, "study own\n"); say_asks(&t, r->asks); }
        for (int j = 0; j < r->words; j++) {
            int part = 0;
            while (part < c->num_components && c->components[part]->id != r->word[j].part) part++;
            if (part == c->num_components) part = -1;           /* it is gone, and the run has to say so */
            snprintf(line, sizeof line, "study word %d %d %016llx %016llx\n", part, r->word[j].at, r->word[j].was, r->word[j].is);
            say(&t, line);
        }
    }
    if (t.failed) { free(t.text); return NULL; }
    return t.text;
}

static bool join(char **text, const char *line) {
    const size_t have = *text ? strlen(*text) : 0, n = strlen(line);
    char *more = realloc(*text, have + n + 2);
    if (!more) return false;
    memcpy(more + have, line, n);
    memcpy(more + have + n, "\n", 2);
    *text = more;
    return true;
}

bool study_load(Circuit *c, const char *from) {
    if (strncmp(from, "study ", 6)) return false;
    char line[MEASURE_LINE + 40];
    const size_t n = strcspn(from, "\r\n");
    if (n >= sizeof line) return true;
    memcpy(line, from, n);
    line[n] = 0;
    if (!c->study && !(c->study = study_new(""))) return true;
    Study *s = c->study;
    StudyRun *last = s->runs ? &s->run[s->runs - 1] : NULL;
    int part, at, warm, used;
    unsigned long long was, is;
    StudyRun run = {0};
    if (!strncmp(line, "study ask ", 10)) join(last && last->asks ? &last->asks : &s->asks, line + 10);
    else if (!strcmp(line, "study own")) { if (last && !last->asks) last->asks = copy_text(""); }
    else if (!strncmp(line, "study axis ", 11)) { if (s->axes < STUDY_AXES) snprintf(s->axis[s->axes++], STUDY_NAME, "%s", line + 11); }
    else if (sscanf(line, "study run %d %lf %lf%n", &warm, &run.celsius, &run.longest, &used) == 3) {
        const char *text = line + used;
        char *end;
        run.warm = warm != 0;
        for (int k = 0; k < s->axes; k++, text = end) run.value[k] = strtod(text, &end);
        new_run(s, &run);
    } else if (sscanf(line, "study word %d %d %llx %llx", &part, &at, &was, &is) == 4 && last && part >= -1 && part < c->num_components && at >= 0 && at < WORDS &&
               (part < 0 || (!address(c->components[part]->type, at) && !nature(c->components[part]->type, at)))) {
        StudyWord *more = realloc(last->word, (size_t)(last->words + 1) * sizeof *more);
        if (more) { last->word = more; more[last->words++] = (StudyWord){part < 0 ? -1 : c->components[part]->id, at, was, is}; }
    }
    return true;
}

bool study_part_in_run(const Circuit *c, int run, const Component *part, Component *as) {
    const StudyRun *r = &c->study->run[run];
    bool other = false;
    for (int k = 0; k < r->words; k++) {
        if (r->word[k].part != part->id) continue;
        if (!other) *as = *part;
        other = true;
        memcpy((char *)&as->props + 8 * (size_t)r->word[k].at, &r->word[k].is, 8);
    }
    return other;
}

/* ---- running it ----------------------------------------------------------------------------- */

typedef struct { int columns, points, room; double *x, **re, **im; } Table;      /* what one analysis found */

/* In the order they are done. The two over frequency come last, on circuits that are the same, and the measurements are
   worked out while the last of them is there. */
typedef enum { DO_TRAN, DO_OP, DO_AC, DO_NOISE, DO_KINDS } Doing;
static const MeasureOf OF[DO_KINDS] = {MEASURE_TRAN, MEASURE_OP, MEASURE_AC, MEASURE_NOISE};
static const char *const ASK[DO_KINDS] = {"tran", "op", "ac", "noise"};

typedef struct { int a, b, part, pin; bool there; } Place;          /* two rows of the solution, -1 for ground, or a pin */

typedef struct {
    char way[8];
    int points;
    double from, to;
    char net[2][FORMULA_NAME], source[FORMULA_NAME];
} Grid;

struct StudyJob {
    Circuit *base;
    StudyWish wish;
    double ambient;
    int runs, run;
    StudyAnswer *answer;

    /* the run that is being worked on */
    const char *asks;
    char *lines;                                /* its measurements */
    int step;                                   /* which of DO_ is next */
    bool open;
    Circuit *c;
    Simulation *sim;
    int probe[MAX_PROBES];                      /* rows */
    double span, start, dt;
    int at, of;                                 /* intervals, or frequencies */
    double was[MAX_PROBES], was_at;             /* the last point of each curve over frequency */
    int inputs[DO_KINDS];
    FormulaInput *input[DO_KINDS];
    Place *place[DO_KINDS];
    Table table[DO_KINDS];
    Grid grid[DO_KINDS];
    int most;
};

static void table_drop(Table *t) {
    for (int k = 0; k < t->columns; k++) { if (t->re) free(t->re[k]); if (t->im) free(t->im[k]); }
    free(t->re);
    free(t->im);
    free(t->x);
    memset(t, 0, sizeof *t);
}

static bool table_open(Table *t, int columns, bool phased) {
    memset(t, 0, sizeof *t);
    t->re = calloc((size_t)columns + 1, sizeof *t->re);
    t->im = phased ? calloc((size_t)columns + 1, sizeof *t->im) : NULL;
    t->columns = columns;
    return t->re && (!phased || t->im);
}

static bool table_grow(Table *t) {
    if (t->points < t->room) return true;
    const int room = t->room ? 2 * t->room : 4096;
    if ((size_t)room * (size_t)(t->columns * (t->im ? 2 : 1) + 1) > MOST_KEPT) return false;
    double *x = realloc(t->x, (size_t)room * sizeof *x);
    if (!x) return false;
    t->x = x;
    for (int k = 0; k < t->columns; k++) {
        double *re = realloc(t->re[k], (size_t)room * sizeof *re), *im;
        if (!re) return false;
        t->re[k] = re;
        if (!t->im) continue;
        if (!(im = realloc(t->im[k], (size_t)room * sizeof *im))) return false;
        t->im[k] = im;
    }
    t->room = room;
    return true;
}

/* The line of the asks that begins with a word, behind that word, or NULL */
static const char *ask_line(const char *asks, const char *word) {
    const size_t n = strlen(word);
    for (const char *s = asks; s && *s; s += *s == '\n') {
        if (!strncmp(s, word, n) && (s[n] == ' ' || s[n] == '\n' || !s[n])) return s + n;
        s += strcspn(s, "\n");
    }
    return NULL;
}

static char *measures_of(const char *asks) {
    char *lines = copy_text("");
    for (const char *s = asks; lines && s && *s; s += *s == '\n') {
        const size_t n = strcspn(s, "\n");
        if (!strncmp(s, "meas ", 5)) {
            char *line = malloc(n + 1);
            if (line) { snprintf(line, n + 1, "%.*s", (int)n - 5, s + 5); join(&lines, line); }
            free(line);
        }
        s += n;
    }
    return lines;
}

static int net_called(const Circuit *c, const char *name) {
    if (!strcmp(name, "0") || !_stricmp(name, "gnd")) return 0;
    for (int i = 0; i < c->num_nodes; i++) if (!_stricmp(c->nodes[i].name, name)) return c->nodes[i].id;
    return -1;
}

static Place place_of(Circuit *c, const FormulaInput *in) {
    Place p = {-1, 0, -1, 0, false};
    if (!in->current) {
        p.a = net_called(c, in->a);
        p.b = *in->b ? net_called(c, in->b) : 0;
        p.there = p.a >= 0 && p.b >= 0;
        return p;
    }
    char name[FORMULA_NAME];
    snprintf(name, sizeof name, "%s", in->a);
    char *pin = strchr(name, '#');
    if (pin) *pin++ = 0;
    for (int i = 0; i < c->num_components && p.part < 0; i++) if (!_stricmp(c->components[i]->label, name)) p.part = i;
    if (p.part < 0) return p;
    Component *part = c->components[p.part];
    const ComponentTypeInfo *info = component_get_info(part->type);
    p.there = !pin;
    for (int k = 0; pin && info && k < part->num_terminals; k++) if (!_stricmp(info->terminals[k].name, pin)) { p.pin = k; p.there = true; }
    part->watch_current = true;
    return p;
}

static int row_at(const Circuit *c, int node) { return node > 0 && node < MAX_NODES ? c->node_map[node] - 1 : -1; }
static double volts(const Simulation *sim, int row) { return row >= 0 ? vector_get(sim->solution, row) : 0; }

static bool wants_currents(const StudyJob *j, Doing what) {
    for (int k = 0; k < j->inputs[what]; k++) if (j->place[what][k].part >= 0) return true;
    return false;
}

/* What the circuit shows now, as one more line of the table */
static bool note(StudyJob *j, Doing what, double x) {
    Table *t = &j->table[what];
    if (!table_grow(t)) return false;
    for (int k = 0; k < t->columns; k++) {
        const Place *p = &j->place[what][k];
        t->re[k][t->points] = !p->there ? 0 : p->part >= 0 ? j->c->components[p->part]->terminal_current[p->pin] : volts(j->sim, p->a) - volts(j->sim, p->b);
    }
    t->x[t->points++] = x;
    return true;
}

static bool give_up(StudyJob *j, const char *form, const char *what) {
    StudyAnswer *a = &j->answer[j->run];
    if (!a->why[0]) snprintf(a->why, sizeof a->why, form, what);
    return false;
}

static void close_sim(StudyJob *j) {
    if (j->sim) { simulation_hold_parts(j->sim, false); simulation_free(j->sim); }
    if (j->c) circuit_free(j->c);
    j->sim = NULL;
    j->c = NULL;
}

/* A copy of the circuit with the values of this run, or NULL */
static Circuit *made_for(StudyJob *j) {
    Circuit *c = circuit_copy(j->base);
    const Study *s = j->base->study;
    if (!c) { give_up(j, "%s", "out of memory"); return NULL; }
    if (!s || !s->runs) return c;
    const StudyRun *r = &s->run[j->run];
    for (int k = 0; k < s->runs; k++) if (s->run[k].longest != r->longest) { circuit_set_longest_step(c, r->longest); break; }
    for (int k = 0; k < r->words; k++) {
        const StudyWord *w = &r->word[k];
        Component *p = circuit_get_component(c, w->part);
        if (!p) { give_up(j, "%s", "a part that it changes is no longer there"); circuit_free(c); return NULL; }
        if (has_text(p->type) && word_at(p, w->at) != w->was) {
            give_up(j, "%s was changed after the netlist was read, and this run changes its text", p->label);
            circuit_free(c);
            return NULL;
        }
        memcpy((char *)&p->props + 8 * (size_t)w->at, &w->is, 8);
    }
    return c;
}

static bool open_circuit(StudyJob *j, Doing what) {
    if (!(j->c = made_for(j))) return false;
    for (int k = 0; k < j->inputs[what]; k++) j->place[what][k] = place_of(j->c, &j->input[what][k]);
    if (what == DO_AC || what == DO_NOISE) small_signal_drop_starts(j->c);
    j->sim = simulation_create(j->c);
    if (!j->sim) return give_up(j, "%s", "out of memory");
    simulation_reset(j->sim);                   /* from rest, whatever the one on the sheet has been through */
    j->sim->lean_currents = true;
    if (!simulation_dc_analysis(j->sim) || !j->sim->dc_converged) return give_up(j, "%s", "it has no operating point to start from");
    for (int k = 0; k < j->inputs[what]; k++) {
        Place *p = &j->place[what][k];
        if (p->part >= 0) continue;
        p->a = row_at(j->c, p->a);
        p->b = row_at(j->c, p->b);
    }
    for (int k = 0; k < j->c->num_probes; k++) j->probe[k] = row_at(j->c, j->c->probes[k].node_id);
    simulation_compute_terminal_currents(j->sim);
    return true;
}

/* ---- through time ---- */

/* Fills the columns between two points of a curve. Each keeps the lowest and the highest that was in it. */
static void draw(StudyAnswer *a, int curve, double from, double to, double x0, double y0, double x1, double y1) {
    float *low = a->low + curve * STUDY_COLUMNS, *high = a->high + curve * STUDY_COLUMNS;
    const double width = (to - from) / STUDY_COLUMNS;
    const int first = CLAMP((int)((x0 - from) / width), 0, STUDY_COLUMNS - 1), last = CLAMP((int)((x1 - from) / width), 0, STUDY_COLUMNS - 1);
    for (int k = first; k <= last; k++) {
        const double left = MAX(x0, from + k * width), right = MIN(x1, from + (k + 1) * width);
        const double at[2] = {left, MAX(left, right)};
        for (int e = 0; e < 2; e++) {
            const double y = x1 > x0 ? y0 + (y1 - y0) * CLAMP((at[e] - x0) / (x1 - x0), 0, 1) : y1;
            if (!(low[k] <= y)) low[k] = (float)y;
            if (!(high[k] >= y)) high[k] = (float)y;
        }
    }
}

static bool open_tran(StudyJob *j) {
    j->span = j->wish.span;
    j->start = j->wish.start;
    const char *line = ask_line(j->asks, "tran");
    if (line) sscanf(line, "%lf %lf", &j->span, &j->start);
    if (!(j->span > 0)) return give_up(j, "%s", "the netlist does not say how long to run: it needs a .tran");
    if (!(j->start >= 0 && j->start < j->span)) j->start = 0;
    if (j->span > LONGEST_RUN) return give_up(j, "%s", "it is too long to be measured. Shorten the .tran");
    int points = j->wish.points > 0 ? j->wish.points : USUAL_POINTS;
    if (j->span / points < SHORTEST_STEP) {
        points = (int)floor(j->span / SHORTEST_STEP * (1 + 1e-9));
        if (points < FEWEST_POINTS) return give_up(j, "%s", "it is too short: a run takes 20 ps at least");
    }
    if (j->span / points > 1) points = (int)ceil(j->span);
    if (!open_circuit(j, DO_TRAN)) return false;
    j->dt = j->span / points;
    j->of = points;
    j->at = 0;
    simulation_set_time_step(j->sim, j->dt);
    simulation_start(j->sim);
    if (j->dt > MAX_TIME_STEP) j->sim->time_step = j->dt;
    if (j->dt < MIN_TIME_STEP) j->sim->time_step = j->sim->dt_target = j->sim->dt_actual = j->dt;      /* nothing is drawn from this one */
    j->sim->retune_done = 2;                    /* the display does not choose the step here */
    j->most = simulation_interval_steps(j->sim, MAX_INTERVAL_STEPS);
    simulation_hold_parts(j->sim, true);
    return j->start > 0 || note(j, DO_TRAN, 0) || give_up(j, "%s", "out of memory");
}

/* One interval of the run. False when it is over, or cannot go on. */
static bool work_tran(StudyJob *j) {
    StudyAnswer *a = &j->answer[j->run];
    const bool currents = wants_currents(j, DO_TRAN);
    const double begins = j->at * j->dt, ends = (j->at + 1) * j->dt;
    /* The moment from which on it counts is one that the solver stops at. */
    const bool split = j->start > begins + 1e-9 * j->dt && j->start < ends - 1e-9 * j->dt;
    for (int part = 0; part < 1 + split; part++) {
        const double deadline = split && !part ? j->start : ends;
        int steps = 0;
        do {
            double before[MAX_PROBES], from = j->sim->time;
            for (int k = 0; a->low && k < j->c->num_probes; k++) before[k] = volts(j->sim, j->probe[k]);
            if (++steps > j->most || !simulation_step_toward(j->sim, deadline)) {
                char said[160];
                snprintf(said, sizeof said, "it stops at %.6g s: %s", j->sim->time, steps > j->most ? "the steps become too short" : simulation_get_error(j->sim));
                return give_up(j, "%s", said);
            }
            const double now = j->sim->time;
            if (currents && !j->sim->step_has_currents) simulation_compute_terminal_currents(j->sim);
            if (now >= j->start * (1 - 1e-12)) {
                if (!note(j, DO_TRAN, now)) return give_up(j, "%s", "it is too long to be measured. Shorten the .tran");
                for (int k = 0; a->low && k < j->c->num_probes; k++)
                    draw(a, k, j->start, j->span, MAX(from, j->start), before[k], now, volts(j->sim, j->probe[k]));
            }
        } while (j->sim->mid_sample);
    }
    a->steps = j->sim->integration_steps;
    return ++j->at < j->of;
}

/* ---- over frequency ---- */

/* What is drawn is the run through time, if there is one */
static bool over_hz(const StudyJob *j, const char *asks) { return !ask_line(asks, "tran") && !(j->wish.span > 0) && ask_line(asks, "ac"); }

static double place_on(const Grid *g, int i, int *of) {
    const bool lin = !_stricmp(g->way, "lin");
    const double base = !_stricmp(g->way, "oct") ? 2 : 10, many = lin ? g->points - 1 : g->points * log(g->to / g->from) / log(base);
    const int whole = (int)ceil(many - 1e-9);
    *of = whole + 1;
    if (i >= whole) return g->to;
    return lin ? g->from + i * (g->to - g->from) / many : g->from * pow(base, (double)i / g->points);
}

/* With `db`, also what each probe shows */
static bool solve_ac(StudyJob *j, double hz, double *re, double *im, double *db) {
    char why[120] = "";
    Vector *v = small_signal_solve(j->sim, hz, NULL, why, sizeof why);
    if (!v) return give_up(j, "%s", *why ? why : "there is no answer at one of the frequencies");
    for (int k = 0; k < j->inputs[DO_AC]; k++) {
        const Place *p = &j->place[DO_AC][k];
        re[k] = im[k] = 0;
        if (!p->there) continue;
        if (p->part >= 0) {
            const Component *part = j->c->components[p->part];
            if (small_signal_current(j->sim, v, hz, part, p->pin, &re[k], &im[k])) continue;
            vector_free(v);
            return give_up(j, "two pins of %s are on one net, so its currents cannot be told apart", part->label);
        }
        const int row[2] = {p->a, p->b};
        for (int e = 0; e < 2; e++) if (row[e] >= 0) {
            re[k] += (e ? -1 : 1) * vector_get(v, row[e]);
            im[k] += (e ? -1 : 1) * vector_get(v, j->sim->solution_size + row[e]);
        }
    }
    for (int k = 0; db && k < j->c->num_probes; k++) {
        const int row = j->probe[k];
        db[k] = row < 0 ? -240 : 20 * log10(fmax(hypot(vector_get(v, row), vector_get(v, j->sim->solution_size + row)), 1e-12));
    }
    vector_free(v);
    return true;
}

static bool solve_noise(StudyJob *j, double hz, double *re) {
    char why[120] = "";
    const Grid *g = &j->grid[DO_NOISE];
    const int a = net_called(j->c, g->net[0]), b = net_called(j->c, g->net[1]);
    if (a <= 0 || b != 0) return give_up(j, "%s", a <= 0 ? "there is no net to read the noise at" : "noise is read against ground here");
    const int row = j->c->node_map[a] - 1;
    const double out = row >= 0 ? small_signal_noise(j->sim, hz, row, NULL, why, sizeof why) : 0;
    if (!isfinite(out)) return give_up(j, "%s", *why ? why : "there is no answer at one of the frequencies");
    double gain = NAN;
    for (int i = 0; i < j->c->num_components; i++) {
        if (_stricmp(j->c->components[i]->label, g->source)) continue;
        Vector *v = small_signal_solve(j->sim, hz, j->c->components[i], why, sizeof why);
        if (v && row >= 0) gain = hypot(vector_get(v, row), vector_get(v, j->sim->solution_size + row));
        if (v) vector_free(v);
        break;
    }
    for (int k = 0; k < j->inputs[DO_NOISE]; k++) {
        const bool in = !_stricmp(j->input[DO_NOISE][k].a, "inoise");
        if (in && !(gain > 0)) return give_up(j, "nothing of %s reaches the output, so there is no noise to tell at the input", g->source);
        re[k] = in ? out / gain : out;
    }
    return true;
}

static bool open_grid(StudyJob *j, Doing what) {
    Grid *g = &j->grid[what];
    const char *line = ask_line(j->asks, ASK[what]);
    const int got = what == DO_AC ? sscanf(line, "%7s %d %lf %lf", g->way, &g->points, &g->from, &g->to) + 3
                                  : sscanf(line, "%31s %31s %31s %7s %d %lf %lf", g->net[0], g->net[1], g->source, g->way, &g->points, &g->from, &g->to);
    if (got != 7 || g->points < 1 || !(g->from > 0) || !(g->to >= g->from)) return give_up(j, "the frequencies of its .%s cannot be read", ASK[what]);
    if (!open_circuit(j, what)) return false;
    bool there = what != DO_NOISE;
    for (int i = 0; i < j->c->num_components && !there; i++) there = !_stricmp(j->c->components[i]->label, g->source);
    if (!there) return give_up(j, "there is no source %s for its .noise", g->source);
    const Component *gap = small_signal_gap(j->sim);
    if (gap) return give_up(j, "%s has no small-signal model", component_get_info(gap->type)->name);
    for (int k = 0; what == DO_NOISE && k < j->inputs[what]; k++)
        j->place[what][k].there = !j->input[what][k].current && (!_stricmp(j->input[what][k].a, "onoise") || !_stricmp(j->input[what][k].a, "inoise"));
    place_on(g, 0, &j->of);
    j->at = 0;
    return true;
}

static bool work_grid(StudyJob *j, Doing what) {
    Table *t = &j->table[what];
    int of;
    const double hz = place_on(&j->grid[what], j->at, &of);
    double *re = calloc(2 * (size_t)t->columns + 1, sizeof *re), db[MAX_PROBES];
    StudyAnswer *a = &j->answer[j->run];
    const bool curves = a->low && what == DO_AC && over_hz(j, j->asks);
    bool ok = re && table_grow(t);
    if (!ok) give_up(j, "%s", "it has too many frequencies to be measured");
    ok = ok && (what == DO_AC ? solve_ac(j, hz, re, re + t->columns, curves ? db : NULL) : solve_noise(j, hz, re));
    for (int k = 0; ok && curves && k < j->c->num_probes; k++) {
        const double now = log10(hz);
        draw(a, k, log10(j->grid[what].from), log10(j->grid[what].to), j->at ? j->was_at : now, j->at ? j->was[k] : db[k], now, db[k]);
        j->was[k] = db[k];
    }
    j->was_at = log10(hz);
    for (int k = 0; ok && k < t->columns; k++) {
        t->re[k][t->points] = re[k];
        if (t->im) t->im[k][t->points] = re[t->columns + k];
    }
    if (ok) t->x[t->points++] = hz;
    free(re);
    return ok && ++j->at < j->of;
}

static bool between_ac(void *context, double x, double *re, double *im) { return solve_ac(context, x, re, im, NULL); }
static bool between_noise(void *context, double x, double *re, double *im) { (void)im; return solve_noise(context, x, re); }

/* ---- a run ---- */

static bool begin_run(StudyJob *j) {
    const Study *s = j->base->study;
    StudyAnswer *a = &j->answer[j->run];
    j->asks = s ? s->runs && s->run[j->run].asks ? s->run[j->run].asks : s->asks : "";
    j->lines = measures_of(j->asks);
    a->results = measure_count(j->lines);
    a->result = calloc((size_t)a->results + 1, sizeof *a->result);
    bool ok = j->lines && a->result;
    for (int what = 0; what < DO_KINDS && ok; what++) {
        const int n = measure_inputs(j->lines, OF[what], NULL, 0);
        j->input[what] = calloc((size_t)n + 1, sizeof *j->input[what]);
        j->place[what] = calloc((size_t)n + 1, sizeof *j->place[what]);
        ok = j->input[what] && j->place[what] && table_open(&j->table[what], n, what == DO_AC);
        /* Without the list to look in, the same thing is counted each time that it is read. */
        if (ok) j->inputs[what] = j->table[what].columns = MIN(n, measure_inputs(j->lines, OF[what], j->input[what], n));
    }
    if (ok && j->wish.curves && j->base->num_probes) {
        const size_t n = (size_t)j->base->num_probes * STUDY_COLUMNS;
        a->low = malloc(n * sizeof *a->low);
        a->high = malloc(n * sizeof *a->high);
        ok = a->low && a->high;
        for (size_t k = 0; ok && k < n; k++) a->low[k] = a->high[k] = NAN;
    }
    j->step = 0;
    j->open = false;
    return ok || give_up(j, "%s", "out of memory");
}

static void finish_run(StudyJob *j) {
    StudyAnswer *a = &j->answer[j->run];
    close_sim(j);
    free(j->lines);
    j->lines = NULL;
    for (int what = 0; what < DO_KINDS; what++) {
        table_drop(&j->table[what]);
        free(j->input[what]);
        free(j->place[what]);
        j->input[what] = NULL;
        j->place[what] = NULL;
        j->inputs[what] = 0;
    }
    a->done = true;
    a->ok = !a->why[0];
    j->run++;
}

/* Whether anything of a run needs this analysis */
static bool asked(const StudyJob *j, Doing what) {
    if (what == DO_TRAN) return ask_line(j->asks, "tran") || j->wish.span > 0;
    return ask_line(j->asks, ASK[what]) != NULL;
}

/* The measurements of the analyses that are done. Those over frequency read more of the circuit while they are worked out.
   One that did not get to its end has none: the highest value until then is not the highest of the run. */
static void measure_run(StudyJob *j) {
    StudyAnswer *a = &j->answer[j->run];
    MeasureData data[DO_KINDS];
    int sets = 0;
    for (int what = 0; what < DO_KINDS; what++) {
        Table *t = &j->table[what];
        const bool cut = a->why[0] && what >= j->step && asked(j, (Doing)what);
        if (!t->points && !cut) continue;
        for (int k = 0; k < t->columns; k++) if (!j->place[what][k].there) { free(t->re[k]); t->re[k] = NULL; }
        data[sets++] = (MeasureData){OF[what], t->points, t->x, t->columns, j->input[what], t->re, t->im, g_environment.temperature,
                                     what == DO_AC && j->c ? between_ac : what == DO_NOISE && j->c ? between_noise : NULL, j,
                                     cut ? what == j->step ? a->why : "the run ended before it" : NULL};
    }
    measure_all(j->lines, data, sets, a->result);
}

/* One small piece of the work. False when the run is over. */
static bool work_run(StudyJob *j) {
    StudyAnswer *a = &j->answer[j->run];
    while (j->step < DO_KINDS && !asked(j, (Doing)j->step)) j->step++;
    if (j->step == DO_KINDS) { measure_run(j); return false; }
    const Doing what = (Doing)j->step;
    if (!j->open) {
        close_sim(j);
        j->open = true;
        const bool ok = what == DO_TRAN ? open_tran(j) : what == DO_OP ? open_circuit(j, DO_OP) && note(j, DO_OP, 0) : open_grid(j, what);
        if (ok && what != DO_OP) return true;
    } else if (what == DO_TRAN ? work_tran(j) : work_grid(j, what)) return true;
    if (a->why[0]) { measure_run(j); return false; }        /* what was done before it counts */
    j->open = false;
    j->step++;
    return true;
}

StudyJob *study_begin(const Circuit *circuit, const StudyWish *wish) {
    StudyJob *j = calloc(1, sizeof *j);
    if (!j) return NULL;
    j->wish = *wish;
    j->ambient = g_environment.temperature;
    j->base = circuit_copy(circuit);
    j->runs = circuit->study && circuit->study->runs ? circuit->study->runs : 1;
    j->answer = calloc((size_t)j->runs, sizeof *j->answer);
    if (!j->base || !j->answer || (circuit->study && !j->base->study)) { study_end(j); return NULL; }
    /* What is stepped has the value of the run, and not one that it was given on the sheet since. */
    for (int k = 0; circuit->study && k < circuit->study->runs; k++) for (int i = 0; i < circuit->study->run[k].words; i++) {
        const StudyWord *w = &circuit->study->run[k].word[i];
        Component *p = circuit_get_component(j->base, w->part);
        if (p && !has_text(p->type)) memcpy((char *)&p->props + 8 * (size_t)w->at, &w->was, 8);
    }
    return j;
}

bool study_work(StudyJob *j, double seconds) {
    const double until = crew_clock() + seconds, outside = g_environment.temperature;
    while (j->run < j->runs) {
        const Study *s = j->base->study;
        const StudyRun *r = s && s->runs ? &s->run[j->run] : NULL;
        g_environment.temperature = r && r->warm ? r->celsius : j->ambient;
        if (!j->lines && !begin_run(j)) finish_run(j);
        else if (!work_run(j)) finish_run(j);
        if (crew_clock() >= until) break;
    }
    g_environment.temperature = outside;
    return j->run < j->runs;
}

void study_stop(StudyJob *j) {
    if (j->run >= j->runs) return;
    give_up(j, "%s", "it was stopped");
    if (j->lines) finish_run(j);
    j->run = j->runs;
}

void study_end(StudyJob *j) {
    if (!j) return;
    if (j->answer) study_stop(j);
    for (int k = 0; j->answer && k < j->runs; k++) { free(j->answer[k].result); free(j->answer[k].low); free(j->answer[k].high); }
    free(j->answer);
    if (j->base) circuit_free(j->base);
    free(j);
}

int study_runs(const StudyJob *j) { return j->runs; }

int study_run_now(const StudyJob *j, double *part) {
    if (part) *part = j->open && j->of > 0 ? (double)j->at / j->of : 0;
    return j->run;
}

const StudyAnswer *study_answer(const StudyJob *j, int run) { return run >= 0 && run < j->runs ? &j->answer[run] : NULL; }
int study_curves(const StudyJob *j) { return j->wish.curves ? j->base->num_probes : 0; }

const Study *study_asked(const StudyJob *j) { return j->base->study; }

static const char *asks_in(const StudyJob *j, int run) {
    const Study *s = j->base->study;
    return !s ? "" : s->runs && s->run[run].asks ? s->run[run].asks : s->asks;
}

bool study_window(const StudyJob *j, int run, double *from, double *to) {
    const char *asks = asks_in(j, run), *line = ask_line(asks, "tran");
    *to = j->wish.span;
    *from = j->wish.start;
    if (line) sscanf(line, "%lf %lf", to, from);
    if (!over_hz(j, asks)) return false;
    sscanf(ask_line(asks, "ac"), "%*s %*d %lf %lf", from, to);
    return true;
}

/* A name with a comma or a quote in it is put in quotes. */
static void write_name(FILE *f, const char *name, const char *end) {
    const bool quoted = strpbrk(name, ",\"\n") != NULL;
    if (quoted) fputc('"', f);
    for (const char *s = name; *s; s++) { if (*s == '"') fputc('"', f); fputc(*s, f); }
    fputs(end, f);
    if (quoted) fputc('"', f);
}

bool study_write(const StudyJob *j, FILE *f) {
    const Study *s = j->base->study;
    const int axes = s && s->runs ? s->axes : 0, results = j->answer[0].results;
    bool *two = calloc((size_t)results + 1, sizeof *two);
    if (!two) return false;
    for (int r = 0; r < j->runs; r++) for (int k = 0; k < j->answer[r].results && k < results; k++) two[k] |= j->answer[r].result[k].phasor;
    for (int k = 0; k < axes; k++) { if (k) fputc(',', f); write_name(f, s->axis[k], ""); }
    for (int k = 0; k < results; k++) {
        if (axes + k) fputc(',', f);
        write_name(f, j->answer[0].result[k].name, two[k] ? " re" : "");
        if (two[k]) { fputc(',', f); write_name(f, j->answer[0].result[k].name, " im"); }
    }
    fputc('\n', f);
    for (int r = 0; r < j->runs; r++) {
        const StudyAnswer *a = &j->answer[r];
        for (int k = 0; k < axes; k++) fprintf(f, "%s%.12g", k ? "," : "", s->run[r].value[k]);
        for (int k = 0; k < results; k++) {
            const MeasureResult *m = k < a->results && a->result[k].ok ? &a->result[k] : NULL;
            if (axes + k) fputc(',', f);
            if (m) fprintf(f, "%.12g", m->value);
            if (two[k]) { fputc(',', f); if (m) fprintf(f, "%.12g", m->im); }
        }
        fputc('\n', f);
    }
    free(two);
    return !ferror(f);
}

void study_run_name(const StudyJob *j, int run, char *name, size_t room) {
    const Study *s = j->base->study;
    size_t n = 0;
    *name = 0;
    for (int k = 0; s && s->runs && k < s->axes && n < room; k++)
        n += (size_t)snprintf(name + n, room - n, "%s%s = %.6g", k ? ", " : "", s->axis[k], s->run[run].value[k]);
}
