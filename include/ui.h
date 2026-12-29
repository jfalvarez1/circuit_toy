/**
 * Circuit Playground - UI System
 */

#ifndef UI_H
#define UI_H

#include <SDL.h>
#include "types.h"

/* What a screenshot is of. Set by the toolbar's region button, read by F12 and by app_save_shot,
   and settable from the command line with --shot-region so the audits can look at each shape. */
typedef enum {
    SHOT_CANVAS = 0,     /* the drawing on its own - the default, and what you paste in a report */
    SHOT_CANVAS_SCOPE,   /* the drawing with the scope under it: what it is, and what it did */
    SHOT_WINDOW,         /* the whole program, for a bug report or a tutorial */
    SHOT_REGION_COUNT
} ShotRegion;

#define PALETTE_TOP_H 54        // tab strip (30) + filter box (24) above the scrolling palette
#define PAL_HEADER_H 21         // a palette section header row: drawn, laid out and hit-tested from here
#include "circuit.h"
#include "circuits.h"   /* TG_COUNT: the palette groups are sized from the template enum */
#include "simulation.h"
#include "render.h"

// ============================================
// SYNTHWAVE COLOR THEME
// ============================================
/* Each SYNTH_ colour is three bare numbers, made to be spliced into an argument list - which means
   one can never be an operand of ?:. `c ? SYNTH_PINK : SYNTH_TEXT` parses as
   `(c ? (0xff, 0x29, 0x75) : 0xff), 0xff, 0xff`: with c true, red is pink's BLUE and green and
   blue are still the text colour's. Only the false branch draws what was written, and twelve
   widgets drew their highlighted state wrong like that. Choose between two with if/else;
   tools/style_wiring.py refuses the pattern. */

// Background colors
#define SYNTH_BG_DARK       0x0d, 0x02, 0x21  // Deep purple-black
#define SYNTH_BG_MID        0x1a, 0x0a, 0x2e  // Dark purple
#define SYNTH_BG_LIGHT      0x2d, 0x13, 0x4a  // Purple
#define SYNTH_ON            0x4a, 0x22, 0x70  // A button or tab that is on

// Accent colors
#define SYNTH_PINK          0xff, 0x29, 0x75  // Hot pink
#define SYNTH_PINK_DIM      0xc0, 0x20, 0x58  // Dimmed pink
#define SYNTH_CYAN          0x00, 0xff, 0xff  // Neon cyan
#define SYNTH_CYAN_DIM      0x00, 0xb0, 0xb0  // Dimmed cyan
#define SYNTH_PURPLE        0xbd, 0x00, 0xff  // Bright purple
#define SYNTH_PURPLE_DIM    0x8a, 0x00, 0xb8  // Dimmed purple
#define SYNTH_YELLOW        0xff, 0xf0, 0x00  // Neon yellow
#define SYNTH_ORANGE        0xff, 0x61, 0x00  // Neon orange
#define SYNTH_ORANGE_DIM    0xc0, 0x48, 0x00  // Dimmed orange
#define SYNTH_GREEN         0x00, 0xff, 0x9f  // Neon green

// Text colors
#define SYNTH_TEXT          0xff, 0xff, 0xff  // White
#define SYNTH_TEXT_DIM      0xc0, 0xb0, 0xd0  // Light purple-gray
#define SYNTH_TEXT_DARK     0x80, 0x70, 0x90  // Dark purple-gray

// Border colors
#define SYNTH_BORDER        0x4a, 0x1a, 0x6a  // Purple border
#define SYNTH_BORDER_LIGHT  0x7a, 0x2a, 0x9a  // Light purple border

// Button state
#define UI_MAX_PROPERTY_ROWS 24

typedef struct {
    Rect bounds;
    const char *label;
    const char *tooltip;
    bool hovered;
    bool pressed;
    bool enabled;
    bool toggled;
} Button;

// Palette category IDs
typedef enum {
    PCAT_TOOLS = 0,
    PCAT_SOURCES,
    PCAT_WAVEFORMS,
    PCAT_PASSIVES,
    PCAT_DIODES,
    PCAT_BJT,
    PCAT_FET,
    PCAT_THYRISTORS,
    PCAT_OPAMPS,
    PCAT_CONTROLLED,
    PCAT_SWITCHES,
    PCAT_TRANSFORMERS,
    PCAT_LOGIC,
    PCAT_DIGITAL,
    PCAT_MIXED,
    PCAT_REGULATORS,
    PCAT_DISPLAY,
    PCAT_WIRELESS,      // Antenna pair: a signal published on a channel and picked up off it
    PCAT_MEASUREMENT,
    PCAT_SUBPARTS,      // Pin markers, IC blocks, buses, lamp
    PCAT_CIRCUITS,
    PCAT_SUBCIRCUITS,   // User-defined subcircuits (Ctrl+G)
    PCAT_COUNT
} PaletteCategoryID;

typedef enum { LTAB_PARTS = 0, LTAB_CIRCUITS = 1, LTAB_COUNT } LeftTab;

// Palette category (collapsible)
typedef struct {
    const char *name;
    bool collapsed;
    int header_y;       // Y position of header (for click detection)
} PaletteCategory;

// Palette item
typedef struct {
    Rect bounds;
    ComponentType comp_type;
    ToolType tool_type;
    bool is_tool;
    const char *label;
    bool hovered;
    bool selected;
    PaletteCategoryID category;  // Which category this item belongs to
} PaletteItem;

// Circuit template palette item
typedef struct {
    Rect bounds;
    int circuit_type;  // CircuitTemplateType
    const char *label;
    bool hovered;
    bool selected;
    int group;         // TemplateGroup (palette sub-header)
} CircuitPaletteItem;

// User subcircuit palette item
typedef struct {
    Rect bounds;
    int def_id;         // ID in g_subcircuit_library
    char label[32];     // Subcircuit name
    int num_pins;       // Number of pins
    bool hovered;
    bool selected;
} SubcircuitPaletteItem;

// Property field
typedef struct {
    Rect bounds;
    char label[32];
    char value[64];
    char unit[8];
    bool editing;
    int cursor_pos;
    int prop_type;  // PropertyType enum value (PROP_VALUE, PROP_FREQUENCY, etc.)
} PropertyField;

/* Pop-out bench-scope front panel: the knobs down the right-hand side. Each one drives a
   value that already exists - the panel is a different way to reach the same controls, not a
   second set of state. */
typedef enum {
    KNOB_VOLTS = 0,   // volts/div, detented through the 1-2-5 sequence
    KNOB_TIME,        // time/div, same
    KNOB_POSITION,    // vertical position of the selected channel (volts)
    KNOB_TRIGGER,     // trigger level (volts)
    KNOB_INTENSITY,   // screen brightness
    KNOB_CHANNEL,     // which input the vertical section is driving
    KNOB_COUNT
} ScopeKnobKind;

typedef struct {
    Rect bounds;         // the knob's cell, including its label
    int cx, cy, r;       // the knob body
    double detent;       // accumulated drag since the last detent step
} ScopeKnob;

// Oscilloscope channel
typedef struct {
    bool enabled;
    Color color;
    int probe_idx;
    double offset;      // vertical offset in volts
    double volt_div;    // this channel's own volts/div; 0 = follow the main VOLTS/DIV knob
    char name[8];       // the probe's label - "CH3", or whatever the user typed instead
} ScopeChannel;

/* A pointer reading uses the frame that was actually drawn, including each band's
   scale and AC/Fit shift. Voltages remain the original signal's DC-referenced volts. */
typedef struct {
    int channel, trace_y, band_top, band_height;
    bool has_sample, near_trace, trace_visible;
    double time, time_from_left, pointer_volts, trace_volts;
    double time_div, volt_div;
} ScopeReadout;

// Predefined probe colors for oscilloscope channels
static const Color PROBE_COLORS[MAX_PROBES] = {
    {0xff, 0xff, 0x00, 0xff},  // Yellow (CH1)
    {0x00, 0xff, 0xff, 0xff},  // Cyan (CH2)
    {0xff, 0x00, 0xff, 0xff},  // Magenta (CH3)
    {0x00, 0xff, 0x00, 0xff},  // Green (CH4)
    {0xff, 0x80, 0x00, 0xff},  // Orange (CH5)
    {0x80, 0x80, 0xff, 0xff},  // Light Blue (CH6)
    {0xff, 0x80, 0x80, 0xff},  // Pink (CH7)
    {0x80, 0xff, 0x80, 0xff},  // Light Green (CH8)
};

// Where things are in the window with the response over frequency. Drawing sets it, clicks go by it
typedef struct {
    Rect gain, phase;               // The plots, without their labels
    Rect output[MAX_PROBES];        // A probe each
    int outputs;
} BodeLayout;

// The same for the window with the runs of a netlist
#define STUDY_HEADS 32
typedef struct {
    Rect plot, table;
    Rect output[MAX_PROBES], head[STUDY_HEADS];
    int head_of[STUDY_HEADS];       // The result a head of a column stands for, -1 for none
    int outputs, heads, rows, lines;
    int most_top, most_left;        // How far the table can be scrolled
} StudyLayout;

// What of a window is held by the mouse, and where the window was then
typedef struct { int grip, x, y; Rect from; } PanelHold;

// UI state
typedef struct {
    // Current window dimensions (updated on resize)
    int window_width;
    int window_height;

    // Toolbar buttons
    Button btn_run;
    Button btn_pause;
    Button btn_step;
    Button btn_reset;
    Button btn_clear;
    Button btn_save;
    Button btn_load;
    Button btn_export_svg;
    Button btn_screenshot;
    /* the probe the properties panel is naming, refreshed from the input state each frame */
    bool update_countdown_active;    // an auto-update is counting down; Esc cancels it
    Probe *selected_probe;
    const Node *selected_net;   // the node whose net name the panel shows, or NULL
    int selected_net_places;    // how many nodes wear that name
    Button btn_zoom_out;             // canvas zoom, for pointers with no wheel
    Button btn_zoom_in;
    Button btn_zoom_fit;
    Button btn_import_spice;         // vendor models, from the toolbar rather than the command line
    Button btn_convert;              // a SPICE file rewritten for another simulator
    Button btn_paste_netlist;        // a written-down circuit, straight off the clipboard
    Button btn_flow;                 // show/hide current flow animation on wires and parts
    Button btn_style;                // synthwave <-> schematic, for the canvas
    Button btn_shot_region;          // what F12 captures: canvas / canvas + scope / window

    /* What a screenshot is OF. See ShotRegion in app.h.
     *
     * The default is the canvas, because that is what a screenshot of a circuit is for: the
     * drawing, not the program that drew it. The toolbar, the palette and the properties panel
     * are furniture, and nobody pasting a filter into a report wants a picture of them. The
     * scope is the one part of the program that is genuinely part of the answer - what the
     * circuit DID, next to what it is - so it gets its own setting rather than being bundled
     * into "the whole window" or lost with it. */
    int shot_region;

    // Speed slider
    Rect speed_slider;
    float speed_value;
    bool dragging_speed;

    // Time step controls
    Button btn_timestep_up;
    Button btn_timestep_down;
    Button btn_timestep_auto;
    int timestep_display_x;     // X position for time step display
    int speed_label_w;          // width reserved for the "Speed:" label, 0 when it is dropped
    double display_time_step;   // Current time step for display (updated from simulation)
    double tolerance, longest_step;     // Of the circuit, for Properties
    double steps_per_sample;    // What the solver took lately, 0 while unknown; and where that count began
    double steps_from_time;
    unsigned long steps_from;
    int steps_frames;

    // Component palette
    PaletteItem palette_items[128];  // Increased for many new components
    int num_palette_items;
    int selected_palette_idx;

    // Palette categories (collapsible)
    PaletteCategory categories[PCAT_COUNT];

    // Palette scrolling
    int palette_scroll_offset;      // Current scroll offset (pixels from top)
    int left_tab;                   // LTAB_PARTS or LTAB_CIRCUITS
    int palette_scroll_per_tab[2];  // remembered scroll of the inactive tab
    char palette_filter[32];        // type-to-filter text (empty = show everything)
    bool palette_filter_active;     // filter box has keyboard focus
    int palette_content_height;     // Total height of palette content
    int palette_visible_height;     // Visible height of palette area
    bool palette_scrolling;         // Currently dragging scrollbar
    int palette_scroll_drag_start_y;     // Mouse Y when drag started
    int palette_scroll_drag_start_offset; // Scroll offset when drag started

    // Circuit template palette
    CircuitPaletteItem circuit_items[256];  // generated from circuits.c; must be >= CIRCUIT_TYPE_COUNT
    int num_circuit_items;
    bool circuit_group_collapsed[TG_COUNT]; // per TemplateGroup - sized from the enum so adding a
    int circuit_group_header_y[TG_COUNT];   // group cannot quietly run off the end of these
    int selected_circuit_type;  // Currently selected circuit template (-1 = none)
    bool placing_circuit;       // True when placing a circuit template

    // User subcircuit palette (from g_subcircuit_library)
    SubcircuitPaletteItem subcircuit_items[MAX_SUBCIRCUIT_DEFS];
    int num_subcircuit_items;
    int selected_subcircuit_def_id;  // Selected subcircuit definition ID (-1 = none)
    bool placing_subcircuit;         // True when placing a user subcircuit

    // Properties panel
    /* 24, not 16. The panel emits a row at a time and never checked the count: an AC source with
       both its sweeps switched on emits 17 rows, and in Step mode 20, so row 16 landed exactly on
       num_properties and editing_component, which follow the array. Two ordinary clicks reach that
       state. See ui_prop_slot() for the guard that now makes the write itself safe - this size is
       what makes the guard almost never fire. */
    PropertyField properties[UI_MAX_PROPERTY_ROWS];
    int num_properties;
    Component *editing_component;

    // Oscilloscope settings
    Rect scope_rect;
    ScopeChannel scope_channels[MAX_PROBES];
    int scope_num_channels;         // Number of active channels (from probes)
    double scope_time_div;          // Time per division (seconds)
    double scope_volt_div;          // Volts per division
    int scope_selected_channel;     // Currently selected channel for adjustment
    bool scope_paused;              // Freeze oscilloscope display

    // Scope resizing
    bool scope_resizing;            // Currently resizing scope panel
    int scope_resize_edge;          // Which edge is being dragged (0=top, 1=left)

    // Scope controls scrolling (for buttons/measurements when window is small)
    int scope_controls_scroll;          // Current scroll offset
    int scope_controls_content_height;  // Total height of scope controls content
    int scope_controls_visible_height;  // Visible height of scope controls area
    bool scope_controls_scrolling;      // Currently dragging scrollbar

    // Properties panel resizing and scrolling
    int properties_width;           // Current width of properties panel
    bool props_resizing;            // Currently resizing properties panel
    int properties_content_height;  // Height of properties content (for dynamic sizing)
    bool properties_collapsed;      // header-only properties panel (gives the room to the scope)
    // Hover tooltip (drawn last, after a short delay)
    char hover_text[256];
    int hover_x, hover_y;
    unsigned int hover_since;
    int properties_scroll_offset;   // Current scroll offset for properties panel
    int properties_visible_height;  // Visible height of properties area
    bool properties_scrolling;      // Currently dragging properties scrollbar

    // Oscilloscope control buttons
    Button btn_scope_volt_up;
    Button btn_scope_volt_down;
    /* Which channel V+ / V- and the wheel act on. ALL moves the shared scale and drops every
       per-channel override; a channel chip gives that one channel its own volts/div, which is
       the only way to put a 5 V rail and a 50 mV ripple on the same screen. */
    Button btn_scope_ch_all;
    Button btn_scope_ch[MAX_PROBES];
    bool scope_scale_all;
    Button btn_scope_time_up;
    Button btn_scope_time_down;
    Button btn_scope_trig_mode;      // Cycle through trigger modes
    Button btn_scope_trig_edge;      // Toggle trigger edge
    Button btn_scope_trig_ch;        // Cycle through trigger channel
    Button btn_scope_trig_up;        // Increase trigger level
    Button btn_scope_trig_down;      // Decrease trigger level
    Button btn_scope_mode;           // Toggle Y-T / X-Y mode
    Button btn_scope_screenshot;     // Capture scope display
    Button btn_scope_cursor;         // Toggle measurement cursors
    Button btn_scope_fft;            // Toggle FFT view
    Button btn_scope_stack;          // Toggle stacked (one band per channel) / overlay view
    Button btn_scope_ac;             // AC coupling toggle
    Button btn_scope_fit;            // Per-band fit toggle (stacked view)
    Button btn_scope_track;          // Toggle time/div tracking of a sweeping source
    Button btn_scope_autoset;        // Auto-configure scope settings
    Button btn_scope_popup;          // Pop out oscilloscope to separate window
    Button btn_update;               // toolbar "Update" (shown only when a newer release exists)
    Button btn_scope_tab[3];         // Display / Trigger / Analysis tab strip under the primary row
    int scope_ctl_tab;               // active tab (0 Display, 1 Trigger, 2 Analysis)
    int scope_buttons_bottom;        // screen y just below the last button row (info rows start here)
    int scope_default_h;             // scope height when the user has not resized it (shrinks on small windows)

    // Pop-out bench-scope front panel
    Rect scope_input_rows[MAX_PROBES];   /* the INPUTS list on the pop-out panel; click a row to drive it */
    ScopeKnob scope_knobs[KNOB_COUNT];
    int scope_knob_active;               // index of the knob being dragged, -1 when none
    int scope_knob_hover;                // index under the pointer, -1 when none
    int scope_knob_last_x;               // last pointer x while dragging (right turns it up)
    int scope_knob_last_y;               // last pointer y while dragging
    /* The pop-out's controls as sliders instead of knobs. A knob is what the instrument has, but
       a slider says which way it goes without having to be turned, and it is a straight
       left-right drag. The same values, the same drag maths - only the drawing differs. */
    bool scope_sliders;
    Rect scope_style_btn;                /* the KNOBS / SLIDERS toggle on the pop-out panel */
    bool scope_panel_active;             // the pop-out panel layout is in effect

    // Pop-out oscilloscope window
    SDL_Window *scope_popup_window;      // Separate window for oscilloscope
    SDL_Renderer *scope_popup_renderer;  // Renderer for popup window
    Uint32 scope_popup_window_id;        // Window ID for event handling
    bool scope_popped_out;               // Whether scope is popped out

    // Cursor state
    bool scope_cursor_mode;          // Cursor mode active
    int scope_cursor_drag;           // Which cursor is being dragged (0=none, 1=time1, 2=time2, 3=volt1, 4=volt2, 5=trigger)
    double cursor1_time;             // Cursor 1 time position (0-1 normalized)
    double cursor2_time;             // Cursor 2 time position (0-1 normalized)
    double cursor1_volt;             // Cursor 1 voltage position (0-1 normalized, 0.5 = center)
    double cursor2_volt;             // Cursor 2 voltage position (0-1 normalized, 0.5 = center)
    int scope_cursor_type;           // 0 = off, 1 = waveform cursors (track the source trace), 2 = screen cursors (H + V bars)
    int scope_cursor_active;         // Last moved cursor: 1 = a, 2 = b (keyboard nudges apply to it)
    bool scope_cursor_linked;        // Linked (track) mode: moving a moves b with it, keeping the delta
    int cursor_a_channel;            // Source channel for cursor a (-1 = trigger channel)
    int cursor_b_channel;            // Source channel for cursor b (-1 = same as a)
    double scope_view_t0;            // Simulation time at the left edge of the last drawn Y-T window
    double scope_view_span;          // Seconds spanned by the last drawn Y-T window
    bool scope_view_valid;           // Last render produced a measurable Y-T trace
    Rect scope_view_rect;            // Geometry belonging to those recorded transforms
    bool scope_pointer_inside;
    int scope_pointer_x, scope_pointer_y;
    int scope_ch_top[MAX_PROBES], scope_ch_height[MAX_PROBES];

    // FFT display state
    bool scope_fft_mode;             // FFT display active
    bool scope_stacked;              // Stacked view: each channel in its own horizontal band
    bool scope_ac_coupling;          // AC: every trace drawn minus its own mean (shared V/div)
    bool scope_stack_fit;            // Fit (stacked only): each band auto-scaled to its own signal, centred on its mean
    double scope_ch_shift[MAX_PROBES];   // per-channel vertical shift used for the last draw (AC / Fit)
    double scope_ch_scale[MAX_PROBES];   // per-channel px/V used for the last draw
    int    scope_ch_center[MAX_PROBES];  // y of each channel's band centre, for turning a drag back into volts
    double scope_band_vdiv[MAX_PROBES];  // per-band V/div when Fit is on
    bool scope_track_sweep;          // Auto time/div: ~3 cycles of the sweeping source per screen
    bool scope_auto_vdiv_pending;    // One-shot: pick V/div from the measured probe range once data exists
    bool scope_burst;                // Hold the first discharge through the quiet recharge interval
    double sim_realtime_ratio;       // Achieved fraction of real time last frame (shown next to speed)
    int scope_extra_w;               // Extra scope width extending left over the canvas (user resize)
    bool scope_user_sized;           // User dragged the scope edges: layout keeps the custom size

    // Trigger settings
    TriggerMode trigger_mode;        // Auto, Normal, Single
    TriggerEdge trigger_edge;        // Rising, Falling, Both
    int trigger_channel;             // Channel used for trigger (0-based)
    double trigger_level;            // Trigger voltage level
    bool trigger_armed;              // Single-shot mode armed
    bool triggered;                  // Has triggered (for single-shot)
    double trigger_holdoff;          // Time to wait after trigger before re-arming
    bool dragging_trigger_level;     // Currently dragging trigger level indicator
    double trigger_position;         // Horizontal trigger position (0.0=left, 1.0=right, 0.5=center)
    bool dragging_trigger_position;  // Currently dragging trigger position indicator

    // Triggered capture state (for stable display)
    // The entire live ring fits. Larger previews keep peak samples for drawing.
    #define SCOPE_CAPTURE_SIZE MAX_HISTORY
    double scope_capture_times[SCOPE_CAPTURE_SIZE];     // Time values of captured data
    double scope_capture_values[MAX_PROBES][SCOPE_CAPTURE_SIZE];  // Voltage values per channel
    ProbeRange scope_capture_range[MAX_PROBES][SCOPE_CAPTURE_SIZE];  // What each did since the sample before
    int scope_capture_count;                     // Number of captured samples
    double scope_capture_time;                   // Simulation time when captured
    bool scope_capture_valid;                    // Whether we have valid captured data
    double scope_last_trigger_time;              // Time of last trigger for holdoff
    int scope_trigger_sample_idx;                // Index of trigger point in capture buffer

    // Summary of a paused import, available while its record exists.
    struct {
        bool active, coarse;
        unsigned long unconverged_steps, accuracy_limited_steps;
        double low[MAX_PROBES], high[MAX_PROBES];
        int bridge_overlap_steps;
        char note[340], overload[BJT_WARNING_SIZE], dissipation[BJT_WARNING_SIZE], bridge[144];
    } preview_summary;

    // Display mode
    ScopeDisplayMode display_mode;   // Y-T or X-Y
    int xy_channel_x;                // X channel for X-Y mode (0-based)
    int xy_channel_y;                // Y channel for X-Y mode (0-based)


    // Status bar
    char status_message[256];
    double sim_time;
    int node_count;
    int component_count;

    // Adaptive time-stepping status (for UI display)
    bool adaptive_enabled;
    bool sim_steady;             // True while replaying a verified steady-state cycle
    double adaptive_factor;      // Current dt multiplier (1.0 = target)
    int step_rejections;         // Rejections this frame
    double error_estimate;       // Estimated error (0-1)

    // Modal dialogs
    bool show_shortcuts_dialog;

    bool in_popup;                  // The event that is handled comes from the scope's own window

    // The window with the response over frequency, see bode_panel.c
    bool show_bode_plot;
    Button btn_bode;                // On the scope: opens and closes it
    Button btn_bode_recalc, btn_bode_close, btn_bode_start, btn_bode_stop, btn_bode_points, btn_bode_signal;
    Button btn_mc;                  // Button to toggle Monte Carlo panel
    char bode_text[3][16];          // What the buttons say
    Rect bode_rect;                 // All of the window
    BodeLayout bode;
    double bode_freq_start, bode_freq_stop;     // Hz
    bool bode_own_range;            // The user chose them. Otherwise they go by the source
    int bode_points[SWEEP_METHODS]; // By SweepMethod
    SweepMethod bode_method;
    int bode_output;                // The probe that was picked for the readings, -1 for the one that fits best
    bool bode_stale;                // The circuit is not the one that was measured
    PanelHold bode_hold;
    double bode_hover_freq;         // Under the pointer, 0 when it is elsewhere
    double bode_cursor_freq;        // Where a click left the line, 0 for none
    bool bode_cursor_dragging;
    double bode_cursor_magnitude, bode_cursor_phase;    // Read there, dB and degrees

    // The window with the runs of a netlist's .step and .meas lines, see study_panel.c
    bool show_study;
    Button btn_study;               // On the scope: opens and closes it
    Button btn_study_close, btn_study_run, btn_study_save;
    Rect study_rect;
    StudyLayout study;
    PanelHold study_hold;
    int study_probe;                // The one whose curves are drawn
    int study_result;               // The result that is drawn over what is stepped, -1 for curves
    int study_pick;                 // The line of the table that is picked, -1 for none
    int study_top, study_left;      // The first line and the first result in view
    int study_x, study_y;           // The pointer
    bool study_stale;               // The circuit is not the one that was run

    // Monte Carlo panel
    bool show_monte_carlo_panel;    // Show Monte Carlo panel
    int monte_carlo_runs;           // Number of Monte Carlo runs
    double monte_carlo_tolerance;   // Tolerance percentage

    // Component spotlight/search (Ctrl+K)
    bool show_spotlight;                    // Show spotlight dialog
    char spotlight_query[64];               // Search query text
    int spotlight_cursor;                   // Cursor position in query
    ComponentType spotlight_results[32];    // Matching component types
    int spotlight_parts[32];                // The named part of each, or -1 for the plain type
    int spotlight_part;                     // The named part of the result just chosen, or -1
    int spotlight_num_results;              // Number of matching results
    int spotlight_selected;                 // Currently highlighted result index

    // Environment sliders (for LDR and Thermistor)
    Rect env_light_slider;          // Light level slider bounds
    Rect env_temp_slider;           // Temperature slider bounds
    Rect brightness_slider;         // Screen brightness slider bounds (status bar)
    float brightness;               // 0.25 .. 1.0 overall screen brightness (persisted)
    bool dragging_brightness;
    bool dragging_light;            // Currently dragging light slider
    bool dragging_temp;             // Currently dragging temperature slider

    // Cursor info
    int cursor_x, cursor_y;
    float world_x, world_y;

    // Node hover tooltip
    int hovered_node_id;            // ID of node currently being hovered (-1 if none)
    double hovered_node_voltage;    // Voltage at hovered node
    bool show_node_tooltip;         // Whether to show the tooltip

    // Component hover tooltip
    int hovered_comp_id;            // ID of component currently being hovered (-1 if none)
    ComponentReading hovered_reading;
    bool show_comp_tooltip;         // Whether to show the component tooltip

    // Subcircuit editor dialog (Ctrl+G to create from selection)
    bool show_subcircuit_dialog;            // Show the create subcircuit dialog
    char subcircuit_name[32];               // Name for the new subcircuit
    int subcircuit_name_cursor;             // Cursor position in name field
    int subcircuit_num_pins;                // Number of pins defined
    char subcircuit_pin_names[16][16];      // Pin names (max 16 pins)
    int subcircuit_selected_pin;            // Currently selected pin for editing
    int subcircuit_editing_field;           // 0=name, 1+=pin names
    int subcircuit_editing_def_id;          // -1 = creating new, >=0 = editing existing def

    /* Looking inside a block. A subcircuit on the canvas is a box with pins, which is the
       point of it - but a reader who wants to know what a block IS has nothing to open. These
       hold a throwaway circuit built from the definition, drawn read-only over the canvas. */
    int inspect_def_id;                     // -1 = not looking inside anything
    Circuit *inspect_circuit;               // built from that definition; owned here
    char inspect_name[64];                  // the block's name, for the panel title
    float inspect_box[4];                   // what its drawing takes up: left, top, right, bottom
} UIState;



/* Looking inside a subcircuit: a read-only view of what the block is made of. */
void ui_open_subcircuit_view(UIState *ui, int def_id);
void ui_close_subcircuit_view(UIState *ui);
bool ui_subcircuit_view_open(const UIState *ui);
void ui_render_subcircuit_view(UIState *ui, RenderContext *ctx);

// Initialize UI
void ui_init(UIState *ui);

// Update UI state
void ui_update(UIState *ui, Circuit *circuit, Simulation *sim);

// Forward declaration for InputState (defined in input.h)
struct InputState;

// Forward declaration for AnalysisState (defined in analysis.h)
typedef struct AnalysisState AnalysisState_fwd;

// Render UI elements
void ui_render_toolbar(UIState *ui, SDL_Renderer *renderer);
void ui_render_palette(UIState *ui, SDL_Renderer *renderer);
void ui_render_properties(UIState *ui, SDL_Renderer *renderer, Component *selected, struct InputState *input);
bool probe_label_is_default(const char *label);   // "CH2" or empty: safe to renumber
const char *ui_channel_name(const UIState *ui, int ch);   // the probe's name, or CHn
double ui_channel_volt_div(const UIState *ui, int ch);    // manual, fitted or main V/div
bool ui_scope_readout_at(const UIState *ui, int x, int y, ScopeReadout *out);
void ui_render_measurements(UIState *ui, SDL_Renderer *renderer, Simulation *sim);
void ui_render_oscilloscope(UIState *ui, SDL_Renderer *renderer, Simulation *sim, void *analysis);
/* Every text that the panels draw, for as long as a record is set. NULL ends it. */
typedef struct { int count; struct { Rect at; char text[40]; } text[256]; } UiTextRecord;
void ui_record_texts(UiTextRecord *record);
void ui_text(SDL_Renderer *r, const char *text, int x, int y);      /* in the colour that is set */
void ui_button(SDL_Renderer *r, Button *button);
#define UI_BODE_BUTTONS 6
void ui_bode_init(UIState *ui);
int ui_bode_buttons(UIState *ui, Button *out[UI_BODE_BUTTONS]);
void ui_render_bode_plot(UIState *ui, SDL_Renderer *renderer, Simulation *sim);
bool ui_bode_covers(const UIState *ui, int x, int y);
int ui_bode_click(UIState *ui, int x, int y);       /* gives a UI_ACTION_ */
bool ui_bode_motion(UIState *ui, int x, int y);     /* true while something of it is held */
void ui_bode_release(UIState *ui);
void ui_bode_forget(UIState *ui);                   /* another circuit */
#define UI_STUDY_BUTTONS 3
struct StudyJob;
void ui_study_init(UIState *ui);
int ui_study_buttons(UIState *ui, Button *out[UI_STUDY_BUTTONS]);
void ui_render_study(UIState *ui, SDL_Renderer *renderer, const Circuit *circuit, const struct StudyJob *job);     /* NULL for a circuit without one */
bool ui_study_covers(const UIState *ui, int x, int y);
int ui_study_click(UIState *ui, int x, int y);      /* gives a UI_ACTION_ */
bool ui_study_motion(UIState *ui, int x, int y);    /* true while the window is held */
void ui_study_release(UIState *ui);
bool ui_study_scroll(UIState *ui, int x, int y, int by, bool sideways);     /* false if the pointer is elsewhere */
void ui_study_forget(UIState *ui);                  /* another circuit */
bool ui_window_covers(const UIState *ui, int x, int y);     /* any of the app's own windows over the sheet */
/* A window that is moved by its title and sized by its edges */
void ui_panel_fit(const UIState *ui, Rect *window, int least_w, int least_h);       /* keeps it on the screen */
bool ui_panel_covers(const Rect *window, int x, int y);
void ui_panel_hold(PanelHold *hold, const Rect *window, int x, int y);
bool ui_panel_drag(const PanelHold *hold, Rect *window, int x, int y, int least_w, int least_h);    /* false if nothing is held */
void ui_render_monte_carlo_panel(UIState *ui, SDL_Renderer *renderer, void *analysis);
void ui_render_statusbar(UIState *ui, SDL_Renderer *renderer);
void ui_render_shortcuts_dialog(UIState *ui, SDL_Renderer *renderer);
void ui_render_spotlight(UIState *ui, SDL_Renderer *renderer);
void ui_render_subcircuit_dialog(UIState *ui, SDL_Renderer *renderer);
#define WINDOW_TRIM 5       /* the coloured frame, drawn over everything at the window's edge */
void ui_render_neon_trim(UIState *ui, SDL_Renderer *renderer);

// Subcircuit editor functions
void ui_subcircuit_dialog_open(UIState *ui, int num_selected, int detected_pins, char detected_names[][16]);
void ui_subcircuit_dialog_open_edit(UIState *ui, int def_id);  // Open dialog to edit existing subcircuit
void ui_subcircuit_dialog_close(UIState *ui);
void ui_subcircuit_dialog_text_input(UIState *ui, const char *text);
bool ui_subcircuit_dialog_key(UIState *ui, SDL_Keycode key);
bool ui_subcircuit_dialog_click(UIState *ui, int mouse_x, int mouse_y);

// Spotlight search functions
void ui_spotlight_open(UIState *ui);
void ui_spotlight_close(UIState *ui);
void ui_spotlight_text_input(UIState *ui, const char *text);
ComponentType ui_spotlight_key(UIState *ui, SDL_Keycode key);
ComponentType ui_spotlight_click(UIState *ui, int mouse_x, int mouse_y);

// Handle UI events
// Returns: -1 = not handled, 0+ = action ID
int ui_handle_click(UIState *ui, int x, int y, bool is_down);
int ui_handle_right_click(UIState *ui, int x, int y);  // Handle right-click on palette items
int ui_handle_motion(UIState *ui, int x, int y, bool popup_mode);

// UI action IDs
#define UI_ACTION_NONE          -1
#define UI_ACTION_RUN           1
#define UI_ACTION_PAUSE         2
#define UI_ACTION_STEP          3
#define UI_ACTION_RESET         4
#define UI_ACTION_CLEAR         5
#define UI_ACTION_SAVE          6
#define UI_ACTION_LOAD          7
#define UI_ACTION_SCOPE_VOLT_UP    10
#define UI_ACTION_SCOPE_VOLT_DOWN  11
#define UI_ACTION_SCOPE_TIME_UP    12
#define UI_ACTION_SCOPE_TIME_DOWN  13
#define UI_ACTION_SCOPE_PAUSE      14
#define UI_ACTION_SCOPE_TRIG_MODE  15
#define UI_ACTION_SCOPE_TRIG_EDGE  16
#define UI_ACTION_SCOPE_TRIG_CH    17
#define UI_ACTION_SCOPE_MODE       18
#define UI_ACTION_SCOPE_TRIG_UP    19
#define UI_ACTION_SCOPE_TRIG_DOWN  20
#define UI_ACTION_SCOPE_SCREENSHOT 21
#define UI_ACTION_SCOPE_AUTOSET    27
#define UI_ACTION_BODE_PLOT     22
#define UI_ACTION_BODE_RECALC   28   // Recalculate Bode plot with current settings
#define UI_ACTION_CURSOR_TOGGLE 23   // Toggle cursor mode
#define UI_ACTION_FFT_TOGGLE    24   // Toggle FFT view
#define UI_ACTION_STUDY         25   // Toggle the window with the runs of a netlist
#define UI_ACTION_STUDY_RUN     61   // Make them again, or stop
#define UI_ACTION_STUDY_SAVE    62   // Their results as a table
#define UI_ACTION_MONTE_CARLO   26   // Toggle Monte Carlo panel
#define UI_ACTION_TIMESTEP_UP   29   // Increase time step
#define UI_ACTION_TIMESTEP_DOWN 30   // Decrease time step
#define UI_ACTION_TIMESTEP_AUTO 31   // Auto-adjust time step
#define UI_ACTION_SCOPE_POPUP   32   // Pop out oscilloscope to separate window
#define UI_ACTION_SCOPE_STACK   33   // Toggle stacked / overlay channel view
#define UI_ACTION_SCOPE_AC      44   // Toggle AC coupling
#define UI_ACTION_SCOPE_FIT     45   // Toggle per-band fit (stacked)
/* These three sat at 1101..1103, which is UI_ACTION_PROP_EDIT + 1..3 - that is, the actions for
   editing a source's Frequency, Phase and Offset. Clicking Offset in the properties panel ran the
   updater and clicking Frequency toggled sweep-tracking instead of opening the field. Nothing may
   live inside another action's range; the plain codes below have room. */
#define UI_ACTION_SCOPE_TRACK   52   // Toggle sweep-tracking time/div
#define UI_ACTION_SPOTLIGHT     53   // Open component spotlight search (Ctrl+K)
#define UI_ACTION_UPDATE        54   // Install the newer releasewith SCOPE_STACK)
#define UI_ACTION_EXPORT_SVG    34   // Export circuit to SVG file
#define UI_ACTION_MC_RUN        35   // Start Monte Carlo analysis
#define UI_ACTION_MC_RUNS_UP    36   // Increase MC runs
#define UI_ACTION_MC_RUNS_DOWN  37   // Decrease MC runs
#define UI_ACTION_MC_TOL_UP     38   // Increase MC tolerance
#define UI_ACTION_MC_TOL_DOWN   39   // Decrease MC tolerance
#define UI_ACTION_MC_RESET      40   // Reset MC results
#define UI_ACTION_SCREENSHOT    43   // Capture screenshot of entire window
#define UI_ACTION_CREATE_SUBCIRCUIT 41   // Create subcircuit from selection (Ctrl+G)
#define UI_ACTION_EDIT_SUBCIRCUIT   42   // Edit existing subcircuit (right-click in palette)
#define UI_ACTION_ZOOM_IN       47   // Toolbar + : zoom the canvas about its centre
#define UI_ACTION_ZOOM_OUT      48   // Toolbar -
#define UI_ACTION_ZOOM_FIT      49
#define UI_ACTION_DEFER_UPDATE  50   // Esc during the auto-update countdown: leave it to the button
#define UI_ACTION_PASTE_NETLIST 55   // Toolbar Paste: build a circuit from the clipboard
#define UI_ACTION_STYLE_TOGGLE  56   // Toolbar BW/Neon: draw the canvas as a printed schematic
#define UI_ACTION_SHOT_REGION   57   // Toolbar Shot: cycle canvas / canvas+scope / window
#define UI_ACTION_CONVERT       58   // Toolbar Convert: write a SPICE file for another simulator
#define UI_ACTION_FLOW_TOGGLE   59   // Toolbar Flow: show or hide current flow animation (I)
#define UI_ACTION_STEP_SETTINGS 60   // Toolbar dt: show the accuracy and step settings in Properties
#define UI_ACTION_IMPORT_SPICE  51   // Toolbar SPICE: pick a .cir / .lib and import its .SUBCKTs   // Toolbar Fit: frame everything that is placed
#define UI_ACTION_SELECT_TOOL   100  // + tool index
#define UI_ACTION_SELECT_COMP   200  // + component type (supports up to 300 component types)
/* + 1 + channel index; the base itself means ALL. Its own range for the same reason as the rest. */
#define UI_ACTION_SCOPE_CH_SEL 700
#define UI_ACTION_SCOPE_CH_SEL_MAX 16

/* + circuit template type. 500 left room for a hundred templates and there are 187 of them, so
   every template past the hundredth landed in the subcircuit range at 600 and was not recognised
   as a circuit at all: picking I2C or Button Debounce armed a click instead of placing the
   circuit, and the one already on the canvas stayed where it was. A thousand each, well clear. */
#define UI_ACTION_SELECT_CIRCUIT 2000
#define UI_ACTION_SELECT_CIRCUIT_MAX 1000   /* templates this range holds */
#define UI_ACTION_SELECT_SUBCIRCUIT 3000 // + subcircuit definition id
#define UI_ACTION_PROP_APPLY    1000 // Apply property text edit
#define UI_ACTION_PROP_EDIT     1100 // + property type (PROP_VALUE, PROP_FREQUENCY, etc.)
#define UI_ACTION_PROP_EDIT_MAX 300  // property types this range holds

/* What an action code means. The ranges above are open-ended and used to be read off by hand in
   two places with different bounds, which is how templates past the hundredth stopped being
   recognised. One classifier, used by the dispatch and by --place-test, cannot drift from itself. */
typedef enum {
    UIA_NONE = 0,
    UIA_SIMPLE,       /* a plain button: the code is the whole meaning */
    UIA_TOOL,         /* index = tool */
    UIA_COMP,         /* index = component type */
    UIA_CIRCUIT,      /* index = circuit template type */
    UIA_SUBCIRCUIT,   /* index = subcircuit definition id */
    UIA_PROP_APPLY,
    UIA_PROP_EDIT,    /* index = property type */
    UIA_SCOPE_CH      /* index = 0 for ALL, else 1 + channel */
} UIActionKind;
UIActionKind ui_action_kind(int action, int *index);
/* One 1-2-5 step of the vertical scale, on the channel the ALL / channel chips point at. */
void ui_scope_volt_step(UIState *ui, int dir);
/* The most recent trigger edge in a channel's history, or -1: what decides whether a trace
   stands still. Shared by the display and by --trig-test. */
int ui_scope_find_trigger(const UIState *ui, const double *times, const double *values, int count,
                          double time_window, double level);
/* The same, and if no two samples lie across the level, the edges of what happened between them. The crossing is in
   front of the sample returned, at *when. */
int ui_scope_find_crossing(const UIState *ui, const double *times, const double *values, const ProbeRange *ranges,
                           int count, double time_window, double level, double *when);
/* Point the trigger at a channel that actually swings, at the middle of its range. */
void ui_scope_autotrigger(UIState *ui, Simulation *sim);

// Set status message
void ui_set_status(UIState *ui, const char *msg);

// Update measurements
void ui_update_measurements(UIState *ui, Simulation *sim, Circuit *circuit);

// Update oscilloscope channels from circuit probes
void ui_update_scope_channels(UIState *ui, Circuit *circuit);
double ui_scope_dc_level(const double *v, const ProbeRange *ranges, int n);

// Oscilloscope autoset - automatically configure scope based on signal
void ui_scope_autoset(UIState *ui, Simulation *sim);
/* Put the scope back to a neutral vertical/trigger state, as loading a circuit does. */
void ui_scope_reset_for_template(UIState *ui);
/* The whole scope setup a template gets when it is placed: the reset above, then its preset. */
void ui_scope_apply_template_preset(UIState *ui, CircuitTemplateType type);

// Update UI layout after window resize
void ui_sync_subcircuit_items(UIState *ui);   // rebuild the subcircuit palette list from the library
void ui_update_layout(UIState *ui);
void ui_layout_toolbar_left(UIState *ui);
void ui_layout_toolbar_right(UIState *ui);

// Handle palette scroll (mouse wheel)
void ui_palette_scroll(UIState *ui, int delta);

// Handle properties scroll (mouse wheel)
void ui_properties_scroll(UIState *ui, int delta);

// Check if point is in palette area
bool ui_point_in_palette(UIState *ui, int x, int y);

// Check if point is in properties area
bool ui_point_in_properties(UIState *ui, int x, int y);

// Check if point is in scope controls area
bool ui_point_in_scope_controls(UIState *ui, int x, int y);

// Scroll scope controls area
void ui_scope_controls_scroll(UIState *ui, int direction);

// Popup scope coordinate handling for input events
// Stores saved coordinates for scope rect and buttons
#define SCOPE_BTN_N (26 + MAX_PROBES)
typedef struct {
    Rect scope_rect;
    Rect b[SCOPE_BTN_N];
    int buttons_bottom;
} ScopeCoordsBackup;

// Lay out every scope control button (primary row, tab strip, active tab row) starting at
// (x0, y0), wrapping at max_x; sets ui->scope_buttons_bottom. Used for the main window and
// the pop-out window so there is exactly one layout.
void ui_layout_scope_buttons(UIState *ui, int x0, int y0, int max_x);

/* Bench-scope front panel (pop-out window only). Layout runs from
   ui_setup_popup_scope_coords, so the knobs sit in the same coordinate space the input path
   already swaps in and a click lands where it looks like it should. */
void ui_layout_scope_panel(UIState *ui, int win_w, int win_h);
void ui_render_scope_panel(UIState *ui, SDL_Renderer *renderer);
int  ui_scope_knob_at(UIState *ui, int x, int y);          // knob index or -1
int  ui_scope_input_row_at(UIState *ui, int x, int y);     // pop-out INPUTS list: which row, or -1
// Drag: dy is pointer movement in pixels (up = increase). Returns a UI action to queue for
// the detented knobs (volts/div, time/div, channel) or 0 when the knob changed a value itself.
int  ui_scope_knob_drag(UIState *ui, int knob, int dy);
int  ui_scope_knob_drag_xy(UIState *ui, int knob, int dx, int dy);
// Fill out[] with every scope control button (SCOPE_BTN_N entries)
void ui_scope_buttons(UIState *ui, Button *out[]);
/* A voltage or a time with three digits and its unit, as the scope shows them. */
void fmt_volt_eng(char *buf, size_t size, double v);
void fmt_time_eng(char *buf, size_t size, double t);
extern int ui_labels_cut;
void fmt_freq_eng(char *buf, size_t size, double f);
void ui_volt_readout(char *out, size_t n, double v);
// Hover tooltip, drawn after everything else
// Dims the whole frame to ui->brightness (draw last, before present)
void ui_render_brightness(UIState *ui, SDL_Renderer *renderer, int w, int h);
void ui_set_brightness(UIState *ui, float b);
void ui_render_tooltip(UIState *ui, SDL_Renderer *renderer);

// Setup popup scope coordinates for input handling
// Returns backup of original coordinates
ScopeCoordsBackup ui_setup_popup_scope_coords(UIState *ui);
/* Its geometry alone: the screen, the buttons under it and the knobs, for a window of this size. */
#define SCOPE_BEZEL 9          /* the frame drawn around the screen */
void ui_layout_popup_scope(UIState *ui, int popup_w, int popup_h);

// Restore original scope coordinates from backup
void ui_restore_popup_scope_coords(UIState *ui, const ScopeCoordsBackup *backup);

#endif // UI_H
