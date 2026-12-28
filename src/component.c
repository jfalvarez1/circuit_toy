/**
 * Circuit Playground - Component Implementation
 */

#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <math.h>
#include <float.h>
#include <ctype.h>   /* toupper, in component_apply_part */
#include "component.h"
#include "crew.h"
#include "logic.h"
#include "va_part.h"

// Global environment state (affects LDR and thermistor components)
PER_THREAD Vector *g_stamp_prev_step = NULL;
PER_THREAD bool g_stamp_zero_junctions = false;
/* Set while a component is being stamped only to read a current back out of it, not to advance
   the simulation. A stamp that remembers something - a MOSFET's gate-capacitor charge, say -
   must not remember anything from one of these: the display recovers terminal currents by
   re-stamping every component once a frame, and that would overwrite the device's memory of the
   step that actually happened with values worked out from the linearisation. */
PER_THREAD bool g_stamp_read_only = false;
PER_THREAD PartNoise *g_stamp_noise = NULL;
PER_THREAD bool g_junction_limited = false;
static PER_THREAD bool g_junctions_free = false;   /* for one iteration no junction is held back */

EnvironmentState g_environment = {
    .light_level = 0.5,     // Default: medium light (0.0=dark to 1.0=bright)
    .temperature = 25.0     // Default: room temperature (°C)
};

// Global sub-circuit library
SubCircuitLibrary g_subcircuit_library = {
    .count = 0,
    .next_id = 1
};

// Helper: Calculate LED saturation current (Is) to achieve target Vf at 20mA
// Uses: Vf = n*Vt * ln(I/Is + 1), solving for Is
static double led_calc_is_for_vf(double target_vf, double n, double vt) {
    double typical_current = 0.020;  // 20 mA
    double exp_term = exp(target_vf / (n * vt));
    double is = typical_current / (exp_term - 1.0);
    return (is > 1e-30) ? is : 1e-30;  // Clamp to avoid numerical issues
}

// Get LED parameters based on color
static void led_get_color_params(LEDColor color, double *vf, double *max_current, double *wavelength) {
    switch (color) {
        case LED_COLOR_INFRARED:
            *vf = 1.4; *max_current = 0.050; *wavelength = 850; break;
        case LED_COLOR_RED:
            *vf = 2.0; *max_current = 0.030; *wavelength = 630; break;
        case LED_COLOR_ORANGE:
            *vf = 2.1; *max_current = 0.030; *wavelength = 610; break;
        case LED_COLOR_YELLOW:
            *vf = 2.1; *max_current = 0.030; *wavelength = 590; break;
        case LED_COLOR_GREEN_STANDARD:
            *vf = 2.1; *max_current = 0.030; *wavelength = 565; break;
        case LED_COLOR_GREEN_PURE:
            *vf = 3.2; *max_current = 0.030; *wavelength = 525; break;
        case LED_COLOR_BLUE:
            *vf = 3.4; *max_current = 0.030; *wavelength = 470; break;
        case LED_COLOR_WHITE:
            *vf = 3.3; *max_current = 0.030; *wavelength = 0; break;  // No single wavelength
        case LED_COLOR_UV:
            *vf = 3.5; *max_current = 0.030; *wavelength = 395; break;
        default:  // Default to RED
            *vf = 2.0; *max_current = 0.030; *wavelength = 630; break;
    }
}

// Component type information table
// NOTE: Terminal positions must be multiples of GRID_SIZE (10) for proper grid alignment
// Array is sized to COMP_TYPE_COUNT to ensure all component types have entries
static const ComponentTypeInfo component_info[COMP_TYPE_COUNT] = {
    [COMP_NONE] = { "None", "?", 0, {}, 0, 0, {} },

    [COMP_GROUND] = {
        "Ground", "GND", 1,
        {{ 0, -20, "GND" }},
        40, 40,
        {}
    },

    [COMP_DC_VOLTAGE] = {
        "DC Voltage", "V", 2,
        {{ 0, -40, "+" }, { 0, 40, "-" }},
        40, 80,
        { .dc_voltage = {
            .voltage = 5.0,
            .r_series = 0.001,
            .ideal = true
        }}
    },

    [COMP_ARB_SOURCE] = {
        "Arb Source", "ARB", 2,
        {{ 0, -40, "+" }, { 0, 40, "-" }},
        40, 80,
        { .arb_source = {
            .table = 0,
            .period = 0.01,
            .amplitude = 1.0,
            .offset = 0.0
        }}
    },

    [COMP_AC_VOLTAGE] = {
        "AC Voltage", "~V", 2,
        {{ 0, -40, "+" }, { 0, 40, "-" }},
        40, 80,
        { .ac_voltage = {
            .amplitude = 5.0,
            .frequency = 60.0,
            .phase = 0.0,
            .offset = 0.0,
            .r_series = 0.001,
            .ideal = true
        }}
    },

    [COMP_DC_CURRENT] = {
        "DC Current", "I", 2,
        {{ 0, -40, "+" }, { 0, 40, "-" }},
        40, 80,
        { .dc_current = {
            .current = 0.001,
            .r_parallel = 1e9,
            .ideal = true
        }}
    },

    [COMP_RESISTOR] = {
        "Resistor", "R", 2,
        {{ -40, 0, "1" }, { 40, 0, "2" }},
        80, 20,
        { .resistor = {
            .resistance = 1000.0,
            .tolerance = 5.0,
            .power_rating = 0.25,
            .power_dissipated = 0.0,
            .temp_coeff = 100.0,    // 100 ppm/°C (typical for carbon film)
            .temp = 25.0,           // Room temperature
            .ideal = true
        }}
    },

    [COMP_LOAD_HP] = {
        "HP Load", "R", 2,
        {{ -40, 0, "1" }, { 40, 0, "2" }},
        80, 20,
        { .resistor = {
            .resistance = 1000.0,
            .tolerance = 5.0,
            .power_rating = 1e12,
            .power_dissipated = 0.0,
            .temp_coeff = 100.0,    // 100 ppm/°C (typical for carbon film)
            .temp = 25.0,           // Room temperature
            .ideal = true,
            .high_power = true
        }}
    },

    [COMP_CAPACITOR] = {
        "Capacitor", "C", 2,
        {{ -40, 0, "1" }, { 40, 0, "2" }},
        80, 30,
        { .capacitor = {
            .capacitance = 1e-6,
            .voltage = 0.0,
            .esr = 0.01,            // 10 mOhm ESR
            .esl = 1e-9,            // 1 nH ESL
            .leakage = 1e9,         // 1 GOhm leakage
            .v_half = 0.0,          // no DC-bias capacitance loss unless a part model asks for it
            .ideal = true
        }}
    },

    [COMP_CAPACITOR_ELEC] = {
        "Electrolytic Cap", "Ce", 2,
        {{ -40, 0, "+" }, { 40, 0, "-" }},
        80, 30,
        { .capacitor_elec = {
            .capacitance = 100e-6,
            .voltage = 0.0,
            .max_voltage = 25.0,
            .esr = 0.1,             // Higher ESR for electrolytics
            .leakage = 1e6,         // Lower leakage resistance
            .ideal = true
        }}
    },

    [COMP_INDUCTOR] = {
        "Inductor", "L", 2,
        {{ -40, 0, "1" }, { 40, 0, "2" }},
        80, 20,
        { .inductor = {
            .inductance = 1e-3,
            .current = 0.0,
            .dcr = 0.1,             // 100 mOhm DC resistance
            .r_parallel = 0,
            .i_sat = 0.0,           // DCR alone unless a saturation current is specified
            .ideal = true,
            .sat_floor = 0.1
        }}
    },

    [COMP_DIODE] = {
        "Diode", "D", 2,
        {{ -40, 0, "A" }, { 40, 0, "K" }},
        80, 20,
        { .diode = {
            .is = 1e-12,            // 1 pA saturation current
            .vt = 0.026,            // 26 mV thermal voltage
            .n = 1.0,               // Ideality factor
            .bv = 100.0,            // 100V reverse breakdown
            .ibv = 1e-10,           // Breakdown current
            .cjo = 1e-12,           // 1 pF junction capacitance
            .ideal = false          // Shockley by default; ideal = the 0.7 V switch model
        }}
    },

    [COMP_ZENER] = {
        "Zener Diode", "DZ", 2,
        {{ -40, 0, "A" }, { 40, 0, "K" }},
        80, 20,
        { .zener = {
            .is = 1e-12,
            .vt = 0.026,
            .n = 1.0,
            .vz = 5.1,              // 5.1V Zener voltage
            .rz = 5.0,              // 5 Ohm Zener impedance
            .iz_test = 5e-3,        // 5 mA test current
            .ideal = false
        }}
    },

    [COMP_SCHOTTKY] = {
        "Schottky Diode", "DS", 2,
        {{ -40, 0, "A" }, { 40, 0, "K" }},
        80, 20,
        { .schottky = {
            .is = 1e-8,             // Higher saturation current
            .vt = 0.026,
            .n = 1.05,              // Slightly higher ideality
            .vf = 0.3,              // 0.3V typical forward voltage
            .cjo = 5e-12,           // 5 pF junction capacitance
            .ideal = true
        }}
    },

    [COMP_LED] = {
        "LED", "LED", 2,
        {{ -40, 0, "A" }, { 40, 0, "K" }},
        80, 20,
        { .led = {
            .is = 5e-20,            // Calculated for Vf=2.0V @ 20mA (RED default)
            .vt = 0.026,
            .n = 2.0,               // Higher ideality for LED
            .vf = 2.0,              // 2.0V forward voltage (red)
            .max_current = 0.030,   // 30 mA max (standard 5mm LED)
            .wavelength = 630,      // Red (630 nm)
            .current = 0.0,
            .ideal = false,         // Use Shockley model
            .color = LED_COLOR_RED
        }}
    },

    [COMP_NPN_BJT] = {
        "NPN BJT", "Q", 3,
        {{ -20, 0, "B" }, { 20, -20, "C" }, { 20, 20, "E" }},
        60, 60,
        { .bjt = {
            .bf = 100.0,        // Forward current gain (beta)
            .is = 1e-14,        // Saturation current
            .vaf = 100.0,       // Forward Early voltage
            .nf = 1.0,          // Forward emission coefficient
            .br = 1.0,          // Reverse current gain
            .var = 100.0,       // Reverse Early voltage
            .nr = 1.0,          // Reverse emission coefficient
            .ise = 0.0,         // B-E leakage saturation current
            .isc = 0.0,         // B-C leakage saturation current
            .tf = 0.0,          // Forward transit time - zero until a part model sets it
            .tr = 0.0,          // Reverse transit time
            .cje = 0.0,         // B-E depletion capacitance
            .cjc = 0.0,         // B-C depletion capacitance
            .vje = 0.75,        // B-E junction potential
            .vjc = 0.75,        // B-C junction potential
            .temp = 300.0,      // Temperature (K)
            .ideal = true       // Use ideal (simplified) model
        }}
    },

    [COMP_PNP_BJT] = {
        "PNP BJT", "Q", 3,
        {{ -20, 0, "B" }, { 20, -20, "C" }, { 20, 20, "E" }},
        60, 60,
        { .bjt = {
            .bf = 100.0,
            .is = 1e-14,
            .vaf = 100.0,
            .nf = 1.0,
            .br = 1.0,
            .var = 100.0,
            .nr = 1.0,
            .ise = 0.0,
            .isc = 0.0,
            .tf = 0.0, .tr = 0.0, .cje = 0.0, .cjc = 0.0, .vje = 0.75, .vjc = 0.75,
            .temp = 300.0,
            .ideal = true
        }}
    },

    [COMP_NMOS] = {
        "NMOS", "M", 3,
        {{ -20, 0, "G" }, { 20, -20, "D" }, { 20, 20, "S" }},
        60, 60,
        { .mosfet = {
            .vth = 0.7,         // Threshold voltage (V)
            .kp = 110e-6,       // Transconductance parameter (A/V²)
            .lambda = 0.04,     // Channel length modulation (1/V)
            .w = 10e-6,         // Channel width (m) - 10um
            .l = 1e-6,          // Channel length (m) - 1um
            .tox = 10e-9,       // Gate oxide thickness (m) - 10nm
            .gamma = 0.4,       // Body effect coefficient (V^0.5)
            .phi = 0.65,        // Surface potential (V)
            .nsub = 1e15,       // Substrate doping (1/cm³)
            .cgso = 1e-10,      // Gate-source overlap capacitance (F/m)
            .cgdo = 1e-10,      // Gate-drain overlap capacitance (F/m)
            .cgbo = 1e-10,      // Gate-body overlap capacitance (F/m)
            .cj = 1e-4,         // Junction capacitance (F/m²)
            .vgs_prev = 0.0,    // Previous Vgs
            .vgd_prev = 0.0,    // Previous Vgd
            .i_cgs = 0.0,       // Gate-source capacitor current
            .i_cgd = 0.0,       // Gate-drain capacitor current
            .temp = 300.0,      // Temperature (K)
            .ideal = true       // Use ideal (simplified) model
        }}
    },

    [COMP_PMOS] = {
        "PMOS", "M", 3,
        {{ -20, 0, "G" }, { 20, -20, "D" }, { 20, 20, "S" }},
        60, 60,
        { .mosfet = {
            .vth = -0.7,        // Threshold voltage (V) - negative for PMOS
            .kp = 50e-6,        // Transconductance parameter (A/V²) - lower for PMOS
            .lambda = 0.04,     // Channel length modulation (1/V)
            .w = 10e-6,         // Channel width (m)
            .l = 1e-6,          // Channel length (m)
            .tox = 10e-9,       // Gate oxide thickness (m)
            .gamma = 0.4,       // Body effect coefficient (V^0.5)
            .phi = 0.65,        // Surface potential (V)
            .nsub = 1e15,       // Substrate doping (1/cm³)
            .cgso = 1e-10,      // Gate-source overlap capacitance (F/m)
            .cgdo = 1e-10,      // Gate-drain overlap capacitance (F/m)
            .cgbo = 1e-10,      // Gate-body overlap capacitance (F/m)
            .cj = 1e-4,         // Junction capacitance (F/m²)
            .vgs_prev = 0.0,    // Previous Vgs
            .vgd_prev = 0.0,    // Previous Vgd
            .i_cgs = 0.0,       // Gate-source capacitor current
            .i_cgd = 0.0,       // Gate-drain capacitor current
            .temp = 300.0,      // Temperature (K)
            .ideal = true       // Use ideal (simplified) model
        }}
    },

    [COMP_OPAMP] = {
        "Op-Amp", "U", 3,
        {{ -40, -20, "-" }, { -40, 20, "+" }, { 40, 0, "OUT" }},
        80, 60,
        { .opamp = {
            .gain = 100000.0,       // 100 dB open-loop gain
            .voffset = 0.0,         // No input offset
            .vmax = 15.0,           // +15V rail
            .vmin = -15.0,          // -15V rail
            .gbw = 1e6,             // 1 MHz gain-bandwidth product
            .slew_rate = 0.5,       // 0.5 V/us slew rate
            .r_in = 1e12,           // 1 TOhm input impedance
            .r_out = 75.0,          // 75 Ohm output impedance
            .i_bias = 1e-12,        // 1 pA input bias current
            .cmrr = 90.0,           // 90 dB CMRR
            .trapezoidal = true,
            .rail_to_rail = false,  // Not rail-to-rail
            .ideal = true           // Ideal mode by default
        }}
    },

    [COMP_OPAMP_FLIPPED] = {
        "OpAmp(flipped)", "U", 3,
        {{ -40, -20, "+" }, { -40, 20, "-" }, { 40, 0, "OUT" }},  // + on top, - on bottom
        80, 60,
        { .opamp = {
            .gain = 100000.0,       // 100 dB open-loop gain
            .voffset = 0.0,         // No input offset
            .vmax = 15.0,           // +15V rail
            .vmin = -15.0,          // -15V rail
            .gbw = 1e6,             // 1 MHz gain-bandwidth product
            .slew_rate = 0.5,       // 0.5 V/us slew rate
            .r_in = 1e12,           // 1 TOhm input impedance
            .r_out = 75.0,          // 75 Ohm output impedance
            .i_bias = 1e-12,        // 1 pA input bias current
            .cmrr = 90.0,           // 90 dB CMRR
            .trapezoidal = true,
            .rail_to_rail = false,  // Not rail-to-rail
            .ideal = true           // Ideal mode by default
        }}
    },

    // Waveform generators
    [COMP_SQUARE_WAVE] = {
        "Square Wave", "SQ", 2,
        {{ 0, -40, "+" }, { 0, 40, "-" }},
        40, 80,
        { .square_wave = {
            .amplitude = 5.0,
            .frequency = 1000.0,
            .phase = 0.0,
            .offset = 0.0,
            .duty = 0.5,
            .rise_time = 1e-9,
            .fall_time = 1e-9,
            .r_series = 0.001,
            .ideal = true
        }}
    },

    [COMP_TRIANGLE_WAVE] = {
        "Triangle Wave", "TRI", 2,
        {{ 0, -40, "+" }, { 0, 40, "-" }},
        40, 80,
        { .triangle_wave = {
            .amplitude = 5.0,
            .frequency = 1000.0,
            .phase = 0.0,
            .offset = 0.0,
            .r_series = 0.001,
            .ideal = true
        }}
    },

    [COMP_SAWTOOTH_WAVE] = {
        "Sawtooth Wave", "SAW", 2,
        {{ 0, -40, "+" }, { 0, 40, "-" }},
        40, 80,
        { .sawtooth_wave = {
            .amplitude = 5.0,
            .frequency = 1000.0,
            .phase = 0.0,
            .offset = 0.0,
            .r_series = 0.001,
            .ideal = true
        }}
    },

    [COMP_NOISE_SOURCE] = {
        "Noise Source", "N", 2,
        {{ 0, -40, "+" }, { 0, 40, "-" }},
        40, 80,
        { .noise_source = {
            .amplitude = 1.0,
            .seed = 12345,
            .bandwidth = 1e6,
            .r_series = 0.001,
            .ideal = true
        }}
    },

    [COMP_TEXT] = {
        "Text", "T", 0,  // No terminals
        {},
        80, 20,  // Default width/height for hit detection
        { .text = {
            .text = "Label",
            .font_size = 2,  // Normal size
            .color = 0xFFFFFFFF  // White
        }}
    },

    [COMP_SPST_SWITCH] = {
        "SPST Switch", "SW", 2,
        {{ -40, 0, "1" }, { 40, 0, "2" }},
        80, 30,
        { .switch_spst = {
            .closed = false,        // Default open
            .r_on = 0.01,           // 10 mOhm on-resistance
            .r_off = 1e15,          // 1 POhm off-resistance (must be >> 1/GMIN for proper isolation)
            .momentary = false,
            .default_closed = false
        }}
    },

    [COMP_SPDT_SWITCH] = {
        "SPDT Switch", "SW", 3,
        {{ -40, 0, "C" }, { 40, -20, "A" }, { 40, 20, "B" }},  // Common, A, B
        80, 50,
        { .switch_spdt = {
            .position = 0,          // Default to A
            .r_on = 0.01,
            .r_off = 1e15,          // Must be >> 1/GMIN for proper isolation
            .momentary = false,
            .default_pos = 0
        }}
    },

    [COMP_PUSH_BUTTON] = {
        "Push Button", "PB", 2,
        {{ -40, 0, "1" }, { 40, 0, "2" }},
        80, 30,
        { .push_button = {
            .pressed = false,
            .r_on = 0.01,
            .r_off = 1e15               // Must be >> 1/GMIN for proper isolation
        }}
    },

    [COMP_TRANSFORMER] = {
        "Transformer", "T", 4,
        {{ -50, -20, "P1" }, { -50, 20, "P2" }, { 50, -20, "S1" }, { 50, 20, "S2" }},
        100, 60,
        { .transformer = {
            .l_primary = 1.0721,        // a measured 1 kVA, 120 V toroid, see transformer_core
            .turns_ratio = 1.0,         // 1:1 ratio
            .coupling = 0.99,           // read by versions before the leakage below
            .r_primary = 0.277,
            .r_secondary = 0.3,
            .n_primary = 100,           // 100 turns primary
            .n_secondary = 100,         // 100 turns secondary
            .ideal = false,
            .center_tap = false,
            .l_leak = 197e-6,
            .r_core = 1415.5,
            .i_sat = 0.4359,
            .core_mu = 3393
        }}
    },

    [COMP_TRANSFORMER_CT] = {
        "Transformer CT", "T", 5,
        {{ -50, -20, "P1" }, { -50, 20, "P2" }, { 50, -30, "S1" }, { 50, 0, "CT" }, { 50, 30, "S2" }},
        100, 80,
        { .transformer = {
            .l_primary = 1.0721,        // a measured 1 kVA, 120 V toroid, see transformer_core
            .turns_ratio = 1.0,         // 1:1 ratio (full secondary)
            .coupling = 0.99,           // read by versions before the leakage below
            .r_primary = 0.277,
            .r_secondary = 0.3,         // both halves
            .n_primary = 100,           // 100 turns primary
            .n_secondary = 100,         // 100 turns secondary (50+50)
            .ideal = false,
            .center_tap = true,
            .l_leak = 197e-6,
            .r_core = 1415.5,
            .i_sat = 0.4359,
            .core_mu = 3393
        }}
    },

    // === ADDITIONAL PASSIVE COMPONENTS ===

    [COMP_POTENTIOMETER] = {
        "Potentiometer", "POT", 3,
        {{ -40, 0, "1" }, { 40, 0, "2" }, { 0, -20, "W" }},
        80, 40,
        { .potentiometer = {
            .resistance = 10000.0,      // 10k total resistance
            .wiper_pos = 0.5,           // Center position
            .tolerance = 20.0,
            .taper = 0,                 // Linear
            .ideal = true
        }}
    },

    [COMP_PHOTORESISTOR] = {
        "Photoresistor", "LDR", 2,
        {{ -40, 0, "1" }, { 40, 0, "2" }},
        80, 30,
        { .photoresistor = {
            .r_dark = 1e6,              // 1 MOhm in darkness
            .r_light = 100.0,           // 100 Ohm in bright light
            .light_level = 0.5,         // Medium light
            .gamma = 0.7,
            .ideal = true
        }}
    },

    [COMP_THERMISTOR] = {
        "Thermistor", "TH", 2,
        {{ -40, 0, "1" }, { 40, 0, "2" }},
        80, 30,
        { .thermistor = {
            .r_25 = 10000.0,            // 10k at 25°C
            .beta = 3950.0,             // Typical NTC beta
            .temp = 25.0,               // Room temperature
            .type = 0,                  // NTC
            .ideal = true
        }}
    },

    [COMP_MEMRISTOR] = {
        "Memristor", "MR", 2,
        {{ -40, 0, "1" }, { 40, 0, "2" }},
        80, 20,
        { .resistor = {
            .resistance = 1000.0,
            .tolerance = 10.0,
            .ideal = true
        }}
    },

    [COMP_FUSE] = {
        "Fuse", "F", 2,
        {{ -40, 0, "1" }, { 40, 0, "2" }},
        80, 20,
        { .fuse = {
            .rating = 1.0,              // 1A rating
            .resistance = 0.01,         // 10 mOhm cold resistance
            .i2t = 1.0,                 // I²t rating (A²s) - typical for 1A fast-blow
            .i2t_accumulated = 0.0,     // Accumulated energy starts at 0
            .current = 0.0,             // No current initially
            .blow_time = -1.0,          // Not blown (-1 means never blown)
            .blown = false,
            .ideal = true
        }}
    },

    [COMP_CRYSTAL] = {
        "Crystal", "Y", 2,
        {{ -40, 0, "1" }, { 40, 0, "2" }},
        80, 30,
        { .crystal = {
            /* A 100 kHz teaching crystal: high enough Q (2 pi f Ls / Rs = 314) to behave like
               quartz, low enough to integrate at the time steps these circuits run at. A real
               32.768 kHz watch part is Ls ~ 7900 H, Rs ~ 40k, Q ~ 40000. */
            .ls = 100e-3,               // 100 mH motional inductance
            .cs = 25.33e-12,            // with Ls gives fs = 100.0 kHz
            .rs = 200.0,                // Q = 314
            .cp = 33e-12,               // holder capacitance - a real HC-49 is 3..30 pF
            .ideal = false
        }}
    },

    [COMP_SPARK_GAP] = {
        "Spark Gap", "SG", 2,
        {{ -40, 0, "1" }, { 40, 0, "2" }},
        80, 30,
        { .spark_gap = {
            .gap_mm = 1.0,              // 4.5 kV breakdown
            .r_on = 1.0,
            .hold_current = 0.01,
            .quench_time = 2e-6,
            .conducting = false,
            .last_conduct_time = 0.0
        }}
    },

    [COMP_DELAY_LINE] = {
        "Delay Line", "TD", 2,
        {{ -40, 0, "1" }, { 40, 0, "2" }},
        80, 30,
        { .delay_line = {
            .z0 = 50.0,                 // RG-58 and most of the world
            .delay = 5e-9,              // about a metre of coax at 0.66 c
            .loss_db = 0.0,
            .ideal = true,
            .hist = NULL, .hist_t = NULL, .cap = 0, .head = 0, .count = 0
        }}
    },

    [COMP_TLINE] = {
        "Transmission Line", "TL", 2,
        {{ -40, 0, "1" }, { 40, 0, "2" }},
        80, 50,   /* the drawn body is 64 x 44: two masts and a catenary need the room */
        { .tline = {
            .length_mi = 100.0,
            .r_per_mi = 0.06,           // 345 kV twin Drake
            .x_per_mi = 0.55,
            .b_us_per_mi = 8.0,
            .model = 2
        }}
    },

    [COMP_SOURCE_3PH] = {
        "3-Phase Source", "G", 4,
        {{ 40, -20, "A" }, { 40, 0, "B" }, { 40, 20, "C" }, { 0, 40, "N" }},
        80, 80,
        { .source_3ph = {
            .v_peak = 392.0,            // 277 V rms L-N (480 V system)
            .frequency = 60.0,
            .phase = 0.0,
            .r_series = 0.001,
            .l_series = 0.0
        }}
    },

    [COMP_TOROID] = {
        "Toroid", "TL", 1,
        {{ 0, 40, "1" }},
        120, 90,
        { .toroid = {
            .major_in = 13.0,           // 4 x 13 inch: ~14.5 pF
            .minor_in = 4.0,
            .voltage = 0.0
        }}
    },

    // === ADDITIONAL SOURCES ===

    [COMP_AC_CURRENT] = {
        "AC Current", "~I", 2,
        {{ 0, -40, "+" }, { 0, 40, "-" }},
        40, 80,
        { .ac_current = {
            .amplitude = 0.001,         // 1mA peak
            .frequency = 60.0,
            .phase = 0.0,
            .offset = 0.0,
            .r_parallel = 1e9,
            .ideal = true
        }}
    },

    [COMP_CLOCK] = {
        "Clock", "CLK", 2,
        {{ 0, -40, "+" }, { 0, 40, "-" }},
        40, 80,
        { .clock = {
            .frequency = 1000.0,        // 1 kHz
            .v_low = 0.0,
            .v_high = 5.0,
            .duty = 0.5,
            .ideal = true
        }}
    },

    [COMP_VADC_SOURCE] = {
        "Variable DC", "VDC", 2,
        {{ 0, -40, "+" }, { 0, 40, "-" }},
        40, 80,
        { .dc_voltage = {
            .voltage = 5.0,
            .r_series = 0.001,
            .ideal = true
        }}
    },

    [COMP_AM_SOURCE] = {
        "AM Source", "AM", 2,
        {{ 0, -40, "+" }, { 0, 40, "-" }},
        40, 80,
        { .ac_voltage = {
            .amplitude = 5.0,
            .frequency = 1000.0,
            .phase = 0.0,
            .offset = 0.0,
            .ideal = true
        }}
    },

    [COMP_FM_SOURCE] = {
        "FM Source", "FM", 2,
        {{ 0, -40, "+" }, { 0, 40, "-" }},
        40, 80,
        { .ac_voltage = {
            .amplitude = 5.0,
            .frequency = 1000.0,
            .phase = 0.0,
            .offset = 0.0,
            .ideal = true
        }}
    },

    [COMP_BATTERY] = {
        "Battery", "BAT", 2,
        {{ 0, -40, "+" }, { 0, 40, "-" }},
        40, 80,
        { .battery = {
            .nominal_voltage = 1.5,       // AA battery
            .capacity_mah = 2500.0,       // Typical AA capacity
            .internal_r = 0.1,            // 100mOhm internal resistance
            .charge_state = 1.0,          // Fully charged
            .charge_coulombs = 9000.0,    // 2500mAh * 3.6 = 9000 C
            .current_draw = 0.0,
            .v_cutoff = 0.9,              // Cutoff voltage
            .discharged = false,
            .ideal = false,               // Non-ideal by default for discharge
            /* A single alkaline AA, which is what a battery symbol has always meant here.
               Everything above is derived from these four by component_battery_refresh, so the
               numbers are only defaults until the part is created. */
            .chemistry = BATT_ALKALINE,
            .cells_series = 1,
            .cells_parallel = 1,
            .c_rating = 0.2,
            .cell_capacity_mah = 2500.0
        }}
    },

    [COMP_PULSE_SOURCE] = {
        "Pulse Source", "PLS", 2,
        {{ 0, -40, "+" }, { 0, 40, "-" }},
        40, 80,
        { .pulse_source = {
            .v_low = 0.0,
            .v_high = 5.0,
            .delay = 0.0,
            .rise_time = 1e-9,
            .fall_time = 1e-9,
            .pulse_width = 0.0005,      // 500us
            .period = 0.001,            // 1ms
            .r_series = 0.001,
            .ideal = true
        }}
    },

    [COMP_PULSE_CURRENT] = {
        "Pulse Current", "IP", 2,
        {{ 0, -40, "+" }, { 0, 40, "-" }},
        40, 80,
        { .pulse_source = {
            .v_low = 0, .v_high = 1e-3, .delay = 0,
            .rise_time = 1e-9, .fall_time = 1e-9,
            .pulse_width = 5e-4, .period = 1e-3, .ideal = true
        }}
    },

    [COMP_PWM_SOURCE] = {
        "PWM Source", "PWM", 2,
        {{ 0, -40, "+" }, { 0, 40, "-" }},
        40, 80,
        { .pwm_source = {
            .amplitude = 5.0,
            .frequency = 1000.0,        // 1 kHz PWM
            .duty = 0.5,
            .offset = 0.0,
            .r_series = 0.001,
            .ideal = true
        }}
    },

    [COMP_PWL_SOURCE] = {
        "PWL Source", "PWL", 2,
        {{ 0, -40, "+" }, { 0, 40, "-" }},
        40, 80,
        { .pwl_source = {
            .times = {0.0, 0.001, 0.002, 0.003, 0.004},  // Example: 0, 1ms, 2ms, 3ms, 4ms
            .values = {0.0, 5.0, 5.0, 0.0, 0.0},        // Step up to 5V, hold, step down
            .num_points = 5,
            .repeat = true,
            .repeat_period = 0.0,       // Auto from last time point
            .r_series = 0.001,
            .ideal = true
        }}
    },

    [COMP_EXPR_SOURCE] = {
        "Formula Voltage", "B", 2,
        {{ 0, -40, "+" }, { 0, 40, "-" }},
        40, 80,
        { .expr_source = {
            .expression = "5*sin(2*pi*60*time)",
            .r_series = 0.001,
            .ideal = true
        }}
    },

    [COMP_EXPR_CURRENT] = {
        "Formula Current", "B", 2,
        {{ 0, -40, "+" }, { 0, 40, "-" }},
        40, 80,
        { .expr_source = {
            .expression = "1m*sin(2*pi*60*time)",
            .ideal = true
        }}
    },

    [COMP_MOS_BSIM3] = {
        "MOSFET (BSIM3)", "M", 4,
        {{ -20, 0, "G" }, { 20, -20, "D" }, { 20, 20, "S" }, { 20, 0, "B" }},
        60, 60,
        { .bsim3 = {
            .w = 10e-6, .l = 1e-6, .many = 1,
            .card = {
#define X(name, value) .name = value,
                BSIM3_VALUES(X)
#undef X
            }
        }}
    },

    [COMP_VA] = {
        "Verilog-A Model", "N", 2,      /* as many pins as its module has, see va_become */
        {{ -60, 0, "1" }, { 60, 0, "2" }},
        100, 60,
        { .va = { .many = 1 } }
    },

    [COMP_LOGIC_CELL] = {
        "Logic Cell", "U", 4,           /* two more pins than it has inputs, see component_cell_become */
        {{ 0, -40, "V+" }, { 0, 40, "V-" }, { -60, 0, "A" }, { 60, 0, "Y" }},
        80, 60,
        /* The levels and resistances of a standard 5 V logic family: 0.09 V behind 7 ohms and 3.5 V behind
           140 ohms, with inputs that read 0 below 0.8 V and 1 above 2 V */
        { .logic_cell = { .v_low = 0.8, .v_high = 2.0, .r = {7.13, 389, 467, 200}, .kind = 0, .inputs = 1 } }
    },

    // === ADDITIONAL DIODES ===

    [COMP_VARACTOR] = {
        "Varactor", "DV", 2,
        {{ -40, 0, "A" }, { 40, 0, "K" }},
        80, 20,
        { .diode = {
            .is = 1e-14,
            .vt = 0.026,
            .n = 1.0,
            .cjo = 50e-12,
            .vj = 0.75, .grading = 0.5,
            .ideal = false
        }}
    },

    [COMP_TUNNEL_DIODE] = {
        "Tunnel Diode", "DT", 2,
        {{ -40, 0, "A" }, { 40, 0, "K" }},
        80, 20,
        /* 1N3712, typical at 25 C, from General Electric's sheet for 1N3712 to 1N3721. The capacitance is 5 pF at
           the valley, and its curve over forward voltage gives the other two. */
        { .diode = {
            .n = 1.0,
            .cjo = 3.7e-12, .vj = 0.77, .grading = 0.5,
            .tunnel = {1e-3, 0.065, 0.12e-3, 0.35, 0.5},
            .ideal = false
        }}
    },

    [COMP_PHOTODIODE] = {
        "Photodiode", "PD", 2,
        {{ -40, 0, "A" }, { 40, 0, "K" }},
        80, 20,
        /* BPW34 at 25 C, from Vishay's sheet: 70 uA at 1000 lux, 350 mV open at 47 uA, 2 nA in the dark at 10 V,
           70 pF at 0 V and 25 pF at 3 V, and at least 60 V at 100 uA. Is, ISR and Vj follow from those. */
        { .diode = {
            .light = 70e-6,
            .is = 5.7e-11,
            .vt = 0.026,
            .n = 1.0,
            .isr = 4.1e-10, .nr = 2,
            .vbr = 60, .ibr = 1e-4,
            .cjo = 70e-12, .vj = 0.44, .grading = 0.5,
            .eg = 1.11, .xti = 3, .tnom = 298.15,
            .ideal = true
        }}
    },

    // === ADDITIONAL TRANSISTORS ===

    /* Two transistors, the first driving the second. The numbers make the typical curves of an MPSA14 from 1 mA to
       100 mA: a gain of 100,000, 1.22 V from base to emitter and 0.69 V from collector to emitter at 10 mA. */
    [COMP_NPN_DARLINGTON] = {
        "NPN Darlington", "QD", 3,
        {{ -20, 0, "B" }, { 20, -20, "C" }, { 20, 20, "E" }},
        60, 60,
        { .bjt = {
            .bf = 90e3, .is = 2.2e-14, .vaf = 60, .ikf = 0.9, .br = 5, .xtb = 1.28,
            .nf = 1, .nr = 1, .var = 100, .temp = 300, .tnom = 298.15, .eg = 1.2, .xti = 3,
            .tf = 0.45e-9, .cje = 24e-12, .vje = 0.75, .cjc = 7.7e-12, .vjc = 0.75, .mjc = 0.353,
            .power_rating = 0.625       // a TO-92
        }}
    },

    /* The curves of an MMBTA64, whose gain rises with the current: 20,000 at 1 mA and 38,000 at 100 mA */
    [COMP_PNP_DARLINGTON] = {
        "PNP Darlington", "QD", 3,
        {{ -20, 0, "B" }, { 20, -20, "C" }, { 20, 20, "E" }},
        60, 60,
        { .bjt = {
            .bf = 52e3, .is = 1.2e-14, .vaf = 25, .ikf = 0.4, .br = 5, .xtb = 2.2, .ise = 6e-14, .ne = 1.5,
            .nf = 1, .nr = 1, .var = 100, .temp = 300, .tnom = 298.15, .eg = 1.2, .xti = 3,
            .tf = 0.4e-9, .cje = 75e-12, .vje = 0.75, .cjc = 7.7e-12, .vjc = 0.75, .mjc = 0.353,
            .power_rating = 0.225       // a SOT-23 on an FR-5 board
        }}
    },

    [COMP_NJFET] = {
        "N-JFET", "J", 3,
        {{ -20, 0, "G" }, { 20, -20, "D" }, { 20, 20, "S" }},
        60, 60,
        { .jfet = {
            .idss = 10e-3,              // 10mA IDSS
            .vp = -2.0,                 // -2V pinch-off
            .lambda = 0.01,
            .beta = 2.5e-3,             // IDSS / Vp^2
            .temp = 300.0,
            .ideal = true
        }}
    },

    [COMP_PJFET] = {
        "P-JFET", "J", 3,
        {{ -20, 0, "G" }, { 20, -20, "D" }, { 20, 20, "S" }},
        60, 60,
        { .jfet = {
            .idss = 10e-3,
            .vp = 2.0,                  // +2V pinch-off for P-channel
            .lambda = 0.01,
            .beta = 2.5e-3,
            .temp = 300.0,
            .ideal = true
        }}
    },

    // === THYRISTORS ===

    [COMP_SCR] = {
        "SCR", "SCR", 3,
        {{ -20, 0, "G" }, { 20, -20, "A" }, { 20, 20, "K" }},
        60, 60,
        { .scr = {
            .vgt = 0.7,
            .igt = 10e-3,
            .ih = 10e-3,
            .vf = 1.5,
            .on = false,
            .ideal = true
        }}
    },

    [COMP_DIAC] = {
        "DIAC", "DC", 2,
        {{ -40, 0, "1" }, { 40, 0, "2" }},
        80, 20,
        { .diac = {
            .vbo = 30.0,                // 30V breakover
            .vf = 2.0,
            .ideal = true
        }}
    },

    [COMP_TRIAC] = {
        "TRIAC", "TR", 3,
        {{ -20, 0, "G" }, { 20, -20, "MT1" }, { 20, 20, "MT2" }},
        60, 60,
        { .triac = {
            .vgt = 1.0,
            .igt = 25e-3,
            .ih = 25e-3,
            .vf = 1.5,
            .on = false,
            .ideal = true
        }}
    },

    /* 2N2646, off its data sheet: see docs/DEVICE_MODELS.md */
    [COMP_UJT] = {
        "UJT", "UJT", 3,
        {{ -20, 0, "E" }, { 20, -20, "B2" }, { 20, 20, "B1" }},
        60, 60,
        { .ujt = {
            .eta = 0.655, .rbb = 7000, .tc = 0.005, .is = 1.573e-9, .n = 2, .rs = 44, .a1 = 3.148, .a2 = 0.0230, .tau = 1e-6
        }}
    },

    // === OP-AMPS & AMPLIFIERS ===

    [COMP_OPAMP_REAL] = {
        "Real Op-Amp", "U", 3,
        {{ -40, -20, "-" }, { -40, 20, "+" }, { 40, 0, "OUT" }},
        80, 60,
        { .opamp = {
            .gain = 100000.0,
            .voffset = 1e-3,            // 1mV offset
            .vmax = 15.0,
            .vmin = -15.0,
            .gbw = 1e6,
            .slew_rate = 0.5,
            .r_in = 1e6,                // 1 MOhm (finite)
            .r_out = 75.0,
            .i_bias = 100e-9,           // 100nA bias current
            .cmrr = 80.0,
            .trapezoidal = true,
            .rail_to_rail = false,
            .ideal = false
        }}
    },

    [COMP_OTA] = {
        "OTA", "OTA", 4,
        {{ -40, -20, "-" }, { -40, 20, "+" }, { 40, 0, "OUT" }, { 0, 30, "Iabc" }},
        80, 70,
        { .opamp = {
            .vmax = 15.0,
            .vmin = -15.0
        }}
    },

    [COMP_CCII_PLUS] = {
        "CCII+", "CCII", 3,
        {{ -40, 0, "X" }, { 0, -30, "Y" }, { 40, 0, "Z" }},
        80, 60,
        { .controlled_source = {
            .gain = 1.0,
            .ideal = true
        }}
    },

    [COMP_CCII_MINUS] = {
        "CCII-", "CCII", 3,
        {{ -40, 0, "X" }, { 0, -30, "Y" }, { 40, 0, "Z" }},
        80, 60,
        { .controlled_source = {
            .gain = -1.0,
            .ideal = true
        }}
    },

    // === CONTROLLED SOURCES ===

    [COMP_VCVS] = {
        /* All four pins used to be called "+" and "-", which named the polarity and left the far
           more important half unsaid: which pair is the control port and which is the source.
           The renderer draws these names now, so they have to say it. */
        "VCVS", "E", 4,
        {{ -40, -20, "C+" }, { -40, 20, "C-" }, { 40, -20, "+" }, { 40, 20, "-" }},
        80, 60,
        { .controlled_source = {
            .gain = 1.0,                // V/V
            .ideal = true
        }}
    },

    [COMP_VCCS] = {
        "VCCS", "G", 4,
        {{ -40, -20, "C+" }, { -40, 20, "C-" }, { 40, -20, "+" }, { 40, 20, "-" }},
        80, 60,
        { .controlled_source = {
            .gain = 0.001,              // A/V (1 mS)
            .ideal = true
        }}
    },

    [COMP_CCVS] = {
        /* I+ / I- rather than C+ / C-: this control port is a current sense, so it is a near
           short (r_in below) and the current goes THROUGH it. The symbol draws it closed for
           the same reason the voltage-controlled pair is drawn open. */
        "CCVS", "H", 4,
        {{ -40, -20, "I+" }, { -40, 20, "I-" }, { 40, -20, "+" }, { 40, 20, "-" }},
        80, 60,
        { .controlled_source = {
            .gain = 1000.0,             // V/A (1k transresistance)
            .r_in = 0.001,              // Sensing resistance
            .ideal = true
        }}
    },

    [COMP_CCCS] = {
        "CCCS", "F", 4,
        {{ -40, -20, "I+" }, { -40, 20, "I-" }, { 40, -20, "+" }, { 40, 20, "-" }},
        80, 60,
        { .controlled_source = {
            .gain = 1.0,                // A/A
            .r_in = 0.001,
            .ideal = true
        }}
    },

    // === ADDITIONAL SWITCHES ===

    [COMP_DPDT_SWITCH] = {
        "DPDT Switch", "SW", 4,
        {{ -40, -20, "C1" }, { -40, 20, "C2" }, { 40, -20, "A" }, { 40, 20, "B" }},
        80, 60,
        { .switch_spdt = {
            .position = 0,
            .r_on = 0.01,
            .r_off = 1e9,
            .momentary = false,
            .default_pos = 0
        }}
    },

    [COMP_RELAY] = {
        "Relay", "K", 4,
        {{ -40, -20, "C+" }, { -40, 20, "C-" }, { 40, -20, "NO" }, { 40, 20, "COM" }},
        80, 60,
        { .relay = {
            .v_coil = 12.0,
            .r_coil = 200.0,
            .l_coil = 0.1,              // 100mH coil inductance (for kickback)
            .i_pickup = 0.05,           // 50mA pickup (pull-in)
            .i_dropout = 0.01,          // 10mA dropout (release)
            .r_contact_on = 0.1,
            .r_contact_off = 1e9,
            .i_coil = 0.0,              // Initial coil current
            .energized = false,
            .ideal = false              // Non-ideal by default for kickback
        }}
    },

    /* Fourteen I/O down the two sides and ground at the bottom, laid out the way the board is:
       the digital pins on one side, the analog ones with them, ground where a wire can reach it
       without crossing anything. The terminal names are the pin names the code uses, so a build
       table can wire to D13 by name. */
    [COMP_MCU] = {
        "Programmable Block", "MCU", MCU_PINS,
        {{ -70, -120, "D2" }, { -70, -80, "D3" }, { -70, -40, "D4" }, { -70, 0, "D5" },
         { -70, 40, "D6" },   { -70, 80, "D7" },  { -70, 120, "D8" },
         { 70, -120, "D9" },  { 70, -80, "D10" }, { 70, -40, "D11" }, { 70, 0, "D12" },
         { 70, 40, "D13" },   { 70, 80, "A0" },   { 70, 120, "A1" },
         { 0, 160, "GND" }},
        140, 280,
        { .mcu = {
            .source = "void setup() {\n"
                      "  pinMode(13, OUTPUT);\n"
                      "}\n"
                      "\n"
                      "void loop() {\n"
                      "  digitalWrite(13, HIGH);\n"
                      "  delay(500);\n"
                      "  digitalWrite(13, LOW);\n"
                      "  delay(500);\n"
                      "}\n",
            .vcc = 5.0,
            .r_out = 25.0,          /* what an AVR port pin actually is, near enough */
            .r_in = 1e8,            /* high impedance, but a node still needs somewhere to go */
            .r_pullup = 30000.0,    /* the internal pull-up, 20-50k on the real part */
            .pwm_hz = 490.0,
            .compiled = false
        }}
    },

    /* Terminals: two poles, each a common with an NC and an NO throw, plus the control input.
       A common sits between its two throws so the changeover reads as one, and the control
       enters from below like every other driven part here. */
    [COMP_DPDT_DRIVEN] = {
        "DPDT (driven)", "DPDTd", 7,
        {{ -50, -40, "1C" }, { 50, -60, "1NC" }, { 50, -20, "1NO" },
         { -50,  40, "2C" }, { 50,  20, "2NC" }, { 50,  60, "2NO" },
         { 0, 80, "CTL" }},
        100, 140,
        { .dpdt_driven = {
            .v_on = 2.5,
            .r_on = 1.0,
            .r_off = 1e9,
            .thrown = false,
            .ideal = true
        }}
    },
    /* One pole of the above. The common sits between its two contacts and the control enters
       from below, as on the DPDT; NC is the contact it rests on, NO the one a high control
       throws it to. */
    [COMP_SPDT_DRIVEN] = {
        "SPDT (driven)", "SPDTd", 4,
        {{ -50, 0, "C" }, { 50, -20, "NC" }, { 50, 20, "NO" }, { 0, 40, "CTL" }},
        100, 80,
        { .dpdt_driven = {
            .v_on = 2.5,
            .r_on = 1.0,
            .r_off = 1e9,
            .thrown = false,
            .ideal = true
        }}
    },
    [COMP_ANALOG_SWITCH] = {
        "Analog Switch", "ASW", 3,
        {{ -40, 0, "IN" }, { 40, 0, "OUT" }, { 0, 20, "CTL" }},
        80, 40,
        { .analog_switch = {
            .v_on = 2.5,
            .v_off = 0.8,
            .r_on = 100.0,
            .r_off = 1e9,
            .state = false,
            .ideal = true
        }}
    },

    // === LOGIC GATES ===

    [COMP_LOGIC_INPUT] = {
        "Logic Input", "IN", 1,
        {{ 20, 0, "OUT" }},
        40, 30,
        { .logic_input = {
            .state = false,
            .v_low = 0.0,
            .v_high = 5.0,
            .r_out = 100.0
        }}
    },

    [COMP_LOGIC_OUTPUT] = {
        "Logic Output", "OUT", 1,
        {{ -20, 0, "IN" }},
        40, 30,
        { .logic_output = {
            .v_threshold = 2.5,
            .state = false
        }}
    },

    [COMP_NOT_GATE] = {
        "NOT Gate", "NOT", 2,
        {{ -40, 0, "IN" }, { 40, 0, "OUT" }},
        80, 40,
        { .logic_gate = {
            .v_low = 0.0,
            .v_high = 5.0,
            .v_threshold = 2.5,
            .r_out = 100.0,
            .prop_delay = 10e-9,
            .num_inputs = 1,
            .state = false,
            .ideal = true
        }}
    },

    [COMP_AND_GATE] = {
        "AND Gate", "AND", 3,
        {{ -40, -20, "A" }, { -40, 20, "B" }, { 40, 0, "OUT" }},
        80, 50,
        { .logic_gate = {
            .v_low = 0.0,
            .v_high = 5.0,
            .v_threshold = 2.5,
            .r_out = 100.0,
            .prop_delay = 10e-9,
            .num_inputs = 2,
            .state = false,
            .ideal = true
        }}
    },

    [COMP_OR_GATE] = {
        "OR Gate", "OR", 3,
        {{ -40, -20, "A" }, { -40, 20, "B" }, { 40, 0, "OUT" }},
        80, 50,
        { .logic_gate = {
            .v_low = 0.0,
            .v_high = 5.0,
            .v_threshold = 2.5,
            .r_out = 100.0,
            .prop_delay = 10e-9,
            .num_inputs = 2,
            .state = false,
            .ideal = true
        }}
    },

    [COMP_NAND_GATE] = {
        "NAND Gate", "NAND", 3,
        {{ -40, -20, "A" }, { -40, 20, "B" }, { 40, 0, "OUT" }},
        80, 50,
        { .logic_gate = {
            .v_low = 0.0,
            .v_high = 5.0,
            .v_threshold = 2.5,
            .r_out = 100.0,
            .prop_delay = 10e-9,
            .num_inputs = 2,
            .state = false,
            .ideal = true
        }}
    },

    [COMP_NOR_GATE] = {
        "NOR Gate", "NOR", 3,
        {{ -40, -20, "A" }, { -40, 20, "B" }, { 40, 0, "OUT" }},
        80, 50,
        { .logic_gate = {
            .v_low = 0.0,
            .v_high = 5.0,
            .v_threshold = 2.5,
            .r_out = 100.0,
            .prop_delay = 10e-9,
            .num_inputs = 2,
            .state = false,
            .ideal = true
        }}
    },

    [COMP_XOR_GATE] = {
        "XOR Gate", "XOR", 3,
        {{ -40, -20, "A" }, { -40, 20, "B" }, { 40, 0, "OUT" }},
        80, 50,
        { .logic_gate = {
            .v_low = 0.0,
            .v_high = 5.0,
            .v_threshold = 2.5,
            .r_out = 100.0,
            .prop_delay = 10e-9,
            .num_inputs = 2,
            .state = false,
            .ideal = true
        }}
    },

    [COMP_XNOR_GATE] = {
        "XNOR Gate", "XNOR", 3,
        {{ -40, -20, "A" }, { -40, 20, "B" }, { 40, 0, "OUT" }},
        80, 50,
        { .logic_gate = {
            .v_low = 0.0,
            .v_high = 5.0,
            .v_threshold = 2.5,
            .r_out = 100.0,
            .prop_delay = 10e-9,
            .num_inputs = 2,
            .state = false,
            .ideal = true
        }}
    },

    [COMP_BUFFER] = {
        "Buffer", "BUF", 2,
        {{ -40, 0, "IN" }, { 40, 0, "OUT" }},
        80, 40,
        { .logic_gate = {
            .v_low = 0.0,
            .v_high = 5.0,
            .v_threshold = 2.5,
            .r_out = 100.0,
            .prop_delay = 5e-9,
            .num_inputs = 1,
            .state = false,
            .ideal = true
        }}
    },

    [COMP_TRISTATE_BUF] = {
        "Tri-State Buf", "TRI", 3,
        {{ -40, 0, "IN" }, { 40, 0, "OUT" }, { 0, 20, "EN" }},
        80, 50,
        { .logic_gate = {
            .v_low = 0.0,
            .v_high = 5.0,
            .v_threshold = 2.5,
            .r_out = 100.0,
            .prop_delay = 10e-9,
            .num_inputs = 2,
            .state = false,
            .ideal = true
        }}
    },

    [COMP_SCHMITT_INV] = {
        "Schmitt Inv", "SINV", 2,
        {{ -40, 0, "IN" }, { 40, 0, "OUT" }},
        80, 40,
        { .logic_gate = {
            .v_low = 0.0,
            .v_high = 5.0,
            .v_threshold = 2.25,        // Midway between the two levels, see SCHMITT_HYSTERESIS
            .r_out = 100.0,
            .prop_delay = 15e-9,
            .num_inputs = 1,
            .state = false,
            .ideal = true
        }}
    },

    [COMP_SCHMITT_BUF] = {
        "Schmitt Buf", "SBUF", 2,
        {{ -40, 0, "IN" }, { 40, 0, "OUT" }},
        80, 40,
        { .logic_gate = {
            .v_low = 0.0,
            .v_high = 5.0,
            .v_threshold = 2.25,
            .r_out = 100.0,
            .prop_delay = 15e-9,
            .num_inputs = 1,
            .state = false,
            .ideal = true
        }}
    },

    // === DIGITAL ICs ===

    [COMP_D_FLIPFLOP] = {
        "D Flip-Flop", "DFF", 4,
        {{ -40, -20, "D" }, { -40, 20, "CLK" }, { 40, -20, "Q" }, { 40, 20, "Qn" }},
        80, 60,
        { .logic_gate = {
            .v_low = 0.0,
            .v_high = 5.0,
            .v_threshold = 2.5,
            .r_out = 100.0,
            .state = false,
            .ideal = true
        }}
    },

    [COMP_JK_FLIPFLOP] = {
        "JK Flip-Flop", "JKFF", 5,
        {{ -40, -20, "J" }, { -40, 0, "CLK" }, { -40, 20, "K" }, { 40, -20, "Q" }, { 40, 20, "Qn" }},
        80, 70,
        { .logic_gate = {
            .v_low = 0.0,
            .v_high = 5.0,
            .v_threshold = 2.5,
            .r_out = 100.0,
            .state = false,
            .ideal = true
        }}
    },

    [COMP_T_FLIPFLOP] = {
        "T Flip-Flop", "TFF", 3,
        {{ -40, 0, "T" }, { 40, -20, "Q" }, { 40, 20, "Qn" }},
        80, 50,
        { .logic_gate = {
            .v_low = 0.0,
            .v_high = 5.0,
            .v_threshold = 2.5,
            .r_out = 100.0,
            .state = false,
            .ideal = true
        }}
    },

    [COMP_SR_LATCH] = {
        "SR Latch", "SR", 4,
        {{ -40, -20, "S" }, { -40, 20, "R" }, { 40, -20, "Q" }, { 40, 20, "Qn" }},
        80, 60,
        { .logic_gate = {
            .v_low = 0.0,
            .v_high = 5.0,
            .v_threshold = 2.5,
            .r_out = 100.0,
            .state = false,
            .ideal = true
        }}
    },

    /* Four bits, a reset and a carry, so it can actually drive a BCD decoder and chain into the
       next digit. It used to be two output pins with no logic behind them at all - nothing ever
       incremented it. */
    [COMP_COUNTER] = {
        /* Q0..Q3 sit on the same 40 px pitch as the BCD decoder's A..D, so a counter feeding a
           decoder is four straight wires. CARRY goes on the bottom edge, out of their way. */
        "Counter", "CNT", 7,
        {{ -40, -40, "CLK" }, { -40, 40, "RST" },
         { 40, -60, "Q0" }, { 40, -20, "Q1" }, { 40, 20, "Q2" }, { 40, 60, "Q3" }, { 0, 70, "CY" }},
        80, 140,
        { .counter = {
            .modulus = 10,          // a decade counter by default: 0..9
            .count = 0,
            .wrapped = false,
            .v_low = 0.0,
            .v_high = 5.0,
            .v_threshold = 2.5,
            .r_out = 100.0,
            .ideal = true
        }}
    },

    [COMP_SHIFT8] = {
        "8-bit Serial Shift Register", "U", 6,
        {{ -60, -30, "D" }, { 60, -30, "Q" }, { -60, 0, "CLK" },
         { -60, 30, "/CS" }, { 60, 0, "VCC" }, { 60, 30, "GND" }},
        120, 100, { .logic_gate = { .r_out = 10.0 } }
    },

    [COMP_SHIFT_REG] = {
        "Shift Register", "SR", 4,
        {{ -40, -20, "DIN" }, { -40, 20, "CLK" }, { 40, -20, "Q0" }, { 40, 20, "Q1" }},
        80, 60,
        { .logic_gate = {
            .v_low = 0.0,
            .v_high = 5.0,
            .v_threshold = 2.5,
            .r_out = 100.0,
            .state = false,
            .ideal = true
        }}
    },

    [COMP_MUX_2TO1] = {
        "2:1 Mux", "MUX", 4,
        {{ -40, -20, "A" }, { -40, 20, "B" }, { 0, 30, "SEL" }, { 40, 0, "Y" }},
        80, 70,
        { .logic_gate = {
            .v_low = 0.0,
            .v_high = 5.0,
            .v_threshold = 2.5,
            .r_out = 100.0,
            .state = false,
            .ideal = true
        }}
    },

    [COMP_DEMUX_1TO2] = {
        "1:2 Demux", "DEMUX", 4,
        {{ -40, 0, "IN" }, { 0, 30, "SEL" }, { 40, -20, "Y0" }, { 40, 20, "Y1" }},
        80, 70,
        { .logic_gate = {
            .v_low = 0.0,
            .v_high = 5.0,
            .v_threshold = 2.5,
            .r_out = 100.0,
            .state = false,
            .ideal = true
        }}
    },

    [COMP_DECODER] = {
        "Decoder", "DEC", 4,
        {{ -40, 0, "IN" }, { 40, -20, "Y0" }, { 40, 0, "Y1" }, { 40, 20, "Y2" }},
        80, 70,
        { .logic_gate = {
            .v_low = 0.0,
            .v_high = 5.0,
            .v_threshold = 2.5,
            .r_out = 100.0,
            .state = false,
            .ideal = true
        }}
    },

    [COMP_BCD_DECODER] = {
        "BCD Decoder", "DEC", 11,
        {{ -40, -60, "A" }, { -40, -20, "B" }, { -40, 20, "C" }, { -40, 60, "D" },
         { 40, -60, "a" }, { 40, -40, "b" }, { 40, -20, "c" }, { 40, 0, "d" },
         { 40, 20, "e" }, { 40, 40, "f" }, { 40, 60, "g" }},
        80, 140,
        { .bcd_decoder = {
            .v_low = 0.0,
            .v_high = 5.0,
            .v_threshold = 2.5,
            .active_low = false,        // lights a common-cathode digit, as the display is when placed
            .blanking = false,
            .lamp_test = false,
            .ideal = true,
            .bcd = true
        }}
    },

    [COMP_HALF_ADDER] = {
        "Half Adder", "HA", 4,
        {{ -40, -20, "A" }, { -40, 20, "B" }, { 40, -20, "S" }, { 40, 20, "C" }},
        80, 60,
        { .logic_gate = {
            .v_low = 0.0,
            .v_high = 5.0,
            .v_threshold = 2.5,
            .r_out = 100.0,
            .state = false,
            .ideal = true
        }}
    },

    [COMP_FULL_ADDER] = {
        "Full Adder", "FA", 5,
        {{ -40, -20, "A" }, { -40, 0, "B" }, { -40, 20, "Cin" }, { 40, -20, "S" }, { 40, 20, "Cout" }},
        80, 70,
        { .logic_gate = {
            .v_low = 0.0,
            .v_high = 5.0,
            .v_threshold = 2.5,
            .r_out = 100.0,
            .state = false,
            .ideal = true
        }}
    },

    // === MIXED SIGNAL ===

    [COMP_555_TIMER] = {
        "555 Timer", "555", 5,
        {{ -40, -20, "VCC" }, { -40, 20, "GND" }, { 0, -30, "TRG" }, { 0, 30, "THR" }, { 40, 0, "OUT" }},
        80, 80,
        { .timer_555 = {
            .r1 = 10000.0,
            .r2 = 10000.0,
            .c = 10e-6,
            .mode = 0,                  // Astable
            .vcc = 5.0,
            .output = false,
            .cap_voltage = 0.0,
            .ideal = true
        }}
    },

    [COMP_DAC] = {
        "DAC", "DAC", 4,
        {{ -40, -20, "D0" }, { -40, 20, "D1" }, { 40, 0, "OUT" }, { 0, 30, "REF" }},
        80, 70,
        { .controlled_source = {
            .gain = 1.0,
            .ideal = true
        }}
    },

    [COMP_ADC] = {
        "ADC", "ADC", 4,
        {{ -40, 0, "IN" }, { 0, 30, "REF" }, { 40, -20, "D0" }, { 40, 20, "D1" }},
        80, 70,
        { .controlled_source = {
            .gain = 1.0,
            .ideal = true
        }}
    },

    [COMP_VCO] = {
        "VCO", "VCO", 3,
        {{ -40, 0, "VIN" }, { 40, 0, "OUT" }, { 0, 30, "GND" }},
        80, 60,
        { .ac_voltage = {
            .hz_per_volt = 1000,
            .amplitude = 5.0,
            .frequency = 1000.0,
            .ideal = true
        }}
    },

    [COMP_PLL] = {
        "PLL", "PLL", 4,
        {{ -40, -20, "IN" }, { -40, 20, "FB" }, { 40, -20, "OUT" }, { 40, 20, "LOCK" }},
        80, 70,
        { .pll = { .fmin = 100, .fmax = 10e3, .vdd = 5, .fn = 50, .zeta = 0.7 }}
    },

    [COMP_MONOSTABLE] = {
        "Monostable", "MONO", 3,
        {{ -40, 0, "TRG" }, { 40, 0, "Q" }, { 0, 30, "Qn" }},
        80, 60,
        { .timer_555 = {
            .r1 = 10000.0,
            .c = 1e-6,
            .mode = 1,                  // Monostable
            .vcc = 5.0,
            .ideal = true
        }}
    },

    [COMP_OPTOCOUPLER] = {
        "Optocoupler", "OC", 4,
        {{ -40, -20, "A" }, { -40, 20, "K" }, { 40, -20, "C" }, { 40, 20, "E" }},
        80, 60,
        { .bjt = {
            .bf = 100.0,
            .is = 1e-14,
            .ideal = true
        }}
    },

    // === VOLTAGE REGULATORS ===

    [COMP_LM317] = {
        "LM317", "LM317", 3,
        {{ -40, 0, "IN" }, { 40, 0, "OUT" }, { 0, 30, "ADJ" }},
        80, 60,
        { .dc_voltage = {
            .voltage = 1.25,            // Reference voltage
            .r_series = 0.1,
            .ideal = true
        }}
    },

    [COMP_7805] = {
        "7805", "7805", 3,
        {{ -40, 0, "IN" }, { 40, 0, "OUT" }, { 0, 30, "GND" }},
        80, 60,
        { .dc_voltage = {
            .voltage = 5.0,             // Fixed 5V output
            .r_series = 0.1,
            .ideal = true
        }}
    },

    [COMP_TL431] = {
        "TL431", "TL431", 3,
        {{ -40, 0, "K" }, { 40, 0, "A" }, { 0, 30, "REF" }},
        80, 60,
        { .zener = {
            .vz = 2.5,                  // 2.5V reference
            .rz = 0.2,
            .ideal = true
        }}
    },

    // === DISPLAY/OUTPUT ===

    [COMP_LAMP] = {
        "Lamp", "LP", 2,
        {{ -40, 0, "+" }, { 40, 0, "-" }},
        80, 30,
        { .lamp = {
            .power_rating = 5.0,        // 5W lamp
            .voltage_rating = 12.0,
            .r_cold = 10.0,
            .r_hot = 29.0,              // Hot resistance = V²/P
            .brightness = 0.0,
            .ideal = true
        }}
    },

    [COMP_7SEG_DISPLAY] = {
        "7-Seg Display", "7SEG", 9,
        {{ -40, -40, "a" }, { -40, -20, "b" }, { -40, 0, "c" }, { -40, 20, "d" }, { -40, 40, "COM" },
         { 40, -40, "e" }, { 40, -20, "f" }, { 40, 0, "g" }, { 40, 20, "DP" }},
        80, 100,
        { .seven_seg = {
            .vf = 2.0,
            .max_current = 0.02,
            .common_cathode = true,
            .segments = 0,
            .ideal = true
        }}
    },

    [COMP_14SEG_DISPLAY] = {
        "14-Seg Display", "14SEG", 16,
        {{ -60, -70, "a" }, { -60, -50, "b" }, { -60, -30, "c" }, { -60, -10, "d" },
         { -60, 10, "e" }, { -60, 30, "f" }, { -60, 50, "g" }, { -60, 70, "COM" },
         { 60, -70, "h" }, { 60, -50, "j" }, { 60, -30, "k" }, { 60, -10, "l" },
         { 60, 10, "m" }, { 60, 30, "n" }, { 60, 50, "p" }, { 60, 70, "DP" }},
        120, 180,
        { .display14 = { .common_anode = false } }
    },

    /* The inputs are on the rows of a counter's outputs, so the two join with four straight wires. */
    [COMP_HEX_DISPLAY] = {
        "Hex Display", "HEX", 5,
        {{ -40, -60, "A" }, { -40, -20, "B" }, { -40, 20, "C" }, { -40, 60, "D" }, { 40, 60, "DP" }},
        80, 140,
        { .digit_display = { .v_threshold = 2.5 } }
    },
    [COMP_BCD_DISPLAY] = {
        "BCD Display", "BCD", 5,
        {{ -40, -60, "A" }, { -40, -20, "B" }, { -40, 20, "C" }, { -40, 60, "D" }, { 40, 60, "DP" }},
        80, 140,
        { .digit_display = { .v_threshold = 2.5 } }
    },

    [COMP_LED_ARRAY] = {
        "LED Array", "BAR", 9,
        {{ -70, -30, "1" }, { -50, -30, "2" }, { -30, -30, "3" }, { -10, -30, "4" },
         { 10, -30, "5" }, { 30, -30, "6" }, { 50, -30, "7" }, { 70, -30, "8" },
         { 0, 30, "COM" }},
        160, 60,
        { .led_array = {
            .is = 5e-20,  // Saturation current (tuned for Vf=2.0V @ 20mA, RED default)
            .n = 2.0,     // Ideality factor
            .vf = 2.0,
            .max_current = 0.030,  // 30 mA max per segment (standard 5mm LED)
            .currents = {0, 0, 0, 0, 0, 0, 0, 0},
            .failed = {false, false, false, false, false, false, false, false},
            .color = LED_COLOR_RED  // Default to RED (classic bar graph displays often use red/green)
        }}
    },

    [COMP_LED_MATRIX] = {
        "LED Matrix 8x8", "DOT", 16,
        /* 20 apart. At 15 apart they landed on the grid of 10 two to a point, and each two were one node. */
        {{ -80, -70, "R0" }, { -80, -50, "R1" }, { -80, -30, "R2" }, { -80, -10, "R3" },
         { -80, 10, "R4" }, { -80, 30, "R5" }, { -80, 50, "R6" }, { -80, 70, "R7" },
         { 80, -70, "C0" }, { 80, -50, "C1" }, { 80, -30, "C2" }, { 80, -10, "C3" },
         { 80, 10, "C4" }, { 80, 30, "C5" }, { 80, 50, "C6" }, { 80, 70, "C7" }},
        160, 170,
        { .led_matrix = {
            .pixel_state = {0, 0, 0, 0, 0, 0, 0, 0},
            .vf = 2.0,
            .if_max = 0.02,
            .color = 0,
            .common_cathode = true
        }}
    },

    [COMP_DC_MOTOR] = {
        "DC Motor", "M", 2,
        {{ -40, 0, "+" }, { 40, 0, "-" }},
        80, 50,
        { .dc_motor = {
            .r_armature = 1.0,          // Armature resistance (Ohm)
            .l_armature = 1e-3,         // Armature inductance (H)
            .kv = 0.01,                 // Back-EMF constant (V/rad/s)
            .kt = 0.01,                 // Torque constant (Nm/A) - usually equal to kv
            .j_rotor = 1e-5,            // Rotor inertia (kg*m^2)
            .b_friction = 1e-6,         // Viscous friction (Nm*s/rad)
            .omega = 0.0,               // Initial angular velocity
            .current = 0.0,             // Initial current
            .torque_load = 0.0,         // External load torque
            .v_bemf = 0.0,              // Back-EMF (calculated)
            .ideal = false              // Full physics model by default
        }}
    },

    // === WIRELESS ===

    [COMP_ANTENNA_TX] = {
        "Antenna TX", "TX", 2,
        {{ -40, 0, "+" }, { 40, 0, "-" }},
        80, 40,
        { .antenna = {
            .channel = 0,               // Channel 0 by default
            .r_series = 50.0,           // 50 ohm (standard RF impedance)
            .voltage = 0.0,
            .gain = 1.0,
            .ideal = false
        }}
    },

    [COMP_ANTENNA_RX] = {
        "Antenna RX", "RX", 2,
        {{ -40, 0, "+" }, { 40, 0, "-" }},
        80, 40,
        { .antenna = {
            .channel = 0,               // Channel 0 by default
            .r_series = 50.0,           // 50 ohm (standard RF impedance)
            .voltage = 0.0,
            .gain = 1.0,
            .ideal = false
        }}
    },

    // === WIRING ===

    [COMP_BUS] = {
        "Bus", "BUS", 2,
        {{ -40, 0, "A" }, { 40, 0, "B" }},
        80, 30,
        { .bus = {
            .width = 8,                 // 8-bit bus by default
            .name = "DATA",
            .bus_id = 0
        }}
    },

    [COMP_BUS_TAP] = {
        "Bus Tap", "TAP", 2,
        {{ -20, 0, "BUS" }, { 20, 0, "SIG" }},
        40, 30,
        { .bus_tap = {
            .bus_id = 0,
            .tap_index = 0,
            .signal_name = "D0"
        }}
    },

    // === SUB-CIRCUITS ===

    [COMP_PIN] = {
        "Pin Marker", "P", 1,  // One terminal for connection
        {{ 40, 0, "P" }},      // Terminal at right side (40, 0)
        60, 30,
        { .pin = {
            .pin_number = 1,
            .pin_name = ""
        }}
    },

    [COMP_SUBCIRCUIT] = {
        "Sub-Circuit", "IC", 4,  // Default 4 pins, dynamically adjusted
        {{ -40, -20, "1" }, { -40, 20, "2" }, { 40, -20, "3" }, { 40, 20, "4" }},
        80, 60,
        { .subcircuit = {
            .def_id = -1,           // No definition yet
            .name = "U1"
        }}
    },

    // === MEASUREMENT ===

    [COMP_VOLTMETER] = {
        "Voltmeter", "VM", 2,
        {{ -40, 0, "+" }, { 40, 0, "-" }},
        80, 40,
        { .voltmeter = {
            .r_in = 10e6,               // 10 MOhm input resistance
            .reading = 0.0,
            .ideal = true
        }}
    },

    [COMP_AMMETER] = {
        "Ammeter", "AM", 2,
        {{ -40, 0, "+" }, { 40, 0, "-" }},
        80, 40,
        { .ammeter = {
            .r_shunt = 0.01,            // 10 mOhm shunt
            .reading = 0.0,
            .ideal = true
        }}
    },

    [COMP_WATTMETER] = {
        "Wattmeter", "WM", 4,
        {{ -40, -20, "V+" }, { -40, 20, "V-" }, { 40, -20, "I+" }, { 40, 20, "I-" }},
        80, 60,
        { .voltmeter = {
            .r_in = 10e6,
            .reading = 0.0,
            .ideal = true
        }}
    },

    [COMP_TEST_POINT] = {
        "Test Point", "TP", 1,
        {{ 0, 0, "TP" }},
        20, 20,
        { .voltmeter = {
            .r_in = 1e12,
            .reading = 0.0,
            .ideal = true
        }}
    },

    [COMP_LABEL] = {
        "Label", "LBL", 1,
        {{ 0, 0, "N" }},
        40, 20,
        { .text = {
            .text = "Node",
            .font_size = 2,
            .color = 0xFFFFFFFF
        }}
    },
};

static int next_component_id = 1;

static double g_arb[ARB_TABLES][ARB_MAX];
static int g_arb_n[ARB_TABLES];

void arb_table_set(int idx, const double *v, int n) {
    if (idx < 0 || idx >= ARB_TABLES || !v) return;
    if (n > ARB_MAX) n = ARB_MAX;
    for (int i = 0; i < n; i++) g_arb[idx][i] = v[i];
    g_arb_n[idx] = n;
}
/* Tables 0 and 1 hold a built-in outline until a file is loaded, so the X-Y Plotter draws
   something the moment it is placed. The curve is the classic heart parametrisation. */
static void arb_default_tables(void) {
    static int done = 0;
    if (done) return;
    done = 1;
    static double xs[256], ys[256];
    for (int i = 0; i < 256; i++) {
        double t = 2.0 * M_PI * i / 256.0;
        double st = sin(t);
        xs[i] = 16.0 * st * st * st;
        ys[i] = 13.0 * cos(t) - 5.0 * cos(2 * t) - 2.0 * cos(3 * t) - cos(4 * t);
    }
    double xm = 0, ym = 0;
    for (int i = 0; i < 256; i++) { if (fabs(xs[i]) > xm) xm = fabs(xs[i]); if (fabs(ys[i]) > ym) ym = fabs(ys[i]); }
    for (int i = 0; i < 256; i++) { xs[i] /= xm; ys[i] /= ym; }
    arb_table_set(0, xs, 256);
    arb_table_set(1, ys, 256);
}

int arb_table_len(int idx) {
    if (idx < 0 || idx >= ARB_TABLES) return 0;
    if (idx < 2 && g_arb_n[idx] == 0) arb_default_tables();
    return g_arb_n[idx];
}

double arb_table_value(int idx, double phase) {
    /* Bounds first. "idx < 2" is true of every negative number, so this read of g_arb_n[idx]
       used to happen before anything had checked the index - and the index is a field in a saved
       file, which means a corrupted or hand-edited circuit could point it anywhere and take the
       whole app down. Everything below this line was already guarded; this line was not. */
    if (idx < 0 || idx >= ARB_TABLES) return 0.0;
    int n = arb_table_len(idx);
    if (n <= 0) return 0.0;
    if (n == 1) return g_arb[idx][0];
    phase = phase - floor(phase);
    double fp = phase * n;
    int i = (int)fp;
    if (i < 0) i = 0;
    if (i >= n) i = n - 1;
    int j = (i + 1) % n;                       /* wrap: the table is a closed loop */
    double f = fp - i;
    return g_arb[idx][i] * (1.0 - f) + g_arb[idx][j] * f;
}

int arb_load_xy_file(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    static double xs[ARB_MAX], ys[ARB_MAX];
    int n = 0;
    char line[256];
    while (n < ARB_MAX && fgets(line, sizeof line, f)) {
        char *p = line;
        while (*p == ' ' || *p == '\t') p++;
        if (*p == '#' || *p == ';' || *p == '\n' || *p == '\r' || *p == 0) continue;
        double a, b2;
        for (char *q = p; *q; q++) if (*q == ',' || *q == ';') *q = ' ';
        if (sscanf(p, "%lf %lf", &a, &b2) == 2) { xs[n] = a; ys[n] = b2; n++; }
    }
    fclose(f);
    if (n < 2) return 0;
    /* normalise both axes to -1..1 so any input scale plots sensibly */
    double xmin = xs[0], xmax = xs[0], ymin = ys[0], ymax = ys[0];
    for (int i = 1; i < n; i++) {
        if (xs[i] < xmin) xmin = xs[i]; if (xs[i] > xmax) xmax = xs[i];
        if (ys[i] < ymin) ymin = ys[i]; if (ys[i] > ymax) ymax = ys[i];
    }
    double xr = (xmax - xmin) > 1e-12 ? (xmax - xmin) : 1.0;
    double yr = (ymax - ymin) > 1e-12 ? (ymax - ymin) : 1.0;
    for (int i = 0; i < n; i++) {
        xs[i] = 2.0 * (xs[i] - xmin) / xr - 1.0;
        ys[i] = 2.0 * (ys[i] - ymin) / yr - 1.0;
    }
    arb_table_set(0, xs, n);
    arb_table_set(1, ys, n);
    return n;
}

const char *component_search_keywords(ComponentType type) {
    switch (type) {
        case COMP_RESISTOR:        return "resistor res ohm";
        case COMP_LOAD_HP:         return "resistor load high power hp";
        case COMP_CAPACITOR:       return "capacitor cap farad";
        case COMP_CAPACITOR_ELEC:  return "capacitor electrolytic polar cap";
        case COMP_INDUCTOR:        return "inductor coil henry choke";
        case COMP_POTENTIOMETER:   return "potentiometer pot variable resistor trimmer";
        case COMP_DIODE:           return "diode rectifier";
        case COMP_SCHOTTKY:        return "diode schottky";
        case COMP_ZENER:           return "diode zener reference";
        case COMP_LED:             return "led light diode";
        case COMP_NPN_BJT:         return "transistor bjt npn bipolar";
        case COMP_PNP_BJT:         return "transistor bjt pnp bipolar";
        case COMP_NMOS:            return "transistor mosfet fet nmos n-channel 2n7000 2n7002 irf540n";
        case COMP_PMOS:            return "transistor mosfet fet pmos p-channel";
        case COMP_VA:              return "verilog-a veriloga va model module compact device";
        case COMP_MOS_BSIM3:       return "transistor mosfet fet nmos pmos bsim bsim3 body substrate cmos vlsi level 8 49";
        case COMP_OPAMP: case COMP_OPAMP_FLIPPED: return "opamp op-amp amplifier operational";
        case COMP_DC_VOLTAGE:      return "battery dc voltage source supply";
        case COMP_AC_VOLTAGE:      return "ac voltage source sine generator";
        case COMP_ARB_SOURCE:      return "arbitrary waveform table xy plot data";
        case COMP_DC_CURRENT: case COMP_AC_CURRENT: return "current source";
        case COMP_PULSE_CURRENT: return "current source pulsed load step";
        case COMP_EXPR_SOURCE: return "formula expression behavioral arbitrary b source voltage equation f(t)";
        case COMP_EXPR_CURRENT: return "formula expression behavioral arbitrary b source current equation f(t)";
        case COMP_SHIFT8: return "spi 8 spi8 serial shift register 8 bit daisy chain active low chip select";
        case COMP_LOGIC_CELL: return "logic cell digital gate flip-flop latch delay threshold model file u part";
        case COMP_GROUND:          return "ground gnd earth";
        case COMP_TRANSFORMER: case COMP_TRANSFORMER_CT: return "transformer xfmr coil";
        case COMP_TLINE:           return "transmission line power line tline";
        case COMP_SOURCE_3PH:      return "three phase 3ph generator grid";
        case COMP_SPARK_GAP:       return "spark gap arc";
        case COMP_TOROID:          return "toroid tesla top load";
        case COMP_SPST_SWITCH: case COMP_SPDT_SWITCH: case COMP_DPDT_SWITCH: return "switch";
        case COMP_ANALOG_SWITCH:   return "switch analog";
        case COMP_DPDT_DRIVEN: case COMP_SPDT_DRIVEN: return "switch changeover driven mux";
        case COMP_MCU:             return "mcu arduino microcontroller code sketch program gpio";
        case COMP_CRYSTAL:         return "crystal xtal quartz";
        case COMP_FUSE:            return "fuse";
        case COMP_THERMISTOR:      return "thermistor temperature ntc";
        case COMP_NOT_GATE: case COMP_AND_GATE: case COMP_OR_GATE: case COMP_NAND_GATE: case COMP_NOR_GATE: case COMP_XOR_GATE: case COMP_XNOR_GATE: case COMP_BUFFER:
                                   return "logic gate digital";
        case COMP_SCHMITT_INV: case COMP_SCHMITT_BUF:
                                   return "logic gate digital schmitt trigger hysteresis 74hc14";
        case COMP_VOLTMETER: case COMP_AMMETER: case COMP_WATTMETER: return "meter measure";
        case COMP_7SEG_DISPLAY:    return "seven segment led digit number numeric common cathode anode";
        case COMP_14SEG_DISPLAY:   return "fourteen segment starburst alphanumeric letters led common cathode anode";
        case COMP_HEX_DISPLAY:     return "hexadecimal 7 seven segment digit number led 0-f";
        case COMP_BCD_DISPLAY:     return "decimal 7 seven segment digit number led 0-9";
        case COMP_BCD_DECODER:     return "hex 7 seven segment driver 7447 7448 74247 74248 74ls47 74ls48 74ls247 74ls248 4511";
        default:                   return "";
    }
}


/* ======================= Named part models =======================
   Compact fits to the data sheets in docs/DEVICE_MODELS.md. The fitted
   parameters are estimates, not guaranteed manufacturing limits. */

/* The W=L=1 um dimensions below normalize the fitted channel gain.
   They do not describe the active gate area. Use the typical 1 MHz
   off-state capacitances at |Vds|=25 V (sources in docs/DEVICE_MODELS.md). */
static void mos_caps_pf(Component *c, double ciss, double coss, double crss) {
    c->props.mosfet.fixed_gate_caps = true;
    c->props.mosfet.cgs = (ciss - crss) * 1e-12;
    c->props.mosfet.cgd = crss * 1e-12;
    c->props.mosfet.cds = (coss - crss) * 1e-12;
    /* Cycling from a power device must discard its parasitics. */
    c->props.mosfet.cgd0 = c->props.mosfet.vgd = 0;
    c->props.mosfet.cds0 = c->props.mosfet.vds = 0;
    c->props.mosfet.rd = c->props.mosfet.rd_tc = 0;
    c->props.mosfet.body_rs = c->props.mosfet.body_tt = c->props.mosfet.body_is = 0;
    c->props.mosfet.bv = c->props.mosfet.bv_tc = 0;
    memset(c->props.mosfet.poles, 0, sizeof c->props.mosfet.poles);
}

/* Fit each differential capacitance through Fig. 5 at 1 V and
   the tabulated 25 V point. The knee sets the slope around 10 V. */
static void mos_cap_curve(double *floor_f, double *zero_f, double *scale,
                          double one_pf, double knee) {
    double a = knee / (knee + 1), b = knee / (knee + 25);
    double span = (one_pf * 1e-12 - *floor_f) / (a*a - b*b);
    *floor_f -= span * b*b;
    *zero_f = *floor_f + span;
    *scale = knee;
}

static void power_mos(Component *c, double gd1, double gd_knee, double ds1, double ds_knee,
                      double rd, double tc, double rs, double tt) {
    mos_cap_curve(&c->props.mosfet.cgd, &c->props.mosfet.cgd0, &c->props.mosfet.vgd, gd1, gd_knee);
    mos_cap_curve(&c->props.mosfet.cds, &c->props.mosfet.cds0, &c->props.mosfet.vds, ds1, ds_knee);
    c->props.mosfet.rd = rd;
    c->props.mosfet.rd_tc = tc;
    c->props.mosfet.body_rs = rs;
    c->props.mosfet.body_tt = tt;
}

/* A part that is rated for avalanche. The rating is the least it withstands. Vishay AN-1005 takes 1.3 times that for
   what it holds while it takes a coil's current. By then it is warm: 1.2 times at 25 C and the sheet's coefficient
   get there some 90 K up. */
static void power_breakdown(Component *c, double rated, double per_kelvin) {
    c->props.mosfet.bv = 1.2 * rated;
    c->props.mosfet.bv_tc = per_kelvin;
}

/* Approximate the single-pulse ZthJC curves (Fig. 11) with three
   positive Foster terms. A slower illustrative mounting term brings
   the steady-state free-air sum to 62 K/W. Times are in seconds. */
static void power_thermal(Component *c, double r1, double t1, double r2, double t2,
                          double r3, double t3) {
    ThermalPole *p = c->props.mosfet.poles;
    p[0] = (ThermalPole){r1, t1/r1};
    p[1] = (ThermalPole){r2, t2/r2};
    p[2] = (ThermalPole){r3, t3/r3};
    p[3] = (ThermalPole){62-r1-r2-r3, .05};
}

static void part_2n7000(Component *c) {
    mos_caps_pf(c, 20, 11, 4);
    c->props.mosfet.vth = 2.1;        /* V_GS(th) 0.8 - 3.0 V, 2.1 typ */
    c->props.mosfet.kp = 0.105;       /* R_DS(on) 1.2 ohm typ at V_GS = 10 V, I_D = 0.5 A */
    c->props.mosfet.w = 1e-6; c->props.mosfet.l = 1e-6;
    c->props.mosfet.lambda = 0.02;
    /* Body diode fitted to ON Semi NDS7002A/D Rev 11 p.5 Fig 8 (V_GS = 0, 25 C:
       0.64 V at 1 mA, 0.70 V at 10 mA, 0.78 V at 100 mA, 0.90 V at 500 mA, 0.98 V at 1 A). */
    c->props.mosfet.body_is = 1.28e-14;
    c->props.mosfet.body_rs = 0.167;
    c->props.mosfet.ideal = false;
}
static void part_2n7002(Component *c) {
    mos_caps_pf(c, 20, 11, 4);
    c->props.mosfet.vth = 1.6;        /* V_GS(th) 1.0 - 2.5 V */
    c->props.mosfet.kp = 0.060;       /* R_DS(on) 2 ohm typ at V_GS = 10 V */
    c->props.mosfet.w = 1e-6; c->props.mosfet.l = 1e-6;
    c->props.mosfet.lambda = 0.02;
    /* Body diode fitted to ON Semi NDS7002A/D Rev 11 p.5 Fig 8 (0.64..0.98 V over 1 mA..1 A,
       0.78 V typ at 115 mA in Diodes Inc DS11303 p.2, <= 1.5 V max). */
    c->props.mosfet.body_is = 1.28e-14;
    c->props.mosfet.body_rs = 0.167;
    c->props.mosfet.ideal = false;
}
/* Fit K and threshold near the transfer curve knee, then use drain
   resistance to bound on-current at high gate drive (Figs. 1, 3, 4).
   The IRLZ44N sheet specifies Rds(on) at 4, 5 and 10 V. */
static void part_irlz44n(Component *c) {
    mos_caps_pf(c, 1700, 400, 150);
    power_mos(c, 730, 5.6, 870, 8.2, .014, .0058, .005, 65.5e-9);
    power_breakdown(c, 55, 0.07);
    power_thermal(c, .034, 11.6e-6, .284, .693e-3, 1.082, 9.62e-3);
    c->props.mosfet.vth = 1.99;
    c->props.mosfet.kp = 34;
    c->props.mosfet.w = 1e-6; c->props.mosfet.l = 1e-6;
    c->props.mosfet.lambda = 0.005;
    c->props.mosfet.ideal = false;
}

static void part_irf540n(Component *c) {
    mos_caps_pf(c, 1960, 250, 40);
    power_mos(c, 780, 4.9, 970, 10.7, .033, .0078, .004, 111.3e-9);
    power_breakdown(c, 100, 0.12);
    power_thermal(c, .024, 11.5e-6, .210, .348e-3, .916, 4.39e-3);
    c->props.mosfet.vth = 3.3;
    c->props.mosfet.kp = 14;
    c->props.mosfet.w = 1e-6; c->props.mosfet.l = 1e-6;
    c->props.mosfet.lambda = 0.005;
    c->props.mosfet.ideal = false;
}
static void part_bs250(Component *c) {
    mos_caps_pf(c, 15, 10, 3);
    c->props.mosfet.vth = -3.0;       /* P-channel, V_GS(th) -1 to -3.5 V */
    c->props.mosfet.kp = 0.0143;      /* R_DS(on) 10 ohm typ at V_GS = -10 V (14 ohm max) */
    c->props.mosfet.w = 1e-6; c->props.mosfet.l = 1e-6;
    c->props.mosfet.lambda = 0.02;
    /* Body diode fitted to Vishay Siliconix Doc 70209 Rev H p.2 (-1.1 V typ at I_S = -0.5 A,
       p.4 curve 0.65 V at 1 mA) and General Semiconductor BS250 p.2 (0.85 V typ at 0.12 A). */
    c->props.mosfet.body_is = 7.08e-15;
    c->props.mosfet.body_rs = 0.561;
    c->props.mosfet.ideal = false;
}
static void part_irf9540n(Component *c) {
    mos_caps_pf(c, 1300, 400, 240);
    power_mos(c, 1550, 8.1, 650, 9.9, .060, .006, .007, 171.6e-9);
    power_breakdown(c, 100, 0.11);
    power_thermal(c, .030, 14.3e-6, .223, .566e-3, .847, 11.38e-3);
    c->props.mosfet.vth = -3.5;
    c->props.mosfet.kp = 3;
    c->props.mosfet.w = 1e-6; c->props.mosfet.l = 1e-6;
    c->props.mosfet.lambda = 0.01;
    c->props.mosfet.ideal = false;
}
static void part_2n3904(Component *c) {
    c->props.bjt.power_rating = .625;
    /* DC terms fitted to the typical 25 C curves of the ON Semi data sheet: h_FE, V_BE(on),
       V_BE(sat) and V_CE(sat) from 0.1 to 100 mA. XTB and XTI come from h_FE and V_BE(on)
       at -40 and 125 C. ISC also lands on the sheet's cut-off current, which was not fitted. */
    c->props.bjt.rb = 9.2; c->props.bjt.rc = .92;
    c->props.bjt.bf = 219;            /* h_FE 100 - 300 at I_C = 10 mA */
    c->props.bjt.is = 4.67e-15;       /* V_BE(on) 0.73 V at 10 mA */
    c->props.bjt.br = 4.8;
    c->props.bjt.ikf = .22;           /* h_FE falls to 160 at 100 mA */
    c->props.bjt.ise = 1.9e-14; c->props.bjt.isc = 2.6e-10;
    c->props.bjt.xtb = 1.7; c->props.bjt.xti = 5;
    c->props.bjt.vaf = 74;
    c->props.bjt.nf = 1.0;
    /* Charge storage. f_T = 300 MHz min at I_C = 10 mA on the data sheet; TF 301 ps from the
       ON Semi SPICE model with these depletion terms puts the model there. CJC and MJC follow
       the C_obo curve. TR is set by storage time, 160 ns typical at 10 mA in the sheet's own
       test circuit, and goes with this BR: the stored charge is TR times a current BR scales. */
    c->props.bjt.tf = 301.2e-12; c->props.bjt.tr = 67e-9;
    c->props.bjt.cje = 4.493e-12; c->props.bjt.cjc = 3.61e-12;
    c->props.bjt.vje = 0.75; c->props.bjt.vjc = 0.75;
    c->props.bjt.mjc = .283;
    /* Breakdown ratings are the lowest voltages allowed by ON Semi 2N3904/D Rev 3 p.2 (minimums,
       not typicals): V_(BR)CBO = 60 V at 10 uA (I_E = 0), V_(BR)CEO = 40 V at 1 mA (I_B = 0),
       V_(BR)EBO = 6.0 V at 10 uA (I_C = 0). av_n fixes (M - 1) * beta(1 mA) = 1 at 40 V. */
    c->props.bjt.bv_ebo = 6.0;
    c->props.bjt.bv_cbo = 60.0; c->props.bjt.ib_cbo = 10e-6;
    c->props.bjt.av_n = 13.7724;
    c->props.bjt.ideal = false;
}
static void part_bc547b(Component *c) {
    c->props.bjt.power_rating = .5;
    c->props.bjt.rb = 0;
    c->props.bjt.bf = 290;            /* B grade: h_FE 200 - 450 at I_C = 2 mA */
    c->props.bjt.is = 7.0e-15;
    c->props.bjt.vaf = 63;
    c->props.bjt.nf = 1.0;
    /* NXP SPICE model. C_jc 4 pF is the one that matters in a common-emitter stage: the Miller
       effect multiplies it by the stage gain and that is what sets the input pole. */
    c->props.bjt.tf = 560e-12; c->props.bjt.tr = 120e-9;
    c->props.bjt.cje = 13e-12; c->props.bjt.cjc = 4e-12;
    c->props.bjt.vje = 0.6; c->props.bjt.vjc = 0.55;
    /* Breakdown minimums from ON Semi BC546/D Rev 8 p.2 (not typicals): V_(BR)CBO = 50 V at
       100 uA (I_E = 0), V_(BR)CEO = 45 V at 1 mA (I_B = 0), V_(BR)EBO = 6.0 V at 10 uA. */
    c->props.bjt.bv_ebo = 6.0;
    c->props.bjt.bv_cbo = 50.0; c->props.bjt.ib_cbo = 100e-6;
    c->props.bjt.av_n = 51.7837;
    c->props.bjt.ideal = false;
}
static void part_2n3906(Component *c) {
    c->props.bjt.power_rating = .625;
    /* Fitted like the 2N3904, to the Fairchild data sheet. h_FE peaks near 10 mA, so a stage
       biased at 100 uA has a fifth less gain, and it has fallen to 90 at 100 mA. */
    c->props.bjt.rb = 11; c->props.bjt.rc = 1.1;
    c->props.bjt.bf = 150;            /* h_FE 100 - 300 at I_C = 10 mA */
    c->props.bjt.is = 5.02e-15;
    c->props.bjt.br = 6.5;
    c->props.bjt.ikf = .16;
    c->props.bjt.ise = 2.1e-12; c->props.bjt.isc = 2.2e-10;
    c->props.bjt.xtb = 1.6; c->props.bjt.xti = 5.7;
    c->props.bjt.vaf = 100;
    c->props.bjt.nf = 1.0;
    /* ON Semi SPICE model. A PNP of this family is slower than its NPN complement and carries
       more junction capacitance, which is why a PNP output stage rolls off first. */
    c->props.bjt.tf = 179.3e-12; c->props.bjt.tr = 33.42e-9;
    c->props.bjt.cje = 8.063e-12; c->props.bjt.cjc = 9.3e-12;
    c->props.bjt.vje = 0.75; c->props.bjt.vjc = 0.75;
    c->props.bjt.mjc = .538;
    /* Breakdown minimums from ON Semi 2N3906/D Rev 4 p.2 (not typicals): V_(BR)CBO = -40 V at
       -10 uA (I_E = 0), V_(BR)CEO = -40 V at -1 mA (I_B = 0), V_(BR)EBO = -5.0 V at -10 uA. */
    c->props.bjt.bv_ebo = 5.0;
    c->props.bjt.bv_cbo = 40.0; c->props.bjt.ib_cbo = 10e-6;
    c->props.bjt.av_n = 312.0;
    c->props.bjt.ideal = false;
}
static void part_1n4148(Component *c) {
    c->props.diode.is = 2.52e-9;      /* the standard 1N4148 SPICE model */
    c->props.diode.n = 1.752;
    c->props.diode.cjo = 4e-12;
    c->props.diode.vj = 1;
    c->props.diode.grading = .4;
    c->props.diode.tt = 20e-9;
    c->props.diode.bv = 100.0;        /* V_R 100 V */
    c->props.diode.ideal = false;     /* Shockley: the soft knee is the whole point of this part */
}
static void part_1n4001(Component *c) {
    c->props.diode.is = 1.4e-9;       /* fitted to V_F = 1.0 V typ at 1 A (1.1 V max) */
    c->props.diode.n = 1.9;
    c->props.diode.cjo = 28.3e-12;    /* C_J = 15 pF typ at V_R = 4 V */
    c->props.diode.vj = 0.7;
    c->props.diode.grading = 0.333;
    c->props.diode.tt = 4.93e-6;      /* t_rr = 2 us from 0.5 A to -1 A: TT ln(1 + 0.5/1) */
    c->props.diode.bv = 50.0;
    c->props.diode.ideal = false;
}
static void part_1n4733a(Component *c) {
    c->props.zener.vz = 5.1;          /* 5.1 V, 1 W, I_ZT = 49 mA */
    c->props.zener.rz = 7.0;          /* Z_ZT 7 ohm */
    c->props.zener.iz_test = 49e-3;
    c->props.zener.ideal = false;
}
static void part_x5r_10u(Component *c) {
    memset(c->props.capacitor.loss_r, 0, sizeof c->props.capacitor.loss_r);
    memset(c->props.capacitor.loss_hz, 0, sizeof c->props.capacitor.loss_hz);
    c->props.capacitor.capacitance = 10e-6;   /* 10 uF 6.3 V X5R, 0805 */
    c->props.capacitor.esr = 5e-3;            /* 5 mohm at 100 kHz */
    c->props.capacitor.esl = 0.5e-9;
    c->props.capacitor.leakage = 1e8;
    c->props.capacitor.v_half = 2.0;          /* down to half its value near 2 V of bias */
    c->props.capacitor.smooth_bias = false;
    c->props.capacitor.ideal = false;
}
/* Representative room-temperature series losses, from audio to ~1 MHz. */
static void part_x5r_soft(Component *c) {
    part_x5r_10u(c);
    c->props.capacitor.capacitance = 8.2e-6;
    c->props.capacitor.esr = 2.6e-3;
    c->props.capacitor.loss_r[0] = .282; c->props.capacitor.loss_hz[0] = 960;
    c->props.capacitor.loss_r[1] = .040; c->props.capacitor.loss_hz[1] = 4300;
    c->props.capacitor.loss_r[2] = .009; c->props.capacitor.loss_hz[2] = 43000;
    c->props.capacitor.esl = 0.7e-9;
    c->props.capacitor.v_half = 5.8;
    c->props.capacitor.smooth_bias = true;
}
static void part_power_10u(Component *c) {
    c->props.inductor.inductance = 10e-6;
    c->props.inductor.dcr = 0.43;
    c->props.inductor.r_parallel = 900;  /* effective near 100 kHz */
    c->props.inductor.i_coerc = 0;
    c->props.inductor.i_sat = 1.5;
    c->props.inductor.sat_floor = 0.1;
    c->props.inductor.ideal = false;
}
static void part_xal1080_103(Component *c) {
    /* Coilcraft XAL1080-103MED, typical DCR at 25 C. Shape chosen
       from the 20% and 30% incremental inductance drop currents. */
    c->props.inductor.inductance = 10e-6;
    c->props.inductor.dcr = 10.7e-3;
    c->props.inductor.r_parallel = 0;
    c->props.inductor.i_coerc = 0;
    c->props.inductor.i_sat = 13.4;
    c->props.inductor.sat_floor = 0.4;
    c->props.inductor.ideal = false;
}
/* Three flyback transformers of Coilcraft, from the tables of documents 1274, 1802 and 1570. The resistances and the leakage
   are the largest that the sheets allow. What the core loses is not in them. The core mu is chosen: 50 follows the printed
   curves of the ZD2024 and the ZC1649, and the TA7608, which has none, gets 10. */
static void flyback(Component *c, double l, double turns, double leak, double rp, double rs, double sat, double mu) {
    c->props.transformer.ideal = false;
    c->props.transformer.l_primary = l;
    c->props.transformer.turns_ratio = turns;
    c->props.transformer.l_leak = leak;
    c->props.transformer.r_primary = rp;
    c->props.transformer.r_secondary = rs;
    c->props.transformer.r_core = 0;
    c->props.transformer.i_sat = sat;
    c->props.transformer.core_mu = mu;
}
static void part_ta7608(Component *c) { flyback(c, 2e-6, 4, .06e-6, .033, .105, 4.25, 10); }
static void part_zd2024(Component *c) { flyback(c, 40e-6, 2.5, .32e-6, .135, 1.95, 3.8, 50); }     /* with one of its four secondaries */
static void part_zc1649(Component *c) { flyback(c, 31.4e-6, .875, .6e-6, .13, .18, 2.3, 50); }
static void part_loop_100u(Component *c) {
    /* Illustrative winding for studying remanence and minor loops. */
    c->props.inductor.inductance = 100e-6;
    c->props.inductor.dcr = .1;
    c->props.inductor.r_parallel = 0;
    c->props.inductor.i_sat = 1;
    c->props.inductor.sat_floor = .1;
    c->props.inductor.i_coerc = .2;
    c->props.inductor.ideal = false;
}
static void part_c0g_10n(Component *c) {
    memset(c->props.capacitor.loss_r, 0, sizeof c->props.capacitor.loss_r);
    memset(c->props.capacitor.loss_hz, 0, sizeof c->props.capacitor.loss_hz);
    c->props.capacitor.capacitance = 10e-9;   /* 10 nF C0G/NP0: class I, no bias loss */
    c->props.capacitor.esr = 10e-3;
    c->props.capacitor.esl = 0.4e-9;
    c->props.capacitor.leakage = 1e10;
    c->props.capacitor.v_half = 0.0;
    c->props.capacitor.smooth_bias = false;
    c->props.capacitor.ideal = false;
}
static void part_alum_100u(Component *c) {
    c->props.capacitor_elec.capacitance = 100e-6;  /* 100 uF 25 V aluminium electrolytic */
    c->props.capacitor_elec.esr = 0.5;             /* the figure that decides a supply's ripple */
    c->props.capacitor_elec.leakage = 1e5;
    c->props.capacitor_elec.ideal = false;
}
/* Reset every part-specific field when cycling through presets.
   Rails are internal to these three-terminal macromodels. */
static void part_lm358(Component *c) {
    c->props = (ComponentProps){ .opamp = {
        .vmin = 0, .vmax = 5, .gain = 1e5, .gbw = 700e3, .slew_rate = .3,
        .voffset = .003, .i_bias = -20e-9, .cmrr = 80, .r_in = 1e12,
        .head_hi = 1.36, .head_lo = .005, .r_out = 75, .trapezoidal = true,
        .i_source = .030, .i_sink = .020, .weak_sink = 30e-6,
        .recovery = 2e-6, .recovery_cm = true   /* TI SLOA277B section 6.3 */
    }};
}

/* Intercept and slope of Vout vs load current through the two
   specified output swings at 2k and 10k into the rail midpoint. */
static void fit_swing(Component *c, double v2k, double v10k) {
    double r = (v10k - v2k) / (v2k / 2000 - v10k / 10000);
    double head = 15 - v10k * (1 + r / 10000);
    c->props.opamp.r_out = r;
    c->props.opamp.head_hi = c->props.opamp.head_lo = head;
}
/* Translate the output junctions' nominal parameter temperature to our
   27 C reference, holding operating temperature fixed. Silicon Is scales
   as T^3 exp(-Eg/kT). The forward drop shifts by -Vt ln(Is'/Is), so
   crossover current and rail headroom must be adjusted together. */
void component_lm741_set_nominal(Component *c, double nominal_c) {
    const double ref = 300.15, temp = nominal_c + 273.15;
    double log_ratio = 3 * log(ref / temp) + (1.11 / 8.617333262e-5) * (1 / temp - 1 / ref);
    c->props.opamp.crossover_i = 142.8e-6 * exp(log_ratio);
    c->props.opamp.head_hi = c->props.opamp.head_lo = .9693 + .0257 * log_ratio;
}
static void part_lm741(Component *c) {
    c->props = (ComponentProps){ .opamp = {
        .vmin = -15, .vmax = 15, .gain = 2e5, .gbw = 1e6, .slew_rate = .5,
        .voffset = .001, .i_bias = 80e-9, .cmrr = 95, .r_in = 2e6,
        /* Let the output curve set the short-to-ground current. Keep a
           hard ceiling for externally driven pins beyond that range. */
        .i_source = .0255, .i_sink = .0255, .trapezoidal = true,
        .r_out = 25,
        .recovery = 36e-9, .recovery_knee = .04, .recovery_slew = .325193
    }};
    component_lm741_set_nominal(c, 27);
}
/* Preserve the two typical datasheet swing points for exercises that
   use them as exact limits. This is a separate fit of the same part. */
static void part_lm741_ds(Component *c) {
    part_lm741(c);
    c->props.opamp.i_source = c->props.opamp.i_sink = .025;
    c->props.opamp.crossover_i = 0;
    c->props.opamp.recovery = 37e-9;
    c->props.opamp.recovery_slew = .3255;
    fit_swing(c, 13, 14);
    /* The slope between the two DC swing points includes headroom
       lost at the rail. Only the incremental output resistance couples
       a fast feedback-current step into the recovering pin. */
    c->props.opamp.swing_r = c->props.opamp.r_out - 42;
    c->props.opamp.r_out = 42;
}
static void part_tl072(Component *c) {
    c->props = (ComponentProps){ .opamp = {
        .vmin = -15, .vmax = 15, .gain = 2e5, .gbw = 4e6, .slew_rate = 16,
        .voffset = .003, .i_bias = 20e-12, .cmrr = 86, .r_in = 1e12,
        .i_source = .040, .i_sink = .040, .trapezoidal = true,
        /* ST DocID2298 Rev 8 p.5 Table 3 & p.6 Note (1): 20 pA typ at 25 C, doubles every 10 C
           (1.28 nA at 85 C, 20.48 nA at 125 C; matches p.7 Fig 8 and 20 nA max at T_max).
           p.6 Table 3: phase margin 45 deg typ with R_L = 2 k, C_L = 100 pF. The load on the
           output resistance takes part of it, a second pole at 8.98 MHz the rest. */
        .i_bias_85 = 1.28e-9, .i_bias_125 = 20.48e-9, .f_p2 = 8.98e6,
        .recovery = 300e-9,  /* TI SLOS080W, TL07x switching characteristics */
        .recovery_deep = 1.08e-6, .recovery_span = .75
    }};
    fit_swing(c, 12, 13.5);
}
/* OPA197 at +/-18 V, TI SBOS737C sections 6.7 and 7.3.8.
   The output resistance approximates the 2k and 10k swing limits. */
static void part_opa197(Component *c) {
    c->props = (ComponentProps){ .opamp = {
        .vmin = -18, .vmax = 18, .gain = 5e6, .gbw = 10e6, .slew_rate = 20,
        .voffset = 25e-6, .i_bias = 5e-12, .cmrr = 140, .r_in = 100e6,
        .c_diff = 1.6e-12, .c_cm = 6.4e-12, .rail_to_rail = true,
        .head_hi = .005, .head_lo = .005, .r_out = 49, .trapezoidal = true,
        .i_source = .065, .i_sink = .065,
        /* TI SBOS737C p.7 Table 6.7 (5 pA typ at 25 C) & p.14 Fig 13 (V_S = +/-18 V, V_CM = 0:
           ~300 pA at 85 C, ~1.9 nA mean of I_B+ and I_B- at 125 C).
           p.13 Fig 10 (C_LOAD = 15 pF, R_LOAD = 10 k): phase margin 70 deg -> f_p2 = 30.06 MHz. */
        .i_bias_85 = 300e-12, .i_bias_125 = 1.9e-9, .f_p2 = 30.06e6,
        .recovery = 200e-9,
        .recovery_knee = .05, .recovery_deep = 280e-9, .recovery_span = .4
    }};
}
static void part_mcp6001(Component *c) {
    c->props = (ComponentProps){ .opamp = {
        .vmin = 0, .vmax = 5.5, .gain = 398107.17, .gbw = 1e6, .slew_rate = .6,
        .voffset = .0045, .i_bias = 1e-12, .cmrr = 76, .r_in = 1e13,
        .c_diff = 3e-12, .c_cm = 6e-12, .r_out = 75, .rail_to_rail = true,
        .i_source = .023, .i_sink = .023, .trapezoidal = true,
        .i_short_1v8 = .006, .i_bias_85 = 19e-12, .i_bias_125 = 1.1e-9,
        .recovery = 27.3e-6, .recovery_knee = .025, .recovery_supply = true
    }};
}
/* The regulator symbols reuse the source / zener property structs, so the datasheet figure
   goes into the field the stamp actually reads. */
static void part_lm317(Component *c) {
    c->props.dc_voltage.voltage = 1.25;   /* V_REF 1.25 V (1.20 - 1.30 over line and load) */
    c->props.dc_voltage.r_series = 0.1;
}
static void part_lm7805(Component *c) {
    c->props.dc_voltage.voltage = 5.0;    /* V_O 4.8 - 5.2 V */
    c->props.dc_voltage.r_series = 0.1;
}
static void part_tl431(Component *c) {
    c->props.zener.vz = 2.495;            /* V_ref 2.495 V, +/- 1 % (A grade) */
    c->props.zener.rz = 0.2;
}


/* ---- battery packs ----------------------------------------------------------------------- */

/* The arrangements people actually build with. Each sets only what it is - chemistry, how many
   cells which way, the cell's size and how hard it can be pushed - and
   component_battery_refresh works out the voltage, the capacity, the cutoff and the internal
   resistance from those. That is the point of the presets: 2S and 3S of the same cell are the
   same part wired differently, and the panel shows the arithmetic. */
static void batt_set(Component *c, int chem, int S, int P, double mah, double crate) {
    c->props.battery.chemistry = chem;
    c->props.battery.cells_series = S;
    c->props.battery.cells_parallel = P;
    c->props.battery.cell_capacity_mah = mah;
    c->props.battery.c_rating = crate;
    c->props.battery.initial_depth = 0.0;
    c->props.battery.charge_state = 1.0;
    c->props.battery.discharged = false;
    c->props.battery.ideal = false;
    c->props.battery.sag_chem = 0;
    component_battery_refresh(c);
    c->props.battery.charge_coulombs = c->props.battery.capacity_mah * 3.6;
}

static void part_aa_alkaline(Component *c)  { batt_set(c, BATT_ALKALINE, 1, 1, 2500, 0.2); }
static void part_aa_nimh(Component *c)      { batt_set(c, BATT_NIMH,     1, 1, 2000, 1.0); }
static void part_18650(Component *c)        { batt_set(c, BATT_LIION,    1, 1, 3400, 2.0); }
static void part_lipo_1s(Component *c)      { batt_set(c, BATT_LIPO,     1, 1, 1000, 25.0); }
/* 7.4 V - two LiPo cells, the one everybody means by "7.4 V" */
static void part_lipo_2s(Component *c)      { batt_set(c, BATT_LIPO,     2, 1, 2200, 25.0); }
/* 11.1 V, the standard hobby three-cell */
static void part_lipo_3s(Component *c)      { batt_set(c, BATT_LIPO,     3, 1, 2200, 25.0); }
/* the same three cells built for current instead: 100C, and a tenth of the resistance */
static void part_lipo_3s_hd(Component *c)   { batt_set(c, BATT_LIPO,     3, 1, 2200, 100.0); }
static void part_lipo_4s(Component *c)      { batt_set(c, BATT_LIPO,     4, 1, 5000, 30.0); }
/* 11.1 V of 18650s three deep and three wide: 10.2 Ah, and a laptop pack */
static void part_liion_3s3p(Component *c)   { batt_set(c, BATT_LIION,    3, 3, 3400, 2.0); }
/* 12.8 V, and it drops into a lead-acid hole */
static void part_lifepo4_4s(Component *c)   { batt_set(c, BATT_LIFEPO4,  4, 1, 3000, 3.0); }
static void part_lifepo4_1s(Component *c)   { batt_set(c, BATT_LIFEPO4,  1, 1, 3000, 3.0); }
/* the 12 V 7 Ah brick in every alarm panel and UPS: six cells of 2 V */
static void part_sla_12v(Component *c)      { batt_set(c, BATT_LEAD_ACID, 6, 1, 7000, 5.0); }
/* and a car battery: the same six cells, sixty amp-hours, and it starts an engine */
static void part_car_12v(Component *c)      { batt_set(c, BATT_LEAD_ACID, 6, 1, 60000, 10.0); }
static void part_nimh_9v(Component *c)      { batt_set(c, BATT_NIMH,      7, 1, 200, 1.0); }


static const PartModel g_parts[] = {
    { "2N7000",  COMP_NMOS,    "logic-level NMOS, V_th 2.1 V, R_DS(on) 1.2 ohm at V_GS 10 V", part_2n7000 },
    { "2N7002",  COMP_NMOS,    "SOT-23 NMOS, V_th 1.6 V, R_DS(on) 2 ohm at V_GS 10 V",        part_2n7002 },
    { "IRF540N", COMP_NMOS,    "power NMOS, R_DS(on) <= 44 mohm at 10 V, 16 A",              part_irf540n },
    { "IRLZ44N", COMP_NMOS,    "logic-level NMOS, R_DS(on) <= 25 mohm at 5 V, 25 A",        part_irlz44n },
    { "BS250",   COMP_PMOS,    "P-channel, V_th -3 V, R_DS(on) 14 ohm at V_GS -10 V",         part_bs250 },
    { "IRF9540N",COMP_PMOS,    "power PMOS, R_DS(on) <= 117 mohm at -10 V, -11 A",           part_irf9540n },
    { "AA Alkaline",  COMP_BATTERY, "1.5 V primary, 2500 mAh: sloping curve, 200 mohm",           part_aa_alkaline },
    { "AA NiMH",      COMP_BATTERY, "1.2 V rechargeable, 2000 mAh, flat middle",                   part_aa_nimh },
    { "9V NiMH",      COMP_BATTERY, "7S of 200 mAh: 8.4 V nominal, and it sags",                   part_nimh_9v },
    { "18650",        COMP_BATTERY, "Li-ion 3.7 V 3400 mAh 2C: ~80 mohm, 4.2 V full",              part_18650 },
    { "LiPo 1S",      COMP_BATTERY, "3.7 V 1000 mAh 25C pouch",                                    part_lipo_1s },
    { "LiPo 2S 7.4V", COMP_BATTERY, "two cells: 7.4 V nominal, 2200 mAh, 25C = 55 A",              part_lipo_2s },
    { "LiPo 3S 11.1V", COMP_BATTERY, "three cells: 11.1 V, 2200 mAh, 25C",                         part_lipo_3s },
    { "LiPo 3S 100C", COMP_BATTERY, "the same 3S built for current: 220 A, a tenth the resistance", part_lipo_3s_hd },
    { "LiPo 4S 14.8V", COMP_BATTERY, "four cells: 14.8 V, 5000 mAh, 30C",                          part_lipo_4s },
    { "Li-ion 3S3P",  COMP_BATTERY, "11.1 V, 10.2 Ah: three deep and three wide, a laptop pack",   part_liion_3s3p },
    { "LiFePO4 1S",   COMP_BATTERY, "3.2 V 3000 mAh: flat to 80 % and then a cliff",               part_lifepo4_1s },
    { "LiFePO4 4S",   COMP_BATTERY, "12.8 V: drops into a lead-acid hole and outlives it",         part_lifepo4_4s },
    { "SLA 12V 7Ah",  COMP_BATTERY, "six 2 V cells: the brick in every alarm panel",               part_sla_12v },
    { "Car 12V 60Ah", COMP_BATTERY, "the same six cells at 60 Ah, 10C: 600 A of cranking",         part_car_12v },
    { "2N3904",  COMP_NPN_BJT, "general-purpose NPN, h_FE 200 at 10 mA, V_AF 74 V",           part_2n3904 },
    { "BC547B",  COMP_NPN_BJT, "small-signal NPN, h_FE 290 (B grade), V_AF 63 V",             part_bc547b },
    { "2N3906",  COMP_PNP_BJT, "general-purpose PNP, h_FE 180 at 10 mA",                      part_2n3906 },
    { "1N4148",  COMP_DIODE,   "small-signal silicon, V_F 0.72 V at 5 mA, V_R 100 V",         part_1n4148 },
    { "1N4001",  COMP_DIODE,   "1 A rectifier, V_F 1.1 V at 1 A, V_R 50 V",                   part_1n4001 },
    { "1N4733A", COMP_ZENER,   "5.1 V 1 W zener, Z_ZT 7 ohm at 49 mA",                        part_1n4733a },
    { "X5R 10uF", COMP_CAPACITOR, "10 uF 6.3 V X5R: 5 mohm ESR, and half its value at 2 V bias", part_x5r_10u },
    { "C0G 10nF", COMP_CAPACITOR, "10 nF C0G/NP0: class I, no capacitance lost to DC bias",      part_c0g_10n },
    { "X5R soft", COMP_CAPACITOR, "10 uF nominal, 8.2 uF effective at zero bias, half at 5.8 V", part_x5r_soft },
    { "Power 10uH", COMP_INDUCTOR, "10 uH, 430 mohm winding, 30% inductance loss at 1.5 A",       part_power_10u },
    { "XAL1080-103", COMP_INDUCTOR, "10 uH, 10.7 mohm winding, 30% inductance loss at 13.4 A", part_xal1080_103 },
    { "Loop 100uH", COMP_INDUCTOR, "Illustrative hysteretic core, 100 uH, 0.2 A play width", part_loop_100u },
    { "TA7608-AL", COMP_TRANSFORMER, "2 uH flyback, 1:4, 30% inductance loss at 4.25 A",          part_ta7608 },
    { "ZD2024-AE", COMP_TRANSFORMER, "40 uH flyback, 1:2.5, 30% inductance loss at 3.8 A",        part_zd2024 },
    { "ZC1649-AE", COMP_TRANSFORMER, "31.4 uH flyback, 1:0.875, 30% inductance loss at 2.3 A",    part_zc1649 },
    { "Alu 100uF", COMP_CAPACITOR_ELEC, "100 uF 25 V aluminium, ESR 0.5 ohm",                    part_alum_100u },
    { "LM358",   COMP_OPAMP,   "0 to 5 V, 700 kHz, 0.3 V/us, V_os 3 mV, I_B -20 nA",         part_lm358 },
    { "LM741",   COMP_OPAMP,   "class AB output, 1 MHz, 0.5 V/us, V_os 1 mV, I_B 80 nA",    part_lm741 },
    { "TL072",   COMP_OPAMP,   "JFET input, +/-15 V, 4 MHz, 16 V/us, I_B 20 pA",              part_tl072 },
    { "MCP6001", COMP_OPAMP,   "rail-to-rail CMOS, 0 to 5.5 V, 1 MHz, 0.6 V/us",             part_mcp6001 },
    { "OPA197",  COMP_OPAMP,   "rail-to-rail, +/-18 V, 10 MHz, 20 V/us, 200 ns recovery",    part_opa197 },
    { "LM317",   COMP_LM317,   "adjustable regulator, V_ref 1.25 V",                          part_lm317 },
    { "LM7805",  COMP_7805,    "fixed 5 V regulator, 4.8 - 5.2 V",                            part_lm7805 },
    { "TL431",   COMP_TL431,   "programmable shunt reference, V_ref 2.495 V",                 part_tl431 },
    { "LM741_DS",COMP_OPAMP,   "LM741 datasheet swing fit, +/-13 V at 2k, +/-14 V at 10k",  part_lm741_ds },
};

int component_part_count(void) { return (int)(sizeof g_parts / sizeof g_parts[0]); }

const PartModel *component_part_at(int i) {
    if (i < 0 || i >= component_part_count()) return NULL;
    return &g_parts[i];
}

int component_parts_for(ComponentType type, int *idx, int n) {
    int found = 0;
    for (int i = 0; i < component_part_count(); i++) {
        if (g_parts[i].type != type) continue;
        if (idx && found < n) idx[found] = i;
        found++;
    }
    return found;
}


/* ---- battery chemistry ------------------------------------------------------------------ */

/* What a cell is made of, in the four numbers a circuit can see, plus the shape of the curve
   between them. The curve is where the chemistries actually differ: every one of these sits at
   a plausible nominal voltage, but a LiFePO4 holds 3.2 V across four fifths of its range and
   then falls off a cliff, while an alkaline slopes from the moment you connect it. A circuit
   designed against a flat curve and run on a sloping one is the lesson.

   v_cell[] is open-circuit volts at state of charge 0, 0.2, 0.4, 0.6, 0.8, 1.0. Figures are the
   usual datasheet ones for a cell at room temperature and a modest load.

   r_k sets internal resistance: R_cell = r_k / (C_rating * capacity_Ah). A cell's DC resistance
   is what limits how hard it can be pushed, so deriving it from the C rating rather than typing
   it in separately keeps the two consistent - a 25C LiPo comes out near 10 mohm and a 2C 18650
   near 80, which are the right numbers. */
typedef struct {
    const char *name;
    double v_cell[6];       /* OCV at SoC 0, .2, .4, .6, .8, 1 */
    /* The number the chemistry is SOLD by, which is a convention rather than a point on the
       curve: a LiPo cell is "3.7 V" and two of them are "7.4 V", though the curve at half
       charge is nearer 3.78. Deriving the label from the curve would print 7.55 V on a pack
       every catalogue calls 7.4, so the label is stated and the curve is measured. */
    double v_nominal;
    double v_charge;        /* per cell, the voltage a charger takes it to (0 = not rechargeable) */
    double v_float;         /* per cell, where a charger holds it afterwards (0 = no float stage) */
    double c_default;       /* a typical continuous discharge rating for the chemistry */
    double r_k;             /* R_cell = r_k / (C * Ah) */
    double mah_default;     /* a typical single cell */
} BatteryChem;

static const BatteryChem g_batt_chem[BATT_CHEMISTRY_COUNT] = {
    [BATT_ALKALINE]  = { "Alkaline",
                         { 0.90, 1.15, 1.28, 1.38, 1.48, 1.60 },
                         1.5, 0.0, 0.0, 0.2, 0.25, 2500 },
    [BATT_NIMH]      = { "NiMH",
                         { 1.00, 1.18, 1.22, 1.25, 1.30, 1.40 },
                         1.2, 1.45, 0.0, 1.0, 0.30, 2000 },
    [BATT_NICD]      = { "NiCd",
                         { 1.00, 1.17, 1.21, 1.24, 1.28, 1.35 },
                         1.2, 1.45, 0.0, 5.0, 0.25, 1000 },
    [BATT_LIION]     = { "Li-ion",
                         { 3.00, 3.50, 3.65, 3.80, 3.98, 4.20 },
                         3.7, 4.20, 0.0, 2.0, 0.55, 3400 },
    [BATT_LIPO]      = { "LiPo",
                         { 3.20, 3.55, 3.70, 3.85, 4.00, 4.20 },
                         3.7, 4.20, 0.0, 25.0, 0.55, 2200 },
    [BATT_LIFEPO4]   = { "LiFePO4",
                         /* the flat one, and the reason people put up with 3.2 V a cell */
                         { 2.50, 3.20, 3.25, 3.28, 3.32, 3.65 },
                         3.2, 3.65, 0.0, 3.0, 0.40, 3000 },
    [BATT_LEAD_ACID] = { "Lead-acid",
                         { 1.75, 1.94, 1.99, 2.03, 2.07, 2.12 },
                         /* 0.15 puts a 12 V 7 Ah brick at 26 mohm, which is what one measures.
                            The same constant makes a 60 Ah car battery 1.5 mohm against a real
                            4 - resistance does not fall quite in proportion to size - so the
                            model is stiffer than life at the very large end and says so. */
                         2.0, 2.40, 2.25, 5.0, 0.15, 7000 },
};

const char *component_battery_chemistry_name(int chem) {
    if (chem < 0 || chem >= BATT_CHEMISTRY_COUNT) return "?";
    return g_batt_chem[chem].name;
}

/* Open-circuit volts for ONE cell at this state of charge, interpolated along the curve. */
double component_battery_cell_ocv(int chem, double soc) {
    if (chem < 0 || chem >= BATT_CHEMISTRY_COUNT) chem = BATT_LIION;
    const double *v = g_batt_chem[chem].v_cell;
    if (soc <= 0) return v[0];
    if (soc >= 1) return v[5];
    double x = soc * 5.0;
    int i = (int)x;
    if (i > 4) i = 4;
    double f = x - i;
    return v[i] + (v[i + 1] - v[i]) * f;
}

/* Per cell: what a charger takes it to, and where it holds it. 0 means the chemistry does not
   do that - an alkaline is not rechargeable and only lead-acid floats. */
/* The number the chemistry is sold by, per cell. */
double component_battery_nominal_cell(int chem) {
    if (chem < 0 || chem >= BATT_CHEMISTRY_COUNT) return 0;
    return g_batt_chem[chem].v_nominal;
}


/* What the pack is sitting at with nothing drawn from it: the chemistry's curve at this state
   of charge, scaled to the pack's stated nominal. The stamp uses exactly this. */
double component_battery_open_circuit(const Component *c) {
    if (!c || c->type != COMP_BATTERY) return 0;
    int chem = c->props.battery.chemistry;
    int S = c->props.battery.cells_series > 0 ? c->props.battery.cells_series : 1;
    double v_nom_cell = component_battery_nominal_cell(chem);
    if (!(v_nom_cell > 0)) return c->props.battery.nominal_voltage;
    double scale = c->props.battery.nominal_voltage / (v_nom_cell * S);
    return component_battery_cell_ocv(chem, c->props.battery.charge_state) * S * scale;
}

/* Put the pack AT a terminal voltage, whatever its chemistry and state of charge. For a bench
   stand-in that has to sit at a stated voltage - a test sweeping a protection window, a template
   showing a cell at 3.0 V - since setting the nominal is not the same thing: a full alkaline
   sits above its nominal and a flat one below. */
void component_battery_set_open_circuit(Component *c, double v_target) {
    if (!c || c->type != COMP_BATTERY || !(v_target > 0)) return;
    int chem = c->props.battery.chemistry;
    int S = c->props.battery.cells_series > 0 ? c->props.battery.cells_series : 1;
    double curve = component_battery_cell_ocv(chem, c->props.battery.charge_state) * S;
    double v_nom_cell = component_battery_nominal_cell(chem);
    if (!(curve > 0) || !(v_nom_cell > 0)) { c->props.battery.nominal_voltage = v_target; return; }
    c->props.battery.nominal_voltage = v_target * (v_nom_cell * S) / curve;
}

double component_battery_charge_voltage(int chem) {
    if (chem < 0 || chem >= BATT_CHEMISTRY_COUNT) return 0;
    return g_batt_chem[chem].v_charge;
}
double component_battery_float_voltage(int chem) {
    if (chem < 0 || chem >= BATT_CHEMISTRY_COUNT) return 0;
    return g_batt_chem[chem].v_float;
}

/* The resistance of a lithium cell comes in three parts: one at once, one within half a minute and one within minutes. The
   figures are those of the 850 mAh polymer cell measured by Chen and Rincon-Mora, IEEE Trans. Energy Conversion 21(2),
   504-511 (2006): 74.5, 46.7 and 49.8 mohm, with 703.6 and 4475 F beside the last two. Each part also grows as the cell
   runs empty, by 1 + more exp(-fade x charge). The pack's own internal_r is all three together at half charge, so a steady
   load sees what it always did. No such figures were found for the other chemistries, so those have no slow part of
   their own. It can be typed in. */
#define SAG_SHARE .5645             /* of the whole */
#define SAG_TIME 32.85              /* s */
#define SAG_SOON .4837              /* what the faster of the two slow parts has of both */
#define SAG_LATER 6.789             /* how many times longer the slower one takes */
static const struct { double more, fade; } g_low_charge[3] = {{2.098, 24.37}, {6.871, 29.14}, {132.5, 155.2}};

static bool battery_is_lithium_ion(int chem) { return chem == BATT_LIION || chem == BATT_LIPO; }

/* Ohms of the three parts, and seconds of the last two */
static void battery_parts(const Component *c, double r[3], double tau[3]) {
    double share = CLAMP(c->props.battery.sag_share, 0.0, 1.0), all = c->props.battery.internal_r;
    if (!(c->props.battery.sag_time > 0)) share = 0;
    r[0] = all * (1 - share);
    r[1] = all * share * SAG_SOON;
    r[2] = all * share * (1 - SAG_SOON);
    tau[0] = 0;
    tau[1] = c->props.battery.sag_time;
    tau[2] = tau[1] * SAG_LATER;
    if (share > 0 && battery_is_lithium_ion(c->props.battery.chemistry))
        for (int k = 0; k < 3; k++) r[k] *= 1 + g_low_charge[k].more * exp(-g_low_charge[k].fade * c->props.battery.charge_state);
}

/* A resistor and a capacitor side by side, r and tau, whose current goes in a straight line from i0 to i1 within h, end at
   keep v + r ((1 - mean) i1 + (mean - keep) i0) exactly, with keep = exp(-h/tau) and mean its average over the step. */
static void battery_slow(double h, double tau, double *keep, double *mean) {
    double x = h / tau;
    *keep = exp(-x);
    *mean = x > 0 ? -expm1(-x) / x : 1;
}

double component_battery_companion(const Component *c, double dt, double *held) {
    double r[3], tau[3];
    battery_parts(c, r, tau);
    double now = r[0];
    *held = 0;
    for (int k = 1; k < 3; k++) if (r[k] > 0) {
        double keep, mean;
        battery_slow(dt, tau[k], &keep, &mean);
        now += r[k] * (1 - mean);
        *held += keep * c->props.battery.sag_v[k - 1] + r[k] * (mean - keep) * c->props.battery.current_draw;
    }
    return now;
}

void component_battery_sag(Component *c, double dt, double amps) {
    double r[3], tau[3];
    battery_parts(c, r, tau);
    for (int k = 1; k < 3; k++) {
        double keep, mean, *v = &c->props.battery.sag_v[k - 1];
        if (!(r[k] > 0)) { *v = 0; continue; }
        battery_slow(dt, tau[k], &keep, &mean);
        *v = keep * *v + r[k] * ((1 - mean) * amps + (mean - keep) * c->props.battery.current_draw);
    }
}

void component_battery_impedance(const Component *c, double w, double *r, double *x) {
    double part[3], tau[3];
    battery_parts(c, part, tau);
    *r = part[0];
    *x = 0;
    for (int k = 1; k < 3; k++) if (part[k] > 0) {
        double a = w * tau[k], z = part[k] / (1 + a * a);
        *r += z;
        *x -= z * a;
    }
}

/* Recompute everything a pack derives from its chemistry and its arrangement. Called whenever
   any of chemistry, S, P, C or the per-cell capacity changes, so the panel cannot show a 3S
   LiPo sitting at 1.5 V.

   Series multiplies voltage and resistance; parallel multiplies capacity and current capability
   and divides resistance. That is the whole of pack arithmetic and it is worth being able to see
   it happen: change S from 2 to 3 and the nominal goes 7.4 -> 11.1. */
void component_battery_refresh(Component *c) {
    if (!c || c->type != COMP_BATTERY) return;
    int chem = c->props.battery.chemistry;
    if (chem < 0 || chem >= BATT_CHEMISTRY_COUNT) chem = c->props.battery.chemistry = BATT_LIION;
    int S = c->props.battery.cells_series;
    int P = c->props.battery.cells_parallel;
    if (S < 1) S = c->props.battery.cells_series = 1;
    if (P < 1) P = c->props.battery.cells_parallel = 1;
    if (!(c->props.battery.c_rating > 0)) c->props.battery.c_rating = g_batt_chem[chem].c_default;
    if (!(c->props.battery.cell_capacity_mah > 0))
        c->props.battery.cell_capacity_mah = g_batt_chem[chem].mah_default;

    double cell_ah = c->props.battery.cell_capacity_mah / 1000.0;
    c->props.battery.capacity_mah = c->props.battery.cell_capacity_mah * P;
    c->props.battery.nominal_voltage = g_batt_chem[chem].v_nominal * S;
    c->props.battery.v_cutoff = g_batt_chem[chem].v_cell[0] * S;
    if (c->props.battery.sag_chem != chem + 1) {
        c->props.battery.sag_chem = chem + 1;
        c->props.battery.sag_share = battery_is_lithium_ion(chem) ? SAG_SHARE : 0;
        c->props.battery.sag_time = SAG_TIME;
    }

    double r_cell = g_batt_chem[chem].r_k / (c->props.battery.c_rating * cell_ah);
    if (!(r_cell > 0) || !isfinite(r_cell)) r_cell = 0.05;
    c->props.battery.internal_r = r_cell * (double)S / (double)P;
}

/* What the pack will give continuously before it is being abused: C times the pack's capacity.
   A 2200 mAh 25C LiPo is 55 A; three of them in parallel is 165 A. */
double component_battery_max_current(const Component *c) {
    if (!c || c->type != COMP_BATTERY) return 0;
    return c->props.battery.c_rating * (c->props.battery.capacity_mah / 1000.0);
}


bool component_apply_part_idx(Component *c, int idx) {
    const PartModel *m = component_part_at(idx);
    if (!c || !m || m->type != c->type) return false;
    m->apply(c);
    c->history = c->history_solve = (DeviceHistory){0};
    if (component_is_opamp(c->type)) {
        c->thermal.temperature = c->thermal.ambient_temperature = g_environment.temperature;
        c->thermal.power_dissipated = 0;
    }
    snprintf(c->part, sizeof c->part, "%s", m->part);
    return true;
}

bool component_apply_part(Component *c, const char *part) {
    if (!c || !part) return false;
    for (int i = 0; i < component_part_count(); i++) {
        if (g_parts[i].type != c->type) continue;
        const char *a = g_parts[i].part, *b = part;
        while (*a && *b && toupper((unsigned char)*a) == toupper((unsigned char)*b)) { a++; b++; }
        if (!*a && !*b) return component_apply_part_idx(c, i);
    }
    return false;
}

void component_cycle_part(Component *c) {
    if (!c) return;
    int idx[16];
    int n = component_parts_for(c->type, idx, 16);
    if (n <= 0) return;
    if (n > 16) n = 16;
    int cur = -1;                                  /* -1 = generic */
    for (int i = 0; i < n; i++)
        if (c->part[0] && !strcmp(component_part_at(idx[i])->part, c->part)) { cur = i; break; }
    /* The operating point the panel shows lives in the same union as the model parameters, so
       restoring defaults would blank it - and since the simulation is paused while you click,
       nothing would refresh it and every device would read 0. Carry it across. */
    double op_vgs = c->props.mosfet.op_vgs, op_vds = c->props.mosfet.op_vds;
    double op_id = c->props.mosfet.op_id, op_gm = c->props.mosfet.op_gm;
    int op_region = c->props.mosfet.op_region;
    double op_vov = c->props.mosfet.op_vov;
    bool is_mos = (c->type == COMP_NMOS || c->type == COMP_PMOS);
    double q_vbe = c->props.bjt.op_vbe, q_vce = c->props.bjt.op_vce;
    double q_ic = c->props.bjt.op_ic, q_ib = c->props.bjt.op_ib, q_gm = c->props.bjt.op_gm;
    int q_region = c->props.bjt.op_region;
    bool is_bjt = component_is_bipolar(c->type);

    int next = cur + 1;
    if (next >= n) {                               /* wrap back to the generic component */
        c->history = c->history_solve = (DeviceHistory){0};
        c->part[0] = '\0';
        const ComponentTypeInfo *info = component_get_info(c->type);
        if (info) c->props = info->default_props;
    } else {
        component_apply_part_idx(c, idx[next]);
    }
    if (is_mos) {
        c->props.mosfet.op_vgs = op_vgs; c->props.mosfet.op_vds = op_vds;
        c->props.mosfet.op_id = op_id;   c->props.mosfet.op_gm = op_gm;
        c->props.mosfet.op_region = op_region;
        c->props.mosfet.op_vov = op_vov;
    }
    if (is_bjt) {
        c->props.bjt.op_vbe = q_vbe; c->props.bjt.op_vce = q_vce;
        c->props.bjt.op_ic = q_ic;   c->props.bjt.op_ib = q_ib; c->props.bjt.op_gm = q_gm;
        c->props.bjt.op_region = q_region;
    }
}

static void delay_line_alloc(Component *comp);
static void delay_line_release(Component *comp);

bool subcircuit_size(const Component *block, float *w, float *h) {
    if (block->type != COMP_SUBCIRCUIT) return false;
    const SubCircuitDef *def = subcircuit_find_def(block->props.subcircuit.def_id);
    *w = def ? def->block_width : 80;
    *h = def ? def->block_height : 60;
    return true;
}

SubCircuitDef *subcircuit_find_def(int def_id) {
    for (int i = 0; i < g_subcircuit_library.count; i++)
        if (g_subcircuit_library.defs[i].id == def_id) return &g_subcircuit_library.defs[i];
    return NULL;
}

/* A byte copy of a part owns nothing: the memory its pointers name belongs to the original. */
void component_disown(Component *copy) {
    if (copy->type == COMP_DELAY_LINE) {
        copy->props.delay_line.hist = copy->props.delay_line.hist_t = NULL;
        copy->props.delay_line.cap = copy->props.delay_line.head = copy->props.delay_line.count = 0;
    } else if (copy->type == COMP_SUBCIRCUIT) {
        copy->props.subcircuit.inst_data = NULL;
        copy->props.subcircuit.inst_count = copy->props.subcircuit.inst_def_id = 0;
    }
}

/* Give this block its own copies of the definition's parts, so that their state (a capacitor's charge, an
   inductor's current) belongs to the block and not to the template every such block shares. */
bool component_open_block(Component *comp, const SubCircuitDef *def) {
    if (comp->props.subcircuit.inst_data && comp->props.subcircuit.inst_def_id == def->id &&
        comp->props.subcircuit.inst_count == def->num_components) return true;
    subcircuit_release_instance(comp);
    Component *arr = malloc((size_t)def->num_components * sizeof(Component));
    if (!arr) return false;
    memcpy(arr, def->component_data, (size_t)def->num_components * sizeof(Component));
    static int inner_id;        /* counts down, so that no part on the sheet has the same */
    for (int i = 0; i < def->num_components; i++) {
        arr[i].id = --inner_id;
        component_disown(&arr[i]);
        delay_line_alloc(&arr[i]);
    }
    comp->props.subcircuit.inst_data = arr;
    comp->props.subcircuit.inst_count = def->num_components;
    comp->props.subcircuit.inst_def_id = def->id;
    return true;
}

int component_subcircuit_instance(Component *comp, Component **out) {
    if (!comp || comp->type != COMP_SUBCIRCUIT || !comp->props.subcircuit.inst_data) return 0;
    if (out) *out = (Component *)comp->props.subcircuit.inst_data;
    return comp->props.subcircuit.inst_count;
}

const ComponentTypeInfo *component_get_info(ComponentType type) {
    if (type >= 0 && type < COMP_TYPE_COUNT) {
        return &component_info[type];
    }
    return &component_info[COMP_NONE];
}

// Instance geometry is part of the saved symbol. The default DIP pinout stays
// unchanged for existing files and individually placed displays.
const ComponentTypeInfo *component_symbol_info(const Component *comp) {
    static const ComponentTypeInfo inline_display = {
        "7-Seg Display", "7SEG", 9,
        {{ -40, -60, "a" }, { -40, -40, "b" }, { -40, -20, "c" }, { -40, 0, "d" },
         { 40, -20, "COM" }, { -40, 20, "e" }, { -40, 40, "f" }, { -40, 60, "g" }, { 40, 20, "DP" }},
        80, 140
    };
    if (comp->type == COMP_7SEG_DISPLAY && comp->props.seven_seg.inline_inputs)
        return &inline_display;
    return component_get_info(comp->type);
}

bool component_segments(Component *comp, SegmentLeds *leds) {
    static const signed char seven[] = { 0, 1, 2, 3, 5, 6, 7, 8 };
    static const signed char fourteen[] = { 0, 1, 2, 3, 4, 5, 6, 8, 9, 10, 11, 12, 13, 14, 15 };
    if (comp->type == COMP_7SEG_DISPLAY)
        *leds = (SegmentLeds){ 8, 4, seven, !comp->props.seven_seg.common_cathode, comp->props.seven_seg.currents };
    else if (comp->type == COMP_14SEG_DISPLAY)
        *leds = (SegmentLeds){ 15, 7, fourteen, comp->props.display14.common_anode, comp->props.display14.currents };
    else return false;
    return true;
}

/* What each part type is called in a saved file.

   The files used to say only "type": 65, and 65 is a position in an enum, not a name. On
   2026-09-03 COMP_DPDT_DRIVEN went into the middle of the switches and every type after it moved
   up one: a transformer saved the day before reopened as a driven DPDT, every logic gate as the
   gate beside it, a 555 as a full adder - 62 parts, with nothing to say the file was any
   different. Positions cannot carry identity across a release; these can. Keyed by enum name,
   so the table cannot drift out of step with the enum, and --parts-file-test refuses a gap or a
   duplicate. A key is permanent: files written with it exist. */
static const char *const component_type_keys[COMP_TYPE_COUNT] = {
    [COMP_NONE] = "none", [COMP_GROUND] = "ground", [COMP_RESISTOR] = "resistor",
    [COMP_CAPACITOR] = "capacitor", [COMP_CAPACITOR_ELEC] = "capacitor_elec",
    [COMP_INDUCTOR] = "inductor", [COMP_POTENTIOMETER] = "potentiometer",
    [COMP_PHOTORESISTOR] = "photoresistor", [COMP_THERMISTOR] = "thermistor",
    [COMP_MEMRISTOR] = "memristor", [COMP_FUSE] = "fuse", [COMP_CRYSTAL] = "crystal",
    [COMP_SPARK_GAP] = "spark_gap", [COMP_DC_VOLTAGE] = "dc_voltage",
    [COMP_AC_VOLTAGE] = "ac_voltage", [COMP_DC_CURRENT] = "dc_current",
    [COMP_AC_CURRENT] = "ac_current", [COMP_CLOCK] = "clock", [COMP_VADC_SOURCE] = "vadc_source",
    [COMP_AM_SOURCE] = "am_source", [COMP_FM_SOURCE] = "fm_source", [COMP_BATTERY] = "battery",
    [COMP_SQUARE_WAVE] = "square_wave", [COMP_TRIANGLE_WAVE] = "triangle_wave",
    [COMP_SAWTOOTH_WAVE] = "sawtooth_wave", [COMP_NOISE_SOURCE] = "noise_source",
    [COMP_PULSE_SOURCE] = "pulse_source", [COMP_PWM_SOURCE] = "pwm_source",
    [COMP_PWL_SOURCE] = "pwl_source", [COMP_EXPR_SOURCE] = "expr_source", [COMP_DIODE] = "diode",
    [COMP_ZENER] = "zener", [COMP_SCHOTTKY] = "schottky", [COMP_LED] = "led",
    [COMP_VARACTOR] = "varactor", [COMP_TUNNEL_DIODE] = "tunnel_diode",
    [COMP_PHOTODIODE] = "photodiode", [COMP_NPN_BJT] = "npn_bjt", [COMP_PNP_BJT] = "pnp_bjt",
    [COMP_NPN_DARLINGTON] = "npn_darlington", [COMP_PNP_DARLINGTON] = "pnp_darlington",
    [COMP_NMOS] = "nmos", [COMP_PMOS] = "pmos", [COMP_NJFET] = "njfet", [COMP_PJFET] = "pjfet",
    [COMP_SCR] = "scr", [COMP_DIAC] = "diac", [COMP_TRIAC] = "triac", [COMP_UJT] = "ujt",
    [COMP_OPAMP] = "opamp", [COMP_OPAMP_FLIPPED] = "opamp_flipped",
    [COMP_OPAMP_REAL] = "opamp_real", [COMP_OTA] = "ota", [COMP_CCII_PLUS] = "ccii_plus",
    [COMP_CCII_MINUS] = "ccii_minus", [COMP_VCVS] = "vcvs", [COMP_VCCS] = "vccs",
    [COMP_CCVS] = "ccvs", [COMP_CCCS] = "cccs", [COMP_SPST_SWITCH] = "spst_switch",
    [COMP_SPDT_SWITCH] = "spdt_switch", [COMP_DPDT_SWITCH] = "dpdt_switch",
    [COMP_PUSH_BUTTON] = "push_button", [COMP_RELAY] = "relay",
    [COMP_ANALOG_SWITCH] = "analog_switch", [COMP_DPDT_DRIVEN] = "dpdt_driven",
    [COMP_TRANSFORMER] = "transformer", [COMP_TRANSFORMER_CT] = "transformer_ct",
    [COMP_LOGIC_INPUT] = "logic_input", [COMP_LOGIC_OUTPUT] = "logic_output",
    [COMP_NOT_GATE] = "not_gate", [COMP_AND_GATE] = "and_gate", [COMP_OR_GATE] = "or_gate",
    [COMP_NAND_GATE] = "nand_gate", [COMP_NOR_GATE] = "nor_gate", [COMP_XOR_GATE] = "xor_gate",
    [COMP_XNOR_GATE] = "xnor_gate", [COMP_BUFFER] = "buffer", [COMP_TRISTATE_BUF] = "tristate_buf",
    [COMP_SCHMITT_INV] = "schmitt_inv", [COMP_SCHMITT_BUF] = "schmitt_buf",
    [COMP_D_FLIPFLOP] = "d_flipflop", [COMP_JK_FLIPFLOP] = "jk_flipflop",
    [COMP_T_FLIPFLOP] = "t_flipflop", [COMP_SR_LATCH] = "sr_latch", [COMP_COUNTER] = "counter",
    [COMP_SHIFT_REG] = "shift_reg", [COMP_MUX_2TO1] = "mux_2to1", [COMP_DEMUX_1TO2] = "demux_1to2",
    [COMP_DECODER] = "decoder", [COMP_BCD_DECODER] = "bcd_decoder",
    [COMP_HALF_ADDER] = "half_adder", [COMP_FULL_ADDER] = "full_adder",
    [COMP_555_TIMER] = "555_timer", [COMP_DAC] = "dac", [COMP_ADC] = "adc", [COMP_VCO] = "vco",
    [COMP_PLL] = "pll", [COMP_MONOSTABLE] = "monostable", [COMP_OPTOCOUPLER] = "optocoupler",
    [COMP_LM317] = "lm317", [COMP_7805] = "7805", [COMP_TL431] = "tl431", [COMP_LAMP] = "lamp",
    [COMP_7SEG_DISPLAY] = "7seg_display", [COMP_LED_ARRAY] = "led_array",
    [COMP_LED_MATRIX] = "led_matrix", [COMP_HEX_DISPLAY] = "hex_display",
    [COMP_BCD_DISPLAY] = "bcd_display", [COMP_14SEG_DISPLAY] = "14seg_display", [COMP_DC_MOTOR] = "dc_motor",
    [COMP_ANTENNA_TX] = "antenna_tx", [COMP_ANTENNA_RX] = "antenna_rx", [COMP_BUS] = "bus",
    [COMP_BUS_TAP] = "bus_tap", [COMP_VOLTMETER] = "voltmeter", [COMP_AMMETER] = "ammeter",
    [COMP_WATTMETER] = "wattmeter", [COMP_TEST_POINT] = "test_point", [COMP_TEXT] = "text",
    [COMP_LABEL] = "label", [COMP_PIN] = "pin", [COMP_SUBCIRCUIT] = "subcircuit",
    [COMP_TOROID] = "toroid", [COMP_TLINE] = "tline", [COMP_DELAY_LINE] = "delay_line",
    [COMP_SOURCE_3PH] = "source_3ph", [COMP_LOAD_HP] = "load_hp", [COMP_ARB_SOURCE] = "arb_source",
    [COMP_MCU] = "mcu", [COMP_SPDT_DRIVEN] = "spdt_driven",
    [COMP_PULSE_CURRENT] = "pulse_current", [COMP_SHIFT8] = "shift8",
    [COMP_EXPR_CURRENT] = "expr_current", [COMP_MOS_BSIM3] = "mos_bsim3",
    [COMP_VA] = "verilog_a", [COMP_LOGIC_CELL] = "logic_cell",
};

const char *component_type_key(ComponentType type) {
    if (type < 0 || type >= COMP_TYPE_COUNT) return NULL;
    return component_type_keys[type];
}

ComponentType component_type_from_key(const char *key, size_t len) {
    if (!key || !len) return COMP_NONE;
    for (int t = COMP_NONE + 1; t < COMP_TYPE_COUNT; t++) {
        const char *k = component_type_keys[t];
        if (k && strlen(k) == len && !memcmp(k, key, len)) return (ComponentType)t;
    }
    return COMP_NONE;
}

/* Half a watt is what a 1N4148 is rated for. */
double component_diode_watts(const Component *comp) {
    return comp->props.diode.watts > 0 ? comp->props.diode.watts : 0.5;
}
double toroid_capacitance(const Component *comp) {
    // Bert Pool's toroid formula, D and d in inches, result in pF:
    //   C = (1 + (0.2781 - d/D)) * 2.8 * sqrt(pi * (D - d) * d / 4)
    double D = comp->props.toroid.major_in, d = comp->props.toroid.minor_in;
    if (D < 0.5) D = 0.5;
    if (d < 0.1) d = 0.1;
    if (d > D * 0.9) d = D * 0.9;
    double pf = (1.0 + (0.2781 - d / D)) * 2.8 * sqrt(M_PI * (D - d) * d / 4.0);
    return pf * 1e-12;
}

void tline_params(const Component *comp, double *R, double *L, double *C_end) {
    const double w = 2.0 * M_PI * 60.0;
    double len = larger(comp->props.tline.length_mi, 1e-3);
    *R = larger(comp->props.tline.r_per_mi, 0.0) * len;
    *L = (comp->props.tline.model >= 1) ? larger(comp->props.tline.x_per_mi, 0.0) * len / w : 0.0;
    *C_end = (comp->props.tline.model >= 2) ? larger(comp->props.tline.b_us_per_mi, 0.0) * 1e-6 * len / w / 2.0 : 0.0;
}

/* How many auxiliary matrix rows a component needs. A subcircuit needs one for every internal
   component that needs one - a voltage source or an inductor inside the block has to have a row
   of its own, or it stamps into somebody else's and reads as 0 V. */
/* A block inside a block is counted too, so nesting reserves the rows the whole tree needs.
   `depth` stops a definition that somehow contains itself from recursing for ever. */
int component_aux_count(const Component *comp) {
    if (!comp) return 0;
    if (comp->type == COMP_SOURCE_3PH) return 3;
    if (comp->type == COMP_VA) return va_rows(comp);
    if ((comp->type == COMP_NMOS || comp->type == COMP_PMOS) &&
        (comp->props.mosfet.rd > 0 || comp->props.mosfet.body_rs > 0)) return 2;
    if (component_is_opamp(comp->type)) {
        int rows = 1;
        if (comp->props.opamp.i_source > 0 || comp->props.opamp.i_sink > 0) rows++;
        if (comp->props.opamp.f_p2 > 0) rows++;
        return rows;
    }
    /* the intrinsic base and the intrinsic collector */
    if ((comp->type == COMP_NPN_BJT || comp->type == COMP_PNP_BJT) &&
        comp->props.bjt.rb > 0) return 2;
    /* one current per half-secondary: without them there is nothing to reflect into the
       primary, and the winding is a free source - see the stamp */
    if (component_real_transformer(comp)) return comp->type == COMP_TRANSFORMER_CT ? 5 : 4;
    if (comp->type == COMP_TRANSFORMER_CT) return 2;
    if (comp->type == COMP_UJT) return 3;
    return comp->needs_voltage_var ? 1 : 0;
}

#define SETTING(of) offsetof(ComponentProps, of)
static const PartSetting SETTINGS[] = {
    {COMP_UJT, "Ratio:",      "",    "ETA",  SETTING(ujt.eta),    0.05,  0.95},
    {COMP_UJT, "R bases:",    "Ohm", "RBB",  SETTING(ujt.rbb),    10,    1e7},
    {COMP_OTA, "V+:",         "V",   "VCC",  SETTING(opamp.vmax), -1000, 1000},
    {COMP_OTA, "V-:",         "V",   "VEE",  SETTING(opamp.vmin), -1000, 1000},
    {COMP_PLL, "F at 0 V:",   "Hz",  "FMIN", SETTING(pll.fmin),   0,     1e9},
    {COMP_PLL, "F at VDD:",   "Hz",  "FMAX", SETTING(pll.fmax),   1e-3,  1e9},
    {COMP_PLL, "VDD:",        "V",   "VDD",  SETTING(pll.vdd),    0.1,   100},
    {COMP_PLL, "Loop F:",     "Hz",  "FN",   SETTING(pll.fn),     1e-6,  1e9},
    {COMP_PLL, "Damping:",    "",    "ZETA", SETTING(pll.zeta),   0,     100},
#define REAL_TRANSFORMER(type) \
    {type, "L primary:",   "H",   "LP",    SETTING(transformer.l_primary),   1e-9, 1e6}, \
    {type, "Leakage:",     "H",   "LLK",   SETTING(transformer.l_leak),      0,    1e6}, \
    {type, "R primary:",   "Ohm", "RP",    SETTING(transformer.r_primary),   0,    1e6}, \
    {type, "R secondary:", "Ohm", "RS",    SETTING(transformer.r_secondary), 0,    1e6}, \
    {type, "Core loss:",   "Ohm", "RCORE", SETTING(transformer.r_core),      0,    1e12, "none"}, \
    {type, "Saturates:",   "A",   "ISAT",  SETTING(transformer.i_sat),       0,    1e6,  "never"}, \
    {type, "Core mu:",     "",    "MU",    SETTING(transformer.core_mu),     2,    1e6}
    REAL_TRANSFORMER(COMP_TRANSFORMER),
    REAL_TRANSFORMER(COMP_TRANSFORMER_CT),
};
#undef SETTING

int component_settings(ComponentType type, const PartSetting **first) {
    int count = 0;
    for (size_t i = 0; i < sizeof SETTINGS / sizeof *SETTINGS; i++)
        if (SETTINGS[i].type == type && !count++ && first) *first = &SETTINGS[i];
    return count;
}

double component_setting(const Component *comp, int k) {
    const PartSetting *s;
    if (!comp || k < 0 || k >= component_settings(comp->type, &s)) return 0;
    return *(const double *)((const char *)&comp->props + s[k].at);
}

bool component_set_setting(Component *comp, int k, double value) {
    const PartSetting *s;
    if (!comp || k < 0 || k >= component_settings(comp->type, &s) || !(value >= s[k].low && value <= s[k].high)) return false;
    double *held = (double *)((char *)&comp->props + s[k].at), was = *held;
    *held = value;
    bool good = comp->type == COMP_OTA ? comp->props.opamp.vmin < comp->props.opamp.vmax
              : comp->type == COMP_PLL ? comp->props.pll.fmin < comp->props.pll.fmax : true;
    if (!good) *held = was;
    return good;
}

double component_darlington_gain(const Component *comp) {
    return sqrt(1 + larger(0, comp->props.bjt.bf)) - 1;
}

/* Between smooth electrodes air of 20 C breaks down at 24.36 x + 6.72 sqrt(x) kV, x being the distance in cm times the
   pressure in bar (Sohst; Schroeder). That is within 3 % of the standard's table for sphere gaps (IEC 60052) from
   0.5 mm to 20 cm. Warm air is thinner, which counts as less distance, and nothing under the 327 V of its Paschen
   curve breaks air down however short the way is. Points and edges fire at a good deal less. */
#define AIR_BAR 1.01325
#define AIR_LINEAR 24.36e3
#define AIR_ROOT 6.72e3
#define AIR_LEAST 327.0
static double air_between(double celsius) {         /* x for each mm */
    return .1 * AIR_BAR * 293.15 / larger(100, celsius + 273.15);
}

double spark_gap_breakdown(const Component *comp) {
    double x = air_between(g_environment.temperature) * larger(0, comp->props.spark_gap.gap_mm);
    return larger(AIR_LEAST, AIR_LINEAR * x + AIR_ROOT * sqrt(x));
}

double spark_gap_length(double volts, double celsius) {
    double root = (sqrt(AIR_ROOT * AIR_ROOT + 4 * AIR_LINEAR * larger(0, volts)) - AIR_ROOT) / (2 * AIR_LINEAR);
    return root * root / air_between(celsius);
}

/* What gets through a cable that has settled: i0 = own v0 - through v1, and the same from the other end.
   With no loss it is a wire, here of a fraction of a microohm. */
static void delay_line_settled(const Component *comp, double *own, double *through) {
    double a = comp->props.delay_line.ideal ? 1 : pow(10.0, -larger(0, comp->props.delay_line.loss_db) / 20.0);
    double g = 1 / (comp->props.delay_line.z0 * larger(1e-7, 1 - a * a));
    *own = g * (1 + a * a);
    *through = g * 2 * a;
}

/* Time begins with the ends at v0 and v1. */
void delay_line_start(Component *comp, double v0, double v1) {
    double *quiet = comp->props.delay_line.quiet, z0 = comp->props.delay_line.z0, own, through;
    comp->props.delay_line.head = comp->props.delay_line.count = 0;
    quiet[0] = quiet[1] = comp->props.delay_line.bias;
    if (comp->props.delay_line.cold || comp->props.delay_line.bias != 0 || !(z0 > 0)) return;
    delay_line_settled(comp, &own, &through);
    comp->terminal_current[0] = own * v0 - through * v1;
    comp->terminal_current[1] = own * v1 - through * v0;
    quiet[0] = v0 + z0 * comp->terminal_current[0];
    quiet[1] = v1 + z0 * comp->terminal_current[1];
}

/* What port `port` launched at time t, interpolated from the ring buffer. Before the line has
   that much history it has launched nothing, so the far end sees zero - which is exactly right
   for a line that starts at rest. */
double delay_line_history(const Component *comp, int port, double t) {
    if (!comp || comp->type != COMP_DELAY_LINE) return 0.0;
    int cap = comp->props.delay_line.cap, n = comp->props.delay_line.count;
    if (cap <= 0 || n <= 0) return comp->props.delay_line.quiet[port ? 1 : 0];
    const double *ht = comp->props.delay_line.hist_t;
    const double *hv = comp->props.delay_line.hist + (port ? cap : 0);
    int head = comp->props.delay_line.head;
    int oldest = (n < cap) ? 0 : head;                 /* ring: oldest sample */
    if (t <= ht[oldest]) return comp->props.delay_line.quiet[port ? 1 : 0];  /* quiescent cable */
    /* the last sample at or before t */
    int lo = 0, hi = n - 1;
    while (lo < hi) {
        int mid = (lo + hi + 1) / 2;
        if (ht[(oldest + mid) % cap] <= t) lo = mid;
        else hi = mid - 1;
    }
    int i = (oldest + lo) % cap;
    if (lo == n - 1) return hv[i];                     /* t is at or past the newest */
    int j = (i + 1) % cap;                             /* the sample after it */
    double dt = ht[j] - ht[i];
    if (dt <= 0) return hv[i];
    double slope = (hv[j] - hv[i]) / dt, line = hv[i] + (t - ht[i]) * slope;
    /* A straight line between two steps cuts the corner of anything that bends: of a sine by (w h)^2 / 8, and a
       line that rings reads its own past again on every pass. Where the wave is smooth the cubic through the four
       steps around t is read instead: the straight line plus a bend, which is the second difference of the three
       points before, turning into that of the three after.

       Smooth means two things. None of the three steps is an instant: the one that follows a corner of a source
       or a switching is thousands of times shorter than the steps beside it, and nothing is bent across one. A
       step cut short where a sample ends is merely short, so the line is drawn at 64 times. And the
       bend changes little from one side to the other, less than a quarter of the slope over the step. An edge,
       a corner the solver did not place and a wave too fast for its steps all fail that, and get the straight
       line as before: it neither rounds an edge nor overshoots it, and it cannot gain. */
    if (lo < 1 || lo > n - 3) return line;
    int h = (oldest + lo - 1) % cap, k = (oldest + lo + 2) % cap;
    double before = ht[i] - ht[h], after = ht[k] - ht[j];
    if (!(before > 0) || !(after > 0)) return line;
    double shortest = smaller(dt, smaller(before, after)), longest = larger(dt, larger(before, after));
    if (longest > 64 * shortest) return line;
    double slope0 = (hv[i] - hv[h]) / before, slope1 = (hv[k] - hv[j]) / after;
    double bend0 = (slope - slope0) / (ht[j] - ht[h]), bend1 = (slope1 - slope) / (ht[k] - ht[i]);
    if (!(fabs(bend1 - bend0) * dt <= .25 * (fabs(slope0) + fabs(slope) + fabs(slope1)) / 3)) return line;
    double bend = bend0 + (t - ht[h]) / (ht[k] - ht[h]) * (bend1 - bend0);
    return line + bend * (t - ht[i]) * (t - ht[j]);
}

/* What a line is to the circuit over the step that ends at t. The current into each end is
       i0 = own v0 - through v1 - source[0],     i1 = own v1 - through v0 - source[1].

   With one delay ago in the store, each end is Z0 in series with what the other end launched then: own is 1/Z0,
   through is 0, and the source is that wave over Z0. `arriving` is the wave.

   With a step longer than the delay, one delay ago is inside the step itself, where nothing is stored yet. What
   the other end launched then lies between what it launched at the start of the step, which is known, and what
   it launches at the end, which is part of the answer: a share th = 1 - delay / step of the way. With E the waves
   arriving, w = 2 v - E the waves leaving and a what a pass leaves of a wave,
       E0 = a ((1 - th) w1(start) + th (2 v1 - E1)),     E1 = a ((1 - th) w0(start) + th (2 v0 - E0)).
   Solved for the currents (v - E) / Z0, with b = a th and A = a (1 - th) w(start) of the other end:
       own = (1 + b^2) / (Z0 (1 - b^2)),   through = 2 b / (Z0 (1 - b^2)),   source[0] = (A0 - b A1) / (Z0 (1 - b^2)).
   At th = 0 that is the line above. As the step grows it becomes what delay_line_settled makes of a line that has
   come to rest, a wire for one that loses nothing: which is what 1 ns of cable is to 20 kHz. The newest stored
   step was read instead, and the line was then as long as the step whatever its cable: a far end 10 % out, and
   an echo that rang at the solver's own steps.

   `begun` are the voltages of the two ends at the start of the step. They are used in the first step only, when
   nothing is stored: what an end launched then is 2 v less what had always been arriving. */
typedef struct { bool within; double own, through, source[2], arriving[2]; } LineEnds;

static LineEnds delay_line_ends(const Component *comp, double t, double dt, const double begun[2]) {
    double z0 = comp->props.delay_line.z0, td = comp->props.delay_line.delay, a = 1, g = 1.0 / z0;
    LineEnds e = {false, g, 0, {0, 0}, {0, 0}};
    if (!(td > 0) || !(dt > 0)) return e;
    bool lossy = !comp->props.delay_line.ideal && comp->props.delay_line.loss_db > 0;
    if (lossy) a = pow(10.0, -comp->props.delay_line.loss_db / 20.0);
    int cap = comp->props.delay_line.cap, n = comp->props.delay_line.count;
    double start = t - dt, w[2];
    if (cap > 0 && n > 0) {
        int newest = (comp->props.delay_line.head + cap - 1) % cap;
        start = comp->props.delay_line.hist_t[newest];
        w[0] = comp->props.delay_line.hist[newest];
        w[1] = comp->props.delay_line.hist[cap + newest];
    } else {
        w[0] = 2 * begun[0] - a * comp->props.delay_line.quiet[1];
        w[1] = 2 * begun[1] - a * comp->props.delay_line.quiet[0];
    }
    if (t - td > start) {
        double th = (t - td - start) / (t - start), b = a * th, share = a * (1 - th);
        double k = 1 / (z0 * larger(1e-7, 1 - b * b));
        e.within = true;
        e.own = k * (1 + b * b);
        e.through = k * 2 * b;
        e.source[0] = k * share * (w[1] - b * w[0]);
        e.source[1] = k * share * (w[0] - b * w[1]);
        return e;
    }
    e.arriving[0] = delay_line_history(comp, 1, t - td);       /* what port 2 launched */
    e.arriving[1] = delay_line_history(comp, 0, t - td);       /* what port 1 launched */
    if (lossy) { e.arriving[0] *= a; e.arriving[1] *= a; }
    e.source[0] = e.arriving[0] * g;
    e.source[1] = e.arriving[1] * g;
    return e;
}

/* The currents into the two ends at t, the end of a step of dt, as the stamp had them. */
void delay_line_currents(const Component *comp, double t, double dt, const double begun[2], double v0, double v1,
                         double into[2]) {
    LineEnds e = delay_line_ends(comp, t, dt, begun);
    if (e.within) {
        into[0] = e.own * v0 - e.through * v1 - e.source[0];
        into[1] = e.own * v1 - e.through * v0 - e.source[1];
    } else {
        into[0] = (v0 - e.arriving[0]) / comp->props.delay_line.z0;
        into[1] = (v1 - e.arriving[1]) / comp->props.delay_line.z0;
    }
}

/* Room for twice the samples, oldest first. */
static bool delay_line_grow(Component *comp) {
    int cap = comp->props.delay_line.cap, n = comp->props.delay_line.count;
    int oldest = (n < cap) ? 0 : comp->props.delay_line.head;
    if (cap > (1 << 24)) return false;
    double *hist = malloc(4 * (size_t)cap * sizeof *hist), *hist_t = malloc(2 * (size_t)cap * sizeof *hist_t);
    if (!hist || !hist_t) { free(hist); free(hist_t); return false; }
    for (int k = 0; k < n; k++) {
        int i = (oldest + k) % cap;
        hist_t[k] = comp->props.delay_line.hist_t[i];
        hist[k] = comp->props.delay_line.hist[i];
        hist[2 * cap + k] = comp->props.delay_line.hist[cap + i];
    }
    free(comp->props.delay_line.hist);
    free(comp->props.delay_line.hist_t);
    comp->props.delay_line.hist = hist;
    comp->props.delay_line.hist_t = hist_t;
    comp->props.delay_line.cap = 2 * cap;
    comp->props.delay_line.head = n;
    return true;
}

/* Record what each port launched this step: v + Z0 i, the wave leaving into the line. */
void delay_line_record(Component *comp, double t, double v0, double i0, double v1, double i1) {
    if (!comp || comp->type != COMP_DELAY_LINE) return;
    int cap = comp->props.delay_line.cap;
    if (cap <= 0) return;
    /* A full ring drops its oldest sample. Fine steps can fill it within one delay, while the
       far end has yet to read that sample, and then every echo would be lost. */
    if (comp->props.delay_line.count == cap &&
        comp->props.delay_line.hist_t[(comp->props.delay_line.head + 1) % cap] >
            t - comp->props.delay_line.delay && delay_line_grow(comp))
        cap = comp->props.delay_line.cap;
    double z0 = comp->props.delay_line.z0;
    int h = comp->props.delay_line.head;
    comp->props.delay_line.hist_t[h] = t;
    comp->props.delay_line.hist[h] = v0 + z0 * i0;
    comp->props.delay_line.hist[cap + h] = v1 + z0 * i1;
    comp->props.delay_line.head = (h + 1) % cap;
    if (comp->props.delay_line.count < cap) comp->props.delay_line.count++;
}


Component *component_create(ComponentType type, float x, float y) {
    if (type <= COMP_NONE || type >= COMP_TYPE_COUNT) {
        return NULL;
    }

    Component *comp = calloc(1, sizeof(Component));
    if (!comp) return NULL;

    const ComponentTypeInfo *info = component_get_info(type);

    comp->id = next_component_id++;
    comp->type = (type == COMP_LOAD_HP) ? COMP_RESISTOR : type;   // HP load is a resistor flavour
    comp->x = x;
    comp->y = y;
    comp->rotation = 0;
    comp->num_terminals = info->num_terminals;
    comp->props = info->default_props;
    if (comp->type == COMP_DELAY_LINE) delay_line_alloc(comp);

    // Special initialization for text component (char array needs explicit copy)
    if (type == COMP_TEXT) {
        strncpy(comp->props.text.text, "Label", sizeof(comp->props.text.text) - 1);
        comp->props.text.text[sizeof(comp->props.text.text) - 1] = '\0';
        comp->props.text.font_size = 2;
        comp->props.text.color = 0xFFFFFFFF;
    }

    // Special initialization for PIN component - auto-increment pin number
    if (type == COMP_PIN) {
        static int next_pin_number = 1;
        comp->props.pin.pin_number = next_pin_number;
        snprintf(comp->props.pin.pin_name, sizeof(comp->props.pin.pin_name), "P%d", next_pin_number);
        next_pin_number++;
    }

    // Special initialization for LED component - calculate Is based on color
    if (type == COMP_LED) {
        double vf, max_current, wavelength;
        led_get_color_params(comp->props.led.color, &vf, &max_current, &wavelength);
        comp->props.led.vf = vf;
        comp->props.led.max_current = max_current;
        comp->props.led.wavelength = wavelength;
        comp->props.led.is = led_calc_is_for_vf(vf, comp->props.led.n, comp->props.led.vt);
    }

    // Special initialization for LED_ARRAY component - calculate Is based on color
    if (type == COMP_LED_ARRAY) {
        double vf, max_current, wavelength;
        led_get_color_params(comp->props.led_array.color, &vf, &max_current, &wavelength);
        comp->props.led_array.vf = vf;
        comp->props.led_array.max_current = max_current;
        comp->props.led_array.is = led_calc_is_for_vf(vf, comp->props.led_array.n, 0.026);
    }

    // Set default label
    snprintf(comp->label, MAX_LABEL_LEN, "%s%d", info->short_name, comp->id);

    // Determine if component needs voltage variable (voltage sources, inductors)
    comp->needs_voltage_var = (type == COMP_CRYSTAL ||     /* the motional arm's current */
                               type == COMP_DC_VOLTAGE ||
                               type == COMP_AC_VOLTAGE ||
                               type == COMP_ARB_SOURCE ||
                               type == COMP_INDUCTOR ||
                               type == COMP_OPAMP ||
                               type == COMP_OPAMP_FLIPPED ||
                               type == COMP_OPAMP_REAL ||
                               type == COMP_OTA ||            /* internal 2 MHz open-loop bandwidth pole */
                               type == COMP_VCVS || type == COMP_CCVS || /* exact zero-output-impedance MNA branch */
                               type == COMP_UJT ||            /* the emitter, the bar behind it, and its charge */
                               type == COMP_NPN_DARLINGTON || type == COMP_PNP_DARLINGTON ||   /* the node between the two */
                               type == COMP_SQUARE_WAVE ||
                               type == COMP_TRIANGLE_WAVE ||
                               type == COMP_SAWTOOTH_WAVE ||
                               type == COMP_NOISE_SOURCE ||
                               type == COMP_CLOCK ||
                               type == COMP_VADC_SOURCE ||
                               type == COMP_AM_SOURCE ||
                               type == COMP_FM_SOURCE ||
                               type == COMP_BATTERY ||
                               type == COMP_PULSE_SOURCE ||
                               type == COMP_PWM_SOURCE ||
                               /* Both of these have had a complete, correct stamp all along and
                                  neither was ever given a row to put it in. Left off this list,
                                  voltage_var_idx stays 0 and the stamp writes into row
                                  num_nodes + 0 - the first voltage source's current equation -
                                  so two elements share one row, the solve still converges, and
                                  the wrong answer appears somewhere else in the circuit.
                                  tools/stamp_wiring.py now reads this list against the stamp
                                  switch so a part cannot be added to one and not the other. */
                               type == COMP_PWL_SOURCE ||
                               type == COMP_EXPR_SOURCE ||
                               type == COMP_TRANSFORMER ||
                               type == COMP_TRANSFORMER_CT ||
                               type == COMP_TLINE ||
                               type == COMP_SOURCE_3PH);

    // Initialize thermal state for components that can fail
    comp->thermal.temperature = 25.0;           // Room temperature
    comp->thermal.ambient_temperature = 25.0;
    comp->thermal.power_dissipated = 0.0;
    comp->thermal.damage = 0.0;
    comp->thermal.damage_threshold = 1.5;       // Start damage at 150% power rating
    comp->thermal.failure_time = -1.0;
    comp->thermal.failed = false;
    comp->thermal.smoke_active = false;
    comp->thermal.num_smoke = 0;

    // Component-specific thermal parameters
    switch (comp->type) {       // not `type`: a load of any size is a resistor by now
        case COMP_RESISTOR:
            comp->thermal.max_temperature = comp->props.resistor.high_power ? 0.0 : 155.0;   // HP loads: no thermal limit
            comp->thermal.thermal_mass = 0.1;        // Small thermal mass
            comp->thermal.thermal_resistance = 100.0; // °C/W to ambient
            break;
        case COMP_NPN_BJT: case COMP_NPN_DARLINGTON:
        case COMP_PNP_BJT: case COMP_PNP_DARLINGTON:
            comp->thermal.max_temperature = 150.0;   // Junction temp limit
            comp->thermal.thermal_mass = 0.05;
            comp->thermal.thermal_resistance = 200.0;
            break;
        case COMP_UJT:                               // 300 mW at 25 C, 3 mW less for each degree above
            comp->thermal.max_temperature = 125.0;
            comp->thermal.thermal_mass = 0.05;
            comp->thermal.thermal_resistance = 333.0;
            break;
        case COMP_NMOS:
        case COMP_PMOS:
        case COMP_MOS_BSIM3:
            comp->thermal.max_temperature = 175.0;
            comp->thermal.thermal_mass = 0.05;
            comp->thermal.thermal_resistance = 150.0;
            break;
        case COMP_CAPACITOR:
        case COMP_CAPACITOR_ELEC:
            comp->thermal.max_temperature = 105.0;   // Electrolytic cap limit
            comp->thermal.thermal_mass = 0.2;
            comp->thermal.thermal_resistance = 80.0;
            break;
        case COMP_LED:
            comp->thermal.max_temperature = 100.0;
            comp->thermal.thermal_mass = 0.02;
            comp->thermal.thermal_resistance = 250.0;
            break;
        default:
            comp->thermal.max_temperature = 150.0;
            comp->thermal.thermal_mass = 0.1;
            comp->thermal.thermal_resistance = 100.0;
            break;
    }

    /* A pack's nominal voltage, capacity, cutoff and internal resistance all follow from what it
       is made of and how it is wired, so they are derived here rather than trusted from the
       defaults table - which keeps them consistent the moment anything changes them. */
    if (type == COMP_BATTERY) component_battery_refresh(comp);

    return comp;
}

void component_update_led_color(Component *comp) {
    if (!comp) return;

    if (comp->type == COMP_LED) {
        // Clamp color to valid range
        if (comp->props.led.color < 0 || comp->props.led.color >= LED_COLOR_COUNT) {
            comp->props.led.color = LED_COLOR_RED;
        }

        double vf, max_current, wavelength;
        led_get_color_params(comp->props.led.color, &vf, &max_current, &wavelength);
        comp->props.led.vf = vf;
        comp->props.led.max_current = max_current;
        comp->props.led.wavelength = wavelength;
        comp->props.led.is = led_calc_is_for_vf(vf, comp->props.led.n, comp->props.led.vt);
    } else if (comp->type == COMP_LED_ARRAY) {
        // Clamp color to valid range
        if (comp->props.led_array.color < 0 || comp->props.led_array.color >= LED_COLOR_COUNT) {
            comp->props.led_array.color = LED_COLOR_RED;
        }

        double vf, max_current, wavelength;
        led_get_color_params(comp->props.led_array.color, &vf, &max_current, &wavelength);
        comp->props.led_array.vf = vf;
        comp->props.led_array.max_current = max_current;
        comp->props.led_array.is = led_calc_is_for_vf(vf, comp->props.led_array.n, 0.026);
    }
}

/* Release a block's instance copies WITHOUT freeing the component itself - the nested ones
   live inside an array, so component_free()'s free(comp) would be freeing an array element. */
void subcircuit_release_instance(Component *comp) {
    if (!comp || comp->type != COMP_SUBCIRCUIT || !comp->props.subcircuit.inst_data) return;
    Component *inner = (Component *)comp->props.subcircuit.inst_data;
    for (int i = 0; i < comp->props.subcircuit.inst_count; i++) {
        subcircuit_release_instance(&inner[i]);          /* frees the tree, not the array */
        delay_line_release(&inner[i]);
    }
    free(comp->props.subcircuit.inst_data);
    comp->props.subcircuit.inst_data = NULL;
    comp->props.subcircuit.inst_count = 0;
    comp->props.subcircuit.inst_def_id = 0;
}

/* The delay line carries a history buffer, because its whole model is "what the far end
   launched one delay ago". It is the only component with a heap allocation of its own besides
   a subcircuit instance, so it gets the same treatment: allocated on create, freed on free,
   and a clone starts with its own empty one rather than sharing. */
#define DELAY_LINE_CAP 8192

static void delay_line_alloc(Component *comp) {
    if (!comp || comp->type != COMP_DELAY_LINE) return;
    comp->props.delay_line.hist = calloc(2 * DELAY_LINE_CAP, sizeof(double));
    comp->props.delay_line.hist_t = calloc(DELAY_LINE_CAP, sizeof(double));
    comp->props.delay_line.cap = comp->props.delay_line.hist && comp->props.delay_line.hist_t
                                 ? DELAY_LINE_CAP : 0;
    comp->props.delay_line.head = 0;
    comp->props.delay_line.count = 0;
}

static void delay_line_release(Component *comp) {
    if (!comp || comp->type != COMP_DELAY_LINE) return;
    free(comp->props.delay_line.hist);
    free(comp->props.delay_line.hist_t);
    comp->props.delay_line.hist = NULL;
    comp->props.delay_line.hist_t = NULL;
    comp->props.delay_line.cap = comp->props.delay_line.head = comp->props.delay_line.count = 0;
}

typedef struct { double excess, junction, slope; } TunnelFit;
static bool tunnel_fit(const Component *c, TunnelFit *fit);

void component_adopt_props(Component *comp, const ComponentProps *p) {
    if (!comp || !p) return;
    /* Props are a plain union, so copying one wholesale over a live component also copies any
       pointer inside it. A delay line owns two heap buffers that way. Loading a file used to
       do exactly this: the component's own buffers leaked and it inherited the addresses the
       *saving* process had, which are then freed a second time when both circuits go away -
       a double free that took the whole run down two templates later. Copy the values, keep
       the buffers this component already owns. */
    double *hist = NULL, *hist_t = NULL;
    int cap = 0, head = 0, count = 0;
    if (comp->type == COMP_DELAY_LINE) {
        hist = comp->props.delay_line.hist;
        hist_t = comp->props.delay_line.hist_t;
        cap = comp->props.delay_line.cap;
        head = comp->props.delay_line.head;
        count = comp->props.delay_line.count;
    }
    comp->props = *p;
    if (comp->type == COMP_LOGIC_CELL &&
        !component_cell_become(comp, comp->props.logic_cell.kind, comp->props.logic_cell.inputs)) {
        /* A cell has two more pins than inputs. A file that gives it a kind or inputs it cannot have
           gets the cell as it is made. */
        comp->props = component_get_info(COMP_LOGIC_CELL)->default_props;
        component_cell_become(comp, comp->props.logic_cell.kind, comp->props.logic_cell.inputs);
    }
    if (comp->type == COMP_INDUCTOR && !(comp->props.inductor.sat_floor > 0 &&
                                        comp->props.inductor.sat_floor < 0.7)) {
        /* Older files had no saturation curve. Their untouched 1 A
           placeholder must not saturate a DCR-only winding on reload.
           New files carry a positive floor even for an explicit 1 A. */
        if (comp->props.inductor.i_sat == 1.0) comp->props.inductor.i_sat = 0;
        comp->props.inductor.sat_floor = 0.1;
    }
    /* Older files did not say which parts have no heat limit. A resistor that is wire, or a load of any size, does by
       its rating, and one that got the limit of a quarter watt back burned through. */
    if (comp->type == COMP_RESISTOR && (comp->props.resistor.high_power || comp->props.resistor.power_rating >= 1e11))
        comp->thermal.max_temperature = 0;
    if (comp->type == COMP_VARACTOR) {
        /* Older files have Cjo but no junction potential or grading.
           A valid Vj distinguishes an intentional m=0 from those files. */
        const ComponentProps *defaults = &component_get_info(COMP_VARACTOR)->default_props;
        if (!(comp->props.diode.vj > 0) || !isfinite(comp->props.diode.vj)) {
            comp->props.diode.vj = defaults->diode.vj;
            comp->props.diode.grading = defaults->diode.grading;
            comp->props.diode.ideal = false;
        }
        if (!(comp->props.diode.grading >= 0 && comp->props.diode.grading < 1))
            comp->props.diode.grading = defaults->diode.grading;
        if (!(comp->props.diode.cjo > 0 && comp->props.diode.cjo <= 1e-3))
            comp->props.diode.cjo = defaults->diode.cjo;
        comp->varactor_cap = 0;
    }
    if (comp->type == COMP_ZENER) {
        if (!(comp->props.zener.iz_test > 0))
            comp->props.zener.iz_test = component_get_info(COMP_ZENER)->default_props.zener.iz_test;
        if (!strcmp(comp->part, "1N4733A") && fabs(comp->props.zener.iz_test - 5e-3) < 1e-9 &&
            fabs(comp->props.zener.vz - 5.1) < 1e-6 && fabs(comp->props.zener.rz - 7.0) < 1e-6)
            comp->props.zener.iz_test = 49e-3;
    }
    /* Older photodiodes had no light current and older tunnel diodes no peak. They become the ones of today, with the
       mode, the breakdown and the capacitance that were set on them. */
    if (comp->type == COMP_PHOTODIODE && !(comp->props.diode.tnom > 0)) {
        const ComponentProps was = comp->props;
        comp->props = component_get_info(COMP_PHOTODIODE)->default_props;
        comp->props.diode.ideal = was.diode.ideal;
        if (was.diode.bv > 0) component_set_breakdown(comp, was.diode.bv);
        if (was.diode.cjo > 0) comp->props.diode.cjo = was.diode.cjo;
    }
    /* Older unijunctions, OTAs and PLLs had no model, and nothing to set. */
    if ((comp->type == COMP_UJT && !(comp->props.ujt.eta > 0 && comp->props.ujt.eta < 1 && comp->props.ujt.rbb > 0)) ||
        (comp->type == COMP_OTA && !(comp->props.opamp.vmin < comp->props.opamp.vmax)) ||
        (comp->type == COMP_PLL && !(comp->props.pll.fmin < comp->props.pll.fmax && comp->props.pll.vdd > 0 && comp->props.pll.fn > 0)))
        comp->props = component_get_info(comp->type)->default_props;
    /* Older real op-amps settled at a rate that hung on the step. */
    if (comp->type == COMP_OPAMP_REAL) comp->props.opamp.trapezoidal = true;
    /* Older Darlingtons were one transistor, and had no row in Properties. */
    if (component_is_darlington(comp->type) && !(comp->props.bjt.tnom > 0))
        comp->props = component_get_info(comp->type)->default_props;
    /* The PNP pair had no rating for a while, and was then taken for one in a TO-92. */
    if (comp->type == COMP_PNP_DARLINGTON && comp->props.bjt.power_rating == 0)
        comp->props.bjt.power_rating = component_get_info(comp->type)->default_props.bjt.power_rating;
    TunnelFit fit;
    if (comp->type == COMP_TUNNEL_DIODE && !tunnel_fit(comp, &fit)) {
        const double cjo = comp->props.diode.cjo;
        comp->props = component_get_info(COMP_TUNNEL_DIODE)->default_props;
        if (cjo > 0) comp->props.diode.cjo = cjo;
    }
    /* Older SPI registers saved an empty union and always drove Q through 10 ohms. */
    if (comp->type == COMP_SHIFT8 &&
        !(comp->props.logic_gate.r_out >= 1e-6 && comp->props.logic_gate.r_out <= 1e9))
        comp->props.logic_gate.r_out = component_get_info(COMP_SHIFT8)->default_props.logic_gate.r_out;
    if (comp->type == COMP_DELAY_LINE) {
        comp->props.delay_line.hist = hist;
        comp->props.delay_line.hist_t = hist_t;
        comp->props.delay_line.cap = cap;
        comp->props.delay_line.head = head;
        comp->props.delay_line.count = count;
    }
    if (comp->type == COMP_SUBCIRCUIT) {
        /* The other one that owns memory through the union. It is rebuilt from the definition
           on the next solve, so start it empty rather than pointing at whatever the array was
           at in the process that wrote the file. */
        comp->props.subcircuit.inst_data = NULL;
        comp->props.subcircuit.inst_count = 0;
        comp->props.subcircuit.inst_def_id = 0;
    }
    if (comp->type == COMP_ARB_SOURCE) {
        /* Not a pointer, but the same kind of trust: an index into a fixed set of tables, read
           straight out of a file. Out of range it names no table, and the value readout would
           print it. Bring it back inside. */
        int tbl = comp->props.arb_source.table;
        if (tbl < 0 || tbl >= ARB_TABLES) comp->props.arb_source.table = 0;
    }
}

void component_free(Component *comp) {
    subcircuit_release_instance(comp);
    delay_line_release(comp);
    free(comp);
}

Component *component_clone(Component *comp) {
    if (!comp) return NULL;

    Component *clone = malloc(sizeof(Component));
    if (!clone) return NULL;

    memcpy(clone, comp, sizeof(Component));
    clone->id = next_component_id++;
    clone->selected = false;
    clone->highlighted = false;
    component_disown(clone);
    delay_line_alloc(clone);    /* its own history, not the original's */

    // Clear node connections
    for (int i = 0; i < MAX_TERMINALS; i++) {
        clone->node_ids[i] = 0;
    }

    return clone;
}

void component_rotate(Component *comp) {
    if (comp) {
        comp->rotation = (comp->rotation + 90) % 360;
    }
}

void component_turn(float dx, float dy, int rotation, float *x, float *y) {
    rotation = (rotation % 360 + 360) % 360;
    switch (rotation) {             /* exact where it can be: a cosine would be off by a hair */
        case 0:   *x = dx;                *y = dy;                break;
        case 45:  *x = .75f * (dx - dy);  *y = .75f * (dx + dy);  break;
        case 90:  *x = -dy;               *y = dx;                break;
        case 135: *x = -.75f * (dx + dy); *y = .75f * (dx - dy);  break;
        case 180: *x = -dx;               *y = -dy;               break;
        case 225: *x = .75f * (dy - dx);  *y = -.75f * (dx + dy); break;
        case 270: *x = dy;                *y = -dx;               break;
        case 315: *x = .75f * (dx + dy);  *y = .75f * (dy - dx);  break;
        default: {
            double rad = rotation * M_PI / 180.0;
            *x = (float)(dx * cos(rad) - dy * sin(rad));
            *y = (float)(dx * sin(rad) + dy * cos(rad));
        }
    }
}

void component_get_terminal_pos(Component *comp, int terminal_idx, float *x, float *y) {
    if (!comp || terminal_idx < 0 || terminal_idx >= comp->num_terminals) {
        *x = 0; *y = 0;
        return;
    }

    const ComponentTypeInfo *info = component_symbol_info(comp);
    float dx, dy;

    // Special handling for subcircuits - calculate from definition's pin positions
    if (comp->type == COMP_SUBCIRCUIT) {
        // Find the subcircuit definition
        SubCircuitDef *def = NULL;
        for (int i = 0; i < g_subcircuit_library.count; i++) {
            if (g_subcircuit_library.defs[i].id == comp->props.subcircuit.def_id) {
                def = &g_subcircuit_library.defs[i];
                break;
            }
        }

        if (def && terminal_idx < def->num_pins) {
            SubCircuitPin *pin = &def->pins[terminal_idx];
            // Use the definition's actual block size, not the default ComponentTypeInfo size
            float half_w = def->block_width / 2.0f;
            float half_h = def->block_height / 2.0f;

            switch (pin->side) {
                case 0:  // Left
                    dx = -half_w - 10;
                    dy = -half_h + 20 + pin->position * 20;
                    break;
                case 1:  // Right
                    dx = half_w + 10;
                    dy = -half_h + 20 + pin->position * 20;
                    break;
                case 2:  // Top
                    dx = -half_w + 20 + pin->position * 20;
                    dy = -half_h - 10;
                    break;
                case 3:  // Bottom
                    dx = -half_w + 20 + pin->position * 20;
                    dy = half_h + 10;
                    break;
                default:
                    dx = info->terminals[terminal_idx].dx;
                    dy = info->terminals[terminal_idx].dy;
                    break;
            }
        } else {
            // Fallback to default terminal positions
            dx = info->terminals[terminal_idx].dx;
            dy = info->terminals[terminal_idx].dy;
        }
    } else if (comp->type == COMP_VA || comp->type == COMP_LOGIC_CELL) {
        va_pin_place(comp->num_terminals, terminal_idx, &dx, &dy);
    } else {
        int pin = terminal_idx;
        if (comp->type == COMP_COUNTER) {
            if (pin >= 2 && pin <= 5)
                pin = 2 + component_bcd_row(pin - 2, comp->props.counter.top_bit);
            else if (comp->props.counter.cascade_pins && (pin == 0 || pin == 6))
                pin = 6 - pin;
        } else if (comp->type == COMP_BCD_DECODER && pin < 4) {
            pin = component_bcd_row(pin, comp->props.bcd_decoder.top_bit);
        }
        dx = info->terminals[pin].dx;
        dy = info->terminals[pin].dy;
    }

    if ((comp->type == COMP_PMOS || comp->type == COMP_NMOS) && comp->props.mosfet.source_on_top)
        dy = -dy;

    float rx, ry;
    component_turn(dx, dy, comp->rotation, &rx, &ry);

    // Round to grid to ensure proper alignment
    *x = (float)snap_to_grid(comp->x + rx);
    *y = (float)snap_to_grid(comp->y + ry);
}

bool component_contains_point(Component *comp, float px, float py) {
    if (!comp) return false;

    const ComponentTypeInfo *info = component_symbol_info(comp);

    // Transform point to component local coordinates
    double rad = -comp->rotation * M_PI / 180.0;
    double cos_r = cos(rad);
    double sin_r = sin(rad);

    float dx = px - comp->x;
    float dy = py - comp->y;

    float local_x = dx * cos_r - dy * sin_r;
    float local_y = dx * sin_r + dy * cos_r;

    float half_w = info->width / 2 + 5;
    float half_h = info->height / 2 + 5;
    if (subcircuit_size(comp, &half_w, &half_h)) half_w = half_w / 2 + 5, half_h = half_h / 2 + 5;
    if (comp->type == COMP_VA || comp->type == COMP_LOGIC_CELL) {
        float side, top, low;
        va_pin_place(comp->num_terminals, 0, &side, &top);
        va_pin_place(comp->num_terminals, (comp->num_terminals + 1) / 2 - 1, &side, &low);
        half_h = (low - top) / 2 + 15;
        local_y -= (low + top) / 2;
    }

    return (fabs(local_x) <= half_w && fabs(local_y) <= half_h);
}

int component_get_terminal_at(Component *comp, float px, float py, float threshold) {
    if (!comp) return -1;

    for (int i = 0; i < comp->num_terminals; i++) {
        float tx, ty;
        component_get_terminal_pos(comp, i, &tx, &ty);

        float dx = px - tx;
        float dy = py - ty;
        if (sqrt(dx*dx + dy*dy) <= threshold) {
            return i;
        }
    }

    return -1;
}

// Stamping helper macros
#define STAMP_CONDUCTANCE(n1, n2, g) do { \
    if ((n1) > 0) matrix_add(A, (n1)-1, (n1)-1, (g)); \
    if ((n2) > 0) matrix_add(A, (n2)-1, (n2)-1, (g)); \
    if ((n1) > 0 && (n2) > 0) { \
        matrix_add(A, (n1)-1, (n2)-1, -(g)); \
        matrix_add(A, (n2)-1, (n1)-1, -(g)); \
    } \
} while(0)

// Calculate sweep value at given time
double sweep_get_value(const SweepConfig *sweep, double base_value, double time) {
    if (!sweep || !sweep->enabled || sweep->sweep_time <= 0) {
        return base_value;
    }

    double progress;
    if (sweep->repeat) {
        // Repeating sweep
        if (sweep->bidirectional) {
            // Triangle pattern: 0->1->0->1->...
            double cycle_time = sweep->sweep_time * 2.0;
            double t_in_cycle = fmod(time, cycle_time);
            if (t_in_cycle < sweep->sweep_time) {
                progress = t_in_cycle / sweep->sweep_time;
            } else {
                progress = 1.0 - (t_in_cycle - sweep->sweep_time) / sweep->sweep_time;
            }
        } else {
            // Sawtooth pattern: 0->1, 0->1, ...
            progress = fmod(time, sweep->sweep_time) / sweep->sweep_time;
        }
    } else {
        // One-shot sweep
        if (time >= sweep->sweep_time) {
            if (sweep->bidirectional) {
                return base_value;  // Return to start
            }
            return sweep->end_value;  // Hold at end
        }
        progress = time / sweep->sweep_time;
        if (sweep->bidirectional && time >= sweep->sweep_time / 2.0) {
            progress = 1.0 - (time - sweep->sweep_time / 2.0) / (sweep->sweep_time / 2.0);
        }
    }

    double result;
    switch (sweep->mode) {
        case SWEEP_LINEAR:
            result = sweep->start_value + progress * (sweep->end_value - sweep->start_value);
            break;

        case SWEEP_LOG:
            // Logarithmic sweep (useful for frequency)
            if (sweep->start_value > 0 && sweep->end_value > 0) {
                double log_start = log10(sweep->start_value);
                double log_end = log10(sweep->end_value);
                result = pow(10.0, log_start + progress * (log_end - log_start));
            } else {
                result = sweep->start_value + progress * (sweep->end_value - sweep->start_value);
            }
            break;

        case SWEEP_STEP: {
            // Stepped discrete values
            int num_steps = (sweep->num_steps > 1) ? sweep->num_steps : 2;
            int step_idx = (int)(progress * num_steps);
            if (step_idx >= num_steps) step_idx = num_steps - 1;
            double step_size = (sweep->end_value - sweep->start_value) / (num_steps - 1);
            result = sweep->start_value + step_idx * step_size;
            break;
        }

        default:
            result = base_value;
            break;
    }

    return result;
}

/* The class AB fit identifies the LM741, including older saved parts.
   Keep the separate two-point swing preset independent of this fit. */
bool component_lm741_self_heating(const Component *c) {
    return component_is_opamp(c->type) &&
           !c->props.opamp.ideal && c->props.opamp.crossover_i > 0 &&
           c->thermal.max_temperature > 0;
}

/* Approximate normalized slopes from Fairchild LM741 Rev 2, Figs.
   3, 6, 7 and 10 at +/-15 V. Use the junction as a proxy for the
   temperature of a uniformly warmed part. Hold the electrical fit
   at the endpoints of the short-circuit plot, even if Tj goes higher. */
static const double lm741_limit_tc = -.00345;

void component_lm741_set_limit_tc(Component *c, double coefficient) {
    c->props.opamp.limit_tc_delta = coefficient - lm741_limit_tc;
}

static double lm741_delta(const Component *c, const DeviceHistory *hist) {
    if (c->props.opamp.crossover_i <= 0) return 0;
    double rise = hist && component_lm741_self_heating(c) ? hist->junction_rise : 0;
    return CLAMP(g_environment.temperature + rise, 0, 70) - 25;
}

/* The properties panel uses the latest temperature. A read-only
   restamp needs the temperature at the beginning of that step. */
static void opamp_limits_at(const Component *c, double delta, double *source, double *sink) {
    *source = c->props.opamp.i_source;
    *sink = c->props.opamp.i_sink;
    if (delta != 0) {
        double scale = 1 + (lm741_limit_tc + c->props.opamp.limit_tc_delta) * delta;
        *source *= scale;
        *sink *= scale;
    }
    double low = c->props.opamp.i_short_1v8;
    if (low > 0) {
        double span = c->props.opamp.vmax - c->props.opamp.vmin;
        double t = CLAMP((span - 1.8) / (5.5 - 1.8), 0.0, 1.0);
        *source = low + t * (*source - low);
        *sink = low + t * (*sink - low);
    }
}

void component_opamp_limits(const Component *c, double *source, double *sink) {
    opamp_limits_at(c, lm741_delta(c, &c->history), source, sink);
}

/* Only the voltage dropped inside the output stage heats the package.
   The implicit rails supply quiescent current even with the pin open.
   DC starts at ambient. Advance one exact constant-power interval on
   acceptance, including when overload recovery is disabled. */
static void lm741_accept_heat(Component *c, double delta, double pin, double amps, double dt) {
    double hi = c->props.opamp.vmax, lo = c->props.opamp.vmin;
    double iq = c->props.opamp.iq > 0 ? c->props.opamp.iq : .0017;
    double rail = amps >= 0 ? hi : lo;
    double power = (hi - lo) * iq * (1 - .002 * delta) + larger(0, (rail - pin) * amps);
    ThermalPole package = c->props.opamp.package;
    /* TI PDIP RthetaJA. The default heat capacity is an estimate.
       Zero fields in older saved parts also select these defaults. */
    double r = package.r > 0 ? package.r : 100;
    double mass = package.c > 0 ? package.c : .1;
    double rise = dt > 0 ? c->history.junction_rise : 0;
    rise += (r * power - rise) * -expm1(-dt / (r * mass));
    c->history.junction_rise = rise;
    c->thermal.ambient_temperature = g_environment.temperature;
    c->thermal.power_dissipated = power;
    c->thermal.temperature = g_environment.temperature + rise;
    c->thermal.thermal_resistance = r;
    c->thermal.thermal_mass = mass;
}

static void stamp_junction_cap(Component *comp, Matrix *A, Vector *b, int k, const int *n,
                               double cjo, double dt);

/* ------------------------------------------------------------------------------------
   Real op-amp: one-pole roll-off, slew rate and rails, all imposed inside the solve.

     tau dVout/dt + Vout = A (V+ - V-),   tau = A / (2 pi GBW)
   Write x for the internal output before Rout and u for the input command.
   With k = tau/dt, trapezoidal integration gives
     (1 + 2k) x = u + 2k x_prev + (u_prev - x_prev).
   Use backward Euler when under-resolved or leaving a limit, where the
   previous linear slope is invalid and could keep driving a saturated part.

   The output can then only travel SR x dt per step and can never pass a rail, so instead of
   the algebraic saturation test (which assumes V_out = A verr instantly and therefore fires
   the moment the output lags its input at all) the limits are applied to the OUTPUT STATE:
   if the last Newton iterate wants to go past the window [prev - SR dt, prev + SR dt] clipped
   to the rails, the output is stamped as a source sitting on that edge. The choice latches for
   the rest of the solve so Newton cannot oscillate between the free and pinned stamps.

   Ideal mode uses the algebraic VCVS with rail hysteresis. In real
   mode DC retains the input errors, output stage and rail limits. */

static void opamp_rails(const Component *comp, double *lo, double *hi) {
    *hi = comp->props.opamp.vmax;
    *lo = comp->props.opamp.vmin;
    if (comp->props.opamp.head_hi > 0 || comp->props.opamp.head_lo > 0) {
        *hi -= comp->props.opamp.head_hi;
        *lo += comp->props.opamp.head_lo;
    } else if (*hi - *lo > 6 && !comp->props.opamp.rail_to_rail) {
        *hi -= 1.5;
        *lo += 1.5;
    }
}

/* Approximate TI SLOA277B Fig. 6-1 (30 V supply, 200 mV overdrive).
   The stored delay is set by V+ during the low-rail overload. Hold
   the endpoints outside the plotted range, without extrapolating. */
static double lm358_low_recovery(double vplus) {
    static const double us[] = {1.5, 12.5, 23, 34.5, 46, 59, 73.5, 93};
    double x = CLAMP(vplus / 4, 0, 7);
    int i = (int)smaller(x, 6);
    return 1e-6 * (us[i] + (x-i)*(us[i+1]-us[i]));
}

/* MCP6001, sustained saturation at 25 C. Approximate the intercept and
   slope separately from a large-signal release toward mid-supply.
   Clamp to the fitted supply range. These are typical model estimates. */
static double mcp6001_release(double supply, bool low, bool slew) {
    double v = CLAMP(supply, 1.8, 5.5);
    if (slew) return low ? .447 + .032*v : .615 + .0215*v;
    if (!low) return (27.5 - .045*v)*1e-6;
    /* Reciprocal of the low-rail delay is nearly linear with supply. */
    double x = v-1.8;
    return 1e-6 / (.03153 + x*(.003 + .000102*x));
}

/* Approximate the slower headroom change with one lag at the unity
   gain time constant. Backward Euler gives drop = offset + r*Ibranch.
   The output resistance at the pin remains instantaneous. At DC the
   two resistances sum to the slope fitted from the swing limits. */
typedef struct { double offset, r; } SwingLoad;

static SwingLoad opamp_swing_load(const Component *c, const DeviceHistory *hist, double dt) {
    if (c->props.opamp.swing_r <= 0) return (SwingLoad){0};
    double x = 2 * M_PI * c->props.opamp.gbw * dt;
    double weight = dt > 0 ? x / (1 + x) : 1;
    return (SwingLoad){(1 - weight) * hist->swing_drop, weight * c->props.opamp.swing_r};
}

/* Only an outward command at an internal rail stores overload.
   A slew-limited ramp or a loaded output pin alone does not. At DC use
   the settled state. Short visits cannot store more than their duration. */
void component_opamp_accept(Component *c, const Vector *solution, const int *map, int nn, double dt) {
    if (!component_is_opamp(c->type)) return;
    double limit = c->props.opamp.recovery;
    if (c->props.opamp.ideal || c->voltage_var_idx < 0) return;
    int branch = nn + c->voltage_var_idx;
    if (c->props.opamp.swing_r > 0) {
        SwingLoad load = opamp_swing_load(c, &c->history, dt);
        c->history.swing_drop = load.offset + load.r * vector_get(solution, branch);
    }
    bool recover = limit > 0 || c->props.opamp.separate_low || c->props.opamp.recovery_cm;
    bool heat = component_lm741_self_heating(c);
    if (!recover && !heat) return;
    double pin[3], lo, hi;
    for (int j = 0; j < 3; ++j) {
        int node = c->node_ids[j];
        if (map && node > 0) node = map[node];
        pin[j] = node > 0 ? vector_get(solution, node-1) : 0;
    }
    double delta = lm741_delta(c, dt > 0 ? &c->history : NULL);
    if (heat) lm741_accept_heat(c, delta, pin[2], -vector_get(solution, branch), dt);
    if (!recover) return;
    bool limited = c->props.opamp.i_source > 0 || c->props.opamp.i_sink > 0;
    double drive = limited ? vector_get(solution, branch+1)
                           : pin[2] - larger(0, c->props.opamp.r_out) * vector_get(solution, branch);
    int plus = c->type == COMP_OPAMP_FLIPPED ? 0 : 1;
    int p2_row = c->props.opamp.f_p2 > 0 ? branch + (limited ? 2 : 1) : -1;
    double vdiff = pin[plus] - pin[1-plus] - (dt > 0 && p2_row >= 0 ? vector_get(solution, p2_row) : 0);
    double error = vdiff + c->props.opamp.voffset + delta * c->props.opamp.offset_tc;
    if (c->props.opamp.cmrr > 0) error += .5 * (pin[0]+pin[1]) / pow(10, c->props.opamp.cmrr/20);
    double command = error * c->props.opamp.gain;
    opamp_rails(c, &lo, &hi);
    double drop = c->history.swing_drop;
    hi += smaller(0, drop);
    lo += larger(0, drop);
    /* Scale stored charge with excess differential voltage. A follower
       resting a few mV below its swing limit is barely overloaded.
       The nominal storage knee is 100 mV unless specified. */
    double excess = 0;
    if (hi > lo && drive >= hi-1e-8 && command > hi) excess = command-hi;
    if (hi > lo && drive <= lo+1e-8 && command < lo) {
        excess = lo-command;
        if (c->props.opamp.recovery_cm)
            limit = lm358_low_recovery(pin[plus] - c->props.opamp.vmin);
        else if (c->props.opamp.separate_low)
            limit = c->props.opamp.recovery_low;
    }
    if (c->props.opamp.recovery_supply)
        limit = mcp6001_release(c->props.opamp.vmax-c->props.opamp.vmin, command < lo, false);
    double knee = c->props.opamp.recovery_knee > 0 ? c->props.opamp.recovery_knee : .1;
    double drive_v = excess / c->props.opamp.gain;
    double target = limit * smaller(1, drive_v / knee);
    /* An empirical bounded extension for deep saturation. The nominal
       delay remains the value at the knee. Excess drive eventually
       stops adding charge, even if the input keeps increasing. */
    if (drive_v > knee && c->props.opamp.recovery_span > 0) {
        double x = smaller(1, (drive_v-knee)/c->props.opamp.recovery_span);
        target += (c->props.opamp.recovery_deep-limit) * x*(2-x);
    }
    double old = c->history.hold;
    /* The two LM741 inputs have different overload release delays.
       Interpolate between the two single-ended cases using the share
       of the differential edge on the non-inverting input. Apply once,
       on the first accepted step back from an outward command. */
    if (c->props.opamp.crossover_i > 0 && c->props.opamp.recovery_slew > 0) {
        if (target > 0) {
            c->history.last_plus = pin[plus];
            c->history.last_minus = pin[1-plus];
        } else if (dt > 0 && c->history.overloaded) {
            double dp = pin[plus] - c->history.last_plus;
            double dm = pin[1-plus] - c->history.last_minus;
            if (fabs(dp - dm) > 1e-12)
                old *= 1 - (17.0 / 36.0) * CLAMP(dp / (dp - dm), 0, 1);
        }
        c->history.overloaded = target > 0;
    }
    c->history.hold = dt > 0 ? CLAMP(target, old-dt, old+dt) : target;
    /* End the special release slew when the pole takes over or the
       input reverses. Only accepted steps advance this state. */
    if (target > 0) c->history.release_dir = command < lo ? 1 : -1;
    else if (old <= 0 && c->slew_latch != c->history.release_dir)
        c->history.release_dir = 0;
}

/* The LM741 output has a biased complementary pair in series with
   Rout. Inverting I = Ik*sinh(Vj/Vt) gives a smooth crossover at zero.
   Fit the additional drop near current limit at room temperature.
   Logarithmic softening preserves the initial sinh knee while keeping
   the incremental resistance finite at high current. Use the same
   derivative for the Newton tangent and the small-signal output. */
static double lm741_output_tangent(double amps, double knee, double limit, double delta,
                                   double *resistance) {
    /* Move the soft knee along with the corresponding hard ceiling.
       Moving just the ceiling leaves cold and high-current parts stuck
       on the room-temperature compression curve. */
    const double vt = .0257 * (1 + delta / 298.15);
    const double width = .000981 * (limit > 0 ? limit / .0255 : 1);
    const double scale = 148e-12, bend = 245;
    double x = fabs(amps) / width;
    double ratio = (scale / bend) * sinh(x);
    double drop = vt * asinh(amps / knee) + copysign(bend * log1p(ratio), amps);
    double slope = vt / hypot(amps, knee) + (scale / width) * cosh(x) / (1 + ratio);
    *resistance += slope;
    return drop - amps * slope;
}

static PER_THREAD bool g_run_free;
void component_run_free(bool on) { g_run_free = on; }

/* Which way an op-amp's output goes in this step: free, or as far up or down as its slew rate and its supply let it.

   With positive feedback and a step longer than that feedback takes to act, all three can solve the same step. What
   really happens is told by the start: the output leaves in the direction it is pushed, and nothing stops it before a
   limit. The free answer is then on the wrong side of where the output was, beside a balance it runs away from. So a
   limit is kept only while the output, there, is still pushed beyond it. If it is not, the output is free again: an
   early round of Newton can overshoot by far, before the stage ahead reaches its own limit or a diode in the feedback
   conducts. A free answer beyond a limit that did not hold means the other one. And a free answer that goes against
   the push at the start of the step has to give way to the limit it was pushed to, should that one hold.

   `push` is what drives the output, where Newton is now. The output moves by push / k in a step. */
enum { FAILED_UP = 1, FAILED_DOWN = 2, TRIED_AGAINST = 4, ONE_FAILED = 8, FAILED_ENOUGH = 6 * ONE_FAILED };
static void opamp_choose_way(Component *comp, double out, double prev, double lo, double hi, double k, double push,
                             double push_before, double span, double unsure) {
    int way = comp->slew_latch, tried = comp->slew_tried;
    if (!way) {
        way = out > hi ? 1 : out < lo ? -1 : 0;
        int failed = tried & (FAILED_UP | FAILED_DOWN);
        if (way && failed == (way > 0 ? FAILED_UP : FAILED_DOWN)) way = -way;
        if (!way && !(tried & TRIED_AGAINST) && push_before * (out - prev) < 0 && fabs(out - prev) > 1e-6 * span) {
            way = push_before > 0 ? 1 : -1;
            tried |= TRIED_AGAINST;
        }
    } else if (tried < FAILED_ENOUGH && !(way * (push - k * ((way > 0 ? hi : lo) - prev)) >= -unsure)) {
        tried = (tried | (way > 0 ? FAILED_UP : FAILED_DOWN)) + ONE_FAILED;
        way = 0;
    }
    if (way != comp->slew_latch || tried != comp->slew_tried) g_junction_limited = true;    /* not the last round */
    comp->slew_latch = way;
    comp->slew_tried = tried;
}

/* A lag of first order on the voltage between two pins: tau dv/dt + v = V+ - V-. Its unknown is what it holds back,
   u = V+ - V- - v, which is nothing at rest. So the gain behind it stays on the pins, and it is what decides them.
   With v itself as the unknown, the gain leaves the pins' columns, and in a step of attoseconds their voltages come
   out as differences of numbers 1e20 times larger. `x` holds a solution, and the nets are counted from 1. */
static double lag_volts(const Vector *x, int row, int plus, int minus) {
    return (plus > 0 ? vector_get(x, plus-1) : 0) - (minus > 0 ? vector_get(x, minus-1) : 0) - vector_get(x, row);
}

/* `share` is the part of the slope at the end of the step. Everything in it goes with 1/dt, as the AC analysis needs. */
static void stamp_lag(Matrix *A, Vector *b, int row, int plus, int minus, double tau, double dt, double share) {
    double a = g_stamp_prev_step && dt > 0 ? tau / (share * dt) : 0;
    matrix_add(A, row, row, -(1 + a));
    if (!(a > 0)) return;
    if (plus > 0) matrix_add(A, row, plus-1, a);
    if (minus > 0) matrix_add(A, row, minus-1, -a);
    vector_add(b, row, a * lag_volts(g_stamp_prev_step, row, plus, minus) +
                       (1 - share) / share * vector_get(g_stamp_prev_step, row));
}

static bool opamp_stamp_dynamic(Component *comp, Matrix *A, Vector *b, Vector *prev_solution,
                                int plus_idx, int minus_idx, int out_idx, int volt_idx, double dt) {
    if (!comp) return false;
    double gain = comp->props.opamp.gain, gbw = comp->props.opamp.gbw;
    bool limited = comp->props.opamp.i_source > 0 || comp->props.opamp.i_sink > 0;
    int p2_row = comp->props.opamp.f_p2 > 0 ? volt_idx + (limited ? 2 : 1) : -1;
    if (comp->props.opamp.ideal || gain <= 0 || gbw <= 0) {
        if (limited) matrix_add(A, volt_idx+1, volt_idx+1, 1);
        if (p2_row >= 0) matrix_add(A, p2_row, p2_row, 1);
        return false;
    }
    /* The input errors and the output resistance are there at DC as much as in the transient -
       an offset voltage is exactly what a DC amplifier gets wrong - so the operating point
       uses this path too. Only the pole and the slew limit are transient-only: neither means
       anything without a previous step. */
    bool trans = (g_stamp_prev_step != NULL) && dt > 0;
    if (p2_row >= 0) {
        /* The second pole of the open loop, on the differential input. Its slopes are weighed like the first one's. */
        double turns = 2 * M_PI * comp->props.opamp.f_p2 * dt;
        stamp_lag(A, b, p2_row, plus_idx, minus_idx, 1 / (2 * M_PI * comp->props.opamp.f_p2), dt,
                  !comp->props.opamp.trapezoidal ? 1 : turns > 2 ? 1 - 1 / turns : .5);
    }
    const DeviceHistory *hist = g_stamp_read_only ? &comp->history_solve : &comp->history;
    double delta = lm741_delta(comp, trans ? hist : NULL);
    double offset = comp->props.opamp.voffset + delta * comp->props.opamp.offset_tc;
    double rout = larger(0, comp->props.opamp.r_out);
    if (limited) {
        /* Separate the pole and rail-limited drive from the output pin.
           Its voltage remains a state even when the load is a short. */
        int drive = volt_idx + 2;   // node numbers start at 1
        double vi = prev_solution ? vector_get(prev_solution, drive-1) : 0;
        double vo = prev_solution && out_idx > 0 ? vector_get(prev_solution, out_idx-1) : 0;
        double delivered = prev_solution ? -vector_get(prev_solution, volt_idx) : 0;
        double source_max, sink_max;
        opamp_limits_at(comp, delta, &source_max, &sink_max);
        double intercept = 0;
        double knee = comp->props.opamp.crossover_i;
        if (knee > 0) {
            /* Bound the linearization point even on large Newton trials.
               The current limiter below still sees the original trial. */
            double i = CLAMP(delivered, -sink_max, source_max);
            intercept = lm741_output_tangent(i, knee, i < 0 ? sink_max : source_max, delta, &rout);
        }
        double g = 1 / larger(1e-9, rout);
        double trial = g * (vi - vo - intercept), amps = trial;
        /* A flat current stamp can throw a light load past the opposite
           rail. Require both the last solved branch current and the
           proposed drop to demand the same limit. Otherwise re-solve
           with the finite output slope before switching regions.
           At a fixed point the branch current is exactly the limit. */
        if (source_max > 0 && (g_stamp_read_only || delivered >= source_max * (1 - 1e-9)))
            amps = smaller(amps, source_max);
        if (sink_max > 0 && (g_stamp_read_only || delivered <= -sink_max * (1 - 1e-9)))
            amps = larger(amps, -sink_max);
        /* The LM358's pull-down is weak near the negative supply.
           Above a junction drop a second sink path takes over. Stamp
           dI/dVout on both rows to preserve KCL through the crossover. */
        double weak = comp->props.opamp.weak_sink;
        double over = vo - comp->props.opamp.vmin - .55;
        double sink = weak + g * larger(0, over);
        if (weak > 0 && amps < -sink) {
            amps = -sink;
            if (over > 0 && out_idx > 0) {
                matrix_add(A, out_idx-1, out_idx-1, g);
                matrix_add(A, drive-1, out_idx-1, -g);
                amps += g * vo;
            }
        } else if (amps == trial) {
            STAMP_CONDUCTANCE(drive, out_idx, g);
            amps = -g * intercept;
        }
        vector_add(b, drive-1, -amps);
        if (out_idx > 0) vector_add(b, out_idx-1, amps);
        out_idx = drive;
        rout = 0;
    }

    if (out_idx > 0) {
        matrix_add(A, volt_idx, out_idx-1, 1.0);
        matrix_add(A, out_idx-1, volt_idx, 1.0);
    }

    /* Slew and rail limits constrain the internal drive. Even when
       clamped, the external pin still sees the output resistance. */
    double prev = trans && out_idx > 0 ? vector_get(g_stamp_prev_step, out_idx-1) : 0;
    if (trans) prev -= rout * vector_get(g_stamp_prev_step, volt_idx);
    double hold = trans ? hist->hold : 0;
    double free_dt = dt - hold;
    double k = trans && free_dt > 0 ? (gain / (2.0 * M_PI * gbw)) / free_dt : 0;
    double sr = trans ? comp->props.opamp.slew_rate : 0.0;
    double hi = 1e30, lo = -1e30;
    if (sr > 0) {
        double release = comp->props.opamp.recovery_slew;
        if (hist->release_dir && comp->props.opamp.recovery_supply)
            release = mcp6001_release(comp->props.opamp.vmax-comp->props.opamp.vmin,
                                      hist->release_dir > 0, true);
        double rise = hist->release_dir > 0 && release > 0 ? release : sr;
        double fall = hist->release_dir < 0 && release > 0 ? release : sr;
        hi = prev + rise * 1e6 * free_dt;
        lo = prev - fall * 1e6 * free_dt;
        if (comp->props.opamp.crossover_i > 0 && hist->release_dir && release > 0 && free_dt > 0) {
            /* The compensation capacitor has a finite discharge path
               even at full slew. Integrate dv/dt = +/-SR - v/tau exactly
               for the free part of this step. k = tau/free_dt. */
            double mid = .5 * (comp->props.opamp.vmax + comp->props.opamp.vmin);
            double target = mid + hist->release_dir * release * 1e6 * (k * free_dt);
            double next = prev + (target - prev) * -expm1(-1 / k);
            if (hist->release_dir > 0) hi = next;
            else lo = next;
        }
    }
    double vmax, vmin;
    opamp_rails(comp, &vmin, &vmax);
    /* The branch current is negative when sourcing. At a loaded
       rail, solve Vdrive - r * Ibranch = Vrail + offset in the matrix.
       Use the trial current only to choose the active constraint. */
    SwingLoad load = opamp_swing_load(comp, hist, trans ? dt : 0);
    double drop = load.offset + (prev_solution ? load.r * vector_get(prev_solution, volt_idx) : 0);
    double upper = vmax + smaller(0, drop), lower = vmin + larger(0, drop);
    bool high_rail = vmax > vmin && hi >= upper;
    bool low_rail = vmax > vmin && lo <= lower;
    if (high_rail) hi = upper;
    if (low_rail) lo = lower;

    /* Input-side error sources. These are what decide a DC amplifier's accuracy, and they are
       what the datasheet's front page is about:
         - offset voltage: the input pair is never perfectly matched, so the part behaves as if
           a small battery sat in series with one input;
         - bias current: real inputs draw current, which becomes a voltage error across
           whatever resistance the source presents (and cancels if both sides see the same);
         - CMRR: a common-mode voltage leaks through with gain A / 10^(CMRR_dB/20);
         - input resistance: a finite differential resistance loads the source. */
    double acm = (comp->props.opamp.cmrr > 0) ? gain / pow(10.0, comp->props.opamp.cmrr / 20.0) : 0.0;
    if (trans && (comp->props.opamp.c_diff > 0 || comp->props.opamp.c_cm > 0)) {
        int diff[] = {plus_idx, minus_idx}, plus[] = {plus_idx, 0}, minus[] = {minus_idx, 0};
        stamp_junction_cap(comp, A, b, 0, diff, comp->props.opamp.c_diff, dt);
        stamp_junction_cap(comp, A, b, 1, plus, comp->props.opamp.c_cm, dt);
        stamp_junction_cap(comp, A, b, 2, minus, comp->props.opamp.c_cm, dt);
    }
    double ib = comp->props.opamp.i_bias;
    if (delta != 0) ib *= exp(-.005 * delta);
    if (ib > 0 && comp->props.opamp.i_bias_85 > 0 && comp->props.opamp.i_bias_125 > 0) {
        /* Input leakage spans decades. Interpolate log current and
           hold the end values outside the characterized range. */
        double temp = CLAMP(g_environment.temperature, 25.0, 125.0);
        double mid = comp->props.opamp.i_bias_85;
        ib = temp <= 85 ? ib * pow(mid / ib, (temp - 25) / 60)
                        : mid * pow(comp->props.opamp.i_bias_125 / mid, (temp - 85) / 40);
    }
    if (ib != 0) {
        if (plus_idx > 0)  vector_add(b, plus_idx-1,  -ib);
        if (minus_idx > 0) vector_add(b, minus_idx-1, -ib);
    }
    if (comp->props.opamp.r_in > 0 && comp->props.opamp.r_in < 1e15) {
        double g_in = 1.0 / comp->props.opamp.r_in;
        if (delta != 0) g_in *= exp(-.0095 * delta);
        STAMP_CONDUCTANCE(plus_idx, minus_idx, g_in);
    }

    bool held = trans && free_dt <= dt * 1e-10;
    /* During DC iteration pin an overdriven output in the matrix itself.
       Clipping it after the solve leaves the feedback divider and the
       output branch current at the unconstrained solution. Wait until
       both the last iterate and the commanded voltage hit the same rail. */
    if ((!trans || (held && load.r > 0)) && prev_solution && out_idx > 0 && vmax > vmin) {
        double vp = plus_idx > 0 ? vector_get(prev_solution, plus_idx-1) : 0;
        double vm = minus_idx > 0 ? vector_get(prev_solution, minus_idx-1) : 0;
        double vdiff = trans && p2_row >= 0 ? lag_volts(prev_solution, p2_row, plus_idx, minus_idx) : vp - vm;
        double vo = vector_get(prev_solution, out_idx-1) - rout * vector_get(prev_solution, volt_idx);
        double command = gain * (vdiff + offset) + 0.5 * acm * (vp + vm);
        bool high = command > upper && (held ? hist->release_dir < 0 : g_run_free || vo >= upper - 1e-8);
        bool low = command < lower && (held ? hist->release_dir > 0 : g_run_free || vo <= lower + 1e-8);
        if (high || low) {
            bool loaded = high ? drop < 0 : drop > 0;
            matrix_add(A, volt_idx, volt_idx, -rout - (loaded ? load.r : 0));
            vector_add(b, volt_idx, (high ? vmax : vmin) + (loaded ? load.offset : 0));
            return true;
        }
    }
    /* Once the command turns inward, freeze only the internal drive.
       Pin capacitances and incremental output resistance remain live. */
    if (held) {
        matrix_add(A, volt_idx, volt_idx, -rout);
        vector_add(b, volt_idx, prev);
        return true;
    }
    if (trans && !g_stamp_read_only && prev_solution && out_idx > 0) {
        double push[2], out = 0;
        for (int j = 0; j < 2; j++) {               /* when the step began, and now */
            Vector *x = j ? prev_solution : g_stamp_prev_step;
            double vp = plus_idx > 0 ? vector_get(x, plus_idx-1) : 0, vm = minus_idx > 0 ? vector_get(x, minus_idx-1) : 0;
            double vdiff = p2_row >= 0 ? lag_volts(x, p2_row, plus_idx, minus_idx) : vp - vm;
            out = j ? vector_get(x, out_idx-1) - rout * vector_get(x, volt_idx) : prev;
            push[j] = gain * (vdiff + offset) + acm * (vp + vm) / 2 - out;
        }
        opamp_choose_way(comp, out, prev, lo, hi, k, push[1], push[0], vmax > vmin ? vmax - vmin : 30, 4e-6 * gain);
    }
    if (trans && comp->slew_latch) {
        bool high = comp->slew_latch > 0;
        bool loaded = high ? high_rail && drop < 0 : low_rail && drop > 0;
        matrix_add(A, volt_idx, volt_idx, -rout - (loaded ? load.r : 0));
        vector_add(b, volt_idx, loaded ? (high ? vmax : vmin) + load.offset : (high ? hi : lo));
        return true;
    }
    double history = 0;
    /* Half of each endpoint's slope up to two time constants of a follower, and beyond that as little of the
       old one as it takes for a follower not to swing. Read both endpoints from accepted state, never the
       previous Newton iterate. */
    if (trans && hold == 0 && comp->props.opamp.trapezoidal &&
        (vmax <= vmin || (prev > vmin && prev < vmax))) {
        double vp = plus_idx > 0 ? vector_get(g_stamp_prev_step, plus_idx-1) : 0;
        double vm = minus_idx > 0 ? vector_get(g_stamp_prev_step, minus_idx-1) : 0;
        double vdiff = p2_row >= 0 ? lag_volts(g_stamp_prev_step, p2_row, plus_idx, minus_idx) : vp - vm;
        double error = gain * (vdiff + offset) + acm * (vp + vm) / 2 - prev;
        if (sr <= 0 || fabs(error) < k * dt * sr * 1e6) {
            double x = 2 * M_PI * gbw * dt, theta = x > 2 ? 1 - 1 / x : .5;
            k /= theta;
            history = (1 - theta) / theta * error;
        }
    }
    /* Free response through the series output resistance. */
    if (plus_idx > 0)  matrix_add(A, volt_idx, plus_idx-1,  -(gain + acm / 2.0));
    if (minus_idx > 0) matrix_add(A, volt_idx, minus_idx-1,  (gain - acm / 2.0));
    if (p2_row >= 0)   matrix_add(A, volt_idx, p2_row, gain);
    if (out_idx > 0)   matrix_add(A, volt_idx, out_idx-1,    k);
    /* Output resistance: the aux variable is the current leaving the output node into the
       part, so a negative coefficient here makes the terminal droop as it sources current. */
    if (rout > 0) {
        /* The dominant pole belongs to the internal voltage source. Putting
           Rout inside the pole makes it disappear at high frequency, hiding
           the extra phase lag of a capacitive load. */
        matrix_add(A, volt_idx, volt_idx, -(1 + k) * rout);
    }
    vector_add(b, volt_idx, k * prev + history + gain * offset);
    return true;
}

/* Which op-amps sit on a rail is a puzzle of its own: each choice moves the inputs of the others, and all
   of them choosing at once can go round for ever. When one has changed its mind too often they take turns
   instead, and in each iteration only the first that wants to change does. For amplifiers that hold each
   other steady that always ends (K. G. Murty, "Note on a Bard-type scheme for solving the complementarity
   problem", Opsearch 11, 1974). */
#define RAIL_CHANGES_TOGETHER 4
#define RAIL_CHANGES 24
static PER_THREAD struct { int changes; bool turns, wanted, taken; } g_rails;

/* The rules below, for which rail an op-amp takes, keep Newton from running back and forth between them. They also
   lead it to the balance of an op-amp that feeds itself. Where the search for the operating point lets go of such a
   balance, it holds every output to where it was and takes small steps. There the inputs alone decide. */

void component_solve_begin(void) {
    memset(&g_rails, 0, sizeof g_rails);
    g_junction_limited = g_junctions_free = false;
}

/* A junction follows its nets by a fraction of a volt at a time, which can take a hundred iterations when ideal
   sources force many volts on it. If the nets stand still all the while, it can only end up at the voltage between
   them, and goes there at once. Should that move a net after all, the limits are back in the next iteration. */
bool component_iteration_begin(double moved) {
    g_junctions_free = g_junction_limited && moved < 1e-6;
    g_rails.turns |= g_rails.wanted;
    g_rails.taken = false;
    return g_rails.turns;
}

/* The rail an op-amp takes in this iteration, given the one its inputs ask for. */
static int opamp_choose_rail(Component *comp, int rail) {
    crew_only_one("the count of op-amps at a rail");
    int was = comp->sat_last_rail;
    if (g_rails.turns && rail != was) {
        if (g_rails.taken) rail = was;
        else if (rail * was < 0) rail = 0;
    }
    if (rail == was) return rail;
    /* Let go of a rail and pushed straight back to it, when no other has moved: that is positive feedback,
       in a comparator that has just been told to switch. In between lies only the balance point it can
       never rest at. The answer is the other rail. */
    if (!rail) {
        comp->sat_left = was;
        comp->sat_left_at = g_rails.changes + 1;
    } else if (!was && rail == comp->sat_left && g_rails.changes == comp->sat_left_at) {
        rail = -rail;
        comp->sat_left = 0;
    }
    g_rails.changes++;
    g_rails.taken = true;
    if (++comp->sat_flips >= RAIL_CHANGES_TOGETHER) g_rails.wanted = true;
    return comp->sat_last_rail = rail;
}

static bool opamp_stamp_output(Component *comp, Matrix *A, Vector *b, Vector *prev_solution,
                               int plus_idx, int minus_idx, int out_idx, int volt_idx,
                               double gain, double vmax, double vmin) {
    // Coupling between the auxiliary current variable and the output node
    if (out_idx > 0) {
        matrix_add(A, volt_idx, out_idx-1, 1.0);
        matrix_add(A, out_idx-1, volt_idx, 1.0);
    }

    bool saturated = false, forced_linear = false;
    double rail = 0.0;
    if (prev_solution && vmax > vmin) {
        double vp = (plus_idx > 0)  ? vector_get(prev_solution, plus_idx-1)  : 0.0;
        double vm = (minus_idx > 0) ? vector_get(prev_solution, minus_idx-1) : 0.0;
        double predicted = gain * (vp - vm);
        int choice = predicted >= vmax ? 1 : predicted <= vmin ? -1 : 0;
        if (!g_stamp_read_only && !g_run_free) choice = opamp_choose_rail(comp, choice);
        saturated = choice != 0;
        rail = choice > 0 ? vmax : vmin;
        /* Taking turns has not settled it either. Fall back to a linear stamp that Newton can at least
           creep along. */
        if (comp->sat_flips >= RAIL_CHANGES) { saturated = false; forced_linear = true; }
    }

    if (saturated) {
        // Output pinned to the rail: V_out = rail (no dependence on the inputs)
        vector_add(b, volt_idx, rail);
    } else {
        /* The fall-back above drops the rail stamp, and a plain linear stamp has nothing left
           to keep the output inside the supplies: an opened feedback loop then reports gain
           times the input difference, which for a gain of 1e5 is megavolts out of a part
           running on 15. Lower the gain just enough to land on the rail instead. It stays
           linear, so Newton still has something it can converge on, and the answer stays
           somewhere the op-amp could actually go. Only the fall-back path is touched; a
           normally-behaved op-amp stamps its full gain as before. */
        double g_eff = gain;
        if (forced_linear && prev_solution && vmax > vmin) {
            double vp = (plus_idx > 0)  ? vector_get(prev_solution, plus_idx-1)  : 0.0;
            double vm = (minus_idx > 0) ? vector_get(prev_solution, minus_idx-1) : 0.0;
            double dv = vp - vm;
            if (dv > 1e-12 && gain * dv > vmax)      g_eff = vmax / dv;
            else if (dv < -1e-12 && gain * dv < vmin) g_eff = vmin / dv;
            if (g_eff < 1.0) g_eff = 1.0;
        }
        // Linear region: V_out - gain*V+ + gain*V- = 0
        if (plus_idx > 0)  matrix_add(A, volt_idx, plus_idx-1,  -g_eff);
        if (minus_idx > 0) matrix_add(A, volt_idx, minus_idx-1,  g_eff);
    }
    return saturated;
}

/* Newton limiting for the MOSFET linearisation point.

   A device with a large K - a power MOSFET is several amps per volt squared - can be thrown by
   one linear solve to a V_DS hundreds of volts from anything its load line allows. The square
   law then reports a current in the hundreds of amps, the next iteration answers with a bigger
   overshoot, and Newton settles on a point that satisfies no KCL at all (the drain of a 2N7000
   switching a 100 ohm load came out at -42 V). SPICE limits how far the linearisation point may
   move per iteration; this is the same idea in its simplest useful form. It cannot change where
   Newton converges - the fixed point is unchanged - only how it gets there. */
static double mos_limit(double vnew, double vold) {
    if (g_junctions_free) return vnew;
    double step = 2.0 + 0.5 * fabs(vold);
    vnew = CLAMP(vnew, vold - step, vold + step);
    /* The slope past the knee says nothing about the other side of zero. A steep channel would be
       thrown back and forth across it for ever. */
    if (vold > 0) return larger(vnew, -.5);
    if (vold < 0) return smaller(vnew, .5);
    return vnew;
}

/* Intrinsic Meyer gate capacitances in fractions of total oxide
   capacitance, to the source, the drain and the body. With no phi the
   channel appears within GATE_FADE of the threshold, and what the body
   has below it is the caller's. */
#define GATE_FADE .01
static void mos_gate_partition(double vgs, double vds, double threshold, double phi,
                               double *gs, double *gd, double *gb) {
    double overdrive = vgs - smaller(0, vds) - threshold;
    double body = phi > 0 ? CLAMP(-overdrive / phi, 0.0, 1.0) : 0.0;
    *gb = body;
    *gs = *gd = 0;
    // Accumulation charges the oxide even with no conducting channel.
    double inversion = phi > 0 ? larger(0, 1.0 - 2.0 * body) : CLAMP(.5 + .5 * overdrive / GATE_FADE, 0, 1);
    if (inversion <= 0) return;
    // Share the channel equally at zero Vds, then pinch off at the drain.
    // A thermal voltage keeps the partition finite near threshold.
    double sat = larger(overdrive, 0.025);
    double delta = larger(0, sat - fabs(vds));
    double fs = delta / (sat + delta), fd = sat / (sat + delta);
    double cs = (2.0 / 3.0) * inversion * (1.0 - fs * fs);
    double cd = (2.0 / 3.0) * inversion * (1.0 - fd * fd);
    *gs += vds < 0 ? cd : cs;
    *gd += vds < 0 ? cs : cd;
}

/* Average the local gate capacitances along the voltage change. A
   single fast edge can cross the entire depletion region even when
   both endpoint capacitances are equal. Split where the channel changes
   direction, the oxide changes regime or a channel end pinches off. */
static void mos_gate_average(double g0, double d0, double g1, double d1,
                             double threshold, double phi, double *gs, double *gd, double *gb) {
    double dg = g1 - g0, dd = d1 - d0;
    if (fabs(dg) + fabs(dd) < 1e-6) {
        mos_gate_partition(g0 + 0.5 * dg, d0 + 0.5 * dd, threshold, phi, gs, gd, gb);
        return;
    }
    // Sorted fractions along the step, at most 3 + 4 + 4 interior knots.
    double knots[13] = {0, 1};
    int n = 2;
    const double drain_limits[] = {-0.025, 0, 0.025};
    const double gate_limits[] = {phi > 0 ? -phi : -GATE_FADE, phi > 0 ? -0.5 * phi : GATE_FADE, 0, 0.025};
    for (int k = 0; k < 3; k++) {
        double a = k == 0 ? d0 : g0 - threshold - (k == 2 ? d0 : 0);
        double change = k == 0 ? dd : dg - (k == 2 ? dd : 0);
        if (change == 0) continue;
        for (int j = 0; j < (k == 0 ? 3 : 4); j++) {
            double f = ((k == 0 ? drain_limits[j] : gate_limits[j]) - a) / change;
            if (!(f > 0 && f < 1)) continue;
            int pos = n;
            while (knots[pos-1] > f) { knots[pos] = knots[pos-1]; pos--; }
            knots[pos] = f;
            n++;
        }
    }
    // Two-point Gauss integration is exact on the linear depletion ramps.
    *gs = *gd = *gb = 0;
    for (int j = 1; j < n; j++) {
        double h = 0.5 * (knots[j] - knots[j-1]);
        if (h <= 0) continue;
        for (int side = -1; side <= 1; side += 2) {
            double f = knots[j-1] + h * (1 + side / sqrt(3.0));
            double cs, cd, cb;
            mos_gate_partition(g0 + dg * f, d0 + dd * f, threshold, phi, &cs, &cd, &cb);
            *gs += h * cs;
            *gd += h * cd;
            *gb += h * cb;
        }
    }
}

/* The same idea for a PN junction, where it matters far more, and where this program had only
   an overflow guard.
 *
 * A BJT's junction voltages were clamped to [-5 nVt, +40 nVt] - about [-0.13, +1.03] V - which
 * keeps exp() finite and does nothing about the actual problem. A forward junction sitting at
 * 0.6 V that one linear solve throws to 1.03 V is being asked for exp(0.43/0.0259) = 1.6e7
 * times the current it was carrying. The next iteration answers with an equally violent swing
 * the other way, and Newton oscillates instead of converging. EE_Review's m05l11-4 - an
 * ordinary differential pair with a PNP current-mirror load - stopped 2.876 A away from
 * satisfying KCL, on a circuit whose tail current is 1 mA.
 *
 * This is SPICE's pnjlim. Above the critical voltage it lets the junction move by a
 * LOGARITHMIC step rather than a linear one, so the current changes by a bounded factor per
 * iteration instead of an unbounded one. Like mos_limit it cannot move where Newton converges,
 * only how it gets there: the fixed point is where vnew == vold, and there the limiter is the
 * identity.
 *
 * vcrit is the junction voltage at which the exponential's curvature starts to outrun a linear
 * extrapolation - vt ln(vt / (sqrt(2) Is)) - so below it the ordinary Newton step is already
 * well behaved and nothing is touched. */
/* How many times its saturation current at 25 C a junction has at the room's temperature, by the usual law: it
   grows as T to the power `xti` and as exp(-eg / kT), the whole to the power 1/n. Silicon takes 3 and 1.11 eV, a
   metal junction 2 and 0.69 eV. */
static double junction_warm(double n, double xti, double eg) {
    double t = g_environment.temperature + 273.15, ratio = t / 298.15;
    return exp((xti * log(ratio) + (ratio - 1) * eg / (8.617333262e-5 * t)) / (n > 0 ? n : 1));
}

/* What an LED's forward voltage moves by for each kelvin, and the current that figure holds at: the typical one
   on a data sheet of that colour (Vishay's TSAL6100, TLCS5100, TLCR5100, TLCY5200, TLCPG5100, VLMB41 and VLMW41).
   None was read for an InGaN green or an ultraviolet part: they take the blue's, which is the same material. */
static void led_drift(int color, double *per_kelvin, double *amps) {
    switch (color) {
        case LED_COLOR_INFRARED: *per_kelvin = -1.8e-3; *amps = 1e-3; break;
        case LED_COLOR_RED:      *per_kelvin = -2e-3;   *amps = 50e-3; break;
        case LED_COLOR_ORANGE: case LED_COLOR_YELLOW: case LED_COLOR_GREEN_STANDARD:
            *per_kelvin = -3.5e-3; *amps = 50e-3; break;
        default: *per_kelvin = -3e-3; *amps = 10e-3; break;
    }
}

/* An LED's junction at the room's temperature. `volts` is what it drops at 20 mA and 25 C, which fixes its
   saturation current there. A real one's forward voltage then falls as it warms, where one saturation current
   for every temperature would make it rise as absolute temperature does. So the saturation current is fitted
   again at the room's temperature, to the data sheet's fall at the data sheet's current. Past `top`, where it
   would carry 10 A, the junction goes on as a straight line. */
void component_led_junction(double volts, double n, int color, double *is, double *nvt, double *top) {
    const double k = 8.617333262e-5, cool = 298.15;
    double t = g_environment.temperature + 273.15, per_kelvin, amps;
    led_drift(color, &per_kelvin, &amps);
    if (!(n > 0)) n = 2;
    double cool_nvt = n * k * cool;
    double cool_is = .02 / expm1(CLAMP(volts / cool_nvt, 1.0, 600.0));
    double at = cool_nvt * log1p(amps / cool_is) + per_kelvin * (t - cool);     /* at the sheet's current, now */
    *nvt = n * k * t;
    *is = amps / expm1(CLAMP(at / *nvt, 1.0, 600.0));
    if (top) *top = *nvt * larger(40, log(10 / *is));
}

/* What a junction lets through at v: is (exp(v / vt) - 1) up to 10 kA, and the tangent from there on. If only the
   current were to stop there and not its slope, Newton would come down from volts too many by vt a round. */
static double junction_current(double is, double vt, double v, double *slope) {
    if (!(is > 0)) { *slope = 0; return 0; }
    double at = smaller(v, vt * larger(1, log(1e4 / is)));
    *slope = is / vt * exp(at / vt);
    return is * expm1(at / vt) + *slope * (v - at);
}

static double pn_limit(double vnew, double vold, double vt, double is) {
    if (!(vt > 0) || !(is > 0) || g_junctions_free) return vnew;
    if (!(fabs(vnew - vold) > 2.0 * vt)) return vnew;       /* most of the time, and no logarithm is needed */
    double vcrit = vt * log(vt / (1.41421356 * is));
    if (vnew > vcrit) {
        if (vold > 0) {
            double arg = 1.0 + (vnew - vold) / vt;
            vnew = (arg > 0) ? vold + vt * log(arg) : vcrit;
        } else if (vnew > 0) {
            /* coming up from cut-off: land on the exponential rather than leap over it */
            vnew = vt * log(vnew / vt);
        }
    }
    return vnew;
}

/* What a resistor measures at the present temperature. Nothing at all is taken as a milliohm. */
double component_resistance(const Component *c) {
    double r = c->props.resistor.resistance;
    // R(T) = R (1 + alpha (T - 25 C)), alpha in ppm. The ideal part has none.
    if (!c->props.resistor.ideal) r *= 1.0 + c->props.resistor.temp_coeff / 1e6 * (g_environment.temperature - 25.0);
    return r > 0 ? larger(r, 1e-6) : 1e-3;
}

/* ---- SCR, TRIAC and DIAC ----
   An SCR is a latch. Gate current turns it on, and it stays on until the main current falls
   below the holding current with no gate drive. A TRIAC is two of them back to back sharing a
   gate that works with either polarity. Each direction blocks the other, so a TRIAC cannot be
   carried through a zero crossing by a step that is longer than the crossing. A DIAC is a TRIAC
   with no gate, fired by its own voltage reaching breakover.

   The latch moves only between accepted steps, like a spark gap. Newton sees a fixed device.

   Not modelled: breakover of an SCR or TRIAC without a gate, dV/dt triggering, a separate
   latching current, and the lower gate sensitivity of a TRIAC's fourth quadrant. */
#define THYRISTOR_ON_G  100.0    /* Ideal on state, 10 mOhm like the ideal switches (S) */
#define THYRISTOR_OFF_G 1e-9     /* Blocking leakage (S) */
/* Charge stored at turn-off recombines instead of vanishing, which lets an inductive load give
   up its last milliamps without an unbounded voltage. An assumed order of magnitude for a small
   mains part, not a data sheet value. */
#define THYRISTOR_TAIL  10e-6
#define DIAC_HOLD       1e-3     /* Assumed, the part has no setting for it (A) */

/* vbo is zero for a part that fires from its gate. */
typedef struct { double vgt, igt, ih, vf, vbo; bool ideal, two_way; int main, ref; } Thyristor;

static bool is_thyristor(const Component *c) {
    return c->type == COMP_SCR || c->type == COMP_TRIAC || c->type == COMP_DIAC;
}

static Thyristor thyristor_read(const Component *c) {
    Thyristor t;
    if (c->type == COMP_SCR)
        t = (Thyristor){ c->props.scr.vgt, c->props.scr.igt, c->props.scr.ih, c->props.scr.vf, 0,
                         c->props.scr.ideal, false, 1, 2 };                 /* G, A, K */
    else if (c->type == COMP_TRIAC)
        t = (Thyristor){ c->props.triac.vgt, c->props.triac.igt, c->props.triac.ih, c->props.triac.vf, 0,
                         c->props.triac.ideal, true, 2, 1 };                /* G, MT1, MT2 */
    else
        t = (Thyristor){ 0, 0, DIAC_HOLD, c->props.diac.vf, larger(c->props.diac.vbo, 1e-3),
                         c->props.diac.ideal, true, 0, 1 };
    /* The panel accepts zero for a gate that fires on anything. */
    t.vgt = larger(t.vgt, 1e-3);
    t.igt = larger(t.igt, 1e-9);
    if (!(t.vf > 0)) t.ideal = true;
    return t;
}

/* A junction that drops `volts` at `amps`. The knee is kT/q unless that would need more than
   27 factors of e to reach the rated drop, where it widens so the rating is still met. */
typedef struct { double knee, is; } RatedJunction;
static RatedJunction rated_junction(double volts, double amps) {
    double knee = larger(8.617333262e-5 * (g_environment.temperature + 273.15), volts / 27);
    return (RatedJunction){ knee, amps / expm1(volts / knee) };
}

static double rated_current(RatedJunction j, double v) {
    double slope;
    return junction_current(j.is, j.knee, v, &slope);
}

/* Current through the main terminals in one direction, at a voltage across it in that direction. */
static double thyristor_main_current(const Thyristor *t, bool on, double tail, double v) {
    if (v <= 0) return 0;
    if (!on) return tail * v;
    return t->ideal ? THYRISTOR_ON_G * v : rated_current(rated_junction(t->vf, 1.0), v);
}

/* Stamp a rated junction from node p to node m that can conduct either way. */
static void stamp_rated_junction(Matrix *A, Vector *b, int p, int m, double raw, double *last, RatedJunction j) {
    double sign = raw < 0 ? -1 : 1, v = fabs(raw);
    if (!g_stamp_read_only) {
        v = larger(0, pn_limit(v, larger(0, sign * *last), j.knee, j.is));
        if (v != fabs(raw)) g_junction_limited = true;
        *last = sign * v;
    }
    double g, i = junction_current(j.is, j.knee, v, &g), ieq = sign * (i - g * v);
    STAMP_CONDUCTANCE(p, m, g);
    if (p > 0) vector_add(b, p-1, -ieq);
    if (m > 0) vector_add(b, m-1, ieq);
}

static void stamp_thyristor(Component *c, Matrix *A, Vector *b, const int *n, const Vector *x, double dt) {
    Thyristor t = thyristor_read(c);
    double pin[3] = {0};
    if (x) for (int k = 0; k < c->num_terminals; k++) pin[k] = n[k] > 0 ? vector_get(x, n[k]-1) : 0;
    int main = n[t.main], ref = n[t.ref];
    double vg = pin[0] - pin[t.ref], v = pin[t.main] - pin[t.ref];

    if (t.vbo > 0) { /* no gate */ }
    else if (vg >= 0 || t.two_way)
        stamp_rated_junction(A, b, n[0], ref, vg, &c->latch_gate_lin, rated_junction(t.vgt, t.igt));
    else {
        if (!g_stamp_read_only) c->latch_gate_lin = 0;
        STAMP_CONDUCTANCE(n[0], ref, 1e-12);
    }

    STAMP_CONDUCTANCE(main, ref, THYRISTOR_OFF_G);
    const ThyristorLatch *s = g_stamp_read_only && g_stamp_prev_step ? &c->latch_solve : &c->latch;
    int d = v < 0;
    if (s->on[d] && !t.ideal) {
        stamp_rated_junction(A, b, main, ref, v, &c->latch_main_lin, rated_junction(t.vf, 1.0));
        return;
    }
    if (!g_stamp_read_only) c->latch_main_lin = 0;
    double g = s->on[d] ? THYRISTOR_ON_G : s->tail[d] * exp(-dt / THYRISTOR_TAIL);
    STAMP_CONDUCTANCE(main, ref, g);
}

void component_thyristor_reset(Component *c) {
    c->latch = c->latch_solve = (ThyristorLatch){0};
    c->latch_gate_lin = c->latch_main_lin = 0;
}

/* A switch that opens at a current zero keeps its arc in the same latch. Closed, it conducts both ways. Told to
   open, it keeps the way the current runs for as long as it runs, and once that has stopped it is open. Direct
   current never stops, so there it stays closed: a breaker made for alternating current does the same. */
static bool switch_arc_accept(Component *c, const Vector *solution, const int *map, double dt) {
    double pin[2] = {0};
    for (int k = 0; k < 2; k++) {
        int node = c->node_ids[k];
        if (map && node > 0) node = map[node];
        pin[k] = node > 0 ? vector_get(solution, node-1) : 0;
    }
    bool closed = c->props.analog_switch.manual ? c->props.analog_switch.state : c->switched;
    double v = pin[0] - pin[1];
    bool changed = false;
    for (int d = 0; d < 2; d++) {
        bool was = c->latch.on[d];
        bool on = closed || (was && (dt <= 0 || (d ? -v : v) > 0));
        c->latch.on[d] = on;
        c->latch.tail[d] = 0;
        changed |= on != was;
    }
    return changed;
}

bool component_thyristor_accept(Component *c, const Vector *solution, const int *map, double dt) {
    if (c->type == COMP_ANALOG_SWITCH && c->props.analog_switch.at_zero) return switch_arc_accept(c, solution, map, dt);
    if (!is_thyristor(c)) return false;
    Thyristor t = thyristor_read(c);
    double pin[3] = {0};
    for (int k = 0; k < c->num_terminals; k++) {
        int node = c->node_ids[k];
        if (map && node > 0) node = map[node];
        pin[k] = node > 0 ? vector_get(solution, node-1) : 0;
    }
    double vg = pin[0] - pin[t.ref], v = pin[t.main] - pin[t.ref];
    /* A drive of exactly IGT has to fire, within what the solver resolves. */
    bool gated = t.vbo <= 0 && rated_current(rated_junction(t.vgt, t.igt),
                                             t.two_way ? fabs(vg) : vg) >= .999 * t.igt;
    bool changed = false;
    double decay = exp(-dt / THYRISTOR_TAIL);
    for (int d = 0; d < (t.two_way ? 2 : 1); d++) {
        bool was = c->latch.on[d], fire = gated || (t.vbo > 0 && (d ? -v : v) >= t.vbo);
        double amps = thyristor_main_current(&t, was, 0, d ? -v : v);
        bool on = fire || (was && (dt <= 0 || (amps > 0 && amps >= t.ih)));
        c->latch.tail[d] = on ? 0 : was ? t.ih / larger(t.vf, .1) : c->latch.tail[d] * decay;
        if (c->latch.tail[d] < THYRISTOR_OFF_G) c->latch.tail[d] = 0;
        c->latch.on[d] = on;
        changed |= on != was;
    }
    return changed;
}

/* ===== Parts that switch ===== */
static bool switches(const Component *c) {
    switch (c->type) {
        case COMP_ANALOG_SWITCH: return !c->props.analog_switch.manual;
        case COMP_SPDT_DRIVEN: case COMP_DPDT_DRIVEN: case COMP_555_TIMER: case COMP_SPARK_GAP:
        case COMP_NOT_GATE: case COMP_BUFFER: case COMP_SCHMITT_INV: case COMP_SCHMITT_BUF:
        case COMP_AND_GATE: case COMP_NAND_GATE: case COMP_OR_GATE: case COMP_NOR_GATE:
        case COMP_XOR_GATE: case COMP_XNOR_GATE: return true;
        default: return false;
    }
}

static double switch_delay(const Component *c) {
    return component_is_logic_gate(c->type) && !c->props.logic_gate.ideal ? larger(0, c->props.logic_gate.prop_delay) : 0;
}

/* A coil's current cannot be cut. A gap that tries to go out with one in it is lit again at once, and goes out where
   that current next passes through zero. Its switch_due then says which way the current flows. */
#define ARC_TILL_ZERO_DOWN (-1.0)
#define ARC_TILL_ZERO_UP   (-2.0)

/* What the inputs last asked for. The output is still to follow while a change is due. An arc that is due to go out
   was not asked to: see component_arc_accept(). */
static bool switch_aim(const Component *c) {
    if (c->type == COMP_SPARK_GAP) return c->switched;
    return c->switched != (c->switch_due > 0);
}

/* How far the inputs are past the level that decides the part, negative for off. A part with
   hysteresis moves its level once it is on. A gate is on when its AND, OR or XOR is true, before any
   inversion at the output. */
static double switch_level(const Component *c, const double *v) {
    switch (c->type) {
        case COMP_ANALOG_SWITCH: {
            double on = c->props.analog_switch.v_on, off = c->props.analog_switch.v_off;
            return v[2] - (switch_aim(c) && off < on ? off : on);
        }
        case COMP_SPDT_DRIVEN: return v[3] - c->props.dpdt_driven.v_on;
        case COMP_SPARK_GAP:
            if (!c->switched) return fabs(v[0] - v[1]) - spark_gap_breakdown(c);
            return c->switch_due == ARC_TILL_ZERO_DOWN ? v[0] - v[1] : c->switch_due == ARC_TILL_ZERO_UP ? v[1] - v[0] : 1;
        case COMP_DPDT_DRIVEN: return v[6] - c->props.dpdt_driven.v_on;
        case COMP_555_TIMER: {
            /* Set below a third of the supply, reset above two thirds. Reset wins.
               Unpowered (VCC - GND < 0.5 V): comparators cannot assert, latch stays off. */
            double vcc = v[0] - v[1];
            if (vcc < 0.5) return -1.0;
            double reset = 2 * vcc / 3 - (v[3] - v[1]);
            return switch_aim(c) ? reset : smaller(vcc / 3 - (v[2] - v[1]), reset);
        }
        default: break;
    }
    double a = v[0] - c->props.logic_gate.v_threshold, b = v[1] - c->props.logic_gate.v_threshold;
    switch (c->type) {
        case COMP_SCHMITT_INV: case COMP_SCHMITT_BUF: {
            double half = SCHMITT_HYSTERESIS / 2 * (c->props.logic_gate.v_high - c->props.logic_gate.v_low);
            return a + (switch_aim(c) ? half : -half);
        }
        case COMP_AND_GATE: case COMP_NAND_GATE: return smaller(a, b);
        case COMP_OR_GATE: case COMP_NOR_GATE: return larger(a, b);
        case COMP_XOR_GATE: case COMP_XNOR_GATE: {
            double nearest = larger(smaller(fabs(a), fabs(b)), DBL_MIN);
            return (a >= 0) != (b >= 0) ? nearest : -nearest;
        }
        default: return a;
    }
}

/* The volts at the pins a part has, and 0 at those it has not as far as PIN_VOLTS_AT_LEAST. A reader takes a pin by
   its number whether the part has it or not, and the highest number any of them takes is 6. Past that and past the
   part's own pins nothing is written. */
enum { PIN_VOLTS_AT_LEAST = 16 };
static void pin_volts(const Component *c, const Vector *x, const int *map, double v[MAX_TERMINALS]) {
    const int pins = c->num_terminals > PIN_VOLTS_AT_LEAST ? c->num_terminals : PIN_VOLTS_AT_LEAST;
    for (int k = 0; k < pins && k < MAX_TERMINALS; k++) {
        int node = k < c->num_terminals ? c->node_ids[k] : 0;
        if (map && node > 0) node = map[node];
        v[k] = x && node > 0 ? vector_get(x, node - 1) : 0;
    }
}

static double switch_level_at(const Component *c, const Vector *x, const int *map) {
    double v[MAX_TERMINALS];
    pin_volts(c, x, map, v);
    return switch_level(c, v);
}

/* The state to stamp. An operating point has no history, so there Newton decides as it goes. */
static bool switch_on(const Component *c, const Vector *x, const int *n) {
    if (g_stamp_prev_step) return g_stamp_read_only ? c->switched_solve : c->switched;
    double v[MAX_TERMINALS] = {0};
    for (int k = 0; k < c->num_terminals && k < MAX_TERMINALS; k++)
        if (x && n[k] > 0) v[k] = vector_get(x, n[k] - 1);
    return switch_level(c, v) >= 0;
}

/* The same for the parts in logic.c. Only their inputs follow Newton: nothing is clocked by a guess. */
static LogicMemory logic_held(const Component *c, const Vector *x, const int *n) {
    if (g_stamp_prev_step) return g_stamp_read_only ? c->logic_solve : c->logic;
    double v[MAX_TERMINALS] = {0};
    for (int k = 0; k < c->num_terminals && k < MAX_TERMINALS; k++)
        if (x && n[k] > 0) v[k] = vector_get(x, n[k] - 1);
    LogicMemory m = c->logic;
    m.in = (uint8_t)logic_read(c, v);
    return m;
}

/* The counter's face reads its count from here, and a gap's whether it arcs. */
static void logic_show(Component *c) {
    if (c->type == COMP_SPARK_GAP) c->props.spark_gap.conducting = c->switched;
    if (c->type != COMP_COUNTER) return;
    c->props.counter.count = c->logic.bits;
    c->props.counter.wrapped = c->logic.wrapped;
}

void component_switch_move(Component *c, SwitchMove move) {
    switch (move) {
        case SWITCH_OFF:
            c->switched = c->switched_solve = c->switched_start = false;
            c->switch_due = c->switch_due_start = 0;
            c->logic = c->logic_solve = c->logic_start = (LogicMemory){0};
            logic_show(c);
            break;
        case SWITCH_BEGIN:
            c->switched_start = c->switched;
            c->switch_due_start = c->switch_due;
            c->logic_start = c->logic;
            break;
        case SWITCH_RESTORE:
            c->switched = c->switched_start;
            c->switch_due = c->switch_due_start;
            c->logic = c->logic_start;
            logic_show(c);
            break;
        case SWITCH_ACCEPT:
            c->switched_solve = c->switched;
            c->logic_solve = c->logic;
            break;
    }
}

/* Where from 0 to 1 a level that runs straight from a to b changes sign. If it does not, it was past
   already. */
static double crossing_at(double a, double b) {
    return (a >= 0) == (b >= 0) ? 0 : a / (a - b);
}

/* The leak to ground at every pin of a logic cell but its output */
#define CELL_PIN_LEAK 1e-12

/* Must say what the stamp of a logic cell says while stepping. */
bool component_cell_among(const Component *c, const int *map, int rows, double *diag, int *out) {
    if (c->type != COMP_LOGIC_CELL || c->props.logic_cell.volts_out) return false;
    int last = c->num_terminals - 1, row[MAX_TERMINALS];
    if (last < 0 || last >= MAX_TERMINALS) return false;
    for (int k = 0; k <= last; k++) {
        row[k] = c->node_ids[k] > 0 ? map[c->node_ids[k]] : 0;
        if (row[k] > rows) return false;
    }
    for (int k = 0; k < last; k++)
        if (row[k] > 0) diag[row[k] - 1] += CELL_PIN_LEAK;
    if (row[last] > 0) diag[row[last] - 1] += CELL_DRIVE;
    *out = row[last];
    return true;
}

/* Whether such a cell crosses or switches comes from reading these pins and from nothing else. */
int component_cell_reads(const Component *c, const int *map, int *rows) {
    if (c->type != COMP_LOGIC_CELL || c->props.logic_cell.volts_in) return 0;
    int inputs = logic_inputs(c);
    for (int bit = 0; bit < inputs; bit++) {
        int node = 2 + bit < c->num_terminals ? c->node_ids[2 + bit] : 0;
        rows[bit] = node > 0 ? map[node] : 0;
    }
    return inputs;
}

int component_switch_crossings(Component *c, const Vector *from, const Vector *to, const int *map, double *first) {
    int inputs = logic_inputs(c);
    if (inputs) {
        double a[MAX_TERMINALS], b[MAX_TERMINALS];
        pin_volts(c, to, map, b);
        unsigned moved = logic_read(c, b) ^ c->logic.in;
        if (!moved) return 0;
        pin_volts(c, from, map, a);
        for (int bit = 0; bit < inputs; bit++)
            if (moved >> bit & 1)
                *first = smaller(*first, crossing_at(logic_level(c, a, bit), logic_level(c, b, bit)));
        return 1;
    }
    if (!switches(c)) return 0;
    double b = switch_level_at(c, to, map);
    if ((b >= 0) == switch_aim(c)) return 0;
    *first = smaller(*first, crossing_at(switch_level_at(c, from, map), b));
    return 1;
}

bool component_switch_throw(Component *c, const Vector *solution, const int *map, bool clocked, bool one, double now) {
    if (logic_waits(c) != clocked) return false;
    if (logic_inputs(c)) {
        double v[MAX_TERMINALS];
        pin_volts(c, solution, map, v);
        unsigned in = logic_read(c, v);
        LogicMemory was = c->logic;
        if (now < 0) c->logic.in = (uint8_t)in;     /* what the inputs are at the start is not an edge */
        else if (in == was.in) return false;
        c->logic = logic_next(c, c->logic, in);
        if (c->type == COMP_LOGIC_CELL) {
            /* The output follows after the cell's delay. Inputs that turn back within it leave no trace. */
            bool aim = logic_cell_out(c, c->logic);
            double delay = now < 0 ? 0 : logic_cell_delay(c, c->logic, aim);
            if (aim == c->switched) c->switch_due = 0;
            else if (!(delay > 0)) c->switched = aim, c->switch_due = 0;
            else if (!(c->switch_due > 0)) c->switch_due = now + delay;
        }
        if (c->type == COMP_MONOSTABLE && c->logic.bits && !was.bits) c->switch_due = now + logic_pulse_width(c);
        logic_show(c);
        return c->logic.in != was.in || c->logic.bits != was.bits;
    }
    if (!switches(c)) return false;
    bool on = switch_level_at(c, solution, map) >= 0;
    if (on == switch_aim(c)) return false;
    double delay = now < 0 ? 0 : switch_delay(c);
    if (delay > 0) c->switch_due = c->switch_due > 0 ? 0 : now + delay;
    else {
        c->switched = on;
        c->switch_due = 0;
        if (c->type == COMP_SPARK_GAP) {
            if (on && now > 0 && now == c->props.spark_gap.last_conduct_time) {
                double v[MAX_TERMINALS];
                pin_volts(c, solution, map, v);
                c->switch_due = v[0] > v[1] ? ARC_TILL_ZERO_DOWN : ARC_TILL_ZERO_UP;
            }
            c->props.spark_gap.last_conduct_time = larger(now, 0);
            logic_show(c);
        }
    }
    return true;
}

void component_arc_accept(Component *c, const Vector *before, const Vector *after, const int *map, double now, double dt) {
    if (c->type != COMP_SPARK_GAP || !c->switched) return;
    double v[MAX_TERMINALS], r = larger(c->props.spark_gap.r_on, 1e-3), hold = c->props.spark_gap.hold_current;
    pin_volts(c, after, map, v);
    double i = (v[0] - v[1]) / r;
    if (fabs(i) >= hold) {
        c->props.spark_gap.last_conduct_time = now;
        c->switch_due = 0;
    } else if (c->switch_due == 0) {
        /* Where it fell below on the way from one end of the step to the other. An arc lit by less than it takes to
           hold it was below from the start. */
        pin_volts(c, before, map, v);
        double was = (v[0] - v[1]) / r;
        if (was < 0) was = -was, i = -i;
        if (was > hold) c->props.spark_gap.last_conduct_time = now - dt * (hold - i) / (was - i);
        c->switch_due = c->props.spark_gap.last_conduct_time + larger(c->props.spark_gap.quench_time, 0);
    }
}

double component_switch_due(Component *c) {
    double due = c->switch_due > 0 ? c->switch_due : INFINITY;
    return due;
}

bool component_switch_follow(Component *c, double now, double tol) {
    bool any = false;
    if (!(c->switch_due > 0) || now < c->switch_due - .1 * tol) return any;
    if (c->type == COMP_MONOSTABLE) c->logic.bits = 0;
    else c->switched = !c->switched;
    c->switch_due = 0;
    if (c->type == COMP_SPARK_GAP) {
        c->props.spark_gap.last_conduct_time = now;
        logic_show(c);
    }
    return true;
}

bool component_cell_become(Component *c, int kind, int inputs) {
    if (c->type != COMP_LOGIC_CELL || kind < 0 || kind >= CELL_KINDS) return false;
    int takes = logic_cell_takes(kind);
    if (inputs < 1 || inputs > LOGIC_CELL_INPUTS || (takes && inputs != takes)) return false;
    c->props.logic_cell.kind = (uint8_t)kind;
    c->props.logic_cell.inputs = (uint8_t)inputs;
    c->num_terminals = inputs + 3;
    return true;
}

/* ===== The phase-locked loop =====
   A CD4046B with its second phase comparator. Each rising edge at IN asks the comparator for more and each one at FB
   for less, so between the two it drives the filter up, or down, or not at all. The filter is R3 from the comparator
   to the oscillator's input and R4 in series with C2 from there to ground. While it is driven, C2 runs toward the
   supply or ground with the time constant T = (R3 + R4) C2, and the oscillator sees C2 and a share R4 / (R3 + R4) of
   what is between it and the drive.

   The oscillator goes evenly from fmin at 0 V to fmax at the supply. A phase error of a whole turn drives the filter
   all the time, by half the supply when C2 is halfway. That makes a loop of the second order, with
       (2 pi fn)^2 = (fmax - fmin) / (2 T)     and     zeta = 2 pi fn R4 C2 / 2,
   so T and the share follow from the frequency and the damping that are asked for.

   The drive only changes at an edge, and steps end there. In between, C2's voltage and the turns the oscillator makes
   are written down exactly, whatever the length of the step. cap_vc is the voltage on C2 as a part of the supply. */
typedef struct { double span, tau, share, aim; bool driven; } PllDrive;
static PllDrive pll_drive(const Component *c) {
    PllDrive d = {.span = larger(0, c->props.pll.fmax - c->props.pll.fmin)};
    double w = 2 * M_PI * c->props.pll.fn;
    d.tau = w > 0 ? d.span / (2 * w * w) : 0;
    d.share = d.span > 0 ? smaller(1, 4 * larger(0, c->props.pll.zeta) * w / d.span) : 0;
    d.driven = d.tau > 0 && (c->logic.bits & (PLL_UP | PLL_DOWN));
    d.aim = c->logic.bits & PLL_UP ? 1 : 0;
    return d;
}

/* The turns its oscillator makes in the first t seconds from now, and its frequency then */
static double pll_turns(const Component *c, const PllDrive *d, double t, double *hz) {
    double base = c->props.pll.fmin;
    if (!d->driven) {
        *hz = base + d->span * c->cap_vc;
        return *hz * t;
    }
    double away = (c->cap_vc - d->aim) * (1 - d->share), gone = -expm1(-t / d->tau);
    *hz = base + d->span * (d->aim + away * (1 - gone));
    return (base + d->span * d->aim) * t + d->span * away * d->tau * gone;
}

double component_pll_frequency(const Component *comp) {
    if (!comp || comp->type != COMP_PLL) return 0;
    PllDrive d = pll_drive(comp);
    double hz;
    pll_turns(comp, &d, 0, &hz);
    return hz;
}

/* Where from 0 to 1 in a step the oscillator has made that many turns, INFINITY if not in this one */
static double pll_edge(const Component *c, double turns, double dt) {
    PllDrive d = pll_drive(c);
    double hz, low = 0, high = dt, t = dt;
    if (!(pll_turns(c, &d, dt, &hz) >= turns)) return INFINITY;
    for (int i = 0; i < 60 && high - low > 1e-15 * dt; i++) {
        double over = pll_turns(c, &d, t, &hz) - turns;
        if (over >= 0) high = t;
        else low = t;
        double next = hz > 0 ? t - over / hz : low;
        if (fabs(next - t) <= 1e-15 * dt) break;
        t = next > low && next < high ? next : .5 * (low + high);
    }
    return t / dt;
}

static void pll_accept(Component *c, double dt) {
    PllDrive d = pll_drive(c);
    double hz;
    c->sweep_phase = fmod(c->sweep_phase + 2 * M_PI * pll_turns(c, &d, dt, &hz), 2 * M_PI);
    if (d.driven) c->cap_vc = d.aim + (c->cap_vc - d.aim) * exp(-dt / d.tau);
    c->logic.bits = (uint16_t)((c->logic.bits & ~PLL_OUT) | (c->sweep_phase >= M_PI ? PLL_OUT : 0));
}

/* An oscillator's frequency at the two ends of a step (Hz) */
static void vco_frequency(const Component *c, const Vector *from, const Vector *to, const int *map, double f[2]) {
    for (int end = 0; end < 2; end++) {
        double v[MAX_TERMINALS];
        pin_volts(c, end ? to : from, map, v);
        f[end] = larger(0, c->props.ac_voltage.frequency + (v[0] - v[2]) * c->props.ac_voltage.hz_per_volt);
    }
}

double component_phase_edge(Component *c, const Vector *from, const Vector *to, const int *map, double dt) {
    double first = INFINITY;
    if (c->type != COMP_VCO && c->type != COMP_PLL) return first;
    double turns = .5 - fmod(c->sweep_phase, M_PI) / (2 * M_PI);
    if (c->type == COMP_PLL) return pll_edge(c, turns, dt);
    double f[2];
    vco_frequency(c, from, to, map, f);
    double root = f[0] * f[0] + 2 * (f[1] - f[0]) * turns / dt;     /* f0 x + (f1 - f0) x^2 / 2 = turns / dt */
    return root > 0 ? 2 * turns / dt / (f[0] + sqrt(root)) : INFINITY;
}

void component_phase_accept(Component *c, const Vector *from, const Vector *to, const int *map, double dt) {
    if (c->type == COMP_PLL) pll_accept(c, dt);
    if (c->type != COMP_VCO) return;
    double f[2];
    vco_frequency(c, from, to, map, f);
    c->sweep_phase = fmod(c->sweep_phase + M_PI * (f[0] + f[1]) * dt, 2 * M_PI);
    c->logic.bits = c->sweep_phase >= M_PI;
}

/* ===== Corners of the sources ===== */
/* A step of a whole cycle sees a source at the same level twice and takes it for a steady one. However far
   apart the samples are, no step may be longer than this part of a cycle. */
#define CYCLE_STEPS 12

void component_formula(const Component *comp, char *out) {
    const char *head = comp->props.expr_source.expression, *tail = comp->props.expr_source.more;
    size_t n = strnlen(head, sizeof comp->props.expr_source.expression);
    memcpy(out, head, n);
    out[n] = 0;
    if (n == sizeof comp->props.expr_source.expression) {       /* full, so it carries on */
        size_t m = strnlen(tail, FORMULA_TEXT - 1 - n);
        memcpy(out + n, tail, m);
        out[n + m] = 0;
    }
}

bool component_set_formula(Component *comp, const char *text) {
    size_t n = strlen(text), first = sizeof comp->props.expr_source.expression;
    if (n >= FORMULA_TEXT) return false;
    memset(comp->props.expr_source.expression, 0, first);
    memset(comp->props.expr_source.more, 0, sizeof comp->props.expr_source.more);
    memcpy(comp->props.expr_source.expression, text, n < first ? n : first);
    if (n > first) memcpy(comp->props.expr_source.more, text + first, n - first);
    return true;
}

/* The number of the step being solved, another for every step, and 0 outside one */
static PER_THREAD unsigned long long g_formulas_held;

void component_hold_formulas(bool on) {
    static unsigned long long steps;
    g_formulas_held = on ? ++steps : 0;
}

static const Formula *formula_of(const Component *comp) {
    Component *keep = (Component *)comp;        /* what is kept is no part of what the part is */
    keep->formula_asked++;
    /* Found in this step already, and the store has not been emptied since */
    if (g_formulas_held && comp->formula_held == g_formulas_held && comp->formula_held_age == formula_store_age())
        return comp->formula_is;
    const char *head = comp->props.expr_source.expression, *tail = comp->props.expr_source.more, *known;
    const size_t first = sizeof comp->props.expr_source.expression;
    const Formula *f = formula_in_slot(comp->formula_slot, &known);
    bool same = false;
    keep->formula_compared++;
    if (known) {
        /* The part's text is the known one: all of it with its ending zero where it fits in `expression`, and
           else what fits there and the rest in `more`. */
        const size_t n = formula_slot_length(comp->formula_slot), rest = FORMULA_TEXT - 1 - first;
        same = n < first ? !memcmp(head, known, n + 1)
                         : !memcmp(head, known, first) &&
                           !memcmp(tail, known + first, n - first < rest ? n - first + 1 : rest);
    }
    if (!same) {
        char text[FORMULA_TEXT];
        component_formula(comp, text);
        f = formula_shared(text);
    }
    keep->formula_is = f;
    keep->formula_held = g_formulas_held;
    keep->formula_held_age = formula_store_age();
    return f;
}

const Formula *component_its_formula(const Component *c) { return formula_of(c); }

StampMood component_mood(void) {
    return (StampMood){g_stamp_prev_step, g_formulas_held, g_stamp_zero_junctions, g_stamp_read_only, g_junctions_free, g_run_free};
}

void component_take_mood(StampMood mood) {
    g_stamp_prev_step = mood.prev_step;
    g_formulas_held = mood.formulas_held;
    g_stamp_zero_junctions = mood.zero_junctions;
    g_stamp_read_only = mood.read_only;
    g_junctions_free = mood.junctions_free;
    g_run_free = mood.run_free;
}

/* A kind of part that is not named here is never touched by another thread. */
int component_shares(const Component *c) {
    switch (c->type) {
        case COMP_RESISTOR: case COMP_CAPACITOR: case COMP_CAPACITOR_ELEC: case COMP_INDUCTOR: case COMP_DC_VOLTAGE: case COMP_DC_CURRENT:
        case COMP_DIODE: case COMP_ZENER: case COMP_SCHOTTKY: case COMP_LED:
            return SHARES_ALL;
        case COMP_EXPR_SOURCE: case COMP_EXPR_CURRENT:
            return SHARES_BUT_FORMULA;
        default: return SHARES_NOTHING;
    }
}

/* A formula that is not known yet has to be put in the store. */
bool component_formula_known(const Component *c) {
    return g_formulas_held && c->formula_held == g_formulas_held && c->formula_held_age == formula_store_age();
}

int component_role(const Component *comp) {
    switch (comp->type) {
        case COMP_RESISTOR: case COMP_DC_VOLTAGE: case COMP_DC_CURRENT:
        case COMP_GROUND: case COMP_TEXT: case COMP_LABEL: case COMP_PIN: return 0;
        case COMP_EXPR_SOURCE: case COMP_EXPR_CURRENT: return PART_DRIVES;
        default: return PART_KEEPS | PART_DRIVES;
    }
}

/* ---- the noise source ----
   Its voltage depends on nothing but its seed, its name, its place and the time. So a step that is taken twice,
   a run that is paused and a run with other time steps all see the same noise, and two sources on one sheet
   differ because their names do. Where the names are the same, in a pasted source and in every copy of a block,
   the place differs (noise_place).

   One Gaussian number belongs to every T seconds. Between two of them the voltage turns from one to the next,
   g(k) cos(pi u / 2) + g(k+1) sin(pi u / 2) with u going from 0 to 1. cos^2 + sin^2 = 1, so the voltage is
   Gaussian with the same RMS at every moment and not only on average. T = pi^2 / (32 B) makes the equivalent
   noise bandwidth B: at low frequency the density is RMS / sqrt(B) volts per root hertz, it is 3 dB down close
   to B, and a filter with its corner fc far below B passes RMS sqrt(pi/2 fc / B). */
#define NOISE_SPACING (M_PI * M_PI / 32)

static unsigned long long noise_mix(unsigned long long z) {     /* the last steps of SplitMix64 */
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}

/* A Gaussian number for the k-th moment of the source with that key, the same every time it is asked for */
static double noise_number(unsigned long long key, long long k) {
    unsigned long long at = (unsigned long long)k * 0x9E3779B97F4A7C15ull;
    unsigned long long a = noise_mix(key + at), b = noise_mix(noise_mix(key ^ 0xD6E8FEB86659FD93ull) + at);
    double u1 = (double)((a >> 11) + 1) / 9007199254740992.0;   /* above 0, up to 1 */
    double u2 = (double)(b >> 11) / 9007199254740992.0;
    return sqrt(-2 * log(u1)) * cos(2 * M_PI * u2);
}

double component_noise(const Component *c, double time) {
    double band = c->props.noise_source.bandwidth, seed = c->props.noise_source.seed;
    if (!(band > 0) || !isfinite(band) || !isfinite(time) || c->noise_quiet) return 0;
    double at = time * band / NOISE_SPACING, k = floor(at), u = at - k;
    if (!(fabs(k) < 4e18)) return 0;
    unsigned long long key;
    memcpy(&key, &seed, sizeof key);
    key = noise_mix(key);
    for (const char *s = c->label; *s; s++) key = noise_mix(key ^ (unsigned long long)toupper((unsigned char)*s));
    if (c->noise_place) key = noise_mix(key ^ c->noise_place);
    return noise_number(key, (long long)k) * cos(.5 * M_PI * u) + noise_number(key, (long long)k + 1) * sin(.5 * M_PI * u);
}

/* Every number of the row turns one half wave of a cosine on and off, from T before its moment to T after it. The numbers have
   nothing to do with each other, so the density is that of one such pulse: 1/B (cos(w T) / (1 - (2 w T / pi)^2))^2. */
double component_noise_density(const Component *c, double hz) {
    const double band = c->props.noise_source.bandwidth;
    const double rms = sweep_get_value(&c->props.noise_source.amplitude_sweep, c->props.noise_source.amplitude, 0);
    if (!(band > 0) || !isfinite(band)) return 0;
    const double turns = 4 * hz * NOISE_SPACING / band, short_of = 1 - turns * turns;     /* w T in quarter turns */
    const double shape = fabs(short_of) < 1e-7 ? M_PI / 4 : cos(.5 * M_PI * turns) / short_of;
    return rms * rms / band * shape * shape;
}

double component_longest_step(Component *c, double now) {
    double f = 0;
    switch (c->type) {
        case COMP_AC_VOLTAGE:
            if (c->props.ac_voltage.amplitude == 0 && !c->props.ac_voltage.amplitude_sweep.enabled) break;
            f = sweep_get_value(&c->props.ac_voltage.frequency_sweep, c->props.ac_voltage.frequency, now);
            break;
        case COMP_AC_CURRENT: f = c->props.ac_current.amplitude != 0 ? c->props.ac_current.frequency : 0; break;
        case COMP_EXPR_SOURCE: case COMP_EXPR_CURRENT: {
            const Formula *formula = formula_of(c);
            f = formula ? formula_frequency(formula) : 0;
            break;
        }
        case COMP_SOURCE_3PH: f = c->props.source_3ph.frequency; break;
        case COMP_CLOCK: f = c->props.clock.frequency; break;
        case COMP_SQUARE_WAVE:
            f = sweep_get_value(&c->props.square_wave.frequency_sweep, c->props.square_wave.frequency, now);
            break;
        case COMP_TRIANGLE_WAVE:
            f = sweep_get_value(&c->props.triangle_wave.frequency_sweep, c->props.triangle_wave.frequency, now);
            break;
        case COMP_SAWTOOTH_WAVE:
            f = sweep_get_value(&c->props.sawtooth_wave.frequency_sweep, c->props.sawtooth_wave.frequency, now);
            break;
        case COMP_NOISE_SOURCE:         /* a step longer than its bandwidth allows would fold its noise down */
            if (!c->noise_quiet && (c->props.noise_source.amplitude != 0 || c->props.noise_source.amplitude_sweep.enabled))
                f = c->props.noise_source.bandwidth;
            break;
        default: break;
    }
    return f > 0 ? 1 / (CYCLE_STEPS * f) : INFINITY;
}

typedef struct { double at; bool jump; } Corner;

/* How long until the next place to stop, for a source `at` into its cycle. */
static double corner_wait(double at, double period, const Corner *c, int corners, double tol) {
    double next = INFINITY;
    for (int k = 0; k < corners; k++)
        for (int side = 0; side < (c[k].jump ? 2 : 1); side++) {
            double wait = c[k].at + (!c[k].jump ? 0 : side ? .5 * tol : -tol) - at;
            while (wait <= .1 * tol) wait += period;
            next = smaller(next, wait);
        }
    return next;
}

/* *cycle is 0 if it plays once. */
double component_pwl_time(const Component *c, double time, double *cycle) {
    int n = c->props.pwl_source.num_points;
    double from = c->props.pwl_source.repeat_from, period = c->props.pwl_source.repeat_period;
    *cycle = 0;
    if (n < 2 || !c->props.pwl_source.repeat) return time;
    if (!(period > 0)) period = c->props.pwl_source.times[n-1] - from;
    if (!(period > 0)) return time;
    *cycle = period;
    return time < from ? time : from + fmod(time - from, period);
}

bool component_formula_timed(const Component *c) {
    const Formula *f = formula_of(c);
    return !f || formula_reads_time(f);
}

bool component_formula_paces(const Component *c) {
    const Formula *f = formula_of(c);
    return f && (formula_frequency(f) > 0 || isfinite(formula_next_corner(f, -INFINITY, NULL)));
}

double component_next_edge(Component *c, double now, double dt, double tol) {
    double period = 0, shift = 0;
    Corner at[4] = {0};
    int n = 0;
    switch (c->type) {
        case COMP_SQUARE_WAVE: {
            if (c->props.square_wave.amplitude == 0 || c->props.square_wave.frequency_sweep.enabled) break;
            period = 1 / c->props.square_wave.frequency;
            shift = c->props.square_wave.phase / 360 * period;
            double high = c->props.square_wave.duty * period;
            double rise = smaller(larger(0, c->props.square_wave.rise_time), high * .5);
            double fall = smaller(larger(0, c->props.square_wave.fall_time), (period - high) * .5);
            bool up = rise <= .5 * tol, down = fall <= .5 * tol;
            at[n++] = (Corner){0, up};
            if (!up) at[n++] = (Corner){rise, false};
            at[n++] = (Corner){high, down};
            if (!down) at[n++] = (Corner){high + fall, false};
            break;
        }
        case COMP_CLOCK:
            period = 1 / c->props.clock.frequency;
            at[n++] = (Corner){0, true};
            at[n++] = (Corner){c->props.clock.duty * period, true};
            break;
        case COMP_TRIANGLE_WAVE:
            if (c->props.triangle_wave.frequency_sweep.enabled) break;
            period = 1 / c->props.triangle_wave.frequency;
            shift = c->props.triangle_wave.phase / 360 * period;
            at[n++] = (Corner){0, false};
            at[n++] = (Corner){.5 * period, false};
            break;
        case COMP_SAWTOOTH_WAVE:
            if (c->props.sawtooth_wave.frequency_sweep.enabled) break;
            period = 1 / c->props.sawtooth_wave.frequency;
            shift = c->props.sawtooth_wave.phase / 360 * period;
            at[n++] = (Corner){0, true};
            break;
        case COMP_PULSE_SOURCE: case COMP_PULSE_CURRENT: {
            if (c->props.pulse_source.v_high == c->props.pulse_source.v_low) break;
            period = c->props.pulse_source.period;
            shift = -c->props.pulse_source.delay;
            double rise = larger(0, c->props.pulse_source.rise_time), fall = larger(0, c->props.pulse_source.fall_time);
            double width = c->props.pulse_source.pulse_width;
            if (c->type == COMP_PULSE_CURRENT || c->props.pulse_source.spice_timing) width += rise;
            else {
                rise = smaller(rise, width * .5);
                if (period > width) fall = smaller(fall, (period - width) * .5);
            }
            bool up = rise <= .5 * tol, down = fall <= .5 * tol;
            at[n++] = (Corner){0, up};
            if (!up) at[n++] = (Corner){rise, false};
            at[n++] = (Corner){width, down};
            if (!down) at[n++] = (Corner){width + fall, false};
            /* Nothing before the delay is up but the first edge. */
            if (now + shift < -.1 * tol) {
                double wait = -(now + shift) - (up ? tol : 0);
                return now + (wait > .1 * tol ? wait : wait + 1.5 * tol);
            }
            break;
        }
        case COMP_EXPR_SOURCE: case COMP_EXPR_CURRENT: {
            const Formula *f = formula_of(c);
            double from = now - tol, next;
            bool jump;
            while (f && isfinite(from = formula_next_corner(f, from, &jump)))
                for (int side = 0; side < (jump ? 2 : 1); side++) {
                    next = from + (!jump ? 0 : side ? .5 * tol : -tol);
                    if (next > now + .1 * tol) return next;
                }
            return INFINITY;
        }
        case COMP_PWL_SOURCE: {
            int points = c->props.pwl_source.num_points;
            const double *t = c->props.pwl_source.times;
            double cycle, base = 0, next = INFINITY, from = c->props.pwl_source.repeat_from;
            bool coarse = false;
            component_pwl_time(c, now, &cycle);
            if (cycle > 0) {
                /* What goes round faster than the samples is left to the size of the steps, all but a jump
                   written as two points at one time. A ramp is followed by short steps wherever they fall.
                   Such a jump has no steps on it: it is seen only from a stop on either side, and a clock
                   that is not stopped at loses pulses. */
                coarse = !(cycle > 4 * dt);
                base = floor(larger(0, now - from) / cycle) * cycle;
            }
            for (int turn = 0; turn < (cycle > 0 ? 2 : 1); turn++, base += cycle)
                for (int k = 0; k < points; k++) {
                    if (base > 0 && t[k] < from) continue;
                    bool pair = k + 1 < points && t[k+1] - t[k] <= .5 * tol;
                    bool wraps = cycle > 0 && (k == 0 ? from <= 0 : t[k] >= from && t[k-1] < from);
                    bool jump = pair || wraps;
                    if (coarse && !pair) continue;
                    for (int side = 0; side < (jump ? 2 : 1); side++) {
                        double stop = base + t[k] + (!jump ? 0 : side ? .5 * tol : -tol);
                        if (stop > now + .1 * tol) next = smaller(next, stop);
                    }
                }
            return next;
        }
        default: break;
    }
    if (!n || !isfinite(period) || !(period > 4 * dt)) return INFINITY;
    double t = fmod(now + shift, period);
    return now + corner_wait(t < 0 ? t + period : t, period, at, n, tol);
}

/* A smooth incremental storage curve and its integral. A positive floor
   keeps the tangent positive even far beyond the useful operating range.
   Subtract angles with atan2 so a small ripple on a large DC bias keeps
   its precision and a reversal through zero stays on the right branch. */
static double storage_slope(double x, double knee, double base) {
    double t = x / knee;
    return base + (1 - base) / (1 + t*t);
}

static double storage_change(double x, double prev, double knee, double base) {
    return base * (x - prev) + (1 - base) * knee * atan2(knee * (x - prev), knee*knee + x*prev);
}

static double winding_knee(const Component *comp, double *base) {
    *base = comp->props.inductor.sat_floor;
    if (!(*base > 0 && *base < .7)) *base = .1;
    return sqrt((.7 - *base) / .3) * comp->props.inductor.i_sat;
}

double component_incremental_inductance(const Component *comp, double current) {
    double l = comp->props.inductor.inductance, base;
    if (comp->props.inductor.ideal || !(comp->props.inductor.i_sat > 0)) return l;
    double knee = winding_knee(comp, &base);
    /* Infinitesimal closed excursions move only the reversible part.
       A major-loop tangent would overestimate a small AC ripple. */
    double slope = storage_slope(current, knee, base);
    if (comp->props.inductor.i_coerc > 0) slope = base + .2 * (slope - base);
    return l * slope;
}

/* ---- The transformer ----
   Two windings on one core, as the primary sees them:

        P1 --R1--+---- leakage ----+--( 1 : N )--R2-- S1        each half of the core is a magnetizing
                 |                 |                            inductance beside half of what the core loses
             half the core     half the core
                 |                 |
        P2 ------+-----------------+--( 1 : N )------ S2

   The core stands on both sides of the leakage because each winding has flux of its own next to it, and with a core in
   saturation it matters which one is fed. A tapped secondary is two windings on the second half.

   The unknowns are the winding currents and, for either half, x: its flux linkage in the amps that it would take if the
   core never saturated. Flux and not current is what adds up from step to step, and an amp is a size that suits the solver
   for a ferrite bead and for a substation. Then

        amps(x) = x + (mu - 1) w (soft((x - knee) / w) - soft((-x - knee) / w)),     soft(u) = ln(1 + e^u).

   Far above the knee this is a straight line with the inductance of the winding in air, L / mu. Its width is not a setting.
   Measured cores turn over more sharply the more the core does for them, and one rule fits them: the inductance has halved
   at 80 % of the knee, so w = 0.2 knee / ln(mu - 1), held at a mu of 13 for cores that do less. The knee follows from the
   number that data sheets print, the magnetizing current that takes 30 % off the inductance.

   What is not here: the core loses watts as a resistance would, which is right at one frequency and one voltage, and it has
   no remanence, so it starts demagnetized. */
static double soft(double u) { return larger(u, 0) + log1p(exp(-fabs(u))); }

static double transformer_core(const Component *comp, double x, double *slope) {
    const double steep = comp->props.transformer.core_mu - 1, sat = comp->props.transformer.i_sat;
    *slope = 1;
    if (!(sat > 0) || !(steep >= 1)) return x;
    const double share = .2 / larger(log(steep), 2.5), s = 3. / 7 / steep;      /* at sat the slope is 1 + steep s = 10/7 */
    const double knee = sat / (1 + share * (log(s / (1 - s)) - steep * log1p(-s))), w = share * knee;
    const double up = (x - knee) / w, down = (-x - knee) / w;
    *slope = 1 + steep * (1 / (1 + exp(-up)) + 1 / (1 + exp(-down)));
    return x + steep * w * (soft(up) - soft(down));
}

/* A winding of no resistance across a source would carry any current at the operating point. */
double component_winding_ohms(const Component *comp, int k) {
    double r = !k ? comp->props.transformer.r_primary
             : comp->props.transformer.r_secondary / (comp->type == COMP_TRANSFORMER_CT ? 2 : 1);
    return larger(1e-9, r);
}
static double turns_per_winding(const Component *comp) {
    return comp->props.transformer.turns_ratio / (comp->type == COMP_TRANSFORMER_CT ? 2 : 1);
}

double component_transformer_heat(const Component *comp, const double *amps, double primary, double secondary) {
    double watts = 0, loss = comp->props.transformer.r_core;
    const int windings = comp->type == COMP_TRANSFORMER_CT ? 3 : 2;
    for (int k = 0; k < windings; k++) watts += amps[k] * amps[k] * component_winding_ohms(comp, k);
    if (!(loss > 0)) return watts;
    double a = primary - amps[0] * component_winding_ohms(comp, 0);
    double b = (secondary - amps[1] * component_winding_ohms(comp, 1)) / turns_per_winding(comp);
    return watts + (a * a + b * b) / (2 * loss);
}

/* Scalar play model. Each irreversible coordinate stays pinned until
   the applied current crosses its own dead band. This gives return
   point memory without retaining an unbounded stack of reversals.
   Use the same monotone saturating curve for each contribution.
   Integrate the change directly to retain small ripples on a DC bias. */
static double core_change(const Component *c, const MagneticHistory *old, double i,
                          MagneticHistory *next, double *tangent, double *work) {
    static const double weight[] = {.2, .4, .2};
    double base, knee = winding_knee(c, &base);
    double l = c->props.inductor.inductance, scale = l * (1-base);
    double delta = l*base*(i-old->current) + .2*scale*storage_change(i, old->current, knee, 0);
    *tangent = l*base + .2*scale*storage_slope(i, knee, 0);
    *work = 0;
    for (int j = 0; j < 3; ++j) {
        double h = (.5 + .5*j) * c->props.inductor.i_coerc;
        double p = CLAMP(old->play[j], i-h, i+h);
        next->play[j] = p;
        double change = weight[j]*scale*storage_change(p, old->play[j], knee, 0);
        delta += change;
        if (p != old->play[j]) *tangent += weight[j]*scale*storage_slope(p, knee, 0);
        /* During motion i = p +/- h. Only h |d(flux)| is heat.
           The integral of p d(flux) is reversible stored energy. */
        *work += h*fabs(change);
    }
    next->current = i;
    next->flux = old->flux + delta;
    return delta;
}

/* ---- The lamp ----
   A straight tungsten wire in a vacuum, sized by what is printed on the lamp.

   Its resistance follows its temperature (White and Minges' fit to the resistivity of tungsten, 100 to 3600 K, as
   printed in Tolias et al., arXiv:1703.06302). It loses heat by radiation alone: its surface times its total
   emittance (Cezairliyan and McClure, J. Res. NBS 75A, 283 (1971): 0.2627 + 2.770e-5 T from 2300 to 3400 K, held
   at those two values outside that range). It stores heat as its mass times tungsten's heat capacity (Tolias et
   al. again). The rated voltage and power give its hot resistance, and the temperature it runs at there gives the
   wire's diameter and length, so no number is left to choose.

   What is not here: a coiled filament shades itself and a gas filling carries heat away. Both make a real lamp
   slower than this one: by about a fifth for a 120 V, 10 W lamp and by more for larger ones, going by the heating
   times of General Electric's bulletin as Agrawal quotes them (World News of Natural Sciences 15 (2017) 86).
   Below 2300 K the emittance is taken too high, so a lamp run far under its voltage sits
   cooler here than a real one. */
#define LAMP_MELT 3695.0        /* K */
#define LAMP_ROOM 298.15        /* K: where a cold resistance is read, and where a rating holds */
#define LAMP_KELVIN 2500.0      /* a filament at its rating, unless a cold resistance says otherwise */
#define LAMP_LIGHT 25924.0      /* K: h c / (k 555 nm), for the light the eye sees by Wien's law */

static double tungsten_ohm(double t) {              /* micro-ohm cm */
    return -0.9680 + t * (1.9274e-2 + t * (7.8260e-6 + t * (-1.8517e-9 + t * 2.0790e-13)));
}
static double tungsten_ohm_slope(double t) {
    return 1.9274e-2 + t * (2 * 7.8260e-6 + t * (3 * -1.8517e-9 + t * 4 * 2.0790e-13));
}
static double tungsten_heat(double t) {             /* J/mol, up to a constant: the integral of the next one */
    double x = smaller(t, 3080);
    double h = x * (21.868372 + x * (8.068661e-3 / 2 + x * (-3.756196e-6 / 3 + x * 1.075862e-9 / 4))) - 1.406637e4 / x;
    if (t > 3080) h += 2.022 * (t - 3080) + 1.315e-2 / 2 * (t * t - 3080.0 * 3080);
    return h;
}
static double tungsten_heat_slope(double t) {       /* J/(mol K) */
    if (t > 3080) return 2.022 + 1.315e-2 * t;
    return 21.868372 + t * (8.068661e-3 + t * (-3.756196e-6 + t * 1.075862e-9)) + 1.406637e4 / (t * t);
}
static double tungsten_emittance(double t) {
    return 0.2627 + 2.770e-5 * smaller(larger(t, 2300), 3400);
}

/* At its rating: the filament's temperature and resistance, its surface times Stefan's constant (W/K^4), and how
   much tungsten is in it (mol). */
typedef struct { double hot, ohms, surface, mol; } Filament;

/* How hot the filament runs at its rating. A lamp from a file older than this model has whatever those bytes
   held, which is nothing: anything that is no filament temperature reads as the usual one. */
static double lamp_rated(const Component *c) {
    double k = c->props.lamp.filament_k;
    return k >= 1500 && k <= 3400 ? k : LAMP_KELVIN;
}

/* False for a lamp that is only its rated resistance; `ohms` is set either way. */
static bool lamp_filament(const Component *c, Filament *f) {
    const double volts = c->props.lamp.voltage_rating, watts = c->props.lamp.power_rating;
    bool rated = volts > 0 && watts > 0;
    memset(f, 0, sizeof *f);
    f->ohms = rated ? larger(volts * volts / watts, 1e-6) : 1e3;
    if (c->props.lamp.ideal || !rated) return false;
    f->hot = lamp_rated(c);
    f->surface = watts / (tungsten_emittance(f->hot) * (pow(f->hot, 4) - pow(LAMP_ROOM, 4)));
    double area = f->surface / 5.670374419e-8;
    double across = cbrt(4 * 1e-8 * tungsten_ohm(f->hot) * area / (M_PI * M_PI * f->ohms));
    f->mol = 19250.0 * across * area / 4 / 183.85e-3;
    return true;
}

static double lamp_ohms_at(const Filament *f, double kelvin) {
    return f->ohms * tungsten_ohm(kelvin) / tungsten_ohm(f->hot);
}

/* The filament's temperature with `volts` across the lamp: at the end of a step of dt that began at `from`, or,
   without a step, where it comes to rest. *slope gets dI/dV there, the step or the rest included. There is one
   answer: every term of the balance rises with temperature. */
static double lamp_settle(const Filament *f, double volts, double from, double dt, double *slope) {
    const double room = g_environment.temperature + 273.15, room4 = room * room * room * room;
    const bool step = from > 0 && dt > 0 && dt < 1e8;
    const double base = step ? tungsten_heat(from) : 0, rate = step ? f->mol / dt : 0, scale = f->ohms / tungsten_ohm(f->hot);
    double low = step ? smaller(from, room) : room, high = 6000, t = step ? larger(from, low) : smaller(f->hot, high);
    double ohms = 0, lean = 0, tilt = 0;
    for (int k = 0; k < 80; k++) {
        ohms = scale * tungsten_ohm(t);
        tilt = scale * tungsten_ohm_slope(t);
        double e = tungsten_emittance(t), cube = t * t * t;
        double left = rate * (tungsten_heat(t) - base) + f->surface * e * (cube * t - room4) - volts * volts / ohms;
        lean = rate * tungsten_heat_slope(t) + f->surface * (4 * e * cube + (t > 2300 && t < 3400 ? 2.770e-5 * (cube * t - room4) : 0)) +
               volts * volts * tilt / (ohms * ohms);
        if (left > 0) high = t;
        else low = t;
        double next = t - left / lean;
        if (!(next > low && next < high)) next = .5 * (low + high);
        bool there = fabs(next - t) <= 1e-12 * t;
        t = next;
        if (there) break;
    }
    ohms = scale * tungsten_ohm(t);
    tilt = scale * tungsten_ohm_slope(t);
    /* dI/dV = (1 + 2 V^2 g' / F_T) / R, with g' = -R'/R^2. Across a step that heats the filament most of the way
       it can turn negative; such a step is not kept, and a floor lets the solve that tries it carry on. */
    *slope = larger(.05, 1 - 2 * volts * volts * tilt / (ohms * ohms * lean)) / ohms;
    return t;
}

static double lamp_volts(const Component *c, const Vector *solution, const int *map) {
    double v = 0;
    for (int j = 0; j < 2; ++j) {
        int n = c->node_ids[j];
        if (map && n > 0) n = map[n];
        if (n > 0) v += (j ? -1 : 1) * vector_get(solution, n-1);
    }
    return v;
}

/* Its filament's temperature now, in kelvin. Zero for a lamp that has none, or none yet. */
double component_lamp_kelvin(const Component *c) {
    return c && c->type == COMP_LAMP && !c->props.lamp.ideal ? c->history.filament : 0;
}

/* How hot its filament runs at its rating, in kelvin. */
double component_lamp_rated_kelvin(const Component *c) {
    if (!c || c->type != COMP_LAMP) return 0;
    return lamp_rated(c);
}

/* Its resistance now: what its rating gives, or its filament's as hot as it is. */
double component_lamp_ohms(const Component *c) {
    Filament f;
    if (!c || c->type != COMP_LAMP) return 0;
    if (!lamp_filament(c, &f)) return f.ohms;
    return lamp_ohms_at(&f, c->history.filament > 0 ? c->history.filament : LAMP_ROOM);
}

/* What a meter reads across it cold, at 25 C. */
double component_lamp_cold_ohms(const Component *c) {
    Filament f;
    if (!c || c->type != COMP_LAMP) return 0;
    bool ideal = c->props.lamp.ideal;
    ((Component *)c)->props.lamp.ideal = false;
    bool has = lamp_filament(c, &f);
    ((Component *)c)->props.lamp.ideal = ideal;
    return has ? lamp_ohms_at(&f, LAMP_ROOM) : f.ohms;
}

/* A cold resistance typed in says how hot the filament runs at its rating: tungsten's resistance is a known
   multiple of its cold one at each temperature. Refused where that is no lamp: under 1500 K, or over the 3400 K
   the emittance is known to. */
bool component_lamp_cold(Component *c, double ohms) {
    if (!c || c->type != COMP_LAMP || !(ohms > 0)) return false;
    const double volts = c->props.lamp.voltage_rating, watts = c->props.lamp.power_rating;
    if (!(volts > 0 && watts > 0)) return false;
    double ratio = volts * volts / watts / ohms, low = 1500, high = 3400;
    if (ratio < tungsten_ohm(low) / tungsten_ohm(LAMP_ROOM) || ratio > tungsten_ohm(high) / tungsten_ohm(LAMP_ROOM)) return false;
    for (int k = 0; k < 60; k++) {
        double mid = .5 * (low + high);
        if (tungsten_ohm(mid) / tungsten_ohm(LAMP_ROOM) > ratio) high = mid;
        else low = mid;
    }
    c->props.lamp.filament_k = .5 * (low + high);
    return true;
}

/* How far a trial step would move the filament, as a share of its temperature. */
double component_lamp_trial(const Component *c, double volts, double dt) {
    Filament f;
    double slope;
    if (!c || c->type != COMP_LAMP || c->thermal.failed || !(dt > 0) || !(c->history.filament > 0) || !lamp_filament(c, &f)) return 0;
    return fabs(lamp_settle(&f, volts, c->history.filament, dt, &slope) - c->history.filament) / c->history.filament;
}

/* The filament at the end of a step that was kept, or, with no step, at rest at the operating point. The light is
   what the eye would see of it, as a share of what it gives at its rating: Wien's law at 555 nm. */
void component_lamp_accept(Component *c, const Vector *solution, const int *map, int nn, double dt) {
    (void)nn;
    Filament f;
    if (c->type != COMP_LAMP) return;
    double volts = c->thermal.failed ? 0 : lamp_volts(c, solution, map), slope;
    if (!lamp_filament(c, &f)) {
        c->history.filament = 0;
        c->props.lamp.brightness = c->props.lamp.power_rating > 0 ? smaller(4, volts * volts / f.ohms / c->props.lamp.power_rating) : 0;
        return;
    }
    double t = lamp_settle(&f, volts, dt > 0 ? c->history.filament : 0, dt, &slope);
    c->history.filament = t;
    c->props.lamp.brightness = smaller(4, exp(LAMP_LIGHT * (1 / f.hot - 1 / t)));
}

static void stamp_lamp(Component *comp, Matrix *A, Vector *b, const int *n, const Vector *x, double dt) {
    Filament f;
    if (!lamp_filament(comp, &f)) {
        STAMP_CONDUCTANCE(n[0], n[1], 1.0 / f.ohms);
        return;
    }
    const DeviceHistory *st = g_stamp_read_only ? &comp->history_solve : &comp->history;
    double volts = x ? (n[0] > 0 ? vector_get(x, n[0]-1) : 0) - (n[1] > 0 ? vector_get(x, n[1]-1) : 0) : 0, slope;
    double t = lamp_settle(&f, volts, g_stamp_prev_step ? st->filament : 0, dt, &slope);
    double rest = volts / lamp_ohms_at(&f, t) - slope * volts;
    STAMP_CONDUCTANCE(n[0], n[1], slope);
    if (n[0] > 0) vector_add(b, n[0]-1, -rest);
    if (n[1] > 0) vector_add(b, n[1]-1, rest);
}

/* ---- A Schottky diode's forward voltage ----
   The one number its panel takes. It is the drop at 1 mA and 25 C, and typing it sets the saturation current that
   gives that drop with the part's emission coefficient: the junction has no other place to keep a voltage. */
#define SCHOTTKY_AMPS 1e-3

double component_schottky_volts(const Component *c) {
    if (!c || c->type != COMP_SCHOTTKY || !(c->props.schottky.is > 0)) return 0;
    return c->props.schottky.n * 8.617333262e-5 * 298.15 * log1p(SCHOTTKY_AMPS / c->props.schottky.is);
}

bool component_schottky_drop(Component *c, double volts) {
    if (!c || c->type != COMP_SCHOTTKY || !(volts > 0) || !(c->props.schottky.n > 0)) return false;
    double is = SCHOTTKY_AMPS / expm1(volts / (c->props.schottky.n * 8.617333262e-5 * 298.15));
    if (!(is > 0) || !isfinite(is)) return false;
    c->props.schottky.is = is;
    return true;
}

/* DC follows the initial magnetization curve from a demagnetized
   core. Never count its initial stored energy as a transient loss. */
void component_core_accept(Component *c, const Vector *solution, const int *map, int nn, double dt) {
    if (c->type != COMP_INDUCTOR || c->props.inductor.ideal ||
        !(c->props.inductor.i_coerc > 0 && c->props.inductor.i_sat > 0) || c->voltage_var_idx < 0) return;
    double i = vector_get(solution, nn + c->voltage_var_idx);
    double rp = c->props.inductor.r_parallel;
    if (dt <= 0 && c->props.inductor.zero_start) i = 0;
    else if (rp > 0) {
        double vm = -i * larger(0, c->props.inductor.dcr);
        for (int j = 0; j < 2; ++j) {
            int n = c->node_ids[j];
            if (map && n > 0) n = map[n];
            if (n > 0) vm += (j ? -1 : 1) * vector_get(solution, n-1);
        }
        i -= vm/rp;
    }
    MagneticHistory next;
    double tangent, work;
    core_change(c, &c->history.core, i, &next, &tangent, &work);
    next.watts = dt > 0 ? work/dt : 0;
    c->history.core = next;
}

double component_incremental_capacitance(const Component *comp, double bias) {
    double c = comp->props.capacitor.capacitance, h = comp->props.capacitor.v_half;
    if (comp->props.capacitor.ideal || !(h > 0)) return c;
    if (comp->props.capacitor.smooth_bias) return c * storage_slope(bias, sqrt(0.8) * h, 0.1);
    return c / (1 + fabs(bias) / h);
}

/* Integrate differential capacitance between the two internal voltages.
   The reciprocal model has Q = C0 h sign(v) log(1 + |v|/h). */
static double ceramic_delta_q(const Component *comp, double v, double prev) {
    double c = comp->props.capacitor.capacitance, h = comp->props.capacitor.v_half;
    if (comp->props.capacitor.smooth_bias)
        return c * storage_change(v, prev, sqrt(0.8) * h, 0.1);
    double a = fabs(v), b = fabs(prev);
    if ((v < 0) != (prev < 0))
        return copysign(c * h * (log1p(a/h) + log1p(b/h)), v - prev);
    return copysign(c * h * log1p(fabs(v-prev)/(h + smaller(a,b))), v - prev);
}

/* Capacitor branch companion: theta-method C, plus ESR / ESL / leakage when the part is
   not in ideal mode. Derivation (i = terminal 0 -> 1, K = (1-theta)/theta):

     v_C  = v_C,prev + (i + K i_prev) / Geq          theta method on the capacitor, see below
     v_L  = R_L (i - i_prev) - B                     on the parasitic inductance, see esl_companion
     v_br = v_C + i ESR + v_L
   =>  i = (v_br - E) / R_tot,   R_tot = 1/Geq + ESR + R_L,   E = v_C,prev + K i_prev/Geq - R_L i_prev - B

   At the operating point there is no history, so K = 0 and v_C,prev is the terminal voltage:
   the expression collapses to the plain companion. */
static double storage_theta(const Component *comp) {
    const StorageRule *s = &comp->storage;
    if (s->alone > 0) return s->alone;
    return s->theta < .5 ? 1 : s->tune > 1 ? s->theta * s->tune : s->theta;
}

/* What the history adds to the companion for the rate at the start of the step, K times that rate. The tuned rule is
   M (x1 - x0) = h (k (r0 + r1)/2 - (k - 1) still), so there it is r0 less 2 (k - 1)/k of what does not swing. */
static double storage_carry(const Component *comp, double rate) {
    const StorageRule *s = &comp->storage;
    if (s->alone > 0) return 0;
    if (s->tune > 1) return rate - 2 * (s->tune - 1) / s->tune * s->still;
    double theta = storage_theta(comp);
    return (1 - theta) / theta * rate;
}

/* The average of a rate over the step, as the rule takes it: what has moved in the step, divided by its length */
static double storage_average(const StorageRule *s, int i, double rate) {
    if (s->alone > 0) return s->alone * rate;
    if (s->tune > 1 && !i) return s->tune * (rate + s->rate[i][0]) / 2 - (s->tune - 1) * s->still;
    return s->theta * rate + (1 - s->theta) * s->rate[i][0];
}

/* The voltage on a parasitic inductance, R_L (i - i_prev) - B, from the slope at the end of a parabola through the
   last three currents (the second-order backward difference). Backward Euler takes a hundred times the energy out of
   such a ring that its resistance does. The trapezoidal rule takes none, and none out of its own swings either, which
   nothing here would show. After a step of another size, or at the start, a line through two currents has to do. */
static double esl_companion(const DeviceHistory *st, double esl, double dt, double *given) {
    double last = st->esl_dt;
    *given = 0;
    if (!(last > 0) || dt > 2.4 * last) return esl / dt;
    double bend = dt / (dt + last);
    *given = bend * st->esl_v;
    return esl * (1 + bend) / dt;
}

CapCompanion component_cap_companion(const Component *comp, double dt, bool trans, double v_prev, double v_trial) {
    CapCompanion cc = {0};
    if (!comp || dt <= 0) return cc;
    double C = (comp->type == COMP_CAPACITOR)   ? comp->props.capacitor.capacitance :
               (comp->type == COMP_TOROID)      ? toroid_capacitance(comp)
                                                : comp->props.capacitor_elec.capacitance;
    if (C <= 0) return cc;
    const double THETA = storage_theta(comp);
    cc.Geq = trans ? C / (THETA * dt) : C / dt;
    /* Models that want a node held for ever use a gigafarad. That is a siemens over the 1e9 s of an operating
       point, and through a gigohm it would take longer to charge than anyone waits. */
    if (!trans && dt > 1e8) cc.Geq = smaller(cc.Geq, 1e-15);
    cc.K   = trans ? (1.0 - THETA) / THETA : 0.0;

    double esr = 0, esl = 0, leak = 0;
    if (comp->type == COMP_CAPACITOR && !comp->props.capacitor.ideal) {
        esr = comp->props.capacitor.esr; esl = comp->props.capacitor.esl; leak = comp->props.capacitor.leakage;
    } else if (comp->type == COMP_CAPACITOR_ELEC && !comp->props.capacitor_elec.ideal) {
        esr = comp->props.capacitor_elec.esr; leak = comp->props.capacitor_elec.leakage;
    }
    if (esr < 0) esr = 0;
    if (esl < 0) esl = 0;
    /* Initial condition. At the operating point a capacitor that was given a starting voltage
       is stamped as a stiff source of that value, so the NODES come out consistent with it. .
       Seeding only the stored state would leave the first transient step with a companion that
       believes 24 V while the node sits at 0, and the branch current that implies is enormous. */
    double ic = (comp->type == COMP_CAPACITOR)      ? comp->props.capacitor.voltage :
                (comp->type == COMP_CAPACITOR_ELEC) ? comp->props.capacitor_elec.voltage : 0.0;
    if (!trans && (ic != 0.0 || (comp->type == COMP_CAPACITOR && comp->props.capacitor.force_zero))) {
        cc.G = 1000.0;                        /* 1 mohm: stiff enough to hold it, soft enough to solve */
        cc.Ieq = cc.G * ic;
        cc.Geq = cc.G; cc.K = 0; cc.G_leak = 0;
        return cc;
    }
    double given = 0;                         /* a parasitic inductance has no operating-point drop */
    double R_L = trans && esl > 0 ? esl_companion(g_stamp_read_only ? &comp->history_solve : &comp->history, esl, dt, &given) : 0;
    /* the state this step's solve used - see trap_i_solve in component.h */
    double st_i  = g_stamp_read_only ? comp->trap_i_solve : comp->trap_i_prev;
    double st_vc = g_stamp_read_only ? comp->cap_vc_solve : comp->cap_vc;
    double i_prev = trans ? st_i : 0.0;
    double carry = trans ? storage_carry(comp, i_prev) : 0;
    double vc_prev = trans ? st_vc : v_prev;
    cc.G_leak = (leak > 0) ? 1.0 / leak : 0.0;
    /* A series chain of passive R || C sections. Eliminate each internal
       voltage by backward Euler before solving for the main capacitor's
       charge. Both equations must see the same history voltage. */
    double loss = 0;
    if (trans && comp->type == COMP_CAPACITOR && !comp->props.capacitor.ideal) {
        const DeviceHistory *st = g_stamp_read_only ? &comp->history_solve : &comp->history;
        for (int j = 0; j < 3; ++j) {
            double r = comp->props.capacitor.loss_r[j], hz = comp->props.capacitor.loss_hz[j];
            if (!(r > 0 && hz > 0)) continue;
            double x = 2 * M_PI * dt * hz;
            cc.loss_e[j] = st->loss_v[j] / (1 + x);
            cc.loss_r[j] = r / (1 + 1/x);
            loss += cc.loss_e[j];
            esr += cc.loss_r[j];
        }
    }

    if (trans && comp->type == COMP_CAPACITOR && !comp->props.capacitor.ideal &&
        comp->props.capacitor.v_half > 0) {
        /* Eliminate the series branch locally. Solve the monotone equation
           dVc + R dQ/(theta dt) = drive without changing accepted history.
           Its root lies between zero and drive, even on polarity reversal. */
        double r = esr + R_L, step = THETA * dt;
        double drive = (v_trial - vc_prev) - loss + R_L * i_prev + r * carry + given;
        double lo = smaller(0, drive), hi = larger(0, drive);
        double d = drive / (1 + r * component_incremental_capacitance(comp, vc_prev) / step);
        for (int iter = 0; r > 0 && iter < 48; ++iter) {
            double vc = vc_prev + d;
            double f = d + r * ceramic_delta_q(comp, vc, vc_prev) / step - drive;
            double next = d - f / (1 + r * component_incremental_capacitance(comp, vc) / step);
            if (fabs(next - d) <= 1e-14 * (1 + fabs(vc))) break;
            if (f < 0) lo = d; else hi = d;
            d = (next > lo && next < hi) ? next : (lo + hi) * 0.5;
        }
        cc.vc = vc_prev + d;
        cc.Geq = component_incremental_capacitance(comp, cc.vc) / step;
        cc.G = cc.Geq / (1 + r * cc.Geq);
        /* Use the better conditioned side of the series equation. */
        double current = r * cc.Geq > 1
            ? ((v_trial - vc_prev) - loss - d + R_L * i_prev + given) / r
            : ceramic_delta_q(comp, cc.vc, vc_prev) / step - carry;
        cc.Ieq = cc.G * v_trial - current;
        return cc;
    }

    double r = esr + R_L;
    double denom = 1.0 + r * cc.Geq;
    double E0 = vc_prev + loss - R_L * i_prev - given;
    cc.G = cc.Geq / denom;
    cc.Ieq = cc.G * E0 + carry / denom;
    cc.vc = vc_prev + (v_trial - E0 + r * carry) / denom;
    return cc;
}

static double volts_across(const Vector *x, const int *n) {
    return (n[0] > 0 ? vector_get(x, n[0]-1) : 0) - (n[1] > 0 ? vector_get(x, n[1]-1) : 0);
}

/* ---- Which rule each step uses ----
   theta = 1/2 is the trapezoidal rule. It takes no energy from a tank and its error falls with the
   square of the step, but where a rate jumps in a circuit too fast for the step, it overshoots by the
   size of the jump and then swings either side of the answer. theta = 1, backward Euler, does neither
   and is first order.

   So a part runs on 1/2 until its own rate jumps and would swing, and that one step is solved again
   with 1. Every part takes it so if the step can be made short enough to lose nothing: where only charge
   meets charge, a node keeps what it holds as long as all of them count current by the same rule. A
   tank drawn with eight points a cycle looks like a string of jumps too, but it does not swing, and
   damping it would take its energy away. storage_echo tells the two apart. What is
   left in memory then is the average rate over that step, which is the rate at its middle. Fitting
   a parabola through it gives the next step theta = (1 + w)/(1 + 2w) for a step ratio w. That is
   the second-order backward difference formula, which does not ring either. After it 1/2 is safe. */
static int storage_rates(const Component *comp, const Vector *now, const Vector *prev, const int *map, int nn,
                         double dt, double *rate, double *noise, double *feed, double *hold) {
    int a = comp->node_ids[0], b = comp->type == COMP_TOROID ? 0 : comp->node_ids[1];
    if (map) {
        a = a >= 0 && a < MAX_NODES ? map[a] : 0;
        b = b >= 0 && b < MAX_NODES ? map[b] : 0;
    }
    double va = a > 0 ? vector_get((Vector *)now, a-1) : 0, vb = b > 0 ? vector_get((Vector *)now, b-1) : 0;
    /* A microvolt, plus a part in a million, is as closely as Newton knows a voltage. */
    double v = va - vb, blur = 1e-6 * (1 + larger(fabs(va), fabs(vb)));
    int k = nn + comp->voltage_var_idx;
    double pa = prev && a > 0 ? vector_get((Vector *)prev, a-1) : 0;
    double pb = prev && b > 0 ? vector_get((Vector *)prev, b-1) : 0;
    for (int i = 0; i < comp->charges; i++) {
        const DeviceCharge *q = &comp->charge[i];
        const int far[] = {q->a, q->c}, farther[] = {q->a, q->d}, across[] = {q->a, q->b};
        double most = larger(q->a > 0 ? fabs(vector_get(now, q->a-1)) : 0, q->b > 0 ? fabs(vector_get(now, q->b-1)) : 0);
        rate[i] = q->g * volts_across(now, across) + q->gx * volts_across(now, far) + q->gy * volts_across(now, farther) - q->eq;
        /* What a junction stores while it is off grows a thousandfold a step, from next to nothing. A
           femtoamp moves even a gigohm by no more than that microvolt. */
        noise[i] = (fabs(q->g) + fabs(q->gy)) * 1e-6 * (1 + most) + 1e-15;
        feed[i] = 1;
        hold[i] = q->gy ? q->g + q->gx + q->gy : q->g;
    }
    if (comp->charges) return comp->charges;
    if (comp->type == COMP_VA) {        /* each rate is an unknown of its own */
        int n = va_rates(comp);
        if (n > STORAGE_RATES) return 0;
        for (int i = 0; i < n; i++) {
            rate[i] = vector_get(now, k + va_rate_row(comp, i));
            noise[i] = comp->va.blur[i] + 1e-15;
            feed[i] = 1;
        }
        return n;
    }
    switch (comp->type) {
        case COMP_CAPACITOR: case COMP_CAPACITOR_ELEC: case COMP_TOROID:
            rate[0] = comp->trap_i_prev;
            if (prev) {
                CapCompanion cc = component_cap_companion(comp, dt, true, pa - pb, v);
                rate[0] = cc.G * v - cc.Ieq;
                noise[0] = cc.G * blur;
                feed[0] = cc.Geq > 0 ? cc.G / cc.Geq : 0;
                hold[0] = cc.G;
            }
            return 1;
        case COMP_INDUCTOR:
            if (!comp->props.inductor.ideal && comp->props.inductor.i_coerc > 0) return 0;   /* always theta = 1 */
            hold[0] = comp->props.inductor.ideal ? 0 : larger(0, comp->props.inductor.dcr);
            rate[0] = v - hold[0] * vector_get((Vector *)now, k);
            noise[0] = blur;
            feed[0] = 1;
            if (!comp->props.inductor.ideal && comp->props.inductor.r_parallel > 0)
                feed[0] /= 1 + comp->props.inductor.inductance / (storage_theta(comp) * dt * comp->props.inductor.r_parallel);
            return 1;
        case COMP_CRYSTAL:       /* the holder capacitance only, the motional arm is always at 1/2 */
            rate[0] = comp->trap_i_prev;
            if (prev && comp->props.crystal.cp > 0) {
                double th = storage_theta(comp), g = comp->props.crystal.cp / (th * dt);
                rate[0] = g * (v - (pa - pb)) - (1 - th) / th * comp->trap_i_prev;
                noise[0] = g * blur;
                feed[0] = 1;
                hold[0] = g;
            }
            return 1;
        case COMP_TLINE: {
            double R, L, C;
            tline_params(comp, &R, &L, &C);
            double th = storage_theta(comp), g = C > 0 ? C / (th * dt) : 0;
            double end[2] = { va, vb }, was[2] = { pa, pb };
            rate[0] = v - R * vector_get((Vector *)now, k);
            noise[0] = blur;
            feed[0] = feed[1] = feed[2] = 1;
            hold[0] = R;
            hold[1] = hold[2] = g;
            for (int e = 0; e < 2; e++) {
                rate[e+1] = prev ? g * (end[e] - was[e]) - (1 - th) / th * comp->tline_ic_prev[e]
                                 : comp->tline_ic_prev[e];
                noise[e+1] = g * blur;
            }
            return 3;
        }
        case COMP_TRANSFORMER: case COMP_TRANSFORMER_CT:    /* the volts that change the flux of either half of the core */
            if (comp->props.transformer.ideal) return 0;
            for (int i = 0; i < 2; i++) {
                double at[2];
                for (int j = 0; j < 2; j++) {
                    int row = comp->node_ids[2 * i + j];
                    if (map) row = row >= 0 && row < MAX_NODES ? map[row] : 0;
                    at[j] = row > 0 ? vector_get((Vector *)now, row - 1) : 0;
                }
                hold[i] = component_winding_ohms(comp, i);
                rate[i] = at[0] - at[1] - hold[i] * vector_get((Vector *)now, k + i);
                noise[i] = 1e-6 * (1 + larger(fabs(at[0]), fabs(at[1])));
                feed[i] = 1;
            }
            return 2;
        default: return 0;
    }
}

/* The nodes that rate i of a part runs between. Returns true for a winding, whose rate is a voltage. */
static bool storage_ends(const Component *comp, int i, const int *map, int *a, int *b) {
    if (comp->charges) {
        *a = comp->charge[i].a;
        *b = comp->charge[i].b;
        return false;
    }
    const bool two = component_is_transformer(comp->type);
    *a = comp->node_ids[two ? 2 * i : 0];
    *b = comp->type == COMP_TOROID ? 0 : comp->node_ids[two ? 2 * i + 1 : 1];
    if (map) {
        *a = *a >= 0 && *a < MAX_NODES ? map[*a] : 0;
        *b = *b >= 0 && *b < MAX_NODES ? map[*b] : 0;
    }
    if (comp->type == COMP_TLINE && i) { *a = i == 1 ? *a : *b; *b = 0; }        /* one end, to ground */
    return comp->type == COMP_INDUCTOR || two || (comp->type == COMP_TLINE && !i);
}

/* An error e in the remembered rate goes into this step through the companion's history term, and what
   comes out is the error in the next one. Where the circuit is slow for the step, little comes back.
   Where it is fast, -e does, and then +e, and so on. With x NULL this adds the error to rhs. Otherwise
   it returns what comes back for rate i, given the solution x for that rhs. */
static double storage_echo(const Component *comp, int i, const int *map, int nn, Vector *rhs, const Vector *x) {
    const StorageRule *s = &comp->storage;
    if (comp->type == COMP_VA) {
        int row = nn + comp->voltage_var_idx + va_rate_row(comp, i);
        if (x) return vector_get(x, row);
        vector_add(rhs, row, -s->jump[i]);
        return 0;
    }
    int a, b;
    bool winding = storage_ends(comp, i, map, &a, &b);
    int k = nn + comp->voltage_var_idx + (winding ? i : 0);
    double e = s->feed[i] * s->jump[i];
    if (x) {
        double v = (a > 0 ? vector_get((Vector *)x, a-1) : 0) - (b > 0 ? vector_get((Vector *)x, b-1) : 0);
        return winding ? v - s->hold[i] * vector_get((Vector *)x, k) : s->hold[i] * v - e;
    }
    if (winding) vector_add(rhs, k, -e);
    else {
        if (a > 0) vector_add(rhs, a-1, e);
        if (b > 0) vector_add(rhs, b-1, -e);
    }
    return 0;
}

void component_storage_feed(const Component *comp, const int *map, int nn, Vector *rhs) {
    if (comp->storage.broken)
        for (int i = 0; i < STORAGE_RATES; i++)
            if (comp->storage.jump[i] != 0) storage_echo(comp, i, map, nn, rhs, NULL);
}

bool component_storage_damp(Component *comp, const int *map, int nn, const Vector *response) {
    bool damped = false;
    StorageRule *s = &comp->storage;
    if (!s->broken || s->theta == 1) return false;
    /* Half of it or less dies out by itself. */
    for (int i = 0; i < STORAGE_RATES && !damped; i++)
        damped = s->jump[i] != 0 && !(response && storage_echo(comp, i, map, nn, NULL, response) / s->jump[i] > -.5);
    if (damped) {
        s->theta = 1;
        s->tune = 0;
    }
    return damped;
}

static bool storage_lossless(const Component *comp) {
    return (comp->type == COMP_INDUCTOR && comp->props.inductor.trapezoidal) ||
           (comp->type == COMP_CAPACITOR && comp->props.capacitor.trapezoidal);
}

/* A capacitor behind a resistor relaxes: a step of z time constants leaves exp(-z) of what was there. The rules above
   only come near that, and following a delay to within the tolerance took them about twice the steps. But the weight

       theta = 1/(1 - exp(-z)) - 1/z,     1/2 + z/12 for a small z,

   makes the step exact, however long, for a driver that stands still or moves in a straight line. That is exponential
   fitting (Liniger and Willoughby, SIAM J. Numer. Anal. 7, 1970). It rings no more than the exponential does. After a
   jump only the rate at the end counts, and (exp(z) - 1)/z times that is what moved, for a driver that stands still. */
#define RELAX_MOST 36       /* time constants, after which nothing is left that a double could hold */
static double relax_theta(double z) {
    return z < 1e-2 ? .5 + z / 12 - z * z * z / 720 : -1 / expm1(-z) - 1 / z;
}

double component_relax_miss(double z, bool restart) {
    if (restart) return z < 1e-4 ? z / 2 : -expm1(-z) / z - exp(-z);
    double theta = relax_theta(z);
    return (theta - .5) / (1 + z * theta);
}

void component_storage_begin(Component *comp, double dt, double last_dt, bool restart, double relaxes) {
    StorageRule *s = &comp->storage;
    s->theta = restart ? 1 : s->mean && last_dt > 0 ? (last_dt + dt) / (last_dt + 2 * dt) : .5;
    if (storage_lossless(comp)) s->theta = .5, relaxes = 0;
    s->relaxes = relaxes;
    s->alone = 0;
    if (relaxes > 0) {
        double z = smaller(relaxes * dt, RELAX_MOST);
        s->theta = restart ? 1 : relax_theta(z);
        if (restart) s->alone = z < 1e-9 ? 1 : expm1(z) / z;
    }
    s->tune = 0;
    if (comp->type == COMP_VA && va_rates(comp) > STORAGE_RATES) s->theta = 1;     /* nobody watches them */
    s->broken = false;
}

double component_storage_weight(const Component *comp) {
    double m = comp->type == COMP_CAPACITOR ? comp->props.capacitor.capacitance
             : comp->type == COMP_CAPACITOR_ELEC ? comp->props.capacitor_elec.capacitance
             : comp->type == COMP_TOROID ? toroid_capacitance(comp)
             : comp->type == COMP_INDUCTOR && (comp->props.inductor.ideal || !(comp->props.inductor.i_coerc > 0))
                   ? comp->props.inductor.inductance : 0;
    return m > 0 ? 1 / m : 0;
}

/* The trapezoidal rule takes a swing of p radians a step for one that is p^2/12 slower. A step longer by
   k = tan(p/2) / (p/2) puts that right exactly, but only for the part of the rate that swings: a ramp would become
   k times as steep. So the rest, s, is held apart,

       M (x1 - x0) = h (m + (k - 1)(m - s)),    m = (r0 + r1)/2.

   Working out s from the last few rates and carrying it forward feeds the seesaw of a stiff part back into itself and
   grows. A filter does not: m - s = p^2 / (p^2 + a p + c) m, by the same trapezoidal rule, turning over at a
   twentieth of the swing. With it a capacitor is itself in series with a small resistor, capacitor and winding side by
   side, all of them passive, and a circuit of passive parts cannot grow by this rule, however long the step.

   The resistor takes p^2/12 of a neper from the ring for each neper that it takes from the filter's own start, 10 % of
   a lossless ring in a thousand cycles. It is needed only until that start has died away, so it fades. */
#define DRIFT_BELOW 20
#define DRIFT_DAMPING .7
void component_storage_tune(Component *comp, double dt, double w, double fade) {
    StorageRule *s = &comp->storage;
    if (!(component_storage_weight(comp) > 0) || s->relaxes > 0) return;
    double a = fade * DRIFT_DAMPING * w / DRIFT_BELOW, c = w * w / (DRIFT_BELOW * DRIFT_BELOW), half = smaller(.25, w * dt / 2);
    s->drift_d = 1 + a * dt / 2 + c * dt * dt / 4;
    s->still = (a + c * dt / 2) * s->drift[0] + c * s->drift[1];
    if (s->theta == .5) s->tune = 1 + (tan(half) / half - 1) / s->drift_d;
}

void component_storage_drift(Component *comp, double dt, double slower) {
    StorageRule *s = &comp->storage;
    if (!(s->drift_d > 0)) return;
    double swings = (s->average[0] - s->still) / s->drift_d;
    s->drift[1] = (s->drift[1] + dt * (s->drift[0] + dt * swings / 2)) * slower * slower;
    s->drift[0] = (s->drift[0] + dt * swings) * slower;
}

int component_storage_jumped(Component *comp, const Vector *now, const Vector *prev, const int *map, int nn,
                              double dt, double last_dt, double before_dt) {
    StorageRule *s = &comp->storage;
    /* What relaxes jumps when its driver does, and that is a net of its own. */
    if (s->theta == 1 || storage_lossless(comp) || s->relaxes > 0) return 0;
    s->broken = false;
    int result = 0;
    double rate[STORAGE_RATES] = {0}, noise[STORAGE_RATES] = {0};
    int n = storage_rates(comp, now, prev, map, nn, dt, rate, noise, s->feed, s->hold);
    int known = last_dt > 0 ? (before_dt > 0 ? s->known : s->known > 2 ? 2 : s->known) : 1;
    /* A slope over an instant is no guide to a step a thousand times longer. */
    if (last_dt < 1e-3 * dt) known = 1;
    else if (before_dt < 1e-3 * last_dt && known > 2) known = 2;
    for (int i = 0; i < n; i++) {
        /* Carry the smooth stretch forward, by a parabola once three points are known. */
        const double *r = s->rate[i];
        /* What is a lot next to the trickle at a supply rail is nothing next to the edge that led there. */
        double guess = r[0], allowed = .5, peak = larger(fabs(rate[i]), s->most[i]);
        /* The rates of one part add up in its pins, and there a small one counts for what it is next to the
           largest: a tenth of that is the least any of them is measured against. */
        if (comp->charges || comp->type == COMP_VA)
            for (int j = 0; j < n; j++) peak = larger(peak, .1 * larger(fabs(rate[j]), s->most[j]));
        /* Right after a damped or broken step a rate that turns round is one that swings, large or not. */
        if ((s->mean || known <= 2) && rate[i] * r[0] < 0)
            peak = larger(larger(fabs(rate[i]), fabs(r[0])), 1e-4 * s->most[i]);
        /* Each point the guess is made from is known only as closely as Newton left it, and a guess that reaches
           further than the points are apart multiplies that: by 7 for a parabola over equal steps, by 29 when
           each step is twice the one before. `reach` is the sum of the weights the points carry. */
        double reach = 1;
        if (known > 1) {
            double slope = (r[0] - r[1]) / last_dt;
            guess += slope * dt;
            allowed = .25;
            reach += 2 * dt / last_dt;
            if (known > 2) {
                double bend = (slope - (r[1] - r[2]) / before_dt) / (last_dt + before_dt);
                double far = dt * (dt + last_dt) / (last_dt + before_dt);
                guess += bend * dt * (dt + last_dt);
                allowed = .1;
                reach += 2 * far * (1 / last_dt + 1 / before_dt);
            }
        }
        double miss = fabs(rate[i] - guess);
        s->jump[i] = 0;
        if (miss > allowed * peak && miss > noise[i] * reach) {
            /* Where a node is fast for the step, the rate at a step's end swings either side of the true one
               whenever the step changes length, and a parabola through three such ends lands eight swings away.
               The average over a step, which is the charge that moved, does not swing. Where that went the way
               the last two were going, nothing jumped. */
            if (known > 2) {
                double mean = storage_average(s, i, rate[i]);
                double ahead = (dt + last_dt) / (last_dt + before_dt);
                double off = fabs(mean - (s->avg[i][0] + (s->avg[i][0] - s->avg[i][1]) * ahead));
                if (!(off > .5 * allowed * peak && off > noise[i] * (1 + 2 * ahead))) continue;
            }
            s->jump[i] = rate[i] - guess;
            s->broken = true;
            result |= STORAGE_JUMPED;
            /* Before the first step everything was at rest. */
            if (!comp->charges && comp->type != COMP_VA && (known > 2 || !(last_dt > 0)))
                result |= STORAGE_WAS_SMOOTH | (miss > .5 * peak ? STORAGE_LOUD : 0);
        }
    }
    return result;
}

void component_storage_accept(Component *comp, const Vector *now, const int *map, int nn) {
    StorageRule *s = &comp->storage;
    double rate[STORAGE_RATES] = {0}, unused[3][STORAGE_RATES];
    int n = storage_rates(comp, now, NULL, map, nn, 1, rate, unused[0], unused[1], unused[2]);
    for (int i = 0; i < n; i++) {
        s->avg[i][1] = s->avg[i][0];
        s->avg[i][0] = storage_average(s, i, rate[i]);
        if (!i) {
            s->average[2] = s->average[1];
            s->average[1] = s->average[0];
            s->average[0] = s->theta * rate[0] + (1 - s->theta) * s->rate[0][0];
            /* Before the first step the rate was never written down, so that step's average is not known. */
            s->averages = s->broken || s->theta == 1 || !s->most[0] ? 0 : s->averages < 3 ? s->averages + 1 : 3;
        }
        s->rate[i][2] = s->rate[i][1];
        s->rate[i][1] = s->rate[i][0];
        s->rate[i][0] = rate[i];
        s->most[i] = larger(fabs(rate[i]), .98 * s->most[i]);     /* a swing that is left shows up later */
    }
    s->mean = s->theta == 1 && !(s->alone > 0);
    s->known = s->mean || s->broken ? 1 : s->known < 3 ? s->known + 1 : 3;
    s->broken = false;
}

/* A conductance from a resistance, with a floor.

   Dividing straight by a resistance is how a zero a user typed reaches the matrix as an infinity,
   and one infinity makes every node in the circuit come back NaN - which the scope then draws and
   the measurements panel then prints. --stress-test found it on the analog switch, where an
   on-resistance of zero is a perfectly reasonable thing to ask for and produced "NaN at node 1"
   across five templates.

   1e-9 ohm is the floor the ammeter stamp already used for the same reason, kept here so there is
   one number rather than two. The condition is written so that a NaN or a negative also lands on
   the floor rather than sailing through. */
static double conductance_of(double R) {
    if (!(R > 1e-9)) R = 1e-9;
    return 1.0 / R;
}

/* A current from a to b that grows by g for every volt of c over d */
static void stamp_slope(Matrix *A, int a, int b, int c, int d, double g) {
    if (a > 0 && c > 0) matrix_add(A, a-1, c-1, g);
    if (a > 0 && d > 0) matrix_add(A, a-1, d-1, -g);
    if (b > 0 && c > 0) matrix_add(A, b-1, c-1, -g);
    if (b > 0 && d > 0) matrix_add(A, b-1, d-1, g);
}

/* A junction with r i + k i^3 volts in series. Of the volts across both, those across the junction: found from above,
   where Newton's method on a curve that only bends upwards never steps past the answer. */
static double junction_behind(double across, double is, double vt, double r, double k) {
    if (!(across > 0)) return across;
    double v = smaller(across, vt * log1p(cbrt(across / k) / is));
    for (int round = 0; round < 60; round++) {
        double i = is * expm1(v / vt), slope = (i + is) / vt;
        double step = (v + r * i + k * i * i * i - across) / (1 + (r + 3 * k * i * i) * slope);
        v -= step;
        if (!(fabs(step) > 1e-12)) break;
    }
    return v;
}

/* Its current from one net to another. `last` holds the junction's volts from one iteration to the next. */
static void stamp_junction_behind(Matrix *A, Vector *b, int from, int to, const Vector *trial, double *last,
                                  double is, double vt, double r, double k) {
    const int ends[] = {from, to};
    double v = trial ? junction_behind(volts_across(trial, ends), is, vt, r, k) : 0;
    if (!g_stamp_read_only) {
        double asked = v;
        if (!trial) *last = 0;
        v = pn_limit(asked, *last, vt, is);
        if (v != asked) g_junction_limited = true;
        *last = v;
    }
    double i = is * expm1(v / vt), slope = (i + is) / vt;
    double g = slope / (1 + (r + 3 * k * i * i) * slope), rest = i - g * (v + r * i + k * i * i * i);
    STAMP_CONDUCTANCE(from, to, g + 1e-9);
    if (from > 0) vector_add(b, from-1, -rest);
    if (to > 0) vector_add(b, to-1, rest);
}

/* The output of an NE555, off the curves of its data sheet (TI, SLFS022), which run from -55 to 125 C.

   High, a pair of transistors in a row gives from the supply, 1.3 V below it at 1 mA and 1.6 V at 100 mA. It takes
   nothing back: what lifts the output over the supply finds it open, up to about 7 V, where such transistors' emitters
   break down. That figure is a usual one, and not from the sheet.

   Low, a transistor takes to ground. It is a few ohms up to the current that its base drive can hold, which grows with
   the supply. Past that the output rises by more than a volt, until a second way to ground opens. */
static void stamp_timer_output(Component *comp, Matrix *A, Vector *b, const int *n, bool high, const Vector *trial) {
    const double celsius = CLAMP(g_environment.temperature, -55.0, 125.0), warm = celsius - 25;
    const double vt = 8.617333262e-5 * (celsius + 273.15);
    if (high) {
        const double at_1ma = 1.29 - 4.15e-3 * warm, emitter = 7;
        stamp_junction_behind(A, b, n[0], n[4], trial, &comp->mos_body_lin, 1e-3 / expm1(at_1ma / (2 * vt)), 2 * vt,
                              0, 116 * (1 + 4e-3 * warm));
        const int ends[] = {n[4], n[0]};
        if (trial && volts_across(trial, ends) > emitter) {
            STAMP_CONDUCTANCE(n[4], n[0], .1);
            if (n[4] > 0) vector_add(b, n[4]-1, .1 * emitter);
            if (n[0] > 0) vector_add(b, n[0]-1, -.1 * emitter);
        }
        return;
    }
    const int supply[] = {n[0], n[1]}, out[] = {n[4], n[1]};
    const double vcc = trial ? larger(.5, volts_across(trial, supply)) : 5, v = trial ? volts_across(trial, out) : 0;
    const double r_warm = 1 + 2.4e-3 * warm, most_warm = 1 - 7.8e-6 * warm * warm;
    const double r = (2.94 + 13.7 / vcc) * r_warm, most = (.0328 + 4.96e-3 * vcc) * most_warm;
    double i = v / r, g = 1 / r, by_supply = i / r * r_warm * 13.7 / (vcc * vcc);     /* slopes with v and with vcc */
    if (v > 0) {
        double part = i / most, full = 1 + pow(part, 4), root = sqrt(sqrt(full));
        by_supply = (by_supply + pow(part, 5) * 4.96e-3 * most_warm) / (root * full);
        i /= root;
        g /= root * full;
    }
    double rest = i - g * v - by_supply * vcc;
    STAMP_CONDUCTANCE(n[4], n[1], g);
    stamp_slope(A, n[4], n[1], n[0], n[1], by_supply);
    if (n[4] > 0) vector_add(b, n[4]-1, -rest);
    if (n[1] > 0) vector_add(b, n[1]-1, rest);
    stamp_junction_behind(A, b, n[4], n[1], trial, &comp->mos_vds_lin, 1e-3 / expm1((1.39 - 2.9e-3 * warm) / vt), vt, 3.4, 840);
}

/* An optocoupler: an infrared LED facing a phototransistor. The numbers are a typical 4N25 at 25 C, off the curves
   and the table of its data sheet (docs/DEVICE_MODELS.md).

   The LED is a diode that follows the sheet's forward-voltage curve from 0.1 to 10 mA, and moves with temperature
   the way a junction does: its saturation current goes as T^(3/n) exp(-Eg / (n k T)), Eg that of gallium arsenide.

   The collector current the light sets, with 10 V across the transistor, is the I_C that answers
       I_F = OPTO_PER_AMP I_C + OPTO_PER_ROOT sqrt(I_C).
   That is a transistor whose base is fed a photocurrent in proportion to I_F, and spends it two ways: on its own
   base current, I_C over the gain, and on what recombines in the base-emitter junction, which goes as the square
   root of I_C. It is why the transfer ratio is 17 % at 1 mA, 50 % at 10 mA and 63 % at 30 mA and not one number.

   Across the transistor the current grows a little with the voltage (an Early voltage), and falls to nothing as
   the voltage does: (1 - u) / (1 + OPTO_KNEE u) with u = exp(-V / vt), which is a transistor whose forward gain
   is OPTO_KNEE times its reverse one. Turned round it lets 1 / OPTO_KNEE of the current through and no more. The
   knee is not on the data sheet; the leak of 5 nA at 10 V is.

   Gives *amps from collector to emitter for `led` amps and `vce` volts, *per_amp its slope in the LED's current
   and *per_volt its slope in the voltage. */
#define OPTO_LED_IS 2.35e-15        /* A at OPTO_LED_KELVIN */
#define OPTO_LED_N 1.479
#define OPTO_LED_EG 1.42            /* eV */
#define OPTO_LED_KELVIN 298.15
#define OPTO_PER_AMP 1.1452
#define OPTO_PER_ROOT .060443       /* in the square root of an ampere */
#define OPTO_EARLY_VOLTS 60.0
#define OPTO_KNEE 100.0
#define OPTO_DARK_SIEMENS 5e-10
static void opto_collector(double led, double vce, double vt, double *amps, double *per_amp, double *per_volt) {
    double lit = 0, lit_slope = 0;
    if (led > 0) {
        double root = sqrt(OPTO_PER_ROOT * OPTO_PER_ROOT + 4 * OPTO_PER_AMP * led);
        double s = 2 * led / (OPTO_PER_ROOT + root);
        lit = s * s;
        lit_slope = 2 * s / root;
    }
    double early = 1 / (1 + 10 / OPTO_EARLY_VOLTS), early_slope = 0;
    if (vce > 0) {
        early_slope = early / OPTO_EARLY_VOLTS;
        early *= 1 + vce / OPTO_EARLY_VOLTS;
    }
    double u = exp(-larger(vce, -60 * vt) / vt), under = 1 + OPTO_KNEE * u;
    double knee = (1 - u) / under, knee_slope = u * (1 + OPTO_KNEE) / (vt * under * under);
    *amps = lit * early * knee;
    *per_amp = lit_slope * early * knee;
    *per_volt = lit * (early_slope * knee + early * knee_slope);
}

/* Add a charge's current to the circuit: g times the voltage from n[0] to n[1], less rhs. The step may
   also count the current the charge had when the step began, and that is all it needs to remember. The
   rest comes from voltages at accepted steps, so Newton cannot advance it once per iteration by mistake.
   k numbers the charges of one part. */
static PER_THREAD unsigned g_charges_met;
static DeviceCharge *add_charge(Component *comp, Matrix *A, Vector *b, int k, const int *n, double g, double rhs) {
    DeviceCharge *q = &comp->charge[k], unused = {0};
    if (g_stamp_read_only) q = &unused;
    if (!(g_charges_met & 1u << k)) {
        double th = storage_theta(comp);
        g_charges_met |= 1u << k;
        rhs += (1 - th) / th * (g_stamp_read_only ? comp->charge_solve[k] : comp->storage.rate[k][0]);
        *q = (DeviceCharge){.a = n[0], .b = n[1], .c = n[1], .d = n[1]};
    }
    q->g += g;
    q->eq += rhs;
    STAMP_CONDUCTANCE(n[0], n[1], g);
    /* +rhs at n[0], the same way an ordinary capacitor is stamped. The other way round the companion does
       not remember the charge, it injects it, and KCL still closes. */
    if (n[0] > 0) vector_add(b, n[0]-1, rhs);
    if (n[1] > 0) vector_add(b, n[1]-1, -rhs);
    if (g_stamp_read_only) return NULL;
    if (comp->charges <= k) comp->charges = k + 1;
    return q;
}

static void stamp_junction_cap(Component *comp, Matrix *A, Vector *b, int k, const int *n,
                               double cjo, double dt) {
    if (cjo <= 0 || dt <= 0 || !g_stamp_prev_step) return;   /* DC: a capacitor is an open */
    double v_prev = g_stamp_zero_junctions && comp->type == COMP_DIODE ? 0 : volts_across(g_stamp_prev_step, n);
    double g = cjo / (storage_theta(comp) * dt);
    add_charge(comp, A, b, k, n, g, g * v_prev);
}

/* Use the derivative for Newton and the charge difference for current. q is the charge now, and before
   what it was when the step began. The normalized voltage is sign times the physical branch voltage. */
static void stamp_charge(Component *comp, Matrix *A, Vector *b, int k, const int *n, double dt, double sign,
                         double v, double cap, double q, double before) {
    double rate = 1 / (storage_theta(comp) * dt), g = cap * rate;
    add_charge(comp, A, b, k, n, g, sign * (g * v - (q - before) * rate));
}

/* A terminal capacitance falls from c0 toward cmin in reverse bias.
   Integrating C = cmin + (c0-cmin)/(1-v/scale)^2 gives a continuous
   charge and derivative at zero. Above zero, C stays at c0. */
static void stamp_terminal_charge(Component *comp, Matrix *A, Vector *b, int k, const int *n, double dt,
                                  double sign, double v, double cmin, double c0, double scale) {
    if (!g_stamp_prev_step) return;
    double prev = sign * volts_across(g_stamp_prev_step, n);
    double u = 1 / (1 + larger(0, -v) / scale);
    stamp_charge(comp, A, b, k, n, dt, sign, v, cmin + (c0-cmin)*u*u, v * (cmin + (c0-cmin)*u),
                 prev * (cmin + (c0-cmin) / (1 + larger(0, -prev) / scale)));
}

/* The charge of a power MOSFET's gate over its drain. The capacitance runs from cmin far below zero to c0 far
   above it, as atan(av) on one side and tanh(av) on the other. */
static double gate_drain_charge(double v, double cmin, double c0, double a, double *cap) {
    const double pi = 3.14159265358979323846;
    double s = (c0 - cmin) / (1 + pi / 2), rest = c0 - s, x = a * v;
    if (v > 0) {
        *cap = rest + s * tanh(x);
        return rest * v + s / a * (x + log1p(exp(-2 * x)) - log(2));
    }
    *cap = rest + s * atan(x);
    return rest * v + s / a * (x * atan(x) - .5 * log1p(x * x));
}

/* For a PN junction's diffusion charge, Q = transit time * junction
   current. Linearize (Q(v) - Q(previous))/dt. Replacing this by
   C(v)*(v - previous)/dt creates charge on large steps into saturation,
   especially on the collector junction with its long reverse transit time. */
static void stamp_diffusion(Component *comp, Matrix *A, Vector *b, int k, const int *n, double transit,
                            double dt, double sign, double v, double nvt, double is) {
    if (transit <= 0 || dt <= 0 || !(is > 0) || !g_stamp_prev_step) return;
    double prev = g_stamp_zero_junctions ? 0 : sign * volts_across(g_stamp_prev_step, n);
    double lim = 40 + larger(0, log(1e-14 / is));
    double q = transit * is * exp(smaller(v / nvt, lim));
    stamp_charge(comp, A, b, k, n, dt, sign, v, q / nvt, q, transit * is * exp(smaller(prev / nvt, lim)));
}

bool component_mos_self_heating(const Component *c) {
    return (c->type == COMP_NMOS || c->type == COMP_PMOS) && !c->props.mosfet.ideal &&
        c->props.mosfet.poles[0].r > 0 && c->props.mosfet.poles[0].c > 0 &&
        c->thermal.max_temperature > 0;
}

/* ---- noise ----
   A resistance makes 4 k T / R of it (Nyquist). Charges that cross a barrier one by one make 2 q for each ampere (Schottky),
   and at rest they still cross, as many each way. The two ways stand in the ratio exp(V / VT), so where i flows at v volts
   both together make 2 q i coth(v / 2 VT), which towards 0 V is 4 k T times the slope there. */
#define BOLTZMANN 1.380649e-23
#define ELECTRON 1.602176634e-19

static void noise_between(int from, int to, double white, double pink, double fall) {
    PartNoise *out = g_stamp_noise;
    if (!out || from == to || !(white > 0 || pink > 0)) return;
    if (out->count < PART_NOISES) out->at[out->count] = (NoiseCurrent){from, to, white, pink, fall};
    out->count++;                   /* past the end it is an error for whoever asked */
}

static void noise_conductance(int from, int to, double siemens, double kelvin) {
    noise_between(from, to, 4 * BOLTZMANN * kelvin * siemens, 0, 1);
}

static double flicker(double kf, double af, double amps) {
    return kf > 0 && amps != 0 ? kf * pow(fabs(amps), af > 0 ? af : 1) : 0;
}

static void noise_junction(int from, int to, double amps, double volts, double slope, double kelvin, double pink) {
    if (!g_stamp_noise) return;
    double x = volts / (2 * 8.617333262e-5 * kelvin);
    noise_between(from, to, fabs(x) > 1e-6 ? fabs(2 * ELECTRON * amps / tanh(x)) : 4 * BOLTZMANN * kelvin * slope, pink, 1);
}

/* A channel of `gain` A/V^2 per volt that opens it, `first` volts of it open at the source and `last` at the drain, makes the
   noise of its local conductance, averaged along it (Klaassen and Prins, 1967): all of it with no voltage across, two thirds
   when it is pinched off. */
static double channel_siemens(double gain, double first, double last) {
    return first > 0 ? gain * 2 / 3 * (first * first + first * last + last * last) / (first + last) : 0;
}

static double mos_temperature(const Component *c) {
    if (c->props.mosfet.t_abs > 0) return c->props.mosfet.t_abs - 273.15;
    if (!g_stamp_prev_step || !component_mos_self_heating(c)) return g_environment.temperature;
    const DeviceHistory *st = g_stamp_read_only ? &c->history_solve : &c->history;
    double rise = 0;
    for (int j = 0; j < THERMAL_POLES; ++j) rise += st->rise[j];
    return g_environment.temperature + smaller(rise, 300);  /* bound the fit beyond failure */
}

#define MOS_AVALANCHE_AMPS 250e-6       /* where a sheet reads the breakdown voltage */

/* Separate body junction and contact. With positive normalized Vds
   this branch blocks, up to the breakdown voltage if the part has
   one. Its stored charge is a function of the solved
   junction voltage, so rejected steps cannot advance recovery. */
static double mos_body_stamp(Component *c, Matrix *A, Vector *b, Vector *trial,
                             int src, int drain, int contact, double sign, double dt) {
    double temp = larger(1, mos_temperature(c) + 273.15);
    double vt = 8.617333262e-5 * temp;
    double is0 = c->props.mosfet.body_is > 0 ? c->props.mosfet.body_is : 1e-13;
    double is = is0 * pow(temp / 298.15, 3) * exp(1.11 / vt * (temp / 298.15 - 1));
    double vs = trial && src > 0 ? vector_get(trial, src-1) : 0;
    double vc = trial ? vector_get(trial, contact-1) : 0;
    double raw = sign * (vs - vc), v = raw;
    double bv = c->props.mosfet.bv > 0 ? larger(1, c->props.mosfet.bv + c->props.mosfet.bv_tc * (temp - 298.15)) : 0;
    if (!g_stamp_read_only) {
        if (bv > 0 && raw < -bv + 10 * vt) v = -bv - pn_limit(-bv - raw, -bv - c->mos_body_lin, vt, MOS_AVALANCHE_AMPS);
        else v = pn_limit(raw, c->mos_body_lin, vt, is);
        if (raw != v) g_junction_limited = true;
        c->mos_body_lin = v;
    }
    double g, amps = junction_current(is, vt, v, &g);
    if (bv > 0 && v < -bv + 40 * vt) {
        double back = MOS_AVALANCHE_AMPS * exp(smaller(-(v + bv) / vt, 40));
        amps -= back;
        g += back / vt;
    }
    double rhs = sign * (g*v - amps);
    noise_junction(src, contact, amps, v, g, temp, 0);
    noise_conductance(contact, drain, 1 / c->props.mosfet.body_rs, temp);
    STAMP_CONDUCTANCE(contact, drain, 1 / c->props.mosfet.body_rs);
    STAMP_CONDUCTANCE(src, contact, g);
    if (src > 0) vector_add(b, src-1, rhs);
    vector_add(b, contact-1, -rhs);
    int junction[] = {src, contact};
    stamp_diffusion(c, A, b, 3, junction, c->props.mosfet.body_tt, dt, sign, v, vt, is);
    return amps;
}

/* Forward Early modulation and gain roll-off change both collector
   transport and the charge in transit. Use the same reciprocal base
   charge and its two derivatives in DC, transient and AC analysis. */
typedef struct {
    double forward, reverse, factor, dbe, dbc;
    double charge;              /* of the base, relative to its charge at rest */
} BjtTransport;

/* The junction current of a diode with a model card, and how fast it moves with voltage. Beyond the
   voltages a junction can take, both ends go on as straight lines, so that a wild guess on the way to
   the solution stays finite. */
typedef struct { double i, g, vt, is, stored, dstored; } DiodePoint;     /* stored: the current that leaves charge */

static double diode_kelvin(const Component *c) {
    return c->props.diode.t_abs > 0 ? c->props.diode.t_abs : g_environment.temperature + 273.15;
}

/* An [Ideal] photodiode is its junction and its light current, and nothing else. */
static bool diode_bare(const Component *c) { return c->type == COMP_PHOTODIODE && c->props.diode.ideal; }

/* Breakdown at the present temperature: its voltage, and the volts for a factor of e in current */
typedef struct { double v, slope; } Breakdown;
static Breakdown diode_breakdown(const Component *c, double vt) {
    if (diode_bare(c)) return (Breakdown){0, vt};
    double off = diode_kelvin(c) - c->props.diode.tnom;
    double v = c->props.diode.vbr * (1 + off * (c->props.diode.tbv1 + off * c->props.diode.tbv2));
    return (Breakdown){larger(0, v), (c->props.diode.nbr > 0 ? c->props.diode.nbr : 1) * vt};
}

/* The same limit on Newton's steps for both ends of such a diode, conducting and in breakdown */
static double diode_limit(Component *c, double raw) {
    double vt = 8.617333262e-5 * diode_kelvin(c), last = c->mos_body_lin, v;
    Breakdown w = diode_breakdown(c, vt);
    if (g_stamp_read_only) return raw;
    if (!(c->props.diode.is > 0)) return c->mos_body_lin = raw;
    if (w.v > 0 && raw < smaller(0, -w.v + 10 * w.slope))
        v = -w.v - pn_limit(-w.v - raw, -w.v - last, w.slope, c->props.diode.ibr);
    else v = pn_limit(raw, last, c->props.diode.n * vt, c->props.diode.is);
    if (v != raw) g_junction_limited = true;
    c->mos_body_lin = v;
    return v;
}

static DiodePoint diode_point(const Component *c, double v) {
    if (!(c->props.diode.is > 0)) return (DiodePoint){.i = 1e-12 * v, .g = 1e-12, .vt = 0.026};
    double temp = diode_kelvin(c), vt = 8.617333262e-5 * temp;
    double n = c->props.diode.n, is = c->props.diode.is, isr = diode_bare(c) ? 0 : c->props.diode.isr;
    double nr = c->props.diode.nr > 0 ? c->props.diode.nr : 2, ratio = temp / c->props.diode.tnom;
    double grow = c->props.diode.xti * log(ratio) + (ratio - 1) * c->props.diode.eg / vt;
    is *= exp(grow / n);
    isr *= exp(grow / nr);
    double top = n * vt * (40 + larger(0, log(1e-14 / is)) +
                           (c->props.diode.ikf > 0 ? larger(0, log(2.4e3 / c->props.diode.ikf)) : 0));
    Breakdown w = diode_breakdown(c, vt);
    double at = smaller(larger(v, w.v > 0 ? -w.v - 40 * w.slope : -INFINITY), top), i, g;

    double e = is * exp(at / (n * vt));
    i = e - is;
    g = e / (n * vt);
    if (c->props.diode.ikf > 0 && i > 0) {
        double root = sqrt(1 + i / c->props.diode.ikf);
        g *= (1 - .5 * i / (c->props.diode.ikf + i)) / root;
        i /= root;
    }
    if (isr > 0) {
        /* Recombination takes place in the depletion layer, so it follows the width of that layer. */
        double vj = c->props.diode.vj > 0 ? c->props.diode.vj : 1, m = c->props.diode.grading;
        double x = 1 - at / vj, s = x * x + .005, k = pow(s, m / 2), er = exp(at / (nr * vt));
        i += isr * (er - 1) * k;
        g += isr * (er / (nr * vt) * k - (er - 1) * k * m * x / (s * vj));
    }
    double stored = i + g * (v - at), dstored = g;
    if (w.v > 0) {
        double r = c->props.diode.ibr * exp(-(at + w.v) / w.slope);
        i -= r;
        g += r / w.slope;
        if (c->props.diode.ibl > 0) {
            double soft = (c->props.diode.nbl > 0 ? c->props.diode.nbl : 1) * vt;
            r = c->props.diode.ibl * exp(smaller(-(at + w.v) / soft, 40));
            i -= r;
            g += r / soft;
        }
    }
    g = larger(g, 1e-12);
    return (DiodePoint){i + g * (v - at), g, n * vt, is, stored, dstored};
}

/* ---- the tunnel diode ----
   Three currents add up to its curve. Tunnelling, Ip x exp((1 - x^1.5) / 1.5) with x = V / Vp, has its peak at Vp.
   The junction's grows by a factor of e every `slope` volts and carries `junction` at the valley. The excess current
   rises from nothing at 0 V to `excess` at the valley, level at both ends, and stays there.

   The five points of a data sheet settle them: Iv at Vv, no slope there, and Ip again at Vf. The 1.5 is the one number
   that is not from the sheet of the part at hand: of the ten types from 1N3712 to 1N3721 it gives the greatest
   negative conductance to 7% and the reverse voltage at Ip within its limit. Each current is zero at 0 V and has the
   sign of the voltage everywhere, so the part never gives power. */
static double tunnelling(const double *p, double v, double *slope) {
    double x = v / p[TUNNEL_VP], y = x * sqrt(fabs(x)), e = exp((1 - y) / 1.5);
    *slope = p[TUNNEL_IP] / p[TUNNEL_VP] * e * (1 - y);
    return p[TUNNEL_IP] * x * e;
}

static bool tunnel_fit(const Component *c, TunnelFit *fit) {
    const double *p = c->props.diode.tunnel, ip = p[TUNNEL_IP], iv = p[TUNNEL_IV], vv = p[TUNNEL_VV], vf = p[TUNNEL_VF];
    if (!(p[TUNNEL_VP] > 0 && vv > p[TUNNEL_VP] && vf > vv && vf <= 100 && iv > 0 && ip > iv && ip <= 1e3)) return false;
    double fall, unused, at = tunnelling(p, vv, &fall), rest = ip - iv + at - tunnelling(p, vf, &unused);
    /* The junction's slope makes up for the fall of the tunnelling. Far past the peak there is next to none left. */
    fall = larger(-fall, 1e-9 * ip / vv);
    /* (e^y - 1) / y = q, with y = (Vf - Vv) / slope */
    double q = rest / (fall * (vf - vv));
    if (!(q > 1.01) || !isfinite(q)) return false;
    double y = log(q) + log(larger(1, log(q)));
    for (int k = 0; k < 30; k++) {
        double m = expm1(y), off = log(m / (y * q)), step = off / ((m + 1) / m - 1 / y);
        y -= step;
        if (fabs(step) < 1e-12 * y) break;
    }
    if (!(y > 0) || !isfinite(y)) return false;
    fit->slope = (vf - vv) / y;
    fit->junction = fall * fit->slope;
    fit->excess = iv - at - fit->junction;
    return fit->excess >= 0;
}

bool component_tunnel_set(Component *c, int which, double value) {
    TunnelFit fit;
    if (!c || c->type != COMP_TUNNEL_DIODE || which < TUNNEL_IP || which > TUNNEL_VF) return false;
    double was = c->props.diode.tunnel[which];
    c->props.diode.tunnel[which] = value;
    if (tunnel_fit(c, &fit)) return true;
    c->props.diode.tunnel[which] = was;
    return false;
}

/* Its current at `v`, and how fast that moves. Past twice the peak voltage in reverse, and past about ten times the peak
   current or about 10 A forward, it goes on as a straight line. */
static DiodePoint tunnel_point(const Component *c, const TunnelFit *fit, double v) {
    const double *p = c->props.diode.tunnel, vv = p[TUNNEL_VV];
    double top = p[TUNNEL_VF] + fit->slope * log(larger(10, 10 / p[TUNNEL_IP]));
    double at = CLAMP(v, -2 * p[TUNNEL_VP], top), g, i = tunnelling(p, at, &g), u = CLAMP(at / vv, 0, 1);
    double e = fit->junction * exp((at - vv) / fit->slope);
    i += fit->excess * u * u * u * (10 - 15 * u + 6 * u * u) + e - fit->junction * exp(-vv / fit->slope);
    g += fit->excess / vv * 30 * u * u * (1 - u) * (1 - u) + e / fit->slope;
    return (DiodePoint){.i = i + g * (v - at), .g = g};
}

double component_light_current(const Component *c) {
    return c && c->type == COMP_PHOTODIODE ? c->props.diode.light * CLAMP(g_environment.light_level, 0, 1) : 0;
}

/* How far a Zener's voltage moves with its temperature, % per K. Up to about 5 V it is tunnelling, which gets easier as
   the part warms, and above that avalanche, which gets harder. The points lie between the lowest and the highest
   figure of both the BZX55 and the BZX85 series (Vishay 85604 and 85607). */
static double zener_percent(double volts) {
    static const double at[][2] = {{2.4, -.075}, {3.3, -.065}, {3.9, -.055}, {4.3, -.035}, {4.7, -.01}, {5.1, .01}, {5.6, .025},
                                   {6.2, .04}, {6.8, .048}, {8.2, .055}, {10, .063}, {12, .069}, {24, .078}};
    int last = sizeof at / sizeof *at - 1, k = 0;
    if (volts <= at[0][0]) return at[0][1];
    if (volts >= at[last][0]) return at[last][1];
    while (volts > at[k + 1][0]) k++;
    return at[k][1] + (at[k + 1][1] - at[k][1]) * (volts - at[k][0]) / (at[k + 1][0] - at[k][0]);
}

/* A Zener's voltage now. What is typed on it holds at 25 C. The [Ideal] one does not move, nor does one of a netlist. */
double component_zener_volts(const Component *c) {
    double volts = c->props.zener.vz;
    if (c->props.zener.ideal || c->props.zener.series_breakdown) return volts;
    return volts * (1 + .01 * zener_percent(volts) * (g_environment.temperature - 25));
}

double component_breakdown_volts(const Component *c) {
    if (c->type == COMP_NMOS || c->type == COMP_PMOS) return c->props.mosfet.bv;
    return c->props.diode.tnom > 0 ? c->props.diode.vbr : c->props.diode.bv;
}

void component_set_breakdown(Component *c, double volts) {
    if (c->type == COMP_NMOS || c->type == COMP_PMOS) { c->props.mosfet.bv = volts; return; }
    if (!(c->props.diode.tnom > 0)) { c->props.diode.bv = volts; return; }
    c->props.diode.vbr = volts;
    if (!(c->props.diode.ibr > 0)) c->props.diode.ibr = 1e-10;
}

/* diode_point() at a voltage it may have been asked at before. `which` is 0 for the voltage of this iteration and
   1 for that of the step before. Each has its own last answer, and one found under the other is taken over. */
static DiodePoint diode_point_kept(Component *c, double v, int which) {
    c->diode_asked++;
    if (c->diode_kept && (c->diode_kept_warm != g_environment.temperature ||
                          memcmp(c->diode_kept_of, &c->props.diode, sizeof c->diode_kept_of)))
        c->diode_kept = 0;
    double *mine = c->diode_kept_gave[which];
    for (int k = 0; k < 2; k++) {
        int e = k ? !which : which;
        if (!(c->diode_kept >> e & 1) || memcmp(&c->diode_kept_at[e], &v, sizeof v)) continue;
        if (e != which) {
            memcpy(mine, c->diode_kept_gave[e], sizeof c->diode_kept_gave[e]);
            c->diode_kept_at[which] = v;
            c->diode_kept |= (unsigned char)(1 << which);
        }
        return (DiodePoint){mine[0], mine[1], mine[2], mine[3], mine[4], mine[5]};
    }
    DiodePoint p = diode_point(c, v);
    c->diode_worked++;
    if (!c->diode_kept) {
        memcpy(c->diode_kept_of, &c->props.diode, sizeof c->diode_kept_of);
        c->diode_kept_warm = g_environment.temperature;
    }
    c->diode_kept |= (unsigned char)(1 << which);
    c->diode_kept_at[which] = v;
    mine[0] = p.i, mine[1] = p.g, mine[2] = p.vt, mine[3] = p.is, mine[4] = p.stored, mine[5] = p.dstored;
    return p;
}

static BjtTransport bjt_transport(const Component *p, double is, double vf, double vr,
                                  double be, double bc, double lim) {
    double f = is * expm1(smaller(be / vf, lim));
    double r = is * expm1(smaller(bc / vr, lim));
    double ikf = p->props.bjt.ikf, ikr = p->props.bjt.ikr;
    double hf = ikf > 0 ? larger(0, f) / ikf : 0;
    double hr = ikr > 0 ? larger(0, r) / ikr : 0;
    double nk = p->props.bjt.nk > 0 ? p->props.bjt.nk : .5, under = 1 + 4 * (hf + hr);
    double root = nk == .5 ? sqrt(under) : pow(under, nk), q = .5 * (1 + root);
    double bend = nk == .5 ? 1 / root : 2 * nk * root / under;
    double vaf = p->props.bjt.ideal ? 0 : p->props.bjt.vaf, back = p->props.bjt.ideal ? 0 : p->props.bjt.var_rev;
    double width = (vaf > 0 ? 1 - bc / vaf : 1) - (back > 0 ? be / back : 0);
    double factor = larger(.1, width) / q;
    double dbe = hf > 0 ? -factor * (f + is) / (vf * ikf) * bend / q : 0;
    double dbc = hr > 0 ? -factor * (r + is) / (vr * ikr) * bend / q : 0;
    if (vaf > 0 && width > .1) dbc -= 1 / (q * vaf);
    if (back > 0 && width > .1) dbe -= 1 / (q * back);
    return (BjtTransport){f, r, factor, dbe, dbc, 1 / factor};
}

/* The part of RB - RBM that is left when the base carries `x` times IRB, and its slope with x. The current
   crowds to the edge of the emitter, 3 (tan z - z) / (z tan^2 z). */
static double base_crowding(double x, double *slope) {
    x = larger(x, 1e-9);
    double s = sqrt(1 + 14.59025 * x), r = 2.4317 * sqrt(x), z = (s - 1) / r;
    double dz = 7.295125 / (s * r) - (s - 1) / (r * 2 * x);
    if (z < .01) { *slope = -8. / 15 * z * dz; return 1 - 4. / 15 * z * z; }
    double t = tan(z), up = t - z, down = z * t * t;
    *slope = 3 * (t * t * down - up * (t * t + 2 * z * t * (1 + t * t))) / (down * down) * dz;
    return 3 * up / down;
}

/* How much longer TF gets at high current, 1 + XTF (If/(If+ITF))^2 exp(Vbc/(1.44 VTF)), with its slopes. */
static void transit_rise(const Component *p, double forward, double bc, double *rise, double *by_forward, double *by_bc) {
    double xtf = p->props.bjt.xtf, itf = p->props.bjt.itf, vtf = p->props.bjt.vtf;
    double part = xtf, slope = 0;
    if (xtf > 0 && itf > 0) {
        double x = larger(0, forward) / (larger(0, forward) + itf);
        part = xtf * x * x;
        slope = 2 * xtf * x * itf / ((larger(0, forward) + itf) * (larger(0, forward) + itf));
    }
    double wide = vtf > 0 ? exp(smaller(bc / (1.44 * vtf), 40)) : 1;
    *rise = 1 + part * wide;
    if (by_forward) *by_forward = slope * wide;
    if (by_bc) *by_bc = vtf > 0 ? part * wide / (1.44 * vtf) : 0;
}

static void stamp_forward_storage(Matrix *A, Vector *b, const int *n, Component *p, int k,
                                  double dt, double sign, double be, double bc,
                                  double is, double vf, double vr, double lim, BjtTransport t) {
    double tf = p->props.bjt.tf;
    if (!g_stamp_prev_step || !(tf > 0) || !(dt > 0)) return;
    double held = 0, longer = 1, dlonger = 0, dlonger_bc = 0;
    transit_rise(p, t.forward, bc, &longer, &dlonger, &dlonger_bc);
    int nbe[2] = {n[0], n[2]}, nbc[2] = {n[0], n[1]};
    if (!g_stamp_zero_junctions) {
        BjtTransport old = bjt_transport(p, is, vf, vr, sign * volts_across(g_stamp_prev_step, nbe),
                                         sign * volts_across(g_stamp_prev_step, nbc), lim);
        double then;
        transit_rise(p, old.forward, sign * volts_across(g_stamp_prev_step, nbc), &then, NULL, NULL);
        held = old.forward * old.factor * then;
    }
    double rate = tf / (storage_theta(p) * dt), slope = (t.forward + is) / vf;
    double gbe = rate * (longer * (slope * t.factor + t.forward * t.dbe) + dlonger * slope * t.forward * t.factor);
    double gbc = rate * t.forward * (longer * t.dbc + dlonger_bc * t.factor);
    double rhs = sign * (gbe * be + gbc * bc - rate * (longer * t.forward * t.factor - held));
    DeviceCharge *q = add_charge(p, A, b, k, nbe, gbe, rhs);
    if (q) {
        q->c = n[1];
        q->gx += gbc;
    }
    /* Cross derivative dQbe/dVbc drives a B-to-E current, not a B-to-C capacitor. */
    stamp_slope(A, n[0], n[2], n[0], n[1], gbc);
}

/* Integrate Cj0/(1 - v/Vj)^m from zero bias. Continue C along its
   tangent above Vj/2, so both charge and slope remain continuous.
   log1p and expm1 preserve the small-signal limit near zero bias. */
static double junction_charge(double cj0, double vj, double m, double v, double *cap) {
    double knee = 0.5 * vj;
    double l = log1p(-smaller(v, knee) / vj);
    double q = -cj0 * vj * expm1((1 - m) * l) / (1 - m);
    double c = cj0 * exp(-m * l);
    double dv = larger(0, v - knee);
    double slope = 2 * m * c / vj;
    if (cap) *cap = c + slope * dv;
    return q + dv * (c + 0.5 * slope * dv);
}

/* A warmer junction has a lower built-in potential and a larger capacitance: Vj follows the band gap of silicon,
   and Cj grows with 1 - Vj(T)/Vj and by 4e-4 per kelvin, as every SPICE has it. A potential low from the start, as a
   Schottky diode's, would pass zero in great heat and stops at a tenth. */
static void warm_junction(double kelvin, double tnom, double m, double *cj, double *vj) {
    if (!(tnom > 0) || !(kelvin > 0) || !(*vj > 0) || fabs(kelvin - tnom) < 1e-6) return;
    double ratio = kelvin / tnom, gap = 1.16 - 7.02e-4 * kelvin * kelvin / (kelvin + 1108);
    double before = 1.16 - 7.02e-4 * tnom * tnom / (tnom + 1108);
    double now = (*vj - before) * ratio + gap - 3 * 8.617333262e-5 * kelvin * log(ratio);
    now = larger(now, .1 * *vj);
    *cj *= larger(0, 1 + m * (4e-4 * (kelvin - tnom) + 1 - now / *vj));
    *vj = now;
}

/* Newton linearization of I = (Q(v) - Q(previous))/dt. The derivative
   belongs in the conductance, not in place of the charge difference.
   'sign' maps the physical terminals to forward-positive junction bias. */
static double stamp_depletion(Component *comp, Matrix *A, Vector *b, int k, const int *n, double dt,
                              double sign, double v, double cj0, double vj, double m) {
    if (!(cj0 > 0)) return 0;
    if (!(vj > 0)) vj = 0.75;
    if (!(m >= 0 && m < 1)) m = 0.5;
    double cap;
    double q = junction_charge(cj0, vj, m, v, &cap);
    if (g_stamp_prev_step && dt > 0) {
        double prev = g_stamp_zero_junctions ? 0 : junction_charge(cj0, vj, m, sign * volts_across(g_stamp_prev_step, n), NULL);
        stamp_charge(comp, A, b, k, n, dt, sign, v, cap, q, prev);
    }
    return cap;
}

/* A series regulator takes the delivered current from IN. Its OUT row
   is G * (Vout - Vtarget), and the IN row gets the opposite current.
   Keep Vtarget = Vtrack + offset linear in both rows, including dropout.
   The pass transistor is unilateral (cannot pump power back from OUT to IN)
   and enters a constant-current limit above i_lim. */
static void stamp_series_regulator(Matrix *A, Vector *b, int in, int out, int track,
                                   double offset, double target, double g,
                                   double v_in, double v_out, double i_lim, bool has_prev) {
    double v_err = target - v_out;
    if (has_prev && (v_in <= v_out || v_err < 0.0)) return;
    double g_use = g;
    double shift = 0.0;
    if (has_prev && i_lim > 0.0 && g * v_err > i_lim) {
        const double g_lim = 1e-3;
        double i0 = i_lim * (1.0 - g_lim / g);
        g_use = g_lim;
        shift = i0 / g_lim;
    }
    bool follows = track > 0 && track != out;
    double constant = (follows || track == 0 ? offset : target) + shift;
    if (out > 0) {
        matrix_add(A, out-1, out-1, g_use);
        if (follows) matrix_add(A, out-1, track-1, -g_use);
        vector_add(b, out-1, g_use * constant);
    }
    if (in > 0) {
        if (out > 0) matrix_add(A, in-1, out-1, -g_use);
        if (follows) matrix_add(A, in-1, track-1, g_use);
        vector_add(b, in-1, -g_use * constant);
    }
}

/* The frequency sweep of a wave source, on or off, and the frequency it has without one. NULL for other parts. */
const SweepConfig *component_frequency_sweep(const Component *comp, double *still) {
    switch (comp->type) {
        case COMP_AC_VOLTAGE:    *still = comp->props.ac_voltage.frequency;    return &comp->props.ac_voltage.frequency_sweep;
        case COMP_SQUARE_WAVE:   *still = comp->props.square_wave.frequency;   return &comp->props.square_wave.frequency_sweep;
        case COMP_TRIANGLE_WAVE: *still = comp->props.triangle_wave.frequency; return &comp->props.triangle_wave.frequency_sweep;
        case COMP_SAWTOOTH_WAVE: *still = comp->props.sawtooth_wave.frequency; return &comp->props.sawtooth_wave.frequency_sweep;
        default: return NULL;
    }
}

/* The phase a swept source turns through in the step that ends at `end`. The frequency in the
   middle of the step is exact for a linear sweep. */
double component_sweep_turn(const Component *comp, double end, double dt) {
    double still;
    const SweepConfig *sw = component_frequency_sweep(comp, &still);
    return sw ? 2 * M_PI * dt * sweep_get_value(sw, still, end - dt / 2) : 0;
}

/* A formula as the straight line that touches it at the last x: y = rest + slope . x. Returns how many x. */
static int formula_tangent(const Component *comp, const Vector *last, double time, double *rest,
                           double slope[FORMULA_INPUTS]) {
    const Formula *f = formula_of(comp);
    double x[FORMULA_INPUTS + 2];
    int inputs = f ? formula_inputs(f, NULL) : 0;
    *rest = 0;
    for (int k = 0; k < inputs; k++) {
        x[k] = 0;
        for (int side = 0; side < 2; side++) {
            int row = comp->formula_row[k][side];
            if (row > 0 && last && row <= (int)last->size)
                x[k] += (side ? -1 : 1) * vector_get((Vector *)last, row - 1);
        }
    }
    if (!f) return 0;
    /* The same point as last time gives the same again. */
    Component *keep = (Component *)comp;
    const int asked = inputs;
    const size_t point = (size_t)(asked + 2) * sizeof *x;
    x[asked] = formula_reads_time(f) ? time : 0;
    x[asked + 1] = g_environment.temperature;
    if (keep->formula_seen == f && keep->formula_age == formula_store_age() && !memcmp(x, keep->formula_at, point)) {
        memcpy(slope, keep->formula_gave, (size_t)keep->formula_gave_inputs * sizeof *slope);
        *rest = keep->formula_gave[FORMULA_INPUTS];
        return keep->formula_gave_inputs;
    }
    *rest = formula_value(f, x, time, g_environment.temperature, slope);
    /* Next to a division by zero, where many models start, the slope is beyond any use and is cut off. But Newton runs
       away from the answer if the formula really is twice as steep as the cut, and switches of 1e15 S are in use.
       What comes out of one of those is in proportion to what goes in. */
    for (int k = 0; k < inputs; k++) {
        double most = x[k] != 0 ? CLAMP(2 * fabs(*rest / x[k]), 1e12, 1e18) : 1e12;
        slope[k] = CLAMP(slope[k], -most, most);
    }
    bool sound = isfinite(*rest);
    for (int k = 0; k < inputs; k++) sound = sound && isfinite(slope[k]);
    if (!sound) *rest = 0, inputs = 0;
    for (int k = 0; k < inputs; k++) *rest -= slope[k] * x[k];
    keep->formula_seen = f;
    keep->formula_age = formula_store_age();
    keep->formula_gave_inputs = (short)inputs;
    memcpy(keep->formula_at, x, point);
    memcpy(keep->formula_gave, slope, (size_t)inputs * sizeof *slope);
    keep->formula_gave[FORMULA_INPUTS] = *rest;
    return inputs;
}

bool component_formula_reads(const Component *comp, const char *net) {
    if (comp->type != COMP_EXPR_SOURCE && comp->type != COMP_EXPR_CURRENT) return false;
    const Formula *f = formula_of(comp);
    const FormulaInput *in = NULL;
    for (int k = f ? formula_inputs(f, &in) : 0; k-- > 0; )
        if (!in[k].current && (!_stricmp(in[k].a, net) || !_stricmp(in[k].b, net))) return true;
    return false;
}

int component_margins(const Component *comp, const Vector *at, double time, double *margin, int room) {
    if (comp->type != COMP_EXPR_SOURCE && comp->type != COMP_EXPR_CURRENT) return 0;
    const Formula *f = formula_of(comp);
    if (!f || !at) return 0;
    double x[FORMULA_INPUTS];
    int inputs = formula_inputs(f, NULL);
    for (int k = 0; k < inputs; k++) {
        x[k] = 0;
        for (int side = 0; side < 2; side++) {
            int row = comp->formula_row[k][side];
            if (row > 0 && row <= (int)at->size) x[k] += (side ? -1 : 1) * at->data[row - 1];
        }
    }
    return formula_margins(f, x, time, g_environment.temperature, margin, room);
}

bool bsim3_resize(Component *c, double w, double l) {
    Bsim3Point o;
    if (!(w > 0) || !(l > 0)) return false;
    if (!c->props.bsim3.gate_only && !bsim3_point(&c->props.bsim3.card, c->props.bsim3.pmos, w, l, 300.15, 0, 0, 0, &o)) return false;
    c->props.bsim3.w = w;
    c->props.bsim3.l = l;
    return true;
}

/* What the body under a gate holds, per oxide capacitance, at u above its flat-band voltage: all of the voltage while
   holes gather under the oxide, then only what a depletion layer in series with it leaves. */
static double depletion_charge(double u, double gamma) {
    if (u <= 0) return u;
    return gamma > 0 ? 2 * u / (1 + sqrt(1 + 4 * u / (gamma * gamma))) : 0;
}

/* The square root in the body effect, for a body `back` below the source. Above the source LEVEL 1 goes on along a
   straight line down to 0, and LEVEL 3 along a hyperbola. A square root would end there with an endless slope. */
static double body_root(double phi, double back, bool third, double *slope) {
    double root = sqrt(phi);
    if (back >= 0) {
        *slope = .5 / sqrt(phi + back);
        return sqrt(phi + back);
    }
    if (third) {
        double under = 1 - .5 * back / phi;
        *slope = .5 / (root * under * under);
        return root / under;
    }
    *slope = back > -2 * phi ? .5 / root : 0;
    return larger(0, root + .5 * back / root);
}

typedef struct {
    bool third;
    double sign, vto, gamma, phi, feedback;
    double oxide, over[3];      /* the capacitance of the oxide, and what overlaps the source, the drain and the body (F) */
} GateOxide;

/* What moves from the source, the drain and the body to the gate while the voltages there go from v[0] to v[1].
   Until there is a channel all of the charge is on the body. Then the body keeps what it had at the threshold, which
   moves with the voltage between the body and the lower end of the channel, and the rest is Meyer's, summed along
   the way. What the body holds follows from the voltages alone. The channel appears over 20 mV, because a body that
   floats can turn its own transistor on and off and has to settle there. */
static void gate_charge_moved(const GateOxide *g, double v[2][3], double *moved) {
    double on[2], drain[2], raised[2], body[2];
    for (int now = 0; now < 2; now++) {
        double skip, start = sqrt(g->phi);
        drain[now] = v[now][0] - v[now][1];
        raised[now] = g->gamma * (body_root(g->phi, v[now][2] - v[now][0] + smaller(0, drain[now]), g->third, &skip) - start);
        on[now] = v[now][0] - g->vto - raised[now] + g->feedback * fabs(drain[now]);
        double lead = on[now] - smaller(0, drain[now]), part = lead + GATE_FADE;
        double channel = lead > GATE_FADE ? lead : part > 0 ? part * part / (4 * GATE_FADE) : 0;
        body[now] = depletion_charge(v[now][2] - (g->vto - g->phi - g->gamma * start) - channel, g->gamma);
    }
    double part[3], skip;
    mos_gate_average(on[0], drain[0], on[1], drain[1], 0, 0, &part[0], &part[1], &skip);
    for (int k = 0; k < 3; k++) {
        double way = v[1][k] - v[0][k];
        moved[k] = g->over[k] * way + g->oxide * (k == 2 ? body[1] - body[0] : part[k] * (way - (raised[1] - raised[0])));
    }
}

/* The charge between the gate, n[0], and the drain, the source and the body, the pins after it. Each share of it
   depends on all three voltages, and Newton creeps near the threshold unless it knows all nine slopes. */
static void stamp_gate_oxide(Component *comp, Matrix *A, Vector *b, const int *n, const GateOxide *g, const Vector *trial,
                             double dt) {
    if (!g_stamp_prev_step || !(dt > 0)) return;
    const int to[] = {n[2], n[1], n[3]};
    const double nudge = 1e-6;
    double v[2][3], moved[3], by[3][3], rate = 1 / (storage_theta(comp) * dt);
    for (int now = 0; now < 2; now++)
        for (int k = 0; k < 3; k++) {
            const int ends[] = {n[0], to[k]};
            v[now][k] = g->sign * volts_across(now && trial ? trial : g_stamp_prev_step, ends);
        }
    gate_charge_moved(g, v, moved);
    for (int j = 0; j < 3; j++) {
        double at = v[1][j], then[3];
        v[1][j] = at + nudge;
        gate_charge_moved(g, v, then);
        for (int k = 0; k < 3; k++) by[k][j] = (then[k] - moved[k]) / (v[1][j] - at);
        v[1][j] = at;
    }
    int ends = 3;
    if (to[2] == to[0]) {               /* the body is on the source */
        ends = 2;
        moved[0] += moved[2];
        for (int j = 0; j < 3; j++) by[0][j] += by[2][j];
        for (int k = 0; k < 2; k++) by[k][0] += by[k][2];
    }
    for (int k = 0; k < ends; k++) {
        const int pair[] = {n[0], to[k]}, j = k == 0 ? 1 : 0, m = ends == 2 ? j : k == 2 ? 1 : 2;
        double rhs = by[k][k] * v[1][k] - moved[k], gx = ends == 2 ? 0 : rate * by[k][j], gy = rate * by[k][m];
        for (int i = 0; i < ends; i++) if (i != k) rhs += by[k][i] * v[1][i];
        DeviceCharge *q = add_charge(comp, A, b, k, pair, rate * by[k][k], g->sign * rate * rhs);
        stamp_slope(A, pair[0], pair[1], n[0], to[j], gx);
        stamp_slope(A, pair[0], pair[1], n[0], to[m], gy);
        if (q) {
            q->c = to[j];
            q->gx = gx;
            q->d = to[m];
            q->gy = gy;
        }
    }
}

static void stamp_gate_only(Component *comp, Matrix *A, Vector *b, const int *n, const Vector *trial, double dt) {
    const Bsim3Card *card = &comp->props.bsim3.card;
    double w = comp->props.bsim3.w, l = comp->props.bsim3.l, many = comp->props.bsim3.many;
    double sign = comp->props.bsim3.pmos ? -1 : 1;
    GateOxide g = {.sign = sign, .vto = sign * comp->props.bsim3.gate_vto, .gamma = comp->props.bsim3.gate_gamma,
                   .phi = comp->props.bsim3.gate_phi, .oxide = many * 3.9 * 8.854e-12 / card->TOX * w * l,
                   .over = {many * card->CGSO * w, many * card->CGDO * w, many * card->CGBO * l}};
    stamp_gate_oxide(comp, A, b, n, &g, trial, dt);
}

/* The channel, and the charge of the gate, the drain and the body against the source. Each of the three
   depends on all three voltages. */
static void stamp_bsim3(Component *comp, Matrix *A, Vector *b, const int *n, const Vector *trial, double dt) {
    enum { G, D, S, B };
    static const int pin[3] = {G, D, B};
    if (comp->props.bsim3.gate_only) { stamp_gate_only(comp, A, b, n, trial, dt); return; }
    double sign = comp->props.bsim3.pmos ? -1 : 1, many = comp->props.bsim3.many;
    double kelvin = g_environment.temperature + 273.15, x[3] = {0};
    for (int j = 0; j < 3 && trial; j++) {
        const int to_source[] = {n[pin[j]], n[S]};
        x[j] = sign * volts_across(trial, to_source);
    }
    double vds = x[1];
    if (trial) {
        x[1] = mos_limit(vds, comp->mos_vds_lin);
        if (!g_stamp_read_only) {
            if (x[1] != vds) g_junction_limited = true;
            comp->mos_vds_lin = x[1];
        }
    }
    Bsim3Point o;
    if (!bsim3_point(&comp->props.bsim3.card, comp->props.bsim3.pmos, comp->props.bsim3.w, comp->props.bsim3.l,
                     kelvin, x[0], x[1], x[2], &o)) return;

    /* What is heated by impact ionization flows from the higher end of the channel into the body. */
    int high = n[o.reversed ? S : D];
    double id = many * o.id, ib = many * o.ib;
    for (int j = 0; j < 3; j++) {
        stamp_slope(A, n[D], n[S], n[pin[j]], n[S], many * o.id_by[j]);
        stamp_slope(A, high, n[B], n[pin[j]], n[S], many * o.ib_by[j]);
        id -= many * o.id_by[j] * x[j];
        ib -= many * o.ib_by[j] * x[j];
    }
    if (n[D] > 0) vector_add(b, n[D]-1, -sign * id);
    if (n[S] > 0) vector_add(b, n[S]-1, sign * id);
    if (high > 0) vector_add(b, high-1, -sign * ib);
    if (n[B] > 0) vector_add(b, n[B]-1, sign * ib);

    double at_source = o.reversed ? o.id_by[1] : o.id_by[0] + o.id_by[1] + o.id_by[2];
    double pinched = o.vdsat > 0 ? smaller(1, fabs(x[1]) / o.vdsat) : 1;
    noise_conductance(n[D], n[S], many * larger(0, at_source) * (3 - pinched) / 3, kelvin);
    noise_between(high, n[B], 2 * ELECTRON * many * fabs(o.ib), 0, 1);

    double on = o.reversed ? x[0] - x[1] : x[0];
    comp->props.bsim3.op_vgs = sign * x[0];
    comp->props.bsim3.op_vds = sign * vds;
    comp->props.bsim3.op_vbs = sign * x[2];
    comp->props.bsim3.op_id = sign * many * (o.id + (o.reversed ? 0 : o.ib));
    comp->props.bsim3.op_gm = many * o.id_by[0];
    comp->props.bsim3.op_vth = sign * o.vth;
    comp->props.bsim3.op_region = on < o.vth ? 0 : fabs(x[1]) < o.vdsat ? 1 : 2;
    comp->props.bsim3.op_heat = many * (o.id * x[1] + o.ib * (o.reversed ? -x[2] : x[1] - x[2]));

    if (!g_stamp_prev_step || !(dt > 0)) return;
    double was[3], rate = many / (storage_theta(comp) * dt);
    for (int j = 0; j < 3; j++) {
        const int to_source[] = {n[pin[j]], n[S]};
        was[j] = sign * volts_across(g_stamp_prev_step, to_source);
    }
    Bsim3Point before;
    bsim3_point(&comp->props.bsim3.card, comp->props.bsim3.pmos, comp->props.bsim3.w, comp->props.bsim3.l,
                kelvin, was[0], was[1], was[2], &before);
    for (int k = 0; k < 3; k++) {
        const int ends[] = {n[pin[k]], n[S]}, j = k == 0 ? 1 : 0, m = k == 2 ? 1 : 2;
        const double *by = o.q_by[k];
        double all = rate * (by[0] + by[1] + by[2]);
        double rhs = rate * (by[0] * x[0] + by[1] * x[1] + by[2] * x[2] - (o.q[k] - before.q[k]));
        DeviceCharge *q = add_charge(comp, A, b, k, ends, all, sign * rhs);
        stamp_slope(A, ends[0], ends[1], ends[0], n[pin[j]], -rate * by[j]);
        stamp_slope(A, ends[0], ends[1], ends[0], n[pin[m]], -rate * by[m]);
        if (q) {
            q->c = n[pin[j]];
            q->gx = -rate * by[j];
            q->d = n[pin[m]];
            q->gy = -rate * by[m];
        }
    }
}

/* What tells the two transistors of a Darlington apart, which share everything else: the gain, the first of the two
   charges, and the junction voltages the last stamp linearised at. base and collector are the rows of the nodes
   behind RB and RC, 0 where the junctions are on the pins. */
typedef struct { double bf; int charge, base, collector; double *be_lin, *bc_lin; } BipolarHalf;

/* Smooth reverse-breakdown current: equals ibv at vrev = bv, and continues as a C1 straight-line
   tangent beyond icap (10 A) so Newton never overflows near or past breakdown. */
static double junction_rev_br(double vrev, double bv, double ibv, double vslope, double icap, double *g) {
    *g = 0;
    if (!(bv > 0) || !(ibv > 0) || !(vslope > 0) || vrev <= 0) return 0;
    double x = (vrev - bv) / vslope;
    if (x < -60.0) return 0;
    double cap = larger(icap, ibv);
    double vcap = bv + vslope * log(cap / ibv);
    if (vrev <= vcap) {
        double i = ibv * exp(x);
        *g = i / vslope;
        return i;
    }
    *g = cap / vslope;
    return cap + (*g) * (vrev - vcap);
}

/* Collector-junction Miller avalanche factor M - 1 = u / (1 - u) with u = (vcb / bv_cbo)^av_n,
   continued as a C1 straight-line tangent beyond M - 1 = 100 so Newton stays finite at V_CB = BV_CBO. */
static double bjt_avalanche_m1(double vcb, double bv_cbo, double av_n, double *dm1) {
    *dm1 = 0;
    if (!(bv_cbo > 0) || !(av_n > 0) || vcb <= 0) return 0;
    double n = CLAMP(av_n, 0.5, 1e6);
    const double m1_cap = 100.0;
    const double u_cap = m1_cap / (1.0 + m1_cap);
    double v_cap = bv_cbo * pow(u_cap, 1.0 / n);
    if (vcb <= v_cap) {
        double x = vcb / bv_cbo;
        if (x < 1e-12) return 0;
        double u = pow(x, n);
        if (!(u > 1e-300)) return 0;
        double d = 1.0 - u;
        if (d > 1.0 / (1.0 + m1_cap)) {
            *dm1 = (n * u) / (vcb * d * d);
            return u / d;
        }
    }
    double d_cap = 1.0 - u_cap;
    *dm1 = (n * u_cap) / (v_cap * d_cap * d_cap);
    return m1_cap + (*dm1) * (vcb - v_cap);
}

/* A bipolar transistor (Gummel-Poon) with its base, collector and emitter on n */
static void stamp_bipolar(Component *comp, Matrix *A, Vector *b, int *n, Vector *prev_solution, double dt,
                          BipolarHalf half) {
    double bf = half.bf;                 // Forward beta
    double Is = comp->props.bjt.is;      // Saturation current
    double nf = comp->props.bjt.nf;      // Emission coefficient
    bool ideal = comp->props.bjt.ideal;

    /* RB and RC connect the external pins to a private intrinsic base
       and collector. Both junctions and their stored charge use the
       intrinsic voltages. RC is what makes V_CE(sat) rise with current. */
    int pin_c = n[1], pin_b = n[0];
    if (half.base) {
        /* Keep both rows reserved when toggling ideal mode mid-run. */
        if (ideal) matrix_add(A, half.base - 1, half.base - 1, 1.0);
        else n[0] = half.base;  /* its resistance follows the charge in the base, below */
        if (ideal || !(comp->props.bjt.rc > 0)) matrix_add(A, half.collector - 1, half.collector - 1, 1.0);
        else {
            STAMP_CONDUCTANCE(n[1], half.collector, 1.0 / comp->props.bjt.rc);
            n[1] = half.collector;
        }
    }

    /* The simplified course presets specify VT directly. Switching
       to a physical model restores ambient temperature dependence. */
    double Vt = ideal && comp->props.bjt.fixed_vt > 0 ? comp->props.bjt.fixed_vt
                : (comp->props.bjt.tnom > 0 ? 8.617333262e-5 : 8.617e-5) * (g_environment.temperature + 273.15);

    /* IS is specified at room temperature. Holding it fixed while
       varying VT reverses the sign of the VBE temperature slope.
       Silicon approximation with EG = 1.11 eV and XTI = 3 unless the
       part gives its own. Gain rises with temperature as XTB, and the
       leakage currents follow both, as in SPICE. */
    double temp_ratio = (g_environment.temperature + 273.15) /
                        (comp->props.bjt.tnom > 0 ? comp->props.bjt.tnom : 298.15);
    double gain = 1, leak = 1, leak_c = 1;
    double ne = comp->props.bjt.ne > 0 ? comp->props.bjt.ne : 2 * nf;
    double nc = comp->props.bjt.nc > 0 ? comp->props.bjt.nc : 2 * comp->props.bjt.nr;
    if (!ideal && temp_ratio > 0) {
        double xti = comp->props.bjt.xti != 0 ? comp->props.bjt.xti : 3;
        double eg = comp->props.bjt.eg > 0 ? comp->props.bjt.eg : 1.11;
        double grow = pow(temp_ratio, xti) * exp(eg * (temp_ratio - 1) / Vt);
        Is *= grow;
        gain = pow(temp_ratio, comp->props.bjt.xtb);
        leak = leak_c = sqrt(grow) / gain;       /* emission coefficient 2 */
        if (comp->props.bjt.ne > 0) leak = pow(grow, 1 / ne) / gain;
        if (comp->props.bjt.nc > 0) leak_c = pow(grow, 1 / nc) / gain;
        bf *= gain;
    }

    // For PNP, invert voltage polarities
    double sign = comp->type == COMP_PNP_BJT || comp->type == COMP_PNP_DARLINGTON ? -1.0 : 1.0;

    /* Without a solution yet, every transistor starts out conducting. The limiter has to know, or it takes
       the next step for one from cut-off. */
    double Vbe = 0.6;
    double Vbc = 0.0;
    double Vce_real = 0.2;
    if (!prev_solution && !g_stamp_read_only) { *half.be_lin = Vbe; *half.bc_lin = Vbc; }
    /* The terminal voltages before the exp() clamps. The clamp holds a reverse-biased
       junction at about -0.13 V, which is fine for the exponential and useless for
       deciding what region the device is in - every cut-off transistor would read as
       though its collector junction were nearly conducting. */
    double Vbe_raw = Vbe, Vbc_raw = Vbc;
    if (prev_solution) {
        double vB = (n[0] > 0) ? vector_get(prev_solution, n[0]-1) : 0;
        double vC = (n[1] > 0) ? vector_get(prev_solution, n[1]-1) : 0;
        double vE = (n[2] > 0) ? vector_get(prev_solution, n[2]-1) : 0;
        Vbe = sign * (vB - vE);
        Vbc = sign * (vB - vC);
        /* The reader measures V_CE at the pins, outside RC. */
        Vce_real = sign * ((pin_c > 0 ? vector_get(prev_solution, pin_c-1) : 0) - vE);
        Vbe_raw = Vbe; Vbc_raw = Vbc;
        /* Limit BEFORE the clamp. The clamp is an overflow guard and always was; on its
           own it lets a forward junction jump 0.6 -> 1.03 V in one iteration, which is
           a factor of 1.6e7 in current, and Newton rings instead of converging. */
        double nr = ideal ? nf : comp->props.bjt.nr;
        if (!g_stamp_read_only) {
            Vbe = pn_limit(Vbe, *half.be_lin, nf * Vt, Is);
            Vbc = pn_limit(Vbc, *half.bc_lin, nr * Vt, Is);
            double vbr_slope = 2.0 * Vt;
            if (!ideal && comp->props.bjt.bv_ebo > 0 && Vbe_raw < -comp->props.bjt.bv_ebo + 10.0 * vbr_slope) {
                double vrev = pn_limit(-Vbe_raw - comp->props.bjt.bv_ebo,
                                       -*half.be_lin - comp->props.bjt.bv_ebo, vbr_slope, 10e-6) + comp->props.bjt.bv_ebo;
                Vbe_raw = -vrev;
            }
            if (!ideal && comp->props.bjt.bv_cbo > 0 && Vbc_raw < -comp->props.bjt.bv_cbo + 10.0 * vbr_slope) {
                double ibc = comp->props.bjt.ib_cbo > 0 ? comp->props.bjt.ib_cbo : 10e-6;
                double vrev = pn_limit(-Vbc_raw - comp->props.bjt.bv_cbo,
                                       -*half.bc_lin - comp->props.bjt.bv_cbo, vbr_slope, ibc) + comp->props.bjt.bv_cbo;
                Vbc_raw = -vrev;
            }
            if (Vbe != sign * (vB - vE) || Vbc != sign * (vB - vC) ||
                Vbe_raw != sign * (vB - vE) || Vbc_raw != sign * (vB - vC))
                g_junction_limited = true;
            *half.be_lin = Vbe_raw < 0 ? Vbe_raw : Vbe;
            *half.bc_lin = Vbc_raw < 0 ? Vbc_raw : Vbc;
        }
        /* At low temperatures the smaller IS requires more thermal
           voltages for the same current. Keep the same current ceiling. */
        double limit = 40 + larger(0, log(comp->props.bjt.is / Is));
        Vbe = CLAMP(Vbe, -5*nf*Vt, limit*nf*Vt);
        Vbc = CLAMP(Vbc, -5*nr*Vt, limit*nr*Vt);
    }

    /* Retain actual reverse bias for the Early term even when
       the exponential has become insignificant. */
    double be = smaller(Vbe, Vbe_raw), bc = smaller(Vbc, Vbc_raw);
    double vf = nf * Vt, vr = ideal ? vf : comp->props.bjt.nr * Vt;
    double lim = 40 + larger(0, log(comp->props.bjt.is / Is));
    BjtTransport t = bjt_transport(comp, Is, vf, vr, be, bc, lim);
    double br = (comp->props.bjt.br > 0 ? comp->props.bjt.br : 1) * gain;
    double ise = ideal ? 0 : comp->props.bjt.ise * leak, isc = ideal ? 0 : comp->props.bjt.isc * leak_c;
    double ve = ne * Vt, vc = nc * Vt;
    if (!(ve > 0)) ve = 2 * vf;
    if (!(vc > 0)) vc = 2 * vr;
    double leak_be = ise * expm1(be / ve);
    double leak_bc = isc * expm1(bc / vc);
    double Ibe = t.forward / bf + leak_be, Ibc = t.reverse / br + leak_bc;
    double Gbe = (t.forward + Is) / (bf * vf) + (leak_be + ise) / ve + 1e-12;
    double Gbc = (t.reverse + Is) / (br * vr) + (leak_bc + isc) / vc + 1e-12;
    if (comp->type == COMP_NPN_DARLINGTON || comp->type == COMP_PNP_DARLINGTON) {
        /* The 1 pS under the slopes is a leak that flows, not only a slope. In a pair that is off, nothing else decides
           where the node between the two is, and with the slope alone Newton creeps there by 3 % at a time. */
        Ibe += 1e-12 * be;
        Ibc += 1e-12 * bc;
    }
    if (!ideal && half.base) {
        double rb = comp->props.bjt.rb, least = comp->props.bjt.rbm, by_be = 0, by_bc = 0;
        if (least < rb && (least > 0 || comp->props.bjt.irb > 0)) {
            double span = rb - least;
            if (comp->props.bjt.irb > 0) {
                double slope, x = (Ibe + Ibc) / comp->props.bjt.irb;
                rb = least + span * base_crowding(x, &slope);
                if (x > 1e-9) {
                    by_be = span * slope * Gbe / comp->props.bjt.irb;
                    by_bc = span * slope * Gbc / comp->props.bjt.irb;
                }
            } else {
                rb = least + span / t.charge;
                by_be = span * t.dbe;       /* 1 / charge is t.factor */
                by_bc = span * t.dbc;
            }
        }
        rb = larger(rb, 1e-6);
        comp->props.bjt.op_rb = rb;
        STAMP_CONDUCTANCE(pin_b, n[0], 1.0 / rb);
        if (prev_solution && (by_be != 0 || by_bc != 0)) {
            /* The current through it also moves as the resistance does. */
            double drop = (pin_b > 0 ? vector_get(prev_solution, pin_b-1) : 0) - vector_get(prev_solution, n[0]-1);
            double hbe = -sign * drop / (rb * rb) * by_be, hbc = -sign * drop / (rb * rb) * by_bc;
            double rest = -sign * (hbe * be + hbc * bc);
            int row[2] = { pin_b, n[0] };
            for (int j = 0; j < 2; j++) {
                double way = j ? -1 : 1;
                if (row[j] <= 0) continue;
                matrix_add(A, row[j]-1, n[0]-1, way * (hbe + hbc));
                if (n[2] > 0) matrix_add(A, row[j]-1, n[2]-1, -way * hbe);
                if (n[1] > 0) matrix_add(A, row[j]-1, n[1]-1, -way * hbc);
                vector_add(b, row[j]-1, -way * rest);
            }
        }
    }
    /* Reverse junction breakdown (E-B at BV_EBO, C-B at BV_CBO) and collector-junction avalanche
       multiplication I_av = (M - 1) * I_transport flowing from collector into base. */
    double I_cb_br = 0, I_av = 0, Gav_be = 0, Gav_bc = 0;
    if (!ideal) {
        double vbr_slope = 2.0 * Vt;
        if (comp->props.bjt.bv_ebo > 0 && be < 0) {
            double Geb_br = 0;
            double I_eb_br = junction_rev_br(-be, comp->props.bjt.bv_ebo, 10e-6, vbr_slope, 10.0, &Geb_br);
            Ibe -= I_eb_br;
            Gbe += Geb_br;
        }
        if (comp->props.bjt.bv_cbo > 0 && bc < 0) {
            double ibc = comp->props.bjt.ib_cbo > 0 ? comp->props.bjt.ib_cbo : 10e-6;
            double Gcb_br = 0;
            I_cb_br = junction_rev_br(-bc, comp->props.bjt.bv_cbo, ibc, vbr_slope, 10.0, &Gcb_br);
            Ibc -= I_cb_br;
            Gbc += Gcb_br;
        }
    }
    double Ieq_be = Ibe - Gbe * be, Ieq_bc = Ibc - Gbc * bc;
    if (g_stamp_noise) {
        const double kelvin = g_environment.temperature + 273.15;
        noise_junction(n[0], n[2], Ibe, be, Gbe, kelvin, flicker(comp->props.bjt.kf, comp->props.bjt.af, Ibe + Ibc));
        noise_junction(n[0], n[1], Ibc, bc, Gbc, kelvin, 0);
        noise_between(n[1], n[2], 2 * ELECTRON * (t.forward + t.reverse + 2 * Is) * t.factor, 0, 1);      /* both ways */
        if (half.base && !ideal) noise_conductance(pin_b, n[0], 1 / comp->props.bjt.op_rb, kelvin);
        if (n[1] != pin_c) noise_conductance(pin_c, n[1], 1 / comp->props.bjt.rc, kelvin);
    }
    double transport = t.forward - t.reverse;
    double op_ic = transport * t.factor, op_ib = Ibe + Ibc;
    double Gm = (t.forward + Is) / vf * t.factor + transport * t.dbe;
    double Gmr = -(t.reverse + Is) / vr * t.factor + transport * t.dbc;
    double Ieq_c = op_ic - Gm * be - Gmr * bc;
    double Ieq_av = 0;
    if (!ideal && comp->props.bjt.bv_cbo > 0 && comp->props.bjt.av_n > 0 && bc < 0 && op_ic > 0) {
        double dm1 = 0;
        double m1 = bjt_avalanche_m1(-bc, comp->props.bjt.bv_cbo, comp->props.bjt.av_n, &dm1);
        if (m1 > 0 || dm1 > 0) {
            const double i_av_cap = 10.0;
            double raw = m1 * op_ic;
            double raw_be = m1 * Gm;
            double raw_bc = m1 * Gmr - dm1 * op_ic;
            if (raw > i_av_cap) {
                /* C1 straight-line continuation in Vbe beyond 10 A so avalanche stays finite under Newton. */
                double scale = i_av_cap / raw;
                I_av = i_av_cap * (1.0 + log(raw / i_av_cap));
                Gav_be = scale * raw_be;
                Gav_bc = scale * raw_bc;
            } else {
                I_av = raw;
                Gav_be = raw_be;
                Gav_bc = raw_bc;
            }
            Ieq_av = I_av - Gav_be * be - Gav_bc * bc;
            noise_between(n[1], n[0], 2 * ELECTRON * I_av, 0, 1);
        }
    }

    /* Which region the device is working in, by the state of its two junctions - the
       classification a textbook gives and the one a reader is taught to check first.
       Both junctions off is cut off; base-emitter on and base-collector off is the
       active region, the only one in which a small-signal gain means anything; both on
       is saturation, where the collector cannot follow the base any further.

       0.4 V is the threshold. A silicon junction passing any current worth the name is
       above 0.6 V, and one that is genuinely off sits below 0.2, so the boundary is
       wide and nothing sits on it by accident. */
    {
        int rg;
        bool be_on = Vbe_raw > 0.4, bc_on = Vbc_raw > 0.4;
        if (!be_on && !bc_on)     rg = 0;   /* cut off */
        else if (be_on && !bc_on) rg = 1;   /* active - the useful one */
        else if (be_on && bc_on)  rg = 2;   /* saturated */
        else                      rg = 3;   /* reverse active */
        comp->props.bjt.op_region = rg;
        comp->props.bjt.op_vbe = Vbe_raw;
        comp->props.bjt.op_vce = Vce_real;
        comp->props.bjt.op_ic = op_ic + I_av + I_cb_br;
        comp->props.bjt.op_ib = op_ib - I_av;
        comp->props.bjt.op_gm = Gm;
    }

    // Apply sign for PNP. Conductances/transconductances are the same for both
    // polarities (the matrix entries are derivatives w.r.t. node voltages); only
    // the Newton equivalent current sources flip with the device polarity.
    Ieq_be *= sign;
    Ieq_bc *= sign;
    Ieq_c *= sign;
    // Stamp B-E junction
    STAMP_CONDUCTANCE(n[0], n[2], Gbe);
    if (n[0] > 0) vector_add(b, n[0]-1, -Ieq_be);
    if (n[2] > 0) vector_add(b, n[2]-1, Ieq_be);

    // Stamp B-C junction (both modes: it is what makes saturation clamp V_CE)
    {
        STAMP_CONDUCTANCE(n[0], n[1], Gbc);
        if (n[0] > 0) vector_add(b, n[0]-1, -Ieq_bc);
        if (n[1] > 0) vector_add(b, n[1]-1, Ieq_bc);
    }

    // Collector current Ic = Gm*Vbe + Gmr*Vbc + Ieq_c flows C -> E through the device.
    // Transconductance (collector current controlled by Vbe)
    if (n[1] > 0 && n[0] > 0) matrix_add(A, n[1]-1, n[0]-1, Gm);
    if (n[1] > 0 && n[2] > 0) matrix_add(A, n[1]-1, n[2]-1, -Gm);
    if (n[2] > 0 && n[0] > 0) matrix_add(A, n[2]-1, n[0]-1, -Gm);
    if (n[2] > 0)             matrix_add(A, n[2]-1, n[2]-1, Gm);
    // Reverse transconductance (Vbc dependence, non-ideal mode only)
    if (Gmr != 0) {
        if (n[1] > 0 && n[0] > 0) matrix_add(A, n[1]-1, n[0]-1, Gmr);
        if (n[1] > 0)             matrix_add(A, n[1]-1, n[1]-1, -Gmr);
        if (n[2] > 0 && n[0] > 0) matrix_add(A, n[2]-1, n[0]-1, -Gmr);
        if (n[2] > 0 && n[1] > 0) matrix_add(A, n[2]-1, n[1]-1, Gmr);
    }
    // Newton equivalent current source for the collector current
    if (n[1] > 0) vector_add(b, n[1]-1, -Ieq_c);
    if (n[2] > 0) vector_add(b, n[2]-1, Ieq_c);

    // Collector-to-base avalanche multiplication current I_av(Vbe, Vbc) flowing C -> B
    if (I_av != 0 || Gav_be != 0 || Gav_bc != 0) {
        double iav_rhs = sign * Ieq_av;
        if (n[1] > 0) {
            if (n[0] > 0) matrix_add(A, n[1]-1, n[0]-1, Gav_be + Gav_bc);
            if (n[2] > 0) matrix_add(A, n[1]-1, n[2]-1, -Gav_be);
            matrix_add(A, n[1]-1, n[1]-1, -Gav_bc);
            vector_add(b, n[1]-1, -iav_rhs);
        }
        if (n[0] > 0) {
            matrix_add(A, n[0]-1, n[0]-1, -(Gav_be + Gav_bc));
            if (n[2] > 0) matrix_add(A, n[0]-1, n[2]-1, Gav_be);
            if (n[1] > 0) matrix_add(A, n[0]-1, n[1]-1, Gav_bc);
            vector_add(b, n[0]-1, iav_rhs);
        }
    }

    /* Charge storage: what gives the device a bandwidth. Two capacitances, each the
       sum of a diffusion term (transit time x the junction's own transconductance,
       which is the charge in transit) and a depletion term (the bias-dependent
       junction capacitance). C_bc is the one the Miller effect multiplies.

       Both are zero unless a part model set TF/TR/CJE/CJC, so nothing that was here
       before this changes. The companion is stamped between base-emitter and
       base-collector, the same backward-Euler form the diode's junction capacitance
       uses, and for the same reason: a trapezoidal companion needs the branch current
       from the last accepted step, which is state that would have to be advanced once
       per step rather than once per Newton iteration. */
    {
        double tf = comp->props.bjt.tf, tr = comp->props.bjt.tr;
        double cje = comp->props.bjt.cje, cjc = comp->props.bjt.cjc;
        if (tf > 0 || tr > 0 || cje > 0 || cjc > 0) {
            /* A reverse-biased junction keeps widening well past
               the -5 VT floor used for the exponential current.
               Using that floor for Cbc exaggerated Miller loading. */
            int nbe[2] = { n[0], n[2] };
            int nbc[2] = { n[0], n[1] };
            stamp_forward_storage(A, b, n, comp, half.charge, dt, sign, be, bc, Is, vf, vr, lim, t);
            stamp_diffusion(comp, A, b, half.charge + 1, nbc, tr, dt, sign, bc, vr, Is);
            double mje = comp->props.bjt.mje > 0 ? comp->props.bjt.mje : 0.33, vje = comp->props.bjt.vje;
            double mjc = comp->props.bjt.mjc > 0 ? comp->props.bjt.mjc : 0.33, vjc = comp->props.bjt.vjc;
            double tnom = comp->props.bjt.tnom > 0 ? comp->props.bjt.tnom : 298.15;
            if (!ideal) {
                warm_junction(g_environment.temperature + 273.15, tnom, mje, &cje, &vje);
                warm_junction(g_environment.temperature + 273.15, tnom, mjc, &cjc, &vjc);
            }
            stamp_depletion(comp, A, b, half.charge, nbe, dt, sign, smaller(Vbe, Vbe_raw), cje, vje, mje);
            stamp_depletion(comp, A, b, half.charge + 1, nbc, dt, sign, smaller(Vbc, Vbc_raw), cjc, vjc, mjc);
        }
    }
}

/* `amps` into the part at `node`, as Newton sees it: what it is at the voltages `volts` of the nodes `by`, and how it
   grows with each of them */
static void stamp_current(Matrix *A, Vector *b, int node, double amps, int count, const int *by, const double *slope,
                          const double *volts) {
    if (node <= 0) return;
    for (int k = 0; k < count; k++) {
        if (by[k] > 0) matrix_add(A, node-1, by[k]-1, slope[k]);
        amps -= slope[k] * volts[k];
    }
    vector_add(b, node-1, -amps);
}

/* A unijunction transistor. Its two bases are the ends of a bar of silicon, and the emitter is a junction into the bar
   at `eta` of the way up:

       E --rs-- e --junction-- j        j to B1:  1 / (eta rbb)       + a1 q
                                        B2 to j:  1 / ((1 - eta) rbb) + a2 q

   Below eta times the voltage from base to base, and a junction's drop, the emitter is off. Above it the emitter's
   carriers flood the lower part of the bar and make it conduct, which lowers j and lets more in: that is the peak
   point, and past it the emitter's voltage falls as its current grows, down to the valley. q is the emitter's current
   as the bar has it, tau behind the real one: tau dq/dt + q = i. It is the third row, in volts for milliamps, and is
   stamped as a capacitor of tau farads across one ohm.

   e, j and q are the rows `inside`, the next and the one after. */
static void stamp_unijunction(Component *comp, Matrix *A, Vector *b, const int *n, int inside, Vector *trial, double dt) {
    const int e = inside, j = inside + 1, q = inside + 2;
    const double celsius = g_environment.temperature, kelvin = larger(1, celsius + 273.15), warm = kelvin / 298.15;
    const double nvt = comp->props.ujt.n * 8.617333262e-5 * kelvin;
    const double is = comp->props.ujt.is * pow(warm, 3 / comp->props.ujt.n) * exp(1.11 / nvt * (warm - 1));
    const double cold = 1 / larger(.1, 1 + comp->props.ujt.tc * (celsius - 25));
    const double eta = comp->props.ujt.eta, rbb = comp->props.ujt.rbb;
    STAMP_CONDUCTANCE(n[0], e, conductance_of(comp->props.ujt.rs));
    noise_conductance(n[0], e, conductance_of(comp->props.ujt.rs), kelvin);

    const int junction[] = {e, j}, store[] = {q, 0};
    double raw = trial ? volts_across(trial, junction) : 0, v = raw;
    if (!g_stamp_read_only) {
        if (!trial) comp->bjt_vbe_lin = 0;
        v = pn_limit(raw, comp->bjt_vbe_lin, nvt, is);
        if (v != raw) g_junction_limited = true;
        comp->bjt_vbe_lin = v;
    }
    double g, amps = junction_current(is, nvt, v, &g), rest = amps - g * v;
    g += 1e-12;
    noise_junction(e, j, amps, v, g, kelvin, 0);
    STAMP_CONDUCTANCE(e, j, g);
    vector_add(b, e-1, -rest);
    vector_add(b, j-1, rest);
    matrix_add(A, q-1, q-1, 1);
    matrix_add(A, q-1, e-1, -1000 * g);
    matrix_add(A, q-1, j-1, 1000 * g);
    vector_add(b, q-1, 1000 * rest);
    stamp_junction_cap(comp, A, b, 0, store, comp->props.ujt.tau, dt);

    double held = trial ? larger(0, vector_get(trial, q-1)) : 0;
    const struct { int from, to; double g, a; } part[2] = {
        {j, n[2], cold / (eta * rbb), cold * comp->props.ujt.a1 / 1000},
        {n[1], j, cold / ((1 - eta) * rbb), cold * comp->props.ujt.a2 / 1000}};
    for (int k = 0; k < 2; k++) {
        const int ends[] = {part[k].from, part[k].to};
        double by = trial ? part[k].a * volts_across(trial, ends) : 0;      /* what a volt more of q lets through */
        noise_conductance(ends[0], ends[1], part[k].g + part[k].a * held, kelvin);
        STAMP_CONDUCTANCE(ends[0], ends[1], part[k].g + part[k].a * held);
        for (int end = 0; end < 2; end++) {
            if (ends[end] <= 0) continue;
            matrix_add(A, ends[end]-1, q-1, end ? -by : by);
            vector_add(b, ends[end]-1, (end ? -by : by) * held);
        }
    }
}

/* A mirror's current as a part of what it is asked for, `v` volts from its supply: none at `knee`, all of it a tenth of
   a volt further on, and a little more for each volt after that. Below the knee it turns round. */
static double mirror_share(double v, double knee, double vt, double early, double *slope) {
    double u = (v - knee) / vt, e = exp(-larger(u, -3)), rise = 1 - e, by = e / vt;
    if (u < -3) rise += (u + 3) * e;                /* a straight line from there, so that no guess overflows */
    double more = 1 + larger(0, v) / early;
    *slope = by * more + (v > 0 ? rise / early : 0);
    return rise * more;
}

/* An operational transconductance amplifier, half of an LM13700 between two supplies. The current into its bias pin,
   which is two junctions above the lower supply, is what its input pair shares out: the part that takes f of it,
   f = 1 / (1 + exp(-(V+ - V-) / VT)), sends it out by a mirror at the upper supply, and the other takes 1 - f in by
   one at the lower. The difference is I tanh((V+ - V-) / 2VT). */
#define OTA_BIAS_IS 4.02e-16        /* A, of each of the two junctions: 1.23 V at 10 uA */
#define OTA_BETA 125.0              /* 2 uA into each input at 500 uA, and 26 kohm between them */
#define OTA_KNEE_UP 0.8             /* V between the output and a supply when its mirror gives nothing */
#define OTA_KNEE_LOW 0.6
#define OTA_EARLY 1500.0            /* V: 15 Mohm at 100 uA */
#define OTA_PIN_FARADS 5e-12
#define OTA_BW_HZ 2e6               /* TI SNOSBW2F p.5 Table 6.4: open-loop bandwidth 2 MHz typ at I_ABC = 500 uA */
static void stamp_ota(Component *comp, Matrix *A, Vector *b, const int *n, int lag, Vector *trial, double dt) {
    const int minus = n[0], plus = n[1], out = n[2], bias = n[3];
    const double low = comp->props.opamp.vmin, high = comp->props.opamp.vmax;
    const double kelvin = larger(1, g_environment.temperature + 273.15), warm = kelvin / 298.15;
    const double vt = 8.617333262e-5 * kelvin, is = OTA_BIAS_IS * pow(warm, 3) * exp(1.11 / vt * (warm - 1));
    double at[4] = {0};             /* the pins' voltages, the bias pin's as far as Newton may move it */
    for (int k = 0; k < 4; k++)
        if (trial && n[k] > 0) at[k] = vector_get(trial, n[k]-1);
    double raw = trial ? at[3] - low : 0, v = raw;
    if (!g_stamp_read_only) {
        if (!trial) comp->bjt_vbe_lin = 0;
        v = pn_limit(raw, comp->bjt_vbe_lin, 2 * vt, is);
        if (v != raw) g_junction_limited = true;
        comp->bjt_vbe_lin = v;
    }
    at[3] = v + low;
    double g, into = junction_current(is, 2 * vt, v, &g);
    double given = larger(0, into), by_bias = into > 0 ? g : 0;
    const int only_bias[] = {bias};
    const double leaky = g + 1e-12;
    stamp_current(A, b, bias, into + 1e-12 * v, 1, only_bias, &leaky, &at[3]);

    double f = 1 / (1 + exp(CLAMP(-(at[1] - at[0]) / vt, -200, 200))), turn = given * f * (1 - f) / vt;
    const int inputs[] = {plus, minus, bias};
    const double input_volts[] = {at[1], at[0], at[3]};
    const double plus_slope[] = {turn / OTA_BETA, -turn / OTA_BETA, by_bias * f / OTA_BETA};
    const double minus_slope[] = {-turn / OTA_BETA, turn / OTA_BETA, by_bias * (1 - f) / OTA_BETA};
    stamp_current(A, b, plus, given * f / OTA_BETA, 3, inputs, plus_slope, input_volts);
    stamp_current(A, b, minus, given * (1 - f) / OTA_BETA, 3, inputs, minus_slope, input_volts);

    /* Its bandwidth is a lag on the input pair, on the row `lag`. */
    stamp_lag(A, b, lag-1, plus, minus, 1 / (2 * M_PI * OTA_BW_HZ), dt, 1);
    double kept = trial ? vector_get(trial, lag-1) : 0, vd = at[1] - at[0] - kept;
    double fo = 1 / (1 + exp(CLAMP(-vd / vt, -200, 200))), turno = given * fo * (1 - fo) / vt;
    double up_slope, low_slope;
    double up = mirror_share(high - at[2], OTA_KNEE_UP, vt, OTA_EARLY, &up_slope);
    double down = mirror_share(at[2] - low, OTA_KNEE_LOW, vt, OTA_EARLY, &low_slope);
    double both = fo * up - (1 - fo) * down;
    const double by_input = turno * (up + down);
    const int all[] = {plus, minus, lag, bias, out};
    const double volts[] = {at[1], at[0], kept, at[3], at[2]};
    const double slope[] = {-by_input, by_input, by_input, -by_bias * both,
                            given * (fo * up_slope + (1 - fo) * low_slope) + 1e-12};
    stamp_current(A, b, out, -given * both + 1e-12 * at[2], 5, all, slope, volts);

    for (int k = 0; k < 3; k++) {
        const int pin[] = {n[k], 0};
        stamp_junction_cap(comp, A, b, k, pin, OTA_PIN_FARADS, dt);
    }
}

/* A Darlington pair: the first transistor's emitter is the second one's base, on a node of its own, and the
   collectors are one. So it takes two junction voltages to turn on, and it cannot pull its collector below one of
   them. Both have the same gain b, and (1 + b)^2 - 1 is the gain of the pair. */
static void stamp_darlington(Component *comp, Matrix *A, Vector *b, const int *n, int middle, Vector *prev_solution,
                             double dt) {
    int driver[3] = {n[0], n[1], middle}, output[3] = {middle, n[1], n[2]};
    double each = component_darlington_gain(comp);
    stamp_bipolar(comp, A, b, driver, prev_solution, dt,
                  (BipolarHalf){each, 2, 0, 0, &comp->driver_be_lin, &comp->driver_bc_lin});
    double ic = comp->props.bjt.op_ic, ib = comp->props.bjt.op_ib, vbe = comp->props.bjt.op_vbe;
    double gm = comp->props.bjt.op_gm;
    int region = comp->props.bjt.op_region;
    stamp_bipolar(comp, A, b, output, prev_solution, dt,
                  (BipolarHalf){each, 0, 0, 0, &comp->bjt_vbe_lin, &comp->bjt_vbc_lin});
    /* The panel shows the pair. The output transistor never saturates, the first one does. */
    comp->props.bjt.op_vbe += vbe;
    comp->props.bjt.op_ic += ic;
    comp->props.bjt.op_ib = ib;
    if (region == 2 && comp->props.bjt.op_region == 1) comp->props.bjt.op_region = 2;
    /* A change at the base reaches the output's base less what the first emitter takes, one part in 1 + gm r. */
    double out = comp->props.bjt.op_gm, load = out / larger(each, 1e-3);
    comp->props.bjt.op_gm = gm + load > 0 ? out * gm / (gm + load) : 0;
}

#define IDEAL_TRANSFORMER_LEAK 1e-9     /* S across the primary of an ideal one, for a primary that nothing else ties down */

/* The rows of a real transformer, from k on, see transformer_core. i1 enters at P1 and i2 at S1. With a tap the current i2
   is that of the upper half and i3, which enters at the tap, that of the lower. a and b are the two halves of the core.

        v1 - R1 i1 - L dxa/dt = 0
        v2 - R2 i2 - N L dxb/dt = 0
        v3 - R2 i3 - (v2 - R2 i2) = 0                                              with a tap
        (leakage / L) (i1 - amps(xa)/2 - (v1 - R1 i1)/2Rc) - xa + xb = 0
        i1 + N (i2 + i3) - (amps(xa) + amps(xb))/2 - (v1 - R1 i1)/2Rc - (v2 - R2 i2)/2NRc = 0 */
static void stamp_transformer(Component *comp, Matrix *A, Vector *b, const int *n, int k, double dt, const Vector *prev_solution) {
    const bool tap = comp->type == COMP_TRANSFORMER_CT;
    const double L = comp->props.transformer.l_primary, N = turns_per_winding(comp), leak = comp->props.transformer.l_leak / L;
    const double loss = comp->props.transformer.r_core > 0 ? .5 / comp->props.transformer.r_core : 0;
    const Vector *mem = g_stamp_prev_step ? g_stamp_prev_step : prev_solution;
    const int core = k + 2 + tap, leaks = core, turns = core + 1;       /* the unknowns xa and xb, and the last two rows */
    const double per = dt > 1e8 ? 0 : L / (storage_theta(comp) * dt);   /* at rest no flux changes */
    double slope[2] = {1, 1}, less[2] = {0, 0};                         /* amps(x) = slope x - less around the trial value */

    for (int i = 0; i < 2; i++) {
        const double r = component_winding_ohms(comp, i), turn = i ? N : 1;
        const int plus = n[2 * i], minus = n[2 * i + 1];
        if (plus > 0) { matrix_add(A, k + i, plus - 1, 1); matrix_add(A, plus - 1, k + i, 1); }
        if (minus > 0) { matrix_add(A, k + i, minus - 1, -1); matrix_add(A, minus - 1, k + i, -1); }
        matrix_add(A, k + i, k + i, -r);
        matrix_add(A, k + i, core + i, -turn * per);
        if (per > 0 && mem && core + 1 < mem->size) {
            double was = (plus > 0 ? vector_get(mem, plus - 1) : 0) - (minus > 0 ? vector_get(mem, minus - 1) : 0);
            vector_add(b, k + i, -storage_carry(comp, was - r * vector_get(mem, k + i)) - turn * per * vector_get(mem, core + i));
        }
        /* what this half of the core loses */
        if (loss > 0) {
            for (int row = i ? turns : leaks; row <= turns; row++) {
                double g = loss / turn * (row == leaks ? leak : 1);
                if (plus > 0) matrix_add(A, row, plus - 1, -g);
                if (minus > 0) matrix_add(A, row, minus - 1, g);
                matrix_add(A, row, k + i, g * r);
            }
        }
        if (prev_solution && core + 1 < prev_solution->size) {
            double x = vector_get(prev_solution, core + i), amps = transformer_core(comp, x, &slope[i]);
            less[i] = slope[i] * x - amps;
        }
    }
    if (tap) {
        const double r = component_winding_ohms(comp, 1);
        if (n[2] > 0) matrix_add(A, k + 2, n[2] - 1, -1);
        if (n[3] > 0) { matrix_add(A, k + 2, n[3] - 1, 2); matrix_add(A, n[3] - 1, k + 2, 1); }
        if (n[4] > 0) { matrix_add(A, k + 2, n[4] - 1, -1); matrix_add(A, n[4] - 1, k + 2, -1); }
        matrix_add(A, k + 2, k + 1, r);
        matrix_add(A, k + 2, k + 2, -r);
        matrix_add(A, turns, k + 2, N);
    }
    matrix_add(A, leaks, k, leak);
    matrix_add(A, leaks, core, -leak * slope[0] / 2 - 1);
    matrix_add(A, leaks, core + 1, 1);
    vector_add(b, leaks, -leak * less[0] / 2);
    matrix_add(A, turns, k, 1);
    matrix_add(A, turns, k + 1, N);
    matrix_add(A, turns, core, -slope[0] / 2);
    matrix_add(A, turns, core + 1, -slope[1] / 2);
    vector_add(b, turns, -(less[0] + less[1]) / 2);
}

void component_stamp(Component *comp, Matrix *A, Vector *b,
                     int *node_map, int num_nodes,
                     double time, Vector *prev_solution, double dt) {
    if (!comp || !A || !b || !node_map) return;
    g_charges_met = 0;
    if (!g_stamp_read_only) comp->charges = 0;

    // Get node indices
    int n[MAX_TERMINALS];
    for (int i = 0; i < comp->num_terminals; i++) {
        n[i] = (comp->node_ids[i] > 0) ? node_map[comp->node_ids[i]] : 0;
    }

    /* A part that has released its magic smoke is not a part any more.

       thermal.failed was set by the damage model and then read by nothing at all: a resistor
       that had visibly burned went on conducting its rated current for ever, and the only sign
       it had failed was a puff of smoke that expired in about a second. These fail OPEN, which
       is how a resistor, a lamp, a fuse, an LED or a small-signal diode goes - the element
       vaporises. Parts that fail short, like a punched-through junction, are not in this list:
       guessing which way a transistor died is worse than leaving it alone. */
    if (comp->thermal.failed && comp->num_terminals >= 2) {
        switch (comp->type) {
            case COMP_RESISTOR: case COMP_LAMP: case COMP_FUSE:
            case COMP_LED: case COMP_DIODE: case COMP_ZENER: case COMP_SCHOTTKY: {
                STAMP_CONDUCTANCE(n[0], n[1], BURNED_SIEMENS);
                return;
            }
            default: break;
        }
    }

    switch (comp->type) {
        case COMP_GROUND: {
            // Ground forces node to 0V
            if (n[0] > 0) {
                double g_large = 1e10;
                matrix_add(A, n[0]-1, n[0]-1, g_large);
            }
            break;
        }

        case COMP_DC_VOLTAGE: {
            double V = comp->props.dc_voltage.voltage;
            // Apply voltage sweep if enabled
            V = sweep_get_value(&comp->props.dc_voltage.voltage_sweep, V, time);
            int volt_idx = num_nodes + comp->voltage_var_idx;

            // Voltage source stamp
            if (n[0] > 0) {
                matrix_add(A, volt_idx, n[0]-1, 1);
                matrix_add(A, n[0]-1, volt_idx, 1);
            }
            if (n[1] > 0) {
                matrix_add(A, volt_idx, n[1]-1, -1);
                matrix_add(A, n[1]-1, volt_idx, -1);
            }
            /* Real sources have an internal resistance: v0 - v1 - R i = V, so the terminal
               voltage sags with the load. Ideal mode (the default) leaves it out. */
            if (!comp->props.dc_voltage.ideal && comp->props.dc_voltage.r_series > 0)
                matrix_add(A, volt_idx, volt_idx, -comp->props.dc_voltage.r_series);
            vector_add(b, volt_idx, V);
            break;
        }

        case COMP_ARB_SOURCE: {
            /* replay a sample table: one pass per period, linearly interpolated and wrapped */
            double per = comp->props.arb_source.period > 1e-12 ? comp->props.arb_source.period : 1e-3;
            double ph = time / per;
            double V = comp->props.arb_source.amplitude * arb_table_value(comp->props.arb_source.table, ph)
                     + comp->props.arb_source.offset;
            int vi = num_nodes + comp->voltage_var_idx;
            if (n[0] > 0) { matrix_add(A, vi, n[0]-1, 1); matrix_add(A, n[0]-1, vi, 1); }
            if (n[1] > 0) { matrix_add(A, vi, n[1]-1, -1); matrix_add(A, n[1]-1, vi, -1); }
            vector_add(b, vi, V);
            break;
        }

        case COMP_AC_VOLTAGE: {
            double amp = comp->props.ac_voltage.amplitude;
            double freq = comp->props.ac_voltage.frequency;
            double phase = comp->props.ac_voltage.phase * M_PI / 180.0;
            double offset = comp->props.ac_voltage.offset;

            // Apply amplitude and frequency sweeps if enabled
            amp = sweep_get_value(&comp->props.ac_voltage.amplitude_sweep, amp, time);
            freq = sweep_get_value(&comp->props.ac_voltage.frequency_sweep, freq, time);

            // A swept frequency must be integrated into phase (phi += 2*pi*f*dt per step, see
            // simulation_step); sin(2*pi*f(t)*t) would chirp at f + t*df/dt instead of f.
            double V;
            if (comp->props.ac_voltage.frequency_sweep.enabled) {
                /* sweep_phase is at the start of the step until the step is accepted. */
                double turn = g_stamp_prev_step && !g_stamp_read_only ? component_sweep_turn(comp, time, dt) : 0;
                V = amp * sin(comp->sweep_phase + turn + phase) + offset;
            } else
                V = amp * sin(2 * M_PI * freq * time + phase) + offset;
            int volt_idx = num_nodes + comp->voltage_var_idx;

            if (n[0] > 0) {
                matrix_add(A, volt_idx, n[0]-1, 1);
                matrix_add(A, n[0]-1, volt_idx, 1);
            }
            if (n[1] > 0) {
                matrix_add(A, volt_idx, n[1]-1, -1);
                matrix_add(A, n[1]-1, volt_idx, -1);
            }
            if (!comp->props.ac_voltage.ideal && comp->props.ac_voltage.r_series > 0)
                matrix_add(A, volt_idx, volt_idx, -comp->props.ac_voltage.r_series);
            vector_add(b, volt_idx, V);
            break;
        }

        case COMP_DC_CURRENT: {
            double I = comp->props.dc_current.current;
            // Apply current sweep if enabled
            I = sweep_get_value(&comp->props.dc_current.current_sweep, I, time);
            /* A real current source is a Norton pair: the shunt resistance carries some of the
               current once the compliance voltage rises. Ideal mode (the default) omits it. */
            if (!comp->props.dc_current.ideal && comp->props.dc_current.r_parallel > 0)
                STAMP_CONDUCTANCE(n[0], n[1], conductance_of(comp->props.dc_current.r_parallel));
            if (n[0] > 0) vector_add(b, n[0]-1, -I);
            if (n[1] > 0) vector_add(b, n[1]-1, I);
            break;
        }

        case COMP_RESISTOR: {
            STAMP_CONDUCTANCE(n[0], n[1], 1.0 / component_resistance(comp));
            break;
        }

        case COMP_CAPACITOR:
        case COMP_CAPACITOR_ELEC:
        case COMP_TOROID: {
            // Backward Euler companion model for capacitor:
            // i_C = C * dv/dt ≈ C * (v - v_prev) / dt = Geq * v - Ieq
            // where Geq = C/dt and Ieq = C * v_prev / dt
            // (a toroid is a one-terminal capacitor to ground: n[1] is forced to 0)
            double C = (comp->type == COMP_CAPACITOR) ? comp->props.capacitor.capacitance :
                       (comp->type == COMP_TOROID) ? toroid_capacitance(comp) :
                       comp->props.capacitor_elec.capacitance;
            if (comp->type == COMP_TOROID) n[1] = 0;
            // That is the operating point, where there is no previous step. In a transient the
            // rule is comp->storage.theta, see component_storage_begin.
            bool trap = (g_stamp_prev_step != NULL);
            Vector *mem = g_stamp_prev_step ? g_stamp_prev_step : prev_solution;
            double v_prev = 0;
            if (mem) {
                double v1 = (n[0] > 0) ? vector_get(mem, n[0]-1) : 0;
                double v2 = (n[1] > 0) ? vector_get(mem, n[1]-1) : 0;
                v_prev = v1 - v2;
            }
            /* ESR / ESL / leakage are folded in here; in ideal mode (the default) this is the
               plain theta-method companion. (void)C keeps the shared type dispatch above. */
            (void)C;
            double trial = 0;
            if (trap && prev_solution && comp->type == COMP_CAPACITOR && comp->props.capacitor.v_half > 0) {
                trial = (n[0] > 0 ? vector_get(prev_solution, n[0]-1) : 0)
                      - (n[1] > 0 ? vector_get(prev_solution, n[1]-1) : 0);
            }
            CapCompanion cc = component_cap_companion(comp, dt, trap && mem, v_prev, trial);
            /* No memory means no companion current - but the initial condition is not memory.
               It is a source of a value the circuit was built with, and component_cap_companion
               returns it as Ieq through the same field. Zeroing that turned a capacitor built at
               10 V into a plain 1 mohm resistor across its own terminals, which shorts it to
               whatever it sits on: The Two-Capacitor Problem solved its operating point with the
               charged capacitor at 0 V, and the flow display drew 10 kA on the wire (1 V of node
               error is 1000 A at 1 mohm). It survived or not depending on whether Newton had a
               prev_solution yet, so an unrelated second circuit on the sheet changed the answer. */
            bool ic_source = (comp->type == COMP_CAPACITOR      && comp->props.capacitor.voltage != 0.0) ||
                             (comp->type == COMP_CAPACITOR_ELEC && comp->props.capacitor_elec.voltage != 0.0);
            if (!mem && !ic_source) cc.Ieq = 0;

            STAMP_CONDUCTANCE(n[0], n[1], cc.G);
            if (cc.G_leak > 0) STAMP_CONDUCTANCE(n[0], n[1], cc.G_leak);
            // Ieq represents the capacitor's "memory" current
            // Positive Ieq means capacitor was charged (n1 > n2), so it sources current at n1
            if (n[0] > 0) vector_add(b, n[0]-1, cc.Ieq);
            if (n[1] > 0) vector_add(b, n[1]-1, -cc.Ieq);
            break;
        }

        case COMP_INDUCTOR: {
            double L = comp->props.inductor.inductance;
            int curr_idx = num_nodes + comp->voltage_var_idx;
            bool zero_flux = comp->props.inductor.zero_start && !g_stamp_prev_step;
            double rp = comp->props.inductor.ideal ? 0 : comp->props.inductor.r_parallel;
            if (zero_flux && !(rp > 0)) {
                /* An initial condition is a constraint on current. A DC
                   short here would discharge the initial capacitor into
                   an artificial, and sometimes enormous, branch current. */
                matrix_add(A, curr_idx, curr_idx, 1);
                break;
            }
            // theta method, with the rule component_storage_begin chose for this step:
            //   theta V_n + (1-theta) V_prev = L (I_n - I_prev)/dt
            //   -> V_n - (L/(theta dt)) I_n = -K V_prev - (L/(theta dt)) I_prev,  K = (1-theta)/theta
            /* Play boundaries can produce a finite jump in d(flux)/dt.
               A one-sided difference avoids ringing on these jumps. */
            bool play = !comp->props.inductor.ideal && comp->props.inductor.i_coerc > 0;
            const double TH = play ? 1 : storage_theta(comp);
            Vector *mem = g_stamp_prev_step ? g_stamp_prev_step : prev_solution;
            bool trans = (mem != NULL) && curr_idx < (int)mem->size;
            double Req = trans ? L / (TH * dt) : L / dt;
            if (dt > 1e8) Req = smaller(Req, 1e-9);    /* the same for the gigahenry that opens a feedback loop */
            /* Winding resistance. Without it an inductor is lossless, so any L-C loop it sits in
               rings for ever - which is what made the switching converters run away. The equation
               becomes V = L di/dt + R_dcr i, i.e. one more term on the current variable. */
            double Rdcr = comp->props.inductor.ideal ? 0.0 : comp->props.inductor.dcr;
            if (Rdcr < 0) Rdcr = 0;
            double Veq = 0;
            if (zero_flux) {
                /* At zero initial flux the entire terminal current
                   flows through Rcore in series with DCR. */
                Req = rp;
            } else if (trans) {
                double Iprev = vector_get(mem, curr_idx);
                double v0p = (n[0] > 0) ? vector_get(mem, n[0]-1) : 0, v1p = (n[1] > 0) ? vector_get(mem, n[1]-1) : 0;
                /* The theta method integrates the INDUCTIVE voltage, so the resistive part of
                   last step's terminal voltage has to come off first. Leaving it in adds a
                   spurious +K R I_prev to the row, which cancels part of the DCR: a branch set
                   to zeta = 0.30 then rings as if it were 0.21. */
                double vm = v0p - v1p - Rdcr * Iprev;
                /* The auxiliary row measures total winding current. Only
                   magnetizing current contributes to flux and saturation. */
                if (rp > 0) Iprev -= vm / rp;
                double carry = play ? 0 : storage_carry(comp, vm);
                Veq = -carry - Req * Iprev;
                if (g_stamp_prev_step && prev_solution && !comp->props.inductor.ideal &&
                    comp->props.inductor.i_sat > 0) {
                    /* Integrate winding flux, then linearize at the trial
                       current. Choose the knee to keep L(Isat) = 0.7 L0. */
                    double trial = vector_get(prev_solution, curr_idx);
                    if (rp > 0) {
                        double v = (n[0] > 0 ? vector_get(prev_solution, n[0]-1) : 0)
                                 - (n[1] > 0 ? vector_get(prev_solution, n[1]-1) : 0);
                        trial -= (v - Rdcr * trial) / rp;
                    }
                    double flux;
                    if (comp->props.inductor.i_coerc > 0) {
                        const DeviceHistory *st = g_stamp_read_only ? &comp->history_solve : &comp->history;
                        MagneticHistory trial_state;
                        double tangent, work;
                        flux = core_change(comp, &st->core, trial, &trial_state, &tangent, &work);
                        Req = tangent / (TH * dt);
                    } else {
                        double base, knee = winding_knee(comp, &base);
                        flux = L * storage_change(trial, Iprev, knee, base);
                        Req *= storage_slope(trial, knee, base);
                    }
                    Veq = -carry + flux / (TH * dt) - Req * trial;
                }
                if (rp > 0) {
                    /* Vm = Req (I - Vm/Rcore) + Veq */
                    double factor = 1 + Req / rp;
                    Req /= factor;
                    Veq /= factor;
                }
            }

            if (n[0] > 0) {
                matrix_add(A, curr_idx, n[0]-1, 1);
                matrix_add(A, n[0]-1, curr_idx, 1);
            }
            if (n[1] > 0) {
                matrix_add(A, curr_idx, n[1]-1, -1);
                matrix_add(A, n[1]-1, curr_idx, -1);
            }
            matrix_add(A, curr_idx, curr_idx, -(Req + Rdcr));   /* the history term above uses the inductive part only */
            vector_add(b, curr_idx, Veq);
            break;
        }

        case COMP_PHOTODIODE:
        case COMP_DIODE: {
            if (comp->props.diode.ideal && comp->type == COMP_DIODE) {
                /* Textbook "ideal diode with a 0.7 V drop": a switch in series with a battery.
                   Off it is a 1 MOhm leak, on it is 0.7 V behind 1 ohm - no exponential knee,
                   which is exactly the difference the Ideal vs Real Diode template shows. */
                const double Vf = 0.7, Ron = 1.0, Roff = 1e6;
                double Vd_i = 0;
                if (prev_solution) {
                    double a_ = (n[0] > 0) ? vector_get(prev_solution, n[0]-1) : 0;
                    double k_ = (n[1] > 0) ? vector_get(prev_solution, n[1]-1) : 0;
                    Vd_i = a_ - k_;
                }
                double Gi, Ii;
                if (Vd_i > Vf) { Gi = 1.0 / Ron; Ii = -Vf / Ron; }   /* i = (Vd - Vf)/Ron */
                else           { Gi = 1.0 / Roff; Ii = 0; }          /* i = Vd / Roff */
                noise_conductance(n[0], n[1], Gi, g_environment.temperature + 273.15);
                STAMP_CONDUCTANCE(n[0], n[1], Gi);
                if (n[0] > 0) vector_add(b, n[0]-1, -Ii);
                if (n[1] > 0) vector_add(b, n[1]-1, Ii);
                break;
            }
            if (comp->props.diode.tnom > 0) {           /* from a model card */
                double v = 0.6, raw = 0;
                if (!prev_solution && !g_stamp_read_only) comp->mos_body_lin = v;
                if (prev_solution) {
                    raw = volts_across(prev_solution, n);
                    v = diode_limit(comp, raw);
                }
                /* The charge in transit at the voltage of the step before: asked first, while the answer of the
                   last read-out, which was at that voltage, is still kept. */
                const double tt = comp->props.diode.tt;
                const bool transit = tt > 0 && dt > 0 && g_stamp_prev_step;
                double stored_before = 0;
                if (transit) {
                    double before = g_stamp_zero_junctions ? 0 : volts_across(g_stamp_prev_step, n);
                    stored_before = diode_point_kept(comp, before, 1).stored;
                }
                DiodePoint at = diode_point_kept(comp, v, 0);
                double rest = at.i - at.g * v;
                noise_junction(n[0], n[1], at.i, v, at.g, diode_kelvin(comp), flicker(comp->props.diode.kf, comp->props.diode.af, at.i));
                STAMP_CONDUCTANCE(n[0], n[1], at.g);
                if (n[0] > 0) vector_add(b, n[0]-1, -rest);
                if (n[1] > 0) vector_add(b, n[1]-1, rest);
                if (transit) stamp_charge(comp, A, b, 0, n, dt, 1, v, tt * at.dstored, tt * at.stored, tt * stored_before);
                const double light = component_light_current(comp);     /* from cathode to anode, through the part */
                noise_between(n[0], n[1], 2 * ELECTRON * light, 0, 1);
                if (light > 0 && n[0] > 0) vector_add(b, n[0]-1, light);
                if (light > 0 && n[1] > 0) vector_add(b, n[1]-1, -light);
                double cj = diode_bare(comp) ? 0 : comp->props.diode.cjo, vj = comp->props.diode.vj;
                if (cj > 0) {       /* without one there is nothing to warm and nothing to stamp */
                    warm_junction(diode_kelvin(comp), comp->props.diode.tnom, comp->props.diode.grading, &cj, &vj);
                    stamp_depletion(comp, A, b, 0, n, dt, 1, raw, cj, vj, comp->props.diode.grading);
                }
                break;
            }
            double Is = comp->props.diode.is;
            // Calculate thermal voltage from global environment temperature
            // Vt = k*T/q where k/q = 8.617e-5 V/K
            double Vt = 8.617333262e-5 * (g_environment.temperature + 273.15);
            double nn = comp->props.diode.n;
            double nVt = nn * Vt;
            Is *= junction_warm(nn, 3, 1.11);
            const double most = nVt * (40 + (Is > 0 ? larger(0, log(1e-14 / Is)) : 0));    /* a small Is reaches its current later */

            double Vd = 0.6;
            double v1_raw = 0, v2_raw = 0;
            /* Reverse breakdown, where the part has one: IBV flows at BV, and e times more for each n Vt past
               it. Held where 10 A would flow. A part with none is read down to 100 V, as it always was. */
            const double bv = comp->props.diode.bv, ibv = comp->props.diode.ibv > 0 ? comp->props.diode.ibv : 1e-10;
            const double deepest = bv > 0 ? -(bv + nVt * log(10 / ibv)) : -100.0;
            if (prev_solution) {
                v1_raw = (n[0] > 0) ? vector_get(prev_solution, n[0]-1) : 0;
                v2_raw = (n[1] > 0) ? vector_get(prev_solution, n[1]-1) : 0;
                double Vd_raw = v1_raw - v2_raw;
                // Use wider clamp range for reverse bias to allow proper blocking
                // Forward: limit it to prevent overflow
                // Reverse: allow up to -100V for proper blocking behavior
                Vd = Is > 0 ? CLAMP(Vd_raw, deepest, most) : larger(Vd_raw, deepest);
            }

            double expTerm = Is > 0 ? exp(Vd / nVt) : 1.0;
            double Id = Is * (expTerm - 1);
            // Gd is conductance - add minimum conductance to prevent singularities
            double Gd = (Is / nVt) * expTerm;
            if (Gd < 1e-12) Gd = 1e-12;  // Minimum conductance for stability
            if (bv > 0) {
                double back = ibv * exp(-(Vd + bv) / nVt);
                Id -= back;
                Gd += back / nVt;
            }
            double Ieq = Id - Gd * Vd;
            noise_junction(n[0], n[1], Id, Vd, Gd, g_environment.temperature + 273.15, flicker(comp->props.diode.kf, comp->props.diode.af, Id));

            STAMP_CONDUCTANCE(n[0], n[1], Gd);
            if (n[0] > 0) vector_add(b, n[0]-1, -Ieq);
            if (n[1] > 0) vector_add(b, n[1]-1, Ieq);
            stamp_diffusion(comp, A, b, 0, n, comp->props.diode.tt, dt, 1, Vd, nVt, Is);
            if (comp->props.diode.vj > 0) {
                double cj = comp->props.diode.cjo, vj = comp->props.diode.vj;
                warm_junction(g_environment.temperature + 273.15, 298.15, comp->props.diode.grading, &cj, &vj);
                stamp_depletion(comp, A, b, 0, n, dt, 1, v1_raw - v2_raw, cj, vj, comp->props.diode.grading);
            } else
                stamp_junction_cap(comp, A, b, 0, n, comp->props.diode.cjo, dt);
            break;
        }

        case COMP_ZENER: {
            // Zener diode - bidirectional conduction
            double nn = comp->props.zener.n;
            /* going forward it is a silicon junction: its saturation current grows with the room's temperature */
            double Is = comp->props.zener.is * junction_warm(nn, 3, 1.11);
            // Calculate thermal voltage from global environment temperature
            double Vt = 8.617e-5 * (g_environment.temperature + 273.15);
            double Vz = component_zener_volts(comp);
            double nVt = nn * Vt;

            double Vd = 0.6;
            if (prev_solution) {
                double v1 = (n[0] > 0) ? vector_get(prev_solution, n[0]-1) : 0;
                double v2 = (n[1] > 0) ? vector_get(prev_solution, n[1]-1) : 0;
                Vd = v1 - v2;
            }

            if (comp->props.zener.series_breakdown && !comp->props.zener.ideal) {
                /* EE_Review defines BV at 1 mA junction current, with RZ in series
                   with the reverse branch. Solve for u = log(Irev / 1 mA).
                   The equation is monotone. Starting from its upper bound avoids
                   exponentiating the full terminal voltage during a surge. */
                double rz = larger(comp->props.zener.rz, 1e-12);
                double over = -Vd - Vz;
                double u = over / nVt;
                if (over > 0) u = smaller(u, larger(0, log(over / (1e-3 * rz))));
                for (int k = 0; k < 16; k++) {
                    double drop = rz * 1e-3 * exp(u);
                    double step = (u * nVt + drop - over) / (nVt + drop);
                    u -= step;
                    if (fabs(step) < 1e-12) break;
                }
                double rev = 1e-3 * exp(u);
                double vf_max = nVt * (40.0 + (Is > 0 ? larger(0.0, log(1e-14 / Is)) : 0.0));
                double vf = smaller(Vd, vf_max);
                double fwd = Is > 0 ? Is * exp(vf / nVt) : 0.0;
                double gd = fwd / nVt + rev / (nVt + rz * rev);
                double ieq = fwd - Is - rev - gd * vf;
                if (g_stamp_noise) {
                    /* RZ and the slope of the breakdown share what each of them makes. */
                    const double kelvin = g_environment.temperature + 273.15, slope = nVt / rev, both = slope + rz;
                    noise_junction(n[0], n[1], fwd - Is, vf, fwd / nVt + 1e-9, kelvin, 0);
                    if (rev > Is) noise_between(n[0], n[1], (2 * ELECTRON * rev * slope * slope + 4 * BOLTZMANN * kelvin * rz) / (both * both), 0, 1);
                }
                /* Approximate off-state leakage by 1 Gohm across each junction.
                   An anti-series pair now has a finite midpoint impedance even
                   at zero bias. A truly isolated pair still floats. */
                STAMP_CONDUCTANCE(n[0], n[1], gd + 1e-9);
                if (n[0] > 0) vector_add(b, n[0]-1, -ieq);
                if (n[1] > 0) vector_add(b, n[1]-1, ieq);
                break;
            }

            // Smooth model: forward Shockley diode plus an exponential reverse-breakdown
            // branch centred on -Vz. Both branches are continuous, so Newton-Raphson
            // converges instead of chattering between "off" and a 1 S short.
            //   I(Vd) = Is*(exp(Vd/nVt) - 1) - Iz0*(exp(-(Vd + Vz)/Vs) - exp(-Vz/Vs))
            // Iz0 is the test current, at which the voltage is Vz and moves by Rz = Vs/Iz0 for
            // each ampere (ideal mode: a very sharp knee). A knee softer than a tenth of Vz
            // would leak as no Zener does.
            bool sharp = comp->props.zener.ideal;
            double Iz0 = sharp || !(comp->props.zener.iz_test > 0) ? 1e-3 : comp->props.zener.iz_test;
            double Vs = sharp ? 0.002 : larger(0.005, smaller(comp->props.zener.rz * Iz0, 0.1 * Vz));

            double vf_max = nVt * (40.0 + (Is > 0 ? larger(0.0, log(1e-14 / Is)) : 0.0));
            Vd = CLAMP(Vd, -(Vz + 20.0 * Vs), vf_max);   // e^20*Iz0 ~ 0.5 A keeps Gd sane
            double expF = Is > 0 ? exp(Vd / nVt) : 1.0;
            double expB = exp(-(Vd + Vz) / Vs);
            double Id = Is * (expF - 1.0) - Iz0 * (expB - exp(-Vz / Vs));    // none at 0 V
            double Gd = (Is / nVt) * expF + (Iz0 / Vs) * expB + 1e-12;
            double Ieq = Id - Gd * Vd;
            noise_junction(n[0], n[1], Id, Vd, Gd, g_environment.temperature + 273.15, 0);
            STAMP_CONDUCTANCE(n[0], n[1], Gd);
            if (n[0] > 0) vector_add(b, n[0]-1, -Ieq);
            if (n[1] > 0) vector_add(b, n[1]-1, Ieq);
            break;
        }

        case COMP_SCHOTTKY:
        case COMP_LED: {
            // Similar to regular diode but with different parameters
            double Is, nVt, top;
            if (comp->type == COMP_SCHOTTKY) {
                /* a metal junction: its saturation current grows with the room's temperature */
                double nn = comp->props.schottky.n;
                nVt = nn * (8.617e-5 * (g_environment.temperature + 273.15));
                Is = comp->props.schottky.is * junction_warm(nn, 2, 0.69);
                top = nVt * (Is > 0 ? larger(40, log(10 / Is)) : 40);    /* a high forward voltage typed in still conducts */
            } else
                component_led_junction(comp->props.led.vf, comp->props.led.n, comp->props.led.color, &Is, &nVt, &top);

            double Vd_raw = 0.6;
            if (prev_solution) {
                double v1 = (n[0] > 0) ? vector_get(prev_solution, n[0]-1) : 0;
                double v2 = (n[1] > 0) ? vector_get(prev_solution, n[1]-1) : 0;
                Vd_raw = v1 - v2;
            }
            /* Linearize at the actual reverse bias. The slope left at
               -5 nVt carried on to the terminal voltage and leaked
               several times IS at 20 V. */
            double Vd = CLAMP(Vd_raw, -100.0, top);

            double expTerm = Is > 0 ? exp(Vd / nVt) : 1.0;
            double Id = Is * (expTerm - 1);
            double Gd = (Is / nVt) * expTerm + 1e-12;
            double Ieq = Id - Gd * Vd;

            if (comp->type == COMP_SCHOTTKY && !comp->props.schottky.ideal && comp->props.schottky.bv > 0) {
                double bv = comp->props.schottky.bv;
                double ibv = comp->props.schottky.ibv > 0 ? comp->props.schottky.ibv : 100e-6;
                double vslope = 2.0 * 8.617e-5 * (g_environment.temperature + 273.15);
                double vrev = -Vd_raw;
                if (!g_stamp_read_only && vrev > bv - 10.0 * vslope) {
                    double lim_rev = pn_limit(vrev - bv, -comp->mos_body_lin - bv, vslope, ibv) + bv;
                    if (lim_rev != vrev) { g_junction_limited = true; vrev = lim_rev; }
                }
                if (!g_stamp_read_only) comp->mos_body_lin = -vrev;
                double Gbr = 0, Ibr = junction_rev_br(vrev, bv, ibv, vslope, 10.0, &Gbr);
                if (Ibr > 0 || Gbr > 0) {
                    Gd += Gbr;
                    Ieq += -Ibr + Gbr * vrev;
                    Id -= Ibr;
                }
            }

            noise_junction(n[0], n[1], Id, Vd_raw, Gd, g_environment.temperature + 273.15, 0);
            STAMP_CONDUCTANCE(n[0], n[1], Gd);
            if (n[0] > 0) vector_add(b, n[0]-1, -Ieq);
            if (n[1] > 0) vector_add(b, n[1]-1, Ieq);
            /* A Schottky's junction capacitance is five times a signal diode's and it is the
               part that sits across a switching node, which is where it matters. An LED has no
               cjo of its own to read. */
            if (comp->type == COMP_SCHOTTKY)
                stamp_junction_cap(comp, A, b, 0, n, comp->props.schottky.cjo, dt);
            break;
        }

        // BJT transistor stamps (Gummel-Poon model)
        case COMP_NPN_BJT:
        case COMP_PNP_BJT: {
            BipolarHalf all = {comp->props.bjt.bf, 0, 0, 0, &comp->bjt_vbe_lin, &comp->bjt_vbc_lin};
            if (comp->props.bjt.rb > 0) {
                int base = num_nodes + comp->voltage_var_idx + 1;
                int collector = base + 1;
                all.base = base;
                all.collector = collector;
            }
            stamp_bipolar(comp, A, b, n, prev_solution, dt, all);
            break;
        }

        // MOSFET transistor stamps (Level 1 SPICE model)
        case COMP_MOS_BSIM3:
            stamp_bsim3(comp, A, b, n, prev_solution, dt);
            break;

        case COMP_NMOS:
        case COMP_PMOS: {
            double sign = (comp->type == COMP_PMOS) ? -1.0 : 1.0;
            /* Apply the temperature coefficient in channel coordinates,
               so both enhancement thresholds move toward zero as T rises. */
            double Vth = sign * comp->props.mosfet.vth;
            double Kp = comp->props.mosfet.kp;
            double lambda = comp->props.mosfet.lambda;
            double W = comp->props.mosfet.w;
            double L = comp->props.mosfet.l;
            bool ideal = comp->props.mosfet.ideal;

            // Temperature effects (non-ideal mode)
            // Reference temperature is 25°C (298.15K)
            double slower = 1;              // The mobility at the reference over the one now
            if (!ideal) {
                double T = larger(1, mos_temperature(comp) + 273.15);
                double T0 = comp->props.mosfet.tnom > 0 ? comp->props.mosfet.tnom : 298.15;  // Reference temp (25°C) in Kelvin
                double dT_C = T - T0;

                // Vth decreases ~2mV/°C (typical for silicon MOSFETs)
                Vth = Vth + (comp->props.mosfet.vth_tc - 0.002) * dT_C;

                // Mobility decreases with temperature: Kp(T) = Kp(T0) * (T0/T)^1.5
                slower = pow(T / T0, 1.5);
                Kp /= slower;
            }

            // External charge curves and the body path use the package
            // terminals. Only the channel sees the voltage behind Rd.
            int pin_d = n[1];
            double rd = 0, body = 0;
            if (comp->props.mosfet.rd > 0 || comp->props.mosfet.body_rs > 0) {
                int channel = num_nodes + comp->voltage_var_idx + 1;
                int contact = channel + 1;
                if (ideal || comp->props.mosfet.rd <= 0) matrix_add(A, channel-1, channel-1, 1);
                else {
                    rd = comp->props.mosfet.rd * exp(comp->props.mosfet.rd_tc *
                                                     (mos_temperature(comp) - 25));
                    n[1] = channel;
                    noise_conductance(pin_d, channel, 1/rd, mos_temperature(comp) + 273.15);
                    STAMP_CONDUCTANCE(pin_d, channel, 1/rd);
                }
                if (ideal || comp->props.mosfet.body_rs <= 0)
                    matrix_add(A, contact-1, contact-1, 1);
                else body = mos_body_stamp(comp, A, b, prev_solution, n[2], pin_d, contact, sign, dt);
            }
            // Effective transconductance: K = Kp * W / L
            double K = Kp * (W / L);

            double Vgs = 0, Vds = 0, Vds_terminal = 0;
            if (prev_solution) {
                double vG = (n[0] > 0) ? vector_get(prev_solution, n[0]-1) : 0;
                double vD = (n[1] > 0) ? vector_get(prev_solution, n[1]-1) : 0;
                double vS = (n[2] > 0) ? vector_get(prev_solution, n[2]-1) : 0;

                Vgs = sign * (vG - vS);
                Vds = sign * (vD - vS);
                /* Limit only V_DS (see mos_limit). V_GS is almost always held by a source, and
                   limiting it stalls the solve instead: the device stays in cutoff while the
                   node voltages sit still, and the convergence test - which watches the node
                   voltages - calls that converged.
                   Keep iterating until the limited voltage reaches the
                   terminal voltage, including on a stiff voltage drive. */
                Vds_terminal = sign * ((pin_d > 0 ? vector_get(prev_solution, pin_d-1) : 0) - vS);
                double raw = Vds;
                Vds = mos_limit(Vds, comp->mos_vds_lin);
                if (!g_stamp_read_only) {
                    if (Vds != raw) g_junction_limited = true;
                    comp->mos_vds_lin = Vds;
                }
            }

            /* Three terminals, with the body tied to the drawn source. */
            double Vth_adj = Vth;

            /* No least conductance from drain to source. Every net has one to ground, and a bus on which all
               transistors are off has to be seen to float. */
            double Gds = 0;
            double Gm = 0;
            double Id = 0;
            double Ieq = 0;

            /* In reverse mode the channel starts at the drawn drain. Evaluate
               at Vgd and Vsd, then transform back to the drawn terminals. */
            const bool reverse = Vds < 0;
            const double gate = Vgs, drain = Vds;
            if (reverse) { Vgs -= Vds; Vds = -Vds; }
            double pull = ideal ? 0 : comp->props.mosfet.feedback;
            double Vov = Vgs - Vth_adj + pull * Vds;  // Overdrive voltage
            if (reverse && !ideal && comp->props.mosfet.depletes) {
                /* The body is on the drawn source, so it is Vds above the end where the channel starts. */
                double gamma = comp->props.mosfet.gamma, phi = comp->props.mosfet.phi, slope;
                Vov -= gamma * (body_root(phi, -Vds, comp->props.mosfet.body_factor > 0, &slope) - sqrt(phi));
                pull += gamma * slope;
            }
            double open = 1;             // How fast the channel follows the gate, below 1 where it fades out
            if (!ideal && comp->props.mosfet.soft > 0) {
                double fade = comp->props.mosfet.soft, x = Vov / fade;
                open = 1 / (1 + exp(-larger(x, -200)));
                Vov = x > 40 ? Vov : fade * log1p(exp(larger(x, -200)));
            }
            double wide = !ideal && comp->props.mosfet.mtriode > 0 ? comp->props.mosfet.mtriode : 1;
            double tired = ideal || Vov <= 0 ? 0 : comp->props.mosfet.theta / (1 + comp->props.mosfet.theta * Vov);
            K *= 1 - tired * Vov;           /* 1 / (1 + theta Vov) */

            double vsat = ideal ? 0 : comp->props.mosfet.v_sat * slower;    /* VMAX L / mobility */
            double fall = ideal ? 1 : 1 + comp->props.mosfet.body_factor;
            bool level3 = vsat > 0 || fall > 1;
            double noisy = 0;           // The channel as a conductance that makes thermal noise

            if (Vov <= 0) {
                // Cutoff region
                Gds = 0;
                Gm = 0;
                Id = 0;
            } else if (level3) {
                /* SPICE LEVEL 3: the channel charge falls faster than the voltage along it, and carriers near
                   their top speed add 1 + V_DS/vc. x is V_DS up to where the current stops rising. */
                double theta = comp->props.mosfet.theta, slow = 1 + theta * Vov;
                double vc = vsat * slow, dvc = vsat * theta, edge = Vov / fall, dedge = 1 / fall;
                if (vsat > 0) {
                    double root = hypot(edge, vc);
                    dedge += dvc - (edge * dedge + vc * dvc) / root;
                    edge = 2 * edge * vc / (edge + vc + root);      /* edge + vc - root without losing digits */
                }
                bool triode = Vds < edge;
                double x = triode ? Vds : edge, charge = (Vov - .5 * fall * x) * x;
                double speed = vsat > 0 ? vc / (vc + x) : 1;
                double dspeed_x = vsat > 0 ? -speed / (vc + x) : 0, dspeed_v = vsat > 0 ? dvc * x / ((vc + x) * (vc + x)) : 0;
                double along = K * ((Vov - fall * x) * speed + charge * dspeed_x), more = 1 + lambda * Vds;
                noisy = channel_siemens(K, Vov, larger(0, Vov - fall * x)) * more;
                Id = K * charge * speed * more;
                Gm = (K * (x * speed + charge * dspeed_v) + (triode ? 0 : along * dedge)) * more * open;
                Gds = (triode ? along * more : 0) + K * charge * speed * lambda;
            } else if (wide * Vds < Vov) {
                // Triode (linear) region
                // Id = K * (Vov * Vds - Vds²/2) * (1 + lambda * Vds)
                double lambda_term = ideal ? 1.0 : (1.0 + lambda * Vds);
                double across = wide * Vds;
                Id = K * (Vov * across - 0.5 * across * across) * lambda_term;
                noisy = channel_siemens(K, Vov, Vov - across) * lambda_term * (1 + (wide - 1) * (Vov - across) / Vov);

                // Derivatives for Newton-Raphson linearization
                Gm = K * across * lambda_term * open;  // dId/dVgs
                Gds = K * (Vov - across) * lambda_term * wide;  // dId/dVds
                if (!ideal) {
                    Gds += K * (Vov * across - 0.5 * across * across) * lambda;
                }
            } else {
                // Saturation region
                // Id = (K/2) * Vov² * (1 + lambda * Vds)
                double lambda_term = ideal ? 1.0 : (1.0 + lambda * Vds);
                Id = 0.5 * K * Vov * Vov * lambda_term;
                noisy = channel_siemens(K, Vov, 0) * lambda_term;

                // Derivatives
                Gm = K * Vov * lambda_term * open;  // dId/dVgs
                Gds = ideal ? 0 : (0.5 * K * Vov * Vov * lambda);  // dId/dVds (channel length modulation)
            }

            Gm -= Id * tired * open;
            Gds += pull * Gm;

            Gds = MAX(Gds, 0);
            Gm = MAX(Gm, 0);
            if (g_stamp_noise) {
                /* On the gate it is KF / (Cox W L f^AF), whatever the current. */
                const double gate = 3.9 * 8.8541878128e-12 / comp->props.mosfet.tox * comp->props.mosfet.w * comp->props.mosfet.l;
                noise_between(n[1], n[2], 4 * BOLTZMANN * (mos_temperature(comp) + 273.15) * noisy,
                              comp->props.mosfet.kf > 0 && gate > 0 ? comp->props.mosfet.kf * Gm * Gm / gate : 0,
                              comp->props.mosfet.af > 0 ? comp->props.mosfet.af : 1);
            }

            // Cache the operating point for the properties panel (Vov <= 0 cutoff, Vds < Vov triode)
            double limit = vsat * (1 + comp->props.mosfet.theta * larger(0, Vov));
            double pinched = !level3 ? Vov : vsat > 0 ? Vov / fall + limit - hypot(Vov / fall, limit) : Vov / fall;
            comp->props.mosfet.op_region = Vov <= 0 || open < .5 ? 0 : (wide * Vds < pinched ? 1 : 2);
            comp->props.mosfet.op_vov = Vov;
            if (reverse) {
                Id = -Id;
                Gds += Gm;
                Gm = -Gm;
                Vgs = gate;
                Vds = drain;
            }
            /* Report the voltage of each drawn terminal relative to S,
               and positive current into D, even for P-channel devices. */
            comp->props.mosfet.op_vgs = sign * Vgs;
            comp->props.mosfet.op_vds = sign * Vds_terminal;
            comp->props.mosfet.op_id = sign * (Id - body);
            comp->props.mosfet.op_gm = Gm / (1 + rd * Gds);

            // Equivalent current source: Ieq = Id - Gm*Vgs - Gds*Vds
            Ieq = Id - Gm * Vgs - Gds * Vds;

            // Apply sign for PMOS: the drain current flows S->D instead of D->S, which
            // flips the Newton equivalent current source. The Gm/Gds matrix entries are
            // derivatives w.r.t. node voltages and are identical for both polarities
            // (Vgs/Vds were already taken with PMOS sign above).
            Ieq *= sign;

            // Stamp D-S conductance
            STAMP_CONDUCTANCE(n[1], n[2], Gds);

            // Stamp equivalent current source
            if (n[1] > 0) vector_add(b, n[1]-1, -Ieq);
            if (n[2] > 0) vector_add(b, n[2]-1, Ieq);

            // Transconductance (drain current controlled by Vgs)
            if (n[1] > 0 && n[0] > 0) matrix_add(A, n[1]-1, n[0]-1, Gm);
            if (n[1] > 0 && n[2] > 0) matrix_add(A, n[1]-1, n[2]-1, -Gm);
            if (n[2] > 0 && n[0] > 0) matrix_add(A, n[2]-1, n[0]-1, -Gm);
            if (n[2] > 0 && n[2] > 0) matrix_add(A, n[2]-1, n[2]-1, Gm);

            n[1] = pin_d;
            // Keep DC modulation, diode paths and explicitly placed capacitors
            // when comparing against a model without intrinsic gate charge.
            if (!ideal && g_stamp_prev_step && dt > 0) {
                int ds[] = {n[1], n[2]};
                /* The drain junction is reverse biased at positive
                   normalized Vds, opposite the sign of gate bias. */
                if (comp->props.mosfet.vds > 0 && comp->props.mosfet.cds0 > comp->props.mosfet.cds)
                    stamp_terminal_charge(comp, A, b, 2, ds, dt, -sign, -Vds_terminal, comp->props.mosfet.cds,
                                          comp->props.mosfet.cds0, comp->props.mosfet.vds);
                else
                    stamp_junction_cap(comp, A, b, 2, ds, comp->props.mosfet.cds, dt);
            }
            if (!ideal && !comp->props.mosfet.external_gate_caps && dt > 0) {
                if (comp->props.mosfet.fixed_gate_caps) {
                    int gs[] = {n[0], n[2]}, gd[] = {n[0], n[1]};
                    stamp_junction_cap(comp, A, b, 0, gs, comp->props.mosfet.cgs, dt);
                    if (comp->props.mosfet.cgd_a > 0 && comp->props.mosfet.cgd0 > comp->props.mosfet.cgd) {
                        if (!g_stamp_prev_step) break;
                        double cap, v = gate - Vds_terminal, before = sign * volts_across(g_stamp_prev_step, gd), skip;
                        double cmin = comp->props.mosfet.cgd, c0 = comp->props.mosfet.cgd0, a = comp->props.mosfet.cgd_a;
                        double q = gate_drain_charge(v, cmin, c0, a, &cap);
                        stamp_charge(comp, A, b, 1, gd, dt, sign, v, cap, q, gate_drain_charge(before, cmin, c0, a, &skip));
                    } else if (comp->props.mosfet.vgd > 0 && comp->props.mosfet.cgd0 > comp->props.mosfet.cgd)
                        stamp_terminal_charge(comp, A, b, 1, gd, dt, sign, gate - Vds_terminal, comp->props.mosfet.cgd,
                                              comp->props.mosfet.cgd0, comp->props.mosfet.vgd);
                    else
                        stamp_junction_cap(comp, A, b, 1, gd, comp->props.mosfet.cgd, dt);
                    break;
                }
                double cgso = comp->props.mosfet.cgso;
                double cgdo = comp->props.mosfet.cgdo;
                double tox = comp->props.mosfet.tox;

                // Oxide capacitance per unit area (epsilon_ox ≈ 3.9 * epsilon_0)
                const double epsilon_ox = 3.9 * 8.854e-12;  // F/m
                double Cox = epsilon_ox / tox;  // F/m²

                if (comp->props.mosfet.depletes) {
                    const int pins[] = {n[0], n[1], n[2], n[2]};
                    GateOxide g = {.third = comp->props.mosfet.body_factor > 0, .sign = sign, .vto = Vth_adj,
                                   .gamma = comp->props.mosfet.gamma,
                                   .phi = comp->props.mosfet.phi, .feedback = comp->props.mosfet.feedback,
                                   .oxide = Cox * W * L, .over = {cgso * W, cgdo * W, 0}};
                    stamp_gate_oxide(comp, A, b, pins, &g, prev_solution, dt);
                    break;
                }

                /* The same rule as the diode's junction capacitance, against accepted steps only,
                   and for the same reason.

                   This was a trapezoidal companion carrying its own state on the component -
                   vgs_prev, i_cgs - and updating it inside the stamp. A stamp runs once per Newton
                   iteration, not once per accepted step, so "the previous timestep" became "the
                   previous iterate": as Newton converged, vgs_prev approached Vgs_curr and the
                   recurrence I_eq = 2 G V(k-1) - I_eq(k-1) alternated instead of settling. A
                   MOSFET holding a DC gate bias drew a large steady current into its gate - 24 mA
                   on a 2 pF gate biased at 3 V, where the displacement current is 12.6 uA. No
                   conservation check could see it, because a terminal current is read back out of
                   the same stamp that produced it, and --flow-test skips gate nodes outright.
                   --dvdt-test is the check that can: it compares against C dv/dt worked out
                   outside the solver.

                   Now only an accepted step advances the state, see add_charge. */
                if (g_stamp_prev_step) {
                    double pG = (n[0] > 0) ? vector_get(g_stamp_prev_step, n[0]-1) : 0;
                    double pD = (n[1] > 0) ? vector_get(g_stamp_prev_step, n[1]-1) : 0;
                    double pS = (n[2] > 0) ? vector_get(g_stamp_prev_step, n[2]-1) : 0;

                    /* The body is tied to the drawn source, even when the channel conducts in reverse. */
                    double gs, gd, gb;
                    mos_gate_average(sign * (pG - pS), sign * (pD - pS), gate, Vds_terminal,
                                     Vth_adj, comp->props.mosfet.phi, &gs, &gd, &gb);
                    double Cgs = cgso * W + Cox * W * L * (gs + gb);
                    double Cgd = cgdo * W + Cox * W * L * gd;
                    int gate_source[] = {n[0], n[2]}, gate_drain[] = {n[0], n[1]};
                    stamp_junction_cap(comp, A, b, 0, gate_source, Cgs, dt);
                    stamp_junction_cap(comp, A, b, 1, gate_drain, Cgd, dt);
                }
            }
            break;
        }

        case COMP_OPAMP: case COMP_OPAMP_REAL: {
            // VCVS model with rail saturation: Vout = clamp(A * (V+ - V-), vmin, vmax)
            // For COMP_OPAMP: n[0]="-", n[1]="+", n[2]="OUT"
            int volt_idx = num_nodes + comp->voltage_var_idx;
            if (!opamp_stamp_dynamic(comp, A, b, prev_solution, n[1], n[0], n[2], volt_idx, dt))
                opamp_stamp_output(comp, A, b, prev_solution, n[1], n[0], n[2], volt_idx,
                                   comp->props.opamp.gain,
                                   comp->props.opamp.vmax, comp->props.opamp.vmin);
            break;
        }

        case COMP_OPAMP_FLIPPED: {
            // Same model as COMP_OPAMP; only the symbol's input order differs.
            // For COMP_OPAMP_FLIPPED: n[0]="+", n[1]="-", n[2]="OUT"
            int volt_idx = num_nodes + comp->voltage_var_idx;
            if (!opamp_stamp_dynamic(comp, A, b, prev_solution, n[0], n[1], n[2], volt_idx, dt))
                opamp_stamp_output(comp, A, b, prev_solution, n[0], n[1], n[2], volt_idx,
                                   comp->props.opamp.gain,
                                   comp->props.opamp.vmax, comp->props.opamp.vmin);
            break;
        }

        case COMP_SQUARE_WAVE: {
            double amp = comp->props.square_wave.amplitude;
            double freq = comp->props.square_wave.frequency;
            double phase = comp->props.square_wave.phase * M_PI / 180.0;
            double offset = comp->props.square_wave.offset;
            double duty = comp->props.square_wave.duty;

            // Apply amplitude and frequency sweeps if enabled
            amp = sweep_get_value(&comp->props.square_wave.amplitude_sweep, amp, time);
            freq = sweep_get_value(&comp->props.square_wave.frequency_sweep, freq, time);

            // Calculate normalized position in period (0 to 1); integrate phase during frequency sweep
            double period = 1.0 / freq;
            double t_norm;
            if (comp->props.square_wave.frequency_sweep.enabled) {
                double turn = g_stamp_prev_step && !g_stamp_read_only ? component_sweep_turn(comp, time, dt) : 0;
                t_norm = fmod((comp->sweep_phase + turn + phase) / (2.0 * M_PI), 1.0);
            } else {
                t_norm = fmod(time + phase / (2 * M_PI * freq), period) / period;
            }
            if (t_norm < 0) t_norm += 1.0;

            /* Square wave with the edges it says it has: rise_time and fall_time were carried
               and never used, so the edge was a step and its di/dt was whatever the time step
               made it. At 1 ns against a millisecond period this is invisible; on the templates
               that live in nanoseconds it is the whole answer. */
            double hi = amp + offset, lo = -amp + offset;
            double t_in = t_norm * period;
            double sq_tr = comp->props.square_wave.rise_time;
            double sq_tf = comp->props.square_wave.fall_time;
            if (sq_tr < 0) sq_tr = 0;
            if (sq_tf < 0) sq_tf = 0;
            double high_time = duty * period, low_time = period - high_time;
            if (sq_tr > high_time * 0.5) sq_tr = high_time * 0.5;
            if (sq_tf > low_time * 0.5) sq_tf = low_time * 0.5;

            double V;
            if (sq_tr > 0 && t_in < sq_tr)            V = lo + (hi - lo) * (t_in / sq_tr);
            else if (t_in < high_time)                V = hi;
            else if (sq_tf > 0 && t_in < high_time + sq_tf)
                                                      V = hi - (hi - lo) * ((t_in - high_time) / sq_tf);
            else                                      V = lo;
            int volt_idx = num_nodes + comp->voltage_var_idx;

            if (n[0] > 0) {
                matrix_add(A, volt_idx, n[0]-1, 1);
                matrix_add(A, n[0]-1, volt_idx, 1);
            }
            if (n[1] > 0) {
                matrix_add(A, volt_idx, n[1]-1, -1);
                matrix_add(A, n[1]-1, volt_idx, -1);
            }
            vector_add(b, volt_idx, V);
            break;
        }

        case COMP_TRIANGLE_WAVE: {
            double amp = comp->props.triangle_wave.amplitude;
            double freq = comp->props.triangle_wave.frequency;
            double phase = comp->props.triangle_wave.phase * M_PI / 180.0;
            double offset = comp->props.triangle_wave.offset;

            // Apply amplitude and frequency sweeps if enabled
            amp = sweep_get_value(&comp->props.triangle_wave.amplitude_sweep, amp, time);
            freq = sweep_get_value(&comp->props.triangle_wave.frequency_sweep, freq, time);

            // Calculate normalized position in period (0 to 1); integrate phase during frequency sweep
            double period = 1.0 / freq;
            double t_norm;
            if (comp->props.triangle_wave.frequency_sweep.enabled) {
                double turn = g_stamp_prev_step && !g_stamp_read_only ? component_sweep_turn(comp, time, dt) : 0;
                t_norm = fmod((comp->sweep_phase + turn + phase) / (2.0 * M_PI), 1.0);
            } else {
                t_norm = fmod(time + phase / (2 * M_PI * freq), period) / period;
            }
            if (t_norm < 0) t_norm += 1.0;

            // Triangle wave: rises for first half, falls for second half
            double V;
            if (t_norm < 0.5) {
                V = amp * (4.0 * t_norm - 1.0) + offset;
            } else {
                V = amp * (3.0 - 4.0 * t_norm) + offset;
            }
            int volt_idx = num_nodes + comp->voltage_var_idx;

            if (n[0] > 0) {
                matrix_add(A, volt_idx, n[0]-1, 1);
                matrix_add(A, n[0]-1, volt_idx, 1);
            }
            if (n[1] > 0) {
                matrix_add(A, volt_idx, n[1]-1, -1);
                matrix_add(A, n[1]-1, volt_idx, -1);
            }
            vector_add(b, volt_idx, V);
            break;
        }

        case COMP_SAWTOOTH_WAVE: {
            double amp = comp->props.sawtooth_wave.amplitude;
            double freq = comp->props.sawtooth_wave.frequency;
            double phase = comp->props.sawtooth_wave.phase * M_PI / 180.0;
            double offset = comp->props.sawtooth_wave.offset;

            // Apply amplitude and frequency sweeps if enabled
            amp = sweep_get_value(&comp->props.sawtooth_wave.amplitude_sweep, amp, time);
            freq = sweep_get_value(&comp->props.sawtooth_wave.frequency_sweep, freq, time);

            // Calculate normalized position in period (0 to 1); integrate phase during frequency sweep
            double period = 1.0 / freq;
            double t_norm;
            if (comp->props.sawtooth_wave.frequency_sweep.enabled) {
                double turn = g_stamp_prev_step && !g_stamp_read_only ? component_sweep_turn(comp, time, dt) : 0;
                t_norm = fmod((comp->sweep_phase + turn + phase) / (2.0 * M_PI), 1.0);
            } else {
                t_norm = fmod(time + phase / (2 * M_PI * freq), period) / period;
            }
            if (t_norm < 0) t_norm += 1.0;

            // Sawtooth wave: linear ramp from -amp to +amp
            double V = amp * (2.0 * t_norm - 1.0) + offset;
            int volt_idx = num_nodes + comp->voltage_var_idx;

            if (n[0] > 0) {
                matrix_add(A, volt_idx, n[0]-1, 1);
                matrix_add(A, n[0]-1, volt_idx, 1);
            }
            if (n[1] > 0) {
                matrix_add(A, volt_idx, n[1]-1, -1);
                matrix_add(A, n[1]-1, volt_idx, -1);
            }
            vector_add(b, volt_idx, V);
            break;
        }

        case COMP_NOISE_SOURCE: {
            double amp = comp->props.noise_source.amplitude;
            // Apply amplitude sweep if enabled
            amp = sweep_get_value(&comp->props.noise_source.amplitude_sweep, amp, time);
            double V = amp * component_noise(comp, time);
            int volt_idx = num_nodes + comp->voltage_var_idx;

            if (n[0] > 0) {
                matrix_add(A, volt_idx, n[0]-1, 1);
                matrix_add(A, n[0]-1, volt_idx, 1);
            }
            if (n[1] > 0) {
                matrix_add(A, volt_idx, n[1]-1, -1);
                matrix_add(A, n[1]-1, volt_idx, -1);
            }
            vector_add(b, volt_idx, V);
            break;
        }

        case COMP_SPST_SWITCH: {
            // SPST switch: simple variable resistance between terminals
            // When closed: low resistance (r_on)
            // When open: high resistance (r_off)
            double R = comp->props.switch_spst.closed ?
                       comp->props.switch_spst.r_on :
                       comp->props.switch_spst.r_off;
            double G = 1.0 / R;
            STAMP_CONDUCTANCE(n[0], n[1], G);
            break;
        }

        case COMP_SPDT_SWITCH: {
            // SPDT switch: Common terminal connects to either A or B
            // Terminal 0 = Common, Terminal 1 = A, Terminal 2 = B
            double r_on = comp->props.switch_spdt.r_on;
            double r_off = comp->props.switch_spdt.r_off;
            int pos = comp->props.switch_spdt.position;

            // Common to A
            double R_ca = (pos == 0) ? r_on : r_off;
            double G_ca = 1.0 / R_ca;
            STAMP_CONDUCTANCE(n[0], n[1], G_ca);

            // Common to B
            double R_cb = (pos == 1) ? r_on : r_off;
            double G_cb = 1.0 / R_cb;
            STAMP_CONDUCTANCE(n[0], n[2], G_cb);
            break;
        }

        case COMP_PUSH_BUTTON: {
            // Push button: momentary switch, normally open
            double R = comp->props.push_button.pressed ?
                       comp->props.push_button.r_on :
                       comp->props.push_button.r_off;
            double G = 1.0 / R;
            STAMP_CONDUCTANCE(n[0], n[1], G);
            break;
        }

        case COMP_TRANSFORMER: {
            if (!comp->props.transformer.ideal) {
                stamp_transformer(comp, A, b, n, num_nodes + comp->voltage_var_idx, dt, prev_solution);
                break;
            }
            // Ideal transformer with one auxiliary variable i_s (current entering S1 and
            // leaving S2 through the secondary winding):
            //   V_s1 - V_s2 = N (V_p1 - V_p2)          (aux row)
            //   I_p1 = -N i_s, I_p2 = +N i_s           (power balance: V_p I_p + V_s I_s = 0)
            // Terminals: P1 (n[0]), P2 (n[1]), S1 (n[2]), S2 (n[3]); N = N_sec / N_pri.
            double N = comp->props.transformer.turns_ratio;
            int k = num_nodes + comp->voltage_var_idx;
            const double G_mag = IDEAL_TRANSFORMER_LEAK;
            // aux row: V_s1 - V_s2 - N V_p1 + N V_p2 = 0
            if (n[2] > 0) matrix_add(A, k, n[2]-1, 1.0);
            if (n[3] > 0) matrix_add(A, k, n[3]-1, -1.0);
            if (n[0] > 0) matrix_add(A, k, n[0]-1, -N);
            if (n[1] > 0) matrix_add(A, k, n[1]-1, N);
            matrix_add(A, k, k, -1e-9);
            // secondary KCL: i_s leaves S1 into the device, returns at S2
            if (n[2] > 0) matrix_add(A, n[2]-1, k, 1.0);
            if (n[3] > 0) matrix_add(A, n[3]-1, k, -1.0);
            // primary KCL: reflected current -N i_s leaves P1, +N i_s leaves P2
            if (n[0] > 0) matrix_add(A, n[0]-1, k, -N);
            if (n[1] > 0) matrix_add(A, n[1]-1, k, N);
            STAMP_CONDUCTANCE(n[0], n[1], G_mag);
            break;
        }

        case COMP_TRANSFORMER_CT: {
            // Center-tapped transformer
            // Terminals: P1 (n[0]), P2 (n[1]), S1 (n[2]), CT (n[3]), S2 (n[4])
            //
            // For turns ratio N (e.g., 0.1 means 10:1 step-down):
            // V(S1-CT) = N/2 * V(P1-P2)  (upper half secondary)
            // V(CT-S2) = N/2 * V(P1-P2)  (lower half secondary)
            // V(S1-S2) = N * V(P1-P2)    (full secondary)
            if (!comp->props.transformer.ideal) {
                stamp_transformer(comp, A, b, n, num_nodes + comp->voltage_var_idx, dt, prev_solution);
                break;
            }
            double N_half = comp->props.transformer.turns_ratio / 2.0;
            STAMP_CONDUCTANCE(n[0], n[1], IDEAL_TRANSFORMER_LEAK);

            /* Two auxiliary currents, one per half-secondary, stamped the way COMP_TRANSFORMER
               stamps its one:

                   V_s1 - V_ct - N_half (V_p1 - V_p2) = 0      (aux row k)
                   V_ct - V_s2 - N_half (V_p1 - V_p2) = 0      (aux row k+1)
                   I_p1 = -N_half (i1 + i2),  I_p2 = +N_half (i1 + i2)

               The last line is the whole point: a transformer that does not reflect its load is a
               free source. 1e-9 ohm keeps the rows off a zero pivot. */
            int k = num_nodes + comp->voltage_var_idx;
            const double R_w = 1e-9;

            /* upper half: S1 (n[2]) to CT (n[3]) */
            if (n[2] > 0) matrix_add(A, k, n[2]-1, 1.0);
            if (n[3] > 0) matrix_add(A, k, n[3]-1, -1.0);
            if (n[0] > 0) matrix_add(A, k, n[0]-1, -N_half);
            if (n[1] > 0) matrix_add(A, k, n[1]-1, N_half);
            matrix_add(A, k, k, -R_w);
            if (n[2] > 0) matrix_add(A, n[2]-1, k, 1.0);
            if (n[3] > 0) matrix_add(A, n[3]-1, k, -1.0);

            /* lower half: CT (n[3]) to S2 (n[4]) */
            if (n[3] > 0) matrix_add(A, k+1, n[3]-1, 1.0);
            if (n[4] > 0) matrix_add(A, k+1, n[4]-1, -1.0);
            if (n[0] > 0) matrix_add(A, k+1, n[0]-1, -N_half);
            if (n[1] > 0) matrix_add(A, k+1, n[1]-1, N_half);
            matrix_add(A, k+1, k+1, -R_w);
            if (n[3] > 0) matrix_add(A, n[3]-1, k+1, 1.0);
            if (n[4] > 0) matrix_add(A, n[4]-1, k+1, -1.0);

            /* and both halves reflected into the primary */
            if (n[0] > 0) { matrix_add(A, n[0]-1, k, -N_half); matrix_add(A, n[0]-1, k+1, -N_half); }
            if (n[1] > 0) { matrix_add(A, n[1]-1, k,  N_half); matrix_add(A, n[1]-1, k+1,  N_half); }
            break;
        }

        // === ADDITIONAL PASSIVE COMPONENTS ===

        case COMP_POTENTIOMETER: {
            // Potentiometer: 3-terminal variable resistor
            // Terminal 0 and 1 are the ends, terminal 2 is the wiper
            double R_total = comp->props.potentiometer.resistance;
            double pos = comp->props.potentiometer.wiper_pos;
            pos = CLAMP(pos, 0.001, 0.999);  // Avoid zero resistance

            double R_low = R_total * pos;           // Resistance from terminal 0 to wiper
            double R_high = R_total * (1.0 - pos);  // Resistance from wiper to terminal 1

            double G_low = 1.0 / R_low;
            double G_high = 1.0 / R_high;

            STAMP_CONDUCTANCE(n[0], n[2], G_low);   // Terminal 0 to wiper
            STAMP_CONDUCTANCE(n[2], n[1], G_high);  // Wiper to terminal 1
            break;
        }

        case COMP_PHOTORESISTOR: {
            // Photoresistor: resistance varies with light level
            // Use global environment light level for all LDRs
            double R_dark = comp->props.photoresistor.r_dark;
            double R_light = comp->props.photoresistor.r_light;
            double light = g_environment.light_level;  // Use global light level
            double gamma = comp->props.photoresistor.gamma;

            // Logarithmic response to light
            double R = R_dark * pow(R_light / R_dark, pow(light, gamma));
            double G = 1.0 / R;
            STAMP_CONDUCTANCE(n[0], n[1], G);
            break;
        }

        case COMP_THERMISTOR: {
            // Thermistor: resistance varies with temperature
            // Use global environment temperature for all thermistors
            double R_25 = comp->props.thermistor.r_25;
            double beta = comp->props.thermistor.beta;
            double T = g_environment.temperature + 273.15;  // Use global temperature, convert to Kelvin
            double T_25 = 298.15;  // 25°C in Kelvin

            double R;
            if (comp->props.thermistor.type == 0) {
                // NTC: resistance decreases with temperature
                R = R_25 * exp(beta * (1.0/T - 1.0/T_25));
            } else {
                // PTC: resistance increases with temperature (simplified)
                R = R_25 * exp(-beta * (1.0/T - 1.0/T_25));
            }
            double G = 1.0 / R;
            STAMP_CONDUCTANCE(n[0], n[1], G);
            break;
        }

        case COMP_MEMRISTOR: {
            // Simplified memristor: acts like resistor
            double G = 1.0 / comp->props.resistor.resistance;
            STAMP_CONDUCTANCE(n[0], n[1], G);
            break;
        }

        case COMP_FUSE: {
            // Heating is integrated once from the accepted solution.
            bool open = g_stamp_read_only && g_stamp_prev_step ? comp->fuse_open_solve : comp->props.fuse.blown;
            double G = open ? 1e-9 : 1.0 / comp->props.fuse.resistance;
            STAMP_CONDUCTANCE(n[0], n[1], G);
            break;
        }

        case COMP_CRYSTAL: {
            /* Motional arm Ls-Rs-Cs in series, with Cp across the whole thing.

               The arm is always integrated with the TRAPEZOIDAL rule (theta = 0.5), even in a
               step where the holder capacitance is damped. Any damping costs a little amplitude,
               which is exactly what a resonator with a Q in the hundreds cannot afford. Damping
               a crystal numerically is how it fails to start.

                 i_n (1/a + Rs + b) = v_n + v_prev + i_prev (1/a - Rs - b) - 2 vc_prev
                 a = dt/(2 Ls),  b = dt/(2 Cs),  vc = the motional capacitor's own voltage

               so the auxiliary row carries -(1/a + Rs + b) on the current and the history on
               the right. vc is advanced after the step in simulation.c. */
            double Ls = comp->props.crystal.ls, Cs = comp->props.crystal.cs;
            double Rs = comp->props.crystal.ideal ? 0.0 : comp->props.crystal.rs;
            double Cp = comp->props.crystal.cp;
            if (Ls <= 0 || Cs <= 0) break;
            int idx = num_nodes + comp->voltage_var_idx;
            Vector *mem = g_stamp_prev_step;        /* there is none at rest, however long the step is said to be */
            bool trans = (mem != NULL) && dt > 0 && idx < (int)mem->size;

            if (n[0] > 0) { matrix_add(A, idx, n[0]-1, 1.0);  matrix_add(A, n[0]-1, idx, 1.0); }
            if (n[1] > 0) { matrix_add(A, idx, n[1]-1, -1.0); matrix_add(A, n[1]-1, idx, -1.0); }

            if (trans) {
                double ka = dt / (2.0 * Ls), kb = dt / (2.0 * Cs);
                double i_prev = vector_get(mem, idx);
                double v0p = (n[0] > 0) ? vector_get(mem, n[0]-1) : 0;
                double v1p = (n[1] > 0) ? vector_get(mem, n[1]-1) : 0;
                matrix_add(A, idx, idx, -(1.0 / ka + Rs + kb));
                vector_add(b, idx, -(v0p - v1p) - (1.0 / ka - Rs - kb) * i_prev
                                   + 2.0 * (g_stamp_read_only ? comp->cap_vc_solve : comp->cap_vc));
            } else {
                /* operating point: the arm is an open circuit (its capacitor blocks DC), so a
                   large resistance keeps the row solvable without passing current */
                matrix_add(A, idx, idx, -1e12);
            }

            /* the holder capacitance sits across the part and is an ordinary capacitor */
            if (Cp > 0 && trans) {
                double TH = storage_theta(comp), Geq = Cp / (TH * dt);
                double v0p = (n[0] > 0) ? vector_get(mem, n[0]-1) : 0;
                double v1p = (n[1] > 0) ? vector_get(mem, n[1]-1) : 0;
                double Ieq = Geq * (v0p - v1p)
                           + (1 - TH) / TH * (g_stamp_read_only ? comp->trap_i_solve : comp->trap_i_prev);
                STAMP_CONDUCTANCE(n[0], n[1], Geq);
                if (n[0] > 0) vector_add(b, n[0]-1, Ieq);
                if (n[1] > 0) vector_add(b, n[1]-1, -Ieq);
            }
            break;
        }

        case COMP_SOURCE_3PH: {
            // Three voltage sources A, B, C referenced to N, each with its own current variable
            // (voltage_var_idx + k) and a small series R (+ optional L, backward Euler) per phase.
            double w = 2.0 * M_PI * comp->props.source_3ph.frequency;
            double Rs = larger(comp->props.source_3ph.r_series, 1e-6);
            double Ls = larger(comp->props.source_3ph.l_series, 0.0);
            Vector *mem = g_stamp_prev_step ? g_stamp_prev_step : prev_solution;
            for (int k = 0; k < 3; k++) {
                int idx = num_nodes + comp->voltage_var_idx + k;
                double ph = (comp->props.source_3ph.phase - 120.0 * k) * M_PI / 180.0;   // A, B = -120, C = -240 (= +120)
                double V = comp->props.source_3ph.v_peak * sin(w * time + ph);
                double Lterm = (mem && dt > 0) ? Ls / dt : 0.0;
                double iprev = (mem && dt > 0 && idx < (int)mem->size) ? vector_get(mem, idx) : 0.0;
                if (n[k] > 0) { matrix_add(A, idx, n[k]-1, 1.0);  matrix_add(A, n[k]-1, idx, 1.0); }
                if (n[3] > 0) { matrix_add(A, idx, n[3]-1, -1.0); matrix_add(A, n[3]-1, idx, -1.0); }
                matrix_add(A, idx, idx, -(Rs + Lterm));
                vector_add(b, idx, V - Lterm * iprev);
            }
            break;
        }

        case COMP_DELAY_LINE: {
            /* Bergeron's method. Each end of a lossless line looks like Z0 in series with a
               source carrying whatever the OTHER end launched one delay ago:

                   E1(t) = v2(t - T) + Z0 i2(t - T)
                   E2(t) = v1(t - T) + Z0 i1(t - T)

               In Norton form that is a conductance 1/Z0 to ground and a current source E/Z0
               into the node - two stamps, no auxiliary row, and exact for any time step up to the
               delay (a longer one has both ends in it: delay_line_ends). The
               delay lives in the history buffer, so a 5 ns cable does not need the solver to
               take 5 ns steps; it only needs enough steps to resolve the edge you are sending
               down it.

               Both ports are referred to ground: this is a coax with its shield on the ground
               plane, which is what a bench cable and a board trace over a plane both are. */
            double z0 = comp->props.delay_line.z0;
            if (z0 <= 0) break;
            double g = 1.0 / z0;

            /* At the operating point the waves have gone back and forth for ever. */
            if (dt > 1e8 && !comp->props.delay_line.cold && comp->props.delay_line.bias == 0) {
                double own, through;
                delay_line_settled(comp, &own, &through);
                for (int k = 0; k < 2; k++) {
                    if (n[k] <= 0) continue;
                    matrix_add(A, n[k]-1, n[k]-1, own);
                    if (n[1-k] > 0) matrix_add(A, n[k]-1, n[1-k]-1, -through);
                }
                break;
            }

            /* The wave arriving now was launched one delay ago at the far end. */
            LineEnds ends = {false, g, 0, {0, 0}, {0, 0}};
            if (dt > 1e8) {
                ends.source[0] = ends.source[1] = comp->props.delay_line.bias * g;
            } else {
                Vector *mem = g_stamp_prev_step ? g_stamp_prev_step : prev_solution;
                double begun[2] = {0, 0};
                for (int k = 0; k < 2 && mem; k++) if (n[k] > 0) begun[k] = vector_get(mem, n[k]-1);
                ends = delay_line_ends(comp, time, dt, begun);
            }
            for (int k = 0; k < 2; k++) {
                if (n[k] <= 0) continue;
                matrix_add(A, n[k]-1, n[k]-1, ends.own);
                if (ends.within && n[1-k] > 0) matrix_add(A, n[k]-1, n[1-k]-1, -ends.through);
                vector_add(b, n[k]-1, ends.source[k]);
            }
            break;
        }

        case COMP_TLINE: {
            // Series R-L through the auxiliary current i, shunt C/2 at each end, both with the same
            // theta method as the capacitor.
            //   aux row: V - (R + L/(th dt)) i = -((1-th)/th) V_prev + (((1-th)/th) R - L/(th dt)) i_prev
            //   caps:    i_c = Geq v - Ieq, Geq = C/(th dt), Ieq = Geq v_prev + ((1-th)/th) i_c_prev
            double R, L, Cend;
            tline_params(comp, &R, &L, &Cend);
            const double TH = storage_theta(comp), K = (1.0 - TH) / TH;
            int k = num_nodes + comp->voltage_var_idx;
            Vector *mem = g_stamp_prev_step ? g_stamp_prev_step : prev_solution;
            bool transient = (mem != NULL) && dt > 0;
            double Lterm = transient ? L / (TH * dt) : 0.0;
            double i_prev = (transient && k < (int)mem->size) ? vector_get(mem, k) : 0.0;
            double v1p = (transient && n[0] > 0) ? vector_get(mem, n[0]-1) : 0.0;
            double v2p = (transient && n[1] > 0) ? vector_get(mem, n[1]-1) : 0.0;
            if (n[0] > 0) { matrix_add(A, k, n[0]-1, 1.0);  matrix_add(A, n[0]-1, k, 1.0); }
            if (n[1] > 0) { matrix_add(A, k, n[1]-1, -1.0); matrix_add(A, n[1]-1, k, -1.0); }
            matrix_add(A, k, k, -(R + Lterm + 1e-9));
            if (transient) vector_add(b, k, -K * (v1p - v2p) + (K * R - Lterm) * i_prev);
            if (transient && Cend > 0) {
                double Geq = Cend / (TH * dt);
                double vp[2] = { v1p, v2p };
                for (int e = 0; e < 2; e++) {
                    if (n[e] <= 0) continue;
                    double Ieq = Geq * vp[e] + K * comp->tline_ic_prev[e];
                    matrix_add(A, n[e]-1, n[e]-1, Geq);
                    vector_add(b, n[e]-1, Ieq);
                }
            }
            break;
        }

        case COMP_SPARK_GAP: {
            // Open (1 pS) until breakdown, then r_on. It switches between steps, as the parts of switches() do,
            // so Newton always sees a fixed conductance.
            double G = (g_stamp_read_only ? comp->switched_solve : comp->switched) ? 1.0 / larger(comp->props.spark_gap.r_on, 1e-3) : 1e-12;
            STAMP_CONDUCTANCE(n[0], n[1], G);
            break;
        }

        // === ADDITIONAL SOURCES ===

        case COMP_AC_CURRENT: {
            double amp = comp->props.ac_current.amplitude;
            double freq = comp->props.ac_current.frequency;
            double phase = comp->props.ac_current.phase * M_PI / 180.0;
            double offset = comp->props.ac_current.offset;

            double I = amp * sin(2 * M_PI * freq * time + phase) + offset;
            /* As the DC source: a real one has a resistance of its own across it. */
            if (!comp->props.ac_current.ideal && comp->props.ac_current.r_parallel > 0)
                STAMP_CONDUCTANCE(n[0], n[1], conductance_of(comp->props.ac_current.r_parallel));
            if (n[0] > 0) vector_add(b, n[0]-1, -I);
            if (n[1] > 0) vector_add(b, n[1]-1, I);
            break;
        }

        case COMP_CLOCK: {
            double freq = comp->props.clock.frequency;
            double duty = comp->props.clock.duty;
            double v_low = comp->props.clock.v_low;
            double v_high = comp->props.clock.v_high;

            double period = 1.0 / freq;
            double t_norm = fmod(time, period) / period;
            double V = (t_norm < duty) ? v_high : v_low;
            int volt_idx = num_nodes + comp->voltage_var_idx;

            if (n[0] > 0) {
                matrix_add(A, volt_idx, n[0]-1, 1);
                matrix_add(A, n[0]-1, volt_idx, 1);
            }
            if (n[1] > 0) {
                matrix_add(A, volt_idx, n[1]-1, -1);
                matrix_add(A, n[1]-1, volt_idx, -1);
            }
            vector_add(b, volt_idx, V);
            break;
        }

        case COMP_VADC_SOURCE:
        case COMP_AM_SOURCE:
        case COMP_FM_SOURCE: {
            // Variable/modulated sources - treat as DC/AC for basic simulation
            double V = comp->props.dc_voltage.voltage;
            int volt_idx = num_nodes + comp->voltage_var_idx;

            if (n[0] > 0) {
                matrix_add(A, volt_idx, n[0]-1, 1);
                matrix_add(A, n[0]-1, volt_idx, 1);
            }
            if (n[1] > 0) {
                matrix_add(A, volt_idx, n[1]-1, -1);
                matrix_add(A, n[1]-1, volt_idx, -1);
            }
            vector_add(b, volt_idx, V);
            break;
        }

        case COMP_BATTERY: {
            // Battery with discharge model
            // Model: V_out = V_nominal * f(SoC) - I * R_internal
            // where f(SoC) is a voltage curve based on state of charge

            double V_nom = comp->props.battery.nominal_voltage;
            double held, R_int = component_battery_companion(comp, dt, &held);
            double SoC = comp->props.battery.charge_state;
            double V_cutoff = comp->props.battery.v_cutoff;
            bool discharged = comp->props.battery.discharged;
            bool ideal = comp->props.battery.ideal;

            /* The chemistry's own curve, times the number of cells in series.

               This was V_nom * (0.85 + 0.15 * SoC) for every battery in the library - the same
               straight line whatever it was made of, which is precisely the thing that
               distinguishes one chemistry from another. A LiFePO4 holds 3.2 V a cell across four
               fifths of its range and then drops; an alkaline slopes from the moment it is
               connected; lead-acid sits between. A circuit designed against a flat pack and run
               on a sloping one is the whole lesson, and the old model could not show it. */
            int chem = comp->props.battery.chemistry;
            int S = comp->props.battery.cells_series > 0 ? comp->props.battery.cells_series : 1;
            double V_oc;  // Open-circuit voltage
            if (discharged) {
                V_oc = V_cutoff * 0.8;  // Dead battery
            } else {
                /* The chemistry supplies the SHAPE; the pack's stated voltage sets the scale.
                   Without the scale factor, typing 12 V into the Voltage row did nothing at all -
                   the curve came from the chemistry alone and a "12 V" battery sat at 1.6.
                   With it, a pack keeps whatever nominal it is set to and still rises above it
                   when full and sags through the chemistry's own curve as it empties, which is
                   what a real cell does: a fresh alkaline AA is 1.6 V, not 1.5. */
                V_oc = component_battery_open_circuit(comp);
                (void)chem; (void)S; (void)V_nom;
                if (V_oc < V_cutoff) {
                    comp->props.battery.discharged = true;
                    V_oc = V_cutoff * 0.8;
                }
            }

            int volt_idx = num_nodes + comp->voltage_var_idx;

            if (ideal) {
                // Ideal voltage source (no internal resistance)
                if (n[0] > 0) {
                    matrix_add(A, volt_idx, n[0]-1, 1);
                    matrix_add(A, n[0]-1, volt_idx, 1);
                }
                if (n[1] > 0) {
                    matrix_add(A, volt_idx, n[1]-1, -1);
                    matrix_add(A, n[1]-1, volt_idx, -1);
                }
                vector_add(b, volt_idx, V_oc);
            } else {
                // Non-ideal: voltage source with series resistance
                // Stamp as voltage source in series with resistor
                // V = V_oc - I * R_int
                // Using voltage source equation: V(n+) - V(n-) - I*R = V_oc
                // Rearranged: V(n+) - V(n-) + I*R_int = V_oc
                if (n[0] > 0) {
                    matrix_add(A, volt_idx, n[0]-1, 1);
                    matrix_add(A, n[0]-1, volt_idx, 1);
                }
                if (n[1] > 0) {
                    matrix_add(A, volt_idx, n[1]-1, -1);
                    matrix_add(A, n[1]-1, volt_idx, -1);
                }
                /* NEGATIVE R_int, as COMP_DC_VOLTAGE stamps -r_series a thousand lines above.
                   The algebra in the comment is right and the convention it assumes is not: this
                   solver's auxiliary current runs the other way, so +R_int made the internal
                   resistance push instead of drop. A 12 V battery with 1 ohm internal across a
                   3 ohm load read 18 V - half again its own open-circuit voltage - and a 1.5 V AA
                   read 3.0. --flow-test could not see it, because a device wired backwards is
                   still consistent with itself when its terminal current is recovered by
                   re-stamping it alone; --sign-test measures it against the divider instead. */
                matrix_add(A, volt_idx, volt_idx, -R_int);
                vector_add(b, volt_idx, V_oc - held);
            }

            /* The coulomb count used to live here, and a stamp is the wrong place for an
               integrator. It ran once per Newton iteration, once more whenever the current-flow
               display read a terminal current back, and - fatally - once during the DC operating
               point, where dt is the pseudo-step 1e9 that makes capacitors look like opens. A
               default AA across 100 ohm therefore lost 0.015 A x 1e9 s of charge before the first
               transient step: every Run began with a flat battery reading 0.72 V instead of 1.5 V.
               It is advanced once per accepted step in simulation.c now, with the rest of the
               companions. The displayed draw also comes from that accepted solution. */
            break;
        }

        case COMP_PULSE_CURRENT: {
            /* SPICE PW is the flat interval AFTER the rising edge. Keep the DC
               operating point at I1 even for zero delay and an ideal edge. */
            double low = comp->props.pulse_source.v_low;
            double high = comp->props.pulse_source.v_high;
            double delay = comp->props.pulse_source.delay;
            double period = comp->props.pulse_source.period;
            double tr = comp->props.pulse_source.rise_time;
            double tf = comp->props.pulse_source.fall_time;
            double fall = tr + comp->props.pulse_source.pulse_width;
            double current = low;
            if (time > delay && period > 0) {
                double t = fmod(time - delay, period);
                if (t < tr) current = low + (high - low) * (t / tr);
                else if (t < fall) current = high;
                else if (tf > 0 && t < fall + tf)
                    current = high + (low - high) * ((t - fall) / tf);
            }
            if (n[0] > 0) vector_add(b, n[0]-1, -current);
            if (n[1] > 0) vector_add(b, n[1]-1, current);
            break;
        }

        case COMP_PULSE_SOURCE: {
            double v_low = comp->props.pulse_source.v_low;
            double v_high = comp->props.pulse_source.v_high;
            double delay = comp->props.pulse_source.delay;
            double pw = comp->props.pulse_source.pulse_width;
            double period = comp->props.pulse_source.period;

            /* A real driver's edge takes time, and this one carries the numbers for it -
               rise_time and fall_time, 1 ns by default - but stepped instantly anyway. An
               instantaneous edge has no defined di/dt, so every circuit that answers to an edge
               rate answered to the time step instead: the ground-bounce template's spike doubled
               each time the step was halved and never settled. With the edge given its own
               duration the answer is the circuit's, not the solver's. */
            double tr = comp->props.pulse_source.rise_time;
            double tf = comp->props.pulse_source.fall_time;
            if (tr < 0) tr = 0;
            if (tf < 0) tf = 0;
            bool spice = comp->props.pulse_source.spice_timing;
            if (spice) {
                /* SPICE specifies the plateau, so the fall starts at TR + PW.
                   Preserve both edges even for a short or zero plateau. */
                pw += tr;
            } else {
                /* The editor and built-in presets specify time to the falling
                   edge. Keep their duty cycle and limit edges to half a phase. */
                if (tr > pw * 0.5) tr = pw * 0.5;
                if (period - pw > 0 && tf > (period - pw) * 0.5) tf = (period - pw) * 0.5;
            }

            double V = v_low;
            if (period > 0 && (spice ? time > delay : time >= delay)) {
                double t_in_period = fmod(time - delay, period);
                if (tr > 0 && t_in_period < tr)
                    V = v_low + (v_high - v_low) * (t_in_period / tr);
                else if (t_in_period < pw)
                    V = v_high;
                else if (tf > 0 && t_in_period < pw + tf)
                    V = v_high - (v_high - v_low) * ((t_in_period - pw) / tf);
            }
            int volt_idx = num_nodes + comp->voltage_var_idx;

            if (n[0] > 0) {
                matrix_add(A, volt_idx, n[0]-1, 1);
                matrix_add(A, n[0]-1, volt_idx, 1);
            }
            if (n[1] > 0) {
                matrix_add(A, volt_idx, n[1]-1, -1);
                matrix_add(A, n[1]-1, volt_idx, -1);
            }
            vector_add(b, volt_idx, V);
            break;
        }

        case COMP_PWM_SOURCE: {
            double amp = comp->props.pwm_source.amplitude;
            double freq = comp->props.pwm_source.frequency;
            double duty = comp->props.pwm_source.duty;
            double offset = comp->props.pwm_source.offset;

            double period = 1.0 / freq;
            double t_norm = fmod(time, period) / period;
            double V = (t_norm < duty) ? (amp + offset) : offset;
            int volt_idx = num_nodes + comp->voltage_var_idx;

            if (n[0] > 0) {
                matrix_add(A, volt_idx, n[0]-1, 1);
                matrix_add(A, n[0]-1, volt_idx, 1);
            }
            if (n[1] > 0) {
                matrix_add(A, volt_idx, n[1]-1, -1);
                matrix_add(A, n[1]-1, volt_idx, -1);
            }
            vector_add(b, volt_idx, V);
            break;
        }

        case COMP_PWL_SOURCE: {
            // Piecewise linear source - interpolate between time-value pairs
            int num_pts = comp->props.pwl_source.num_points;
            double V = 0.0;

            if (num_pts > 0) {
                double cycle, t = component_pwl_time(comp, time, &cycle);
                /* Where a later round starts it is past whatever jumps there, as it is past a jump anywhere
                   else: it has the level the round goes on with, not the one before the first round. */
                bool again = cycle > 0 && time > t;

                // Find the segment and interpolate
                if (t < comp->props.pwl_source.times[0] || (t == comp->props.pwl_source.times[0] && !again)) {
                    V = comp->props.pwl_source.values[0];
                } else if (t >= comp->props.pwl_source.times[num_pts - 1]) {
                    V = comp->props.pwl_source.values[num_pts - 1];
                } else {
                    // Binary search for segment
                    for (int i = 0; i < num_pts - 1; i++) {
                        double t1 = comp->props.pwl_source.times[i];
                        double t2 = comp->props.pwl_source.times[i + 1];
                        if (t >= t1 && t < t2) {
                            double v1 = comp->props.pwl_source.values[i];
                            double v2 = comp->props.pwl_source.values[i + 1];
                            // Linear interpolation
                            double alpha = (t - t1) / (t2 - t1);
                            V = v1 + alpha * (v2 - v1);
                            break;
                        }
                    }
                }
            }

            int volt_idx = num_nodes + comp->voltage_var_idx;
            if (n[0] > 0) {
                matrix_add(A, volt_idx, n[0]-1, 1);
                matrix_add(A, n[0]-1, volt_idx, 1);
            }
            if (n[1] > 0) {
                matrix_add(A, volt_idx, n[1]-1, -1);
                matrix_add(A, n[1]-1, volt_idx, -1);
            }
            vector_add(b, volt_idx, V);
            break;
        }

        case COMP_EXPR_CURRENT: {
            double slope[FORMULA_INPUTS], rest;
            int inputs = formula_tangent(comp, prev_solution, time, &rest, slope);
            for (int t = 0; t < 2; t++) {
                double way = t ? -1 : 1;
                if (n[t] <= 0) continue;
                vector_add(b, n[t]-1, -way * rest);
                for (int k = 0; k < inputs; k++)
                    for (int side = 0; side < 2; side++)
                        if (comp->formula_row[k][side] > 0)
                            matrix_add(A, n[t]-1, comp->formula_row[k][side] - 1, (side ? -way : way) * slope[k]);
            }
            break;
        }

        case COMP_EXPR_SOURCE: {
            double slope[FORMULA_INPUTS], rest;
            int inputs = formula_tangent(comp, prev_solution, time, &rest, slope);
            int volt_idx = num_nodes + comp->voltage_var_idx;
            if (n[0] > 0) {
                matrix_add(A, volt_idx, n[0]-1, 1);
                matrix_add(A, n[0]-1, volt_idx, 1);
            }
            if (n[1] > 0) {
                matrix_add(A, volt_idx, n[1]-1, -1);
                matrix_add(A, n[1]-1, volt_idx, -1);
            }
            for (int k = 0; k < inputs; k++)
                for (int side = 0; side < 2; side++)
                    if (comp->formula_row[k][side] > 0)
                        matrix_add(A, volt_idx, comp->formula_row[k][side] - 1, side ? slope[k] : -slope[k]);
            if (!comp->props.expr_source.ideal && comp->props.expr_source.r_series > 0)
                matrix_add(A, volt_idx, volt_idx, -comp->props.expr_source.r_series);
            vector_add(b, volt_idx, rest);
            break;
        }

        // === ADDITIONAL DIODES ===

        case COMP_TUNNEL_DIODE: {
            TunnelFit fit;
            if (!tunnel_fit(comp, &fit)) {
                STAMP_CONDUCTANCE(n[0], n[1], 1e-12);
                break;
            }
            const double vv = comp->props.diode.tunnel[TUNNEL_VV];
            double raw = prev_solution ? volts_across(prev_solution, n) : 0, v = raw, moved = 0;
            if (!g_stamp_read_only) {
                if (!prev_solution) comp->mos_body_lin = 0;
                /* Coming up from the peak, the next place the current can grow is past the valley. */
                if (raw > vv) v = pn_limit(raw, larger(comp->mos_body_lin, vv), fit.slope, fit.junction * exp(-vv / fit.slope));
                if (v != raw) g_junction_limited = true;
                moved = fabs(v - comp->mos_body_lin);
                comp->mos_body_lin = v;
            }
            DiodePoint at = tunnel_point(comp, &fit, v);
            /* Where the current falls with voltage, Newton's tangent leads away from the answer or round in a circle.
               The line through zero has the same current here and leads on, and settles only where the circuit around
               the part holds it there. Close to the answer the tangent takes over. */
            if (at.g < 0 && moved > .1 * comp->props.diode.tunnel[TUNNEL_VP]) {
                at.g = at.i / v;
                g_junction_limited = true;
            }
            double rest = at.i - at.g * v;
            noise_junction(n[0], n[1], at.i, v, at.g, g_environment.temperature + 273.15, 0);
            STAMP_CONDUCTANCE(n[0], n[1], at.g);
            if (n[0] > 0) vector_add(b, n[0]-1, -rest);
            if (n[1] > 0) vector_add(b, n[1]-1, rest);
            stamp_depletion(comp, A, b, 0, n, dt, 1, raw, comp->props.diode.cjo, comp->props.diode.vj,
                            comp->props.diode.grading);
            break;
        }

        case COMP_VARACTOR: {
            // Simplified diode model
            double nn = comp->props.diode.n;
            double Is = comp->props.diode.is * junction_warm(nn, 3, 1.11);
            double nVt = nn * 8.617333262e-5 * (g_environment.temperature + 273.15);
            double cj = comp->props.diode.cjo, vj = comp->props.diode.vj;
            warm_junction(g_environment.temperature + 273.15, 298.15, comp->props.diode.grading, &cj, &vj);

            double vf_max = nVt * (40.0 + (Is > 0 ? larger(0.0, log(1e-14 / Is)) : 0.0));
            double Vd = 0.6, bias = 0;
            if (prev_solution) {
                double v1 = (n[0] > 0) ? vector_get(prev_solution, n[0]-1) : 0;
                double v2 = (n[1] > 0) ? vector_get(prev_solution, n[1]-1) : 0;
                bias = v1 - v2;
                Vd = CLAMP(bias, -100.0, vf_max);
            }

            double expTerm = Is > 0 ? exp(Vd / nVt) : 1.0;
            double Id = Is * (expTerm - 1);
            double Gd = (Is / nVt) * expTerm + 1e-12;
            double Ieq = Id - Gd * Vd;

            noise_junction(n[0], n[1], Id, Vd, Gd, g_environment.temperature + 273.15, 0);
            STAMP_CONDUCTANCE(n[0], n[1], Gd);
            if (n[0] > 0) vector_add(b, n[0]-1, -Ieq);
            if (n[1] > 0) vector_add(b, n[1]-1, Ieq);
            double cap = stamp_depletion(comp, A, b, 0, n, dt, 1, bias, cj, vj, comp->props.diode.grading);
            if (!g_stamp_read_only) comp->varactor_cap = cap;
            break;
        }

        // === ADDITIONAL TRANSISTORS ===

        case COMP_NPN_DARLINGTON:
        case COMP_PNP_DARLINGTON: {
            int middle = num_nodes + comp->voltage_var_idx + 1;
            stamp_darlington(comp, A, b, n, middle, prev_solution, dt);
            break;
        }

        case COMP_NJFET:
        case COMP_PJFET: {
            // JFET model (simplified Shichman-Hodges)
            double Idss = comp->props.jfet.idss;
            double Vp = comp->props.jfet.vp;
            double lambda = comp->props.jfet.lambda;

            double sign = (comp->type == COMP_PJFET) ? -1.0 : 1.0;
            double Vp_abs = fabs(Vp);
            /* Every region below divides by Vp squared. A pinch-off of zero is not a device -
               there is no channel to modulate - and the properties panel took it, which put a
               NaN through the whole solve and out into the wire currents. A part with no channel
               conducts nothing; that is finite, and it is what the cutoff branch would say. */
            /* A part that is off at rest has no Idss. Its current is gain times the square of the drive. */
            const bool rests_off = comp->props.jfet.gain > 0;
            if (rests_off) { Idss = comp->props.jfet.gain; Vp_abs = 1; }
            if (!(Vp_abs > 1e-9)) {
                STAMP_CONDUCTANCE(n[1], n[2], 1e-12);
                break;
            }
            const bool native = !comp->props.jfet.bare;
            double T = larger(1.0, g_environment.temperature + 273.15);
            double turn_on = rests_off ? comp->props.jfet.turn_on : -Vp_abs;
            if (native) {
                /* The channel conducts 0.7 % less for each degree at 25 C, and the gate junction's barrier falls by
                   2.2 mV, which widens the pinch-off voltage by as much. The two cancel 0.63 V from pinch-off
                   (InterFET AN-107, Biasing JFETs to Achieve Zero Drift). */
                double dT = T - 298.15;
                double mob = pow(298.15 / T, 0.007 * 298.15);
                if (!rests_off) {
                    double vp_t = larger(0.05, Vp_abs + 0.0022 * dT);
                    Idss = Idss * mob * (vp_t / Vp_abs) * (vp_t / Vp_abs);
                    Vp_abs = vp_t;
                    turn_on = -Vp_abs;
                } else {
                    Idss *= mob;
                    turn_on -= 0.0022 * dT;
                }
            }

            double Vgs = 0, Vds = 0;
            if (prev_solution) {
                double vG = (n[0] > 0) ? vector_get(prev_solution, n[0]-1) : 0;
                double vD = (n[1] > 0) ? vector_get(prev_solution, n[1]-1) : 0;
                double vS = (n[2] > 0) ? vector_get(prev_solution, n[2]-1) : 0;

                if (comp->type == COMP_PJFET) {
                    Vgs = vS - vG;
                    Vds = vS - vD;
                } else {
                    Vgs = vG - vS;
                    Vds = vD - vS;
                }
            }

            double Gds = 1e-12;
            double Gm = 0;
            double Id = 0;
            double noisy = 0;           // The channel as a conductance that makes thermal noise

            /* Drain and source are the same thing. With the voltage across the channel the other way
               round, the gate works against the end drawn as the drain. */
            const double gate = Vgs, drain = Vds;
            const bool reverse = Vds < 0;
            if (reverse) { Vgs -= Vds; Vds = -Vds; }

            if (Vgs <= turn_on) {
                // Cutoff
                Gds = 1e-12;
                Id = 0;
            } else if (Vds < Vgs - turn_on) {
                // Triode/Linear region
                double Vov = Vgs - turn_on;
                double base = Idss * (2 * Vov * Vds / (Vp_abs * Vp_abs) - Vds * Vds / (Vp_abs * Vp_abs));
                noisy = channel_siemens(2 * Idss / (Vp_abs * Vp_abs), Vov, Vov - Vds) * (1 + lambda * Vds);
                Id = base * (1 + lambda * Vds);
                Gm = 2 * Idss * Vds / (Vp_abs * Vp_abs) * (1 + lambda * Vds);
                Gds = 2 * Idss * (Vov - Vds) / (Vp_abs * Vp_abs) * (1 + lambda * Vds) + lambda * base;
            } else {
                // Saturation region
                double Vov = Vgs - turn_on;
                Id = Idss * (Vov * Vov) / (Vp_abs * Vp_abs) * (1 + lambda * Vds);
                noisy = channel_siemens(2 * Idss / (Vp_abs * Vp_abs), Vov, 0) * (1 + lambda * Vds);
                Gm = 2 * Idss * Vov / (Vp_abs * Vp_abs) * (1 + lambda * Vds);
                Gds = lambda * Idss * (Vov * Vov) / (Vp_abs * Vp_abs);
            }

            Gds = MAX(Gds, 1e-12);
            noise_between(n[1], n[2], 4 * BOLTZMANN * T * larger(noisy, 1e-12), flicker(comp->props.jfet.kf, comp->props.jfet.af, Id), 1);
            if (reverse) { Id = -Id; Gds += Gm; Gm = -Gm; Vgs = gate; Vds = drain; }
            /* The slopes are those of node voltages, the same for both kinds. Only the current turns round. */
            double Ieq = sign * (Id - Gm * Vgs - Gds * Vds);

            STAMP_CONDUCTANCE(n[1], n[2], Gds);
            if (n[1] > 0) vector_add(b, n[1]-1, -Ieq);
            if (n[2] > 0) vector_add(b, n[2]-1, Ieq);

            if (n[1] > 0 && n[0] > 0) matrix_add(A, n[1]-1, n[0]-1, Gm);
            if (n[1] > 0 && n[2] > 0) matrix_add(A, n[1]-1, n[2]-1, -Gm);
            if (n[2] > 0 && n[0] > 0) matrix_add(A, n[2]-1, n[0]-1, -Gm);
            if (n[2] > 0 && n[2] > 0) matrix_add(A, n[2]-1, n[2]-1, Gm);

            if (native) {
                /* Native JFET gate-source and gate-drain PN diodes plus depletion capacitances
                   (Cgs = 3 pF, Cgd = 2 pF, VJ = 1 V, M = 0.5). SPICE .model cards set bare = true
                   and stamp their own diodes and capacitances externally. */
                double Is = 1e-14 * junction_warm(1.0, 3.0, 1.11);
                double Vt = 8.617333262e-5 * T;
                const int jpins[2][2] = { { n[0], n[2] }, { n[0], n[1] } };
                const double vj_bias[2] = { gate, gate - drain };
                const double c0[2] = { 3e-12, 2e-12 };
                for (int k = 0; k < 2; k++) {
                    double gj = 0;
                    double ij = junction_current(Is, Vt, vj_bias[k], &gj);
                    double jeq = sign * (ij - gj * vj_bias[k]);
                    noise_junction(jpins[k][0], jpins[k][1], ij, vj_bias[k], gj + 1e-12, T, 0);
                    STAMP_CONDUCTANCE(jpins[k][0], jpins[k][1], gj + 1e-12);
                    if (jpins[k][0] > 0) vector_add(b, jpins[k][0]-1, -jeq);
                    if (jpins[k][1] > 0) vector_add(b, jpins[k][1]-1, jeq);
                    double cj = c0[k], vj_t = 1.0;
                    warm_junction(T, 298.15, 0.5, &cj, &vj_t);
                    stamp_depletion(comp, A, b, k, jpins[k], dt, sign, vj_bias[k], cj, vj_t, 0.5);
                }
            }
            break;
        }

        // === THYRISTORS ===

        case COMP_SCR:
        case COMP_TRIAC:
        case COMP_DIAC:
            stamp_thyristor(comp, A, b, n, prev_solution, dt);
            break;

        case COMP_UJT: {
            int emitter = num_nodes + comp->voltage_var_idx + 1;
            stamp_unijunction(comp, A, b, n, emitter, prev_solution, dt);
            break;
        }

        // === AMPLIFIERS ===

        case COMP_OTA:
            stamp_ota(comp, A, b, n, num_nodes + comp->voltage_var_idx + 1, prev_solution, dt);
            break;

        case COMP_CCII_PLUS:
        case COMP_CCII_MINUS: {
            // Current conveyor: simplified model
            double gain = comp->props.controlled_source.gain;
            double G = 1.0 / 100.0;  // 100 ohm
            STAMP_CONDUCTANCE(n[0], n[1], G);
            break;
        }

        // === CONTROLLED SOURCES ===

        case COMP_VCVS: {
            // Voltage-controlled voltage source with exact MNA branch current row
            double gain = comp->props.controlled_source.gain;
            double r_out = comp->props.controlled_source.ideal ? 0.0 : 1.0;
            int k = num_nodes + comp->voltage_var_idx;

            // Control input (n[0], n[1]) is high-impedance
            STAMP_CONDUCTANCE(n[0], n[1], 1e-12);

            // Output (n[2], n[3]): V(n[2]) - V(n[3]) - gain * (V(n[0]) - V(n[1])) - r_out * I_k = 0
            if (n[2] > 0) { matrix_add(A, n[2]-1, k, 1.0); matrix_add(A, k, n[2]-1, 1.0); }
            if (n[3] > 0) { matrix_add(A, n[3]-1, k, -1.0); matrix_add(A, k, n[3]-1, -1.0); }
            if (n[0] > 0) matrix_add(A, k, n[0]-1, -gain);
            if (n[1] > 0) matrix_add(A, k, n[1]-1, gain);
            if (r_out > 0) matrix_add(A, k, k, -r_out);
            break;
        }

        case COMP_VCCS: {
            // Voltage-controlled current source
            double gm = comp->props.controlled_source.gain;  // Transconductance (A/V)

            // Control input is high-impedance
            double G_in = 1e-12;
            STAMP_CONDUCTANCE(n[0], n[1], G_in);

            // Output current proportional to control voltage
            if (n[2] > 0 && n[0] > 0) matrix_add(A, n[2]-1, n[0]-1, gm);
            if (n[2] > 0 && n[1] > 0) matrix_add(A, n[2]-1, n[1]-1, -gm);
            if (n[3] > 0 && n[0] > 0) matrix_add(A, n[3]-1, n[0]-1, -gm);
            if (n[3] > 0 && n[1] > 0) matrix_add(A, n[3]-1, n[1]-1, gm);
            break;
        }

        case COMP_CCVS: {
            // Current-controlled voltage source with exact MNA branch current row
            double rm = comp->props.controlled_source.gain;  // Transresistance (V/A)
            double r_sense = comp->props.controlled_source.r_in > 0 ? comp->props.controlled_source.r_in : 1e-3;
            double G_sense = 1.0 / r_sense;
            double r_out = comp->props.controlled_source.ideal ? 0.0 : 1.0;
            int k = num_nodes + comp->voltage_var_idx;

            // Current sensing through low resistance
            STAMP_CONDUCTANCE(n[0], n[1], G_sense);

            // Output (n[2], n[3]): V(n[2]) - V(n[3]) - rm * G_sense * (V(n[0]) - V(n[1])) - r_out * I_k = 0
            if (n[2] > 0) { matrix_add(A, n[2]-1, k, 1.0); matrix_add(A, k, n[2]-1, 1.0); }
            if (n[3] > 0) { matrix_add(A, n[3]-1, k, -1.0); matrix_add(A, k, n[3]-1, -1.0); }
            if (n[0] > 0) matrix_add(A, k, n[0]-1, -rm * G_sense);
            if (n[1] > 0) matrix_add(A, k, n[1]-1, rm * G_sense);
            if (r_out > 0) matrix_add(A, k, k, -r_out);
            break;
        }

        case COMP_CCCS: {
            // Current-controlled current source
            double gain = comp->props.controlled_source.gain;  // Current gain (A/A)
            double r_sense = comp->props.controlled_source.r_in;

            // Current sensing
            double G_sense = 1.0 / r_sense;
            STAMP_CONDUCTANCE(n[0], n[1], G_sense);

            // Output current proportional to sensed current
            if (n[2] > 0 && n[0] > 0) matrix_add(A, n[2]-1, n[0]-1, gain * G_sense);
            if (n[2] > 0 && n[1] > 0) matrix_add(A, n[2]-1, n[1]-1, -gain * G_sense);
            if (n[3] > 0 && n[0] > 0) matrix_add(A, n[3]-1, n[0]-1, -gain * G_sense);
            if (n[3] > 0 && n[1] > 0) matrix_add(A, n[3]-1, n[1]-1, gain * G_sense);
            break;
        }

        // === SWITCHES ===

        case COMP_DPDT_SWITCH: {
            // DPDT: two SPDT switches ganged together
            double r_on = comp->props.switch_spdt.r_on;
            double r_off = comp->props.switch_spdt.r_off;
            int pos = comp->props.switch_spdt.position;

            double R_ca = (pos == 0) ? r_on : r_off;
            double R_cb = (pos == 1) ? r_on : r_off;

            STAMP_CONDUCTANCE(n[0], n[2], conductance_of(R_ca));  // C1 to A
            STAMP_CONDUCTANCE(n[0], n[3], conductance_of(R_cb));  // C1 to B
            STAMP_CONDUCTANCE(n[1], n[2], conductance_of(R_cb));  // C2 to A (opposite)
            STAMP_CONDUCTANCE(n[1], n[3], conductance_of(R_ca));  // C2 to B (opposite)
            break;
        }

        case COMP_RELAY: {
            // Relay with coil inductance and hysteresis
            // Terminals: 0=C+ (coil+), 1=C- (coil-), 2=NO, 3=COM
            double R_coil = comp->props.relay.r_coil;
            double L_coil = comp->props.relay.l_coil;
            double i_pickup = comp->props.relay.i_pickup;
            double i_dropout = comp->props.relay.i_dropout;
            /* Read the state; do not advance it. The coil current and the armature are advanced
               once per accepted step, in simulation.c, next to every other companion - measured
               first, as the motor was: switched onto its 12 V supply, the default coil reached
               63 %% of V/R in 10.5 us where tau = L/R says 500 us. A relay that pulls in with no
               delay makes every delay circuit built on one a lie. */
            double I_prev = g_stamp_read_only ? comp->state_i_solve : comp->props.relay.i_coil;
            bool energized = comp->props.relay.energized;

            // --- Coil Circuit (R + L in series) ---
            if (comp->props.relay.ideal || L_coil < 1e-9) {
                // Ideal mode: just coil resistance, no inductance
                STAMP_CONDUCTANCE(n[0], n[1], conductance_of(R_coil));

            } else {
                // Non-ideal: R + L companion model
                // V = I*R + L*dI/dt -> V = I*R_eq + V_eq
                // where R_eq = R + L/dt, V_eq = L/dt * I_prev
                double R_eq = R_coil + L_coil / dt;
                double G = 1.0 / R_eq;
                STAMP_CONDUCTANCE(n[0], n[1], G);

                // Current source for inductor history (I_eq = I_prev * L/dt / R_eq)
                double I_eq = (L_coil / dt) * I_prev / R_eq;
                if (n[0] > 0) vector_add(b, n[0]-1, -I_eq);
                if (n[1] > 0) vector_add(b, n[1]-1, I_eq);

            }
            (void)i_pickup; (void)i_dropout;   /* hysteresis moved to the per-step advance */

            // --- Contact Circuit (NO to COM) ---
            double R_contact = energized ?
                              comp->props.relay.r_contact_on :
                              comp->props.relay.r_contact_off;
            STAMP_CONDUCTANCE(n[2], n[3], conductance_of(R_contact));
            break;
        }

        case COMP_DPDT_DRIVEN:
        case COMP_SPDT_DRIVEN: {
            /* Both poles throw together on the control input. Terminals are
               0=1C 1=1NC 2=1NO 3=2C 4=2NC 5=2NO 6=CTL; the SPDT is the first pole alone,
               0=C 1=NC 2=NO 3=CTL.

               Break-before-make comes out of the stamp rather than being imposed on it: each
               pole stamps exactly one throw at r_on and the other at r_off, so there is no
               solution in which a common is connected to both of its throws. A mechanical
               changeover has a real overlap-free interval; this has no interval at all, which is
               the same thing as far as the circuit is concerned. */
            bool two_pole = comp->type == COMP_DPDT_DRIVEN;
            int ctl = two_pole ? n[6] : n[3];
            bool thrown = switch_on(comp, prev_solution, n);
            comp->props.dpdt_driven.thrown = thrown;      /* so the symbol draws where it is */

            double r_on  = comp->props.dpdt_driven.ideal ? 1e-6 : comp->props.dpdt_driven.r_on;
            double r_off = comp->props.dpdt_driven.ideal ? 1e12 : comp->props.dpdt_driven.r_off;
            if (!(r_on > 1e-12)) r_on = 1e-12;            /* stamped as 1/R; never divide by zero */
            if (!(r_off > 1e-12)) r_off = 1e-12;
            double g_closed = conductance_of(r_on), g_open = conductance_of(r_off);

            /* pole 1: common n[0] to NC n[1] / NO n[2]; pole 2: common n[3] to n[4] / n[5] */
            STAMP_CONDUCTANCE(n[0], n[1], thrown ? g_open   : g_closed);
            STAMP_CONDUCTANCE(n[0], n[2], thrown ? g_closed : g_open);
            if (two_pole) {
                STAMP_CONDUCTANCE(n[3], n[4], thrown ? g_open   : g_closed);
                STAMP_CONDUCTANCE(n[3], n[5], thrown ? g_closed : g_open);
            }
            /* The control input takes no current, like every other logic input here. */
            if (ctl > 0) matrix_add(A, ctl - 1, ctl - 1, 1e-12);
            break;
        }

        case COMP_ANALOG_SWITCH: {
            // Analog switch: controlled by voltage on control terminal
            bool on = comp->props.analog_switch.manual ? comp->props.analog_switch.state
                                                       : switch_on(comp, prev_solution, n);
            comp->props.analog_switch.state = on;   // so a manual click starts from the state it is in
            /* One that opens at a current zero, told to open with current in it, goes on conducting the way
               that current runs and only that way. Newton finds where it stops, as it does for a diode. */
            if (!on && comp->props.analog_switch.at_zero) {
                const ThyristorLatch *arc = g_stamp_read_only && g_stamp_prev_step ? &comp->latch_solve : &comp->latch;
                double across = !prev_solution ? 0 : (n[0] > 0 ? vector_get(prev_solution, n[0]-1) : 0) -
                                                     (n[1] > 0 ? vector_get(prev_solution, n[1]-1) : 0);
                on = arc->on[across < 0];
            }
            double R = on ? comp->props.analog_switch.r_on : comp->props.analog_switch.r_off;
            STAMP_CONDUCTANCE(n[0], n[1], conductance_of(R));
            break;
        }

        // === LOGIC GATES ===

        case COMP_MCU: {
            /* Every pin is a Thevenin source to the block's own ground pin: a level and a series
               resistance. What differs between a driven output, a pull-up and a floating input
               is only which two numbers those are, so there is one stamp and three sets of
               values rather than three cases.

               pin_level is set once per accepted step by the simulation, from the sketch. The
               stamp does not run any code - it could not, because Newton stamps the same step
               many times over and a sketch must see a step once. */
            int g = n[MCU_GND_PIN];
            double vcc = comp->props.mcu.vcc;
            for (int k = 0; k < MCU_GND_PIN; k++) {
                int p = n[k];
                if (p <= 0 && g <= 0) continue;
                double R, V;
                switch (comp->props.mcu.pin_drive[k]) {
                    case 1:  R = comp->props.mcu.r_out;    V = comp->props.mcu.pin_level[k] * vcc; break;
                    case 2:  R = comp->props.mcu.r_pullup; V = vcc; break;
                    default: R = comp->props.mcu.r_in;     V = 0;   break;
                }
                if (!(R > 0)) R = 1.0;
                double G = 1.0 / R;
                STAMP_CONDUCTANCE(p, g, G);
                if (p > 0) vector_add(b, p - 1, G * V);
                if (g > 0) vector_add(b, g - 1, -G * V);
            }
            break;
        }

        case COMP_LOGIC_INPUT: {
            // Logic input: voltage source
            double V = comp->props.logic_input.state ?
                      comp->props.logic_input.v_high :
                      comp->props.logic_input.v_low;
            double R_out = comp->props.logic_input.r_out;

            // Model as voltage source with series resistance
            double G = 1.0 / R_out;
            if (n[0] > 0) {
                matrix_add(A, n[0]-1, n[0]-1, G);
                vector_add(b, n[0]-1, G * V);
            }
            break;
        }

        case COMP_LOGIC_OUTPUT: {
            // Logic output: high-impedance input (just observes voltage)
            double G = 1e-12;
            if (n[0] > 0) {
                matrix_add(A, n[0]-1, n[0]-1, G);
            }
            break;
        }

        case COMP_NOT_GATE: case COMP_SCHMITT_INV: case COMP_BUFFER: case COMP_SCHMITT_BUF:
        case COMP_AND_GATE: case COMP_NAND_GATE: case COMP_OR_GATE: case COMP_NOR_GATE:
        case COMP_XOR_GATE: case COMP_XNOR_GATE: {
            bool high = switch_on(comp, prev_solution, n);
            if (comp->type == COMP_NOT_GATE || comp->type == COMP_SCHMITT_INV || comp->type == COMP_NAND_GATE ||
                comp->type == COMP_NOR_GATE || comp->type == COMP_XNOR_GATE) high = !high;
            double V_out = high ? comp->props.logic_gate.v_high : comp->props.logic_gate.v_low;
            double G = conductance_of(comp->props.logic_gate.r_out);

            // High-impedance inputs, then the output as a voltage source with resistance
            int out = comp->num_terminals - 1;
            for (int k = 0; k < out; k++)
                if (n[k] > 0) matrix_add(A, n[k]-1, n[k]-1, 1e-12);
            if (n[out] > 0) {
                matrix_add(A, n[out]-1, n[out]-1, G);
                vector_add(b, n[out]-1, G * V_out);
            }
            break;
        }

        // === DIGITAL ICs: what they do is in logic.c ===

        case COMP_LOGIC_CELL: {
            /* While stepping the output is where its delay has brought it. An operating point has no
               history, so there it is whatever the inputs of this iteration ask for. */
            bool one = g_stamp_prev_step ? (g_stamp_read_only ? comp->switched_solve : comp->switched)
                                         : logic_cell_out(comp, logic_held(comp, prev_solution, n));
            int out = comp->num_terminals - 1;
            for (int k = 0; k < out; k++) STAMP_CONDUCTANCE(n[k], 0, CELL_PIN_LEAK);
            if (!comp->props.logic_cell.volts_out) {
                /* Among cells: 0 V or 1 V behind an ohm. While stepping the solver adds this for all such
                   cells at once, from what component_cell_among says. */
                if (n[out] > 0) {
                    matrix_add(A, n[out]-1, n[out]-1, CELL_DRIVE);
                    if (one) vector_add(b, n[out]-1, CELL_DRIVE);
                }
            } else {
                /* On a net of volts: a resistance to ground and one to the supply, a pair for each state */
                const double *r = comp->props.logic_cell.r + (one ? 2 : 0);
                STAMP_CONDUCTANCE(n[out], n[1], conductance_of(r[0]));
                STAMP_CONDUCTANCE(n[out], n[0], conductance_of(r[1]));
            }
            break;
        }

        case COMP_SHIFT8: {
            // The output draws from the chosen rail through the configured output resistance.
            bool one = logic_out(comp, logic_held(comp, prev_solution, n), 0);
            STAMP_CONDUCTANCE(n[1], n[one ? 4 : 5], conductance_of(comp->props.logic_gate.r_out));
            for (int pin = 0; pin < 4; pin++)
                if (pin != 1) STAMP_CONDUCTANCE(n[pin], n[5], 1e-12);
            break;
        }

        case COMP_D_FLIPFLOP: case COMP_JK_FLIPFLOP: case COMP_T_FLIPFLOP: case COMP_SR_LATCH:
        case COMP_COUNTER: case COMP_SHIFT_REG: case COMP_MONOSTABLE: case COMP_PLL:
        case COMP_MUX_2TO1: case COMP_DEMUX_1TO2: case COMP_DECODER: case COMP_BCD_DECODER:
        case COMP_HALF_ADDER: case COMP_FULL_ADDER: case COMP_TRISTATE_BUF: case COMP_ADC: {
            // High-impedance inputs, and each output a voltage behind a resistance
            const LogicPins *pins = logic_pins(comp->type);
            LogicMemory held = logic_held(comp, prev_solution, n);
            double low = 0, high = 5, r_out = 100;
            if (component_has_logic_levels(comp->type)) {
                low = comp->props.logic_gate.v_low;
                high = comp->props.logic_gate.v_high;
                r_out = comp->props.logic_gate.r_out;
            } else if (comp->type == COMP_COUNTER) {
                low = comp->props.counter.v_low;
                high = comp->props.counter.v_high;
                r_out = comp->props.counter.r_out;
            } else if (comp->type == COMP_BCD_DECODER) {
                low = comp->props.bcd_decoder.v_low;
                high = comp->props.bcd_decoder.v_high;
            } else if (comp->type == COMP_MONOSTABLE) high = comp->props.timer_555.vcc;
            else if (comp->type == COMP_PLL) high = comp->props.pll.vdd, r_out = 400;       // 1 mA at 0.4 V
            double G = conductance_of(r_out);
            if (comp->type == COMP_TRISTATE_BUF && !(held.in & 2)) low = high = 0, G = 1e-12;   // Let go
            for (int k = 0; k < comp->num_terminals; k++) {
                if (n[k] <= 0) continue;
                bool out = k >= pins->out && k < pins->out + pins->outputs;
                matrix_add(A, n[k]-1, n[k]-1, out ? G : 1e-12);
                if (out) vector_add(b, n[k]-1, G * (logic_out(comp, held, k - pins->out) ? high : low));
            }
            break;
        }

        case COMP_DAC: {
            // Quarters of the reference: D0 is worth one, D1 two
            double G = 1.0 / 100.0, part = (logic_held(comp, prev_solution, n).in & 3) / 4.0;
            for (int k = 0; k < 4; k++)
                if (n[k] > 0) matrix_add(A, n[k]-1, n[k]-1, k == 2 ? G : 1e-12);
            if (n[2] > 0 && n[3] > 0) matrix_add(A, n[2]-1, n[3]-1, -G * part);
            break;
        }

        // === MIXED SIGNAL ===

        case COMP_555_TIMER: {
            // 555 Timer: functional model with trigger/threshold comparators
            // Terminals: VCC(0), GND(1), TRG(2), THR(3), OUT(4)
            double G_in = 1e-7;  // High impedance inputs (10M)

            double v_vcc = 0, v_gnd = 0;
            if (prev_solution) {
                if (n[0] > 0) v_vcc = vector_get(prev_solution, n[0] - 1);
                if (n[1] > 0) v_gnd = vector_get(prev_solution, n[1] - 1);
            }

            // Calculate supply voltage relative to GND
            double vcc = v_vcc - v_gnd;
            bool fed = vcc >= 0.5;

            comp->props.timer_555.output = fed && switch_on(comp, prev_solution, n);

            /* What the output gives or takes flows through a supply pin. Unpowered, it stays passively tied to ground. */
            if (fed) stamp_timer_output(comp, A, b, n, comp->props.timer_555.output, prev_solution);
            else STAMP_CONDUCTANCE(n[4], n[1], .01);

            // The supply and the two inputs, against the ground pin
            STAMP_CONDUCTANCE(n[0], n[1], G_in);
            STAMP_CONDUCTANCE(n[2], n[1], G_in);
            STAMP_CONDUCTANCE(n[3], n[1], G_in);
            break;
        }

        case COMP_VCO: {
            // Square wave relative to the reference pin. It flips between steps, never inside one.
            double level = logic_held(comp, prev_solution, n).bits ? comp->props.ac_voltage.amplitude : 0;
            STAMP_CONDUCTANCE(n[0], n[2], 1e-12);
            STAMP_CONDUCTANCE(n[1], n[2], 1.0);
            if (n[1] > 0) vector_add(b, n[1]-1, level);
            if (n[2] > 0) vector_add(b, n[2]-1, -level);
            break;
        }
        case COMP_OPTOCOUPLER: {
            /* The LED from n[0] to n[1], the transistor from n[2] down to n[3]: see opto_collector. */
            double kelvin = g_environment.temperature + 273.15, vt = 8.617e-5 * kelvin, nvt = OPTO_LED_N * vt;
            double warm = kelvin / OPTO_LED_KELVIN;
            double is = OPTO_LED_IS * pow(warm, 3 / OPTO_LED_N) * exp(OPTO_LED_EG / nvt * (warm - 1));
            double vf_max = nvt * (40.0 + (is > 0 ? larger(0.0, log(1e-14 / is)) : 0.0));
            double vd = 0.6, vce = 0;
            if (prev_solution) {
                double anode = (n[0] > 0) ? vector_get(prev_solution, n[0]-1) : 0;
                double cathode = (n[1] > 0) ? vector_get(prev_solution, n[1]-1) : 0;
                double collector = (n[2] > 0) ? vector_get(prev_solution, n[2]-1) : 0;
                double emitter = (n[3] > 0) ? vector_get(prev_solution, n[3]-1) : 0;
                vd = CLAMP(anode - cathode, -100.0, vf_max);
                vce = collector - emitter;
            }
            double grown = exp(vd / nvt), id = is * (grown - 1), gd = is / nvt * grown + 1e-12;
            noise_junction(n[0], n[1], id, vd, gd, kelvin, 0);
            STAMP_CONDUCTANCE(n[0], n[1], gd);
            if (n[0] > 0) vector_add(b, n[0]-1, -(id - gd * vd));
            if (n[1] > 0) vector_add(b, n[1]-1, id - gd * vd);

            /* The transistor's current depends on the LED's and on its own voltage, and both are part of the
               answer, so both slopes go into the matrix. It used to be a number on the right-hand side, half
               the LED's current whatever the collector's voltage: it flowed with nothing to drive it, and a loop
               through the part was solved by trying each answer on the next pass. */
            double ic, per_amp, per_volt;
            opto_collector(id, vce, vt, &ic, &per_amp, &per_volt);
            double gm = per_amp * gd, rest = ic - gm * vd - per_volt * vce;
            noise_junction(n[2], n[3], ic + OPTO_DARK_SIEMENS * vce, vce, per_volt + OPTO_DARK_SIEMENS, kelvin, 0);
            stamp_slope(A, n[2], n[3], n[0], n[1], gm);
            STAMP_CONDUCTANCE(n[2], n[3], per_volt + OPTO_DARK_SIEMENS);
            if (n[2] > 0) vector_add(b, n[2]-1, -rest);
            if (n[3] > 0) vector_add(b, n[3]-1, rest);
            break;
        }

        // === VOLTAGE REGULATORS ===

        case COMP_LM317: {
            // LM317: Adjustable voltage regulator
            // Vout = Vadj + 1.25V (reference voltage between OUT and ADJ)
            // Dropout voltage ~3V (Vin must be at least Vout + 3V)
            double v_ref = 1.25;
            double v_dropout = 2.5;  // Minimum IN-OUT voltage
            double r_out = 0.1;      // Low output impedance
            double G_out = 1.0 / r_out;
            double G_in = 1e-9;      // Input draws very little current at no load

            // Get voltages from solution vector
            double v_in = 0, v_out = 0, v_adj = 0;
            if (prev_solution) {
                if (n[0] > 0) v_in = vector_get(prev_solution, n[0] - 1);
                if (n[1] > 0) v_out = vector_get(prev_solution, n[1] - 1);
                if (n[2] > 0) v_adj = vector_get(prev_solution, n[2] - 1);
            }

            // Calculate desired output voltage (ADJ + 1.25V)
            double v_out_desired = v_adj + v_ref;

            /* Which node the output TRACKS, and by how much. In regulation the output follows ADJ
               (V_out = v_adj + 1.25); in dropout it follows IN (V_out = v_in - 2.5). Both are
               exactly linear, so the dependence belongs in A - see the note below. */
            double v_out_max = v_in - v_dropout;
            int track;                  /* node whose voltage the output follows, -1 for none */
            double offset;              /* V_out = v(track) + offset */
            if (v_out_desired < v_out_max) { track = n[2]; offset = v_ref; }
            else                           { track = n[0]; offset = -v_dropout; }
            /* Below 0 V too: it knows only its own pins. It gives current and takes none, so with IN below OUT it is off. */
            double V_out = (v_out_desired < v_out_max) ? v_out_desired : v_out_max;

            // Input connection - small conductance for bias current
            if (n[0] > 0) matrix_add(A, n[0]-1, n[0]-1, G_in);

            // ADJ pin - very high impedance (draws ~50uA typically), plus passive bleed OUT->ADJ
            if (n[2] > 0) matrix_add(A, n[2]-1, n[2]-1, 1e-12);
            STAMP_CONDUCTANCE(n[1], n[2], 1e-9);

            /* Output: a source of V_out behind r_out. The tracked term MUST be stamped into A and
               not folded into b. Putting the whole of V_out in b freezes the ADJ dependence at the
               previous iterate, which turns Newton into a first-order fixed-point iteration whose
               contraction ratio is exactly the feedback divider ratio R2/(R1+R2). At R1=240,R2=1300
               that is 0.844, needing ~134 iterations to reach CONVERGENCE_TOL against the 50 it
               gets - so it stopped short and reported the stopping point as an operating point.
               The error grows with the set voltage: 0.7 ppm at 5 V, 1.4% at 15 V, 8% at 25 V, and
               the template's own help text invites raising R2. V_out is linear in v(track), so one
               matrix entry makes this the exact Newton step and it converges in ~3 iterations. */
            stamp_series_regulator(A, b, n[0], n[1], track, offset, V_out, G_out,
                                   v_in, v_out, 2.2, prev_solution != NULL);
            break;
        }

        case COMP_7805: {
            // 7805: Fixed 5V voltage regulator
            // Requires minimum ~7V input (2V dropout)
            // Terminals: IN(0), OUT(1), GND(2)
            // The imported LDO uses the same tracking model with a lower
            // setpoint and dropout. Existing 7805s retain their default.
            double v_reg = comp->props.dc_voltage.voltage == 3.3 ? 3.3 : 5.0;
            double v_dropout = v_reg == 3.3 ? 0.2 : 2.0;
            double i_lim = v_reg == 3.3 ? 1.5 : 2.2;
            double r_out = 0.1;       // Low output impedance
            double G_out = 1.0 / r_out;
            double G_in = 1e-9;       // Input draws very little current at no load

            // Get voltages from solution vector
            double v_in = 0, v_out = 0, v_gnd = 0;
            if (prev_solution) {
                if (n[0] > 0) v_in = vector_get(prev_solution, n[0] - 1);
                if (n[1] > 0) v_out = vector_get(prev_solution, n[1] - 1);
                if (n[2] > 0) v_gnd = vector_get(prev_solution, n[2] - 1);
            }

            // Calculate voltage relative to GND pin
            double v_in_rel = v_in - v_gnd;

            /* Check dropout condition: need at least 7V (5V + 2V dropout). As with the LM317, the
               output tracks a node - GND in regulation, IN in dropout - and that dependence has to
               go into A. It has been harmless only because the GND pin is grounded in every
               template that uses this part, so the tracked term is zero; lift GND onto a divider
               (a common way to bias a 7805 above 5 V) and it fails exactly as the LM317 did. */
            double V_out;
            int track;                  /* node whose voltage the output follows, -1 for none */
            double offset;              /* V_out = v(track) + offset */
            bool has_headroom = true;
            if (v_in_rel >= v_reg + v_dropout) {
                // Normal regulation - output 5V above GND
                V_out = v_gnd + v_reg;
                track = n[2]; offset = v_reg;
            } else if (v_in_rel > v_dropout) {
                // Dropout - output follows input minus dropout
                V_out = v_in - v_dropout;
                track = n[0]; offset = -v_dropout;
            } else {
                // Below dropout or reversed input: pass transistor is off
                V_out = v_gnd;
                track = n[2]; offset = 0.0;
                has_headroom = false;
            }

            // Input connection - small conductance for bias current
            if (n[0] > 0) matrix_add(A, n[0]-1, n[0]-1, G_in);

            // GND pin - connection point, plus passive bleed OUT->GND
            if (n[2] > 0) matrix_add(A, n[2]-1, n[2]-1, 1e-12);
            STAMP_CONDUCTANCE(n[1], n[2], 1e-9);

            if (!prev_solution || has_headroom) {
                stamp_series_regulator(A, b, n[0], n[1], track, offset, V_out, G_out,
                                       v_in, v_out, i_lim, prev_solution != NULL);
            }
            break;
        }

        case COMP_TL431: {
            // TL431: programmable shunt regulator. Terminals: n[0]=K (cathode), n[1]=A (anode),
            // n[2]=REF. The cathode current is a steep, smooth function of (V_REF - V_A) around
            // the 2.495 V internal reference, gated by cathode saturation tanh(V_KA / VSAT) so
            // the shunt transistor stays strictly passive (I_KA = 0 when V_K <= V_A).
            const double VREF = 2.495;
            const double I0 = 1e-3;
            const double VSAT = 0.05;
            double VS = comp->props.zener.ideal ? 0.005 : 0.010;

            double Vr = VREF, Vka = VREF;  // Assume at the knee if no previous solution
            if (prev_solution) {
                double vK = (n[0] > 0) ? vector_get(prev_solution, n[0]-1) : 0;
                double vA = (n[1] > 0) ? vector_get(prev_solution, n[1]-1) : 0;
                double vR = (n[2] > 0) ? vector_get(prev_solution, n[2]-1) : 0;
                Vr = vR - vA;
                Vka = vK - vA;
            }
            double xexp_raw = (Vr - VREF) / VS;
            double xexp = xexp_raw;
            if (xexp > 20.0) xexp = 20.0;    // ~0.5 A cap: keeps exp() sane
            if (xexp < -40.0) xexp = -40.0;
            double Iref = I0 * exp(xexp);
            double Gr_ref = (xexp_raw > -40.0 && xexp_raw < 20.0) ? Iref / VS : 0.0;

            double sat = 0.0, dsat = 0.0;
            if (Vka > 0.0) {
                double u = Vka / VSAT;
                if (u > 20.0) {
                    sat = 1.0;
                } else {
                    double t = tanh(u);
                    sat = t;
                    dsat = (1.0 - t * t) / VSAT;
                }
            }
            double Ika = Iref * sat;
            double Gr = Gr_ref * sat;         // dI_ka / dV_ref
            double Gka = Iref * dsat;         // dI_ka / dV_ka
            double Ieq = Ika - Gr * Vr - Gka * Vka;

            // K->A current controlled by (V_REF - V_A) and (V_K - V_A): KCL rows K (+I) and A (-I)
            if (n[0] > 0 && n[2] > 0) matrix_add(A, n[0]-1, n[2]-1, Gr);
            if (n[0] > 0 && n[1] > 0) matrix_add(A, n[0]-1, n[1]-1, -Gr);
            if (n[1] > 0 && n[2] > 0) matrix_add(A, n[1]-1, n[2]-1, -Gr);
            if (n[1] > 0)             matrix_add(A, n[1]-1, n[1]-1, Gr);
            STAMP_CONDUCTANCE(n[0], n[1], Gka);
            if (n[0] > 0) vector_add(b, n[0]-1, -Ieq);
            if (n[1] > 0) vector_add(b, n[1]-1, Ieq);

            // Small leakage K-A and REF input conductance keep the matrix well-conditioned
            STAMP_CONDUCTANCE(n[0], n[1], 1e-6);
            STAMP_CONDUCTANCE(n[2], n[1], comp->props.zener.ideal ? 1e-12 : 1e-6);
            break;
        }

        // === DISPLAY/OUTPUT ===

        case COMP_LAMP:
            stamp_lamp(comp, A, b, n, prev_solution, dt);
            break;

        case COMP_HEX_DISPLAY: case COMP_BCD_DISPLAY:       // Only looks at its pins (see circuit.c)
            for (int k = 0; k < comp->num_terminals; k++)
                if (n[k] > 0) matrix_add(A, n[k]-1, n[k]-1, 1e-12);
            break;

        case COMP_7SEG_DISPLAY: case COMP_14SEG_DISPLAY: {
            // Each segment is an LED between its own pin and the one they share
            SegmentLeds s;
            component_segments(comp, &s);
            double Is, nVt;
            component_led_junction(LED_DISPLAY_VOLTS, 2, LED_COLOR_RED, &Is, &nVt, NULL);
            for (int j = 0; j < s.leds; j++) {
                int own = n[s.pin[j]], shared = n[s.com], a = s.common_anode ? shared : own, k = s.common_anode ? own : shared;
                double Vd = 0.6;
                if (prev_solution) {
                    double v1 = (a > 0) ? vector_get(prev_solution, a-1) : 0;
                    double v2 = (k > 0) ? vector_get(prev_solution, k-1) : 0;
                    Vd = CLAMP(v1 - v2, -1, 3);
                }
                double expTerm = exp(Vd / nVt);
                double Gd = (Is / nVt) * expTerm + 1e-12;
                double Id = Is * (expTerm - 1);
                double Ieq = Id - Gd * Vd;

                STAMP_CONDUCTANCE(a, k, Gd);
                if (a > 0) vector_add(b, a-1, -Ieq);
                if (k > 0) vector_add(b, k-1, Ieq);
            }
            break;
        }

        case COMP_LED_ARRAY: {
            // LED bar graph array: 8 individual LEDs with common cathode
            // Terminals 0-7 are anodes, terminal 8 is common cathode
            // Each segment uses same Shockley diode model as COMP_LED
            double Is, nVt, top;
            component_led_junction(comp->props.led_array.vf, comp->props.led_array.n, comp->props.led_array.color, &Is,
                                   &nVt, &top);
            int com = 8;  // Common cathode terminal index
            double max_I = comp->props.led_array.max_current;

            for (int i = 0; i < 8; i++) {
                // Skip burned LEDs (open circuit)
                if (comp->props.led_array.failed[i]) {
                    comp->props.led_array.currents[i] = 0;
                    continue;
                }

                // Calculate diode voltage from previous solution
                // Use typical LED forward voltage (1.8V) as initial guess to prevent overcurrent spikes
                // This gives a good starting point for Newton-Raphson iteration
                double Vd = 1.8;
                if (prev_solution) {
                    double v1 = (n[i] > 0) ? vector_get(prev_solution, n[i]-1) : 0;
                    double v2 = (n[com] > 0) ? vector_get(prev_solution, n[com]-1) : 0;
                    Vd = v1 - v2;
                }

                // Clamp to prevent exp() overflow
                if (Vd < -5.0 * nVt) Vd = -5.0 * nVt;
                if (Vd > top) Vd = top;

                // Shockley diode equation with Newton-Raphson companion model
                double expTerm = exp(Vd / nVt);
                double Id = Is * (expTerm - 1);
                double Gd = (Is / nVt) * expTerm + 1e-12;  // Dynamic conductance + GMIN
                double Ieq = Id - Gd * Vd;  // Equivalent current source

                // Note: Current is now calculated in circuit.c after MNA solve using final voltages
                // This ensures accurate current display and brightness rendering

                // Check for overcurrent (burning) - only during transient simulation, not DC analysis
                // DC analysis uses large dt (1e9), transient uses small dt (<1s typically)
                if (dt < 1.0 && Id > max_I * 2.0 && Id > 0.001) {
                    comp->props.led_array.failed[i] = true;
                }

                // Stamp the companion model: conductance + current source
                STAMP_CONDUCTANCE(n[i], n[com], Gd);
                if (n[i] > 0) vector_add(b, n[i]-1, -Ieq);
                if (n[com] > 0) vector_add(b, n[com]-1, Ieq);
            }
            break;
        }

        case COMP_LED_MATRIX: {
            // LED Matrix 8x8: rows R0-R7 (terminals 0-7) are anodes
            // columns C0-C7 (terminals 8-15) are cathodes
            // Each LED(r,c) is connected between row r and column c
            double Is, nVt;
            component_led_junction(LED_DISPLAY_VOLTS, 2, LED_COLOR_RED, &Is, &nVt, NULL);

            // Model 64 LEDs (8x8 matrix)
            for (int row = 0; row < 8; row++) {
                for (int col = 0; col < 8; col++) {
                    int anode = row;       // Row terminal (anode)
                    int cathode = 8 + col; // Column terminal (cathode)

                    double Vd = 0.6;
                    if (prev_solution) {
                        double v1 = (n[anode] > 0) ? vector_get(prev_solution, n[anode]-1) : 0;
                        double v2 = (n[cathode] > 0) ? vector_get(prev_solution, n[cathode]-1) : 0;
                        Vd = CLAMP(v1 - v2, -1, 3);
                    }
                    double expTerm = exp(Vd / nVt);
                    double Gd = (Is / nVt) * expTerm + 1e-12;
                    double Id = Is * (expTerm - 1);
                    double Ieq = Id - Gd * Vd;

                    STAMP_CONDUCTANCE(n[anode], n[cathode], Gd);
                    if (n[anode] > 0) vector_add(b, n[anode]-1, -Ieq);
                    if (n[cathode] > 0) vector_add(b, n[cathode]-1, Ieq);
                }
            }
            break;
        }

        case COMP_DC_MOTOR: {
            // DC Motor: R_a + L_a in series with back-EMF voltage source
            // V = I*R_a + L_a*dI/dt + V_bemf where V_bemf = kv * omega
            // Motor dynamics: J*d(omega)/dt = kt*I - b*omega - T_load, with T_load against the motion
            double R_a = comp->props.dc_motor.r_armature;
            double L_a = comp->props.dc_motor.l_armature;
            double kv = comp->props.dc_motor.kv;
            double kt = comp->props.dc_motor.kt;
            double J = comp->props.dc_motor.j_rotor;
            double b_f = comp->props.dc_motor.b_friction;
            double T_load = comp->props.dc_motor.torque_load;

            /* Read the state; do not advance it. The rotor's speed and the armature current are
               advanced once per accepted step, in simulation.c, next to every other companion.

               They used to be integrated here, and a stamp runs once per Newton iteration. Each
               iteration therefore advanced the rotor, and the iteration only stops when nothing is
               changing any more - which for a motor is its steady state. So a time step did not
               advance the motor by dt, it drove it to where it was heading: 63 % of final speed in
               a single step of 49.5 us where the mechanical time constant is 99 ms. The final
               speed was exactly right, which is why nothing noticed - d_omega is zero at steady
               state however many times it is added, so every check that looked at where a motor
               ends up was satisfied. --dvdt-test times the getting there instead. */
            double omega_prev = g_stamp_read_only ? comp->state_w_solve : comp->props.dc_motor.omega;
            double I_prev     = g_stamp_read_only ? comp->state_i_solve : comp->props.dc_motor.current;

            // Back-EMF voltage
            double V_bemf = kv * omega_prev;
            if (!g_stamp_read_only) comp->props.dc_motor.v_bemf = V_bemf;
            (void)kt; (void)J; (void)b_f; (void)T_load;

            // Stamp armature circuit: R_a + L_a with back-EMF
            // Use companion model: V = I*R_eq + V_eq where R_eq = R_a + L_a/dt
            double Req = R_a + L_a / dt;
            double G = 1.0 / Req;
            STAMP_CONDUCTANCE(n[0], n[1], G);

            // Back-EMF acts as voltage source in series (reduces current)
            // Current source equivalent for back-EMF: I_bemf = V_bemf / Req
            double I_bemf = V_bemf / Req;
            // Also add previous inductor current contribution
            double I_L_prev = (L_a / dt) * I_prev / Req;
            double I_eq = I_bemf - I_L_prev;

            /* The sign of every other companion in this file: the branch is I = G*(v0-v1) - I_eq
               with I entering terminal 0, so the device SOURCES I_eq into n0 - which is what the
               capacitor a few hundred lines up does with its own Ieq.

               This was the other way round, and the consequence was not a small error: back-EMF
               ADDED to the armature current instead of opposing it. A motor whose back-EMF
               assists is a positive feedback loop, and on a bench with a DC supply the current
               and the speed grew by a factor of 1.889 every step until the node hit 1e15 V.
               Opposing back-EMF is the whole of what makes a DC motor regulate its own speed:
               it is why one settles at a speed instead of accelerating for ever, and why loading
               it draws more current. simulation.c recovers the current with the correct sign
               already, so the stamp and the recompute disagreed - which is why the operating
               point looked right and only the transient ran away. */
            if (n[0] > 0) vector_add(b, n[0]-1, I_eq);
            if (n[1] > 0) vector_add(b, n[1]-1, -I_eq);

            break;
        }

        // === WIRELESS ===

        case COMP_ANTENNA_TX: {
            // TX Antenna: Measures voltage across terminals and broadcasts on channel
            // Acts as a high-impedance voltmeter that stores voltage to wireless channel
            /* Floored, because what is stamped is 1/R: a zero here is an infinite conductance and
               a NaN across the whole solve. The panel refuses zero, but a saved file or a
               template can carry one and the stamp has to survive it either way. */
            double R_series = comp->props.antenna.ideal ? 1e-6 : comp->props.antenna.r_series;
            if (!(R_series > 1e-9)) R_series = 1e-9;
            double G = 1.0 / R_series;

            // Stamp as high-impedance load
            STAMP_CONDUCTANCE(n[0], n[1], G);

            // Read voltage from previous solution (g_wireless is pre-populated before stamping)
            if (prev_solution && !g_stamp_read_only) {
                double v1 = (n[0] > 0) ? vector_get(prev_solution, n[0] - 1) : 0.0;
                double v2 = (n[1] > 0) ? vector_get(prev_solution, n[1] - 1) : 0.0;
                comp->props.antenna.voltage = (v1 - v2) * comp->props.antenna.gain;
            }
            break;
        }

        case COMP_ANTENNA_RX: {
            // RX Antenna: Receives voltage from wireless channel and outputs it
            // Acts as a voltage source with the received signal
            /* Floored, because what is stamped is 1/R: a zero here is an infinite conductance and
               a NaN across the whole solve. The panel refuses zero, but a saved file or a
               template can carry one and the stamp has to survive it either way. */
            double R_series = comp->props.antenna.ideal ? 1e-6 : comp->props.antenna.r_series;
            if (!(R_series > 1e-9)) R_series = 1e-9;
            double G = 1.0 / R_series;

            // Get voltage from wireless channel
            int ch = comp->props.antenna.channel;
            double V_rx = 0.0;
            if (ch >= 0 && ch < WIRELESS_CHANNEL_COUNT && g_wireless.tx_count[ch] > 0) {
                // Average voltage from all TX on this channel
                V_rx = (g_wireless.voltage[ch] / g_wireless.tx_count[ch]) * comp->props.antenna.gain;
            }
            if (!g_stamp_read_only) comp->props.antenna.voltage = V_rx;

            // Stamp as voltage source with series resistance
            STAMP_CONDUCTANCE(n[0], n[1], G);

            // Stamp current source for received voltage
            double I_eq = V_rx * G;
            if (n[0] > 0) vector_add(b, n[0] - 1, I_eq);
            if (n[1] > 0) vector_add(b, n[1] - 1, -I_eq);
            break;
        }

        // === WIRING ===

        case COMP_BUS:
        case COMP_BUS_TAP: {
            // Bus and Bus Tap: essentially short circuits connecting terminals
            // Very low resistance to pass signals through
            double G = 1e6;  // 1 micro-ohm resistance
            STAMP_CONDUCTANCE(n[0], n[1], G);
            break;
        }

        // === MEASUREMENT ===

        case COMP_VOLTMETER: {
            // Voltmeter: high-impedance (minimal loading on circuit)
            // Readings are calculated in circuit_update_meter_readings() after solve
            double G = comp->props.voltmeter.ideal ? 1e-12 : (1.0 / comp->props.voltmeter.r_in);
            STAMP_CONDUCTANCE(n[0], n[1], G);
            break;
        }

        case COMP_AMMETER: {
            // Ammeter: low-impedance shunt (series element)
            // Use 1uOhm (1e-6) for ideal - acts as effective short circuit
            // Extended precision is used in circuit_update_meter_readings() to handle
            // the tiny voltage drops across such low resistances
            // Readings are calculated in circuit_update_meter_readings() after solve
            double R = comp->props.ammeter.ideal ? 1e-6 : comp->props.ammeter.r_shunt;
            if (R < 1e-9) R = 1e-9;  // Absolute minimum for numerical stability
            double G = 1.0 / R;
            STAMP_CONDUCTANCE(n[0], n[1], G);
            break;
        }

        case COMP_WATTMETER: {
            // Wattmeter: voltage sensing (high-Z) and current sensing (low-Z)
            // Readings are calculated in circuit_update_meter_readings() after solve
            double G_v = 1e-12;  // Voltage input (high impedance)
            double R_i = 0.001;  // Current shunt (1mOhm, low impedance)
            double G_i = 1.0 / R_i;
            STAMP_CONDUCTANCE(n[0], n[1], G_v);
            STAMP_CONDUCTANCE(n[2], n[3], G_i);
            break;
        }

        case COMP_TEST_POINT:
        case COMP_LABEL: {
            // Test point/Label: just a node marker, infinite impedance
            if (n[0] > 0) matrix_add(A, n[0]-1, n[0]-1, 1e-15);
            break;
        }

        case COMP_VA:
            va_stamp(comp, A, b, n, num_nodes + comp->voltage_var_idx, prev_solution, dt, time, storage_theta(comp));
            break;

        case COMP_SUBCIRCUIT:       /* solved as the parts inside it, see open_block */
            break;

        default:
            break;
    }
}

void format_engineering(double value, const char *unit, char *buf, size_t buf_size) {
    static const struct { double exp; const char *prefix; } prefixes[] = {
        {1e12, "T"}, {1e9, "G"}, {1e6, "M"}, {1e3, "k"},
        {1, ""}, {1e-3, "m"}, {1e-6, "u"}, {1e-9, "n"}, {1e-12, "p"}
    };

    double abs_val = fabs(value);
    if (abs_val == 0) {
        snprintf(buf, buf_size, "0 %s", unit);
        return;
    }

    for (size_t i = 0; i < sizeof(prefixes)/sizeof(prefixes[0]); i++) {
        if (abs_val >= prefixes[i].exp * 0.999) {
            double scaled = value / prefixes[i].exp;
            if (fabs(scaled) < 10)
                snprintf(buf, buf_size, "%.2f %s%s", scaled, prefixes[i].prefix, unit);
            else if (fabs(scaled) < 100)
                snprintf(buf, buf_size, "%.1f %s%s", scaled, prefixes[i].prefix, unit);
            else
                snprintf(buf, buf_size, "%.0f %s%s", scaled, prefixes[i].prefix, unit);
            return;
        }
    }

    snprintf(buf, buf_size, "%.2e %s", value, unit);
}

void component_get_value_string(const Component *comp, char *buf, size_t buf_size) {
    if (!comp || !buf) return;

    switch (comp->type) {
        case COMP_DC_VOLTAGE:
            format_engineering(comp->props.dc_voltage.voltage, "V", buf, buf_size);
            break;
        case COMP_AC_VOLTAGE:
            format_engineering(comp->props.ac_voltage.amplitude, "V", buf, buf_size);
            break;
        case COMP_ARB_SOURCE:
            snprintf(buf, buf_size, "tbl%d %d pts", comp->props.arb_source.table, arb_table_len(comp->props.arb_source.table));
            break;
        case COMP_DC_CURRENT:
            format_engineering(comp->props.dc_current.current, "A", buf, buf_size);
            break;
        case COMP_PULSE_CURRENT:
            format_engineering(comp->props.pulse_source.v_high, "A", buf, buf_size);
            break;
        case COMP_EXPR_SOURCE:
        case COMP_EXPR_CURRENT: {
            char text[FORMULA_TEXT];
            component_formula(comp, text);
            snprintf(buf, buf_size, "%.20s%s", text, strlen(text) > 20 ? "..." : "");
            break;
        }
        case COMP_RESISTOR:
            format_engineering(comp->props.resistor.resistance, "Ohm", buf, buf_size);
            break;
        case COMP_CAPACITOR:
            format_engineering(comp->props.capacitor.capacitance, "F", buf, buf_size);
            break;
        case COMP_TOROID:
            format_engineering(toroid_capacitance(comp), "F", buf, buf_size);
            break;
        case COMP_SOURCE_3PH:
            format_engineering(comp->props.source_3ph.v_peak, "V", buf, buf_size);
            break;
        case COMP_TLINE:
            snprintf(buf, buf_size, "%.4g mi %s", comp->props.tline.length_mi,
                     comp->props.tline.model == 0 ? "R" : comp->props.tline.model == 1 ? "RL" : "pi");
            break;
        case COMP_SPARK_GAP:
            format_engineering(spark_gap_breakdown(comp), "V", buf, buf_size);
            break;
        case COMP_INDUCTOR:
            format_engineering(comp->props.inductor.inductance, "H", buf, buf_size);
            break;
        case COMP_SQUARE_WAVE:
            format_engineering(comp->props.square_wave.amplitude, "V", buf, buf_size);
            break;
        case COMP_TRIANGLE_WAVE:
            format_engineering(comp->props.triangle_wave.amplitude, "V", buf, buf_size);
            break;
        case COMP_SAWTOOTH_WAVE:
            format_engineering(comp->props.sawtooth_wave.amplitude, "V", buf, buf_size);
            break;
        case COMP_NOISE_SOURCE:
            format_engineering(comp->props.noise_source.amplitude, "V", buf, buf_size);
            break;
        default:
            buf[0] = '\0';
            break;
    }
}
