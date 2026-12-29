/**
 * Circuit Playground - the window with the runs of a .step and what the .meas lines found in them.
 *
 * Above, one probe in every run, or one result over what is stepped. Below, a table with a run in each line, or a result in
 * each line where nothing is stepped. Drawing leaves the places of everything in ui->study, and clicks go by those.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ui.h"
#include "study.h"
/* Last, because it redefines the two SDL colour calls everything draws through. */
#include "style.h"

enum { PAD = 10, LINE = 14, ROW = 15, AXIS_W = 74, LEAST_W = 480, LEAST_H = 330, VALUE = 12, PHASOR = 22, NAME = 20 };
enum { DRAWN = 60 };            /* no more curves than this at once */

typedef struct { double lo, hi, step; bool log; } Axis;

static bool inside(const Rect *r, int x, int y) {
    return r->w > 0 && x >= r->x && x < r->x + r->w && y >= r->y && y < r->y + r->h;
}

static void fill(SDL_Renderer *r, const Rect *at) {
    SDL_Rect box = {at->x, at->y, at->w, at->h};
    SDL_RenderFillRect(r, &box);
}

static void frame(SDL_Renderer *r, const Rect *at) {
    SDL_Rect box = {at->x, at->y, at->w, at->h};
    SDL_RenderDrawRect(r, &box);
}

/* "693.15 us", or "2.2k" for something without a unit */
static void quantity(double v, int digits, const char *unit, char *out, size_t room) {
    static const char prefix[] = "fpnum kMGT";
    char text[40];
    if (!isfinite(v)) { snprintf(out, room, "-"); return; }
    snprintf(text, sizeof text, "%.*e", digits - 1, v);
    const int ten = v == 0 ? 0 : atoi(strchr(text, 'e') + 1), three = (int)floor(ten / 3.);
    if (three < -5 || three > 4) { snprintf(out, room, "%.*g%s%s", digits, v, *unit ? " " : "", unit); return; }
    const double mantissa = strtod(text, NULL) * pow(10, -3 * three);
    char sign[2] = {prefix[three + 5], 0};
    if (*sign == ' ') *sign = 0;
    snprintf(out, room, "%.*g%s%s%s", digits, mantissa, *unit ? " " : "", sign, unit);
}

static const char *unit_of(const MeasureResult *m) {
    if (m->kind != MEASURE_WHEN && m->kind != MEASURE_SPAN && m->kind != MEASURE_MAX_AT && m->kind != MEASURE_MIN_AT) return "";
    return m->of == MEASURE_AC || m->of == MEASURE_NOISE ? "Hz" : m->of == MEASURE_TRAN ? "s" : "";
}

static void result_text(const MeasureResult *m, char *out, size_t room) {
    if (!m->ok) { snprintf(out, room, "-"); return; }
    if (!m->phasor) { quantity(m->value, 5, unit_of(m), out, room); return; }
    char size[24];
    quantity(hypot(m->value, m->im), 5, "", size, sizeof size);
    snprintf(out, room, "%s, %.2f deg", size, atan2(m->im, m->value) * 180 / 3.14159265358979323846 + 0.);
}

static double drawn_value(const MeasureResult *m) { return !m->ok ? NAN : m->phasor ? hypot(m->value, m->im) : m->value; }

/* An axis whose lines are on round values, about `most` of them */
static Axis round_axis(double lo, double hi, int most) {
    Axis a = {0};
    if (!(hi - lo > 1e-9 * fmax(fabs(hi), fabs(lo)))) {
        const double air = lo == 0 && hi == 0 ? 1 : .1 * fmax(fabs(hi), fabs(lo));
        lo -= air;
        hi += air;
    }
    const double raw = (hi - lo) / MAX(most, 1), ten = pow(10, floor(log10(raw))), m = raw / ten;
    a.step = ten * (m <= 1.0001 ? 1 : m <= 2.0001 ? 2 : m <= 5.0001 ? 5 : 10);
    a.lo = floor(lo / a.step + 1e-6) * a.step;
    a.hi = ceil(hi / a.step - 1e-6) * a.step;
    return a;
}

static double share(const Axis *a, double v) {
    return a->log ? log(v / a->lo) / log(a->hi / a->lo) : (v - a->lo) / (a->hi - a->lo);
}

static int across(const Axis *a, const Rect *plot, double v) { return plot->x + (int)lround(share(a, v) * (plot->w - 1)); }
static int down(const Axis *a, const Rect *plot, double v) { return plot->y + (int)lround((1 - share(a, v)) * (plot->h - 1)); }

/* The runs go from cyan over violet to orange. One alone has the colour of its probe. */
static Color run_color(int run, int runs, Color alone) {
    static const Color stop[] = {{0x00, 0xe0, 0xff, 0xff}, {0xb8, 0x70, 0xff, 0xff}, {0xff, 0x90, 0x20, 0xff}};
    if (runs < 2) return alone;
    const double at = 2. * run / (runs - 1), t = at - (at >= 1);
    const Color a = stop[at >= 1], b = stop[at >= 1 ? 2 : 1];
    return (Color){(Uint8)(a.r + t * (b.r - a.r)), (Uint8)(a.g + t * (b.g - a.g)), (Uint8)(a.b + t * (b.b - a.b)), 0xff};
}

static void ink(SDL_Renderer *r, Color c) { SDL_SetRenderDrawColor(r, c.r, c.g, c.b, 0xff); }
static void quiet_ink(SDL_Renderer *r) { SDL_SetRenderDrawColor(r, SYNTH_TEXT_DIM, 0xff); }
static void plain_ink(SDL_Renderer *r) { SDL_SetRenderDrawColor(r, SYNTH_TEXT, 0xff); }
static void warm_ink(SDL_Renderer *r) { SDL_SetRenderDrawColor(r, SYNTH_ORANGE, 0xff); }

/* As much of a text as so many letters hold */
static void write_in(SDL_Renderer *r, const char *text, int x, int y, int letters) {
    char part[200];
    if (letters < 1) return;
    const int n = (int)strlen(text), most = MIN(letters, (int)sizeof part - 1);
    if (n <= most) snprintf(part, sizeof part, "%s", text);
    else if (most > 6) snprintf(part, sizeof part, "%.*s..", most - 2, text);
    else snprintf(part, sizeof part, "%.*s", most, text);
    ui_text(r, part, x, y);
}

void ui_study_init(UIState *ui) {
    ui->study_rect = (Rect){PALETTE_WIDTH + 24, TOOLBAR_HEIGHT + 24, 560, 440};
    ui->btn_study = (Button){{0}, "Meas", "What the .meas lines of a netlist find, in each run of its .step lines", false, false, true, false};
    ui->btn_study_close = (Button){{0}, "X", "Close. The Escape key does it too", false, false, true, false};
    ui->btn_study_run = (Button){{0}, "Update", "Make all the runs again", false, false, true, false};
    ui->btn_study_save = (Button){{0}, "Save table", "Writes all results to a file that a spreadsheet opens", false, false, true, false};
    ui_study_forget(ui);
}

int ui_study_buttons(UIState *ui, Button *out[UI_STUDY_BUTTONS]) {
    out[0] = &ui->btn_study_close; out[1] = &ui->btn_study_run; out[2] = &ui->btn_study_save;
    return UI_STUDY_BUTTONS;
}

void ui_study_forget(UIState *ui) {
    ui->study_probe = 0;
    ui->study_result = ui->study_pick = -1;
    ui->study_top = ui->study_left = 0;
    ui->study_stale = false;
}

/* The lines of an axis, and what they stand for */
static void lines(SDL_Renderer *r, const Rect *plot, const Axis *x, const Axis *y, const char *x_unit, const char *y_unit) {
    char text[40];
    SDL_SetRenderDrawColor(r, 0x05, 0x01, 0x10, 0xff);
    fill(r, plot);
    int used = plot->x - 1000;
    const int count = x->log ? (int)floor(log10(x->hi / x->lo) + 1e-9) + 1 : (int)floor((x->hi - x->lo) / x->step + 1e-6) + 1;
    for (int i = 0; i <= count; i++) {
        const double v = x->log ? pow(10, ceil(log10(x->lo) - 1e-9) + i) : (ceil(x->lo / x->step - 1e-6) + i) * x->step;
        if (v > x->hi * (1 + 1e-9) + 1e-9 * x->step) break;
        const int at = across(x, plot, v);
        SDL_SetRenderDrawColor(r, 0x36, 0x24, 0x4a, 0xff);
        SDL_RenderDrawLine(r, at, plot->y, at, plot->y + plot->h - 1);
        quantity(fabs(v) < 1e-9 * x->step ? 0 : v, 4, x_unit, text, sizeof text);
        const int wide = 8 * (int)strlen(text), left = CLAMP(at - wide / 2, plot->x - AXIS_W, plot->x + plot->w - wide);
        if (left < used + 10) continue;
        quiet_ink(r);
        ui_text(r, text, left, plot->y + plot->h + 5);
        used = left + wide;
    }
    const int rows = (int)lround((y->hi - y->lo) / y->step);
    for (int i = 0; i <= rows; i++) {
        const double v = y->lo + i * y->step;
        const bool zero = fabs(v) < 1e-9 * y->step;
        const int at = down(y, plot, v);
        if (zero) SDL_SetRenderDrawColor(r, 0x80, 0x70, 0x90, 0xff);
        else SDL_SetRenderDrawColor(r, 0x36, 0x24, 0x4a, 0xff);
        SDL_RenderDrawLine(r, plot->x, at, plot->x + plot->w - 1, at);
        quantity(zero ? 0 : v, 4, y_unit, text, sizeof text);
        quiet_ink(r);
        write_in(r, text, plot->x - 6 - 8 * MIN(8, (int)strlen(text)), at - 4, 8);
    }
    SDL_SetRenderDrawColor(r, SYNTH_BORDER_LIGHT, 0xff);
    frame(r, plot);
}

/* One probe in one run, a box for each column of the picture */
static void curve(SDL_Renderer *r, const Rect *plot, const Axis *y, const float *low, const float *high, bool strong) {
    static SDL_Rect box[4096];
    int n = 0;
    for (int px = 0; px < plot->w && n < 4096; px++) {
        /* between the middles of two columns */
        const double at = (px + .5) * STUDY_COLUMNS / plot->w - .5;
        const int k = CLAMP((int)floor(at), 0, STUDY_COLUMNS - 1), next = MIN(k + 1, STUDY_COLUMNS - 1);
        const double t = CLAMP(at - k, 0, 1);
        double lo = low[k] + t * (low[next] - low[k]), hi = high[k] + t * (high[next] - high[k]);
        if (!isfinite(lo) || !isfinite(hi)) { lo = low[k]; hi = high[k]; }
        if (!isfinite(lo) || !isfinite(hi)) continue;
        const int top = CLAMP(down(y, plot, hi), plot->y, plot->y + plot->h - 1), foot = CLAMP(down(y, plot, lo), plot->y, plot->y + plot->h - 1);
        box[n++] = (SDL_Rect){plot->x + px, top, 1, foot - top + 1 + strong};
    }
    if (n) SDL_RenderFillRects(r, box, n);
}

/* What a probe shows in a run at a place that is a share of the way through */
static double curve_at(const StudyAnswer *a, int probe, double at) {
    const int k = CLAMP((int)(at * STUDY_COLUMNS), 0, STUDY_COLUMNS - 1);
    return a->low ? .5 * (a->low[probe * STUDY_COLUMNS + k] + a->high[probe * STUDY_COLUMNS + k]) : NAN;
}

static void dashes(SDL_Renderer *r, const Rect *plot, int x) {
    if (x < plot->x || x >= plot->x + plot->w) return;
    for (int y = plot->y + 1; y < plot->y + plot->h - 1; y += 6) SDL_RenderDrawLine(r, x, y, x, MIN(y + 2, plot->y + plot->h - 2));
}

/* All runs of a probe. Returns what there is to say about the place under the pointer, "" for nothing. */
static void draw_curves(UIState *ui, SDL_Renderer *r, const StudyJob *job, const Rect *plot, int probe, char *said, size_t room) {
    const int runs = study_runs(job), pick = ui->study_pick;
    double from, to, lo = INFINITY, hi = -INFINITY;
    const bool hz = study_window(job, 0, &from, &to);
    for (int k = 1; k < runs; k++) {
        double a, b;
        study_window(job, k, &a, &b);
        from = fmin(from, a);
        to = fmax(to, b);
    }
    for (int k = 0; k < runs; k++) {
        const StudyAnswer *a = study_answer(job, k);
        for (int i = 0; a->low && i < STUDY_COLUMNS; i++) {
            const float l = a->low[probe * STUDY_COLUMNS + i], h = a->high[probe * STUDY_COLUMNS + i];
            if (isfinite(l)) lo = fmin(lo, hz ? fmax(l, -200) : l);
            if (isfinite(h)) hi = fmax(hi, h);
        }
    }
    if (!(to > from)) { from = 0; to = 1; }
    if (!(hi >= lo)) { lo = 0; hi = 1; }
    const Axis y = round_axis(lo, hi, MAX(2, plot->h / 26));
    Axis x = round_axis(from, to, MAX(2, plot->w / 90));
    x.lo = from;
    x.hi = to;
    x.log = hz;
    lines(r, plot, &x, &y, hz ? "Hz" : "s", hz ? "dB" : "V");
    const int every = (runs + DRAWN - 1) / DRAWN;
    for (int pass = 0; pass < 2; pass++) for (int k = 0; k < runs; k++) {
        const StudyAnswer *a = study_answer(job, k);
        if (!a->low || (k == pick) != pass || (k % every && k != pick)) continue;
        double a0, b0;
        study_window(job, k, &a0, &b0);
        Rect part = *plot;
        if (a0 != from || b0 != to) { part.x = across(&x, plot, a0); part.w = MAX(1, across(&x, plot, b0) - part.x + 1); }
        Color own = run_color(k, runs, PROBE_COLORS[probe]);
        if (pick >= 0 && !pass) own = (Color){own.r / 2, own.g / 2, own.b / 2, 0xff};
        ink(r, own);
        curve(r, &part, &y, a->low + probe * STUDY_COLUMNS, a->high + probe * STUDY_COLUMNS, pass || runs == 1);
    }
    /* where a result was read, or between where */
    const int row = runs == 1 ? pick : ui->study_result;
    const StudyAnswer *shown = study_answer(job, runs == 1 ? 0 : MAX(pick, 0));
    const MeasureResult *m = shown->result && row >= 0 && row < shown->results ? &shown->result[row] : NULL;
    if (m && m->ok && m->of == (hz ? MEASURE_AC : MEASURE_TRAN)) {
        warm_ink(r);
        if (isfinite(m->from)) { dashes(r, plot, across(&x, plot, m->from)); dashes(r, plot, across(&x, plot, m->to)); }
        else if (isfinite(m->at)) dashes(r, plot, across(&x, plot, m->at));
        else if (m->kind == MEASURE_WHEN) dashes(r, plot, across(&x, plot, m->value));
    }
    if (!inside(plot, ui->study_x, ui->study_y)) return;
    const int about = runs == 1 ? 0 : pick;
    const double part = CLAMP((ui->study_x - plot->x) / (double)(plot->w - 1), 0, 1), here = hz ? from * pow(to / from, part) : from + part * (to - from);
    char where[40], what[40], name[160] = "";
    quantity(here, 4, hz ? "Hz" : "s", where, sizeof where);
    if (about < 0) { snprintf(said, room, "%s. Click a run in the table to read its curve.", where); return; }
    quantity(curve_at(study_answer(job, about), probe, part), 4, hz ? "dB" : "V", what, sizeof what);
    study_run_name(job, about, name, sizeof name);
    snprintf(said, room, "%s: %s%s%.90s", where, what, *name ? ", " : "", name);
}

/* One result over the first thing that is stepped, a line for each value of the others */
static void draw_result(UIState *ui, SDL_Renderer *r, const StudyJob *job, const Rect *plot, int which, char *said, size_t room) {
    const Study *s = study_asked(job);
    const int runs = study_runs(job);
    double from = INFINITY, to = -INFINITY, lo = INFINITY, hi = -INFINITY;
    const char *unit = "";
    for (int k = 0; k < runs; k++) {
        const StudyAnswer *a = study_answer(job, k);
        from = fmin(from, s->run[k].value[0]);
        to = fmax(to, s->run[k].value[0]);
        if (which >= a->results || !a->result[which].ok) continue;
        unit = unit_of(&a->result[which]);
        lo = fmin(lo, drawn_value(&a->result[which]));
        hi = fmax(hi, drawn_value(&a->result[which]));
    }
    if (!(hi >= lo)) { lo = 0; hi = 1; }
    Axis x = round_axis(from, to, MAX(2, plot->w / 90));
    const Axis y = round_axis(lo, hi, MAX(2, plot->h / 26));
    x.log = from > 0 && to / from >= 20;
    if (x.log || to > from) { x.lo = from; x.hi = to; }
    const Rect room_for = {plot->x + 6, plot->y, plot->w - 12, plot->h};
    lines(r, plot, &x, &y, "", unit);
    int nearest = -1, best = 12;
    for (int k = 0, group = 0, last = -1; k < runs; k++) {
        bool same = k > 0;
        for (int j = 1; same && j < s->axes; j++) same = s->run[k].value[j] == s->run[k-1].value[j];
        if (!same) { group = k; last = -1; }
        const StudyAnswer *a = study_answer(job, k);
        const double v = which < a->results ? drawn_value(&a->result[which]) : NAN;
        if (!a->done || !isfinite(v)) { last = -1; continue; }
        const int px = across(&x, &room_for, s->run[k].value[0]), py = down(&y, plot, v);
        ink(r, run_color(group, runs, (Color){0x00, 0xe0, 0xff, 0xff}));
        if (last >= 0) {
            const int ox = across(&x, &room_for, s->run[last].value[0]), oy = down(&y, plot, drawn_value(&study_answer(job, last)->result[which]));
            SDL_RenderDrawLine(r, ox, oy, px, py);
        }
        const int size = k == ui->study_pick ? 4 : 2;
        const Rect dot = {px - size, py - size, 2 * size + 1, 2 * size + 1};
        fill(r, &dot);
        if (abs(ui->study_x - px) + abs(ui->study_y - py) < best) { best = abs(ui->study_x - px) + abs(ui->study_y - py); nearest = k; }
        last = k;
    }
    if (nearest < 0) return;
    char name[160], what[60];
    study_run_name(job, nearest, name, sizeof name);
    result_text(&study_answer(job, nearest)->result[which], what, sizeof what);
    snprintf(said, room, "%.90s: %s", name, what);
}

static int result_width(const MeasureResult *m) { return 8 * CLAMP((int)strlen(m->name), m->phasor ? PHASOR : VALUE, PHASOR) + 12; }

/* A cell of the head of the table, which can be clicked */
static void head(UIState *ui, SDL_Renderer *r, const char *text, int x, int y, int wide, int result) {
    StudyLayout *at = &ui->study;
    if (at->heads == STUDY_HEADS) return;
    at->head[at->heads] = (Rect){x, y, wide - 4, ROW};
    at->head_of[at->heads++] = result;
    if (result >= 0 && result == ui->study_result) {
        SDL_SetRenderDrawColor(r, SYNTH_ON, 0xff);
        fill(r, &at->head[at->heads - 1]);
    }
    SDL_SetRenderDrawColor(r, SYNTH_CYAN, 0xff);
    write_in(r, text, x + 4, y + 3, (wide - 12) / 8);
}

static void row_back(UIState *ui, SDL_Renderer *r, const Rect *row, int k) {
    if (k == ui->study_pick) SDL_SetRenderDrawColor(r, SYNTH_ON, 0xff);
    else if (inside(row, ui->study_x, ui->study_y)) SDL_SetRenderDrawColor(r, SYNTH_BG_LIGHT, 0xff);
    else return;
    fill(r, row);
}

/* A run in each line */
static void draw_runs(UIState *ui, SDL_Renderer *r, const StudyJob *job, char *said, size_t room) {
    StudyLayout *at = &ui->study;
    const Rect t = at->table;
    const Study *s = study_asked(job);
    const MeasureResult *first = study_answer(job, 0)->result;
    const int runs = study_runs(job), results = first ? study_answer(job, 0)->results : 0, axes = s->axes;
    char text[80];
    int x = t.x + 14, wide[STUDY_AXES];
    for (int k = 0; k < axes; k++) {
        wide[k] = 8 * CLAMP((int)strlen(s->axis[k]), 8, 16) + 12;
        head(ui, r, s->axis[k], x, t.y, wide[k], -1);
        x += wide[k];
    }
    const int begin = x;
    int fit = 0, need = 0;
    at->most_left = 0;
    for (int k = results - 1; k >= 0 && !at->most_left; k--) {      /* how far it can go sideways */
        need += result_width(&first[k]);
        if (begin + need > t.x + t.w) at->most_left = k + 1;
    }
    at->most_left = MIN(at->most_left, MAX(results - 1, 0));
    ui->study_left = CLAMP(ui->study_left, 0, at->most_left);
    int column[STUDY_HEADS], width[STUDY_HEADS], begins[STUDY_HEADS];
    for (int k = ui->study_left; k < results && fit < STUDY_HEADS - STUDY_AXES; k++) {
        width[fit] = result_width(&first[k]);
        if (x + width[fit] > t.x + t.w && fit) break;
        width[fit] = MIN(width[fit], t.x + t.w - x);
        if (width[fit] < 40) break;
        column[fit] = k;
        begins[fit] = x;
        head(ui, r, first[k].name[0] ? first[k].name : "...", x, t.y, width[fit], k);
        x += width[fit++];
    }
    at->rows = MAX(0, (t.h - ROW) / ROW);
    at->most_top = MAX(0, runs - at->rows);
    ui->study_top = CLAMP(ui->study_top, 0, at->most_top);
    for (int i = 0; i < at->rows && ui->study_top + i < runs; i++) {
        const int k = ui->study_top + i, y = t.y + (i + 1) * ROW;
        const StudyAnswer *a = study_answer(job, k);
        const Rect row = {t.x, y, t.w - 6, ROW}, mark = {t.x + 3, y + 4, 7, 7};
        row_back(ui, r, &row, k);
        ink(r, run_color(k, runs, PROBE_COLORS[0]));
        fill(r, &mark);
        int cx = t.x + 14;
        plain_ink(r);
        for (int j = 0; j < axes; j++) {
            quantity(s->run[k].value[j], 5, "", text, sizeof text);
            write_in(r, text, cx + 4, y + 3, (wide[j] - 12) / 8);
            cx += wide[j];
        }
        for (int j = 0; j < fit; j++) {
            const bool there = a->done && column[j] < a->results;
            const Rect cell = {begins[j], y, width[j], ROW};
            if (!there) continue;
            const MeasureResult *m = &a->result[column[j]];
            result_text(m, text, sizeof text);
            if (m->ok) plain_ink(r);
            else warm_ink(r);
            write_in(r, text, begins[j] + 4, y + 3, (width[j] - 12) / 8);
            if (!m->ok && inside(&cell, ui->study_x, ui->study_y)) snprintf(said, room, "%.40s: %s", m->name, m->why);
        }
        if (a->done && !a->ok && inside(&row, ui->study_x, ui->study_y)) snprintf(said, room, "This run failed: %s", a->why);
    }
    if (at->most_left > 0) {
        quiet_ink(r);
        const Rect rail = {begin, t.y + t.h + 2, t.x + t.w - begin, 3};
        const int all = MAX(at->most_left + fit, 1), long_ = MAX(20, rail.w * MAX(fit, 1) / all);
        const Rect bar = {rail.x + (rail.w - long_) * ui->study_left / at->most_left, rail.y, long_, 3};
        fill(r, &bar);
    }
}

/* A result in each line */
static void draw_results(UIState *ui, SDL_Renderer *r, const StudyJob *job, char *said, size_t room) {
    StudyLayout *at = &ui->study;
    const Rect t = at->table;
    const StudyAnswer *a = study_answer(job, 0);
    int name = 8, value = VALUE;
    char text[80];
    for (int k = 0; a->done && k < a->results; k++) {
        name = CLAMP((int)strlen(a->result[k].name), name, NAME);
        if (a->result[k].phasor) value = PHASOR;
    }
    const int vx = t.x + 8 * name + 20, wx = vx + 8 * value + 12;
    head(ui, r, "Name", t.x, t.y, vx - t.x, -1);
    head(ui, r, "Value", vx - 4, t.y, wx - vx, -1);
    head(ui, r, "How", wx - 4, t.y, t.x + t.w - wx, -1);
    at->rows = MAX(0, (t.h - ROW) / ROW);
    at->most_top = MAX(0, a->results - at->rows);
    at->most_left = 0;
    ui->study_top = CLAMP(ui->study_top, 0, at->most_top);
    for (int i = 0; a->done && i < at->rows && ui->study_top + i < a->results; i++) {
        const int k = ui->study_top + i, y = t.y + (i + 1) * ROW, letters = (t.x + t.w - 8 - wx) / 8;
        const MeasureResult *m = &a->result[k];
        const Rect row = {t.x, y, t.w - 6, ROW};
        row_back(ui, r, &row, k);
        plain_ink(r);
        write_in(r, m->name, t.x + 4, y + 3, name);
        result_text(m, text, sizeof text);
        if (m->ok) plain_ink(r);
        else warm_ink(r);
        write_in(r, text, vx, y + 3, value);
        if (m->ok) quiet_ink(r);
        write_in(r, m->ok ? m->what : m->why, wx, y + 3, letters);
        if (inside(&row, ui->study_x, ui->study_y) && (int)strlen(m->ok ? m->what : m->why) > letters) snprintf(said, room, "%s", m->ok ? m->what : m->why);
    }
}

static void place(Button *b, int *x, int y, int w) {
    b->bounds = (Rect){*x, y, w, 20};
    *x += w + 6;
}

void ui_render_study(UIState *ui, SDL_Renderer *r, const Circuit *c, const StudyJob *job) {
    if (!ui || !r || !ui->show_study) return;
    char text[300] = "", said[300] = "";
    ui_panel_fit(ui, &ui->study_rect, LEAST_W, LEAST_H);
    const Rect w = ui->study_rect;
    StudyLayout *at = &ui->study;
    memset(at, 0, sizeof *at);
    const int left = w.x + PAD, right = w.x + w.w - PAD, columns = (w.w - 2 * PAD) / 8;
    const Study *s = job ? study_asked(job) : NULL;
    const int runs = s ? study_runs(job) : 0, results = s ? study_answer(job, 0)->results : 0;
    const bool stepped = s && s->runs > 0;
    double part = 0;
    const int now = s ? study_run_now(job, &part) : 0;
    const bool working = s && now < runs;

    SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(r, SYNTH_BG_DARK, 0xff);
    fill(r, &w);
    SDL_SetRenderDrawColor(r, SYNTH_CYAN, 0xff);
    frame(r, &w);
    int y = w.y + PAD, x = left, low = w.y + w.h - PAD - 20;
    if (stepped) {
        size_t n = (size_t)snprintf(text, sizeof text, "%d run%s of ", runs, runs == 1 ? "" : "s");
        for (int k = 0; k < s->axes; k++) n += (size_t)snprintf(text + n, sizeof text - n, "%s%.30s", !k ? "" : k == s->axes - 1 ? " and " : ", ", s->axis[k]);
    } else snprintf(text, sizeof text, "Measurements");
    plain_ink(r);
    write_in(r, text, left, y, columns - 4);
    ui->btn_study_close.bounds = (Rect){right - 20, w.y + 4, 20, 18};
    ui_button(r, &ui->btn_study_close);
    ui->btn_study_run.label = working ? "Stop" : "Update";
    ui->btn_study_run.bounds = ui->btn_study_save.bounds = (Rect){0};
    y += LINE + 6;
    if (!s) {
        static const char *const how[] = {"This circuit has no .meas or .step lines.", "Write them into a netlist and open it here, for example", "",
                                          "    .step param r list 1k 2k 5k", "    .meas tran peak MAX V(out)", "    .meas tran half WHEN V(out)=peak/2 RISE=1"};
        for (int k = 0; k < 6; k++, y += LINE) { if (k < 3) quiet_ink(r); else plain_ink(r); ui_text(r, how[k], left, y); }
        return;
    }
    place(&ui->btn_study_run, &x, low, 64);
    place(&ui->btn_study_save, &x, low, 94);
    ui->btn_study_save.enabled = !working && results > 0;
    ui_button(r, &ui->btn_study_run);
    ui_button(r, &ui->btn_study_save);
    if (working) {
        snprintf(text, sizeof text, "Run %d of %d, %d %%", now + 1, runs, (int)(100 * part));
        warm_ink(r);
        ui_text(r, text, x + 6, low + 6);
    }

    /* the probes */
    const int probes = c ? MIN(study_curves(job), c->num_probes) : 0;
    x = left;
    for (int k = 0; k < probes; k++) {
        snprintf(text, sizeof text, "%.9s", c->probes[k].label);
        const int wide = 8 * (int)strlen(text) + 24;
        if (x + wide > right) { x = left; y += 20; }
        const bool shown = k == ui->study_probe && (ui->study_result < 0 || !stepped);
        const Color own = PROBE_COLORS[k];
        at->output[k] = (Rect){x, y, wide, 17};
        if (shown) SDL_SetRenderDrawColor(r, SYNTH_ON, 0xff);
        else SDL_SetRenderDrawColor(r, SYNTH_BG_MID, 0xff);
        fill(r, &at->output[k]);
        SDL_SetRenderDrawColor(r, own.r, own.g, own.b, shown ? 0xff : 0x60);
        frame(r, &at->output[k]);
        ink(r, own);
        const Rect mark = {x + 5, y + 5, 7, 7};
        fill(r, &mark);
        if (shown) plain_ink(r);
        else quiet_ink(r);
        ui_text(r, text, x + 17, y + 5);
        x += wide + 6;
        at->outputs = k + 1;
    }
    y += probes ? 22 : 0;

    /* the table takes what it needs, up to half of the room */
    const bool as_result = stepped && ui->study_result >= 0 && ui->study_result < results;
    const bool plot = as_result || (probes > 0 && ui->study_probe < probes);
    const int foot = low - LINE - 8, top = y + LINE + 4, rows = stepped ? runs : results;
    const int want = (MIN(rows, 200) + 1) * ROW, table = plot ? CLAMP(want, 2 * ROW, MAX(2 * ROW, (foot - top) / 2)) : foot - top;
    at->table = (Rect){left, foot - table, right - left, table};
    at->lines = rows;
    if (plot) at->plot = (Rect){left + AXIS_W, top, right - left - AXIS_W, foot - table - top - 26};
    if (as_result) draw_result(ui, r, job, &at->plot, ui->study_result, said, sizeof said);
    else if (plot) draw_curves(ui, r, job, &at->plot, ui->study_probe, said, sizeof said);
    if (rows) {
        if (stepped) draw_runs(ui, r, job, said, sizeof said);
        else draw_results(ui, r, job, said, sizeof said);
    }
    if (at->most_top > 0) {
        const Rect rail = {right - 4, at->table.y + ROW, 4, at->rows * ROW};
        const int tall = MAX(12, rail.h * at->rows / (at->rows + at->most_top));
        const Rect bar = {rail.x, rail.y + (rail.h - tall) * ui->study_top / at->most_top, 4, tall};
        quiet_ink(r);
        fill(r, &bar);
    }

    /* what there is to say about the place under the pointer, above the plot, and about all of it at the bottom */
    if (*said) plain_ink(r);
    else quiet_ink(r);
    if (!*said && as_result) snprintf(said, sizeof said, "%.40s over %.40s. A probe above shows the curves again.", study_answer(job, 0)->result ? study_answer(job, 0)->result[ui->study_result].name : "", s->axis[0]);
    else if (!*said && stepped && plot) snprintf(said, sizeof said, "%s", results ? "Click a run to pick its curve, or the name of a result to plot it." : "Click a run to pick its curve.");
    else if (!*said && plot && results) snprintf(said, sizeof said, "Click a result to see where it was read.");
    write_in(r, said, left, y, columns);
    int failed = 0, missing = 0;
    const char *why = "";
    for (int k = 0; k < runs; k++) {
        const StudyAnswer *a = study_answer(job, k);
        if (a->done && !a->ok && !failed++) why = a->why;
        for (int j = 0; a->done && a->result && j < a->results; j++) missing += !a->result[j].ok;
    }
    text[0] = 0;
    if (ui->study_stale && !working) snprintf(text, sizeof text, "This is from before the last change. Press Update.");
    else if (failed && runs == 1) snprintf(text, sizeof text, "The run failed: %s", why);
    else if (failed) snprintf(text, sizeof text, "%d of the runs failed. The first: %s", failed, why);
    else if (missing && stepped) snprintf(text, sizeof text, "%d result%s missing. Point at a dash to see why.", missing, missing == 1 ? " is" : "s are");
    warm_ink(r);
    write_in(r, text, left, low - LINE, columns);
}

/* ---- the mouse ---- */

bool ui_study_covers(const UIState *ui, int x, int y) { return ui->show_study && !ui->in_popup && ui_panel_covers(&ui->study_rect, x, y); }

int ui_study_click(UIState *ui, int x, int y) {
    const StudyLayout *at = &ui->study;
    if (inside(&ui->btn_study_close.bounds, x, y)) return UI_ACTION_STUDY;
    if (inside(&ui->btn_study_run.bounds, x, y)) return UI_ACTION_STUDY_RUN;
    if (inside(&ui->btn_study_save.bounds, x, y)) return ui->btn_study_save.enabled ? UI_ACTION_STUDY_SAVE : UI_ACTION_NONE;
    for (int k = 0; k < at->outputs; k++) if (inside(&at->output[k], x, y)) {
        ui->study_probe = k;
        ui->study_result = -1;
        return UI_ACTION_NONE;
    }
    for (int k = 0; k < at->heads; k++) if (inside(&at->head[k], x, y)) {
        if (at->head_of[k] >= 0) ui->study_result = ui->study_result == at->head_of[k] ? -1 : at->head_of[k];
        return UI_ACTION_NONE;
    }
    const int row = (y - at->table.y) / ROW - 1;
    if (inside(&at->table, x, y) && row >= 0 && row < MIN(at->rows, at->lines - ui->study_top)) {
        ui->study_pick = ui->study_pick == ui->study_top + row ? -1 : ui->study_top + row;
        return UI_ACTION_NONE;
    }
    ui_panel_hold(&ui->study_hold, &ui->study_rect, x, y);
    return UI_ACTION_NONE;
}

bool ui_study_motion(UIState *ui, int x, int y) {
    ui->study_x = x;
    ui->study_y = y;
    if (!ui->show_study) ui->study_hold.grip = 0;
    return ui_panel_drag(&ui->study_hold, &ui->study_rect, x, y, LEAST_W, LEAST_H);
}

void ui_study_release(UIState *ui) { ui->study_hold.grip = 0; }

/* The wheel goes through the runs, and with Shift through the results. */
bool ui_study_scroll(UIState *ui, int x, int y, int by, bool sideways) {
    if (!ui_study_covers(ui, x, y)) return false;
    if (sideways) ui->study_left = CLAMP(ui->study_left - by, 0, ui->study.most_left);
    else ui->study_top = CLAMP(ui->study_top - 3 * by, 0, ui->study.most_top);
    return true;
}
