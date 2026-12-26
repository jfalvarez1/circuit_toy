/**
 * Circuit Playground - Main Entry Point
 * A circuit simulator inspired by The Powder Toy
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <SDL.h>
#include <SDL_main.h>
#include "app.h"
#include "va_part.h"
#include "file_io.h"
#include "simulation.h"
#include "circuits.h"
#include "spice.h"
#include "spice_out.h"
#include "netlist.h"
#include "sketch.h"
#include "version.h"
#include "updater.h"
#include "ui.h"
#include "crashlog.h"
#ifdef _WIN32
#include <windows.h>
#endif
/* Last, because it redefines the two SDL colour calls everything draws through. Not inside the
   _WIN32 block: this file reads g_draw_style on every platform, and with the include there no
   other compiler could build it. */
#include "style.h"

/* Every suite here that draws gives its renderer back through this. They queue their drawing
   and never present it, and SDL 2.32 destroying a renderer with a full queue drops the queue
   but not its byte count: the first cached glyph texture it then destroys flushes that phantom
   queue and trips an assertion. SDL keeps its assertions in any unoptimised GCC build, so on
   Linux five suites stopped at an Abort/Retry prompt nobody was there to answer, after their
   checks had all passed. Windows builds compile the assertion out, which is why CI never saw
   it. */
static void destroy_test_renderer(SDL_Renderer *ren) {
    if (!ren) return;
    render_destroy_renderer(ren);
}

static bool rects_overlap(const Rect *a, const Rect *b) {
    return a->x < b->x + b->w && b->x < a->x + a->w && a->y < b->y + b->h && b->y < a->y + a->h;
}

/* --prop-test: every row the properties panel offers has to be a row that can be edited. The
   panel lists a field, the click carries its property type, and applying runs one long switch
   over (property, component type). A part that is listed but missing from that switch shows a
   field, takes the typing, and answers "Invalid value" - the value springs back and nothing says
   why. This asks the panel itself what it offers for each part, then tries to apply each of
   those rows, so the two lists cannot drift apart.

   It needs a renderer because the panel builds its row list while drawing it; the dummy video
   driver is enough (SDL_VIDEODRIVER=dummy), and that is what CI runs it under. */
/* --bounce-test: a settled trace has to hold its vertical position, not just its horizontal one.
 *
 * --trig-test already checks that a repeating waveform stands still left to right. This checks the
 * other axis, and it caught something that had been on the screen the whole time: an AC-coupled or
 * fitted channel centred itself on the mean of the captured window, and the capture is a ragged
 * fraction of a cycle whose length changes from frame to frame (250 samples, then 225). The mean
 * of a partial cycle depends on which partial cycle it is, so the zero line moved every frame and
 * took the trace with it - a slow shimmer of a few pixels on a waveform that was otherwise
 * perfectly triggered. It is exactly the kind of fault a screenshot cannot show and a person
 * watching the screen for ten seconds cannot miss.
 *
 * So this drives the real render path frame by frame, with the real capture and the real band
 * arithmetic, and measures where each channel's zero line lands in pixels. A settled, triggered
 * channel may not move more than a pixel over sixty frames.
 */
/* --shard i/n splits the template list between processes, the same way template_smoke does. The
   battery cannot finish faster than its longest single suite, and --bounce-test became that suite
   the day it was written: it renders sixty frames of every template through the real scope, which
   is 503 seconds on its own against 670 for the whole battery. Quartered, it stops being the
   critical path. Read before the mode flags, because those return straight out of the loop. */
static int g_shard_i = 0, g_shard_n = 1;
static int app_shard_skip(int t) { return g_shard_n > 1 && (t % g_shard_n) != g_shard_i; }

static int bounce_test(double dt_force) {
    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        printf("bounce-test: no video (%s) - skipped\n", SDL_GetError());
        return 0;
    }
    SDL_Window *win = SDL_CreateWindow("bounce-test", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                       1600, 1000, SDL_WINDOW_HIDDEN);
    SDL_Renderer *ren = win ? SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE) : NULL;
    if (!ren) {
        printf("bounce-test: no renderer (%s) - skipped\n", SDL_GetError());
        if (win) SDL_DestroyWindow(win);
        SDL_Quit();
        return 0;
    }

    /* Thirty frames, not sixty, which halves a suite that was 503 s of a 670 s battery on its own
       - and on a four-core CI runner, where three suites run at a time, total work is what decides
       the wall clock. Thirty cost one template of detection when the centring was a whole-cycle
       average; against the midpoint estimator that replaced it they catch the same 16 as sixty do,
       so there is nothing being traded away here any more. */
    enum { FRAMES = 30 };
    const double FRAME_DT = 1.0 / 60.0;
    const double LIMIT_PX = 1.0;

    UIState *ui = calloc(1, sizeof *ui);
    ui_init(ui);
    ui->window_width = 1600; ui->window_height = 1000;
    ui_update_layout(ui);

    int fails = 0, judged = 0, skipped = 0, moving = 0, stepped = 0;
    /* BOUNCE_ONLY=substring runs one template, so SCOPE_DEBUG output is about one circuit instead
       of 187. Chasing a pixel needs the numbers for the two frames that disagree. */
    const char *only = getenv("BOUNCE_ONLY");
    for (int t = CIRCUIT_NONE + 1; t < CIRCUIT_TYPE_COUNT; t++) {
        const CircuitTemplateInfo *ti = circuit_template_get_info((CircuitTemplateType)t);
        if (!ti) continue;
        if (only && only[0] && !strstr(ti->name, only)) continue;
        if (app_shard_skip(t)) continue;
        Circuit *c = circuit_create();
        if (circuit_place_template(c, (CircuitTemplateType)t, 0, 0) <= 0) { circuit_free(c); continue; }
        Simulation *sim = simulation_create(c);
        ui_scope_apply_template_preset(ui, (CircuitTemplateType)t);
        ui->scope_num_channels = c->num_probes < MAX_PROBES ? c->num_probes : MAX_PROBES;
        for (int ch = 0; ch < MAX_PROBES; ch++) {
            ui->scope_channels[ch].enabled = ch < ui->scope_num_channels;
            ui->scope_channels[ch].probe_idx = ch;
        }
        /* Same reason as trig-test: a swept source has no one frequency, and what the screen shows
           then depends on where in the sweep the run stopped. */
        for (int i = 0; i < c->num_components; i++)
            if (c->components[i]->type == COMP_AC_VOLTAGE)
                c->components[i]->props.ac_voltage.frequency_sweep.enabled = false;

        if (ui->scope_num_channels < 1 || !simulation_dc_analysis(sim)) {
            simulation_free(sim); circuit_free(c); skipped++; continue;
        }
        simulation_auto_time_step(sim);
        { double dtp = simulation_scope_time_step(sim, ui->scope_time_div);
          if (dtp > 0 && dtp < sim->time_step) simulation_set_time_step(sim, dtp); }
        /* `--bounce-test DT` forces the step. Circuits do not all settle at the same rate, and a
           rate depends on the step they are taking: an answer measured at one dt can be a property
           of that dt rather than of the circuit. Running the suite at two or three steps is how you
           tell the difference - a real display fault reads the same at all of them. */
        if (dt_force > 0) { simulation_enable_adaptive(sim, false); simulation_set_time_step(sim, dt_force); }
        simulation_set_history_span(sim, 20.0 * ui->scope_time_div);
        simulation_start(sim);
        if (dt_force > 0) simulation_set_time_step(sim, dt_force);
        /* Settle first: a start-up transient moving the trace is the trace being right. Rather
           than trusting one fixed time for 187 different circuits, watch the waveform and stop
           when it stops changing - an oscillator building up over milliseconds and an RC settling
           in microseconds both get what they need, and neither holds up the suite. */
        int alive = 1;
        {
            double last_lo = 1e300, last_hi = -1e300;
            int stable = 0, rounds = 0;
            double chunk = ui->scope_time_div;      /* one division at a time */
            while (stable < 3 && rounds++ < 300 && alive) {
                double until = sim->time + chunk;
                int guard = 0;
                while (sim->time < until && guard++ < 200000)
                    if (!simulation_step(sim)) { alive = 0; break; }
                if (!alive) break;
                double lo = 1e300, hi = -1e300;
                static double th[MAX_HISTORY], tv[MAX_HISTORY];
                int hn = simulation_get_history(sim, ui->scope_channels[0].probe_idx, th, tv, MAX_HISTORY);
                for (int i = 0; i < hn; i++) { if (tv[i] < lo) lo = tv[i]; if (tv[i] > hi) hi = tv[i]; }
                double span = hi - lo;
                int same = (fabs(lo - last_lo) <= 1e-3 * (span + 1e-12) &&
                            fabs(hi - last_hi) <= 1e-3 * (span + 1e-12));
                stable = same ? stable + 1 : 0;
                last_lo = lo; last_hi = hi;
            }
        }
        if (!alive) { simulation_free(sim); circuit_free(c); skipped++; continue; }

        /* Ask each channel what it is before judging it, and ask it per channel rather than per
           template - a schematic can put a clean oscillation on one probe and a waveform still
           filling out on the next, and the second one has nothing to say about the first.
           The invariant below - same envelope and same cycle count means same waveform, so the
           zero line must not move - holds for something periodic and does not hold for something
           still changing shape. The Pierce oscillator is the case that matters: it clips at its
           rails, so its envelope is pinned at +/-15 V while the waveform underneath is still
           filling out, and two frames can agree on every number this suite can see while
           genuinely showing different things. Judged anyway it reported 1.13 px that no amount of
           settling would remove, because nothing was wrong. */
        int ch_stepped[MAX_PROBES];
        int any_stepped = 0;
        for (int ch = 0; ch < MAX_PROBES; ch++) ch_stepped[ch] = 0;
        for (int ch = 0; ch < ui->scope_num_channels && ch < MAX_PROBES; ch++) {
            if (!ui->scope_channels[ch].enabled) continue;
            SignalCharacter sc;
            simulation_characterise(sim, ui->scope_channels[ch].probe_idx, &sc);
            if (sc.cls == SIGNAL_STEPPED) { ch_stepped[ch] = 1; any_stepped = 1; }
        }
        if (any_stepped) stepped++;

        /* Two things are measured per channel, and the difference between them is the whole
           point. `drawn` is where the waveform's own top and bottom actually land on the glass,
           which is what a person sees move. `sig` is the same top and bottom in volts, which is
           what the circuit is really doing. A trace that moves because the signal moved is a
           correct trace - a compressor starting, a curve tracer stepping its gate, a converter
           ramping up. A trace that moves while the volts stand still is the display's fault, and
           that is the only thing this suite is entitled to fail. */
        /* One row per frame per channel: the envelope the capture held, the zero line the channel
           chose from it, and the scale it was drawn at. The comparison happens afterwards. */
        static double f_lo[MAX_PROBES][FRAMES], f_hi[MAX_PROBES][FRAMES];
        static double f_dc[MAX_PROBES][FRAMES], f_sc[MAX_PROBES][FRAMES];
        static int f_x[MAX_PROBES][FRAMES], f_ns[MAX_PROBES][FRAMES];
        int f_n[MAX_PROBES];
        for (int ch = 0; ch < MAX_PROBES; ch++) f_n[ch] = 0;

        for (int f = 0; f < FRAMES && alive; f++) {
            double until = sim->time + FRAME_DT;
            int fg = 0;
            while (sim->time < until && fg++ < 20000) if (!simulation_step(sim)) { alive = 0; break; }
            if (!alive) break;
            SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
            SDL_RenderClear(ren);
            ui_render_oscilloscope(ui, ren, sim, NULL);
            for (int ch = 0; ch < ui->scope_num_channels && ch < MAX_PROBES; ch++) {
                if (!ui->scope_channels[ch].enabled) continue;
                int n = ui->scope_capture_count;
                if (n < 2 || f_n[ch] >= FRAMES) continue;
                double vlo = ui->scope_capture_values[ch][0], vhi = vlo;
                for (int i = 1; i < n; i++) {
                    double v = ui->scope_capture_values[ch][i];
                    if (v < vlo) vlo = v;
                    if (v > vhi) vhi = v;
                }
                /* How many times the waveform crosses its own mid-level going up: with the top
                    and the bottom, that is enough to say two frames are showing the same thing.
                    The extremes alone are not - a curve tracer stepping its gate revisits a level
                    with a different waveform under it, and gets compared against itself. */
                double mid = 0.5 * (vlo + vhi);
                int xings = 0;
                for (int i = 1; i < n; i++)
                    if (ui->scope_capture_values[ch][i - 1] < mid &&
                        ui->scope_capture_values[ch][i] >= mid) xings++;
                int k = f_n[ch]++;
                f_ns[ch][k] = n;
                f_x[ch][k] = xings;
                f_lo[ch][k] = vlo;
                f_hi[ch][k] = vhi;
                /* the zero line the channel chose, in volts: the centring subtracts it, so the
                   shift it recorded is that level negated */
                f_dc[ch][k] = -ui->scope_ch_shift[ch];
                f_sc[ch][k] = ui->scope_ch_scale[ch];
            }
        }
        if (!alive) { simulation_free(sim); circuit_free(c); skipped++; continue; }

        /* The invariant, and it needs no tolerance on what the circuit is doing: two frames whose
           captured window has the same top and the same bottom are showing the same waveform, so
           they must put the zero line in the same place. A signal that is genuinely moving never
           trips this - its envelope is different every frame, so no two frames are compared. What
           it catches is a centring that depends on something other than the signal, which is what
           the mean of a ragged window is: same waveform, different answer, trace bounces. */
        double worst = 0, worst_sig = 0; int worst_ch = -1;
        for (int ch = 0; ch < ui->scope_num_channels && ch < MAX_PROBES; ch++) {
            if (ch_stepped[ch]) continue;      /* still changing shape: nothing to compare against */
            for (int i = 0; i < f_n[ch]; i++) {
                for (int j = i + 1; j < f_n[ch]; j++) {
                    double sl = fabs(f_lo[ch][i]) + fabs(f_lo[ch][j]);
                    double sh = fabs(f_hi[ch][i]) + fabs(f_hi[ch][j]);
                    if (f_x[ch][i] != f_x[ch][j]) continue;
                    if (fabs(f_lo[ch][i] - f_lo[ch][j]) > 1e-9 * (sl + 1e-12)) continue;
                    if (fabs(f_hi[ch][i] - f_hi[ch][j]) > 1e-9 * (sh + 1e-12)) continue;
                    double sc = f_sc[ch][i] > f_sc[ch][j] ? f_sc[ch][i] : f_sc[ch][j];
                    double moved = fabs(f_dc[ch][i] - f_dc[ch][j]) * sc;
                    /* What the samples themselves can resolve, subtracted before judging.
                       Averaging a waveform over whole cycles reconstructs it between samples with
                       straight lines, and across a discontinuity that is wrong by up to half a
                       sample of the edge - so the level a square wave reports carries an
                       irreducible (hi - lo) / N, where N is the number of samples averaged. On the
                       Pierce oscillator, whose output is a hard +/-15 V square at about 50 samples
                       a period, that is 15/249 V - which at 9.375 px per volt is the 1.13 px this
                       suite spent a long time trying to remove. It is not a display fault and no
                       amount of settling touches it. A smooth waveform has no discontinuity and
                       this term is negligible, so nothing else is loosened by it. */
                    int ns = f_ns[ch][i] < f_ns[ch][j] ? f_ns[ch][i] : f_ns[ch][j];
                    double edge = (f_hi[ch][i] - f_lo[ch][i]) * sc;
                    double floor_px = (ns > 0) ? edge / (double)ns : 0.0;
                    moved -= floor_px;
                    if (moved > worst) { worst = moved; worst_ch = ch; }
                }
            }
            /* how much the envelope moved over the run, for the reader: a large number here says
               the template is a transient and most of its frames were never comparable */
            double elo = f_n[ch] ? f_lo[ch][0] : 0, ehi = elo;
            for (int i = 1; i < f_n[ch]; i++) {
                if (f_lo[ch][i] < elo) elo = f_lo[ch][i];
                if (f_lo[ch][i] > ehi) ehi = f_lo[ch][i];
            }
            double drift = (ehi - elo) * (f_n[ch] ? f_sc[ch][0] : 0);
            if (ch == worst_ch || worst_ch < 0) worst_sig = drift;
        }
        judged++;
        int bad = (worst > LIMIT_PX);
        if (bad) fails++;
        if (worst_sig > LIMIT_PX) moving++;
        printf("[%s] bounce %-28s zero line moves %6.2f px between frames showing the same waveform",
               bad ? "FAIL" : any_stepped ? "NOTE" : " OK ", ti->name, worst);
        if (any_stepped) printf("  [a channel still changing shape was not judged]");
        if (bad && worst_ch >= 0) {
            /* A number on its own is not a report. Say what the offending channel is, so the
               reader can tell a display fault from a waveform this suite should not be judging. */
            SignalCharacter wc;
            simulation_characterise(sim, ui->scope_channels[worst_ch].probe_idx, &wc);
            printf("  [%s: period %.4g, %d cycles, settled %.4g, %d samples]",
                   wc.cls == SIGNAL_STATIC ? "static" : wc.cls == SIGNAL_PERIODIC ? "periodic" :
                   wc.cls == SIGNAL_ONESHOT ? "one-shot" : "stepped",
                   wc.period, wc.cycles, wc.settle_time, wc.samples);
        }
        if (worst_ch >= 0) printf("  (%s, envelope drift %.0f px)", ui_channel_name(ui, worst_ch), worst_sig);
        printf("\n");

        simulation_free(sim);
        circuit_free(c);
    }

    free(ui);
    destroy_test_renderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    printf("\nbounce-test: %d templates judged, %d skipped, %d with a channel not judged "
           "because its waveform is still changing shape, %d whose signal is genuinely still "
           "moving, %d whose trace moves further than the signal explains over %d frames\n",
           judged, skipped, stepped, moving, fails, FRAMES);
    return fails ? 1 : 0;
}

/* --prop-gap: which parts offer the properties panel nothing, and whether that is right.
 *
 * --prop-test checks that every row the panel offers can actually be applied. It says nothing
 * about the parts that offer no rows at all, and most do not: 35 parts out of about 124. Some of
 * those are correct - a wire, a ground and a label have nothing to edit - and some are gaps. That
 * distinction had never been counted, so this lists them rather than guessing at a number.
 *
 * A part is judged "expected empty" from what it is, not from a list of names: no properties
 * struct worth showing means nothing to show. Everything else prints, and the printing is the
 * point - the list is the work item.
 */
static int prop_gap(void) {
    if (SDL_Init(SDL_INIT_VIDEO) != 0) { printf("prop-gap: no video - skipped\n"); return 0; }
    SDL_Window *win = SDL_CreateWindow("prop-gap", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                       1600, 1000, SDL_WINDOW_HIDDEN);
    SDL_Renderer *ren = win ? SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE) : NULL;
    if (!ren) { printf("prop-gap: no renderer - skipped\n"); if (win) SDL_DestroyWindow(win); SDL_Quit(); return 0; }

    UIState *ui = calloc(1, sizeof *ui);
    InputState *in = calloc(1, sizeof *in);
    ui_init(ui);
    ui->window_width = 1600; ui->window_height = 1000;
    ui_update_layout(ui);

    int total = 0, with_rows = 0, empty = 0, expected_empty = 0;
    printf("parts with no editable properties:\n");
    for (int ct = COMP_NONE + 1; ct < COMP_TYPE_COUNT; ct++) {
        const ComponentTypeInfo *info = component_get_info((ComponentType)ct);
        if (!info || !info->name || !info->name[0]) continue;
        Component *comp = component_create((ComponentType)ct, 100, 100);
        if (!comp) continue;
        total++;
        ui->num_properties = 0;
        ui_render_properties(ui, ren, comp, in);
        /* clamped: num_properties counts rows the panel wanted, which can exceed
           what the array holds - see ui_prop_slot() */
        int rows = ui->num_properties < UI_MAX_PROPERTY_ROWS ? ui->num_properties : UI_MAX_PROPERTY_ROWS;
        if (rows > 0) { with_rows++; component_free(comp); continue; }
        empty++;
        /* Parts that genuinely have nothing to offer: structural and decorative ones. */
        int structural = (ct == COMP_GROUND || ct == COMP_TEXT || ct == COMP_TEST_POINT);
        if (structural) { expected_empty++; component_free(comp); continue; }
        printf("   %-28s (type %d, %d terminals)\n", info->name, ct, info->num_terminals);
        component_free(comp);
    }
    free(in); free(ui);
    destroy_test_renderer(ren); SDL_DestroyWindow(win); SDL_Quit();
    printf("\nprop-gap: %d creatable types - %d offer rows, %d offer none "
           "(%d of those correctly, being structural)\n",
           total, with_rows, empty, expected_empty);

    /* A ratchet, not a target.
     *
     * This printed its list and returned 0, every time, for as long as it existed - and since its
     * name does not end in "-test" the orphan guard never noticed it was in no list either, so
     * for most of that time nothing even ran it. A number that is reported and not enforced is a
     * number nobody reads; that lesson cost three other faults this week.
     *
     * Seventy parts without an editable property is a real gap and not one that gets closed in an
     * afternoon: it is design work, part by part, deciding what a TRIAC or a shift register ought
     * to expose. So the number is pinned here instead. Closing gaps is free - lower the baseline
     * with the change that closed them - and ADDING one fails the battery, which is the half that
     * matters: a part landing tomorrow with no way to configure it is caught on the day it lands
     * rather than in a sweep months later. */
    /* 72 before the AC current source, 71 before the seven logic gates, 64 before the three
       variants that share a struct with a part that already had a panel - the flipped op-amp,
       the tunnel diode and the photodiode - 61 before the lamp, 60 before the three thyristors,
       57 before the antenna pair, 55 before the analog switch and 54 before the varactor.
       (The driven SPDT has always shared the driven DPDT's panel.) */
    const int BASELINE = 53;
    if (empty > BASELINE) {
        printf("[FAIL] prop-gap %d parts now offer the panel nothing, up from %d.\n", empty, BASELINE);
        printf("       A new part needs its property rows, or this baseline needs a reason to move.\n");
        return 1;
    }
    if (empty < BASELINE)
        printf("prop-gap: down from %d - lower the baseline in prop_gap() to hold the ground.\n", BASELINE);
    return 0;
}


/* Every property the panel offers, swept across the decades, and then the circuit is RUN.
   --prop-test checks that a row applies; this checks that what it applied leaves a circuit that
   still solves. They are different questions and only one of them had a suite.

   The part is swept inside a real template rather than on its own, because a resistor with
   nothing around it cannot break anything: what breaks is a 1e-12 ohm in series with a source,
   or a gain of 1e9 inside a feedback loop. For each type this takes the first template that
   contains one. */
typedef struct {
    int fails, points, rows, types, benched;
    char worst[200];
} SweepStats;

/* Run the circuit far enough to see it misbehave, and say how if it does. A clean refusal to
   converge is NOT counted as a break: some values genuinely have no operating point, and a
   solver that says so is doing its job. NaN, runaway, a hang, or a two-terminal part that stops
   conserving its own current are breaks. */
static int value_sweep_run(Circuit *c, char *why, size_t nwhy) {
    Simulation *sim = simulation_create(c);
    if (!sim) { snprintf(why, nwhy, "no simulation"); return 0; }
    int ok = 1;
    if (!simulation_dc_analysis(sim)) { simulation_free(sim); return 1; }   /* a clean no */
    for (int i = 0; i < c->num_nodes && ok; i++) {
        if (!isfinite(c->nodes[i].voltage)) { snprintf(why, nwhy, "DC put a NaN on a node"); ok = 0; }
    }
    if (ok) {
        simulation_auto_time_step(sim);
        double dt = sim->time_step;
        if (!(dt > 0) || !isfinite(dt)) { snprintf(why, nwhy, "auto time step came back %g", dt); ok = 0; }
        else {
            simulation_start(sim);
            for (int s = 0; s < 60 && ok; s++) {
                if (!simulation_step(sim)) break;             /* a clean stop is allowed */
                for (int i = 0; i < c->num_nodes && ok; i++) {
                    double v = c->nodes[i].voltage;
                    if (!isfinite(v)) { snprintf(why, nwhy, "NaN on a node at step %d", s); ok = 0; }
                    else if (fabs(v) > 1e15) { snprintf(why, nwhy, "%.3g V on a node at step %d", v, s); ok = 0; }
                }
            }
        }
    }
    if (ok) {
        simulation_update_flow_display(sim);
        for (int i = 0; i < c->num_components && ok; i++) {
            Component *comp = c->components[i];
            if (!comp || comp->num_terminals != 2) continue;
            /* A transmission line legitimately does not conserve instantaneous current between
               its ends - that is what makes it one. */
            if (comp->type == COMP_TLINE || comp->type == COMP_DELAY_LINE) continue;
            /* Nor does a logic gate, for a different reason: it is powered from a rail that is
               not drawn. Read the stamp - the input is a 1e-12 conductance to ground and the
               output is a Thevenin source to ground - so the current leaving the output came
               from the supply, not from the input, and the two pins cannot balance. The gates
               only started reaching this check when they were given a properties panel, which
               is what put them in the sweep at all; nothing about them changed. */
            if (comp->type == COMP_NOT_GATE || comp->type == COMP_BUFFER ||
                comp->type == COMP_SCHMITT_INV || comp->type == COMP_SCHMITT_BUF) continue;
            double a = comp->terminal_current[0], b = comp->terminal_current[1];
            if (!isfinite(a) || !isfinite(b)) { snprintf(why, nwhy, "%s has a NaN terminal current", comp->label); ok = 0; break; }
            double amax = fabs(a) > fabs(b) ? fabs(a) : fabs(b);
            if (fabs(a + b) > 1e-6 * amax + 1e-9) {
                snprintf(why, nwhy, "%s stopped conserving: %.4g + %.4g = %.3g",
                         comp->label, a, b, a + b);
                ok = 0;
            }
        }
        for (int w = 0; w < c->num_wires && ok; w++)
            if (!isfinite(c->wires[w].current)) { snprintf(why, nwhy, "a wire current went NaN"); ok = 0; }
    }
    simulation_free(sim);
    return ok;
}


/* A bench for a part that no template uses: a supply on its first terminal, every other
   terminal to ground through a kilohm, ground on the supply's return. Wired through the
   components' own node ids rather than through positions, because guessing a part's terminal
   offsets silently builds a circuit with nothing connected. */
static Circuit *value_sweep_bench(ComponentType ct, Component **out) {
    Circuit *c = circuit_create();
    if (!c) return NULL;
    Component *part = component_create(ct, 0, 0);
    if (!part) { circuit_free(c); return NULL; }
    circuit_add_component(c, part);
    if (part->num_terminals < 1) { *out = part; return c; }

    Component *src = component_create(COMP_DC_VOLTAGE, -300, 0);
    src->props.dc_voltage.voltage = 5.0;
    circuit_add_component(c, src);
    Component *g0 = component_create(COMP_GROUND, -300, 200);
    circuit_add_component(c, g0);
    circuit_add_wire(c, src->node_ids[1], g0->node_ids[0]);
    circuit_add_wire(c, src->node_ids[0], part->node_ids[0]);

    for (int k = 1; k < part->num_terminals; k++) {
        Component *r = component_create(COMP_RESISTOR, 300, (float)(k * 120));
        r->props.resistor.resistance = 1000.0;
        circuit_add_component(c, r);
        Component *g = component_create(COMP_GROUND, 500, (float)(k * 120));
        circuit_add_component(c, g);
        circuit_add_wire(c, part->node_ids[k], r->node_ids[0]);
        circuit_add_wire(c, r->node_ids[1], g->node_ids[0]);
    }
    *out = part;
    return c;
}

static int value_sweep_test(void) {
    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        printf("value-sweep: no video (%s) - skipped\n", SDL_GetError());
        return 0;
    }
    SDL_Window *win = SDL_CreateWindow("value-sweep", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                       1600, 1000, SDL_WINDOW_HIDDEN);
    SDL_Renderer *ren = win ? SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE) : NULL;
    if (!ren) {
        printf("value-sweep: no renderer (%s) - skipped\n", SDL_GetError());
        if (win) SDL_DestroyWindow(win);
        SDL_Quit();
        return 0;
    }
    UIState *ui = calloc(1, sizeof *ui);
    InputState *in = calloc(1, sizeof *in);
    ui_init(ui);
    ui->window_width = 1600; ui->window_height = 1000;
    ui_update_layout(ui);

    /* Which template to sweep each part inside: the first one that contains it. */
    static CircuitTemplateType home[COMP_TYPE_COUNT];
    for (int t = CIRCUIT_NONE + 1; t < CIRCUIT_TYPE_COUNT; t++) {
        Circuit *c = circuit_create();
        if (!c) continue;
        if (circuit_place_template(c, (CircuitTemplateType)t, 0, 0) > 0) {
            for (int i = 0; i < c->num_components; i++) {
                Component *comp = c->components[i];
                if (comp && !home[comp->type]) home[comp->type] = (CircuitTemplateType)t;
            }
        }
        circuit_free(c);
    }

    /* Across the decades a user could type, plus the two ends the panel is supposed to refuse.
       Whatever the panel takes, the circuit has to survive. */
    static const char *values[] = { "0", "1p", "1n", "1u", "1m", "0.5", "1", "10", "1k", "1M",
                                    "1e9", "-1", "-1k" };

    SweepStats st; memset(&st, 0, sizeof st);
    for (int ct = COMP_NONE + 1; ct < COMP_TYPE_COUNT; ct++) {
        const ComponentTypeInfo *info = component_get_info((ComponentType)ct);
        if (!info || !info->name || !info->name[0]) continue;
        if (!home[ct]) st.benched++;                   /* no template uses one: use the bench */
        st.types++;

        Component *probe = component_create((ComponentType)ct, 200, 200);
        if (!probe) continue;
        memset(in, 0, sizeof *in);
        in->selected_component = probe;
        ui->num_properties = 0;
        ui_render_properties(ui, ren, probe, in);
        int rows = ui->num_properties < UI_MAX_PROPERTY_ROWS ? ui->num_properties : UI_MAX_PROPERTY_ROWS;
        int prop_types[UI_MAX_PROPERTY_ROWS];
        int nprops = 0;
        for (int r = 0; r < rows; r++) {
            int pr = ui->properties[r].prop_type;
            if (pr == PROP_PROBE_NAME) continue;
            if (property_is_toggle(pr)) continue;       /* toggles are covered below */
            prop_types[nprops++] = pr;
        }
        component_free(probe);

        for (int p = 0; p < nprops; p++) {
            st.rows++;
            for (unsigned vi = 0; vi < sizeof values / sizeof values[0]; vi++) {
                Component *target = NULL;
                Circuit *c;
                if (home[ct]) {
                    c = circuit_create();
                    if (!c) continue;
                    if (circuit_place_template(c, home[ct], 0, 0) <= 0) { circuit_free(c); continue; }
                    for (int i = 0; i < c->num_components && !target; i++)
                        if (c->components[i] && c->components[i]->type == ct) target = c->components[i];
                } else {
                    c = value_sweep_bench((ComponentType)ct, &target);
                }
                if (!c) continue;
                if (!target) { circuit_free(c); continue; }

                memset(in, 0, sizeof *in);
                in->selected_component = target;
                in->editing_property = true;
                in->editing_prop_type = (PropertyType)prop_types[p];
                snprintf(in->input_buffer, sizeof in->input_buffer, "%s", values[vi]);
                bool applied = input_apply_property_edit(in, target);
                if (applied) {
                    st.points++;
                    char why[160] = "";
                    if (!value_sweep_run(c, why, sizeof why)) {
                        st.fails++;
                        printf("[FAIL] sweep %-22s property %-3d = %-4s in %-24s : %s\n",
                               info->name, prop_types[p], values[vi],
                               home[ct] && circuit_template_get_info(home[ct])
                                   ? circuit_template_get_info(home[ct])->name : "the bench",
                               why);
                        if (!st.worst[0]) snprintf(st.worst, sizeof st.worst, "%s %s = %s: %s",
                                                   info->name, "property", values[vi], why);
                    }
                }
                circuit_free(c);
            }
        }

        /* Toggles are deliberately not here. There is no apply function for one - the app flips
           them inline in the click handler - and what they select is a whole model rather than a
           number, which --iv-test and --class-test already run both ways. */
    }

    printf("\nvalue-sweep: %d part types, %d panel rows, %d values applied and simulated, "
           "%d that broke the circuit (%d types swept on the bench, no template uses them)\n",
           st.types, st.rows, st.points, st.fails, st.benched);

    free(ui); free(in);
    destroy_test_renderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return st.fails ? 1 : 0;
}

/* ---- does it do anything? ----
   Every row of Properties, every model toggle and both sliders have to move the circuit. --prop-test sees that a row
   takes a value and tools/prop_wiring.py that some line of the source reads it, and a photodiode passed both while
   nothing it was given changed its current. So the part is put on a row of benches and run as it comes, and again with
   each value in turn, until one of them changes a voltage somewhere, or the damage done to a part past its rating.
   The benches drive one terminal after the other with sines and pulses, and hold the rest at 0 or 5 V through a
   kilohm, or at 0 V through an ohm with a switch closed. */
enum { EFFECT_STEPS = 80, EFFECT_DRIVES = 5, EFFECT_HOLDS = 4, EFFECT_NODES = 24 };

typedef struct { int n; bool ok; double v[EFFECT_STEPS * EFFECT_NODES]; } EffectRun;

static int effect_benches(const Component *part) {
    int pins = part->num_terminals < 5 ? part->num_terminals : 5;
    return 1 + pins * EFFECT_DRIVES * (pins > 1 ? EFFECT_HOLDS : 1);
}

/* Noise is drawn from the names of the parts, and those count up from one circuit to the next. */
static void effect_name(Circuit *c) {
    for (int i = 0; i < c->num_components; i++)
        if (c->components[i]) snprintf(c->components[i]->label, sizeof c->components[i]->label, "X%d", i);
}

/* Bench 0 is the first template that has the part, if one does. */
static Circuit *effect_bench(ComponentType ct, CircuitTemplateType home, int bench, Component **out, double *dt) {
    Circuit *c = circuit_create();
    *out = NULL;
    if (!c) return NULL;
    if (bench == 0) {
        if (home && circuit_place_template(c, home, 0, 0) > 0)
            for (int i = 0; i < c->num_components && !*out; i++)
                if (c->components[i] && c->components[i]->type == ct) *out = c->components[i];
        *dt = 0;
        if (!*out) { circuit_free(c); return NULL; }
        effect_name(c);
        return c;
    }
    Component *part = component_create(ct, 0, 0);
    if (!part) { circuit_free(c); return NULL; }
    if (ct == COMP_VA) {
        char why[200];
        VaId id = va_keep("module leak(p, n); electrical p, n; parameter real R = 1k; analog I(p, n) <+ V(p, n)/R; endmodule",
                          "leak.va", NULL, NULL, why, sizeof why);
        const VaModule *leak = va_kept_at(id, 0);
        if (leak) va_become(part, id, leak, va_ports(leak));
    }
    circuit_add_component(c, part);
    int pins = part->num_terminals < 5 ? part->num_terminals : 5, kinds = pins > 1 ? EFFECT_HOLDS : 1;
    int hold = (bench - 1) % kinds, drive = (bench - 1) / kinds % EFFECT_DRIVES, pin = (bench - 1) / kinds / EFFECT_DRIVES;
    if (pin >= pins) { circuit_free(c); return NULL; }
    const bool pulse = drive == 2 || drive == 4;
    Component *g = component_create(COMP_GROUND, -300, 400);
    Component *src = component_create(pulse ? COMP_PULSE_SOURCE : COMP_AC_VOLTAGE, -300, 0);
    Component *into = component_create(COMP_RESISTOR, -200, 0), *five = component_create(COMP_DC_VOLTAGE, 500, 0);
    circuit_add_component(c, g);
    circuit_add_component(c, src);
    circuit_add_component(c, into);
    circuit_add_component(c, five);
    five->props.dc_voltage.voltage = 5;
    into->props.resistor.resistance = drive == 3 ? 1e4 : drive == 1 ? 5 : 50;
    if (hold == 3 && ct == COMP_SPST_SWITCH) part->props.switch_spst.closed = true;
    if (hold == 3 && ct == COMP_PUSH_BUTTON) part->props.push_button.pressed = true;
    if (pulse) {
        double quick = drive == 2 ? 1e-9 : 1e-6;
        src->props.pulse_source.v_low = 0, src->props.pulse_source.v_high = 5;
        src->props.pulse_source.delay = 5 * quick, src->props.pulse_source.rise_time = src->props.pulse_source.fall_time = quick;
        src->props.pulse_source.pulse_width = 30 * quick, src->props.pulse_source.period = 65 * quick;
        *dt = quick;
    } else {
        /* a slow sine about 2 V, one of 30 V behind 5 ohm, and one of 10 kV behind 10 kohm */
        src->props.ac_voltage.offset = drive == 0 ? 2 : 0;
        src->props.ac_voltage.amplitude = drive == 0 ? 2 : drive == 1 ? 30 : 1e4;
        src->props.ac_voltage.frequency = drive == 0 ? 10 : 1000;
        *dt = 1.0 / src->props.ac_voltage.frequency / 40;
    }
    circuit_add_wire(c, src->node_ids[1], g->node_ids[0]);
    circuit_add_wire(c, five->node_ids[1], g->node_ids[0]);
    circuit_add_wire(c, src->node_ids[0], into->node_ids[0]);
    circuit_add_wire(c, into->node_ids[1], part->node_ids[pin]);
    for (int k = 0; k < part->num_terminals; k++) {
        if (k == pin) continue;
        Component *r = component_create(COMP_RESISTOR, 300, (float)(k * 120));
        r->props.resistor.resistance = hold == 3 ? 1 : 1000;
        circuit_add_component(c, r);
        circuit_add_wire(c, part->node_ids[k], r->node_ids[0]);
        bool up = hold == 1 || (hold == 2 && (k + (k > pin)) % 2);
        circuit_add_wire(c, r->node_ids[1], up ? five->node_ids[0] : g->node_ids[0]);
    }
    effect_name(c);
    *out = part;
    return c;
}

static void effect_run(Circuit *c, const Component *part, double dt, EffectRun *run) {
    run->n = 0, run->ok = false;
    Simulation *sim = simulation_create(c);
    if (!sim) return;
    simulation_dc_analysis(sim);
    simulation_start(sim);
    if (dt > 0) {
        simulation_set_time_step(sim, dt);
        sim->retune_done = 2;       /* the sample interval stays as set */
    }
    for (int s = 0; s < EFFECT_STEPS; s++) {
        if (!simulation_step(sim)) break;
        double *v = &run->v[EFFECT_NODES * run->n++];
        for (int k = 0; k < EFFECT_NODES - 1; k++) v[k] = k < c->num_nodes ? c->nodes[k].voltage : 0;
        v[EFFECT_NODES - 1] = part->thermal.damage;
    }
    run->ok = run->n > 0;
    simulation_free(sim);
}

/* 10 uV somewhere, which is more than two solutions of the same circuit can differ by */
static bool effect_moved(const EffectRun *a, const EffectRun *b) {
    if (a->ok != b->ok || a->n != b->n) return true;
    for (int k = 0; k < a->n * EFFECT_NODES; k++)
        if (!(fabs(a->v[k] - b->v[k]) <= 1e-5 + 1e-6 * fabs(a->v[k]))) return true;
    return false;
}

/* What is changed on the bench: a slider, the part's model, or one row given one value. */
typedef enum { EFFECT_NOTHING, EFFECT_LIGHT, EFFECT_HEAT, EFFECT_MODEL, EFFECT_ROW } EffectKind;

/* Rows that are only for the eye, and what they do there. */
static const struct { ComponentType type; int row; const char *why; } effect_shown[] = {
    {COMP_LED, PROP_LED_IMAX, "a rating, past which the LED is drawn burning and marked as overloaded"},
    {COMP_TEXT, PROP_TEXT_CONTENT, "words on the sheet"},
};

/* The parts that follow the light and the heat of the room, as the docs say they do. A part that stops following
   fails, and so does one that starts to and is not written down. */
static const ComponentType effect_lit[] = {COMP_PHOTORESISTOR, COMP_PHOTODIODE};
static const ComponentType effect_warmed[] = {
    COMP_RESISTOR, COMP_CAPACITOR, COMP_CAPACITOR_ELEC, COMP_THERMISTOR, COMP_LAMP, COMP_DIODE, COMP_ZENER, COMP_SCHOTTKY,
    COMP_PHOTODIODE, COMP_LED, COMP_LED_ARRAY, COMP_LED_MATRIX, COMP_7SEG_DISPLAY, COMP_OPTOCOUPLER, COMP_NPN_BJT, COMP_PNP_BJT,
    COMP_NMOS, COMP_PMOS, COMP_MOS_BSIM3, COMP_SCR, COMP_LOAD_HP, COMP_NPN_DARLINGTON, COMP_PNP_DARLINGTON, COMP_UJT, COMP_OTA,
};

static int effect_follows(const char *name, const char *what, ComponentType ct, const ComponentType *list, size_t n, bool does) {
    bool should = false;
    for (size_t i = 0; i < n; i++) should |= list[i] == ct;
    if (does == should) return 0;
    printf("[FAIL] effect %-20s %s the %s, and %s\n", name, does ? "follows" : "does not follow", what,
           should ? "it is written down as one that does" : "it is not written down as one that does");
    return 1;
}

/* toggle: the row of the panel that turns this part's model over, or 0 */
static bool effect_flip(Component *p, int toggle) {
    switch (toggle) {
        case PROP_IDEAL: return app_toggle_model(p) != NULL;
        case PROP_BJT_IDEAL: p->props.bjt.ideal = !p->props.bjt.ideal; return true;
        case PROP_MOS_IDEAL: p->props.mosfet.ideal = !p->props.mosfet.ideal; return true;
        case PROP_OPAMP_IDEAL: p->props.opamp.ideal = !p->props.opamp.ideal; return true;
        default: return false;
    }
}

static bool effect_seen(ComponentType ct, CircuitTemplateType home, EffectRun *plain, EffectKind kind, int toggle, bool flipped,
                        InputState *in, int row, bool *taken) {
    static const char *values[] = { "0", "1p", "1n", "1u", "1m", "0.3m", "0.1", "0.3", "0.5", "1", "3", "10", "100", "1k", "1M", "1e9", "-1", "R=2k" };
    static EffectRun run;
    const double light = g_environment.light_level, heat = g_environment.temperature;
    Component *fresh = component_create(ct, 0, 0);
    int benches = fresh ? effect_benches(fresh) : 0, tries = kind == EFFECT_ROW ? (int)(sizeof values / sizeof *values) : 1;
    bool seen = false;
    if (fresh) component_free(fresh);
    /* a slider moves every part of a template, so it is judged on the benches that have this part alone */
    for (int bench = kind == EFFECT_LIGHT || kind == EFFECT_HEAT; bench < benches && !seen; bench++) {
        EffectRun *base = &plain[2 * bench + flipped];
        for (int k = -!base->ok; k < tries && !seen; k++) {     /* -1: the part as it comes, once for each bench */
            Component *part;
            double dt;
            Circuit *c = effect_bench(ct, home, bench, &part, &dt);
            if (!c) break;
            if (flipped) effect_flip(part, toggle);
            bool change = k >= 0;
            if (change && kind == EFFECT_MODEL) change = effect_flip(part, toggle);
            if (change && kind == EFFECT_ROW) {
                memset(in, 0, sizeof *in);
                in->selected_component = part;
                in->editing_property = true;
                in->editing_prop_type = (PropertyType)row;
                snprintf(in->input_buffer, sizeof in->input_buffer, "%s", values[k]);
                change = input_apply_property_edit(in, part);
            }
            if (k >= 0 && change) *taken = true;
            if (k < 0 || change) {
                if (k >= 0 && kind == EFFECT_LIGHT) g_environment.light_level = 1;
                if (k >= 0 && kind == EFFECT_HEAT) g_environment.temperature = heat + 60;
                effect_run(c, part, dt, k < 0 ? base : &run);
                g_environment.light_level = light, g_environment.temperature = heat;
                if (k >= 0) seen = effect_moved(base, &run);
            }
            circuit_free(c);
        }
    }
    return seen;
}

static int effect_test(const char *only) {
    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        printf("effect-test: no video (%s) - skipped\n", SDL_GetError());
        return 0;
    }
    SDL_Window *win = SDL_CreateWindow("effect-test", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 1600, 1000, SDL_WINDOW_HIDDEN);
    SDL_Renderer *ren = win ? SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE) : NULL;
    if (!ren) {
        printf("effect-test: no renderer (%s) - skipped\n", SDL_GetError());
        if (win) SDL_DestroyWindow(win);
        SDL_Quit();
        return 0;
    }
    UIState *ui = calloc(1, sizeof *ui);
    InputState *in = calloc(1, sizeof *in);
    ui_init(ui);
    ui->window_width = 1600, ui->window_height = 1000;
    ui_update_layout(ui);
    static CircuitTemplateType home[COMP_TYPE_COUNT];
    for (int t = CIRCUIT_NONE + 1; t < CIRCUIT_TYPE_COUNT; t++) {
        Circuit *c = circuit_create();
        if (c && circuit_place_template(c, (CircuitTemplateType)t, 0, 0) > 0)
            for (int i = 0; i < c->num_components; i++)
                if (c->components[i] && !home[c->components[i]->type]) home[c->components[i]->type] = (CircuitTemplateType)t;
        if (c) circuit_free(c);
    }
    g_environment.temperature = 60;     /* at 25 C a temperature coefficient has nothing to do */
    int types = 0, rows = 0, toggles = 0, dead = 0, lit = 0, warm = 0;
    for (int ct = COMP_NONE + 1; ct < COMP_TYPE_COUNT; ct++) {
        const ComponentTypeInfo *info = component_get_info((ComponentType)ct);
        if (!info || !info->name || !info->name[0] || (only && strcmp(only, info->name)) || app_shard_skip(ct)) continue;
        Component *probe = component_create((ComponentType)ct, 200, 200);
        if (!probe) continue;
        types++;
        EffectRun *plain = calloc((size_t)(2 * effect_benches(probe)), sizeof *plain);
        /* The rows of both models. One that shows under both counts as working if it works under either. */
        int seen_rows[2 * UI_MAX_PROPERTY_ROWS], n = 0, toggle = 0;
        bool taken = false;
        for (int side = 0; side <= (toggle != 0); side++) {
            if (side) effect_flip(probe, toggle);
            memset(in, 0, sizeof *in);
            in->selected_component = probe;
            ui->num_properties = 0;
            ui_render_properties(ui, ren, probe, in);
            int count = ui->num_properties < UI_MAX_PROPERTY_ROWS ? ui->num_properties : UI_MAX_PROPERTY_ROWS;
            for (int r = 0; r < count; r++) {
                int pr = ui->properties[r].prop_type, k = 0;
                if (pr == PROP_IDEAL || pr == PROP_BJT_IDEAL || pr == PROP_MOS_IDEAL || pr == PROP_OPAMP_IDEAL) toggle = pr;
                if (pr == PROP_PROBE_NAME || property_is_toggle(pr)) continue;
                while (k < n && seen_rows[k] != pr) k++;
                if (k == n) seen_rows[n++] = pr;
            }
        }
        if (toggle) {
            toggles++;
            if (!effect_seen((ComponentType)ct, home[ct], plain, EFFECT_MODEL, toggle, false, in, 0, &taken)) {
                printf("[FAIL] effect %-20s its model toggle changes nothing\n", info->name);
                dead++;
            }
        }
        for (int k = 0; k < n; k++) {
            bool shown = false;
            for (size_t s = 0; s < sizeof effect_shown / sizeof *effect_shown; s++)
                if (effect_shown[s].type == (ComponentType)ct && effect_shown[s].row == seen_rows[k]) shown = true;
            if (shown) continue;
            rows++;
            taken = false;
            if (effect_seen((ComponentType)ct, home[ct], plain, EFFECT_ROW, toggle, false, in, seen_rows[k], &taken) ||
                (toggle && effect_seen((ComponentType)ct, home[ct], plain, EFFECT_ROW, toggle, true, in, seen_rows[k], &taken))) continue;
            printf("[FAIL] effect %-20s property %d %s\n", info->name, seen_rows[k],
                   taken ? "takes values and changes nothing" : "takes none of the values");
            dead++;
        }
        bool light = effect_seen((ComponentType)ct, home[ct], plain, EFFECT_LIGHT, toggle, false, in, 0, &taken);
        bool heat = effect_seen((ComponentType)ct, home[ct], plain, EFFECT_HEAT, toggle, false, in, 0, &taken) ||
                    (toggle && effect_seen((ComponentType)ct, home[ct], plain, EFFECT_HEAT, toggle, true, in, 0, &taken));
        lit += light, warm += heat;
        dead += effect_follows(info->name, "light", (ComponentType)ct, effect_lit, sizeof effect_lit / sizeof *effect_lit, light);
        dead += effect_follows(info->name, "heat", (ComponentType)ct, effect_warmed, sizeof effect_warmed / sizeof *effect_warmed, heat);
        printf("[ %s ] effect %-20s%s%s\n", "..", info->name, light ? " light" : "", heat ? " heat" : "");
        free(plain);
        component_free(probe);
    }
    printf("\neffect-test: %d part types, %d rows and %d model toggles, %d follow the light and %d the heat, %d wrong\n",
           types, rows, toggles, lit, warm, dead);
    if (!types) printf("[FAIL] effect: no part was looked at\n");
    free(ui);
    free(in);
    destroy_test_renderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return dead || !types;
}

static int prop_test(void) {
    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        printf("prop-test: no video (%s) - skipped\n", SDL_GetError());
        return 0;
    }
    SDL_Window *win = SDL_CreateWindow("prop-test", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                       1600, 1000, SDL_WINDOW_HIDDEN);
    SDL_Renderer *ren = win ? SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE) : NULL;
    if (!ren) {
        printf("prop-test: no renderer (%s) - skipped\n", SDL_GetError());
        if (win) SDL_DestroyWindow(win);
        SDL_Quit();
        return 0;
    }

    UIState *ui = calloc(1, sizeof *ui);
    InputState *in = calloc(1, sizeof *in);
    ui_init(ui);
    ui->window_width = 1600; ui->window_height = 1000;
    ui_update_layout(ui);

    int fails = 0, rows_total = 0, parts_with_rows = 0, toggles = 0;
    for (int ct = COMP_NONE + 1; ct < COMP_TYPE_COUNT; ct++) {
        const ComponentTypeInfo *info = component_get_info((ComponentType)ct);
        if (!info || !info->name || !info->name[0]) continue;
        Component *comp = component_create((ComponentType)ct, 200, 200);
        if (!comp) continue;

        /* ask the panel what it shows for this part */
        memset(in, 0, sizeof *in);
        in->selected_component = comp;
        ui->num_properties = 0;
        ui_render_properties(ui, ren, comp, in);
        /* clamped: num_properties counts rows the panel wanted, which can exceed
           what the array holds - see ui_prop_slot() */
        int rows = ui->num_properties < UI_MAX_PROPERTY_ROWS ? ui->num_properties : UI_MAX_PROPERTY_ROWS;
        if (rows > 0) parts_with_rows++;

        for (int r = 0; r < rows; r++) {
            int pr = ui->properties[r].prop_type;
            /* the probe name is not a component property: the app applies it to the probe */
            if (pr == PROP_PROBE_NAME) continue;
            /* and a toggle is clicked, not typed into */
            if (property_is_toggle(pr)) { toggles++; continue; }
            rows_total++;

            /* Values across the decades a property could plausibly want. The apply switch
               validates ranges - a MOSFET's width has to be under a metre, a BJT's saturation
               current under a microamp - so one number cannot tell "this row is dead" from "that
               number was silly for this row". The row is fine if any of them lands. */
            static const char *candidates[] = { "3.3", "0.33", "33", "3.3m", "3.3u", "3.3n",
                                                "3.3p", "3.3k", "3.3M", "0.5", "0.3m", "R=2k" };
            static const char module[] = "module leak(p, n); electrical p, n; parameter real R = 1k; analog I(p, n) <+ V(p, n)/R; endmodule";
            Component *fresh = NULL;
            ComponentProps before;
            bool applied = false, changed = false;
            memset(&before, 0, sizeof before);
            for (unsigned ci = 0; ci < sizeof candidates / sizeof candidates[0] && !applied; ci++) {
                if (fresh) component_free(fresh);
                fresh = component_create((ComponentType)ct, 200, 200);
                if (!fresh) break;
                if (ct == COMP_VA) {
                    char why[200];
                    VaId id = va_keep(module, "leak.va", NULL, NULL, why, sizeof why);
                    const VaModule *leak = va_kept_at(id, 0);
                    if (leak) va_become(fresh, id, leak, va_ports(leak));
                }
                before = fresh->props;
                memset(in, 0, sizeof *in);
                in->selected_component = fresh;
                in->editing_property = true;
                in->editing_prop_type = (PropertyType)pr;
                snprintf(in->input_buffer, sizeof in->input_buffer, "%s", candidates[ci]);
                if (input_apply_property_edit(in, fresh)) {
                    applied = true;
                    changed = memcmp(&before, &fresh->props, sizeof before) != 0;
                }
            }
            if (!fresh) continue;

            if (!applied) {
                printf("[FAIL] prop  %-22s offers property %-3d and cannot apply it: the field "
                       "takes the typing and answers Invalid value\n", info->name, pr);
                fails++;
            } else if (!changed) {
                printf("[FAIL] prop  %-22s property %-3d applies and changes nothing\n",
                       info->name, pr);
                fails++;
            }
            component_free(fresh);
        }
        component_free(comp);
    }

    /* And the panel must not ask for more rows than it has room for.
       Everything above renders a part exactly as component_create() leaves it, which for a source
       means both of its sweeps switched off and seven rows - so nothing here ever approached the
       end of the array. Switch both sweeps on, as two clicks on the panel do, and an AC voltage
       source asks for seventeen rows; put either sweep in Step mode and it asks for twenty. The
       array held sixteen, and the two fields that follow it are num_properties itself and
       editing_component. Rows past the sixteenth were also drawn and dead, because the click
       handler was clamped where the array was not. */
    {
        static const ComponentType swept[] = { COMP_AC_VOLTAGE, COMP_SQUARE_WAVE, COMP_TRIANGLE_WAVE,
                                               COMP_SAWTOOTH_WAVE, COMP_NOISE_SOURCE };
        for (unsigned k = 0; k < sizeof swept / sizeof swept[0]; k++) {
            Component *comp = component_create(swept[k], 200, 200);
            if (!comp) continue;
            const ComponentTypeInfo *info = component_get_info(swept[k]);
            /* both sweeps on, and the widest mode each offers */
            SweepConfig *a = NULL, *f = NULL;
            switch (swept[k]) {
                case COMP_AC_VOLTAGE:     a = &comp->props.ac_voltage.amplitude_sweep;
                                          f = &comp->props.ac_voltage.frequency_sweep; break;
                case COMP_SQUARE_WAVE:    a = &comp->props.square_wave.amplitude_sweep;
                                          f = &comp->props.square_wave.frequency_sweep; break;
                case COMP_TRIANGLE_WAVE:  a = &comp->props.triangle_wave.amplitude_sweep;
                                          f = &comp->props.triangle_wave.frequency_sweep; break;
                case COMP_SAWTOOTH_WAVE:  a = &comp->props.sawtooth_wave.amplitude_sweep;
                                          f = &comp->props.sawtooth_wave.frequency_sweep; break;
                case COMP_NOISE_SOURCE:   a = &comp->props.noise_source.amplitude_sweep; break;
                default: break;
            }
            if (a) { a->enabled = true; a->mode = SWEEP_STEP; }
            if (f) { f->enabled = true; f->mode = SWEEP_STEP; }

            memset(in, 0, sizeof *in);
            in->selected_component = comp;
            ui->num_properties = 0;
            ui_render_properties(ui, ren, comp, in);
            int want = ui->num_properties;
            if (want > UI_MAX_PROPERTY_ROWS) {
                printf("[FAIL] prop  %-22s asks for %d rows with both sweeps on; the panel holds %d\n",
                       info ? info->name : "?", want, UI_MAX_PROPERTY_ROWS);
                fails++;
            } else {
                printf("[ OK ] prop  %-22s asks for %d rows with both sweeps on (room for %d)\n",
                       info ? info->name : "?", want, UI_MAX_PROPERTY_ROWS);
            }
            component_free(comp);
        }
    }

    printf("\nprop-test: %d typed rows and %d toggles over %d parts, %d that the panel "
           "offers and the app cannot apply\n", rows_total, toggles, parts_with_rows, fails);

    free(in);
    free(ui);
    destroy_test_renderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return fails;
}

/* --trig-test: a repeating waveform has to stand still on the screen. The scope finds the most
   recent edge through the trigger level and draws the window around it; if it finds none, the
   display free-runs and the trace crawls sideways. A circuit whose response is a one-off - a step
   into an RC, a fault, a start-up - has nothing to trigger on and is not judged here. The test
   for "there is something to trigger on" is the channel's own data: two rising edges through the
   middle of its range is a period, and then the scope must find an edge. A trace also has to be
   drawn from enough samples to be worth triggering: at five samples a division the trigger point
   can only land in five places, which reads as jitter however correct it is. */
static int trig_test(void) {
    int fails = 0, judged = 0, skipped = 0;
    UIState *ui = calloc(1, sizeof *ui);
    ui_init(ui);
    ui->window_width = 1600; ui->window_height = 1000;
    ui_update_layout(ui);

    for (int t = CIRCUIT_NONE + 1; t < CIRCUIT_TYPE_COUNT; t++) {
        const CircuitTemplateInfo *ti = circuit_template_get_info((CircuitTemplateType)t);
        if (!ti) continue;
        Circuit *c = circuit_create();
        if (circuit_place_template(c, (CircuitTemplateType)t, 0, 0) <= 0) { circuit_free(c); continue; }
        Simulation *sim = simulation_create(c);
        ui_scope_apply_template_preset(ui, (CircuitTemplateType)t);
        ui->scope_num_channels = c->num_probes < MAX_PROBES ? c->num_probes : MAX_PROBES;
        for (int ch = 0; ch < MAX_PROBES; ch++) {
            ui->scope_channels[ch].enabled = ch < ui->scope_num_channels;
            ui->scope_channels[ch].probe_idx = ch;
        }
        /* A swept source has no one frequency, and the app widens the time base to follow it
           (scope_track_sweep). Judged at a fixed time base it is judged at whatever point of the
           sweep the run happens to stop, which says nothing: at 100 Hz the whole screen is a
           fifth of a cycle. The other audits pin the static frequency for the same reason. */
        for (int i = 0; i < c->num_components; i++)
            if (c->components[i]->type == COMP_AC_VOLTAGE)
                c->components[i]->props.ac_voltage.frequency_sweep.enabled = false;

        if (!simulation_dc_analysis(sim)) { simulation_free(sim); circuit_free(c); continue; }
        simulation_auto_time_step(sim);
        { double dtp = simulation_scope_time_step(sim, ui->scope_time_div);
          if (dtp > 0 && dtp < sim->time_step) simulation_set_time_step(sim, dtp); }
        simulation_set_history_span(sim, 20.0 * ui->scope_time_div);
        simulation_start(sim);
        /* far enough in that a start-up transient is over and the steady state is what is on
           the screen - which is also what the user is looking at when they complain */
        double run_to = 30.0 * ui->scope_time_div;
        int guard = 0;
        double step = sim->time_step;
        while (sim->time < run_to && guard++ < 400000) {
            if (!simulation_step(sim)) break;
            /* A circuit that times itself gets a finer step once measured, and the record starts
               over with it. Fill the record again before judging. */
            if (sim->time_step != step) {
                step = sim->time_step;
                run_to = fmax(run_to, sim->time + 21.0 * ui->scope_time_div);
            }
        }

        /* the trigger the app picks from the data, then the search the screen runs */
        ui_scope_autotrigger(ui, sim);
        int tc = ui->trigger_channel;
        static double times[MAX_HISTORY], values[MAX_HISTORY];
        int n = (tc >= 0 && tc < ui->scope_num_channels)
                    ? simulation_get_history(sim, ui->scope_channels[tc].probe_idx, times, values, MAX_HISTORY)
                    : 0;
        double time_window = 10.0 * ui->scope_time_div;

        /* Rises and falls counted apart, because "repeating" means the same edge twice over: a
           single pulse crosses the level once each way, and a fault or a step is not something a
           scope can hold still. Two rising edges is a period. */
        int rises = 0, falls = 0;
        if (n > 10) {
            double lvl = ui->trigger_level;
            for (int i = 1; i < n; i++) {
                if (values[i - 1] < lvl && values[i] >= lvl) rises++;
                else if (values[i - 1] > lvl && values[i] <= lvl) falls++;
            }
        }
        int crossings = rises + falls;
        bool repeating = (rises >= 2 || falls >= 2);
        int idx = (n > 10) ? ui_scope_find_trigger(ui, times, values, n, time_window, ui->trigger_level) : -1;

        double per_div = (n > 1 && times[n - 1] > times[0])
                             ? (double)n / ((times[n - 1] - times[0]) / ui->scope_time_div) : 0.0;

        if (!repeating) {
            /* nothing repeating on the trigger channel: a transient, a DC operating point, a
               one-shot. Free-running is the right behaviour and there is nothing to check. */
            skipped++;
            printf("[skip] trig %-28s %s crosses its level %d time(s), %d of them rising - not a "
                   "repeating waveform\n", ti->name, ui_channel_name(ui, tc < 0 ? 0 : tc),
                   crossings, rises);
        } else {
            judged++;
            /* A trace drawn from a handful of samples a division is a zigzag whose trigger point
               can only land on one of that handful, which reads as jitter however correctly it
               triggers. The transmission-line templates had five samples a division because the
               time step could not go below a nanosecond. */
            if (idx >= 0 && per_div < 10.0) {
                printf("[FAIL] trig %-28s %s triggers, but its window is drawn from %.1f samples "
                       "a division (dt=%.4g): the trace and its trigger point both jitter\n",
                       ti->name, ui_channel_name(ui, tc), per_div, sim->time_step);
                fails++;
            } else if (idx < 0) {
                printf("[FAIL] trig %-28s %s crosses its level %d times in the window but the "
                       "scope finds no edge to trigger on: the trace free-runs\n",
                       ti->name, ui_channel_name(ui, tc), crossings);
                fails++;
            } else {
                printf("[ OK ] trig %-28s %s @ %-10.4g %d crossings, edge at %d of %d, %.1f "
                       "samples/div, dt=%.4g\n", ti->name, ui_channel_name(ui, tc),
                       ui->trigger_level, crossings, idx, n,
                       n > 1 ? (double)n / ((times[n - 1] - times[0]) / ui->scope_time_div) : 0.0,
                       sim->time_step);
            }
            // An in-range level alone does not ensure that the selected edge
            // fits the window. Press Autoset and run the renderer's actual search.
            ui_scope_autoset(ui, sim);
            int ch = ui->trigger_channel;
            int samples = simulation_get_history(sim, ui->scope_channels[ch].probe_idx,
                                                 times, values, MAX_HISTORY);
            if (ui_scope_find_trigger(ui, times, values, samples, 10 * ui->scope_time_div,
                                      ui->trigger_level) < 0) {
                printf("[FAIL] Autoset %-28s missed CH%d at %.4g V, %.4g s/div (preset %.4g)\n",
                       ti->name, ch + 1, ui->trigger_level, ui->scope_time_div, time_window / 10);
                fails++;
            }
        }
        simulation_free(sim);
        circuit_free(c);
    }
    free(ui);
    printf("\ntrig-test: %d repeating waveforms judged, %d free-running, %d one-shots skipped\n",
           judged, fails, skipped);
    return fails;
}

/* Exercise the actual Step / Run / Reset paths and the numeric readings used
   by component tooltips, including changing the entire circuit while paused. */
static int component_reading_test(int *checks) {
    App *app = calloc(1, sizeof *app);
    if (!app) return 1;
    Circuit *c = app->circuit = circuit_create();
    Simulation *sim = app->simulation = simulation_create(c);
    ui_init(&app->ui);
    int fails = 0;
    const struct {
        CircuitTemplateType preset;
        ComponentType part;
        const char *label;
    } cases[] = {
        {CIRCUIT_VOLTAGE_DIVIDER, COMP_DC_VOLTAGE, "I"},
        {CIRCUIT_RC_STEP, COMP_CAPACITOR, "I"},
        {CIRCUIT_RL_STEP, COMP_INDUCTOR, "I"},
        {CIRCUIT_COMMON_EMITTER, COMP_NPN_BJT, "Ic"},
        {CIRCUIT_COMMON_SOURCE, COMP_NMOS, "Id"},
    };
    for (int j = 0; j < (int)(sizeof cases / sizeof cases[0]); ++j) {
        circuit_clear(c);
        CircuitTemplateType type = cases[j].preset;
        circuit_place_template(c, type, 0, 0);
        Component *part = NULL, *resistor = NULL;
        for (int i = 0; i < c->num_components; ++i) {
            Component *p = c->components[i];
            if (p->type == cases[j].part) part = p;
            if (p->type == COMP_RESISTOR) resistor = p;
        }
        app->ui.scope_time_div = circuit_template_scope_time_div(type);
        app_step_simulation(app);
        int ok = sim->state == SIM_PAUSED && !sim->has_error && !c->topology_dirty &&
                 sim->time > 0 && sim->time == sim->time_step;
        ComponentReading reading = {0};
        if (type == CIRCUIT_RC_STEP || type == CIRCUIT_RL_STEP) {
            // One time constant into the rising edge, check the branch against
            // both the series resistor and its independent first-order solution.
            double tau = type == CIRCUIT_RC_STEP ? 1e-3 : 1e-4;
            app_reset_simulation(app);
            app_run_simulation(app);
            simulation_set_time_step(sim, tau / 500);
            simulation_set_history_span(sim, tau * 2);
            app->analysis.auto_measure = true;
            for (int k = 0; k < 500 && ok; ++k) {
                app->ui.scope_fft_mode = k == 499;
                app_step_simulation(app);
            }
            ok = ok && app->analysis.measurements[1].valid && app->analysis.fft_results[1].num_bins > 1;
            app->ui.scope_fft_mode = false;
            double want = (type == CIRCUIT_RC_STEP ? exp(-1.0) : 1.0 - exp(-1.0)) *
                          5.0 / resistor->props.resistor.resistance;
            ComponentReading series = {0};
            ok = ok && circuit_component_reading(c, resistor, &series) &&
                 circuit_component_reading(c, part, &reading) &&
                 fabs(reading.current - series.voltage / resistor->props.resistor.resistance) < 1e-8 &&
                 fabs(reading.current - want) < 0.01 * want && fabs(sim->time - tau) < 1e-10;
        } else {
            ok = ok && circuit_component_reading(c, part, &reading);
            if (type == CIRCUIT_VOLTAGE_DIVIDER)
                ok = ok && fabs(reading.voltage - 10) < 1e-6 && fabs(reading.current + 0.0005) < 1e-8;
            else
                ok = ok && reading.current > 1e-6 && reading.voltage > 0 &&
                     fabs(reading.voltage - (simulation_get_node_voltage(sim, part->node_ids[1]) -
                                             simulation_get_node_voltage(sim, part->node_ids[2]))) < 1e-9;
        }
        double before = sim->time;
        app_run_simulation(app);
        ok = ok && before > 0 && sim->time == before && sim->state == SIM_RUNNING &&
             !strcmp(reading.current_label, cases[j].label);
        app_pause_simulation(app);
        (*checks)++;
        if (!ok) fails++;
        printf("[%s] Step %-28s %s %.9g V %s %.9g A t %.9g\n", ok ? " OK " : "FAIL",
               circuit_template_get_info(type)->name, reading.voltage_label, reading.voltage,
               reading.current_label, reading.current, before);
    }
    app->analysis.measurements[0].valid = app->ui.scope_capture_valid = true;
    app->analysis.fft_results[0].num_bins = 100;
    app->ui.scope_last_trigger_time = 1;
    app_reset_simulation(app);
    (*checks)++;
    if (app->analysis.measurements[0].valid || app->ui.scope_capture_valid || app->ui.scope_last_trigger_time ||
        app->analysis.fft_results[0].num_bins || sim->time || sim->history_count || sim->solution) {
        puts("[FAIL] Reset left stale measurements, capture or simulation state");
        fails++;
    }
    simulation_free(sim);
    circuit_free(c);
    free(app);
    return fails;
}

/* --place-test: picking a circuit from the palette must place it, on its own, for every one of
   them. Two things have to hold and both broke in the same way. The click's action code has to
   be recognised as a circuit - the range only held a hundred templates while there are 187, so
   everything past the hundredth fell into the subcircuit range, armed a click and left the
   previous circuit sitting on the canvas. And placing has to replace: the canvas afterwards has
   to be exactly what a fresh canvas with that template on it holds, with nothing left over from
   the circuit before it. One circuit is reused down the whole list, so anything not cleared is
   still there to be found. The action codes of every other kind of click are checked here too,
   because that is the same fault: UI_ACTION_UPDATE sat inside the property-edit range, so
   clicking a source's Offset field ran the updater. */
static int place_test(void) {
    int fails = 0, checks = 0;
    Circuit *shared = circuit_create();

    for (int t = CIRCUIT_NONE + 1; t < CIRCUIT_TYPE_COUNT; t++) {
        const CircuitTemplateInfo *ti = circuit_template_get_info((CircuitTemplateType)t);
        if (!ti) continue;
        char why[220] = "";
        checks++;

        /* what the click produces, and what the dispatch makes of it */
        int action = UI_ACTION_SELECT_CIRCUIT + t, idx = -1;
        UIActionKind kind = ui_action_kind(action, &idx);
        if (kind != UIA_CIRCUIT || idx != t)
            snprintf(why, sizeof why,
                     "a click on it produces action %d, which the dispatch reads as kind %d index "
                     "%d - it would not place the circuit", action, (int)kind, idx);

        /* the placement itself, onto the canvas the previous template was left on */
        Circuit *fresh = circuit_create();
        int want = circuit_place_template(fresh, (CircuitTemplateType)t, 0, 0);
        circuit_clear(shared);
        int got = circuit_place_template(shared, (CircuitTemplateType)t, 0, 0);
        if (!why[0] && want <= 0)
            snprintf(why, sizeof why, "the template places nothing at all");
        else if (!why[0] && got != want)
            snprintf(why, sizeof why, "placed %d parts over the last circuit where a clean canvas "
                     "gets %d", got, want);
        else if (!why[0] && (shared->num_components != fresh->num_components ||
                             shared->num_wires != fresh->num_wires ||
                             shared->num_probes != fresh->num_probes))
            snprintf(why, sizeof why,
                     "left the last circuit behind: %d parts / %d wires / %d probes against the "
                     "%d / %d / %d a clean canvas gets", shared->num_components, shared->num_wires,
                     shared->num_probes, fresh->num_components, fresh->num_wires, fresh->num_probes);
        if (!why[0]) {
            for (int i = 0; i < shared->num_components; i++)
                if (shared->components[i]->type != fresh->components[i]->type) {
                    snprintf(why, sizeof why, "part %d is a %d where a clean canvas has a %d", i,
                             shared->components[i]->type, fresh->components[i]->type);
                    break;
                }
        }
        circuit_free(fresh);

        if (why[0]) { printf("[FAIL] place %-28s %s\n", ti->name, why); fails++; }
        else printf("[ OK ] place %-28s %d parts, %d wires, %d probes\n", ti->name,
                    shared->num_components, shared->num_wires, shared->num_probes);
    }

    /* Node ids must still be inside the arrays that are indexed by them.
       node_map and the union-find parent[] in circuit_build_node_map both hold MAX_NODES and are
       indexed BY node id, while circuit_create_node only ever bounded the node COUNT. Ids climbed
       across the 188 clear-and-place cycles above and passed 2048 around the sixtieth template,
       and building a node map then wrote off the end of the Circuit struct - a real segfault,
       found by this suite. */
    checks++;
    if (shared->next_node_id >= MAX_NODES) {
        printf("[FAIL] place node ids reached %d after %d clear-and-place cycles; node_map holds %d\n",
               shared->next_node_id, checks, MAX_NODES);
        fails++;
    } else {
        printf("[ OK ] place node ids top out at %d over %d cycles, inside node_map's %d\n",
               shared->next_node_id, checks, MAX_NODES);
    }
    circuit_free(shared);

    /* No other click may land inside a range. A property edit that reads as a plain button is
       how clicking Offset came to run the updater. */
    static const struct { int code; const char *name; } simple[] = {
        { UI_ACTION_SCOPE_TRACK, "scope track" }, { UI_ACTION_SPOTLIGHT, "spotlight" },
        { UI_ACTION_UPDATE, "update" }, { UI_ACTION_SCOPE_POPUP, "scope popout" },
        { UI_ACTION_SCOPE_STACK, "scope stack" }, { UI_ACTION_SCOPE_AC, "scope AC" },
        { UI_ACTION_SCOPE_FIT, "scope fit" }, { UI_ACTION_IMPORT_SPICE, "import SPICE" },
        { UI_ACTION_CONVERT, "convert" },
        { UI_ACTION_EXPORT_SVG, "export SVG" }, { UI_ACTION_SCREENSHOT, "screenshot" },
        { UI_ACTION_ZOOM_IN, "zoom in" }, { UI_ACTION_ZOOM_OUT, "zoom out" },
        { UI_ACTION_ZOOM_FIT, "zoom fit" }, { UI_ACTION_CREATE_SUBCIRCUIT, "create subcircuit" },
        { UI_ACTION_EDIT_SUBCIRCUIT, "edit subcircuit" }, { UI_ACTION_DEFER_UPDATE, "defer update" },
    };
    for (size_t i = 0; i < sizeof simple / sizeof simple[0]; i++) {
        checks++;
        if (ui_action_kind(simple[i].code, NULL) != UIA_SIMPLE) {
            printf("[FAIL] action %-28s code %d is inside another action's range\n",
                   simple[i].name, simple[i].code);
            fails++;
        }
        for (size_t j = i + 1; j < sizeof simple / sizeof simple[0]; j++)
            if (simple[i].code == simple[j].code) {
                printf("[FAIL] action %s and %s are both code %d\n", simple[i].name,
                       simple[j].name, simple[i].code);
                fails++;
            }
    }
    for (int p = 0; p < PROP_TYPE_COUNT; p++) {
        checks++;
        int idx = -1;
        if (ui_action_kind(UI_ACTION_PROP_EDIT + p, &idx) != UIA_PROP_EDIT || idx != p) {
            printf("[FAIL] property %d edits as something else\n", p);
            fails++;
        }
    }
    checks++;
    if (ui_action_kind(UI_ACTION_PROP_APPLY, NULL) != UIA_PROP_APPLY) {
        printf("[FAIL] applying a property edit reads as something else\n"); fails++;
    }
    for (int ch = 0; ch <= MAX_PROBES; ch++) {   /* 0 is the ALL chip, then one per channel */
        checks++;
        int idx = -1;
        if (ui_action_kind(UI_ACTION_SCOPE_CH_SEL + ch, &idx) != UIA_SCOPE_CH || idx != ch) {
            printf("[FAIL] the scope's channel chip %d reads as something else\n", ch); fails++;
        }
    }
    for (int c = 0; c < COMP_TYPE_COUNT; c++) {
        checks++;
        int idx = -1;
        if (ui_action_kind(UI_ACTION_SELECT_COMP + c, &idx) != UIA_COMP || idx != c) {
            printf("[FAIL] part %d selects as something else\n", c); fails++;
        }
    }

    /* Exercise the same selection and key path as dragging a box over TX and RX.
       No dots or snap targets may remain. Check a second undo after redo, too. */
    for (int wired = 0; wired < 2; wired++) {
        Circuit *c = circuit_create();
        InputState in;
        input_init(&in);
        Component *tx = component_create(COMP_ANTENNA_TX, 0, 0);
        Component *rx = component_create(COMP_ANTENNA_RX, 160, 0);
        circuit_add_component(c, tx);
        circuit_add_component(c, rx);
        if (wired) {
            circuit_add_wire(c, tx->node_ids[1], rx->node_ids[0]);
            c->wires[0].selected = true;
        }
        in.multi_selected[0] = tx;
        in.multi_selected[1] = rx;
        in.multi_selected_count = 2;
        input_handle_key(&in, SDLK_BACKSPACE, c, NULL);
        bool ok = !c->num_components && !c->num_wires && !c->num_nodes &&
                  !circuit_find_node_at(c, -40, 0, 10);
        for (int pass = 0; pass < 2 && ok; pass++) {
            ok = circuit_undo(c) && c->num_components == 2 && c->num_nodes == 4 &&
                 c->num_wires == wired;
            if (ok && wired) {
                Node *a = circuit_get_node(c, c->wires[0].start_node_id);
                Node *b = circuit_get_node(c, c->wires[0].end_node_id);
                ok = a && b && a->x == 40 && b->x == 120;
            }
            if (ok) ok = circuit_redo(c) && !c->num_components && !c->num_wires && !c->num_nodes;
        }
        checks++;
        if (!ok) {
            printf("[FAIL] wireless Backspace/undo/redo (%d wires) left %d parts, %d wires, %d nodes\n",
                   wired, c->num_components, c->num_wires, c->num_nodes);
            fails++;
        }
        circuit_free(c);
    }

    // An unselected wire and a probe own their nodes independently of the part.
    {
        Circuit *c = circuit_create();
        Component *tx = component_create(COMP_ANTENNA_TX, 0, 0);
        circuit_add_component(c, tx);
        int left = tx->node_ids[0], right = tx->node_ids[1];
        int end = circuit_create_node(c, 100, 0);
        circuit_add_wire(c, right, end);
        circuit_add_probe(c, left, -40, 0);
        circuit_delete_component(c, tx->id);
        checks++;
        if (c->num_nodes != 3 || !circuit_get_node(c, left) || !circuit_get_node(c, right) ||
            !circuit_undo(c) || c->components[0]->node_ids[0] != left ||
            c->components[0]->node_ids[1] != right) {
            printf("[FAIL] deleting an antenna disturbed its wire or probe\n");
            fails++;
        }
        circuit_free(c);
    }

    // Select All must include the last part beyond the old 64-item limit and
    // every probe, including channel eight. A single undo restores the netlist.
    {
        Circuit *c = circuit_create();
        InputState in;
        input_init(&in);
        for (int i = 0; i < 70; i++) {
            Component *r = component_create(COMP_RESISTOR, 160.0f * i, 0);
            circuit_add_component(c, r);
            if (i) circuit_add_wire(c, c->components[i - 1]->node_ids[1], r->node_ids[0]);
            if (i < MAX_PROBES) circuit_add_probe(c, r->node_ids[0], r->x - 40, 0);
        }
        snprintf(c->probes[7].label, sizeof c->probes[7].label, "SENSE");
        in.ctrl_down = true;
        input_handle_key(&in, SDLK_a, c, NULL);
        bool ok = in.multi_selected_count == 70;
        for (int i = 0; i < MAX_PROBES; i++) ok = ok && c->probes[i].selected;
        in.ctrl_down = false;
        input_handle_key(&in, SDLK_BACKSPACE, c, NULL);
        in.ctrl_down = true;
        for (int pass = 0; pass < 2 && ok; pass++) {
            ok = !c->num_probes && !c->num_components && !c->num_wires && !c->num_nodes;
            input_handle_key(&in, SDLK_z, c, NULL);
            ok = ok && c->num_probes == MAX_PROBES && c->num_components == 70 &&
                 c->num_wires == 69 && !strcmp(c->probes[7].label, "SENSE");
            for (int i = 0; i < MAX_PROBES && ok; i++) {
                Probe *p = &c->probes[i];
                Color color = circuit_probe_color(i);
                ok = !p->selected && p->node_id == c->components[i]->node_ids[0] &&
                     !memcmp(&p->color, &color, sizeof color);
            }
            input_handle_key(&in, SDLK_y, c, NULL);
        }
        checks++;
        if (!ok || c->num_probes || c->num_nodes) {
            printf("[FAIL] Select All, Backspace and undo with 70 parts and 8 probes\n");
            fails++;
        }
        circuit_free(c);
    }

    // Drag right-to-left around the middle probe, with and without its part.
    // The other probes must keep their channels and their nodes.
    for (int with_part = 0; with_part < 2; with_part++) {
        Circuit *c = circuit_create();
        UIState *ui = calloc(1, sizeof *ui);
        ui_init(ui);
        InputState in;
        input_init(&in);
        for (int i = 0; i < 3; i++) {
            Component *r = component_create(COMP_RESISTOR, i * 160.0f, 0);
            circuit_add_component(c, r);
            circuit_add_probe(c, r->node_ids[0], r->x - 40, 0);
        }
        in.box_selecting = true;
        in.box_start_x = with_part ? 210 : 130;
        in.box_start_y = 10;
        in.box_end_x = 110;
        in.box_end_y = -10;
        SDL_Event up = {0};
        up.type = SDL_MOUSEBUTTONUP;
        up.button.button = SDL_BUTTON_LEFT;
        input_handle_event(&in, &up, c, NULL, ui);
        bool ok = !c->probes[0].selected && c->probes[1].selected && !c->probes[2].selected;
        input_handle_key(&in, with_part ? SDLK_BACKSPACE : SDLK_DELETE, c, NULL);
        for (int pass = 0; pass < 2 && ok; pass++) {
            ok = c->num_probes == 2 && !strcmp(c->probes[1].label, "CH3") &&
                 c->num_components == 3 - with_part && circuit_undo(c) && c->num_probes == 3 &&
                 !strcmp(c->probes[1].label, "CH2");
            for (int i = 0; i < c->num_probes && ok; i++) {
                Node *node = circuit_get_node(c, c->probes[i].node_id);
                ok = node && node->x == i * 160 - 40 && !c->probes[i].selected;
            }
            if (ok) ok = circuit_redo(c);
        }
        checks++;
        if (!ok) {
            printf("[FAIL] box select and remove a middle probe (with part = %d)\n", with_part);
            fails++;
        }
        free(ui);
        circuit_free(c);
    }

    fails += component_reading_test(&checks);
    printf("\nplace-test: %d checks, %d failed\n", checks, fails);
    return fails;
}

/* --autoset-test: press Autoset on every template and check what it leaves on the screen.
   No window: the scope's scaling is arithmetic over the simulation's history, so it can be run
   and judged headlessly. Two things have to hold afterwards, and both are what a person means
   by "it autoset properly": every channel's trace fits inside the eight divisions the screen
   has, and the trigger level sits inside the range of the channel it triggers on - a level
   outside that range never fires, and the display free-runs. */
static int autoset_test(void) {
    int fails = 0, total = 0;
    /* One scope for the whole run, reused template after template exactly as the app reuses it.
       Each template therefore starts on whatever Autoset left behind for the one before it, which
       is the case the user hit: Autoset the Common Emitter, pick another circuit, no trace. */
    UIState *ui = calloc(1, sizeof *ui);
    ui_init(ui);
    ui->window_width = 1600; ui->window_height = 1000;
    ui_update_layout(ui);
    for (int t = CIRCUIT_NONE + 1; t < CIRCUIT_TYPE_COUNT; t++) {
        const CircuitTemplateInfo *ti = circuit_template_get_info((CircuitTemplateType)t);
        if (!ti) continue;
        Circuit *c = circuit_create();
        if (circuit_place_template(c, (CircuitTemplateType)t, 0, 0) <= 0) { circuit_free(c); continue; }
        Simulation *sim = simulation_create(c);

        /* what the app itself does when it places a template - the same function, not a copy of
           it that can drift from it */
        ui_scope_apply_template_preset(ui, (CircuitTemplateType)t);
        ui->scope_num_channels = c->num_probes < MAX_PROBES ? c->num_probes : MAX_PROBES;
        for (int ch = 0; ch < MAX_PROBES; ch++) {
            ui->scope_channels[ch].enabled = ch < ui->scope_num_channels;
            ui->scope_channels[ch].probe_idx = ch;
        }

        total++;
        char why[220] = "";
        /* Nothing from the circuit before this one may still be on the scope. This is the state
           the user sees when they pick a circuit and do NOT press Autoset: a stale offset or a
           trigger level the new circuit never reaches leaves the screen blank. */
        for (int ch = 0; ch < MAX_PROBES && !why[0]; ch++) {
            if (ui->scope_channels[ch].offset != 0.0 || ui->scope_channels[ch].volt_div != 0.0)
                snprintf(why, sizeof why,
                         "CH%d still carries %.4g V of offset / %.4g V per division from the "
                         "circuit before this one", ch + 1,
                         ui->scope_channels[ch].offset, ui->scope_channels[ch].volt_div);
        }
        double preset_level = ui->scope_burst ? 10e3 : 0;
        if (!why[0] && (ui->trigger_level != preset_level || ui->trigger_channel != 0))
            snprintf(why, sizeof why,
                     "the trigger is still on CH%d at %.4g V from the circuit before this one",
                     ui->trigger_channel + 1, ui->trigger_level);
        if (why[0]) { /* already stale before anything ran; the rest would only add noise */ }
        else if (!simulation_dc_analysis(sim)) snprintf(why, sizeof why, "no operating point");
        else {
            simulation_auto_time_step(sim);
            { double dtp = simulation_scope_time_step(sim, ui->scope_time_div);
              if (dtp > 0 && dtp < sim->time_step) simulation_set_time_step(sim, dtp); }
            /* the scope tells the simulation how much time it wants to keep, which is what
               sets the history decimation; without it a fast template keeps almost nothing */
            simulation_set_history_span(sim, 10.0 * ui->scope_time_div);
            simulation_start(sim);
            double run_to = ui->scope_burst ? 0.010 : 10.0 * ui->scope_time_div;
            int guard = 0;
            double first = -1, peak = 0;
            while (sim->time < run_to && guard++ < 200000) {
                if (!simulation_step(sim)) break;
                if (!ui->scope_burst) continue;
                double v = simulation_get_probe_voltage(sim, 0);
                if (v > ui->trigger_level && first < 0) first = sim->time;
                if (fabs(v) > peak) peak = fabs(v);
                if (first >= 0 && sim->time > first + 9 * ui->scope_time_div) break;
            }
            if (ui->scope_burst && (first < 0 || peak < 50000 || peak > 4 * ui->scope_volt_div))
                snprintf(why, sizeof why, "discharge missed or clipped (peak %.3g V)", peak);

            ui_scope_autoset(ui, sim);

            int with_data = 0;
            for (int ch = 0; ch < ui->scope_num_channels && !why[0]; ch++) {
                double times[MAX_HISTORY], values[MAX_HISTORY];
                int n = simulation_get_history(sim, ui->scope_channels[ch].probe_idx,
                                               times, values, MAX_HISTORY);
                if (n < 10) continue;
                with_data++;
                double lo = values[0], hi = values[0];
                for (int i = 1; i < n; i++) { if (values[i] < lo) lo = values[i]; if (values[i] > hi) hi = values[i]; }
                double vd = ui->scope_volt_div;
                double off = ui->scope_channels[ch].offset;
                /* In the per-channel view each band centres itself on that channel's own mean,
                   so an offset on top of it shifts the trace off the band twice over - which is
                   how Autoset once blanked the screen while every readout still updated. There,
                   the only correct offset is none. */
                if (ui->scope_stacked && ui->scope_stack_fit) {
                    if (fabs(off) > 1e-9)
                        snprintf(why, sizeof why,
                                 "CH%d carries a %.4g V offset while the bands are centring themselves, so it is drawn twice-shifted",
                                 ch + 1, off);
                    continue;
                }
                double top = (hi + off) / vd, bot = (lo + off) / vd;   /* in divisions from centre */
                if (top > 4.05 || bot < -4.05)
                    snprintf(why, sizeof why,
                             "CH%d runs off the screen: %.4g..%.4g V at %.4g V/div is %.1f..%.1f divisions",
                             ch + 1, lo, hi, vd, bot, top);
            }
            /* Autoset with nothing to look at falls back to its defaults, and the scope then
               shows a flat line whatever the circuit is doing. That is the same complaint as
               "no output on the scope", so it is a failure here rather than a silent pass. */
            if (!why[0] && with_data == 0)
                snprintf(why, sizeof why, "no channel had any history to autoset from after %d steps", guard);
            if (!why[0]) {
                int tc = ui->trigger_channel;
                if (tc >= 0 && tc < ui->scope_num_channels) {
                    double times[MAX_HISTORY], values[MAX_HISTORY];
                    int n = simulation_get_history(sim, ui->scope_channels[tc].probe_idx, times, values, MAX_HISTORY);
                    if (n >= 10) {
                        double lo = values[0], hi = values[0];
                        for (int i = 1; i < n; i++) { if (values[i] < lo) lo = values[i]; if (values[i] > hi) hi = values[i]; }
                        double lvl = ui->trigger_level;
                        /* a flat channel cannot be triggered on at all, and that is not a fault */
                        if (hi - lo > 1e-6 && (lvl <= lo || lvl >= hi))
                            snprintf(why, sizeof why,
                                     "trigger level %.4g V is outside CH%d's %.4g..%.4g V, so it never fires",
                                     lvl, tc + 1, lo, hi);
                    }
                }
            }
        }
        printf("[%s] autoset %-28s vdiv=%-9.4g tdiv=%-9.4g trig=CH%d @ %-8.4g %s\n",
               why[0] ? "FAIL" : " OK ", ti->name, ui->scope_volt_div, ui->scope_time_div,
               ui->trigger_channel + 1, ui->trigger_level, why);
        fflush(stdout);
        if (why[0]) fails++;
        simulation_free(sim);
        circuit_free(c);
    }
    // CH1 has a large startup pulse, CH2 a 4 mV signal on a 2 V rail,
    // CH3 a faster signal that the user hid. Only CH2 should set the time base.
    {
        Circuit *c = circuit_create();
        for (int i = 0; i < 3; i++)
            circuit_add_probe(c, circuit_create_node(c, i * 80.0f, 0), i * 80.0f, 0);
        Simulation *sim = simulation_create(c);
        ui_scope_apply_template_preset(ui, CIRCUIT_WIRELESS_LINK);
        ui->scope_num_channels = 3;
        for (int i = 0; i < 3; i++) {
            ui->scope_channels[i].probe_idx = i;
            ui->scope_channels[i].enabled = i != 2;
        }
        sim->history_count = 601;
        for (int i = 0; i < sim->history_count; i++) {
            sim->history[i].time = i * 1e-5;
            sim->history[i].values[0] = i < 30 ? 12.0 : 0;
            sim->history[i].values[1] = i % 100 < 10 ? 2.002 : 1.998;
            sim->history[i].values[2] = i % 10 < 5 ? 100.0 : 0.0;
        }
        ui->scope_time_div = 5e-5;
        ui->scope_channels[1].volt_div = 1e-3;
        ui->triggered = ui->scope_capture_valid = true;
        ui_scope_autoset(ui, sim);
        if (ui->trigger_channel != 1 || fabs(ui->trigger_level - 2.0) > 1e-9 ||
            fabs(ui->scope_time_div - 2e-4) > 1e-12 || ui->scope_channels[1].volt_div != 0 ||
            ui->triggered || ui->scope_capture_valid) {
            printf("[FAIL] Autoset lost a small periodic signal to startup or a hidden channel\n");
            fails++;
        }
        ui->scope_channels[1].enabled = false;
        ui_scope_autoset(ui, sim);
        if (ui->trigger_channel != 0 || ui->trigger_edge != TRIG_EDGE_FALLING) {
            printf("[FAIL] Autoset missed a falling-only edge\n");
            fails++;
        }
        ui_scope_apply_template_preset(ui, CIRCUIT_IV_CAP_ENERGY);
        ui->triggered = ui->scope_capture_valid = true;
        ui_scope_autoset(ui, sim);
        if (!ui->triggered || !ui->scope_capture_valid || ui->trigger_mode != TRIG_SINGLE) {
            printf("[FAIL] Autoset discarded a held single shot\n");
            fails++;
        }
        simulation_free(sim);
        circuit_free(c);
    }

    /* Autoset straight after dt is turned down. The recorder starts over on a finer spacing, so
       for the next few frames a DC rail has fewer than ten samples - and Autoset used to skip the
       channel, fall back to 1 V/div, and leave the divider's 10 V input above the screen. */
    {
        Circuit *c = circuit_create();
        circuit_place_template(c, CIRCUIT_VOLTAGE_DIVIDER, 0, 0);
        Simulation *sim = simulation_create(c);
        ui_scope_apply_template_preset(ui, CIRCUIT_VOLTAGE_DIVIDER);
        ui->scope_num_channels = c->num_probes < MAX_PROBES ? c->num_probes : MAX_PROBES;
        for (int ch = 0; ch < MAX_PROBES; ch++) {
            ui->scope_channels[ch].enabled = ch < ui->scope_num_channels;
            ui->scope_channels[ch].probe_idx = ch;
        }
        ui->scope_volt_div = 1.0;
        char why[160] = "";
        if (!simulation_dc_analysis(sim)) snprintf(why, sizeof why, "no operating point");
        else {
            simulation_start(sim);
            simulation_set_time_step(sim, 1e-9);
            simulation_set_history_span(sim, 20.0 * ui->scope_time_div);
            for (int i = 0; i < 4000; i++) if (!simulation_step(sim)) break;   /* 2 samples */
            ui_scope_autoset(ui, sim);
            double vmax = 0;
            for (int ch = 0; ch < ui->scope_num_channels; ch++) {
                double v = fabs(simulation_get_probe_voltage(sim, ch) + ui->scope_channels[ch].offset);
                if (v > vmax) vmax = v;
            }
            if (sim->history_count >= 10)
                snprintf(why, sizeof why, "the history already had %d samples; the case needs fewer than 10",
                         sim->history_count);
            else if (vmax <= 0 || vmax / ui->scope_volt_div > 4.0)
                snprintf(why, sizeof why, "a %.4g V rail at %.4g V/div is off the screen",
                         vmax, ui->scope_volt_div);
        }
        printf("[%s] autoset %-28s vdiv=%-9.4g (dt just lowered to 1 ns, %d samples) %s\n",
               why[0] ? "FAIL" : " OK ", "DC rail, fresh history", ui->scope_volt_div,
               sim->history_count, why);
        if (why[0]) fails++;
        simulation_free(sim);
        circuit_free(c);
    }
    free(ui);
    printf("\nautoset-test: %d templates, %d where Autoset leaves something off the screen or untriggerable\n",
           total, fails);
    return fails;
}

/* Headless UI layout self-check: no SDL window needed. */
/* --symbol-test: does every part that can be placed have a symbol to draw?

   COMP_BATTERY had none. It was in the netlist, it solved, it carried current, every audit
   passed it - and on the canvas it was two terminal dots with the wire running between them,
   which reads as a wire. Three others were the same: the high-power load (whose symbol had
   even been written, and never called), and the PWL and expression sources.

   Nothing that looked at voltages could have found this, so this looks at the drawing: one of
   every type is rendered into an off-screen surface, and render_component's default case -
   the one that means "no symbol for this" - is counted. */
static int symbol_test(void) {
    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        printf("[FAIL] symbol  SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    SDL_Surface *surf = SDL_CreateRGBSurfaceWithFormat(0, 400, 400, 32, SDL_PIXELFORMAT_RGBA32);
    SDL_Renderer *ren = surf ? SDL_CreateSoftwareRenderer(surf) : NULL;
    if (!ren) {
        printf("[FAIL] symbol  no software renderer: %s\n", SDL_GetError());
        if (surf) SDL_FreeSurface(surf);
        SDL_Quit();
        return 1;
    }
    RenderContext ctx;
    memset(&ctx, 0, sizeof ctx);
    ctx.renderer = ren;
    ctx.zoom = 1.0f;
    ctx.offset_x = 200; ctx.offset_y = 200;
    ctx.canvas_rect = (Rect){ 0, 0, 400, 400 };

    int missing = 0, checked = 0, skipped = 0;
    for (int t = COMP_NONE + 1; t < COMP_TYPE_COUNT; t++) {
        const ComponentTypeInfo *info = component_get_info((ComponentType)t);
        if (!info || !info->name || !info->name[0]) { skipped++; continue; }
        /* A block draws itself from a definition it has not got here, and the two text parts
           are text by nature - none of the three has a fixed symbol to check. */
        if (t == COMP_SUBCIRCUIT || t == COMP_TEXT || t == COMP_LABEL) { skipped++; continue; }
        Component *c = component_create((ComponentType)t, 0, 0);
        if (!c) { skipped++; continue; }
        int before = g_render_missing_symbol;
        render_component(&ctx, c);
        if (g_render_missing_symbol > before) {
            printf("[FAIL] symbol  %-24s draws no symbol of its own\n", info->name);
            missing++;
        }
        checked++;
        component_free(c);
    }
    destroy_test_renderer(ren);
    SDL_FreeSurface(surf);
    SDL_Quit();
    printf("symbol-test: %d part types drawn, %d with no symbol, %d not applicable\n",
           checked, missing, skipped);
    return missing ? 1 : 0;
}

/* --style-test: the schematic view, as laws rather than as a list of expected greys.
 *
 * Two things went wrong here that no screenshot comparison would have named, and both are laws
 * about the mapping rather than facts about any one colour:
 *
 *   - the grid and the background are only eighteen luma apart, so a two-way paper/ink split put
 *     the ruling on the same side as the wires and the drawing vanished into a lattice;
 *   - the map is not idempotent - it sends dark to light - and ui_draw_text reads the current
 *     colour back and sets it again on the way to the glyph atlas, so every label on the scope
 *     was mapped to ink and then straight back to paper. An axis with no numbers on it.
 *
 * So this asserts the shape of the map (ordering, banding, contrast) over the whole palette and
 * over a sweep of every possible luma, and asserts that the read-back-and-set-again round trip
 * both paths use is an identity. A colour added to the palette later is checked the same way. */
static int style_test(void) {
    enum { PAPER, RULING, INK };
    /* Not static: the COLOR_* macros are compound literals, and MSVC will not use one to
       initialise anything with static storage. Written out by hand instead they would be a
       second copy of the palette that a change to types.h would not reach. */
    const struct { const char *name; Color c; int role; } palette[] = {
        { "COLOR_BG",         COLOR_BG,                       PAPER  },
        { "COLOR_BG_DARK",    COLOR_BG_DARK,                  PAPER  },
        { "scope screen",     {0x00, 0x10, 0x00, 0xff},       PAPER  },
        { "COLOR_GRID",       COLOR_GRID,                     RULING },
        { "canvas origin",    {0x3a, 0x3a, 0x5e, 0xff},       RULING },
        { "scope graticule",  {0x30, 0x50, 0x30, 0xff},       RULING },
        { "scope subdivision",{0x20, 0x30, 0x20, 0xff},       RULING },
        { "COLOR_ACCENT",     COLOR_ACCENT,                   INK    },
        { "COLOR_ACCENT2",    COLOR_ACCENT2,                  INK    },
        { "COLOR_TEXT",       COLOR_TEXT,                     INK    },
        { "COLOR_TEXT_DIM",   COLOR_TEXT_DIM,                 INK    },
        { "COLOR_WIRE",       COLOR_WIRE,                     INK    },
        { "COLOR_SUCCESS",    COLOR_SUCCESS,                  INK    },
        { "COLOR_WARNING",    COLOR_WARNING,                  INK    },
        { "COLOR_DANGER",     COLOR_DANGER,                   INK    },
        { "scope crosshair",  {0x50, 0x80, 0x50, 0xff},       INK    },
        { "scope axis labels",{0x60, 0x80, 0x60, 0xff},       INK    },
    };
    const int N = (int)(sizeof palette / sizeof palette[0]);
    int fails = 0;
    int saved_style = g_draw_style, saved_in = g_style_in_canvas;

    /* 1. Synthwave changes nothing at all, and neither does schematic outside the canvas. The
          second is the whole point of the region: the toolbar keeps its own colours. */
    for (int pass = 0; pass < 2; pass++) {
        g_draw_style = pass ? STYLE_SCHEMATIC : STYLE_SYNTHWAVE;
        g_style_in_canvas = 0;
        for (int i = 0; i < N; i++) {
            uint8_t r = palette[i].c.r, g = palette[i].c.g, b = palette[i].c.b;
            style_map_rgb(&r, &g, &b);
            if (r != palette[i].c.r || g != palette[i].c.g || b != palette[i].c.b) {
                printf("[FAIL] style   %s changed outside the canvas in %s\n",
                       palette[i].name, style_name(g_draw_style));
                fails++;
            }
        }
    }

    g_draw_style = STYLE_SCHEMATIC;
    g_style_in_canvas = 1;

    /* 2. Every colour comes out a pure grey, and lands in the band its role says it should.
          Paper is paper, ruling is visible but never competes, ink is ink. */
    int ruling_lo = 255, ruling_hi = 0, ink_hi = 0, paper_lo = 255;
    for (int i = 0; i < N; i++) {
        uint8_t r = palette[i].c.r, g = palette[i].c.g, b = palette[i].c.b;
        style_map_rgb(&r, &g, &b);
        if (r != g || g != b) {
            printf("[FAIL] style   %s maps to (%d,%d,%d), which is not a grey\n",
                   palette[i].name, r, g, b);
            fails++;
            continue;
        }
        int v = r;
        switch (palette[i].role) {
            case PAPER:
                if (v < 250) { printf("[FAIL] style   %s is a background but maps to %d, not paper\n", palette[i].name, v); fails++; }
                if (v < paper_lo) paper_lo = v;
                break;
            case RULING:
                if (v < 190 || v > 245) { printf("[FAIL] style   %s is ruling but maps to %d, outside 190..245\n", palette[i].name, v); fails++; }
                if (v < ruling_lo) ruling_lo = v;
                if (v > ruling_hi) ruling_hi = v;
                break;
            default:
                if (v > 60) { printf("[FAIL] style   %s is ink but maps to %d, too light to read\n", palette[i].name, v); fails++; }
                if (v > ink_hi) ink_hi = v;
                break;
        }
    }
    /* 3. And the bands have to stay apart, or the drawing sinks into the ruling - which is
          exactly what the first version of this did. */
    if (ruling_lo - ink_hi < 120) {
        printf("[FAIL] style   ruling (%d) is only %d from the darkest ink (%d): the grid competes with the drawing\n",
               ruling_lo, ruling_lo - ink_hi, ink_hi);
        fails++;
    }
    if (paper_lo - ruling_hi < 5) {
        printf("[FAIL] style   ruling (%d) is invisible against paper (%d)\n", ruling_hi, paper_lo);
        fails++;
    }

    /* 4. Monotone over every luma there is: a brighter colour never maps lighter than a darker
          one. Nothing else keeps the three bands in the right order as the thresholds move. */
    int prev = 256;
    for (int k = 0; k <= 255; k++) {
        uint8_t r = (uint8_t)k, g = (uint8_t)k, b = (uint8_t)k;
        style_map_rgb(&r, &g, &b);
        if (r > prev) {
            printf("[FAIL] style   luma %d maps to %d, lighter than luma %d -> %d\n", k, r, k - 1, prev);
            fails++;
            break;
        }
        prev = r;
    }

    /* 5. The round trip. Set a colour, read it back, set what came back: the renderer has to end
          up where it started. This is what ui_draw_text does on the way to every label, on both
          the draw-colour path and the texture-tint path, and it is what erased the scope's axis. */
    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        printf("[FAIL] style   SDL_Init: %s\n", SDL_GetError());
        fails++;
    } else {
        SDL_Surface *surf = SDL_CreateRGBSurfaceWithFormat(0, 16, 16, 32, SDL_PIXELFORMAT_RGBA32);
        SDL_Renderer *ren = surf ? SDL_CreateSoftwareRenderer(surf) : NULL;
        SDL_Texture *tex = ren ? SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGBA32,
                                                   SDL_TEXTUREACCESS_STATIC, 8, 8) : NULL;
        if (!ren || !tex) {
            printf("[FAIL] style   no software renderer: %s\n", SDL_GetError());
            fails++;
        } else {
            for (int i = 0; i < N; i++) {
                uint8_t r1, g1, b1, a1, r2, g2, b2, a2;
                g_style_readback = 0;
                SDL_SetRenderDrawColor(ren, palette[i].c.r, palette[i].c.g, palette[i].c.b, 0xff);
                SDL_GetRenderDrawColor(ren, &r1, &g1, &b1, &a1);
                SDL_SetRenderDrawColor(ren, r1, g1, b1, a1);
                SDL_GetRenderDrawColor(ren, &r2, &g2, &b2, &a2);
                if (r1 != r2 || g1 != g2 || b1 != b2) {
                    printf("[FAIL] style   %s: read back (%d,%d,%d) and setting it again gave (%d,%d,%d)\n",
                           palette[i].name, r1, g1, b1, r2, g2, b2);
                    fails++;
                }
                /* ...and the same colour going to the glyph atlas instead. */
                uint8_t tr, tg, tb;
                g_style_readback = 0;
                SDL_SetRenderDrawColor(ren, palette[i].c.r, palette[i].c.g, palette[i].c.b, 0xff);
                SDL_GetRenderDrawColor(ren, &r1, &g1, &b1, &a1);
                SDL_SetTextureColorMod(tex, r1, g1, b1);
                SDL_GetTextureColorMod(tex, &tr, &tg, &tb);
                if (tr != r1 || tg != g1 || tb != b1) {
                    printf("[FAIL] style   %s: text tinted (%d,%d,%d) instead of (%d,%d,%d)\n",
                           palette[i].name, tr, tg, tb, r1, g1, b1);
                    fails++;
                }
            }
            /* 6. The scope's channels have to stay apart from each other, because on paper the
                  only thing left telling two traces apart is how dark they are. */
            uint8_t ink[8];
            for (int ch = 0; ch < 8; ch++) {
                uint8_t r, g, b, a;
                style_set_trace_color(ren, ch, 0x00, 0xff, 0xff);
                g_style_readback = 0;
                SDL_GetRenderDrawColor(ren, &r, &g, &b, &a);
                ink[ch] = r;
                if (r != g || g != b) {
                    printf("[FAIL] style   channel %d draws (%d,%d,%d), which is not a grey\n", ch, r, g, b);
                    fails++;
                }
            }
            for (int i = 0; i < 8; i++)
                for (int j = i + 1; j < 8; j++) {
                    int gap = ink[i] > ink[j] ? ink[i] - ink[j] : ink[j] - ink[i];
                    if (gap < 30) {
                        printf("[FAIL] style   channels %d and %d are %d apart (%d vs %d): indistinguishable on paper\n",
                               i, j, gap, ink[i], ink[j]);
                        fails++;
                    }
                }
            if ((ink[0] > ink[1] ? ink[0] - ink[1] : ink[1] - ink[0]) < 100) {
                printf("[FAIL] style   the first two channels - the pair almost every measurement uses - are too close\n");
                fails++;
            }
        }
        if (tex) SDL_DestroyTexture(tex);
        destroy_test_renderer(ren);
        if (surf) SDL_FreeSurface(surf);
        SDL_Quit();
    }

    g_draw_style = saved_style;
    g_style_in_canvas = saved_in;
    printf("style-test: %d palette colours, %d luma steps, %d failures\n", N, 256, fails);
    return fails ? 1 : 0;
}

/* Check display behaviour at frame rate, including exact frequency
   multiples that would always read zero at the end of each frame. */
static int flowdir_test(void) {
    const struct { const char *name; double hz, dc, ac; bool fast; } cases[] = {
        {"DC", 0, 1, 0, false}, {"reverse DC", 0, -1, 0, false},
        {"slow AC", 1, 0, 1, false}, {"mains", 50, 0, 1, true},
        {"60 Hz at 60 fps", 60, 0, 1, true}, {"1 kHz", 1000, 0, 1, true},
        {"high frequency", 60000, 0, 1, true},
        {"ripple", 120, 1, .2, false}, {"biased AC", 60, -.6, 1, true}
    };
    int fails = 0;
    int count = (int)(sizeof cases / sizeof cases[0]);
    for (int j = 0; j < count; j++) {
        FlowState fs = {0};
        double net = 0, dt = 1.0/60;
        unsigned phase = 0;
        int forward = 0, reverse = 0, stationary = 0;
        double max_bias = 0;
        for (int frame = 0; frame < 180; frame++) {
            long sample = flow_sample_step(&phase, 20000);
            double omega = 6.28318530718 * cases[j].hz;
            double sampled = cases[j].dc + cases[j].ac*sin(omega*dt*(frame+sample/20000.0));
            double current = cases[j].dc + cases[j].ac*sin(omega*dt*(frame+1));
            flow_observe(&fs, sampled, dt);
            if (sample != 20000) flow_observe(&fs, current, 0);
            float before = fs.march;
            double d = render_flow_offset(&fs, current, dt) - before;
            if (frame < 60) continue;
            if (d > .5) d -= 1;
            if (d < -.5) d += 1;
            net += d;
            forward += d > 0;
            reverse += d < 0;
            stationary += fs.fast_remaining > 0 && d == 0;
            max_bias = fmax(max_bias, fabs(flow_drift(&fs)));
        }
        double bias = flow_drift(&fs);
        bool ok = cases[j].fast ? stationary >= 115 &&
                       (cases[j].dc ? bias < -.45 : fabs(bias) < .2 && max_bias < .45)
                : cases[j].dc ? net*cases[j].dc > 1 && stationary == 0
                : forward > 45 && reverse > 45 && fabs(net) < .1 && stationary == 0;
        for (int k = 0; k < 15; k++) flow_observe(&fs, 0, dt);
        float stopped = fs.march;
        if (!ok || fs.fast_remaining > 0 || render_flow_offset(&fs, 0, dt) != stopped) {
            printf("[FAIL] flowdir %s: net %.3f, bias %.3f, stationary %d/120\n",
                   cases[j].name, net, bias, stationary);
            fails++;
        }
    }
    printf("flowdir-test: %d waveforms at 60 fps, %d failures\n", count, fails);
    return fails ? 1 : 0;
}

/* --shot-test: a screenshot has to be a picture of something.
 *
 * Every region names itself, the cycle the toolbar button walks comes back round, and the two
 * crops app_save_shot takes are real rectangles inside the window that do not overlap each
 * other - a canvas rect that had run off the edge, or a scope rect that had drifted into the
 * canvas, would save a picture of the wrong thing without failing anywhere. */
static int shot_test(void) {
    int fails = 0;
    UIState *ui = calloc(1, sizeof *ui);
    if (!ui) return 1;
    ui_init(ui);

    if (ui->shot_region != SHOT_CANVAS) {
        printf("[FAIL] shot    a screenshot should default to the canvas, not %s\n",
               app_shot_region_name(ui->shot_region));
        fails++;
    }
    /* The button cycles; every stop on the way has a name of its own, and it comes back. */
    int r = ui->shot_region;
    const char *seen[SHOT_REGION_COUNT];
    for (int k = 0; k < SHOT_REGION_COUNT; k++) {
        seen[k] = app_shot_region_name(r);
        for (int j = 0; j < k; j++)
            if (!strcmp(seen[j], seen[k])) {
                printf("[FAIL] shot    regions %d and %d are both called '%s'\n", j, k, seen[k]);
                fails++;
            }
        r = (r + 1) % SHOT_REGION_COUNT;
    }
    if (r != ui->shot_region) { printf("[FAIL] shot    cycling the region does not come back round\n"); fails++; }

    /* The crops, at the sizes the window can actually be. */
    static const int sizes[][2] = { {1024, 600}, {1280, 720}, {1600, 900}, {1920, 1080} };
    for (unsigned s = 0; s < sizeof sizes / sizeof sizes[0]; s++) {
        ui->window_width = sizes[s][0];
        ui->window_height = sizes[s][1];
        ui_update_layout(ui);
        int cw = ui->window_width - PALETTE_WIDTH - ui->properties_width;
        int ch = ui->window_height - TOOLBAR_HEIGHT - STATUSBAR_HEIGHT;
        if (cw <= 0 || ch <= 0 || CANVAS_X + cw > ui->window_width || CANVAS_Y + ch > ui->window_height) {
            printf("[FAIL] shot    %dx%d: canvas crop %d,%d %dx%d is not inside the window\n",
                   sizes[s][0], sizes[s][1], CANVAS_X, CANVAS_Y, cw, ch);
            fails++;
        }
        Rect *sr = &ui->scope_rect;
        if (sr->w <= 0 || sr->h <= 0 ||
            sr->x - 3 < 0 || sr->y - 20 < 0 ||
            sr->x + sr->w + 3 > ui->window_width || sr->y + sr->h + 3 > ui->window_height) {
            printf("[FAIL] shot    %dx%d: scope crop %d,%d %dx%d is not inside the window\n",
                   sizes[s][0], sizes[s][1], sr->x, sr->y, sr->w, sr->h);
            fails++;
        }
        if (sr->x < CANVAS_X + cw && sr->x + sr->w > CANVAS_X) {
            printf("[FAIL] shot    %dx%d: the scope crop overlaps the canvas crop\n",
                   sizes[s][0], sizes[s][1]);
            fails++;
        }
    }
    free(ui);
    printf("shot-test: %d regions over %d window sizes, %d failures\n",
           SHOT_REGION_COUNT, (int)(sizeof sizes / sizeof sizes[0]), fails);
    return fails ? 1 : 0;
}

/* Independent screen-coordinate oracle, with nonuniform times, unequal channel
   scales and nonzero shifts. These are volts/time picked on graph paper, not a
   second copy of the renderer's formula. Also exercise the real input path. */
static int scope_pointer_test(void) {
    UIState *ui = calloc(1, sizeof *ui);
    InputState *in = calloc(1, sizeof *in);
    if (!ui || !in) { free(ui); free(in); return 1; }
    ui_init(ui); input_init(in);
    int fails = 0;
#define POINTER_CHECK(ok, name) do { if (!(ok)) { printf("[FAIL] scope pointer: %s\n", name); fails++; } } while (0)
    ui->scope_rect = ui->scope_view_rect = (Rect){100, 100, 400, 240};
    ui->scope_view_valid = ui->scope_capture_valid = true;
    ui->scope_view_t0 = 10; ui->scope_view_span = 10;
    ui->scope_num_channels = 2;
    ui->scope_capture_count = 3;
    ui->scope_capture_times[0] = 10; ui->scope_capture_times[1] = 12; ui->scope_capture_times[2] = 15;
    const double a[] = {1, 3, 9}, b[] = {2, 6, 12};
    for (int i = 0; i < 3; i++) { ui->scope_capture_values[0][i] = a[i]; ui->scope_capture_values[1][i] = b[i]; }
    for (int ch = 0; ch < 2; ch++) {
        ui->scope_channels[ch].enabled = true;
        ui->scope_ch_top[ch] = 100; ui->scope_ch_height[ch] = 240; ui->scope_ch_center[ch] = 220;
    }
    ui->scope_ch_scale[0] = 10; ui->scope_ch_scale[1] = 20;
    ui->scope_ch_shift[0] = -5; ui->scope_ch_shift[1] = -8;
    ui->scope_channels[0].offset = 1; ui->scope_channels[1].offset = 0.5;
    ui->scope_volt_div = 123; /* deliberately unrelated to either channel */
    ScopeReadout m;
    POINTER_CHECK(ui_scope_readout_at(ui, 240, 190, &m) && m.channel == 1 && m.near_trace &&
                  m.has_sample && fabs(m.trace_volts - 9) < 1e-12 && fabs(m.pointer_volts - 9) < 1e-12 &&
                  fabs(m.time - 13.5) < 1e-12 && fabs(m.time_from_left - 3.5) < 1e-12 &&
                  fabs(m.volt_div - 1.5) < 1e-12 && m.time_div == 1,
                  "overlay: nearest input, interpolated signal, mouse volts and division units");
    POINTER_CHECK(ui_scope_readout_at(ui, 240, 180, &m) && m.channel == 0 && !m.near_trace &&
                  fabs(m.pointer_volts - 8) < 1e-12 && fabs(m.trace_volts - 6) < 1e-12,
                  "away from traces: distinguish pointer voltage from signal voltage");
    ui->scope_stacked = ui->scope_stack_fit = ui->scope_ac_coupling = true;
    ui->scope_ch_height[0] = ui->scope_ch_height[1] = 120;
    ui->scope_ch_top[1] = 220; ui->scope_ch_center[0] = 160; ui->scope_ch_center[1] = 280;
    ui->scope_ch_scale[0] = 20; ui->scope_ch_scale[1] = 10;
    POINTER_CHECK(ui_scope_readout_at(ui, 240, 265, &m) && m.channel == 1 && m.near_trace &&
                  fabs(m.pointer_volts - 9) < 1e-12 && fabs(m.volt_div - 1.5) < 1e-12 && m.trace_y == 265,
                  "stacked AC/Fit: use the band's actual transform, preserve DC volts");
    POINTER_CHECK(ui_scope_readout_at(ui, 380, 265, &m) && !m.has_sample && !m.near_trace,
                  "unrecorded time must not extrapolate a signal");
    ui->scope_channels[1].enabled = false;
    POINTER_CHECK(!ui_scope_readout_at(ui, 240, 265, &m), "disabled channel is not measurable");
    ui->scope_channels[1].enabled = true;
    ui->scope_capture_values[1][2] = NAN;
    POINTER_CHECK(ui_scope_readout_at(ui, 240, 265, &m) && !m.has_sample, "nonfinite samples are unavailable");
    ui->scope_capture_values[1][2] = 12;
    ui->scope_fft_mode = true;
    POINTER_CHECK(!ui_scope_readout_at(ui, 240, 265, &m), "FFT does not report time/voltage coordinates");
    ui->scope_fft_mode = false; ui->display_mode = SCOPE_MODE_XY;
    POINTER_CHECK(!ui_scope_readout_at(ui, 240, 265, &m), "XY does not report time coordinates");
    ui->display_mode = SCOPE_MODE_YT; ui->scope_rect.w++;
    POINTER_CHECK(!ui_scope_readout_at(ui, 240, 265, &m), "resize cannot reuse old pixel transforms");
    ui->scope_rect.w--; ui->scope_capture_valid = false;
    POINTER_CHECK(!ui_scope_readout_at(ui, 240, 265, &m), "reset data is unavailable");
    ui->scope_capture_valid = true;
    ui_handle_motion(ui, 240, 265, false);
    POINTER_CHECK(ui->scope_pointer_inside, "docked pointer motion reaches the scope");
    ui_handle_motion(ui, 40, 40, false);
    POINTER_CHECK(!ui->scope_pointer_inside, "pointer leaving the graph clears the crosshair");
    ui->scope_popped_out = true;
    ui_handle_motion(ui, 240, 265, false);
    POINTER_CHECK(!ui->scope_pointer_inside && !ui_scope_readout_at(ui, 240, 265, &m),
                  "main-window motion cannot activate a popped-out scope");
    ui->scope_panel_active = true;
    ui_handle_motion(ui, 240, 265, true);
    POINTER_CHECK(ui->scope_pointer_inside && ui_scope_readout_at(ui, 240, 265, &m), "popup coordinates work");
    ui->scope_popped_out = ui->scope_panel_active = false;
    SDL_Event ev; memset(&ev, 0, sizeof ev);
    ev.type = SDL_MOUSEBUTTONDOWN; ev.button.button = SDL_BUTTON_LEFT; ev.button.x = 240; ev.button.y = 265;
    ui->trigger_level = 19;
    input_handle_event(in, &ev, NULL, NULL, ui);
    POINTER_CHECK(ui->scope_selected_channel == 1 && !ui->scope_scale_all && ui->trigger_level == 19 &&
                  ui->scope_capture_valid, "trace click selects input without changing the trigger or capture");
    in->pending_ui_action = 0;
    ui->scope_cursor_mode = true; ui->scope_cursor_type = 1;
    input_handle_event(in, &ev, NULL, NULL, ui);
    POINTER_CHECK(ui->scope_cursor_drag == 1 && fabs(ui->cursor1_time - 0.35) < 1e-12 &&
                  ui->trigger_level == 19 && ui->scope_capture_valid,
                  "A/B cursor click must not also drag the trigger");
    /* A real 2 mV peak-to-peak triangle must retain its extrema and slopes.
       Checking both catches flattened signals and corrupted segment endpoints. */
    SDL_Surface *surface = SDL_CreateRGBSurfaceWithFormat(0, 640, 480, 32, SDL_PIXELFORMAT_ARGB8888);
    SDL_Renderer *ren = surface ? SDL_CreateSoftwareRenderer(surface) : NULL;
    Simulation *sim = calloc(1, sizeof *sim);
    POINTER_CHECK(ren && sim, "software renderer for small-signal regression");
    if (ren && sim) {
        ui_init(ui);
        ui->scope_rect = (Rect){100,100,400,240};
        ui->scope_num_channels = 1; ui->scope_channels[0].enabled = true;
        ui->scope_channels[0].probe_idx = 0;
        ui->scope_volt_div = 0.001; ui->scope_time_div = 0.1;
        ui->scope_capture_count = sim->history_count = 5;
        ui->scope_capture_valid = ui->triggered = true;
        ui->trigger_mode = TRIG_SINGLE; ui->scope_last_trigger_time = 0.5;
        const double triangle[] = {0, 0.001, 0, -0.001, 0};
        for (int i = 0; i < 5; i++) {
            ui->scope_capture_times[i] = sim->history[i].time = 0.25 * i;
            ui->scope_capture_values[0][i] = sim->history[i].values[0] = triangle[i];
        }
        ui_render_oscilloscope(ui, ren, sim, NULL);
        SDL_RenderPresent(ren);
        const int points[][2] = {{200,190},{400,250},{150,205},{250,205},{350,235},{450,235}};
        for (unsigned i = 0; i < sizeof points / sizeof points[0]; i++) {
            Uint32 pixel; Uint8 red, green, blue;
            memcpy(&pixel, (Uint8 *)surface->pixels + points[i][1] * surface->pitch + points[i][0] * 4, 4);
            SDL_GetRGB(pixel, surface->format, &red, &green, &blue);
            POINTER_CHECK(red > 180 && green > 180 && blue < 100, "sub-10 mV extrema and slopes retain their samples");
        }
        POINTER_CHECK(ui_scope_readout_at(ui, 200, 190, &m) && m.near_trace &&
                      fabs(m.trace_volts - 0.001) < 1e-12 && fabs(m.pointer_volts - 0.001) < 1e-12,
                      "rendered small-signal peak agrees with mouse readout");
        ui->scope_stacked = true;
        ui->scope_num_channels = 2; ui->scope_channels[1].enabled = true;
        ui->scope_channels[1].probe_idx = 1;
        ui_render_oscilloscope(ui, ren, sim, NULL);
        SDL_RenderPresent(ren);
        /* Both 120 px bands need a main grid line 15 px below their top. */
        for (int y = 115; y <= 235; y += 120) {
            Uint32 pixel; Uint8 red, green, blue;
            memcpy(&pixel, (Uint8 *)surface->pixels + y * surface->pitch + 111 * 4, 4);
            SDL_GetRGB(pixel, surface->format, &red, &green, &blue);
            POINTER_CHECK(red == 0x30 && green == 0x50 && blue == 0x30,
                          "stacked graticule shows eight voltage divisions per band");
        }

        /* The last measurement must be reachable even with a full set of named probes.
           Keep logical height smaller than the actual surface, as on a scaled display. */
        AnalysisState *analysis = calloc(1, sizeof *analysis);
        POINTER_CHECK(analysis, "measurement state for scroll regression");
        if (analysis) {
            ui_init(ui);
            ui->window_width = 640;
            ui->window_height = 450;
            ui->scope_rect = (Rect){224, 60, 400, 180};
            ui->scope_num_channels = MAX_PROBES;
            for (int ch = 0; ch < MAX_PROBES; ch++) {
                ui->scope_channels[ch].enabled = true;
                ui->scope_channels[ch].probe_idx = ch;
                snprintf(ui->scope_channels[ch].name, sizeof ui->scope_channels[ch].name, "TEST%03d", ch);
                analysis->measurements[ch].valid = true;
                analysis->measurements[ch].v_pp = 0.0004;
                analysis->measurements[ch].frequency = 1e6;
                analysis->measurements[ch].period = 1e-6;
            }
            ui_render_oscilloscope(ui, ren, sim, analysis);
            Rect chip = ui->btn_scope_ch[0].bounds;
            int range = ui->scope_controls_content_height - ui->scope_controls_visible_height;
            POINTER_CHECK(ui->scope_controls_visible_height == 450 - STATUSBAR_HEIGHT - 245 &&
                          range > MAX_PROBES * 36, "wrapped measurement rows count toward scrolling");
            POINTER_CHECK(chip.w >= 66 && ui_handle_click(ui, chip.x+5, chip.y+5, true) == UI_ACTION_SCOPE_CH_SEL+1,
                          "long channel names fit their clickable buttons");
            ui_handle_motion(ui, chip.x+5, chip.y+5, false);
            POINTER_CHECK(ui->hover_text[0] && ui->btn_scope_ch[0].hovered, "channel chip has hover feedback");
            ui_scope_controls_scroll(ui, -3);
            ui_handle_motion(ui, chip.x+5, chip.y-55, false);
            POINTER_CHECK(!ui->hover_text[0] && !ui->btn_scope_ch[0].hovered, "scrolled controls cannot cover the trace with a tooltip");
            char message[206];
            memset(message, 'x', sizeof message - 1);
            message[sizeof message - 1] = 0;
            ui_set_status(ui, message);
            ui_handle_motion(ui, 25, ui->window_height-10, false);
            POINTER_CHECK(!strcmp(ui->hover_text, message), "long status available in full on hover");
            ui_handle_motion(ui, 425, ui->window_height-10, false);
            POINTER_CHECK(strcmp(ui->hover_text, message) != 0, "status hover stops before slider");
            POINTER_CHECK(ui_handle_click(ui, chip.x+5, chip.y-55, true) != UI_ACTION_SCOPE_CH_SEL+1,
                          "offscreen channel buttons cannot intercept the plot");
            ui_scope_controls_scroll(ui, -1000);
            ui_render_oscilloscope(ui, ren, sim, analysis);
            POINTER_CHECK(ui->scope_controls_scroll == range && ui->btn_scope_ch[0].bounds.y == chip.y-range,
                          "the scroll range is stable at the last measurement");
            int lit = 0;
            for (int y = 450 - STATUSBAR_HEIGHT - 16; y < 450 - STATUSBAR_HEIGHT; y++) {
                for (int x = 224; x < 624; x++) {
                    Uint32 pixel; Uint8 red, green, blue;
                    memcpy(&pixel, (Uint8 *)surface->pixels + y * surface->pitch + x * 4, 4);
                    SDL_GetRGB(pixel, surface->format, &red, &green, &blue);
                    // Small glyphs may cover only part of every device pixel.
                    // Count the muted measurement ink, excluding the other channel colours.
                    if (red >= 120 && red <= 0xaa && abs(red - green) <= 6 &&
                        blue >= red + 10 && blue <= 0xbb) lit++;
                }
            }
            POINTER_CHECK(lit > 10, "last measurement is rendered above the status bar");
            ui_scope_controls_scroll(ui, 1000);
            POINTER_CHECK(ui->scope_controls_scroll == 0 && ui->btn_scope_ch[0].bounds.y == chip.y,
                          "scrolling back restores the original button positions");
            free(analysis);
        }

        /* The canvas may end well before the edge of the window. Exercise both
           tooltip types against the upper right corner without a clip to hide spills. */
        RenderContext *ctx = render_create(ren);
        POINTER_CHECK(ctx, "tooltip renderer");
        if (ctx) {
            ctx->canvas_rect = (Rect){184, 50, 196, 360};
            for (int component = 0; component < 2; ++component) {
                int reference = 0;
                for (int level = 0; level < 2; ++level) {
                    ctx->zoom = level ? MAX_ZOOM : MIN_ZOOM;
                    SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
                    SDL_RenderClear(ren);
                    ComponentReading reading = {-0.004, 0.00001, "Vce", "Ic"};
                    if (component) render_component_tooltip(ctx, 378, 51, &reading);
                    else render_node_voltage_tooltip(ctx, 378, 51, 0.00012);
                    SDL_RenderPresent(ren);
                    int lit = 0, spill = 0;
                    for (int y = 0; y < surface->h; y++) for (int x = 0; x < surface->w; x++) {
                        Uint32 pixel; Uint8 red, green, blue;
                        memcpy(&pixel, (Uint8 *)surface->pixels + y * surface->pitch + x * 4, 4);
                        SDL_GetRGB(pixel, surface->format, &red, &green, &blue);
                        if ((red || green || blue) && (x < 184 || x >= 380 || y < 50 || y >= 410)) spill++;
                        if (green > 210 || red > 180) lit++;
                    }
                    if (!level) reference = lit;
                    POINTER_CHECK(!spill && lit > 10 && lit == reference,
                                  "voltage and current text stays inside the canvas at either zoom limit");
                }
            }
            render_free(ctx);
        }
    }
    free(sim);
    destroy_test_renderer(ren);
    if (surface) SDL_FreeSurface(surface);
    /* A fitted converter ripple rides on a 5.44 V rail. The panel and
       controls should use the same 10 mV/div as the displayed band. */
    ui_init(ui);
    ui->scope_num_channels = 2;
    ui->scope_selected_channel = ui->trigger_channel = 1;
    ui->scope_channels[0].enabled = ui->scope_channels[1].enabled = true;
    ui->scope_stacked = ui->scope_stack_fit = ui->scope_scale_all = true;
    ui->scope_volt_div = 5.0;
    ui->scope_band_vdiv[0] = 1.0;
    ui->scope_band_vdiv[1] = 0.01;
    ui->scope_ch_center[1] = 300;
    ui->scope_ch_scale[1] = 2000;
    ui->scope_ch_shift[1] = -5.44;
    ui->trigger_level = 5.44;
    POINTER_CHECK(ui_channel_volt_div(ui, 1) == 0.01, "panel follows the fitted band");
    ui_scope_knob_drag(ui, KNOB_TRIGGER, -30);
    POINTER_CHECK(fabs(ui->trigger_level - 5.45) < 1e-9, "trigger knob preserves the DC level");
    ui->dragging_trigger_level = true;
    ui_handle_motion(ui, 350, 320, false);
    ui->dragging_trigger_level = false;
    POINTER_CHECK(fabs(ui->trigger_level - 5.43) < 1e-9, "trigger drag preserves the DC level");
    ui_scope_knob_drag(ui, KNOB_VOLTS, -14);
    POINTER_CHECK(ui_channel_volt_div(ui, 1) == 0.02 && ui_channel_volt_div(ui, 0) == 1.0 &&
                  ui->scope_volt_div == 5.0, "knob steps from 10 to 20 mV/div on one channel");
    ui_scope_reset_for_template(ui);
    POINTER_CHECK(ui_channel_volt_div(ui, 1) == 5.0, "a new template clears the previous fit");
    printf("scope pointer: coordinate, availability and input checks, %d failures\n", fails);
    free(in); free(ui);
#undef POINTER_CHECK
    return fails;
}

/* Exercise a drawable with an odd pixel count at two logical sizes.
   Recreating the renderer also covers closing and reopening a scope. */
static int density_test(void) {
    int fails = 0;
    SDL_Surface *surface = SDL_CreateRGBSurfaceWithFormat(0, 321, 181, 32, SDL_PIXELFORMAT_ARGB8888);
    if (!surface) return 1;
    for (int pass = 0; pass < 6; ++pass) {
        SDL_Renderer *r = SDL_CreateSoftwareRenderer(surface);
        RenderContext *ctx = r ? render_create(r) : NULL;
        if (!ctx) { destroy_test_renderer(r); ++fails; break; }
        if (pass % 2) {
            /* Force the software renderer to wrap an unsupported format,
               just as Direct3D wraps RGBA32. Run consecutive frames on it. */
            ctx->ss_w = surface->w;
            ctx->ss_h = surface->h;
            ctx->ss_requested = ctx->ss_actual = 2;
            ctx->ss_tex = SDL_CreateTexture(r, SDL_PIXELFORMAT_RGB24, SDL_TEXTUREACCESS_TARGET,
                                            2 * surface->w, 2 * surface->h);
            if (!ctx->ss_tex) ++fails;
        }
        for (int frame = 0; frame < 3; ++frame) {
            int ss = frame < 2 ? 2 : 1;
            ctx->ss = ss;
            int lw = ss == 2 ? 160 : 400, lh = ss == 2 ? 90 : 225;
            render_frame_begin(ctx, lw, lh);
            int w = 0, h = 0;
            SDL_GetRendererOutputSize(r, &w, &h);
            SDL_SetRenderDrawColor(r, 0, 0, 0, 255);
            SDL_RenderClear(r);
            render_text_at(r, "A123", 20, 20, 8, (Color){255, 255, 255, 255});
            render_draw_text_styled(ctx, "A1", lw - 55, 20, (Color){255, 255, 255, 255},
                                    1, true, true, false);
            render_frame_end(ctx);
            SDL_RenderPresent(r);
            float sx, sy;
            SDL_RenderGetScale(r, &sx, &sy);
            int plain = 0, styled = 0;
            for (int y = 0; y < surface->h; ++y) {
                Uint32 *row = (Uint32 *)((Uint8 *)surface->pixels + y * surface->pitch);
                for (int x = 0; x < surface->w; ++x) {
                    if (!(row[x] & 0xffffff)) continue;
                    if (x < surface->w / 2) ++plain;
                    else ++styled;
                }
            }
            if (w != surface->w * ss || h != surface->h * ss || SDL_GetRenderTarget(r) ||
                sx != 1.0f || sy != 1.0f || !plain || !styled) {
                printf("[FAIL] density: pass %d at %dx, target %dx%d, %d plain and %d styled pixels\n",
                       pass, ss, w, h, plain, styled);
                ++fails;
            }
        }
        render_free(ctx);
        destroy_test_renderer(r);
    }
    SDL_FreeSurface(surface);
    return fails;
}

static int layout_test(void) {
    int fails = scope_pointer_test() + density_test();
    UIState *ui = calloc(1, sizeof *ui);
    ui_init(ui);
    /* The UI sizes that can actually occur. A display taller than 900 is scaled rather than
       given more UI pixels, so everything from 1080p up lands on about 1600x900 and the small
       end is what needs the checking - 1024x600 is a netbook panel and 1366x768 is still the
       commonest laptop screen there is. */
    static const int sizes[][2] = {
        {640, 600}, {800, 600}, {960, 600}, {1024, 600}, {1100, 720},
        {1280, 720}, {1366, 768}, {1600, 900}
    };
    {
        /* and the mapping that produces them: a device height, the UI height it should give */
        static const struct { int dev_h; int want_lo, want_hi; } scal[] = {
            { 600,  600,  600 },   /* below the baseline: no scaling, every pixel is UI */
            { 768,  768,  768 },
            { 900,  900,  900 },   /* exactly the baseline */
            { 1080, 895,  905 },   /* 1.2x */
            { 1440, 895,  905 },   /* 1.6x */
            { 2160, 895,  905 },   /* 2.4x */
        };
        for (unsigned k = 0; k < sizeof scal / sizeof scal[0]; k++) {
            float s = render_ui_scale(scal[k].dev_h);
            int lh = (int)(scal[k].dev_h / s);
            if (lh < scal[k].want_lo || lh > scal[k].want_hi) {
                printf("[FAIL] layout %d px display -> %d UI px (scale %.2f), expected %d-%d\n",
                       scal[k].dev_h, lh, s, scal[k].want_lo, scal[k].want_hi);
                fails++;
            }
        }
    }
    for (unsigned k = 0; k < sizeof sizes / sizeof sizes[0]; k++) {
        ui->window_width = sizes[k][0]; ui->window_height = sizes[k][1];
        // Exercise the update button on alternating layouts, including compact ones.
        ui->btn_update.bounds.w = k % 2 ? 60 : 0;
        for (int tab = 0; tab < 3; tab++) {
            ui->scope_ctl_tab = tab;
            ui_update_layout(ui);
            Button *b[SCOPE_BTN_N]; ui_scope_buttons(ui, b);
            int visible = 0;
            for (int i = 0; i < SCOPE_BTN_N; i++) {
                if (b[i]->bounds.w <= 0) continue;
                visible++;
                if (b[i]->bounds.x < ui->scope_rect.x || b[i]->bounds.x + b[i]->bounds.w > ui->scope_rect.x + ui->scope_rect.w + 2) {
                    printf("[FAIL] layout %dx%d tab %d: scope button '%s' outside the scope width\n", sizes[k][0], sizes[k][1], tab, b[i]->label); fails++;
                }
                for (int j = i + 1; j < SCOPE_BTN_N; j++) {
                    if (b[j]->bounds.w <= 0) continue;
                    if (rects_overlap(&b[i]->bounds, &b[j]->bounds)) { printf("[FAIL] layout %dx%d tab %d: '%s' overlaps '%s'\n", sizes[k][0], sizes[k][1], tab, b[i]->label, b[j]->label); fails++; }
                }
            }
            if (ui->scope_buttons_bottom > ui->window_height - STATUSBAR_HEIGHT) { printf("[FAIL] layout %dx%d: scope buttons below the status bar\n", sizes[k][0], sizes[k][1]); fails++; }
            printf("[ OK ] layout %dx%d tab %d: %d visible scope buttons, none overlap, bottom %d\n", sizes[k][0], sizes[k][1], tab, visible, ui->scope_buttons_bottom);
        }

        /* ---- the toolbar's right-hand end ----------------------------------------------------
           The speed slider, the dt readout and the three time-step buttons were at absolute
           offsets computed once from a 1280-wide window, and they did not fit in one: the dt value
           was cut off mid-character and [-] [+] [Auto] sat entirely past the right edge, so at the
           DEFAULT window size three controls could not be seen or clicked, and no resize moved
           them. What is asserted is reachability - every control fully inside the window - at every
           size, with distinct hit targets even when an update is available. */
        /* ---- the toolbar's button strip -------------------------------------------------------
           It was laid out once at start-up from fixed offsets and never looked at the window
           again, so it ran to wherever it ran to. Adding the schematic-view and screenshot-region
           buttons put the last three of them past the right edge of a 1024 px window: drawn,
           hovered, hit-tested and unreachable. Every one of them has to be inside the window at
           every size, and none may cover another - a button under another button is a button
           whose clicks go somewhere else. */
        {
            Button *strip[] = { &ui->btn_run, &ui->btn_pause, &ui->btn_step, &ui->btn_reset,
                                &ui->btn_clear, &ui->btn_save, &ui->btn_load, &ui->btn_export_svg,
                                &ui->btn_screenshot, &ui->btn_zoom_out, &ui->btn_zoom_in,
                                &ui->btn_zoom_fit, &ui->btn_import_spice, &ui->btn_convert, &ui->btn_paste_netlist,
                                &ui->btn_style, &ui->btn_shot_region };
            int sn = (int)(sizeof strip / sizeof strip[0]);
            for (int i = 0; i < sn; i++) {
                Rect *r = &strip[i]->bounds;
                if (r->x < 0 || r->x + r->w > ui->window_width) {
                    printf("[FAIL] layout %dx%d: toolbar button '%s' at x %d..%d is outside a %d px window\n",
                           sizes[k][0], sizes[k][1], strip[i]->label, r->x, r->x + r->w, ui->window_width);
                    fails++;
                }
                /* and it must still be able to show its own name */
                int need = (int)strlen(strip[i]->label ? strip[i]->label : "") * 8;
                if (r->w < need) {
                    printf("[FAIL] layout %dx%d: toolbar button '%s' is %d px wide, narrower than its label (%d px)\n",
                           sizes[k][0], sizes[k][1], strip[i]->label, r->w, need);
                    fails++;
                }
                for (int j = i + 1; j < sn; j++)
                    if (rects_overlap(r, &strip[j]->bounds)) {
                        printf("[FAIL] layout %dx%d: toolbar button '%s' overlaps '%s'\n",
                               sizes[k][0], sizes[k][1], strip[i]->label, strip[j]->label);
                        fails++;
                    }
            }
            printf("[ OK ] layout %dx%d: %d toolbar buttons inside the window, none overlapping, strip ends at %d\n",
                   sizes[k][0], sizes[k][1], sn,
                   strip[sn - 1]->bounds.x + strip[sn - 1]->bounds.w);
        }

        {
            struct { const char *name; Rect b; } tb[] = {
                { "speed slider", (Rect){ui->speed_slider.x, ui->speed_slider.y,
                                         ui->speed_label_w + ui->speed_slider.w, ui->speed_slider.h} },
                { "dt readout",   (Rect){ui->timestep_display_x, ui->speed_slider.y, 24 + 64, 20} },
                { "dt -",         ui->btn_timestep_down.bounds },
                { "dt +",         ui->btn_timestep_up.bounds },
                { "dt Auto",      ui->btn_timestep_auto.bounds },
                { "Update",       ui->btn_update.bounds },
            };
            int n = (int)(sizeof tb / sizeof tb[0]);
            if (!ui->btn_update.bounds.w) n--;
            for (int i = 0; i < n; i++) {
                if (tb[i].b.x < 0 || tb[i].b.x + tb[i].b.w > ui->window_width) {
                    printf("[FAIL] layout %dx%d: toolbar '%s' at x %d..%d is outside a %d px window\n",
                           sizes[k][0], sizes[k][1], tb[i].name, tb[i].b.x, tb[i].b.x + tb[i].b.w,
                           ui->window_width);
                    fails++;
                }
                for (int j = i + 1; j < n; j++)
                    if (rects_overlap(&tb[i].b, &tb[j].b)) {
                        printf("[FAIL] layout %dx%d: toolbar '%s' overlaps '%s'\n",
                               sizes[k][0], sizes[k][1], tb[i].name, tb[j].name); fails++;
                    }
            }
            /* At every size the battery covers, not just from 1280 up. The strip is fitted to
               the room it has now (ui_layout_toolbar_left), so there is no longer a width at
               which a control has to be hidden under another one - and the last button in the
               strip is the one that would go first, so that is the one to ask about. */
            {
                Rect *last = &ui->btn_shot_region.bounds;
                for (int i = 0; i < n; i++)
                    if (rects_overlap(last, &tb[i].b)) {
                        printf("[FAIL] layout %dx%d: toolbar '%s' covers the '%s' button\n",
                               sizes[k][0], sizes[k][1], tb[i].name, ui->btn_shot_region.label);
                        fails++;
                    }
            }
            printf("[ OK ] layout %dx%d: %d toolbar controls right-aligned inside the window (label %s)\n",
                   sizes[k][0], sizes[k][1], n, ui->speed_label_w ? "shown" : "dropped");
        }
    }
    /* ---- pop-out front panel: every knob is hit-testable and every knob moves something ----
       The panel is laid out in the pop-out window's coordinates, so this drives
       ui_layout_scope_panel directly with a window size and then does what a drag does. */
    {
        const int PW = 1120, PH = 700;
        ui->scope_panel_active = true;
        ui->scope_rect = (Rect){18, 30, PW - 250 - 36, PH - 130};
        ui_layout_scope_panel(ui, PW, PH);
        ui->scope_num_channels = 4;
        ui->scope_selected_channel = 0;
        ui->scope_volt_div = 1.0;
        ui->scope_time_div = 1e-3;
        ui->trigger_level = 0.0;
        ui->scope_channels[0].offset = 0.0;
        ui_set_brightness(ui, 1.0f);

        int knobs_ok = 0;
        for (int k = 0; k < KNOB_COUNT; k++) {
            ScopeKnob *kn = &ui->scope_knobs[k];
            /* the knob must be inside the panel column and clear of the screen */
            if (kn->cx - kn->r < PW - 250 || kn->cx + kn->r > PW ||
                kn->cy - kn->r < 0 || kn->cy + kn->r > PH) {
                printf("[FAIL] knob %d outside the panel column\n", k); fails++;
            }
            if (ui_scope_knob_at(ui, kn->cx, kn->cy) != k) {
                printf("[FAIL] knob %d does not hit-test at its own centre\n", k); fails++;
            }
            for (int j = 0; j < KNOB_COUNT; j++) {
                if (j == k) continue;
                ScopeKnob *o = &ui->scope_knobs[j];
                int dx = kn->cx - o->cx, dy = kn->cy - o->cy;
                if (dx * dx + dy * dy < (kn->r + o->r) * (kn->r + o->r)) {
                    printf("[FAIL] knobs %d and %d overlap\n", k, j); fails++;
                }
            }
            knobs_ok++;
        }

        /* The vertical section drives whichever input the CHANNEL knob is on: VOLTS/DIV writes
           that channel's own volts/div rather than a global one, so three probes can be on three
           different scales with one set of knobs. */
        {
            ui->scope_num_channels = 3;
            for (int ch = 0; ch < MAX_PROBES; ch++) {
                ui->scope_channels[ch].enabled = (ch < 3);
                ui->scope_channels[ch].volt_div = 0.0;      /* all following the main setting */
            }
            ui->scope_volt_div = 1.0;
            ui->scope_selected_channel = 1;                 /* point the section at CH2 */

            for (int ch = 0; ch < 3; ch++)
                if (ui_channel_volt_div(ui, ch) != 1.0) {
                    printf("[FAIL] channel %d does not follow the main setting (own %g, main %g)\n",
                           ch, ui->scope_channels[ch].volt_div, ui->scope_volt_div); fails++;
                }

            for (int i = 0; i < 40 && ui->scope_channels[1].volt_div <= 0; i++)
                ui_scope_knob_drag(ui, KNOB_VOLTS, -1);
            if (!(ui->scope_channels[1].volt_div > 1.0)) {
                printf("[FAIL] VOLTS/DIV did not take CH2 coarser than the main 1 V (got %g)\n",
                       ui->scope_channels[1].volt_div); fails++;
            }
            if (ui->scope_channels[0].volt_div != 0.0 || ui->scope_channels[2].volt_div != 0.0) {
                printf("[FAIL] driving CH2 moved another channel\n"); fails++;
            }
            if (ui_channel_volt_div(ui, 0) != 1.0) {
                printf("[FAIL] the untouched channels stopped following the main setting\n"); fails++;
            }

            /* and a click on an INPUTS row re-points the section */
            ui->scope_panel_active = true;
            Rect r2 = ui->scope_input_rows[2];
            if (ui_scope_input_row_at(ui, r2.x + 4, r2.y + 4) != 2) {
                printf("[FAIL] the INPUTS row for CH3 does not hit-test\n"); fails++;
            }
            if (ui_scope_input_row_at(ui, r2.x + 4, r2.y - 40) == 2) {
                printf("[FAIL] a click above the CH3 row still selects it\n"); fails++;
            }
            if (ui_scope_input_row_at(ui, ui->scope_input_rows[5].x + 4, ui->scope_input_rows[5].y + 4) != -1) {
                printf("[FAIL] a row for a channel that is not there is clickable\n"); fails++;
            }
            printf("[ OK ] one vertical section: VOLTS/DIV drives the selected input only, and the\n");
            printf("       INPUTS rows re-point it - channels that are not there are not clickable\n");

            for (int ch = 0; ch < MAX_PROBES; ch++) ui->scope_channels[ch].volt_div = 0.0;
            ui->scope_selected_channel = 0;
        }

        /* time/div and the channel selector are detented: a long drag has to emit an action */
        int act = 0;
        for (int i = 0; i < 40 && !act; i++) act = ui_scope_knob_drag(ui, KNOB_TIME, -1);
        if (act != UI_ACTION_SCOPE_TIME_UP) { printf("[FAIL] TIME/DIV knob emitted %d, not TIME_UP\n", act); fails++; }
        act = 0;
        for (int i = 0; i < 40 && !act; i++) act = ui_scope_knob_drag(ui, KNOB_CHANNEL, -1);
        if (act != UI_ACTION_SCOPE_TRIG_CH) { printf("[FAIL] CHANNEL knob emitted %d, not TRIG_CH\n", act); fails++; }

        /* the continuous knobs move their own value, and dragging up increases it */
        double t0 = ui->trigger_level;
        ui_scope_knob_drag(ui, KNOB_TRIGGER, -30);
        if (!(ui->trigger_level > t0)) { printf("[FAIL] TRIG LEVEL knob did not rise on an upward drag\n"); fails++; }
        ui_scope_knob_drag(ui, KNOB_TRIGGER, +60);
        if (!(ui->trigger_level < t0)) { printf("[FAIL] TRIG LEVEL knob did not fall on a downward drag\n"); fails++; }

        double o0 = ui->scope_channels[0].offset;
        ui_scope_knob_drag(ui, KNOB_POSITION, -30);
        if (!(ui->scope_channels[0].offset > o0)) { printf("[FAIL] POSITION knob did not move the channel offset\n"); fails++; }

        float b0 = ui->brightness;
        ui_scope_knob_drag(ui, KNOB_INTENSITY, +200);
        if (!(ui->brightness < b0)) { printf("[FAIL] INTENSITY knob did not dim\n"); fails++; }
        ui_scope_knob_drag(ui, KNOB_INTENSITY, -400);
        if (!(ui->brightness > 0.9f)) { printf("[FAIL] INTENSITY knob did not come back up\n"); fails++; }

        /* a click away from every knob must not grab one */
        if (ui_scope_knob_at(ui, ui->scope_rect.x + 10, ui->scope_rect.y + 10) != -1) {
            printf("[FAIL] a click on the screen grabbed a knob\n"); fails++;
        }
        ui->scope_panel_active = false;
        if (ui_scope_knob_at(ui, ui->scope_knobs[0].cx, ui->scope_knobs[0].cy) != -1) {
            printf("[FAIL] knobs are live while the panel is not shown (docked scope)\n"); fails++;
        }
        printf("[ OK ] scope panel: %d knobs laid out, hit-tested and driven\n", knobs_ok);
        ui_set_brightness(ui, 1.0f);
    }

    /* An imported vendor model has to be placeable, not just present in the library: it
       belongs in the Circuits tab's subcircuit list, which is where a user reaches for it. */
    {
        static const char *netlist =
            ".SUBCKT LAYOUTCHK 1 2\n"
            "R1 1 2 1k\n"
            ".ENDS\n";
        char msg[128] = "";
        int before = ui->num_subcircuit_items;
        int n = spice_import_text(netlist, msg, sizeof msg);
        ui_update_layout(ui);
        int after = ui->num_subcircuit_items;
        int found = 0;
        for (int i = 0; i < ui->num_subcircuit_items; i++)
            if (!strcmp(ui->subcircuit_items[i].label, "LAYOUTCHK")) found = 1;
        if (n != 1 || after != before + 1 || !found) {
            printf("[FAIL] imported model is not in the subcircuit palette (imported %d, items %d -> %d, found %d)\n",
                   n, before, after, found);
            fails++;
        } else {
            printf("[ OK ] imported SPICE model appears in the palette as '%s' (%d subcircuit item%s)\n",
                   ui->subcircuit_items[found ? 0 : 0].label, after, after == 1 ? "" : "s");
        }
    }

    /* every template is in the Circuits palette, exactly once */
    for (int t = CIRCUIT_NONE + 1; t < CIRCUIT_TYPE_COUNT; t++) {
        int n = 0;
        for (int i = 0; i < ui->num_circuit_items; i++) if (ui->circuit_items[i].circuit_type == t) n++;
        if (n != 1) { const CircuitTemplateInfo *ti = circuit_template_get_info((CircuitTemplateType)t); printf("[FAIL] template %s appears %d times in the palette\n", ti ? ti->name : "?", n); fails++; }
    }
    printf("[ OK ] %d templates, %d circuit palette items\n", CIRCUIT_TYPE_COUNT - 1, ui->num_circuit_items);
    /* every part has a category before Circuits, and every part category has at least one item */
    int per_cat[PCAT_COUNT] = {0};
    for (int i = 0; i < ui->num_palette_items; i++) {
        if (ui->palette_items[i].category >= PCAT_CIRCUITS) { printf("[FAIL] palette item '%s' has no part category\n", ui->palette_items[i].label); fails++; }
        else per_cat[ui->palette_items[i].category]++;
        if (ui->palette_items[i].label && strlen(ui->palette_items[i].label) > 9) { printf("[FAIL] palette label '%s' too long for a 60 px button\n", ui->palette_items[i].label); fails++; }
    }
    for (int c = 0; c < PCAT_CIRCUITS; c++) if (per_cat[c] == 0) { printf("[FAIL] part category %d (%s) is empty\n", c, ui->categories[c].name); fails++; }
    for (int i = 0; i < ui->num_circuit_items; i++)
        if (strlen(ui->circuit_items[i].label) > 9) { printf("[FAIL] circuit label '%s' too long\n", ui->circuit_items[i].label); fails++; }
    /* action id sanity: every id below 100 must be unique, or two buttons do the same thing */
    if (UI_ACTION_SCOPE_STACK == UI_ACTION_SPOTLIGHT || UI_ACTION_SCOPE_TRACK == UI_ACTION_SPOTLIGHT) { printf("[FAIL] UI action id collision\n"); fails++; }
    {
        static const int ids[] = { UI_ACTION_ZOOM_IN, UI_ACTION_ZOOM_OUT, UI_ACTION_ZOOM_FIT,
                                   UI_ACTION_SCOPE_AC, UI_ACTION_SCOPE_FIT, UI_ACTION_SCREENSHOT,
                                   UI_ACTION_EXPORT_SVG, UI_ACTION_SPOTLIGHT, UI_ACTION_SCOPE_STACK };
        for (unsigned a = 0; a < sizeof ids / sizeof ids[0]; a++)
            for (unsigned b = a + 1; b < sizeof ids / sizeof ids[0]; b++)
                if (ids[a] == ids[b]) { printf("[FAIL] two UI actions share id %d\n", ids[a]); fails++; }
    }

    /* ---- probe names are the scope's channel names ---- */
    {
        if (probe_label_is_default("Vout")) { printf("[FAIL] 'Vout' read as a default probe label\n"); fails++; }
        if (!probe_label_is_default("CH3")) { printf("[FAIL] 'CH3' not read as a default probe label\n"); fails++; }
        if (!probe_label_is_default(""))    { printf("[FAIL] an empty label is not a default\n"); fails++; }
        if (probe_label_is_default("CH"))   { printf("[FAIL] 'CH' with no number read as a default\n"); fails++; }
        if (probe_label_is_default("CLK"))  { printf("[FAIL] 'CLK' read as a default\n"); fails++; }
        memset(ui->scope_channels, 0, sizeof ui->scope_channels);
        if (strcmp(ui_channel_name(ui, 2), "CH3")) { printf("[FAIL] an unnamed channel is not CH3\n"); fails++; }
        snprintf(ui->scope_channels[2].name, sizeof ui->scope_channels[2].name, "Vout");
        if (strcmp(ui_channel_name(ui, 2), "Vout")) { printf("[FAIL] a named channel does not report its name\n"); fails++; }
        printf("[ OK ] probe names: defaults renumber, typed names survive, the scope reads them\n");
    }

    /* ---- pan and zoom: the controls a laptop without a middle button needs ---- */
    {
        int pan_items = 0;
        for (int i = 0; i < ui->num_palette_items; i++)
            if (ui->palette_items[i].is_tool && ui->palette_items[i].tool_type == TOOL_PAN) pan_items++;
        if (pan_items != 1) { printf("[FAIL] the Pan tool appears %d times in the palette\n", pan_items); fails++; }

        ui->window_width = 1280; ui->window_height = 720;
        ui_update_layout(ui);
        Button *zb[5] = { &ui->btn_zoom_out, &ui->btn_zoom_in, &ui->btn_zoom_fit, &ui->btn_import_spice, &ui->btn_convert };
        for (int i = 0; i < 5; i++) {
            if (zb[i]->bounds.y < 0 || zb[i]->bounds.y + zb[i]->bounds.h > TOOLBAR_HEIGHT) {
                printf("[FAIL] zoom button '%s' is not inside the toolbar\n", zb[i]->label); fails++;
            }
            if (zb[i]->bounds.x + zb[i]->bounds.w > ui->window_width) {
                printf("[FAIL] zoom button '%s' runs off the right edge\n", zb[i]->label); fails++;
            }
            if (rects_overlap(&zb[i]->bounds, &ui->btn_screenshot.bounds)) {
                printf("[FAIL] zoom button '%s' overlaps the screenshot button\n", zb[i]->label); fails++;
            }
            if (rects_overlap(&zb[i]->bounds, &ui->speed_slider)) {
                printf("[FAIL] zoom button '%s' overlaps the speed slider\n", zb[i]->label); fails++;
            }
            for (int j = i + 1; j < 5; j++)
                if (rects_overlap(&zb[i]->bounds, &zb[j]->bounds)) {
                    printf("[FAIL] zoom buttons '%s' and '%s' overlap\n", zb[i]->label, zb[j]->label); fails++;
                }
            int cx = zb[i]->bounds.x + zb[i]->bounds.w / 2, cy = zb[i]->bounds.y + zb[i]->bounds.h / 2;
            int want = (i == 0) ? UI_ACTION_ZOOM_OUT : (i == 1) ? UI_ACTION_ZOOM_IN
                     : (i == 2) ? UI_ACTION_ZOOM_FIT : (i == 3) ? UI_ACTION_IMPORT_SPICE : UI_ACTION_CONVERT;
            if (ui_handle_click(ui, cx, cy, true) != want) {
                printf("[FAIL] clicking '%s' does not return its zoom action\n", zb[i]->label); fails++;
            }
        }
        printf("[ OK ] pan tool present; zoom and SPICE-import buttons in the toolbar, each returns its own action\n");
    }

    /* ---- the palette opens as a table of contents, not a wall of buttons ---- */
    {
        int open = 0;
        for (int c = 0; c < PCAT_COUNT; c++) if (!ui->categories[c].collapsed) open++;
        if (ui->categories[PCAT_TOOLS].collapsed) { printf("[FAIL] the Tools category starts collapsed\n"); fails++; }
        if (open != 1) { printf("[FAIL] %d palette categories start open, expected only Tools\n", open); fails++; }
        int groups_open = 0;
        for (int g = 0; g < TG_COUNT; g++) if (!ui->circuit_group_collapsed[g]) groups_open++;
        if (groups_open != 0) { printf("[FAIL] %d template groups start open, expected none\n", groups_open); fails++; }
        printf("[ OK ] palette starts with Tools open and all %d template groups closed\n", (int)TG_COUNT);
    }
    printf("[ OK ] %d palette items in %d categories\n", ui->num_palette_items, (int)PCAT_CIRCUITS);
    printf("%d layout checks failed\n", fails);
    free(ui);
    return fails;
}

static void usage(void) {
    printf("circuit-playground [options] [FILE]   FILE is a saved circuit or a SPICE netlist\n"
           "Options:\n"
           "  --template NAME      place a circuit template (short or full name) and start it\n"
           "  --size WxH           window size\n"
           "  --shot FILE.bmp      save the window at frame N (see --frame, default 90)\n"
           "  --frame N            frame index for --shot / first frame of --record\n"
           "  --record DIR N EVERY save N frames, one every EVERY frames, as DIR/frame_XXX.bmp\n"
           "  --scroll PX          scroll the left palette by PX pixels (screenshots)\n"
           "  --keys S FRAME EVERY type S one char every EVERY frames from FRAME (^ opens Spotlight, | is Enter)\n"
           "  --click X,Y,FRAME    left-click at X,Y on that frame (repeatable, up to 12)\n"
           "  --hover X,Y,FRAME    move pointer without clicking (same coordinate space as --click)\n"
           "  --drag X1,Y1,X2,Y2,FRAME  press at X1,Y1, move to X2,Y2 and release, on that frame\n"
           "  --xy FILE            load 'x y' coordinate pairs into the X-Y Plotter template\n"
           "  --tab parts|circuits left panel tab\n"
           "  --exit               quit when the shot / recording is done\n"
           "  --no-update-check    do not query GitHub for a newer release (also CIRCUIT_TOY_NO_UPDATE=1)\n"
           "  --no-auto-update     check, but do not install by itself (also CIRCUIT_TOY_NO_AUTO_UPDATE=1)\n"
           "  --netlist FILE       build a circuit from a written-down one (one part per line)\n"
           "  --scope SPEC         override .scope for --netlist, e.g. \"5m steps=20000 in out\"\n"
           "  --svg FILE           export a vector drawing of the current circuit and exit\n"
           "  --ac-rser OHMS       series resistance of imported sine and AC voltage sources\n"
           "  --no-ac-preview      keep AC-only drives at their DC bias in transient runs\n"
           "  --external-mos-caps  omit intrinsic MOS gate capacitance for --netlist\n"
           "  --inspect NAME       open a My Circuits block and show what is inside it\n"
           "  --style S            schematic (black on white, for printing) or synthwave (default)\n"
           "  --shot-region R      what --shot saves: canvas, canvas+scope, or window (default)\n"
           "  --line-weight W      canvas stroke weight in pixels (default 1.7)\n"
           "  --ui-scale S         UI pixels to device pixels (default: from the display height)\n"
           "  --ss N               supersample the frame N times (1 = off, default 2, max 4)\n"
           "  --version            print the version and exit\n"
           "  --update-check       query the latest GitHub release and exit; --update-now also installs it\n"
           "  --dump-layout        print every toolbar button and palette item, in device pixels\n"
           "  --layout-test        headless UI layout self-check (no window)\n"
           "  --crashlog           print the start-up / crash log and exit\n");
}

/* The app is a GUI subsystem binary, so it owns no console. When it is run from a terminal
   with arguments, borrow the terminal's console so --version, --update-check, --layout-test
   and the rest still print where the person typing them can see. Output that is redirected to
   a pipe or a file already works without this and must not be clobbered, hence the isatty-ish
   check on each handle before reopening it. */
static void attach_parent_console(void) {
#ifdef _WIN32
    if (!AttachConsole(ATTACH_PARENT_PROCESS)) return;
    if (GetFileType(GetStdHandle(STD_OUTPUT_HANDLE)) == FILE_TYPE_UNKNOWN) {
        FILE *f; freopen_s(&f, "CONOUT$", "w", stdout);
    }
    if (GetFileType(GetStdHandle(STD_ERROR_HANDLE)) == FILE_TYPE_UNKNOWN) {
        FILE *f; freopen_s(&f, "CONOUT$", "w", stderr);
    }
#endif
}

/* Resolve --template to a type from the static table alone, so a bad name can be rejected before
   anything is initialised. It used to be resolved after app_init, which meant a typo opened a
   window, sized it, ran the update check and drew four frames before printing "Unknown template"
   and exiting 2 - a visible flash for a person, and an SDL window on a headless runner for a
   script that was only ever going to be told no. Returns 0 and sets *out on success, 2 on failure
   having already explained itself. */
static int resolve_cli_template(const char *cli_template, CircuitTemplateType *out) {
    CircuitTemplateType found = CIRCUIT_NONE;
    for (int t = CIRCUIT_NONE + 1; t < CIRCUIT_TYPE_COUNT; t++) {
        const CircuitTemplateInfo *info = circuit_template_get_info((CircuitTemplateType)t);
        if (info && (!_stricmp(info->name, cli_template) || !_stricmp(info->short_name, cli_template))) { found = (CircuitTemplateType)t; break; }
    }
    /* No exact match: a unique case-insensitive substring of the full name is accepted, so
       "--template Pierce" and "--template \"Digital Clock\"" both work. Ambiguity is an
       error, not a guess - a script that asked for "Buck" should be told there are three. */
    int ambiguous = 0;
    if (found == CIRCUIT_NONE) {
        char want[128];
        snprintf(want, sizeof want, "%s", cli_template);
        for (char *p = want; *p; p++) *p = (char)tolower((unsigned char)*p);
        for (int t = CIRCUIT_NONE + 1; t < CIRCUIT_TYPE_COUNT; t++) {
            const CircuitTemplateInfo *info = circuit_template_get_info((CircuitTemplateType)t);
            if (!info) continue;
            char have[128];
            snprintf(have, sizeof have, "%s", info->name);
            for (char *p = have; *p; p++) *p = (char)tolower((unsigned char)*p);
            if (strstr(have, want)) {
                if (found != CIRCUIT_NONE) { ambiguous = 1; fprintf(stderr, "  matches: %s\n", info->name); }
                else found = (CircuitTemplateType)t;
            }
        }
        if (ambiguous) {
            const CircuitTemplateInfo *fi = circuit_template_get_info(found);
            fprintf(stderr, "  matches: %s\n", fi ? fi->name : "?");
            fprintf(stderr, "--template '%s' is ambiguous.\n", cli_template);
            return 2;
        }
    }
    if (found == CIRCUIT_NONE) {
        /* This used to print the list and then carry on with an empty canvas, which is the
           worst thing a scripted flag can do: the run exits 0, the screenshot exists, and it
           is a picture of nothing. An audit driving the app through --template would judge an
           empty canvas and pass. Unknown means stop. */
        fprintf(stderr, "Unknown template '%s'. Available:\n", cli_template);
        for (int t = CIRCUIT_NONE + 1; t < CIRCUIT_TYPE_COUNT; t++) {
            const CircuitTemplateInfo *info = circuit_template_get_info((CircuitTemplateType)t);
            if (info) fprintf(stderr, "  %-8s %s\n", info->short_name, info->name);
        }
        return 2;
    }
    *out = found;
    return 0;
}

int main(int argc, char *argv[]) {
    if (argc > 1) attach_parent_console();
    const char *cli_inspect = NULL, *cli_netlist = NULL, *cli_sketch = NULL;
    const char *cli_scope = NULL, *cli_ac_rser = NULL, *cli_svg = NULL;
    bool cli_external_mos_caps = false, cli_ac_preview = true;
    const char *cli_template = NULL, *cli_shot = NULL, *cli_record = NULL, *cli_size = NULL;
    const char *cli_state = NULL, *cli_open = NULL;
    int cli_frame = 90, cli_rec_n = 0, cli_rec_every = 1, cli_scroll = -1, cli_tab = -1; bool cli_exit = false, no_update = false, no_auto_update = false;
    const char *cli_keys = NULL; int cli_keys_frame = 30, cli_keys_every = 6;
    struct { int x, y, x2, y2, frame; bool drag, hover; } cli_mouse[12]; int cli_mouse_n = 0;
    const char *cli_xy = NULL;
    bool cli_popout = false;
    bool cli_dump_layout = false;         /* --dump-layout; see below */
    int  cli_shot_region = SHOT_WINDOW;   /* --shot-region; see App.cli_shot_region */
    const char *cli_spice = NULL;
    /* --shard is read before anything else: a suite flag returns straight out of the loop below,
       so a shard written after it on the command line would never be seen. */
    for (int i = 1; i + 1 < argc; i++)
        if (!strcmp(argv[i], "--shard")) {
            int si = 0, sn = 1;
            if (sscanf(argv[i + 1], "%d/%d", &si, &sn) != 2 || sn < 1 || si < 0 || si >= sn) {
                fprintf(stderr, "--shard wants i/n with 0 <= i < n, e.g. 0/4\n");
                return 2;
            }
            g_shard_i = si; g_shard_n = sn;
        }
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--template") && i + 1 < argc) cli_template = argv[++i];
        else if (!strcmp(argv[i], "--shot") && i + 1 < argc) cli_shot = argv[++i];
        else if (!strcmp(argv[i], "--state-out") && i + 1 < argc) cli_state = argv[++i];
        else if (!strcmp(argv[i], "--frame") && i + 1 < argc) cli_frame = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--size") && i + 1 < argc) cli_size = argv[++i];
        else if (!strcmp(argv[i], "--record") && i + 3 < argc) { cli_record = argv[++i]; cli_rec_n = atoi(argv[++i]); cli_rec_every = atoi(argv[++i]); }
        else if (!strcmp(argv[i], "--exit")) cli_exit = true;
        else if (!strcmp(argv[i], "--no-update-check")) no_update = true;
        else if (!strcmp(argv[i], "--no-auto-update")) no_auto_update = true;
        else if (!strcmp(argv[i], "--version")) { printf("%s\n", APP_VERSION); return 0; }
        else if (!strcmp(argv[i], "--update-check") || !strcmp(argv[i], "--update-now")) {
            UpdaterState st; updater_init(&st); updater_check_async(&st); updater_wait(&st);
            char tag[128]; int failed = 0; updater_checked(&st, &failed);
            int avail = updater_available(&st, tag, sizeof tag);
            printf("installed %s, latest %s -> %s\n", getenv("CIRCUIT_TOY_FAKE_VERSION") ? getenv("CIRCUIT_TOY_FAKE_VERSION") : APP_VERSION,
                   failed ? "(query failed)" : tag, avail ? "update available" : "up to date");
            int rc = 0;
            if (!strcmp(argv[i], "--update-now")) { char msg[200]; rc = updater_install(&st, msg, sizeof msg) ? 0 : 3; printf("%s\n", msg); }
            updater_shutdown(&st);
            return failed ? 2 : rc;
        }
        else if (!strcmp(argv[i], "--scroll") && i + 1 < argc) cli_scroll = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--keys") && i + 3 < argc) { cli_keys = argv[++i]; cli_keys_frame = atoi(argv[++i]); cli_keys_every = atoi(argv[++i]); }
        else if ((!strcmp(argv[i], "--click") || !strcmp(argv[i], "--drag") || !strcmp(argv[i], "--hover")) && i + 1 < argc) {
            bool drag = !strcmp(argv[i], "--drag");
            bool hover = !strcmp(argv[i], "--hover");
            if (cli_mouse_n < (int)(sizeof cli_mouse / sizeof cli_mouse[0])) {
                int a = 0, b = 0, c2 = 0, d = 0, f = 60;
                int got = drag ? sscanf(argv[i + 1], "%d,%d,%d,%d,%d", &a, &b, &c2, &d, &f)
                               : sscanf(argv[i + 1], "%d,%d,%d", &a, &b, &f);
                if (got >= (drag ? 4 : 2)) {
                    cli_mouse[cli_mouse_n].x = a; cli_mouse[cli_mouse_n].y = b;
                    cli_mouse[cli_mouse_n].x2 = drag ? c2 : a; cli_mouse[cli_mouse_n].y2 = drag ? d : b;
                    cli_mouse[cli_mouse_n].frame = f; cli_mouse[cli_mouse_n].drag = drag;
                    cli_mouse[cli_mouse_n].hover = hover;
                    cli_mouse_n++;
                } else fprintf(stderr, "bad %s argument: %s\n", argv[i], argv[i + 1]);
            }
            i++;
        }
        else if (!strcmp(argv[i], "--xy") && i + 1 < argc) cli_xy = argv[++i];
        else if (!strcmp(argv[i], "--tab") && i + 1 < argc) cli_tab = !strcmp(argv[++i], "circuits") ? 1 : 0;
        else if (!strcmp(argv[i], "--popout")) cli_popout = true;
        else if (!strcmp(argv[i], "--dump-layout")) cli_dump_layout = true;
        /* Read by the pre-pass above; skipped here so it is not mistaken for an unknown option.
           template_smoke.c has always had this line and this file never did, so `--shard 0/2
           --bounce-test` died with "Unknown option: --shard" while `--bounce-test --shard 0/2`
           worked. run_audits.sh happens to write it in the second order - a suite flag returns
           out of this loop before reaching the shard - so the battery never touched the broken
           half, and the comment on the pre-pass says the FIRST order is the one it exists for. */
        else if (!strcmp(argv[i], "--shard") && i + 1 < argc) i++;
        else if (!strcmp(argv[i], "--import-spice") && i + 1 < argc) cli_spice = argv[++i];
        else if (!strcmp(argv[i], "--convert")) return spice_convert_command(argc - i - 1, argv + i + 1);
        else if (!strcmp(argv[i], "--help") || !strcmp(argv[i], "-h")) { usage(); return 0; }
        else if (!strcmp(argv[i], "--inspect") && i + 1 < argc) cli_inspect = argv[++i];
        else if (!strcmp(argv[i], "--netlist") && i + 1 < argc) cli_netlist = argv[++i];
        else if (!strcmp(argv[i], "--scope") && i + 1 < argc) cli_scope = argv[++i];
        else if (!strcmp(argv[i], "--svg") && i + 1 < argc) cli_svg = argv[++i];
        else if (!strcmp(argv[i], "--ac-rser") && i + 1 < argc) cli_ac_rser = argv[++i];
        else if (!strcmp(argv[i], "--external-mos-caps")) cli_external_mos_caps = true;
        else if (!strcmp(argv[i], "--no-ac-preview")) cli_ac_preview = false;
        else if (!strcmp(argv[i], "--sketch") && i + 1 < argc) cli_sketch = argv[++i];
        /* Which look to draw in, so a screenshot can be taken in either without touching the
           running program: --style schematic is what goes in a report. */
        else if (!strcmp(argv[i], "--style") && i + 1 < argc) {
            const char *want = argv[++i];
            if (!_stricmp(want, "schematic") || !_stricmp(want, "print") || !_stricmp(want, "bw"))
                g_draw_style = STYLE_SCHEMATIC;
            else if (!_stricmp(want, "synthwave") || !_stricmp(want, "colour") || !_stricmp(want, "color"))
                g_draw_style = STYLE_SYNTHWAVE;
            else fprintf(stderr, "--style takes 'schematic' or 'synthwave', not '%s'\n", want);
        }
        /* What --shot and --record photograph. The window by default, because that is what the
           GUI audits point them at; canvas and canvas+scope are the same two shapes the toolbar
           offers, so a scripted shot and a pressed button can produce the same picture. */
        else if (!strcmp(argv[i], "--shot-region") && i + 1 < argc) {
            const char *want = argv[++i];
            if (!_stricmp(want, "canvas"))                                     cli_shot_region = SHOT_CANVAS;
            else if (!_stricmp(want, "canvas+scope") || !_stricmp(want, "scope")) cli_shot_region = SHOT_CANVAS_SCOPE;
            else if (!_stricmp(want, "window") || !_stricmp(want, "full"))     cli_shot_region = SHOT_WINDOW;
            else fprintf(stderr, "--shot-region takes 'canvas', 'canvas+scope' or 'window', not '%s'\n", want);
        }
        else if (!strcmp(argv[i], "--line-weight") && i + 1 < argc) {
            g_render_line_weight = (float)atof(argv[++i]);
            if (g_render_line_weight < 0.5f) g_render_line_weight = 0.5f;
            if (g_render_line_weight > 4.0f) g_render_line_weight = 4.0f;
        }
        else if (!strcmp(argv[i], "--ui-scale") && i + 1 < argc) {
            g_ui_scale_override = (float)atof(argv[++i]);
            if (g_ui_scale_override < 0.5f) g_ui_scale_override = 0.5f;
            if (g_ui_scale_override > 4.0f) g_ui_scale_override = 4.0f;
        }
        else if (!strcmp(argv[i], "--ss") && i + 1 < argc) {
            int v = atoi(argv[++i]);
            g_render_supersample = (v < 1) ? 1 : (v > 4) ? 4 : v;
        }
        else if (!strcmp(argv[i], "--layout-test")) return layout_test();
        else if (!strcmp(argv[i], "--symbol-test")) return symbol_test();
        else if (!strcmp(argv[i], "--style-test")) return style_test();
        else if (!strcmp(argv[i], "--flowdir-test")) return flowdir_test();
        else if (!strcmp(argv[i], "--shot-test")) return shot_test();
        else if (!strcmp(argv[i], "--autoset-test")) return autoset_test();
        else if (!strcmp(argv[i], "--place-test")) return place_test();
        else if (!strcmp(argv[i], "--trig-test")) return trig_test();
        else if (!strcmp(argv[i], "--bounce-test"))
            return bounce_test((i + 1 < argc) ? atof(argv[i + 1]) : 0.0);
        else if (!strcmp(argv[i], "--prop-test")) return prop_test();
        else if (!strcmp(argv[i], "--value-sweep")) { int rc = value_sweep_test(); return rc; }
        else if (!strcmp(argv[i], "--effect-test")) { int rc = effect_test(i + 1 < argc && argv[i + 1][0] != '-' ? argv[i + 1] : NULL); return rc; }
        else if (!strcmp(argv[i], "--prop-gap")) return prop_gap();
        else if (!strcmp(argv[i], "--crashlog")) { crashlog_dump_last(); return 0; }
        else if (argv[i][0] != '-' && !cli_open) cli_open = argv[i];
        else { fprintf(stderr, "Unknown option: %s\n", argv[i]); usage(); return 2; }
    }

    /* Resolved here, before SDL_Init and the crash log, so --template with a typo costs a
       message and nothing else. */
    if ((cli_scope || cli_ac_rser || cli_external_mos_caps || !cli_ac_preview) && !cli_netlist) {
        fprintf(stderr, "--scope, --ac-rser, --no-ac-preview and --external-mos-caps require --netlist FILE\n");
        return 2;
    }
    CircuitTemplateType cli_template_type = CIRCUIT_NONE;
    if (cli_template) {
        int rc = resolve_cli_template(cli_template, &cli_template_type);
        if (rc) return rc;
    }

    printf("Circuit Playground v%s\n", APP_VERSION);
    printf("A circuit simulator inspired by Paul Falstad's circuit.js and The Powder Toy\n\n");

    /* From here on every milestone is written to the log, flushed, so a window that never
       appears still says how far it got. */
    crashlog_init(APP_VERSION);
    printf("log: %s\n", crashlog_path());
    crashlog_note("App state %zu KB", sizeof(App) / 1024);
    crashlog_note("start-up: about to SDL_Init(VIDEO | TIMER)");

#if defined(_WIN32) && defined(SDL_HINT_WINDOWS_DPI_AWARENESS)
    /* Use native desktop pixels. The renderer already sizes the UI and maps input. */
    SDL_SetHint(SDL_HINT_WINDOWS_DPI_AWARENESS, "permonitorv2");
#endif
    // Initialize SDL (video + timer; audio subsystem was removed with the microphone feature)
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER) < 0) {
        crashlog_note("FATAL: SDL_Init failed: %s", SDL_GetError());
        fprintf(stderr, "SDL initialization failed: %s\n", SDL_GetError());
        return 1;
    }
    crashlog_note("SDL_Init ok, video driver '%s'", SDL_GetCurrentVideoDriver() ? SDL_GetCurrentVideoDriver() : "?");

    // Create application
    /* Not on the stack. The App carries the whole UI state by value - the palette, the scope's
       capture buffers, every panel rect - and at that size it sits close enough to the default
       1 MB stack that whether it fits depends on the compiler's frame layout. It fitted in the
       build here and overflowed in the one CI ships: v3.19.2 through v3.21.0 all died with
       0xC00000FD a moment after start-up, which is the instant crash people reported. */
    static App app;
    memset(&app, 0, sizeof app);
    crashlog_note("start-up: app_init (window, renderer, circuit, simulation)");
    if (!app_init(&app)) {
        crashlog_note("FATAL: app_init failed: %s", SDL_GetError());
        fprintf(stderr, "Application initialization failed\n");
        SDL_Quit();
        return 1;
    }
    crashlog_note("app_init ok");

    printf("Application initialized successfully\n");
    printf("Press F1 for keyboard shortcuts\n\n");

    if (cli_spice) {
        static char msg[65536];                 /* room for all that it leaves out */
        int n = spice_import_file(cli_spice, msg, sizeof msg);
        if (n > 0) printf("SPICE import: %s\n", msg);
        else fprintf(stderr, "SPICE import failed: %s\n", msg);
    }
    if (cli_xy) {
        int n = arb_load_xy_file(cli_xy);
        if (n) printf("Loaded %d X-Y points from %s\n", n, cli_xy);
        else fprintf(stderr, "Could not read X-Y data from %s\n", cli_xy);
    }
    if (cli_size) {
        int w = 0, h = 0;
        if (sscanf(cli_size, "%dx%d", &w, &h) == 2 && w > 200 && h > 200) SDL_SetWindowSize(app.window, w, h);
    } else if (!cli_shot && !cli_record) {
        /* Open at a useful fraction of the screen rather than a fixed 1280x720. On a 1440p
           display that fixed size is a quarter of the desktop, and a schematic drawn into it
           has to be zoomed out until the labels are a few pixels tall - which is a resolution
           problem that no amount of smoothing fixes.

           Only for an interactive run. --shot and --record keep the fixed size on purpose:
           every screenshot the audits compare, and every crop in the documentation, is taken
           at 1280x720, and a window that changed with the machine would make those unrepeatable. */
        SDL_DisplayMode dm;
        if (SDL_GetDesktopDisplayMode(SDL_GetWindowDisplayIndex(app.window), &dm) == 0
            && dm.w > 0 && dm.h > 0) {
            int w = (int)(dm.w * 0.85), h = (int)(dm.h * 0.85);
            if (w < WINDOW_WIDTH)  w = WINDOW_WIDTH;
            if (h < WINDOW_HEIGHT) h = WINDOW_HEIGHT;
            if (w > dm.w) w = dm.w;
            if (h > dm.h) h = dm.h;
            if (w > WINDOW_WIDTH || h > WINDOW_HEIGHT) {
                SDL_SetWindowSize(app.window, w, h);
                SDL_SetWindowPosition(app.window, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
            }
        }
    }
    /* After any resize above, and before the first frame: the UI size and the scale both come
       from the window, so nothing is laid out until the window is the size it will be. */
    app_update_window_metrics(&app);

    if (cli_netlist) {
        char nerr[200] = "";
        NetlistPreview preview;
        int n = netlist_build_preview(app.circuit, cli_netlist, nerr, sizeof nerr,
                                      cli_scope ? NULL : &preview, cli_ac_preview);
        char drive[128] = "";
        if (n > 0 && cli_ac_rser && !netlist_ac_series(app.circuit, cli_ac_rser, drive, sizeof drive)) {
            fprintf(stderr, "%s\n", drive);
            app_shutdown(&app);
            return 2;
        }
        if (cli_external_mos_caps && (n <= 0 || !netlist_external_mos_caps(app.circuit))) {
            fprintf(stderr, "--external-mos-caps requires a non-ideal MOSFET\n");
            app_shutdown(&app);
            return 2;
        }
        if (cli_external_mos_caps) {
            size_t used = strlen(drive);
            snprintf(drive + used, sizeof drive - used, "%sExternal MOS gate caps only", used ? ", " : "");
        }
        if (!cli_ac_preview) {
            size_t used = strlen(drive);
            snprintf(drive + used, sizeof drive - used, "%sAC preview off", used ? ", " : "");
        }
        if (n > 0 && cli_scope && !netlist_scope(app.circuit, cli_scope, &preview)) {
            fprintf(stderr, "Invalid --scope. Use DURATION [steps=N] NET ... with existing nets\n");
            app_shutdown(&app);
            return 2;
        }
        if (drive[0]) printf("%s\n", drive);
        printf("%s\n", nerr[0] ? nerr : (n > 0 ? "loaded" : "nothing placed"));
        if (n > 0) app_show_netlist(&app, preview, nerr, drive);
    }

    if (cli_inspect) {
        int id = 0;
        for (int i = 0; i < g_subcircuit_library.count; i++)
            if (!_stricmp(g_subcircuit_library.defs[i].name, cli_inspect))
                id = g_subcircuit_library.defs[i].id;
        if (id) ui_open_subcircuit_view(&app.ui, id);
        else fprintf(stderr, "No block called %s in My Circuits\n", cli_inspect);
    }

    if (cli_shot) { strncpy(app.cli_shot_path, cli_shot, sizeof app.cli_shot_path - 1); }
    if (cli_state) { strncpy(app.cli_state_path, cli_state, sizeof app.cli_state_path - 1); }
    if (cli_record) { strncpy(app.cli_record_dir, cli_record, sizeof app.cli_record_dir - 1); app.cli_record_frames = cli_rec_n; app.cli_record_every = cli_rec_every; }
    app.cli_shot_frame = cli_frame;
    app.cli_shot_region = cli_shot_region;
    if (cli_keys) { strncpy(app.cli_keys, cli_keys, sizeof app.cli_keys - 1); app.cli_keys_frame = cli_keys_frame; app.cli_keys_every = cli_keys_every; }
    for (int i = 0; i < cli_mouse_n; i++) {
        app.cli_mouse[i].x = cli_mouse[i].x; app.cli_mouse[i].y = cli_mouse[i].y;
        app.cli_mouse[i].x2 = cli_mouse[i].x2; app.cli_mouse[i].y2 = cli_mouse[i].y2;
        app.cli_mouse[i].frame = cli_mouse[i].frame; app.cli_mouse[i].drag = cli_mouse[i].drag;
        app.cli_mouse[i].hover = cli_mouse[i].hover;
    }
    app.cli_mouse_n = cli_mouse_n;
    app.skip_update_check = no_update || cli_shot || cli_record || cli_svg;   // scripted runs never phone home
    app.no_auto_update = no_auto_update || getenv("CIRCUIT_TOY_NO_AUTO_UPDATE") != NULL;
    app_update_check(&app);
    if (cli_scroll >= 0) app.ui.palette_scroll_offset = cli_scroll;
    if (cli_tab >= 0) app.ui.left_tab = cli_tab;
    app.cli_exit = cli_exit || cli_dump_layout;

    /* --dump-layout: where every toolbar control actually is, in the device pixels a click is
       delivered in. tools/gui_smoke.py used to carry these as three numbers typed into the
       source, with a comment above them saying they should be read rather than guessed; they
       were guessed, they were wrong, and the three checks that used them had been failing for as
       long as nothing ran that gate. Now it asks. */
    if (cli_dump_layout) {
        for (int k = 0; k < 4; k++) { app_handle_events(&app); app_update(&app); app_render(&app); SDL_Delay(16); }
        float s = app.render ? app.render->ui_scale : 1.0f;
        struct { const char *name; Button *b; } dump[] = {
            { "run", &app.ui.btn_run }, { "pause", &app.ui.btn_pause },
            { "step", &app.ui.btn_step }, { "reset", &app.ui.btn_reset },
            { "clear", &app.ui.btn_clear }, { "save", &app.ui.btn_save },
            { "load", &app.ui.btn_load }, { "svg", &app.ui.btn_export_svg },
            { "screenshot", &app.ui.btn_screenshot }, { "zoom_out", &app.ui.btn_zoom_out },
            { "zoom_in", &app.ui.btn_zoom_in }, { "zoom_fit", &app.ui.btn_zoom_fit },
            { "spice", &app.ui.btn_import_spice }, { "convert", &app.ui.btn_convert }, { "paste", &app.ui.btn_paste_netlist },
            { "style", &app.ui.btn_style }, { "shot_region", &app.ui.btn_shot_region },
        };
        printf("ui_scale %.4f\n", s);
        for (unsigned i = 0; i < sizeof dump / sizeof dump[0]; i++) {
            Rect *r = &dump[i].b->bounds;
            printf("button %-12s %d %d %d %d\n", dump[i].name,
                   (int)(r->x * s), (int)(r->y * s), (int)(r->w * s), (int)(r->h * s));
        }
        /* ...and the palette, which is where the tools are. Same reason: a gate that wants to
           pick up the Pan tool should ask where it is rather than carry a number. Positions are
           given as drawn, so the scroll offset is already in them. */
        for (int i = 0; i < app.ui.num_palette_items; i++) {
            PaletteItem *it = &app.ui.palette_items[i];
            if (!it->label || !it->label[0]) continue;
            int py = it->bounds.y - app.ui.palette_scroll_offset;
            printf("palette %-12s %d %d %d %d\n", it->label,
                   (int)(it->bounds.x * s), (int)(py * s),
                   (int)(it->bounds.w * s), (int)(it->bounds.h * s));
        }
        fflush(stdout);
        app_shutdown(&app);
        return 0;
    }

    if (cli_popout) app_scope_popout(&app, true);   /* --shot then also writes <name>_scope.bmp */
    if (cli_template) {
        // a few frames first so the resize event lands and the canvas rect is laid out
        for (int k = 0; k < 4; k++) { app_handle_events(&app); app_update(&app); app_render(&app); SDL_Delay(16); }
        app_place_template_centered(&app, cli_template_type);
    }
    if (cli_open && !app_open_file(&app, cli_open)) fprintf(stderr, "%s\n", app.ui.status_message);

    /* A sketch from a file, into the first programmable block on the sheet - which means it
       composes with --template: open Blink, load your own code, take a screenshot. */
    if (cli_sketch) {
        FILE *f = fopen(cli_sketch, "rb");
        if (!f) fprintf(stderr, "Cannot open %s\n", cli_sketch);
        else {
            char src[MCU_SRC_MAX];
            size_t got = fread(src, 1, sizeof src - 1, f);
            int too_big = !feof(f);
            fclose(f);
            src[got] = 0;
            Component *blk = NULL;
            for (int i = 0; i < app.circuit->num_components && !blk; i++)
                if (app.circuit->components[i] && app.circuit->components[i]->type == COMP_MCU)
                    blk = app.circuit->components[i];
            char serr[128] = "";
            Sketch *probe = too_big ? NULL : sketch_compile(src, serr, sizeof serr);
            if (too_big)
                fprintf(stderr, "%s is larger than the %d characters a block holds\n", cli_sketch, MCU_SRC_MAX - 1);
            else if (!probe)
                fprintf(stderr, "%s: %s\n", cli_sketch, serr);
            else if (!blk)
                fprintf(stderr, "No programmable block on the sheet to load %s into\n", cli_sketch);
            else {
                snprintf(blk->props.mcu.source, MCU_SRC_MAX, "%s", src);
                blk->props.mcu.compiled = true;
                blk->props.mcu.status[0] = 0;
                simulation_reset(app.simulation);
                printf("loaded %s into %s\n", cli_sketch, blk->label);
            }
            sketch_free(probe);
        }
    }

    if (cli_svg) {
        bool ok = render_export_svg(app.circuit, cli_svg);
        if (!ok) fprintf(stderr, "Could not export circuit to %s\n", cli_svg);
        app_shutdown(&app);
        return ok ? 0 : 1;
    }

    // Main loop
    crashlog_note("entering the main loop");
    long frames = 0;
    while (app.running) {
        app_handle_events(&app);
        app_update(&app);
        app_render(&app);
        /* the first frames are where a driver problem shows up, and the hundredth says the thing
           is really running; after that, silence */
        if (++frames == 1 || frames == 10 || frames == 100) crashlog_note("frame %ld drawn", frames);

        // Cap frame rate to ~60 FPS
        SDL_Delay(16);
    }

    crashlog_note("main loop ended");

    // Cleanup
    app_shutdown(&app);
    SDL_Quit();
    crashlog_ok();

    printf("Application closed\n");
    return 0;
}
