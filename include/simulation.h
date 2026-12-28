/**
 * Circuit Playground - Simulation Engine
 */

#ifndef SIMULATION_H
#define SIMULATION_H

#include "types.h"
#include "circuit.h"
#include "matrix.h"

// Simulation configuration
#define DEFAULT_TIME_STEP 1e-7    // 100 nanoseconds - good for observing transients
/* 1 ns was the floor, and it is the reason the transmission-line templates looked untriggered:
   at 5 ns a division the scope asks for a step of 250 ps and got 1 ns, so each division of the
   screen was five samples. The trace was a zigzag and the trigger point could only land on one
   of five places in a division, which reads as jitter. 10 ps lets a 5 ns/div screen have its
   twenty samples a division like every other circuit. */
#define MIN_TIME_STEP 1e-11       // 10 ps minimum output interval
#define MIN_INTERNAL_STEP 1e-13   // 0.1 ps floor for adaptive integration
#define MAX_TIME_STEP 0.01        // 10 milliseconds maximum
#define MAX_ITERATIONS 50
#define CONVERGENCE_TOL 1e-9

// Oscilloscope history point
typedef struct {
    double time;
    double values[MAX_PROBES];
} HistoryPoint;

/* The lowest and the highest a probe came to at the accepted solver steps of some stretch of time, and when.
   A sample is only where such a stretch ends. A spike that comes and goes before that is in here alone. */
typedef struct {
    double low, high, low_at, high_at;
} ProbeRange;

// Frequency response data point
typedef struct {
    double frequency;           // Hz
    double magnitude_db;        // dB (20*log10(Vout/Vin))
    double phase_deg;           // degrees
} FreqResponsePoint;

/* How a response over frequency is found: in phasors, with every part linear about the operating point, or by stepping the
   circuit through time with its source as large as it is drawn. SWEEP_NOISE is no response: it is what the parts make by
   themselves, and freq_db is then dB from 1 V per root hertz. */
typedef enum { SWEEP_SMALL, SWEEP_STEPPED, SWEEP_NOISE, SWEEP_METHODS } SweepMethod;

// Maximum points in frequency sweep
#define MAX_FREQ_POINTS 1000

#define MAX_INTERVAL_STEPS 4096  // Bound the work for one requested sample
#define RELAX_FEEDS 4            // Nets that may feed one that relaxes
#define EASY_INTERVAL_STEPS 3200 // The same where nobody asked for adaptive steps. The rest goes in one step

/* What the energy that goes to and fro in a circuit says about how fast it swings */
typedef struct {
    double bend, slope, both;       // Averages over about a cycle of |r''|^2, |r'|^2 and r'.r''
    double w;                       // rad/s, as they have it
    double kept, turned;            // The frequency that has held since, and for how many radians
    double tuned;                   // What the rule of every part that stores is tuned to, 0 for none
} Swing;

// Simulation engine
typedef struct Simulation {
    Circuit *circuit;

    // State
    SimState state;
    double time;
    double time_step;
    double speed;  // Speed multiplier

    // Adaptive time-stepping
    bool adaptive_enabled;          // Enable adaptive stepping
    double dt_target;               // Target/nominal time step
    double dt_actual;               // Step proposed for the next solve
    double last_step_dt;            // Accepted step that produced the displayed solution
    double before_last_dt;          // The accepted step before that one
    Swing swing;                    // How fast the circuit swings by itself, see follow_swing
    bool restart_storage;           // A thyristor has just switched, see component_storage_begin
    bool mid_sample;                // The last accepted step stopped short of the sample it was asked for
    bool settle_switches;           // A part switched at the end of the last step, so the next one is an instant
    bool settle_corner;             // A source turned a corner there, which changes currents just as suddenly
    double switch_by;               // A trial step has shown that some part switches before this time
    double jump_by;                 // and that something jumps before this one, with no part to say when
    bool jump_taken;                // The step after the next is the first after a jump
    double after_jump_dt;           // What the first step after the last jump showed the circuit takes there
    double events_from;             // Switchings are placed exactly up to a number per sample, counted from here
    int events;
    double last_event;
    int sample_steps;               // Steps accepted so far in this sample
    double sample_end;              // and where the sample ends
    bool stuck;                     // The last step was accepted without converging
    bool step_has_currents;         // Thermal update already recovered every accepted terminal current
    bool lean_currents;             // Nothing averages every current over the steps: read only the parts
                                    // that heat and the ones marked watch_current
    bool no_shortcuts;              // Every part is asked every time, and nothing is kept for later. For the test
    bool keep_small;                // What parts add is kept however few they are. For the test
                                    // that the shortcuts change no answer (--shortcut-test)
    double error_estimate;          // Estimated local truncation error
    int step_rejections;            // Number of rejected steps (for UI)
    int total_step_rejections;      // Total rejections since start
    double adaptive_factor;         // Current step size multiplier (for UI)
    bool adaptive_override;
    unsigned long integration_steps, accuracy_limited_steps;
    double min_accepted_dt;

    // Solution vectors
    Vector *solution;
    Vector *prev_solution;
    Vector *prev_step_solution;     // Converged solution of the previous accepted time step
    Vector *older_solution;         // The one before that
    int smooth_steps;               // Accepted steps since anything jumped
    Vector *peak, *peak_tau, *most; // What each unknown carried lately, its step scale, and the most it ever did
    double top;                     // The most that any net did
    double solved_to[4];            // How far off the solver may be (V): in the trial step and in the last three
    Vector *last_linearization;     // Newton iterate the final linear solve was linearized at
    Matrix *last_matrix;            // The matrix of that solve
    int solution_size;
    /* How many times the operating point has been re-solved because a relay armature moved.
       Kept per simulation rather than in a file static so a sweep on its own thread cannot
       share it. */
    int dc_relay_pass;
    /* the same for a programmable block: setup() turning a pin into an output changes the bias */
    int dc_mcu_pass;
    /* and for a thyristor that fires. It only ever turns on here, so the passes are bounded by
       the number of thyristors and need no cap. */
    int dc_thyristor_pass;

    // Convergence tracking
    int iteration_count;
    bool converged;
    unsigned long unconverged_steps;  // Accepted transient steps that hit the iteration limit

    // History for oscilloscope
    // Finite .scope record, column-major time then probe voltages. It
    // stays uniformly sampled even when the drawing uses peak detection.
    double *preview;
    ProbeRange *preview_range;      // A column for each probe: what it did in each of those samples
    int preview_steps, preview_probes;
    double probe_min[MAX_PROBES], probe_max[MAX_PROBES];  // Accepted steps, including between samples
    bool preview_coarse;
    HistoryPoint history[MAX_HISTORY];
    ProbeRange history_range[MAX_HISTORY][MAX_PROBES];  // What each probe did since the point before
    int history_count;
    int history_start;  // Circular buffer start
    ProbeRange sample_range[MAX_PROBES];    // What each probe has done in this sample
    ProbeRange point_range[MAX_PROBES];     // and in the whole samples since the last recorded point
    double probe_seen[MAX_PROBES];          // The last value that went into those
    double probe_doubt[MAX_PROBES], doubt_at;   // and one the next step has to bear out before it does, see note_probes
    bool doubt_open[MAX_PROBES];            // Whether there is one
    bool step_picked;                       // The step just taken is as long as we chose, to get over a jump
    bool sample_open, point_open;           // Whether there is anything in those yet

    // Adaptive decimation for history (ensures history covers long time spans)
    int history_decimate_counter;   // Counter for decimation
    int history_decimate_factor;    // Current decimation factor (record every Nth sample)
    /* A circuit with no source has no frequency until it makes one, so the step it starts with
       cannot know how fine it needs to be. These count the steps until the next look and record
       how many times the look has tightened it, so it settles instead of chasing itself. */
    int retune_countdown;
    int retune_done;
    int retune_looks;

    int history_prev_factor;        // the factor before an invalidation, so what is already
                                    // recorded can be thinned to the new spacing instead of
                                    // thrown away (a wider time/div used to blank the scope)
    double history_target_span;     // Seconds of history the scope wants to see (drives decimation)

    // Error message
    char error_msg[256];
    bool has_error;

    // Short circuit detection
    bool has_short_circuit;
    int short_circuit_comp_ids[8];  // Component IDs involved in short
    int short_circuit_count;        // Number of components in short

    // Open circuit detection (for current sources with no load path)
    bool has_open_circuit;
    int open_circuit_comp_ids[8];   // Component IDs with open circuit
    int open_circuit_count;         // Number of open circuit components

    // Frequency response, see freq_sweep_begin
    SweepMethod freq_method;                            // What was done, which may not be what was asked
    char freq_input[MAX_LABEL_LEN];                     // The source it is measured from
    char freq_note[200];                                // What there is to say about it, or why there is none
    int freq_outputs, freq_output_node[MAX_PROBES];
    int freq_about;                                     // The output a plot is about, see freq_sweep_probes
    int freq_response_count;                            // Points so far. It grows while the sweep runs
    double freq_hz[MAX_FREQ_POINTS], freq_db[MAX_PROBES][MAX_FREQ_POINTS], freq_deg[MAX_PROBES][MAX_FREQ_POINTS];
    bool freq_sweep_running;        // Currently running sweep
    bool freq_sweep_complete;       // Sweep complete

    // Threading support for frequency sweep
    int freq_sweep_progress;        // Current point being processed (0 to num_points-1)
    int freq_sweep_total;           // Total number of points
    /* Frequencies whose transient would not step. The sweep used to discard what
       simulation_step returned, so a point the solver could not compute still produced a
       number: sim->time never reached the measurement window, out_min and out_max kept their
       +/-1e30 sentinels, and the peak-to-peak of those came out as 270 dB, 440 dB, or the
       -120 dB floor - printed in the same column as the measured ones. A point that could not
       be solved is not stored now, and this says how many there were. */
    int freq_points_failed;
    bool freq_sweep_cancel;         // Request to cancel sweep

    /* Compiled programs for the programmable blocks on the sheet. They live here rather than in
       the Component because a Component is cloned with a flat memcpy for undo and paste, and a
       pointer in there would be shared between copies and freed twice. Keyed by component id;
       recompiled when the source text changes. */
    struct {
        int comp_id;
        void *sketch;               /* Sketch *, opaque here so sketch.h stays out of this header */
        unsigned long src_hash;
    } mcu[MCU_MAX_BLOCKS];
    int mcu_count;
    /* How far the last DC operating point was from actually solving: max |A*x - b| over the node
       rows, computed from the solver's OWN stamps at its final iterate.
       The convergence test measures how far the last Newton step moved, which is a different
       question - against a near-singular Jacobian Newton stalls with tiny steps a long way from
       any root. Recording this does not change any verdict yet; it is the measurement that says
       what a residual gate should reject. Read the field; there is no accessor, and the line
       that said there was one had been pointing at a function nobody ever wrote. */
    double dc_residual;
    /* Whether the last DC solve's Newton iteration actually met CONVERGENCE_TOL, as opposed to
       running out of iterations and using whatever it had. This is a DIFFERENT question from
       dc_residual and the two disagree in both directions: a stalled Newton takes tiny steps
       and reports convergence a long way from a root, and a solve stopped by the iteration cap
       can still be sitting on one. Anything deciding whether to try harder needs both. */
    bool dc_converged;
    /* Set before simulation_dc_analysis to have it also find which node voltages the CIRCUIT
       sets. Every node carries GMIN to ground so a singular matrix still solves; a node nothing
       else reaches at DC - a capacitor's far plate, an op-amp input between two capacitors - is
       then held at 0 V by GMIN alone, and that 0 V reads exactly like a measured one. Off by
       default: it costs two more solves, and only a report meant for a person needs it. */
    bool want_floating;
    /* dc_floating[k] is 1 for solver node k (1-based, as node_map numbers them) whose voltage
       followed the regularisation when its leak was pulled to +1 V instead of ground: the
       circuit does not determine it. dc_floating_count is how many there were. */
    unsigned char dc_floating[MAX_NODES];
    unsigned char dc_weak[MAX_NODES];       // Nodes with Thevenin R >= 50 Gohm (open current-source check)
    unsigned char sealed[MAX_NODES];        /* by matrix row: held by the circuit, so its GMIN leak is taken out */
    bool seals;                             /* somewhere that leak would show */
    double share;                           /* siemens across a junction that blocks, meanwhile */
    int dc_floating_count;
    /* What is solved: the parts on the sheet, with the parts inside it in place of every block. `block` is
       the block a part is in, or NULL, and `face` the part of the sheet that shows it. */
    struct { Component *part, *block, *face; int role; } *parts;     /* role: see component_role */
    int num_parts, parts_size;
    /* Derived from `parts` each time list_parts() runs: capability bitmask and compact index lists
       so hot stepping loops skip empty component classes and passive markers. */
    unsigned caps;
    int *stamp_idx, num_stamp, stamp_size;
    int *timed_idx, num_timed, timed_size;  /* sources that have corners or a frequency */
    /* What each part in stamp_idx adds to the matrix: see "only what changed" in simulation.c. */
    struct KeptStamp {
        const Component *part;
        int from, count;                    /* where in `notes` what it adds is */
        int reads, num_reads;               /* where in read_row the matrix rows are that it goes by */
        int keeps;
        bool ask;                           /* whatever it goes by */
    } *kept;                                /* and one more, for the leak to ground */
    int num_kept, kept_size;
    StampTape notes, tape_now;              /* of all of them, and of the one that is being stamped */
    int *read_row, num_read_rows, read_rows_size;
    int *leak_row, num_leak_rows, leak_rows_size;   /* two at a time: what junctions leak between, -1 for ground */
    double *kept_x;                         /* the voltages of the last round, and after them a mark for each that moved */
    int kept_rows;
    unsigned kept_laid, kept_fill, kept_lists;      /* Matrix.laid and Matrix.filled as they were left, times listed */
    bool kept_listed;                       /* all of this is of the parts as listed now */
    struct {
        bool ready;
        int count, room;                    /* sums: first the rows of the right-hand side, then the entries of the matrix */
        int *from;                          /* where in `share` the numbers of each begin, and where the last one ends */
        double *share;                      /* the numbers of all notes, those of one sum side by side, in the order they are added in */
        int *share_of;                      /* where in `share` each note is */
        int notes_room;
        int *touched, num_touched;          /* the sums a number has changed in */
        unsigned char *is_touched;
        double *right;                      /* the right-hand side, and after it what rounding dropped */
        int right_room;
    } sums;
    unsigned long stamps_asked, stamps_again;
    int *storage_idx, num_storage, storage_size;
    int *snap_idx, num_snap, snap_size;
    int *heat_idx, num_heat, heat_size;
    int *switch_idx, num_switch, switch_size;
    int *hidden_err_idx, num_hidden_err, hidden_err_size;
    /* Nets with nothing but capacitors and resistors on them that all lead to nets sources hold: see find_relaxing.
       One entry a matrix row, 0 for ground. */
    struct RelaxNet {
        int feeds, from[RELAX_FEEDS];       /* the nets at the other ends */
        double share[RELAX_FEEDS];          /* how far each moves this one in the end: its part of the conductance ... */
        double shift[RELAX_FEEDS];          /* ... and how far at once: its part of the capacitance */
        double siemens, farads;
        bool held, other, fitted;           /* by a source; something else is on it; the present step goes by it */
    } *relax;
    int relax_size;
    int *relax_idx, num_relax, relax_idx_size;      /* which rows they are */
    bool relax_restart;                     /* the present step starts afresh, after a jump */
    bool no_relaxing;                       /* for tests: they are taken like any other */
    bool linear_step;                       /* every part's transient stamp is independent of Newton iterate */
    bool parts_held;                        /* inside a multi-step burst where the sheet cannot change */
    int cores;                      // Threads that share the work of a step: 1, more, or 0 for as many as it is quicker with.
                                    // The answers are the same to the last bit
    bool share_small;               // Shared out however few the parts are. For the test
    struct Crew *crew;                      /* those threads, or NULL */
    bool no_crew;                           /* they could not be had */
    int shares, hands;                      /* what the parts are cut into, and the same, or 1 while one thread does it all */
    int rest_storage, rest_snap, rest_heat, rest_sheet;     /* parts in each list that cannot be shared */
    struct { int turn, steps, keep; double each[2]; bool alone; } pace;   /* which is quicker, see keep_pace() */
    int cut[33];                            /* share h is the parts from cut[h] up to cut[h+1] */
    struct Hand *hand;                      /* what each share leaves for the others */
    /* Connected circuit islands (ground does not bridge islands) so two unrelated circuits on one
       canvas never couple through sim->top, solved_to, or Newton convergence scaling. */
    int num_islands;
    int *row_island, row_island_size, row_island_cap;
    int *island_rows;
    double *island_top;
    double *island_solved_to;               /* 4 entries per island: [g * 4 + 0..3] */
    double *island_work;                    /* 6 doubles per island for Newton scratch */
    int island_cap;
    Vector *spare_vec[6];                   /* reusable vectors of size solution_size */
    int spare_vec_count;
    Matrix *readc_A;                        /* reusable scratch storage for read_currents() */
    Vector *readc_b;
    DenseLU *dense_lu;                      /* cached LU for small dense systems (n <= 32) */
    /* Logic cells that only other cells read and drive: see "cells among cells" in simulation.c. */
    struct {
        int *reads;                 /* LOGIC_CELL_INPUTS a part: the matrix rows a cell reads, 0 for ground */
        int *out;                   /* a part: the row of a summed cell's output, 0 for ground; -1 if not summed */
        unsigned char *inputs;      /* a part: how many rows a cell that reads only cells reads; 0 for another */
        unsigned char *mark;        /* a part, for the step that is being taken: CELL_SETTLED, CELL_WOKEN */
        double *diag, *rhs;         /* a matrix row: what the summed cells add to the diagonal and to the right */
        int parts, rows;            /* the room there is */
        int summed;                 /* how many cells are summed */
        const Vector *from;         /* the answer the step began with */
        bool any;                   /* there is a cell on the sheet */
        bool listed;                /* all but `mark`, `rhs` and `from` are of the parts as listed now */
        bool on;                    /* `mark` and `from` are of this step */
    } cells;
    bool plain_cells;                       /* for tests: every cell is stamped and asked like any other part */
    unsigned long cells_summed, cells_passed;       /* stamps and questions that were saved */
} Simulation;

// Create/destroy simulation
Simulation *simulation_create(Circuit *circuit);
void simulation_free(Simulation *sim);

// Control
void simulation_start(Simulation *sim);
void simulation_pause(Simulation *sim);
void simulation_stop(Simulation *sim);
void simulation_reset(Simulation *sim);

// Run DC analysis (operating point)
bool simulation_dc_analysis(Simulation *sim);

// Run single time step
bool simulation_step(Simulation *sim);
/* The same, one accepted solver step at a time. While sim->mid_sample is set there is more of the sample to do,
   and simulation_step does the rest of it. */
bool simulation_step_part(Simulation *sim);
/* One accepted solver step, bounded by the next output time. */
bool simulation_step_toward(Simulation *sim, double deadline);
/* Hold the part list and formula cache across a burst of sub-steps while the sheet cannot change. */
void simulation_hold_parts(Simulation *sim, bool hold);

// Set simulation parameters
void simulation_set_speed(Simulation *sim, double speed);
void simulation_set_time_step(Simulation *sim, double dt);
double *simulation_preview_channel(const Simulation *sim, int probe);
const ProbeRange *simulation_preview_range(const Simulation *sim, int probe);
void simulation_clear_preview(Simulation *sim);

// Display-side current flow: exact per-terminal currents for every component (from the
// last converged solution) and a per-net flow solve for the wires.
void simulation_compute_terminal_currents(Simulation *sim);
void simulation_update_flow_display(Simulation *sim);
// Keep package limits separate from measurements on unrated devices.
#define BJT_WARNING_SIZE 256
double simulation_bjt_limit(const Component *c);
double simulation_heat_rating(const Component *c);          // Watts a part stands for good, 1e12 without a limit
// Signed electrical power, including energy moving into or out of storage.
double simulation_terminal_power(Circuit *circuit, const Component *c);
bool simulation_bjt_overload(Circuit *circuit, char *msg, size_t size);
// A fixed-sheet transient can return to idle before its last sample.
typedef struct {
    double energy[MAX_COMPONENTS]; // Integral of dissipated power (J)
    double peak[MAX_COMPONENTS]; // Maximum dissipated power at an accepted endpoint (W)
    double base_energy[MAX_COMPONENTS]; // Part of the energy lost in the base path (J)
    double base_charge[MAX_COMPONENTS]; // Integral of |Ib| (C)
    double rb_energy[MAX_COMPONENTS]; // Integral of Ib^2 Rb (J)
    double duration;
} BjtPowerWindow;
bool simulation_advance_sample(Simulation *sim, double end, BjtPowerWindow *power);
void simulation_record_bjt_power(const Simulation *sim, BjtPowerWindow *window);
bool simulation_bjt_mean_overload(Circuit *circuit, const BjtPowerWindow *window, char *msg, size_t size);
bool simulation_bjt_unrated(Circuit *circuit, const BjtPowerWindow *window, char *msg, size_t size);
// Tell the recorder how many seconds of history the display needs (e.g. 20 x time/div).
// Decimation is re-derived; history is only reset if the factor actually changes.
void simulation_set_history_span(Simulation *sim, double span_seconds);

// Auto-adjust time step based on circuit's highest frequency signal
// Returns the new time step that ensures adequate sampling (at least 50 samples/cycle)
double simulation_auto_time_step(Simulation *sim);

/* The most steps one sample may take: `most`, and as many again as the circuit's own longest step asks for */
int simulation_interval_steps(const Simulation *sim, int most);
// Pure variants (no side effects):
//  - accuracy step: what auto would pick from the fastest fixed-frequency source
//  - scope step: dt that gives ~50 samples per scope division, never coarser than the
//    accuracy step, snapped down to the 1-2-5 series, clamped to [MIN,MAX]_TIME_STEP
double simulation_accuracy_time_step(Simulation *sim);
extern bool g_rc_step_disabled;   /* --no-rc-step: measure the RC rule's cost against itself */
double simulation_scope_time_step(Simulation *sim, double scope_time_div);

// Adaptive time-stepping control
void simulation_enable_adaptive(Simulation *sim, bool enable);
bool simulation_is_adaptive_enabled(Simulation *sim);

// Get adaptive stepping statistics for UI display
double simulation_get_adaptive_factor(Simulation *sim);  // Current dt multiplier (1.0 = target)
int simulation_get_step_rejections(Simulation *sim);     // Rejections this frame
double simulation_get_error_estimate(Simulation *sim);   // Estimated error (0-1)

// Get results
double simulation_get_node_voltage(Simulation *sim, int node_id);
double simulation_get_probe_voltage(Simulation *sim, int probe_idx);

// History access
int simulation_get_history(Simulation *sim, int probe_idx,
                           double *times, double *values, int max_points);
/* The same points with what the probe did before each of them. Measured extremes, the picture and the trigger use
   it. Averages, frequencies and spectra need evenly spaced values and use the points alone. */
int simulation_get_ranges(Simulation *sim, int probe_idx, ProbeRange *ranges, int max_points);
/* Adds a point to the record. Without `ranges` nothing happened since the point before. */
void simulation_record_point(Simulation *sim, double time, const double *values, const ProbeRange *ranges);
/* What happened in the sample that has just been done, or in a few of them. The next recorded point takes it along. */
void simulation_join_point(Simulation *sim, const ProbeRange *ranges);
void simulation_clear_history(Simulation *sim);
void probe_range_join(ProbeRange *range, const ProbeRange *other);
/* The lowest and the highest of `n` points and of what happened before each of them. `ranges` may be missing. */
ProbeRange probe_range_over(const double *times, const double *values, const ProbeRange *ranges, int n);
/* The same for choosing a scale: without a kick that would leave no more than a flat line of all the rest. */
ProbeRange probe_range_to_fit(const double *values, const ProbeRange *ranges, int n);
/* The corners a line has to turn between two points to show what happened between them, in the order they came:
   the lowest and the highest, if they lie outside the two. Returns how many, 0 to 2. */
int probe_range_corners(const ProbeRange *range, double t0, double v0, double t1, double v1, double t[2], double v[2]);

/* ---------------------------------------------------------------------------------------
 * What a probe is actually doing, measured rather than assumed.
 *
 * The audits used to judge all 187 templates by one rule: run for thirty divisions, expect a
 * repeating waveform, expect it to have settled. That rule is wrong for most of them. A crystal
 * oscillator needs milliseconds to start and a comparator needs microseconds. A curve tracer has
 * no frequency at all - it is a staircase, and asking what its period is has no answer. A bias
 * network never moves. A one-shot happens once. Judged by one rule, a circuit doing exactly what
 * it should looks broken, and one that has quietly stopped oscillating looks fine.
 *
 * So a suite asks the run what it is looking at, and judges it on those terms.
 * ------------------------------------------------------------------------------------- */
typedef enum {
    SIGNAL_STATIC,      /* does not move: a bias point, a rail, a divider */
    SIGNAL_PERIODIC,    /* repeats: an oscillator, a converter, anything a source drives */
    SIGNAL_ONESHOT,     /* moves once and stops: a step response, a discharge, a monostable */
    SIGNAL_STEPPED      /* moves repeatedly but not periodically: a sweep, a curve tracer */
} SignalClass;

typedef struct {
    SignalClass cls;
    double period;        /* seconds; 0 unless SIGNAL_PERIODIC */
    double frequency;     /* 1/period, or 0 */
    double amplitude;     /* half the peak-to-peak of the record */
    double dc;            /* the level it sits on */
    double settle_time;   /* when the envelope first matched its final value, seconds */
    int cycles;           /* whole cycles in the history */
    int samples;          /* points the history held */
} SignalCharacter;

/* Characterise one probe's recorded history. Reads only what is already there - no stepping and
   no side effects - so a suite may call it whenever it likes. */
void simulation_characterise(Simulation *sim, int probe_idx, SignalCharacter *out);

// Error handling
const char *simulation_get_error(Simulation *sim);
void simulation_clear_error(Simulation *sim);
/* A part goes on warming up while a recorded cycle is shown: `dt` seconds at its mean power. */
void simulation_replay_heat(Component *c, double watts, double dt);
/* Rebuild per-island peak/solved_to state after restoring sim->most / sim->solved_to. */
void simulation_sync_islands(Simulation *sim);

/* The response over frequency from the first source of the circuit to each of some nets. */
typedef struct {
    double start, stop;             // Hz
    int points;
    int outputs, node[MAX_PROBES];  // None for every probe of the circuit
    SweepMethod method;
    int points_stepped;             // If it comes to stepping, which takes long. 0 for as many
    bool only_small;                // Rather no answer than one by stepping
} SweepAsk;

/* Ask for every probe of a circuit. Returns the place of the one that a plot is about: the last that is not on the source
   itself. The net list has to be built. */
int freq_sweep_probes(const Circuit *c, SweepAsk *ask);
/* The two decades on either side of the frequency that the source has */
void freq_sweep_range(const Circuit *c, double *start, double *stop);

/* begin copies the circuit, run may go on in another thread, and end cleans up. The freq_ fields of the simulation tell how
   far it is and hold the answer. A part without a small-signal model turns SWEEP_SMALL into SWEEP_STEPPED. begin returns
   NULL if there is nothing to do, with the reason in freq_note. No two may run at once, nor one beside a simulation: the
   parts share a little memory while they are solved. */
typedef struct FreqSweep FreqSweep;
FreqSweep *freq_sweep_begin(Simulation *sim, const SweepAsk *ask);
bool freq_sweep_run(FreqSweep *s);
void freq_sweep_end(FreqSweep *s);

// All three
bool simulation_freq_sweep(Simulation *sim, const SweepAsk *ask);
void simulation_cancel_freq_sweep(Simulation *sim);
/* All of the noise between the first and the last frequency of a SWEEP_NOISE at one output, in volts rms */
double simulation_noise_total(const Simulation *sim, int output);
int simulation_get_freq_response(Simulation *sim, int output, FreqResponsePoint *points, int max_points);

#endif // SIMULATION_H
