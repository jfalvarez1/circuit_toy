/**
 * Circuit Playground - Advanced Analysis Implementation
 */

#include "analysis.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <float.h>
#include <stdio.h>

// Simple random number generator for Monte Carlo
static unsigned int rand_seed = 12345;
static double rand_uniform(void) {
    rand_seed = rand_seed * 1103515245 + 12345;
    return (double)(rand_seed & 0x7fffffff) / (double)0x7fffffff;
}

// Box-Muller transform for Gaussian random numbers
static double rand_gaussian(double mean, double std_dev) {
    double u1 = rand_uniform();
    double u2 = rand_uniform();
    if (u1 < 1e-10) u1 = 1e-10;
    double z = sqrt(-2.0 * log(u1)) * cos(2.0 * M_PI * u2);
    return mean + z * std_dev;
}

void analysis_init(AnalysisState *state) {
    memset(state, 0, sizeof(AnalysisState));

    state->ambient_temperature = 25.0;  // Room temperature
    state->temperature_sim_enabled = false;

    state->sweep.active = false;
    state->sweep.complete = false;

    state->monte_carlo.active = false;
    state->monte_carlo.complete = false;

    state->fft_enabled = false;
    state->fft_window_type = 1;  // Hanning window default

    // Initialize math channels
    for (int i = 0; i < MAX_PROBES; i++) {
        analysis_math_init(&state->math_channels[i]);
        state->math_values[i] = 0.0;
    }

    // Initialize persistence mode
    state->persistence_enabled = false;
    state->persistence_frames = 8;     // Default 8 frames
    state->persistence_alpha = 0.85;   // Decay factor

    state->auto_measure = true;
    state->cursors_enabled = false;

    state->cursor1.active = false;
    state->cursor2.active = false;

    state->noise_analysis_enabled = false;
}

double analysis_apply_temperature(double base_value, double tempco_ppm,
                                  double ref_temp, double actual_temp) {
    // Temperature coefficient formula: R(T) = R(T0) * (1 + alpha * (T - T0))
    // where alpha = tempco_ppm / 1e6
    double delta_t = actual_temp - ref_temp;
    double alpha = tempco_ppm / 1e6;
    return base_value * (1.0 + alpha * delta_t);
}

double analysis_get_tempco(ComponentType type, int material_type) {
    switch (type) {
        case COMP_RESISTOR:
            switch (material_type) {
                case RESISTOR_CARBON:      return TEMPCO_RESISTOR_CARBON;
                case RESISTOR_METAL_FILM:  return TEMPCO_RESISTOR_METAL;
                case RESISTOR_WIREWOUND:   return TEMPCO_RESISTOR_WIREWOUND;
                case RESISTOR_THICK_FILM:  return 200;  // Typical thick film
                default: return TEMPCO_RESISTOR_CARBON;
            }
        case COMP_CAPACITOR:
            return TEMPCO_CAPACITOR_CERAMIC;
        case COMP_CAPACITOR_ELEC:
            return TEMPCO_CAPACITOR_ELECTROLYTIC;
        case COMP_DIODE:
        case COMP_LED:
        case COMP_ZENER:
        case COMP_SCHOTTKY:
            return TEMPCO_DIODE_VF;
        default:
            return 0;  // No temperature coefficient
    }
}

// Parametric sweep functions
void analysis_sweep_init(AnalysisState *state, int component_id,
                         SweepParamType param, double start, double end,
                         int num_points, bool log_scale) {
    state->sweep.active = true;
    state->sweep.component_id = component_id;
    state->sweep.param_type = param;
    state->sweep.start_value = start;
    state->sweep.end_value = end;
    state->sweep.num_points = (num_points > MAX_SWEEP_POINTS) ?
                              MAX_SWEEP_POINTS : num_points;
    state->sweep.log_scale = log_scale;
    state->sweep.num_results = 0;
    state->sweep.current_point = 0;
    state->sweep.complete = false;
}

void analysis_sweep_step(AnalysisState *state, Circuit *circuit,
                         Simulation *sim, int probe_idx) {
    if (!state->sweep.active || state->sweep.complete) return;

    ParametricSweep *sweep = &state->sweep;

    // Calculate current parameter value
    double param_val;
    if (sweep->log_scale && sweep->start_value > 0 && sweep->end_value > 0) {
        double log_start = log10(sweep->start_value);
        double log_end = log10(sweep->end_value);
        double log_val = log_start + (log_end - log_start) *
                         sweep->current_point / (sweep->num_points - 1);
        param_val = pow(10, log_val);
    } else {
        param_val = sweep->start_value +
                    (sweep->end_value - sweep->start_value) *
                    sweep->current_point / (sweep->num_points - 1);
    }

    // Store result (actual measurement would be done by caller)
    sweep->results[sweep->current_point].param_value = param_val;

    // Get measurement from simulation history
    if (sim && probe_idx >= 0 && probe_idx < MAX_PROBES) {
        double times[MAX_HISTORY], values[MAX_HISTORY];
        ProbeRange ranges[100];
        int count = simulation_get_history(sim, probe_idx, times, values, 100);
        simulation_get_ranges(sim, probe_idx, ranges, 100);

        if (count > 0) {
            double min_v = values[0], max_v = values[0];
            double sum = 0, sum_sq = 0;
            for (int i = 0; i < count; i++) {
                if (values[i] < min_v) min_v = values[i];
                if (values[i] > max_v) max_v = values[i];
                sum += values[i];
                sum_sq += values[i] * values[i];
            }
            const ProbeRange all = probe_range_over(times, values, ranges, count);
            sweep->results[sweep->current_point].output_min = all.low;
            sweep->results[sweep->current_point].output_max = all.high;
            sweep->results[sweep->current_point].output_value = (max_v + min_v) / 2;
            sweep->results[sweep->current_point].output_rms =
                sqrt(sum_sq / count);
        }
    }

    sweep->num_results = sweep->current_point + 1;
    sweep->current_point++;

    if (sweep->current_point >= sweep->num_points) {
        sweep->complete = true;
    }
}

void analysis_sweep_reset(AnalysisState *state) {
    state->sweep.active = false;
    state->sweep.complete = false;
    state->sweep.num_results = 0;
    state->sweep.current_point = 0;
}

// Monte Carlo functions
void analysis_monte_carlo_init(AnalysisState *state, int num_runs,
                               bool use_tolerance, double global_tol) {
    state->monte_carlo.active = true;
    state->monte_carlo.num_runs = (num_runs > MAX_MONTE_CARLO_RUNS) ?
                                  MAX_MONTE_CARLO_RUNS : num_runs;
    state->monte_carlo.current_run = 0;
    state->monte_carlo.use_component_tolerance = use_tolerance;
    state->monte_carlo.global_tolerance = global_tol;
    state->monte_carlo.num_results = 0;
    state->monte_carlo.complete = false;
}

/* analysis_monte_carlo_run() used to live here: a second Monte Carlo that recorded an RMS and
   never randomised anything. Nothing called it - the app runs analysis_monte_carlo_step() - so it
   was a spare implementation of the same feature that would have reported a standard deviation of
   zero, which reads as a very well designed circuit rather than as a bug. Deleted rather than
   fixed, because one of these is enough and --mc-test now holds the remaining one to the
   arithmetic of error propagation. */

static int compare_double(const void *a, const void *b) {
    double da = *(const double*)a;
    double db = *(const double*)b;
    return (da > db) - (da < db);
}

void analysis_monte_carlo_stats(AnalysisState *state) {
    MonteCarloAnalysis *mc = &state->monte_carlo;
    if (mc->num_results == 0) return;

    // Calculate mean
    double sum = 0;
    for (int i = 0; i < mc->num_results; i++) {
        sum += mc->output_values[i];
    }
    mc->mean = sum / mc->num_results;

    // Calculate standard deviation
    double sum_sq = 0;
    for (int i = 0; i < mc->num_results; i++) {
        double diff = mc->output_values[i] - mc->mean;
        sum_sq += diff * diff;
    }
    mc->std_dev = sqrt(sum_sq / mc->num_results);

    // Sort for min/max and percentiles
    double sorted[MAX_MONTE_CARLO_RUNS];
    memcpy(sorted, mc->output_values, mc->num_results * sizeof(double));
    qsort(sorted, mc->num_results, sizeof(double), compare_double);

    mc->min_val = sorted[0];
    mc->max_val = sorted[mc->num_results - 1];
    mc->percentile_1 = sorted[(int)(mc->num_results * 0.01)];
    mc->percentile_99 = sorted[(int)(mc->num_results * 0.99)];
}

void analysis_monte_carlo_reset(AnalysisState *state) {
    state->monte_carlo.active = false;
    state->monte_carlo.complete = false;
    state->monte_carlo.num_results = 0;
    state->monte_carlo.current_run = 0;
}

// ============================================
// MONTE CARLO COMPONENT VALUE MANIPULATION
// ============================================

// Helper to get primary value for a component
static double mc_get_component_value(Component *comp) {
    switch (comp->type) {
        case COMP_RESISTOR:
            return comp->props.resistor.resistance;
        case COMP_CAPACITOR:
        case COMP_CAPACITOR_ELEC:
            return comp->props.capacitor.capacitance;
        case COMP_INDUCTOR:
            return comp->props.inductor.inductance;
        case COMP_POTENTIOMETER:
            return comp->props.potentiometer.resistance;
        case COMP_DC_VOLTAGE:
            return comp->props.dc_voltage.voltage;
        case COMP_DC_CURRENT:
            return comp->props.dc_current.current;
        case COMP_DIODE:
        case COMP_SCHOTTKY:
            return comp->props.diode.is;  // Saturation current
        case COMP_ZENER:
            return comp->props.zener.vz;  // Zener voltage
        case COMP_LED:
            return comp->props.led.vf;    // Forward voltage
        case COMP_NPN_BJT: case COMP_NPN_DARLINGTON:
        case COMP_PNP_BJT: case COMP_PNP_DARLINGTON:
            return comp->props.bjt.bf;    // Beta
        case COMP_NMOS:
        case COMP_PMOS:
            return comp->props.mosfet.vth;  // Threshold voltage
        default:
            return 0.0;
    }
}

// Helper to set primary value for a component
static void mc_set_component_value(Component *comp, double value) {
    switch (comp->type) {
        case COMP_RESISTOR:
            comp->props.resistor.resistance = value;
            break;
        case COMP_CAPACITOR:
        case COMP_CAPACITOR_ELEC:
            comp->props.capacitor.capacitance = value;
            break;
        case COMP_INDUCTOR:
            comp->props.inductor.inductance = value;
            break;
        case COMP_POTENTIOMETER:
            comp->props.potentiometer.resistance = value;
            break;
        case COMP_DC_VOLTAGE:
            comp->props.dc_voltage.voltage = value;
            break;
        case COMP_DC_CURRENT:
            comp->props.dc_current.current = value;
            break;
        case COMP_DIODE:
        case COMP_SCHOTTKY:
            comp->props.diode.is = value;
            break;
        case COMP_ZENER:
            comp->props.zener.vz = value;
            break;
        case COMP_LED:
            comp->props.led.vf = value;
            break;
        case COMP_NPN_BJT: case COMP_NPN_DARLINGTON:
        case COMP_PNP_BJT: case COMP_PNP_DARLINGTON:
            comp->props.bjt.bf = value;
            break;
        case COMP_NMOS:
        case COMP_PMOS:
            comp->props.mosfet.vth = value;
            break;
        default:
            break;
    }
}

// Check if component should participate in Monte Carlo
static bool mc_component_has_value(ComponentType type) {
    switch (type) {
        case COMP_RESISTOR:
        case COMP_CAPACITOR:
        case COMP_CAPACITOR_ELEC:
        case COMP_INDUCTOR:
        case COMP_POTENTIOMETER:
        case COMP_DC_VOLTAGE:
        case COMP_DC_CURRENT:
        case COMP_DIODE:
        case COMP_SCHOTTKY:
        case COMP_ZENER:
        case COMP_LED:
        case COMP_NPN_BJT: case COMP_NPN_DARLINGTON:
        case COMP_PNP_BJT: case COMP_PNP_DARLINGTON:
        case COMP_NMOS:
        case COMP_PMOS:
            return true;
        default:
            return false;
    }
}

void analysis_mc_backup_values(Circuit *circuit, MCBackup *backup) {
    if (!circuit || !backup) return;

    backup->num_backed_up = 0;
    for (int i = 0; i < circuit->num_components && i < MAX_COMPONENTS; i++) {
        Component *comp = circuit->components[i];
        if (!comp) continue;

        if (mc_component_has_value(comp->type)) {
            backup->values[i] = mc_get_component_value(comp);
        } else {
            backup->values[i] = 0.0;
        }
        backup->num_backed_up = i + 1;
    }
}

void analysis_mc_restore_values(Circuit *circuit, MCBackup *backup) {
    if (!circuit || !backup) return;

    for (int i = 0; i < backup->num_backed_up && i < circuit->num_components; i++) {
        Component *comp = circuit->components[i];
        if (!comp) continue;

        if (mc_component_has_value(comp->type)) {
            mc_set_component_value(comp, backup->values[i]);
        }
    }
}

void analysis_mc_randomize_values(Circuit *circuit, double tolerance_pct) {
    if (!circuit) return;

    // Standard deviation for Gaussian distribution
    // For ±tolerance%, we use 3-sigma = tolerance, so sigma = tolerance/3
    double sigma_factor = tolerance_pct / 100.0 / 3.0;

    for (int i = 0; i < circuit->num_components; i++) {
        Component *comp = circuit->components[i];
        if (!comp) continue;

        if (mc_component_has_value(comp->type)) {
            double base_value = mc_get_component_value(comp);
            if (base_value == 0.0) continue;

            // Apply Gaussian variation
            double variation = rand_gaussian(1.0, sigma_factor);
            double new_value = base_value * variation;

            // Ensure positive values for passive components
            if (new_value < 0) new_value = fabs(new_value);

            mc_set_component_value(comp, new_value);
        }
    }
}

bool analysis_monte_carlo_step(AnalysisState *state, Circuit *circuit,
                               Simulation *sim, int probe_idx, MCBackup *backup) {
    if (!state || !circuit || !sim || !backup) return true;

    MonteCarloAnalysis *mc = &state->monte_carlo;

    if (!mc->active || mc->complete) return true;

    // First run: backup original values
    if (mc->current_run == 0) {
        analysis_mc_backup_values(circuit, backup);
    }

    // Restore original values before applying new random variation
    analysis_mc_restore_values(circuit, backup);

    // Apply random variation
    analysis_mc_randomize_values(circuit, mc->global_tolerance);

    // Reset simulation state for clean DC analysis
    simulation_reset(sim);

    // Run DC analysis to get steady-state operating point
    if (!simulation_dc_analysis(sim)) {
        // DC analysis failed, record zero or skip
        mc->output_values[mc->current_run] = 0.0;
    } else {
        // Get the voltage at the probe node
        if (probe_idx >= 0 && probe_idx < circuit->num_probes) {
            mc->output_values[mc->current_run] = circuit->probes[probe_idx].voltage;
        } else if (circuit->num_probes > 0) {
            // Use first probe if index invalid
            mc->output_values[mc->current_run] = circuit->probes[0].voltage;
        } else {
            // No probes, try to get a meaningful voltage
            mc->output_values[mc->current_run] = 0.0;
        }
    }

    mc->num_results = mc->current_run + 1;
    mc->current_run++;

    // Check if complete
    if (mc->current_run >= mc->num_runs) {
        mc->complete = true;

        // Restore original values
        analysis_mc_restore_values(circuit, backup);

        // Calculate statistics
        analysis_monte_carlo_stats(state);

        // Reset simulation back to normal
        simulation_reset(sim);

        return true;  // Complete
    }

    return false;  // Not complete, more runs needed
}

// FFT functions
void analysis_fft_window(double *samples, int num_samples, int window_type) {
    for (int i = 0; i < num_samples; i++) {
        double w = 1.0;
        double n = (double)i / (num_samples - 1);

        switch (window_type) {
            case 0:  // Rectangular
                w = 1.0;
                break;
            case 1:  // Hanning
                w = 0.5 * (1.0 - cos(2.0 * M_PI * n));
                break;
            case 2:  // Hamming
                w = 0.54 - 0.46 * cos(2.0 * M_PI * n);
                break;
            case 3:  // Blackman
                w = 0.42 - 0.5 * cos(2.0 * M_PI * n) +
                    0.08 * cos(4.0 * M_PI * n);
                break;
        }
        samples[i] *= w;
    }
}

// ============================================================================
// COOLEY-TUKEY RADIX-2 FFT - O(n log n) implementation
// ~100x faster than DFT for N=1024 (10,240 vs 1,048,576 operations)
// ============================================================================

// Pre-computed twiddle factors for FFT (computed once, reused)
static double fft_cos_table[FFT_SIZE];
static double fft_sin_table[FFT_SIZE];
static int fft_tables_initialized = 0;

// Bit-reversal permutation lookup table
static int fft_bit_rev[FFT_SIZE];

// Initialize FFT lookup tables (called once)
static void fft_init_tables(void) {
    if (fft_tables_initialized) return;

    int N = FFT_SIZE;

    // Pre-compute twiddle factors: W_N^k = e^(-2*pi*i*k/N) = cos - i*sin
    for (int k = 0; k < N; k++) {
        double angle = -2.0 * M_PI * k / N;
        fft_cos_table[k] = cos(angle);
        fft_sin_table[k] = sin(angle);
    }

    // Pre-compute bit-reversal indices
    int log2N = 0;
    for (int temp = N; temp > 1; temp >>= 1) log2N++;

    for (int i = 0; i < N; i++) {
        int rev = 0;
        int x = i;
        for (int j = 0; j < log2N; j++) {
            rev = (rev << 1) | (x & 1);
            x >>= 1;
        }
        fft_bit_rev[i] = rev;
    }

    fft_tables_initialized = 1;
}

// In-place Cooley-Tukey radix-2 decimation-in-time FFT
// real[] and imag[] must be arrays of size N (power of 2)
static void fft_transform(double *real, double *imag, int N) {
    // Ensure lookup tables are ready
    fft_init_tables();

    // Bit-reversal permutation
    for (int i = 0; i < N; i++) {
        int j = fft_bit_rev[i];
        if (i < j) {
            // Swap real[i] and real[j]
            double temp = real[i];
            real[i] = real[j];
            real[j] = temp;
            // Swap imag[i] and imag[j]
            temp = imag[i];
            imag[i] = imag[j];
            imag[j] = temp;
        }
    }

    // Cooley-Tukey iterative FFT
    for (int size = 2; size <= N; size *= 2) {
        int halfsize = size / 2;
        int step = N / size;  // Twiddle factor step

        for (int i = 0; i < N; i += size) {
            int k = 0;  // Twiddle index
            for (int j = i; j < i + halfsize; j++) {
                // Butterfly operation
                double cos_w = fft_cos_table[k];
                double sin_w = fft_sin_table[k];

                // t = W * x[j + halfsize]
                double t_re = cos_w * real[j + halfsize] - sin_w * imag[j + halfsize];
                double t_im = cos_w * imag[j + halfsize] + sin_w * real[j + halfsize];

                // x[j + halfsize] = x[j] - t
                real[j + halfsize] = real[j] - t_re;
                imag[j + halfsize] = imag[j] - t_im;

                // x[j] = x[j] + t
                real[j] += t_re;
                imag[j] += t_im;

                k += step;
            }
        }
    }
}

/* The power of the line whose middle is at `bin`, which may be between two bins: the sum over every bin within
   its reach. *middle gets its centre of power, which is where the line is. */
static double fft_line(const FFTResult *fft, double bin, double *middle) {
    int from = (int)ceil(bin - fft->reach - 1e-9), to = (int)floor(bin + fft->reach + 1e-9);
    if (from < 1) from = 1;
    if (to > fft->num_bins - 1) to = fft->num_bins - 1;
    double power = 0, moment = 0;
    for (int k = from; k <= to; k++) {
        double m = pow(10, fft->magnitude[k] / 20.0);
        power += m * m;
        moment += k * m * m;
    }
    if (middle) *middle = power > 0 ? moment / power : bin;
    return power;
}

/* Where the fundamental is: as analysis_fft_compute found it, else the strongest bin above DC */
static double fft_fundamental(const FFTResult *fft) {
    if (fft->fundamental_bin >= 1 && fft->fundamental_bin < fft->num_bins) return fft->fundamental_bin;
    int best = 1;
    for (int k = 1; k < fft->num_bins; k++)
        if (fft->magnitude[k] > fft->magnitude[best]) best = k;
    return best;
}

/* THD, SNR and the frequency from the samples themselves.

   Read off the spectrum, a tone that does not fit the record a whole number of times has a skirt, and the skirt
   reaches the bins of its own harmonics and is counted as noise: a sine with nothing else in it read 0.04 % of
   distortion with ten periods in the record, 0.9 % with four and a half, and an SNR near 40 dB. A fit has no
   skirt. The samples are taken as a constant and sines and cosines at f, 2f .. 10f, as many as lie below 0.49 of
   the sample rate, and f is the frequency at which that leaves least of them over.

   The sums of products of those sines and cosines over n even samples need no pass over the samples. Each is
   half a sum or a difference of C(m) = sum cos(m t i) and S(m) = sum sin(m t i), and those are
   sin(n a / 2) / sin(a / 2) times cos((n - 1) a / 2) and sin((n - 1) a / 2), with a = m t. One pass gives the
   sums with the samples, and a fit is the solution of at most 21 equations. */
#define FIT_HARMONICS 10
#define FIT_SIZE (2 * FIT_HARMONICS + 1)

typedef struct { const double *x; int n; double xx; } FitSamples;     /* xx: the sum of their squares */

/* What a fit with `harmonics` at `nu` cycles a sample leaves of the samples, as a sum of squares. c gets the
   constant, then a sine and a cosine for each harmonic. Negative: there is no such fit. */
static double fit_left(const FitSamples *f, double nu, int harmonics, double *c) {
    double cs[2 * FIT_HARMONICS + 1], sn[2 * FIT_HARMONICS + 1], g[FIT_SIZE][FIT_SIZE], b[FIT_SIZE];
    int size = 2 * harmonics + 1, n = f->n;
    double t = 2 * M_PI * nu;
    cs[0] = n; sn[0] = 0;
    for (int m = 1; m <= 2 * harmonics; m++) {
        double a = m * t, d = sin(a / 2);
        if (!(fabs(d) > 1e-9)) return -1;
        d = sin(n * a / 2) / d;
        cs[m] = d * cos((n - 1) * a / 2);
        sn[m] = d * sin((n - 1) * a / 2);
    }
    g[0][0] = n;
    for (int h = 1; h <= harmonics; h++) {
        g[0][2 * h - 1] = g[2 * h - 1][0] = sn[h];
        g[0][2 * h] = g[2 * h][0] = cs[h];
        for (int k = 1; k <= harmonics; k++) {
            int lo = h > k ? h - k : k - h;
            g[2 * h - 1][2 * k - 1] = .5 * (cs[lo] - cs[h + k]);                                /* sine by sine */
            g[2 * h][2 * k] = .5 * (cs[lo] + cs[h + k]);                                        /* cosine by cosine */
            g[2 * h - 1][2 * k] = g[2 * k][2 * h - 1] = .5 * (sn[h + k] + (h >= k ? sn[lo] : -sn[lo]));
        }
    }
    /* The sums with the samples. The angle turns by t from one sample to the next and is set afresh every 64;
       the harmonics follow from it by cos(h a) = 2 cos(a) cos((h - 1) a) - cos((h - 2) a), and the same for sin. */
    for (int k = 0; k < size; k++) b[k] = 0;
    double turn_c = cos(t), turn_s = sin(t), c1 = 1, s1 = 0;
    for (int i = 0; i < n; i++) {
        if (!(i & 63)) { c1 = cos(t * i); s1 = sin(t * i); }
        double x = f->x[i], c_before = 1, s_before = 0, c_at = c1, s_at = s1;
        b[0] += x;
        for (int h = 1; h <= harmonics; h++) {
            b[2 * h - 1] += x * s_at;
            b[2 * h] += x * c_at;
            double c_next = 2 * c1 * c_at - c_before, s_next = 2 * c1 * s_at - s_before;
            c_before = c_at; s_before = s_at; c_at = c_next; s_at = s_next;
        }
        double c_turned = c1 * turn_c - s1 * turn_s;
        s1 = s1 * turn_c + c1 * turn_s;
        c1 = c_turned;
    }
    /* Cholesky in place, then the two triangles */
    for (int j = 0; j < size; j++) {
        double d = g[j][j];
        for (int k = 0; k < j; k++) d -= g[j][k] * g[j][k];
        if (!(d > 1e-12 * n)) return -1;
        g[j][j] = d = sqrt(d);
        for (int i = j + 1; i < size; i++) {
            double v = g[i][j];
            for (int k = 0; k < j; k++) v -= g[i][k] * g[j][k];
            g[i][j] = v / d;
        }
    }
    for (int i = 0; i < size; i++) {
        double v = b[i];
        for (int k = 0; k < i; k++) v -= g[i][k] * c[k];
        c[i] = v / g[i][i];
    }
    for (int i = size - 1; i >= 0; i--) {
        double v = c[i];
        for (int k = i + 1; k < size; k++) v -= g[k][i] * c[k];
        c[i] = v / g[i][i];
    }
    double left = f->xx;
    for (int k = 0; k < size; k++) left -= b[k] * c[k];
    if (!isfinite(left)) return -1;
    return left > 0 ? left : 0;
}

/* The frequency at which the fit leaves least. Three points a step apart: where the parabola through them bends
   upward, has its lowest point between them and the fit there is the best of all, that point; else the best of
   the three. The step is quartered each round. False: no fit. */
static bool fit_refine(const FitSamples *f, double *nu, double step, int harmonics, int rounds) {
    double c[FIT_SIZE], mid = fit_left(f, *nu, harmonics, c);
    if (mid < 0) return false;
    for (int r = 0; r < rounds; r++, step *= .25) {
        double lo = fit_left(f, *nu - step, harmonics, c), hi = fit_left(f, *nu + step, harmonics, c);
        if (lo < 0 || hi < 0) return false;
        double bend = lo - 2 * mid + hi, move = bend > 0 ? .5 * (lo - hi) / bend : 2;
        if (fabs(move) <= 1) {
            double at = fit_left(f, *nu + move * step, harmonics, c);
            if (at < 0) return false;
            if (at <= mid && at <= lo && at <= hi) { *nu += move * step; mid = at; continue; }
        }
        if (lo < mid && lo <= hi) { *nu -= step; mid = lo; }
        else if (hi < mid) { *nu += step; mid = hi; }
    }
    return true;
}

/* THD, SNR and the fundamental of `fft` from the n samples x, whose mean has been taken off. The fundamental is
   looked for within a bin of the record of where the spectrum has it: first with the tone alone, then, from
   0.04 of a bin, with its harmonics in, which the tone alone is drawn towards when few periods are there.
   False: the readings are left to the spectrum - under one and a half periods in the record, a tone in the top
   tenth of the band, or samples that are no numbers. */
static bool fit_readings(FFTResult *fft, const double *x, int n, double sample_rate) {
    double nu = fft->fundamental_bin / FFT_SIZE, c[FIT_SIZE];           /* cycles a sample */
    if (n < 16 || !(nu > 0) || !(nu <= .45)) return false;
    FitSamples f = {x, n, 0};
    for (int i = 0; i < n; i++) f.xx += x[i] * x[i];
    if (!fit_refine(&f, &nu, .5 / n, 1, 6)) return false;
    /* with one or two periods in the record the spectrum cannot say how many: that is known only now */
    if (!(nu * n >= 1.5) || !(nu <= .45)) return false;
    int harmonics = (int)(.49 / nu);
    if (harmonics > FIT_HARMONICS) harmonics = FIT_HARMONICS;
    if (harmonics < 1) return false;
    if (harmonics > 1 && !fit_refine(&f, &nu, .04 / n, harmonics, 4)) return false;
    if (fit_left(&f, nu, harmonics, c) < 0) return false;
    double first = c[1] * c[1] + c[2] * c[2], rest = 0, noise = 0;
    if (!(first > 0)) return false;
    for (int h = 2; h <= harmonics; h++) rest += c[2 * h - 1] * c[2 * h - 1] + c[2 * h] * c[2 * h];
    /* noise is all that is not the constant or the fundamental, the harmonics too, as it is off the spectrum */
    for (int i = 0; i < n; i++) {
        double left = x[i] - c[0] - c[1] * sin(2 * M_PI * nu * i) - c[2] * cos(2 * M_PI * nu * i);
        noise += left * left;
    }
    noise /= n;
    fft->thd = 100.0 * sqrt(rest / first);
    fft->snr = noise < 1e-20 ? 100.0 : 10.0 * log10(.5 * first / noise);
    fft->fundamental_bin = nu * FFT_SIZE;
    fft->fundamental_freq = nu * sample_rate;
    return true;
}

// Optimized FFT computation using Cooley-Tukey algorithm
void analysis_fft_compute(AnalysisState *state, double *samples,
                          int num_samples, double sample_rate, int channel) {
    if (channel < 0 || channel >= MAX_PROBES) return;
    if (num_samples <= 0 || num_samples > FFT_SIZE) return;

    FFTResult *fft = &state->fft_results[channel];

    // Apply window function to windowed copy
    double windowed[FFT_SIZE];
    memcpy(windowed, samples, num_samples * sizeof(double));

    /* Subtract the mean first. Nothing removed DC, and a Hann window smears a DC term of V into
       V/2 at bin 0 and V/4 at bins +/-1 - so the fundamental search, which starts at k = 1 to
       skip DC, landed on the leakage instead. Every probe sitting on a rail (a 5 V logic node,
       a biased amplifier output) reported its fundamental as one bin, and THD and SNR were
       computed against that. A spectrum analyser removes DC before it transforms; so does this. */
    {
        double mean = 0;
        for (int i = 0; i < num_samples; i++) mean += windowed[i];
        mean /= (double)num_samples;
        for (int i = 0; i < num_samples; i++) windowed[i] -= mean;
    }
    /* the samples before any window shapes them: THD and SNR are read from these */
    double centred[FFT_SIZE];
    memcpy(centred, windowed, num_samples * sizeof(double));

    analysis_fft_window(windowed, num_samples, state->fft_window_type);

    // Zero-pad to FFT_SIZE
    for (int i = num_samples; i < FFT_SIZE; i++) {
        windowed[i] = 0;
    }

    // Prepare real and imaginary arrays for FFT
    static double fft_real[FFT_SIZE];
    static double fft_imag[FFT_SIZE];

    memcpy(fft_real, windowed, FFT_SIZE * sizeof(double));
    memset(fft_imag, 0, FFT_SIZE * sizeof(double));  // Input is real-only

    // Perform FFT transform - O(n log n)
    fft_transform(fft_real, fft_imag, FFT_SIZE);

    // Extract magnitude and phase from complex output
    int N = FFT_SIZE;
    fft->num_bins = N / 2;

    for (int k = 0; k < N / 2; k++) {
        double mag = sqrt(fft_real[k] * fft_real[k] + fft_imag[k] * fft_imag[k]) / N;
        double phase_rad = atan2(fft_imag[k], fft_real[k]);

        fft->frequency[k] = (double)k * sample_rate / N;
        fft->magnitude[k] = (mag > 1e-10) ? 20.0 * log10(mag) : -200.0;
        fft->phase[k] = phase_rad * 180.0 / M_PI;
    }

    // Find fundamental frequency (largest bin above DC, skip bin 0)
    double max_mag = -1000;
    int max_bin = 1;
    for (int k = 1; k < N / 2; k++) {
        if (fft->magnitude[k] > max_mag) {
            max_mag = fft->magnitude[k];
            max_bin = k;
        }
    }
    /* A sine that does not fit the record a whole number of times is spread over the bins of its main lobe: two
       to either side of its middle with a Hann or a Hamming window, three with Blackman, one with none, and as
       many times more as the record was padded to the length of the transform. Its power is the sum over them
       and its frequency their centre of power, so neither depends on where between two bins it falls. A
       fundamental so low that its lobe would touch DC or its own second harmonic is read from its one bin. */
    double half = state->fft_window_type == 0 ? 1 : state->fft_window_type == 3 ? 3 : 2;
    fft->reach = (int)ceil(half * FFT_SIZE / (double)num_samples);
    fft->fundamental_bin = max_bin;
    if (max_bin > 2 * fft->reach) fft_line(fft, max_bin, &fft->fundamental_bin);
    else fft->reach = 0;
    fft->fundamental_freq = fft->fundamental_bin * sample_rate / N;

    /* THD, SNR and the frequency from the samples themselves, by a fit; off the spectrum where there is too
       little to fit. */
    if (!fit_readings(fft, centred, num_samples, sample_rate)) {
        fft->thd = analysis_calculate_thd(fft);
        fft->snr = analysis_calculate_snr(fft);
    }
}

double analysis_calculate_thd(FFTResult *fft) {
    double at = fft_fundamental(fft), first = fft_line(fft, at, NULL);
    if (first < 1e-20) return 0;

    // The second to the tenth harmonic, each where it is and not at the nearest whole multiple of a bin
    double harmonics = 0;
    for (int h = 2; h <= 10; h++)
        if (h * at + fft->reach < fft->num_bins) harmonics += fft_line(fft, h * at, NULL);

    return 100.0 * sqrt(harmonics / first);
}

double analysis_calculate_snr(FFTResult *fft) {
    // The fundamental is the signal: all of its line, wherever between two bins it is
    double at = fft_fundamental(fft), signal_power = fft_line(fft, at, NULL);

    // Sum noise (everything except fundamental and nearby bins)
    double noise_power = 0;
    int exclude_width = fft->reach + 1 > 3 ? fft->reach + 1 : 3;  // Exclude bins near fundamental
    for (int k = 1; k < fft->num_bins; k++) {
        if (fabs(k - at) > exclude_width) {
            double mag_linear = pow(10, fft->magnitude[k] / 20.0);
            noise_power += mag_linear * mag_linear;
        }
    }

    if (noise_power < 1e-20) return 100.0;  // Very high SNR

    return 10.0 * log10(signal_power / noise_power);
}

// Waveform measurements
void analysis_measure_waveform(WaveformMeasurements *meas,
                               double *times, double *values, int count) {
    if (count < 2) {
        meas->valid = false;
        return;
    }

    // Min, max, peak-to-peak
    meas->v_min = values[0];
    meas->v_max = values[0];
    double sum = 0, sum_sq = 0;

    for (int i = 0; i < count; i++) {
        if (values[i] < meas->v_min) meas->v_min = values[i];
        if (values[i] > meas->v_max) meas->v_max = values[i];
        sum += values[i];
        sum_sq += values[i] * values[i];
    }

    meas->v_pp = meas->v_max - meas->v_min;
    meas->v_avg = sum / count;
    meas->v_rms = sqrt(sum_sq / count);
    meas->v_dc_offset = meas->v_avg;

    // Frequency measurement
    meas->frequency = analysis_measure_frequency(times, values, count);
    if (meas->frequency > 0) {
        meas->period = 1.0 / meas->frequency;
    } else {
        meas->period = 0;
    }

    // Rise/fall time
    analysis_measure_rise_fall_time(times, values, count,
                                    &meas->rise_time, &meas->fall_time);

    /* Duty cycle: the fraction of time above the midpoint, with the crossing intervals split
       where the crossing actually is. This used to count an interval only when BOTH its samples
       were high, which drops about half an interval at every crossing - one sample per cycle -
       and every 50 % waveform in the program read "D:49%" on the panel, on every screenshot,
       for as long as the panel has existed. --meas-test asks a synthetic square built from known
       parameters, so the 25 %% case answers 25 and not 24.8. */
    double midpoint = (meas->v_max + meas->v_min) / 2.0;
    double high_time = 0;
    for (int i = 1; i < count; i++) {
        double a = values[i-1], b = values[i], dt_iv = times[i] - times[i-1];
        if (a > midpoint && b > midpoint) high_time += dt_iv;
        else if ((a > midpoint) != (b > midpoint) && b != a) {
            double frac = (midpoint - a) / (b - a);      /* where the crossing sits, 0..1 */
            high_time += dt_iv * (a > midpoint ? frac : 1.0 - frac);
        }
    }
    double total_time = times[count-1] - times[0];
    meas->duty_cycle = (total_time > 0) ? 100.0 * high_time / total_time : 50.0;
    meas->pulse_width = high_time;

    meas->valid = true;
}

void analysis_measure_peaks(WaveformMeasurements *meas, const ProbeRange *ranges, int count) {
    if (!meas->valid || !ranges) return;
    for (int i = 0; i < count; i++) {
        if (ranges[i].low < meas->v_min) meas->v_min = ranges[i].low;
        if (ranges[i].high > meas->v_max) meas->v_max = ranges[i].high;
    }
    meas->v_pp = meas->v_max - meas->v_min;
}

double analysis_measure_frequency(double *times, double *values, int count) {
    if (count < 4) return 0;

    // Find zero crossings (or midpoint crossings)
    double midpoint = 0;
    for (int i = 0; i < count; i++) {
        midpoint += values[i];
    }
    midpoint /= count;

    // Count rising zero crossings
    int crossings = 0;
    double first_crossing = 0, second_crossing = 0, last_crossing = 0;
    double min_period = DBL_MAX, max_period = 0;

    for (int i = 1; i < count; i++) {
        if (values[i-1] < midpoint && values[i] >= midpoint) {
            // Rising edge crossing
            // Interpolate for more accuracy
            double frac = (midpoint - values[i-1]) / (values[i] - values[i-1]);
            double crossing_time = times[i-1] + frac * (times[i] - times[i-1]);

            if (crossings == 0) {
                first_crossing = crossing_time;
            } else if (crossings == 1) {
                second_crossing = crossing_time;
            } else {
                double period = crossing_time - last_crossing;
                min_period = fmin(min_period, period);
                max_period = fmax(max_period, period);
            }
            last_crossing = crossing_time;
            crossings++;
        }
    }

    if (crossings < 2) return 0;

    /* A charging transient can cross the mean long before ringing begins.
       Exclude just that first gap when at least four subsequent periods
       agree. Keep interior gaps, irregular clocks and short captures. */
    if (crossings >= 6 && min_period > 0 && max_period <= 1.1 * min_period &&
        second_crossing - first_crossing > 1.5 * max_period) {
        first_crossing = second_crossing;
        crossings--;
    }
    // Frequency = (number of cycles) / (time span)
    double time_span = last_crossing - first_crossing;
    if (time_span <= 0) return 0;

    return (crossings - 1) / time_span;
}

double analysis_measure_rms(double *values, int count) {
    if (count <= 0) return 0;

    double sum_sq = 0;
    for (int i = 0; i < count; i++) {
        sum_sq += values[i] * values[i];
    }
    return sqrt(sum_sq / count);
}

double analysis_measure_phase(double *times1, double *values1,
                              double *times2, double *values2, int count) {
    if (count < 4) return 0;

    // Find first rising zero crossing of each signal
    double mid1 = 0, mid2 = 0;
    for (int i = 0; i < count; i++) {
        mid1 += values1[i];
        mid2 += values2[i];
    }
    mid1 /= count;
    mid2 /= count;

    double cross1 = -1, cross2 = -1;

    for (int i = 1; i < count && (cross1 < 0 || cross2 < 0); i++) {
        if (cross1 < 0 && values1[i-1] < mid1 && values1[i] >= mid1) {
            double frac = (mid1 - values1[i-1]) / (values1[i] - values1[i-1]);
            cross1 = times1[i-1] + frac * (times1[i] - times1[i-1]);
        }
        if (cross2 < 0 && values2[i-1] < mid2 && values2[i] >= mid2) {
            double frac = (mid2 - values2[i-1]) / (values2[i] - values2[i-1]);
            cross2 = times2[i-1] + frac * (times2[i] - times2[i-1]);
        }
    }

    if (cross1 < 0 || cross2 < 0) return 0;

    // Measure frequency to convert time difference to phase
    double freq = analysis_measure_frequency(times1, values1, count);
    if (freq <= 0) return 0;

    double period = 1.0 / freq;
    double time_diff = cross2 - cross1;

    // Normalize to -180 to +180 degrees
    double phase = 360.0 * time_diff / period;
    while (phase > 180) phase -= 360;
    while (phase < -180) phase += 360;

    return phase;
}

void analysis_measure_rise_fall_time(double *times, double *values, int count,
                                     double *rise_time, double *fall_time) {
    *rise_time = 0;
    *fall_time = 0;

    if (count < 4) return;

    // Find min and max
    double v_min = values[0], v_max = values[0];
    for (int i = 0; i < count; i++) {
        if (values[i] < v_min) v_min = values[i];
        if (values[i] > v_max) v_max = values[i];
    }

    double v_10 = v_min + 0.1 * (v_max - v_min);
    double v_90 = v_min + 0.9 * (v_max - v_min);

    /* A partial excursion that returns through the starting threshold
       cannot supply the beginning of a later edge. Track each direction
       independently, including records with negative pre-trigger times. */
    for (int dir = 0; dir < 2; dir++) {
        double sign = dir ? -1.0 : 1.0;
        double start = dir ? -v_90 : v_10;
        double finish = dir ? -v_10 : v_90;
        bool armed = false;
        double begin = 0;
        for (int i = 1; i < count; i++) {
            double a = sign * values[i-1], b = sign * values[i];
            if (b < start) armed = false;
            if (b <= a) continue;
            double dt = times[i] - times[i-1];
            if (a < start && b >= start) {
                begin = times[i-1] + dt * (start - a) / (b - a);
                armed = true;
            }
            if (armed && a < finish && b >= finish) {
                double end = times[i-1] + dt * (finish - a) / (b - a);
                if (dir) *fall_time = end - begin;
                else *rise_time = end - begin;
                break;
            }
        }
    }
}

// Cursor functions
double analysis_cursor_delta_time(AnalysisState *state) {
    if (!state->cursor1.active || !state->cursor2.active) return 0;
    return state->cursor2.time - state->cursor1.time;
}

double analysis_cursor_delta_value(AnalysisState *state) {
    if (!state->cursor1.active || !state->cursor2.active) return 0;
    return state->cursor2.value - state->cursor1.value;
}

double analysis_cursor_frequency(AnalysisState *state) {
    double dt = analysis_cursor_delta_time(state);
    if (fabs(dt) < 1e-12) return 0;
    return 1.0 / fabs(dt);
}

// Noise analysis
double analysis_estimate_noise_floor(double *values, int count) {
    if (count < 10) return 0;

    // Use median absolute deviation for robust noise estimation
    // First, compute differences (approximates derivative/noise)
    double diffs[MAX_HISTORY];
    for (int i = 1; i < count && i < MAX_HISTORY; i++) {
        diffs[i-1] = fabs(values[i] - values[i-1]);
    }
    int num_diffs = count - 1;
    if (num_diffs > MAX_HISTORY - 1) num_diffs = MAX_HISTORY - 1;

    // Sort to find median
    qsort(diffs, num_diffs, sizeof(double), compare_double);
    double median_diff = diffs[num_diffs / 2];

    // MAD-based noise estimate (scaled by 1.4826 for Gaussian)
    double noise_rms = median_diff * 1.4826 / sqrt(2.0);

    // Convert to dBV
    if (noise_rms < 1e-12) return -240;
    return 20.0 * log10(noise_rms);
}

double analysis_calculate_snr_from_signal(double *signal, double *noise, int count) {
    if (count <= 0) return 0;

    double signal_power = 0, noise_power = 0;
    for (int i = 0; i < count; i++) {
        signal_power += signal[i] * signal[i];
        noise_power += noise[i] * noise[i];
    }

    if (noise_power < 1e-20) return 100.0;
    return 10.0 * log10(signal_power / noise_power);
}

// ============================================
// MATH CHANNEL OPERATIONS
// ============================================

void analysis_math_init(MathChannel *math) {
    math->enabled = false;
    math->operation = MATH_NONE;
    math->source_a = 0;
    math->source_b = 1;
    math->scale = 1.0;
    math->offset = 0.0;
    math->integral_value = 0.0;
}

double analysis_math_compute(MathChannel *math, double val_a, double val_b,
                             double prev_val_a, double dt) {
    if (!math->enabled) return 0.0;

    double result = 0.0;

    switch (math->operation) {
        case MATH_NONE:
            result = val_a;
            break;

        case MATH_ADD:
            result = val_a + val_b;
            break;

        case MATH_SUBTRACT:
            result = val_a - val_b;
            break;

        case MATH_MULTIPLY:
            result = val_a * val_b;
            break;

        case MATH_DIVIDE:
            result = (fabs(val_b) > 1e-12) ? val_a / val_b : 0.0;
            break;

        case MATH_DERIVATIVE:
            // dA/dt - numerical derivative
            result = (dt > 1e-15) ? (val_a - prev_val_a) / dt : 0.0;
            break;

        case MATH_INTEGRAL:
            // Trapezoidal integration
            math->integral_value += 0.5 * (val_a + prev_val_a) * dt;
            result = math->integral_value;
            break;

        case MATH_ABS:
            result = fabs(val_a);
            break;

        case MATH_INVERT:
            result = -val_a;
            break;

        case MATH_LOG:
            result = (fabs(val_a) > 1e-12) ? log10(fabs(val_a)) : -12.0;
            break;

        case MATH_SQRT:
            result = (val_a >= 0) ? sqrt(val_a) : -sqrt(-val_a);
            break;

        default:
            result = val_a;
            break;
    }

    return result * math->scale + math->offset;
}

void analysis_math_update_all(AnalysisState *state, double *channel_values,
                              double *prev_values, double dt) {
    for (int i = 0; i < MAX_PROBES; i++) {
        MathChannel *math = &state->math_channels[i];
        if (!math->enabled) {
            state->math_values[i] = 0.0;
            continue;
        }

        int src_a = math->source_a;
        int src_b = math->source_b;

        // Bounds check
        if (src_a < 0 || src_a >= MAX_PROBES) src_a = 0;
        if (src_b < 0 || src_b >= MAX_PROBES) src_b = 0;

        double val_a = channel_values[src_a];
        double val_b = channel_values[src_b];
        double prev_a = prev_values ? prev_values[src_a] : val_a;

        state->math_values[i] = analysis_math_compute(math, val_a, val_b, prev_a, dt);
    }
}

// ============================================
// ENHANCED CURSOR MEASUREMENTS
// ============================================

double analysis_cursor_slew_rate(AnalysisState *state) {
    // Slew rate = dV/dt between cursors (V/s)
    double dt = analysis_cursor_delta_time(state);
    double dv = analysis_cursor_delta_value(state);

    if (fabs(dt) < 1e-15) return 0.0;
    return dv / dt;
}

// ============================================
// CSV EXPORT FUNCTIONS
// ============================================

bool analysis_export_csv(const char *filename, double *times,
                         double values[][1024], int num_channels, int num_points) {
    if (!filename || !times || num_channels <= 0 || num_points <= 0) {
        return false;
    }

    FILE *fp = fopen(filename, "w");
    if (!fp) return false;

    // Write header
    fprintf(fp, "Time(s)");
    for (int ch = 0; ch < num_channels; ch++) {
        fprintf(fp, ",CH%d(V)", ch + 1);
    }
    fprintf(fp, "\n");

    // Write data rows
    for (int i = 0; i < num_points; i++) {
        fprintf(fp, "%.9e", times[i]);
        for (int ch = 0; ch < num_channels; ch++) {
            fprintf(fp, ",%.9e", values[ch][i]);
        }
        fprintf(fp, "\n");
    }

    fclose(fp);
    return true;
}

bool analysis_export_measurements_csv(const char *filename,
                                      WaveformMeasurements *meas, int num_channels) {
    if (!filename || !meas || num_channels <= 0) {
        return false;
    }

    FILE *fp = fopen(filename, "w");
    if (!fp) return false;

    // Write header
    fprintf(fp, "Channel,Vmin(V),Vmax(V),Vpp(V),Vavg(V),Vrms(V),Freq(Hz),Period(s),RiseTime(s),FallTime(s),DutyCycle(%%)\n");

    // Write measurements for each channel
    for (int ch = 0; ch < num_channels; ch++) {
        if (!meas[ch].valid) continue;

        fprintf(fp, "CH%d,%.6e,%.6e,%.6e,%.6e,%.6e,%.6e,%.6e,%.6e,%.6e,%.2f\n",
                ch + 1,
                meas[ch].v_min,
                meas[ch].v_max,
                meas[ch].v_pp,
                meas[ch].v_avg,
                meas[ch].v_rms,
                meas[ch].frequency,
                meas[ch].period,
                meas[ch].rise_time,
                meas[ch].fall_time,
                meas[ch].duty_cycle);
    }

    fclose(fp);
    return true;
}
