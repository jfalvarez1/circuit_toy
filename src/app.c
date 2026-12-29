/**
 * Circuit Playground - Main Application Implementation
 */

#include <stdio.h>
#include <math.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#include <direct.h>  // for _mkdir
#else
#include <sys/stat.h>  // for mkdir
#endif
#ifdef _WIN32
#include <windows.h>   /* GetOpenFileNameA */
#include <commdlg.h>
#endif

#include "app.h"
#include "va_part.h"
#include "spice.h"
#include "blocks.h"
#include "netlist.h"
#include "sketch.h"

/* Does this clipboard hold a sketch rather than a parts list? Two shapes that cannot be
   confused: only one of them declares setup() or loop(). Checked before the netlist parser
   gets it, so one Paste button serves both. */
static bool app_clipboard_is_sketch(const char *t) {
    if (!t) return false;
    return strstr(t, "void setup") || strstr(t, "void loop") ||
           strstr(t, "digitalWrite") || strstr(t, "pinMode");
}

/* The block a pasted sketch goes into: the selected one if a block is selected, otherwise the
   only one on the sheet. With several and none selected it takes the first, which is the same
   rule the rest of the program uses for an unqualified action. */
static Component *app_find_mcu(App *app) {
    Component *first = NULL;
    for (int i = 0; i < app->circuit->num_components; i++) {
        Component *c = app->circuit->components[i];
        if (!c || c->type != COMP_MCU) continue;
        if (c->selected) return c;
        if (!first) first = c;
    }
    return first;
}
#include "crashlog.h"
#include "version.h"
#include "label.h"   /* label_wrap: framing has to measure text the way it is drawn */
#include "settings.h"
#include "file_io.h"
#include "spice_out.h"
#include "circuits.h"
#include "analysis.h"
#include "study.h"
/* Last, because it redefines the two SDL colour calls everything draws through. */
#include "style.h"

// Global wireless state for antenna TX/RX pairs
WirelessState g_wireless = {0};

/* The response over frequency is worked out in a thread, on copies of the circuit. One at a time, and the simulation rests
   meanwhile: the parts share a little memory while they are solved. */
static struct {
    FreqSweep *job;
    SweepMethod asked;
    uint64_t key;       /* of what it was worked out for */
    Uint32 at;          /* when */
} g_bode;

static int bode_thread(void *job) {
    freq_sweep_run(job);
    return 0;
}

static void bode_finish(App *app) {
    if (!app->freq_sweep_thread_running) return;
    SDL_WaitThread(app->freq_sweep_thread, NULL);
    app->freq_sweep_thread = NULL;
    app->freq_sweep_thread_running = false;
    freq_sweep_end(g_bode.job);
    g_bode.job = NULL;
}

static void bode_stop(App *app) {
    if (app->freq_sweep_thread_running) simulation_cancel_freq_sweep(app->simulation);
    bode_finish(app);
}

/* Something else is about to solve or to change the circuit. The curves come again when it is done. */
static void bode_make_way(App *app) {
    if (!app->freq_sweep_thread_running) return;
    bode_stop(app);
    g_bode.key = 0;
}

/* What the answer hangs on: the circuit and what the window asks */
static uint64_t bode_key(const App *app) {
    const UIState *ui = &app->ui;
    const double ask[] = {ui->bode_freq_start, ui->bode_freq_stop, ui->bode_points[ui->bode_method], ui->bode_method};
    uint64_t h = steady_circuit_fingerprint(app->circuit, app->simulation);
    for (size_t i = 0; i < sizeof ask; i++) h = (h ^ ((const unsigned char *)ask)[i]) * 1099511628211ULL;
    return h;
}

static void bode_start(App *app, bool only_small) {
    UIState *ui = &app->ui;
    Simulation *sim = app->simulation;
    if (!sim) return;
    bode_stop(app);
    if (!ui->bode_own_range) freq_sweep_range(app->circuit, &ui->bode_freq_start, &ui->bode_freq_stop);
    const SweepAsk ask = {.start = ui->bode_freq_start, .stop = ui->bode_freq_stop, .points = ui->bode_points[ui->bode_method],
                          .method = ui->bode_method, .points_stepped = ui->bode_points[SWEEP_STEPPED], .only_small = only_small};
    ui->bode_stale = false;
    g_bode.key = bode_key(app);
    g_bode.asked = ask.method;
    g_bode.at = SDL_GetTicks();
    g_bode.job = freq_sweep_begin(sim, &ask);
    if (!g_bode.job) return;            /* the window says why */
    app->freq_sweep_thread = SDL_CreateThread(bode_thread, "FreqSweep", g_bode.job);
    if (!app->freq_sweep_thread) {
        freq_sweep_end(g_bode.job);
        g_bode.job = NULL;
        sim->freq_sweep_running = false;
        ui_set_status(ui, "Failed to start frequency sweep thread");
        return;
    }
    app->freq_sweep_thread_running = true;
    /* Most are done within a frame, and the window does not blink if this waits for them. By the clock: on a busy computer
       a delay of 1 ms takes many. */
    while (sim->freq_sweep_running && SDL_GetTicks() - g_bode.at < 12) SDL_Delay(1);
    if (!sim->freq_sweep_running) bode_finish(app);
}

void app_start_sweep(App *app) { bode_start(app, false); }

/* The curves follow the circuit as it is edited, as long as that is quick. Stepping through time waits for Update. */
static void bode_follow(App *app) {
    UIState *ui = &app->ui;
    const Simulation *sim = app->simulation;
    if (!sim) return;
    if (app->freq_sweep_thread_running) {
        if (!ui->show_bode_plot) bode_stop(app);
        else if (!sim->freq_sweep_running) bode_finish(app);
        return;
    }
    if (!ui->show_bode_plot || bode_key(app) == g_bode.key) return;
    const bool had_to_step = g_bode.asked == SWEEP_SMALL && sim->freq_method == SWEEP_STEPPED;
    if (ui->bode_method == SWEEP_STEPPED || had_to_step) ui->bode_stale = true;
    else if (SDL_GetTicks() - g_bode.at >= 150) bode_start(app, true);
}

/* The runs of a netlist's .step, a little of them in each frame. The parts share memory while they are solved, so this is
   done between the steps of the simulation and not in a thread. */
static struct {
    StudyJob *job;
    uint64_t sheet, blocks;     /* of what it works on */
} g_study;

static void study_drop(App *app) {
    if (g_study.job) bode_make_way(app);        /* its thread and this one would share the memory of matrices */
    study_end(g_study.job);
    g_study.job = NULL;
}

void app_start_study(App *app) {
    const StudyWish wish = {.curves = true};
    const int before = g_study.job ? study_runs(g_study.job) : 0;
    study_drop(app);
    if (app->circuit->study) g_study.job = study_begin(app->circuit, &wish);
    if (!g_study.job || study_runs(g_study.job) != before) app->ui.study_result = app->ui.study_pick = -1;     /* undo may bring back another study */
    g_study.sheet = steady_sheet_fingerprint(app->circuit);
    g_study.blocks = steady_blocks_fingerprint(app->simulation);
    app->ui.study_stale = false;
    app->ui.study_top = 0;
}

static void study_follow(App *app) {
    if (!app->ui.show_study) return;
    if (!app->circuit->study) { study_drop(app); return; }
    if (!g_study.job) app_start_study(app);
    const uint64_t blocks = steady_blocks_fingerprint(app->simulation);
    if (!g_study.blocks) g_study.blocks = blocks;
    app->ui.study_stale = steady_sheet_fingerprint(app->circuit) != g_study.sheet || (blocks && blocks != g_study.blocks);
    if (!g_study.job || app->freq_sweep_thread_running) return;
    /* A picture that a script takes has all of it. */
    const bool scripted = app->cli_exit || app->cli_shot_path[0] || app->cli_record_dir[0];
    while (study_work(g_study.job, app->simulation->state == SIM_RUNNING ? .006 : .012) && scripted) {}
}

bool app_write_results(App *app, const char *path) {
    if (app->circuit->study && !g_study.job) app_start_study(app);
    if (!g_study.job) return false;
    bode_make_way(app);
    while (study_work(g_study.job, 1)) {}
    FILE *f = fopen(path, "w");
    if (!f) return false;
    const bool ok = study_write(g_study.job, f);
    return fclose(f) == 0 && ok;
}

const StudyJob *app_study(void) { return g_study.job; }

static void forget_circuit(App *app) {
    input_forget_circuit(&app->input);
    ui_bode_forget(&app->ui);
    ui_study_forget(&app->ui);
    study_drop(app);
}

// Static Monte Carlo backup storage
static MCBackup g_mc_backup;

bool app_init(App *app) {
    memset(app, 0, sizeof(App));

    // Create window. The title carries the version, which is what the taskbar shows.
    app->window = SDL_CreateWindow(
        "Circuit Playground v" APP_VERSION,
        SDL_WINDOWPOS_CENTERED,
        SDL_WINDOWPOS_CENTERED,
        WINDOW_WIDTH,
        WINDOW_HEIGHT,
        SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI
    );

    if (!app->window) {
        crashlog_note("FATAL: SDL_CreateWindow failed: %s", SDL_GetError());
        fprintf(stderr, "Window creation failed: %s\n", SDL_GetError());
        return false;
    }
    crashlog_note("window created");

    // Set window icon for Linux/macOS (Windows uses embedded ICO from resource file)
#ifndef _WIN32
    SDL_Surface *icon = SDL_LoadBMP("icon.bmp");
    if (icon) {
        SDL_SetWindowIcon(app->window, icon);
        SDL_FreeSurface(icon);
    }
#endif

    // Create renderer
    /* Accelerated with vsync is what we want. On a machine with a broken or missing GPU driver
       - a VM, a fresh install, remote desktop - that combination fails, and refusing to start is
       a worse answer than running on the software renderer. Each fallback is logged, so a slow
       or odd-looking session can be explained afterwards. */
    app->renderer = SDL_CreateRenderer(app->window, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!app->renderer) {
        crashlog_note("accelerated+vsync renderer failed (%s); trying accelerated without vsync", SDL_GetError());
        app->renderer = SDL_CreateRenderer(app->window, -1, SDL_RENDERER_ACCELERATED);
    }
    if (!app->renderer) {
        crashlog_note("accelerated renderer failed (%s); trying software", SDL_GetError());
        app->renderer = SDL_CreateRenderer(app->window, -1, SDL_RENDERER_SOFTWARE);
    }
    if (!app->renderer) {
        crashlog_note("FATAL: no renderer of any kind: %s", SDL_GetError());
        fprintf(stderr, "Renderer creation failed: %s\n", SDL_GetError());
        SDL_DestroyWindow(app->window);
        return false;
    }
    {
        SDL_RendererInfo ri;
        if (SDL_GetRendererInfo(app->renderer, &ri) == 0)
            crashlog_note("renderer '%s'%s%s", ri.name ? ri.name : "?",
                          (ri.flags & SDL_RENDERER_ACCELERATED) ? " accelerated" : " software",
                          (ri.flags & SDL_RENDERER_PRESENTVSYNC) ? " vsync" : "");
    }

    // Enable alpha blending
    SDL_SetRenderDrawBlendMode(app->renderer, SDL_BLENDMODE_BLEND);

    // Create render context
    app->render = render_create(app->renderer);
    if (!app->render) {
        SDL_DestroyRenderer(app->renderer);
        SDL_DestroyWindow(app->window);
        return false;
    }

    // Create circuit
    app->circuit = circuit_create();
    if (!app->circuit) {
        render_free(app->render);
        SDL_DestroyRenderer(app->renderer);
        SDL_DestroyWindow(app->window);
        return false;
    }

    // Create simulation engine
    app->simulation = simulation_create(app->circuit);
    if (!app->simulation) {
        circuit_free(app->circuit);
        render_free(app->render);
        SDL_DestroyRenderer(app->renderer);
        SDL_DestroyWindow(app->window);
        return false;
    }
    /* The UI samples terminal currents once or twice a frame for display rather than every sub-step. */
    app->simulation->lean_currents = true;
    app->simulation->cores = 0;             /* as many as it is quicker with */

    // Initialize UI
    ui_init(&app->ui);
    circuits_register_bmi_block();   /* so it is in My Circuits from the first frame */

    // Initialize input
    input_init(&app->input);

    // Initialize analysis
    analysis_init(&app->analysis);
    steady_init(&app->steady);

    // Set initial state
    app->running = true;
    app->render->show_values = true;
    app->show_voltages = false;
    app->show_current = true;
    app->last_frame_time = SDL_GetTicks();

    // Persistent preferences (brightness, window size, view toggles ...): %APPDATA%\circuit_toy\circuit-playground\settings.json
    crashlog_note("loading settings");
    settings_load(app);
    app->ui.btn_flow.toggled = app->render->show_current;
    crashlog_note("settings loaded");
    if (app->saved_window_w > 0 && app->saved_window_h > 0) SDL_SetWindowSize(app->window, app->saved_window_w, app->saved_window_h);

    ui_set_status(&app->ui, "Ready - Select a component or tool to begin");

    render_reset_view(app->render);

    return true;
}

static bool is_model(const char *path);
static bool pick_new_file(char *out, size_t out_size, int *kind, const char *title, const char *filter);
static bool open_model(App *app, const char *path);

void app_shutdown(App *app) {
    /* Scripted layout and density checks must not persist their window size. */
    if (!app->cli_exit && !app->cli_shot_path[0] && !app->cli_record_dir[0] && !app->cli_state_path[0])
        settings_save(app);
    updater_shutdown(&app->updater);
    // Cancel and wait for frequency sweep thread if running
    bode_stop(app);
    study_drop(app);

    // Clean up popup oscilloscope window if open
    if (app->ui.scope_popup_renderer) {
        render_destroy_renderer(app->ui.scope_popup_renderer);
        app->ui.scope_popup_renderer = NULL;
    }
    if (app->ui.scope_popup_window) {
        SDL_DestroyWindow(app->ui.scope_popup_window);
        app->ui.scope_popup_window = NULL;
    }
    app->ui.scope_popped_out = false;

    steady_free(&app->steady);

    if (app->simulation) {
        simulation_free(app->simulation);
        app->simulation = NULL;
    }

    if (app->circuit) {
        circuit_free(app->circuit);
        app->circuit = NULL;
    }
    va_forget();

    if (app->render) {
        render_free(app->render);
        app->render = NULL;
    }

    if (app->renderer) {
        render_destroy_renderer(app->renderer);
        app->renderer = NULL;
    }

    if (app->window) {
        SDL_DestroyWindow(app->window);
        app->window = NULL;
    }
}

// Measurements, FFT bins and the capture all refer to the same probe ordering.
static void clear_scope_record(App *app) {
    steady_reset(&app->steady);
    app->ui.triggered = app->ui.scope_capture_valid = app->ui.scope_view_valid = false;
    app->ui.scope_capture_count = app->ui.scope_trigger_sample_idx = 0;
    app->ui.scope_capture_time = app->ui.scope_last_trigger_time = 0.0;
    memset(app->analysis.measurements, 0, sizeof app->analysis.measurements);
    memset(app->analysis.fft_results, 0, sizeof app->analysis.fft_results);
}

bool app_ignores(const App *app, const SDL_Event *event) {
    if (!app->cli_exit || (!app->cli_shot_path[0] && !app->cli_record_dir[0])) return false;
    return (event->type >= SDL_KEYDOWN && event->type < SDL_CLIPBOARDUPDATE) || event->type == SDL_DROPFILE;
}

void app_handle_events(App *app) {
    SDL_Event event;
    int old_count = app->circuit->num_probes;
    int old_nodes[MAX_PROBES];
    for (int i = 0; i < old_count; i++) old_nodes[i] = app->circuit->probes[i].node_id;

    /* What waits already is what the command line pressed and clicked in the last frame. A person's input comes in below. */
    int own = SDL_PeepEvents(NULL, 0, SDL_PEEKEVENT, SDL_FIRSTEVENT, SDL_LASTEVENT);
    while (SDL_PollEvent(&event)) {
        if (own-- <= 0 && app_ignores(app, &event)) continue;
        /* SDL reports the pointer in device pixels; every hit test in this program is written
           in UI pixels. Converting here, once, is the whole of it - the alternative is dividing
           at each of the places that read a coordinate and finding the one that was missed by
           clicking somewhere that does nothing. */
        {
            float us = app->render ? app->render->ui_scale : 1.0f;
            bool popup_pointer = app->ui.scope_popped_out &&
                ((event.type == SDL_MOUSEMOTION && event.motion.windowID == app->ui.scope_popup_window_id) ||
                 ((event.type == SDL_MOUSEBUTTONDOWN || event.type == SDL_MOUSEBUTTONUP) &&
                  event.button.windowID == app->ui.scope_popup_window_id));
            if (us > 0.0f && us != 1.0f && !popup_pointer) {
                if (event.type == SDL_MOUSEMOTION) {
                    int prev_x = (int)((event.motion.x - event.motion.xrel) / us);
                    int prev_y = (int)((event.motion.y - event.motion.yrel) / us);
                    event.motion.x = (int)(event.motion.x / us);
                    event.motion.y = (int)(event.motion.y / us);
                    event.motion.xrel = event.motion.x - prev_x;
                    event.motion.yrel = event.motion.y - prev_y;
                } else if (event.type == SDL_MOUSEBUTTONDOWN || event.type == SDL_MOUSEBUTTONUP) {
                    event.button.x = (int)(event.button.x / us);
                    event.button.y = (int)(event.button.y / us);
                }
            }
        }
        switch (event.type) {
            case SDL_DROPFILE:
                app_open_file(app, event.drop.file);
                SDL_free(event.drop.file);
                break;

            case SDL_QUIT:
                app->running = false;
                break;

            case SDL_WINDOWEVENT:
                if (event.window.event == SDL_WINDOWEVENT_LEAVE ||
                    event.window.event == SDL_WINDOWEVENT_FOCUS_LOST ||
                    event.window.event == SDL_WINDOWEVENT_CLOSE)
                    app->ui.scope_pointer_inside = false;
                // Check if this event is for the popup window
                if (app->ui.scope_popped_out &&
                    event.window.windowID == app->ui.scope_popup_window_id) {
                    if (event.window.event == SDL_WINDOWEVENT_CLOSE) {
                        // Close the popup window (dock the oscilloscope)
                        if (app->ui.scope_popup_renderer) {
                            render_destroy_renderer(app->ui.scope_popup_renderer);
                            app->ui.scope_popup_renderer = NULL;
                        }
                        if (app->ui.scope_popup_window) {
                            SDL_DestroyWindow(app->ui.scope_popup_window);
                            app->ui.scope_popup_window = NULL;
                        }
                        app->ui.scope_popup_window_id = 0;
                        app->ui.scope_popped_out = false;
                        ui_set_status(&app->ui, "Oscilloscope docked");
                    }
                } else if (event.window.event == SDL_WINDOWEVENT_RESIZED || event.window.event== SDL_WINDOWEVENT_SIZE_CHANGED) {
                    app_update_window_metrics(app);
                }
                break;

            default:
                // Let input handler process the event
                if (input_handle_event(&app->input, &event,
                                       app->circuit, app->render, &app->ui)) {
                    // Event was handled, check for actions
                    if (app->input.selected_component) {
                        app_on_component_selected(app, app->input.selected_component);
                    }
                }
                break;
        }
    }

    // Handle auto-start simulation for oscillator circuits
    if (app->input.should_autostart_sim) {
        app->input.should_autostart_sim = false;
        app_run_simulation(app);
    }

    // Handle UI actions from button clicks
    if (app->input.pending_ui_action != UI_ACTION_NONE) {
        switch (app->input.pending_ui_action) {
            case UI_ACTION_RUN:
                app_run_simulation(app);
                break;
            case UI_ACTION_PAUSE:
                app_pause_simulation(app);
                break;
            case UI_ACTION_STEP:
                app_step_simulation(app);
                break;
            case UI_ACTION_RESET:
                app_reset_simulation(app);
                break;
            case UI_ACTION_CLEAR:
                app_new_circuit(app);
                break;
            case UI_ACTION_SAVE:
                app_save_circuit(app);
                break;
            case UI_ACTION_LOAD:
                app_load_circuit(app);
                break;
            /* A parts list on the clipboard becomes a circuit. This is the whole point of the
               netlist reader being here: the course hands a reader a table, and the distance
               between that table and a running circuit should be one button. */
            case UI_ACTION_PASTE_NETLIST: {
                char *clip = SDL_GetClipboardText();
                if (!clip || !clip[0]) {
                    if (clip) SDL_free(clip);
                    ui_set_status(&app->ui, "Nothing on the clipboard. Copy a parts list first: one per line, like  R1 in vm1 10k");
                    break;
                }
                /* One button, two kinds of clipboard. A parts list and a sketch are not
                   mistakable for one another - only one of them has setup() and loop() in it -
                   and asking the user to pick the right button for text they have already
                   copied is a question the program can answer itself. */
                if (app_clipboard_is_sketch(clip)) {
                    Component *target = app_find_mcu(app);
                    if (!target) {
                        SDL_free(clip);
                        ui_set_status(&app->ui, "That looks like a sketch, but there is no programmable block on the sheet. Add one from Parts (Code), or open the Blink circuit.");
                        break;
                    }
                    if (strlen(clip) >= MCU_SRC_MAX) {
                        char over[160];
                        snprintf(over, sizeof over, "That sketch is %d characters and the block holds %d",
                                 (int)strlen(clip), MCU_SRC_MAX - 1);
                        SDL_free(clip);
                        ui_set_status(&app->ui, over);
                        break;
                    }
                    /* Compiled here and not left for the next step, so the error - with its line
                       number - reaches the user while they are still looking at the paste. */
                    char err[128] = "";
                    Sketch *probe = sketch_compile(clip, err, sizeof err);
                    if (!probe) {
                        char why[224];
                        snprintf(why, sizeof why, "That sketch will not compile: %s", err);
                        SDL_free(clip);
                        ui_set_status(&app->ui, why);
                        break;
                    }
                    sketch_free(probe);
                    circuit_push_edit_undo(app->circuit, target);
                    snprintf(target->props.mcu.source, MCU_SRC_MAX, "%s", clip);
                    target->props.mcu.compiled = true;
                    target->props.mcu.status[0] = 0;
                    SDL_free(clip);
                    app_reset_simulation(app);
                    char done[160];
                    snprintf(done, sizeof done, "Sketch loaded into %s. Press Run.", target->label);
                    ui_set_status(&app->ui, done);
                    break;
                }
                char msg[192] = "";
                forget_circuit(app);   /* the parse can only add, but be sure */
                int n = netlist_build(app->circuit, clip, msg, sizeof msg);
                SDL_free(clip);
                if (n > 0) {
                    app_reset_simulation(app);
                    app_zoom_to_fit(app);
                    app->ui.show_study = app->circuit->study != NULL;
                    ui_set_status(&app->ui, msg[0] ? msg : "Circuit built from the clipboard");
                } else {
                    ui_set_status(&app->ui, "Nothing on the clipboard looked like a parts list");
                }
                break;
            }

            case UI_ACTION_IMPORT_SPICE: {
                char picked[512];
                if (!app_pick_file(picked, sizeof picked, "Import a SPICE model",
                                   "SPICE and Verilog-A models (*.cir;*.sp;*.lib;*.mod;*.txt;*.va)\0*.cir;*.sp;*.lib;*.mod;*.txt;*.va\0"
                                   "All files (*.*)\0*.*\0")) {
                    ui_set_status(&app->ui, "Import cancelled");
                    break;
                }
                if (is_model(picked)) { open_model(app, picked); break; }
                char msg[256] = "";
                int n = spice_import_file(picked, msg, sizeof msg);
                if (n > 0) {
                    ui_update_layout(&app->ui);          /* the new subcircuits go in the palette */
                    ui_set_status(&app->ui, msg);
                } else {
                    char fail[256];
                    snprintf(fail, sizeof fail, "Nothing imported%s%s", msg[0] ? ": " : "", msg);
                    ui_set_status(&app->ui, fail);
                }
                break;
            }
            case UI_ACTION_CONVERT: {
                char from[512], to[512], why[600];
                int kind = SPICE_NGSPICE;
                if (!app_pick_file(from, sizeof from, "Convert a SPICE file",
                                   "SPICE files (*.cir;*.sp;*.spi;*.net;*.lib;*.mod;*.txt)\0*.cir;*.sp;*.spi;*.net;*.lib;*.mod;*.txt\0"
                                   "All files (*.*)\0*.*\0")) {
                    ui_set_status(&app->ui, "Nothing converted");
                    break;
                }
                const char *dot = strrchr(from, '.');
                if (!dot || strpbrk(dot, "/\\")) dot = from + strlen(from);
                snprintf(to, sizeof to, "%.*s-converted%s", (int)(dot - from), from, dot);
                if (!pick_new_file(to, sizeof to, &kind, "Save as type picks the simulator",
                                   "For ngspice\0*.*\0For LTspice\0*.*\0For PSpice\0*.*\0")) {
                    ui_set_status(&app->ui, "Nothing converted");
                    break;
                }
                SpiceDeck left;
                int code = spice_convert_file(from, to, (SpiceKind)kind, NULL, &left, why, sizeof why);
                if (code == 0) snprintf(why, sizeof why, "Wrote %s", to);
                if (code == 3) snprintf(why, sizeof why, "Left out %d thing%s, listed at the top of the new file. Wrote %s",
                                        left.lefts, left.lefts == 1 ? "" : "s", to);
                ui_set_status(&app->ui, why);
                spice_deck_done(&left);
                break;
            }
            case UI_ACTION_EXPORT_SVG:
                {
                    // Generate timestamped filename
                    time_t now = time(NULL);
                    struct tm *t = localtime(&now);
                    char filename[256];
                    snprintf(filename, sizeof(filename), "circuit_%04d%02d%02d_%02d%02d%02d.svg",
                        t->tm_year + 1900, t->tm_mon + 1, t->tm_mday,
                        t->tm_hour, t->tm_min, t->tm_sec);

                    if (render_export_svg(app->circuit, filename)) {
                        char message[300];
                        snprintf(message, sizeof message, "Circuit exported to %s", filename);
                        ui_set_status(&app->ui, message);
                        printf("%s\n", message);
                    } else {
                        ui_set_status(&app->ui, "SVG export failed. Check the circuit and output folder.");
                    }
                }
                break;
            case UI_ACTION_DEFER_UPDATE:
                app->update_deferred = true;
                app->update_due_ms = 0;
                app->ui.update_countdown_active = false;
                ui_set_status(&app->ui, "Auto-update cancelled - click Update in the toolbar when you are ready");
                break;
            case UI_ACTION_ZOOM_IN:
                render_zoom(app->render, 1.2f, app->render->canvas_rect.x + app->render->canvas_rect.w / 2,
                            app->render->canvas_rect.y + app->render->canvas_rect.h / 2);
                break;
            case UI_ACTION_ZOOM_OUT:
                render_zoom(app->render, 0.8f, app->render->canvas_rect.x + app->render->canvas_rect.w / 2,
                            app->render->canvas_rect.y + app->render->canvas_rect.h / 2);
                break;
            case UI_ACTION_ZOOM_FIT:
                app_zoom_to_fit(app);
                break;
            case UI_ACTION_SCREENSHOT:
                {
                    // Create screenshots directory
                    #ifdef _WIN32
                    _mkdir("screenshots");
                    #else
                    mkdir("screenshots", 0755);
                    #endif

                    // Generate timestamped filename
                    time_t now = time(NULL);
                    struct tm *t = localtime(&now);
                    char filename[256];
                    snprintf(filename, sizeof(filename), "screenshots/screenshot_%04d%02d%02d_%02d%02d%02d.bmp",
                        t->tm_year + 1900, t->tm_mon + 1, t->tm_mday,
                        t->tm_hour, t->tm_min, t->tm_sec);

                    /* What gets saved is what the Shot button says, drawn in whatever style the
                       canvas is in - the file and the screen cannot disagree, because the file is
                       cropped out of the frame that is on the screen. */
                    if (app_save_shot(app, filename, app->ui.shot_region)) {
                        char msg[128];
                        snprintf(msg, sizeof msg, "Saved %s of %s",
                                 app_shot_region_name(app->ui.shot_region),
                                 style_name(g_draw_style));
                        printf("Screenshot saved: %s (%s, %s)\n", filename,
                               app_shot_region_name(app->ui.shot_region), style_name(g_draw_style));
                        ui_set_status(&app->ui, msg);
                    } else {
                        printf("Failed to save screenshot: %s\n", SDL_GetError());
                        ui_set_status(&app->ui, "Screenshot failed!");
                    }
                }
                break;
            case UI_ACTION_FLOW_TOGGLE:
                app->render->show_current = !app->render->show_current;
                app->show_current = app->render->show_current;
                app->ui.btn_flow.toggled = app->render->show_current;
                ui_set_status(&app->ui, app->render->show_current
                              ? "Current flow animation: ON (I)"
                              : "Current flow animation: OFF (I)");
                break;
            case UI_ACTION_STYLE_TOGGLE:
                g_draw_style = (g_draw_style == STYLE_SCHEMATIC) ? STYLE_SYNTHWAVE : STYLE_SCHEMATIC;
                ui_set_status(&app->ui, g_draw_style == STYLE_SCHEMATIC
                              ? "Schematic view: black on white, for printing and sharing"
                              : "Synthwave view");
                break;
            case UI_ACTION_SHOT_REGION:
                app->ui.shot_region = (app->ui.shot_region + 1) % SHOT_REGION_COUNT;
                {
                    char msg[96];
                    snprintf(msg, sizeof msg, "Screenshots capture: %s",
                             app_shot_region_name(app->ui.shot_region));
                    ui_set_status(&app->ui, msg);
                }
                break;
            case UI_ACTION_SCOPE_VOLT_UP:
                /* on whatever the ALL / channel chips point at, so one channel can be scaled
                   without moving the others */
                ui_scope_volt_step(&app->ui, +1);
                break;
            case UI_ACTION_SCOPE_VOLT_DOWN:
                ui_scope_volt_step(&app->ui, -1);
                break;
            case UI_ACTION_SCOPE_TIME_UP:
                // Increase time/div using 1-2-5 sequence
                {
                    static const double time_steps[] = {
                        10e-9, 20e-9, 50e-9, 100e-9, 200e-9, 500e-9,
                        1e-6, 2e-6, 5e-6, 10e-6, 20e-6, 50e-6,
                        100e-6, 200e-6, 500e-6,
                        1e-3, 2e-3, 5e-3, 10e-3, 20e-3, 50e-3,
                        100e-3, 200e-3, 500e-3,
                        1.0, 2.0, 5.0, 10.0, 20.0, 50.0, 100.0
                    };
                    int n = sizeof(time_steps) / sizeof(time_steps[0]);
                    for (int i = 0; i < n - 1; i++) {
                        if (app->ui.scope_time_div <= time_steps[i] * 1.01) {
                            app->ui.scope_time_div = time_steps[i + 1];
                            break;
                        }
                    }
                    // Invalidate capture to force re-render with new time scale
                    app->ui.scope_capture_valid = false;
                }
                break;
            case UI_ACTION_SCOPE_TIME_DOWN:
                // Decrease time/div using 1-2-5 sequence
                {
                    static const double time_steps[] = {
                        10e-9, 20e-9, 50e-9, 100e-9, 200e-9, 500e-9,
                        1e-6, 2e-6, 5e-6, 10e-6, 20e-6, 50e-6,
                        100e-6, 200e-6, 500e-6,
                        1e-3, 2e-3, 5e-3, 10e-3, 20e-3, 50e-3,
                        100e-3, 200e-3, 500e-3,
                        1.0, 2.0, 5.0, 10.0, 20.0, 50.0, 100.0
                    };
                    int n = sizeof(time_steps) / sizeof(time_steps[0]);
                    for (int i = n - 1; i > 0; i--) {
                        if (app->ui.scope_time_div >= time_steps[i] * 0.99) {
                            app->ui.scope_time_div = time_steps[i - 1];
                            break;
                        }
                    }
                    // Invalidate capture to force re-render with new time scale
                    app->ui.scope_capture_valid = false;
                }
                break;
            case UI_ACTION_SCOPE_TRIG_MODE:
                // Cycle through trigger modes: Auto -> Normal -> Single -> Auto
                app->ui.trigger_mode = (app->ui.trigger_mode + 1) % 3;
                // Reset trigger capture state when mode changes
                app->ui.scope_capture_valid = false;
                app->ui.triggered = false;
                if (app->ui.trigger_mode == TRIG_SINGLE) {
                    app->ui.trigger_armed = true;
                }
                break;
            case UI_ACTION_SCOPE_TRIG_EDGE:
                // Cycle through trigger edges: Rising -> Falling -> Both -> Rising
                app->ui.trigger_edge = (app->ui.trigger_edge + 1) % 3;
                break;
            case UI_ACTION_SCOPE_TRIG_CH:
                // Cycle through trigger channels
                if (app->ui.scope_num_channels > 0) {
                    app->ui.trigger_channel = (app->ui.trigger_channel + 1) % app->ui.scope_num_channels;
                }
                break;
            case UI_ACTION_SCOPE_MODE:
                // Toggle between Y-T and X-Y mode
                app->ui.display_mode = (app->ui.display_mode == SCOPE_MODE_YT) ?
                                       SCOPE_MODE_XY : SCOPE_MODE_YT;
                break;
            case UI_ACTION_SCOPE_TRIG_UP:
            case UI_ACTION_SCOPE_TRIG_DOWN: {
                // One fifth of a division per click, kept inside the visible +/-4 divisions
                double step = app->ui.scope_volt_div * 0.2;
                double lim = 4.0 * app->ui.scope_volt_div;
                app->ui.trigger_level += (app->input.pending_ui_action == UI_ACTION_SCOPE_TRIG_UP) ? step : -step;
                if (app->ui.trigger_level > lim) app->ui.trigger_level = lim;
                if (app->ui.trigger_level < -lim) app->ui.trigger_level = -lim;
                app->ui.scope_capture_valid = false;   // re-trigger at the new level right away
                char msg[96], vs[32];
                if (fabs(app->ui.trigger_level) >= 1000) snprintf(vs, sizeof vs, "%.4g kV", app->ui.trigger_level / 1e3);
                else if (fabs(app->ui.trigger_level) < 0.1 && app->ui.trigger_level != 0) snprintf(vs, sizeof vs, "%.1f mV", app->ui.trigger_level * 1e3);
                else snprintf(vs, sizeof vs, "%.2f V", app->ui.trigger_level);
                snprintf(msg, sizeof msg, "Trigger level %s on CH%d (drag the orange line to set it directly)", vs, app->ui.trigger_channel + 1);
                ui_set_status(&app->ui, msg);
                break;
            }
            case UI_ACTION_SCOPE_SCREENSHOT:
                // Capture oscilloscope display as BMP
                {
                    Rect *sr = &app->ui.scope_rect;
                    SDL_Surface *surface = SDL_CreateRGBSurface(0, sr->w, sr->h, 32,
                        0x00ff0000, 0x0000ff00, 0x000000ff, 0xff000000);
                    if (surface) {
                        // Read pixels from renderer
                        SDL_Rect read_rect = {sr->x, sr->y, sr->w, sr->h};
                        if (SDL_RenderReadPixels(app->renderer, &read_rect,
                                SDL_PIXELFORMAT_ARGB8888, surface->pixels, surface->pitch) == 0) {
                            // Generate filename with timestamp
                            char filename[64];
                            time_t now = time(NULL);
                            struct tm *t = localtime(&now);
                            snprintf(filename, sizeof(filename), "scope_%04d%02d%02d_%02d%02d%02d.bmp",
                                t->tm_year + 1900, t->tm_mon + 1, t->tm_mday,
                                t->tm_hour, t->tm_min, t->tm_sec);
                            if (SDL_SaveBMP(surface, filename) == 0) {
                                char msg[128];
                                snprintf(msg, sizeof(msg), "Screenshot saved: %s", filename);
                                ui_set_status(&app->ui, msg);
                            } else {
                                ui_set_status(&app->ui, "Failed to save screenshot");
                            }
                        }
                        SDL_FreeSurface(surface);
                    }
                }
                break;

            case UI_ACTION_BODE_PLOT:
                app->ui.show_bode_plot = !app->ui.show_bode_plot;
                if (app->ui.show_bode_plot) app_start_sweep(app);
                else bode_stop(app);
                break;

            case UI_ACTION_BODE_RECALC:
                if (app->freq_sweep_thread_running) bode_stop(app);
                else app_start_sweep(app);
                break;

            case UI_ACTION_CURSOR_TOGGLE:
                // Cycle cursors: Off -> Waveform (a/b track the source trace) -> Screen (H+V bars) -> Off
                app->ui.scope_cursor_type = (app->ui.scope_cursor_type + 1) % 3;
                app->ui.scope_cursor_mode = (app->ui.scope_cursor_type != 0);
                if (app->ui.scope_cursor_type == 1) {
                    ui_set_status(&app->ui, "Waveform cursors: drag a/b; readout shows t, V, dt, 1/dt, dV/dt and gated Vpp/mean/rms (source = trigger channel)");
                } else if (app->ui.scope_cursor_type == 2) {
                    ui_set_status(&app->ui, "Screen cursors: drag the vertical (time) or horizontal (amplitude) bars");
                } else {
                    ui_set_status(&app->ui, "Cursors OFF");
                }
                break;

            case UI_ACTION_UPDATE: {
                char msg[200];
                if (updater_install(&app->updater, msg, sizeof msg)) { ui_set_status(&app->ui, msg); app->running = false; }
                else ui_set_status(&app->ui, msg);
                break;
            }
            case UI_ACTION_SCOPE_TRACK:
                app->ui.scope_track_sweep = !app->ui.scope_track_sweep;
                ui_set_status(&app->ui, app->ui.scope_track_sweep
                    ? "Scope: time/div tracks the sweeping source (~3 cycles per screen)"
                    : "Scope: time/div tracking off");
                break;
            case UI_ACTION_SCOPE_AC:
                app->ui.scope_ac_coupling = !app->ui.scope_ac_coupling;
                ui_set_status(&app->ui, app->ui.scope_ac_coupling ? "Scope: AC coupling (traces drawn minus their DC level; readouts stay DC)" : "Scope: DC coupling");
                break;
            case UI_ACTION_SCOPE_FIT:
                app->ui.scope_stack_fit = !app->ui.scope_stack_fit;
                ui_set_status(&app->ui, app->ui.scope_stack_fit ? "Scope: Fit - each stacked band scaled to its own signal" : "Scope: Fit off - bands share V/div");
                break;
            case UI_ACTION_SCOPE_STACK:
                // Toggle stacked (one band per channel) vs overlay view
                app->ui.scope_stacked = !app->ui.scope_stacked;
                ui_set_status(&app->ui, app->ui.scope_stacked ? "Scope: stacked view (one band per channel)"
                                                              : "Scope: overlay view");
                break;
            case UI_ACTION_FFT_TOGGLE:
                // Toggle FFT spectrum view
                app->ui.scope_fft_mode = !app->ui.scope_fft_mode;
                if (app->ui.scope_fft_mode) {
                    ui_set_status(&app->ui, "FFT spectrum view enabled");
                } else {
                    ui_set_status(&app->ui, "FFT view disabled");
                }
                break;

            case UI_ACTION_SCOPE_AUTOSET:
                // Auto-configure scope settings based on signal analysis
                ui_scope_autoset(&app->ui, app->simulation);
                /* Re-match dt to the time base even when Autoset kept the same time/div. The sync
                   only runs on a change, so a dt turned down to 1 ns stayed there under 1 ms/div:
                   ten million steps per screen, and a DC level crept in from the left edge so
                   slowly that the scope looked empty. */
                app->synced_time_div = 0;
                ui_set_status(&app->ui, "Scope autoset complete");
                break;

            case UI_ACTION_SCOPE_POPUP:
                app_scope_popout(app, !app->ui.scope_popped_out);
                break;

            case UI_ACTION_STUDY:
                app->ui.show_study = !app->ui.show_study;
                break;

            case UI_ACTION_STUDY_RUN: {
                double part;
                if (g_study.job && study_run_now(g_study.job, &part) < study_runs(g_study.job)) { bode_make_way(app); study_stop(g_study.job); }
                else app_start_study(app);
                break;
            }

            case UI_ACTION_STUDY_SAVE: {
                char to[512] = "results.csv";
                int kind = 1;
                if (!pick_new_file(to, sizeof to, &kind, "Save the table of results", "Table with commas (*.csv)\0*.csv\0All files (*.*)\0*.*\0")) {
                    ui_set_status(&app->ui, "Nothing saved");
                    break;
                }
                char said[560];
                snprintf(said, sizeof said, app_write_results(app, to) ? "Wrote %s" : "Could not write %s", to);
                ui_set_status(&app->ui, said);
                break;
            }

            case UI_ACTION_MONTE_CARLO:
                // Toggle Monte Carlo panel
                app->ui.show_monte_carlo_panel = !app->ui.show_monte_carlo_panel;
                if (app->ui.show_monte_carlo_panel) {
                    ui_set_status(&app->ui, "Monte Carlo Analysis Panel");
                } else {
                    ui_set_status(&app->ui, "Monte Carlo panel closed");
                }
                break;

            case UI_ACTION_MC_RUN:
                // Start Monte Carlo analysis
                if (!app->analysis.monte_carlo.active) {
                    steady_reset(&app->steady);
                    // Initialize MC analysis
                    analysis_monte_carlo_init(&app->analysis, app->ui.monte_carlo_runs,
                                             true, app->ui.monte_carlo_tolerance);
                    // Backup original component values
                    analysis_mc_backup_values(app->circuit, &g_mc_backup);
                    ui_set_status(&app->ui, "Monte Carlo analysis started...");
                }
                break;

            case UI_ACTION_MC_RUNS_UP:
                // Increase MC runs
                if (app->ui.monte_carlo_runs < 1000) {
                    if (app->ui.monte_carlo_runs < 50) app->ui.monte_carlo_runs += 10;
                    else if (app->ui.monte_carlo_runs < 200) app->ui.monte_carlo_runs += 25;
                    else app->ui.monte_carlo_runs += 100;
                    if (app->ui.monte_carlo_runs > 1000) app->ui.monte_carlo_runs = 1000;
                }
                break;

            case UI_ACTION_MC_RUNS_DOWN:
                // Decrease MC runs
                if (app->ui.monte_carlo_runs > 10) {
                    if (app->ui.monte_carlo_runs <= 50) app->ui.monte_carlo_runs -= 10;
                    else if (app->ui.monte_carlo_runs <= 200) app->ui.monte_carlo_runs -= 25;
                    else app->ui.monte_carlo_runs -= 100;
                    if (app->ui.monte_carlo_runs < 10) app->ui.monte_carlo_runs = 10;
                }
                break;

            case UI_ACTION_MC_TOL_UP:
                // Increase MC tolerance
                if (app->ui.monte_carlo_tolerance < 30.0) {
                    app->ui.monte_carlo_tolerance += 1.0;
                }
                break;

            case UI_ACTION_MC_TOL_DOWN:
                // Decrease MC tolerance
                if (app->ui.monte_carlo_tolerance > 1.0) {
                    app->ui.monte_carlo_tolerance -= 1.0;
                }
                break;

            case UI_ACTION_MC_RESET:
                // Reset Monte Carlo results
                analysis_monte_carlo_reset(&app->analysis);
                // Restore original values if MC was interrupted
                analysis_mc_restore_values(app->circuit, &g_mc_backup);
                ui_set_status(&app->ui, "Monte Carlo analysis reset");
                break;

            case UI_ACTION_TIMESTEP_UP:
                // Increase time step using 1-2-5 sequence
                {
                    static const double dt_steps[] = {
                        1e-9, 2e-9, 5e-9, 10e-9, 20e-9, 50e-9,
                        100e-9, 200e-9, 500e-9,
                        1e-6, 2e-6, 5e-6, 10e-6, 20e-6, 50e-6,
                        100e-6, 200e-6, 500e-6,
                        1e-3, 2e-3, 5e-3, 10e-3
                    };
                    int n = sizeof(dt_steps) / sizeof(dt_steps[0]);
                    double current_dt = app->simulation->time_step;
                    for (int i = 0; i < n - 1; i++) {
                        if (current_dt <= dt_steps[i] * 1.01) {
                            simulation_set_time_step(app->simulation, dt_steps[i + 1]);
                            break;
                        }
                    }
                    char msg[64];
                    double dt = app->simulation->time_step;
                    if (dt >= 1e-3) {
                        snprintf(msg, sizeof(msg), "Time step: %.1f ms", dt * 1e3);
                    } else if (dt >= 1e-6) {
                        snprintf(msg, sizeof(msg), "Time step: %.1f us", dt * 1e6);
                    } else {
                        snprintf(msg, sizeof(msg), "Time step: %.0f ns", dt * 1e9);
                    }
                    ui_set_status(&app->ui, msg);
                }
                break;

            case UI_ACTION_TIMESTEP_DOWN:
                // Decrease time step using 1-2-5 sequence
                {
                    static const double dt_steps[] = {
                        1e-9, 2e-9, 5e-9, 10e-9, 20e-9, 50e-9,
                        100e-9, 200e-9, 500e-9,
                        1e-6, 2e-6, 5e-6, 10e-6, 20e-6, 50e-6,
                        100e-6, 200e-6, 500e-6,
                        1e-3, 2e-3, 5e-3, 10e-3
                    };
                    int n = sizeof(dt_steps) / sizeof(dt_steps[0]);
                    double current_dt = app->simulation->time_step;
                    for (int i = n - 1; i > 0; i--) {
                        if (current_dt >= dt_steps[i] * 0.99) {
                            simulation_set_time_step(app->simulation, dt_steps[i - 1]);
                            break;
                        }
                    }
                    char msg[64];
                    double dt = app->simulation->time_step;
                    if (dt >= 1e-3) {
                        snprintf(msg, sizeof(msg), "Time step: %.1f ms", dt * 1e3);
                    } else if (dt >= 1e-6) {
                        snprintf(msg, sizeof(msg), "Time step: %.1f us", dt * 1e6);
                    } else {
                        snprintf(msg, sizeof(msg), "Time step: %.0f ns", dt * 1e9);
                    }
                    ui_set_status(&app->ui, msg);
                }
                break;

            case UI_ACTION_TIMESTEP_AUTO:
                // Back to what the scope and the circuit ask for, the same as after a change of time/div
                {
                    double dt = app->ui.scope_time_div > 0 ? simulation_scope_time_step(app->simulation, app->ui.scope_time_div)
                                                           : simulation_auto_time_step(app->simulation);
                    simulation_set_time_step(app->simulation, dt);
                    char msg[64];
                    if (dt >= 1e-3) {
                        snprintf(msg, sizeof(msg), "Auto time step: %.1f ms", dt * 1e3);
                    } else if (dt >= 1e-6) {
                        snprintf(msg, sizeof(msg), "Auto time step: %.1f us", dt * 1e6);
                    } else {
                        snprintf(msg, sizeof(msg), "Auto time step: %.0f ns", dt * 1e9);
                    }
                    ui_set_status(&app->ui, msg);
                }
                break;

            case UI_ACTION_STEP_SETTINGS:
                circuit_deselect_all(app->circuit);
                forget_circuit(app);
                app->ui.properties_collapsed = false;
                app->ui.properties_scroll_offset = 0;
                ui_set_status(&app->ui, "Accuracy and the longest step are in Properties");
                break;

            case UI_ACTION_CREATE_SUBCIRCUIT:
                // Create or edit subcircuit
                {
                    // Check if we're editing an existing subcircuit
                    if (app->ui.subcircuit_editing_def_id >= 0) {
                        // Find and update existing definition
                        SubCircuitDef *def = NULL;
                        for (int i = 0; i < g_subcircuit_library.count; i++) {
                            if (g_subcircuit_library.defs[i].id == app->ui.subcircuit_editing_def_id) {
                                def = &g_subcircuit_library.defs[i];
                                break;
                            }
                        }
                        if (def) {
                            // Update name
                            strncpy(def->name, app->ui.subcircuit_name, sizeof(def->name) - 1);
                            def->name[sizeof(def->name) - 1] = '\0';

                            // Update pin names (keep same number of pins)
                            for (int i = 0; i < def->num_pins && i < 16; i++) {
                                strncpy(def->pins[i].name, app->ui.subcircuit_pin_names[i],
                                        sizeof(def->pins[i].name) - 1);
                                def->pins[i].name[sizeof(def->pins[i].name) - 1] = '\0';
                            }

                            char msg[128];
                            snprintf(msg, sizeof(msg), "Updated subcircuit '%s'", def->name);
                            ui_set_status(&app->ui, msg);
                        }
                        ui_subcircuit_dialog_close(&app->ui);
                        break;
                    }

                    // Creating new subcircuit from selected components
                    if (g_subcircuit_library.count >= MAX_SUBCIRCUIT_DEFS) {
                        ui_set_status(&app->ui, "Subcircuit library is full");
                        ui_subcircuit_dialog_close(&app->ui);
                        break;
                    }

                    SubCircuitDef one = {0}, *def = &one;
                    snprintf(def->name, sizeof(def->name), "%s", app->ui.subcircuit_name);
                    snprintf(def->description, sizeof(def->description), "User-created subcircuit");

                    // Count selected components and pins
                    int num_selected = 0;
                    int num_pins = 0;
                    for (int i = 0; i < app->circuit->num_components; i++) {
                        Component *c = app->circuit->components[i];
                        if (c && c->selected) {
                            if (c->type == COMP_PIN) {
                                // This is a pin marker
                                if (num_pins < MAX_SUBCIRCUIT_PINS) {
                                    // Use the pin name if set, otherwise generate "P1", "P2", etc.
                                    if (c->props.pin.pin_name[0] != '\0') {
                                        strncpy(def->pins[num_pins].name, c->props.pin.pin_name,
                                                sizeof(def->pins[num_pins].name) - 1);
                                    } else {
                                        snprintf(def->pins[num_pins].name, sizeof(def->pins[num_pins].name),
                                                "P%d", num_pins + 1);
                                    }
                                    def->pins[num_pins].name[sizeof(def->pins[num_pins].name) - 1] = '\0';
                                    def->pins[num_pins].internal_node_id = c->node_ids[0];
                                    num_pins++;
                                }
                            } else {
                                num_selected++;
                            }
                        }
                    }

                    if (num_selected == 0) {
                        ui_set_status(&app->ui, "No components selected for subcircuit");
                        ui_subcircuit_dialog_close(&app->ui);
                        break;
                    }

                    // If no explicit PIN components, auto-generate default pins
                    if (num_pins == 0) {
                        // Create 4 default pins (2 left, 2 right)
                        for (int p = 0; p < 4 && p < MAX_SUBCIRCUIT_PINS; p++) {
                            snprintf(def->pins[p].name, sizeof(def->pins[p].name), "%d", p + 1);
                            def->pins[p].internal_node_id = -1;  // Not connected internally
                        }
                        num_pins = 4;
                    }

                    // Apply user-edited pin names from dialog (overrides defaults)
                    for (int i = 0; i < num_pins && i < 16; i++) {
                        if (app->ui.subcircuit_pin_names[i][0] != '\0') {
                            strncpy(def->pins[i].name, app->ui.subcircuit_pin_names[i],
                                    sizeof(def->pins[i].name) - 1);
                            def->pins[i].name[sizeof(def->pins[i].name) - 1] = '\0';
                        }
                    }

                    def->num_pins = num_pins;
                    char name[sizeof(def->name)];
                    snprintf(name, sizeof(name), "%s", def->name);
                    block_lay_out(def);
                    if (!block_define(def, app->circuit, true) || !block_keep(def)) {
                        ui_set_status(&app->ui, "There was no room for the subcircuit");
                        ui_subcircuit_dialog_close(&app->ui);
                        break;
                    }

                    // Close dialog and show status
                    ui_subcircuit_dialog_close(&app->ui);

                    char msg[128];
                    snprintf(msg, sizeof(msg), "Created subcircuit '%s' with %d components, %d pins",
                             name, num_selected, num_pins);
                    ui_set_status(&app->ui, msg);
                }
                break;

            case UI_ACTION_PROP_APPLY:
                /* Naming a probe: the label is also the oscilloscope channel name, so a blank
                   entry puts it back to CHn rather than leaving the channel with no name. */
                if (app->input.editing_property && app->input.editing_prop_type == PROP_PROBE_NAME) {
                    int pi = app->input.selected_probe_idx;
                    if (pi >= 0 && pi < app->circuit->num_probes) {
                        Probe *pr = &app->circuit->probes[pi];
                        const char *t = app->input.input_buffer;
                        while (*t == ' ') t++;
                        if (!*t) snprintf(pr->label, sizeof pr->label, "CH%d", pr->channel_num + 1);
                        else { strncpy(pr->label, t, sizeof pr->label - 1); pr->label[sizeof pr->label - 1] = 0; }
                        char msg[64]; snprintf(msg, sizeof msg, "Probe named %s", pr->label);
                        ui_set_status(&app->ui, msg);
                        app->circuit->modified = true;
                    }
                    input_cancel_property_edit(&app->input);
                    break;
                }
                if (app->input.editing_property && app->input.editing_prop_type == PROP_NET_NAME) {
                    char msg[160];
                    if (!input_apply_net_name(&app->input, app->circuit))
                        snprintf(msg, sizeof msg, "Not changed: %s", app->input.refused);
                    else {
                        const Node *net = circuit_get_node(app->circuit, app->input.selected_net_id);
                        const int places = net ? circuit_net_places(app->circuit, net->name) : 0;
                        if (!places) snprintf(msg, sizeof msg, "This net has no name now");
                        else if (places == 1) snprintf(msg, sizeof msg, "Give another pin the name %s to join them", net->name);
                        else snprintf(msg, sizeof msg, "%s joins %d places", net->name, places);
                    }
                    ui_set_status(&app->ui, msg);
                    break;
                }
                if (app->input.editing_property && (app->input.editing_prop_type == PROP_CIRCUIT_TOLERANCE ||
                                                    app->input.editing_prop_type == PROP_CIRCUIT_MAX_STEP)) {
                    const bool step = app->input.editing_prop_type == PROP_CIRCUIT_MAX_STEP;
                    char msg[160], now[32];
                    if (!input_apply_circuit_setting(&app->input, app->circuit))
                        snprintf(msg, sizeof msg, "Not changed: %s", app->input.refused);
                    else if (!step)
                        snprintf(msg, sizeof msg, "Tolerance is %.4g now (Ctrl+Z to undo)", circuit_tolerance(app->circuit));
                    else if (app->circuit->longest_step > 0) {
                        format_engineering(app->circuit->longest_step, "s", now, sizeof now);
                        snprintf(msg, sizeof msg, "No step is longer than %s now (Ctrl+Z to undo)", now);
                    } else snprintf(msg, sizeof msg, "The longest step is automatic now (Ctrl+Z to undo)");
                    ui_set_status(&app->ui, msg);
                    break;
                }
                // Apply text-edited property value
                if (app->input.selected_component) {
                    /* what the part was, before the typing lands: a value edit is as much an
                       edit as a move, and Ctrl+Z could not take one back */
                    Component *before_edit = component_clone(app->input.selected_component);
                    if (input_apply_property_edit(&app->input, app->input.selected_component)) {
                        if (before_edit) {
                            circuit_push_undo(app->circuit, UNDO_EDIT_COMPONENT,
                                              app->input.selected_component->id, before_edit,
                                              app->input.selected_component->x,
                                              app->input.selected_component->y);
                            before_edit = NULL;
                        }
                        app_on_property_changed(app, app->input.selected_component);
                        ui_set_status(&app->ui, "Property updated (Ctrl+Z to undo)");
                    } else {
                        char msg[160];
                        snprintf(msg, sizeof msg, "%s%s", app->input.refused[0] ? "Not changed: " : "Invalid value",
                                 app->input.refused);
                        ui_set_status(&app->ui, msg);
                    }
                    if (before_edit) component_free(before_edit);
                }
                break;

            default:
                // Handle circuit template selection (UI_ACTION_SELECT_CIRCUIT + circuit_type)
                int sel_idx = 0;
                UIActionKind sel_kind = ui_action_kind(app->input.pending_ui_action, &sel_idx);
                if (sel_kind == UIA_SCOPE_CH) {
                    /* index 0 is the ALL chip; 1 + channel is one channel's own scale */
                    if (sel_idx == 0) {
                        app->ui.scope_scale_all = true;
                        ui_set_status(&app->ui, "V+ / V- and the wheel move every channel");
                    } else {
                        app->ui.scope_scale_all = false;
                        app->ui.scope_selected_channel = sel_idx - 1;
                        char m[96];
                        snprintf(m, sizeof m, "V+ / V- and the wheel move %s alone",
                                 ui_channel_name(&app->ui, sel_idx - 1));
                        ui_set_status(&app->ui, m);
                    }
                    app->ui.scope_capture_valid = false;
                }
                else if (sel_kind == UIA_CIRCUIT &&
                    sel_idx > CIRCUIT_NONE && sel_idx < CIRCUIT_TYPE_COUNT) {
                    /* Picking a circuit from the list places it, on its own, framed and running.
                       It used to arm a click: choose the circuit, find a clear patch of canvas,
                       click, and clear the last one by hand first. Nobody wants a template
                       *next to* another template - they want to look at it. */
                    int circuit_type = sel_idx;
                    const CircuitTemplateInfo *info = circuit_template_get_info(circuit_type);
                    char msg[160];
                    app_reset_simulation(app);
                    /* Picking a circuit from the palette replaces what was on the canvas, and
                       somebody who did not mean to should get it back. The whole circuit is
                       recorded before it goes - piece by piece would mean rebuilding a netlist
                       exactly, and a file already does that. */
                    circuit_push_snapshot_undo(app->circuit);
                    circuit_clear_after_snapshot(app->circuit);
                    forget_circuit(app);
                    app->has_file = false;
                    app->current_file[0] = '\0';

                    if (app_place_template_centered(app, (CircuitTemplateType)circuit_type)) {
                        app->input.should_autostart_sim = true;
                        snprintf(msg, sizeof msg, "%s: probes on input and output, running - read the notes on the canvas",
                                 info ? info->name : "circuit");
                    } else {
                        snprintf(msg, sizeof msg, "Could not place %s", info ? info->name : "that circuit");
                    }
                    ui_set_status(&app->ui, msg);

                    /* the selection has done its job; leave nothing armed behind it */
                    app->ui.placing_circuit = false;
                    app->ui.selected_circuit_type = -1;
                    for (int i = 0; i < app->ui.num_circuit_items; i++)
                        app->ui.circuit_items[i].selected = false;
                }
                // Handle property edit start actions (UI_ACTION_PROP_EDIT + prop_type)
                else if (app->input.pending_ui_action >= UI_ACTION_PROP_EDIT &&
                    app->input.pending_ui_action < UI_ACTION_PROP_EDIT + UI_ACTION_PROP_EDIT_MAX) {
                    int prop_type = app->input.pending_ui_action - UI_ACTION_PROP_EDIT;
                    /* A toggle changes the part the moment it is clicked - there is no Enter to
                       wait for - so the circuit is modified from here. Only one of the six toggle
                       branches below said so, which meant flipping a MOSFET to depletion mode, or
                       a part to its ideal model, left no unsaved-changes prompt behind it: close
                       the window and the change was gone with no warning. Marked once here rather
                       than in each branch, because the next toggle added will forget too. */
                    if (property_is_toggle(prop_type) && app->input.selected_component)
                        app->circuit->modified = true;
                    if (prop_type == PROP_PROBE_NAME) {
                        int pi = app->input.selected_probe_idx;
                        if (pi >= 0 && pi < app->circuit->num_probes && !app->input.editing_property) {
                            input_start_property_edit(&app->input, PROP_PROBE_NAME, app->circuit->probes[pi].label);
                            ui_set_status(&app->ui, "Type a name for this probe, Enter to apply (blank restores CHn)");
                        }
                        app->input.pending_ui_action = UI_ACTION_NONE;
                        break;
                    }
                    if (prop_type == PROP_NET_NAME) {
                        const Node *net = circuit_get_node(app->circuit, app->input.selected_net_id);
                        if (net && !app->input.editing_property) {
                            input_start_property_edit(&app->input, PROP_NET_NAME, net->name);
                            ui_set_status(&app->ui, "Type a name, then press Enter");
                        }
                        app->input.pending_ui_action = UI_ACTION_NONE;
                        break;
                    }
                    if (prop_type == PROP_CIRCUIT_ACCURACY) {
                        char msg[96];
                        circuit_next_accuracy(app->circuit);
                        input_cancel_property_edit(&app->input);
                        snprintf(msg, sizeof msg, "Accuracy: %s, tolerance %.4g (Ctrl+Z to undo)",
                                 circuit_accuracy_name(circuit_tolerance(app->circuit)), circuit_tolerance(app->circuit));
                        ui_set_status(&app->ui, msg);
                        app->input.pending_ui_action = UI_ACTION_NONE;
                        break;
                    }
                    if (prop_type == PROP_CIRCUIT_TOLERANCE || prop_type == PROP_CIRCUIT_MAX_STEP) {
                        const bool step = prop_type == PROP_CIRCUIT_MAX_STEP;
                        const double value = step ? app->circuit->longest_step : circuit_tolerance(app->circuit);
                        char text[32] = "";
                        if (value > 0) snprintf(text, sizeof text, "%.6g", value);
                        input_start_property_edit(&app->input, (PropertyType)prop_type, text);
                        ui_set_status(&app->ui, step ? "Type the longest step, like 2u, or leave it blank for Auto. Enter to apply"
                                                     : "Type a tolerance from 1e-7 to 0.01, Enter to apply");
                        app->input.pending_ui_action = UI_ACTION_NONE;
                        break;
                    }
                    if (app->input.selected_component && !app->input.editing_property) {
                        // Get current value to show in edit field
                        char current_value[FORMULA_TEXT] = "";
                        Component *c = app->input.selected_component;
                        if (prop_type == PROP_LINE_Z0) {
                            snprintf(current_value, sizeof current_value, "%.6g", c->props.delay_line.z0);
                        } else if (prop_type == PROP_LINE_DELAY) {
                            snprintf(current_value, sizeof current_value, "%.6g", c->props.delay_line.delay);
                        } else if (prop_type == PROP_VALUE || prop_type == PROP_AMPLITUDE) {
                            switch (c->type) {
                                case COMP_DC_VOLTAGE: snprintf(current_value, sizeof(current_value), "%.6g", c->props.dc_voltage.voltage); break;
                                case COMP_LABEL: snprintf(current_value, sizeof(current_value), "%.6g", c->props.text.start); break;
                                case COMP_AC_VOLTAGE: snprintf(current_value, sizeof(current_value), "%.6g", c->props.ac_voltage.amplitude); break;
                                case COMP_AC_CURRENT: snprintf(current_value, sizeof(current_value), "%.6g", c->props.ac_current.amplitude); break;
                                case COMP_DC_CURRENT: snprintf(current_value, sizeof(current_value), "%.6g", c->props.dc_current.current); break;
                                case COMP_RESISTOR: snprintf(current_value, sizeof(current_value), "%.6g", c->props.resistor.resistance); break;
                                case COMP_CAPACITOR: snprintf(current_value, sizeof(current_value), "%.6g", c->props.capacitor.capacitance); break;
                                case COMP_CAPACITOR_ELEC: snprintf(current_value, sizeof(current_value), "%.6g", c->props.capacitor_elec.capacitance); break;
                                case COMP_INDUCTOR: snprintf(current_value, sizeof(current_value), "%.6g", c->props.inductor.inductance); break;
                                case COMP_SQUARE_WAVE: snprintf(current_value, sizeof(current_value), "%.6g", c->props.square_wave.amplitude); break;
                                case COMP_TRIANGLE_WAVE: snprintf(current_value, sizeof(current_value), "%.6g", c->props.triangle_wave.amplitude); break;
                                case COMP_SAWTOOTH_WAVE: snprintf(current_value, sizeof(current_value), "%.6g", c->props.sawtooth_wave.amplitude); break;
                                case COMP_NOISE_SOURCE: snprintf(current_value, sizeof(current_value), "%.6g", c->props.noise_source.amplitude); break;
                                case COMP_LED: snprintf(current_value, sizeof(current_value), "%.0f", c->props.led.wavelength); break;
                                /* Added with their panels on 2026-08-30 and missed here, so the
                                   edit box opened empty and Enter on an untouched field parsed ""
                                   as a value. */
                                case COMP_POTENTIOMETER: snprintf(current_value, sizeof(current_value), "%.6g", c->props.potentiometer.resistance); break;
                                case COMP_BATTERY: snprintf(current_value, sizeof(current_value), "%.6g", c->props.battery.nominal_voltage); break;
                                case COMP_TRANSFORMER:
                                case COMP_TRANSFORMER_CT: snprintf(current_value, sizeof(current_value), "%.6g", c->props.transformer.turns_ratio); break;
                                default: break;
                            }
                        } else if (prop_type == PROP_FREQUENCY) {
                            switch (c->type) {
                                case COMP_AC_VOLTAGE: snprintf(current_value, sizeof(current_value), "%.6g", c->props.ac_voltage.frequency); break;
                                case COMP_AC_CURRENT: snprintf(current_value, sizeof(current_value), "%.6g", c->props.ac_current.frequency); break;
                                case COMP_SQUARE_WAVE: snprintf(current_value, sizeof(current_value), "%.6g", c->props.square_wave.frequency); break;
                                case COMP_TRIANGLE_WAVE: snprintf(current_value, sizeof(current_value), "%.6g", c->props.triangle_wave.frequency); break;
                                case COMP_SAWTOOTH_WAVE: snprintf(current_value, sizeof(current_value), "%.6g", c->props.sawtooth_wave.frequency); break;
                                default: break;
                            }
                        } else if (prop_type == PROP_PHASE) {
                            switch (c->type) {
                                case COMP_AC_VOLTAGE: snprintf(current_value, sizeof(current_value), "%.6g", c->props.ac_voltage.phase); break;
                                case COMP_AC_CURRENT: snprintf(current_value, sizeof(current_value), "%.6g", c->props.ac_current.phase); break;
                                case COMP_SQUARE_WAVE: snprintf(current_value, sizeof(current_value), "%.6g", c->props.square_wave.phase); break;
                                case COMP_TRIANGLE_WAVE: snprintf(current_value, sizeof(current_value), "%.6g", c->props.triangle_wave.phase); break;
                                case COMP_SAWTOOTH_WAVE: snprintf(current_value, sizeof(current_value), "%.6g", c->props.sawtooth_wave.phase); break;
                                default: break;
                            }
                        } else if (prop_type == PROP_OFFSET) {
                            switch (c->type) {
                                case COMP_AC_VOLTAGE: snprintf(current_value, sizeof(current_value), "%.6g", c->props.ac_voltage.offset); break;
                                case COMP_AC_CURRENT: snprintf(current_value, sizeof(current_value), "%.6g", c->props.ac_current.offset); break;
                                case COMP_SQUARE_WAVE: snprintf(current_value, sizeof(current_value), "%.6g", c->props.square_wave.offset); break;
                                case COMP_TRIANGLE_WAVE: snprintf(current_value, sizeof(current_value), "%.6g", c->props.triangle_wave.offset); break;
                                case COMP_SAWTOOTH_WAVE: snprintf(current_value, sizeof(current_value), "%.6g", c->props.sawtooth_wave.offset); break;
                                default: break;
                            }
                        } else if (prop_type == PROP_DUTY) {
                            if (c->type == COMP_SQUARE_WAVE) {
                                snprintf(current_value, sizeof(current_value), "%.1f", c->props.square_wave.duty * 100);
                            }
                        }
                        // BJT parameters
                        else if (prop_type == PROP_BJT_BETA) {
                            if (component_is_bipolar(c->type)) {
                                snprintf(current_value, sizeof(current_value), "%.6g", c->props.bjt.bf);
                            }
                        } else if (prop_type == PROP_BJT_IS) {
                            if (component_is_bipolar(c->type)) {
                                snprintf(current_value, sizeof(current_value), "%.6g", c->props.bjt.is);
                            }
                        } else if (prop_type == PROP_BJT_VAF) {
                            if (component_is_bipolar(c->type)) {
                                snprintf(current_value, sizeof(current_value), "%.6g", c->props.bjt.vaf);
                            }
                        } else if (prop_type == PROP_BJT_IDEAL) {
                            // Ideal mode toggle - just toggle immediately, no text input
                            if (component_is_bipolar(c->type)) {
                                c->props.bjt.ideal = !c->props.bjt.ideal;
                                ui_set_status(&app->ui, c->props.bjt.ideal ? "BJT: Ideal model" : "BJT: SPICE model (Gummel-Poon)");
                            }
                            app->input.pending_ui_action = UI_ACTION_NONE;
                            break;  // Don't start text edit for toggle
                        }
                        // MOSFET parameters
                        else if (prop_type == PROP_MOS_VTH) {
                            if (c->type == COMP_NMOS || c->type == COMP_PMOS) {
                                snprintf(current_value, sizeof(current_value), "%.6g", c->props.mosfet.vth);
                            }
                        } else if (prop_type == PROP_MOS_KP) {
                            if (c->type == COMP_NMOS || c->type == COMP_PMOS) {
                                snprintf(current_value, sizeof(current_value), "%.6g", c->props.mosfet.kp);
                            }
                        } else if (prop_type == PROP_MOS_W) {
                            if (c->type == COMP_NMOS || c->type == COMP_PMOS) {
                                snprintf(current_value, sizeof(current_value), "%.6g", c->props.mosfet.w);
                            }
                            if (c->type == COMP_MOS_BSIM3)
                                snprintf(current_value, sizeof(current_value), "%.6g", c->props.bsim3.w);
                        } else if (prop_type == PROP_MOS_L) {
                            if (c->type == COMP_NMOS || c->type == COMP_PMOS) {
                                snprintf(current_value, sizeof(current_value), "%.6g", c->props.mosfet.l);
                            }
                            if (c->type == COMP_MOS_BSIM3)
                                snprintf(current_value, sizeof(current_value), "%.6g", c->props.bsim3.l);
                        } else if (prop_type == PROP_MOS_MANY) {
                            snprintf(current_value, sizeof(current_value), "%.6g", c->props.bsim3.many);
                        } else if (prop_type == PROP_MOS_WL) {
                            if (c->type == COMP_NMOS || c->type == COMP_PMOS) {
                                snprintf(current_value, sizeof(current_value), "%.6g", c->props.mosfet.w / c->props.mosfet.l);
                            }
                        } else if (prop_type == PROP_MOS_KN) {
                            if (c->type == COMP_NMOS || c->type == COMP_PMOS) {
                                snprintf(current_value, sizeof(current_value), "%.6g", c->props.mosfet.kp * c->props.mosfet.w / c->props.mosfet.l);
                            }
                        } else if (prop_type == PROP_MOS_LAMBDA) {
                            if (c->type == COMP_NMOS || c->type == COMP_PMOS) {
                                snprintf(current_value, sizeof(current_value), "%.6g", c->props.mosfet.lambda);
                            }
                        } else if (prop_type == PROP_MOS_TOX) {
                            if (c->type == COMP_NMOS || c->type == COMP_PMOS) {
                                snprintf(current_value, sizeof(current_value), "%.6g", c->props.mosfet.tox);
                            }
                        } else if (prop_type == PROP_CAP_VHALF) {
                            if (c->type == COMP_CAPACITOR) {
                                snprintf(current_value, sizeof(current_value), "%.6g", c->props.capacitor.v_half);
                            }
                        } else if (prop_type == PROP_PART) {
                            int old_aux = component_aux_count(c);
                            component_cycle_part(c);
                            if (component_aux_count(c) != old_aux) app->circuit->topology_dirty = true;
                            if (c->part[0]) {
                                char msg[96];
                                snprintf(msg, sizeof msg, "Part: %s (datasheet model)", c->part);
                                ui_set_status(&app->ui, msg);
                            } else {
                                ui_set_status(&app->ui, "Part: generic (the component's own defaults)");
                            }
                            app->circuit->modified = true;
                            app->input.pending_ui_action = UI_ACTION_NONE;
                            break;
                        } else if (prop_type == PROP_BATT_CHEMISTRY) {
                            /* Step to the next chemistry and let everything follow. The cell
                               capacity is reset to that chemistry's typical size too, since a
                               3400 mAh alkaline AA is not a thing. */
                            if (c->type == COMP_BATTERY) {
                                int next = (c->props.battery.chemistry + 1) % BATT_CHEMISTRY_COUNT;
                                c->props.battery.chemistry = next;
                                c->props.battery.c_rating = 0;          /* take the chemistry's own */
                                c->props.battery.cell_capacity_mah = 0;
                                component_battery_refresh(c);
                                c->props.battery.charge_coulombs =
                                    c->props.battery.capacity_mah * 3.6 * c->props.battery.charge_state;
                                c->props.battery.discharged = false;
                                char msg[140];
                                snprintf(msg, sizeof msg,
                                         "%s %dS%dP: %.2f V nominal, %.0f mAh, %.4g ohm, %.1f A at %.4gC",
                                         component_battery_chemistry_name(next),
                                         c->props.battery.cells_series, c->props.battery.cells_parallel,
                                         c->props.battery.nominal_voltage, c->props.battery.capacity_mah,
                                         c->props.battery.internal_r, component_battery_max_current(c),
                                         c->props.battery.c_rating);
                                ui_set_status(&app->ui, msg);
                            }
                            app->input.pending_ui_action = UI_ACTION_NONE;
                            break;
                        } else if (prop_type == PROP_MOS_TYPE) {
                            if (c->type == COMP_MOS_BSIM3) {        /* N channel or P channel */
                                c->props.bsim3.pmos = !c->props.bsim3.pmos;
                                if (c->props.bsim3.card.VTH0 != BSIM3_UNSET) c->props.bsim3.card.VTH0 *= -1;
                                c->props.bsim3.gate_vto *= -1;
                                ui_set_status(&app->ui, c->props.bsim3.pmos ? "P channel" : "N channel");
                            }
                            // Enhancement <-> depletion: flip the sign of the threshold
                            if (c->type == COMP_NMOS || c->type == COMP_PMOS) {
                                c->props.mosfet.vth = -c->props.mosfet.vth;
                                bool depl = (c->type == COMP_NMOS) ? (c->props.mosfet.vth < 0) : (c->props.mosfet.vth > 0);
                                ui_set_status(&app->ui, depl ? "MOSFET: depletion mode (conducts at Vgs = 0)"
                                                             : "MOSFET: enhancement mode (off at Vgs = 0)");
                            }
                            app->input.pending_ui_action = UI_ACTION_NONE;
                            break;
                        } else if (prop_type == PROP_MOS_GATE_CAPS) {
                            if (c->type == COMP_NMOS || c->type == COMP_PMOS) {
                                c->props.mosfet.external_gate_caps = !c->props.mosfet.external_gate_caps;
                                ui_set_status(&app->ui, c->props.mosfet.external_gate_caps ?
                                    "Only explicit gate capacitors active" : "Model gate capacitance restored");
                            }
                            app->input.pending_ui_action = UI_ACTION_NONE;
                            break;
                        } else if (prop_type == PROP_MOS_IDEAL) {
                            // Ideal mode toggle - just toggle immediately, no text input
                            if (c->type == COMP_NMOS || c->type == COMP_PMOS) {
                                c->props.mosfet.ideal = !c->props.mosfet.ideal;
                                ui_set_status(&app->ui, c->props.mosfet.ideal ? "MOSFET: Ideal model" : "MOSFET: SPICE Level 1 model");
                            }
                            app->input.pending_ui_action = UI_ACTION_NONE;
                            break;  // Don't start text edit for toggle
                        }
                        // LED parameters
                        else if (prop_type == PROP_LED_COLOR) {
                            // Color selector - cycle through LED colors
                            if (c->type == COMP_LED) {
                                const char *color_names[] = {"IR", "Red", "Orange", "Yellow", "Green", "Emerald", "Blue", "White", "UV"};

                                // Cycle to next color (0-8, 9 total colors)
                                c->props.led.color = (c->props.led.color + 1) % LED_COLOR_COUNT;

                                // Update all LED parameters based on new color
                                component_update_led_color(c);

                                char msg[64];
                                snprintf(msg, sizeof(msg), "LED Color: %s (%.0f nm, Vf=%.1fV)",
                                         color_names[c->props.led.color], c->props.led.wavelength, c->props.led.vf);
                                ui_set_status(&app->ui, msg);
                            }
                            app->input.pending_ui_action = UI_ACTION_NONE;
                            break;  // Don't start text edit for color selector
                        }
                        else if (prop_type == PROP_LED_ARRAY_COLOR) {
                            // LED Array color selector - cycle through LED colors
                            if (c->type == COMP_LED_ARRAY) {
                                const char *color_names[] = {"IR", "Red", "Orange", "Yellow", "Green", "Emerald", "Blue", "White", "UV"};

                                // Cycle to next color (0-8, 9 total colors)
                                c->props.led_array.color = (c->props.led_array.color + 1) % LED_COLOR_COUNT;

                                // Update all LED parameters based on new color
                                component_update_led_color(c);

                                char msg[64];
                                snprintf(msg, sizeof(msg), "LED Array Color: %s (Vf=%.1fV)",
                                         color_names[c->props.led_array.color], c->props.led_array.vf);
                                ui_set_status(&app->ui, msg);
                            }
                            app->input.pending_ui_action = UI_ACTION_NONE;
                            break;  // Don't start text edit for color selector
                        } else if (prop_type == PROP_LED_VF) {
                            if (c->type == COMP_LED) {
                                snprintf(current_value, sizeof(current_value), "%.2f", c->props.led.vf);
                            } else if (c->type == COMP_SCHOTTKY) {
                                snprintf(current_value, sizeof(current_value), "%.3f", component_schottky_volts(c));
                            } else if (c->type == COMP_SCR || c->type == COMP_TRIAC) {
                                snprintf(current_value, sizeof(current_value), "%.6g",
                                         c->type == COMP_SCR ? c->props.scr.vf : c->props.triac.vf);
                            }
                        } else if (prop_type == PROP_LED_IMAX) {
                            if (c->type == COMP_LED) {
                                // Display in mA
                                snprintf(current_value, sizeof(current_value), "%.0f", c->props.led.max_current * 1000);
                            }
                        }
                        else if (prop_type == PROP_DISPLAY_COMMON || prop_type == PROP_DECODER_CODES || prop_type == PROP_DECODER_OUTPUTS) {
                            const char *now = app_toggle_digit(c, prop_type);
                            if (now) ui_set_status(&app->ui, now);
                            app->input.pending_ui_action = UI_ACTION_NONE;
                            break;  // Don't start text edit for toggle
                        }
                        // Generic ideal mode toggle for all components
                        else if (prop_type == PROP_IDEAL) {
                            const char *model_name = app_toggle_model(c);
                            char msg[64];
                            snprintf(msg, sizeof(msg), "Model: %s", model_name ? model_name : "Real");
                            ui_set_status(&app->ui, msg);
                            app->input.pending_ui_action = UI_ACTION_NONE;
                            break;  // Don't start text edit for toggle
                        }
                        else if (prop_type == PROP_SWITCH_AT_ZERO) {
                            if (c->type == COMP_ANALOG_SWITCH) {
                                c->props.analog_switch.at_zero = !c->props.analog_switch.at_zero;
                                ui_set_status(&app->ui, c->props.analog_switch.at_zero
                                                  ? "Waits for a current zero to open"
                                                  : "Opens the moment it is told to");
                            }
                            app->input.pending_ui_action = UI_ACTION_NONE;
                            break;  // Don't start text edit for toggle
                        }
                        // Fuse reset
                        else if (prop_type == PROP_RESET_FUSE) {
                            if (c->type == COMP_FUSE) {
                                c->props.fuse.blown = false;
                                c->props.fuse.i2t_accumulated = 0.0;
                                c->props.fuse.blow_time = -1.0;
                                c->props.fuse.current = 0.0;
                                ui_set_status(&app->ui, "Fuse reset");
                            }
                            app->input.pending_ui_action = UI_ACTION_NONE;
                            break;  // Don't start text edit for toggle
                        }
                        // Source internal resistance
                        else if (prop_type == PROP_R_SERIES) {
                            if (c->type == COMP_DC_VOLTAGE) {
                                snprintf(current_value, sizeof(current_value), "%.6g", c->props.dc_voltage.r_series);
                            } else if (c->type == COMP_AC_VOLTAGE) {
                                snprintf(current_value, sizeof(current_value), "%.6g", c->props.ac_voltage.r_series);
                            } else if (c->type == COMP_SHIFT8 || component_has_logic_levels(c->type)) {
                                snprintf(current_value, sizeof(current_value), "%.6g", c->props.logic_gate.r_out);
                            } else if (c->type == COMP_LAMP) {
                                snprintf(current_value, sizeof(current_value), "%.4g", component_lamp_cold_ohms(c));
                            }
                        }
                        else if (prop_type == PROP_R_PARALLEL) {
                            if (c->type == COMP_DC_CURRENT) {
                                snprintf(current_value, sizeof(current_value), "%.6g", c->props.dc_current.r_parallel);
                            } else if (c->type == COMP_AC_CURRENT) {
                                snprintf(current_value, sizeof(current_value), "%.6g", c->props.ac_current.r_parallel);
                            }
                        }
                        // Resistor temp coefficient
                        else if (prop_type == PROP_TEMP_COEFF) {
                            if (c->type == COMP_RESISTOR) {
                                snprintf(current_value, sizeof(current_value), "%.0f", c->props.resistor.temp_coeff);
                            }
                        }
                        // Capacitor ESR
                        else if (prop_type == PROP_ESR) {
                            if (c->type == COMP_CAPACITOR) {
                                snprintf(current_value, sizeof(current_value), "%.6g", c->props.capacitor.esr);
                            } else if (c->type == COMP_CAPACITOR_ELEC) {
                                snprintf(current_value, sizeof(current_value), "%.6g", c->props.capacitor_elec.esr);
                            }
                        }
                        else if (prop_type == PROP_WIPER_POS)   { snprintf(current_value, sizeof(current_value), "%.4g", c->props.potentiometer.wiper_pos); }
                        else if (prop_type == PROP_R_DARK)      { snprintf(current_value, sizeof(current_value), "%.6g", c->props.photoresistor.r_dark); }
                        else if (prop_type == PROP_R_LIGHT)     { snprintf(current_value, sizeof(current_value), "%.6g", c->props.photoresistor.r_light); }
                        else if (prop_type == PROP_LDR_GAMMA)   { snprintf(current_value, sizeof(current_value), "%.4g", c->props.photoresistor.gamma); }
                        else if (prop_type == PROP_R_25)        { snprintf(current_value, sizeof(current_value), "%.6g", c->props.thermistor.r_25); }
                        else if (prop_type == PROP_BETA)        { snprintf(current_value, sizeof(current_value), "%.6g", c->props.thermistor.beta); }
                        else if (prop_type == PROP_IDSS)        { snprintf(current_value, sizeof(current_value), "%.6g", c->props.jfet.gain > 0 ? c->props.jfet.gain : c->props.jfet.idss); }
                        else if (prop_type == PROP_VP)          { snprintf(current_value, sizeof(current_value), "%.4g", c->props.jfet.gain > 0 ? c->props.jfet.turn_on : c->props.jfet.vp); }
                        else if (prop_type == PROP_JFET_LAMBDA) { snprintf(current_value, sizeof(current_value), "%.4g", c->props.jfet.lambda); }
                        else if (prop_type == PROP_BATT_CAPACITY) { snprintf(current_value, sizeof(current_value), "%.6g", c->props.battery.capacity_mah); }
                        else if (prop_type == PROP_BATT_SAG)    { snprintf(current_value, sizeof(current_value), "%.4g", 100 * c->props.battery.sag_share); }
                        else if (prop_type == PROP_BATT_SAG_TIME) { snprintf(current_value, sizeof(current_value), "%.4g", c->props.battery.sag_time); }
                        else if (prop_type == PROP_BATT_R)      { snprintf(current_value, sizeof(current_value), "%.6g", c->props.battery.internal_r); }
                        else if (prop_type == PROP_R_ON || prop_type == PROP_R_OFF) {
                            bool on = prop_type == PROP_R_ON;
                            double r = on ? c->props.switch_spst.r_on : c->props.switch_spst.r_off;
                            if (c->type == COMP_ANALOG_SWITCH)
                                r = on ? c->props.analog_switch.r_on : c->props.analog_switch.r_off;
                            else if (c->type == COMP_DPDT_DRIVEN || c->type == COMP_SPDT_DRIVEN)
                                r = on ? c->props.dpdt_driven.r_on : c->props.dpdt_driven.r_off;
                            snprintf(current_value, sizeof(current_value), "%.6g", r);
                        }
                        else if (prop_type == PROP_V_THRESHOLD || prop_type == PROP_V_OFF) {
                            double v = component_has_logic_levels(c->type) ? c->props.logic_gate.v_threshold :
                                       c->type != COMP_ANALOG_SWITCH ? c->props.dpdt_driven.v_on :
                                       prop_type == PROP_V_OFF ? c->props.analog_switch.v_off : c->props.analog_switch.v_on;
                            snprintf(current_value, sizeof(current_value), "%.6g", v);
                        }
                        else if (prop_type == PROP_LEAKAGE) {
                            if (c->type == COMP_CAPACITOR)           snprintf(current_value, sizeof(current_value), "%.6g", c->props.capacitor.leakage);
                            else if (c->type == COMP_CAPACITOR_ELEC) snprintf(current_value, sizeof(current_value), "%.6g", c->props.capacitor_elec.leakage);
                        }
                        else if (prop_type == PROP_ESL)   { snprintf(current_value, sizeof(current_value), "%.6g", c->props.capacitor.esl); }
                        else if (prop_type == PROP_I_SAT) { snprintf(current_value, sizeof(current_value), "%.6g", c->props.inductor.i_sat); }
                        else if (prop_type == PROP_VARACTOR_VJ || prop_type == PROP_VARACTOR_M) {
                            snprintf(current_value, sizeof current_value, "%.6g",
                                     prop_type == PROP_VARACTOR_VJ ? c->props.diode.vj : c->props.diode.grading);
                        }
                        else if (prop_type == PROP_CJO)   {
                            snprintf(current_value, sizeof(current_value), "%.6g",
                                     c->type == COMP_SCHOTTKY ? c->props.schottky.cjo : c->props.diode.cjo);
                        }
                        // DC motor
                        else if (prop_type == PROP_MOTOR_R)     { snprintf(current_value, sizeof(current_value), "%.6g", c->props.dc_motor.r_armature); }
                        else if (prop_type == PROP_MOTOR_L)     { snprintf(current_value, sizeof(current_value), "%.6g", c->props.dc_motor.l_armature); }
                        else if (prop_type == PROP_MOTOR_KV)    { snprintf(current_value, sizeof(current_value), "%.6g", c->props.dc_motor.kv); }
                        else if (prop_type == PROP_MOTOR_KT)    { snprintf(current_value, sizeof(current_value), "%.6g", c->props.dc_motor.kt); }
                        else if (prop_type == PROP_MOTOR_J)     { snprintf(current_value, sizeof(current_value), "%.6g", c->props.dc_motor.j_rotor); }
                        else if (prop_type == PROP_MOTOR_B)     { snprintf(current_value, sizeof(current_value), "%.6g", c->props.dc_motor.b_friction); }
                        else if (prop_type == PROP_MOTOR_TLOAD) { snprintf(current_value, sizeof(current_value), "%.6g", c->props.dc_motor.torque_load); }
                        // Relay
                        else if (prop_type == PROP_RELAY_R_COIL)    { snprintf(current_value, sizeof(current_value), "%.6g", c->props.relay.r_coil); }
                        else if (prop_type == PROP_RELAY_L_COIL)    { snprintf(current_value, sizeof(current_value), "%.6g", c->props.relay.l_coil); }
                        else if (prop_type == PROP_RELAY_I_PICKUP)  { snprintf(current_value, sizeof(current_value), "%.6g", c->props.relay.i_pickup); }
                        else if (prop_type == PROP_RELAY_I_DROPOUT) { snprintf(current_value, sizeof(current_value), "%.6g", c->props.relay.i_dropout); }
                        else if (prop_type == PROP_RELAY_R_ON)      { snprintf(current_value, sizeof(current_value), "%.6g", c->props.relay.r_contact_on); }
                        else if (prop_type == PROP_RELAY_R_OFF)     { snprintf(current_value, sizeof(current_value), "%.6g", c->props.relay.r_contact_off); }
                        // Controlled sources
                        else if (prop_type == PROP_GAIN)   { snprintf(current_value, sizeof(current_value), "%.6g", c->props.controlled_source.gain); }
                        else if (prop_type == PROP_CS_RIN) { snprintf(current_value, sizeof(current_value), "%.6g", c->props.controlled_source.r_in); }
                        // Inductor DCR
                        else if (prop_type == PROP_DCR) {
                            if (c->type == COMP_INDUCTOR) {
                                snprintf(current_value, sizeof(current_value), "%.6g", c->props.inductor.dcr);
                            }
                        }
                        // Diode breakdown voltage
                        else if (prop_type == PROP_BV) {
                            if (c->type == COMP_DIODE || c->type == COMP_PHOTODIODE || c->type == COMP_NMOS || c->type == COMP_PMOS) {
                                snprintf(current_value, sizeof(current_value), "%.1f", component_breakdown_volts(c));
                            }
                        }
                        else if (prop_type == PROP_LIGHT_CURRENT) {
                            snprintf(current_value, sizeof current_value, "%.6g", c->props.diode.light);
                        }
                        else if (prop_type >= PROP_SETTING_1 && prop_type < PROP_SETTING_1 + PART_SETTINGS) {
                            snprintf(current_value, sizeof current_value, "%.6g", component_setting(c, prop_type - PROP_SETTING_1));
                        }
                        else if (prop_type >= PROP_TUNNEL_IP && prop_type <= PROP_TUNNEL_VF) {
                            snprintf(current_value, sizeof current_value, "%.6g", c->props.diode.tunnel[prop_type - PROP_TUNNEL_IP]);
                        }
                        else if (prop_type == PROP_POWER_RATING) {
                            snprintf(current_value, sizeof current_value, "%.6g",
                                     c->type == COMP_LAMP ? c->props.lamp.power_rating : component_diode_watts(c));
                        }
                        else if (prop_type == PROP_VOLTAGE_RATING) {
                            snprintf(current_value, sizeof current_value, "%.6g", c->props.lamp.voltage_rating);
                        }
                        // Zener voltage and impedance
                        else if (prop_type == PROP_VZ) {
                            if (c->type == COMP_ZENER) {
                                snprintf(current_value, sizeof(current_value), "%.2f", c->props.zener.vz);
                            }
                        }
                        else if (prop_type == PROP_RZ) {
                            if (c->type == COMP_ZENER) {
                                snprintf(current_value, sizeof(current_value), "%.6g", c->props.zener.rz);
                            }
                        }
                        // Electrolytic cap max voltage
                        else if (prop_type == PROP_MAX_VOLTAGE) {
                            if (c->type == COMP_CAPACITOR_ELEC) {
                                snprintf(current_value, sizeof(current_value), "%.1f", c->props.capacitor_elec.max_voltage);
                            }
                        }
                        // Op-Amp parameters
                        else if (prop_type == PROP_OPAMP_GAIN) {
                            if (component_is_opamp(c->type)) {
                                snprintf(current_value, sizeof(current_value), "%.6g", c->props.opamp.gain);
                            }
                        }
                        else if (prop_type == PROP_OPAMP_GBW) {
                            if (component_is_opamp(c->type)) {
                                snprintf(current_value, sizeof(current_value), "%.6g", c->props.opamp.gbw);
                            }
                        }
                        else if (prop_type == PROP_OPAMP_SLEW) {
                            if (component_is_opamp(c->type)) {
                                snprintf(current_value, sizeof(current_value), "%.2f", c->props.opamp.slew_rate);
                            }
                        }
                        else if (prop_type == PROP_OPAMP_VMAX) {
                            if (component_is_opamp(c->type)) {
                                snprintf(current_value, sizeof(current_value), "%.1f", c->props.opamp.vmax);
                            }
                        }
                        else if (prop_type == PROP_OPAMP_VMIN) {
                            if (component_is_opamp(c->type)) {
                                snprintf(current_value, sizeof(current_value), "%.1f", c->props.opamp.vmin);
                            }
                        }
                        else if (prop_type == PROP_OPAMP_IDEAL) {
                            if (component_is_opamp(c->type)) {
                                c->props.opamp.ideal = !c->props.opamp.ideal;
                                ui_set_status(&app->ui, c->props.opamp.ideal ? "Op-Amp: Ideal model" : "Op-Amp: Real model (GBW, slew rate)");
                            }
                            app->input.pending_ui_action = UI_ACTION_NONE;
                            break;
                        }
                        else if (prop_type == PROP_OPAMP_R2R) {
                            if (component_is_opamp(c->type)) {
                                c->props.opamp.rail_to_rail = !c->props.opamp.rail_to_rail;
                                ui_set_status(&app->ui, c->props.opamp.rail_to_rail ? "Op-Amp: Rail-to-Rail enabled" : "Op-Amp: Rail-to-Rail disabled");
                            }
                            app->input.pending_ui_action = UI_ACTION_NONE;
                            break;
                        }
                        // Sweep enable toggles
                        else if (prop_type == PROP_SWEEP_VOLTAGE_ENABLE) {
                            SweepConfig *sweep = NULL;
                            if (c->type == COMP_DC_VOLTAGE) sweep = &c->props.dc_voltage.voltage_sweep;
                            else if (c->type == COMP_DC_CURRENT) sweep = &c->props.dc_current.current_sweep;
                            if (sweep) {
                                sweep->enabled = !sweep->enabled;
                                if (sweep->enabled && sweep->sweep_time <= 0) {
                                    sweep->sweep_time = 1.0;  // Default 1 second
                                    sweep->mode = SWEEP_LINEAR;
                                    sweep->num_steps = 10;
                                }
                                ui_set_status(&app->ui, sweep->enabled ? "Voltage/Current sweep enabled" : "Voltage/Current sweep disabled");
                            }
                            app->input.pending_ui_action = UI_ACTION_NONE;
                            break;
                        }
                        else if (prop_type == PROP_SWEEP_AMP_ENABLE) {
                            SweepConfig *sweep = NULL;
                            if (c->type == COMP_AC_VOLTAGE) sweep = &c->props.ac_voltage.amplitude_sweep;
                            else if (c->type == COMP_SQUARE_WAVE) sweep = &c->props.square_wave.amplitude_sweep;
                            else if (c->type == COMP_TRIANGLE_WAVE) sweep = &c->props.triangle_wave.amplitude_sweep;
                            else if (c->type == COMP_SAWTOOTH_WAVE) sweep = &c->props.sawtooth_wave.amplitude_sweep;
                            else if (c->type == COMP_NOISE_SOURCE) sweep = &c->props.noise_source.amplitude_sweep;
                            if (sweep) {
                                sweep->enabled = !sweep->enabled;
                                if (sweep->enabled && sweep->sweep_time <= 0) {
                                    sweep->sweep_time = 1.0;
                                    sweep->mode = SWEEP_LINEAR;
                                    sweep->num_steps = 10;
                                }
                                ui_set_status(&app->ui, sweep->enabled ? "Amplitude sweep enabled" : "Amplitude sweep disabled");
                            }
                            app->input.pending_ui_action = UI_ACTION_NONE;
                            break;
                        }
                        else if (prop_type == PROP_SWEEP_FREQ_ENABLE) {
                            SweepConfig *sweep = NULL;
                            if (c->type == COMP_AC_VOLTAGE) sweep = &c->props.ac_voltage.frequency_sweep;
                            else if (c->type == COMP_SQUARE_WAVE) sweep = &c->props.square_wave.frequency_sweep;
                            else if (c->type == COMP_TRIANGLE_WAVE) sweep = &c->props.triangle_wave.frequency_sweep;
                            else if (c->type == COMP_SAWTOOTH_WAVE) sweep = &c->props.sawtooth_wave.frequency_sweep;
                            if (sweep) {
                                sweep->enabled = !sweep->enabled;
                                if (sweep->enabled && sweep->sweep_time <= 0) {
                                    sweep->sweep_time = 1.0;
                                    sweep->mode = SWEEP_LOG;  // Log is better for frequency
                                    sweep->num_steps = 10;
                                }
                                ui_set_status(&app->ui, sweep->enabled ? "Frequency sweep enabled" : "Frequency sweep disabled");
                            }
                            app->input.pending_ui_action = UI_ACTION_NONE;
                            break;
                        }
                        // Sweep mode cycling
                        else if (prop_type == PROP_SWEEP_VOLTAGE_MODE || prop_type == PROP_SWEEP_AMP_MODE || prop_type == PROP_SWEEP_FREQ_MODE) {
                            SweepConfig *sweep = NULL;
                            if (prop_type == PROP_SWEEP_VOLTAGE_MODE) {
                                if (c->type == COMP_DC_VOLTAGE) sweep = &c->props.dc_voltage.voltage_sweep;
                                else if (c->type == COMP_DC_CURRENT) sweep = &c->props.dc_current.current_sweep;
                            } else if (prop_type == PROP_SWEEP_AMP_MODE) {
                                if (c->type == COMP_AC_VOLTAGE) sweep = &c->props.ac_voltage.amplitude_sweep;
                                else if (c->type == COMP_SQUARE_WAVE) sweep = &c->props.square_wave.amplitude_sweep;
                                else if (c->type == COMP_TRIANGLE_WAVE) sweep = &c->props.triangle_wave.amplitude_sweep;
                                else if (c->type == COMP_SAWTOOTH_WAVE) sweep = &c->props.sawtooth_wave.amplitude_sweep;
                                else if (c->type == COMP_NOISE_SOURCE) sweep = &c->props.noise_source.amplitude_sweep;
                            } else {
                                if (c->type == COMP_AC_VOLTAGE) sweep = &c->props.ac_voltage.frequency_sweep;
                                else if (c->type == COMP_SQUARE_WAVE) sweep = &c->props.square_wave.frequency_sweep;
                                else if (c->type == COMP_TRIANGLE_WAVE) sweep = &c->props.triangle_wave.frequency_sweep;
                                else if (c->type == COMP_SAWTOOTH_WAVE) sweep = &c->props.sawtooth_wave.frequency_sweep;
                            }
                            if (sweep) {
                                sweep->mode = (sweep->mode + 1) % 4;
                                if (sweep->mode == SWEEP_NONE) sweep->mode = SWEEP_LINEAR;
                                const char *mode_names[] = {"None", "Linear", "Log", "Step"};
                                char msg[64];
                                snprintf(msg, sizeof(msg), "Sweep mode: %s", mode_names[sweep->mode]);
                                ui_set_status(&app->ui, msg);
                            }
                            app->input.pending_ui_action = UI_ACTION_NONE;
                            break;
                        }
                        // Sweep repeat toggle
                        else if (prop_type == PROP_SWEEP_VOLTAGE_REPEAT || prop_type == PROP_SWEEP_AMP_REPEAT || prop_type == PROP_SWEEP_FREQ_REPEAT) {
                            SweepConfig *sweep = NULL;
                            if (prop_type == PROP_SWEEP_VOLTAGE_REPEAT) {
                                if (c->type == COMP_DC_VOLTAGE) sweep = &c->props.dc_voltage.voltage_sweep;
                                else if (c->type == COMP_DC_CURRENT) sweep = &c->props.dc_current.current_sweep;
                            } else if (prop_type == PROP_SWEEP_AMP_REPEAT) {
                                if (c->type == COMP_AC_VOLTAGE) sweep = &c->props.ac_voltage.amplitude_sweep;
                                else if (c->type == COMP_SQUARE_WAVE) sweep = &c->props.square_wave.amplitude_sweep;
                                else if (c->type == COMP_TRIANGLE_WAVE) sweep = &c->props.triangle_wave.amplitude_sweep;
                                else if (c->type == COMP_SAWTOOTH_WAVE) sweep = &c->props.sawtooth_wave.amplitude_sweep;
                                else if (c->type == COMP_NOISE_SOURCE) sweep = &c->props.noise_source.amplitude_sweep;
                            } else {
                                if (c->type == COMP_AC_VOLTAGE) sweep = &c->props.ac_voltage.frequency_sweep;
                                else if (c->type == COMP_SQUARE_WAVE) sweep = &c->props.square_wave.frequency_sweep;
                                else if (c->type == COMP_TRIANGLE_WAVE) sweep = &c->props.triangle_wave.frequency_sweep;
                                else if (c->type == COMP_SAWTOOTH_WAVE) sweep = &c->props.sawtooth_wave.frequency_sweep;
                            }
                            if (sweep) {
                                sweep->repeat = !sweep->repeat;
                                ui_set_status(&app->ui, sweep->repeat ? "Sweep repeat: ON" : "Sweep repeat: OFF");
                            }
                            app->input.pending_ui_action = UI_ACTION_NONE;
                            break;
                        }
                        // Sweep value edits (start, end, time, steps)
                        else if (prop_type >= PROP_SWEEP_VOLTAGE_START && prop_type <= PROP_SWEEP_FREQ_REPEAT) {
                            SweepConfig *sweep = NULL;
                            int base_prop = 0;
                            if (prop_type >= PROP_SWEEP_VOLTAGE_START && prop_type <= PROP_SWEEP_VOLTAGE_REPEAT) {
                                base_prop = PROP_SWEEP_VOLTAGE_START;
                                if (c->type == COMP_DC_VOLTAGE) sweep = &c->props.dc_voltage.voltage_sweep;
                                else if (c->type == COMP_DC_CURRENT) sweep = &c->props.dc_current.current_sweep;
                            } else if (prop_type >= PROP_SWEEP_AMP_START && prop_type <= PROP_SWEEP_AMP_REPEAT) {
                                base_prop = PROP_SWEEP_AMP_START;
                                if (c->type == COMP_AC_VOLTAGE) sweep = &c->props.ac_voltage.amplitude_sweep;
                                else if (c->type == COMP_SQUARE_WAVE) sweep = &c->props.square_wave.amplitude_sweep;
                                else if (c->type == COMP_TRIANGLE_WAVE) sweep = &c->props.triangle_wave.amplitude_sweep;
                                else if (c->type == COMP_SAWTOOTH_WAVE) sweep = &c->props.sawtooth_wave.amplitude_sweep;
                                else if (c->type == COMP_NOISE_SOURCE) sweep = &c->props.noise_source.amplitude_sweep;
                            } else if (prop_type >= PROP_SWEEP_FREQ_START && prop_type <= PROP_SWEEP_FREQ_REPEAT) {
                                base_prop = PROP_SWEEP_FREQ_START;
                                if (c->type == COMP_AC_VOLTAGE) sweep = &c->props.ac_voltage.frequency_sweep;
                                else if (c->type == COMP_SQUARE_WAVE) sweep = &c->props.square_wave.frequency_sweep;
                                else if (c->type == COMP_TRIANGLE_WAVE) sweep = &c->props.triangle_wave.frequency_sweep;
                                else if (c->type == COMP_SAWTOOTH_WAVE) sweep = &c->props.sawtooth_wave.frequency_sweep;
                            }
                            if (sweep) {
                                int offset = prop_type - base_prop;
                                if (offset == 0) snprintf(current_value, sizeof(current_value), "%.6g", sweep->start_value);
                                else if (offset == 1) snprintf(current_value, sizeof(current_value), "%.6g", sweep->end_value);
                                else if (offset == 2) snprintf(current_value, sizeof(current_value), "%.6g", sweep->sweep_time);
                                else if (offset == 3) snprintf(current_value, sizeof(current_value), "%d", sweep->num_steps);
                            }
                        }
                        else if (prop_type == PROP_VA_SETTINGS && c->type == COMP_VA)
                            snprintf(current_value, sizeof current_value, "%s", c->props.va.given);
                        else if (prop_type == PROP_VA_MANY && c->type == COMP_VA)
                            snprintf(current_value, sizeof current_value, "%.6g", c->props.va.many);
                        else if (prop_type == PROP_NOISE_SEED && c->type == COMP_NOISE_SOURCE)
                            snprintf(current_value, sizeof current_value, "%.10g", c->props.noise_source.seed);
                        else if (prop_type == PROP_BLOCK_SETTINGS && c->type == COMP_SUBCIRCUIT) {
                            const SubCircuitDef *made = subcircuit_find_def(c->props.subcircuit.def_id);
                            snprintf(current_value, sizeof current_value, "%s", made ? made->settings : "");
                        }
                        else if (prop_type == PROP_FORMULA) {
                            if (c->type == COMP_EXPR_SOURCE || c->type == COMP_EXPR_CURRENT)
                                component_formula(c, current_value);
                        }
                        // Text annotation properties
                        else if (prop_type == PROP_TEXT_CONTENT) {
                            if (c->type == COMP_TEXT) {
                                snprintf(current_value, sizeof(current_value), "%s", c->props.text.text);
                            }
                        }
                        else if (prop_type == PROP_TEXT_SIZE) {
                            // Toggle immediately, don't open text editor
                            if (c->type == COMP_TEXT) {
                                c->props.text.font_size = (c->props.text.font_size % 3) + 1;  // Cycle 1->2->3->1
                                const char *sizes[] = {"Small", "Normal", "Large"};
                                char msg[64];
                                snprintf(msg, sizeof(msg), "Text size: %s", sizes[c->props.text.font_size - 1]);
                                ui_set_status(&app->ui, msg);
                            }
                            app->input.pending_ui_action = UI_ACTION_NONE;
                            break;
                        }
                        else if (prop_type == PROP_TEXT_BOLD) {
                            // Toggle bold immediately
                            if (c->type == COMP_TEXT) {
                                c->props.text.bold = !c->props.text.bold;
                                ui_set_status(&app->ui, c->props.text.bold ? "Text: Bold ON" : "Text: Bold OFF");
                            }
                            app->input.pending_ui_action = UI_ACTION_NONE;
                            break;
                        }
                        else if (prop_type == PROP_TEXT_ITALIC) {
                            // Toggle italic immediately
                            if (c->type == COMP_TEXT) {
                                c->props.text.italic = !c->props.text.italic;
                                ui_set_status(&app->ui, c->props.text.italic ? "Text: Italic ON" : "Text: Italic OFF");
                            }
                            app->input.pending_ui_action = UI_ACTION_NONE;
                            break;
                        }
                        else if (prop_type == PROP_TEXT_UNDERLINE) {
                            // Toggle underline immediately
                            if (c->type == COMP_TEXT) {
                                c->props.text.underline = !c->props.text.underline;
                                ui_set_status(&app->ui, c->props.text.underline ? "Text: Underline ON" : "Text: Underline OFF");
                            }
                            app->input.pending_ui_action = UI_ACTION_NONE;
                            break;
                        }
                        input_start_property_edit(&app->input, prop_type, current_value);
                        ui_set_status(&app->ui, "Type value (use k,M,m,u,n,p suffix), Enter to apply");
                    } else if (!app->input.selected_component) {
                        ui_set_status(&app->ui, "Select a component first");
                    } else if (app->input.editing_property) {
                        ui_set_status(&app->ui, "Press Enter to apply or Escape to cancel");
                    }
                }
                break;
        }
        app->input.pending_ui_action = UI_ACTION_NONE;
    }

    // Recorded samples are indexed by channel. After a removal, CH2 may
    // now be the former CH3. Never show its predecessor's trace under its name.
    bool changed = old_count != app->circuit->num_probes;
    for (int i = 0; !changed && i < old_count; i++)
        changed = old_nodes[i] != app->circuit->probes[i].node_id;
    if (changed) {
        if (steady_is_locked(&app->steady) && !app->circuit->topology_dirty && !app->simulation->has_error)
            steady_wake(&app->steady, app->circuit, app->simulation, false);
        simulation_clear_preview(app->simulation);
        simulation_clear_history(app->simulation);
        clear_scope_record(app);
        if (!app->input.should_autostart_sim) {
            ui_scope_reset_for_template(&app->ui);
            app->ui.scope_auto_vdiv_pending = app->circuit->num_probes > 0;
        }
    }
    ui_update_scope_channels(&app->ui, app->circuit);
}

// Match the simulation time step to the scope's time/div.
// Target ~50 samples per division (so a 10-division sweep has ~500 points), never coarser
// than the signal-accuracy step from simulation_auto_time_step(), snapped down to the
// 1-2-5 series and clamped to [MIN_TIME_STEP, MAX_TIME_STEP]. Runs only when time/div
// changes, so the manual dt buttons still work in between.
static void app_sync_time_step_to_scope(App *app) {
    if (!app || !app->simulation) return;
    double time_div = app->ui.scope_time_div;
    const double longest = app->circuit->longest_step;          /* typed, undone, or read with a file */
    const bool by_scope = time_div != app->synced_time_div;
    if (time_div <= 0 || (!by_scope && longest == app->synced_longest_step)) return;
    app->synced_time_div = time_div;
    app->synced_longest_step = longest;

    double dt = simulation_scope_time_step(app->simulation, time_div);
    simulation_set_time_step(app->simulation, dt);
    if (by_scope) ui_set_status(&app->ui, "Time step matched to the scope");
}

static void update_scope_analysis(App *app) {
    if (!app->analysis.auto_measure && !app->ui.scope_fft_mode) return;
    for (int i = 0; i < app->circuit->num_probes && i < MAX_PROBES; ++i) {
        double tbuf[MAX_HISTORY], vbuf[MAX_HISTORY];
        static ProbeRange rbuf[MAX_HISTORY];
        double *values = simulation_preview_channel(app->simulation, i);
        double *times = values ? app->simulation->preview : tbuf;
        int count = values ? app->simulation->preview_steps :
                    simulation_get_history(app->simulation, i, tbuf, vbuf, MAX_HISTORY);
        if (!values) values = vbuf;
        if (app->analysis.auto_measure) {
            WaveformMeasurements *m = &app->analysis.measurements[i];
            if (!app->simulation->preview && app->ui.trigger_mode == TRIG_SINGLE && app->ui.scope_capture_valid &&
                app->ui.triggered && app->ui.scope_capture_count > 10) {
                analysis_measure_waveform(m, app->ui.scope_capture_times, app->ui.scope_capture_values[i],
                                          app->ui.scope_capture_count);
                analysis_measure_peaks(m, app->ui.scope_capture_range[i], app->ui.scope_capture_count);
            } else if (count > 10) {
                const ProbeRange *ranges = simulation_preview_range(app->simulation, i);
                if (!app->simulation->preview && simulation_get_ranges(app->simulation, i, rbuf, MAX_HISTORY) == count) ranges = rbuf;
                analysis_measure_waveform(m, times, values, count);
                analysis_measure_peaks(m, ranges, count);
            } else m->valid = false;
        }
        if (app->ui.scope_fft_mode) {
            if (count < 64) { app->analysis.fft_results[i].num_bins = 0; continue; }
            // Use the newest samples, including after the history wraps.
            int n = MIN(count, FFT_SIZE);
            double span = times[count-1] - times[count-n];
            if (span > 0) analysis_fft_compute(&app->analysis, values + count - n, n, (n-1) / span, i);
        }
    }
}

void app_update(App *app) {
    uint32_t current_time = SDL_GetTicks();
    float delta_time = (current_time - app->last_frame_time) / 1000.0f;
    app->last_frame_time = current_time;

    /* A scripted run advances by a fixed frame instead of by the wall clock. The simulation
       steps by delta_time x speed, so with the real clock the circuit is at a different point
       every time the same command is run: two screenshots of "frame 400" are two different
       moments, and nothing that compares them can mean anything. A sixtieth of a second a frame
       makes --shot, --record and anything built on them reproducible. */
    if (app->cli_shot_path[0] || app->cli_record_dir[0]) delta_time = 1.0f / 60.0f;

    // Update FPS counter
    app->frame_count++;
    static uint32_t fps_timer = 0;
    if (current_time - fps_timer >= 1000) {
        app->fps = app->frame_count;
        app->frame_count = 0;
        fps_timer = current_time;
    }

    /* Auto-pause when the STRUCTURE changes under a running simulation - the node map and the
       matrix no longer describe the circuit. Editing a value is not that: the stamps pick the
       new number up on the next step, so turning a knob while it runs is the whole point of a
       simulator and used to stop it dead (and lose the operating point with it).
       Exception: a sweep changes values during the run by design. */
    if (app->circuit->topology_dirty && !circuit_has_active_sweep(app->circuit)) {
        steady_reset(&app->steady);
        if (app->simulation->state == SIM_RUNNING) {
            simulation_pause(app->simulation);
            ui_set_status(&app->ui, "Circuit changed - simulation paused");
        }
    } else if (steady_is_locked(&app->steady) && app->simulation->state != SIM_RUNNING &&
               steady_fingerprint(app->circuit, app->simulation) != app->steady.fingerprint) {
        bool topo = !app->simulation->solution || app->simulation->has_error;
        steady_wake(&app->steady, app->circuit, app->simulation, topo);
    }

    const bool monte_carlo = app->analysis.monte_carlo.active && !app->analysis.monte_carlo.complete;
    if (!monte_carlo) { bode_follow(app); study_follow(app); }

    // Run Monte Carlo analysis if active
    if (monte_carlo) {
        bode_make_way(app);
        // Run a few MC iterations per frame to keep UI responsive
        for (int i = 0; i < 5; i++) {
            bool done = analysis_monte_carlo_step(&app->analysis, app->circuit,
                                                   app->simulation, 0, &g_mc_backup);
            if (done) {
                // Restore original component values
                analysis_mc_restore_values(app->circuit, &g_mc_backup);

                // Update status with results
                char msg[128];
                snprintf(msg, sizeof(msg), "MC complete: Mean=%.3fV, StdDev=%.3fV, Range=[%.3f, %.3f]V",
                    app->analysis.monte_carlo.mean,
                    app->analysis.monte_carlo.std_dev,
                    app->analysis.monte_carlo.min_val,
                    app->analysis.monte_carlo.max_val);
                ui_set_status(&app->ui, msg);
                break;
            }
        }

        // Update progress in status bar
        if (!app->analysis.monte_carlo.complete) {
            char msg[64];
            snprintf(msg, sizeof(msg), "Monte Carlo: %d/%d runs...",
                app->analysis.monte_carlo.current_run,
                app->analysis.monte_carlo.num_runs);
            ui_set_status(&app->ui, msg);
        }
    }

    // Sweep tracking: follow the fastest sweeping source so ~3 cycles fill the screen.
    // Only re-snaps when the ideal 1-2-5 value changes, so the display does not flicker.
    if (app->ui.scope_track_sweep && app->simulation->state == SIM_RUNNING) {
        double fmax = 0;
        for (int i = 0; i < app->circuit->num_components; i++) {
            Component *c = app->circuit->components[i];
            if (c->type == COMP_AC_VOLTAGE && c->props.ac_voltage.frequency_sweep.enabled) {
                double f = sweep_get_value(&c->props.ac_voltage.frequency_sweep,
                                           c->props.ac_voltage.frequency, app->simulation->time);
                if (f > fmax) fmax = f;
            }
        }
        if (fmax > 0) {
            double ideal = 0.3 / fmax;                  // 3 cycles across 10 divisions
            double decade = pow(10.0, floor(log10(ideal)));
            double m = ideal / decade;
            double snapped = (m >= 5.0) ? 5.0 : (m >= 2.0) ? 2.0 : 1.0;
            double td = snapped * decade;
            if (td < 10e-9) td = 10e-9;
            if (td > 100.0) td = 100.0;
            if (fabs(td - app->ui.scope_time_div) > 1e-12 * td) {
                app->ui.scope_time_div = td;
                app->ui.scope_capture_valid = false;
            }
        }
    }

    // One-shot V/div from the measured signal range (after a template auto-starts)
    if (app->ui.scope_auto_vdiv_pending && app->simulation->state == SIM_RUNNING &&
        app->simulation->history_count >= 200) {
        static double t_buf[MAX_HISTORY], v_buf[MAX_HISTORY];
        static ProbeRange r_buf[MAX_HISTORY];
        double vmax = 0, span = 0;
        for (int pi = 0; pi < app->circuit->num_probes && pi < MAX_PROBES; pi++) {
            int n = simulation_get_history(app->simulation, pi, t_buf, v_buf, MAX_HISTORY);
            simulation_get_ranges(app->simulation, pi, r_buf, MAX_HISTORY);
            if (n > 1) span = t_buf[n - 1] - t_buf[0];
            const ProbeRange all = probe_range_to_fit(v_buf, r_buf, n);
            vmax = fmax(vmax, fmax(fabs(all.low), fabs(all.high)));
        }
        // Sources: never choose a scale that clips the drive signal itself
        for (int i = 0; i < app->circuit->num_components; i++) {
            Component *c = app->circuit->components[i];
            double a = 0;
            if (c->type == COMP_AC_VOLTAGE) {
                double amp = c->props.ac_voltage.amplitude;
                if (c->props.ac_voltage.amplitude_sweep.enabled) {
                    double e = c->props.ac_voltage.amplitude_sweep.end_value, st = c->props.ac_voltage.amplitude_sweep.start_value;
                    amp = (e > st) ? e : st;
                }
                a = fabs(amp) + fabs(c->props.ac_voltage.offset);
            } else if (c->type == COMP_DC_VOLTAGE) a = fabs(c->props.dc_voltage.voltage);
            else if (c->type == COMP_SQUARE_WAVE) a = fabs(c->props.square_wave.amplitude) + fabs(c->props.square_wave.offset);
            else if (c->type == COMP_TRIANGLE_WAVE) a = fabs(c->props.triangle_wave.amplitude);
            if (a > vmax) vmax = a;
        }
        // Wait until the history covers a full screen (so a slow signal has shown its peak)
        if (span >= 10.0 * app->ui.scope_time_div || app->simulation->time > 0.25) {
            double ideal = vmax * 1.15 / 4.0;          // fill ~4 of the 4 divisions above/below centre
            double decade = pow(10.0, floor(log10(ideal)));
            double m = ideal / decade;
            double snapped = (m > 5.0) ? 10.0 : (m > 2.0) ? 5.0 : (m > 1.0) ? 2.0 : 1.0;
            double vd = snapped * decade;
            if (vd < 0.001) vd = 0.001;
            if (vd > 500e3) vd = 500e3;
            app->ui.scope_volt_div = vd;
            app->ui.scope_auto_vdiv_pending = false;
            /* and a trigger that something actually crosses, from the same data */
            ui_scope_autotrigger(&app->ui, app->simulation);
        }
    }
    /* Parked at 1.0 unless the simulation is actually running, so the toolbar's "what you are
       really getting" readout cannot show a stale number from before a pause. */
    app->ui.sim_realtime_ratio = (app->simulation && app->simulation->state == SIM_RUNNING)
                                 ? app->sim_realtime_ratio : 1.0;

    // Keep dt in step with the scope's time/div (only acts when time/div changed)
    app_sync_time_step_to_scope(app);

    // The recorder keeps MAX_HISTORY samples; ask it to span 2x the visible scope window so
    // the trigger search has slack, but never less than the raw (undecimated) span.
    {
        double want = 20.0 * app->ui.scope_time_div;
        double raw = MAX_HISTORY * app->simulation->time_step;
        simulation_set_history_span(app->simulation, want > raw ? want : raw);
    }

    /* Not while a frequency response is worked out: the parts share a little memory while they are solved. */
    // Run simulation if active
    if (app->simulation->state == SIM_RUNNING && !app->freq_sweep_thread_running) {
        // Calculate steps based on speed
        // Real-time target: advance sim time by delta_time * speed, i.e. (delta_time*speed/dt)
        // steps, but never spend more than ~12 ms of wall clock per frame so the UI stays
        // responsive when dt is tiny. (The old code ran a fixed 1000 steps per wall second,
        // which at dt = 200 ns meant 0.2 ms of circuit time per real second.)
        double dt_now = app->simulation->time_step > 0 ? app->simulation->time_step : 1e-6;
        double want = (double)delta_time * app->simulation->speed / dt_now;
        /* Clamped before the conversion, because long is 32 bits on this compiler and the double
           can far exceed it: dt goes down to 10 ps and speed up to 100x, so want reaches 1e14.
           An out-of-range double-to-long conversion is undefined, and on x86 it yields INT_MIN -
           which the "if (target < 1)" below turned into a single step per frame. The simulation
           then crawled at about 2e-8 of real time while the new keeping-up indicator, comparing
           done against that same target of 1, reported a confident 100 %. The cap is far above
           anything a frame can finish; the wall-clock budget below is what actually stops it. */
        double budget_steps = want + app->sim_step_carry;
        if (!(budget_steps >= 1.0)) budget_steps = 1.0;         /* also catches NaN */
        if (budget_steps > 4e6) budget_steps = 4e6;
        long target = (long)budget_steps;
        app->sim_step_carry = want + app->sim_step_carry - (double)target;
        if (app->sim_step_carry < 0) app->sim_step_carry = 0;
        if (app->sim_step_carry > 1e6) app->sim_step_carry = 0;
        Uint64 t0 = SDL_GetPerformanceCounter(), budget = SDL_GetPerformanceFrequency() * 12 / 1000;
        bool scripted = app->cli_shot_path[0] || app->cli_record_dir[0];
        if (scripted && target > 20000) target = 20000;   /* deterministic, and it terminates */
        /* Move the observation point through successive bursts. Sampling
           only the last step can freeze a 60 Hz sine at 60 fps. Never
           request extra integration steps or follow every HF transition. */
        bool show_flow = app->render->show_current;
        long span = app->flow_frame_steps;
        if (span < 1 || span > target) span = target;
        /* Sample both halves of a burst when enough steps run per frame so narrow rectifier pulses
           are caught without needing terminal currents on every sub-step. */
        bool pair = span >= 16 && (app->simulation->step_has_currents || app->simulation->lean_currents);
        long sample = flow_sample_step(&app->flow_phase, pair ? span/2 : span);
        double display_dt = scripted ? 1.0/60.0 : delta_time;
        long sampled = 0;
        double observed = 0;
        long done = 0;
        unsigned long limited = app->simulation->accuracy_limited_steps;
        bool allow_steady = (!scripted || app->cli_allow_steady)
            && !app->ui.scope_auto_vdiv_pending
            && app->ui.trigger_mode != TRIG_SINGLE
            && !app->circuit->topology_dirty
            && !circuit_has_active_sweep(app->circuit)
            && !app->simulation->has_error;
        bool replayed = false;
        if (steady_prepare_frame(&app->steady, app->circuit, app->simulation, allow_steady)) {
            done = steady_replay(&app->steady, app->circuit, app->simulation,
                                 target, show_flow, display_dt, &app->flow_phase);
            if (done > 0) replayed = true;
        }
        if (!replayed) {
            simulation_hold_parts(app->simulation, true);
            while (done < target) {
                if (!simulation_step_part(app->simulation)) {
                    simulation_pause(app->simulation);
                    ui_set_status(&app->ui, simulation_get_error(app->simulation));
                    break;
                }
                /* Interactive runs give up when the frame's time is gone, and a sample that takes many steps goes on
                   in the next frame. Scripted ones cannot: a wall-clock budget makes the result depend on how busy
                   the machine is, and a screenshot nobody can reproduce cannot be compared with anything. They take
                   a fixed number of samples a frame instead - bounded above, so a nanosecond-scale template still
                   finishes, and identical from one run to the next. */
                bool late = !scripted && SDL_GetPerformanceCounter() - t0 > budget;
                if (app->simulation->mid_sample) {
                    if (late) break;
                    continue;
                }
                done++;
                if (allow_steady && app->steady.status == STEADY_OBSERVING) {
                    steady_observe_sample(&app->steady, app->circuit, app->simulation);
                    if (steady_is_locked(&app->steady)) {
                        if (done < target) {
                            double rem_dt = display_dt > observed ? display_dt - observed : 0.0;
                            long extra = steady_replay(&app->steady, app->circuit, app->simulation,
                                                       target - done, show_flow, rem_dt, &app->flow_phase);
                            if (extra > 0) {
                                done += extra;
                                sampled = done;
                                observed = display_dt;
                                break;
                            }
                        } else {
                            break;
                        }
                    }
                }
                if (show_flow && done == sample && done < target) {
                    if (!app->simulation->step_has_currents) simulation_compute_terminal_currents(app->simulation);
                    circuit_update_wire_currents(app->circuit);
                    double interval = pair ? display_dt*.5 : display_dt;
                    circuit_observe_flow(app->circuit, interval);
                    observed += interval;
                    sampled = done;
                    if (pair && sample <= span/2) sample += span/2;
                }
                // A whole burst can enter and leave the recorder between two draws.
                // Yield as soon as the renderer can capture the first complete sweep.
                if (app->ui.trigger_mode == TRIG_SINGLE && !app->ui.triggered &&
                    (done & 127) == 0 && app->ui.scope_num_channels > 0) {
                    static double t[MAX_HISTORY], v[MAX_HISTORY];
                    static ProbeRange between[MAX_HISTORY];
                    int ch = app->ui.trigger_channel;
                    if (ch < 0 || ch >= app->ui.scope_num_channels) ch = 0;
                    const int p = app->ui.scope_channels[ch].probe_idx;
                    int n = simulation_get_history(app->simulation, p, t, v, MAX_HISTORY);
                    /* Nothing to look for between the samples while no step has come to the level. */
                    const bool reached = p >= 0 && p < MAX_PROBES && app->simulation->probe_min[p] <= app->ui.trigger_level &&
                                         app->simulation->probe_max[p] >= app->ui.trigger_level;
                    if (reached) simulation_get_ranges(app->simulation, p, between, MAX_HISTORY);
                    if (ui_scope_find_crossing(&app->ui, t, v, reached ? between : NULL, n, 10 * app->ui.scope_time_div,
                                               app->ui.trigger_level, NULL) >= 0) break;
                }
                if (late) break;
            }
            simulation_hold_parts(app->simulation, false);
        }
        if (!limited && app->simulation->accuracy_limited_steps && !app->simulation->has_error)
            ui_set_status(&app->ui, "Step size limit reached. Use a shorter time step to see fast detail.");
        app->sim_realtime_ratio = (target > 0) ? (double)done / (double)target : 1.0;
        app->flow_frame_steps = done;
        /* Preserve instantaneous readings for inspectors and probes even
           with the overlay off. The wire graph is display-only. */
        if (!replayed && done != sampled) {
            if (!app->simulation->step_has_currents) simulation_compute_terminal_currents(app->simulation);
            if (show_flow) {
                circuit_update_wire_currents(app->circuit);
                circuit_observe_flow(app->circuit, display_dt-observed);
            }
        }

    }

    // Update input state with simulation running status
    app->input.sim_running = (app->simulation->state == SIM_RUNNING);
    app->input.sim_paused = (app->simulation->state == SIM_PAUSED);
    app->ui.sim_steady = (app->simulation->state == SIM_RUNNING) && steady_is_locked(&app->steady);

    // Update UI state
    ui_update(&app->ui, app->circuit, app->simulation);

    if (app->simulation->state == SIM_RUNNING && !app->freq_sweep_thread_running)
        update_scope_analysis(app);

    // Update cursor position display
    app->ui.cursor_x = app->input.mouse_x;
    app->ui.cursor_y = app->input.mouse_y;
    render_screen_to_world(app->render,
                           app->input.mouse_x - CANVAS_X,
                           app->input.mouse_y - CANVAS_Y,
                           &app->ui.world_x, &app->ui.world_y);

    // Update node hover tooltip
    app->ui.show_node_tooltip = false;
    app->ui.hovered_node_id = -1;
    Node *hovered = circuit_find_node_at(app->circuit, app->ui.world_x, app->ui.world_y, 15);
    bool solved = app->simulation->solution && !app->circuit->topology_dirty && !app->simulation->has_error;
    if (solved && hovered) {
        app->ui.hovered_node_id = hovered->id;
        app->ui.hovered_node_voltage = hovered->voltage;
        app->ui.show_node_tooltip = true;
    }

    // Update component hover tooltip (only if not hovering over a node)
    app->ui.show_comp_tooltip = false;
    app->ui.hovered_comp_id = -1;
    if (solved && !app->ui.show_node_tooltip) {
        Component *comp = circuit_find_component_at(app->circuit, app->ui.world_x, app->ui.world_y);
        if (circuit_component_reading(app->circuit, comp, &app->ui.hovered_reading)) {
            app->ui.hovered_comp_id = comp->id;
            app->ui.show_comp_tooltip = true;
        }
    }
}

void app_update_check(App *app) {
    updater_init(&app->updater);
    if (!app->skip_update_check) updater_check_async(&app->updater);
}

/* Called once per frame: surface the result of the background check, then act on it.
 *
 * A new version installs itself. The updater script downloads the release zip, waits for this
 * process to exit, unpacks over the install directory and starts the new binary, so the whole
 * thing needs no clicks. Two things hold it back, and both are deliberate: a circuit with
 * unsaved changes is never interrupted, and there is a visible countdown that Esc cancels. */
#define UPDATE_GRACE_MS 6000

static void app_update_poll(App *app) {
    if (!app->updater.lock) return;

    if (!app->update_announced) {
        char tag[128];
        if (updater_available(&app->updater, tag, sizeof tag)) {
            app->update_announced = true;
            snprintf(app->update_tag, sizeof app->update_tag, "%s", tag);
            app->update_due_ms = SDL_GetTicks() + UPDATE_GRACE_MS;
            app->ui.btn_update.bounds.w = 60;
            ui_layout_toolbar_left(&app->ui);
            ui_layout_toolbar_right(&app->ui);
        } else {
            int failed = 0;
            if (updater_checked(&app->updater, &failed)) app->update_announced = true;   // up to date or offline: stay quiet
            return;
        }
    }
    if (!app->update_due_ms || app->update_deferred) return;
    if (app->no_auto_update) {
        app->update_deferred = true;
        char msg[220];
        snprintf(msg, sizeof msg, "Update %s available (you have v%s) - click Update in the toolbar",
                 app->update_tag, APP_VERSION);
        ui_set_status(&app->ui, msg);
        return;
    }

    /* never pull the floor out from under unsaved work */
    if (app->circuit && app->circuit->modified) {
        app->update_deferred = true;
        char msg[220];
        snprintf(msg, sizeof msg, "Update %s ready (you have v%s) - save your circuit, then click Update",
                 app->update_tag, APP_VERSION);
        ui_set_status(&app->ui, msg);
        return;
    }

    Uint32 now = SDL_GetTicks();
    if (now < app->update_due_ms) {
        app->ui.update_countdown_active = true;
        char msg[220];
        snprintf(msg, sizeof msg, "Update %s found (you have v%s) - installing in %u s, Esc to keep working",
                 app->update_tag, APP_VERSION, (app->update_due_ms - now + 999) / 1000);
        ui_set_status(&app->ui, msg);
        return;
    }

    app->ui.update_countdown_active = false;
    char msg[256];
    app->update_due_ms = 0;
    if (updater_install(&app->updater, msg, sizeof msg)) {
        ui_set_status(&app->ui, msg);
        app->running = false;          /* the installer waits for this, then relaunches */
    } else {
        app->update_deferred = true;   /* it did not take: leave the button for the user */
        ui_set_status(&app->ui, msg);
    }
}

/* Frame everything that is placed. The same arithmetic app_place_template_centered does for a
   freshly placed template, but over the whole circuit and on demand. */
/* Work out the UI size from the window's real size.

   Everything in the layout is written in UI pixels against a 720p window. On a larger display
   those are scaled up so the result is the right physical size, which means the UI size is the
   window divided by that scale rather than the window itself - and every mouse position has to
   come back the same way. Called once at start-up and on every resize, so a window dragged
   between a laptop panel and an external monitor re-lays itself out. */
void app_update_window_metrics(App *app) {
    if (!app || !app->window) return;
    int w = 0, h = 0;
    SDL_GetWindowSize(app->window, &w, &h);
    if (w <= 0 || h <= 0) return;
    /* Fit even a compact window or deliberately dense --ui-scale. Use
       the same scale for hit testing as for the logical layout. */
    float s = fminf(render_ui_scale(h), fminf(w / 640.0f, h / 400.0f));
    app->render->ui_scale = s;
    int lw = (int)lroundf(w / s), lh = (int)lroundf(h / s);
    if (getenv("CT_SHOW_METRICS")) {
        int ow = 0, oh = 0;
        SDL_GetRendererOutputSize(app->render->renderer, &ow, &oh);
        printf("window %dx%d  renderer %dx%d  ui_scale %.3f  logical %dx%d\n", w, h, ow, oh, s, lw, lh);
    }
    app->ui.window_width = lw;
    app->ui.window_height = lh;
    app->render->canvas_rect.w = lw - PALETTE_WIDTH - app->ui.properties_width;
    app->render->canvas_rect.h = lh - TOOLBAR_HEIGHT - STATUSBAR_HEIGHT;
    ui_update_layout(&app->ui);
}

/* Frame just the new parts on placement, or the whole drawing on Fit. */
static void fit_components(App *app, int first) {
    RenderContext *render = app->render;
    float box[4];
    if (!circuit_drawn_extent(app->circuit, first, box)) return;
    float z = circuit_fit_zoom(box, (float)render->canvas_rect.w, (float)render->canvas_rect.h);
    render->zoom = z;
    render->offset_x = render->canvas_rect.w * 0.5f - (box[0] + box[2]) * 0.5f * z;
    render->offset_y = render->canvas_rect.h * 0.5f - (box[1] + box[3]) * 0.5f * z;
}

void app_zoom_to_fit(App *app) {
    if (!app || !app->circuit || app->circuit->num_components == 0) return;
    fit_components(app, 0);
    char msg[64]; snprintf(msg, sizeof msg, "Zoom to fit: %.0f %%", app->render->zoom * 100.0f);
    ui_set_status(&app->ui, msg);
}

/* The Save dialog. `out` holds the name it suggests, and `kind` gets the number of the type that was picked, from 1. */
static bool pick_new_file(char *out, size_t out_size, int *kind, const char *title, const char *filter) {
#ifdef _WIN32
    OPENFILENAMEA ofn;
    memset(&ofn, 0, sizeof ofn);
    ofn.lStructSize = sizeof ofn;
    ofn.lpstrFilter = filter;
    ofn.nFilterIndex = (DWORD)*kind;
    ofn.lpstrFile = out;
    ofn.nMaxFile = (DWORD)out_size;
    ofn.lpstrTitle = title;
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_EXPLORER;
    if (!GetSaveFileNameA(&ofn)) return false;
    *kind = (int)ofn.nFilterIndex;
    return true;
#else
    (void)out; (void)out_size; (void)kind; (void)title; (void)filter;
    return false;
#endif
}

/* The Open dialog. Everything else in this program draws its own UI, but a file picker that is
   not the system's is a file picker nobody can use: it has to know the drives, the network
   places and the last folder you were in. */
bool app_pick_file(char *out, size_t out_size, const char *title, const char *filter) {
    if (!out || out_size == 0) return false;
    out[0] = '\0';
#ifdef _WIN32
    char buf[MAX_PATH] = "";
    OPENFILENAMEA ofn;
    memset(&ofn, 0, sizeof ofn);
    ofn.lStructSize = sizeof ofn;
    ofn.hwndOwner = NULL;
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = buf;
    ofn.nMaxFile = sizeof buf;
    ofn.lpstrTitle = title;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_EXPLORER;
    if (!GetOpenFileNameA(&ofn)) return false;      /* cancelled, or no dialog */
    snprintf(out, out_size, "%s", buf);
    return out[0] != '\0';
#else
    (void)title; (void)filter;
    return false;
#endif
}

bool app_place_template_centered(App *app, CircuitTemplateType type) {
    RenderContext *render = app->render;
    UIState *ui = &app->ui;
    float wx, wy;
    render_screen_to_world(render, render->canvas_rect.w * 0.5f - 300.0f, render->canvas_rect.h * 0.5f - 80.0f, &wx, &wy);
    wx = floorf(wx / 20.0f) * 20.0f; wy = floorf(wy / 20.0f) * 20.0f;
    int first = app->circuit->num_components;
    int count = circuit_place_template(app->circuit, type, wx, wy);
    if (count <= 0) return false;
    fit_components(app, first);
    app->circuit->modified = true;
    app->circuit->topology_dirty = true;
    /* The scope's whole setup for this template: everything Autoset or a hand on the knobs left
       behind goes back to neutral first, so the preset lands on a clean scope rather than on the
       last circuit's - a 9 V trigger level carried over from the Common Emitter never fires on
       the circuit that follows it, and its trace never appears. */
    ui_scope_apply_template_preset(ui, type);
    ui->scope_track_sweep = false;
    for (int i = 0; i < app->circuit->num_components; i++) {
        Component *cc = app->circuit->components[i];
        if (cc->type == COMP_AC_VOLTAGE && cc->props.ac_voltage.frequency_sweep.enabled) ui->scope_track_sweep = true;
    }
    app->input.should_autostart_sim = true;
    const CircuitTemplateInfo *info = circuit_template_get_info(type);
    char msg[128];
    snprintf(msg, sizeof msg, "Placed %s (%d components)", info ? info->name : "template", count);
    ui_set_status(ui, msg);
    return true;
}

bool app_save_window_bmp(App *app, const char *path) {
    int w = 0, h = 0;
    SDL_GetRendererOutputSize(app->renderer, &w, &h);
    if (w <= 0 || h <= 0) return false;
    SDL_Surface *surf = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_ARGB8888);
    if (!surf) return false;
    bool ok = SDL_RenderReadPixels(app->renderer, NULL, SDL_PIXELFORMAT_ARGB8888, surf->pixels, surf->pitch) == 0
              && SDL_SaveBMP(surf, path) == 0;
    SDL_FreeSurface(surf);
    return ok;
}

const char *app_shot_region_name(int region) {
    switch (region) {
        case SHOT_CANVAS_SCOPE: return "canvas+scope";
        case SHOT_WINDOW:       return "window";
        default:                return "canvas";
    }
}

static SDL_Rect shot_clamp(SDL_Rect r, int w, int h) {
    if (r.x < 0) { r.w += r.x; r.x = 0; }
    if (r.y < 0) { r.h += r.y; r.y = 0; }
    if (r.x + r.w > w) r.w = w - r.x;
    if (r.y + r.h > h) r.h = h - r.y;
    if (r.w < 1) r.w = 1;
    if (r.h < 1) r.h = 1;
    return r;
}

/* A screenshot of a circuit is a screenshot of the CIRCUIT.
 *
 * Saving the whole window was the only option, and it puts a toolbar, a parts palette and a
 * properties panel around a drawing that nobody wanted them around - the program photographed
 * along with its own output. So the default is the canvas, cropped to exactly the region the
 * schematic style is armed over, which is why the two features cannot drift apart: the same
 * rectangle decides what gets drawn as a document and what gets saved as one.
 *
 * The scope is the exception worth having, and it is a choice rather than a default. What the
 * circuit DID belongs next to what the circuit IS when you are explaining a filter to somebody,
 * and is noise when you are illustrating a schematic. So it stacks under the drawing when asked
 * for, and is simply absent when not.
 *
 * The pixels come from the window that was just presented, so the file is in whatever style the
 * canvas was drawn in - no second render, and no way for the saved image to disagree with what
 * was on screen when the button was pressed. */
const char *app_toggle_digit(Component *c, int prop) {
    bool *flag = prop == PROP_DISPLAY_COMMON && c->type == COMP_7SEG_DISPLAY ? &c->props.seven_seg.common_cathode
               : prop == PROP_DISPLAY_COMMON && c->type == COMP_14SEG_DISPLAY ? &c->props.display14.common_anode
               : prop == PROP_DECODER_CODES && c->type == COMP_BCD_DECODER ? &c->props.bcd_decoder.bcd
               : prop == PROP_DECODER_OUTPUTS && c->type == COMP_BCD_DECODER ? &c->props.bcd_decoder.active_low : NULL;
    if (!flag) return NULL;
    *flag = !*flag;
    if (prop == PROP_DECODER_CODES) return *flag ? "BCD, 0 to 9" : "Hex, 0 to F";
    if (prop == PROP_DECODER_OUTPUTS) return *flag ? "A low output lights a segment" : "A high output lights a segment";
    return *flag == (c->type == COMP_7SEG_DISPLAY) ? "Common cathode: COM goes to ground" : "Common anode: COM goes to the supply";
}

/* Flip a part between its ideal and its real model, and say which one it has now. NULL for a part without two. */
const char *app_toggle_model(Component *c) {
    const char *model_name = "Real";
    switch (c->type) {
        case COMP_DC_VOLTAGE:
            c->props.dc_voltage.ideal = !c->props.dc_voltage.ideal;
            model_name = c->props.dc_voltage.ideal ? "Ideal" : "Real (series R)";
            break;
        case COMP_AC_VOLTAGE:
            c->props.ac_voltage.ideal = !c->props.ac_voltage.ideal;
            model_name = c->props.ac_voltage.ideal ? "Ideal" : "Real (series R)";
            break;
        case COMP_DC_CURRENT:
            c->props.dc_current.ideal = !c->props.dc_current.ideal;
            model_name = c->props.dc_current.ideal ? "Ideal" : "Real (parallel R)";
            break;
        case COMP_AC_CURRENT:
            c->props.ac_current.ideal = !c->props.ac_current.ideal;
            model_name = c->props.ac_current.ideal ? "Ideal" : "Real (parallel R)";
            break;
        case COMP_NOT_GATE:  case COMP_AND_GATE: case COMP_OR_GATE:
        case COMP_NAND_GATE: case COMP_NOR_GATE: case COMP_XOR_GATE:
        case COMP_XNOR_GATE: case COMP_BUFFER:
        case COMP_SCHMITT_INV: case COMP_SCHMITT_BUF:
            c->props.logic_gate.ideal = !c->props.logic_gate.ideal;
            model_name = c->props.logic_gate.ideal ? "Ideal" : "Real (propagation delay)";
            break;
        case COMP_RESISTOR:
            c->props.resistor.ideal = !c->props.resistor.ideal;
            model_name = c->props.resistor.ideal ? "Ideal" : "Real (temp coeff)";
            break;
        case COMP_CAPACITOR:
            c->props.capacitor.ideal = !c->props.capacitor.ideal;
            model_name = c->props.capacitor.ideal ? "Ideal" : "Real (ESR, leakage)";
            break;
        case COMP_CAPACITOR_ELEC:
            c->props.capacitor_elec.ideal = !c->props.capacitor_elec.ideal;
            model_name = c->props.capacitor_elec.ideal ? "Ideal" : "Real (ESR)";
            break;
        case COMP_INDUCTOR:
            c->props.inductor.ideal = !c->props.inductor.ideal;
            model_name = c->props.inductor.ideal ? "Ideal" : "Real (DCR)";
            break;
        case COMP_RELAY:
            c->props.relay.ideal = !c->props.relay.ideal;
            model_name = c->props.relay.ideal ? "Ideal (no coil L)"
                                              : "Real (coil L, kickback)";
            break;
        case COMP_TRANSFORMER:
        case COMP_TRANSFORMER_CT:
            c->props.transformer.ideal = !c->props.transformer.ideal;
            model_name = c->props.transformer.ideal ? "Ideal (turns only)"
                                                    : "Real (magnetizes, leaks, saturates)";
            break;
        case COMP_DPDT_DRIVEN:
        case COMP_SPDT_DRIVEN:
            c->props.dpdt_driven.ideal = !c->props.dpdt_driven.ideal;
            model_name = c->props.dpdt_driven.ideal ? "Ideal (no contact R)"
                                                    : "Real (R_on, R_off)";
            break;
        case COMP_ANTENNA_TX:
        case COMP_ANTENNA_RX:
            c->props.antenna.ideal = !c->props.antenna.ideal;
            model_name = c->props.antenna.ideal ? "Ideal (lossless)" : "Real (series R)";
            break;
        case COMP_SCR:
            c->props.scr.ideal = !c->props.scr.ideal;
            model_name = c->props.scr.ideal ? "Ideal (latch)" : "Real (Vf, holding current)";
            break;
        case COMP_TRIAC:
            c->props.triac.ideal = !c->props.triac.ideal;
            model_name = c->props.triac.ideal ? "Ideal (latch)" : "Real (Vf, holding current)";
            break;
        case COMP_DIAC:
            c->props.diac.ideal = !c->props.diac.ideal;
            model_name = c->props.diac.ideal ? "Ideal (breakover)" : "Real (Vf after breakover)";
            break;
        case COMP_LAMP:
            c->props.lamp.ideal = !c->props.lamp.ideal;
            model_name = c->props.lamp.ideal ? "Ideal (fixed R)" : "Real (tungsten filament)";
            break;
        case COMP_DIODE:
            c->props.diode.ideal = !c->props.diode.ideal;
            model_name = c->props.diode.ideal ? "Ideal (0.7V drop)" : "Real (Shockley)";
            break;
        case COMP_PHOTODIODE:
            c->props.diode.ideal = !c->props.diode.ideal;
            model_name = c->props.diode.ideal ? "Ideal (junction and light)" : "Real (leakage, BV, capacitance)";
            break;
        case COMP_ZENER:
            c->props.zener.ideal = !c->props.zener.ideal;
            model_name = c->props.zener.ideal ? "Ideal" : "Real (Zener R)";
            break;
        case COMP_FUSE:
            c->props.fuse.ideal = !c->props.fuse.ideal;
            model_name = c->props.fuse.ideal ? "Ideal (instant)" : "Real (i2t)";
            break;
        default: return NULL;
    }
    return model_name;
}

bool app_save_shot(App *app, const char *path, int region) {
    if (!app || !path) return false;
    if (region < 0 || region >= SHOT_REGION_COUNT) region = SHOT_CANVAS;
    if (region == SHOT_WINDOW) return app_save_window_bmp(app, path);

    int out_w = 0, out_h = 0;
    SDL_GetRendererOutputSize(app->renderer, &out_w, &out_h);
    if (out_w <= 0 || out_h <= 0 || app->ui.window_width <= 0 || app->ui.window_height <= 0)
        return false;

    /* The layout is written in logical pixels and the renderer may be handing back more device
       pixels per logical one. Measure the factor off the window rather than assuming it: on a
       HiDPI display an assumed 1.0 crops the top-left quarter of the canvas. */
    float s = (float)out_w / (float)app->ui.window_width;
    float sy = (float)out_h / (float)app->ui.window_height;

    SDL_Rect canvas = { CANVAS_X, CANVAS_Y,
                        app->ui.window_width - PALETTE_WIDTH - app->ui.properties_width,
                        app->ui.window_height - TOOLBAR_HEIGHT - STATUSBAR_HEIGHT };
    /* The graticule and the line above it, which carries the time base. A trace with no time
       base under it is a squiggle.
     *
     * Deliberately a little smaller than the paper ui_render_oscilloscope lays down under it.
     * The V+/T- row starts five pixels below the graticule and the panel's divider runs down the
     * right of it, and both are drawn after the scope, in the program's own colours: crop out to
     * the edge of the paper and a printed plot comes out with a cyan hairline down one side. */
    SDL_Rect scope = { app->ui.scope_rect.x - 3, app->ui.scope_rect.y - 20,
                       app->ui.scope_rect.w + 6, app->ui.scope_rect.h + 23 };

    /* A popped-out scope is a different window and is not in these pixels at all; asking for it
       here would crop whatever the properties panel happens to be showing instead. */
    bool with_scope = (region == SHOT_CANVAS_SCOPE) && !app->ui.scope_popped_out;

    /* Exclude the properties resize handle and edge pixels blended
       with the surrounding panels when resolving a fractional scale. */
    int left = (int)ceilf(canvas.x * s) + 1;
    int top = (int)ceilf(canvas.y * sy) + 1;
    int right = (int)floorf((canvas.x + canvas.w - 3) * s) - 1;
    int bottom = (int)floorf((canvas.y + canvas.h) * sy) - 1;
    if (right <= left || bottom <= top) return false;
    SDL_Rect src_c = shot_clamp((SDL_Rect){left, top, right - left, bottom - top}, out_w, out_h);
    SDL_Rect src_s = shot_clamp((SDL_Rect){(int)(scope.x * s), (int)(scope.y * sy),
                                           (int)(scope.w * s), (int)(scope.h * sy)}, out_w, out_h);

    int pad = (int)(12 * s);
    if (pad < 4) pad = 4;
    int w = src_c.w, h = src_c.h;
    if (with_scope) {
        if (src_s.w > w) w = src_s.w;
        h += pad + src_s.h;
    }
    w += 2 * pad;
    h += 2 * pad;

    /* The margin is the paper the crop is mounted on, so it has to be the same paper. */
    uint8_t br = COLOR_BG.r, bg = COLOR_BG.g, bb = COLOR_BG.b;
    if (g_draw_style == STYLE_SCHEMATIC) br = bg = bb = 255;

    SDL_Surface *full = SDL_CreateRGBSurfaceWithFormat(0, out_w, out_h, 32, SDL_PIXELFORMAT_ARGB8888);
    if (!full) return false;
    SDL_Surface *out = NULL;
    bool ok = SDL_RenderReadPixels(app->renderer, NULL, SDL_PIXELFORMAT_ARGB8888,
                                   full->pixels, full->pitch) == 0;
    if (ok) {
        SDL_SetSurfaceBlendMode(full, SDL_BLENDMODE_NONE);
        out = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_ARGB8888);
        ok = out != NULL;
    }
    if (ok) {
        SDL_FillRect(out, NULL, SDL_MapRGBA(out->format, br, bg, bb, 255));
        SDL_Rect dst = { (w - src_c.w) / 2, pad, src_c.w, src_c.h };
        ok = SDL_BlitSurface(full, &src_c, out, &dst) == 0;
        if (ok && with_scope) {
            SDL_Rect dsc = { (w - src_s.w) / 2, pad + src_c.h + pad, src_s.w, src_s.h };
            ok = SDL_BlitSurface(full, &src_s, out, &dsc) == 0;
        }
        if (ok) ok = SDL_SaveBMP(out, path) == 0;
    }
    if (out) SDL_FreeSurface(out);
    SDL_FreeSurface(full);
    return ok;
}

void app_scope_popout(App *app, bool on) {
    if (!app) return;
    if (!on) {
        if (app->ui.scope_popup_renderer) { render_destroy_renderer(app->ui.scope_popup_renderer); app->ui.scope_popup_renderer = NULL; }
        if (app->ui.scope_popup_window)   { SDL_DestroyWindow(app->ui.scope_popup_window);     app->ui.scope_popup_window = NULL; }
        app->ui.scope_popup_window_id = 0;
        app->ui.scope_popped_out = false;
        ui_set_status(&app->ui, "Oscilloscope docked");
        return;
    }
    if (app->ui.scope_popped_out) return;
    app->ui.scope_popup_window = SDL_CreateWindow("Oscilloscope",
        SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
        1120, 700,                     /* screen plus the knob column, both usable at once */
        SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
    if (!app->ui.scope_popup_window) { ui_set_status(&app->ui, "Failed to create popup window"); return; }
    /* The same ladder the main window climbs, and for the same reason - see app_init. This had
       one rung: accelerated with vsync, and if that failed the scope simply refused to pop out,
       with a status message most people will not read. Anywhere the main window has to fall back
       - a VM, remote desktop, a machine with no GPU driver - the second window would have needed
       to as well, and did not. It shows up as a hard failure under SDL's dummy driver, which is
       what CI runs on and is how this was found. */
    app->ui.scope_popup_renderer = SDL_CreateRenderer(app->ui.scope_popup_window, -1,
        SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!app->ui.scope_popup_renderer)
        app->ui.scope_popup_renderer = SDL_CreateRenderer(app->ui.scope_popup_window, -1,
            SDL_RENDERER_ACCELERATED);
    if (!app->ui.scope_popup_renderer)
        app->ui.scope_popup_renderer = SDL_CreateRenderer(app->ui.scope_popup_window, -1,
            SDL_RENDERER_SOFTWARE);
    if (!app->ui.scope_popup_renderer) {
        SDL_DestroyWindow(app->ui.scope_popup_window);
        app->ui.scope_popup_window = NULL;
        ui_set_status(&app->ui, "Failed to create popup renderer");
        return;
    }
    app->ui.scope_popup_window_id = SDL_GetWindowID(app->ui.scope_popup_window);
    app->ui.scope_popped_out = true;
    ui_set_status(&app->ui, "Oscilloscope popped out");
}

/* Save any renderer's contents; the popped-out scope is a second window, so a scripted
   screenshot has to be able to read from it too. */
static bool app_save_renderer_bmp(SDL_Renderer *r, const char *path) {
    int w = 0, h = 0;
    if (!r) return false;
    SDL_GetRendererOutputSize(r, &w, &h);
    if (w <= 0 || h <= 0) return false;
    SDL_Surface *surf = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_ARGB8888);
    if (!surf) return false;
    bool ok = SDL_RenderReadPixels(r, NULL, SDL_PIXELFORMAT_ARGB8888, surf->pixels, surf->pitch) == 0
              && SDL_SaveBMP(surf, path) == 0;
    SDL_FreeSurface(surf);
    return ok;
}


/* Save any renderer's contents; the popped-out scope is a second window, so a scripted
   screenshot has to be able to read from it too. */

static void app_cli_capture(App *app) {
    app->cli_frame++;
    // Scripted typing (--keys): feed characters through the normal SDL event path so the
    // Spotlight / palette filter behave exactly as they do for a user.
    if (app->cli_keys[0] && app->cli_keys[app->cli_keys_pos] && app->cli_frame >= app->cli_keys_frame &&
        (app->cli_frame - app->cli_keys_frame) % (app->cli_keys_every > 0 ? app->cli_keys_every : 1) == 0) {
        char ch = app->cli_keys[app->cli_keys_pos++];
        /* "~z" is Ctrl+Z: the shortcuts are a real part of the app and a scripted run could not
           reach any of them - it could only type. The modifier is pressed and released around
           the key the way a hand does it, because that is what sets ctrl_down. */
        if (ch == '~' && app->cli_keys[app->cli_keys_pos]) {
            char combo = app->cli_keys[app->cli_keys_pos++];
            /* The key handler asks SDL for the modifier state rather than reading it off the
               event, and pushing a Ctrl key event does not change that state - it belongs to the
               real keyboard. So the state is set here and released a couple of frames later,
               once the event it belongs to has been through the loop. */
            SDL_SetModState(KMOD_LCTRL);
            app->cli_mod_until = app->cli_frame + 3;
            SDL_Event ev;
            memset(&ev, 0, sizeof ev);
            ev.type = SDL_KEYDOWN; ev.key.keysym.sym = (SDL_Keycode)combo;
            ev.key.keysym.mod = KMOD_LCTRL; SDL_PushEvent(&ev);
            memset(&ev, 0, sizeof ev);
            ev.type = SDL_KEYUP; ev.key.keysym.sym = (SDL_Keycode)combo;
            ev.key.keysym.mod = KMOD_LCTRL; SDL_PushEvent(&ev);
        }
        /* the keys that are not characters: '#' is Delete, '%' is Escape */
        else if (ch == '#' || ch == '%') {
            SDL_Event ev; memset(&ev, 0, sizeof ev);
            ev.type = SDL_KEYDOWN;
            ev.key.keysym.sym = (ch == '#') ? SDLK_DELETE : SDLK_ESCAPE;
            ev.key.keysym.scancode = (ch == '#') ? SDL_SCANCODE_DELETE : SDL_SCANCODE_ESCAPE;
            SDL_PushEvent(&ev);
        }
        else if (ch == '^') ui_spotlight_open(&app->ui);
        else if (ch == '|') {
            SDL_Event ev; memset(&ev, 0, sizeof ev);
            ev.type = SDL_KEYDOWN; ev.key.keysym.sym = SDLK_RETURN; ev.key.keysym.scancode = SDL_SCANCODE_RETURN;
            SDL_PushEvent(&ev);
        } else {
            SDL_Event ev; memset(&ev, 0, sizeof ev);
            /* A real key sends a key press as well as its text (letters drive single-key shortcuts). */
            if (ch == ' ' || (ch >= 'a' && ch <= 'z')) {
                ev.type = SDL_KEYDOWN;
                ev.key.keysym.sym = (SDL_Keycode)ch;
                ev.key.keysym.scancode = (ch == ' ') ? SDL_SCANCODE_SPACE : (SDL_Scancode)(SDL_SCANCODE_A + (ch - 'a'));
                SDL_PushEvent(&ev);
                memset(&ev, 0, sizeof ev);
            }
            ev.type = SDL_TEXTINPUT; ev.text.text[0] = ch; ev.text.text[1] = 0;
            SDL_PushEvent(&ev);
        }
    }
    if (app->cli_mod_until && app->cli_frame >= app->cli_mod_until) {
        SDL_SetModState(KMOD_NONE);      /* let go of Ctrl */
        app->cli_mod_until = 0;
    }

    /* Scripted pointer. A click is press-then-release at one point; a drag presses, moves in
       four steps and releases, which is what the Pan tool and the knobs need to see. */
    for (int i = 0; i < app->cli_mouse_n; i++) {
        if (app->cli_mouse[i].done || app->cli_frame != app->cli_mouse[i].frame) continue;
        app->cli_mouse[i].done = true;
        int x1 = app->cli_mouse[i].x, y1 = app->cli_mouse[i].y;
        int x2 = app->cli_mouse[i].x2, y2 = app->cli_mouse[i].y2;
        Uint32 pointer_window = app->ui.scope_popped_out ? app->ui.scope_popup_window_id : SDL_GetWindowID(app->window);
        SDL_Event ev;
        memset(&ev, 0, sizeof ev);
        ev.motion.windowID = pointer_window;
        ev.type = SDL_MOUSEMOTION; ev.motion.x = x1; ev.motion.y = y1; SDL_PushEvent(&ev);
        if (app->cli_mouse[i].hover) continue;
        memset(&ev, 0, sizeof ev);
        ev.type = SDL_MOUSEBUTTONDOWN; ev.button.button = SDL_BUTTON_LEFT;
        ev.button.windowID = pointer_window;
        ev.button.x = x1; ev.button.y = y1; ev.button.clicks = 1; SDL_PushEvent(&ev);
        if (app->cli_mouse[i].drag) {
            for (int k = 1; k <= 4; k++) {
                memset(&ev, 0, sizeof ev);
                ev.type = SDL_MOUSEMOTION;
                ev.motion.windowID = pointer_window;
                ev.motion.x = x1 + (x2 - x1) * k / 4; ev.motion.y = y1 + (y2 - y1) * k / 4;
                ev.motion.state = SDL_BUTTON_LMASK;
                SDL_PushEvent(&ev);
            }
        }
        memset(&ev, 0, sizeof ev);
        ev.type = SDL_MOUSEBUTTONUP; ev.button.button = SDL_BUTTON_LEFT;
        ev.button.windowID = pointer_window;
        ev.button.x = x2; ev.button.y = y2; ev.button.clicks = 1; SDL_PushEvent(&ev);
    }

    /* Nothing scripted has happened before the frame that was asked for; after it, whatever was
       asked for has been done unless a recording is still running.

       This used to be nested inside "did they ask for a screenshot", and two things followed from
       that which nobody had ever tried. --state-out wrote nothing at all unless a --shot was
       requested alongside it, so the obvious headless use - dump the circuit as JSON, no picture -
       silently produced no file. And --exit only exited if there was a shot or a recording
       pending, so `--template X --state-out s.json --exit` ran until it was killed. Neither had a
       gate that used --state-out without --shot; edge_gui.py passes both, which is why it worked
       everywhere it was tried. */
    bool done = app->cli_frame >= app->cli_shot_frame;
    if (app->cli_frame == app->cli_shot_frame) {
        if (app->cli_state_path[0]) app_write_state(app, app->cli_state_path);
        if (app->cli_meas_path[0] && !app_write_results(app, app->cli_meas_path)) {
            fprintf(stderr, "No results written: the circuit has no .meas and no .step, or %s cannot be opened\n", app->cli_meas_path);
            app->cli_failed = true;
        }
        if (app->cli_shot_path[0]) {
            if (app_save_shot(app, app->cli_shot_path, app->cli_shot_region)) printf("Saved %s\n", app->cli_shot_path);
            else fprintf(stderr, "Screenshot failed: %s\n", SDL_GetError());
            if (app->ui.scope_popped_out && app->ui.scope_popup_renderer) {
                char scope_path[352];
                const char *dot = strrchr(app->cli_shot_path, '.');
                int stem = dot ? (int)(dot - app->cli_shot_path) : (int)strlen(app->cli_shot_path);
                snprintf(scope_path, sizeof scope_path, "%.*s_scope%s", stem, app->cli_shot_path, dot ? dot : ".bmp");
                if (app_save_renderer_bmp(app->ui.scope_popup_renderer, scope_path)) printf("Saved %s\n", scope_path);
            }
        }
    }
    if (app->cli_record_dir[0] && app->cli_recorded < app->cli_record_frames) {
        if (app->cli_frame >= app->cli_shot_frame && (app->cli_frame - app->cli_shot_frame) % (app->cli_record_every > 0 ? app->cli_record_every : 1) == 0) {
            char path[320];
            snprintf(path, sizeof path, "%s/frame_%03d.bmp", app->cli_record_dir, app->cli_recorded);
            if (app_save_shot(app, path, app->cli_shot_region)) app->cli_recorded++;
        }
        if (app->cli_recorded < app->cli_record_frames) done = false;
    }
    /* --exit means exit when the scripted work is done, whatever that work was - including none
       of it, which is what makes the flag testable at all. */
    if (done && app->cli_exit) app->running = false;
}

void app_render(App *app) {
    app_update_poll(app);
    SDL_Renderer *r = app->renderer;

    /* Everything from here to render_frame_end lands on a target several times the window's
       size, and is scaled back down at the end. The drawing code is unchanged - it still works
       in window coordinates - it simply has more pixels underneath it. */
    render_frame_begin(app->render, app->ui.window_width, app->ui.window_height);

    // Clear screen
    SDL_SetRenderDrawColor(r, COLOR_BG.r, COLOR_BG.g, COLOR_BG.b, 255);
    SDL_RenderClear(r);

    // Calculate dynamic canvas dimensions
    int canvas_w = app->ui.window_width - PALETTE_WIDTH - app->ui.properties_width;
    int canvas_h = app->ui.window_height - TOOLBAR_HEIGHT - STATUSBAR_HEIGHT;

    // Render canvas area (circuit)
    SDL_Rect canvas_clip = {CANVAS_X, CANVAS_Y, canvas_w, canvas_h};
    SDL_RenderSetClipRect(r, &canvas_clip);
    /* The schematic style covers the drawing and stops at the edge of it. */
    g_style_in_canvas = 1;

    /* Repaint the canvas as paper.
     *
     * The window is cleared above, before the style is armed - it has to be, because the program
     * around the drawing keeps its own colours. So without this the canvas still carries the
     * synthwave background, and a schematic grid gets drawn on top of it: a white grid on deep
     * violet, which is the one combination where you cannot see the circuit at all. Painting the
     * same background colour a second time, this time through the mapping, costs one filled rect
     * and is invisible in synthwave. */
    SDL_SetRenderDrawColor(r, COLOR_BG.r, COLOR_BG.g, COLOR_BG.b, 255);
    SDL_RenderFillRect(r, &canvas_clip);

    // Set render offset to canvas position
    app->render->canvas_rect = (Rect){CANVAS_X, CANVAS_Y, canvas_w, canvas_h};

    // Update render context with simulation state for animations
    app->render->sim_time = app->simulation ? app->simulation->time : 0.0;
    app->render->sim_running = app->simulation && app->simulation->state == SIM_RUNNING;

    // Update real-time animation (independent of simulation speed for smooth visuals)
    double current_time = (double)SDL_GetTicks() / 1000.0;
    double delta_time = current_time - app->render->last_frame_time;
    app->render->last_frame_time = current_time;
    /* the current-flow dots move by the wall clock, which makes two runs of the same scripted
       command draw different canvases; a recorded GIF should be the same GIF every time */
    if (app->cli_shot_path[0] || app->cli_record_dir[0]) delta_time = 1.0 / 60.0;
    // Only advance animation when simulation is running
    app->render->flow_dt = app->render->sim_running ? delta_time : 0.0;
    if (app->render->sim_running) {
        app->render->animation_time += delta_time;
    }

    // Render grid
    if (app->render->show_grid) {
        render_grid(app->render);
    }

    // Render circuit
    render_circuit(app->render, app->circuit);

    // Render short circuit highlights (blinking red rectangles) if detected
    if (app->simulation && app->simulation->has_short_circuit) {
        render_short_circuit_highlights(app->render, app->circuit,
                                        app->simulation->short_circuit_comp_ids,
                                        app->simulation->short_circuit_count);
    }

    // Render open circuit highlights (blinking yellow rectangles) if detected
    if (app->simulation && app->simulation->has_open_circuit) {
        render_open_circuit_highlights(app->render, app->circuit,
                                       app->simulation->open_circuit_comp_ids,
                                       app->simulation->open_circuit_count);
    }

    // Render node voltage tooltip when hovering over a node
    if (app->ui.show_node_tooltip) {
        render_node_voltage_tooltip(app->render, app->ui.cursor_x, app->ui.cursor_y,
                                    app->ui.hovered_node_voltage);
    }

    // Render component tooltip when hovering over a component
    if (app->ui.show_comp_tooltip) {
        render_component_tooltip(app->render, app->ui.cursor_x, app->ui.cursor_y,
                                 &app->ui.hovered_reading);
    }

    // Render ghost component if placing
    if (app->input.current_tool == TOOL_COMPONENT && app->input.placing_component != COMP_NONE) {
        Component ghost = {0};
        ghost.type = app->input.placing_component;
        ghost.x = snap_to_grid(app->ui.world_x);
        ghost.y = snap_to_grid(app->ui.world_y);
        ghost.rotation = app->input.placing_rotation;
        render_ghost_component(app->render, &ghost);
    }

    // Render wire preview
    if (app->input.drawing_wire) {
        Node *start = circuit_get_node(app->circuit, app->input.wire_start_node);
        if (start) {
            render_wire_preview(app->render,
                               start->x, start->y,
                               app->input.wire_preview_x,
                               app->input.wire_preview_y);
        }
    }

    const Node *net = circuit_get_node(app->circuit, app->input.selected_net_id);
    if (net) {
        render_set_color(app->render, COLOR_ACCENT);
        render_draw_circle(app->render, net->x, net->y, 8);
    }

    // Render selection box if doing box select
    if (app->input.box_selecting) {
        render_selection_box(app->render,
                            app->input.box_start_x, app->input.box_start_y,
                            app->input.box_end_x, app->input.box_end_y);
    }

    g_style_in_canvas = 0;          /* ...and the program around it is drawn as itself */
    SDL_RenderSetClipRect(r, NULL);

    // Render UI elements
    app->ui.btn_flow.toggled = app->render->show_current;
    ui_render_toolbar(&app->ui, r);
    ui_render_palette(&app->ui, r);
    {   /* the properties panel names probes as well as components */
        int pi = app->input.selected_probe_idx;
        app->ui.selected_probe = (pi >= 0 && pi < app->circuit->num_probes) ? &app->circuit->probes[pi] : NULL;
        app->ui.selected_net = circuit_get_node(app->circuit, app->input.selected_net_id);
        app->ui.selected_net_places = app->ui.selected_net ? circuit_net_places(app->circuit, app->ui.selected_net->name) : 0;
    }
    app->ui.preview_summary.active = app->simulation->preview != NULL;
    ui_render_properties(&app->ui, r, app->input.selected_component, &app->input);
    // Only render oscilloscope in main window if not popped out
    if (!app->ui.scope_popped_out) {
        /* Clipped to stop at the status bar. The scope's readout rows are laid out downwards from
           the button block and simply ran off the bottom of the panel, so on a short window the
           TIME / VOLTS / TRIG line was drawn half above the status bar and half behind it - a row
           of glyphs sliced through the middle. It is the last row that overflows, so clipping
           loses nothing that was legible anyway, and the panel scrolls to reach it. */
        SDL_Rect scope_clip = {0, 0, app->ui.window_width,
                               app->ui.window_height - STATUSBAR_HEIGHT};
        SDL_RenderSetClipRect(r, &scope_clip);
        ui_render_oscilloscope(&app->ui, r, app->simulation, &app->analysis);
        SDL_RenderSetClipRect(r, NULL);
    }
    ui_render_statusbar(&app->ui, r);
    // Render VM/AM measurements after statusbar so they appear on top
    ui_render_measurements(&app->ui, r, app->simulation);

    // Render dialogs
    if (app->ui.show_shortcuts_dialog) {
        ui_render_shortcuts_dialog(&app->ui, r);
    }

    // Render spotlight search (on top of everything except neon trim)
    ui_render_spotlight(&app->ui, r);

    // Render subcircuit creation dialog
    ui_render_subcircuit_dialog(&app->ui, r);

    // Render overlay panels
    ui_render_bode_plot(&app->ui, r, app->simulation);
    ui_render_study(&app->ui, r, app->circuit, g_study.job);
    ui_render_monte_carlo_panel(&app->ui, r, &app->analysis);

    // Render synthwave LED trim on top
    /* over everything, including the panels: it is a different circuit being looked at */
    ui_render_subcircuit_view(&app->ui, app->render);

    ui_render_neon_trim(&app->ui, r);
    ui_render_tooltip(&app->ui, r);
    ui_render_brightness(&app->ui, r, app->ui.window_width, app->ui.window_height);

    /* down onto the window, then present. The screenshot that follows reads the window, so
       captures stay at window resolution and every pixel-based audit still lines up. */
    render_frame_end(app->render);

    // Present main window
    SDL_RenderPresent(r);
    app_cli_capture(app);

    // Render to popup oscilloscope window if it exists
    if (app->ui.scope_popped_out && app->ui.scope_popup_renderer) {
        SDL_Renderer *popup_r = app->ui.scope_popup_renderer;

        // Get popup window size
        int popup_w, popup_h;
        SDL_GetWindowSize(app->ui.scope_popup_window, &popup_w, &popup_h);
        int pw = 0, ph = 0;
        if (popup_w <= 0 || popup_h <= 0 ||
            SDL_GetRendererOutputSize(popup_r, &pw, &ph) != 0 || pw <= 0 || ph <= 0) return;
        SDL_RenderSetScale(popup_r, (float)pw / popup_w, (float)ph / popup_h);

        // Clear popup window
        SDL_SetRenderDrawColor(popup_r, 0x10, 0x10, 0x10, 0xff);
        SDL_RenderClear(popup_r);

        // Swap in the popup layout (shared with the input path), render, restore
        ScopeCoordsBackup popup_backup = ui_setup_popup_scope_coords(&app->ui);
        ui_render_oscilloscope(&app->ui, popup_r, app->simulation, &app->analysis);
        ui_render_scope_panel(&app->ui, popup_r);
        ui_restore_popup_scope_coords(&app->ui, &popup_backup);
        ui_render_brightness(&app->ui, popup_r, popup_w, popup_h);

        // Present popup window
        SDL_RenderPresent(popup_r);
    }
}

/* What the app is, in numbers, for a scripted run to check. Pixels can say that a picture
   changed; they cannot say a part was duplicated, or which tool is in hand, or how deep the undo
   stack is. Everything here is something a test has wanted to assert. One line, no newlines to
   escape - it is read by a script, not by a person. */
void app_write_state(App *app, const char *path) {
    if (!app || !path || !path[0]) return;
    FILE *f = fopen(path, "wb");
    if (!f) return;
    Circuit *c = app->circuit;
    Component *sel = app->input.selected_component;
    fprintf(f, "{\"components\": %d, \"wires\": %d, \"probes\": %d, \"nodes\": %d, "
               "\"selected_id\": %d, \"selected_type\": %d, \"selected_rotation\": %d, "
               "\"selected_count\": %d, \"tool\": %d, \"sim_running\": %d, "
               "\"undo_depth\": %d, \"redo_depth\": %d, \"modified\": %d, "
               "\"time_div\": %.6g, \"volt_div\": %.6g, \"trigger_channel\": %d, "
               "\"trigger_level\": %.6g, \"show_current\": %d, \"flow_toggled\": %d}",
            c->num_components, c->num_wires, c->num_probes, c->num_nodes,
            sel ? sel->id : -1, sel ? (int)sel->type : -1, sel ? sel->rotation : -1,
            app->input.multi_selected_count, (int)app->input.current_tool,
            (app->simulation && app->simulation->state == SIM_RUNNING) ? 1 : 0,
            c->undo_count, c->redo_count, c->modified ? 1 : 0,
            app->ui.scope_time_div, app->ui.scope_volt_div,
            app->ui.trigger_channel, app->ui.trigger_level,
            app->render && app->render->show_current ? 1 : 0,
            app->ui.btn_flow.toggled ? 1 : 0);
    /* Where each part is on the screen, through the same transform it is drawn with. The checks
       that drive the app used to click hardcoded pixels ("the resistor is at 300,300"), which
       held only until anything about placement moved - widening the fit-on-place margin by 40 px
       shifted every template and five shortcut checks reported "selected 0" at once. A script
       should ask the app where a part is, not remember where one used to be. */
    fseek(f, -1, SEEK_CUR);   /* re-open the closing brace */
    fprintf(f, ", \"parts\": [");
    int limit = c->num_components < 24 ? c->num_components : 24;
    for (int i = 0; i < limit; i++) {
        Component *k = c->components[i];
        int sx = 0, sy = 0;
        render_world_to_screen(app->render, k->x, k->y, &sx, &sy);
        fprintf(f, "%s{\"type\": %d, \"x\": %d, \"y\": %d", i ? ", " : "", (int)k->type, sx, sy);
        if (k->num_terminals) {
            float px, py;
            component_get_terminal_pos(k, 0, &px, &py);
            render_world_to_screen(app->render, px, py, &sx, &sy);
            fprintf(f, ", \"pin\": [%d, %d]", sx, sy);
        }
        if (k->type == COMP_SPST_SWITCH)
            fprintf(f, ", \"closed\": %d", k->props.switch_spst.closed ? 1 : 0);
        fprintf(f, "}");
    }
    fprintf(f, "], \"net_names\": [");
    for (int i = 0, n = 0; i < c->num_nodes; i++) {
        if (!c->nodes[i].name[0]) continue;
        fprintf(f, "%s\"", n++ ? ", " : "");
        for (const char *s = c->nodes[i].name; *s; s++) if (*s != '"' && *s != '\\' && (unsigned char)*s >= ' ') fputc(*s, f);
        fputc('"', f);
    }
    fprintf(f, "]");

    /* And where the toolbar buttons are, for the same reason and after the same lesson: two of
       these checks clicked "300,25" to mean Pause, which held until the button strip started 40 px
       further left and 300 landed on Step instead. The sim then never paused, the delete that
       needs a paused sim did nothing, and undo-gui reported that deleting was broken. A script
       should ask where a button is. */
    {
        struct { const char *name; Rect b; } tb[] = {
            { "run",   app->ui.btn_run.bounds },
            { "pause", app->ui.btn_pause.bounds },
            { "step",  app->ui.btn_step.bounds },
            { "reset", app->ui.btn_reset.bounds },
            { "clear", app->ui.btn_clear.bounds },
            { "flow",  app->ui.btn_flow.bounds },
            { "dt",    { app->ui.timestep_display_x, app->ui.btn_timestep_down.bounds.y, 60, app->ui.btn_timestep_down.bounds.h } },
        };
        fprintf(f, ", \"buttons\": {");
        for (int i = 0; i < (int)(sizeof tb / sizeof tb[0]); i++)
            fprintf(f, "%s\"%s\": [%d, %d]", i ? ", " : "", tb[i].name,
                    tb[i].b.x + tb[i].b.w / 2, tb[i].b.y + tb[i].b.h / 2);
        fprintf(f, "}, \"tolerance\": %.9g, \"longest_step\": %.9g, \"settings\": {", circuit_tolerance(c), c->longest_step);
        for (int i = 0, n = 0; i < app->ui.num_properties && i < UI_MAX_PROPERTY_ROWS; i++) {
            const int type = app->ui.properties[i].prop_type;
            const Rect *b = &app->ui.properties[i].bounds;
            const char *name = type == PROP_CIRCUIT_ACCURACY ? "accuracy" : type == PROP_CIRCUIT_TOLERANCE ? "tolerance" :
                               type == PROP_CIRCUIT_MAX_STEP ? "max_step" : NULL;
            if (name) fprintf(f, "%s\"%s\": [%d, %d]", n++ ? ", " : "", name, b->x + b->w / 2, b->y + b->h / 2);
        }
        fprintf(f, "}");
    }
    {
        ScopeCoordsBackup backup = {0};
        if (app->ui.scope_popped_out) backup = ui_setup_popup_scope_coords(&app->ui);
        UIState *u = &app->ui;
        Rect r = u->scope_rect;
        fprintf(f, ", \"scope\": {\"rect\": [%d,%d,%d,%d], \"selected\": %d, \"scale_all\": %s, "
                   "\"cursor_a\": %.9g, \"cursor_mode\": %d, \"pointer\": ",
                r.x, r.y, r.w, r.h, u->scope_selected_channel, u->scope_scale_all ? "true" : "false",
                u->cursor1_time, u->scope_cursor_type);
        ScopeReadout m;
        if (u->scope_pointer_inside && ui_scope_readout_at(u, u->scope_pointer_x, u->scope_pointer_y, &m))
            fprintf(f, "{\"channel\": %d, \"near_trace\": %s, \"has_sample\": %s, \"time\": %.12g, "
                       "\"pointer_volts\": %.12g, \"signal_volts\": %.12g, \"time_div\": %.12g, \"volt_div\": %.12g}",
                    m.channel, m.near_trace ? "true" : "false", m.has_sample ? "true" : "false",
                    m.time, m.pointer_volts, m.has_sample ? m.trace_volts : 0.0, m.time_div, m.volt_div);
        else fprintf(f, "null");
        fprintf(f, ", \"sim_time\": %.12g, \"time_step\": %.9g, \"unconverged_steps\": %lu, \"steady_locked\": %s, \"sim_steady\": %s",
                app->simulation->time, app->simulation->time_step, app->simulation->unconverged_steps,
                steady_is_locked(&app->steady) ? "true" : "false",
                app->ui.sim_steady ? "true" : "false");
        fprintf(f, ", \"adaptive\": %s, \"integration_steps\": %lu, \"step_retries\": %d, \"accuracy_limited_steps\": %lu",
                app->simulation->adaptive_enabled ? "true" : "false", app->simulation->integration_steps,
                app->simulation->total_step_rejections, app->simulation->accuracy_limited_steps);
        if (app->simulation->preview)
            fprintf(f, ", \"solver_samples\": %d, \"bridge_overlap_steps\": %d, \"edge_undersampled\": %s",
                    app->simulation->preview_steps, u->preview_summary.bridge_overlap_steps,
                    app->simulation->preview_coarse ? "true" : "false");
        fprintf(f, ", \"triggered\": %s, \"traces\": [", u->triggered ? "true" : "false");
        for (int ch = 0; ch < u->scope_num_channels; ch++) {
            int samples = 0, visible = 0;
            double lo = 0, hi = 0, hidden_lo = INFINITY, hidden_hi = -INFINITY;
            for (int i = 0; u->scope_view_valid && i < u->scope_capture_count; i++) {
                double t = u->scope_capture_times[i], end = u->scope_view_t0 + u->scope_view_span;
                const ProbeRange *between = &u->scope_capture_range[ch][i];
                if (between->low_at >= u->scope_view_t0 && between->low_at <= end) hidden_lo = fmin(hidden_lo, between->low);
                if (between->high_at >= u->scope_view_t0 && between->high_at <= end) hidden_hi = fmax(hidden_hi, between->high);
                if (t < u->scope_view_t0 || t > end) continue;
                double v = u->scope_capture_values[ch][i];
                double y = u->scope_ch_center[ch] -
                    (v + u->scope_channels[ch].offset + u->scope_ch_shift[ch]) * u->scope_ch_scale[ch];
                int top = u->scope_ch_top[ch];
                if (y >= top && y < top + u->scope_ch_height[ch]) visible++;
                if (!samples || v < lo) lo = v;
                if (!samples || v > hi) hi = v;
                samples++;
            }
            /* min and max are the trace as it is drawn, and the samples alone are reported next to it */
            const double sample_lo = lo, sample_hi = hi;
            if (samples) { lo = fmin(lo, hidden_lo); hi = fmax(hi, hidden_hi); }
            fprintf(f, "%s{\"samples\":%d,\"visible\":%d,\"min\":%.9g,\"max\":%.9g,\"pixels\":%.6g,\"sample_min\":%.9g,\"sample_max\":%.9g",
                    ch ? "," : "", samples, visible, lo, hi, (hi - lo) * u->scope_ch_scale[ch], sample_lo, sample_hi);
            if (app->simulation->preview)
                fprintf(f, ",\"step_min\":%.9g,\"step_max\":%.9g",
                        u->preview_summary.low[ch], u->preview_summary.high[ch]);
            fprintf(f, "}");
        }
        fprintf(f, "]");
        fprintf(f, ", \"stack_button\": [%d,%d], \"cursor_button\": [%d,%d]}",
                u->btn_scope_stack.bounds.x + u->btn_scope_stack.bounds.w / 2,
                u->btn_scope_stack.bounds.y + u->btn_scope_stack.bounds.h / 2,
                u->btn_scope_cursor.bounds.x + u->btn_scope_cursor.bounds.w / 2,
                u->btn_scope_cursor.bounds.y + u->btn_scope_cursor.bounds.h / 2);
        if (u->scope_popped_out) ui_restore_popup_scope_coords(u, &backup);
    }
    fprintf(f, "}");
    fclose(f);
}

void app_new_circuit(App *app) {
    app_reset_simulation(app);
    /* recorded whole, so a mis-clicked New is one Ctrl+Z away from the circuit that was there */
    circuit_push_snapshot_undo(app->circuit);
    circuit_clear_after_snapshot(app->circuit);
    app->has_file = false;
    app->current_file[0] = '\0';
    forget_circuit(app);
    ui_set_status(&app->ui, "New circuit created");
}

void app_save_circuit(App *app) {
    if (!app->has_file) {
        app_save_circuit_as(app);
        return;
    }

    // Always use JSON format for easier parsing
    if (file_export_json(app->circuit, app->current_file)) {
        app->circuit->modified = false;
        ui_set_status(&app->ui, "Circuit saved");
        printf("Circuit saved to: %s\n", app->current_file);
    } else {
        ui_set_status(&app->ui, file_get_error());
    }
}

void app_save_circuit_as(App *app) {
    // In a real app, this would show a file dialog
    // For now, use debug_circuit.json for automated testing
    const char *filename = "debug_circuit.json";

    if (file_export_json(app->circuit, filename)) {
        strncpy(app->current_file, filename, sizeof(app->current_file) - 1);
        app->has_file = true;
        app->circuit->modified = false;
        ui_set_status(&app->ui, "Circuit saved");
        printf("Circuit saved to: %s\n", filename);
    } else {
        ui_set_status(&app->ui, file_get_error());
    }
}

// Show the same finite experiment as --netlist-trace. Leave it paused so
// single events survive until the student is ready to inspect or edit them.
static void show_capture(App *app, NetlistPreview preview, const char *import_warning) {
    Simulation *sim = app->simulation;
    UIState *ui = &app->ui;
    double span = preview.span;
    int steps = preview.steps;
    if (span < steps * MIN_TIME_STEP) steps = 400 * (int)floor(span / (400 * MIN_TIME_STEP));
    if (steps < 400 || span > steps * MAX_TIME_STEP) {
        ui_set_status(ui, "Scope span outside supported preview range");
        return;
    }
    ui_scope_reset_for_template(ui);
    ui_update_scope_channels(ui, app->circuit);
    app_run_simulation(app);
    if (sim->state != SIM_RUNNING) return;
    ui->trigger_mode = TRIG_AUTO;
    ui->scope_time_div = span / 10;
    ui->scope_auto_vdiv_pending = false;
    ui->scope_stacked = ui->scope_num_channels > 1;
    ui->scope_stack_fit = ui->scope_stacked;
    simulation_set_time_step(sim, span / steps);
    simulation_set_history_span(sim, span * 2);
    sim->retune_done = 2;
    BjtPowerWindow power = {0};
    NetlistBridges bridges;
    netlist_find_bridges(app->circuit, &bridges);
    int probes = app->circuit->num_probes;
    double *record = calloc((size_t)(probes + 1) * steps, sizeof *record);
    ProbeRange *ranges = calloc((size_t)MAX(probes, 1) * steps, sizeof *ranges);
    if (!record || !ranges) {
        free(record);
        free(ranges);
        simulation_pause(sim);
        ui_set_status(ui, "Not enough memory for this capture. Reduce steps.");
        return;
    }
    for (int i = 0; i < steps; i++) {
        if (!simulation_advance_sample(sim, (i + 1) * sim->time_step, &power)) {
            free(record);
            free(ranges);
            simulation_pause(sim);
            ui_set_status(ui, simulation_get_error(sim));
            return;
        }
        netlist_sample_bridges(&bridges);
        record[i] = sim->time;
        for (int p = 0; p < probes; p++) {
            record[(p + 1) * steps + i] = app->circuit->probes[p].voltage;
            ranges[p * steps + i] = sim->sample_range[p];
        }
    }
    simulation_pause(sim);
    sim->preview = record;
    sim->preview_range = ranges;
    sim->preview_steps = steps;
    sim->preview_probes = probes;
    simulation_update_flow_display(sim);
    app->synced_time_div = ui->scope_time_div;
    for (int ch = 0; ch < ui->scope_num_channels; ch++) {
        double *t = record, *v = simulation_preview_channel(sim, ui->scope_channels[ch].probe_idx);
        int n = steps;
        if (!v) continue;
        int p = ui->scope_channels[ch].probe_idx;
        const ProbeRange *between = simulation_preview_range(sim, p), all = probe_range_to_fit(v, between, n);
        const double lo = all.low, hi = all.high;
        ui->preview_summary.low[ch] = sim->probe_min[p];
        ui->preview_summary.high[ch] = sim->probe_max[p];
        double peak = fmax(fabs(lo), fabs(hi));
        double scale = peak / 3;
        if (hi - lo > 1e-8) {
            double mean = ui_scope_dc_level(v, between, n);
            if (!ui->scope_stacked) ui->scope_channels[ch].offset = -mean;
            scale = fmax(hi-mean, mean-lo) / 3;
        }
        double decade = pow(10, floor(log10(fmax(scale, 1e-6))));
        double vd = decade * (scale <= decade ? 1 : scale <= 2*decade ? 2 : scale <= 5*decade ? 5 : 10);
        if (ui->scope_stacked) ui->scope_channels[ch].volt_div = vd;
        else ui->scope_volt_div = vd;
        analysis_measure_waveform(&app->analysis.measurements[ch], t, v, n);
        analysis_measure_peaks(&app->analysis.measurements[ch], between, n);
    }
    char warning[BJT_WARNING_SIZE], edge[120], status[256];
    bool coarse = netlist_edge_warning(app->circuit, span / steps, edge, sizeof edge);
    sim->preview_coarse = ui->preview_summary.coarse = coarse;
    ui->preview_summary.unconverged_steps = sim->unconverged_steps;
    ui->preview_summary.accuracy_limited_steps = sim->accuracy_limited_steps;
    snprintf(ui->preview_summary.note, sizeof ui->preview_summary.note, "%s",
             import_warning ? import_warning : "");
    ui->preview_summary.overload[0] = 0;
    ui->preview_summary.dissipation[0] = 0;
    simulation_bjt_unrated(app->circuit, &power, ui->preview_summary.dissipation,
                           sizeof ui->preview_summary.dissipation);
    ui->preview_summary.bridge_overlap_steps = netlist_bridge_overlap(
        &bridges, ui->preview_summary.bridge, sizeof ui->preview_summary.bridge);
    if (ui->preview_summary.bridge_overlap_steps) printf("%s\n", ui->preview_summary.bridge);
    if (coarse) printf("%s\n", edge);
    if (simulation_bjt_mean_overload(app->circuit, &power, warning, sizeof warning)) {
        snprintf(ui->preview_summary.overload, sizeof ui->preview_summary.overload, "%s", warning);
        ui_set_status(ui, warning);
    } else if (coarse) {
        snprintf(status, sizeof status, "%s%s%s", import_warning ? import_warning : "",
                 import_warning ? " | " : "", edge);
        ui_set_status(ui, status);
    } else {
        ui_set_status(ui, import_warning ? import_warning : "Paused. Run to resume, Reset to restart.");
    }
}

void app_show_netlist(App *app, NetlistPreview preview, char *said, const char *drive) {
    app_zoom_to_fit(app);
    app->ui.show_study = app->circuit->study != NULL;       /* what the file asks for */
    ui_set_status(&app->ui, drive[0] ? drive : said);
    if (!(preview.span > 0) || strstr(said, "skipped") || strstr(said, "flattened")) return;
    const char *warning = strstr(said, ", check ");
    // The expansion count is useful in the import log, not a fault.
    if (warning) {
        char *tail = strrchr(said, ',');
        if (tail && tail > warning && strstr(tail, " functional model(s)")) *tail = 0;
    }
    char combined[340];
    snprintf(combined, sizeof combined, "%s%s%s", warning ? warning + 2 : "",
             warning && drive[0] ? " | " : "", drive);
    show_capture(app, preview, combined[0] ? combined : NULL);
}

static bool is_netlist(const char *path) {
    static const char *ending[] = {".cir", ".sp", ".spi", ".net"};
    const char *dot = strrchr(path, '.');
    for (size_t k = 0; dot && k < sizeof ending / sizeof *ending; k++) if (!_stricmp(dot, ending[k])) return true;
    return false;
}

static bool is_model(const char *path) {
    const char *dot = strrchr(path, '.');
    return dot && (!_stricmp(dot, ".va") || !_stricmp(dot, ".vams"));
}

/* Put one part on the sheet for each module of a Verilog-A file, next to what is there already. */
static bool open_model(App *app, const char *path) {
    char why[256];
    VaId source = va_keep_file(path, why, sizeof why);
    int first = app->circuit->num_components, n = 0;
    const VaModule *m;
    float x = 0, y = 0;
    for (int i = 0; i < first; i++) {
        const Component *c = app->circuit->components[i];
        x = i ? fmaxf(x, c->x + 240) : c->x + 240;
        y = i ? fminf(y, c->y) : c->y;
    }
    for (; source && (m = va_kept_at(source, n)) != NULL; n++) {
        Component *part = component_create(COMP_VA, floorf(x / 20) * 20 + 160.0f * n, floorf(y / 20) * 20);
        if (!part) break;
        va_become(part, source, m, va_ports(m));
        if (circuit_add_component(app->circuit, part) < 0) { component_free(part); break; }
        circuit_push_undo(app->circuit, UNDO_ADD_COMPONENT, part->id, NULL, 0, 0);
    }
    if (!source || !n) {
        ui_set_status(&app->ui, source ? "There is no module in this file" : why);
        return false;
    }
    app->circuit->modified = app->circuit->topology_dirty = true;
    app_reset_simulation(app);
    fit_components(app, 0);
    snprintf(why, sizeof why, "Placed %s%s. Its settings are in the panel", va_name(va_kept_at(source, 0)), n > 1 ? " and more" : "");
    ui_set_status(&app->ui, why);
    return true;
}

static bool open_netlist(App *app, const char *path) {
    /* Built off the sheet first, so a file with no circuit in it costs nothing. */
    char said[200] = "";
    NetlistPreview preview;
    double was = g_environment.temperature;
    Circuit *trial = circuit_create();
    int parts = trial ? netlist_build_preview(trial, path, said, sizeof said, NULL, true) : 0;
    if (trial) circuit_free(trial);
    if (parts <= 0) {
        g_environment.temperature = was;
        char why[256];
        snprintf(why, sizeof why, "No circuit to open: %s. If it holds models, import it with SPICE.", said[0] ? said : path);
        ui_set_status(&app->ui, why);
        return false;
    }
    app_new_circuit(app);
    if (netlist_build_preview(app->circuit, path, said, sizeof said, &preview, true) <= 0) return false;
    if (!app->circuit->num_probes) preview.span = 0;        /* a capture would show nothing, and can take minutes */
    app_show_netlist(app, preview, said, "");
    return true;
}

bool app_open_file(App *app, const char *path) {
    if (is_netlist(path)) return open_netlist(app, path);
    if (is_model(path)) return open_model(app, path);
    FILE *f = fopen(path, "rb");
    if (!f) {
        char why[256];
        snprintf(why, sizeof why, "Could not open %s", path);
        ui_set_status(&app->ui, why);
        return false;
    }
    fclose(f);
    app_reset_simulation(app);
    bool kept = circuit_push_snapshot_undo(app->circuit);
    if (kept) circuit_clear_after_snapshot(app->circuit);
    /* Before the load, not after: file_import_json clears the circuit and frees every part, and
       the selection points into it. */
    forget_circuit(app);
    app->circuit->undo_preserving = kept;
    bool ok = file_import_json(app->circuit, path);
    app->circuit->undo_preserving = false;
    if (ok) {
        snprintf(app->current_file, sizeof app->current_file, "%s", path);
        app->has_file = true;
        app_reset_simulation(app);
        /* Frame it. A template fits itself as it is placed, and a file did not: a circuit drawn
           on a big canvas, or saved from a window a different size to this one, opened somewhere
           off the edge of the view and looked like nothing had loaded at all. */
        app_zoom_to_fit(app);
        ui_set_status(&app->ui, "Circuit loaded");
    } else {
        ui_set_status(&app->ui, file_get_error());
        if (kept) circuit_undo(app->circuit);
    }
    return ok;
}

void app_load_circuit(App *app) {
    char picked[512];
    bool asked = app_pick_file(picked, sizeof picked, "Open circuit",
                               "Circuits, SPICE netlists, Verilog-A (*.json;*.ckt;*.cir;*.sp;*.spi;*.net;*.va)\0"
                               "*.json;*.ckt;*.cir;*.sp;*.spi;*.net;*.va\0All files (*.*)\0*.*\0");
#ifdef _WIN32
    if (!asked) { ui_set_status(&app->ui, "Nothing opened"); return; }
#endif
    app_open_file(app, asked ? picked : "circuit.json");
}

void app_run_simulation(App *app) {
    // If paused and the structure is unchanged, just resume - a new component value does not
    // need the run restarted from zero
    if (app->simulation->state == SIM_PAUSED && app->simulation->solution &&
        !app->simulation->has_error && !app->circuit->topology_dirty) {
        simulation_start(app->simulation);
        ui_set_status(&app->ui, "Simulation resumed");
        return;
    }

    // Structure changed or stopped - need full re-evaluation
    app_reset_simulation(app);
    app->synced_time_div = 0;
    app->circuit->topology_dirty = false;   // `modified` stays: it means unsaved, and it is

    // Auto-adjust timestep based on highest frequency signal in circuit
    simulation_auto_time_step(app->simulation);

    // Run DC analysis first
    if (!simulation_dc_analysis(app->simulation)) {
        ui_set_status(&app->ui, simulation_get_error(app->simulation));
        return;
    }

    simulation_start(app->simulation);
    char warning[BJT_WARNING_SIZE];
    ui_set_status(&app->ui, simulation_bjt_overload(app->circuit, warning, sizeof warning)
                            ? warning : "Simulation running");
}

void app_pause_simulation(App *app) {
    simulation_pause(app->simulation);
    ui_set_status(&app->ui, "Simulation paused");
}

void app_step_simulation(App *app) {
    if (app->freq_sweep_thread_running) return;
    Simulation *sim = app->simulation;
    // Rebuild the node map after editing a paused circuit. A step must never
    // run against a solution with the old connections or matrix dimensions.
    if (!sim->solution || app->circuit->topology_dirty || sim->has_error) {
        steady_reset(&app->steady);
        app_run_simulation(app);
        if (sim->state != SIM_RUNNING) return;
        app_sync_time_step_to_scope(app);
    } else if (steady_is_locked(&app->steady)) {
        steady_wake(&app->steady, app->circuit, sim, false);
    }
    simulation_pause(sim);
    if (simulation_step(sim)) {
        simulation_update_flow_display(sim);
        update_scope_analysis(app);
        ui_set_status(&app->ui, "Step completed");
    } else {
        ui_set_status(&app->ui, simulation_get_error(sim));
    }
}

void app_reset_simulation(App *app) {
    bode_make_way(app);
    steady_reset(&app->steady);
    simulation_reset(app->simulation);
    clear_scope_record(app);
    ui_set_status(&app->ui, "Simulation reset");
}

void app_on_component_selected(App *app, Component *comp) {
    app->ui.editing_component = comp;
    // Properties panel will be updated in ui_render_properties
}

void app_on_component_deselected(App *app) {
    app->ui.editing_component = NULL;
}

void app_on_property_changed(App *app, Component *comp) {
    // Note: We do NOT call circuit_update_component_nodes here because
    // changing a property value doesn't change the component's position.
    // Calling it would move shared junction nodes (created by circuit templates)
    // to wrong positions and break wire connections.
    app->circuit->modified = true;

    // Re-adjust time step if a frequency-related component was changed
    if (comp->type == COMP_AC_VOLTAGE || comp->type == COMP_SQUARE_WAVE ||
        comp->type == COMP_TRIANGLE_WAVE || comp->type == COMP_SAWTOOTH_WAVE) {
        simulation_auto_time_step(app->simulation);
    }
}
