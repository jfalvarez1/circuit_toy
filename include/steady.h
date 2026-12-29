/**
 * Circuit Playground - Steady-State Cycle Cache for Interactive Real-Time Playback
 *
 * Detects when an interactive circuit has settled into a constant DC state or an exact
 * repeating periodic cycle (source-driven or autonomous oscillator), caches one verified
 * cycle of display & per-slot solver state, and replays it in O(history) time per frame
 * while advancing sim->time and keeping every probe, scope trace, LED, display, meter,
 * inspector readout, and current-flow animation live.
 *
 * Any change to the circuit (moving/wiring/adding/deleting parts, editing any property or
 * model toggle, flipping a switch, dragging Lux/Tmp sliders, changing dt, or Reset) is
 * caught immediately by a full configuration fingerprint and wakes the live solver cleanly
 * at the exact current slot with zero time jump and zero glitch.
 */

#ifndef STEADY_H
#define STEADY_H

#include <stdbool.h>
#include <stdint.h>
#include "circuit.h"
#include "simulation.h"

typedef enum {
    STEADY_IDLE = 0,       /* Not initialized / waiting for circuit */
    STEADY_INELIGIBLE,     /* Disqualified by physics (sweep, noise, battery, MCU, etc.) */
    STEADY_OBSERVING,      /* Live solver running; watching for settled steady state */
    STEADY_LOCKED          /* Replaying verified steady-state cycle without solver steps */
} SteadyStatus;

typedef enum {
    STEADY_MODE_NONE = 0,
    STEADY_MODE_DC,        /* Constant DC equilibrium (N = 1) */
    STEADY_MODE_DRIVEN,    /* Periodic source-driven cycle (exact k * T = N * dt) */
    STEADY_MODE_AUTO_OSC   /* Settled free-running oscillator (multi-cycle phase-matched) */
} SteadyMode;

typedef struct SteadyCache {
    SteadyStatus status;
    SteadyMode mode;

    /* Configuration fingerprint that must stay identical while observing/locked. */
    uint64_t fingerprint;
    double dt;
    double ready_after;    /* Do not lock before this sim time (e.g. startup kick pulse) */
    double valid_until;    /* Auto-wake before this sim time (kick pulse or phase-slip cap) */
    double pulse_end_t;    /* End of upcoming kick pulse so observation re-arms afterwards */
    double period_rel_err; /* Fractional mismatch |k*T - N*dt| / (N*dt) for phase-slip cap */

    /* Cycle geometry (when locked or confirming). */
    int N;                 /* Number of dt samples in one cached cycle (1 for DC) */
    int phase;             /* Next sample index [0..N-1] within the cycle during replay */
    int sol_size;
    int num_comps;
    int total_terms;       /* Sum of num_terminals across circuit->components */
    int *comp_term_off;    /* Starting offset in i_term[] per component */

    /* Cached cycle display & exact per-slot wake state (allocated for N frames). */
    double *frames_sol;           /* [N * sol_size] */
    double *frames_prev_step_sol; /* [N * sol_size] */
    double *frames_older_sol;     /* [N * sol_size] */
    double *frames_iterm;         /* [N * total_terms] */
    uint8_t *frames_flags;        /* [N * num_comps] */
    ProbeRange *frames_range;     /* [N * num_probes] what the probes did in each sample, its end being time 0 */
    int num_probes;
    void *frames_sim;             /* SteadySlotSim[N], opaque in header */
    int num_wake_parts;           /* sim->num_parts at lock time */
    int num_stateful;             /* Count of parts in stateful_idx */
    int *stateful_idx;            /* [num_stateful] indices into sim->parts[] */
    void *frames_parts;           /* SteadyPartSnap[N * num_stateful], opaque in header */

    /* Shared small-signal step-control envelopes captured at cycle lock. */
    double *wake_peak;            /* [sol_size] */
    double *wake_peak_tau;        /* [sol_size] */
    double *wake_most;            /* [sol_size] */

    /* Observation while status == STEADY_OBSERVING. */
    int obs_samples;       /* Samples since looking began afresh */
    int cap_pos;           /* Next sample of the cycle that is being recorded */
    bool capturing;        /* It has settled, and one cycle is being recorded */
    bool can_start;        /* Has a part that can make a swing out of a steady supply */
    int moved_at;          /* The sample at which anything last moved, by more than rounding */

    /* What the circuit was like at the last STEADY_LOOKS cycle ends: whether it still goes anywhere. */
    double *looks;         /* [STEADY_LOOKS * look_size], a ring */
    int look_size;
    int look_count;
    double *spread;        /* [look_size] how far the looks were apart when it first seemed settled */
    int spread_at;         /* the look that was at, 0 for none */
    double *low, *high;    /* [sol_size] extremes since the last look */
    double *leap;          /* [sol_size] the most it moved from one sample to the next, for an oscillator */
    double *state_peak;    /* [ref_parts * 2] largest |cap_vc| and |trap_i_prev| since the last look */
    int ref_parts;
    double *cycle_power;   /* [ref_parts] accumulated power_dissipated over the current cycle */
    double *cycle_max_v;   /* [ref_parts] max |V| across electrolytics over the current cycle */
    int cycle_power_n;
    double *watts;         /* [ref_parts] mean power of the locked cycle: parts go on warming up while it plays */

    /* Free-running oscillators: recent samples, and what the present cycle adds up to. */
    double *ref_sol;       /* [sol_size] where the recording began */
    double *ref_state;     /* [ref_parts * 6] */
    double *cyc_mean, *cyc_square; /* [sol_size] */
    double cyc_len;        /* samples, with the fraction before the first crossing left out */
    int watch_row;         /* Matrix row (0-based) whose crossings mark the cycles */
    double watch_min, watch_max;
    int ring_cap;
    int ring_count;
    int ring_head;
    double *ring_sol;      /* [ring_cap * sol_size] */
    double *ring_state;    /* [ring_cap * ref_parts * 6] */
    int cross_hist[16];    /* Sample indices of recent upward crossings of the middle */
    double cross_alpha[16];/* Where between two samples each one was, 0 to 1 */
    int cross_count;

    /* Diagnostics / counters for tests and status reporting. */
    unsigned long locked_frames;
    unsigned long wake_count;
} SteadyCache;

void steady_init(SteadyCache *sc);
void steady_free(SteadyCache *sc);
void steady_reset(SteadyCache *sc);

/* Compute the full configuration fingerprint (topology, all user-editable props, Lux/Tmp, dt). */
uint64_t steady_fingerprint(const Circuit *circuit, const Simulation *sim);
/* The same without the step size, which a circuit does not change by */
uint64_t steady_circuit_fingerprint(const Circuit *circuit, const Simulation *sim);
/* The same of the circuit alone. It does not change when a run begins. */
uint64_t steady_sheet_fingerprint(const Circuit *circuit);
/* And of the parts inside its blocks, 0 before they are known */
uint64_t steady_blocks_fingerprint(const Simulation *sim);
/* Whether a circuit with such a part is solved all the way, always */
bool steady_always_solved(ComponentType type);

/* Inspect the circuit before a frame's step loop.
 * - Detects any config/slider/switch/topology change and wakes cleanly if locked.
 * - Evaluates eligibility when idle or after a change.
 * Returns true if the cache is currently STEADY_LOCKED and ready to replay this frame. */
bool steady_prepare_frame(SteadyCache *sc, Circuit *circuit, Simulation *sim, bool allow_steady);

/* Called after each completed live output sample (!sim->mid_sample) while STEADY_OBSERVING. */
void steady_observe_sample(SteadyCache *sc, Circuit *circuit, Simulation *sim);

/* Advance a STEADY_LOCKED simulation by `target` samples without invoking the MNA solver.
 * Updates sim->time, sim->history[], node/probe voltages, component display/inspector state,
 * terminal/wire currents, and current-flow animation identically to live stepping.
 * Returns the number of samples replayed (may stop early if valid_until is reached). */
long steady_replay(SteadyCache *sc, Circuit *circuit, Simulation *sim,
                   long target, bool show_flow, double display_dt,
                   unsigned int *flow_phase);

/* Force immediate wake-up from STEADY_LOCKED back to live solving at the exact current slot
 * and current sim->time (zero time jump, zero stale history). */
void steady_wake(SteadyCache *sc, Circuit *circuit, Simulation *sim, bool topology_changed);

static inline bool steady_is_locked(const SteadyCache *sc) {
    return sc && sc->status == STEADY_LOCKED;
}

#endif /* STEADY_H */
