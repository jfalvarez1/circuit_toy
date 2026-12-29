/**
 * Circuit Playground - Main Entry Point
 * A circuit simulator inspired by The Powder Toy
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <SDL.h>
#include <SDL_main.h>
#include "app.h"
#include "crew.h"
#include "logic.h"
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
#include "study.h"
#include "steady.h"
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
                static ProbeRange tr[MAX_HISTORY];
                int hn = simulation_get_history(sim, ui->scope_channels[0].probe_idx, th, tv, MAX_HISTORY);
                simulation_get_ranges(sim, ui->scope_channels[0].probe_idx, tr, MAX_HISTORY);
                const ProbeRange seen = probe_range_over(th, tv, tr, hn);
                if (hn) { lo = seen.low; hi = seen.high; }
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
                /* as it is drawn, with what happened between the samples */
                const ProbeRange all = probe_range_over(NULL, ui->scope_capture_values[ch], ui->scope_capture_range[ch], n);
                const double vlo = all.low, vhi = all.high;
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
            if (pr == PROP_PROBE_NAME || pr == PROP_NET_NAME) continue;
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
enum { EFFECT_STEPS = 80, EFFECT_DRIVES = 6, EFFECT_HOLDS = 4, EFFECT_NODES = 24 };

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
        /* A slow sine about 2 V, one of 30 V behind 5 ohm, one of 10 kV behind 10 kohm, and a slow one of 300 V. The
           last pulls a relay in and lets it go: before it, only a burnt out resistor on this bench ever did. */
        src->props.ac_voltage.offset = drive == 0 ? 2 : 0;
        src->props.ac_voltage.amplitude = drive == 0 ? 2 : drive == 3 ? 1e4 : drive == 5 ? 300 : 30;
        src->props.ac_voltage.frequency = drive == 0 || drive == 5 ? 10 : 1000;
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
typedef enum { EFFECT_NOTHING, EFFECT_LIGHT, EFFECT_HEAT, EFFECT_MODEL, EFFECT_ROW, EFFECT_SWITCH } EffectKind;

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
    COMP_VARACTOR, COMP_PHOTODIODE, COMP_LED, COMP_LED_ARRAY, COMP_LED_MATRIX, COMP_7SEG_DISPLAY, COMP_14SEG_DISPLAY, COMP_OPTOCOUPLER, COMP_NPN_BJT, COMP_PNP_BJT,
    COMP_NMOS, COMP_PMOS, COMP_MOS_BSIM3, COMP_NJFET, COMP_PJFET, COMP_SCR, COMP_LOAD_HP, COMP_NPN_DARLINGTON, COMP_PNP_DARLINGTON, COMP_UJT, COMP_OTA,
    COMP_555_TIMER,
};

static int effect_follows(const char *name, const char *what, ComponentType ct, const ComponentType *list, size_t n, bool does) {
    bool should = false;
    for (size_t i = 0; i < n; i++) should |= list[i] == ct;
    if (does == should) return 0;
    printf("[FAIL] effect %-20s %s the %s, and %s\n", name, does ? "follows" : "does not follow", what,
           should ? "it is written down as one that does" : "it is not written down as one that does");
    return 1;
}

/* Non-visual toggles in Properties (besides the ideal/real model toggle) that must move the circuit. */
static bool effect_is_switch(int pr) {
    switch (pr) {
        case PROP_DISPLAY_COMMON: case PROP_DECODER_CODES: case PROP_DECODER_OUTPUTS:
        case PROP_OPAMP_R2R: case PROP_BATT_CHEMISTRY: case PROP_MOS_TYPE: case PROP_MOS_GATE_CAPS:
        case PROP_LED_COLOR: case PROP_LED_ARRAY_COLOR: case PROP_SWITCH_AT_ZERO:
            return true;
        default: return false;
    }
}

static bool effect_switch(Component *p, int pr) {
    switch (pr) {
        case PROP_DISPLAY_COMMON: case PROP_DECODER_CODES: case PROP_DECODER_OUTPUTS:
            return app_toggle_digit(p, pr) != NULL;
        case PROP_OPAMP_R2R:
            if (!component_is_opamp(p->type)) return false;
            p->props.opamp.rail_to_rail = !p->props.opamp.rail_to_rail;
            return true;
        case PROP_BATT_CHEMISTRY:
            if (p->type != COMP_BATTERY) return false;
            p->props.battery.chemistry = (p->props.battery.chemistry + 1) % BATT_CHEMISTRY_COUNT;
            p->props.battery.c_rating = 0;
            p->props.battery.cell_capacity_mah = 0;
            component_battery_refresh(p);
            return true;
        case PROP_MOS_TYPE:
            if (p->type == COMP_MOS_BSIM3) {
                p->props.bsim3.pmos = !p->props.bsim3.pmos;
                if (p->props.bsim3.card.VTH0 != BSIM3_UNSET) p->props.bsim3.card.VTH0 *= -1;
                p->props.bsim3.gate_vto *= -1;
                return true;
            }
            if (p->type == COMP_NMOS || p->type == COMP_PMOS) {
                p->props.mosfet.vth = -p->props.mosfet.vth;
                return true;
            }
            return false;
        case PROP_MOS_GATE_CAPS:
            if (p->type != COMP_NMOS && p->type != COMP_PMOS) return false;
            p->props.mosfet.external_gate_caps = !p->props.mosfet.external_gate_caps;
            return true;
        case PROP_LED_COLOR:
            if (p->type != COMP_LED) return false;
            p->props.led.color = (p->props.led.color + 1) % LED_COLOR_COUNT;
            component_update_led_color(p);
            return true;
        case PROP_LED_ARRAY_COLOR:
            if (p->type != COMP_LED_ARRAY) return false;
            p->props.led_array.color = (p->props.led_array.color + 1) % LED_COLOR_COUNT;
            component_update_led_color(p);
            return true;
        case PROP_SWITCH_AT_ZERO:
            if (p->type != COMP_ANALOG_SWITCH) return false;
            p->props.analog_switch.at_zero = !p->props.analog_switch.at_zero;
            return true;
        default: return false;
    }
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

/* The app shows a recorded cycle in place of a circuit that has settled, until something is changed. What a change is it
   reads from a list of settings written by hand (src/steady.c), so each setting that moves the circuit has to be on it. */
static int effect_slept_through;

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
            static Simulation none;
            const uint64_t was = steady_fingerprint(c, &none);
            bool change = k >= 0;
            if (change && kind == EFFECT_MODEL) change = effect_flip(part, toggle);
            if (change && kind == EFFECT_SWITCH) change = effect_switch(part, row);
            if (change && kind == EFFECT_ROW) {
                memset(in, 0, sizeof *in);
                in->selected_component = part;
                in->editing_property = true;
                in->editing_prop_type = (PropertyType)row;
                snprintf(in->input_buffer, sizeof in->input_buffer, "%s", values[k]);
                change = input_apply_property_edit(in, part);
            }
            if (k >= 0 && change) *taken = true;
            const bool slept = k >= 0 && change && kind != EFFECT_LIGHT && kind != EFFECT_HEAT && !steady_always_solved(ct) &&
                               steady_fingerprint(c, &none) == was;
            if (k < 0 || change) {
                if (k >= 0 && kind == EFFECT_LIGHT) g_environment.light_level = 1;
                if (k >= 0 && kind == EFFECT_HEAT) g_environment.temperature = heat + 60;
                effect_run(c, part, dt, k < 0 ? base : &run);
                g_environment.light_level = light, g_environment.temperature = heat;
                if (k >= 0) seen = effect_moved(base, &run);
                if (seen && slept) {
                    printf("[FAIL] effect %-20s %s %d moves the circuit, and a recorded cycle would play on\n",
                           component_get_info(ct)->name, kind == EFFECT_MODEL ? "its model toggle" : kind == EFFECT_SWITCH ? "its switch" : "property",
                           kind == EFFECT_MODEL ? toggle : row);
                    effect_slept_through++;
                }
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
                if (effect_is_switch(pr)) {
                    toggles++;
                    if (!effect_seen((ComponentType)ct, home[ct], plain, EFFECT_SWITCH, toggle, side != 0, in, pr, &taken)) {
                        printf("[FAIL] effect %-20s its switch %d changes nothing%s\n", info->name, pr, side ? " (other model)" : "");
                        dead++;
                    }
                }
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
    dead += effect_slept_through;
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

/* Two texts of the panel on top of each other: the name of a probe was once drawn over the panel's own title. */
static int panel_texts_test(UIState *ui, SDL_Renderer *ren, InputState *in, const Component *part, const char *what) {
    static UiTextRecord said;
    int hits = 0;
    said.count = 0;
    ui_record_texts(&said);
    ui_render_properties(ui, ren, (Component *)part, in);
    ui_record_texts(NULL);
    for (int i = 0; i < said.count; i++)
        for (int k = 0; k < i; k++) {
            const Rect *a = &said.text[i].at, *b = &said.text[k].at;
            if (a->x + a->w <= b->x + 1 || b->x + b->w <= a->x + 1 || a->y + a->h <= b->y + 1 || b->y + b->h <= a->y + 1) continue;
            if (!hits++) printf("[FAIL] prop  the panel of %s draws '%s' over '%s'\n", what, said.text[i].text, said.text[k].text);
        }
    if (said.count < 2) { printf("[FAIL] prop  the panel of %s says nothing\n", what); hits++; }
    return hits != 0;
}

/* With nothing selected the panel shows what the solver is asked for. Every row has to be there, also beside a paused
   capture, and what is typed into it has to land, or be refused with a reason. */
static int circuit_settings_test(UIState *ui, SDL_Renderer *ren, InputState *in) {
    int fails = 0;
    static const PropertyType rows[] = { PROP_CIRCUIT_ACCURACY, PROP_CIRCUIT_TOLERANCE, PROP_CIRCUIT_MAX_STEP };
    for (int paused = 0; paused < 2; paused++) {
        memset(in, 0, sizeof *in);
        ui->preview_summary.active = paused;
        ui->properties_scroll_offset = 0;
        ui->num_properties = 0;
        const int cut = ui_labels_cut;
        ui_render_properties(ui, ren, NULL, in);
        for (int r = 0; r < 3; r++) {
            int click = 0;
            for (int i = 0; i < ui->num_properties; i++) {
                const Rect *b = &ui->properties[i].bounds;
                if (ui->properties[i].prop_type == (int)rows[r])
                    click = ui_handle_click(ui, b->x + b->w / 2, b->y + b->h / 2, true);
            }
            if (click != UI_ACTION_PROP_EDIT + (int)rows[r]) {
                printf("[FAIL] prop  nothing selected%s: setting %d of the circuit has no row to click\n",
                       paused ? ", a paused capture" : "", r + 1);
                fails++;
            }
        }
        if (ui_labels_cut != cut) { printf("[FAIL] prop  a setting of the circuit has its label cut off\n"); fails++; }
    }
    ui->preview_summary.active = false;
    Probe probe = { .id = 1, .label = "Vout" };
    const Node net = { .id = 1, .name = "VCC" };
    fails += panel_texts_test(ui, ren, in, NULL, "nothing");
    ui->selected_probe = &probe;
    fails += panel_texts_test(ui, ren, in, NULL, "a probe");
    ui->selected_probe = NULL;
    ui->selected_net = &net;
    ui->selected_net_places = 2;
    fails += panel_texts_test(ui, ren, in, NULL, "a net");
    ui->selected_net = NULL;

    static const struct { PropertyType row; const char *typed; double want; } cases[] = {   /* want < 0: refused */
        { PROP_CIRCUIT_TOLERANCE, "1e-5", 1e-5 }, { PROP_CIRCUIT_TOLERANCE, "100u", 1e-4 }, { PROP_CIRCUIT_TOLERANCE, "0.01", 0.01 },
        { PROP_CIRCUIT_TOLERANCE, "0.5", -1 }, { PROP_CIRCUIT_TOLERANCE, "1n", -1 }, { PROP_CIRCUIT_TOLERANCE, "", -1 },
        { PROP_CIRCUIT_TOLERANCE, "low", -1 }, { PROP_CIRCUIT_TOLERANCE, "-0.001", -1 }, { PROP_CIRCUIT_TOLERANCE, "nan", -1 },
        { PROP_CIRCUIT_MAX_STEP, "2u", 2e-6 }, { PROP_CIRCUIT_MAX_STEP, "5e-9", 5e-9 }, { PROP_CIRCUIT_MAX_STEP, "50 us", 5e-5 },
        { PROP_CIRCUIT_MAX_STEP, "Auto", 0 }, { PROP_CIRCUIT_MAX_STEP, " auto ", 0 }, { PROP_CIRCUIT_MAX_STEP, "", 0 }, { PROP_CIRCUIT_MAX_STEP, "0", 0 },
        { PROP_CIRCUIT_MAX_STEP, "1p", -1 }, { PROP_CIRCUIT_MAX_STEP, "-1u", -1 }, { PROP_CIRCUIT_MAX_STEP, "short", -1 }, { PROP_CIRCUIT_MAX_STEP, "inf", -1 },
    };
    for (unsigned k = 0; k < sizeof cases / sizeof cases[0]; k++) {
        Circuit *c = circuit_create();
        if (!c) return fails + 1;
        const bool step = cases[k].row == PROP_CIRCUIT_MAX_STEP;
        circuit_set_tolerance(c, 3e-4);
        circuit_set_longest_step(c, 7e-6);
        c->modified = false;
        memset(in, 0, sizeof *in);
        in->editing_property = true;
        in->editing_prop_type = cases[k].row;
        snprintf(in->input_buffer, sizeof in->input_buffer, "%s", cases[k].typed);
        const bool taken = input_apply_circuit_setting(in, c);
        const double before = step ? 7e-6 : 3e-4, want = cases[k].want < 0 ? before : cases[k].want;
        const double got = step ? c->longest_step : circuit_tolerance(c), other = step ? circuit_tolerance(c) - 3e-4 : c->longest_step - 7e-6;
        bool good = taken == (cases[k].want >= 0) && fabs(got - want) <= 1e-9 * want && fabs(other) < 1e-15 && c->modified == taken;
        if (!taken) good = good && in->refused[0] && in->editing_property && !c->undo_count;
        else {
            good = good && !in->editing_property;
            circuit_undo(c);
            const double back = step ? c->longest_step : circuit_tolerance(c);
            good = good && fabs(back - before) <= 1e-9 * before;
        }
        if (!good) {
            printf("[FAIL] prop  '%s' typed as the %s: %s, now %g, undone or kept %g\n", cases[k].typed, step ? "longest step" : "tolerance",
                   taken ? "taken" : in->refused[0] ? in->refused : "refused without a reason", got, step ? c->longest_step : circuit_tolerance(c));
            fails++;
        }
        circuit_free(c);
    }

    /* The three by name, round and back, and from a tolerance that is none of them. */
    static const char *const names[] = { "Normal", "Precise", "Fast", "Normal" };
    Circuit *c = circuit_create();
    if (!c) return fails + 1;
    for (int k = 0; k < 4; k++) {
        const char *now = circuit_accuracy_name(circuit_tolerance(c));
        if (strcmp(now, names[k])) { printf("[FAIL] prop  click %d on Accuracy gives '%s' instead of %s\n", k, now, names[k]); fails++; }
        circuit_next_accuracy(c);
    }
    circuit_set_tolerance(c, 3e-4);
    if (strcmp(circuit_accuracy_name(circuit_tolerance(c)), "Own")) { printf("[FAIL] prop  a tolerance of 0.0003 has a name\n"); fails++; }
    circuit_next_accuracy(c);
    if (circuit_tolerance(c) != TOLERANCE_USUAL) { printf("[FAIL] prop  Accuracy does not lead back to Normal\n"); fails++; }
    circuit_undo(c);
    if (fabs(circuit_tolerance(c) - 3e-4) > 1e-12) { printf("[FAIL] prop  a click on Accuracy cannot be undone\n"); fails++; }
    circuit_free(c);
    return fails;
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

    int fails = circuit_settings_test(ui, ren, in), rows_total = 0, parts_with_rows = 0, toggles = 0;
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
        ui->num_properties = 0;
        fails += panel_texts_test(ui, ren, in, comp, info->name);

        for (int r = 0; r < rows; r++) {
            int pr = ui->properties[r].prop_type;
            /* the probe name is not a component property: the app applies it to the probe */
            if (pr == PROP_PROBE_NAME || pr == PROP_NET_NAME) continue;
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
        { UI_ACTION_CONVERT, "convert" }, { UI_ACTION_FLOW_TOGGLE, "current flow" }, { UI_ACTION_STEP_SETTINGS, "step settings" },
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
        for (int i = 0; i < 601; i++) {
            const double v[MAX_PROBES] = { i < 30 ? 12.0 : 0, i % 100 < 10 ? 2.002 : 1.998, i % 10 < 5 ? 100.0 : 0.0 };
            simulation_record_point(sim, i * 1e-5, v, NULL);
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
/* A lit segment is red. Is there any within two units of (dx, dy) of a part drawn at twice its size in the middle? */
static bool digit_red(const SDL_Surface *surf, float dx, float dy, int turn) {
    float x = turn == 90 ? -dy : turn == 180 ? -dx : turn == 270 ? dy : dx;
    float y = turn == 90 ? dx : turn == 180 ? -dy : turn == 270 ? -dx : dy;
    for (int j = -4; j <= 4; j++)
        for (int i = -4; i <= 4; i++) {
            int px = 200 + (int)lroundf(2 * x) + i, py = 200 + (int)lroundf(2 * y) + j;
            if (px < 0 || py < 0 || px >= surf->w || py >= surf->h) continue;
            const Uint8 *p = (const Uint8 *)surf->pixels + py * surf->pitch + 4 * px;
            if (p[0] > 0xa0 && p[1] < 0x60 && p[2] < 0x60) return true;
        }
    return false;
}

/* Each digit as someone reads it, drawn in three rows of three; and where the 14 segments and their point are, as a data
   sheet names them, across and down the digit. The light has to be there, and nowhere else, whichever way the part is turned. */
static int digit_drawing_test(RenderContext *ctx, const SDL_Surface *surf) {
    static const char *const art[16] = {
        " _ | ||_|", "     |  |", " _  _||_ ", " _  _| _|", "   |_|  |", " _ |_  _|", " _ |_ |_|", " _   |  |",
        " _ |_||_|", " _ |_| _|", " _ |_|| |", "   |_ |_|", " _ |  |_ ", "    _||_|", " _ |_ |_ ", " _ |_ |  " };
    static const struct { int at; float x, y; } seven[7] = {
        {1, .5f, 0}, {5, 1, .25f}, {8, 1, .75f}, {7, .5f, 1}, {6, 0, .75f}, {3, 0, .25f}, {4, .5f, .5f} };
    static const struct { const char *name; float x, y; } starburst[15] = {
        {"a", .5f, 0}, {"b", 1, .25f}, {"c", 1, .75f}, {"d", .5f, 1}, {"e", 0, .75f}, {"f", 0, .25f}, {"g", .28f, .26f}, {"h", .5f, .25f},
        {"j", .72f, .26f}, {"k", .75f, .5f}, {"l", .72f, .74f}, {"m", .5f, .75f}, {"n", .28f, .74f}, {"p", .25f, .5f}, {"DP", 1.17f, 1} };
    static const ComponentType shows[] = { COMP_7SEG_DISPLAY, COMP_HEX_DISPLAY, COMP_BCD_DISPLAY, COMP_14SEG_DISPLAY };
    int wrong = 0, seen = 0;
    ctx->zoom = 2;
    for (size_t t = 0; t < sizeof shows / sizeof shows[0]; t++)
        for (int turn = 0; turn < 360; turn += 90) {
            Component *p = component_create(shows[t], 0, 0);
            const bool star = shows[t] == COMP_14SEG_DISPLAY, inside = shows[t] == COMP_HEX_DISPLAY || shows[t] == COMP_BCD_DISPLAY;
            const float left = inside ? -12.0f : -15.0f, top = star ? -30.0f : inside ? -38.0f : -35.0f;
            SegmentLeds s = {0};
            if (!inside) component_segments(p, &s);
            p->rotation = turn;
            for (int code = 0; code < (star ? 15 : 16); code++) {
                if (inside) p->props.digit_display.segments = (uint8_t)(logic_digit(code, DIGIT_HEX) | (code & 1) << 7);
                else for (int k = 0; k < s.leds; k++)
                    s.amps[k] = (star ? k == code : k == 7 ? code & 1 : logic_digit(code, DIGIT_HEX) >> k & 1) ? .02 : 0;
                SDL_SetRenderDrawColor(ctx->renderer, 0, 0, 0, 255);
                SDL_RenderClear(ctx->renderer);
                render_component(ctx, p);
                SDL_RenderPresent(ctx->renderer);
                for (int k = 0; k < (star ? 15 : 8); k++, seen++) {
                    float x = star ? starburst[k].x : k < 7 ? seven[k].x : 1.17f, y = star ? starburst[k].y : k < 7 ? seven[k].y : 1;
                    bool want = star ? k == code : k < 7 ? art[code][seven[k].at] != ' ' : code & 1;
                    if (digit_red(surf, left + 30 * x, top + 60 * y, turn) == want) continue;
                    if (wrong++ < 6)
                        printf("[FAIL] symbol  %s turned %d, code %d: segment %s is %s\n", component_get_info(shows[t])->name, turn, code,
                               starburst[star ? k : k < 7 ? k : 14].name, want ? "dark" : "lit");
                }
            }
            component_free(p);
        }
    printf("symbol-test: %d segments of 4 displays looked at, %d wrong\n", seen, wrong);
    return wrong;
}

/* What the ink of a symbol says. A lead has to leave every pin: the dot on the pin alone means the lead stops short of
   it. And the outline of a gate, an amplifier or a package has to close: its middle cannot be reached from outside
   without crossing a line, and the room inside is most of the body. The OR gates once had both curves of their nose
   running through the middle, which any check for "draws something" passes. */
enum { INK_SIDE = 1000, INK_ZOOM = 3 };
static int ink_flood(const unsigned char *ink, unsigned char *seen, int start, int want, unsigned char mark, int *reach, int from_x, int from_y) {
    static int queue[INK_SIDE * INK_SIDE];
    int head = 0, tail = 0;
    if (seen[start] || ink[start] != want) return 0;
    seen[start] = mark;
    queue[tail++] = start;
    while (head < tail) {
        int at = queue[head++], x = at % INK_SIDE, y = at / INK_SIDE;
        int away = abs(x - from_x) > abs(y - from_y) ? abs(x - from_x) : abs(y - from_y);
        if (reach && away > *reach) *reach = away;
        for (int j = -1; j <= 1; j++)
            for (int i = -1; i <= 1; i++) {
                if ((!i && !j) || (!want && i && j)) continue;          /* a line one pixel wide holds, slanted or not */
                int u = x + i, v = y + j, to = v * INK_SIDE + u;
                if (u < 0 || v < 0 || u >= INK_SIDE || v >= INK_SIDE || seen[to] || ink[to] != want) continue;
                seen[to] = mark;
                queue[tail++] = to;
            }
    }
    return tail;
}

/* The letters of a net's name have to stand clear of the edge of its tag and in the middle of it, to two rows: one for
   the whole pixel, one for the soft edge of a letter. Capitals sit high in their cell, and once stuck to the edge. */
static int tag_ink_test(void) {
    static const char *name[4] = { "THRES", "OUT", "2/3 V+", "supply" };
    static const float zoom[] = { 1, 1.3f, 1.8f, 2.4f, 3 };
    SDL_Surface *surf = SDL_CreateRGBSurfaceWithFormat(0, INK_SIDE, INK_SIDE, 32, SDL_PIXELFORMAT_RGBA32);
    SDL_Renderer *ren = surf ? SDL_CreateSoftwareRenderer(surf) : NULL;
    RenderContext *view = ren ? render_create(ren) : NULL;
    Circuit *c = circuit_create();
    int wrong = 0, seen = 0;
    for (int i = 0; i < 2; i++) {               /* one lying, one upright: tags on all four sides */
        Component *p = component_create(COMP_RESISTOR, i ? 60.0f : -60.0f, 0);
        p->rotation = 90 * i;
        circuit_add_component(c, p);
    }
    for (int turn = 0; view && turn < 4 * (int)(sizeof zoom / sizeof zoom[0]); turn++) {
        NetTag tag[8];
        int k = turn / 4;
        for (int i = 0; i < 4; i++) {           /* every name gets to every side */
            Node *node = circuit_get_node(c, c->components[i / 2]->node_ids[i % 2]);
            if (node) snprintf(node->name, sizeof node->name, "%s", name[(i + turn) % 4]);
        }
        view->zoom = zoom[k];
        view->offset_x = view->offset_y = INK_SIDE / 2;
        view->canvas_rect = (Rect){ 0, 0, INK_SIDE, INK_SIDE };
        view->show_values = true;
        SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
        SDL_RenderClear(ren);
        render_circuit(view, c);
        SDL_RenderPresent(ren);
        for (int i = 0, n = circuit_net_tags(c, tag, 8); i < n; i++, seen++) {
            int x0, y0, x1, y1, sx, sy, room[2] = { 0, 0 };
            render_world_to_screen(view, tag[i].node->x, tag[i].node->y, &sx, &sy);
            render_world_to_screen(view, tag[i].x0, tag[i].y0, &x0, &y0);
            render_world_to_screen(view, tag[i].x1, tag[i].y1, &x1, &y1);
            for (int end = 0; end < 2; end++)   /* from the edge inwards: past the line, then as far as nothing is drawn */
                for (int y = end ? y1 : y0, went = 0; went < (y1 - y0) / 2; went++, y += end ? -1 : 1) {
                    const Uint8 *row = (const Uint8 *)surf->pixels + y * surf->pitch;
                    int ink = 0, wide = 0;
                    for (int x = x0 + 4; x < x1 - 3; x++) {
                        if (tag[i].side >= 2 && abs(x - sx) <= 1 + (int)zoom[k]) continue;      /* the tip of its stem */
                        ink += row[4 * x] + row[4 * x + 1] + row[4 * x + 2] > 230;
                        wide++;
                    }
                    if (ink > wide * 9 / 10) continue;
                    if (ink) break;
                    room[end]++;
                }
            bool empty = room[0] + room[1] >= (y1 - y0) / 2 * 2;
            if (!empty && room[0] >= 1 && room[1] >= 1 && abs(room[0] - room[1]) <= 2) continue;
            printf("[FAIL] symbol  the name %s at zoom %.1f, side %d, has %d px over it and %d under it in its tag\n", tag[i].node->name, zoom[k], tag[i].side, room[0], room[1]);
            wrong++;
        }
    }
    printf("symbol-test: %d names in their tags looked at, %d wrong\n", seen, wrong);
    circuit_free(c);
    if (view) render_free(view);
    if (ren) destroy_test_renderer(ren);
    if (surf) SDL_FreeSurface(surf);
    return wrong + !seen;
}

static int symbol_ink_test(void) {
    static unsigned char ink[INK_SIDE * INK_SIDE], seen[INK_SIDE * INK_SIDE];
    static const struct { ComponentType type; int least; } closed[] = {        /* square units inside */
        {COMP_AND_GATE, 1200}, {COMP_NAND_GATE, 1200}, {COMP_OR_GATE, 1200}, {COMP_NOR_GATE, 1200}, {COMP_XOR_GATE, 1100}, {COMP_XNOR_GATE, 1100},
        {COMP_NOT_GATE, 350}, {COMP_BUFFER, 400} };
    SDL_Surface *surf = SDL_CreateRGBSurfaceWithFormat(0, INK_SIDE, INK_SIDE, 32, SDL_PIXELFORMAT_RGBA32);
    SDL_Renderer *ren = surf ? SDL_CreateSoftwareRenderer(surf) : NULL;
    if (!ren) { printf("[FAIL] symbol  no renderer for the ink check\n"); if (surf) SDL_FreeSurface(surf); return 1; }
    RenderContext ctx = { .renderer = ren, .zoom = INK_ZOOM, .offset_x = INK_SIDE / 2, .offset_y = INK_SIDE / 2, .canvas_rect = { 0, 0, INK_SIDE, INK_SIDE } };
    int wrong = 0, pins = 0, bodies = 0;
    for (int t = COMP_NONE + 1; t < COMP_TYPE_COUNT; t++) {
        const ComponentTypeInfo *info = component_get_info((ComponentType)t);
        if (!info || !info->name || !info->name[0] || t == COMP_SUBCIRCUIT || t == COMP_TEXT || t == COMP_LABEL) continue;
        Component *c = component_create((ComponentType)t, 0, 0);
        if (!c) continue;
        SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
        SDL_RenderClear(ren);
        render_component(&ctx, c);
        SDL_RenderPresent(ren);
        for (int y = 0; y < INK_SIDE; y++) {
            const Uint8 *row = (const Uint8 *)surf->pixels + y * surf->pitch;
            for (int x = 0; x < INK_SIDE; x++) ink[y * INK_SIDE + x] = row[4 * x] + row[4 * x + 1] + row[4 * x + 2] > 60;
        }
        for (int k = 0; k < c->num_terminals; k++, pins++) {
            float x, y;
            component_get_terminal_pos(c, k, &x, &y);
            int px = INK_SIDE / 2 + (int)lroundf(INK_ZOOM * x), py = INK_SIDE / 2 + (int)lroundf(INK_ZOOM * y), reach = 0;
            if (px < 0 || py < 0 || px >= INK_SIDE || py >= INK_SIDE) continue;
            memset(seen, 0, sizeof seen);
            ink_flood(ink, seen, py * INK_SIDE + px, 1, 1, &reach, px, py);
            if (reach > 5 * INK_ZOOM) continue;          /* the dot has a radius of 3 */
            printf("[FAIL] symbol  %s: nothing is drawn to its pin %d (%s) at (%g, %g)\n", info->name, k, k < info->num_terminals ? info->terminals[k].name : "", x, y);
            wrong++;
        }
        for (size_t k = 0; k < sizeof closed / sizeof closed[0]; k++) {
            if (closed[k].type != (ComponentType)t) continue;
            bodies++;
            memset(seen, 0, sizeof seen);
            ink_flood(ink, seen, 0, 0, 1, NULL, 0, 0);
            int middle = INK_SIDE / 2 * INK_SIDE + INK_SIDE / 2 - 4 * INK_ZOOM;
            bool open = seen[middle];
            int room = open ? 0 : ink_flood(ink, seen, middle, 0, 2, NULL, 0, 0) / (INK_ZOOM * INK_ZOOM);
            if (!open && room >= closed[k].least) continue;
            printf("[FAIL] symbol  %s: %s\n", info->name, open ? "its outline is open" : "lines run through its middle");
            wrong++;
        }
        component_free(c);
    }
    destroy_test_renderer(ren);
    SDL_FreeSurface(surf);
    printf("symbol-test: %d pins and %d outlines looked at, %d wrong\n", pins, bodies, wrong);
    return wrong;
}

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
    missing += digit_drawing_test(&ctx, surf);
    missing += symbol_ink_test() + tag_ink_test();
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
        { "probe CH1",        PROBE_COLORS[0],                INK    },
        { "probe CH2",        PROBE_COLORS[1],                INK    },
        { "probe CH3",        PROBE_COLORS[2],                INK    },
        { "probe CH4",        PROBE_COLORS[3],                INK    },
        { "probe CH5",        PROBE_COLORS[4],                INK    },
        { "probe CH6",        PROBE_COLORS[5],                INK    },
        { "probe CH7",        PROBE_COLORS[6],                INK    },
        { "probe CH8",        PROBE_COLORS[7],                INK    },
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

    /* The window of a picture taken from the command line can have the focus while somebody types elsewhere.
       An L that went to it left an inductor hanging over the circuit. */
    App *app = calloc(1, sizeof *app);
    if (app) {
        static const Uint32 kinds[] = { SDL_KEYDOWN, SDL_KEYUP, SDL_TEXTINPUT, SDL_MOUSEMOTION, SDL_MOUSEBUTTONDOWN,
                                        SDL_MOUSEBUTTONUP, SDL_MOUSEWHEEL, SDL_DROPFILE, SDL_QUIT, SDL_WINDOWEVENT };
        for (int run = 0; run < 3; run++) {         /* by hand, a picture with the window left open, a picture and out */
            snprintf(app->cli_shot_path, sizeof app->cli_shot_path, "%s", run ? "a.bmp" : "");
            app->cli_exit = run == 2;
            for (unsigned k = 0; k < sizeof kinds / sizeof kinds[0]; k++) {
                SDL_Event event = { .type = kinds[k] };
                bool want = run == 2 && kinds[k] != SDL_QUIT && kinds[k] != SDL_WINDOWEVENT;
                if (app_ignores(app, &event) == want) continue;
                printf("[FAIL] shot    event 0x%x is %s in run %d\n", (unsigned)kinds[k], want ? "taken" : "ignored", run);
                fails++;
            }
        }
        free(app);
    }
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
        ui->scope_capture_count = 5;
        ui->scope_capture_valid = ui->triggered = true;
        ui->trigger_mode = TRIG_SINGLE; ui->scope_last_trigger_time = 0.5;
        const double triangle[] = {0, 0.001, 0, -0.001, 0};
        for (int i = 0; i < 5; i++) {
            const double at = ui->scope_capture_times[i] = 0.25 * i, v[MAX_PROBES] = { triangle[i] };
            ui->scope_capture_values[0][i] = triangle[i];
            ui->scope_capture_range[0][i] = (ProbeRange){ triangle[i], triangle[i], at, at };
            simulation_record_point(sim, at, v, NULL);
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

/* What the scope writes for a value, and for the rounding noise that stands where a zero should. */
/* Every size a readout can meet, just under and just over each round number. It has to read back as the
   value that went in, and nobody wants to read 1e+03us. */
static int readout_sweep(const char *name, void (*write)(char *, size_t, double), double least, double most, double coarse) {
    static const double lead[] = { 1, 2.345, 9.994, 9.996, 99.94, 99.96, 999.4, 999.6 };
    int fails = 0;
    for (int e = -15; e <= 12; e += 3)
        for (int k = 0; k < 16; k++) {
            double v = lead[k / 2] * pow(10, e) * (k % 2 ? -1 : 1), scale = 1;
            if (fabs(v) < least || fabs(v) > most) continue;
            char s[40], *end;
            write(s, sizeof s, v);
            double read = strtod(s, &end);
            while (*end == ' ') end++;
            const char *prefix = "pnum kMGT", *at = *end ? strchr(prefix, *end) : NULL;
            if (at && end[1]) scale = pow(10, 3 * (at - prefix) - 12);
            if (strstr(s, "e+") || strstr(s, "e-") || fabs(read * scale - v) > fmax(.0051 * fabs(v), coarse)) {
                if (!fails) printf("[FAIL] readout: %s writes %.6g as %s\n", name, v, s);
                fails++;
            }
        }
    if (fails) printf("[FAIL] readout: %s, %d values\n", name, fails);
    return fails;
}

static void write_part_value(char *s, size_t n, double v) { format_engineering(v, "V", s, n); }

/* The scope writes its state, its scales and the names of its traces into one small picture. No two of them may meet,
   whatever is switched on together. */
static int scope_text_test(void) {
    static UiTextRecord record;
    int fails = 0, looks = 0;
    SDL_Surface *surface = SDL_CreateRGBSurfaceWithFormat(0, 640, 480, 32, SDL_PIXELFORMAT_ARGB8888);
    SDL_Renderer *ren = surface ? SDL_CreateSoftwareRenderer(surface) : NULL;
    Simulation *sim = calloc(1, sizeof *sim);
    UIState *ui = calloc(1, sizeof *ui);
    if (!ren || !sim || !ui) { printf("[FAIL] scope texts: no renderer\n"); return 1; }
    for (int width = 260; width <= 460; width += 200) for (int stacked = 0; stacked < 3; stacked++)
        for (int mode = TRIG_AUTO; mode <= TRIG_SINGLE; mode++) for (int met = 0; met < 2; met++)
            for (int ac = 0; ac < 2; ac++) for (int cursors = 0; cursors < 2; cursors++) {
        ui_init(ui);
        ui->window_width = 640; ui->window_height = 480;
        ui->scope_rect = (Rect){150, 60, width, 220};
        ui->scope_num_channels = 3;
        ui->scope_time_div = 5e-4;                      /* the widest it is written */
        ui->scope_volt_div = 0.5;
        ui->scope_capture_count = 5;
        ui->scope_last_trigger_time = 1e-3;
        for (int ch = 0; ch < 3; ch++) {
            static const char *const name[] = { "PARALLEL", "LIMITED", "SERIES" };
            ui->scope_channels[ch].enabled = true;
            ui->scope_channels[ch].probe_idx = ch;
            snprintf(ui->scope_channels[ch].name, sizeof ui->scope_channels[ch].name, "%s", name[ch]);
        }
        simulation_clear_history(sim);
        for (int i = 0; i < 5; i++) {
            const double at = ui->scope_capture_times[i] = 5e-4 * i, v = i % 2 ? .3 : -.3, all[MAX_PROBES] = { v, v, v };
            for (int ch = 0; ch < 3; ch++) {
                ui->scope_capture_values[ch][i] = v;
                ui->scope_capture_range[ch][i] = (ProbeRange){ v, v, at, at };
            }
            simulation_record_point(sim, at, all, NULL);
        }
        ui->trigger_mode = (TriggerMode)mode;
        ui->triggered = ui->scope_capture_valid = met;
        ui->scope_stacked = stacked > 0;
        ui->scope_stack_fit = stacked > 1;
        ui->scope_ac_coupling = ac;
        ui->scope_cursor_mode = cursors;
        record.count = 0;
        ui_record_texts(&record);
        ui_render_oscilloscope(ui, ren, sim, NULL);
        ui_record_texts(NULL);
        looks++;
        const Rect *r = &ui->scope_rect;
        for (int i = 0; i < record.count; i++) for (int j = i + 1; j < record.count; j++) {
            const Rect *a = &record.text[i].at, *b = &record.text[j].at;
            if (a->y < r->y - 20 || a->y > r->y + r->h || b->y < r->y - 20 || b->y > r->y + r->h) continue;     /* the buttons below */
            if (a->x >= b->x + b->w || b->x >= a->x + a->w || a->y >= b->y + b->h || b->y >= a->y + a->h) continue;
            if (fails++ < 6) printf("[FAIL] scope texts: \"%s\" and \"%s\" are drawn over each other (%d wide, stacked %d, trigger mode %d)\n",
                                    record.text[i].text, record.text[j].text, width, stacked, mode);
        }
    }
    free(ui);
    free(sim);
    destroy_test_renderer(ren);
    SDL_FreeSurface(surface);
    printf("scope texts: %d views, %d times one text covers another\n", looks, fails);
    return fails;
}

/* --bode-view-test: the window with the response over frequency. What it says is read from the picture, by the labels on
 * its axes, and not from the numbers it was drawn from. No text may leave the window or cover another one, for any built-in
 * circuit at three sizes.
 */
enum { BODE_W = 1200, BODE_H = 860 };
typedef struct {
    App *app;
    SDL_Surface *surface;
    SDL_Renderer *ren;
    UiTextRecord said;
    int checks, fails;
} BodeView;

static void bode_expect(BodeView *s, bool ok, const char *format, ...) {
    va_list args;
    va_start(args, format);
    printf("[%s] bode view ", ok ? " OK " : "FAIL");
    vprintf(format, args);
    printf("\n");
    va_end(args);
    s->checks++;
    s->fails += !ok;
}

static void bode_look(BodeView *s) {
    SDL_SetRenderDrawColor(s->ren, 0, 0, 0, 255);
    SDL_RenderClear(s->ren);
    s->said.count = 0;
    ui_record_texts(&s->said);
    ui_render_bode_plot(&s->app->ui, s->ren, s->app->simulation);
    ui_record_texts(NULL);
    SDL_RenderPresent(s->ren);
}

/* Until the curves belong to the circuit as it is now */
/* A resonance at 5 kHz that takes thousands of cycles to settle. Every point of a sweep close around it takes long, so a test
   that interrupts one does not depend on how busy the computer is. */
#define RINGING "V1 in 0 SIN(0 1 1k)\nR1 in a 10m\nL1 a out 1m\nC1 out 0 1u\n"
static bool bode_begun(BodeView *s) {
    UIState *ui = &s->app->ui;
    const Simulation *sim = s->app->simulation;
    ui->bode_method = SWEEP_STEPPED;
    ui->bode_points[SWEEP_STEPPED] = MAX_FREQ_POINTS;
    ui->bode_own_range = true;
    ui->bode_freq_start = 5e3;
    ui->bode_freq_stop = 5.1e3;
    app_start_sweep(s->app);
    ui->bode_own_range = false;
    return s->app->freq_sweep_thread_running && sim->freq_sweep_running && 10 * sim->freq_sweep_progress < sim->freq_sweep_total;
}

static void bode_wait(BodeView *s) {
    SDL_Delay(160);
    app_update(s->app);
    for (int i = 0; i < 400 && s->app->freq_sweep_thread_running; i++) { SDL_Delay(5); app_update(s->app); }
    bode_look(s);
}

static const Rect *bode_said(const BodeView *s, const char *text) {
    for (int i = 0; i < s->said.count; i++) if (strstr(s->said.text[i].text, text)) return &s->said.text[i].at;
    return NULL;
}

/* A text by all of its letters */
static const Rect *bode_label(const BodeView *s, const char *text) {
    for (int i = 0; i < s->said.count; i++) if (!strcmp(s->said.text[i].text, text)) return &s->said.text[i].at;
    return NULL;
}

static bool bode_place(BodeView *s, const char *deck) {
    App *app = s->app;
    char err[200] = "";
    steady_reset(&app->steady);
    circuit_clear(app->circuit);
    if (netlist_build(app->circuit, deck, err, sizeof err) <= 0) { printf("       %s\n", err); return false; }
    while (app->circuit->num_probes) circuit_remove_probe(app->circuit, app->circuit->probes[0].id);
    static const char *const names[] = { "in", "out" };
    for (int k = 0; k < 2; k++) for (int i = 0; i < app->circuit->num_nodes; i++) {
        const Node *n = &app->circuit->nodes[i];
        if (strcmp(n->name, names[k])) continue;
        circuit_add_probe(app->circuit, n->id, n->x, n->y);
        Probe *p = &app->circuit->probes[app->circuit->num_probes - 1];
        snprintf(p->label, sizeof p->label, "%s", k ? "OUT" : "IN");
        break;
    }
    ui_bode_forget(&app->ui);
    app->ui.show_bode_plot = true;
    bode_wait(s);
    return app->circuit->num_probes == 2;
}

/* The row in which the curve of the second probe crosses the column x, between two rows. -1 for none. */
static double bode_row(const BodeView *s, int x, int top, int foot) {
    const Color own = PROBE_COLORS[1];
    double sum = 0;
    int n = 0;
    for (int y = top; y < foot; y++) {
        const Uint32 p = ((const Uint32 *)((const Uint8 *)s->surface->pixels + y * s->surface->pitch))[x];
        if (((p >> 16) & 255) == own.r && ((p >> 8) & 255) == own.g && (p & 255) == own.b) { sum += y; n++; }
    }
    return n ? sum / n : -1;
}

/* What the picture says at a frequency, by the labels a and b of an axis and the labels of 100 Hz and 10 kHz. `one` is the
   height of a pixel. */
static double bode_reading(const BodeView *s, double hz, const char *a, double at_a, const char *b, double at_b, double *one) {
    const Rect *high = bode_label(s, a), *low = bode_label(s, b), *left = bode_label(s, "100 Hz"), *right = bode_label(s, "10 kHz");
    if (!high || !low || !left || !right) return NAN;
    const double x0 = left->x + left->w / 2., x1 = right->x + right->w / 2.;
    const int x = (int)lround(x0 + log10(hz / 100) / 2 * (x1 - x0));
    const double y0 = high->y + high->h / 2., y1 = low->y + low->h / 2., y = bode_row(s, x, (int)y0 - 8, (int)y1 + 6);
    *one = fabs((at_b - at_a) / (y1 - y0));
    return y < 0 ? NAN : at_a + (y - y0) / (y1 - y0) * (at_b - at_a);
}

static int bode_text_faults(const BodeView *s, char *why, size_t size) {
    const Rect *w = &s->app->ui.bode_rect;
    int faults = 0;
    for (int i = 0; i < s->said.count; i++) {
        const Rect *a = &s->said.text[i].at;
        if (a->x < w->x + 2 || a->y < w->y + 2 || a->x + a->w > w->x + w->w - 2 || a->y + a->h > w->y + w->h - 2)
            if (!faults++) snprintf(why, size, "\"%s\" leaves the window", s->said.text[i].text);
        for (int j = i + 1; j < s->said.count; j++) {
            const Rect *b = &s->said.text[j].at;
            if (a->x >= b->x + b->w || b->x >= a->x + a->w || a->y >= b->y + b->h || b->y >= a->y + a->h) continue;
            if (!faults++) snprintf(why, size, "\"%s\" covers \"%s\"", s->said.text[i].text, s->said.text[j].text);
        }
    }
    return faults;
}

static bool bode_click_at(BodeView *s, const Rect *at) {
    UIState *ui = &s->app->ui;
    const int x = at->x + at->w / 2, y = at->y + at->h / 2;
    ui_handle_click(ui, x, y, true);
    ui_handle_click(ui, x, y, false);
    bode_wait(s);
    return true;
}

/* --study-view-test: the window with the runs of a .step. Its texts are held against paper and against each other's places, and
 * its mouse is moved through the app's own events. */
static void study_look(BodeView *s) {
    SDL_SetRenderDrawColor(s->ren, 0, 0, 0, 255);
    SDL_RenderClear(s->ren);
    s->said.count = 0;
    ui_record_texts(&s->said);
    ui_render_study(&s->app->ui, s->ren, s->app->circuit, app_study());
    ui_record_texts(NULL);
    SDL_RenderPresent(s->ren);
}

static bool study_place(BodeView *s, const char *deck) {
    App *app = s->app;
    char err[300] = "";
    steady_reset(&app->steady);
    ui_study_forget(&app->ui);
    circuit_clear(app->circuit);
    simulation_reset(app->simulation);
    if (netlist_build(app->circuit, deck, err, sizeof err) <= 0) { printf("       %s\n", err); return false; }
    while (app->circuit->num_probes) circuit_remove_probe(app->circuit, app->circuit->probes[0].id);
    static const char *const names[] = {"out", "in"};
    for (int k = 0; k < 2; k++) for (int i = 0; i < app->circuit->num_nodes; i++) {
        const Node *n = &app->circuit->nodes[i];
        if (strcmp(n->name, names[k])) continue;
        circuit_add_probe(app->circuit, n->id, n->x, n->y);
        snprintf(app->circuit->probes[app->circuit->num_probes - 1].label, sizeof app->circuit->probes[0].label, "%s", names[k]);
        break;
    }
    app->ui.show_study = true;
    app_start_study(app);
    app_update(app);
    study_look(s);
    return true;
}

/* A press and a release, as they come from the mouse */
static void study_mouse(BodeView *s, int x, int y, int to_x, int to_y) {
    App *app = s->app;
    SDL_Event e = {0};
    e.type = SDL_MOUSEBUTTONDOWN;
    e.button.button = SDL_BUTTON_LEFT;
    e.button.clicks = 1;
    e.button.x = x;
    e.button.y = y;
    app->input.pending_ui_action = UI_ACTION_NONE;
    input_handle_event(&app->input, &e, app->circuit, app->render, &app->ui);
    const int action = app->input.pending_ui_action;
    if (to_x != x || to_y != y) {
        SDL_Event m = {0};
        m.type = SDL_MOUSEMOTION;
        m.motion.x = to_x;
        m.motion.y = to_y;
        input_handle_event(&app->input, &m, app->circuit, app->render, &app->ui);
    }
    e.type = SDL_MOUSEBUTTONUP;
    e.button.x = to_x;
    e.button.y = to_y;
    input_handle_event(&app->input, &e, app->circuit, app->render, &app->ui);
    app->input.pending_ui_action = action;
    app_handle_events(app);
    app_update(app);
    study_look(s);
}
static void study_press(BodeView *s, const Rect *at) { const int x = at->x + at->w / 2, y = at->y + at->h / 2; study_mouse(s, x, y, x, y); }

static int study_text_faults(BodeView *s, char *why, size_t size) {
    const Rect kept = s->app->ui.bode_rect;
    s->app->ui.bode_rect = s->app->ui.study_rect;
    const int faults = bode_text_faults(s, why, size);
    s->app->ui.bode_rect = kept;
    return faults;
}

static int study_view_test(void) {
    static const char steps[] = "* rc\n.param r=1k\nV1 in 0 PULSE(0 5 0 1u 1u 10m 20m)\nR1 in out {r}\nC1 out 0 1u\n.step param r list 1k 2k 5k 8k\n.tran 20m\n"
                                ".meas tran half when V(out)=2.5 rise=1\n.meas tran top max V(out)\n.meas tran ninety when V(out)=4.5 rise=1\n.end\n";
    static const char once[] = "* once\nV1 in 0 SIN(0 5 1k)\nR1 in out 1k\nC1 out 0 1u\n.tran 5m\n.meas tran a_name_that_is_much_longer_than_its_column max V(out)\n"
                               ".meas tran first when V(out)=.1 rise=1\n.meas tran never when V(out)=9\n.meas tran span trig V(out)=0 rise=2 targ V(out)=0 rise=3\n.end\n";
    static const char tones[] = "* tones\nV1 in 0 AC 1\nR1 in out 1k\nC1 out 0 100n\n.step temp 0 100 25\n.step C1x list 1 2\n.ac dec 20 10 100k\n"
                                ".meas ac corner when mag(V(out))=1/sqrt(2)\n.meas ac there find V(out) at=1k\n.end\n";
    static const char many[] = "* many\n.param r=1k c=1u\nV1 in 0 PULSE(0 5 0 1u 1u 10m 20m)\nR1 in out {r}\nC1 out 0 {c}\n.step param r 1k 40k 1k\n.step param c list 1u 2u\n"
                               ".tran 5m\n.meas tran one max V(out)\n.meas tran two avg V(out)\n.meas tran three rms V(out)\n.meas tran four pp V(out)\n"
                               ".meas tran five integ V(out)\n.meas tran six param one*two\n.meas tran seven max I(R1)\n.end\n";
    static const char bare[] = "* bare\n.param r=1k\nV1 in 0 PULSE(0 5 0 1u 1u 10m 20m)\nR1 in out {r}\nC1 out 0 1u\n.step param r list 1k 2k\n.tran 5m\n.end\n";
    BodeView *s = calloc(1, sizeof *s);
    App *app = s ? s->app = calloc(1, sizeof *app) : NULL;
    if (s) s->surface = SDL_CreateRGBSurfaceWithFormat(0, BODE_W, BODE_H, 32, SDL_PIXELFORMAT_ARGB8888);
    if (s && s->surface) s->ren = SDL_CreateSoftwareRenderer(s->surface);
    if (!app || !s->ren) { printf("[FAIL] study view: no renderer\n"); return 1; }
    app->render = render_create(s->ren);
    app->circuit = circuit_create();
    app->simulation = simulation_create(app->circuit);
    UIState *ui = &app->ui;
    ui_init(ui);
    input_init(&app->input);
    ui->window_width = BODE_W;
    ui->window_height = BODE_H;
    snprintf(app->cli_shot_path, sizeof app->cli_shot_path, "none");       /* the runs are done at once */
    static const Rect sizes[] = {{204, 74, 560, 440}, {204, 74, 480, 330}, {204, 74, 960, 700}};
    char why[120] = "";

    static const struct { const char *name, *deck; } sheet[] = {{"stepped", steps}, {"measured once", once}, {"over frequency", tones}, {"80 runs", many}, {"no measurement", bare}, {"neither", "V1 in 0 1\nR1 in out 1k\nR2 out 0 1k\n"}};
    for (int d = 0; d < 6; d++) {
        int bad = 0, looks = 0;
        for (int k = 0; k < 6; k++) {
            ui->study_rect = sizes[k / 2];
            g_draw_style = k % 2 ? STYLE_SCHEMATIC : STYLE_SYNTHWAVE;
            if (!study_place(s, sheet[d].deck)) { bad++; break; }
            /* as it opens, with a result plotted, with a run picked, scrolled to the end, and pointed at */
            for (int way = 0; way < 6; way++) {
                if (way == 1 && ui->study.heads > 2) ui->study_result = 1;
                if (way == 2) { ui->study_result = -1; ui->study_pick = 1; }
                if (way == 3) { ui->study_top = 1000; ui->study_left = 1000; }
                if (way == 4) ui_study_motion(ui, ui->study.plot.x + ui->study.plot.w / 2, ui->study.plot.y + ui->study.plot.h / 2);
                if (way == 5) ui_study_motion(ui, ui->study.table.x + ui->study.table.w / 2, ui->study.table.y + 40);
                study_look(s);
                looks++;
                if (study_text_faults(s, why, sizeof why) && !bad++) printf("       %s, %d x %d, look %d: %s\n", sheet[d].name, sizes[k / 2].w, sizes[k / 2].h, way, why);
            }
            ui_study_motion(ui, 5, 5);
        }
        bode_expect(s, !bad && looks == 36, "study, %s: %d looks at three sizes, dark and white, every text has its own place", sheet[d].name, looks);
    }
    bode_expect(s, bode_said(s, "no .meas or .step") && bode_said(s, ".meas tran peak"), "study: a circuit without any says how to ask");
    g_draw_style = STYLE_SYNTHWAVE;
    ui->study_rect = sizes[0];

    /* what it says */
    study_place(s, steps);
    bode_expect(s, bode_said(s, "4 runs of r") && bode_label(s, "693.65 us") && bode_label(s, "1.3868 ms") && bode_label(s, "5.5457 ms"), "study: r c ln 2 of three runs in the table");
    bode_expect(s, bode_said(s, "2 results are missing") != NULL, "study: two runs never get to 90 %%, and it says so");
    study_press(s, &ui->study.head[1]);
    bode_expect(s, ui->study_result == 0 && bode_said(s, "half over r"), "study: a click on the head of a column plots it over r");
    study_press(s, &ui->study.head[1]);
    const Rect line = {ui->study.table.x + 20, ui->study.table.y + 3 * 15, 60, 15};
    study_press(s, &line);
    const int picked = ui->study_pick;
    study_press(s, &line);
    bode_expect(s, ui->study_result == -1 && picked == 2 && ui->study_pick == -1, "study: a second click undoes it, and a click on a line picks that run");
    ui_study_motion(ui, ui->study.table.x + 230 + 108, ui->study.table.y + 3 * 15 + 7);
    study_look(s);
    bode_expect(s, bode_said(s, "does not happen") != NULL, "study: pointing at a dash says why it is one");
    study_press(s, &ui->study.output[1]);
    bode_expect(s, ui->study_probe == 1, "study: a click on a probe shows its curves");

    /* what is clicked in it is not clicked on the sheet below */
    const Rect from = ui->study_rect;
    input_set_tool(&app->input, TOOL_WIRE);
    study_mouse(s, from.x + from.w / 2, from.y + from.h - 40, from.x + from.w / 2, from.y + from.h - 40);
    const bool drawn = app->input.drawing_wire;
    input_set_tool(&app->input, TOOL_SELECT);
    bode_expect(s, !drawn, "study: no wire begins under it");
    study_mouse(s, from.x + 250, from.y + 12, from.x + 310, from.y + 52);
    bode_expect(s, ui->study_rect.x == from.x + 60 && ui->study_rect.y == from.y + 40 && ui->study_rect.w == from.w, "study: it is moved by its title");
    const Rect to = ui->study_rect;
    study_mouse(s, to.x + to.w - 2, to.y + to.h - 2, to.x + to.w + 98, to.y + to.h + 48);
    bode_expect(s, ui->study_rect.w == to.w + 100 && ui->study_rect.h == to.h + 50, "study: and sized by its corner");
    ui->study_rect = (Rect){5000, 5000, 3000, 3000};
    study_look(s);
    bode_expect(s, ui->study_rect.x >= 0 && ui->study_rect.x + ui->study_rect.w <= BODE_W && ui->study_rect.y + ui->study_rect.h <= BODE_H, "study: it stays on the screen");
    ui->study_rect = sizes[0];

    /* a change on the sheet, and Update */
    study_place(s, steps);
    bode_expect(s, !bode_said(s, "This is from before"), "study: nothing changed yet");
    for (int i = 0; i < app->circuit->num_components; i++)
        if (app->circuit->components[i]->type == COMP_CAPACITOR) app->circuit->components[i]->props.capacitor.capacitance = 2e-6;
    app_update(app);
    study_look(s);
    const bool told = bode_said(s, "This is from before") && bode_label(s, "693.65 us");
    study_press(s, &ui->btn_study_run.bounds);
    bode_expect(s, told && !bode_said(s, "This is from before") && !bode_label(s, "693.65 us") && bode_label(s, "2.7731 ms"), "study: twice the capacitor is noticed, and Update makes the runs again");
    app_run_simulation(app);
    for (int i = 0; i < 3; i++) app_update(app);
    study_look(s);
    bode_expect(s, app->simulation->time > 0 && !bode_said(s, "This is from before"), "study: a simulation that runs is not a change of the circuit");
    app_reset_simulation(app);

    /* many runs: the wheel, and Stop */
    study_place(s, many);
    const int most = ui->study.most_top, across = ui->study.most_left;
    ui_study_scroll(ui, ui->study_rect.x + 90, ui->study_rect.y + 300, -1, false);
    ui_study_scroll(ui, ui->study_rect.x + 90, ui->study_rect.y + 300, -1, true);
    study_look(s);
    bode_expect(s, most > 60 && across > 0 && ui->study_top == 3 && ui->study_left == 1 && bode_said(s, "80 runs of r and c"), "study: 80 runs scroll down by three, and sideways by one");
    bode_expect(s, !ui_study_scroll(ui, 5, 5, -1, false), "study: the wheel elsewhere is not its own");
    app->cli_shot_path[0] = 0;                                              /* a little in each frame from here on */
    app_start_study(app);
    app_update(app);
    study_look(s);
    const bool working = bode_said(s, "Run ") && bode_label(s, "Stop");
    study_press(s, &ui->btn_study_run.bounds);
    double part;
    bode_expect(s, working && app_study() && study_run_now(app_study(), &part) == 80 && bode_label(s, "Update"), "study: Stop ends what is being done");
    snprintf(app->cli_shot_path, sizeof app->cli_shot_path, "none");

    /* A sweep of the Bode window solves on a thread of its own, and the two share the memory that matrices are given. */
    study_place(s, "* ringing\n" RINGING ".tran 5m\n.meas tran top max V(out)\n.end\n");
    const int method = ui->bode_method, points = ui->bode_points[SWEEP_STEPPED];
    for (int way = 0; way < 3; way++) {
        app_start_study(app);
        const bool sweeping = bode_begun(s);
        if (way == 0) app_start_study(app);
        else if (way == 1) { app->input.pending_ui_action = UI_ACTION_STUDY_RUN; app_handle_events(app); }
        else { char to[600]; snprintf(to, sizeof to, "%s\\ct_way.csv", getenv("TEMP") ? getenv("TEMP") : "."); app_write_results(app, to); remove(to); }
        bode_expect(s, sweeping && !app->freq_sweep_thread_running, "study: %s waits for a sweep to end%s%s", way == 0 ? "Update" : way == 1 ? "Stop" : "Save",
                    sweeping ? "" : ", but there was none, or it was nearly over. ", sweeping ? "" : app->simulation->freq_note);
    }
    ui->bode_method = method;
    ui->bode_points[SWEEP_STEPPED] = points;

    /* undo can bring back a circuit with fewer runs than the one that is picked */
    study_place(s, steps);
    const int undos = app->circuit->undo_count;
    circuit_push_snapshot_undo(app->circuit);
    circuit_clear_after_snapshot(app->circuit);
    char err[300] = "";
    const bool more = netlist_build(app->circuit, many, err, sizeof err) > 0;
    app_start_study(app);
    app_update(app);
    ui->study_pick = 70;
    study_look(s);
    while (app->circuit->undo_count > undos) circuit_undo(app->circuit);
    app_start_study(app);
    app_update(app);
    study_look(s);
    bode_expect(s, more && app_study() && study_runs(app_study()) == 4 && ui->study_pick < 4, "study: a picked run that is gone is not picked any more");

    /* the table as a file */
    study_place(s, steps);
    const char *tmp = getenv("TEMP");
    char path[600], text[400] = "";
    snprintf(path, sizeof path, "%s\\ct_results.csv", tmp ? tmp : ".");
    const bool wrote = app_write_results(app, path);
    FILE *f = fopen(path, "r");
    const size_t n = f ? fread(text, 1, sizeof text - 1, f) : 0;
    text[n] = 0;
    if (f) fclose(f);
    remove(path);
    int rows = 0;
    for (const char *p = text; *p; p++) rows += *p == '\n';
    bode_expect(s, wrote && !strncmp(text, "r,half,top,ninety\n1000,0.00069364", 33) && rows == 5, "study: the table is saved with a line for each run");
    study_press(s, &ui->btn_study_close.bounds);
    bode_expect(s, !ui->show_study, "study: its X closes it");

    const int fails = s->fails;
    printf("\nstudy-view-test: %d checks, %d failed\n", s->checks, fails);
    return fails ? 1 : 0;
}

static int bode_view_test(void) {
    BodeView *s = calloc(1, sizeof *s);
    App *app = s ? s->app = calloc(1, sizeof *app) : NULL;
    if (s) s->surface = SDL_CreateRGBSurfaceWithFormat(0, BODE_W, BODE_H, 32, SDL_PIXELFORMAT_ARGB8888);
    if (s && s->surface) s->ren = SDL_CreateSoftwareRenderer(s->surface);
    if (!app || !s->ren) { printf("[FAIL] bode view: no renderer\n"); return 1; }
    app->render = render_create(s->ren);
    app->circuit = circuit_create();
    app->simulation = simulation_create(app->circuit);
    UIState *ui = &app->ui;
    Simulation *sim = app->simulation;
    ui_init(ui);
    ui->window_width = BODE_W;
    ui->window_height = BODE_H;
    snprintf(app->cli_shot_path, sizeof app->cli_shot_path, "none");
    char why[120] = "";
    double one = 0, got;

    /* 1 kohm and 100 nF: a fifth of the power and 63 degrees behind at twice 1591.5 Hz, where no mark covers the curve */
    static const char low_pass[] = "V1 in 0 SIN 0 1 1k\nR1 in out 1k\nC1 out 0 100n\n";
    static const Rect sizes[] = {{204, 74, 560, 440}, {204, 74, 460, 340}, {204, 74, 960, 700}};
    for (int k = 0; k < 6; k++) {
        ui->bode_rect = sizes[k / 2];
        g_draw_style = k % 2 ? STYLE_SCHEMATIC : STYLE_SYNTHWAVE;
        const char *look = k % 2 ? "black on white" : "in colour";
        g_draw_style = STYLE_SYNTHWAVE;         /* the colours of the curves are looked for */
        if (!bode_place(s, low_pass)) { bode_expect(s, false, "RC circuit"); continue; }
        if (k % 2 == 0) {
            got = bode_reading(s, 3183.0989, "0 dB", 0, "-20 dB", -20, &one);
            bode_expect(s, fabs(got + 6.9897) <= 1.5 * one, "%d x %d, %s: %.2f dB at twice the corner, by its axis, one pixel is %.2f dB", ui->bode_rect.w, ui->bode_rect.h, look, got, one);
            got = bode_reading(s, 15915.494, "0 dB", 0, "-20 dB", -20, &one);
            bode_expect(s, fabs(got + 20.0432) <= 1.5 * one + .1, "%d x %d: %.2f dB a decade above it", ui->bode_rect.w, ui->bode_rect.h, got);
            got = bode_reading(s, 3183.0989, "0 deg", 0, "-90 deg", -90, &one);
            bode_expect(s, fabs(got + 63.4349) <= 1.5 * one, "%d x %d: %.1f degrees at twice the corner, one pixel is %.1f degrees", ui->bode_rect.w, ui->bode_rect.h, got, one);
        } else {
            g_draw_style = STYLE_SCHEMATIC;
            bode_look(s);
        }
        const int faults = bode_text_faults(s, why, sizeof why);
        bode_expect(s, !faults, "%d x %d, %s: every text has its own place%s%s", ui->bode_rect.w, ui->bode_rect.h, look, faults ? ". " : "", faults ? why : "");
    }
    g_draw_style = STYLE_SYNTHWAVE;
    ui->bode_rect = sizes[0];
    bode_place(s, low_pass);
    bode_expect(s, bode_said(s, "Up to 0.00 dB, 3 dB less at 1.59") != NULL, "the corner is given in words, at 1.59 kHz");

    /* the pointer, a click that stays, and the other probe */
    const Rect *hundred = bode_label(s, "100 Hz"), *ten = bode_label(s, "10 kHz");
    if (hundred && ten) {
        const double x0 = hundred->x + hundred->w / 2., x1 = ten->x + ten->w / 2.;
        const Rect at = {(int)lround(x0 + log10(15.915494) / 2 * (x1 - x0)), ui->bode.gain.y + ui->bode.gain.h - 20, 1, 1};
        ui_bode_motion(ui, at.x, at.y);
        bode_look(s);
        const bool points = bode_said(s, "-3.0") && bode_said(s, " deg") && !bode_said(s, "Point at a curve");
        bode_click_at(s, &at);
        ui_bode_motion(ui, 5, 5);
        bode_look(s);
        bode_expect(s, points && !bode_said(s, "Point at a curve"), "the pointer reads the curve, and a click keeps the line");
        const int kept = ui->bode.gain.x;
        bode_click_at(s, &at);
        ui_bode_motion(ui, 5, 5);
        bode_look(s);
        bode_expect(s, kept && bode_said(s, "Point at a curve"), "a second click on the line takes it away");
    } else bode_expect(s, false, "labels of the frequencies");
    const Rect other = ui->bode.output[0];
    bode_click_at(s, &other);
    bode_expect(s, bode_said(s, "Flat at 0.00 dB") != NULL, "a click on IN reads that probe, which is flat");

    /* the buttons, the place and the size */
    const Rect first = ui->btn_bode_start.bounds;
    bode_click_at(s, &first);
    bode_expect(s, bode_label(s, "10 Hz") == NULL && sim->freq_response_count > 1 && fabs(sim->freq_hz[0] / ui->bode_freq_start - 1) < 1e-9 && ui->bode_freq_start != 10,
                "the lowest frequency changes with a click, to %g Hz, and the curves follow", ui->bode_freq_start);
    const Rect from = ui->bode_rect;
    ui_handle_click(ui, from.x + 300, from.y + 12, true);
    ui_bode_motion(ui, from.x + 360, from.y + 52);
    ui_handle_click(ui, from.x + 360, from.y + 52, false);
    const bool moved = ui->bode_rect.x == from.x + 60 && ui->bode_rect.y == from.y + 40 && ui->bode_rect.w == from.w;
    const Rect to = ui->bode_rect;
    ui_handle_click(ui, to.x + to.w - 2, to.y + to.h - 2, true);
    ui_bode_motion(ui, to.x + to.w + 98, to.y + to.h + 48);
    ui_handle_click(ui, to.x + to.w + 98, to.y + to.h + 48, false);
    bode_expect(s, moved && ui->bode_rect.w == to.w + 100 && ui->bode_rect.h == to.h + 50, "it is moved by its title and sized by its corner");
    ui->bode_rect = (Rect){5000, 5000, 3000, 3000};
    bode_look(s);
    bode_expect(s, ui->bode_rect.x >= 0 && ui->bode_rect.x + ui->bode_rect.w <= BODE_W && ui->bode_rect.y + ui->bode_rect.h <= BODE_H, "it stays on the screen");
    ui->bode_rect = sizes[0];

    /* it follows the circuit, and rests when nothing changes */
    bode_place(s, low_pass);
    for (int i = 0; i < app->circuit->num_components; i++)
        if (app->circuit->components[i]->type == COMP_RESISTOR) app->circuit->components[i]->props.resistor.resistance = 2000;
    bode_wait(s);
    bode_expect(s, bode_said(s, "3 dB less at 795") != NULL, "twice the resistance: the corner moves to 795.8 Hz by itself");
    for (int i = 0; i < app->circuit->num_components; i++) if (app->circuit->components[i]->type == COMP_AC_VOLTAGE)
        app->circuit->components[i]->props.ac_voltage.frequency_sweep = (SweepConfig){true, SWEEP_LOG, 100, 1000, .01, 0, true, true};
    app_run_simulation(app);
    bode_wait(s);
    snprintf(sim->freq_note, sizeof sim->freq_note, "not again");
    for (int i = 0; i < 3; i++) { SDL_Delay(160); app_update(app); }
    bode_expect(s, !strcmp(sim->freq_note, "not again") && sim->time > 0, "a running source that sweeps is not a change of the circuit");
    app_reset_simulation(app);

    /* what a burnt part does to it */
    bode_place(s, low_pass);
    for (int i = 0; i < app->circuit->num_components; i++)
        if (app->circuit->components[i]->type == COMP_RESISTOR) app->circuit->components[i]->thermal.failed = true;
    bode_wait(s);
    bode_expect(s, bode_said(s, "burnt") != NULL, "a burnt part is named, because it shapes the curve");

    /* the noise: 1 kohm makes 4.06 nV per root hertz at 25 C, and from 10 Hz to 100 kHz 201.4 nV of the 202.9 nV that 100 nF can have */
    ui->bode_rect = sizes[0];
    bode_place(s, low_pass);
    for (int i = 0; i < 2; i++) {
        const Rect signal = ui->btn_bode_signal.bounds;
        bode_click_at(s, &signal);
        bode_wait(s);
    }
    bode_expect(s, bode_said(s, "Noise in each hertz") && bode_said(s, "201 nV rms in all, from 10 Hz"), "the third click shows the noise, 201 nV rms in all");
    const Rect *low_end = bode_label(s, "100 Hz");
    if (low_end) ui_bode_motion(ui, low_end->x + low_end->w / 2, ui->bode.gain.y + 40);
    bode_look(s);
    bode_expect(s, bode_said(s, "Hz: 4.05 nV/rtHz") != NULL, "the pointer reads 4.05 nV per root hertz at 100 Hz");
    ui_bode_motion(ui, 5, 5);
    got = bode_reading(s, 1591.5494, "10 nV", -160, "1 nV", -180, &one);
    bode_expect(s, fabs(got + 170.85) <= 1.5 * one, "at the corner the curve is at %.2f dB from 1 V by its axis, one pixel is %.2f dB", got, one);
    const Rect source = ui->bode.output[0];
    bode_click_at(s, &source);
    bode_expect(s, bode_said(s, "No noise here") != NULL, "a probe on the source has none");
    for (int k = 0; k < 6; k++) {
        ui->bode_rect = sizes[k / 2];
        ui->bode_output = k % 2 ? 1 : 0;
        bode_look(s);
        const int faults = bode_text_faults(s, why, sizeof why);
        bode_expect(s, !faults, "%d x %d, noise: every text has its own place%s%s", ui->bode_rect.w, ui->bode_rect.h, faults ? ". " : "", faults ? why : "");
    }
    ui->bode_rect = sizes[0];
    bode_place(s, "R1 in out 1k\nR2 out 0 1k\nR3 in 0 1k\n");
    bode_expect(s, bode_said(s, "rms in all") != NULL && !sim->freq_note[0], "it takes no source");
    const Rect back = ui->btn_bode_signal.bounds;
    bode_click_at(s, &back);
    bode_wait(s);
    bode_expect(s, ui->bode_method == SWEEP_SMALL && strstr(sim->freq_note, "sine source"), "and the next click is the response again, which does");

    /* the range is around the frequency of the source, whatever makes the wave */
    bode_place(s, "V1 in 0 PULSE 0 1 0 1n 1n 39n 80n\nR1 in out 50\nC1 out 0 100p\n");
    bode_expect(s, ui->bode_freq_start < 12.5e6 && ui->bode_freq_stop > 12.5e6, "a pulse of 12.5 MHz: from %g to %g Hz", ui->bode_freq_start, ui->bode_freq_stop);

    /* What solves shares memory with the sweep, which has a thread of its own. So the sweep stops for it. */
    for (int k = 0; k < 2; k++) {
        ui->bode_method = SWEEP_SMALL;
        bode_place(s, RINGING);
        const bool met = bode_begun(s);
        const int before = crew_mistakes(NULL);
        if (k) {
            analysis_monte_carlo_init(&app->analysis, 5, true, 10);
            app_update(app);
        } else app_run_simulation(app);
        bode_expect(s, met && crew_mistakes(NULL) == before && !(app->freq_sweep_thread_running && sim->freq_sweep_running),
                    "%s while a sweep is running%s: the sweep stops first", k ? "Monte Carlo" : "Run", met ? "" : ", which it was not, or it was nearly over");
        app->analysis.monte_carlo.active = false;
        simulation_pause(sim);
        for (int i = 0; i < 2000 && app->freq_sweep_thread_running; i++) { SDL_Delay(5); app_update(app); }
    }
    ui->bode_points[SWEEP_STEPPED] = 30;
    ui->bode_method = SWEEP_SMALL;

    /* every built-in circuit with a source and a probe */
    int looks = 0, bad = 0;
    for (int t = CIRCUIT_NONE + 1; t < CIRCUIT_TYPE_COUNT; t++) {
        steady_reset(&app->steady);
        circuit_clear(app->circuit);
        if (circuit_place_template(app->circuit, (CircuitTemplateType)t, 0, 0) <= 0) continue;
        const SweepAsk ask = {10, 1e5, 40, .method = SWEEP_SMALL, .only_small = true};
        ui_bode_forget(ui);
        simulation_freq_sweep(sim, &ask);
        for (int k = 0; k < 3; k++) {
            ui->bode_rect = sizes[k];
            ui->bode_freq_start = 10;
            ui->bode_freq_stop = 1e5;
            bode_look(s);
            looks++;
            if (!bode_text_faults(s, why, sizeof why)) continue;
            if (bad++ < 6) printf("       %s, %d wide: %s\n", circuit_template_get_info((CircuitTemplateType)t)->name, sizes[k].w, why);
        }
    }
    bode_expect(s, looks > 500 && !bad, "%d views of the built-in circuits, %d with a text out of place", looks, bad);

    const int fails = s->fails;
    printf("\nbode-view-test: %d checks, %d failed\n", s->checks, fails);
    return fails ? 1 : 0;
}

/* --spike-view-test: a spike that falls between two samples is on the screen, at its height and where it was.
 *
 * --spike-test holds the record against the solver. This one holds the picture against the pulse: 10 V for 10 ns, up
 * to five thousand times shorter than a sample. Every view is drawn twice, the second time after what happened between
 * the samples has been struck from the record, and the difference between the two is the spike and nothing else.
 */
enum { SPIKE_W = 900, SPIKE_H = 620 };
typedef struct {
    App *app;
    SDL_Surface *surface;
    SDL_Renderer *ren;
    Uint32 *with, *without;
    int checks, fails;
} SpikeView;

static void spike_expect(SpikeView *s, bool ok, const char *format, ...) {
    va_list args;
    va_start(args, format);
    printf("[%s] spike view ", ok ? " OK " : "FAIL");
    vprintf(format, args);
    printf("\n");
    va_end(args);
    s->checks++;
    s->fails += !ok;
}

static bool spike_load(SpikeView *s, const char *deck, double time_div) {
    App *app = s->app;
    char err[200] = "";
    steady_reset(&app->steady);
    simulation_clear_preview(app->simulation);
    circuit_clear(app->circuit);
    if (netlist_build(app->circuit, deck, err, sizeof err) <= 0) { printf("       %s\n", err); return false; }
    while (app->circuit->num_probes) circuit_remove_probe(app->circuit, app->circuit->probes[0].id);
    for (int i = 0; i < app->circuit->num_nodes; i++) {
        const Node *n = &app->circuit->nodes[i];
        if (!strcmp(n->name, "a")) { circuit_add_probe(app->circuit, n->id, n->x, n->y); break; }
    }
    UIState *ui = &app->ui;
    ui_scope_reset_for_template(ui);
    ui_update_scope_channels(ui, app->circuit);
    ui->scope_popped_out = ui->scope_panel_active = false;
    ui->scope_rect = (Rect){ 200, 40, 420, 240 };
    ui->scope_time_div = time_div;
    ui->scope_volt_div = 5;
    ui->trigger_mode = TRIG_AUTO;
    ui->trigger_level = 1000;                       /* out of reach: the trace runs free */
    ui->scope_auto_vdiv_pending = false;
    return app->circuit->num_probes == 1;
}

/* Samples as long as they are asked to be, not as the scope or the pulse would have them */
static void spike_pace(SpikeView *s, double look) {
    App *app = s->app;
    app->simulation->retune_done = 2;
    simulation_set_time_step(app->simulation, look);
    app->synced_time_div = app->ui.scope_time_div;
    app->synced_longest_step = app->circuit->longest_step;
}

static void spike_forget(ProbeRange *r, double t, double v) { *r = (ProbeRange){ v, v, t, t }; }

static void spike_picture(SpikeView *s, Uint32 *into) {
    SDL_SetRenderDrawColor(s->ren, 0, 0, 0, 255);
    SDL_RenderClear(s->ren);
    ui_render_oscilloscope(&s->app->ui, s->ren, s->app->simulation, NULL);
    SDL_RenderPresent(s->ren);
    for (int y = 0; y < SPIKE_H; y++)
        memcpy(into + y * SPIKE_W, (Uint8 *)s->surface->pixels + y * s->surface->pitch, SPIKE_W * sizeof *into);
}

/* The scope as it is, and as it would be with nothing between the samples */
static void spike_pictures(SpikeView *s) {
    UIState *ui = &s->app->ui;
    Simulation *sim = s->app->simulation;
    static ProbeRange kept[MAX_HISTORY], shown[SCOPE_CAPTURE_SIZE];
    spike_picture(s, s->with);
    const int captured = ui->scope_capture_count;
    /* strike it from the record, draw again, and put it back */
    memcpy(shown, ui->scope_capture_range[0], sizeof shown);
    for (int i = 0; i < MAX_HISTORY; i++) {
        kept[i] = sim->history_range[i][0];
        spike_forget(&sim->history_range[i][0], sim->history[i].time, sim->history[i].values[0]);
    }
    for (int i = 0; i < captured; i++) spike_forget(&ui->scope_capture_range[0][i], ui->scope_capture_times[i], ui->scope_capture_values[0][i]);
    ProbeRange *paused = sim->preview_range;
    sim->preview_range = NULL;
    spike_picture(s, s->without);
    sim->preview_range = paused;
    for (int i = 0; i < MAX_HISTORY; i++) sim->history_range[i][0] = kept[i];
    memcpy(ui->scope_capture_range[0], shown, sizeof shown);
}

/* Draws the scope as it is, and checks that each spike in the view is there, 10 V high. Returns how many there were. */
static int spike_look(SpikeView *s, double first, double period, char *why, size_t size) {
    UIState *ui = &s->app->ui;
    why[0] = 0;
    spike_pictures(s);
    const double t0 = ui->scope_view_t0, span = ui->scope_view_span;
    const Rect r = ui->scope_rect;

    const double scale = r.h / 8.0 / ui_channel_volt_div(ui, 0), offset = ui->scope_channels[0].offset + ui->scope_ch_shift[0];
    const int top = r.y + r.h / 2 - (int)((10 + offset) * scale), foot = r.y + r.h / 2 - (int)(offset * scale);
    int seen = 0, highest = SPIKE_H;
    Uint32 ink = 0;                                             /* the colour of the trace, from the top of the spike */
    for (int y = r.y + 10; y < SPIKE_H && !ink; y++) for (int x = 0; x < SPIKE_W; x++)      /* below the arrow of the trigger */
        if (s->with[y * SPIKE_W + x] != s->without[y * SPIKE_W + x]) { highest = y; ink = s->with[y * SPIKE_W + x]; break; }
    for (double t = first; t < t0 + span && !why[0]; t += period) {
        if (t < t0) continue;
        const int x = r.x + (int)((t - t0) / span * r.w);
        if (x < r.x + 2 || x > r.x + r.w - 2) continue;
        seen++;
        int gaps = 0;           /* the level of the trigger is drawn across it */
        for (int y = top + 1; y < foot && !why[0]; y++) {       /* a line from foot to top */
            bool there = false;
            for (int dx = -3; dx <= 3; dx++)
                there |= s->with[y * SPIKE_W + x + dx] == ink && s->without[y * SPIKE_W + x + dx] != ink;
            if (!there && ++gaps > 2) snprintf(why, size, "nothing drawn at %d,%d, where the spike at %.6g s has to be", x, y, t);
        }
    }
    if (!why[0] && seen && abs(highest - top) > 1) snprintf(why, size, "the top is at row %d and belongs at row %d", highest, top);
    if (!seen) snprintf(why, size, "no spike falls in the window from %.6g s", t0);
    return seen;
}

/* Docked and popped out, in both styles */
static void spike_everywhere(SpikeView *s, const char *what, double first, double period) {
    UIState *ui = &s->app->ui;
    const Rect docked = ui->scope_rect;
    const int style = g_draw_style;
    char why[4][160], *bad = NULL;
    for (int k = 0; k < 4; k++) {
        g_draw_style = k % 2 ? STYLE_SCHEMATIC : STYLE_SYNTHWAVE;
        ui->scope_popped_out = ui->scope_panel_active = k >= 2;
        if (k >= 2) ui_layout_popup_scope(ui, SPIKE_W, SPIKE_H);
        else ui->scope_rect = docked;
        spike_look(s, first, period, why[k], sizeof why[k]);
        if (!bad && why[k][0]) bad = why[k];
    }
    g_draw_style = style;
    ui->scope_popped_out = ui->scope_panel_active = false;
    ui->scope_rect = docked;
    spike_expect(s, !bad, "%s: 10 V high, docked and popped out, in colour and black on white%s%s", what, bad ? ". " : "", bad ? bad : "");
}

/* What the panel writes between the two cursors */
static bool spike_gated(SpikeView *s, double from, double to, const char *want) {
    static UiTextRecord record;
    UIState *ui = &s->app->ui;
    ui->scope_cursor_mode = true;
    ui->scope_cursor_type = 1;
    ui->cursor1_time = from;
    ui->cursor2_time = to;
    record.count = 0;
    ui_record_texts(&record);
    spike_picture(s, s->with);
    ui_record_texts(NULL);
    ui->scope_cursor_mode = false;
    for (int i = 0; i < record.count; i++) if (!strcmp(record.text[i].text, want)) return true;
    for (int i = 0; i < record.count; i++) if (strstr(record.text[i].text, "Vpp")) printf("       between the cursors:%s, not%s\n", record.text[i].text, want);
    return false;
}

static int spike_view_test(void) {
    SpikeView view = { .app = calloc(1, sizeof(App)) }, *s = &view;
    s->surface = SDL_CreateRGBSurfaceWithFormat(0, SPIKE_W, SPIKE_H, 32, SDL_PIXELFORMAT_ARGB8888);
    s->ren = s->surface ? SDL_CreateSoftwareRenderer(s->surface) : NULL;
    s->with = calloc((size_t)SPIKE_W * SPIKE_H, sizeof *s->with);
    s->without = calloc((size_t)SPIKE_W * SPIKE_H, sizeof *s->without);
    App *app = s->app;
    if (!app || !s->ren || !s->with || !s->without) { printf("[FAIL] spike view: no renderer\n"); return 1; }
    app->render = render_create(s->ren);
    app->circuit = circuit_create();
    app->simulation = simulation_create(app->circuit);
    app->simulation->lean_currents = true;
    ui_init(&app->ui);
    app->ui.window_width = SPIKE_W;
    app->ui.window_height = SPIKE_H;
    app->analysis.auto_measure = true;
    snprintf(app->cli_shot_path, sizeof app->cli_shot_path, "none");    /* frames of a sixtieth of a second, whatever the clock says */
    app->cli_allow_steady = true;
    Simulation *sim = app->simulation;
    UIState *ui = &app->ui;
    WaveformMeasurements *m = &app->analysis.measurements[0];
    char deck[256], what[120];

    /* One pulse, at sample lengths from 1 to 50 us, and in a record that keeps one sample in seven */
    static const struct { double look; int keep; } lives[] = { {1e-6, 1}, {3e-6, 1}, {1e-5, 1}, {5e-5, 1}, {1e-6, 7}, {3e-6, 7} };
    for (int k = 0; k < (int)(sizeof lives / sizeof lives[0]); k++) {
        const double look = lives[k].look, point = look * lives[k].keep, at = 200.37 * point;
        snprintf(deck, sizeof deck, "V1 in 0 PULSE(0 10 %.10g 1n 1n 10n 100)\nR1 in a 50\nR2 a 0 1e9\n", at);
        if (!spike_load(s, deck, 20 * point)) { spike_expect(s, false, "circuit %d", k); continue; }
        app_run_simulation(app);
        spike_pace(s, look);
        simulation_set_history_span(sim, .999 * lives[k].keep * MAX_HISTORY * look);
        for (int i = 0; i < 260 * lives[k].keep && simulation_step(sim); i++) {}
        app_step_simulation(app);
        snprintf(what, sizeof what, "sample %g s, one in %d kept", look, lives[k].keep);
        spike_everywhere(s, what, at + 1e-9, 100);
        WaveformMeasurements plain = {0};
        static double t[MAX_HISTORY], v[MAX_HISTORY];
        int n = simulation_get_history(sim, 0, t, v, MAX_HISTORY);
        analysis_measure_waveform(&plain, t, v, n);
        spike_expect(s, m->valid && fabs(m->v_max - 10) < .001 && fabs(m->v_min) < .001 && fabs(m->v_pp - 10) < .001 && fabs(plain.v_pp) < .001,
                     "%s: maximum %.4g V, minimum %.4g V, peak to peak %.4g V, from samples that span %.2g V", what, m->v_max, m->v_min, m->v_pp, plain.v_pp);
        plain.v_max = m->v_max; plain.v_min = m->v_min; plain.v_pp = m->v_pp;
        spike_expect(s, !memcmp(&plain, m, sizeof plain), "%s: average, RMS and timing stay with the evenly spaced samples", what);
        const double x = (at - ui->scope_view_t0) / ui->scope_view_span;
        spike_expect(s, spike_gated(s, x - .1, x + .1, " Vpp 10V") && !spike_gated(s, x + .02, x + .2, " Vpp 10V"),
                     "%s: peak to peak between the cursors counts the spike when it lies between them, and only then", what);
    }

    /* A single sweep. The app runs through many times the record between two pictures, so it has to stop by itself. */
    if (spike_load(s, "V1 in 0 PWL(0 0 1.00013m 0 1.000131m 10 1.000141m 10 1.000142m 0)\nR1 in a 50\nR2 a 0 1e9\n", 2e-5)) {
        app_run_simulation(app);
        ui->trigger_mode = TRIG_SINGLE;
        ui->trigger_edge = TRIG_EDGE_RISING;
        ui->trigger_level = 5;
        ui->scope_auto_vdiv_pending = false;
        app_update(app);
        spike_picture(s, s->with);
        const bool caught = ui->triggered && ui->scope_capture_valid && sim->time < 2e-3;
        const double when = ui->scope_last_trigger_time;
        for (int k = 0; k < 3; k++) { app_update(app); spike_picture(s, s->with); }
        spike_expect(s, caught && fabs(when - 1.00013e-3) < 2e-8 && ui->scope_last_trigger_time == when,
                     "single sweep: triggered at %.8g s on a spike at 0.00100013 s, and held to %.3g s", when, sim->time);
        spike_everywhere(s, "single sweep, held", 1.000131e-3, 100);
        spike_expect(s, m->valid && fabs(m->v_pp - 10) < .001, "single sweep, held: peak to peak %.4g V", m->v_pp);
    }

    /* A paused capture, with fewer steps than the picture has room for and with many more */
    static const int steps[] = { 400, 3000, 40000 };
    for (int k = 0; k < 3; k++) {
        if (!spike_load(s, "V1 in 0 PULSE(0 10 2.500033m 1n 1n 10n 100)\nR1 in a 50\nR2 a 0 1e9\n", 1e-3)) { spike_expect(s, false, "capture"); continue; }
        char said[8] = "";
        app_show_netlist(app, (NetlistPreview){ .span = 4e-3, .steps = steps[k] }, said, "");
        ui->scope_rect = (Rect){ 200, 40, 420, 240 };
        snprintf(what, sizeof what, "paused capture of %d steps", steps[k]);
        spike_expect(s, sim->preview && sim->preview_steps == steps[k] && sim->state == SIM_PAUSED && fabs(m->v_pp - 10) < .001 &&
                     fabs(ui->preview_summary.high[0] - 10) < .001, "%s: peak to peak %.4g V", what, m->v_pp);
        spike_everywhere(s, what, 2.500034e-3, 100);
        const double x = (2.500034e-3 - ui->scope_view_t0) / ui->scope_view_span;
        spike_expect(s, spike_gated(s, x - .1, x + .1, " Vpp 10V") && !spike_gated(s, x + .02, x + .2, " Vpp 10V"), "%s: between the cursors", what);
    }

    /* A cycle that is shown again without solving */
    if (spike_load(s, "V1 in 0 PULSE(0 10 333.3u 1n 1n 10n 1m)\nR1 in a 50\nR2 a 0 1e9\n", 2e-4)) {
        app_run_simulation(app);
        spike_pace(s, 1e-5);
        int frames = 0;
        while (frames < 600 && !ui->sim_steady && sim->state == SIM_RUNNING) { app_update(app); frames++; }
        const bool locked = ui->sim_steady;
        unsigned long solved = sim->integration_steps;
        for (int k = 0; k < 5; k++) app_update(app);
        spike_expect(s, locked && ui->sim_steady && sim->integration_steps == solved, "replay: the cycle is shown again after %d frames, without a step", frames);
        spike_everywhere(s, "replay", 333.301e-6, 1e-3);
        spike_expect(s, m->valid && fabs(m->v_pp - 10) < .001, "replay: peak to peak %.4g V", m->v_pp);

        /* Autoset has only the spikes to go by, and the trace has to stand still on them. */
        ui_scope_autoset(ui, sim);
        spike_pace(s, 1e-5);
        const double window = 10 * ui->scope_time_div, top = (10 + ui->scope_channels[0].offset) / ui->scope_volt_div;
        spike_expect(s, ui->trigger_level > 0 && ui->trigger_level < 10 && window >= .75e-3 && window <= 2.55e-3 && top > .5 && top <= 4,
                     "Autoset: trigger at %.4g V, %.3g s across, the spike %.3g divisions up", ui->trigger_level, window, top);
        double least = 1, most = 0;
        for (int k = 0; k < 6; k++) {
            app_update(app);
            spike_picture(s, s->with);
            const double phase = ui->triggered ? fmod(ui->scope_last_trigger_time, 1e-3) : NAN;
            least = fmin(least, phase);
            most = fmax(most, phase);
        }
        spike_expect(s, ui->triggered && most - least < 2e-8 && fabs(least - 333.3e-6) < 2e-8, "Autoset: the trace stands still on the spike, within %.2g s", most - least);
        spike_everywhere(s, "after Autoset", 333.301e-6, 1e-3);
    }

    /* A fitted band and an AC view make room for the spike, too. */
    if (spike_load(s, "V1 in 0 PULSE(0 10 2.00037m 1n 1n 10n 100)\nR1 in a 50\nR2 a 0 1e9\n", 2e-4)) {
        circuit_add_probe(app->circuit, app->circuit->probes[0].node_id, 0, 0);
        ui_update_scope_channels(ui, app->circuit);
        app_run_simulation(app);
        simulation_set_time_step(sim, 1e-5);
        for (int i = 0; i < 260 && simulation_step(sim); i++) {}
        for (int fit = 0; fit < 2; fit++) {
            ui->scope_stacked = ui->scope_stack_fit = fit;
            ui->scope_ac_coupling = !fit;
            ui->scope_volt_div = 2;
            spike_picture(s, s->with);
            const double top = ui->scope_ch_center[0] - (10 + ui->scope_ch_shift[0]) * ui->scope_ch_scale[0];
            const double foot = ui->scope_ch_center[0] - ui->scope_ch_shift[0] * ui->scope_ch_scale[0];
            spike_expect(s, top >= ui->scope_ch_top[0] && foot <= ui->scope_ch_top[0] + ui->scope_ch_height[0] && foot - top > ui->scope_ch_height[0] / 4.,
                         "%s: the spike goes from row %.0f to %.0f, in a band from %d to %d", fit ? "fitted band" : "AC view", foot, top,
                         ui->scope_ch_top[0], ui->scope_ch_top[0] + ui->scope_ch_height[0]);
        }
    }

    /* An open contact of 1 Gohm makes 5 GV out of the 5 A of a coil. That is in the record and in the picture, and no
       scale is made for it, or 300 V next to it would be a flat line. */
    for (int sign = 1; sign >= -1; sign -= 2) {
        char deck[300];
        snprintf(deck, sizeof deck, "V1 in 0 %d\nR1 in b 60\nL1 b a .3\nS1 a 0 ctl 0 SM\nVC ctl 0 PULSE(5 0 2.00037m 1n 1n 10 100)\n"
                                    ".model SM SW(VT=2.5 RON=.1 ROFF=1e9)\n", 300 * sign);
        const char *way = sign > 0 ? "up" : "down";
        if (!spike_load(s, deck, 2e-4)) { spike_expect(s, false, "a kick %s", way); continue; }
        app_run_simulation(app);
        spike_pace(s, 1e-5);
        for (int i = 0; i < 260 && simulation_step(sim); i++) {}
        static ProbeRange all[MAX_HISTORY];
        ProbeRange kick = {0};
        for (int i = simulation_get_ranges(sim, 0, all, MAX_HISTORY) - 1; i >= 0; i--) probe_range_join(&kick, &all[i]);
        spike_expect(s, (sign > 0 ? kick.high : -kick.low) > 1e9, "a kick %s: recorded from %.3g to %.3g V", way, kick.low, kick.high);

        ui->scope_auto_vdiv_pending = true;
        for (int i = 0; i < 100 && ui->scope_auto_vdiv_pending; i++) app_update(app);
        const double first = ui->scope_volt_div;
        ui_scope_autoset(ui, sim);
        const double autoset = ui->scope_volt_div;
        circuit_add_probe(app->circuit, app->circuit->probes[0].node_id, 0, 0);
        ui_update_scope_channels(ui, app->circuit);
        ui->scope_time_div = 1e-3;
        ui->scope_stacked = ui->scope_stack_fit = true;
        spike_picture(s, s->with);
        const double band = ui->scope_band_vdiv[0];
        ui->scope_stacked = ui->scope_stack_fit = false;
        char said[8] = "";
        bool loaded = spike_load(s, deck, 2e-4);
        if (loaded) app_show_netlist(app, (NetlistPreview){ .span = 4e-3, .steps = 400 }, said, "");
        const double paused = ui->scope_volt_div;
        spike_expect(s, first <= 200 && autoset <= 200 && band > 0 && band <= 200 && loaded && paused <= 200,
                     "300 V next to a kick %s: %g V a division at first, %g after Autoset, %g in a fitted band, %g in a paused capture", way, first, autoset, band, paused);
        spike_expect(s, fmax(fabs(m->v_max), fabs(m->v_min)) > 1e9, "a kick %s: measured from %.3g to %.3g V", way, m->v_min, m->v_max);
    }

    /* Further off the screen than a whole number of pixels can say: still a line to the edge on its own side */
    for (int sign = 1; sign >= -1 && spike_load(s, "V1 a 0 0\nR1 a 0 1k\n", 1e-4); sign -= 2) {
        simulation_clear_history(sim);
        for (int i = 0; i <= 100; i++) {
            ProbeRange some[MAX_PROBES] = {{0}};
            if (i == 70) some[0] = sign > 0 ? (ProbeRange){ 0, 5e9, 695e-6, 695e-6 } : (ProbeRange){ -5e9, 0, 695e-6, 695e-6 };
            simulation_record_point(sim, i * 1e-5, (double[MAX_PROBES]){0}, some);
        }
        ui->scope_volt_div = 1e-3;
        spike_pictures(s);
        const Rect r = ui->scope_rect;
        const int middle = r.y + r.h / 2;
        int above = 0, below = 0;
        for (int y = r.y + 1; y < r.y + r.h; y++) {
            bool drawn = false;
            for (int x = r.x + 20; x < r.x + r.w - 20; x++) drawn |= s->with[y * SPIKE_W + x] != s->without[y * SPIKE_W + x];
            if (abs(y - middle) > 3) *(y < middle ? &above : &below) += drawn;
        }
        spike_expect(s, (sign > 0 ? above : below) > r.h / 2 - 10 && !(sign > 0 ? below : above),
                     "5 GV %s at 1 mV a division: a line of %d rows above the middle and %d below it", sign > 0 ? "up" : "down", above, below);
    }

    printf("\nspike-view-test: %d checks, %d failed\n", s->checks, s->fails);
    int fails = s->fails;
    steady_free(&app->steady);
    simulation_free(app->simulation);
    circuit_free(app->circuit);
    render_free(app->render);
    destroy_test_renderer(s->ren);
    SDL_FreeSurface(s->surface);
    free(s->with);
    free(s->without);
    free(app);
    return fails ? 1 : 0;
}

static int readout_test(void) {
    static const struct { double value; const char *volts, *time; } rows[] = {
        { 0, "0V", "0s" }, { -0.0, "0V", "0s" }, { -2.08e-17, "0V", "0s" }, { 3e-16, "0V", "0s" },
        { 2.5e-9, "2.5nV", "2.5ns" }, { -4e-10, "-0.4nV", "-400ps" }, { 1.5e-6, "1.5uV", "1.5us" },
        { -.012, "-12mV", "-12ms" }, { 3.3, "3.3V", "3.3s" }, { -1200, "-1.2kV", NULL },
    };
    int fails = 0;
    for (unsigned i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        char v[32], t[32];
        fmt_volt_eng(v, sizeof v, rows[i].value);
        fmt_time_eng(t, sizeof t, rows[i].value);
        if (strcmp(v, rows[i].volts)) {
            printf("[FAIL] readout: %g V is written as %s, not %s\n", rows[i].value, v, rows[i].volts);
            fails++;
        }
        if (rows[i].time && strcmp(t, rows[i].time)) {
            printf("[FAIL] readout: %g s is written as %s, not %s\n", rows[i].value, t, rows[i].time);
            fails++;
        }
    }
    return fails + readout_sweep("the cursor's voltage", fmt_volt_eng, 1e-9, 1e12, 0) +
           readout_sweep("time", fmt_time_eng, 1e-12, 1e6, 0) + readout_sweep("frequency", fmt_freq_eng, 1, 1e12, 0) +
           readout_sweep("the scope's voltage", ui_volt_readout, 1e-9, 1e12, 0) +
           readout_sweep("a probe's voltage", render_volt_str, 0, 1e12, .0051) +
           readout_sweep("a part's value", write_part_value, 1e-12, 1e15, 0);
}

static Uint32 pixel_at(const SDL_Surface *s, int x, int y) {
    Uint32 p;
    memcpy(&p, (const Uint8 *)s->pixels + y * s->pitch + x * 4, 4);
    return p & 0xffffff;
}

/* The Net tool, driven as a hand drives it: a source and a divider with nothing between them but a name. */
typedef struct { UIState *ui; InputState *in; RenderContext *view; Circuit *c; } NetBench;

static void net_click(NetBench *b, float wx, float wy) {
    int x, y;
    render_world_to_screen(b->view, wx, wy, &x, &y);
    SDL_Event ev = { .button = { .type = SDL_MOUSEBUTTONDOWN, .button = SDL_BUTTON_LEFT, .x = x, .y = y, .clicks = 1 } };
    input_handle_event(b->in, &ev, b->c, b->view, b->ui);
    ev.type = ev.button.type = SDL_MOUSEBUTTONUP;
    input_handle_event(b->in, &ev, b->c, b->view, b->ui);
}

static void net_key(NetBench *b, SDL_Keycode key) {
    SDL_Event ev = { .key = { .type = SDL_KEYDOWN, .keysym = { .sym = key } } };
    input_handle_event(b->in, &ev, b->c, b->view, b->ui);
}

/* What was in the field goes, the text is typed and Enter pressed. The app applies it on that action. */
static bool net_type(NetBench *b, const char *text) {
    if (!b->in->editing_property || b->in->editing_prop_type != PROP_NET_NAME) return false;
    while (b->in->input_len) net_key(b, SDLK_BACKSPACE);
    for (const char *s = text; *s; s++) {
        SDL_Event ev = { .text = { .type = SDL_TEXTINPUT, .text = { *s, 0 } } };
        input_handle_event(b->in, &ev, b->c, b->view, b->ui);
    }
    net_key(b, SDLK_RETURN);
    const bool asked = b->in->pending_ui_action == UI_ACTION_PROP_APPLY;
    b->in->pending_ui_action = 0;
    return asked && input_apply_net_name(b->in, b->c);
}

static double net_volts(Circuit *c, int node) {
    Simulation *sim = simulation_create(c);
    const bool ok = simulation_dc_analysis(sim);
    const double v = circuit_get_node(c, node) ? circuit_get_node(c, node)->voltage : NAN;
    simulation_free(sim);
    return ok ? v : NAN;
}

static int net_name_test(void) {
    int fails = 0, checks = 0;
    NetBench b = { calloc(1, sizeof *b.ui), calloc(1, sizeof *b.in) };
    SDL_Surface *surface = SDL_CreateRGBSurfaceWithFormat(0, 1280, 800, 32, SDL_PIXELFORMAT_ARGB8888);
    SDL_Renderer *ren = surface ? SDL_CreateSoftwareRenderer(surface) : NULL;
    b.view = ren ? render_create(ren) : NULL;
    b.c = circuit_create();
    if (!b.ui || !b.in || !b.view || !b.c) { printf("[FAIL] net  no renderer\n"); return 1; }
    ui_init(b.ui);
    input_init(b.in);
    b.ui->window_width = 1280; b.ui->window_height = 800;
    b.view->show_values = true;
    ui_update_layout(b.ui);
#define NET_CHECK(good, ...) do { checks++; if (!(good)) { printf("[FAIL] net  " __VA_ARGS__); printf("\n"); fails++; } } while (0)
    float x, y;
    render_screen_to_world(b.view, 420, 320, &x, &y);
    x = snap_to_grid(x); y = snap_to_grid(y);
    Component *v = component_create(COMP_DC_VOLTAGE, x, y), *g1 = component_create(COMP_GROUND, x, y + 60);
    Component *top = component_create(COMP_RESISTOR, x + 200, y - 40), *low = component_create(COMP_RESISTOR, x + 240, y);
    Component *g2 = component_create(COMP_GROUND, x + 240, y + 60);
    low->rotation = 90;
    v->props.dc_voltage.voltage = 5;
    Component *all[] = { v, g1, top, low, g2 };
    for (int i = 0; i < 5; i++) circuit_add_component(b.c, all[i]);
    const int far_end = circuit_create_node(b.c, x + 100, y - 40);
    circuit_add_wire(b.c, far_end, top->node_ids[0]);
    const int out = low->node_ids[0], source = v->node_ids[0];
    NET_CHECK(fabs(net_volts(b.c, out)) < 1e-6, "the divider has a voltage before anything joins it to the source");

    net_key(&b, SDLK_n);
    NET_CHECK(b.in->current_tool == TOOL_NET, "N does not pick the Net tool");
    net_click(&b, x, y - 40);
    NET_CHECK(b.in->selected_net_id == source && net_type(&b, "VCC"), "a click on the source's pin does not take a name");
    net_click(&b, x + 104, y - 40);
    NET_CHECK(b.in->selected_net_id == far_end && net_type(&b, " vcc "), "a click on the wire does not take a name");
    NET_CHECK(circuit_net_places(b.c, "Vcc") == 2, "VCC is at %d places instead of 2", circuit_net_places(b.c, "Vcc"));
    NET_CHECK(fabs(net_volts(b.c, out) - 2.5) < 1e-6, "the same name does not join: %g V", net_volts(b.c, out));

    circuit_undo(b.c);
    NET_CHECK(fabs(net_volts(b.c, out)) < 1e-6 && circuit_net_places(b.c, "VCC") == 1, "undo leaves the name on");
    circuit_redo(b.c);
    NET_CHECK(fabs(net_volts(b.c, out) - 2.5) < 1e-6, "redo does not join them again");

    /* taking back a delete has to bring the name back, or the pin hangs on nothing */
    for (int round = 0; round < 2; round++) {
        circuit_delete_wire(b.c, b.c->wires[0].id);
        NET_CHECK(fabs(net_volts(b.c, out)) < 1e-6, "the deleted wire still joins");
        circuit_undo(b.c);
        NET_CHECK(b.c->num_wires == 1 && fabs(net_volts(b.c, out) - 2.5) < 1e-6, "a wire brought back has lost its net: %g V", net_volts(b.c, out));
        circuit_redo(b.c);
        circuit_undo(b.c);
        NET_CHECK(fabs(net_volts(b.c, out) - 2.5) < 1e-6, "deleted and brought back twice, the wire has lost its net");
        circuit_delete_component(b.c, v->id);
        NET_CHECK(circuit_net_places(b.c, "VCC") == 1, "the name of a deleted pin stays behind");
        circuit_undo(b.c);
        v = NULL;
        for (int i = 0; i < b.c->num_components; i++) if (b.c->components[i]->type == COMP_DC_VOLTAGE) v = b.c->components[i];
        NET_CHECK(v && fabs(net_volts(b.c, out) - 2.5) < 1e-6, "a part brought back has lost its net: %g V", net_volts(b.c, out));
        if (!v) return 1;
    }

    static const char *const refused[] = { "0", "gnd", "GND", "a b", "V(1)", "a,b", "sixteen_letters_" };
    for (int i = 0; i < 7; i++) {
        const int undo = b.c->undo_count;
        net_click(&b, x, y - 40);
        NET_CHECK(!net_type(&b, refused[i]) && b.in->refused[0] && b.c->undo_count == undo && circuit_net_places(b.c, "VCC") == 2,
                  "'%s' is taken as a name, or refused without a reason", refused[i]);
        input_cancel_property_edit(b.in);
    }
    net_click(&b, x + 100, y + 40);
    NET_CHECK(!b.in->selected_net_id && !b.in->editing_property, "a click beside everything names something");

    /* its flag can be picked, and Delete takes the name off */
    static NetTag tag[MAX_NODES];
    const int tags = circuit_net_tags(b.c, tag, MAX_NODES);
    NET_CHECK(tags == 2, "%d flags instead of 2", tags);
    input_set_tool(b.in, TOOL_SELECT);
    for (int i = 0; i < tags; i++) {
        const int at = tag[i].node->id;
        net_click(&b, (tag[i].x0 + tag[i].x1) / 2, (tag[i].y0 + tag[i].y1) / 2);
        NET_CHECK(b.in->selected_net_id == at, "a click on the flag of node %d picks %d", at, b.in->selected_net_id);
    }
    b.view->show_values = false;
    net_click(&b, tag[0].x0 + 1, tag[0].y0 + 1);
    NET_CHECK(!b.in->selected_net_id, "a click picks a flag that is hidden");
    b.view->show_values = true;
    input_cancel_action(b.in);
    net_click(&b, (tag[0].x0 + tag[0].x1) / 2, (tag[0].y0 + tag[0].y1) / 2);
    net_key(&b, SDLK_DELETE);
    NET_CHECK(circuit_net_places(b.c, "VCC") == 1 && b.c->num_components == 5 && fabs(net_volts(b.c, out)) < 1e-6, "Delete does not take the name off");
    circuit_undo(b.c);

    /* the panel offers the name of a picked wire, and the file keeps it */
    net_click(&b, x + 130, y - 40);
    NET_CHECK(b.in->selected_wire_idx == 0 && b.in->selected_net_id == circuit_get_node(b.c, b.c->wires[0].start_node_id)->id, "a picked wire does not offer its name");
    const char *file = "net_name_test.cpg";
    Circuit *again = circuit_create();
    NET_CHECK(file_save_circuit(b.c, file) && file_load_circuit(again, file) && circuit_net_places(again, "VCC") == 2, "a file loses the names");
    remove(file);
    circuit_free(again);

    /* a circuit placed twice keeps to itself */
    for (int t = CIRCUIT_NONE + 1; t < CIRCUIT_TYPE_COUNT; t++) {
        Circuit *c = circuit_create();
        circuit_place_template(c, (CircuitTemplateType)t, 0, 0);
        const int first = c->next_node_id;
        bool named = false;
        for (int i = 0; i < c->num_nodes; i++) named |= c->nodes[i].name[0] != 0;
        if (named) {
            circuit_place_template(c, (CircuitTemplateType)t, 0, 3000);
            int shared = 0;
            for (int i = 0; i < c->num_nodes; i++)
                for (int j = i + 1; j < c->num_nodes; j++)
                    shared += (c->nodes[i].id < first) != (c->nodes[j].id < first) && c->nodes[i].name[0] && !SDL_strcasecmp(c->nodes[i].name, c->nodes[j].name);
            NET_CHECK(!shared, "%s placed twice shares %d names with its copy", circuit_template_get_info((CircuitTemplateType)t)->name, shared);
        }
        circuit_free(c);
    }
#undef NET_CHECK
    printf("net-name: %d checks, %d failed\n", checks, fails);
    circuit_free(b.c);
    render_free(b.view);
    destroy_test_renderer(ren);
    SDL_FreeSurface(surface);
    free(b.in); free(b.ui);
    return fails != 0;
}

/* The search finds a part by the name it goes by, and what it finds is what gets placed.
   "battery" used to put a DC source first, because that part's keywords mention one, and no
   named part - LM741, 2N3904 - could be found at all. */
static int search_test(void) {
    int fails = 0, asked = 0;
    UIState *ui = calloc(1, sizeof *ui);
    InputState *in = calloc(1, sizeof *in);
    SDL_Surface *surface = SDL_CreateRGBSurfaceWithFormat(0, 1280, 800, 32, SDL_PIXELFORMAT_ARGB8888);
    SDL_Renderer *ren = surface ? SDL_CreateSoftwareRenderer(surface) : NULL;
    RenderContext *view = ren ? render_create(ren) : NULL;
    if (!ui || !in || !view) { printf("[FAIL] search: no renderer\n"); return 1; }
    ui_init(ui);
    input_init(in);
    ui->window_width = 1280; ui->window_height = 800;
    ui_update_layout(ui);
    for (int i = 1; i < COMP_TYPE_COUNT; i++) {
        const ComponentTypeInfo *info = component_get_info((ComponentType)i);
        if (!info || !info->name || !info->name[0]) continue;
        asked++;
        ui_spotlight_open(ui);
        ui_spotlight_text_input(ui, info->name);
        const ComponentTypeInfo *first = ui->spotlight_num_results ? component_get_info(ui->spotlight_results[0]) : NULL;
        if (!first || strcmp(first->name, info->name)) {
            printf("[FAIL] search '%s' puts '%s' first\n", info->name, first ? first->name : "nothing");
            fails++;
        }
        ui_spotlight_close(ui);
    }
    for (int i = 0; i < component_part_count(); i++) {
        const PartModel *m = component_part_at(i);
        Circuit *c = circuit_create();
        SDL_Event ev;
        asked++;
        ui_spotlight_open(ui);
        ui_spotlight_text_input(ui, m->part);
        memset(&ev, 0, sizeof ev);
        ev.type = SDL_KEYDOWN; ev.key.keysym.sym = SDLK_RETURN;
        input_handle_event(in, &ev, c, view, ui);
        memset(&ev, 0, sizeof ev);
        ev.type = SDL_MOUSEBUTTONDOWN; ev.button.button = SDL_BUTTON_LEFT; ev.button.x = 520; ev.button.y = 400;
        input_handle_event(in, &ev, c, view, ui);
        if (c->num_components != 1 || c->components[0]->type != m->type || strcmp(c->components[0]->part, m->part)) {
            printf("[FAIL] search '%s' places %s '%s'\n", m->part,
                   c->num_components ? component_get_info(c->components[0]->type)->name : "nothing",
                   c->num_components ? c->components[0]->part : "");
            fails++;
        }
        ui_spotlight_close(ui);
        input_forget_circuit(in);
        circuit_free(c);
    }
    printf("search: %d names typed, %d failures\n", asked, fails);
    render_free(view);
    destroy_test_renderer(ren);
    SDL_FreeSurface(surface);
    free(in); free(ui);
    return fails;
}

/* What is drawn around the canvas, read back as pixels: a button that is on looks on, a slider
   shows where it stands, a list ends where its contents end, and the frame hides nothing. */
static int chrome_test(void) {
    static const int widths[] = {960, 1024, 1280, 1366, 1410, 1600};
    const int H = 800, saved_style = g_draw_style;
    int fails = 0;
#define CHROME_CHECK(ok, ...) do { if (!(ok)) { \
        printf("[FAIL] chrome %d px: ", w); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)
    for (int k = 0; k < (int)(sizeof widths / sizeof widths[0]); k++) {
        const int w = widths[k];
        UIState *ui = calloc(1, sizeof *ui);
        SDL_Surface *s = SDL_CreateRGBSurfaceWithFormat(0, w, H, 32, SDL_PIXELFORMAT_ARGB8888);
        SDL_Renderer *ren = s ? SDL_CreateSoftwareRenderer(s) : NULL;
        if (!ui || !ren) { printf("[FAIL] chrome: no renderer\n"); return fails + 1; }
        ui_init(ui);
        ui->window_width = w; ui->window_height = H;
        ui_update_layout(ui);

        ui->speed_value = 1;
        Uint32 off = 0;
        for (int on = 0; on < 2; on++) {
            g_draw_style = on ? STYLE_SCHEMATIC : STYLE_SYNTHWAVE;
            ui_render_toolbar(ui, ren);
            SDL_RenderPresent(ren);
            Uint32 fill = pixel_at(s, ui->btn_style.bounds.x + 3, ui->btn_style.bounds.y + 3);
            if (!on) off = fill;
            else CHROME_CHECK(fill != off, "a button looks the same on and off");
        }
        g_draw_style = saved_style;
        Uint32 flow_off = 0;
        for (int on = 0; on < 2; on++) {
            ui->btn_flow.toggled = on != 0;
            ui_render_toolbar(ui, ren);
            SDL_RenderPresent(ren);
            Uint32 fill = pixel_at(s, ui->btn_flow.bounds.x + 3, ui->btn_flow.bounds.y + 3);
            if (!on) flow_off = fill;
            else CHROME_CHECK(fill != flow_off, "the Flow toggle looks the same on and off");
        }
        CHROME_CHECK(ui_handle_click(ui, ui->btn_flow.bounds.x + ui->btn_flow.bounds.w / 2,
                                     ui->btn_flow.bounds.y + ui->btn_flow.bounds.h / 2, true) == UI_ACTION_FLOW_TOGGLE,
                     "clicking Flow did not trigger UI_ACTION_FLOW_TOGGLE");
        int lit = 0, sx = ui->speed_slider.x + ui->speed_label_w;
        Uint32 empty = pixel_at(s, sx + ui->speed_slider.w / 2, ui->speed_slider.y + 5);
        for (int x = sx + 1; x < sx + ui->speed_slider.w - 1; x++)
            lit += pixel_at(s, x, ui->speed_slider.y + 5) != empty;
        CHROME_CHECK(lit > 1, "the speed slider shows nothing at 1x");

        ui_render_statusbar(ui, ren);
        CHROME_CHECK(ui->env_light_slider.w >= 40 && ui->env_temp_slider.w >= 40 &&
                     ui->env_light_slider.x > 200 &&
                     ui->env_temp_slider.x + ui->env_temp_slider.w + 36 <= w - 350,
                     "no room for the light and temperature sliders");
        /* Check status-bar non-overlap across adaptive & Steady badge states (including 1366 px). */
        for (int ad = 0; ad < 2; ad++) {
            for (int st = 0; st < 2; st++) {
                ui->adaptive_enabled = ad != 0;
                ui->sim_steady = st != 0;
                ui_render_statusbar(ui, ren);
                int dt_x = w - (w >= 1410 ? 490 : 350);
                int dt_end = dt_x + 56;
                if ((ad || st) && ui->brightness_slider.w > 0) {
                    int brt_l = ui->brightness_slider.x - 36;
                    int brt_r = ui->brightness_slider.x + ui->brightness_slider.w + 36;
                    CHROME_CHECK(brt_r <= dt_x || brt_l >= dt_end,
                                 "Brt slider [%d..%d] overlaps Steady/dt [%d..%d] (ad=%d st=%d)",
                                 brt_l, brt_r, dt_x, dt_end, ad, st);
                }
            }
        }
        ui->adaptive_enabled = false;
        ui->sim_steady = false;

        for (int tab = 0; tab < LTAB_COUNT; tab++)
            for (int filtered = 0; filtered < 2; filtered++) {
                ui->left_tab = tab;
                strcpy(ui->palette_filter, filtered ? "led" : "");
                ui->palette_scroll_offset = 100000;
                ui_render_palette(ui, ren);
                SDL_RenderPresent(ren);
                int end = MAX(0, ui->palette_content_height - ui->palette_visible_height);
                CHROME_CHECK(ui->palette_scroll_offset <= end, "list %d%s is scrolled to %d and ends at %d",
                             tab, filtered ? " filtered" : "", ui->palette_scroll_offset, end);
            }
        ui->palette_scroll_offset = 0;
        for (int tab = 0; tab < LTAB_COUNT; tab++) {
            static const char *const typed[LTAB_COUNT] = { "hexadecimal", "digital clock" };
            const int want = tab == LTAB_PARTS ? UI_ACTION_SELECT_COMP + COMP_HEX_DISPLAY : UI_ACTION_SELECT_CIRCUIT + CIRCUIT_DIGITAL_CLOCK;
            ui->left_tab = tab;
            strcpy(ui->palette_filter, typed[tab]);
            ui_render_palette(ui, ren);
            const int rows = ui->palette_content_height;
            bool there = false;
            for (int y = TOOLBAR_HEIGHT + PALETTE_TOP_H; y < TOOLBAR_HEIGHT + PALETTE_TOP_H + 120 && !there; y += 4)
                there = ui_handle_click(ui, 20, y, true) == want;
            CHROME_CHECK(there, "'%s' in the filter box of list %d finds nothing to click", typed[tab], tab);
            CHROME_CHECK(rows < 120, "'%s' in the filter box leaves list %d %d high", typed[tab], tab, rows);
        }
        ui->left_tab = LTAB_PARTS;
        ui->palette_filter[0] = 0;
        ui_render_palette(ui, ren);
        for (int i = 0; i < ui->num_palette_items; i++) ui->palette_items[i].selected = false;
        Component *part = component_create(COMP_NMOS, 0, 0);
        ui_render_properties(ui, ren, part, NULL);
        SDL_RenderPresent(ren);
        int left = 0, right = 0, bar = TOOLBAR_HEIGHT + 3;
        for (int y = bar; y < bar + ui->properties_visible_height - 4; y++) {
            bool same = true, clear = true;
            for (int x = 1; x < WINDOW_TRIM; x++) {
                same = same && pixel_at(s, x, y) == pixel_at(s, 0, y);
                clear = clear && pixel_at(s, w - 1 - x, y) == pixel_at(s, w - 1, y);
            }
            left += !same;
            right += !clear;
        }
        CHROME_CHECK(!left && !right, "the frame covers %d lines of the left panel and %d of the right", left, right);
        component_free(part);

        part = component_create(COMP_OPAMP, 0, 0);
        part->props.opamp.ideal = true;
        ui->num_properties = 0;
        ui_render_properties(ui, ren, part, NULL);
        int vmax_y = 0, vmin_y = 0, r2r_ideal = 0;
        for (int i = 0; i < ui->num_properties; i++) {
            if (ui->properties[i].prop_type == PROP_OPAMP_VMAX) vmax_y = ui->properties[i].bounds.y;
            if (ui->properties[i].prop_type == PROP_OPAMP_VMIN) vmin_y = ui->properties[i].bounds.y;
            if (ui->properties[i].prop_type == PROP_OPAMP_R2R) r2r_ideal = 1;
        }
        CHROME_CHECK(vmax_y && vmin_y - vmax_y <= 18 && !r2r_ideal,
                     "an ideal op-amp has a %d px gap or dead R2R toggle (%d)", vmin_y - vmax_y, r2r_ideal);
        part->props.opamp.ideal = false;
        ui->num_properties = 0;
        ui_render_properties(ui, ren, part, NULL);
        int r2r_real = 0;
        for (int i = 0; i < ui->num_properties; i++)
            if (ui->properties[i].prop_type == PROP_OPAMP_R2R) r2r_real = 1;
        CHROME_CHECK(r2r_real, "a generic real op-amp is missing its R2R toggle");
        component_apply_part(part, "LM741");
        ui->num_properties = 0;
        ui_render_properties(ui, ren, part, NULL);
        int r2r_named = 0;
        for (int i = 0; i < ui->num_properties; i++)
            if (ui->properties[i].prop_type == PROP_OPAMP_R2R) r2r_named = 1;
        CHROME_CHECK(!r2r_named, "a fixed-headroom named op-amp (LM741) still draws a dead R2R toggle");
        component_free(part);

        ui_labels_cut = 0;
        for (int i = 1; i < COMP_TYPE_COUNT; i++) {
            int before = ui_labels_cut;
            const ComponentTypeInfo *info = component_get_info((ComponentType)i);
            part = info && info->name ? component_create((ComponentType)i, 0, 0) : NULL;
            if (!part) continue;
            ui_render_properties(ui, ren, part, NULL);
            CHROME_CHECK(ui_labels_cut == before, "%s has %d settings labels cut off by their fields", info->name, ui_labels_cut - before);
            component_free(part);
        }

        /* A 1080-line screen draws everything 1.2 times larger. */
        SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
        SDL_RenderClear(ren);
        SDL_RenderSetScale(ren, 1.2f, 1.2f);
        ui->window_width = (int)(w / 1.2f); ui->window_height = (int)(H / 1.2f);
        ui_render_neon_trim(ui, ren);
        SDL_RenderPresent(ren);
        int holes = 0;
        for (int x = 0; x < (int)(ui->window_width * 1.2f) - 1; x++)
            for (int y = 0; y < 5; y++) holes += !pixel_at(s, x, y);
        for (int y = 0; y < (int)(ui->window_height * 1.2f) - 1; y++)
            for (int x = 0; x < 5; x++) holes += !pixel_at(s, x, y);
        CHROME_CHECK(!holes, "the frame has %d holes at 1.2 times the size", holes);

        destroy_test_renderer(ren);
        SDL_FreeSurface(s);
        free(ui);
    }
#undef CHROME_CHECK
    printf("chrome: %d widths, %d failures\n", (int)(sizeof widths / sizeof widths[0]), fails);
    return fails;
}

/* On paper a round dot on a wire means a junction, so current may not be drawn as one there.
   Whatever it is drawn as has to leave the symbols alone and be there on the wires. */
static int paper_flow_test(void) {
    int fails = 0;
    const int saved_style = g_draw_style, saved_in = g_style_in_canvas;
    SDL_Surface *s = SDL_CreateRGBSurfaceWithFormat(0, 400, 200, 32, SDL_PIXELFORMAT_ARGB8888);
    SDL_Renderer *ren = s ? SDL_CreateSoftwareRenderer(s) : NULL;
    RenderContext *view = ren ? render_create(ren) : NULL;
    Circuit *c = circuit_create();
    if (!view || !c) { printf("[FAIL] paper flow: no renderer\n"); return 1; }
    Component *r = component_create(COMP_RESISTOR, 0, 0);
    circuit_add_component(c, r);
    int far_node = circuit_create_node(c, 160, 0);
    circuit_add_wire(c, r->node_ids[1], far_node);
    r->terminal_current[0] = c->wires[0].current = 0.01;
    float x0, y0, x1, y1;
    component_get_terminal_pos(r, 0, &x0, &y0);
    component_get_terminal_pos(r, 1, &x1, &y1);
    static Uint32 still[200][400];
    int part = 0, wire = 0;
    view->zoom = 1; view->offset_x = 100; view->offset_y = 100;
    view->sim_running = true;
    g_draw_style = STYLE_SCHEMATIC; g_style_in_canvas = 1;
    for (int on = 0; on < 2; on++) {
        view->show_current = on;
        SDL_FillRect(s, NULL, 0xffffffff);
        render_circuit(view, c);
        SDL_RenderPresent(ren);
        int a, b, d, e;
        render_world_to_screen(view, x0, y0, &a, &d);
        render_world_to_screen(view, x1, y1, &b, &e);
        for (int y = 0; y < 200; y++)
            for (int x = 0; x < 400; x++) {
                if (!on) still[y][x] = pixel_at(s, x, y);
                else if (still[y][x] != pixel_at(s, x, y)) {
                    if (x > a + 6 && x < b - 6) part++;     /* an arrowhead is about 6 long */
                    else if (x > b) wire++;
                }
            }
    }
    if (part || !wire) {
        printf("[FAIL] paper flow: the current changes %d pixels of the resistor and %d of the wire\n", part, wire);
        fails++;
    }
    g_draw_style = saved_style; g_style_in_canvas = saved_in;
    circuit_free(c);
    render_free(view);
    destroy_test_renderer(ren);
    SDL_FreeSurface(s);
    return fails;
}

static bool line_through(float ax, float ay, float bx, float by, float x0, float y0, float x1, float y1) {
    float in = 0, out = 1, d[2] = { bx - ax, by - ay }, at[2] = { ax, ay }, low[2] = { x0, y0 }, high[2] = { x1, y1 };
    for (int k = 0; k < 2; k++) {
        if (fabsf(d[k]) < 1e-6f) { if (at[k] <= low[k] || at[k] >= high[k]) return false; continue; }
        float a = (low[k] - at[k]) / d[k], b = (high[k] - at[k]) / d[k];
        in = fmaxf(in, fminf(a, b));
        out = fminf(out, fmaxf(a, b));
    }
    return in < out;
}

/* What the record of one frame holds that no eye can take apart: text on text, and text on a line */
static int drawn_clashes(const DrawnRecord *r, const char *name, bool with_lines) {
    int found = 0;
    for (int i = 0; i < r->texts; i++) {
        float x0 = r->text[i].x0 + 1.5f, y0 = r->text[i].y0 + 2, x1 = r->text[i].x1 - 1.5f, y1 = r->text[i].y1 - 2;
        for (int k = 0; k < i; k++)
            if (r->text[k].x0 + 1.5f < x1 && x0 < r->text[k].x1 - 1.5f && r->text[k].y0 + 2 < y1 && y0 < r->text[k].y1 - 2) {
                printf("[FAIL] drawn  %-34s '%s' over '%s' at (%.0f,%.0f)\n", name, r->text[i].s, r->text[k].s, r->text[i].x0, r->text[i].y0);
                found++;
            }
        for (int k = 0; with_lines && k < r->lines; k++)
            /* Letters stand on the lower edge: a line along it is on them, too */
            if (line_through(r->line[k].ax, r->line[k].ay, r->line[k].bx, r->line[k].by, x0, y0, x1, y1 + (r->line[k].ay == r->line[k].by ? 1.5f : 0))) {
                printf("[FAIL] drawn  %-34s a line from (%.0f,%.0f) to (%.0f,%.0f) runs through '%s' at (%.0f,%.0f)\n", name, r->line[k].ax,
                       r->line[k].ay, r->line[k].bx, r->line[k].by, r->text[i].s, r->text[i].x0, r->text[i].y0);
                found++;
                break;
            }
    }
    return found;
}

/* How far the worse one of a part's two pins stands from the nearest end of a drawn line */
static float pin_gap(const DrawnRecord *r, Component *p) {
    float worst = 0;
    for (int t = 0; t < p->num_terminals && p->num_terminals == 2; t++) {
        float x, y, best = 1e9f;
        component_get_terminal_pos(p, t, &x, &y);
        for (int i = 0; i < r->lines; i++)
            best = fminf(best, fminf(hypotf(r->line[i].ax - x, r->line[i].ay - y), hypotf(r->line[i].bx - x, r->line[i].by - y)));
        worst = fmaxf(worst, best);
    }
    return worst;
}

/* Letters are drawn by the canvas, by its probes and by the symbols themselves. This one asks the
   renderer what it really drew, so a symbol cannot put a letter where no other check looks. A part of
   two pins may stand on the diagonal, as the diodes of a bridge do. */
static int drawn_test(const char *only) {
    static DrawnRecord record;
    int fails = 0, parts = 0, circuits = 0;
    SDL_Surface *s = SDL_CreateRGBSurfaceWithFormat(0, 64, 64, 32, SDL_PIXELFORMAT_ARGB8888);
    SDL_Renderer *ren = s ? SDL_CreateSoftwareRenderer(s) : NULL;
    RenderContext *view = ren ? render_create(ren) : NULL;
    if (!view) { printf("[FAIL] drawn: no renderer\n"); return 1; }
    view->zoom = 4;
    view->offset_x = view->offset_y = 0;
    view->show_values = true;
    view->record = &record;
    for (int t = COMP_NONE + 1; t < COMP_TYPE_COUNT; t++) {
        const ComponentTypeInfo *info = component_get_info((ComponentType)t);
        if (!info || !info->name || (only && !strstr(info->name, only))) continue;
        bool diagonal = info->num_terminals == 2 && t != COMP_TLINE && t != COMP_BUS_TAP && t != COMP_VA;     /* these stand square */
        for (int turn = 0; turn < 360; turn += diagonal ? 45 : 90) {
            Circuit *c = circuit_create();
            Component *part = component_create((ComponentType)t, 0, 0);
            if (c && part && circuit_add_component(c, part) >= 0) {
                char what[64];
                part->rotation = turn;
                if (turn) snprintf(what, sizeof what, "%s, turned %d", info->name, turn);
                else snprintf(what, sizeof what, "%s", info->name);
                record.texts = record.lines = 0;
                render_circuit(view, c);
                fails += drawn_clashes(&record, what, true);
                parts += !turn;
                float gap = pin_gap(&record, part);
                if (gap > 1) {
                    printf("[FAIL] drawn %-40s a pin is %.0f units from the nearest line\n", what, gap);
                    fails++;
                }
                /* The box that fits a circuit into the window has to hold what is drawn, its margin less 4 units */
                float box[4], past = 0;
                if (circuit_drawn_extent(c, 0, box)) {
                    for (int i = 0; i < record.lines; i++) {
                        float ax = record.line[i].ax, ay = record.line[i].ay, bx = record.line[i].bx, by = record.line[i].by;
                        past = fmaxf(past, fmaxf(box[0] - fminf(ax, bx), fmaxf(ax, bx) - box[2]));
                        past = fmaxf(past, fmaxf(box[1] - fminf(ay, by), fmaxf(ay, by) - box[3]));
                    }
                }
                if (past > FIT_MARGIN - 4) {
                    printf("[FAIL] drawn %-40s reaches %.0f units past the box it is fitted by\n", what, past);
                    fails++;
                }
            }
            circuit_free(c);
        }
    }
    for (int t = CIRCUIT_NONE + 1; t < CIRCUIT_TYPE_COUNT; t++) {
        const CircuitTemplateInfo *info = circuit_template_get_info((CircuitTemplateType)t);
        if (!info || (only && !strstr(info->name, only))) continue;
        Circuit *c = circuit_create();
        if (c && circuit_place_template(c, (CircuitTemplateType)t, 0, 0) > 0) {
            for (int i = 0; i < c->num_probes; i++) c->probes[i].voltage = -123.45;    /* as long as it gets */
            record.texts = record.lines = 0;
            render_circuit(view, c);
            fails += drawn_clashes(&record, info->name, true);
            circuits++;
        }
        circuit_free(c);
    }
    printf("drawn-test: %d parts and %d circuits, %d places where text is covered\n", parts, circuits, fails);
    render_free(view);
    destroy_test_renderer(ren);
    SDL_FreeSurface(s);
    return fails;
}

/* A circuit as it opens in windows of many sizes, asked of the renderer: each letter has to land on the canvas. The
   zoom that fits is hardly ever one at which a letter is a whole number of pixels wide. The view is set when the
   circuit is placed, and looked at once it has run, because that is when its values fill in. */
static int opening_test(const char *only) {
    static const int window[][2] = {
        {1024, 600}, {1100, 720}, {1280, 720}, {1280, 1024}, {1366, 768}, {1400, 900}, {1440, 900}, {1536, 864},
        {1600, 900}, {1680, 1050}, {1920, 1080}, {2560, 1440}
    };
    enum { WINDOWS = sizeof window / sizeof window[0] };
    static DrawnRecord record;
    int fails = 0, circuits = 0;
    SDL_Surface *s = SDL_CreateRGBSurfaceWithFormat(0, 64, 64, 32, SDL_PIXELFORMAT_ARGB8888);
    SDL_Renderer *ren = s ? SDL_CreateSoftwareRenderer(s) : NULL;
    RenderContext *view = ren ? render_create(ren) : NULL;
    if (!view) { printf("[FAIL] opening: no renderer\n"); return 1; }
    view->show_values = true;
    view->record = &record;
    for (int t = CIRCUIT_NONE + 1; t < CIRCUIT_TYPE_COUNT; t++) {
        const CircuitTemplateInfo *info = circuit_template_get_info((CircuitTemplateType)t);
        if (!info || (only && !strstr(info->name, only))) continue;
        Circuit *c = circuit_create();
        float box[4];
        if (c && circuit_place_template(c, (CircuitTemplateType)t, 0, 0) > 0 && circuit_drawn_extent(c, 0, box)) {
            circuits++;
            Simulation *sim = simulation_create(c);
            if (sim && simulation_dc_analysis(sim)) {
                simulation_auto_time_step(sim);
                simulation_start(sim);
                for (int i = 0; i < 100 && simulation_step(sim); i++) {}
            }
            simulation_free(sim);
            for (int i = 0; i < c->num_probes; i++) c->probes[i].voltage = -12.34;
            for (int k = 0; k < WINDOWS; k++) {
                float scale = fminf(render_ui_scale(window[k][1]), fminf(window[k][0] / 640.0f, window[k][1] / 400.0f));
                Rect *r = &view->canvas_rect;
                r->x = r->y = 0;
                r->w = (int)lroundf(window[k][0] / scale) - PALETTE_WIDTH - PROPERTIES_WIDTH;
                r->h = (int)lroundf(window[k][1] / scale) - TOOLBAR_HEIGHT - STATUSBAR_HEIGHT;
                float z = view->zoom = circuit_fit_zoom(box, (float)r->w, (float)r->h);
                view->offset_x = r->w * .5f - (box[0] + box[2]) * .5f * z;
                view->offset_y = r->h * .5f - (box[1] + box[3]) * .5f * z;
                record.texts = record.lines = 0;
                render_circuit(view, c);
                int out = 0, worst = 0;
                float most = 0;
                for (int i = 0; i < record.texts; i++) {
                    float x0 = record.text[i].x0 * z + view->offset_x, x1 = record.text[i].x1 * z + view->offset_x;
                    float y0 = record.text[i].y0 * z + view->offset_y, y1 = record.text[i].y1 * z + view->offset_y;
                    float past = fmaxf(fmaxf(-x0, x1 - r->w), fmaxf(-y0, y1 - r->h));
                    if (past <= 0) continue;
                    out++;
                    if (past > most) { most = past; worst = i; }
                }
                float cut = 0;
                for (int i = 0; i < record.lines; i++) {
                    float x0 = fminf(record.line[i].ax, record.line[i].bx) * z + view->offset_x, x1 = fmaxf(record.line[i].ax, record.line[i].bx) * z + view->offset_x;
                    float y0 = fminf(record.line[i].ay, record.line[i].by) * z + view->offset_y, y1 = fmaxf(record.line[i].ay, record.line[i].by) * z + view->offset_y;
                    cut = fmaxf(cut, fmaxf(fmaxf(-x0, x1 - r->w), fmaxf(-y0, y1 - r->h)));
                }
                if (cut > 0) {
                    printf("[FAIL] opening %-32s %dx%d: a line is cut off %.0f px past the canvas\n", info->name, window[k][0], window[k][1], cut);
                    fails++;
                }
                if (!out) continue;
                printf("[FAIL] opening %-32s %dx%d: %d texts leave the canvas, '%.40s' by %.0f px\n", info->name, window[k][0],
                       window[k][1], out, record.text[worst].s, most);
                fails++;
            }
        }
        circuit_free(c);
    }
    printf("opening-test: %d circuits in %d windows, %d times a text leaves the canvas\n", circuits, WINDOWS, fails);
    render_free(view);
    destroy_test_renderer(ren);
    SDL_FreeSurface(s);
    return fails;
}

/* Every built-in circuit has to be legible the moment it opens, in the window it opens in. The
   letters are the measure: a capital is CANVAS_TEXT_PX high at zoom 1, and the display's own
   scale comes on top. The two things it catches are a drawing too large for the canvas and text
   that ends up outside it once the values have grown to their running length. */
static int legible_test(const char *only) {
    static const struct { int w, h; float least; } window[] = {
        { 1280, 720, 7.0f }, { 1366, 768, 7.5f }, { 1920, 1080, 9.5f }, { 2560, 1440, 12.5f }
    };
    enum { WINDOWS = sizeof window / sizeof window[0] };
    static CanvasTextBox text[4096];
    float smallest[WINDOWS], sum[WINDOWS] = {0};
    int fails = 0, total = 0;
    for (int k = 0; k < WINDOWS; k++) smallest[k] = 1e9f;
    for (int t = CIRCUIT_NONE + 1; t < CIRCUIT_TYPE_COUNT; t++) {
        const CircuitTemplateInfo *info = circuit_template_get_info((CircuitTemplateType)t);
        Circuit *c = circuit_create();
        float box[4];
        if (!c || !info) return 1;
        if ((only && !strstr(info->name, only)) || circuit_place_template(c, (CircuitTemplateType)t, 0, 0) <= 0 || !circuit_drawn_extent(c, 0, box)) {
            circuit_free(c);
            continue;
        }
        total++;
        /* running: a load shows its watts, and a probe a negative voltage with two decimals */
        for (int i = 0; i < c->num_components; i++)
            if (c->components[i]->type == COMP_RESISTOR) c->components[i]->props.resistor.power_dissipated = 123.4e3;
        for (int i = 0; i < c->num_probes; i++) c->probes[i].voltage = -12.34;
        int texts = canvas_text_boxes(c, text, 4096, 1);
        for (int k = 0; k < WINDOWS; k++) {
            float s = fminf(render_ui_scale(window[k].h), fminf(window[k].w / 640.0f, window[k].h / 400.0f));
            float w = window[k].w / s - PALETTE_WIDTH - PROPERTIES_WIDTH, h = window[k].h / s - TOOLBAR_HEIGHT - STATUSBAR_HEIGHT;
            float zoom = circuit_fit_zoom(box, w, h), letters = CANVAS_TEXT_PX * zoom * s;
            sum[k] += letters;
            smallest[k] = fminf(smallest[k], letters);
            if (letters < window[k].least) {
                printf("[FAIL] view  %-34s %dx%d: letters %.1f px high, less than %.1f. The drawing is %.0f x %.0f\n",
                       info->name, window[k].w, window[k].h, letters, window[k].least, box[2] - box[0], box[3] - box[1]);
                fails++;
            }
            float cx = (box[0] + box[2]) / 2, cy = (box[1] + box[3]) / 2, rx = w / 2 / zoom, ry = h / 2 / zoom;
            for (int i = 0; i < texts; i++)
                if (text[i].x0 < cx - rx || text[i].x1 > cx + rx || text[i].y0 < cy - ry || text[i].y1 > cy + ry) {
                    printf("[FAIL] view  %-34s %dx%d: \"%s\" runs out of the canvas\n", info->name, window[k].w, window[k].h, text[i].s);
                    fails++;
                }
        }
        circuit_free(c);
    }
    for (int k = 0; k < WINDOWS && total; k++)
        printf("legible-test: %d circuits at %dx%d, letters at least %.1f px, %.1f on average\n",
               total, window[k].w, window[k].h, smallest[k], sum[k] / total);
    return fails + drawn_test(only) + opening_test(only) > 0;
}

static int layout_test(void) {
    int fails = scope_pointer_test() + scope_text_test() + density_test() + readout_test() + search_test() + chrome_test() +
                paper_flow_test();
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
                int need = (int)strlen(b[i]->label) * 8 + 6;
                if (b[i]->bounds.w < need) {
                    printf("[FAIL] layout %dx%d tab %d: scope button '%s' is %d px wide, its label needs %d\n",
                           sizes[k][0], sizes[k][1], tab, b[i]->label, b[i]->bounds.w, need);
                    fails++;
                }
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
                                &ui->btn_flow, &ui->btn_style, &ui->btn_shot_region };
            int sn = (int)(sizeof strip / sizeof strip[0]);
            for (int i = 0; i < sn; i++) {
                Rect *r = &strip[i]->bounds;
                if (r->y < WINDOW_TRIM || r->y + r->h > TOOLBAR_HEIGHT) {
                    printf("[FAIL] layout %dx%d: toolbar button '%s' at y %d..%d is under the frame or off the toolbar\n",
                           sizes[k][0], sizes[k][1], strip[i]->label, r->y, r->y + r->h);
                    fails++;
                }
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
    /* ---- the pop-out scope ---------------------------------------------------------------
       Its screen took a fixed share of the window, and the buttons under it grew a row since: the
       last row was cut off by the edge and the first one lay under the bezel. */
    {
        static const int popup[][2] = { {1120, 700}, {800, 500}, {1920, 1080} };
        static const int inputs[] = { 1, 4, 8 };
        int had = ui->scope_num_channels, was_tab = ui->scope_ctl_tab;
        Rect screen = ui->scope_rect;
        ScopeChannel kept[MAX_PROBES];
        memcpy(kept, ui->scope_channels, sizeof kept);
        for (unsigned k = 0; k < sizeof popup / sizeof popup[0]; k++)
            for (unsigned c = 0; c < sizeof inputs / sizeof inputs[0]; c++)
                for (int tab = 0; tab < 3; tab++) {
                    ui->scope_ctl_tab = tab;
                    ui->scope_num_channels = inputs[c];
                    for (int i = 0; i < MAX_PROBES; i++) {
                        ui->scope_channels[i].enabled = i < inputs[c];
                        snprintf(ui->scope_channels[i].name, sizeof ui->scope_channels[i].name, "MODEL%d", i);
                    }
                    ui_layout_popup_scope(ui, popup[k][0], popup[k][1]);
                    Button *b[SCOPE_BTN_N];
                    ui_scope_buttons(ui, b);
                    int first = popup[k][1], last = 0;
                    for (int i = 0; i < SCOPE_BTN_N; i++) {
                        if (b[i]->bounds.w <= 0) continue;
                        first = MIN(first, b[i]->bounds.y);
                        last = MAX(last, b[i]->bounds.y + b[i]->bounds.h);
                    }
                    int bezel = ui->scope_rect.y + ui->scope_rect.h + SCOPE_BEZEL;
                    if (first < bezel || last + 8 + 28 > popup[k][1]) {
                        printf("[FAIL] layout pop-out scope %dx%d, %d inputs, tab %d: buttons from %d to %d, bezel to %d\n",
                               popup[k][0], popup[k][1], inputs[c], tab, first, last, bezel);
                        fails++;
                    }
                }
        memcpy(ui->scope_channels, kept, sizeof kept);
        ui->scope_num_channels = had;
        ui->scope_ctl_tab = was_tab;
        ui->scope_rect = screen;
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
           "  --meas-out FILE      write what the .meas lines of --netlist found, a line for each run of its .step\n"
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
           "  --legible-test [NAME]  letter size of every built-in circuit as it opens\n"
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
    const char *cli_state = NULL, *cli_open = NULL, *cli_meas = NULL;
    int cli_frame = 90, cli_rec_n = 0, cli_rec_every = 1, cli_scroll = -1, cli_tab = -1; bool cli_exit = false, cli_allow_steady = false, no_update = false, no_auto_update = false;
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
        else if (!strcmp(argv[i], "--meas-out") && i + 1 < argc) cli_meas = argv[++i];
        else if (!strcmp(argv[i], "--frame") && i + 1 < argc) cli_frame = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--size") && i + 1 < argc) cli_size = argv[++i];
        else if (!strcmp(argv[i], "--record") && i + 3 < argc) { cli_record = argv[++i]; cli_rec_n = atoi(argv[++i]); cli_rec_every = atoi(argv[++i]); }
        else if (!strcmp(argv[i], "--exit")) cli_exit = true;
        else if (!strcmp(argv[i], "--steady-shot")) cli_allow_steady = true;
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
        else if (!strcmp(argv[i], "--legible-test")) return legible_test(i + 1 < argc ? argv[i + 1] : NULL);
        else if (!strcmp(argv[i], "--symbol-test")) return symbol_test();
        else if (!strcmp(argv[i], "--style-test")) return style_test();
        else if (!strcmp(argv[i], "--flowdir-test")) return flowdir_test();
        else if (!strcmp(argv[i], "--shot-test")) return shot_test();
        else if (!strcmp(argv[i], "--autoset-test")) return autoset_test();
        else if (!strcmp(argv[i], "--place-test")) return place_test();
        else if (!strcmp(argv[i], "--net-name-test")) return net_name_test();
        else if (!strcmp(argv[i], "--trig-test")) return trig_test();
        else if (!strcmp(argv[i], "--spike-view-test")) return spike_view_test();
        else if (!strcmp(argv[i], "--bode-view-test")) return bode_view_test();
        else if (!strcmp(argv[i], "--study-view-test")) return study_view_test();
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
        if (!id) id = circuits_builtin_block(cli_inspect);
        if (id) ui_open_subcircuit_view(&app.ui, id);
        else fprintf(stderr, "No block called %s in My Circuits\n", cli_inspect);
    }

    if (cli_shot) { strncpy(app.cli_shot_path, cli_shot, sizeof app.cli_shot_path - 1); }
    if (cli_state) { strncpy(app.cli_state_path, cli_state, sizeof app.cli_state_path - 1); }
    if (cli_meas) snprintf(app.cli_meas_path, sizeof app.cli_meas_path, "%s", cli_meas);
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
    app.cli_allow_steady = cli_allow_steady;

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
            { "flow", &app.ui.btn_flow }, { "style", &app.ui.btn_style }, { "shot_region", &app.ui.btn_shot_region },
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
    return app.cli_failed;
}
