/**
 * Circuit Playground - Component Definitions
 */

#ifndef COMPONENT_H
#define COMPONENT_H

#include "types.h"
#include "bsim3.h"
#include "matrix.h"
#include "formula.h"
#include "veriloga.h"

// Maximum terminals per component
#define MAX_TERMINALS 128
#define BURNED_SIEMENS 1e-12     // A part that burned is open, but does not leave a singular matrix

#define THERMAL_POLES 4
typedef struct {
    double r, c;      // Foster section (K/W, J/K), zero pair ends the chain
} ThermalPole;

/* The programmable block: fourteen I/O pins and a ground, which is fifteen terminals and fits
   MAX_TERMINALS. D2..D13 and A0..A1 - D0 and D1 are left off because on the board they are the
   serial port, and every sketch that uses Serial would fight whatever was wired to them. */
#define MCU_PINS     15
#define MCU_GND_PIN  14
#define MCU_SRC_MAX  1024
/* Programmable blocks on one sheet. More than a handful is a different program than this. */
#define MCU_MAX_BLOCKS 8

// Terminal definition
typedef struct {
    float dx;      // Offset from component center
    float dy;
    char name[8];  // Terminal name (e.g., "+", "-", "B", "C", "E")
} TerminalDef;

// Component properties union
typedef union {
    // DC Voltage Source
    struct {
        double voltage;         // Output voltage (V)
        double r_series;        // Internal series resistance (Ohm), default: 0.001
        bool ideal;             // Ideal mode (zero internal resistance)
        SweepConfig voltage_sweep;  // Voltage sweep (stepped or ramped)
    } dc_voltage;

    // AC Voltage Source
    struct {
        double amplitude;       // Peak amplitude (V)
        double frequency;       // Frequency (Hz)
        double phase;           // Phase (degrees)
        double offset;          // DC offset (V)
        double r_series;        // Internal series resistance (Ohm), default: 0.001
        bool ideal;             // Ideal mode (zero internal resistance)
        SweepConfig amplitude_sweep;   // Amplitude sweep
        SweepConfig frequency_sweep;   // Frequency sweep
        double hz_per_volt;     // VCO tuning slope
        double ac_magnitude;    // Explicit small-signal drive, independent of the sine
        bool has_ac_magnitude;  // AC 0 suppresses this drive, omission uses amplitude
    } ac_voltage;

    // DC Current Source
    struct {
        double current;         // Output current (A)
        double r_parallel;      // Internal parallel resistance (Ohm), default: 1e9
        bool ideal;             // Ideal mode (infinite internal resistance)
        SweepConfig current_sweep;  // Current sweep (stepped or ramped)
    } dc_current;

    // Resistor
    struct {
        double resistance;      // Resistance (Ohm)
        double tolerance;       // Tolerance (%)
        double power_rating;    // Max power dissipation (W)
        bool high_power;        // HP load: box symbol, no thermal warning (power-system loads, fault resistors)
        double power_dissipated; // Current power dissipation (W)
        double temp_coeff;      // Temperature coefficient (ppm/°C), default: 100
        double temp;            // Operating temperature (°C), default: 25
        bool ideal;             // Ideal mode (no temperature effects)
    } resistor;

    // Capacitor
    struct {
        double capacitance;     // Capacitance (F)
        double voltage;         // Initial condition: the voltage the capacitor starts the run at
                                // (0 = start from the operating point, which is the usual case).
                                // A switching converter started from a flat capacitor rings for
                                // milliseconds before it means anything; this is how a template
                                // says "start it where it will settle".
        double esr;             // Equivalent Series Resistance (Ohm), default: 0.01
        double esl;             // Equivalent Series Inductance (H), default: 1e-9
        double leakage;         // Leakage resistance (Ohm), default: 1e9
        double v_half;          // DC bias at which the capacitance has halved (0 = no bias loss,
                                // which is right for C0G/NP0; a 6.3 V X5R halves near 2 V)
        bool ideal;             // Ideal mode (no parasitics)
        bool force_zero;        // Explicit zero initial voltage instead of free DC bias
        bool neutral_plates;    // Start isolated conductor at zero net charge
        bool trapezoidal;       // Optional lossless integration for high-Q networks
        bool smooth_bias;       // Rounded knee, with the same half-capacitance voltage
        double loss_r[3], loss_hz[3]; // Series dielectric relaxation sections (R || C)
    } capacitor;

    // Electrolytic Capacitor
    struct {
        double capacitance;     // Capacitance (F)
        double voltage;         // Current voltage (state variable)
        double max_voltage;     // Voltage rating (V)
        double esr;             // ESR (Ohm), typically higher than film caps
        double leakage;         // Leakage resistance (Ohm)
        bool ideal;             // Ideal mode
    } capacitor_elec;

    // Inductor
    struct {
        double inductance;      // Inductance (H)
        double current;         // Current (state variable)
        double dcr;             // DC resistance (Ohm), default: 0.1
        double reserved;        // Legacy files stored an unused 1 Mohm placeholder here
        double i_sat;           // A at 30% loss of incremental L, zero disables saturation
        bool ideal;             // Ideal mode (no DCR, no saturation)
        bool zero_start;        // Force I(0) = 0 when precharging an LC tank
        bool trapezoidal;       // Same integration rule as the tank capacitor
        double sat_floor;       // Fraction of L0 in deep saturation, 0 selects the generic curve
        double r_parallel;      // Core loss resistance behind DCR (ohm), zero disables
        double i_coerc;         // Central play half-width (A), zero disables hysteresis
    } inductor;

    // Standard Diode
    struct {
        double is;              // Saturation current (A)
        double vt;              // Thermal voltage (V), ~0.026 at room temp
        double n;               // Ideality factor
        double bv;              // Reverse breakdown voltage (V), default: 100
        double ibv;             // Current at breakdown (A), default: 1e-10
        double cjo;             // Zero-bias junction capacitance (F), default: 1e-12
        bool ideal;             // Ideal mode (simple Vf drop)
        double vj, grading;     // Junction potential and grading coefficient
        double tt;              // Forward transit time (s), zero disables diffusion charge

        /* What a SPICE model card adds. Zero leaves each one out. */
        double vbr, ibr, nbr;   // BV, IBV and NBV - breakdown voltage, the current there, its slope
        double ikf;             // IKF - current above which the slope halves (A)
        double isr, nr;         // ISR, NR - recombination current (A) and its slope
        double eg, xti;         // EG, XTI - band gap (eV) and exponent of IS with temperature
        double tnom;            // TNOM - temperature the values were taken at (K), zero: IS holds at any
        double ibl, nbl;        // IBVL, NBVL - a second, softer breakdown below the first (A, slope)
        double tbv1, tbv2;      // TBV1, TBV2 - how BV moves with temperature (1/K, 1/K^2)
        double t_abs;           // T_ABS - stays at this temperature (K), zero: at the circuit's

        double light;           // Photodiode: what full light drives out of its anode (A)
        double tunnel[5];       // Tunnel diode: TUNNEL_IP to TUNNEL_VF
        double watts;           // What it can turn into heat at 25 C (W), zero: half a watt, a small glass diode
        double kf, af;          // KF, AF - flicker noise KF I^AF / f, zero for AF means 1
    } diode;

    // Zener Diode
    struct {
        double is;              // Saturation current (A)
        double vt;              // Thermal voltage (V)
        double n;               // Ideality factor
        double vz;              // Zener breakdown voltage (V)
        double rz;              // Zener impedance (Ohm), default: 5
        double iz_test;         // Test current for Vz (A), default: 5e-3
        bool ideal;             // Ideal mode (perfect clamping at Vz)
        bool series_breakdown;  // Netlist BV and RZ describe a junction plus series resistance
    } zener;

    // Schottky Diode
    struct {
        double is;              // Saturation current (A) - typically higher than Si
        double vt;              // Thermal voltage (V)
        double n;               // Ideality factor - typically 1.0-1.1
        double vf;              // Typical forward voltage (V), default: 0.3
        double cjo;             // Junction capacitance (F)
        bool ideal;             // Ideal mode
        double bv, ibv;         // Reverse breakdown voltage (V, sheet minimum) and test current at bv (A), zero disables
    } schottky;

    // LED
    struct {
        double is;              // Saturation current (A) as fitted when placed. The solver fits its own from vf
        double vt;              // Thermal voltage (V)
        double n;               // Ideality factor
        double vf;              // Forward voltage (V) at 20 mA and 25 C
        double max_current;     // Maximum forward current (A)
        double wavelength;      // Wavelength (nm) for color
        double current;         // Actual current (calculated)
        bool ideal;             // Ideal mode (fixed Vf drop)
        int color;              // Color index: 0=Red, 1=Green, 2=Blue, 3=Yellow, 4=Orange, 5=White
    } led;
    // BJT transistor (NPN/PNP) - Gummel-Poon model parameters
    struct {
        // Basic DC parameters
        double bf;         // BF - Forward current gain (beta), default: 100
        double is;         // IS - Saturation current (A), default: 1e-14
        double vaf;        // VAF - Forward Early voltage (V), default: 100
        double nf;         // NF - Forward emission coefficient, default: 1.0

        // Reverse parameters
        double br;         // BR - Reverse current gain, default: 1.0
        double var;        // VAR - Reverse Early voltage (V), default: 100
        double nr;         // NR - Reverse emission coefficient, default: 1.0

        // Leakage currents
        double ise;        // ISE - B-E leakage saturation current (A), default: 0
        double isc;        // ISC - B-C leakage saturation current (A), default: 0

        /* Charge storage. Without these a transistor has no frequency limit at all: f_T is
           infinite, a common-emitter stage holds its midband gain to a gigahertz, and the
           Miller effect - which is a whole lesson on its own - cannot be demonstrated because
           there is no C_bc to multiply. TF is what sets f_T (f_T = 1/(2 pi TF) at high current);
           CJE and CJC are the depletion capacitances that dominate at low current and at
           reverse bias. Zero by default, so a part that has not been given a data sheet
           behaves exactly as it did before. */
        double tf;         // TF  - Forward transit time (s), default: 0 (no charge storage)
        double tr;         // TR  - Reverse transit time (s), default: 0
        double cje;        // CJE - B-E zero-bias depletion capacitance (F), default: 0
        double cjc;        // CJC - B-C zero-bias depletion capacitance (F), default: 0
        double vje;        // VJE - B-E junction potential (V), default: 0.75
        double vjc;        // VJC - B-C junction potential (V), default: 0.75

        // Temperature
        double temp;       // Operating temperature (K), default: 300

        /* Live operating point, written by the stamp and read by the properties panel and the
           bias warning. A small-signal answer taken about a transistor that is saturated or cut
           off is not a small answer, it is a wrong one, and nothing in a waveform says so. */
        double op_vbe, op_vce, op_ic, op_ib, op_gm;
        int op_region;     // 0 cutoff, 1 active, 2 saturated, 3 reverse-active

        // Mode
        bool ideal;        // Use ideal (simplified) model, default: true

        /* Saved circuits hold this struct as bytes. v3.35.0 files end here with zeros after,
           so add new fields below, where zero must keep the earlier behaviour. */
        double rb;         // Base spreading resistance in ohms, zero for a direct junction
        double ikf, ikr;   // Forward and reverse gain roll-off currents (A), zero disables
        double power_rating; // Watts at 25 C. Zero keeps the bench default, negative means no package.
        double fixed_vt;     // Thermal voltage of a simplified fixed-temperature model (V)
        double op_heat, op_base_heat; // Resistive loss in the whole device and in its base path (W)
        double rc;         // Collector resistance in ohms, used only with rb
        double mjc;        // MJC - B-C grading coefficient, zero means 0.33
        double xti;        // XTI - saturation current exponent, zero means 3
        double xtb;        // XTB - current gain exponent, default: 0
        double ne, nc;     // NE, NC - slopes of ISE and ISC, zero means 2 NF and 2 NR
        double var_rev;    // VAR - reverse Early voltage (V), zero disables
        double mje;        // MJE - B-E grading coefficient, zero means 0.33
        double rbm;        // RBM - what is left of RB at high current (ohm), zero means all of it
        double xtf, vtf, itf; // XTF, VTF, ITF - rise of TF with current and collector voltage
        double eg;         // EG - band gap (eV), zero means 1.11
        double tnom;       // TNOM - temperature the values were taken at (K), zero means 298.15
        double irb;        // IRB - base current at which RB is halfway to RBM (A), zero: RB follows the base charge
        double nk;         // NK - exponent of the high-current knee, zero means 0.5
        double op_rb;      // RB at the last solve (ohm), for the loss in it
        double bv_ebo;     // Emitter-base reverse breakdown voltage (V, sheet minimum), zero disables
        double bv_cbo;     // Collector-base reverse breakdown voltage (V, sheet minimum), zero disables
        double ib_cbo;     // Collector-base breakdown test current at bv_cbo (A), zero uses 10 uA
        double av_n;       // Collector-junction avalanche exponent n, fixed by (M - 1) * beta(1 mA) = 1 at V_(BR)CEO
        double kf, af;     // KF, AF - flicker noise KF Ib^AF / f in the base, zero for AF means 1
    } bjt;

    // MOSFET transistor (NMOS/PMOS) - Level 1 SPICE model parameters
    struct {
        // Basic parameters
        double vth;        // VTO - Threshold voltage (V), NMOS: 0.7, PMOS: -0.7
        double kp;         // KP - Transconductance parameter (A/V²), default: 110e-6
        double lambda;     // LAMBDA - Channel length modulation (1/V), default: 0.04

        // Physical dimensions
        double w;          // W - Channel width (m), default: 10e-6
        double l;          // L - Channel length (m), default: 1e-6
        double tox;        // TOX - Gate oxide thickness (m), default: 10e-9

        // Body effect parameters
        double gamma;      // GAMMA - Body effect coefficient (V^0.5), default: 0.4
        double phi;        // PHI - Surface potential (V), default: 0.65
        double nsub;       // NSUB - Substrate doping (1/cm³), default: 1e15

        // Gate capacitance parameters
        double cgso;       // CGSO - Gate-source overlap capacitance (F/m), default: 1e-10
        double cgdo;       // CGDO - Gate-drain overlap capacitance (F/m), default: 1e-10
        double cgbo;       // CGBO - Gate-body overlap capacitance (F/m), default: 1e-10
        double cj;         // CJ - Junction capacitance (F/m²), default: 1e-4

        // State variables for capacitor integration
        // Operating point, refreshed every solve so the properties panel can show it
        double op_vgs, op_vds, op_id, op_gm;   // V, V, A, A/V
        int op_region;          // 0 cutoff, 1 triode, 2 saturation
        double vgs_prev;   // Previous Vgs for capacitor integration
        double vgd_prev;   // Previous Vgd for capacitor integration
        double i_cgs;      // Gate-source capacitor current
        double i_cgd;      // Gate-drain capacitor current

        // Temperature
        double temp;       // Operating temperature (K), default: 300

        // Mode
        bool ideal;        // Use ideal (simplified) model, default: true
        bool source_on_top; // Mirror the symbol vertically before rotation, preserving D/S pin IDs
        bool external_gate_caps; // Suppress intrinsic gate charge when only explicit caps are wanted
        bool fixed_gate_caps;   // Fixed Cgs and Cgd instead of the geometry model
        double cgs, cgd, cds;   // Lumped terminal capacitances in F
        double op_vov;          // Channel overdrive after temperature and direction
        double cgd0, vgd;       // Zero-bias Cgd (F) and reverse voltage scale (V)
        double cds0, vds;       // Zero-bias Cds (F) and drain voltage scale (V)
        double rd, rd_tc;       // Series drain resistance (ohm), temperature coefficient (1/K)
        double body_rs, body_tt; // Body diode series resistance (ohm) and transit time (s)
        ThermalPole poles[THERMAL_POLES]; // First pair keeps the original RTH/CTH file layout
        double tnom;            // TNOM - temperature the values were taken at (K), zero means 298.15
        double soft;            // KSUBTHRES - the channel fades out over this many volts below VTH, zero: it stops
        double mtriode;         // MTRIODE - scales V_DS in the triode region, zero means 1
        double cgd_a;           // A - Cgd follows tanh and atan of A V_GD between CGD and CGD0 (1/V), zero: it does not
        double vth_tc;          // VTOTC, less the usual -2 mV/K (V/K)
        double theta;           // THETA - KP falls to KP / (1 + THETA Vov) (1/V)
        double t_abs;           // T_ABS - stays at this temperature (K), zero: at the circuit's
        double v_sat;           // VSATL - carriers reach their top speed with this across the channel (V), zero: never
        double body_factor;     // FBODY - the channel charge falls by 1 + this along the channel, in LEVEL 3
        double feedback;        // SIGMA - VTH falls by this per volt of V_DS
        bool depletes;          // GAMMA was given - below threshold the gate charges the depletion layer it stands for
        double body_is;         // Body diode saturation current at 25 C (A), zero keeps the 1e-13 A power-device default
        double bv, bv_tc;       // The body diode breaks down with this from drain to source at 25 C (V), and by this more for each K; zero: never
        double kf, af;          // KF, AF - flicker noise KF gm^2 / (Cox W L f^AF), zero for AF means 1
    } mosfet;

    // MOSFET with a BSIM3 model card
    struct {
        double w, l;            // Channel as drawn (m)
        double many;            // This many side by side
        bool pmos;
        int op_region;          // 0 cutoff, 1 triode, 2 saturation
        double op_vgs, op_vds, op_vbs, op_id, op_gm, op_vth; // Refreshed every solve, for the properties panel
        double op_heat;         // What the channel turns into heat (W)
        Bsim3Card card;
        /* The gate charge of an older model instead, with no channel: that belongs to another part */
        bool gate_only;
        double gate_vto, gate_gamma, gate_phi;
    } bsim3;

    // A module in Verilog-A, see va_part.h
    struct {
        unsigned long long source;      // The text it is in, 0 for one that comes with the program
        unsigned long long settings;    // Values that it shares with other parts, 0 for none
        double many;                    // This many side by side
        char module[48];
        char given[400];                // Its own values, "NAME=VALUE NAME=VALUE"
    } va;
    // A gate, flip-flop or latch as a model file's digital part is, see logic.h
    struct {
        double t_rise, t_fall;          // From an input or the clock to a rising and to a falling output (s)
        double t_set_rise, t_set_fall;  // The same from preset and clear
        double v_low, v_high;           // On a net of volts an input reads 0 below v_low and 1 above v_high (V)
        double r[4];                    // The output on a net of volts: ohms to ground and to the supply at 0, then at 1
        uint8_t kind;                   // LogicCellKind
        uint8_t inputs;                 // 1 to 8
        uint8_t volts_in;               // Bit k: input k is on a net of volts. The others read 0 V or 1 V
        bool volts_out;                 // The output is on a net of volts. Otherwise it is 0 V or 1 V
        bool invert;                    // NAND, NOR, the complement of a flip-flop
    } logic_cell;
    /* Quartz crystal: the motional arm (Ls, Cs, Rs in series - the mechanical resonance seen
       electrically) in parallel with Cp, the capacitance of the plates and the holder. The
       series resonance is 1/(2 pi sqrt(Ls Cs)) and the Q is 2 pi f Ls / Rs, which for a real
       part is tens of thousands: that is what makes a crystal a crystal, and what makes it
       hard to integrate without damping it numerically (see the stamp). */
    struct {
        double ls;              // motional inductance (H)
        double cs;              // motional capacitance (F)
        double rs;              // motional resistance / ESR (Ohm)
        double cp;              // shunt (holder) capacitance (F)
        bool ideal;             // Ideal mode: lossless motional arm
    } crystal;

    // Op-Amp
    struct {
        double gain;            // Open-loop DC gain, default: 100000 (100dB)
        double voffset;         // Input offset voltage (V), default: 0
        double vmax;            // Positive rail voltage (V), default: 15
        double vmin;            // Negative rail voltage (V), default: -15
        double gbw;             // Gain-bandwidth product (Hz), default: 1e6
        double slew_rate;       // Slew rate (V/us), default: 0.5
        double r_in;            // Input impedance (Ohm), default: 1e12
        double r_out;           // Output impedance (Ohm), default: 75
        double i_bias;          // Input bias current (A), default: 1e-12
        double cmrr;            // Common-mode rejection ratio (dB), default: 90
        bool rail_to_rail;      // Rail-to-rail output capability
        bool ideal;             // Ideal mode (infinite gain, bandwidth, etc.)
        bool trapezoidal;       // Use both endpoint slopes for a well-resolved pole
        double prev_output;     // Previous output voltage (for GBW dynamics)
        double i_source, i_sink; // Output current magnitudes in A, zero for unlimited
        double head_hi, head_lo; // Internal output headroom from each rail (V)
        double c_diff, c_cm;     // Differential and per-input common mode capacitance (F)
        double weak_sink;        // Low-rail pull-down current (A), zero disables
        double i_bias_85, i_bias_125; // Optional high temperature bias magnitudes (A)
        double i_short_1v8;      // Low voltage point for a 1.8 to 5.5 V current fit
        double recovery;         // Maximum rail overload storage time (s)
        double recovery_low;     // Optional separate delay from negative saturation
        bool separate_low, recovery_cm; // Independent rails, LM358 common-mode curve
        double recovery_knee;   // Differential overdrive at nominal delay (V), default .1
        double recovery_deep, recovery_span; // Deep overload delay (s), extra drive to reach it (V)
        bool recovery_supply;   // Supply-dependent CMOS recovery
        double recovery_slew;   // Effective slew during the first ramp off a saturated rail (V/us)
        double swing_r;         // Extra load-dependent headroom only at a swing limit (ohm)
        double crossover_i;     // Class AB transition current (A), zero for a linear output
        double offset_tc;       // Signed input offset drift (V/K)
        double iq;              // Supply current at rest (A), zero selects the part default
        ThermalPole package;    // Junction-to-ambient R (K/W) and C (J/K)
        double limit_tc_delta;  // Adjustment to the typical fractional current limit drift (/K)
        double f_p2;            // Non-dominant open-loop pole (Hz), zero keeps single-pole response
    } opamp;
    // Waveform generators
    struct {
        double amplitude;       // Peak amplitude (V)
        double frequency;       // Frequency (Hz)
        double phase;           // Phase (degrees)
        double offset;          // DC offset (V)
        double duty;            // Duty cycle (0-1)
        double rise_time;       // Rise time (s), default: 1e-9
        double fall_time;       // Fall time (s), default: 1e-9
        double r_series;        // Output resistance (Ohm)
        bool ideal;             // Ideal mode (zero rise/fall, zero output R)
        SweepConfig amplitude_sweep;   // Amplitude sweep
        SweepConfig frequency_sweep;   // Frequency sweep
    } square_wave;

    struct {
        double amplitude;       // Peak amplitude (V)
        double frequency;       // Frequency (Hz)
        double phase;           // Phase (degrees)
        double offset;          // DC offset (V)
        double r_series;        // Output resistance (Ohm)
        bool ideal;             // Ideal mode
        SweepConfig amplitude_sweep;   // Amplitude sweep
        SweepConfig frequency_sweep;   // Frequency sweep
    } triangle_wave;

    struct {
        double amplitude;       // Peak amplitude (V)
        double frequency;       // Frequency (Hz)
        double phase;           // Phase (degrees)
        double offset;          // DC offset (V)
        double r_series;        // Output resistance (Ohm)
        bool ideal;             // Ideal mode
        SweepConfig amplitude_sweep;   // Amplitude sweep
        SweepConfig frequency_sweep;   // Frequency sweep
    } sawtooth_wave;

    struct {
        double amplitude;       // RMS amplitude (V)
        double seed;            // Random seed
        double bandwidth;       // Noise bandwidth (Hz), default: 1e6
        double r_series;        // Output resistance (Ohm)
        bool ideal;             // Ideal mode
        SweepConfig amplitude_sweep;   // Amplitude sweep
    } noise_source;

    // Text annotation
    struct {
        char text[128];         // Text content
        int font_size;          // Font size (1=small, 2=normal, 3=large)
        uint32_t color;         // Text color (RGBA packed)
        bool bold;              // Bold text
        bool italic;            // Italic text
        bool underline;         // Underlined text
        bool starts;            // A label only: the operating point holds its net at `start`
        double start;           // (V)
    } text;

    // Potentiometer (variable resistor with 3 terminals)
    struct {
        double resistance;      // Total resistance (Ohm)
        double wiper_pos;       // Wiper position (0.0 to 1.0)
        double tolerance;       // Tolerance (%)
        int taper;              // 0=linear, 1=logarithmic
        bool ideal;             // Ideal mode
    } potentiometer;

    // Photoresistor (LDR - Light Dependent Resistor)
    struct {
        double r_dark;          // Resistance in darkness (Ohm), default: 1e6
        double r_light;         // Resistance in bright light (Ohm), default: 100
        double light_level;     // Light level (0.0=dark to 1.0=bright)
        double gamma;           // Light sensitivity exponent, default: 0.7
        bool ideal;             // Ideal mode
    } photoresistor;

    // Thermistor (NTC or PTC)
    struct {
        double r_25;            // Resistance at 25°C (Ohm)
        double beta;            // Beta value (K), default: 3950 for NTC
        double temp;            // Operating temperature (°C)
        int type;               // 0=NTC, 1=PTC
        bool ideal;             // Ideal mode
    } thermistor;

    // Fuse
    struct {
        double rating;          // Current rating (A)
        double resistance;      // Cold resistance (Ohm), default: 0.01
        double i2t;             // I²t rating for time-current characteristic (A²s)
        double i2t_accumulated; // Accumulated I²t energy (A²s) - state variable
        double current;         // Current through fuse (A) - for display/animation
        double blow_time;       // Simulation time when fuse blew (for animation)
        bool blown;             // Current state
        bool ideal;             // Ideal mode (instant blow at rating)
    } fuse;

    // AC Current Source
    struct {
        double amplitude;       // Peak amplitude (A)
        double frequency;       // Frequency (Hz)
        double phase;           // Phase (degrees)
        double offset;          // DC offset (A)
        double r_parallel;      // Internal parallel resistance (Ohm)
        bool ideal;             // Ideal mode
        double ac_magnitude;    // As for ac_voltage
        bool has_ac_magnitude;
    } ac_current;

    // Clock Source (digital)
    struct {
        double frequency;       // Frequency (Hz)
        double v_low;           // Low voltage (V), default: 0
        double v_high;          // High voltage (V), default: 5
        double duty;            // Duty cycle (0-1), default: 0.5
        bool ideal;             // Ideal mode
    } clock;

    // Pulse Source
    struct {
        double v_low;           // Initial level (V for voltage pulses, A for current pulses)
        double v_high;          // Pulsed level (V or A)
        double delay;           // Initial delay (s)
        double rise_time;       // Rise time (s)
        double fall_time;       // Fall time (s)
        double pulse_width;     // Pulse width (s)
        double period;          // Period (s)
        double r_series;        // Output resistance
        bool ideal;             // Ideal mode
        bool spice_timing;      // Imported PW is the flat interval after the rising edge
        double ac_magnitude;    // Small-signal excitation independent of pulse levels
    } pulse_source;

    // PWM Source
    struct {
        double amplitude;       // Amplitude (V)
        double frequency;       // PWM frequency (Hz)
        double duty;            // Duty cycle (0-1)
        double offset;          // DC offset (V)
        double r_series;        // Output resistance
        bool ideal;             // Ideal mode
    } pwm_source;

    // JFET (N-channel and P-channel)
    struct {
        double idss;            // Drain saturation current (A), default: 10e-3
        double vp;              // Pinch-off voltage (V), default: -2 for N, +2 for P
        double lambda;          // Channel length modulation (1/V), default: 0.01
        double beta;            // Transconductance parameter (A/V²)
        double temp;            // Temperature (K)
        bool ideal;             // Ideal mode
        double gain;            // A/V² of a part that is off at rest, 0 for one given by idss and vp
        double turn_on;         // and the gate voltage it turns on at (V), 0 or more for both kinds
        bool bare;              // true when external SPICE .model gate diodes and tempco are stamped separately
        double kf, af;          // KF, AF - flicker noise KF Id^AF / f, zero for AF means 1
    } jfet;

    // Controlled Sources (VCVS, VCCS, CCVS, CCCS)
    struct {
        double gain;            // Gain (V/V for VCVS, A/V for VCCS, V/A for CCVS, A/A for CCCS)
        double r_in;            // Input resistance (for current sensing in CCVS/CCCS)
        bool ideal;             // Ideal mode
    } controlled_source;

    // SCR (Silicon Controlled Rectifier)
    struct {
        double vgt;             // Gate trigger voltage (V), default: 0.7
        double igt;             // Gate trigger current (A), default: 10e-3
        double ih;              // Holding current (A), default: 10e-3
        double vf;              // Forward voltage drop (V)
        bool on;                // Unused, kept for the saved layout. See Component.latch
        bool ideal;             // Ideal mode
    } scr;

    // TRIAC
    struct {
        double vgt;             // Gate trigger voltage (V)
        double igt;             // Gate trigger current (A)
        double ih;              // Holding current (A)
        double vf;              // Forward voltage drop (V)
        bool on;                // Unused, kept for the saved layout. See Component.latch
        bool ideal;             // Ideal mode
    } triac;

    // DIAC
    struct {
        double vbo;             // Breakover voltage (V), default: 30
        double vf;              // Forward voltage drop after breakover (V)
        bool ideal;             // Ideal mode
    } diac;

    // Logic gates
    struct {
        double v_low;           // Low output voltage (V), default: 0
        double v_high;          // High output voltage (V), default: 5
        double v_threshold;     // Input threshold (V), default: 2.5
        double r_out;           // Output resistance (Ohm)
        double prop_delay;      // Propagation delay (s)
        int num_inputs;         // Number of inputs (for AND, OR, etc.), default: 2
        bool state;             // Current output state (for simulation)
        bool ideal;             // Ideal mode
    } logic_gate;

    // Logic input (manual high/low toggle)
    struct {
        bool state;             // Current state (0=low, 1=high)
        double v_low;           // Low voltage (V)
        double v_high;          // High voltage (V)
        double r_out;           // Output resistance
    } logic_input;

    // Logic output (LED indicator)
    struct {
        double v_threshold;     // Threshold voltage (V)
        bool state;             // Current state (display only)
    } logic_output;

    // 555 Timer
    struct {
        double r1;              // Timing resistor 1 (Ohm)
        double r2;              // Timing resistor 2 (Ohm)
        double c;               // Timing capacitor (F)
        int mode;               // 0=astable, 1=monostable
        double vcc;             // Supply voltage (V)
        bool output;            // Current output state
        double cap_voltage;     // Internal capacitor voltage (state)
        bool ideal;             // Ideal mode
    } timer_555;

    // Relay (with coil inductance and hysteresis)
    struct {
        double v_coil;          // Coil voltage rating (V)
        double r_coil;          // Coil resistance (Ohm)
        double l_coil;          // Coil inductance (H), for inductive kickback
        double i_pickup;        // Pickup current threshold (A)
        double i_dropout;       // Dropout current threshold (A)
        double r_contact_on;    // Contact on-resistance (Ohm)
        double r_contact_off;   // Contact off-resistance (Ohm)
        double i_coil;          // Current coil current (A) - state variable
        bool energized;         // Current contact state
        bool ideal;             // Ideal mode (no inductance)
    } relay;

    // Analog Switch (voltage controlled)
    struct {
        double v_on;            // Control voltage for on (V)
        double v_off;           // Control voltage for off (V)
        double r_on;            // On-resistance (Ohm)
        double r_off;           // Off-resistance (Ohm)
        bool state;             // Current state (tracks the control voltage unless manual is set)
        bool manual;            // Manual override: click the switch to force it; shift-click returns it to the control signal
        bool ideal;             // Ideal mode
        bool at_zero;           // Told to open, it conducts until its current reaches zero, as a breaker or an arc does
    } analog_switch;

    /* Logic-driven DPDT changeover. Both poles throw together on the control input: with it
       low each common sits on its NC throw, with it high on its NO throw. Break-before-make is
       inherent rather than modelled - exactly one throw per pole is ever stamped at r_on and the
       other at r_off, so there is no instant at which both are connected. */
    struct {
        double v_on;            // Control threshold: at or above this, the poles are thrown (V)
        double r_on;            // Resistance of the closed throw (Ohm)
        double r_off;           // Resistance of the open throw (Ohm)
        bool thrown;            // Where the poles are now, for the symbol to draw
        bool ideal;             // Ideal: zero on-resistance, infinite off
    } dpdt_driven;

    // Arbitrary waveform source: replays one of the global sample tables
    struct {
        int table;              // which global table (0..ARB_TABLES-1)
        double period;          // seconds for one pass through the table
        double amplitude;       // table values are scaled by this
        double offset;          // added after scaling (V)
    } arb_source;

    // Voltmeter
    struct {
        double r_in;            // Input resistance (Ohm), default: 10e6
        double reading;         // Current reading (V)
        bool ideal;             // Ideal mode (infinite resistance)
    } voltmeter;

    // Ammeter
    struct {
        double r_shunt;         // Shunt resistance (Ohm), default: 0.01
        double reading;         // Current reading (A)
        bool ideal;             // Ideal mode (zero resistance)
        double average_period;  // Display interval in seconds. Zero shows instantaneous current.
        double integral, elapsed, mean;
        bool has_mean;
    } ammeter;

    // Lamp (incandescent)
    struct {
        double power_rating;    // Power rating (W)
        double voltage_rating;  // Voltage rating (V)
        double r_cold;          // No longer read: the cold resistance follows from filament_k
        double r_hot;           // No longer read: the hot resistance is the rating's
        double brightness;      // Its light now, as a share of what it gives at its rating
        bool ideal;             // Ideal mode (constant resistance)
        double filament_k;      // Filament temperature at its rating (K); 0: the usual 2500
    } lamp;

    // SPST Switch (Single-Pole Single-Throw)
    struct {
        bool closed;            // Switch state: true=closed (conducting), false=open
        double r_on;            // On-state resistance (Ohm), default: 0.01
        double r_off;           // Off-state resistance (Ohm), default: 1e9
        bool momentary;         // If true, returns to default state when released
        bool default_closed;    // Default state for momentary switches
    } switch_spst;

    // SPDT Switch (Single-Pole Double-Throw)
    struct {
        int position;           // 0=terminal A, 1=terminal B
        double r_on;            // On-state resistance (Ohm)
        double r_off;           // Off-state resistance (Ohm)
        bool momentary;         // If true, returns to default position
        int default_pos;        // Default position for momentary
    } switch_spdt;

    // Push Button (Momentary, normally open)
    struct {
        bool pressed;           // Currently pressed
        double r_on;            // On-state resistance (Ohm)
        double r_off;           // Off-state resistance (Ohm)
    } push_button;

    // Transformer (coupled inductors)
    struct {
        double l_primary;       // Primary inductance (H), default: 10e-3
        double turns_ratio;     // Secondary/Primary turns ratio (N2/N1), default: 1.0
        double coupling;        // Coupling coefficient (0-1), default: 0.99
        double r_primary;       // Primary winding resistance (Ohm), default: 0.1
        double r_secondary;     // Secondary winding resistance (Ohm), default: 0.1
        int n_primary;          // Number of primary turns (for display), default: 100
        int n_secondary;        // Number of secondary turns (for display), default: 100
        bool ideal;             // Ideal mode (turns and nothing else)
        bool center_tap;        // Has center tap on secondary
        /* Since models 2, see file_io.c. The real one is worked out in component.c, before transformer_core. */
        double l_leak;          // Leakage inductance, as the primary sees it (H), 0 for none
        double r_core;          // What the core loses, as a resistance across the primary (Ohm), 0 for nothing
        double i_sat;           // Magnetizing current that takes 30 % off the inductance (A), 0 for never
        double core_mu;         // How many times the core raises the inductance: L primary over what is left saturated
    } transformer;

    // 7-Segment Display (common cathode/anode)
    struct {
        double vf;              // Forward voltage per segment (V)
        double max_current;     // Max current per segment (A)
        bool common_cathode;    // true=common cathode, false=common anode
        uint8_t segments;       // Active segments bitmask (a=bit0, b=bit1, ..., g=bit6, dp=bit7)
        double currents[8];     // Per-segment current (A), order a,b,c,d,e,f,g,dp - drives the glow
        bool ideal;             // Ideal mode
        bool inline_inputs;     // a..g on one edge for direct decoder connection
    } seven_seg;

    // 14-segment display
    struct {
        bool common_anode;
        double currents[15];    // Per-segment current (A), in the order of the pins without COM
    } display14;

    // Hex or BCD display with its decoder inside
    struct {
        double v_threshold;     // Input threshold (V)
        uint8_t segments;       // What it shows: a to g from the lowest bit, then the point
    } digit_display;

    // Binary / BCD counter with a settable modulus and a carry out
    struct {
        int modulus;            // counts 0 .. modulus-1, then wraps (10 for a BCD digit)
        int count;              // where it is now
        bool wrapped;           // has it rolled over yet? CARRY stays low until it has, so a
                                // chain of these does not clock itself once at power-on
        double v_low;           // output low level (V)
        double v_high;          // output high level (V)
        double v_threshold;     // input threshold (V)
        double r_out;           // output resistance (Ohm)
        bool ideal;
        bool cascade_pins;      // CY on the left and CLK below, for a right-to-left chain
        uint8_t top_bit;        // Route this bit on the top row of the four-bit bus
    } counter;

    // BCD to 7-Segment Decoder (like 74LS247 and 74LS248)
    struct {
        double v_low;           // Low output voltage (V)
        double v_high;          // High output voltage (V)
        double v_threshold;     // Input threshold (V)
        bool active_low;        // true=a low output lights its segment (74LS247), false=a high one (74LS248)
        bool blanking;          // Blanking input state
        bool lamp_test;         // Lamp test input state
        bool ideal;             // Ideal mode
        uint8_t top_bit;        // Matches the driving counter's bus order
        bool bcd;               // 10 to 15 give the shapes of a 74LS247; false: the letters A to F
    } bcd_decoder;

    // PWL (Piecewise Linear) Source - up to 32 time-value pairs
    struct {
        double times[32];       // Time points (s)
        double values[32];      // Voltage values (V) at each time point
        int num_points;         // Number of defined points (max 32)
        bool repeat;            // Repeat waveform after last point
        double repeat_period;   // Period for repeat mode (0 = auto from last time)
        double r_series;        // Output resistance (Ohm)
        bool ideal;             // Ideal mode (zero output resistance)
        double repeat_from;     // Only what comes after this time repeats (s)
    } pwl_source;

    // Formula source, voltage or current. Read and set the text with component_formula()
    struct {
        char expression[256];   // e.g. "3*sin(2*pi*60*time)" or "2*V(in)-V(out)"
        double r_series;        // Output resistance (Ohm)
        double cached_value;    // Unused, kept so that saved files still fit
        double cache_time;
        bool ideal;             // Ideal mode
        char more[FORMULA_TEXT - 256];  // The rest of a longer formula
    } expr_source;

    // DC Motor (armature model with back-EMF)
    struct {
        double r_armature;      // Armature resistance (Ohm), default: 1.0
        double l_armature;      // Armature inductance (H), default: 1e-3
        double kv;              // Back-EMF constant (V/rad/s), default: 0.01
        double kt;              // Torque constant (Nm/A), default: 0.01
        double j_rotor;         // Rotor moment of inertia (kg*m^2), default: 1e-5
        double b_friction;      // Viscous friction coefficient (Nm*s/rad), default: 1e-6
        double omega;           // Angular velocity state (rad/s)
        double current;         // Armature current state (A)
        double torque_load;     // External load torque (Nm)
        double v_bemf;          // Back-EMF voltage (calculated)
        bool ideal;             // Ideal mode (no inductance, no friction)
    } dc_motor;

    // Battery with discharge model
    struct {
        double nominal_voltage;  // Nominal voltage (V), default: 1.5 (AA)
        double capacity_mah;     // Capacity in mAh, default: 2500
        double internal_r;       // Internal resistance (Ohm), default: 0.1
        double charge_state;     // State of charge (0.0=empty, 1.0=full)
        double charge_coulombs;  // Remaining charge in coulombs (C = mAh * 3.6)
        double current_draw;     // A delivered to the load, negative when charging
        double v_cutoff;         // Cutoff voltage (V), default: 0.9
        bool discharged;         // Battery is depleted
        bool ideal;              // Ideal mode (no internal resistance, no discharge)
        /* What it is made of and how it is wired up. A pack is cells in series for voltage and
           in parallel for capacity and current: 2S is 7.4 V of LiPo, 6 lead-acid cells is a car
           battery, 4S LiFePO4 is 12.8 V and drops into the same hole. The three numbers below
           DERIVE nominal_voltage, capacity_mah, internal_r and v_cutoff - see
           component_battery_refresh - so setting the chemistry sets the physics with it. */
        int chemistry;           // BatteryChemistry
        int cells_series;        // S: cells stacked for voltage, default 1
        int cells_parallel;      // P: cells alongside for capacity and current, default 1
        /* Continuous discharge rating, in multiples of capacity per hour. A 2200 mAh pack at
           25C will give 55 A; the same cell at 1C will give 2.2 A and sag badly trying. It is
           what separates a pack built for a drone from one built for a torch, and it is why
           internal resistance is derived from it rather than typed in separately. */
        double c_rating;
        double cell_capacity_mah; // per cell; capacity_mah is this times P
        double initial_depth;     // Initial fraction discharged. Zero also means full in older files.
        /* A cell's voltage goes on sinking for minutes after a load comes on, and takes as long to come back. So a part
           of internal_r acts slowly. 0, as in older files, is a plain resistance. */
        double sag_share;         // That part, 0 to 1
        double sag_time;          // s, the shorter of its two time constants
        int sag_chem;             // 1 + the chemistry that the two were last set for, 0 for none
        double sag_v[2];          // V lost across the slow parts now
    } battery;

    // Speaker/Buzzer (audio output)
    struct {
        double impedance;       // Speaker impedance (Ohm), default: 8
        double sensitivity;     // Sensitivity (dB/W/m), default: 90
        double max_power;       // Max power rating (W), default: 1.0
        double power_dissipated; // Current power (W)
        double voltage;         // Current voltage across speaker
        double current;         // Current through speaker
        double frequency;       // Detected dominant frequency (Hz)
        bool audio_enabled;     // Output to SDL audio
        bool failed;            // Speaker is damaged
    } speaker;

    // Microphone (audio input source)
    struct {
        double amplitude;       // Output amplitude (V peak), default: 5.0
        double offset;          // DC offset (V), default: 2.5
        double gain;            // Input gain multiplier, default: 1.0
        double r_series;        // Output resistance (Ohm), default: 1000
        double voltage;         // Current output voltage (calculated)
        double peak_level;      // Current peak audio level (0-1)
        bool enabled;           // Microphone capture enabled
        bool ideal;             // Ideal mode (zero output resistance)
    } microphone;

    // Antenna (TX/RX pair for wireless signal transmission)
    struct {
        int channel;            // Wireless channel (0-15)
        double r_series;        // Series resistance (Ohm), default: 50
        double voltage;         // Current voltage (TX: measured, RX: received)
        double gain;            // Signal gain multiplier, default: 1.0
        bool ideal;             // Ideal mode (zero resistance)
    } antenna;

    // LED Dot Matrix (8x8 LED display with common cathode)
    struct {
        uint8_t pixel_state[8];  // 8 bytes, each bit represents one LED in a row
        double vf;               // Forward voltage per LED (default: 2.0V)
        double if_max;           // Max forward current per LED (default: 20mA)
        uint8_t color;           // LED color (0=red, 1=green, 2=blue, 3=yellow, 4=white)
        bool common_cathode;     // True = common cathode, False = common anode
    } led_matrix;

    // LED Bar Graph Array (8 individual LEDs with common cathode)
    struct {
        double is;               // Saturation current (A) - same as LED
        double n;                // Ideality factor - same as LED
        double vf;               // Forward voltage per LED (default: 2.0V)
        double max_current;      // Max forward current per LED (default: 20mA)
        double currents[8];      // Current through each LED segment
        bool failed[8];          // Failed (burned) state for each LED
        int color;               // LED color (0=red, 1=green, 2=blue, 3=yellow, 4=orange, 5=white)
    } led_array;

    // Bus (wire bundle - groups multiple wires together)
    struct {
        int width;              // Bus width (number of wires), default: 8
        char name[16];          // Bus name (e.g., "DATA", "ADDR")
        int bus_id;             // Bus identifier for matching bus/tap pairs
    } bus;

    // Bus Tap (extracts a single wire from a bus)
    struct {
        int bus_id;             // Bus identifier to connect to
        int tap_index;          // Which wire to tap (0 to width-1)
        char signal_name[16];   // Signal name (e.g., "D0", "A7")
    } bus_tap;

    // Pin marker for subcircuit creation
    struct {
        int pin_number;         // Pin number (1-16)
        char pin_name[16];      // Pin name (e.g., "VCC", "IN1", "OUT")
    } pin;

    /* A block that runs Arduino-shaped code and drives its pins from it. The code lives here as
       text and nothing else: Component is cloned with a flat memcpy for undo, copy and paste,
       so a pointer to a compiled program in here would be shared between copies and freed
       twice. The compiled program lives in the Simulation, keyed by component id, and this
       struct carries only what the stamp needs - what each pin is being driven to right now.

       1 KB of source, which is a deliberate limit rather than an arbitrary one. Blink is 120
       characters and a sketch that reads a divider and switches an output is under 400. This
       block drives pins in response to pin states and time; a sketch that does not fit is one
       that has grown into being about the language rather than about the circuit. */
    struct {
        char source[MCU_SRC_MAX];
        double vcc;             // supply the outputs drive to, and what analogRead measures against
        double r_out;           // series resistance of a driven pin (a real port pin is ~25 ohm)
        double r_in;            // a pin left as an input: high impedance, not infinite
        double r_pullup;        // INPUT_PULLUP, or a digitalWrite HIGH to a pin still in INPUT
        double pwm_hz;          // analogWrite carrier (490 Hz on most Arduino pins)
        /* Runtime, written once per accepted step by the simulation. pin_level is 0..1 of vcc
           and is the INSTANTANEOUS level, so a PWM pin is a real square wave on the scope
           rather than its average. */
        double pin_level[MCU_PINS];
        unsigned char pin_drive[MCU_PINS];   // 0 input, 1 output, 2 input with pull-up
        bool compiled;          // the source compiled cleanly
        char status[64];        // the compile error, or the last Serial.print
    } mcu;

    // Sub-circuit instance (user-defined IC block)
    struct {
        int def_id;             // Reference to SubCircuitDef in g_subcircuit_library
        char name[32];          // Instance name (e.g., "U1", "IC2")
        /* Live copy of the definition's components for THIS instance. The definition is a
           template; two blocks of the same type each need their own capacitor voltages and
           inductor currents, so the copies live here and persist between steps. Rebuilt when
           the instance is first stamped or the definition changes; never serialized (a saved
           circuit stores def_id, and the instance is rebuilt on load). */
        void *inst_data;
        int inst_count;
        int inst_def_id;        // which definition inst_data was built from
    } subcircuit;
    // Spark gap: open until |V| exceeds what the air between smooth electrodes holds, then a low
    // resistance arc that persists until the current has stayed below hold_current for
    // quench_time. One that a coil keeps alight goes out at the next zero of its current.
    // All of these moments are found inside a step, as a comparator's are.
    struct {
        double gap_mm;          // Electrode spacing (mm); see spark_gap_breakdown()
        double r_on;            // Arc resistance while conducting (Ohm)
        double hold_current;    // Arc extinguishes below this current (A) ...
        double quench_time;     // ... after this long (s)
        bool conducting;        // Current state (runtime)
        double last_conduct_time;  // Last time |I| > hold_current, or that it was lit or went out (runtime)
    } spark_gap;

    // Toroid topload: capacitance to ground from the toroid dimensions (Bert Pool formula)
    struct {
        double major_in;        // Outer diameter D (inches)
        double minor_in;        // Tube (cross-section) diameter d (inches)
        double voltage;         // Terminal voltage after the last accepted step (runtime, for the corona display)
    } toroid;
    // Transmission line (single-phase equivalent) built from per-mile data at 60 Hz:
    //   R = r_per_mi * length, L = x_per_mi * length / (2 pi 60), C_end = b * length / (2 pi 60) / 2
    // model: 0 = resistance only, 1 = series R-L, 2 = nominal pi (R-L with C/2 shunt at each end)
    struct {
        double length_mi;
        double r_per_mi;        // Ohm per mile
        double x_per_mi;        // Ohm per mile (inductive reactance at 60 Hz)
        double b_us_per_mi;     // micro-siemens per mile (shunt charging susceptance at 60 Hz)
        int model;
    } tline;
    /* Signal transmission line: a real one, with a propagation delay rather than a lumped
       approximation of one. Both ports are referred to circuit ground - a coax with its shield
       on the ground plane, which is what every template that needs this is drawing.
       The model is Bergeron's: at each end the line looks like Z0 in series with a source
       carrying what the far end launched one delay ago,
           E1(t) = v2(t - T) + Z0 i2(t - T),   E2(t) = v1(t - T) + Z0 i1(t - T)
       which is exact for a lossless line at any time step up to its delay - the delay is in the history, not
       in the number of sections, so 5 ns of cable does not need 5 ns of solver resolution. */
    struct {
        double z0;              // characteristic impedance (Ohm)
        double delay;           // one-way propagation delay (s)
        double loss_db;         // one-way loss (dB), applied to the launched wave
        bool ideal;             // lossless: ignore loss_db
        double *hist;           // ring buffer, 2 * cap: port 0 then port 1 (v + Z0 i)
        double *hist_t;         // sample times, cap entries
        int cap, head, count;   // ring state; head is where the next sample goes
        double bias;            // common-mode voltage before the first launch
        double quiet[2];        // what each end had been launching for ever when time began
        bool cold;              // starts with `bias` in it, whatever is connected
    } delay_line;
    // Three-phase source / generator block (per-phase peak voltage, common neutral)
    struct {
        double v_peak;          // phase-to-neutral peak (V)
        double frequency;       // Hz
        double phase;           // phase A angle (deg); B = -120, C = +120 from it
        double r_series;        // per-phase series resistance (Ohm)
        double l_series;        // per-phase series inductance (H), e.g. a generator's X''
    } source_3ph;
    /* Unijunction transistor: a bar of silicon with an emitter part of the way up it, see stamp_unijunction */
    struct {
        double eta;             // Where the emitter sits: its share of the voltage from base 1 to base 2
        double rbb;             // Resistance from base to base at 25 C (Ohm)
        double tc;              // and how much of it is added for each degree
        double is, n;           // The emitter junction
        double rs;              // Resistance in series with it (Ohm)
        double a1, a2;          // Conductance an ampere of emitter current adds to the lower and the upper part (S/A)
        double tau;             // How long that takes (s)
    } ujt;
    /* Phase-locked loop with an edge comparator, a charge pump and its filter, see pll_turns */
    struct {
        double fmin, fmax;      // The oscillator's ends (Hz), at 0 V and at the supply on its input
        double vdd;             // Supply (V)
        double fn, zeta;        // The loop's natural frequency (Hz) and damping
    } pll;
} ComponentProps;

// Component structure
/* The largest storage values the solver stays conditioned at. A capacitor's companion is a
   conductance of C/dt, and dt goes down to 10 ps, so a big enough C puts a number in the matrix
   that swamps every real conductance in the circuit and the solve comes apart: --stress-test
   measures a clean solve at 1e6 F and a runaway to -4e5 V in a twelve volt circuit at 1e9. The
   same for an inductor at 1e9 H and above.

   A megafarad and a megahenry are already absurd - the largest supercapacitors made are a few
   thousand farads - so this refuses nothing anyone would ask for, and it refuses it at the point
   the value is typed rather than letting the scope show a number that is not a number. */
#define MAX_CAPACITANCE 1e6
#define MAX_INDUCTANCE  1e6

typedef struct {
    double play[3];          // Irreversible magnetization coordinates (A)
    double current, flux;    // Magnetizing current (A) and flux linkage (Wb-turn)
    double watts;            // Irreversible work per accepted interval (W)
} MagneticHistory;

typedef union {
    MagneticHistory core;
    struct {
        double loss_v[3];       // Voltage on each dielectric relaxation section
        double esl_v, esl_dt;   // Its own inductance: the mean voltage over the last step, and how long that was
        double vc_was[2];       // The voltage on the capacitor itself, at the two steps before the last. Crystals, too
        double vc_peak, vc_tau; // What it carried lately, and the step scale when it did
    };
    double rise[THERMAL_POLES]; // Contributions to junction temperature rise (K)
    double filament;   // A lamp's filament temperature (K); 0 until an operating point is known
    struct {
        double hold;       // Remaining op-amp overload delay (s)
        double swing_drop; // Signed headroom change at the last accepted step (V)
        double last_plus, last_minus; // Input voltages at the last overloaded point
        double junction_rise; // Op-amp package rise at the last accepted step (K)
        int release_dir;   // First slew after overload, zero in linear operation
        bool overloaded;
    };
} DeviceHistory;

/* Index 0 conducts from the anode or MT2, index 1 from a TRIAC's MT1. */
typedef struct {
    bool on[2];
    double tail[2];        // Conductance left by stored charge after turn-off (S)
} ThyristorLatch;

/* The charge a device keeps between two of its nodes, as the last solve saw it. Its current out of a is
   g (va - vb) + gx (va - vc) + gy (va - vd) - eq. A MOSFET has the most, to the gate twice, the drain and
   the body. */
enum { DEVICE_CHARGES = 4,
       STORAGE_RATES = 8 };     /* and as many as a part can have of any kind */
typedef struct {
    int a, b, c, d;
    double g, gx, gy, eq;
} DeviceCharge;

/* How a part that stores energy crosses the present step. Its rate is what the step integrates: a
   capacitor's current or a winding's voltage. A line has three, its winding and both ends, and a
   transistor or an op-amp one for each of its charges. */
typedef struct {
    double theta;          // Weight of the rate at the end of the step, 1/2 to 1
    double rate[STORAGE_RATES][3];     // Each rate at the last accepted steps, newest first
    double avg[STORAGE_RATES][2];      // Its average over each of the last two accepted steps, newest first
    int known;             // How many of those belong to the present smooth stretch
    bool mean;             // The newest is the average over its step, not the value at its end
    bool broken;           // A rate jumped in the trial step, whether or not that needed damping
    double jump[STORAGE_RATES];        // How far each rate landed from where it was heading, 0 if close
    double relaxes;        // One over the time constant it relaxes with, if this step goes by that, else 0
    double alone;          // The weight of the end's rate where that is the only one to go by, else 0
    double most[STORAGE_RATES];     /* how large the rate has been lately */
    /* For the first rate of a capacitor or a winding, see component_storage_tune */
    double tune;           // How much further the rule goes in this step than the plain one, 0 if it is not tuned
    double still;          // The part of the rate that does not swing
    double drift[2], drift_d;          // What finds that part: a filter's state, and its divisor in this step
    double average[3];     // The rate's average over the last three steps, newest first
    int averages;          // How many of them belong to the present smooth stretch
    double feed[STORAGE_RATES], hold[STORAGE_RATES];    // How the companion passes an error in its
                                                        // history on, see storage_echo
} StorageRule;

enum { STORAGE_JUMPED = 1, STORAGE_WAS_SMOOTH = 2, STORAGE_LOUD = 4 };

typedef struct Component {
    int id;
    ComponentType type;
    float x, y;
    int rotation;       // 0, 90, 180, 270
    bool selected;
    bool highlighted;
    char label[MAX_LABEL_LEN];
    char part[16];      // Named device ("2N7000", "LM358", ...) when one has been applied; "" = generic

    // Terminals and connections
    int num_terminals;
    int node_ids[MAX_TERMINALS];  // Connected node IDs

    // For voltage sources/inductors - index of current variable
    int voltage_var_idx;
    bool needs_voltage_var;
    double terminal_current[MAX_TERMINALS];  // Current entering each terminal (A), from the last solve
    bool start_overruled;                       // A label whose .ic an ideal source contradicts
    FlowState flow;                          // where its flow dots are; display only, never saved
    double varactor_cap;                     // Differential capacitance at the last bias, never saved
    double trap_i_prev;
    /* What the companion state was when the current step's solve stamped it. Terminal currents
       are recovered after the step by re-stamping each device alone, and by then trap_i_prev and
       cap_vc have been advanced to the next step's values - so the re-stamp reproduced a stamp
       that never happened, and the difference landed in the current-flow display as a KCL gap.
       On the Pierce oscillator that gap was 6.8 uA. Read these instead when g_stamp_read_only. */
    double trap_i_solve;
    double cap_vc_solve;
    DeviceHistory history, history_solve;
    /* the same idea for parts whose state lives in their props - a motor's speed and armature
       current, a relay's coil current */
    double state_w_solve;
    double state_i_solve;                      // Capacitors: current (terminal 0 -> 1) at the end of the last step (trapezoidal state)
    double cap_vc;                           // Capacitors: voltage across the ideal C itself (terminal voltage minus ESR/ESL drops)
    double tline_ic_prev[2];   // transmission line: shunt-capacitor currents at each end after the last accepted step (theta method)
    int sat_last_rail;                       // Op-amps: rail chosen in the previous Newton iteration (+1/-1/0)
    int sat_flips;                           // Changes of that choice in this solve
    int sat_left, sat_left_at;               // The rail it last let go of, 0 for none, and which change that was
    bool fuse_open_solve;                     // State at the start of the accepted interval
    int slew_latch;                          // Op-amps: -1/+1 while the output is slew-limited this step, 0 free
    int slew_tried;                          // ... and how far the search for the right one of these has come
    /* BJTs: the junction voltages the last stamp linearised at, so pn_limit can bound how far
       the next one moves. Same role as mos_vds_lin below, and kept separate from op_vbe because
       that one has to report the real terminal voltage to the properties panel. */
    double bjt_vbe_lin, bjt_vbc_lin;
    double driver_be_lin, driver_bc_lin;     // The same for the first transistor of a Darlington
    StorageRule storage;                     // Everything that stores energy, never saved
    union {
        DeviceCharge charge[DEVICE_CHARGES]; // Diodes, transistors and op-amp inputs, never saved
        VaHold held[VA_HOLDS];               // COMP_VA, see veriloga.h
    };
    struct {
        const VaCard *card;                  // COMP_VA: its equations, which belong to va_part.c
        unsigned long long key;              // What they were made from
        double blur[STORAGE_RATES];          // As closely as Newton knows each rate
        VaKept start;                        // What it had stored when the step began
    } va;
    int charges;
    double charge_solve[DEVICE_CHARGES];     // Their currents when the current step began
    /* SCR, TRIAC and DIAC: the live state, never saved. latch_solve is the state the current step was
       solved with, for reading its currents back. */
    ThyristorLatch latch, latch_solve;
    /* Gates, driven switches and the 555: on or off, held through a step. As it is now, as it was for
       the last solve, and as it was when the step began. Never saved. */
    bool switched, switched_solve, switched_start;
    double switch_due, switch_due_start;     // When a gate with a delay will follow its input, 0 for nothing due
    /* The same three for a flip-flop, counter or other part in logic.c. An oscillator keeps its output
       here too. */
    LogicMemory logic, logic_solve, logic_start;
    double latch_gate_lin, latch_main_lin;   // Junction voltages the last stamp linearised at
    double mos_vds_lin;                      // MOSFETs: the V_DS the last stamp linearised at.
    double mos_body_lin;                     // Newton voltage of a body diode, or of a diode with a model card (V)
                                             // Kept apart from props.mosfet.op_vds, which is the
                                             // real terminal voltage the properties panel shows -
                                             // the two differ while Newton limiting is catching up.                           // Op-amps: rail flip-flops seen in this solve (>=2 -> use the linear stamp)
    double sweep_phase;                      // AC sources with a frequency sweep: accumulated phase (rad)
    bool watch_current;                      // Its current is wanted after every step, see Simulation.lean_currents
    /* Formula sources: where each thing the formula reads is in the solution, as a row counted from 1 and
       the row to take away from it. 0 is ground. Found when the matrix is laid out, never saved. */
    short formula_row[FORMULA_INPUTS][2];
    short formula_slot;                      // where the formula itself was then
    /* The formula found for the text in the step with this number, and the age of the store then: see
       component_hold_formulas */
    unsigned long long formula_held;
    unsigned formula_held_age;
    const void *formula_is;
    unsigned long formula_asked, formula_compared;   // how often it was asked for, and how often the text was compared
    /* The point the formula was last worked out at (its inputs, then the time if it reads it and the temperature)
       and what came of it (the slopes, then the rest). Most of a large circuit stands still while a corner of it
       moves, and stands at the same point again. */
    const void *formula_seen;                // the formula that was, NULL for nothing kept
    unsigned formula_age;                    // and the age of the store it is from
    short formula_gave_inputs;
    double formula_at[FORMULA_INPUTS + 2];
    double formula_gave[FORMULA_INPUTS + 1];
    /* A diode with a model card is asked for its current at a voltage it was asked at before more often than not:
       at the voltage of the step before in every iteration of a step, at the solved one again when its currents are
       read, and wherever a junction stands still. Its last two answers are kept, one for each of the two voltages a
       stamp asks at, with the diode's own values and the temperature they were worked out from. They hold only for
       exactly those. */
    unsigned char diode_kept;                // which of the two hold something
    double diode_kept_at[2], diode_kept_gave[2][6], diode_kept_warm;
    unsigned char diode_kept_of[sizeof(((ComponentProps *)0)->diode)];
    unsigned long diode_asked, diode_worked; // how often it was asked, and how often that took working it out
    /* Where a noise source is among parts of its name, so that each has noise of its own: a pasted part keeps its
       name, and every copy of a block has the same parts inside. Worked out when the circuit is opened for
       solving. 0 for the first of a name on the sheet. A block has one too, which the parts inside it build on. */
    unsigned long long noise_place;
    bool noise_quiet;               /* a Noise Source stands at its mean, for a sweep. A block passes it on */

    // Properties
    ComponentProps props;

    // Thermal state (for power dissipation / magic smoke)
    ThermalState thermal;
} Component;

// Component type info
typedef struct {
    const char *name;
    const char *short_name;
    int num_terminals;
    TerminalDef terminals[MAX_TERMINALS];
    float width;
    float height;
    ComponentProps default_props;
} ComponentTypeInfo;

// Get info for component type
const ComponentTypeInfo *component_get_info(ComponentType type);
const ComponentTypeInfo *component_symbol_info(const Component *comp);
/* The LEDs of a 7 or 14-segment display: how many, the pin of each, where its current is kept, and the pin they share.
   Not for any other part. */
typedef struct {
    int leds, com;
    const signed char *pin;
    bool common_anode;
    double *amps;
} SegmentLeds;
bool component_segments(Component *comp, SegmentLeds *leds);
// Exchange the selected bit with bit zero. The same mapping converts row to bit.
static inline int component_bcd_row(int bit, int top_bit) {
    if (top_bit < 1 || top_bit > 3) return bit;
    return bit == 0 ? top_bit : bit == top_bit ? 0 : bit;
}
/* A name for each part type that stays put when the enum does not ("transformer", "555_timer").
   A saved file says what each part IS with this rather than with the enum's number - see
   file_import_json. Never rename one: files written with it exist. NULL for an invalid type. */
const char *component_type_key(ComponentType type);
/* The type a key names, or COMP_NONE if none does. len bytes of key are compared, so it can be
   pointed straight into a file buffer. */
ComponentType component_type_from_key(const char *key, size_t len);
// Extra search words for the Spotlight / palette filter ("mosfet", "coil", "transistor" ...); "" if none
const char *component_search_keywords(ComponentType type);

// Global sample tables for COMP_ARB_SOURCE. Two of them (0 = X, 1 = Y) back the X-Y plotter:
// load a file of coordinate pairs and the scope draws the shape in X-Y mode.
#define ARB_TABLES 4
#define ARB_MAX 2048
void arb_table_set(int idx, const double *v, int n);
int  arb_table_len(int idx);
double arb_table_value(int idx, double phase);   // phase 0..1, linearly interpolated
// Load a two-column text file ("x y" per line, blank/# lines ignored) into tables 0 and 1.
// Returns the number of points, or 0 on failure.
int arb_load_xy_file(const char *path);

// Create a new component
Component *component_create(ComponentType type, float x, float y);

// Free component
void component_free(Component *comp);

// Clone component
Component *component_clone(Component *comp);

// Rotate component
void component_rotate(Component *comp);

/* Turns (dx, dy) clockwise. On a diagonal it grows by 6 % as well: a pin 40 units out stands at (30, 30), on the grid,
   and the symbol's lead ends there. */
void component_turn(float dx, float dy, int rotation, float *x, float *y);

// Get terminal world positions
void component_get_terminal_pos(Component *comp, int terminal_idx, float *x, float *y);

// High-voltage helpers
double component_diode_watts(const Component *comp);     // Watts a diode is rated for at 25 C
double toroid_capacitance(const Component *comp);      // Farads, from props.toroid dimensions
#define SUBCIRCUIT_MAX_DEPTH 8   /* blocks inside blocks: deep enough for real hierarchy, and a
                                    stop for a definition that manages to contain itself */
SubCircuitDef *subcircuit_find_def(int def_id);        // NULL if the id is not in the library
bool subcircuit_size(const Component *block, float *w, float *h);       // of its body, upright; false for other parts
void subcircuit_release_instance(Component *comp);     // free a block's live copies, not the block
void component_disown(Component *copy);                // a byte copy of a part must not free or use the original's memory
/* Give a placed block live copies of its definition's parts, unless it has them. Their state (capacitor
   charge, inductor current) belongs to this block. False if there is no memory. */
bool component_open_block(Component *comp, const SubCircuitDef *def);
/* Those copies, once the circuit has been solved: they stand on net numbers of the circuit, those without a
   pin on numbers no node on the sheet has. Returns the count, 0 if there is none. */
int component_subcircuit_instance(Component *comp, Component **out);

/* ---------------------------------------------------------------------------------------
   Named parts. A schematic says 2N7000, not "an NMOS with V_th = 2.1 V", so each entry here
   carries the datasheet parameters for a real device and the one-line spec it was taken from.
   Applying one sets the model parameters and the part name; the name is what the canvas and
   the properties panel show. The parts are checked against their data sheets by
   `template_smoke --part-test`, which builds the datasheet's own test condition.
   --------------------------------------------------------------------------------------- */
typedef struct {
    const char *part;            // "2N7000"
    ComponentType type;          // which symbol it is
    const char *summary;         // the line shown in the properties panel
    void (*apply)(Component *c); // datasheet parameters
} PartModel;

int  component_part_count(void);
const PartModel *component_part_at(int i);
// Parts that fit this component type, in table order; returns how many and fills idx[] (max n).
int  component_parts_for(ComponentType type, int *idx, int n);
// Apply by name (case-insensitive) or by table index. Returns false if it does not fit.
bool component_apply_part(Component *c, const char *part);
void component_opamp_limits(const Component *c, double *source, double *sink);
bool component_lm741_self_heating(const Component *c);
void component_lm741_set_limit_tc(Component *c, double coefficient);

/* Battery chemistry. A pack derives its nominal voltage, capacity, cutoff and internal
   resistance from what it is made of and how it is wired - call component_battery_refresh after
   changing chemistry, S, P, the C rating or the per-cell capacity. */
const char *component_battery_chemistry_name(int chem);
double component_battery_cell_ocv(int chem, double soc);
double component_battery_nominal_cell(int chem);
/* The terminal voltage with nothing drawn, and how to set a pack to one. Setting the nominal is
   NOT the same thing: a full cell sits above its nominal and a flat one below. */
double component_battery_open_circuit(const Component *c);

/* The gain of each of the two transistors in a Darlington, whose gain as a pair is BF */
double component_darlington_gain(const Component *comp);

/* A number of a part that Properties shows as one plain row. What the panel draws, what the edit box opens with and
   what a typed value is held against all come from one table in component.c. */
typedef struct {
    ComponentType type;
    const char *name, *unit;
    const char *word;           // what a netlist calls it
    size_t at;                  // where it is in ComponentProps
    double low, high;
    const char *none;           // what 0 is called where it is no value
} PartSetting;
enum { PART_SETTINGS = 7 };     /* as many as a part can have */
int component_settings(ComponentType type, const PartSetting **first);
double component_setting(const Component *comp, int k);
/* False, and nothing changed, for a value the part cannot have. */
bool component_set_setting(Component *comp, int k, double value);
/* The frequency a PLL's oscillator is at (Hz) */
double component_pll_frequency(const Component *comp);

/* The ten parts that share props.logic_gate. Written once here rather than as the same
   ten-way || at each of the places that has to ask - the properties panel offers them one set
   of rows, and every row's apply case has to agree about who it applies to. */
static inline bool component_is_logic_gate(ComponentType t) {
    return t == COMP_NOT_GATE || t == COMP_AND_GATE || t == COMP_OR_GATE ||
           t == COMP_NAND_GATE || t == COMP_NOR_GATE || t == COMP_XOR_GATE ||
           t == COMP_XNOR_GATE || t == COMP_BUFFER || t == COMP_SCHMITT_INV || t == COMP_SCHMITT_BUF;
}
static inline bool component_is_transformer(ComponentType t) { return t == COMP_TRANSFORMER || t == COMP_TRANSFORMER_CT; }
/* One that magnetizes, leaks and saturates */
static inline bool component_real_transformer(const Component *c) {
    return component_is_transformer(c->type) && !c->props.transformer.ideal;
}
static inline bool component_is_darlington(ComponentType t) {
    return t == COMP_NPN_DARLINGTON || t == COMP_PNP_DARLINGTON;
}
/* The parts that are described by props.opamp and have a gain. Their pins are -, + and OUT, or +, - and OUT */
static inline bool component_is_opamp(ComponentType t) {
    return t == COMP_OPAMP || t == COMP_OPAMP_FLIPPED || t == COMP_OPAMP_REAL;
}
/* The parts that are described by props.bjt */
static inline bool component_is_bipolar(ComponentType t) {
    return t == COMP_NPN_BJT || t == COMP_PNP_BJT || component_is_darlington(t);
}
/* The gates and the other digital parts that share props.logic_gate, and so the same four numbers. */
static inline bool component_has_logic_levels(ComponentType t) {
    return component_is_logic_gate(t) || t == COMP_TRISTATE_BUF || t == COMP_D_FLIPFLOP ||
           t == COMP_JK_FLIPFLOP || t == COMP_T_FLIPFLOP || t == COMP_SR_LATCH || t == COMP_SHIFT_REG ||
           t == COMP_MUX_2TO1 || t == COMP_DEMUX_1TO2 || t == COMP_DECODER || t == COMP_HALF_ADDER ||
           t == COMP_FULL_ADDER;
}
void   component_battery_set_open_circuit(Component *c, double v_target);
double component_battery_charge_voltage(int chem);
double component_battery_float_voltage(int chem);
/* Over a step of dt a battery loses (the result) x (the current it delivers at the end of the step) + *held volts. */
double component_battery_companion(const Component *c, double dt, double *held);
/* After such a step, or with a dt without end for a steady current: the slow parts move on, with `amps` at its end */
void component_battery_sag(Component *c, double dt, double amps);
/* Its resistance and reactance to a small signal of w rad/s */
void component_battery_impedance(const Component *c, double w, double *r, double *x);
void   component_battery_refresh(Component *c);
double component_battery_max_current(const Component *c);
bool component_apply_part_idx(Component *c, int idx);
// Next part for this component's type, wrapping through "" (generic) - drives the panel row.
void component_cycle_part(Component *c);

/* Capacitor companion model for one step. The branch is  C in series with ESR and ESL,
   with the leakage resistance in parallel across the whole branch:

       i = G * v_branch - Ieq        (terminal 0 -> terminal 1, excluding leakage)
       G_leak = 1/R_leak             (stamped in parallel, 0 in ideal mode)

   `ideal` (the default) zeroes ESR, ESL and leakage, so an ideal capacitor stamps exactly
   the theta-method companion it always did. */
typedef struct {
    double G;        // branch conductance to stamp
    double Ieq;      // branch Norton current to stamp
    double G_leak;   // parallel leakage conductance (0 when ideal)
    double Geq;      // C / (theta dt): the ideal capacitor part alone
    double K;        // (1 - theta) / theta, 0 at the operating point
    double vc;       // internal capacitor voltage at the trial terminal voltage
    double loss_e[3], loss_r[3]; // Section voltage = E + R * branch current
} CapCompanion;

double component_incremental_capacitance(const Component *comp, double bias);
double component_incremental_inductance(const Component *comp, double current);
/* What a real transformer turns into heat, given the amps into each winding and the volts across the first two of them */
double component_transformer_heat(const Component *comp, const double *amps, double primary, double secondary);
/* The resistance of winding k: the primary, the secondary or its upper half, and its lower half */
double component_winding_ohms(const Component *comp, int k);
void component_core_accept(Component *comp, const Vector *solution, const int *map, int nn, double dt);

/* The lamp's filament: its temperature now and at its rating (K), its resistance now and cold (ohm), the cold
   resistance typed in (false if no filament runs there), how far a trial step would move it, and the step kept. */
double component_lamp_kelvin(const Component *comp);
double component_lamp_rated_kelvin(const Component *comp);
double component_lamp_ohms(const Component *comp);
double component_lamp_cold_ohms(const Component *comp);
bool component_lamp_cold(Component *comp, double ohms);
double component_lamp_trial(const Component *comp, double volts, double dt);
void component_lamp_accept(Component *comp, const Vector *solution, const int *map, int nn, double dt);
/* The five points of a tunnel diode's data sheet: its peak, its valley, and the forward voltage at which it
   carries its peak current again. */
enum { TUNNEL_IP, TUNNEL_VP, TUNNEL_IV, TUNNEL_VV, TUNNEL_VF };
/* Give one of them. False, and nothing changes, where no such diode has the five together. */
bool component_tunnel_set(Component *comp, int which, double value);
/* What the light of the Lux slider drives through a photodiode at present (A) */
double component_light_current(const Component *comp);
/* A diode's reverse breakdown voltage, wherever its model keeps it: read, and typed in. */
double component_zener_volts(const Component *comp);
double component_breakdown_volts(const Component *comp);
void component_set_breakdown(Component *comp, double volts);
/* A Schottky diode's forward voltage at 1 mA and 25 C: read, and typed in. */
double component_schottky_volts(const Component *comp);
bool component_schottky_drop(Component *comp, double volts);
bool component_mos_self_heating(const Component *comp);
double component_resistance(const Component *c);
/* Give a BSIM3 transistor a new size. False, and nothing changes, if its card leaves no channel then. */
bool bsim3_resize(Component *c, double w, double l);
void component_opamp_accept(Component *comp, const Vector *solution, const int *map, int nn, double dt);
void component_thyristor_reset(Component *comp);
/* Choose the integration rule for a trial step of dt, given the accepted step before it. restart
   means the circuit has just switched, so nothing carries over from the last rate. `relaxes` is one over
   the time constant of a capacitor that only resistors feed, 0 for any other part. */
void component_storage_begin(Component *comp, double dt, double last_dt, bool restart, double relaxes);
/* How far off such a capacitor's voltage is after a step of z time constants, as a share of twice what its driver
   moved beside the straight line it came along. After a restart nobody knows that line: then a share of the move. */
double component_relax_miss(double z, bool restart);
/* 1/C or 1/L of a part whose rule can be tuned, 0 for any other */
double component_storage_weight(const Component *comp);
/* After component_storage_begin: tune the rule to a swing of w rad/s, `fade` as swing_fade has it. And after the step has been accepted, before
   the next: carry on what tells the swing from the rest. The swing is `slower` times slower than it was. */
void component_storage_tune(Component *comp, double dt, double w, double fade);
void component_storage_drift(Component *comp, double dt, double slower);
/* Did a rate jump inside the trial step? WAS_SMOOTH means three steps had led up to it smoothly, LOUD
   that they were nowhere near predicting it. last_dt and before_dt are the two accepted steps before. */
int component_storage_jumped(Component *comp, const Vector *now, const Vector *prev, const int *map, int nn,
                              double dt, double last_dt, double before_dt);
/* Would the trapezoidal rule send a jump back with its sign turned round on the next step? First feed
   every jump into rhs. Then solve with the matrix of the trial step, and hand the result to
   component_storage_damp, which sets the part to take the step damped if so. */
void component_storage_feed(const Component *comp, const int *map, int nn, Vector *rhs);
bool component_storage_damp(Component *comp, const int *map, int nn, const Vector *response);
/* Record the rates of an accepted step, after the part's own state has been advanced. */
void component_storage_accept(Component *comp, const Vector *now, const int *map, int nn);
/* Decide the latch from an accepted solution. dt = 0 is the operating point, which can only
   fire it. Returns true if the part turned on or off. */
bool component_thyristor_accept(Component *comp, const Vector *solution, const int *map, double dt);

/* A Schmitt gate's two levels are this fraction of its output swing apart. TI's SN74HC14 (SCLS085L,
   section 5.5) gives 2.5 V rising and 1.6 V falling, 0.9 V apart, as typical at 4.5 V. */
#define SCHMITT_HYSTERESIS 0.2

/* Digital parts, driven switches and the 555 change state when an input crosses a level. Newton sees a
   fixed state. The step is cut at the crossing, and the part switches there. */
typedef enum { SWITCH_OFF, SWITCH_BEGIN, SWITCH_RESTORE, SWITCH_ACCEPT } SwitchMove;
void component_switch_move(Component *comp, SwitchMove move);
/* How many parts crossed between two solutions. Lowers *first to where in the step the earliest one
   did, from 0 at its start to 1 at its end. */
int component_switch_crossings(Component *comp, const Vector *from, const Vector *to, const int *map, double *first);
/* Switch the parts whose input is past its level, or only the first of them: those that wait for a clock
   edge if `clocked`, otherwise the rest. A gate with a delay is only set to follow later. If its input
   comes back first, it never switches. A negative `now` means there is no time to wait in, as at an
   operating point. */
bool component_switch_throw(Component *comp, const Vector *solution, const int *map, bool clocked, bool one, double now);
/* When the first delayed gate is due, or INFINITY. */
double component_switch_due(Component *comp);
/* After a step to `now`: whether the current in a lit gap still holds its arc, and if not, when it goes out. */
void component_arc_accept(Component *comp, const Vector *before, const Vector *after, const int *map, double now, double dt);
/* A logic cell whose output is among cells holds it at 0 V or 1 V behind this many siemens. */
#define CELL_DRIVE 1.0
/* Such a cell adds the same to the matrix in every iteration of a step, whatever the answer so far, so the
   solver can add it for all of them at once. Adds what the cell adds to the diagonal to `diag`, one number a
   matrix row, and gives the row of its output, 0 for ground: there it adds CELL_DRIVE to the right-hand side
   for as long as it is switched on. False, with nothing added, for any other part. */
bool component_cell_among(const Component *comp, const int *map, int rows, double *diag, int *out);
/* The matrix rows a logic cell reads, 0 for a pin on ground, if it reads nothing but other cells. Returns how
   many, 0 for any other part. What it reads there is a 1 from LOGIC_CELL_LEVEL up. */
int component_cell_reads(const Component *comp, const int *map, int *rows);
/* Make a logic cell one of the kinds in logic.h, with this many inputs. False if the kind cannot have that many. */
bool component_cell_become(Component *comp, int kind, int inputs);
/* Switch the gates whose time has come. */
bool component_switch_follow(Component *comp, double now, double tol);
/* Where in a step a voltage-controlled oscillator next flips, from 0 to 1, or more than 1 if it does not.
   Its control voltage is taken to move in a straight line. */
double component_phase_edge(Component *comp, const Vector *from, const Vector *to, const int *map, double dt);
/* Turn it over an accepted step. */
void component_phase_accept(Component *comp, const Vector *from, const Vector *to, const int *map, double dt);
/* Where a step should next end because a source turns a corner there, or INFINITY. A jump gets two
   ends, `tol` before it and half that after, so that no longer step contains it. Skips a source too
   fast for steps of `dt`. */
double component_longest_step(Component *c, double now);
/* A noise source's voltage at that time for an RMS of 1 V. It depends on the seed, the name, the place among
   parts of that name (noise_place), the bandwidth and the time, and on nothing else. */
double component_noise(const Component *c, double time);
/* The same source by frequency, at its own RMS, in V^2 per hertz */
double component_noise_density(const Component *c, double hz);

/* What a step has to ask a part besides its equations. A big model is mostly parts that do neither. */
enum { PART_KEEPS = 1,      // Holds something from one step to the next: a charge, a position, a count
       PART_DRIVES = 2 };   // Changes with time by itself, so it has edges or a frequency
int component_role(const Component *comp);
/* The text of a formula source, out[FORMULA_TEXT]. Setting one that does not fit returns false. */
void component_formula(const Component *comp, char *out);
bool component_set_formula(Component *comp, const char *text);

/* While a step is solved nobody changes the text of a formula. Between a call with true and the next with false
   each part compares its text with its formula's once, and not at every asking. */
void component_hold_formulas(bool on);

/* A formula source: how far each of its comparisons is from turning over at a solution, see formula_margins.
   Any other part has none. */
int component_margins(const Component *comp, const Vector *at, double time, double *margin, int room);
/* Whether the part is a formula source that reads the voltage of this net */
bool component_formula_reads(const Component *comp, const char *net);

double component_pwl_time(const Component *c, double time, double *cycle);    /* where in its points a PWL source is */
bool component_formula_timed(const Component *c);       /* it reads the time */
const struct Formula *component_its_formula(const Component *c);  /* put back into the store if that was emptied. NULL if it cannot be read */
bool component_formula_paces(const Component *c);       /* it has corners or a frequency for a step to go by */
double component_next_edge(Component *comp, double now, double dt, double tol);
void component_lm741_set_nominal(Component *comp, double nominal_c);
// v_prev and v_trial are the previous and trial terminal voltages, including series drops.
CapCompanion component_cap_companion(const Component *comp, double dt, bool trans, double v_prev, double v_trial);
double spark_gap_breakdown(const Component *comp);     // Volts, from props.spark_gap.gap_mm and the room's temperature
double spark_gap_length(double volts, double celsius); // The other way round: mm of air that fire at that many volts
void tline_params(const Component *comp, double *R, double *L, double *C_end);   // lumped values from the per-mile data
int component_aux_count(const Component *comp);        // number of MNA auxiliary (current) variables the component needs

// Check if point is inside component
bool component_contains_point(Component *comp, float px, float py);

// Check if point is near a terminal
int component_get_terminal_at(Component *comp, float px, float py, float threshold);

// Stamp component into MNA matrix
// Previous *time-step* solution for companion models (capacitor/inductor memory terms).
// The solver sets this before Newton iteration; prev_solution passed to component_stamp is
// the current Newton iterate, which must NOT be used as the storage element's memory.
extern PER_THREAD Vector *g_stamp_prev_step;
/* Around the Newton iterations of one solve. The second returns whether the op-amps now take turns. */
void component_solve_begin(void);
void component_run_free(bool on);               // Op-amps go to the rail they are driven to, at once
bool component_iteration_begin(double moved);   // by how much the last iteration moved an unknown at most
extern PER_THREAD bool g_stamp_zero_junctions;
/* True while a stamp is being taken apart for its currents rather than to advance time: a
   stateful device must not update its memory during one. */
extern PER_THREAD bool g_stamp_read_only;

/* What the devices of a part add to the noise of a circuit: currents between two rows of the matrix, counted from 1 as
   nodes are, with 0 for ground. component_stamp writes them down where g_stamp_noise is set. */
#define PART_NOISES 16
typedef struct { int from, to; double white, pink, fall; } NoiseCurrent;    /* A^2/Hz: white + pink / f^fall */
typedef struct { int count; NoiseCurrent at[PART_NOISES]; } PartNoise;
extern PER_THREAD PartNoise *g_stamp_noise;
/* All that a stamp goes by beside its arguments. A thread that is to stamp for another one takes it over first. */
typedef struct { Vector *prev_step; unsigned long long formulas_held; bool zero_junctions, read_only, junctions_free, run_free; } StampMood;
StampMood component_mood(void);
void component_take_mood(StampMood mood);
/* Whether a part can be worked on while others are, because that touches nothing but the part itself */
enum { SHARES_NOTHING, SHARES_BUT_FORMULA, SHARES_ALL };        /* the middle one: not where its formula is asked for */
int component_shares(const Component *c);
bool component_formula_known(const Component *c);       /* it was asked for in this step already, and then that can be shared too */
extern PER_THREAD bool g_junction_limited;  // Newton must continue until every junction reaches its bias

/* Delay line: what a port launched at time t, and the per-step record of both ports. */
void delay_line_start(Component *comp, double v0, double v1);
double delay_line_history(const Component *comp, int port, double t);
void   delay_line_currents(const Component *comp, double t, double dt, const double begun[2], double v0, double v1,
                           double into[2]);
void   delay_line_record(Component *comp, double t, double v0, double i0, double v1, double i1);

// `time` is the end of the step being solved, and 0 at the operating point.
double component_sweep_turn(const Component *comp, double end, double dt);
const SweepConfig *component_frequency_sweep(const Component *comp, double *still);
void component_stamp(Component *comp, Matrix *A, Vector *b,
                     int *node_map, int num_nodes,
                     double time, Vector *prev_solution, double dt);

// Get display value string
/* Copy a saved props union onto a live component without stealing the heap buffers it owns
   (the delay line's history). Use this instead of comp->props = p anywhere props come from a
   file, the clipboard or another component. */
void component_adopt_props(Component *comp, const ComponentProps *p);
void component_get_value_string(const Component *comp, char *buf, size_t buf_size);

// Update LED parameters based on color (for both LED and LED_ARRAY)
void component_update_led_color(Component *comp);
/* An LED's junction at the room's temperature, for the forward voltage it has at 20 mA and 25 C: its saturation
   current, the volts for a factor of e in current and, where `top` is given, the voltage past which it goes on as
   a straight line */
void component_led_junction(double volts, double n, int color, double *is, double *nvt, double *top);
/* A junction of a seven-segment display or an LED matrix: a red LED of this forward voltage at 20 mA and 25 C,
   which is what its fixed numbers, 1e-20 A and 2, gave */
#define LED_DISPLAY_VOLTS 2.1653

// Format engineering notation
void format_engineering(double value, const char *unit, char *buf, size_t buf_size);

// Calculate current sweep value based on time
// Returns the base_value if sweep is disabled, otherwise the swept value
double sweep_get_value(const SweepConfig *sweep, double base_value, double time);

#endif // COMPONENT_H
