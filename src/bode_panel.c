/**
 * Circuit Playground - the window with the response over frequency.
 *
 * Gain above and phase below, each on an axis of its own that fits what is drawn, or the noise alone. Every probe is a curve
 * in its colour, and the readings are of one of them. Drawing leaves the places of everything in ui->bode, and clicks go by
 * those.
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "ui.h"
#include "small_signal.h"
/* Last, because it redefines the two SDL colour calls everything draws through. */
#include "style.h"

enum { PAD = 10, LINE = 14, AXIS_W = 72, LEAST_W = 550, LEAST_H = 340, GRIP = 5 };
enum { GRIP_MOVE = 1, GRIP_LEFT = 2, GRIP_RIGHT = 4, GRIP_TOP = 8, GRIP_BOTTOM = 16 };

#define NOTHING_DB -200.0       /* below this there is no signal to draw */
#define NOTHING_NOISE -360.0
#define HALF_DB 3.0102999566398 /* half the power */

typedef struct { double lo, hi, step; } Axis;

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

static void hertz(double hz, int digits, char *out, size_t room) {
    const double by = hz >= 999.95e6 ? 1e9 : hz >= 999.95e3 ? 1e6 : hz >= 999.95 ? 1e3 : 1;
    snprintf(out, room, "%.*g %s", digits, hz / by, by == 1e9 ? "GHz" : by == 1e6 ? "MHz" : by == 1e3 ? "kHz" : "Hz");
}

static void small_volts(double volts, int digits, char *out, size_t room) {
    static const char *const prefix[] = {"a", "f", "p", "n", "u", "m", ""};
    int k = 6;
    while (k > 0 && volts < .9995) volts *= 1000, k--;
    snprintf(out, room, "%.*g %sV", digits, volts, prefix[k]);
}

/* An axis from lo to hi with a little air, at least `least` long, whose lines are on whole steps and not too close */
static Axis axis_over(double lo, double hi, double least, int height, const double *step) {
    const double air = fmax(least - (hi - lo), 0) / 2 + .04 * fmax(hi - lo, least);
    Axis a;
    do {
        a.step = *step;
        a.lo = floor((lo - air) / a.step) * a.step;
        a.hi = ceil((hi + air) / a.step) * a.step;
    } while ((a.hi - a.lo) / a.step > MAX(2, height / 22) + .5 && *++step);
    return a;
}

static int axis_y(const Axis *a, const Rect *plot, double value) {
    return plot->y + (int)lround((a->hi - value) / (a->hi - a->lo) * (plot->h - 1));
}

static int hertz_x(const UIState *ui, const Rect *plot, double hz) {
    return plot->x + (int)lround(log(hz / ui->bode_freq_start) / log(ui->bode_freq_stop / ui->bode_freq_start) * (plot->w - 1));
}

static double x_hertz(const UIState *ui, const Rect *plot, int x) {
    const double part = CLAMP((double)(x - plot->x) / (plot->w - 1), 0, 1);
    return ui->bode_freq_start * pow(ui->bode_freq_stop / ui->bode_freq_start, part);
}

/* The value of a curve between its points. False outside them. */
static bool read_at(const double *hz, const double *value, int n, double at, double *out) {
    for (int i = 1; i < n; i++) if (hz[i-1] <= at * (1 + 1e-12) && at <= hz[i] * (1 + 1e-12)) {
        const double t = CLAMP(log(at / hz[i-1]) / log(hz[i] / hz[i-1]), 0, 1);
        *out = value[i-1] + t * (value[i] - value[i-1]);
        return true;
    }
    return false;
}

/* Without a unit the axis is of volts, given in dB */
static void grid(SDL_Renderer *r, const UIState *ui, const Rect *plot, const Axis *a, const char *unit) {
    char text[24];
    SDL_SetRenderDrawColor(r, 0x05, 0x01, 0x10, 0xff);
    fill(r, plot);
    const double decades = log10(ui->bode_freq_stop / ui->bode_freq_start);
    for (double ten = pow(10, floor(log10(ui->bode_freq_start) + 1e-9)); ten < ui->bode_freq_stop * 1.0001; ten *= 10)
        for (int k = 1; k < 10; k++) {
            const double hz = ten * k;
            if (hz < ui->bode_freq_start * .9999 || hz > ui->bode_freq_stop * 1.0001 || (k > 1 && plot->w < 70 * decades)) continue;
            if (k == 1) SDL_SetRenderDrawColor(r, 0x46, 0x30, 0x5c, 0xff);
            else SDL_SetRenderDrawColor(r, 0x1e, 0x12, 0x30, 0xff);
            const int x = hertz_x(ui, plot, hz);
            SDL_RenderDrawLine(r, x, plot->y, x, plot->y + plot->h - 1);
        }
    const int lines = (int)lround((a->hi - a->lo) / a->step);
    for (int i = 0; i <= lines; i++) {
        const double value = a->lo + i * a->step;
        const int y = axis_y(a, plot, value);
        if (fabs(value) < 1e-9) SDL_SetRenderDrawColor(r, 0x80, 0x70, 0x90, 0xff);
        else SDL_SetRenderDrawColor(r, 0x36, 0x24, 0x4a, 0xff);
        SDL_RenderDrawLine(r, plot->x, y, plot->x + plot->w - 1, y);
        if (unit) snprintf(text, sizeof text, "%g%s", fabs(value) < 1e-9 ? 0 : value, unit);
        else small_volts(pow(10, value / 20), 3, text, sizeof text);
        SDL_SetRenderDrawColor(r, SYNTH_TEXT_DIM, 0xff);
        ui_text(r, text, plot->x - 6 - 8 * (int)strlen(text), y - 4);
    }
    SDL_SetRenderDrawColor(r, SYNTH_BORDER_LIGHT, 0xff);
    frame(r, plot);
}

static void curve(SDL_Renderer *r, const UIState *ui, const Rect *plot, const Axis *a, const double *hz, const double *value,
                  const double *db, double nothing, int n, Color c, bool strong) {
    SDL_SetRenderDrawColor(r, c.r, c.g, c.b, strong ? 0xff : 0xa0);
    for (int i = 1; i < n; i++) {
        if (db[i-1] < nothing || db[i] < nothing) continue;
        const int x0 = hertz_x(ui, plot, hz[i-1]), x1 = hertz_x(ui, plot, hz[i]);
        const int y0 = axis_y(a, plot, value[i-1]), y1 = axis_y(a, plot, value[i]);
        SDL_RenderDrawLine(r, x0, y0, x1, y1);
        if (!strong) continue;
        if (abs(y1 - y0) > abs(x1 - x0)) SDL_RenderDrawLine(r, x0 + 1, y0, x1 + 1, y1);
        else SDL_RenderDrawLine(r, x0, y0 + 1, x1, y1 + 1);
    }
}

/* Where a curve is half as strong as at its peak, on either side of it. 0 where it is not in view. */
static int half_power(const double *hz, const double *db, int n, double at[2]) {
    int top = 0;
    for (int i = 1; i < n; i++) if (db[i] > db[top]) top = i;
    const double level = db[top] - HALF_DB;
    at[0] = at[1] = 0;
    for (int side = 0; side < 2; side++) {
        const int way = side ? 1 : -1;
        for (int i = top; i + way >= 0 && i + way < n; i += way) if (db[i+way] <= level) {
            at[side] = hz[i] * pow(hz[i+way] / hz[i], (db[i] - level) / (db[i] - db[i+way]));
            break;
        }
    }
    return top;
}

/* Two decimals, and no minus before nothing */
static double hundredths(double value) {
    value = round(value * 100) / 100;
    return value == 0 ? 0 : value;
}

/* Words into lines no longer than the window. Returns how many there are of at most `most`. */
static int wrapped(SDL_Renderer *r, const char *text, int x, int y, int columns, int most) {
    int lines = 0;
    while (*text && lines < most) {
        int n = (int)strlen(text);
        if (n > columns) {
            n = columns;
            while (n > 0 && text[n] != ' ') n--;
            if (!n) n = columns;
        }
        char line[160];
        snprintf(line, sizeof line, "%.*s", n, text);
        if (r) ui_text(r, line, x, y + lines * LINE);
        text += n;
        while (*text == ' ') text++;
        lines++;
    }
    return lines;
}

static void place(Button *b, int *x, int y, int w) {
    b->bounds = (Rect){*x, y, w, 20};
    *x += w + 6;
}

void ui_bode_init(UIState *ui) {
    ui->bode_rect = (Rect){PALETTE_WIDTH + 24, TOOLBAR_HEIGHT + 24, 560, 440};
    ui->bode_freq_start = 10;
    ui->bode_freq_stop = 100000;
    ui->bode_points[SWEEP_SMALL] = 200;
    ui->bode_points[SWEEP_STEPPED] = 30;
    ui->bode_points[SWEEP_NOISE] = 100;
    ui->bode_method = SWEEP_SMALL;
    ui->bode_output = -1;
    ui->btn_bode_recalc = (Button){{0}, "Update", "Work the response out again", false, false, true, false};
    ui->btn_bode_close = (Button){{0}, "X", "Close. The Escape key does it too", false, false, true, false};
    ui->btn_bode_start = (Button){{0}, "", "Lowest frequency. Each click is ten times more", false, false, true, false};
    ui->btn_bode_stop = (Button){{0}, "", "Highest frequency. Each click is ten times more", false, false, true, false};
    ui->btn_bode_points = (Button){{0}, "", "How many frequencies", false, false, true, false};
    ui->btn_bode_signal = (Button){{0}, "", "Small: every part acts as it does for a tiny signal. Full: the source as large as it is drawn, "
                                            "stepped through time. Noise: what the parts make by themselves", false, false, true, false};
}

int ui_bode_buttons(UIState *ui, Button *out[UI_BODE_BUTTONS]) {
    out[0] = &ui->btn_bode_recalc; out[1] = &ui->btn_bode_close; out[2] = &ui->btn_bode_start;
    out[3] = &ui->btn_bode_stop; out[4] = &ui->btn_bode_points; out[5] = &ui->btn_bode_signal;
    return UI_BODE_BUTTONS;
}

/* ---- windows ---- */

/* It stays on the screen, whatever its size was before the screen got smaller. */
void ui_panel_fit(const UIState *ui, Rect *w, int least_w, int least_h) {
    const int bottom = ui->window_height - STATUSBAR_HEIGHT;
    w->w = CLAMP(w->w, least_w, MAX(least_w, ui->window_width));
    w->h = CLAMP(w->h, least_h, MAX(least_h, bottom - TOOLBAR_HEIGHT));
    w->x = MAX(0, MIN(w->x, ui->window_width - w->w));
    w->y = MAX(TOOLBAR_HEIGHT, MIN(w->y, bottom - w->h));
}

bool ui_panel_covers(const Rect *w, int x, int y) {
    const Rect wide = {w->x - GRIP, w->y - GRIP, w->w + 2 * GRIP, w->h + 2 * GRIP};
    return inside(&wide, x, y);
}

void ui_panel_hold(PanelHold *hold, const Rect *w, int x, int y) {
    hold->grip = (x < w->x + GRIP ? GRIP_LEFT : 0) | (x >= w->x + w->w - GRIP ? GRIP_RIGHT : 0) |
                 (y < w->y + GRIP ? GRIP_TOP : 0) | (y >= w->y + w->h - GRIP ? GRIP_BOTTOM : 0);
    if (!hold->grip && y < w->y + 24) hold->grip = GRIP_MOVE;
    hold->from = *w;
    hold->x = x;
    hold->y = y;
}

bool ui_panel_drag(const PanelHold *hold, Rect *w, int x, int y, int least_w, int least_h) {
    const Rect from = hold->from;
    const int dx = x - hold->x, dy = y - hold->y;
    if (!hold->grip) return false;
    if (hold->grip == GRIP_MOVE) *w = (Rect){from.x + dx, from.y + dy, from.w, from.h};
    if (hold->grip & GRIP_RIGHT) w->w = MAX(least_w, from.w + dx);
    if (hold->grip & GRIP_BOTTOM) w->h = MAX(least_h, from.h + dy);
    if (hold->grip & GRIP_LEFT) {
        w->w = MAX(least_w, from.w - dx);
        w->x = from.x + from.w - w->w;
    }
    if (hold->grip & GRIP_TOP) {
        w->h = MAX(least_h, from.h - dy);
        w->y = from.y + from.h - w->h;
    }
    return true;
}

void ui_render_bode_plot(UIState *ui, SDL_Renderer *r, Simulation *sim) {
    if (!ui || !r || !ui->show_bode_plot || !sim) return;
    static const double db_steps[] = {1, 2, 5, 10, 20, 40, 80, 0}, deg_steps[] = {5, 15, 45, 90, 180, 360, 720, 1440, 0};
    static double turned[MAX_PROBES][MAX_FREQ_POINTS];
    char text[200], part[3][32];
    ui_panel_fit(ui, &ui->bode_rect, LEAST_W, LEAST_H);
    const Rect w = ui->bode_rect;
    BodeLayout *at = &ui->bode;
    const int n = sim->freq_response_count, columns = (w.w - 2 * PAD) / 8;
    const int outputs = sim->freq_outputs, left = w.x + PAD, right = w.x + w.w - PAD;
    const int about = ui->bode_output >= 0 && ui->bode_output < outputs ? ui->bode_output : sim->freq_about;
    const Circuit *c = sim->circuit;
    const bool noise = sim->freq_method == SWEEP_NOISE;
    const double nothing = noise ? NOTHING_NOISE : NOTHING_DB;

    SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(r, SYNTH_BG_DARK, 0xff);
    fill(r, &w);
    SDL_SetRenderDrawColor(r, SYNTH_CYAN, 0xff);
    frame(r, &w);

    /* the title and the probes */
    int y = w.y + PAD;
    SDL_SetRenderDrawColor(r, SYNTH_TEXT, 0xff);
    snprintf(text, sizeof text, noise ? "Noise in each hertz" : sim->freq_input[0] ? "Frequency response from %.20s" : "Frequency response", sim->freq_input);
    ui_text(r, text, left, y);
    ui->btn_bode_close.bounds = (Rect){right - 20, w.y + 4, 20, 18};
    ui_button(r, &ui->btn_bode_close);
    y += LINE + 6;
    at->outputs = outputs;
    for (int k = 0, x = left; k < outputs; k++) {
        const char *name = c && k < c->num_probes ? c->probes[k].label : "";
        snprintf(text, sizeof text, "%.7s", name);
        const int wide = 8 * (int)strlen(text) + 24;
        if (x + wide > right) { x = left; y += 20; }
        at->output[k] = (Rect){x, y, wide, 17};
        const Color own = PROBE_COLORS[k];
        if (k == about) SDL_SetRenderDrawColor(r, SYNTH_ON, 0xff);
        else SDL_SetRenderDrawColor(r, SYNTH_BG_MID, 0xff);
        fill(r, &at->output[k]);
        SDL_SetRenderDrawColor(r, own.r, own.g, own.b, k == about ? 0xff : 0x60);
        frame(r, &at->output[k]);
        SDL_SetRenderDrawColor(r, own.r, own.g, own.b, 0xff);
        const Rect mark = {x + 5, y + 5, 7, 7};
        fill(r, &mark);
        if (k == about) SDL_SetRenderDrawColor(r, SYNTH_TEXT, 0xff);
        else SDL_SetRenderDrawColor(r, SYNTH_TEXT_DIM, 0xff);
        ui_text(r, text, x + 17, y + 5);
        x += wide + 6;
    }
    y += outputs ? 24 : 0;

    /* the buttons and what there is to say, from the bottom up */
    int x = left, low = w.y + w.h - PAD - 20;
    hertz(ui->bode_freq_start, 3, ui->bode_text[0], sizeof ui->bode_text[0]);
    hertz(ui->bode_freq_stop, 3, ui->bode_text[1], sizeof ui->bode_text[1]);
    snprintf(ui->bode_text[2], sizeof ui->bode_text[2], "%d points", ui->bode_points[ui->bode_method]);
    ui->btn_bode_start.label = ui->bode_text[0];
    ui->btn_bode_stop.label = ui->bode_text[1];
    ui->btn_bode_points.label = ui->bode_text[2];
    ui->btn_bode_signal.label = ui->bode_method == SWEEP_SMALL ? "Small signal" : ui->bode_method == SWEEP_NOISE ? "Noise" : "Full signal";
    ui->btn_bode_recalc.label = sim->freq_sweep_running ? "Stop" : "Update";
    place(&ui->btn_bode_start, &x, low, 68);
    SDL_SetRenderDrawColor(r, SYNTH_TEXT_DIM, 0xff);
    ui_text(r, "to", x, low + 6);
    x += 22;
    place(&ui->btn_bode_stop, &x, low, 68);
    place(&ui->btn_bode_points, &x, low, 90);
    place(&ui->btn_bode_signal, &x, low, 104);
    place(&ui->btn_bode_recalc, &x, low, 60);
    Button *all[UI_BODE_BUTTONS];
    ui_bode_buttons(ui, all);
    for (int i = 0; i < UI_BODE_BUTTONS; i++) if (all[i] != &ui->btn_bode_close) ui_button(r, all[i]);

    if (sim->freq_sweep_running && sim->freq_method == SWEEP_STEPPED)
        snprintf(text, sizeof text, "%s%sStepping through time, point %d of %d.", sim->freq_note, sim->freq_note[0] ? " " : "",
                 sim->freq_sweep_progress + 1, sim->freq_sweep_total);
    else if (ui->bode_stale && !sim->freq_sweep_running)
        snprintf(text, sizeof text, "This is from before the last change. Press Update.");
    else if (sim->freq_note[0]) snprintf(text, sizeof text, "%s", sim->freq_note);
    else if (sim->freq_points_failed) snprintf(text, sizeof text, "%d of %d points could not be worked out.", sim->freq_points_failed, sim->freq_sweep_total);
    else text[0] = '\0';
    const int said = wrapped(NULL, text, 0, 0, columns, 3);
    low -= said ? said * LINE + 4 : 4;
    SDL_SetRenderDrawColor(r, SYNTH_ORANGE, 0xff);
    wrapped(r, text, left, low, columns, 3);

    /* the two plots */
    const int top = y + 2 * LINE + 6, floor_y = low - LINE - 4, tall = floor_y - top - 12;
    at->gain = (Rect){left + AXIS_W, top, right - left - AXIS_W, tall * 58 / 100};
    at->phase = (Rect){at->gain.x, top + at->gain.h + 12, at->gain.w, tall - at->gain.h};
    if (noise) at->gain.h = tall + 12, at->phase = at->gain;
    double lo = INFINITY, hi = -INFINITY, down = INFINITY, up = -INFINITY;
    for (int k = 0; k < outputs; k++) {
        double turn = 0, was = 0, most = -INFINITY;
        for (int i = 0; i < n; i++) most = fmax(most, sim->freq_db[k][i]);
        bool first = true;
        for (int i = 0; i < n; i++) {
            const double deg = sim->freq_deg[k][i], db = sim->freq_db[k][i];
            if (db >= nothing) {
                if (!first) turn -= 360 * round((deg + turn - was) / 360);
                was = deg + turn;
                first = false;
                /* A null is as deep as the points happen to hit it. */
                lo = fmin(lo, fmax(db, most - 120));
                hi = fmax(hi, db);
                down = fmin(down, was);
                up = fmax(up, was);
            }
            turned[k][i] = was;
        }
    }
    const bool any = hi >= lo;
    static const double decade_steps[] = {20, 40, 60, 120, 240, 0};
    const Axis gain = noise ? axis_over(any ? lo : -180, any ? hi : -160, 20, at->gain.h, decade_steps)
                            : axis_over(any ? lo : -40, any ? hi : 0, 10, at->gain.h, db_steps);
    const Axis phase = axis_over(any ? down : -90, any ? up : 0, 45, at->phase.h, deg_steps);
    grid(r, ui, &at->gain, &gain, noise ? NULL : " dB");
    if (!noise) grid(r, ui, &at->phase, &phase, " deg");
    /* the frequencies below, as many as have room */
    const double decades = log10(ui->bode_freq_stop / ui->bode_freq_start);
    const int every = MAX(1, (int)ceil(64 * decades / at->gain.w));
    SDL_SetRenderDrawColor(r, SYNTH_TEXT_DIM, 0xff);
    for (int i = 0; i <= (int)(decades + 1e-9); i += every) {
        const double hz = ui->bode_freq_start * pow(10, i);
        hertz(hz, 3, part[0], sizeof part[0]);
        const int wide = 8 * (int)strlen(part[0]), mid = hertz_x(ui, &at->phase, hz) - wide / 2;
        ui_text(r, part[0], CLAMP(mid, left, right - wide), at->phase.y + at->phase.h + 5);
    }
    if (n < 2 || !any || about >= outputs) return;

    for (int pass = 0; pass < 2; pass++) for (int plot = 0; plot < 2 - noise; plot++) {
        const Rect *p = plot ? &at->phase : &at->gain;
        SDL_Rect was, clip = {p->x, p->y, p->w, p->h};
        const SDL_bool clipped = SDL_RenderIsClipEnabled(r);
        SDL_RenderGetClipRect(r, &was);
        SDL_RenderSetClipRect(r, &clip);
        for (int k = 0; k < outputs; k++) if ((k == about) == pass)
            curve(r, ui, p, plot ? &phase : &gain, sim->freq_hz, plot ? turned[k] : sim->freq_db[k], sim->freq_db[k], nothing, n, PROBE_COLORS[k], pass);
        SDL_RenderSetClipRect(r, clipped ? &was : NULL);
    }

    /* what the chosen probe does */
    const double *hz = sim->freq_hz, *db = sim->freq_db[about];
    double half[2];
    const int peak = half_power(hz, db, n, half);
    if (db[peak] < nothing) {
        SDL_SetRenderDrawColor(r, SYNTH_TEXT, 0xff);
        ui_text(r, noise ? "No noise here. A source holds this point still." : "Nothing of the source arrives here.", left, y);
        return;
    }
    hertz(hz[peak], 4, part[0], sizeof part[0]);
    double least = db[peak];
    for (int i = 0; i < n; i++) least = fmin(least, db[i]);
    const double most = hundredths(db[peak]);
    int length = snprintf(text, sizeof text, "Peak %.2f dB at %s", most, part[0]);
    if (peak == 0 || peak == n - 1) length = snprintf(text, sizeof text, "Up to %.2f dB", most);
    if (db[peak] - least < .05) length = snprintf(text, sizeof text, "Flat at %.2f dB", most);
    for (int side = 0; side < 2; side++) hertz(half[side], 4, part[side], sizeof part[side]);
    if (half[0] > 0 && half[1] > 0) snprintf(text + length, sizeof text - length, ", 3 dB less at %s and %s", part[0], part[1]);
    else if (half[0] > 0 || half[1] > 0) snprintf(text + length, sizeof text - length, ", 3 dB less at %s", part[half[1] > 0]);
    if (noise) {
        char all[24];
        small_volts(simulation_noise_total(sim, about), 3, all, sizeof all);
        hertz(hz[0], 3, part[0], sizeof part[0]);
        hertz(hz[n-1], 3, part[1], sizeof part[1]);
        snprintf(text, sizeof text, "%s rms in all, from %s to %s", all, part[0], part[1]);
    }
    SDL_SetRenderDrawColor(r, SYNTH_TEXT, 0xff);
    ui_text(r, text, left, y);
    SDL_SetRenderDrawColor(r, SYNTH_ORANGE, 0xff);
    for (int side = 0; side < 2 && !noise; side++) if (half[side] > 0) {
        const int hx = hertz_x(ui, &at->gain, half[side]), hy = axis_y(&gain, &at->gain, db[peak] - HALF_DB);
        for (int k = hy; k < at->gain.y + at->gain.h - 1; k += 6) SDL_RenderDrawLine(r, hx, k, hx, MIN(k + 2, at->gain.y + at->gain.h - 1));
        const Rect mark = {hx - 3, hy - 3, 7, 7};
        fill(r, &mark);
    }

    /* and what it is where the pointer is, or where a click left the line */
    const double here = ui->bode_hover_freq > 0 ? ui->bode_hover_freq : ui->bode_cursor_freq;
    double here_db, here_deg;
    if (!(here > 0) || !read_at(hz, db, n, here, &here_db) || !read_at(hz, turned[about], n, here, &here_deg)) {
        SDL_SetRenderDrawColor(r, SYNTH_TEXT_DIM, 0xff);
        ui_text(r, "Point at a curve to read it. A click keeps the line.", left, y + LINE);
        return;
    }
    ui->bode_cursor_magnitude = here_db;
    ui->bode_cursor_phase = here_deg;
    hertz(here, 4, part[0], sizeof part[0]);
    snprintf(text, sizeof text, "%s: %.2f dB, %.1f deg", part[0], hundredths(here_db), hundredths(here_deg));
    if (noise) {
        small_volts(pow(10, here_db / 20), 3, part[1], sizeof part[1]);
        snprintf(text, sizeof text, "%s: %s/rtHz", part[0], part[1]);
    }
    SDL_SetRenderDrawColor(r, SYNTH_GREEN, 0xff);
    ui_text(r, text, left, y + LINE);
    for (int plot = 0; plot < 2 - noise; plot++) {
        const Rect *p = plot ? &at->phase : &at->gain;
        const int cx = hertz_x(ui, p, here), cy = axis_y(plot ? &phase : &gain, p, plot ? here_deg : here_db);
        SDL_RenderDrawLine(r, cx, p->y, cx, p->y + p->h - 1);
        const Rect mark = {cx - 3, cy - 3, 7, 7};
        if (cy >= p->y && cy < p->y + p->h) fill(r, &mark);
    }
}

/* ---- the mouse ---- */

bool ui_bode_covers(const UIState *ui, int x, int y) { return ui->show_bode_plot && !ui->in_popup && ui_panel_covers(&ui->bode_rect, x, y); }

static const Rect *plot_at(const UIState *ui, int x, int y) {
    return inside(&ui->bode.gain, x, y) ? &ui->bode.gain : inside(&ui->bode.phase, x, y) ? &ui->bode.phase : NULL;
}

int ui_bode_click(UIState *ui, int x, int y) {
    if (inside(&ui->btn_bode_close.bounds, x, y)) return UI_ACTION_BODE_PLOT;
    if (inside(&ui->btn_bode_recalc.bounds, x, y)) return UI_ACTION_BODE_RECALC;
    if (inside(&ui->btn_bode_start.bounds, x, y)) {
        ui->bode_own_range = true;
        ui->bode_freq_start *= 10;
        if (ui->bode_freq_start > ui->bode_freq_stop / 9.9) ui->bode_freq_start = .1;
        return UI_ACTION_NONE;
    }
    if (inside(&ui->btn_bode_stop.bounds, x, y)) {
        ui->bode_own_range = true;
        ui->bode_freq_stop *= 10;
        if (ui->bode_freq_stop > 1.01e10) ui->bode_freq_stop = ui->bode_freq_start * 10;
        return UI_ACTION_NONE;
    }
    if (inside(&ui->btn_bode_points.bounds, x, y)) {
        static const int choice[SWEEP_METHODS][5] = {{50, 100, 200, 500, 1000}, {10, 20, 30, 50, 100}, {50, 100, 200, 500, 1000}};
        int *now = &ui->bode_points[ui->bode_method], next = 0;
        for (int i = 0; i < 4; i++) if (*now == choice[ui->bode_method][i]) next = i + 1;
        *now = choice[ui->bode_method][next];
        return UI_ACTION_NONE;
    }
    if (inside(&ui->btn_bode_signal.bounds, x, y)) {
        ui->bode_method = (SweepMethod)((ui->bode_method + 1) % SWEEP_METHODS);
        return UI_ACTION_NONE;
    }
    for (int k = 0; k < ui->bode.outputs; k++) if (inside(&ui->bode.output[k], x, y)) {
        ui->bode_output = k;
        return UI_ACTION_NONE;
    }
    const Rect *plot = plot_at(ui, x, y);
    if (plot) {
        /* a click on the line that is there takes it away */
        const bool on = ui->bode_cursor_freq > 0 && abs(hertz_x(ui, plot, ui->bode_cursor_freq) - x) < 4;
        ui->bode_cursor_freq = on ? 0 : x_hertz(ui, plot, x);
        ui->bode_cursor_dragging = !on;
        return UI_ACTION_NONE;
    }
    ui_panel_hold(&ui->bode_hold, &ui->bode_rect, x, y);
    return UI_ACTION_NONE;
}

bool ui_bode_motion(UIState *ui, int x, int y) {
    const Rect *plot = ui->show_bode_plot ? plot_at(ui, x, y) : NULL;
    ui->bode_hover_freq = plot && !ui->bode_hold.grip ? x_hertz(ui, plot, x) : 0;
    if (!ui->show_bode_plot) ui->bode_hold.grip = 0, ui->bode_cursor_dragging = false;
    if (ui->bode_cursor_dragging) {
        ui->bode_cursor_freq = x_hertz(ui, &ui->bode.gain, x);
        return true;
    }
    return ui_panel_drag(&ui->bode_hold, &ui->bode_rect, x, y, LEAST_W, LEAST_H);
}

void ui_bode_forget(UIState *ui) {
    ui->bode_output = -1;
    ui->bode_own_range = false;
    ui->bode_cursor_freq = 0;
}

void ui_bode_release(UIState *ui) {
    ui->bode_hold.grip = 0;
    ui->bode_cursor_dragging = false;
}
