/**
 * Circuit Playground - Predefined Circuit Templates Implementation
 *
 * =============================================================================
 * CIRCUIT BUILDING DOCUMENTATION
 * =============================================================================
 *
 * This file contains predefined circuit templates. Follow these guidelines
 * when creating new circuits to ensure clean, non-overlapping layouts.
 *
 * -----------------------------------------------------------------------------
 * COMPONENT TERMINAL POSITIONS (relative to component center, before rotation)
 * -----------------------------------------------------------------------------
 *
 * 2-Terminal Components (horizontal orientation):
 *   - Resistor, Capacitor, Inductor, Diode: terminals at (-40, 0) and (40, 0)
 *   - Voltage/Current Sources: terminals at (0, -40) [+] and (0, 40) [-]
 *   - Ground: single terminal at (0, -20)
 *
 * 3-Terminal Components:
 *   - BJT (NPN/PNP): Base at (-20, 0), Collector at (20, -20), Emitter at (20, 20)
 *   - MOSFET (NMOS/PMOS): Gate at (-20, 0), Drain at (20, -20), Source at (20, 20)
 *   - Op-Amp: Inverting(-) at (-40, -20), Non-inverting(+) at (-40, 20), Output at (40, 0)
 *
 * Rotation effects (90-degree increments):
 *   - Rotation transforms terminal positions: (dx, dy) -> (dx*cos - dy*sin, dx*sin + dy*cos)
 *   - rotation=0:   terminals at original positions
 *   - rotation=90:  swap x/y and negate new x (rotate clockwise)
 *   - rotation=180: negate both x and y
 *   - rotation=270: swap x/y and negate new y
 *
 * Example: Resistor at rotation=90 has terminals at (0, -40) and (0, 40)
 *
 * -----------------------------------------------------------------------------
 * WIRE ROUTING RULES (Non-overlapping)
 * -----------------------------------------------------------------------------
 *
 * 1. ONLY use horizontal and vertical wires - never diagonal
 *
 * 2. For each connection between two points that aren't aligned:
 *    - Create an L-shaped path using an intermediate corner node
 *    - Use circuit_add_wire() for each straight segment
 *    - Create corner nodes with circuit_find_or_create_node()
 *
 * 3. When multiple components connect to the same node:
 *    - Each component gets its own wire path to the junction
 *    - Don't share wire segments between different connections
 *    - Route wires on separate horizontal/vertical tracks
 *
 * 4. Power bus pattern (for Vcc/Vdd):
 *    - Create a horizontal bus at the top (y = vcc_y)
 *    - Drop vertical wires down from the bus to each component
 *    - Example:
 *        Vcc+ --+----+----+----+
 *               |    |    |    |
 *              R1   R2   R3   R4
 *
 * 5. Ground connections:
 *    - Use direct connect_terminals() for simple ground connections
 *    - For complex circuits, use explicit wire routing
 *
 * -----------------------------------------------------------------------------
 * CIRCUIT BUILDING PATTERN
 * -----------------------------------------------------------------------------
 *
 * static int place_example_circuit(Circuit *circuit, float x, float y) {
 *     // 1. CREATE COMPONENTS at grid-aligned positions
 *     Component *vsrc = add_comp(circuit, COMP_DC_VOLTAGE, x, y + 40, 0);
 *     Component *r1 = add_comp(circuit, COMP_RESISTOR, x + 100, y, 0);
 *     // ... etc
 *
 *     // 2. SET COMPONENT PROPERTIES
 *     vsrc->props.dc_voltage.voltage = 12.0;
 *     r1->props.resistor.resistance = 1000.0;
 *
 *     // 3. SIMPLE DIRECT CONNECTIONS (for aligned terminals)
 *     connect_terminals(circuit, vsrc, 1, gnd, 0);
 *
 *     // 4. GET TERMINAL POSITIONS for complex routing
 *     float tx, ty;
 *     component_get_terminal_pos(r1, 0, &tx, &ty);
 *
 *     // 5. CREATE EXPLICIT WIRE PATHS for non-trivial routing
 *     // Junction node where multiple components connect
 *     int junction = circuit_find_or_create_node(circuit, jx, jy, 5.0f);
 *
 *     // Wire from component A to junction (horizontal)
 *     circuit_add_wire(circuit, circuit_find_or_create_node(circuit, ax, ay, 5.0f), junction);
 *
 *     // Wire from junction to component B (with L-shape)
 *     // First horizontal segment to corner
 *     int corner = circuit_find_or_create_node(circuit, bx, jy, 5.0f);
 *     circuit_add_wire(circuit, junction, corner);
 *     // Then vertical segment to destination
 *     circuit_add_wire(circuit, corner, circuit_find_or_create_node(circuit, bx, by, 5.0f));
 *
 *     // 6. SET NODE IDs on components
 *     r1->node_ids[0] = junction;
 *
 *     // 7. Return component count
 *     return num_components;
 * }
 *
 * -----------------------------------------------------------------------------
 * HELPER FUNCTIONS
 * -----------------------------------------------------------------------------
 *
 * add_comp(circuit, type, x, y, rotation)
 *   - Creates and adds a component to the circuit
 *   - Returns NULL on failure
 *
 * connect_terminals(circuit, comp1, terminal1, comp2, terminal2)
 *   - Connects two terminals with automatic wire routing
 *   - Best for simple, aligned connections
 *
 * create_node_at(circuit, comp, terminal_idx)
 *   - Creates a node at a component's terminal position
 *   - Returns the node ID
 *
 * wire_L_shape(circuit, x1, y1, x2, y2, horiz_first)
 *   - Creates an L-shaped wire path (USE SPARINGLY - prefer explicit routing)
 *   - horiz_first: if true, goes horizontal then vertical
 *
 * circuit_add_wire(circuit, node1_id, node2_id)
 *   - Adds a single wire segment between two nodes
 *   - PREFERRED for explicit routing control
 *
 * circuit_find_or_create_node(circuit, x, y, threshold)
 *   - Finds existing node or creates new one at position
 *   - Returns node ID
 *
 * component_get_terminal_pos(comp, terminal_idx, &x, &y)
 *   - Gets world position of a terminal (accounts for rotation)
 *
 * =============================================================================
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "circuits.h"
#include "label.h"   /* label_wrap: the notes are laid out at the width they are drawn */
#include "mathtext.h"
#include "component.h"
#include "blocks.h"

// Circuit template info table
static const CircuitTemplateInfo template_info[] = {
    [CIRCUIT_NONE] = {"None", "None", "No circuit", TG_BASICS},
    [CIRCUIT_RC_LOWPASS] = {"RC Low Pass", "LP", "RC low-pass filter (fc=1.6kHz)", TG_FILTERS},
    [CIRCUIT_RC_HIGHPASS] = {"RC High Pass", "HP", "RC high-pass filter (fc=1.6kHz)", TG_FILTERS},
    [CIRCUIT_RL_LOWPASS] = {"RL Low Pass", "RL-LP", "RL low-pass filter", TG_FILTERS},
    [CIRCUIT_RL_HIGHPASS] = {"RL High Pass", "RL-HP", "RL high-pass filter", TG_FILTERS},
    [CIRCUIT_VOLTAGE_DIVIDER] = {"Voltage Divider", "Div", "Resistive voltage divider (1:1)", TG_BASICS},
    [CIRCUIT_INVERTING_AMP] = {"Inverting Amp", "Inv", "Inverting op-amp (gain=-10)", TG_OPAMPS},
    [CIRCUIT_NONINVERTING_AMP] = {"Non-Inv Amp", "NonI", "Non-inverting op-amp (gain=11)", TG_OPAMPS},
    [CIRCUIT_VOLTAGE_FOLLOWER] = {"Voltage Follower", "Fol", "Unity gain buffer", TG_OPAMPS},
    [CIRCUIT_HALFWAVE_RECT] = {"Half-Wave Rect", "HW", "Half-wave rectifier", TG_POWER_SUPPLY},
    [CIRCUIT_LED_WITH_RESISTOR] = {"LED + Resistor", "LED", "LED with current limiting resistor", TG_BASICS},
    // Transistor amplifiers
    [CIRCUIT_COMMON_EMITTER] = {"Common Emitter", "CE", "BJT common-emitter amplifier", TG_TRANSISTORS},
    [CIRCUIT_COMMON_SOURCE] = {"Common Source", "CS", "MOSFET common-source amplifier", TG_TRANSISTORS},
    [CIRCUIT_COMMON_DRAIN] = {"Source Follower", "SF", "MOSFET source follower (common-drain)", TG_TRANSISTORS},
    [CIRCUIT_MULTISTAGE_AMP] = {"Two-Stage Amp", "2Stg", "Two-stage BJT amplifier", TG_TRANSISTORS},
    // Additional transistor circuits
    [CIRCUIT_DIFFERENTIAL_PAIR] = {"Differential Pair", "Diff", "BJT differential amplifier", TG_TRANSISTORS},
    [CIRCUIT_CURRENT_MIRROR] = {"Current Mirror", "CMir", "BJT current mirror", TG_TRANSISTORS},
    [CIRCUIT_PUSH_PULL] = {"Push-Pull", "PP", "Complementary push-pull output stage", TG_TRANSISTORS},
    [CIRCUIT_CMOS_INVERTER] = {"CMOS Inverter", "CMOS", "CMOS logic inverter", TG_DIGITAL},
    // Additional op-amp circuits
    [CIRCUIT_INTEGRATOR] = {"Integrator", "Int", "Op-amp integrator circuit", TG_OPAMPS},
    [CIRCUIT_DIFFERENTIATOR] = {"Differentiator", "Dif", "Op-amp differentiator circuit", TG_OPAMPS},
    [CIRCUIT_SUMMING_AMP] = {"Summing Amp", "Sum", "Inverting summing amplifier", TG_OPAMPS},
    [CIRCUIT_COMPARATOR] = {"Comparator", "Cmp", "Op-amp voltage comparator", TG_OPAMPS},
    // Power supply / rectifier circuits
    [CIRCUIT_FULLWAVE_BRIDGE] = {"Bridge Rectifier", "Brdg", "Full-wave bridge rectifier with filter", TG_POWER_SUPPLY},
    [CIRCUIT_CENTERTAP_RECT] = {"Center-Tap Rect", "CTap", "Center-tap transformer rectifier", TG_POWER_SUPPLY},
    [CIRCUIT_AC_DC_SUPPLY] = {"AC-DC Supply", "ACDC", "Complete AC to DC power supply", TG_POWER_SUPPLY},
    [CIRCUIT_AC_DC_AMERICAN] = {"US 120V-12V", "US12", "American 120V/60Hz to 12V DC", TG_POWER_SUPPLY},
    // TI Analog Circuits - Amplifiers
    [CIRCUIT_DIFFERENCE_AMP] = {"Difference Amp", "DifA", "Op-amp difference amplifier (subtractor)", TG_OPAMPS},
    [CIRCUIT_TRANSIMPEDANCE] = {"Transimpedance", "TIA", "Transimpedance amplifier (I to V)", TG_OPAMPS},
    [CIRCUIT_INSTR_AMP] = {"Instr. Amp", "Inst", "Three op-amp instrumentation amplifier", TG_OPAMPS},
    // TI Analog Circuits - Filters
    [CIRCUIT_SALLEN_KEY_LP] = {"Sallen-Key LP", "S-K", "2nd order Sallen-Key low pass filter", TG_FILTERS},
    [CIRCUIT_BANDPASS_ACTIVE] = {"Active Bandpass", "BPF", "Active band pass filter", TG_FILTERS},
    [CIRCUIT_NOTCH_FILTER] = {"Notch Filter", "Notc", "Twin-T 60Hz notch filter", TG_FILTERS},
    // TI Analog Circuits - Signal Sources
    [CIRCUIT_WIEN_OSCILLATOR] = {"Wien Oscillator", "Wien", "Wien bridge sine wave oscillator", TG_OSCILLATORS},
    [CIRCUIT_CURRENT_SOURCE] = {"Current Source", "Isrc", "BJT constant current source", TG_TRANSISTORS},
    // TI Analog Circuits - Comparators/Detection
    [CIRCUIT_WINDOW_COMP] = {"Window Comp", "WCmp", "Window comparator (OV/UV detection)", TG_OPAMPS},
    [CIRCUIT_HYSTERESIS_COMP] = {"Schmitt Trigger", "Schm", "Comparator with hysteresis", TG_OPAMPS},
    // TI Analog Circuits - Power/Voltage
    [CIRCUIT_ZENER_REF] = {"Zener Reference", "Zref", "Zener diode voltage reference", TG_POWER_SUPPLY},
    [CIRCUIT_PRECISION_RECT] = {"Precision Rect", "PRec", "Precision full-wave rectifier", TG_POWER_SUPPLY},
    // Voltage Regulator Circuits
    [CIRCUIT_7805_REG] = {"7805 Regulator", "7805", "7805 fixed 5V regulator with filtering", TG_POWER_SUPPLY},
    [CIRCUIT_LM317_REG] = {"LM317 Adj Reg", "317", "LM317 adjustable regulator with voltage set", TG_POWER_SUPPLY},
    [CIRCUIT_TL431_REF] = {"TL431 Reference", "431", "TL431 precision shunt reference", TG_POWER_SUPPLY},
    // RLC Resonant Circuits
    [CIRCUIT_SERIES_RLC] = {"Series RLC", "sRLC", "Series RLC resonant circuit", TG_BASICS},
    [CIRCUIT_PARALLEL_RLC] = {"Parallel RLC", "pRLC", "Parallel RLC (tank) circuit", TG_BASICS},
    // Measurement & Detection Circuits
    [CIRCUIT_WHEATSTONE] = {"Wheatstone Bridge", "Whst", "Wheatstone bridge measurement circuit", TG_BASICS},
    [CIRCUIT_PEAK_DETECTOR] = {"Peak Detector", "Peak", "Op-amp peak detector circuit", TG_OPAMPS},
    // Signal Processing Circuits
    [CIRCUIT_CLAMPER] = {"Pos Clamper", "Clmp", "Positive clamper (DC restorer)", TG_POWER_SUPPLY},
    [CIRCUIT_PHASE_SHIFT_OSC] = {"Phase Shift Osc", "PhOsc", "RC phase shift oscillator, 6.5 kHz", TG_OSCILLATORS},
    [CIRCUIT_RC_BANDPASS] = {"RC Band-Pass", "RC BP", "Passive RC high-pass into low-pass", TG_FILTERS},
    [CIRCUIT_LC_LOWPASS] = {"LC Low-Pass", "LC LP", "2nd-order LC low-pass with load", TG_FILTERS},
    [CIRCUIT_ZENER_CLIPPER] = {"Zener Clipper", "ZClip", "Back-to-back zeners limit the swing", TG_POWER_SUPPLY},
    [CIRCUIT_VOLTAGE_DOUBLER] = {"Voltage Doubler", "Dblr", "Villard/Greinacher diode-capacitor doubler", TG_POWER_SUPPLY},
    [CIRCUIT_RELAXATION_OSC] = {"Relaxation Osc", "RelOsc", "Op-amp Schmitt + RC relaxation oscillator", TG_OSCILLATORS},
    [CIRCUIT_HALFWAVE_FILTERED] = {"HW Rect + Cap", "HW+C", "Half-wave rectifier with smoothing capacitor", TG_POWER_SUPPLY},
    [CIRCUIT_HV_345_LINE] = {"345 kV Line", "345kV", "100-mile 345 kV line, 600 MW load (per-phase)", TG_POWER_SYSTEMS},
    [CIRCUIT_HV_138_LINE_VAR] = {"138 kV Line + VAR", "138kV", "30-mile 138 kV line, lagging load, switchable cap bank", TG_POWER_SYSTEMS},
    [CIRCUIT_MV_FEEDER] = {"12.47 kV Feeder", "Feedr", "5-mile distribution feeder, 1 MW per phase", TG_POWER_SYSTEMS},
    [CIRCUIT_POLE_XFMR] = {"Pole Xfmr 120/240", "Pole", "7.2 kV to 240 V service transformer with a house load", TG_POWER_SYSTEMS},
    [CIRCUIT_GEN_GSU] = {"Generator + GSU", "GenSU", "18 kV generator, step-up to 345 kV, 600 MW", TG_POWER_SYSTEMS},
    [CIRCUIT_GRID_CHAIN] = {"Grid: 18 kV to 240 V", "Grid", "Generator to house through every voltage level", TG_POWER_SYSTEMS},
    [CIRCUIT_FERRANTI_LINE] = {"Ferranti (open line)", "Ferr", "200-mile 345 kV pi line, open end, switchable reactor", TG_POWER_SYSTEMS},
    [CIRCUIT_LINE_MODEL_LADDER] = {"Line Model Ladder", "Ladder", "Same line as R, R-L and pi: compare the load buses", TG_POWER_SYSTEMS},
    [CIRCUIT_DC_LINE_DROP] = {"Line Drop Basics", "Drop", "Battery, wire resistance, load: the simplest voltage drop", TG_BASICS},
    [CIRCUIT_PC_OVERCURRENT] = {"CT + 50/51 Overcurrent", "50/51", "CT 600:5, burden, rectify-hold, pickup comparator; pulsed fault", TG_POWER_SYSTEMS},
    [CIRCUIT_PC_DIFFERENTIAL] = {"87 Line Differential", "87L", "Two CTs in opposition: internal fault trips, through fault does not", TG_POWER_SYSTEMS},
    [CIRCUIT_PC_DISTANCE] = {"21 Distance Zone 1", "21Z1", "Replica impedance vs VT voltage: reach = 80 % of the line", TG_POWER_SYSTEMS},
    [CIRCUIT_PC_BREAKER_FAIL] = {"50BF Breaker Failure", "50BF", "TRIP AND current-present starts a 150 ms timer -> BFT", TG_POWER_SYSTEMS},
    [CIRCUIT_SIL_LOADING] = {"SIL Loading", "SIL", "200 mi 345 kV line at surge impedance load: flat voltage", TG_POWER_SYSTEMS},
    [CIRCUIT_SERIES_COMP] = {"Series Compensation", "SerC", "50 % series capacitor restores the voltage at 2 x SIL", TG_POWER_SYSTEMS},
    [CIRCUIT_HV_765_LINE] = {"765 kV Line (AEP)", "765kV", "300 mi six-bundle EHV line at ~2300 MW", TG_POWER_SYSTEMS},
    [CIRCUIT_3PH_Y_BALANCED] = {"3-Phase Y Balanced", "3phY", "Three 120-degree sources, Y load: neutral carries nothing", TG_POWER_SYSTEMS},
    [CIRCUIT_3PH_UNBALANCED] = {"3-Phase Unbalanced", "3phUn", "Unequal Y loads: neutral current and neutral shift", TG_POWER_SYSTEMS},
    [CIRCUIT_3PH_345_LINE] = {"3-Phase 345 kV Line", "3ph345", "Three per-phase lines from the 345 kV example", TG_POWER_SYSTEMS},
    [CIRCUIT_3PH_RECTIFIER] = {"3-Phase 6-Pulse Rect", "6Pulse", "Three-phase diode bridge: 360 Hz ripple, 1.35 x V_LL", TG_POWER_SYSTEMS},
    [CIRCUIT_SCHMITT_BISTABLE] = {"Bistable (Schmitt)", "Schmit", "Inverting op-amp bistable: +/-7.5 V thresholds, hysteresis loop", TG_OSCILLATORS},
    [CIRCUIT_TRI_SQUARE_GEN] = {"Triangle/Square Gen", "TriSq", "Bistable + integrator: 5 kHz triangle and square", TG_OSCILLATORS},
    [CIRCUIT_FUNCTION_GEN] = {"Function Generator", "FuncGn", "Triangle -> 3-breakpoint diode shaper -> sine; R sets f, thresholds set A", TG_OSCILLATORS},
    [CIRCUIT_COLPITTS] = {"Colpitts (MOSFET)", "Colpit", "LC tank C1-C2 capacitive divider, 712 kHz", TG_OSCILLATORS},
    [CIRCUIT_RING_OSC] = {"Ring Oscillator", "Ring", "Five inverters with RC delay stages, ~145 kHz", TG_OSCILLATORS},
    [CIRCUIT_HARTLEY] = {"Hartley (MOSFET)", "Hartly", "Tapped-inductor tank L1 + L2 with C: 503 kHz", TG_OSCILLATORS},
    [CIRCUIT_CLAPP] = {"Clapp (MOSFET)", "Clapp", "Colpitts with a small series cap setting f: 1.744 MHz", TG_OSCILLATORS},
    [CIRCUIT_THEVENIN] = {"Thevenin Equivalent", "Thev", "Divider + series R seen by a load: Vth 6 V, Rth 2.2 k", TG_BASICS},
    [CIRCUIT_SUPERPOSITION] = {"Superposition", "Super", "Two voltage sources + a current source: responses add", TG_BASICS},
    [CIRCUIT_RC_STEP] = {"RC Step Response", "RCstp", "63 % at one time constant, 10-90 % rise = 2.2 tau", TG_TRANSIENTS},
    [CIRCUIT_RL_STEP] = {"RL Step Response", "RLstp", "Inductor current rises with tau = L/R", TG_TRANSIENTS},
    [CIRCUIT_RLC_RING] = {"RLC Step (Ringing)", "RLCst", "Underdamped series RLC: 90 % overshoot, 199 us period", TG_TRANSIENTS},
    [CIRCUIT_RLC_DAMPING] = {"RLC Damping Ladder", "Damp", "Same L, C with R = 20 / 632 / 2000: under, critical, over", TG_TRANSIENTS},
    [CIRCUIT_OPAMP_SAT] = {"Op-Amp Saturation", "Sat", "Gain -10 clips at the rails; the virtual short is lost", TG_OPAMPS},
    [CIRCUIT_SINGLE_TUNED_AMP] = {"Single-Tuned Amplifier", "Tuned", "CE stage with an LC tank load: gain peaks at f0 = 100 kHz", TG_TRANSISTORS},
    [CIRCUIT_COMMON_BASE] = {"Common Base", "CB", "Non-inverting, low input resistance, gain g_m R_C", TG_TRANSISTORS},
    [CIRCUIT_DARLINGTON] = {"Darlington Follower", "Darl", "Input resistance grows by beta^2: a 100k source still drives 100 ohm", TG_TRANSISTORS},
    [CIRCUIT_SR_LATCH] = {"SR Latch (NOR)", "SRlat", "Cross-coupled NOR gates remember S and R pulses", TG_DIGITAL},
    [CIRCUIT_POWER_PLANT] = {"Power Plant (3-phase)", "Plant", "3-phase generator, GSU bank, breakers, 345 kV line, load", TG_POWER_SYSTEMS},
    [CIRCUIT_SUBSTATION] = {"Transmission Substation", "Substn", "345 kV lines, breakers, 345/138 autos, feeders, cap banks", TG_POWER_SYSTEMS},
    [CIRCUIT_IO_PUSH_PULL] = {"Push-Pull Output", "PPout", "CMOS totem-pole GPIO: PMOS sources, NMOS sinks, 1 MHz into 20 pF", TG_IC_IO},
    [CIRCUIT_IO_OPEN_DRAIN] = {"Open-Drain + Pull-up", "OD", "Pin only pulls low; 4.7k pull-up makes the slow RC rise", TG_IC_IO},
    [CIRCUIT_IO_OPEN_COLLECTOR] = {"Open-Collector Level Shift", "OC", "3.3 V logic drives a 5 V line through an NPN (inverting)", TG_IC_IO},
    [CIRCUIT_IO_I2C_BUS] = {"I2C Bus (wired-AND)", "I2C", "Master and slave open-drain on one SDA, 4.7k / 200 pF", TG_IC_IO},
    [CIRCUIT_IO_I2C_LEVEL] = {"I2C Level Shifter", "I2Clv", "One NMOS, gate at 3.3 V, pull-ups both sides: 3.3 V <-> 5 V", TG_IC_IO},
    [CIRCUIT_IO_INPUT_DEBOUNCE] = {"GPIO Input + Debounce", "Btn", "Pull-up, button to ground, RC debounce, inverter", TG_IC_IO},
    [CIRCUIT_IO_LOW_SIDE] = {"Low-side Switch + Flyback", "LoSw", "NMOS sinks a relay coil; flyback diode clamps the spike", TG_IC_IO},
    [CIRCUIT_IO_HIGH_SIDE] = {"High-side PMOS Switch", "HiSw", "3.3 V logic -> NPN -> PMOS gate: load switched from the 12 V rail", TG_IC_IO},
    [CIRCUIT_IO_SPI] = {"SPI Lines", "SPI", "SCLK 10 MHz / MOSI 5 MHz, 33 ohm series termination, 200 pF cable", TG_IC_IO},
    [CIRCUIT_IO_UART] = {"UART 5 V <-> 3.3 V", "UART", "Divider one way, direct the other way (TTL V_IH = 2 V)", TG_IC_IO},
    [CIRCUIT_IO_RS485] = {"RS-485 Differential Link", "RS485", "A/B antiphase, 120 ohm both ends, common-mode noise rejected", TG_IC_IO},
    [CIRCUIT_IO_SPMI] = {"SPMI Bus (1.8 V)", "SPMI", "MIPI two-wire: 1.8 V SCLK 5 MHz + SDATA, 33 ohm into 15 pF", TG_IC_IO},
    [CIRCUIT_TX_69KV] = {"69 kV Subtransmission", "69kV", "AEP Texas 69 kV: 20 mi 336 ACSR into 20 MVA at 0.95 pf", TG_POWER_SYSTEMS},
    [CIRCUIT_TX_LADDER] = {"Texas Voltage Ladder", "TXLad", "345 / 138 / 69 / 12.47 kV and the 240 V service in one canvas", TG_POWER_SYSTEMS},
    [CIRCUIT_TX_WIND] = {"CREZ Wind Collector", "Wind", "34.5 kV strings -> collector -> 345 kV GSU -> ERCOT grid", TG_POWER_SYSTEMS},
    [CIRCUIT_TX_PLANT] = {"13.8 kV Industrial Service", "13k8", "13.8/4.16 kV plant transformer, motor bus, 480 V shop", TG_POWER_SYSTEMS},
    [CIRCUIT_RES_SERVICE] = {"240/120 V Service", "Split", "Centre-tapped pole transformer, unbalanced legs, neutral", TG_BUILDING},
    [CIRCUIT_RES_BRANCH] = {"120 V Branch Circuits", "Branch", "#14 vs #10, 100 ft, 12 A: the NEC 3 % voltage drop", TG_BUILDING},
    [CIRCUIT_RES_ACSTART] = {"AC Compressor Start", "ACstart", "LRA 104 A on a weak service: a 7 % flicker dip", TG_BUILDING},
    [CIRCUIT_RES_SOLAR] = {"Rooftop Solar Backfeed", "Solar", "7.6 kW export raises the PCC (IEEE 1547 / C84.1)", TG_BUILDING},
    [CIRCUIT_COM_480Y] = {"480Y/277 V Service", "480Y", "3-phase 30 hp motor plus 277 V lighting", TG_BUILDING},
    [CIRCUIT_COM_208Y] = {"208Y/120 V Panel", "208Y", "Unbalanced 20/12/6 A and the shared neutral (NEC 220.61)", TG_BUILDING},
    [CIRCUIT_COM_PFC] = {"Power Factor Correction", "PFC", "0.75 -> 0.95 pf with a switched 478 uF bank", TG_BUILDING},
    [CIRCUIT_COM_ATS] = {"Standby Generator Transfer", "ATS", "Utility drops, the generator picks the load up (NEC 700)", TG_BUILDING},
    [CIRCUIT_GS_N1] = {"N-1 Contingency", "N-1", "Two 345 kV circuits: open one and watch the P0 envelope break", TG_GRID_STD},
    [CIRCUIT_GS_IBR] = {"IBR Ride-Through", "IBR", "PRC-029-1 / NOGRR-245: a 150 ms fault at the POI", TG_GRID_STD},
    [CIRCUIT_GS_BOLD] = {"AEP BOLD vs Conventional", "BOLD", "Compact phasing lowers Zc and raises SIL by 62 %", TG_GRID_STD},
    [CIRCUIT_GS_DERATE] = {"Extreme Temperature Derating", "Derate", "TPL-008-1: conductor R rises with the Tmp slider", TG_GRID_STD},
    [CIRCUIT_GS_FACRATE] = {"Facility Rating (limiting element)", "FacRt", "FAC-008-5: the CT, not the conductor, sets the rating", TG_GRID_STD},
    [CIRCUIT_GS_KRON] = {"Kron Reduction (Y to delta)", "Kron", "Eliminating an interior bus leaves the boundary identical", TG_GRID_STD},
    [CIRCUIT_GS_RX] = {"R/X Ratio and Decoupling", "R/X", "Why fast decoupled power flow diverges on feeders", TG_GRID_STD},
    [CIRCUIT_GS_GOVERNOR] = {"Governor Droop & Swing Equation", "Gov", "BAL-001-TRE-2 frequency nadir on an op-amp patch", TG_GRID_STD},
    [CIRCUIT_GS_PIDS] = {"Supervised Alarm Loop", "PIDS", "CIP-014-2: four states on one pair into the RTU", TG_GRID_STD},
    [CIRCUIT_MOS_IDVGS] = {"MOSFET Transfer Curves", "IdVgs", "One gate ramp, three devices: Vth and kn compared", TG_TRANSISTORS},
    [CIRCUIT_MOS_IDVDS] = {"MOSFET Output Curves", "IdVds", "Drain sweep at three gate voltages: triode to saturation", TG_TRANSISTORS},
    [CIRCUIT_MOS_TUNED] = {"MOSFET Tuned Amplifier", "MTund", "Common-source stage with the same 100 kHz LC tank", TG_TRANSISTORS},
    [CIRCUIT_MOS_CG] = {"Common Gate (MOSFET)", "CG", "Signal into the source, output in phase, low R_in", TG_TRANSISTORS},
    [CIRCUIT_MOS_CASCODE] = {"Cascode (MOSFET)", "Casc", "CS under CG: high gain, almost no Miller effect", TG_TRANSISTORS},
    [CIRCUIT_MOS_DIFF] = {"MOSFET Differential Pair", "MDiff", "Tail resistor sets the current, gates steer it", TG_TRANSISTORS},
    [CIRCUIT_MOS_MIRROR] = {"MOSFET Current Mirror", "MMirr", "Diode-connected reference copied by a matched device", TG_TRANSISTORS},
    [CIRCUIT_CMOS_INV] = {"CMOS Inverter (VTC)", "CMOSi", "Sweep the gates and read the transfer characteristic", TG_DIGITAL},
    [CIRCUIT_CMOS_NAND] = {"CMOS NAND (transistor level)", "CMOSn", "PMOS in parallel, NMOS in series", TG_DIGITAL},
    [CIRCUIT_CMOS_TGATE] = {"Transmission Gate", "TGate", "Complementary pair vs a lone NMOS pass transistor", TG_DIGITAL},
    [CIRCUIT_XY_LISSAJOUS] = {"Lissajous Figures", "Lissa", "Two sines into X-Y: the figure counts the frequency ratio", TG_BASICS},
    [CIRCUIT_XY_PLOTTER] = {"X-Y Plotter (upload)", "XYplt", "Replay a file of coordinates through two arb sources", TG_BASICS},
    [CIRCUIT_HW_BUCK] = {"Buck Converter", "Buck", "12 V input at 100 kHz, 6 V ideal and about 5.44 V simulated", TG_HARDWARE},
    [CIRCUIT_HW_BOOST] = {"Boost Converter", "Boost", "Vout = Vin/(1-D): 5 V to 10 V", TG_HARDWARE},
    [CIRCUIT_HW_BUCKBOOST] = {"Buck-Boost Converter", "BuckB", "Inverted output, above or below the input", TG_HARDWARE},
    [CIRCUIT_HW_CUK] = {"Cuk Converter", "Cuk", "Capacitive transfer: both currents continuous", TG_HARDWARE},
    [CIRCUIT_HW_INTERLEAVED] = {"Two-Phase Interleaved Buck", "2Ph", "180 deg phases cancel ripple (the CLVR idea)", TG_HARDWARE},
    [CIRCUIT_HW_PDN] = {"Power Delivery Network", "PDN", "Bulk, ceramic and plane inductance against a load step", TG_HARDWARE},
    [CIRCUIT_HW_CAPS] = {"Input vs Output Capacitance", "Ccomp", "Same cap, two places, very different result", TG_HARDWARE},
    [CIRCUIT_HW_MATCH] = {"Impedance Matching", "Zmatch", "5 / 50 / 500 ohm on a 50 ohm source", TG_HARDWARE},
    [CIRCUIT_HW_REFLECT] = {"Signal Reflections", "Refl", "50 ohm, 400 ns line, terminated or not", TG_HARDWARE},
    [CIRCUIT_HW_LOOP] = {"Loop Stability & Phase Margin", "Loop", "The same stage with and without compensation", TG_HARDWARE},
    [CIRCUIT_HW_CCM_DCM] = {"CCM vs DCM", "CCMDCM", "Same duty, two loads: continuous and discontinuous", TG_HARDWARE},
    [CIRCUIT_ID_SOURCE] = {"Ideal vs Real Source", "IdSrc", "Internal resistance: the terminal voltage sags", TG_IDEAL},
    [CIRCUIT_ID_DIODE] = {"Ideal vs Real Diode", "IdDio", "0.7 V brick wall against the Shockley knee", TG_IDEAL},
    [CIRCUIT_ID_CAP] = {"Ideal vs Real Capacitor", "IdCap", "ESR turns the ripple triangle into a square step", TG_IDEAL},
    [CIRCUIT_ID_IND] = {"Ideal vs Real Inductor", "IdInd", "Winding resistance damps the ring", TG_IDEAL},
    [CIRCUIT_ID_OPAMP] = {"Ideal vs Real Op-Amp", "IdOA", "Gain-bandwidth and slew rate against infinity", TG_IDEAL},
    [CIRCUIT_ID_BJT] = {"Ideal vs Real BJT", "IdBJT", "The Early effect moves the operating point", TG_IDEAL},
    [CIRCUIT_ID_MOSFET] = {"Ideal vs Real MOSFET", "IdMOS", "Channel-length modulation is not a rounding error", TG_IDEAL},
    [CIRCUIT_ID_OPAMP_ERR] = {"Op-Amp Error Sources", "OAerr", "Offset and bias current at DC, and how to cancel them", TG_IDEAL},
    [CIRCUIT_PARTS_MOSFET] = {"Named Parts: MOSFET Switches", "Parts", "2N7000 / 2N7002 / IRF540N doing the same job", TG_IDEAL},
    [CIRCUIT_CAP_DCBIAS] = {"Ceramic DC Bias", "Cbias", "The same 10 uF X5R at 0, 2 and 5 V of bias", TG_IDEAL},
    [CIRCUIT_NE555_ASTABLE] = {"555 Astable", "555", "The 555 as a block, built from its own comparators and latch", TG_OSCILLATORS},
    [CIRCUIT_PIERCE] = {"Pierce Crystal Oscillator", "Pierce", "A real quartz model: it only oscillates between fs and fp", TG_OSCILLATORS},
    [CIRCUIT_IV_PROBE_COMP] = {"Probe Compensation", "PrbCmp", "Under, correct and over, on the same 1 kHz square", TG_IV_MEAS},
    [CIRCUIT_IV_PROBE_LOADING] = {"Probe Loading (1x vs 10x)", "PrbLd", "The probe is part of the circuit you are measuring", TG_IV_MEAS},
    [CIRCUIT_IV_GROUND_LEAD] = {"Ground Lead Ringing", "GndLd", "6 inch clip vs spring tip: 119 MHz of ring that is not real", TG_IV_MEAS},
    [CIRCUIT_IV_SCOPE_INPUT_Z] = {"Scope Input: 1 M vs 50 ohm", "InpZ", "The unterminated cable reads twice the amplitude", TG_IV_MEAS},
    [CIRCUIT_IV_AC_COUPLING] = {"AC Coupling: 200 mV on 12 V", "ACcpl", "Finding ripple you cannot see at 5 V/div", TG_IV_MEAS},
    [CIRCUIT_IV_SHUNT_SENSE] = {"Current Sense: High vs Low Side", "Isense", "Burden voltage, ground lift and common mode", TG_IV_MEAS},
    [CIRCUIT_IV_KELVIN] = {"4-Wire (Kelvin) Sensing", "Kelvin", "10 mohm read as 110 mohm, and how to fix it", TG_IV_MEAS},
    [CIRCUIT_IV_BUCK_NODES] = {"Discrete Buck, Node by Node", "BuckN", "Real PMOS and gate drive: what every node does", TG_IV_POWER},
    [CIRCUIT_IV_LDO_VS_BUCK] = {"LDO vs Switcher", "LDOsw", "12 V to 5 V at 1 A: 7 W of heat, or 0.5 W", TG_IV_POWER},
    [CIRCUIT_IV_BOOTSTRAP] = {"Bootstrap High-Side Drive", "Boot", "Why an N-channel high side cannot run at 100 %", TG_IV_POWER},
    [CIRCUIT_IV_TERMINATION] = {"Termination: none / series / parallel", "Term", "One line, three ways of ending it", TG_IV_SI},
    [CIRCUIT_IV_PULLUP_SIZING] = {"Pull-up Sizing", "PullUp", "10k / 4.7k / 1k against 400 pF of bus", TG_IV_SI},
    [CIRCUIT_IV_GROUND_BOUNCE] = {"Ground Bounce", "Bounce", "A shared return lifts a quiet pin by a volt", TG_IV_SI},
    [CIRCUIT_IV_CROSSTALK] = {"Crosstalk", "Xtalk", "Same coupled charge, two victim impedances", TG_IV_SI},
    [CIRCUIT_IV_ESD_CLAMP] = {"ESD Clamp Diodes", "ESD", "6 V into a 3.3 V pin, through 1 k and through 220 k", TG_IV_SI},
    [CIRCUIT_IV_CAP_ENERGY] = {"The Two-Capacitor Problem", "CapE", "Half the energy leaves, whatever the resistance", TG_IV_FUND},
    [CIRCUIT_IV_MILLER] = {"The Miller Effect", "Miller", "10 pF of C_gd becomes 130 pF at the input", TG_IV_FUND},
    [CIRCUIT_IV_SWITCH_CHOICE] = {"BJT or MOSFET as a Switch", "SwSel", "V_CE(sat) against R_DS(on), and what each costs", TG_IV_FUND},
    [CIRCUIT_IV_INRUSH] = {"Hot-Plug Inrush", "Inrush", "An empty capacitor is a short circuit", TG_IV_FUND},
    [CIRCUIT_TLINE_REAL] = {"Transmission Line (real delay)", "TLdly", "One 5 ns cable, three terminations, actual propagation", TG_HARDWARE},
    [CIRCUIT_SEVENSEG_TEST] = {"7-Segment Segment Test", "7Seg", "Every segment on its own switch", TG_DIGITAL},
    [CIRCUIT_WIRELESS_LINK] = {"Wireless Link (TX/RX)", "Wless", "Antenna pair on a shared channel, 50 ohm both ends", TG_IC_IO},
    [CIRCUIT_BCD_COUNTER] = {"BCD Counter to 7-Segment", "Count", "Clock, decade counter, decoder, digit", TG_DIGITAL},
    [CIRCUIT_DIGITAL_CLOCK] = {"Digital Clock (HH:MM:SS)", "Clock", "Six digits, carry chained, reset at 24", TG_DIGITAL},
    [CIRCUIT_HEX_COUNTER] = {"Hex and BCD Displays", "Hex", "Counting 0 to F on three kinds of digit", TG_DIGITAL},
    [CIRCUIT_BMI_ELOAD_CC] = {"E-Load: Constant Current Sink", "ELoad", "1 A out of a cell, set by a reference and one resistor", TG_BMI},
    [CIRCUIT_BMI_ELOAD_CR] = {"E-Load: Constant Resistance", "ELoadCR", "The same sink, with a reference that tracks the cell", TG_BMI},
    [CIRCUIT_BMI_ELOAD_CV] = {"E-Load: Constant Voltage", "ELoadCV", "Holds the terminal at a set voltage and takes what flows", TG_BMI},
    [CIRCUIT_BMI_THERMAL_CUTOUT] = {"BMI: NTC Thermal Cutout", "ThermCut", "An NTC divider against a reference - drag the Tmp slider", TG_BMI},
    [CIRCUIT_BMI_SUPERCAP] = {"BMI: Supercap Cell Simulator", "SupCap", "A supercapacitor standing in for a cell under charge", TG_BMI},
    [CIRCUIT_BMI_CHARGER_CC] = {"LiPo Charger: CC Stage", "ChgCC", "1.1 A into the cell, high-side PMOS, sensed in the return", TG_BMI},
    [CIRCUIT_BMI_CHARGER_CV] = {"LiPo Charger: CV Stage", "ChgCV", "4.2 V from two cascaded LM317s, 200 mA", TG_BMI},
    [CIRCUIT_BMI_INSTRUMENT] = {"BMI: Full Instrument", "BMI", "The window comparator, the enable and the pass device", TG_BMI},
    [CIRCUIT_BMI_CC_OUTPUT] = {"BMI: CC Output (LM317 current source)", "CCout", "One resistor round an LM317 makes a current source", TG_BMI},
    [CIRCUIT_BMI_OCP] = {"BMI: Over-current Trip", "OCP", "Sense, threshold, relay - and the load goes away", TG_BMI},
    [CIRCUIT_BATT_PACKS] = {"Battery Packs: 1S to 4S", "Packs",
        "The same LiPo cell wired one, two, three and four deep", TG_BMI},
    [CIRCUIT_BATT_CRATE] = {"Battery: 25C vs 100C", "C-rate",
        "Two packs a catalogue calls identical, into the same load", TG_BMI},
    [CIRCUIT_BATT_LEAD_STAGES] = {"Lead-Acid: Bulk, Absorption, Float", "3Stage",
        "The three stages of a lead-acid charger, and what each one does", TG_BMI},
    [CIRCUIT_EE_STRAIN_BRIDGE] = {"Strain Gauge Bridge", "Strain",
        "350 ohm bridge, one active gauge, and 12.4 mV out of 5 V", TG_SENSORS},
    [CIRCUIT_EE_EMITTER_FOLLOWER] = {"Emitter Follower", "EmFol",
        "Gain 0.98, not 1: the r_e a follower cannot get rid of", TG_TRANSISTORS},
    [CIRCUIT_EE_MOS_CASCODE] = {"Cascode Current Mirror", "Cascode",
        "Same 200 uA reference twice: +0.18 % of mirror error against -0.04 %", TG_TRANSISTORS},
    [CIRCUIT_EE_TC_CJC] = {"Thermocouple: Cold Junction", "TC-CJC",
        "40 uV/degC measures a difference: 275 degC of it, until CJC adds the 25", TG_SENSORS},
    [CIRCUIT_EE_DAC_R2R] = {"R-2R Ladder DAC", "R2R",
        "Code 1010 into 10k/20k rungs: every node halves, and out is 3.125 V", TG_DATACONV},
    [CIRCUIT_EE_DAC_STRING] = {"String DAC: DNL and INL", "StrDAC",
        "One tap resistor 1.5k instead of 1k - a 1.33 LSB step and 138.9 mV of INL", TG_DATACONV},
    [CIRCUIT_BATT_CHEMISTRIES] = {"Battery Chemistries Compared", "Chem",
        "Alkaline, NiMH, LiFePO4 and Li-ion into the same load", TG_BMI},
    [CIRCUIT_BATT_CHARGING] = {"Charging by Chemistry", "Charge",
        "The voltage each chemistry has to be charged to, and the taper", TG_BMI},
    [CIRCUIT_MCU_BLINK] = {"Blink (programmable block)", "Blink",
        "Arduino-style code driving an LED, solved with the circuit", TG_DIGITAL},
    [CIRCUIT_BMI_RAIL] = {"BMI: Switching Rail (MC34063)", "Rail", "A divider sets the output, not a duty cycle", TG_BMI},






    [CIRCUIT_TESLA_COIL] = {"Tesla Coil", "Tesla", "Spark-gap Tesla coil, 4x13 in toroid, streamer to a rod", TG_HIGH_VOLTAGE},
    [CIRCUIT_TESLA_COIL_BIG] = {"Tesla Coil (big top)", "TeslaB", "Retuned for an 8x24 in toroid: more energy, longer arc", TG_HIGH_VOLTAGE},
    [CIRCUIT_TESLA_COIL_DETUNED] = {"Tesla Coil (detuned)", "TeslaX", "Big toroid but the primary was not retuned: weak output", TG_HIGH_VOLTAGE},



};

const CircuitTemplateInfo *circuit_template_get_info(CircuitTemplateType type) {
    if (type < 0 || type >= CIRCUIT_TYPE_COUNT) {
        return &template_info[CIRCUIT_NONE];
    }
    return &template_info[type];
}

// Helper to create and add a component
/* Defined further down with the other layout helpers; the amplifier builders above the
   definition need it, so it is declared here. */
static void cap_output_load(Circuit *circuit, Component *cap, double r_load);

static Component *add_comp(Circuit *circuit, ComponentType type, float x, float y, int rotation) {
    Component *comp = component_create(type, x, y);
    if (!comp) return NULL;
    comp->rotation = rotation;
    circuit_add_component(circuit, comp);
    return comp;
}

// Helper to connect two component terminals with L-shaped orthogonal wires
// Routes: horizontal first (x1 to x2), then vertical (y1 to y2)
// This ensures all wires are strictly horizontal or vertical (no diagonals)
static void connect_terminals(Circuit *circuit, Component *c1, int t1, Component *c2, int t2) {
    float x1, y1, x2, y2;
    component_get_terminal_pos(c1, t1, &x1, &y1);
    component_get_terminal_pos(c2, t2, &x2, &y2);

    int n1 = circuit_find_or_create_node(circuit, x1, y1, 5.0f);
    int n2 = circuit_find_or_create_node(circuit, x2, y2, 5.0f);

    // Update node connections for components
    c1->node_ids[t1] = n1;
    c2->node_ids[t2] = n2;

    if (n1 == n2) return;  // Already same node

    // Check if already aligned (horizontal or vertical)
    float dx = x2 - x1;
    float dy = y2 - y1;
    if (fabsf(dx) < 1.0f || fabsf(dy) < 1.0f) {
        // Already aligned, single wire is orthogonal
        circuit_add_wire(circuit, n1, n2);
    } else {
        // Not aligned - create L-shaped route with corner at (x2, y1)
        // This goes: horizontal from (x1,y1) to (x2,y1), then vertical to (x2,y2)
        int corner = circuit_find_or_create_node(circuit, x2, y1, 5.0f);
        circuit_add_wire(circuit, n1, corner);
        circuit_add_wire(circuit, corner, n2);
    }
}

// Wire two nodes with an orthogonal route: straight if aligned, otherwise an L via (x_b, y_a)
static void wire_ortho(Circuit *circuit, int na, int nb) {
    Node *a = circuit_get_node(circuit, na), *b = circuit_get_node(circuit, nb);
    if (!a || !b || na == nb) { if (a && b && na != nb) circuit_add_wire(circuit, na, nb); return; }
    if (fabsf(a->x - b->x) < 1.0f || fabsf(a->y - b->y) < 1.0f) { circuit_add_wire(circuit, na, nb); return; }
    int corner = circuit_find_or_create_node(circuit, b->x, a->y, 5.0f);
    circuit_add_wire(circuit, na, corner);
    circuit_add_wire(circuit, corner, nb);
}

// Helper to create a node at component terminal
static int create_node_at(Circuit *circuit, Component *comp, int terminal_idx) {
    float x, y;
    component_get_terminal_pos(comp, terminal_idx, &x, &y);
    int node_id = circuit_find_or_create_node(circuit, x, y, 5.0f);
    comp->node_ids[terminal_idx] = node_id;
    return node_id;
}

// Helper to create an L-shaped wire connection via an intermediate point
// This avoids diagonal wires by going horizontal then vertical (or vice versa)
static void wire_L_shape(Circuit *circuit, float x1, float y1, float x2, float y2, bool horiz_first) {
    int node1 = circuit_find_or_create_node(circuit, x1, y1, 5.0f);
    int node2 = circuit_find_or_create_node(circuit, x2, y2, 5.0f);

    if (x1 == x2 || y1 == y2) {
        // Already aligned, just add direct wire
        if (node1 != node2) {
            circuit_add_wire(circuit, node1, node2);
        }
    } else {
        // Create intermediate node for L-shape
        float mid_x, mid_y;
        if (horiz_first) {
            mid_x = x2;
            mid_y = y1;
        } else {
            mid_x = x1;
            mid_y = y2;
        }
        int mid_node = circuit_find_or_create_node(circuit, mid_x, mid_y, 5.0f);

        if (node1 != mid_node) {
            circuit_add_wire(circuit, node1, mid_node);
        }
        if (mid_node != node2) {
            circuit_add_wire(circuit, mid_node, node2);
        }
    }
}

// RC Low Pass Filter: Vin --[R]--+--[C]-- GND
//                                |
//                               Vout
static int place_rc_lowpass(Circuit *circuit, float x, float y) {
    // Layout: horizontal wire at y, source offset so + terminal aligns
    // Source + terminal is at dy=-40, so place source at y+40 to put + at y

    // AC voltage source (offset down so + terminal is at y)
    Component *vsrc = add_comp(circuit, COMP_AC_VOLTAGE, x, y + 40, 0);
    if (!vsrc) return 0;
    vsrc->props.ac_voltage.amplitude = 1.0;
    vsrc->props.ac_voltage.frequency = 1000.0;
    // Frequency sweep 100 Hz -> 20000 Hz (log, 3 s each way, repeating) so the filter's
    // pass/stop behaviour is visible live; the readout under the source shows f.
    vsrc->props.ac_voltage.frequency_sweep.enabled = true;
    vsrc->props.ac_voltage.frequency_sweep.mode = SWEEP_LOG;
    vsrc->props.ac_voltage.frequency_sweep.start_value = 100;
    vsrc->props.ac_voltage.frequency_sweep.end_value = 20000;
    vsrc->props.ac_voltage.frequency_sweep.sweep_time = 3;
    vsrc->props.ac_voltage.frequency_sweep.repeat = true;
    vsrc->props.ac_voltage.frequency_sweep.bidirectional = true;

    // Ground for source (- terminal at y+80, ground terminal at y+100-20=y+80)
    Component *gnd = add_comp(circuit, COMP_GROUND, x, y + 100, 0);

    // Resistor horizontal at y (terminals at x+60 and x+140)
    Component *res = add_comp(circuit, COMP_RESISTOR, x + 100, y, 0);
    res->props.resistor.resistance = 1000.0;

    // Capacitor vertical (rotation 90) - top terminal at y, bottom at y+80
    // With rotation 90, terminals move from (±40, 0) to (0, ±40)
    Component *cap = add_comp(circuit, COMP_CAPACITOR, x + 180, y + 40, 90);
    cap->props.capacitor.capacitance = 100e-9;

    // Ground for capacitor (terminal at y+100-20=y+80, matches cap bottom)
    Component *gnd2 = add_comp(circuit, COMP_GROUND, x + 180, y + 100, 0);

    // Connect source negative to ground
    connect_terminals(circuit, vsrc, 1, gnd, 0);

    // Connect source positive to resistor (both at y)
    connect_terminals(circuit, vsrc, 0, res, 0);

    // Connect resistor to capacitor (output node)
    connect_terminals(circuit, res, 1, cap, 0);

    // Connect capacitor to ground
    connect_terminals(circuit, cap, 1, gnd2, 0);

    return 5;
}

// RC High Pass Filter: Vin --[C]--+--[R]-- GND
//                                 |
//                                Vout
static int place_rc_highpass(Circuit *circuit, float x, float y) {
    // Layout: horizontal wire at y, source offset so + terminal aligns

    // AC voltage source (offset down so + terminal is at y)
    Component *vsrc = add_comp(circuit, COMP_AC_VOLTAGE, x, y + 40, 0);
    if (!vsrc) return 0;
    vsrc->props.ac_voltage.amplitude = 1.0;
    vsrc->props.ac_voltage.frequency = 1000.0;
    // Frequency sweep 100 Hz -> 20000 Hz (log, 3 s each way, repeating) so the filter's
    // pass/stop behaviour is visible live; the readout under the source shows f.
    vsrc->props.ac_voltage.frequency_sweep.enabled = true;
    vsrc->props.ac_voltage.frequency_sweep.mode = SWEEP_LOG;
    vsrc->props.ac_voltage.frequency_sweep.start_value = 100;
    vsrc->props.ac_voltage.frequency_sweep.end_value = 20000;
    vsrc->props.ac_voltage.frequency_sweep.sweep_time = 3;
    vsrc->props.ac_voltage.frequency_sweep.repeat = true;
    vsrc->props.ac_voltage.frequency_sweep.bidirectional = true;

    // Ground for source
    Component *gnd = add_comp(circuit, COMP_GROUND, x, y + 100, 0);

    // Capacitor horizontal at y
    Component *cap = add_comp(circuit, COMP_CAPACITOR, x + 100, y, 0);
    cap->props.capacitor.capacitance = 100e-9;

    // Resistor vertical (rotation 90) - top terminal at y
    Component *res = add_comp(circuit, COMP_RESISTOR, x + 180, y + 40, 90);
    res->props.resistor.resistance = 1000.0;

    // Ground for resistor
    Component *gnd2 = add_comp(circuit, COMP_GROUND, x + 180, y + 100, 0);

    // Connect source negative to ground
    connect_terminals(circuit, vsrc, 1, gnd, 0);

    // Connect source positive to capacitor (both at y)
    connect_terminals(circuit, vsrc, 0, cap, 0);

    // Connect capacitor to resistor (output node)
    connect_terminals(circuit, cap, 1, res, 0);

    // Connect resistor to ground
    connect_terminals(circuit, res, 1, gnd2, 0);

    return 5;
}

// RL Low Pass Filter
static int place_rl_lowpass(Circuit *circuit, float x, float y) {
    // Layout: horizontal wire at y, source offset so + terminal aligns

    // AC voltage source (offset down so + terminal is at y)
    Component *vsrc = add_comp(circuit, COMP_AC_VOLTAGE, x, y + 40, 0);
    if (!vsrc) return 0;
    vsrc->props.ac_voltage.amplitude = 1.0;
    vsrc->props.ac_voltage.frequency = 1000.0;
    // Frequency sweep 100 Hz -> 20000 Hz (log, 3 s each way, repeating) so the filter's
    // pass/stop behaviour is visible live; the readout under the source shows f.
    vsrc->props.ac_voltage.frequency_sweep.enabled = true;
    vsrc->props.ac_voltage.frequency_sweep.mode = SWEEP_LOG;
    vsrc->props.ac_voltage.frequency_sweep.start_value = 100;
    vsrc->props.ac_voltage.frequency_sweep.end_value = 20000;
    vsrc->props.ac_voltage.frequency_sweep.sweep_time = 3;
    vsrc->props.ac_voltage.frequency_sweep.repeat = true;
    vsrc->props.ac_voltage.frequency_sweep.bidirectional = true;

    // Ground for source
    Component *gnd = add_comp(circuit, COMP_GROUND, x, y + 100, 0);

    // Inductor horizontal at y
    Component *ind = add_comp(circuit, COMP_INDUCTOR, x + 100, y, 0);
    ind->props.inductor.inductance = 10e-3;

    // Resistor vertical (rotation 90) - top terminal at y
    Component *res = add_comp(circuit, COMP_RESISTOR, x + 180, y + 40, 90);
    res->props.resistor.resistance = 100.0;

    // Ground for resistor
    Component *gnd2 = add_comp(circuit, COMP_GROUND, x + 180, y + 100, 0);

    connect_terminals(circuit, vsrc, 1, gnd, 0);
    connect_terminals(circuit, vsrc, 0, ind, 0);
    connect_terminals(circuit, ind, 1, res, 0);
    connect_terminals(circuit, res, 1, gnd2, 0);

    return 5;
}

// RL High Pass Filter
static int place_rl_highpass(Circuit *circuit, float x, float y) {
    // Layout: horizontal wire at y, source offset so + terminal aligns

    // AC voltage source (offset down so + terminal is at y)
    Component *vsrc = add_comp(circuit, COMP_AC_VOLTAGE, x, y + 40, 0);
    if (!vsrc) return 0;
    vsrc->props.ac_voltage.amplitude = 1.0;
    vsrc->props.ac_voltage.frequency = 1000.0;
    // Frequency sweep 100 Hz -> 20000 Hz (log, 3 s each way, repeating) so the filter's
    // pass/stop behaviour is visible live; the readout under the source shows f.
    vsrc->props.ac_voltage.frequency_sweep.enabled = true;
    vsrc->props.ac_voltage.frequency_sweep.mode = SWEEP_LOG;
    vsrc->props.ac_voltage.frequency_sweep.start_value = 100;
    vsrc->props.ac_voltage.frequency_sweep.end_value = 20000;
    vsrc->props.ac_voltage.frequency_sweep.sweep_time = 3;
    vsrc->props.ac_voltage.frequency_sweep.repeat = true;
    vsrc->props.ac_voltage.frequency_sweep.bidirectional = true;

    // Ground for source
    Component *gnd = add_comp(circuit, COMP_GROUND, x, y + 100, 0);

    // Resistor horizontal at y
    Component *res = add_comp(circuit, COMP_RESISTOR, x + 100, y, 0);
    res->props.resistor.resistance = 100.0;

    // Inductor vertical (rotation 90) - top terminal at y
    Component *ind = add_comp(circuit, COMP_INDUCTOR, x + 180, y + 40, 90);
    ind->props.inductor.inductance = 10e-3;

    // Ground for inductor
    Component *gnd2 = add_comp(circuit, COMP_GROUND, x + 180, y + 100, 0);

    connect_terminals(circuit, vsrc, 1, gnd, 0);
    connect_terminals(circuit, vsrc, 0, res, 0);
    connect_terminals(circuit, res, 1, ind, 0);
    connect_terminals(circuit, ind, 1, gnd2, 0);

    return 5;
}

// Voltage Divider: Vcc --[R1]--+--[R2]-- GND
//                              |
//                             Vout
static int place_voltage_divider(Circuit *circuit, float x, float y) {
    // Layout: horizontal wire at y, source offset so + terminal aligns

    // DC voltage source (offset down so + terminal is at y)
    Component *vsrc = add_comp(circuit, COMP_DC_VOLTAGE, x, y + 40, 0);
    if (!vsrc) return 0;
    vsrc->props.dc_voltage.voltage = 10.0;

    // Ground for source
    Component *gnd = add_comp(circuit, COMP_GROUND, x, y + 100, 0);

    // R1 horizontal at y
    Component *r1 = add_comp(circuit, COMP_RESISTOR, x + 100, y, 0);
    r1->props.resistor.resistance = 10000.0;

    // R2 vertical (rotation 90) - top terminal at y
    Component *r2 = add_comp(circuit, COMP_RESISTOR, x + 180, y + 40, 90);
    r2->props.resistor.resistance = 10000.0;

    // Ground for R2
    Component *gnd2 = add_comp(circuit, COMP_GROUND, x + 180, y + 100, 0);

    connect_terminals(circuit, vsrc, 1, gnd, 0);
    connect_terminals(circuit, vsrc, 0, r1, 0);
    connect_terminals(circuit, r1, 1, r2, 0);
    connect_terminals(circuit, r2, 1, gnd2, 0);

    return 5;
}

// Inverting Amplifier:
//              +-------- Rf --------+
//              |                    |
// Vin ---[Ri]--+--(-)\              |
//                 (+)/--------+-----+--- Vout
//                  |          |
//                 GND       (output)
//
// Clean orthogonal layout with no diagonal wires
static int place_inverting_amp(Circuit *circuit, float x, float y) {
    // Layout plan (all wires horizontal or vertical):
    // - Source + at y, connects horizontally to Ri
    // - Ri output at junction node, connects to op-amp - input
    // - Rf above, connects junction to output via vertical wires
    // - + input connects down to ground

    // AC voltage source (offset so + terminal is at y)
    Component *vsrc = add_comp(circuit, COMP_AC_VOLTAGE, x, y + 40, 0);
    if (!vsrc) return 0;
    vsrc->props.ac_voltage.amplitude = 0.5;
    vsrc->props.ac_voltage.frequency = 1000.0;

    // Ground for source
    Component *gnd = add_comp(circuit, COMP_GROUND, x, y + 100, 0);

    // Input resistor Ri horizontal at y
    Component *ri = add_comp(circuit, COMP_RESISTOR, x + 80, y, 0);
    ri->props.resistor.resistance = 1000.0;
    // Ri terminals: (x+40, y) and (x+120, y)

    // Op-amp positioned so - input aligns horizontally with Ri output
    // Op-amp - input at (opamp_x - 40, opamp_y - 20)
    // Want - input at (x+160, y), so opamp at (x+200, y+20)
    Component *opamp = add_comp(circuit, COMP_OPAMP, x + 200, y + 20, 0);
    // Op-amp terminals: - at (x+160, y), + at (x+160, y+40), out at (x+240, y+20)

    // Feedback resistor Rf horizontal, above the signal path
    // Place at y-40 so it's above the op-amp
    Component *rf = add_comp(circuit, COMP_RESISTOR, x + 200, y - 40, 0);
    rf->props.resistor.resistance = 10000.0;
    // Rf terminals: (x+160, y-40) and (x+240, y-40)

    // Ground for + input
    Component *gnd2 = add_comp(circuit, COMP_GROUND, x + 160, y + 60, 0);
    // Ground terminal at (x+160, y+40)

    // Connect source negative to ground
    connect_terminals(circuit, vsrc, 1, gnd, 0);

    // Connect source positive to Ri (horizontal at y)
    connect_terminals(circuit, vsrc, 0, ri, 0);

    // Connect Ri output to op-amp - input (horizontal at y)
    // Both at y level, so just connect directly
    connect_terminals(circuit, ri, 1, opamp, 0);

    // The junction node at - input needs to connect to Rf
    // Rf left terminal is at (x+160, y-40), - input is at (x+160, y)
    // This is a vertical connection - perfect!
    float inv_x, inv_y;
    component_get_terminal_pos(opamp, 0, &inv_x, &inv_y);
    float rf_left_x, rf_left_y;
    component_get_terminal_pos(rf, 0, &rf_left_x, &rf_left_y);

    // Create vertical wire from - input up to Rf left
    wire_L_shape(circuit, inv_x, inv_y, rf_left_x, rf_left_y, false);

    // Set Rf node connection
    int inv_node = circuit_find_or_create_node(circuit, inv_x, inv_y, 5.0f);
    rf->node_ids[0] = inv_node;

    // Connect Rf right to output via vertical wire
    // Rf right at (x+240, y-40), output at (x+240, y+20)
    float rf_right_x, rf_right_y;
    component_get_terminal_pos(rf, 1, &rf_right_x, &rf_right_y);
    float out_x, out_y;
    component_get_terminal_pos(opamp, 2, &out_x, &out_y);

    // Vertical wire from Rf right down to output
    wire_L_shape(circuit, rf_right_x, rf_right_y, out_x, out_y, false);

    // Set Rf and opamp output node connection
    int out_node = circuit_find_or_create_node(circuit, out_x, out_y, 5.0f);
    rf->node_ids[1] = out_node;
    opamp->node_ids[2] = out_node;

    // Connect + input to ground (vertical)
    connect_terminals(circuit, opamp, 1, gnd2, 0);

    return 6;
}

// Non-Inverting Amplifier:
//                +-------- Rf --------+
//                |                    |
// Vin -----(+)\  |                    |
//          (-)/--+--------------------+--- Vout
//           |
//          Ri
//           |
//          GND
//
// Clean orthogonal layout with no diagonal wires
static int place_noninverting_amp(Circuit *circuit, float x, float y) {
    // On the flipped symbol the non-inverting pin is above the feedback pin.
    Component *vsrc = add_comp(circuit, COMP_AC_VOLTAGE, x - 60, y + 40, 0);
    if (!vsrc) return 0;
    vsrc->props.ac_voltage.amplitude = 0.5;
    vsrc->props.ac_voltage.frequency = 1000.0;
    // vsrc+ at (x-60, y+0), vsrc- at (x-60, y+80)

    // Ground for source
    Component *gnd = add_comp(circuit, COMP_GROUND, x - 60, y + 100, 0);
    // gnd terminal at (x-60, y+80)

    // Flipped Op-amp: position so + input aligns with vsrc+ Y level (y+0)
    // opamp center at (x+140, y+20) gives: + at (x+100, y+0), - at (x+100, y+40), out at (x+180, y+20)
    Component *opamp = add_comp(circuit, COMP_OPAMP_FLIPPED, x + 140, y + 20, 0);

    // Take the divider down from the inverting pin, clear of the input.
    Component *ri = add_comp(circuit, COMP_RESISTOR, x + 20, y + 140, 90);
    ri->props.resistor.resistance = 1000.0;
    Component *gnd2 = add_comp(circuit, COMP_GROUND, x + 20, y + 220, 0);
    Component *rf = add_comp(circuit, COMP_RESISTOR, x + 140, y + 100, 0);
    rf->props.resistor.resistance = 10000.0;

    connect_terminals(circuit, vsrc, 1, gnd, 0);
    connect_terminals(circuit, vsrc, 0, opamp, 0);
    connect_terminals(circuit, opamp, 1, rf, 0);
    connect_terminals(circuit, rf, 0, ri, 0);
    connect_terminals(circuit, ri, 1, gnd2, 0);
    connect_terminals(circuit, rf, 1, opamp, 2);
    return 6;
}

// Voltage Follower (Unity Gain Buffer):
//                  +-------+
//                  |       |
// Vin --------(+)\ |       |
//             (-)/--+------+--- Vout
//              |
//             GND (source)
//
// Clean orthogonal layout - feedback goes up, over, and down
static int place_voltage_follower(Circuit *circuit, float x, float y) {
    // AC voltage source (offset so + terminal is at y)
    Component *vsrc = add_comp(circuit, COMP_AC_VOLTAGE, x, y + 40, 0);
    if (!vsrc) return 0;
    vsrc->props.ac_voltage.amplitude = 1.0;
    vsrc->props.ac_voltage.frequency = 1000.0;

    // Ground for source
    Component *gnd = add_comp(circuit, COMP_GROUND, x, y + 100, 0);

    // Op-amp positioned so + input aligns with source + terminal
    // Op-amp + input at (opamp_x - 40, opamp_y + 20)
    // Want + input at y, so opamp_y + 20 = y, opamp_y = y - 20
    Component *opamp = add_comp(circuit, COMP_OPAMP, x + 160, y - 20, 0);
    // Op-amp terminals: - at (x+120, y-40), + at (x+120, y), out at (x+200, y-20)

    // Connect source negative to ground
    connect_terminals(circuit, vsrc, 1, gnd, 0);

    // Connect source positive to + input (horizontal at y)
    connect_terminals(circuit, vsrc, 0, opamp, 1);

    // Connect output to - input via L-shaped feedback wire
    // - input at (x+120, y-40), output at (x+200, y-20)
    // Route: output -> up to y-60 -> left to x+120 -> down to - input
    float inv_x, inv_y;
    component_get_terminal_pos(opamp, 0, &inv_x, &inv_y);
    float out_x, out_y;
    component_get_terminal_pos(opamp, 2, &out_x, &out_y);

    // Create feedback path with intermediate nodes (goes above the op-amp)
    float fb_y = y - 60;  // Feedback wire level (above op-amp)

    // Create nodes
    int inv_node = circuit_find_or_create_node(circuit, inv_x, inv_y, 5.0f);
    int out_node = circuit_find_or_create_node(circuit, out_x, out_y, 5.0f);
    int fb_left = circuit_find_or_create_node(circuit, inv_x, fb_y, 5.0f);
    int fb_right = circuit_find_or_create_node(circuit, out_x, fb_y, 5.0f);

    // Wire: - input up to feedback level
    circuit_add_wire(circuit, inv_node, fb_left);
    // Wire: horizontal along feedback level
    circuit_add_wire(circuit, fb_left, fb_right);
    // Wire: feedback level down to output
    circuit_add_wire(circuit, fb_right, out_node);

    // Set node connections
    opamp->node_ids[0] = inv_node;
    opamp->node_ids[2] = out_node;

    return 3;
}

// Half-Wave Rectifier:
// Vin ---[D]---+---[R]--- GND
//              |
//             Vout
static int place_halfwave_rectifier(Circuit *circuit, float x, float y) {
    // Layout: horizontal wire at y, source offset so + terminal aligns

    // AC voltage source (offset down so + terminal is at y)
    Component *vsrc = add_comp(circuit, COMP_AC_VOLTAGE, x, y + 40, 0);
    if (!vsrc) return 0;
    vsrc->props.ac_voltage.amplitude = 5.0;
    vsrc->props.ac_voltage.frequency = 60.0;

    // Ground for source
    Component *gnd = add_comp(circuit, COMP_GROUND, x, y + 100, 0);

    // Diode horizontal at y
    Component *diode = add_comp(circuit, COMP_DIODE, x + 100, y, 0);

    // Load resistor vertical (rotation 90) - top terminal at y
    Component *rload = add_comp(circuit, COMP_RESISTOR, x + 180, y + 40, 90);
    rload->props.resistor.resistance = 1000.0;

    // Ground for load
    Component *gnd2 = add_comp(circuit, COMP_GROUND, x + 180, y + 100, 0);

    // Connect source negative to ground
    connect_terminals(circuit, vsrc, 1, gnd, 0);

    // Connect source positive to diode anode (both at y)
    connect_terminals(circuit, vsrc, 0, diode, 0);

    // Connect diode cathode to load
    connect_terminals(circuit, diode, 1, rload, 0);

    // Connect load to ground
    connect_terminals(circuit, rload, 1, gnd2, 0);

    return 5;
}

// LED with Current Limiting Resistor:
// Vcc ---[R]---[LED]--- GND
static int place_led_with_resistor(Circuit *circuit, float x, float y) {
    // Layout: horizontal wire at y, source offset so + terminal aligns

    // DC voltage source (5V, offset down so + terminal is at y)
    Component *vsrc = add_comp(circuit, COMP_DC_VOLTAGE, x, y + 40, 0);
    if (!vsrc) return 0;
    vsrc->props.dc_voltage.voltage = 5.0;

    // Ground for source
    Component *gnd = add_comp(circuit, COMP_GROUND, x, y + 100, 0);

    // Current limiting resistor horizontal at y (for ~10mA: (5-2)/0.01 = 300 ohm)
    Component *res = add_comp(circuit, COMP_RESISTOR, x + 100, y, 0);
    res->props.resistor.resistance = 330.0;

    // LED horizontal at y
    Component *led = add_comp(circuit, COMP_LED, x + 200, y, 0);

    // Ground for LED - place it below LED cathode
    // LED cathode is at x+240, y, so we need ground there
    // But ground terminal is at dy=-20, so place ground at (x+240, y+20)
    // to connect via short wire, or better: use vertical segment
    // Actually for a clean layout, bend the LED output down to ground
    Component *gnd2 = add_comp(circuit, COMP_GROUND, x + 240, y + 40, 0);

    // Connect source negative to ground
    connect_terminals(circuit, vsrc, 1, gnd, 0);

    // Connect source positive to resistor (both at y)
    connect_terminals(circuit, vsrc, 0, res, 0);

    // Connect resistor to LED anode
    connect_terminals(circuit, res, 1, led, 0);

    // Connect LED cathode to ground
    connect_terminals(circuit, led, 1, gnd2, 0);

    return 5;
}

// Common Emitter Amplifier:
//       Vcc
//        |
//       Rc
//        |
//  Cin --+-- Cout
//        |
//    R1--+--B  NPN  C--+
//        |      E     |
//       R2      |    Re
//        |     GND    |
//       GND          GND
//
static int place_common_emitter(Circuit *circuit, float x, float y) {
    // Common Emitter Amplifier with voltage divider bias
    // Layout designed for clean, non-overlapping wire routing
    //
    //    Vcc+ ----+-------- Rc --------+
    //            |                     |
    //           R1                 Collector
    //            |                     |
    //    Vin--Cin+--------- Base --NPN--+-- Cout
    //            |                     |
    //           R2                 Emitter
    //            |                     |
    //           GND         Re        GND
    //                        |
    //                       GND

    // === POWER SUPPLY (left column) ===
    Component *vcc = add_comp(circuit, COMP_DC_VOLTAGE, x - 100, y - 80, 0);
    if (!vcc) return 0;
    vcc->props.dc_voltage.voltage = 12.0;
    Component *gnd_vcc = add_comp(circuit, COMP_GROUND, x - 100, y, 0);

    // === INPUT SOURCE (left column, below) ===
    Component *vin = add_comp(circuit, COMP_AC_VOLTAGE, x - 100, y + 80, 0);
    vin->props.ac_voltage.amplitude = 0.1;
    vin->props.ac_voltage.frequency = 1000.0;
    Component *gnd_in = add_comp(circuit, COMP_GROUND, x - 100, y + 160, 0);

    // === INPUT COUPLING (horizontal) ===
    Component *cin = add_comp(circuit, COMP_CAPACITOR, x, y + 40, 0);
    cin->props.capacitor.capacitance = 10e-6;

    // === BIAS NETWORK (column at x+80) ===
    Component *r1 = add_comp(circuit, COMP_RESISTOR, x + 80, y - 40, 90);  // Upper bias
    r1->props.resistor.resistance = 47000.0;
    Component *r2 = add_comp(circuit, COMP_RESISTOR, x + 80, y + 80, 90);  // Lower bias
    r2->props.resistor.resistance = 10000.0;
    Component *gnd_r2 = add_comp(circuit, COMP_GROUND, x + 80, y + 140, 0);

    // === TRANSISTOR (center-right) ===
    // BJT terminals: B at (-20,0), C at (20,-20), E at (20,20)
    Component *npn = add_comp(circuit, COMP_NPN_BJT, x + 160, y + 40, 0);
    npn->props.bjt.bf = 100;

    // === COLLECTOR RESISTOR (above transistor) ===
    Component *rc = add_comp(circuit, COMP_RESISTOR, x + 180, y - 40, 90);
    rc->props.resistor.resistance = 2200.0;

    // === EMITTER RESISTOR (below transistor) ===
    Component *re = add_comp(circuit, COMP_RESISTOR, x + 180, y + 100, 90);
    re->props.resistor.resistance = 1000.0;
    Component *gnd_re = add_comp(circuit, COMP_GROUND, x + 180, y + 160, 0);

    // === OUTPUT COUPLING ===
    Component *cout = add_comp(circuit, COMP_CAPACITOR, x + 260, y + 20, 0);
    cout->props.capacitor.capacitance = 10e-6;

    // === CONNECTIONS ===
    // Direct ground connections
    connect_terminals(circuit, vcc, 1, gnd_vcc, 0);
    connect_terminals(circuit, vin, 1, gnd_in, 0);
    connect_terminals(circuit, r2, 1, gnd_r2, 0);
    connect_terminals(circuit, re, 1, gnd_re, 0);

    // Input signal to coupling cap
    connect_terminals(circuit, vin, 0, cin, 0);

    // Get terminal positions
    float vcc_x, vcc_y;
    component_get_terminal_pos(vcc, 0, &vcc_x, &vcc_y);
    float r1_top_x, r1_top_y, r1_bot_x, r1_bot_y;
    component_get_terminal_pos(r1, 0, &r1_top_x, &r1_top_y);
    component_get_terminal_pos(r1, 1, &r1_bot_x, &r1_bot_y);
    float r2_top_x, r2_top_y;
    component_get_terminal_pos(r2, 0, &r2_top_x, &r2_top_y);
    float cin_out_x, cin_out_y;
    component_get_terminal_pos(cin, 1, &cin_out_x, &cin_out_y);
    float base_x, base_y, coll_x, coll_y, emit_x, emit_y;
    component_get_terminal_pos(npn, 0, &base_x, &base_y);
    component_get_terminal_pos(npn, 1, &coll_x, &coll_y);
    component_get_terminal_pos(npn, 2, &emit_x, &emit_y);
    float rc_top_x, rc_top_y, rc_bot_x, rc_bot_y;
    component_get_terminal_pos(rc, 0, &rc_top_x, &rc_top_y);
    component_get_terminal_pos(rc, 1, &rc_bot_x, &rc_bot_y);
    float re_top_x, re_top_y;
    component_get_terminal_pos(re, 0, &re_top_x, &re_top_y);
    float cout_in_x, cout_in_y;
    component_get_terminal_pos(cout, 0, &cout_in_x, &cout_in_y);

    // === VCC NODE ===
    // Create Vcc node and connect Vcc+, R1 top, and Rc top
    int vcc_node = circuit_find_or_create_node(circuit, vcc_x, vcc_y, 5.0f);
    vcc->node_ids[0] = vcc_node;

    // Wire from Vcc+ going right to R1 top (horizontal at y=-120)
    wire_ortho(circuit, vcc_node, circuit_find_or_create_node(circuit, r1_top_x, vcc_y, 5.0f));
    wire_ortho(circuit, circuit_find_or_create_node(circuit, r1_top_x, vcc_y, 5.0f),
                     circuit_find_or_create_node(circuit, r1_top_x, r1_top_y, 5.0f));
    r1->node_ids[0] = vcc_node;

    // Wire from Vcc line continuing right to Rc top (separate horizontal path)
    wire_ortho(circuit, circuit_find_or_create_node(circuit, r1_top_x, vcc_y, 5.0f),
                     circuit_find_or_create_node(circuit, rc_top_x, vcc_y, 5.0f));
    wire_ortho(circuit, circuit_find_or_create_node(circuit, rc_top_x, vcc_y, 5.0f),
                     circuit_find_or_create_node(circuit, rc_top_x, rc_top_y, 5.0f));
    rc->node_ids[0] = vcc_node;

    // === BASE BIAS NODE ===
    // Junction where R1 bottom, R2 top, Cin output, and BJT base connect
    int base_node = circuit_find_or_create_node(circuit, r1_bot_x, r1_bot_y, 5.0f);
    r1->node_ids[1] = base_node;

    // R2 top connects to same node (components are vertically aligned)
    r2->node_ids[0] = base_node;
    wire_ortho(circuit, base_node, circuit_find_or_create_node(circuit, r2_top_x, r2_top_y, 5.0f));

    // Cin output to base node (horizontal wire)
    wire_ortho(circuit, circuit_find_or_create_node(circuit, cin_out_x, cin_out_y, 5.0f), base_node);
    cin->node_ids[1] = base_node;

    // Base node to BJT base (horizontal wire)
    wire_ortho(circuit, base_node, circuit_find_or_create_node(circuit, base_x, base_y, 5.0f));
    npn->node_ids[0] = base_node;

    // === COLLECTOR NODE ===
    // Rc bottom and BJT collector connect
    int coll_node = circuit_find_or_create_node(circuit, coll_x, coll_y, 5.0f);
    npn->node_ids[1] = coll_node;

    // Rc bottom to collector (short vertical wire)
    wire_ortho(circuit, circuit_find_or_create_node(circuit, rc_bot_x, rc_bot_y, 5.0f), coll_node);
    rc->node_ids[1] = coll_node;

    // Collector to Cout (horizontal wire offset above collector)
    wire_ortho(circuit, coll_node, circuit_find_or_create_node(circuit, cout_in_x, coll_y, 5.0f));
    wire_ortho(circuit, circuit_find_or_create_node(circuit, cout_in_x, coll_y, 5.0f),
                     circuit_find_or_create_node(circuit, cout_in_x, cout_in_y, 5.0f));
    cout->node_ids[0] = coll_node;

    // === EMITTER NODE ===
    // BJT emitter to Re top
    int emit_node = circuit_find_or_create_node(circuit, emit_x, emit_y, 5.0f);
    npn->node_ids[2] = emit_node;
    wire_ortho(circuit, emit_node, circuit_find_or_create_node(circuit, re_top_x, re_top_y, 5.0f));
    re->node_ids[0] = emit_node;

    cap_output_load(circuit, cout, 100e3);   /* the far side of the output cap is the output */
    return 16;
}

// Common Source Amplifier (NMOS):
// Layout with non-overlapping wire routing
//
//    Vdd+ --------- Rd --------+
//                              |
//                          Drain
//                              |
//    Vin--Cin--+--- Gate --NMOS--+-- Cout
//              |               |
//             Rg           Source
//              |               |
//             GND      Rs     GND
//                       |
//                      GND
//
static int place_common_source(Circuit *circuit, float x, float y) {
    // === POWER SUPPLY ===
    Component *vdd = add_comp(circuit, COMP_DC_VOLTAGE, x - 100, y - 80, 0);
    if (!vdd) return 0;
    vdd->props.dc_voltage.voltage = 12.0;
    Component *gnd_vdd = add_comp(circuit, COMP_GROUND, x - 100, y, 0);

    // === INPUT SOURCE ===
    Component *vin = add_comp(circuit, COMP_AC_VOLTAGE, x - 100, y + 80, 0);
    vin->props.ac_voltage.amplitude = 0.1;
    vin->props.ac_voltage.frequency = 1000.0;
    Component *gnd_in = add_comp(circuit, COMP_GROUND, x - 100, y + 160, 0);

    // === INPUT COUPLING ===
    Component *cin = add_comp(circuit, COMP_CAPACITOR, x, y + 40, 0);
    cin->props.capacitor.capacitance = 10e-6;

    // === GATE BIAS DIVIDER ===
    // Rg1 (Vdd -> gate) and Rg2 (gate -> GND) set Vg = 12 * 330k / 1.33M = 2.98 V.
    // With Rs = 470 this biases Id ~ 2 mA (Vd ~ 7.5 V), squarely in saturation.
    // The coupling cap blocks the source's DC, so the divider is what turns the FET on.
    Component *rg1 = add_comp(circuit, COMP_RESISTOR, x + 80, y - 20, 90);
    rg1->props.resistor.resistance = 1000000.0;  // 1M
    Component *rg = add_comp(circuit, COMP_RESISTOR, x + 80, y + 80, 90);
    rg->props.resistor.resistance = 330000.0;    // 330k
    Component *gnd_rg = add_comp(circuit, COMP_GROUND, x + 80, y + 140, 0);
    // === TRANSISTOR ===
    // NMOS terminals: G at (-20,0), D at (20,-20), S at (20,20)
    Component *nmos = add_comp(circuit, COMP_NMOS, x + 160, y + 40, 0);
    nmos->props.mosfet.vth = 1.5;
    nmos->props.mosfet.kp = 0.01;

    // === DRAIN RESISTOR ===
    Component *rd = add_comp(circuit, COMP_RESISTOR, x + 180, y - 40, 90);
    rd->props.resistor.resistance = 2200.0;

    // === SOURCE RESISTOR ===
    Component *rs = add_comp(circuit, COMP_RESISTOR, x + 180, y + 100, 90);
    rs->props.resistor.resistance = 470.0;
    Component *gnd_rs = add_comp(circuit, COMP_GROUND, x + 180, y + 160, 0);

    // === OUTPUT COUPLING ===
    Component *cout = add_comp(circuit, COMP_CAPACITOR, x + 260, y + 20, 0);
    cout->props.capacitor.capacitance = 10e-6;

    // === CONNECTIONS ===
    connect_terminals(circuit, vdd, 1, gnd_vdd, 0);
    connect_terminals(circuit, vin, 1, gnd_in, 0);
    connect_terminals(circuit, rg, 1, gnd_rg, 0);
    connect_terminals(circuit, rs, 1, gnd_rs, 0);
    connect_terminals(circuit, vin, 0, cin, 0);

    // Get terminal positions
    float vdd_x, vdd_y;
    component_get_terminal_pos(vdd, 0, &vdd_x, &vdd_y);
    float cin_out_x, cin_out_y;
    component_get_terminal_pos(cin, 1, &cin_out_x, &cin_out_y);
    float rg_top_x, rg_top_y;
    component_get_terminal_pos(rg, 0, &rg_top_x, &rg_top_y);

    float rg1_top_x, rg1_top_y, rg1_bot_x, rg1_bot_y;
    component_get_terminal_pos(rg1, 0, &rg1_top_x, &rg1_top_y);
    component_get_terminal_pos(rg1, 1, &rg1_bot_x, &rg1_bot_y);

    float gate_x, gate_y, drain_x, drain_y, source_x, source_y;
    component_get_terminal_pos(nmos, 0, &gate_x, &gate_y);
    component_get_terminal_pos(nmos, 1, &drain_x, &drain_y);
    component_get_terminal_pos(nmos, 2, &source_x, &source_y);

    float rd_top_x, rd_top_y, rd_bot_x, rd_bot_y;
    component_get_terminal_pos(rd, 0, &rd_top_x, &rd_top_y);
    component_get_terminal_pos(rd, 1, &rd_bot_x, &rd_bot_y);

    float rs_top_x, rs_top_y;
    component_get_terminal_pos(rs, 0, &rs_top_x, &rs_top_y);

    float cout_in_x, cout_in_y;
    component_get_terminal_pos(cout, 0, &cout_in_x, &cout_in_y);

    // === VDD NODE ===
    int vdd_node = circuit_find_or_create_node(circuit, vdd_x, vdd_y, 5.0f);
    vdd->node_ids[0] = vdd_node;

    // Wire from Vdd+ going right along the Vdd bus, with a tap for Rg1, then to Rd top
    int rg1_tap = circuit_find_or_create_node(circuit, rg1_top_x, vdd_y, 5.0f);
    circuit_add_wire(circuit, vdd_node, rg1_tap);
    circuit_add_wire(circuit, rg1_tap, circuit_find_or_create_node(circuit, rd_top_x, vdd_y, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, rd_top_x, vdd_y, 5.0f),
                     circuit_find_or_create_node(circuit, rd_top_x, rd_top_y, 5.0f));
    rd->node_ids[0] = vdd_node;

    // Rg1 top drops from the Vdd bus tap
    circuit_add_wire(circuit, rg1_tap, circuit_find_or_create_node(circuit, rg1_top_x, rg1_top_y, 5.0f));
    rg1->node_ids[0] = vdd_node;

    // === GATE NODE ===
    // Junction where Cin out, Rg1 bottom, Rg2 top, and NMOS gate connect
    int gate_node = circuit_find_or_create_node(circuit, rg_top_x, rg_top_y, 5.0f);
    rg->node_ids[0] = gate_node;
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, rg1_bot_x, rg1_bot_y, 5.0f), gate_node);
    rg1->node_ids[1] = gate_node;
    // Cin output to gate node (horizontal)
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, cin_out_x, cin_out_y, 5.0f),
                     circuit_find_or_create_node(circuit, rg_top_x, cin_out_y, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, rg_top_x, cin_out_y, 5.0f), gate_node);
    cin->node_ids[1] = gate_node;

    // Gate node to NMOS gate (horizontal)
    circuit_add_wire(circuit, gate_node, circuit_find_or_create_node(circuit, gate_x, gate_y, 5.0f));
    nmos->node_ids[0] = gate_node;

    // === DRAIN NODE ===
    int drain_node = circuit_find_or_create_node(circuit, drain_x, drain_y, 5.0f);
    nmos->node_ids[1] = drain_node;

    // Rd bottom to drain
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, rd_bot_x, rd_bot_y, 5.0f), drain_node);
    rd->node_ids[1] = drain_node;

    // Drain to Cout (horizontal then vertical)
    circuit_add_wire(circuit, drain_node, circuit_find_or_create_node(circuit, cout_in_x, drain_y, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, cout_in_x, drain_y, 5.0f),
                     circuit_find_or_create_node(circuit, cout_in_x, cout_in_y, 5.0f));
    cout->node_ids[0] = drain_node;

    // === SOURCE NODE ===
    int source_node = circuit_find_or_create_node(circuit, source_x, source_y, 5.0f);
    nmos->node_ids[2] = source_node;
    circuit_add_wire(circuit, source_node, circuit_find_or_create_node(circuit, rs_top_x, rs_top_y, 5.0f));
    rs->node_ids[0] = source_node;

    cap_output_load(circuit, cout, 100e3);
    return 16;
}

// Common Drain (Source Follower):
// Layout with non-overlapping wire routing
//
//    Vdd+ ---------- Drain
//                      |
//    Vin--Cin-- Gate --NMOS
//                      |
//                   Source --+-- Cout
//                      |
//                     Rs
//                      |
//                     GND
//
static int place_common_drain(Circuit *circuit, float x, float y) {
    // === POWER SUPPLY ===
    Component *vdd = add_comp(circuit, COMP_DC_VOLTAGE, x - 100, y - 80, 0);
    if (!vdd) return 0;
    vdd->props.dc_voltage.voltage = 12.0;
    Component *gnd_vdd = add_comp(circuit, COMP_GROUND, x - 100, y, 0);

    // === INPUT SOURCE ===
    Component *vin = add_comp(circuit, COMP_AC_VOLTAGE, x - 100, y + 80, 0);
    vin->props.ac_voltage.amplitude = 1.0;
    vin->props.ac_voltage.frequency = 1000.0;
    Component *gnd_in = add_comp(circuit, COMP_GROUND, x - 100, y + 160, 0);

    // === INPUT COUPLING ===
    Component *cin = add_comp(circuit, COMP_CAPACITOR, x, y + 40, 0);
    cin->props.capacitor.capacitance = 10e-6;

    // === GATE BIAS DIVIDER ===
    // 1M/1M from Vdd sets Vg = 6 V, so Vs ~ 4 V and Id ~ 4 mA through Rs = 1k.
    // Without this the gate floats behind the coupling cap and the FET never turns on.
    Component *rg1 = add_comp(circuit, COMP_RESISTOR, x + 80, y - 20, 90);
    rg1->props.resistor.resistance = 1000000.0;  // 1M
    Component *rg2 = add_comp(circuit, COMP_RESISTOR, x + 80, y + 100, 90);
    rg2->props.resistor.resistance = 1000000.0;  // 1M
    Component *gnd_rg = add_comp(circuit, COMP_GROUND, x + 80, y + 160, 0);

    // === TRANSISTOR ===
    // NMOS terminals: G at (-20,0), D at (20,-20), S at (20,20)
    Component *nmos = add_comp(circuit, COMP_NMOS, x + 140, y + 40, 0);
    nmos->props.mosfet.vth = 1.5;
    nmos->props.mosfet.kp = 0.02;
    // === SOURCE RESISTOR ===
    Component *rs = add_comp(circuit, COMP_RESISTOR, x + 160, y + 100, 90);
    rs->props.resistor.resistance = 1000.0;
    Component *gnd_rs = add_comp(circuit, COMP_GROUND, x + 160, y + 160, 0);

    // === OUTPUT COUPLING ===
    Component *cout = add_comp(circuit, COMP_CAPACITOR, x + 240, y + 60, 0);
    cout->props.capacitor.capacitance = 10e-6;

    // === CONNECTIONS ===
    connect_terminals(circuit, vdd, 1, gnd_vdd, 0);
    connect_terminals(circuit, vin, 1, gnd_in, 0);
    connect_terminals(circuit, rs, 1, gnd_rs, 0);
    connect_terminals(circuit, rg2, 1, gnd_rg, 0);
    connect_terminals(circuit, vin, 0, cin, 0);

    // Get terminal positions
    float vdd_x, vdd_y;
    component_get_terminal_pos(vdd, 0, &vdd_x, &vdd_y);

    float cin_out_x, cin_out_y;
    component_get_terminal_pos(cin, 1, &cin_out_x, &cin_out_y);

    float rg1_top_x, rg1_top_y, rg1_bot_x, rg1_bot_y;
    component_get_terminal_pos(rg1, 0, &rg1_top_x, &rg1_top_y);
    component_get_terminal_pos(rg1, 1, &rg1_bot_x, &rg1_bot_y);
    float rg2_top_x, rg2_top_y;
    component_get_terminal_pos(rg2, 0, &rg2_top_x, &rg2_top_y);
    float gate_x, gate_y, drain_x, drain_y, source_x, source_y;
    component_get_terminal_pos(nmos, 0, &gate_x, &gate_y);
    component_get_terminal_pos(nmos, 1, &drain_x, &drain_y);
    component_get_terminal_pos(nmos, 2, &source_x, &source_y);
    float rs_top_x, rs_top_y;
    component_get_terminal_pos(rs, 0, &rs_top_x, &rs_top_y);
    float cout_in_x, cout_in_y;
    component_get_terminal_pos(cout, 0, &cout_in_x, &cout_in_y);

    // === VDD NODE (Drain) ===
    int vdd_node = circuit_find_or_create_node(circuit, vdd_x, vdd_y, 5.0f);
    vdd->node_ids[0] = vdd_node;

    // Wire from Vdd+ along the bus (tap for Rg1) then down to drain
    int rg1_tap = circuit_find_or_create_node(circuit, rg1_top_x, vdd_y, 5.0f);
    circuit_add_wire(circuit, vdd_node, rg1_tap);
    circuit_add_wire(circuit, rg1_tap, circuit_find_or_create_node(circuit, drain_x, vdd_y, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, drain_x, vdd_y, 5.0f),
                     circuit_find_or_create_node(circuit, drain_x, drain_y, 5.0f));
    nmos->node_ids[1] = vdd_node;

    // Rg1 top from the Vdd bus tap
    circuit_add_wire(circuit, rg1_tap, circuit_find_or_create_node(circuit, rg1_top_x, rg1_top_y, 5.0f));
    rg1->node_ids[0] = vdd_node;

    // === GATE NODE ===
    int gate_node = circuit_find_or_create_node(circuit, gate_x, gate_y, 5.0f);
    nmos->node_ids[0] = gate_node;

    // Cin output to gate (horizontal), with the bias divider tapping the gate wire midway
    int gate_tap = circuit_find_or_create_node(circuit, rg1_bot_x, cin_out_y, 5.0f);
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, cin_out_x, cin_out_y, 5.0f), gate_tap);
    circuit_add_wire(circuit, gate_tap, gate_node);
    cin->node_ids[1] = gate_node;
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, rg1_bot_x, rg1_bot_y, 5.0f), gate_tap);
    rg1->node_ids[1] = gate_node;
    circuit_add_wire(circuit, gate_tap, circuit_find_or_create_node(circuit, rg2_top_x, rg2_top_y, 5.0f));
    rg2->node_ids[0] = gate_node;
    // === SOURCE NODE ===
    int source_node = circuit_find_or_create_node(circuit, source_x, source_y, 5.0f);
    nmos->node_ids[2] = source_node;

    // Source to Rs (vertical)
    circuit_add_wire(circuit, source_node, circuit_find_or_create_node(circuit, rs_top_x, rs_top_y, 5.0f));
    rs->node_ids[0] = source_node;

    // Source to Cout (separate path: horizontal then vertical)
    circuit_add_wire(circuit, source_node, circuit_find_or_create_node(circuit, cout_in_x, source_y, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, cout_in_x, source_y, 5.0f),
                     circuit_find_or_create_node(circuit, cout_in_x, cout_in_y, 5.0f));
    cout->node_ids[0] = source_node;

    cap_output_load(circuit, cout, 100e3);
    return 15;
}

// Two-Stage BJT Amplifier (CE-CE cascade):
// Layout with non-overlapping wire routing
// Vcc bus runs horizontally at top connecting all upper resistors
//
//    Vcc+--+------+------+------+
//         |      |      |      |
//        R1a    Rc1    R1b    Rc2
//         |      |      |      |
//    C1---+--Q1--+--C2--+--Q2--+--C3
//         |      |      |      |
//        R2a    Re1    R2b    Re2
//         |      |      |      |
//        GND    GND    GND    GND
//
static int place_multistage_amp(Circuit *circuit, float x, float y) {
    // === POWER SUPPLY ===
    Component *vcc = add_comp(circuit, COMP_DC_VOLTAGE, x - 80, y - 100, 0);
    if (!vcc) return 0;
    vcc->props.dc_voltage.voltage = 12.0;
    Component *gnd_vcc = add_comp(circuit, COMP_GROUND, x - 80, y - 20, 0);

    // === INPUT SOURCE ===
    Component *vin = add_comp(circuit, COMP_AC_VOLTAGE, x - 80, y + 60, 0);
    vin->props.ac_voltage.amplitude = 0.01;
    vin->props.ac_voltage.frequency = 1000.0;
    Component *gnd_in = add_comp(circuit, COMP_GROUND, x - 80, y + 140, 0);

    // === INPUT COUPLING ===
    Component *c1 = add_comp(circuit, COMP_CAPACITOR, x, y + 20, 0);
    c1->props.capacitor.capacitance = 10e-6;

    // === STAGE 1 BIAS ===
    Component *r1a = add_comp(circuit, COMP_RESISTOR, x + 60, y - 40, 90);
    r1a->props.resistor.resistance = 47000.0;
    Component *r2a = add_comp(circuit, COMP_RESISTOR, x + 60, y + 60, 90);
    r2a->props.resistor.resistance = 10000.0;
    Component *gnd_r2a = add_comp(circuit, COMP_GROUND, x + 60, y + 120, 0);

    // === STAGE 1 TRANSISTOR ===
    Component *q1 = add_comp(circuit, COMP_NPN_BJT, x + 120, y + 20, 0);
    q1->props.bjt.bf = 100;

    // === STAGE 1 RESISTORS ===
    Component *rc1 = add_comp(circuit, COMP_RESISTOR, x + 140, y - 40, 90);
    rc1->props.resistor.resistance = 4700.0;
    Component *re1 = add_comp(circuit, COMP_RESISTOR, x + 140, y + 80, 90);
    re1->props.resistor.resistance = 1000.0;
    Component *gnd_re1 = add_comp(circuit, COMP_GROUND, x + 140, y + 140, 0);

    // === INTERSTAGE COUPLING ===
    Component *c2 = add_comp(circuit, COMP_CAPACITOR, x + 200, y, 0);
    c2->props.capacitor.capacitance = 10e-6;

    // === STAGE 2 BIAS ===
    Component *r1b = add_comp(circuit, COMP_RESISTOR, x + 260, y - 40, 90);
    r1b->props.resistor.resistance = 47000.0;
    Component *r2b = add_comp(circuit, COMP_RESISTOR, x + 260, y + 60, 90);
    r2b->props.resistor.resistance = 10000.0;
    Component *gnd_r2b = add_comp(circuit, COMP_GROUND, x + 260, y + 120, 0);

    // === STAGE 2 TRANSISTOR ===
    Component *q2 = add_comp(circuit, COMP_NPN_BJT, x + 320, y + 20, 0);
    q2->props.bjt.bf = 100;

    // === STAGE 2 RESISTORS ===
    Component *rc2 = add_comp(circuit, COMP_RESISTOR, x + 340, y - 40, 90);
    rc2->props.resistor.resistance = 4700.0;
    Component *re2 = add_comp(circuit, COMP_RESISTOR, x + 340, y + 80, 90);
    re2->props.resistor.resistance = 1000.0;
    Component *gnd_re2 = add_comp(circuit, COMP_GROUND, x + 340, y + 140, 0);

    // === OUTPUT COUPLING ===
    Component *c3 = add_comp(circuit, COMP_CAPACITOR, x + 400, y, 0);
    c3->props.capacitor.capacitance = 10e-6;

    // === GROUND CONNECTIONS ===
    connect_terminals(circuit, vcc, 1, gnd_vcc, 0);
    connect_terminals(circuit, vin, 1, gnd_in, 0);
    connect_terminals(circuit, r2a, 1, gnd_r2a, 0);
    connect_terminals(circuit, re1, 1, gnd_re1, 0);
    connect_terminals(circuit, r2b, 1, gnd_r2b, 0);
    connect_terminals(circuit, re2, 1, gnd_re2, 0);
    connect_terminals(circuit, vin, 0, c1, 0);

    // Get terminal positions
    float vcc_x, vcc_y;
    component_get_terminal_pos(vcc, 0, &vcc_x, &vcc_y);
    float r1a_top_x, r1a_top_y, r1a_bot_x, r1a_bot_y;
    component_get_terminal_pos(r1a, 0, &r1a_top_x, &r1a_top_y);
    component_get_terminal_pos(r1a, 1, &r1a_bot_x, &r1a_bot_y);
    float r2a_top_x, r2a_top_y;
    component_get_terminal_pos(r2a, 0, &r2a_top_x, &r2a_top_y);
    float rc1_top_x, rc1_top_y, rc1_bot_x, rc1_bot_y;
    component_get_terminal_pos(rc1, 0, &rc1_top_x, &rc1_top_y);
    component_get_terminal_pos(rc1, 1, &rc1_bot_x, &rc1_bot_y);
    float re1_top_x, re1_top_y;
    component_get_terminal_pos(re1, 0, &re1_top_x, &re1_top_y);
    float r1b_top_x, r1b_top_y, r1b_bot_x, r1b_bot_y;
    component_get_terminal_pos(r1b, 0, &r1b_top_x, &r1b_top_y);
    component_get_terminal_pos(r1b, 1, &r1b_bot_x, &r1b_bot_y);
    float r2b_top_x, r2b_top_y;
    component_get_terminal_pos(r2b, 0, &r2b_top_x, &r2b_top_y);
    float rc2_top_x, rc2_top_y, rc2_bot_x, rc2_bot_y;
    component_get_terminal_pos(rc2, 0, &rc2_top_x, &rc2_top_y);
    component_get_terminal_pos(rc2, 1, &rc2_bot_x, &rc2_bot_y);
    float re2_top_x, re2_top_y;
    component_get_terminal_pos(re2, 0, &re2_top_x, &re2_top_y);
    float c1_out_x, c1_out_y;
    component_get_terminal_pos(c1, 1, &c1_out_x, &c1_out_y);
    float c2_in_x, c2_in_y, c2_out_x, c2_out_y;
    component_get_terminal_pos(c2, 0, &c2_in_x, &c2_in_y);
    component_get_terminal_pos(c2, 1, &c2_out_x, &c2_out_y);
    float c3_in_x, c3_in_y;
    component_get_terminal_pos(c3, 0, &c3_in_x, &c3_in_y);
    float base1_x, base1_y, coll1_x, coll1_y, emit1_x, emit1_y;
    component_get_terminal_pos(q1, 0, &base1_x, &base1_y);
    component_get_terminal_pos(q1, 1, &coll1_x, &coll1_y);
    component_get_terminal_pos(q1, 2, &emit1_x, &emit1_y);
    float base2_x, base2_y, coll2_x, coll2_y, emit2_x, emit2_y;
    component_get_terminal_pos(q2, 0, &base2_x, &base2_y);
    component_get_terminal_pos(q2, 1, &coll2_x, &coll2_y);
    component_get_terminal_pos(q2, 2, &emit2_x, &emit2_y);

    // === VCC BUS (horizontal at vcc_y level) ===
    int vcc_node = circuit_find_or_create_node(circuit, vcc_x, vcc_y, 5.0f);
    vcc->node_ids[0] = vcc_node;

    // Vcc to R1a top: horizontal to R1a x, then down to R1a top
    wire_ortho(circuit, vcc_node, circuit_find_or_create_node(circuit, r1a_top_x, vcc_y, 5.0f));
    wire_ortho(circuit, circuit_find_or_create_node(circuit, r1a_top_x, vcc_y, 5.0f),
                     circuit_find_or_create_node(circuit, r1a_top_x, r1a_top_y, 5.0f));
    r1a->node_ids[0] = vcc_node;

    // Continue bus to Rc1 top
    wire_ortho(circuit, circuit_find_or_create_node(circuit, r1a_top_x, vcc_y, 5.0f),
                     circuit_find_or_create_node(circuit, rc1_top_x, vcc_y, 5.0f));
    wire_ortho(circuit, circuit_find_or_create_node(circuit, rc1_top_x, vcc_y, 5.0f),
                     circuit_find_or_create_node(circuit, rc1_top_x, rc1_top_y, 5.0f));
    rc1->node_ids[0] = vcc_node;

    // Continue bus to R1b top
    wire_ortho(circuit, circuit_find_or_create_node(circuit, rc1_top_x, vcc_y, 5.0f),
                     circuit_find_or_create_node(circuit, r1b_top_x, vcc_y, 5.0f));
    wire_ortho(circuit, circuit_find_or_create_node(circuit, r1b_top_x, vcc_y, 5.0f),
                     circuit_find_or_create_node(circuit, r1b_top_x, r1b_top_y, 5.0f));
    r1b->node_ids[0] = vcc_node;

    // Continue bus to Rc2 top
    wire_ortho(circuit, circuit_find_or_create_node(circuit, r1b_top_x, vcc_y, 5.0f),
                     circuit_find_or_create_node(circuit, rc2_top_x, vcc_y, 5.0f));
    wire_ortho(circuit, circuit_find_or_create_node(circuit, rc2_top_x, vcc_y, 5.0f),
                     circuit_find_or_create_node(circuit, rc2_top_x, rc2_top_y, 5.0f));
    rc2->node_ids[0] = vcc_node;

    // === STAGE 1 BASE NODE ===
    int base1_node = circuit_find_or_create_node(circuit, r1a_bot_x, r1a_bot_y, 5.0f);
    r1a->node_ids[1] = base1_node;
    r2a->node_ids[0] = base1_node;
    wire_ortho(circuit, base1_node, circuit_find_or_create_node(circuit, r2a_top_x, r2a_top_y, 5.0f));

    // C1 out to base node (horizontal)
    wire_ortho(circuit, circuit_find_or_create_node(circuit, c1_out_x, c1_out_y, 5.0f), base1_node);
    c1->node_ids[1] = base1_node;

    // Base node to Q1 base (horizontal)
    wire_ortho(circuit, base1_node, circuit_find_or_create_node(circuit, base1_x, base1_y, 5.0f));
    q1->node_ids[0] = base1_node;

    // === STAGE 1 COLLECTOR NODE ===
    int coll1_node = circuit_find_or_create_node(circuit, coll1_x, coll1_y, 5.0f);
    q1->node_ids[1] = coll1_node;

    // Rc1 bottom to collector
    wire_ortho(circuit, circuit_find_or_create_node(circuit, rc1_bot_x, rc1_bot_y, 5.0f), coll1_node);
    rc1->node_ids[1] = coll1_node;

    // Collector to C2 input (horizontal then vertical)
    wire_ortho(circuit, coll1_node, circuit_find_or_create_node(circuit, c2_in_x, coll1_y, 5.0f));
    wire_ortho(circuit, circuit_find_or_create_node(circuit, c2_in_x, coll1_y, 5.0f),
                     circuit_find_or_create_node(circuit, c2_in_x, c2_in_y, 5.0f));
    c2->node_ids[0] = coll1_node;

    // === STAGE 1 EMITTER NODE ===
    int emit1_node = circuit_find_or_create_node(circuit, emit1_x, emit1_y, 5.0f);
    q1->node_ids[2] = emit1_node;
    wire_ortho(circuit, emit1_node, circuit_find_or_create_node(circuit, re1_top_x, re1_top_y, 5.0f));
    re1->node_ids[0] = emit1_node;

    // === STAGE 2 BASE NODE ===
    int base2_node = circuit_find_or_create_node(circuit, r1b_bot_x, r1b_bot_y, 5.0f);
    r1b->node_ids[1] = base2_node;
    r2b->node_ids[0] = base2_node;
    wire_ortho(circuit, base2_node, circuit_find_or_create_node(circuit, r2b_top_x, r2b_top_y, 5.0f));

    // C2 out to base node (horizontal)
    wire_ortho(circuit, circuit_find_or_create_node(circuit, c2_out_x, c2_out_y, 5.0f), base2_node);
    c2->node_ids[1] = base2_node;

    // Base node to Q2 base (horizontal)
    wire_ortho(circuit, base2_node, circuit_find_or_create_node(circuit, base2_x, base2_y, 5.0f));
    q2->node_ids[0] = base2_node;

    // === STAGE 2 COLLECTOR NODE ===
    int coll2_node = circuit_find_or_create_node(circuit, coll2_x, coll2_y, 5.0f);
    q2->node_ids[1] = coll2_node;

    // Rc2 bottom to collector
    wire_ortho(circuit, circuit_find_or_create_node(circuit, rc2_bot_x, rc2_bot_y, 5.0f), coll2_node);
    rc2->node_ids[1] = coll2_node;

    // Collector to C3 input (horizontal then vertical)
    wire_ortho(circuit, coll2_node, circuit_find_or_create_node(circuit, c3_in_x, coll2_y, 5.0f));
    wire_ortho(circuit, circuit_find_or_create_node(circuit, c3_in_x, coll2_y, 5.0f),
                     circuit_find_or_create_node(circuit, c3_in_x, c3_in_y, 5.0f));
    c3->node_ids[0] = coll2_node;

    // === STAGE 2 EMITTER NODE ===
    int emit2_node = circuit_find_or_create_node(circuit, emit2_x, emit2_y, 5.0f);
    q2->node_ids[2] = emit2_node;
    wire_ortho(circuit, emit2_node, circuit_find_or_create_node(circuit, re2_top_x, re2_top_y, 5.0f));
    re2->node_ids[0] = emit2_node;

    cap_output_load(circuit, c3, 100e3);   /* stage 2's output cap had nothing on its far side */
    return 25;
}

// BJT Differential Pair:
// Classic differential amplifier with tail current source
//
//        Vcc+
//         |
//    +----+----+
//    |         |
//   Rc1       Rc2
//    |         |
//    +--Vout1  +--Vout2
//    |         |
//   C1        C2
//    |    |    |
//  Q1-B   |   B-Q2
//    E    |    E
//     \   |   /
//      \  |  /
//       \ | /
//        \|/
//         Re (tail current)
//         |
//        GND
//
// === DIFFERENTIAL PAIR ===
static int place_differential_pair(Circuit *circuit, float x, float y) {
    // Clean differential pair layout with orthogonal wiring only
    // Layout: VCC at top, RC resistors below, Q1/Q2 transistors, RE tail resistor, ground at bottom
    // Input sources beside each base (DC-biased), base resistors feed into bases

    // Label at top
    // VCC power supply - off to the right, so its return can run down the outside edge
    Component *vcc = add_comp(circuit, COMP_DC_VOLTAGE, x + 560, y - 100, 0);
    vcc->props.dc_voltage.voltage = 12.0;

    // Collector resistors - RC1 for Q1, RC2 for Q2
    Component *rc1 = add_comp(circuit, COMP_RESISTOR, x + 60, y - 40, 90);
    rc1->props.resistor.resistance = 4700.0;
    Component *rc2 = add_comp(circuit, COMP_RESISTOR, x + 460, y - 40, 90);
    rc2->props.resistor.resistance = 4700.0;

    // NPN transistors - both upright, so both read the same way: base left, collector at the
    // top, emitter at the bottom. Q2 used to be placed at 180 degrees to face the second input
    // source, but rotating an NPN by 180 turns it upside down - collector at the bottom and
    // emitter at the top - which forced RC2's wire to run down past Q2's own emitter terminal.
    Component *q1 = add_comp(circuit, COMP_NPN_BJT, x + 40, y + 40, 0);
    q1->props.bjt.bf = 100;
    Component *q2 = add_comp(circuit, COMP_NPN_BJT, x + 440, y + 40, 0);
    q2->props.bjt.bf = 100;

    // Tail resistor RE - centred between the two emitters, below both bodies
    Component *re = add_comp(circuit, COMP_RESISTOR, x + 260, y + 120, 90);
    re->props.resistor.resistance = 10000.0;

    // Ground on the bottom rail
    Component *gnd = add_comp(circuit, COMP_GROUND, x + 40, y + 240, 0);

    // Base resistors - horizontal orientation. The pair is direct-coupled: the input
    // sources carry a 6 V DC offset that biases both bases (single-supply, tail to GND),
    // so Ve ~ 5.3 V, Itail ~ 0.53 mA and each collector sits near 10.8 V.
    // (A capacitor-coupled input would leave the bases with no DC path and both BJTs off.)
    // Keep the second source and its return between the collectors.
    Component *cin1 = add_comp(circuit, COMP_RESISTOR, x - 60, y + 40, 0);
    cin1->props.resistor.resistance = 1000.0;
    Component *cin2 = add_comp(circuit, COMP_RESISTOR, x + 360, y + 40, 0);
    cin2->props.resistor.resistance = 1000.0;

    // AC input sources - DC-biased at 6 V, anti-phase
    Component *vin1 = add_comp(circuit, COMP_AC_VOLTAGE, x - 160, y + 80, 0);
    vin1->props.ac_voltage.amplitude = 0.01;   // 10 mV each, antiphase: 20 mV differential keeps the pair linear (tanh saturates past ~4 V_T)
    vin1->props.ac_voltage.frequency = 1000.0;
    vin1->props.ac_voltage.offset = 6.0;
    Component *vin2 = add_comp(circuit, COMP_AC_VOLTAGE, x + 280, y - 60, 0);
    vin2->props.ac_voltage.amplitude = 0.01;
    vin2->props.ac_voltage.frequency = 1000.0;
    vin2->props.ac_voltage.phase = 180.0;
    vin2->props.ac_voltage.offset = 6.0;
    // Get terminal positions
    float vcc_pos_x, vcc_pos_y, vcc_neg_x, vcc_neg_y;
    component_get_terminal_pos(vcc, 0, &vcc_pos_x, &vcc_pos_y);
    component_get_terminal_pos(vcc, 1, &vcc_neg_x, &vcc_neg_y);

    float rc1_top_x, rc1_top_y, rc1_bot_x, rc1_bot_y;
    component_get_terminal_pos(rc1, 0, &rc1_top_x, &rc1_top_y);
    component_get_terminal_pos(rc1, 1, &rc1_bot_x, &rc1_bot_y);
    float rc2_top_x, rc2_top_y, rc2_bot_x, rc2_bot_y;
    component_get_terminal_pos(rc2, 0, &rc2_top_x, &rc2_top_y);
    component_get_terminal_pos(rc2, 1, &rc2_bot_x, &rc2_bot_y);

    float base1_x, base1_y, coll1_x, coll1_y, emit1_x, emit1_y;
    component_get_terminal_pos(q1, 0, &base1_x, &base1_y);
    component_get_terminal_pos(q1, 1, &coll1_x, &coll1_y);
    component_get_terminal_pos(q1, 2, &emit1_x, &emit1_y);
    float base2_x, base2_y, coll2_x, coll2_y, emit2_x, emit2_y;
    component_get_terminal_pos(q2, 0, &base2_x, &base2_y);
    component_get_terminal_pos(q2, 1, &coll2_x, &coll2_y);
    component_get_terminal_pos(q2, 2, &emit2_x, &emit2_y);

    float re_top_x, re_top_y, re_bot_x, re_bot_y;
    component_get_terminal_pos(re, 0, &re_top_x, &re_top_y);
    component_get_terminal_pos(re, 1, &re_bot_x, &re_bot_y);

    float gnd_x, gnd_y;
    component_get_terminal_pos(gnd, 0, &gnd_x, &gnd_y);

    float cin1_in_x, cin1_in_y, cin1_out_x, cin1_out_y;
    component_get_terminal_pos(cin1, 0, &cin1_in_x, &cin1_in_y);
    component_get_terminal_pos(cin1, 1, &cin1_out_x, &cin1_out_y);

    float vin1_pos_x, vin1_pos_y, vin1_neg_x, vin1_neg_y;
    component_get_terminal_pos(vin1, 0, &vin1_pos_x, &vin1_pos_y);
    component_get_terminal_pos(vin1, 1, &vin1_neg_x, &vin1_neg_y);

    // Create ground node
    int gnd_node = circuit_find_or_create_node(circuit, gnd_x, gnd_y, 5.0f);
    gnd->node_ids[0] = gnd_node;

    // === VCC POWER RAIL (horizontal line at top) ===
    float vcc_rail_y = vcc_pos_y;
    int vcc_node = circuit_find_or_create_node(circuit, vcc_pos_x, vcc_rail_y, 5.0f);
    vcc->node_ids[0] = vcc_node;

    // VCC- runs down the right-hand edge and joins the bottom rail at RE's column. The rail is
    // drawn as a chain of segments between the columns that land on it, never as several
    // full-width wires stacked on top of each other.
    float gnd_rail_y = gnd_y;
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, vcc_neg_x, vcc_neg_y, 5.0f),
                     circuit_find_or_create_node(circuit, vcc_neg_x, gnd_rail_y, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, vcc_neg_x, gnd_rail_y, 5.0f),
                     circuit_find_or_create_node(circuit, re_bot_x, gnd_rail_y, 5.0f));
    vcc->node_ids[1] = gnd_node;

    // VCC+ to RC1 top: go left then down
    circuit_add_wire(circuit, vcc_node, circuit_find_or_create_node(circuit, rc1_top_x, vcc_rail_y, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, rc1_top_x, vcc_rail_y, 5.0f),
                     circuit_find_or_create_node(circuit, rc1_top_x, rc1_top_y, 5.0f));
    rc1->node_ids[0] = vcc_node;

    // VCC+ to RC2 top: go right then down
    circuit_add_wire(circuit, vcc_node, circuit_find_or_create_node(circuit, rc2_top_x, vcc_rail_y, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, rc2_top_x, vcc_rail_y, 5.0f),
                     circuit_find_or_create_node(circuit, rc2_top_x, rc2_top_y, 5.0f));
    rc2->node_ids[0] = vcc_node;

    // === COLLECTOR CONNECTIONS ===
    // RC1 bottom to Q1 collector - go down then right to collector
    int coll1_node = circuit_find_or_create_node(circuit, coll1_x, coll1_y, 5.0f);
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, rc1_bot_x, rc1_bot_y, 5.0f),
                     circuit_find_or_create_node(circuit, rc1_bot_x, coll1_y, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, rc1_bot_x, coll1_y, 5.0f), coll1_node);
    rc1->node_ids[1] = coll1_node;
    q1->node_ids[1] = coll1_node;

    // RC2 bottom to Q2 collector - go down then left to collector
    int coll2_node = circuit_find_or_create_node(circuit, coll2_x, coll2_y, 5.0f);
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, rc2_bot_x, rc2_bot_y, 5.0f),
                     circuit_find_or_create_node(circuit, rc2_bot_x, coll2_y, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, rc2_bot_x, coll2_y, 5.0f), coll2_node);
    rc2->node_ids[1] = coll2_node;
    q2->node_ids[1] = coll2_node;

    // === EMITTER TAIL CONNECTION ===
    // Both emitters connect above RE, then drop down to RE top to avoid crossing the resistor
    // Use a horizontal wire above RE (at emit1_y level + some offset to clear transistor bodies)
    // The bus runs along RE's own top terminal row. Putting it a fixed 15 px below the
    // emitters instead dropped it inside RE's body, so both emitter wires arrived by
    // running horizontally through the resistor.
    float emitter_bus_y = re_top_y;

    // Tail node at RE top - the emitters meet on it directly
    int tail_node = circuit_find_or_create_node(circuit, re_top_x, re_top_y, 5.0f);
    re->node_ids[0] = tail_node;
    int emitter_bus_node = tail_node;

    // Q1 emitter: down to bus level, then right to center
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, emit1_x, emit1_y, 5.0f),
                     circuit_find_or_create_node(circuit, emit1_x, emitter_bus_y, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, emit1_x, emitter_bus_y, 5.0f), emitter_bus_node);
    q1->node_ids[2] = emitter_bus_node;

    // Q2 emitter: down to bus level, then left to center
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, emit2_x, emit2_y, 5.0f),
                     circuit_find_or_create_node(circuit, emit2_x, emitter_bus_y, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, emit2_x, emitter_bus_y, 5.0f), emitter_bus_node);
    q2->node_ids[2] = emitter_bus_node;

    // No drop needed: the bus already is RE's top terminal.

    // RE bottom down to the rail, then left to the ground symbol
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, re_bot_x, re_bot_y, 5.0f),
                     circuit_find_or_create_node(circuit, re_bot_x, gnd_rail_y, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, re_bot_x, gnd_rail_y, 5.0f), gnd_node);
    re->node_ids[1] = gnd_node;

    // === INPUT COUPLING CAPACITOR TO BASE CONNECTIONS ===
    // Cin1 output to Q1 base - horizontal wire
    int base1_node = circuit_find_or_create_node(circuit, base1_x, base1_y, 5.0f);
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, cin1_out_x, cin1_out_y, 5.0f),
                     circuit_find_or_create_node(circuit, base1_x, cin1_out_y, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, base1_x, cin1_out_y, 5.0f), base1_node);
    cin1->node_ids[1] = base1_node;
    q1->node_ids[0] = base1_node;

    connect_terminals(circuit, cin2, 1, q2, 0);

    // === VIN1 TO CIN1 CONNECTION ===
    // Each source sits on its base resistor's own row, so the feed is a single wire
    int vin1_node = circuit_find_or_create_node(circuit, vin1_pos_x, vin1_pos_y, 5.0f);
    vin1->node_ids[0] = vin1_node;
    circuit_add_wire(circuit, vin1_node, circuit_find_or_create_node(circuit, cin1_in_x, cin1_in_y, 5.0f));
    cin1->node_ids[0] = vin1_node;

    // Vin1- down to the bottom rail, then right to the ground symbol
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, vin1_neg_x, vin1_neg_y, 5.0f),
                     circuit_find_or_create_node(circuit, vin1_neg_x, gnd_rail_y, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, vin1_neg_x, gnd_rail_y, 5.0f), gnd_node);
    vin1->node_ids[1] = gnd_node;

    Component *gnd2 = add_comp(circuit, COMP_GROUND, x + 280, y, 0);
    connect_terminals(circuit, vin2, 0, cin2, 0);
    connect_terminals(circuit, vin2, 1, gnd2, 0);
    return 12;
}

// === CURRENT MIRROR ===
static int place_current_mirror(Circuit *circuit, float x, float y) {
    Component *vcc = add_comp(circuit, COMP_DC_VOLTAGE, x, y - 80, 0);
    if (!vcc) return 0;
    vcc->props.dc_voltage.voltage = 12.0;

    // Both emitters return directly to the bottom rail.
    Component *gnd = add_comp(circuit, COMP_GROUND, x + 100, y + 140, 0);

    Component *rref = add_comp(circuit, COMP_RESISTOR, x + 60, y - 60, 90);
    rref->props.resistor.resistance = 10000.0;

    Component *q1 = add_comp(circuit, COMP_NPN_BJT, x + 80, y, 0);
    q1->props.bjt.bf = 100;

    Component *q2 = add_comp(circuit, COMP_NPN_BJT, x + 160, y, 0);
    q2->props.bjt.bf = 100;

    Component *rload = add_comp(circuit, COMP_RESISTOR, x + 180, y - 60, 90);
    rload->props.resistor.resistance = 1000.0;

    // Get positions
    float vcc_pos_x, vcc_pos_y, vcc_neg_x, vcc_neg_y;
    component_get_terminal_pos(vcc, 0, &vcc_pos_x, &vcc_pos_y);
    component_get_terminal_pos(vcc, 1, &vcc_neg_x, &vcc_neg_y);
    float gnd_x, gnd_y;
    component_get_terminal_pos(gnd, 0, &gnd_x, &gnd_y);
    float rref_top_x, rref_top_y, rref_bot_x, rref_bot_y;
    component_get_terminal_pos(rref, 0, &rref_top_x, &rref_top_y);
    component_get_terminal_pos(rref, 1, &rref_bot_x, &rref_bot_y);
    float rload_top_x, rload_top_y, rload_bot_x, rload_bot_y;
    component_get_terminal_pos(rload, 0, &rload_top_x, &rload_top_y);
    component_get_terminal_pos(rload, 1, &rload_bot_x, &rload_bot_y);
    float base1_x, base1_y, coll1_x, coll1_y, emit1_x, emit1_y;
    component_get_terminal_pos(q1, 0, &base1_x, &base1_y);
    component_get_terminal_pos(q1, 1, &coll1_x, &coll1_y);
    component_get_terminal_pos(q1, 2, &emit1_x, &emit1_y);
    float base2_x, base2_y, coll2_x, coll2_y, emit2_x, emit2_y;
    component_get_terminal_pos(q2, 0, &base2_x, &base2_y);
    component_get_terminal_pos(q2, 1, &coll2_x, &coll2_y);
    component_get_terminal_pos(q2, 2, &emit2_x, &emit2_y);

    int gnd_node = circuit_find_or_create_node(circuit, gnd_x, gnd_y, 5.0f);

    // Vcc routing
    int vcc_node = circuit_find_or_create_node(circuit, vcc_pos_x, vcc_pos_y, 5.0f);
    vcc->node_ids[0] = vcc_node;
    circuit_add_wire(circuit, vcc_node, circuit_find_or_create_node(circuit, rref_top_x, vcc_pos_y, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, rref_top_x, vcc_pos_y, 5.0f),
                     circuit_find_or_create_node(circuit, rref_top_x, rref_top_y, 5.0f));
    rref->node_ids[0] = vcc_node;
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, rref_top_x, vcc_pos_y, 5.0f),
                     circuit_find_or_create_node(circuit, rload_top_x, vcc_pos_y, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, rload_top_x, vcc_pos_y, 5.0f),
                     circuit_find_or_create_node(circuit, rload_top_x, rload_top_y, 5.0f));
    rload->node_ids[0] = vcc_node;

    // Vcc- to ground
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, vcc_neg_x, vcc_neg_y, 5.0f),
                     circuit_find_or_create_node(circuit, vcc_neg_x, gnd_y, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, vcc_neg_x, gnd_y, 5.0f), gnd_node);
    vcc->node_ids[1] = gnd_node;

    // Tap Q2's base from the diode-connected collector, above both emitters.
    connect_terminals(circuit, rref, 1, q1, 0);
    connect_terminals(circuit, rref, 1, q1, 1);
    int turn = circuit_find_or_create_node(circuit, x + 120, coll1_y, 5.0f);
    circuit_add_wire(circuit, q1->node_ids[1], turn);
    wire_ortho(circuit, create_node_at(circuit, q2, 0), turn);

    // Q1 emitter to ground
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, emit1_x, emit1_y, 5.0f),
                     circuit_find_or_create_node(circuit, emit1_x, gnd_y, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, emit1_x, gnd_y, 5.0f), gnd_node);
    q1->node_ids[2] = gnd_node;

    // Q2 emitter to ground
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, emit2_x, emit2_y, 5.0f),
                     circuit_find_or_create_node(circuit, emit2_x, gnd_y, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, emit2_x, gnd_y, 5.0f), gnd_node);
    q2->node_ids[2] = gnd_node;

    // Rload to Q2 collector
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, rload_bot_x, rload_bot_y, 5.0f),
                     circuit_find_or_create_node(circuit, coll2_x, coll2_y, 5.0f));
    int coll2_node = circuit_find_or_create_node(circuit, coll2_x, coll2_y, 5.0f);
    rload->node_ids[1] = coll2_node;
    q2->node_ids[1] = coll2_node;

    return 8;
}

// === PUSH-PULL OUTPUT ===
static int place_push_pull(Circuit *circuit, float x, float y) {
    // Class-B complementary emitter follower.
    //
    //   Vcc+ ----+---- Q1.C              Q2 is rotated 180 so its EMITTER faces up and
    //            |                       sits directly under Q1's emitter. The previous
    //   Vin --+--+-- Q1.B  Q1.E --+--- Rload   layout ran the Vee wire straight through
    //         |                   |            Q2's emitter terminal and shorted the
    //         +--------- Q2.B     +-- Q2.E     output node to Vee.
    //                        Q2.C --- Vee-
    Component *vcc = add_comp(circuit, COMP_DC_VOLTAGE, x - 60, y - 100, 0);
    if (!vcc) return 0;
    vcc->props.dc_voltage.voltage = 12.0;
    // Negative rail: its + terminal feeds the PNP collector node, so -12 V puts that
    // node at -12 V relative to the shared ground.
    // Placed between the base drop (x-20) and Q2 so its wire to Q2.C never crosses anything;
    // it gets its own ground symbol directly below.
    Component *vee = add_comp(circuit, COMP_DC_VOLTAGE, x + 20, y + 140, 0);
    vee->props.dc_voltage.voltage = -12.0;
    Component *gnd_vee = add_comp(circuit, COMP_GROUND, x + 20, y + 200, 0);

    Component *vin = add_comp(circuit, COMP_AC_VOLTAGE, x - 140, y + 20, 0);
    vin->props.ac_voltage.amplitude = 5.0;
    vin->props.ac_voltage.frequency = 1000.0;

    // Single ground at bottom-left (all supply/source returns bus to it)
    Component *gnd = add_comp(circuit, COMP_GROUND, x - 60, y + 200, 0);

    Component *q1 = add_comp(circuit, COMP_NPN_BJT, x + 60, y - 20, 0);     // B left, C top-right, E bottom-right
    q1->props.bjt.bf = 100;
    Component *q2 = add_comp(circuit, COMP_PNP_BJT, x + 120, y + 60, 180);  // B right, E top-left, C bottom-left
    q2->props.bjt.bf = 100;

    // Load on the right, its top terminal on the output rail (y), bottom to its own ground
    Component *rload = add_comp(circuit, COMP_RESISTOR, x + 240, y + 40, 90);
    rload->props.resistor.resistance = 100.0;
    Component *gnd_load = add_comp(circuit, COMP_GROUND, x + 240, y + 100, 0);

    // --- terminal positions ---
    float vcc_pos_x, vcc_pos_y, vcc_neg_x, vcc_neg_y;
    component_get_terminal_pos(vcc, 0, &vcc_pos_x, &vcc_pos_y);
    component_get_terminal_pos(vcc, 1, &vcc_neg_x, &vcc_neg_y);
    float vee_pos_x, vee_pos_y, vee_neg_x, vee_neg_y;
    component_get_terminal_pos(vee, 0, &vee_pos_x, &vee_pos_y);
    component_get_terminal_pos(vee, 1, &vee_neg_x, &vee_neg_y);
    float vin_pos_x, vin_pos_y, vin_neg_x, vin_neg_y;
    component_get_terminal_pos(vin, 0, &vin_pos_x, &vin_pos_y);
    component_get_terminal_pos(vin, 1, &vin_neg_x, &vin_neg_y);
    float gnd_x, gnd_y;
    component_get_terminal_pos(gnd, 0, &gnd_x, &gnd_y);
    float base1_x, base1_y, coll1_x, coll1_y, emit1_x, emit1_y;
    component_get_terminal_pos(q1, 0, &base1_x, &base1_y);
    component_get_terminal_pos(q1, 1, &coll1_x, &coll1_y);
    component_get_terminal_pos(q1, 2, &emit1_x, &emit1_y);
    float base2_x, base2_y, coll2_x, coll2_y, emit2_x, emit2_y;
    component_get_terminal_pos(q2, 0, &base2_x, &base2_y);
    component_get_terminal_pos(q2, 1, &coll2_x, &coll2_y);
    component_get_terminal_pos(q2, 2, &emit2_x, &emit2_y);
    float rload_top_x, rload_top_y;
    component_get_terminal_pos(rload, 0, &rload_top_x, &rload_top_y);

    int gnd_node = circuit_find_or_create_node(circuit, gnd_x, gnd_y, 5.0f);
    gnd->node_ids[0] = gnd_node;
    float gnd_bus_x = vin_neg_x - 60;  // vertical return bus left of the sources

    // --- Vcc+ -> Q1 collector (right along the top, then down) ---
    int vcc_node = circuit_find_or_create_node(circuit, vcc_pos_x, vcc_pos_y, 5.0f);
    vcc->node_ids[0] = vcc_node;
    int c1_corner = circuit_find_or_create_node(circuit, coll1_x, vcc_pos_y, 5.0f);
    int c1_node = circuit_find_or_create_node(circuit, coll1_x, coll1_y, 5.0f);
    circuit_add_wire(circuit, vcc_node, c1_corner);
    circuit_add_wire(circuit, c1_corner, c1_node);
    q1->node_ids[1] = vcc_node;

    // --- Vcc- -> ground bus ---
    int vcc_neg_node = circuit_find_or_create_node(circuit, vcc_neg_x, vcc_neg_y, 5.0f);
    int bus_top = circuit_find_or_create_node(circuit, gnd_bus_x, vcc_neg_y, 5.0f);
    int bus_bot = circuit_find_or_create_node(circuit, gnd_bus_x, gnd_y, 5.0f);
    circuit_add_wire(circuit, vcc_neg_node, bus_top);
    circuit_add_wire(circuit, bus_bot, gnd_node);
    vcc->node_ids[1] = gnd_node;

    // --- Vee+ -> Q2 collector: right along y+100, then up into the collector lead ---
    int vee_node = circuit_find_or_create_node(circuit, vee_pos_x, vee_pos_y, 5.0f);
    vee->node_ids[0] = vee_node;
    int c2_node = circuit_find_or_create_node(circuit, coll2_x, coll2_y, 5.0f);
    int c2_corner = circuit_find_or_create_node(circuit, coll2_x, vee_pos_y, 5.0f);
    circuit_add_wire(circuit, vee_node, c2_corner);
    circuit_add_wire(circuit, c2_corner, c2_node);
    q2->node_ids[1] = vee_node;

    // --- Vee- -> its own ground ---
    connect_terminals(circuit, vee, 1, gnd_vee, 0);

    // --- Vin+ -> both bases ---
    // Bus along the input row to a split point, then: straight on to Q1.B; and down,
    // under Q2, up its right side to Q2.B (base is on the right after the 180 rotation).
    int base_node = circuit_find_or_create_node(circuit, vin_pos_x, vin_pos_y, 5.0f);
    vin->node_ids[0] = base_node;
    float split_x = x - 20;
    float under_y = y + 240;      // below the Vee ground symbol
    float right_x = base2_x + 40;
    int split = circuit_find_or_create_node(circuit, split_x, vin_pos_y, 5.0f);
    int b1_node = circuit_find_or_create_node(circuit, base1_x, base1_y, 5.0f);
    circuit_add_wire(circuit, base_node, split);
    circuit_add_wire(circuit, split, b1_node);
    int d1 = circuit_find_or_create_node(circuit, split_x, under_y, 5.0f);
    int d2 = circuit_find_or_create_node(circuit, right_x, under_y, 5.0f);
    int d3 = circuit_find_or_create_node(circuit, right_x, base2_y, 5.0f);
    int b2_node = circuit_find_or_create_node(circuit, base2_x, base2_y, 5.0f);
    circuit_add_wire(circuit, split, d1);
    circuit_add_wire(circuit, d1, d2);
    circuit_add_wire(circuit, d2, d3);
    circuit_add_wire(circuit, d3, b2_node);
    q1->node_ids[0] = base_node;
    q2->node_ids[0] = base_node;

    // --- Vin- -> ground bus ---
    int vin_neg_node = circuit_find_or_create_node(circuit, vin_neg_x, vin_neg_y, 5.0f);
    int bus_vin = circuit_find_or_create_node(circuit, gnd_bus_x, vin_neg_y, 5.0f);
    circuit_add_wire(circuit, bus_top, bus_vin);
    circuit_add_wire(circuit, vin_neg_node, bus_vin);
    circuit_add_wire(circuit, bus_vin, bus_bot);
    vin->node_ids[1] = gnd_node;

    // --- Output: Q1.E and Q2.E joined, then right to the load ---
    int out_node = circuit_find_or_create_node(circuit, emit1_x, emit1_y, 5.0f);
    int e_corner = circuit_find_or_create_node(circuit, emit1_x, emit2_y, 5.0f);
    int e2_node = circuit_find_or_create_node(circuit, emit2_x, emit2_y, 5.0f);
    circuit_add_wire(circuit, out_node, e_corner);
    circuit_add_wire(circuit, e_corner, e2_node);
    int load_corner = circuit_find_or_create_node(circuit, rload_top_x, emit1_y, 5.0f);
    int load_top = circuit_find_or_create_node(circuit, rload_top_x, rload_top_y, 5.0f);
    circuit_add_wire(circuit, out_node, load_corner);
    circuit_add_wire(circuit, load_corner, load_top);
    q1->node_ids[2] = out_node;
    q2->node_ids[2] = out_node;
    rload->node_ids[0] = out_node;
    connect_terminals(circuit, rload, 1, gnd_load, 0);

    return 10;
}

// === CMOS INVERTER ===
static int place_cmos_inverter(Circuit *circuit, float x, float y) {
    Component *vdd = add_comp(circuit, COMP_DC_VOLTAGE, x - 160, y - 100, 0);
    if (!vdd) return 0;
    vdd->props.dc_voltage.voltage = 5.0;

    Component *vin = add_comp(circuit, COMP_SQUARE_WAVE, x - 80, y + 40, 0);
    vin->props.square_wave.amplitude = 2.5;
    vin->props.square_wave.offset = 2.5;
    vin->props.square_wave.frequency = 1000.0;

    // Input and load return
    Component *gnd = add_comp(circuit, COMP_GROUND, x + 80, y + 220, 0);

    Component *q1 = add_comp(circuit, COMP_PMOS, x + 60, y - 80, 0);
    q1->props.mosfet.source_on_top = true;
    q1->props.mosfet.vth = -1.0;
    q1->props.mosfet.kp = 50e-6;

    Component *q2 = add_comp(circuit, COMP_NMOS, x + 60, y + 100, 0);
    q2->props.mosfet.vth = 1.0;
    q2->props.mosfet.kp = 110e-6;

    Component *cload = add_comp(circuit, COMP_CAPACITOR, x + 240, y + 140, 90);
    cload->props.capacitor.capacitance = 100e-12;

    connect_terminals(circuit, vdd, 0, q1, 2);
    int gates = circuit_find_or_create_node(circuit, x + 40, y, 5.0f);
    circuit_add_wire(circuit, create_node_at(circuit, vin, 0), gates);
    circuit_add_wire(circuit, gates, create_node_at(circuit, q1, 0));
    circuit_add_wire(circuit, gates, create_node_at(circuit, q2, 0));
    int output = circuit_find_or_create_node(circuit, x + 80, y, 5.0f);
    circuit_add_wire(circuit, create_node_at(circuit, q1, 1), output);
    circuit_add_wire(circuit, create_node_at(circuit, q2, 1), output);
    wire_ortho(circuit, output, create_node_at(circuit, cload, 0));
    connect_terminals(circuit, q2, 2, gnd, 0);
    connect_terminals(circuit, gnd, 0, cload, 1);
    int ret = circuit_find_or_create_node(circuit, x - 80, y + 200, 5.0f);
    circuit_add_wire(circuit, gnd->node_ids[0], ret);
    circuit_add_wire(circuit, ret, create_node_at(circuit, vin, 1));
    wire_ortho(circuit, ret, create_node_at(circuit, vdd, 1));
    return 7;
}

// === INTEGRATOR ===
static int place_integrator(Circuit *circuit, float x, float y) {
    Component *vsrc = add_comp(circuit, COMP_SQUARE_WAVE, x - 40, y + 40, 0);
    if (!vsrc) return 0;
    vsrc->props.square_wave.amplitude = 1.0;
    vsrc->props.square_wave.frequency = 100.0;
    vsrc->props.square_wave.offset = 0.0;

    // Single ground at bottom-left
    Component *gnd = add_comp(circuit, COMP_GROUND, x - 40, y + 120, 0);

    Component *ri = add_comp(circuit, COMP_RESISTOR, x + 60, y, 0);
    ri->props.resistor.resistance = 10000.0;

    Component *opamp = add_comp(circuit, COMP_OPAMP, x + 180, y + 20, 0);

    Component *cf = add_comp(circuit, COMP_CAPACITOR, x + 180, y - 40, 0);
    cf->props.capacitor.capacitance = 100e-9;

    // Get positions
    float vsrc_pos_x, vsrc_pos_y, vsrc_neg_x, vsrc_neg_y;
    component_get_terminal_pos(vsrc, 0, &vsrc_pos_x, &vsrc_pos_y);
    component_get_terminal_pos(vsrc, 1, &vsrc_neg_x, &vsrc_neg_y);
    float gnd_x, gnd_y;
    component_get_terminal_pos(gnd, 0, &gnd_x, &gnd_y);
    float ri_in_x, ri_in_y, ri_out_x, ri_out_y;
    component_get_terminal_pos(ri, 0, &ri_in_x, &ri_in_y);
    component_get_terminal_pos(ri, 1, &ri_out_x, &ri_out_y);
    float inv_x, inv_y, noninv_x, noninv_y, out_x, out_y;
    component_get_terminal_pos(opamp, 0, &inv_x, &inv_y);
    component_get_terminal_pos(opamp, 1, &noninv_x, &noninv_y);
    component_get_terminal_pos(opamp, 2, &out_x, &out_y);
    float cf_in_x, cf_in_y, cf_out_x, cf_out_y;
    component_get_terminal_pos(cf, 0, &cf_in_x, &cf_in_y);
    component_get_terminal_pos(cf, 1, &cf_out_x, &cf_out_y);

    int gnd_node = circuit_find_or_create_node(circuit, gnd_x, gnd_y, 5.0f);

    // Vsrc to Ri
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, vsrc_pos_x, vsrc_pos_y, 5.0f),
                     circuit_find_or_create_node(circuit, ri_in_x, vsrc_pos_y, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, ri_in_x, vsrc_pos_y, 5.0f),
                     circuit_find_or_create_node(circuit, ri_in_x, ri_in_y, 5.0f));
    int vin_node = circuit_find_or_create_node(circuit, vsrc_pos_x, vsrc_pos_y, 5.0f);
    vsrc->node_ids[0] = vin_node;
    ri->node_ids[0] = vin_node;

    // Vsrc- to ground
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, vsrc_neg_x, vsrc_neg_y, 5.0f),
                     circuit_find_or_create_node(circuit, vsrc_neg_x, gnd_y, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, vsrc_neg_x, gnd_y, 5.0f), gnd_node);
    vsrc->node_ids[1] = gnd_node;

    // Op-amp + to ground
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, noninv_x, noninv_y, 5.0f),
                     circuit_find_or_create_node(circuit, noninv_x, gnd_y, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, noninv_x, gnd_y, 5.0f), gnd_node);
    opamp->node_ids[1] = gnd_node;

    // Ri to - input
    int inv_node = circuit_find_or_create_node(circuit, inv_x, inv_y, 5.0f);
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, ri_out_x, ri_out_y, 5.0f), inv_node);
    ri->node_ids[1] = inv_node;
    opamp->node_ids[0] = inv_node;

    // Feedback cap
    circuit_add_wire(circuit, inv_node, circuit_find_or_create_node(circuit, inv_x, cf_in_y, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, inv_x, cf_in_y, 5.0f),
                     circuit_find_or_create_node(circuit, cf_in_x, cf_in_y, 5.0f));
    cf->node_ids[0] = inv_node;

    int out_node = circuit_find_or_create_node(circuit, out_x, out_y, 5.0f);
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, cf_out_x, cf_out_y, 5.0f),
                     circuit_find_or_create_node(circuit, out_x, cf_out_y, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, out_x, cf_out_y, 5.0f), out_node);
    cf->node_ids[1] = out_node;
    opamp->node_ids[2] = out_node;

    return 6;
}

// === DIFFERENTIATOR ===
static int place_differentiator(Circuit *circuit, float x, float y) {
    Component *vsrc = add_comp(circuit, COMP_TRIANGLE_WAVE, x - 40, y + 40, 0);
    if (!vsrc) return 0;
    vsrc->props.triangle_wave.amplitude = 1.0;
    vsrc->props.triangle_wave.frequency = 100.0;

    Component *gnd = add_comp(circuit, COMP_GROUND, x - 40, y + 120, 0);

    Component *ci = add_comp(circuit, COMP_CAPACITOR, x + 60, y, 0);
    ci->props.capacitor.capacitance = 100e-9;

    Component *opamp = add_comp(circuit, COMP_OPAMP, x + 180, y + 20, 0);

    Component *rf = add_comp(circuit, COMP_RESISTOR, x + 180, y - 40, 0);
    rf->props.resistor.resistance = 10000.0;

    // Get positions
    float vsrc_pos_x, vsrc_pos_y, vsrc_neg_x, vsrc_neg_y;
    component_get_terminal_pos(vsrc, 0, &vsrc_pos_x, &vsrc_pos_y);
    component_get_terminal_pos(vsrc, 1, &vsrc_neg_x, &vsrc_neg_y);
    float gnd_x, gnd_y;
    component_get_terminal_pos(gnd, 0, &gnd_x, &gnd_y);
    float ci_in_x, ci_in_y, ci_out_x, ci_out_y;
    component_get_terminal_pos(ci, 0, &ci_in_x, &ci_in_y);
    component_get_terminal_pos(ci, 1, &ci_out_x, &ci_out_y);
    float inv_x, inv_y, noninv_x, noninv_y, out_x, out_y;
    component_get_terminal_pos(opamp, 0, &inv_x, &inv_y);
    component_get_terminal_pos(opamp, 1, &noninv_x, &noninv_y);
    component_get_terminal_pos(opamp, 2, &out_x, &out_y);
    float rf_in_x, rf_in_y, rf_out_x, rf_out_y;
    component_get_terminal_pos(rf, 0, &rf_in_x, &rf_in_y);
    component_get_terminal_pos(rf, 1, &rf_out_x, &rf_out_y);

    int gnd_node = circuit_find_or_create_node(circuit, gnd_x, gnd_y, 5.0f);

    // Vsrc to Ci
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, vsrc_pos_x, vsrc_pos_y, 5.0f),
                     circuit_find_or_create_node(circuit, ci_in_x, vsrc_pos_y, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, ci_in_x, vsrc_pos_y, 5.0f),
                     circuit_find_or_create_node(circuit, ci_in_x, ci_in_y, 5.0f));
    int vin_node = circuit_find_or_create_node(circuit, vsrc_pos_x, vsrc_pos_y, 5.0f);
    vsrc->node_ids[0] = vin_node;
    ci->node_ids[0] = vin_node;

    // Vsrc- to ground
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, vsrc_neg_x, vsrc_neg_y, 5.0f),
                     circuit_find_or_create_node(circuit, vsrc_neg_x, gnd_y, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, vsrc_neg_x, gnd_y, 5.0f), gnd_node);
    vsrc->node_ids[1] = gnd_node;

    // Op-amp + to ground
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, noninv_x, noninv_y, 5.0f),
                     circuit_find_or_create_node(circuit, noninv_x, gnd_y, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, noninv_x, gnd_y, 5.0f), gnd_node);
    opamp->node_ids[1] = gnd_node;

    // Ci to - input
    int inv_node = circuit_find_or_create_node(circuit, inv_x, inv_y, 5.0f);
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, ci_out_x, ci_out_y, 5.0f), inv_node);
    ci->node_ids[1] = inv_node;
    opamp->node_ids[0] = inv_node;

    // Feedback resistor
    circuit_add_wire(circuit, inv_node, circuit_find_or_create_node(circuit, inv_x, rf_in_y, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, inv_x, rf_in_y, 5.0f),
                     circuit_find_or_create_node(circuit, rf_in_x, rf_in_y, 5.0f));
    rf->node_ids[0] = inv_node;

    int out_node = circuit_find_or_create_node(circuit, out_x, out_y, 5.0f);
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, rf_out_x, rf_out_y, 5.0f),
                     circuit_find_or_create_node(circuit, out_x, rf_out_y, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, out_x, rf_out_y, 5.0f), out_node);
    rf->node_ids[1] = out_node;
    opamp->node_ids[2] = out_node;

    return 6;
}

// === SUMMING AMP ===
// Redesigned with horizontal layout to avoid wire overlaps
static int place_summing_amp(Circuit *circuit, float x, float y) {
    // Positive pins face their input resistors. Returns share the top rail.
    Component *v1 = add_comp(circuit, COMP_DC_VOLTAGE, x - 160, y - 80, 180);
    if (!v1) return 0;
    v1->props.dc_voltage.voltage = 1.0;

    Component *v2 = add_comp(circuit, COMP_DC_VOLTAGE, x - 40, y - 80, 180);
    v2->props.dc_voltage.voltage = 2.0;

    Component *v3 = add_comp(circuit, COMP_DC_VOLTAGE, x + 80, y - 80, 180);
    v3->props.dc_voltage.voltage = 3.0;

    // Ground on left side - cleaner routing for V- terminals
    Component *gnd = add_comp(circuit, COMP_GROUND, x - 260, y + 120, 0);

    // Input resistors (vertical) - aligned with V+ terminals
    Component *r1 = add_comp(circuit, COMP_RESISTOR, x - 160, y + 20, 90);
    r1->props.resistor.resistance = 10000.0;
    Component *r2 = add_comp(circuit, COMP_RESISTOR, x - 40, y + 20, 90);
    r2->props.resistor.resistance = 10000.0;
    Component *r3 = add_comp(circuit, COMP_RESISTOR, x + 80, y + 20, 90);
    r3->props.resistor.resistance = 10000.0;

    // Op-amp
    Component *opamp = add_comp(circuit, COMP_OPAMP, x + 180, y + 80, 0);

    // Feedback resistor
    Component *rf = add_comp(circuit, COMP_RESISTOR, x + 180, y + 20, 0);
    rf->props.resistor.resistance = 10000.0;

    connect_terminals(circuit, v1, 0, r1, 0);
    connect_terminals(circuit, v2, 0, r2, 0);
    connect_terminals(circuit, v3, 0, r3, 0);
    connect_terminals(circuit, v3, 1, v2, 1);
    connect_terminals(circuit, v2, 1, v1, 1);
    connect_terminals(circuit, v1, 1, gnd, 0);
    connect_terminals(circuit, gnd, 0, opamp, 1);

    connect_terminals(circuit, r1, 1, r2, 1);
    connect_terminals(circuit, r2, 1, r3, 1);
    connect_terminals(circuit, r3, 1, opamp, 0);
    connect_terminals(circuit, rf, 0, opamp, 0);
    connect_terminals(circuit, rf, 1, opamp, 2);
    return 10;
}

// === COMPARATOR ===
static int place_comparator(Circuit *circuit, float x, float y) {
    Component *vcc = add_comp(circuit, COMP_DC_VOLTAGE, x - 60, y - 60, 0);
    if (!vcc) return 0;
    vcc->props.dc_voltage.voltage = 10.0;

    Component *vin = add_comp(circuit, COMP_AC_VOLTAGE, x + 200, y - 20, 0);
    vin->props.ac_voltage.amplitude = 6.0;
    vin->props.ac_voltage.offset = 5.0;
    vin->props.ac_voltage.frequency = 100.0;

    // Divider return
    Component *gnd = add_comp(circuit, COMP_GROUND, x, y + 180, 0);

    // Voltage divider for reference
    Component *r1 = add_comp(circuit, COMP_RESISTOR, x, y + 20, 90);
    r1->props.resistor.resistance = 10000.0;
    Component *r2 = add_comp(circuit, COMP_RESISTOR, x, y + 100, 90);
    r2->props.resistor.resistance = 10000.0;

    Component *opamp = add_comp(circuit, COMP_OPAMP, x + 340, y + 40, 0);

    Component *rpu = add_comp(circuit, COMP_RESISTOR, x + 440, y - 20, 90);
    rpu->props.resistor.resistance = 10000.0;

    Component *vin_gnd = add_comp(circuit, COMP_GROUND, x + 200, y + 40, 0);
    int rail = circuit_find_or_create_node(circuit, x, y - 100, 5.0f);
    circuit_add_wire(circuit, create_node_at(circuit, vcc, 0), rail);
    circuit_add_wire(circuit, rail, create_node_at(circuit, r1, 0));
    wire_ortho(circuit, rail, create_node_at(circuit, rpu, 0));

    connect_terminals(circuit, gnd, 0, vcc, 1);
    connect_terminals(circuit, gnd, 0, r2, 1);
    connect_terminals(circuit, r1, 1, r2, 0);
    connect_terminals(circuit, r1, 1, opamp, 1);
    connect_terminals(circuit, vin, 0, opamp, 0);
    connect_terminals(circuit, vin, 1, vin_gnd, 0);
    connect_terminals(circuit, rpu, 1, opamp, 2);
    return 9;
}

// Full-Wave Bridge Rectifier:
//      +--[D1]--+--[D3]--+
//      |        |        |
// AC~--+        +--+-----+--[C]--+--[R]--+
//      |        |  |     |       |       |
//      +--[D2]--+--[D4]--+       |       |
//                                GND    GND
static int place_fullwave_bridge(Circuit *circuit, float x, float y) {
    // Both lower anodes return to DC- locally. The AC source floats between the columns.

    // AC voltage source (60Hz, 12Vpp)
    Component *vsrc = add_comp(circuit, COMP_AC_VOLTAGE, x, y + 50, 0);
    if (!vsrc) return 0;
    vsrc->props.ac_voltage.amplitude = 12.0;
    vsrc->props.ac_voltage.frequency = 60.0;

    /* The source is NOT grounded. It used to be, from its negative pin, with DC- grounded as
       well - and then a bridge is not a bridge. Its right-hand pair had nothing to drive (the
       right AC junction reached only D3 and D4), so it never conducted, and on every negative
       half-cycle D2 sat forward-biased from ground straight across the source: 6 kA peaks in
       D2, 205 kA in the source, and a half-wave output that the DC probe could not tell from a
       full-wave one. The source floats across the two AC junctions, the way a transformer
       secondary drives a bridge, and DC- is the output's ground. */

    // Bridge diodes - horizontal layout, all pointing right
    // Row 1: D1 and D3 (cathodes to DC+)
    Component *d1 = add_comp(circuit, COMP_DIODE, x + 120, y, 0);      // Top-left
    Component *d3 = add_comp(circuit, COMP_DIODE, x + 220, y, 0);      // Top-right
    // Row 2: D2 and D4 (anodes to DC-)
    Component *d2 = add_comp(circuit, COMP_DIODE, x + 120, y + 100, 180); // Bottom-left, flipped
    Component *d4 = add_comp(circuit, COMP_DIODE, x + 220, y + 100, 180); // Bottom-right, flipped

    // Filter capacitor (electrolytic, 100uF)
    Component *cap = add_comp(circuit, COMP_CAPACITOR_ELEC, x + 340, y + 50, 90);
    cap->props.capacitor_elec.capacitance = 100e-6;

    // Load resistor
    Component *rload = add_comp(circuit, COMP_RESISTOR, x + 410, y + 50, 90);
    rload->props.resistor.resistance = 1000.0;

    // Ground for output
    Component *gnd2 = add_comp(circuit, COMP_GROUND, x + 340, y + 130, 0);
    Component *gnd3 = add_comp(circuit, COMP_GROUND, x + 410, y + 130, 0);


    // Get all terminal positions
    float d1_a_x, d1_a_y, d1_k_x, d1_k_y;
    component_get_terminal_pos(d1, 0, &d1_a_x, &d1_a_y);  // anode (left)
    component_get_terminal_pos(d1, 1, &d1_k_x, &d1_k_y);  // cathode (right)

    float d2_a_x, d2_a_y, d2_k_x, d2_k_y;
    component_get_terminal_pos(d2, 0, &d2_a_x, &d2_a_y);  // anode (right after 180 flip)
    component_get_terminal_pos(d2, 1, &d2_k_x, &d2_k_y);  // cathode (left after 180 flip)

    float d3_a_x, d3_a_y, d3_k_x, d3_k_y;
    component_get_terminal_pos(d3, 0, &d3_a_x, &d3_a_y);  // anode (left)
    component_get_terminal_pos(d3, 1, &d3_k_x, &d3_k_y);  // cathode (right)

    float d4_a_x, d4_a_y, d4_k_x, d4_k_y;
    component_get_terminal_pos(d4, 0, &d4_a_x, &d4_a_y);  // anode (right after 180 flip)
    component_get_terminal_pos(d4, 1, &d4_k_x, &d4_k_y);  // cathode (left after 180 flip)

    float vsrc_pos_x, vsrc_pos_y;
    component_get_terminal_pos(vsrc, 0, &vsrc_pos_x, &vsrc_pos_y);

    // Left AC junction at D1 anode x position (aligned with terminal)
    int left_junc = circuit_find_or_create_node(circuit, d1_a_x, y + 50, 5.0f);

    // Wire from source to left junction (route above the source to avoid overlap)
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, vsrc_pos_x, vsrc_pos_y, 5.0f),
                     circuit_find_or_create_node(circuit, vsrc_pos_x, y - 10, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, vsrc_pos_x, y - 10, 5.0f),
                     circuit_find_or_create_node(circuit, d1_a_x, y - 10, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, d1_a_x, y - 10, 5.0f), left_junc);
    vsrc->node_ids[0] = left_junc;

    // D1 anode to left junction (wire goes directly to terminal)
    circuit_add_wire(circuit, left_junc, circuit_find_or_create_node(circuit, d1_a_x, y + 50, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, d1_a_x, y + 50, 5.0f), d1->node_ids[0]);

    // D2 cathode to left junction (wire goes directly to terminal)
    circuit_add_wire(circuit, left_junc, circuit_find_or_create_node(circuit, d2_k_x, y + 50, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, d2_k_x, y + 50, 5.0f), d2->node_ids[1]);

    // Right AC junction at D3 anode x position (aligned with terminal)
    int right_junc = circuit_find_or_create_node(circuit, d3_a_x, y + 50, 5.0f);

    // D3 anode to right junction (direct vertical connection)
    circuit_add_wire(circuit, right_junc, d3->node_ids[0]);

    // D4 cathode to right junction (wire goes directly to terminal)
    circuit_add_wire(circuit, right_junc, circuit_find_or_create_node(circuit, d4_k_x, y + 50, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, d4_k_x, y + 50, 5.0f), d4->node_ids[1]);

    // DC+ rail at top (connects D1/D3 cathodes to cap/load)
    int dc_plus = circuit_find_or_create_node(circuit, x + 280, y - 20, 5.0f);

    // D1 cathode to DC+ rail (use existing terminal node)
    circuit_add_wire(circuit, d1->node_ids[1], circuit_find_or_create_node(circuit, d1_k_x, y - 20, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, d1_k_x, y - 20, 5.0f), dc_plus);

    // D3 cathode to DC+ rail (use existing terminal node)
    circuit_add_wire(circuit, d3->node_ids[1], circuit_find_or_create_node(circuit, d3_k_x, y - 20, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, d3_k_x, y - 20, 5.0f),
                     circuit_find_or_create_node(circuit, d1_k_x, y - 20, 5.0f));

    Component *left_gnd = add_comp(circuit, COMP_GROUND, x + 140, y + 140, 0);
    Component *right_gnd = add_comp(circuit, COMP_GROUND, x + 260, y + 140, 0);
    connect_terminals(circuit, left_gnd, 0, d2, 0);
    connect_terminals(circuit, right_gnd, 0, d4, 0);

    // Connect DC+ to capacitor and load (use existing terminal nodes)
    circuit_add_wire(circuit, dc_plus, circuit_find_or_create_node(circuit, cap->x, y - 20, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, cap->x, y - 20, 5.0f), cap->node_ids[0]);

    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, cap->x, y - 20, 5.0f),
                     circuit_find_or_create_node(circuit, rload->x, y - 20, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, rload->x, y - 20, 5.0f), rload->node_ids[0]);

    // Connect grounds
    connect_terminals(circuit, cap, 1, gnd2, 0);
    connect_terminals(circuit, rload, 1, gnd3, 0);

    // Route the other AC lead below the local returns to D4's cathode.
    {
        float vneg_x, vneg_y;
        component_get_terminal_pos(vsrc, 1, &vneg_x, &vneg_y);
        int vneg = circuit_find_or_create_node(circuit, vneg_x, vneg_y, 5.0f);
        int under = circuit_find_or_create_node(circuit, vneg_x, y + 180, 5.0f);
        int across = circuit_find_or_create_node(circuit, d4_k_x, y + 180, 5.0f);
        int d4k = circuit_find_or_create_node(circuit, d4_k_x, d4_k_y, 5.0f);
        circuit_add_wire(circuit, vneg, under);
        circuit_add_wire(circuit, under, across);
        circuit_add_wire(circuit, across, d4k);
        vsrc->node_ids[1] = vneg;
    }

    return 11;
}

// Center-Tap Transformer Rectifier with proper spacing
static int place_centertap_rectifier(Circuit *circuit, float x, float y) {
    // The two ends of the secondary drive the diodes on alternate half cycles.
    Component *vsrc = add_comp(circuit, COMP_AC_VOLTAGE, x, y + 50, 0);
    if (!vsrc) return 0;
    vsrc->props.ac_voltage.amplitude = 120.0;
    vsrc->props.ac_voltage.frequency = 60.0;

    // Ground for source
    Component *gnd1 = add_comp(circuit, COMP_GROUND, x, y + 130, 0);

    // Center-tap transformer (10:1 step down)
    Component *trans = add_comp(circuit, COMP_TRANSFORMER_CT, x + 160, y + 50, 0);
    trans->props.transformer.turns_ratio = 0.1;

    Component *d1 = add_comp(circuit, COMP_DIODE, x + 360, y + 20, 0);
    Component *d2 = add_comp(circuit, COMP_DIODE, x + 360, y + 80, 0);
    Component *cap = add_comp(circuit, COMP_CAPACITOR_ELEC, x + 480, y + 60, 90);
    cap->props.capacitor_elec.capacitance = 470e-6;
    Component *rload = add_comp(circuit, COMP_RESISTOR, x + 580, y + 60, 90);
    rload->props.resistor.resistance = 1000.0;
    Component *gnd2 = add_comp(circuit, COMP_GROUND, x + 480, y + 160, 0);
    Component *gnd3 = add_comp(circuit, COMP_GROUND, x + 580, y + 160, 0);
    Component *ct_gnd = add_comp(circuit, COMP_GROUND, x + 270, y + 50, 270);

    connect_terminals(circuit, vsrc, 1, gnd1, 0);
    connect_terminals(circuit, vsrc, 0, trans, 0);
    connect_terminals(circuit, gnd1, 0, trans, 1);

    // Give the tap its own ground between the two secondary leads. It must
    // neither pass through S2 nor rely on proximity to the capacitor return.
    connect_terminals(circuit, trans, 2, d1, 0);
    connect_terminals(circuit, trans, 3, ct_gnd, 0);
    connect_terminals(circuit, trans, 4, d2, 0);
    connect_terminals(circuit, d2, 1, d1, 1);
    connect_terminals(circuit, d1, 1, cap, 0);
    connect_terminals(circuit, cap, 0, rload, 0);
    connect_terminals(circuit, cap, 1, gnd2, 0);
    connect_terminals(circuit, rload, 1, gnd3, 0);
    return 10;
}

// AC to DC Power Supply with Transformer and Bridge Rectifier (horizontal layout)
static int place_ac_dc_supply(Circuit *circuit, float x, float y) {
    // Horizontal 2x2 bridge with transformer:
    //                         DC+ rail
    //                            |
    // AC--[TRANS]--S1--[>|]D1---+---[>|]D3--S2
    //        |           |             |     |
    //       GND    left_junc         right_junc
    //                    |             |
    //              [|<]D2---+---[|<]D4--
    //                       |
    //                    DC- rail

    // AC voltage source
    Component *vsrc = add_comp(circuit, COMP_AC_VOLTAGE, x, y + 50, 0);
    if (!vsrc) return 0;
    vsrc->props.ac_voltage.amplitude = 170.0;
    vsrc->props.ac_voltage.frequency = 60.0;

    // Ground for source
    Component *gnd1 = add_comp(circuit, COMP_GROUND, x, y + 130, 0);

    // Step-down transformer (10:1)
    Component *trans = add_comp(circuit, COMP_TRANSFORMER, x + 100, y + 50, 0);
    trans->props.transformer.turns_ratio = 0.1;

    // Bridge rectifier diodes (horizontal 2x2 grid)
    // D1/D3 point right (0 deg), D2/D4 point left (180 deg)
    Component *d1 = add_comp(circuit, COMP_DIODE, x + 260, y, 0);         // Top-left
    Component *d3 = add_comp(circuit, COMP_DIODE, x + 360, y, 0);         // Top-right
    Component *d2 = add_comp(circuit, COMP_DIODE, x + 260, y + 100, 180); // Bottom-left
    Component *d4 = add_comp(circuit, COMP_DIODE, x + 360, y + 100, 180); // Bottom-right

    // Filter capacitor
    Component *cap = add_comp(circuit, COMP_CAPACITOR_ELEC, x + 500, y + 50, 90);
    cap->props.capacitor_elec.capacitance = 1000e-6;

    // Load resistor
    Component *rload = add_comp(circuit, COMP_RESISTOR, x + 570, y + 50, 90);
    rload->props.resistor.resistance = 100.0; rload->props.resistor.power_rating = 5.0;   // ~2.5 W at 16 V: 5 W load resistor

    // Grounds
    Component *gnd2 = add_comp(circuit, COMP_GROUND, x + 500, y + 140, 0);
    Component *gnd3 = add_comp(circuit, COMP_GROUND, x + 570, y + 140, 0);

    // Source to ground
    connect_terminals(circuit, vsrc, 1, gnd1, 0);

    // Get terminal positions
    float vsrc_pos_x, vsrc_pos_y;
    component_get_terminal_pos(vsrc, 0, &vsrc_pos_x, &vsrc_pos_y);
    float p1_x, p1_y, p2_x, p2_y;
    component_get_terminal_pos(trans, 0, &p1_x, &p1_y);
    component_get_terminal_pos(trans, 1, &p2_x, &p2_y);
    float s1_x, s1_y, s2_x, s2_y;
    component_get_terminal_pos(trans, 2, &s1_x, &s1_y);
    component_get_terminal_pos(trans, 3, &s2_x, &s2_y);

    float d1_a_x, d1_a_y, d1_k_x, d1_k_y;
    component_get_terminal_pos(d1, 0, &d1_a_x, &d1_a_y);  // anode left
    component_get_terminal_pos(d1, 1, &d1_k_x, &d1_k_y);  // cathode right

    float d2_a_x, d2_a_y, d2_k_x, d2_k_y;
    component_get_terminal_pos(d2, 0, &d2_a_x, &d2_a_y);  // anode right (180 flip)
    component_get_terminal_pos(d2, 1, &d2_k_x, &d2_k_y);  // cathode left (180 flip)

    float d3_a_x, d3_a_y, d3_k_x, d3_k_y;
    component_get_terminal_pos(d3, 0, &d3_a_x, &d3_a_y);  // anode left
    component_get_terminal_pos(d3, 1, &d3_k_x, &d3_k_y);  // cathode right

    float d4_a_x, d4_a_y, d4_k_x, d4_k_y;
    component_get_terminal_pos(d4, 0, &d4_a_x, &d4_a_y);  // anode right (180 flip)
    component_get_terminal_pos(d4, 1, &d4_k_x, &d4_k_y);  // cathode left (180 flip)

    // Source to transformer primary (route above)
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, vsrc_pos_x, vsrc_pos_y, 5.0f),
                     circuit_find_or_create_node(circuit, vsrc_pos_x, y - 20, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, vsrc_pos_x, y - 20, 5.0f),
                     circuit_find_or_create_node(circuit, p1_x, y - 20, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, p1_x, y - 20, 5.0f),
                     circuit_find_or_create_node(circuit, p1_x, p1_y, 5.0f));
    int prim_top = circuit_find_or_create_node(circuit, p1_x, p1_y, 5.0f);
    vsrc->node_ids[0] = prim_top;
    trans->node_ids[0] = prim_top;

    // Ground to P2 (route below)
    float gnd1_x, gnd1_y;
    component_get_terminal_pos(gnd1, 0, &gnd1_x, &gnd1_y);
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, gnd1_x, gnd1_y, 5.0f),
                     circuit_find_or_create_node(circuit, gnd1_x, y + 120, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, gnd1_x, y + 120, 5.0f),
                     circuit_find_or_create_node(circuit, p2_x, y + 120, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, p2_x, y + 120, 5.0f),
                     circuit_find_or_create_node(circuit, p2_x, p2_y, 5.0f));
    int prim_bot = circuit_find_or_create_node(circuit, p2_x, p2_y, 5.0f);
    trans->node_ids[1] = prim_bot;

    // Left AC junction (D1 anode / D2 cathode), on the diodes' own column. It was 10 px right of
    // it at x+230, so the secondary's wire ran past the column and doubled back - a loose end.
    int left_junc = circuit_find_or_create_node(circuit, d1_a_x, y + 50, 5.0f);

    // S1 to left junction (route down to y+50, then right)
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, s1_x, s1_y, 5.0f),
                     circuit_find_or_create_node(circuit, x + 190, s1_y, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, x + 190, s1_y, 5.0f),
                     circuit_find_or_create_node(circuit, x + 190, y + 50, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, x + 190, y + 50, 5.0f), left_junc);
    trans->node_ids[2] = left_junc;

    // D1 anode to left junction (wire goes directly to terminal)
    circuit_add_wire(circuit, left_junc, circuit_find_or_create_node(circuit, d1_a_x, y + 50, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, d1_a_x, y + 50, 5.0f), d1->node_ids[0]);

    // D2 cathode to left junction (wire goes directly to terminal)
    circuit_add_wire(circuit, left_junc, circuit_find_or_create_node(circuit, d2_k_x, y + 50, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, d2_k_x, y + 50, 5.0f), d2->node_ids[1]);

    // Right AC junction at D3 anode x position
    int right_junc = circuit_find_or_create_node(circuit, d3_a_x, y + 50, 5.0f);

    // S2 to right junction (route below diodes)
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, s2_x, s2_y, 5.0f),
                     circuit_find_or_create_node(circuit, x + 190, s2_y, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, x + 190, s2_y, 5.0f),
                     circuit_find_or_create_node(circuit, x + 190, y + 180, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, x + 190, y + 180, 5.0f),
                     circuit_find_or_create_node(circuit, d3_a_x, y + 180, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, d3_a_x, y + 180, 5.0f), right_junc);
    trans->node_ids[3] = right_junc;

    // D3 anode to right junction (direct vertical connection)
    circuit_add_wire(circuit, right_junc, d3->node_ids[0]);

    // D4 cathode to right junction (wire goes directly to terminal)
    circuit_add_wire(circuit, right_junc, circuit_find_or_create_node(circuit, d4_k_x, y + 50, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, d4_k_x, y + 50, 5.0f), d4->node_ids[1]);

    // DC+ rail (connects D1/D3 cathodes to cap/load)
    int dc_plus = circuit_find_or_create_node(circuit, x + 430, y - 20, 5.0f);

    // D1 cathode to DC+ rail
    circuit_add_wire(circuit, d1->node_ids[1], circuit_find_or_create_node(circuit, d1_k_x, y - 20, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, d1_k_x, y - 20, 5.0f), dc_plus);

    // D3 cathode to DC+ rail
    circuit_add_wire(circuit, d3->node_ids[1], circuit_find_or_create_node(circuit, d3_k_x, y - 20, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, d3_k_x, y - 20, 5.0f), dc_plus);

    // Local return for D2 keeps the secondary clear of DC-.
    Component *rect_gnd = add_comp(circuit, COMP_GROUND, x + 280, y + 140, 0);
    connect_terminals(circuit, rect_gnd, 0, d2, 0);

    int dc_minus = circuit_find_or_create_node(circuit, x + 430, y + 120, 5.0f);
    // D4 anode to DC- rail
    circuit_add_wire(circuit, d4->node_ids[0], circuit_find_or_create_node(circuit, d4_a_x, y + 120, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, d4_a_x, y + 120, 5.0f), dc_minus);

    // DC+ to capacitor and load (use existing terminal nodes)
    circuit_add_wire(circuit, dc_plus, circuit_find_or_create_node(circuit, cap->x, y - 20, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, cap->x, y - 20, 5.0f), cap->node_ids[0]);

    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, cap->x, y - 20, 5.0f),
                     circuit_find_or_create_node(circuit, rload->x, y - 20, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, rload->x, y - 20, 5.0f), rload->node_ids[0]);

    // Ground connections
    connect_terminals(circuit, cap, 1, gnd2, 0);
    connect_terminals(circuit, rload, 1, gnd3, 0);

    // DC- to ground rail
    circuit_add_wire(circuit, dc_minus, circuit_find_or_create_node(circuit, x + 500, y + 120, 5.0f));

    return 12;
}

// American 120V/60Hz to 12V DC Power Supply (horizontal 2x2 bridge)
static int place_ac_dc_american(Circuit *circuit, float x, float y) {
    // Same layout as place_ac_dc_supply but with different capacitor and emphasis on 120V->12V

    // 120V AC source (170V peak for 120V RMS)
    Component *vsrc = add_comp(circuit, COMP_AC_VOLTAGE, x, y + 50, 0);
    if (!vsrc) return 0;
    vsrc->props.ac_voltage.amplitude = 170.0;
    vsrc->props.ac_voltage.frequency = 60.0;

    // Ground for source
    Component *gnd1 = add_comp(circuit, COMP_GROUND, x, y + 130, 0);

    // Step-down transformer (10:1 for ~12V output)
    Component *trans = add_comp(circuit, COMP_TRANSFORMER, x + 100, y + 50, 0);
    trans->props.transformer.turns_ratio = 0.1;

    // Bridge rectifier diodes (horizontal 2x2 grid)
    Component *d1 = add_comp(circuit, COMP_DIODE, x + 260, y, 0);         // Top-left
    Component *d3 = add_comp(circuit, COMP_DIODE, x + 360, y, 0);         // Top-right
    Component *d2 = add_comp(circuit, COMP_DIODE, x + 260, y + 100, 180); // Bottom-left
    Component *d4 = add_comp(circuit, COMP_DIODE, x + 360, y + 100, 180); // Bottom-right

    // Large filter capacitor (2200uF typical for power supply)
    Component *cap = add_comp(circuit, COMP_CAPACITOR_ELEC, x + 500, y + 50, 90);
    cap->props.capacitor_elec.capacitance = 2200e-6;
    cap->props.capacitor_elec.max_voltage = 25.0;

    // Load resistor (100 ohm = ~120mA at 12V)
    Component *rload = add_comp(circuit, COMP_RESISTOR, x + 570, y + 50, 90);
    rload->props.resistor.resistance = 100.0; rload->props.resistor.power_rating = 5.0;   // ~2.5 W at 16 V: 5 W load resistor

    // Grounds
    Component *gnd2 = add_comp(circuit, COMP_GROUND, x + 500, y + 140, 0);
    Component *gnd3 = add_comp(circuit, COMP_GROUND, x + 570, y + 140, 0);

    // Source to ground
    connect_terminals(circuit, vsrc, 1, gnd1, 0);

    // Get terminal positions
    float vsrc_pos_x, vsrc_pos_y;
    component_get_terminal_pos(vsrc, 0, &vsrc_pos_x, &vsrc_pos_y);
    float p1_x, p1_y, p2_x, p2_y;
    component_get_terminal_pos(trans, 0, &p1_x, &p1_y);
    component_get_terminal_pos(trans, 1, &p2_x, &p2_y);
    float s1_x, s1_y, s2_x, s2_y;
    component_get_terminal_pos(trans, 2, &s1_x, &s1_y);
    component_get_terminal_pos(trans, 3, &s2_x, &s2_y);

    float d1_a_x, d1_a_y, d1_k_x, d1_k_y;
    component_get_terminal_pos(d1, 0, &d1_a_x, &d1_a_y);
    component_get_terminal_pos(d1, 1, &d1_k_x, &d1_k_y);

    float d2_a_x, d2_a_y, d2_k_x, d2_k_y;
    component_get_terminal_pos(d2, 0, &d2_a_x, &d2_a_y);
    component_get_terminal_pos(d2, 1, &d2_k_x, &d2_k_y);

    float d3_a_x, d3_a_y, d3_k_x, d3_k_y;
    component_get_terminal_pos(d3, 0, &d3_a_x, &d3_a_y);
    component_get_terminal_pos(d3, 1, &d3_k_x, &d3_k_y);

    float d4_a_x, d4_a_y, d4_k_x, d4_k_y;
    component_get_terminal_pos(d4, 0, &d4_a_x, &d4_a_y);
    component_get_terminal_pos(d4, 1, &d4_k_x, &d4_k_y);

    // Source to transformer primary (route above)
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, vsrc_pos_x, vsrc_pos_y, 5.0f),
                     circuit_find_or_create_node(circuit, vsrc_pos_x, y - 20, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, vsrc_pos_x, y - 20, 5.0f),
                     circuit_find_or_create_node(circuit, p1_x, y - 20, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, p1_x, y - 20, 5.0f),
                     circuit_find_or_create_node(circuit, p1_x, p1_y, 5.0f));
    int prim_top = circuit_find_or_create_node(circuit, p1_x, p1_y, 5.0f);
    vsrc->node_ids[0] = prim_top;
    trans->node_ids[0] = prim_top;

    // Ground to P2 (route below)
    float gnd1_x, gnd1_y;
    component_get_terminal_pos(gnd1, 0, &gnd1_x, &gnd1_y);
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, gnd1_x, gnd1_y, 5.0f),
                     circuit_find_or_create_node(circuit, gnd1_x, y + 120, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, gnd1_x, y + 120, 5.0f),
                     circuit_find_or_create_node(circuit, p2_x, y + 120, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, p2_x, y + 120, 5.0f),
                     circuit_find_or_create_node(circuit, p2_x, p2_y, 5.0f));
    int prim_bot = circuit_find_or_create_node(circuit, p2_x, p2_y, 5.0f);
    trans->node_ids[1] = prim_bot;

    // Left AC junction (D1 anode / D2 cathode), on the diodes' own column. It was 10 px right of
    // it at x+230, so the secondary's wire ran past the column and doubled back - a loose end.
    int left_junc = circuit_find_or_create_node(circuit, d1_a_x, y + 50, 5.0f);

    // S1 to left junction
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, s1_x, s1_y, 5.0f),
                     circuit_find_or_create_node(circuit, x + 190, s1_y, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, x + 190, s1_y, 5.0f),
                     circuit_find_or_create_node(circuit, x + 190, y + 50, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, x + 190, y + 50, 5.0f), left_junc);
    trans->node_ids[2] = left_junc;

    // D1 anode to left junction (wire goes directly to terminal)
    circuit_add_wire(circuit, left_junc, circuit_find_or_create_node(circuit, d1_a_x, y + 50, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, d1_a_x, y + 50, 5.0f), d1->node_ids[0]);

    // D2 cathode to left junction (wire goes directly to terminal)
    circuit_add_wire(circuit, left_junc, circuit_find_or_create_node(circuit, d2_k_x, y + 50, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, d2_k_x, y + 50, 5.0f), d2->node_ids[1]);

    // Right AC junction at D3 anode x position
    int right_junc = circuit_find_or_create_node(circuit, d3_a_x, y + 50, 5.0f);

    // S2 to right junction (route below diodes)
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, s2_x, s2_y, 5.0f),
                     circuit_find_or_create_node(circuit, x + 190, s2_y, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, x + 190, s2_y, 5.0f),
                     circuit_find_or_create_node(circuit, x + 190, y + 180, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, x + 190, y + 180, 5.0f),
                     circuit_find_or_create_node(circuit, d3_a_x, y + 180, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, d3_a_x, y + 180, 5.0f), right_junc);
    trans->node_ids[3] = right_junc;

    // D3 anode to right junction (direct vertical connection)
    circuit_add_wire(circuit, right_junc, d3->node_ids[0]);

    // D4 cathode to right junction (wire goes directly to terminal)
    circuit_add_wire(circuit, right_junc, circuit_find_or_create_node(circuit, d4_k_x, y + 50, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, d4_k_x, y + 50, 5.0f), d4->node_ids[1]);

    // DC+ rail (connects D1/D3 cathodes to cap/load)
    int dc_plus = circuit_find_or_create_node(circuit, x + 430, y - 20, 5.0f);

    // D1 cathode to DC+ rail
    circuit_add_wire(circuit, d1->node_ids[1], circuit_find_or_create_node(circuit, d1_k_x, y - 20, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, d1_k_x, y - 20, 5.0f), dc_plus);

    // D3 cathode to DC+ rail
    circuit_add_wire(circuit, d3->node_ids[1], circuit_find_or_create_node(circuit, d3_k_x, y - 20, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, d3_k_x, y - 20, 5.0f), dc_plus);

    // Local return for D2 keeps the secondary clear of DC-.
    Component *rect_gnd = add_comp(circuit, COMP_GROUND, x + 280, y + 140, 0);
    connect_terminals(circuit, rect_gnd, 0, d2, 0);

    int dc_minus = circuit_find_or_create_node(circuit, x + 430, y + 120, 5.0f);
    // D4 anode to DC- rail
    circuit_add_wire(circuit, d4->node_ids[0], circuit_find_or_create_node(circuit, d4_a_x, y + 120, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, d4_a_x, y + 120, 5.0f), dc_minus);

    // DC+ to capacitor and load (use existing terminal nodes)
    circuit_add_wire(circuit, dc_plus, circuit_find_or_create_node(circuit, cap->x, y - 20, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, cap->x, y - 20, 5.0f), cap->node_ids[0]);

    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, cap->x, y - 20, 5.0f),
                     circuit_find_or_create_node(circuit, rload->x, y - 20, 5.0f));
    circuit_add_wire(circuit, circuit_find_or_create_node(circuit, rload->x, y - 20, 5.0f), rload->node_ids[0]);

    // Ground connections
    connect_terminals(circuit, cap, 1, gnd2, 0);
    connect_terminals(circuit, rload, 1, gnd3, 0);

    // DC- to ground rail
    circuit_add_wire(circuit, dc_minus, circuit_find_or_create_node(circuit, x + 500, y + 120, 5.0f));

    return 12;
}

// =============================================================================
// TI ANALOG CIRCUITS
// =============================================================================

// Difference Amplifier (Subtractor):
// Vout = (V2 - V1) * Rf/R1
// Layout: Power rails at top/bottom, inputs on left, output on right
static int place_difference_amp(Circuit *circuit, float x, float y) {
    // === POWER SUPPLY SECTION (top) ===
    // +12V supply at top
    Component *vcc = add_comp(circuit, COMP_DC_VOLTAGE, x, y - 100, 0);
    if (!vcc) return 0;
    vcc->props.dc_voltage.voltage = 12.0;

    Component *gnd_vcc = add_comp(circuit, COMP_GROUND, x, y - 40, 0);
    connect_terminals(circuit, vcc, 1, gnd_vcc, 0);

    // Decoupling capacitor on positive rail
    Component *c_dec = add_comp(circuit, COMP_CAPACITOR, x + 60, y - 80, 90);
    c_dec->props.capacitor.capacitance = 0.1e-6; // 0.1uF

    // Connect decoupling cap: top to VCC+, bottom to ground
    float vcc_pos_x, vcc_pos_y;
    component_get_terminal_pos(vcc, 0, &vcc_pos_x, &vcc_pos_y);
    float cdec_top_x, cdec_top_y, cdec_bot_x, cdec_bot_y;
    component_get_terminal_pos(c_dec, 0, &cdec_top_x, &cdec_top_y);
    component_get_terminal_pos(c_dec, 1, &cdec_bot_x, &cdec_bot_y);

    int vcc_rail = circuit_find_or_create_node(circuit, vcc_pos_x, y - 160, 5.0f);   /* above the source body, not across it */
    int vcc_node = circuit_find_or_create_node(circuit, vcc_pos_x, vcc_pos_y, 5.0f);
    circuit_add_wire(circuit, vcc_node, vcc_rail);
    vcc->node_ids[0] = vcc_node;

    int cdec_top_node = circuit_find_or_create_node(circuit, cdec_top_x, cdec_top_y, 5.0f);
    int corner_cdec = circuit_find_or_create_node(circuit, cdec_top_x, y - 160, 5.0f);
    circuit_add_wire(circuit, vcc_rail, corner_cdec);
    circuit_add_wire(circuit, corner_cdec, cdec_top_node);
    c_dec->node_ids[0] = cdec_top_node;

    Component *gnd_cdec = add_comp(circuit, COMP_GROUND, x + 60, y - 20, 0);
    connect_terminals(circuit, c_dec, 1, gnd_cdec, 0);

    // === INPUT SECTION (left side) ===
    // AC source for V1 (input signal)
    Component *v1 = add_comp(circuit, COMP_AC_VOLTAGE, x, y + 40, 0);
    v1->props.ac_voltage.amplitude = 1.0;
    v1->props.ac_voltage.frequency = 1000.0;
    Component *gnd1 = add_comp(circuit, COMP_GROUND, x, y + 100, 0);
    connect_terminals(circuit, v1, 1, gnd1, 0);

    // DC source for V2 (reference input)
    Component *v2 = add_comp(circuit, COMP_DC_VOLTAGE, x, y + 180, 0);
    v2->props.dc_voltage.voltage = 0.5;
    Component *gnd2 = add_comp(circuit, COMP_GROUND, x, y + 240, 0);
    connect_terminals(circuit, v2, 1, gnd2, 0);

    // === OP-AMP AND RESISTOR NETWORK (center) ===
    // R1 (V1 to inverting input)
    Component *r1 = add_comp(circuit, COMP_RESISTOR, x + 140, y + 20, 0);
    r1->props.resistor.resistance = 10000.0;

    // R2 (V2 to non-inverting input)
    Component *r2 = add_comp(circuit, COMP_RESISTOR, x + 140, y + 140, 0);
    r2->props.resistor.resistance = 10000.0;

    // Op-amp
    Component *opamp = add_comp(circuit, COMP_OPAMP, x + 280, y + 60, 0);
    opamp->props.opamp.gain = 100000.0;
    opamp->props.opamp.ideal = true;

    // Rf (feedback resistor)
    Component *rf = add_comp(circuit, COMP_RESISTOR, x + 280, y - 20, 0);
    rf->props.resistor.resistance = 10000.0;

    // R3 (non-inverting to ground)
    Component *r3 = add_comp(circuit, COMP_RESISTOR, x + 220, y + 180, 90);
    r3->props.resistor.resistance = 10000.0;
    Component *gnd3 = add_comp(circuit, COMP_GROUND, x + 220, y + 240, 0);
    connect_terminals(circuit, r3, 1, gnd3, 0);

    // === OUTPUT SECTION (right side) ===
    // Output load resistor
    Component *rload = add_comp(circuit, COMP_RESISTOR, x + 400, y + 100, 90);
    rload->props.resistor.resistance = 10000.0;
    Component *gnd_load = add_comp(circuit, COMP_GROUND, x + 400, y + 160, 0);
    connect_terminals(circuit, rload, 1, gnd_load, 0);

    // === WIRING ===
    // V1 to R1 (up then right)
    float v1_pos_x, v1_pos_y;
    component_get_terminal_pos(v1, 0, &v1_pos_x, &v1_pos_y);
    float r1_left_x, r1_left_y;
    component_get_terminal_pos(r1, 0, &r1_left_x, &r1_left_y);

    int v1_node = circuit_find_or_create_node(circuit, v1_pos_x, v1_pos_y, 5.0f);
    /* turn at R1's column on the source's own row: turning at (v1_pos_x, r1_left_y) puts
       the corner inside the source symbol, and the wire out of it runs through the body */
    int v1_corner = circuit_find_or_create_node(circuit, r1_left_x, v1_pos_y, 5.0f);
    int r1_left_node = circuit_find_or_create_node(circuit, r1_left_x, r1_left_y, 5.0f);
    circuit_add_wire(circuit, v1_node, v1_corner);
    circuit_add_wire(circuit, v1_corner, r1_left_node);
    v1->node_ids[0] = v1_node;
    r1->node_ids[0] = r1_left_node;

    // V2 to R2 (up then right)
    float v2_pos_x, v2_pos_y;
    component_get_terminal_pos(v2, 0, &v2_pos_x, &v2_pos_y);
    float r2_left_x, r2_left_y;
    component_get_terminal_pos(r2, 0, &r2_left_x, &r2_left_y);

    int v2_node = circuit_find_or_create_node(circuit, v2_pos_x, v2_pos_y, 5.0f);
    int v2_corner = circuit_find_or_create_node(circuit, v2_pos_x, r2_left_y, 5.0f);
    int r2_left_node = circuit_find_or_create_node(circuit, r2_left_x, r2_left_y, 5.0f);
    circuit_add_wire(circuit, v2_node, v2_corner);
    circuit_add_wire(circuit, v2_corner, r2_left_node);
    v2->node_ids[0] = v2_node;
    r2->node_ids[0] = r2_left_node;

    // R1 to inverting junction (continues to Rf)
    float r1_right_x, r1_right_y;
    component_get_terminal_pos(r1, 1, &r1_right_x, &r1_right_y);
    float opamp_inv_x, opamp_inv_y;
    component_get_terminal_pos(opamp, 0, &opamp_inv_x, &opamp_inv_y);
    float rf_left_x, rf_left_y;
    component_get_terminal_pos(rf, 0, &rf_left_x, &rf_left_y);

    int inv_junc = circuit_find_or_create_node(circuit, r1_right_x, r1_right_y, 5.0f);
    r1->node_ids[1] = inv_junc;

    // Junction down to op-amp inverting
    int inv_corner = circuit_find_or_create_node(circuit, r1_right_x, opamp_inv_y, 5.0f);
    int opamp_inv_node = circuit_find_or_create_node(circuit, opamp_inv_x, opamp_inv_y, 5.0f);
    circuit_add_wire(circuit, inv_junc, inv_corner);
    circuit_add_wire(circuit, inv_corner, opamp_inv_node);
    opamp->node_ids[0] = opamp_inv_node;

    // Junction up to Rf left
    int rf_corner = circuit_find_or_create_node(circuit, r1_right_x, rf_left_y, 5.0f);
    int rf_left_node = circuit_find_or_create_node(circuit, rf_left_x, rf_left_y, 5.0f);
    circuit_add_wire(circuit, inv_junc, rf_corner);
    circuit_add_wire(circuit, rf_corner, rf_left_node);
    rf->node_ids[0] = rf_left_node;

    // R2 to non-inverting junction (continues to R3)
    float r2_right_x, r2_right_y;
    component_get_terminal_pos(r2, 1, &r2_right_x, &r2_right_y);
    float opamp_noninv_x, opamp_noninv_y;
    component_get_terminal_pos(opamp, 1, &opamp_noninv_x, &opamp_noninv_y);
    float r3_top_x, r3_top_y;
    component_get_terminal_pos(r3, 0, &r3_top_x, &r3_top_y);

    int noninv_junc = circuit_find_or_create_node(circuit, r2_right_x, r2_right_y, 5.0f);
    r2->node_ids[1] = noninv_junc;

    // Junction up to op-amp non-inverting
    int noninv_corner = circuit_find_or_create_node(circuit, r2_right_x, opamp_noninv_y, 5.0f);
    int opamp_noninv_node = circuit_find_or_create_node(circuit, opamp_noninv_x, opamp_noninv_y, 5.0f);
    circuit_add_wire(circuit, noninv_junc, noninv_corner);
    circuit_add_wire(circuit, noninv_corner, opamp_noninv_node);
    opamp->node_ids[1] = opamp_noninv_node;

    // Junction down to R3 top
    int r3_corner = circuit_find_or_create_node(circuit, r2_right_x, r3_top_y, 5.0f);
    int r3_top_node = circuit_find_or_create_node(circuit, r3_top_x, r3_top_y, 5.0f);
    circuit_add_wire(circuit, noninv_junc, r3_corner);
    circuit_add_wire(circuit, r3_corner, r3_top_node);
    r3->node_ids[0] = r3_top_node;

    // Rf right to output junction
    float rf_right_x, rf_right_y;
    component_get_terminal_pos(rf, 1, &rf_right_x, &rf_right_y);
    float opamp_out_x, opamp_out_y;
    component_get_terminal_pos(opamp, 2, &opamp_out_x, &opamp_out_y);
    float rload_top_x, rload_top_y;
    component_get_terminal_pos(rload, 0, &rload_top_x, &rload_top_y);

    int out_junc = circuit_find_or_create_node(circuit, opamp_out_x + 40, opamp_out_y, 5.0f);
    int opamp_out_node = circuit_find_or_create_node(circuit, opamp_out_x, opamp_out_y, 5.0f);
    circuit_add_wire(circuit, opamp_out_node, out_junc);
    opamp->node_ids[2] = opamp_out_node;

    // Rf right down to output level
    int rf_right_node = circuit_find_or_create_node(circuit, rf_right_x, rf_right_y, 5.0f);
    int rf_out_corner = circuit_find_or_create_node(circuit, rf_right_x, opamp_out_y, 5.0f);
    circuit_add_wire(circuit, rf_right_node, rf_out_corner);
    circuit_add_wire(circuit, rf_out_corner, out_junc);
    rf->node_ids[1] = rf_right_node;

    // Output to load resistor
    int rload_top_node = circuit_find_or_create_node(circuit, rload_top_x, rload_top_y, 5.0f);
    int load_corner = circuit_find_or_create_node(circuit, rload_top_x, opamp_out_y, 5.0f);
    circuit_add_wire(circuit, out_junc, load_corner);
    circuit_add_wire(circuit, load_corner, rload_top_node);
    rload->node_ids[0] = rload_top_node;

    return 17;
}

// Transimpedance Amplifier (Current to Voltage Converter):
// Vout = -Iin * Rf
// Layout: Power rails at top, current source on left, output on right
static int place_transimpedance(Circuit *circuit, float x, float y) {
    // === POWER SUPPLY SECTION (top) ===
    Component *vcc = add_comp(circuit, COMP_DC_VOLTAGE, x, y - 100, 0);
    if (!vcc) return 0;
    vcc->props.dc_voltage.voltage = 12.0;
    Component *gnd_vcc = add_comp(circuit, COMP_GROUND, x, y - 40, 0);
    connect_terminals(circuit, vcc, 1, gnd_vcc, 0);

    // Decoupling capacitor
    Component *c_dec = add_comp(circuit, COMP_CAPACITOR, x + 60, y - 80, 90);
    c_dec->props.capacitor.capacitance = 0.1e-6;

    float vcc_pos_x, vcc_pos_y;
    component_get_terminal_pos(vcc, 0, &vcc_pos_x, &vcc_pos_y);
    float cdec_top_x, cdec_top_y;
    component_get_terminal_pos(c_dec, 0, &cdec_top_x, &cdec_top_y);

    int vcc_rail = circuit_find_or_create_node(circuit, vcc_pos_x, y - 160, 5.0f);   /* above the source body, not across it */
    int vcc_node = circuit_find_or_create_node(circuit, vcc_pos_x, vcc_pos_y, 5.0f);
    circuit_add_wire(circuit, vcc_node, vcc_rail);
    vcc->node_ids[0] = vcc_node;

    int cdec_top_node = circuit_find_or_create_node(circuit, cdec_top_x, cdec_top_y, 5.0f);
    int corner_cdec = circuit_find_or_create_node(circuit, cdec_top_x, y - 160, 5.0f);
    circuit_add_wire(circuit, vcc_rail, corner_cdec);
    circuit_add_wire(circuit, corner_cdec, cdec_top_node);
    c_dec->node_ids[0] = cdec_top_node;

    Component *gnd_cdec = add_comp(circuit, COMP_GROUND, x + 60, y - 20, 0);
    connect_terminals(circuit, c_dec, 1, gnd_cdec, 0);

    // === INPUT SECTION (left side) ===
    // Current source to simulate photodiode
    Component *isrc = add_comp(circuit, COMP_DC_CURRENT, x, y + 40, 0);
    isrc->props.dc_current.current = 0.001; // 1mA
    Component *gnd1 = add_comp(circuit, COMP_GROUND, x, y + 100, 0);
    connect_terminals(circuit, isrc, 1, gnd1, 0);

    // === OP-AMP SECTION (center) ===
    Component *opamp = add_comp(circuit, COMP_OPAMP, x + 200, y + 20, 0);
    opamp->props.opamp.gain = 100000.0;
    opamp->props.opamp.ideal = true;

    // Feedback resistor
    Component *rf = add_comp(circuit, COMP_RESISTOR, x + 200, y - 40, 0);
    rf->props.resistor.resistance = 10000.0; // 10k: 1mA * 10k = 10V

    // Non-inverting input to ground
    Component *gnd2 = add_comp(circuit, COMP_GROUND, x + 160, y + 100, 0);

    // === OUTPUT SECTION (right side) ===
    Component *rload = add_comp(circuit, COMP_RESISTOR, x + 340, y + 60, 90);
    rload->props.resistor.resistance = 10000.0;
    Component *gnd_load = add_comp(circuit, COMP_GROUND, x + 340, y + 120, 0);
    connect_terminals(circuit, rload, 1, gnd_load, 0);

    // === WIRING ===
    // Current source to inverting junction
    float isrc_pos_x, isrc_pos_y;
    component_get_terminal_pos(isrc, 0, &isrc_pos_x, &isrc_pos_y);
    float opamp_inv_x, opamp_inv_y;
    component_get_terminal_pos(opamp, 0, &opamp_inv_x, &opamp_inv_y);
    float rf_left_x, rf_left_y;
    component_get_terminal_pos(rf, 0, &rf_left_x, &rf_left_y);

    int inv_junc = circuit_find_or_create_node(circuit, rf_left_x, opamp_inv_y, 5.0f);

    int isrc_node = circuit_find_or_create_node(circuit, isrc_pos_x, isrc_pos_y, 5.0f);
    int isrc_corner = circuit_find_or_create_node(circuit, isrc_pos_x, opamp_inv_y, 5.0f);
    circuit_add_wire(circuit, isrc_node, isrc_corner);
    circuit_add_wire(circuit, isrc_corner, inv_junc);
    isrc->node_ids[0] = isrc_node;

    // Junction to op-amp inverting
    int opamp_inv_node = circuit_find_or_create_node(circuit, opamp_inv_x, opamp_inv_y, 5.0f);
    circuit_add_wire(circuit, inv_junc, opamp_inv_node);
    opamp->node_ids[0] = opamp_inv_node;

    // Junction up to Rf left
    int rf_left_node = circuit_find_or_create_node(circuit, rf_left_x, rf_left_y, 5.0f);
    circuit_add_wire(circuit, inv_junc, rf_left_node);
    rf->node_ids[0] = rf_left_node;

    // Op-amp non-inverting to ground
    float opamp_noninv_x, opamp_noninv_y;
    component_get_terminal_pos(opamp, 1, &opamp_noninv_x, &opamp_noninv_y);
    float gnd2_x, gnd2_y;
    component_get_terminal_pos(gnd2, 0, &gnd2_x, &gnd2_y);

    int opamp_noninv_node = circuit_find_or_create_node(circuit, opamp_noninv_x, opamp_noninv_y, 5.0f);
    int gnd2_corner = circuit_find_or_create_node(circuit, gnd2_x, opamp_noninv_y, 5.0f);
    int gnd2_node = circuit_find_or_create_node(circuit, gnd2_x, gnd2_y, 5.0f);
    circuit_add_wire(circuit, opamp_noninv_node, gnd2_corner);
    circuit_add_wire(circuit, gnd2_corner, gnd2_node);
    opamp->node_ids[1] = opamp_noninv_node;
    gnd2->node_ids[0] = gnd2_node;

    // Rf right to output junction
    float rf_right_x, rf_right_y;
    component_get_terminal_pos(rf, 1, &rf_right_x, &rf_right_y);
    float opamp_out_x, opamp_out_y;
    component_get_terminal_pos(opamp, 2, &opamp_out_x, &opamp_out_y);
    float rload_top_x, rload_top_y;
    component_get_terminal_pos(rload, 0, &rload_top_x, &rload_top_y);

    int out_junc = circuit_find_or_create_node(circuit, opamp_out_x + 40, opamp_out_y, 5.0f);
    int opamp_out_node = circuit_find_or_create_node(circuit, opamp_out_x, opamp_out_y, 5.0f);
    circuit_add_wire(circuit, opamp_out_node, out_junc);
    opamp->node_ids[2] = opamp_out_node;

    int rf_right_node = circuit_find_or_create_node(circuit, rf_right_x, rf_right_y, 5.0f);
    int rf_out_corner = circuit_find_or_create_node(circuit, rf_right_x, opamp_out_y, 5.0f);
    circuit_add_wire(circuit, rf_right_node, rf_out_corner);
    circuit_add_wire(circuit, rf_out_corner, out_junc);
    rf->node_ids[1] = rf_right_node;

    // Output to load resistor
    int rload_top_node = circuit_find_or_create_node(circuit, rload_top_x, rload_top_y, 5.0f);
    int load_corner = circuit_find_or_create_node(circuit, rload_top_x, opamp_out_y, 5.0f);
    circuit_add_wire(circuit, out_junc, load_corner);
    circuit_add_wire(circuit, load_corner, rload_top_node);
    rload->node_ids[0] = rload_top_node;

    return 11;
}

// Instrumentation Amplifier (Three Op-Amp):
// High CMRR differential amplifier
static int place_instr_amp(Circuit *circuit, float x, float y) {
    // Three op-amp instrumentation amplifier
    // First stage: two coupled amplifiers for high input impedance
    // Second stage: difference amplifier

    // Input sources
    Component *v1 = add_comp(circuit, COMP_AC_VOLTAGE, x + 140, y - 40, 0);
    if (!v1) return 0;
    v1->props.ac_voltage.amplitude = 0.1;
    v1->props.ac_voltage.frequency = 1000.0;

    Component *gnd1 = add_comp(circuit, COMP_GROUND, x + 140, y + 20, 0);

    Component *v2 = add_comp(circuit, COMP_DC_VOLTAGE, x + 140, y + 200, 0);
    v2->props.dc_voltage.voltage = 0.05;

    Component *gnd2 = add_comp(circuit, COMP_GROUND, x + 140, y + 260, 0);

    // First stage op-amps (buffers with gain set by Rg)
    Component *op1 = add_comp(circuit, COMP_OPAMP, x + 240, y - 100, 0);
    op1->props.opamp.ideal = true;

    Component *op2 = add_comp(circuit, COMP_OPAMP, x + 240, y + 140, 0);
    op2->props.opamp.ideal = true;

    // Gain resistor Rg between the two first-stage outputs
    Component *rg = add_comp(circuit, COMP_RESISTOR, x - 60, y + 20, 90);
    rg->props.resistor.resistance = 1000.0; // Gain = 1 + 2*R/Rg

    // Feedback resistors for first stage
    Component *r1a = add_comp(circuit, COMP_RESISTOR, x + 240, y - 180, 180);
    r1a->props.resistor.resistance = 10000.0;

    Component *r1b = add_comp(circuit, COMP_RESISTOR, x + 240, y + 60, 0);
    r1b->props.resistor.resistance = 10000.0;

    // Second stage (difference amplifier)
    Component *op3 = add_comp(circuit, COMP_OPAMP, x + 480, y + 40, 0);
    op3->props.opamp.ideal = true;

    Component *r2a = add_comp(circuit, COMP_RESISTOR, x + 400, y - 20, 0);
    r2a->props.resistor.resistance = 10000.0;

    Component *r2b = add_comp(circuit, COMP_RESISTOR, x + 400, y + 100, 0);
    r2b->props.resistor.resistance = 10000.0;

    Component *rf = add_comp(circuit, COMP_RESISTOR, x + 480, y - 20, 0);
    rf->props.resistor.resistance = 10000.0;

    Component *r3 = add_comp(circuit, COMP_RESISTOR, x + 440, y + 140, 90);
    r3->props.resistor.resistance = 10000.0;

    Component *gnd3 = add_comp(circuit, COMP_GROUND, x + 440, y + 200, 0);

    // Connect input sources to ground
    connect_terminals(circuit, v1, 1, gnd1, 0);
    connect_terminals(circuit, v2, 1, gnd2, 0);

    // Connect R3 to ground
    connect_terminals(circuit, r3, 1, gnd3, 0);

    // Rg links the two feedback taps on the input side of the amplifiers.
    connect_terminals(circuit, v1, 0, op1, 1);
    connect_terminals(circuit, v2, 0, op2, 1);
    connect_terminals(circuit, op1, 0, rg, 0);
    connect_terminals(circuit, op2, 0, rg, 1);
    connect_terminals(circuit, r1a, 1, op1, 0);
    connect_terminals(circuit, r1b, 0, op2, 0);
    connect_terminals(circuit, r1a, 0, op1, 2);
    connect_terminals(circuit, r1b, 1, op2, 2);

    connect_terminals(circuit, op1, 2, r2a, 0);
    connect_terminals(circuit, op2, 2, r2b, 0);
    connect_terminals(circuit, r2a, 1, op3, 0);
    connect_terminals(circuit, r2a, 1, rf, 0);
    connect_terminals(circuit, r2b, 1, op3, 1);
    connect_terminals(circuit, r2b, 1, r3, 0);
    connect_terminals(circuit, rf, 1, op3, 2);
    return 15;
}

// Sallen-Key Low Pass Filter (2nd Order):
// Unity gain version with fc = 1/(2*pi*R*C)
// Layout: Power rail at top, input left, output right
static int place_sallen_key_lp(Circuit *circuit, float x, float y) {
    // === POWER SUPPLY (top) ===
    Component *vcc = add_comp(circuit, COMP_DC_VOLTAGE, x, y - 100, 0);
    if (!vcc) return 0;
    vcc->props.dc_voltage.voltage = 12.0;
    Component *gnd_vcc = add_comp(circuit, COMP_GROUND, x, y - 40, 0);
    connect_terminals(circuit, vcc, 1, gnd_vcc, 0);

    // Decoupling capacitor
    Component *c_dec = add_comp(circuit, COMP_CAPACITOR, x + 60, y - 80, 90);
    c_dec->props.capacitor.capacitance = 0.1e-6;

    float vcc_pos_x, vcc_pos_y;
    component_get_terminal_pos(vcc, 0, &vcc_pos_x, &vcc_pos_y);
    float cdec_top_x, cdec_top_y;
    component_get_terminal_pos(c_dec, 0, &cdec_top_x, &cdec_top_y);

    int vcc_rail = circuit_find_or_create_node(circuit, vcc_pos_x, y - 160, 5.0f);   /* above the source body, not across it */
    int vcc_node = circuit_find_or_create_node(circuit, vcc_pos_x, vcc_pos_y, 5.0f);
    circuit_add_wire(circuit, vcc_node, vcc_rail);
    vcc->node_ids[0] = vcc_node;

    int cdec_top_node = circuit_find_or_create_node(circuit, cdec_top_x, cdec_top_y, 5.0f);
    int corner_cdec = circuit_find_or_create_node(circuit, cdec_top_x, y - 160, 5.0f);
    circuit_add_wire(circuit, vcc_rail, corner_cdec);
    circuit_add_wire(circuit, corner_cdec, cdec_top_node);
    c_dec->node_ids[0] = cdec_top_node;

    Component *gnd_cdec = add_comp(circuit, COMP_GROUND, x + 60, y - 20, 0);
    connect_terminals(circuit, c_dec, 1, gnd_cdec, 0);

    // === INPUT SECTION (left) ===
    Component *vsrc = add_comp(circuit, COMP_AC_VOLTAGE, x, y + 40, 0);
    vsrc->props.ac_voltage.amplitude = 1.0;
    vsrc->props.ac_voltage.frequency = 1000.0;
    // Frequency sweep 100 Hz -> 20000 Hz (log, 3 s each way, repeating) so the filter's
    // pass/stop behaviour is visible live; the readout under the source shows f.
    vsrc->props.ac_voltage.frequency_sweep.enabled = true;
    vsrc->props.ac_voltage.frequency_sweep.mode = SWEEP_LOG;
    vsrc->props.ac_voltage.frequency_sweep.start_value = 100;
    vsrc->props.ac_voltage.frequency_sweep.end_value = 20000;
    vsrc->props.ac_voltage.frequency_sweep.sweep_time = 3;
    vsrc->props.ac_voltage.frequency_sweep.repeat = true;
    vsrc->props.ac_voltage.frequency_sweep.bidirectional = true;
    Component *gnd1 = add_comp(circuit, COMP_GROUND, x, y + 100, 0);
    connect_terminals(circuit, vsrc, 1, gnd1, 0);

    // === FILTER NETWORK ===
    // R1 (series input)
    Component *r1 = add_comp(circuit, COMP_RESISTOR, x + 140, y + 20, 0);
    r1->props.resistor.resistance = 10000.0;

    // R2 (series)
    Component *r2 = add_comp(circuit, COMP_RESISTOR, x + 240, y + 20, 0);
    r2->props.resistor.resistance = 10000.0;

    // C1 (from R1-R2 junction to output - feedback)
    Component *c1 = add_comp(circuit, COMP_CAPACITOR, x + 190, y - 40, 0);
    c1->props.capacitor.capacitance = 10e-9;

    // C2 (from R2 output to ground)
    /* Hangs below R2's row rather than straddling it, so the wire from R2 to the op-amp's +
       input passes over clear air instead of through the capacitor. */
    Component *c2 = add_comp(circuit, COMP_CAPACITOR, x + 320, y + 120, 90);
    c2->props.capacitor.capacitance = 10e-9;
    Component *gnd2 = add_comp(circuit, COMP_GROUND, x + 320, y + 180, 0);
    connect_terminals(circuit, c2, 1, gnd2, 0);

    // === OP-AMP (unity gain buffer) ===
    Component *opamp = add_comp(circuit, COMP_OPAMP, x + 400, y + 20, 0);
    opamp->props.opamp.ideal = true;

    // === OUTPUT SECTION (right) ===
    Component *rload = add_comp(circuit, COMP_RESISTOR, x + 500, y + 60, 90);
    rload->props.resistor.resistance = 10000.0;
    Component *gnd_load = add_comp(circuit, COMP_GROUND, x + 500, y + 120, 0);
    connect_terminals(circuit, rload, 1, gnd_load, 0);

    // === WIRING ===
    // Source to R1
    float vsrc_pos_x, vsrc_pos_y;
    component_get_terminal_pos(vsrc, 0, &vsrc_pos_x, &vsrc_pos_y);
    float r1_left_x, r1_left_y;
    component_get_terminal_pos(r1, 0, &r1_left_x, &r1_left_y);

    int vsrc_node = circuit_find_or_create_node(circuit, vsrc_pos_x, vsrc_pos_y, 5.0f);
    int vsrc_corner = circuit_find_or_create_node(circuit, r1_left_x, vsrc_pos_y, 5.0f);
    int r1_left_node = circuit_find_or_create_node(circuit, r1_left_x, r1_left_y, 5.0f);
    circuit_add_wire(circuit, vsrc_node, vsrc_corner);
    circuit_add_wire(circuit, vsrc_corner, r1_left_node);
    vsrc->node_ids[0] = vsrc_node;
    r1->node_ids[0] = r1_left_node;

    // R1 to R2 junction
    float r1_right_x, r1_right_y;
    component_get_terminal_pos(r1, 1, &r1_right_x, &r1_right_y);
    float r2_left_x, r2_left_y;
    component_get_terminal_pos(r2, 0, &r2_left_x, &r2_left_y);

    int junc1 = circuit_find_or_create_node(circuit, r1_right_x, r1_right_y, 5.0f);
    int r2_left_node = circuit_find_or_create_node(circuit, r2_left_x, r2_left_y, 5.0f);
    circuit_add_wire(circuit, junc1, r2_left_node);
    r1->node_ids[1] = junc1;
    r2->node_ids[0] = r2_left_node;

    // C1 left to junction (up from junction)
    float c1_left_x, c1_left_y;
    component_get_terminal_pos(c1, 0, &c1_left_x, &c1_left_y);

    /* R1 and C1 overlap in x - C1's left terminal is above R1's body - so neither a turn at
       R1's column (through C1) nor one at C1's column (through R1) works. Step up out of R1's
       row first, then across, then up into the terminal. */
    float step_y = (r1_right_y + c1_left_y) / 2 + 5.0f;
    int step_a = circuit_find_or_create_node(circuit, r1_right_x, step_y, 5.0f);
    int step_b = circuit_find_or_create_node(circuit, c1_left_x, step_y, 5.0f);
    int c1_left_node = circuit_find_or_create_node(circuit, c1_left_x, c1_left_y, 5.0f);
    circuit_add_wire(circuit, junc1, step_a);
    circuit_add_wire(circuit, step_a, step_b);
    circuit_add_wire(circuit, step_b, c1_left_node);
    c1->node_ids[0] = c1_left_node;

    // R2 to op-amp non-inverting and C2
    float r2_right_x, r2_right_y;
    component_get_terminal_pos(r2, 1, &r2_right_x, &r2_right_y);
    float opamp_noninv_x, opamp_noninv_y;
    component_get_terminal_pos(opamp, 1, &opamp_noninv_x, &opamp_noninv_y);
    float c2_top_x, c2_top_y;
    component_get_terminal_pos(c2, 0, &c2_top_x, &c2_top_y);

    int junc2 = circuit_find_or_create_node(circuit, r2_right_x, r2_right_y, 5.0f);
    r2->node_ids[1] = junc2;

    // To C2
    /* Along C2's top terminal row and then across, rather than turning at (c2_x, r2_y) - that
       corner sits between C2's plates, so the wire left the capacitor through its own side. */
    int c2_top_node = circuit_find_or_create_node(circuit, c2_top_x, c2_top_y, 5.0f);
    int c2_corner = circuit_find_or_create_node(circuit, r2_right_x, c2_top_y, 5.0f);
    circuit_add_wire(circuit, junc2, c2_corner);
    circuit_add_wire(circuit, c2_corner, c2_top_node);
    c2->node_ids[0] = c2_top_node;

    /* To the op-amp's + input, straight along R2's own row. This used to turn at C2's column
       and travel the last stretch at C2's terminal height, which put it through the capacitor;
       both branches leave R2's junction instead, and C2 hangs below the row. */
    int opamp_noninv_node = circuit_find_or_create_node(circuit, opamp_noninv_x, opamp_noninv_y, 5.0f);
    int noninv_corner = circuit_find_or_create_node(circuit, r2_right_x, opamp_noninv_y, 5.0f);
    circuit_add_wire(circuit, junc2, noninv_corner);
    circuit_add_wire(circuit, noninv_corner, opamp_noninv_node);
    opamp->node_ids[1] = opamp_noninv_node;

    // Op-amp inverting to output (unity gain feedback)
    float opamp_inv_x, opamp_inv_y;
    component_get_terminal_pos(opamp, 0, &opamp_inv_x, &opamp_inv_y);
    float opamp_out_x, opamp_out_y;
    component_get_terminal_pos(opamp, 2, &opamp_out_x, &opamp_out_y);
    float rload_top_x, rload_top_y;
    component_get_terminal_pos(rload, 0, &rload_top_x, &rload_top_y);

    int opamp_inv_node = circuit_find_or_create_node(circuit, opamp_inv_x, opamp_inv_y, 5.0f);
    int opamp_out_node = circuit_find_or_create_node(circuit, opamp_out_x, opamp_out_y, 5.0f);
    int out_junc = circuit_find_or_create_node(circuit, opamp_out_x + 20, opamp_out_y, 5.0f);
    circuit_add_wire(circuit, opamp_out_node, out_junc);
    opamp->node_ids[0] = opamp_inv_node;
    opamp->node_ids[2] = opamp_out_node;

    // C1 right to output junction, over the op-amp, and the inverting input up to the same wire
    float c1_right_x, c1_right_y;
    component_get_terminal_pos(c1, 1, &c1_right_x, &c1_right_y);

    int c1_right_node = circuit_find_or_create_node(circuit, c1_right_x, c1_right_y, 5.0f);
    int c1_out_corner = circuit_find_or_create_node(circuit, opamp_out_x + 20, c1_right_y, 5.0f);
    int feedback_tap = circuit_find_or_create_node(circuit, opamp_inv_x, c1_right_y, 5.0f);
    circuit_add_wire(circuit, c1_right_node, feedback_tap);
    circuit_add_wire(circuit, feedback_tap, c1_out_corner);
    circuit_add_wire(circuit, feedback_tap, opamp_inv_node);
    circuit_add_wire(circuit, c1_out_corner, out_junc);
    c1->node_ids[1] = c1_right_node;

    // Output to load resistor
    int rload_top_node = circuit_find_or_create_node(circuit, rload_top_x, rload_top_y, 5.0f);
    int load_corner = circuit_find_or_create_node(circuit, rload_top_x, opamp_out_y, 5.0f);
    circuit_add_wire(circuit, out_junc, load_corner);
    circuit_add_wire(circuit, load_corner, rload_top_node);
    rload->node_ids[0] = rload_top_node;

    return 15;
}

// Active Band Pass Filter (Multiple Feedback topology)
// Layout: Power rail at top, input left, output right
static int place_bandpass_active(Circuit *circuit, float x, float y) {
    // === POWER SUPPLY (top) ===
    Component *vcc = add_comp(circuit, COMP_DC_VOLTAGE, x, y - 100, 0);
    if (!vcc) return 0;
    vcc->props.dc_voltage.voltage = 12.0;
    Component *gnd_vcc = add_comp(circuit, COMP_GROUND, x, y - 40, 0);
    connect_terminals(circuit, vcc, 1, gnd_vcc, 0);

    // Decoupling capacitor
    Component *c_dec = add_comp(circuit, COMP_CAPACITOR, x + 60, y - 80, 90);
    c_dec->props.capacitor.capacitance = 0.1e-6;

    float vcc_pos_x, vcc_pos_y;
    component_get_terminal_pos(vcc, 0, &vcc_pos_x, &vcc_pos_y);
    float cdec_top_x, cdec_top_y;
    component_get_terminal_pos(c_dec, 0, &cdec_top_x, &cdec_top_y);

    int vcc_rail = circuit_find_or_create_node(circuit, vcc_pos_x, y - 160, 5.0f);   /* above the source body, not across it */
    int vcc_node = circuit_find_or_create_node(circuit, vcc_pos_x, vcc_pos_y, 5.0f);
    wire_ortho(circuit, vcc_node, vcc_rail);
    vcc->node_ids[0] = vcc_node;

    int cdec_top_node = circuit_find_or_create_node(circuit, cdec_top_x, cdec_top_y, 5.0f);
    int corner_cdec = circuit_find_or_create_node(circuit, cdec_top_x, y - 160, 5.0f);
    wire_ortho(circuit, vcc_rail, corner_cdec);
    wire_ortho(circuit, corner_cdec, cdec_top_node);
    c_dec->node_ids[0] = cdec_top_node;

    Component *gnd_cdec = add_comp(circuit, COMP_GROUND, x + 60, y - 20, 0);
    connect_terminals(circuit, c_dec, 1, gnd_cdec, 0);

    // === INPUT SECTION (left) ===
    Component *vsrc = add_comp(circuit, COMP_AC_VOLTAGE, x, y + 40, 0);
    vsrc->props.ac_voltage.amplitude = 1.0;
    vsrc->props.ac_voltage.frequency = 1000.0;
    // Frequency sweep 100 Hz -> 20000 Hz (log, 3 s each way, repeating) so the filter's
    // pass/stop behaviour is visible live; the readout under the source shows f.
    vsrc->props.ac_voltage.frequency_sweep.enabled = true;
    vsrc->props.ac_voltage.frequency_sweep.mode = SWEEP_LOG;
    vsrc->props.ac_voltage.frequency_sweep.start_value = 100;
    vsrc->props.ac_voltage.frequency_sweep.end_value = 20000;
    vsrc->props.ac_voltage.frequency_sweep.sweep_time = 3;
    vsrc->props.ac_voltage.frequency_sweep.repeat = true;
    vsrc->props.ac_voltage.frequency_sweep.bidirectional = true;
    Component *gnd1 = add_comp(circuit, COMP_GROUND, x, y + 100, 0);
    connect_terminals(circuit, vsrc, 1, gnd1, 0);

    // === FILTER NETWORK ===
    // Input resistor R1
    Component *r1 = add_comp(circuit, COMP_RESISTOR, x + 140, y + 20, 0);
    r1->props.resistor.resistance = 10000.0;

    // Feedback capacitor C1 (input to inverting)
    Component *c1 = add_comp(circuit, COMP_CAPACITOR, x + 60, y + 20, 0);   // series input cap: (20,20)-(100,20), right end = R1 left
    c1->props.capacitor.capacitance = 10e-9;

    // Feedback resistor R2 (inverting to output)
    Component *r2 = add_comp(circuit, COMP_RESISTOR, x + 320, y - 80, 0);
    r2->props.resistor.resistance = 10000.0;

    // Capacitor C2 (parallel with R2)
    Component *c2 = add_comp(circuit, COMP_CAPACITOR, x + 320, y - 120, 0);
    c2->props.capacitor.capacitance = 10e-9;

    // Op-amp
    Component *opamp = add_comp(circuit, COMP_OPAMP, x + 320, y + 20, 0);
    opamp->props.opamp.ideal = true;

    // Non-inverting to ground
    Component *gnd2 = add_comp(circuit, COMP_GROUND, x + 280, y + 80, 0);

    // === OUTPUT SECTION (right) ===
    Component *rload = add_comp(circuit, COMP_RESISTOR, x + 440, y + 60, 90);
    rload->props.resistor.resistance = 10000.0;
    Component *gnd_load = add_comp(circuit, COMP_GROUND, x + 440, y + 120, 0);
    connect_terminals(circuit, rload, 1, gnd_load, 0);

    // === WIRING ===
    // Source to R1
    float vsrc_pos_x, vsrc_pos_y;
    component_get_terminal_pos(vsrc, 0, &vsrc_pos_x, &vsrc_pos_y);
    float r1_left_x, r1_left_y;
    component_get_terminal_pos(r1, 0, &r1_left_x, &r1_left_y);

    int vsrc_node = circuit_find_or_create_node(circuit, vsrc_pos_x, vsrc_pos_y, 5.0f);
    // source -> (x+20) -> C1 -> R1 -> inverting input (C1 right end sits on R1's left end)
    int vsrc_corner = circuit_find_or_create_node(circuit, x + 20, vsrc_pos_y, 5.0f);
    int c1_left_node = circuit_find_or_create_node(circuit, x + 20, r1_left_y, 5.0f);
    int r1_left_node = circuit_find_or_create_node(circuit, r1_left_x, r1_left_y, 5.0f);
    wire_ortho(circuit, vsrc_node, vsrc_corner);
    wire_ortho(circuit, vsrc_corner, c1_left_node);
    vsrc->node_ids[0] = vsrc_node;
    c1->node_ids[0] = c1_left_node;
    c1->node_ids[1] = r1_left_node;
    r1->node_ids[0] = r1_left_node;

    // R1 to junction (inverting input area)
    float r1_right_x, r1_right_y;
    component_get_terminal_pos(r1, 1, &r1_right_x, &r1_right_y);
    float opamp_inv_x, opamp_inv_y;
    component_get_terminal_pos(opamp, 0, &opamp_inv_x, &opamp_inv_y);

    int inv_junc = circuit_find_or_create_node(circuit, r1_right_x, opamp_inv_y, 5.0f);
    int r1_right_node = circuit_find_or_create_node(circuit, r1_right_x, r1_right_y, 5.0f);
    wire_ortho(circuit, r1_right_node, inv_junc);
    r1->node_ids[1] = r1_right_node;

    // Junction to op-amp inverting
    int opamp_inv_node = circuit_find_or_create_node(circuit, opamp_inv_x, opamp_inv_y, 5.0f);
    wire_ortho(circuit, inv_junc, opamp_inv_node);
    opamp->node_ids[0] = opamp_inv_node;

    // C1 from junction up, then across
    float c1_left_x, c1_left_y;
    component_get_terminal_pos(c1, 0, &c1_left_x, &c1_left_y);
    float c1_right_x, c1_right_y;
    component_get_terminal_pos(c1, 1, &c1_right_x, &c1_right_y);


    // R2 and C2 from junction up to feedback level
    float r2_left_x, r2_left_y;
    component_get_terminal_pos(r2, 0, &r2_left_x, &r2_left_y);
    float c2_left_x, c2_left_y;
    component_get_terminal_pos(c2, 0, &c2_left_x, &c2_left_y);

    int corner2 = circuit_find_or_create_node(circuit, opamp_inv_x, r2_left_y, 5.0f);
    int r2_left_node = circuit_find_or_create_node(circuit, r2_left_x, r2_left_y, 5.0f);
    int c2_left_node = circuit_find_or_create_node(circuit, c2_left_x, c2_left_y, 5.0f);
    wire_ortho(circuit, inv_junc, corner2);
    wire_ortho(circuit, corner2, r2_left_node);
    int corner_c2 = circuit_find_or_create_node(circuit, opamp_inv_x, c2_left_y, 5.0f);
    wire_ortho(circuit, corner2, corner_c2);
    wire_ortho(circuit, corner_c2, c2_left_node);
    r2->node_ids[0] = r2_left_node;
    c2->node_ids[0] = c2_left_node;

    // Op-amp non-inverting to ground
    float opamp_noninv_x, opamp_noninv_y;
    component_get_terminal_pos(opamp, 1, &opamp_noninv_x, &opamp_noninv_y);
    float gnd2_x, gnd2_y;
    component_get_terminal_pos(gnd2, 0, &gnd2_x, &gnd2_y);

    int opamp_noninv_node = circuit_find_or_create_node(circuit, opamp_noninv_x, opamp_noninv_y, 5.0f);
    int gnd2_node = circuit_find_or_create_node(circuit, gnd2_x, gnd2_y, 5.0f);
    int corner3 = circuit_find_or_create_node(circuit, gnd2_x, opamp_noninv_y, 5.0f);
    wire_ortho(circuit, opamp_noninv_node, corner3);
    wire_ortho(circuit, corner3, gnd2_node);
    opamp->node_ids[1] = opamp_noninv_node;
    gnd2->node_ids[0] = gnd2_node;

    // Output to R2, C2, C1 right, and load
    float opamp_out_x, opamp_out_y;
    component_get_terminal_pos(opamp, 2, &opamp_out_x, &opamp_out_y);
    float r2_right_x, r2_right_y;
    component_get_terminal_pos(r2, 1, &r2_right_x, &r2_right_y);
    float c2_right_x, c2_right_y;
    component_get_terminal_pos(c2, 1, &c2_right_x, &c2_right_y);
    float rload_top_x, rload_top_y;
    component_get_terminal_pos(rload, 0, &rload_top_x, &rload_top_y);

    int out_node = circuit_find_or_create_node(circuit, opamp_out_x, opamp_out_y, 5.0f);
    opamp->node_ids[2] = out_node;

    int out_junc = circuit_find_or_create_node(circuit, opamp_out_x + 20, opamp_out_y, 5.0f);
    int corner5 = circuit_find_or_create_node(circuit, opamp_out_x + 20, r2_right_y, 5.0f);
    int r2_right_node = circuit_find_or_create_node(circuit, r2_right_x, r2_right_y, 5.0f);
    wire_ortho(circuit, out_node, out_junc);
    wire_ortho(circuit, out_junc, corner5);
    wire_ortho(circuit, corner5, r2_right_node);
    r2->node_ids[1] = r2_right_node;

    int c2_right_node = circuit_find_or_create_node(circuit, c2_right_x, c2_right_y, 5.0f);
    int corner6 = circuit_find_or_create_node(circuit, opamp_out_x + 20, c2_right_y, 5.0f);
    wire_ortho(circuit, corner5, corner6);
    wire_ortho(circuit, corner6, c2_right_node);
    c2->node_ids[1] = c2_right_node;


    // Output to load resistor
    int rload_top_node = circuit_find_or_create_node(circuit, rload_top_x, rload_top_y, 5.0f);
    int load_corner = circuit_find_or_create_node(circuit, rload_top_x, opamp_out_y, 5.0f);
    wire_ortho(circuit, out_junc, load_corner);
    wire_ortho(circuit, load_corner, rload_top_node);
    rload->node_ids[0] = rload_top_node;

    return 14;
}

// Twin-T Notch Filter (60Hz rejection)
static int place_notch_filter(Circuit *circuit, float x, float y) {
    // Twin-T: T1 = R - R with 2C to ground from its middle, T2 = C - C with R/2 to ground
    // from its middle; both T outputs join. The two paths cancel exactly at
    // f0 = 1/(2*pi*R*C) = 60 Hz (R = 26.5k, C = 100n). Source sweeps 10-300 Hz.
    Component *vsrc = add_comp(circuit, COMP_AC_VOLTAGE, x, y + 40, 0);              // +(0,0) -(0,80)
    if (!vsrc) return 0;
    vsrc->props.ac_voltage.amplitude = 1.0;
    vsrc->props.ac_voltage.frequency = 60.0;
    vsrc->props.ac_voltage.frequency_sweep.enabled = true;
    vsrc->props.ac_voltage.frequency_sweep.mode = SWEEP_LOG;
    vsrc->props.ac_voltage.frequency_sweep.start_value = 10;
    vsrc->props.ac_voltage.frequency_sweep.end_value = 300;
    vsrc->props.ac_voltage.frequency_sweep.sweep_time = 4;
    vsrc->props.ac_voltage.frequency_sweep.repeat = true;
    vsrc->props.ac_voltage.frequency_sweep.bidirectional = true;
    Component *gnd1 = add_comp(circuit, COMP_GROUND, x, y + 100, 0);
    Component *r1 = add_comp(circuit, COMP_RESISTOR, x + 100, y - 40, 0);            // (60,-40)-(140,-40)
    r1->props.resistor.resistance = 26525.0;
    Component *r2 = add_comp(circuit, COMP_RESISTOR, x + 220, y - 40, 0);            // (180,-40)-(260,-40)
    r2->props.resistor.resistance = 26525.0;
    Component *ca = add_comp(circuit, COMP_CAPACITOR, x + 160, y, 90);               // (160,-40)-(160,40)  2C
    ca->props.capacitor.capacitance = 200e-9;
    Component *gnd_a = add_comp(circuit, COMP_GROUND, x + 160, y + 60, 0);           // terminal (160,40)
    Component *c2 = add_comp(circuit, COMP_CAPACITOR, x + 100, y + 100, 0);          // (60,100)-(140,100)
    c2->props.capacitor.capacitance = 100e-9;
    Component *c3 = add_comp(circuit, COMP_CAPACITOR, x + 220, y + 100, 0);          // (180,100)-(260,100)
    c3->props.capacitor.capacitance = 100e-9;
    Component *rb = add_comp(circuit, COMP_RESISTOR, x + 160, y + 160, 90);          // (160,120)-(160,200)  R/2
    rb->props.resistor.resistance = 13262.0;
    Component *gnd_b = add_comp(circuit, COMP_GROUND, x + 160, y + 220, 0);          // terminal (160,200)
    Component *rload = add_comp(circuit, COMP_RESISTOR, x + 340, y + 140, 90);       // (340,100)-(340,180)
    rload->props.resistor.resistance = 10000.0;
    Component *gnd_l = add_comp(circuit, COMP_GROUND, x + 340, y + 200, 0);          // terminal (340,180)
#define NN(cx, cy) circuit_find_or_create_node(circuit, (cx), (cy), 5.0f)
#define NW(a_, b_) circuit_add_wire(circuit, (a_), (b_))
    connect_terminals(circuit, vsrc, 1, gnd1, 0);
    connect_terminals(circuit, ca, 1, gnd_a, 0);
    connect_terminals(circuit, rb, 1, gnd_b, 0);
    connect_terminals(circuit, rload, 1, gnd_l, 0);
    // input junction at (60,0) feeds both T's
    int vin = NN(x, y), j_in = NN(x + 60, y), r1l = NN(x + 60, y - 40), c2l = NN(x + 60, y + 100);
    NW(vin, j_in); NW(j_in, r1l); NW(j_in, c2l);
    // T1 middle (160,-40): R1 right, R2 left, Ca top
    int A = NN(x + 160, y - 40), r1r = NN(x + 140, y - 40), r2l = NN(x + 180, y - 40);
    NW(r1r, A); NW(A, r2l);
    // T2 middle (160,100): C2 right, C3 left, Rb top
    int B = NN(x + 160, y + 100), c2r = NN(x + 140, y + 100), c3l = NN(x + 180, y + 100), rbt = NN(x + 160, y + 120);
    NW(c2r, B); NW(B, c3l); NW(B, rbt);
    // outputs join at x+300 and drive the load
    int r2r = NN(x + 260, y - 40), c3r = NN(x + 260, y + 100), o_t = NN(x + 300, y - 40), o_b = NN(x + 300, y + 100), ld = NN(x + 340, y + 100);
    NW(r2r, o_t); NW(o_t, o_b); NW(c3r, o_b); NW(o_b, ld);
    r1->node_ids[0] = r1l; r1->node_ids[1] = r1r; r2->node_ids[0] = r2l; r2->node_ids[1] = r2r;
    ca->node_ids[0] = A; c2->node_ids[0] = c2l; c2->node_ids[1] = c2r; c3->node_ids[0] = c3l; c3->node_ids[1] = c3r;
    rb->node_ids[0] = rbt; rload->node_ids[0] = ld; vsrc->node_ids[0] = vin;
#undef NN
#undef NW
    return 13;
}
static int place_wien_oscillator(Circuit *circuit, float x, float y) {
    // Wien bridge with op-amp and amplitude limiting
    // Oscillation frequency: f = 1/(2*pi*R*C)

    // === POWER SUPPLY SECTION (top) ===
    Component *vcc = add_comp(circuit, COMP_DC_VOLTAGE, x, y - 100, 0);
    if (!vcc) return 0;
    vcc->props.dc_voltage.voltage = 12.0;

    Component *gnd_vcc = add_comp(circuit, COMP_GROUND, x, y - 40, 0);

    // Connect power supply
    connect_terminals(circuit, vcc, 1, gnd_vcc, 0);

    // Decoupling capacitor
    Component *c_dec = add_comp(circuit, COMP_CAPACITOR, x + 60, y - 80, 90);
    c_dec->props.capacitor.capacitance = 0.1e-6;  // 0.1uF decoupling

    // Wire decoupling cap to power rail
    float vcc_pos_x, vcc_pos_y;
    component_get_terminal_pos(vcc, 0, &vcc_pos_x, &vcc_pos_y);
    float cdec_top_x, cdec_top_y;
    component_get_terminal_pos(c_dec, 0, &cdec_top_x, &cdec_top_y);
    float cdec_bot_x, cdec_bot_y;
    component_get_terminal_pos(c_dec, 1, &cdec_bot_x, &cdec_bot_y);

    int vcc_node = circuit_find_or_create_node(circuit, vcc_pos_x, vcc_pos_y, 5.0f);
    int vcc_rail = circuit_find_or_create_node(circuit, vcc_pos_x, y - 160, 5.0f);   /* above the source body, not across it */
    circuit_add_wire(circuit, vcc_node, vcc_rail);
    vcc->node_ids[0] = vcc_node;

    int cdec_top_node = circuit_find_or_create_node(circuit, cdec_top_x, cdec_top_y, 5.0f);
    int corner_vcc = circuit_find_or_create_node(circuit, cdec_top_x, y - 160, 5.0f);
    circuit_add_wire(circuit, vcc_rail, corner_vcc);
    circuit_add_wire(circuit, corner_vcc, cdec_top_node);
    c_dec->node_ids[0] = cdec_top_node;

    // Decoupling cap ground
    Component *gnd_dec = add_comp(circuit, COMP_GROUND, x + 60, y - 20, 0);
    connect_terminals(circuit, c_dec, 1, gnd_dec, 0);

    // === OP-AMP SECTION ===
    Component *opamp = add_comp(circuit, COMP_OPAMP, x + 200, y + 40, 0);
    opamp->props.opamp.ideal = true;

    // Negative feedback network (gain = 3 for oscillation)
    Component *rf = add_comp(circuit, COMP_RESISTOR, x + 200, y - 20, 0);
    rf->props.resistor.resistance = 22000.0; // Rf: gain 3.2 (> 3 needed) so oscillation grows

    // Rg is horizontal, left of the inverting junction. (A vertical Rg at x+120 put its
    // ground terminal exactly on the Wien network's corner node at (x+120, y+60) and
    // grounded the non-inverting input, so the oscillator could never start.)
    Component *rg = add_comp(circuit, COMP_RESISTOR, x + 60, y + 20, 0);
    rg->props.resistor.resistance = 10000.0; // Rg, gain = 1 + Rf/Rg = 3.2
    Component *gnd_rg = add_comp(circuit, COMP_GROUND, x + 20, y + 80, 0);
    connect_terminals(circuit, rg, 0, gnd_rg, 0);

    // Wien bridge network (positive feedback for oscillation)
    // Series RC from output
    Component *r1 = add_comp(circuit, COMP_RESISTOR, x + 300, y + 60, 0);
    r1->props.resistor.resistance = 10000.0;

    Component *c1 = add_comp(circuit, COMP_CAPACITOR, x + 380, y + 60, 0);
    c1->props.capacitor.capacitance = 10e-9; // ~1.6kHz

    // Parallel RC to ground
    Component *r2 = add_comp(circuit, COMP_RESISTOR, x + 120, y + 120, 90);
    r2->props.resistor.resistance = 10000.0;

    Component *c2 = add_comp(circuit, COMP_CAPACITOR, x + 160, y + 120, 90);
    c2->props.capacitor.capacitance = 10e-9;

    // Start-up kick: a single short pulse in series with R2's ground return injects a
    // small perturbation into the Wien network. A noiseless ideal loop sitting at exactly
    // 0 V has nothing to amplify and would otherwise stay silent forever.
    Component *kick = add_comp(circuit, COMP_PULSE_SOURCE, x + 120, y + 200, 0);
    kick->props.pulse_source.v_low = 0.0;
    kick->props.pulse_source.v_high = 0.5;
    kick->props.pulse_source.pulse_width = 50e-6;
    kick->props.pulse_source.period = 100.0;      // effectively one-shot
    Component *gnd_r2 = add_comp(circuit, COMP_GROUND, x + 120, y + 260, 0);
    Component *gnd_c2 = add_comp(circuit, COMP_GROUND, x + 160, y + 180, 0);
    connect_terminals(circuit, r2, 1, kick, 0);
    connect_terminals(circuit, kick, 1, gnd_r2, 0);
    connect_terminals(circuit, c2, 1, gnd_c2, 0);

    // === OUTPUT SECTION (right side) ===
    Component *rload = add_comp(circuit, COMP_RESISTOR, x + 440, y + 100, 90);
    rload->props.resistor.resistance = 10000.0;  // 10kΩ output load

    Component *gnd_load = add_comp(circuit, COMP_GROUND, x + 440, y + 160, 0);
    connect_terminals(circuit, rload, 1, gnd_load, 0);

    // === WIRING ===
    // Op-amp terminals
    float opamp_inv_x, opamp_inv_y;
    component_get_terminal_pos(opamp, 0, &opamp_inv_x, &opamp_inv_y);
    float opamp_noninv_x, opamp_noninv_y;
    component_get_terminal_pos(opamp, 1, &opamp_noninv_x, &opamp_noninv_y);
    float opamp_out_x, opamp_out_y;
    component_get_terminal_pos(opamp, 2, &opamp_out_x, &opamp_out_y);

    int inv_node = circuit_find_or_create_node(circuit, opamp_inv_x, opamp_inv_y, 5.0f);
    int noninv_node = circuit_find_or_create_node(circuit, opamp_noninv_x, opamp_noninv_y, 5.0f);
    int out_node = circuit_find_or_create_node(circuit, opamp_out_x, opamp_out_y, 5.0f);
    opamp->node_ids[0] = inv_node;
    opamp->node_ids[1] = noninv_node;
    opamp->node_ids[2] = out_node;

    // Rg right end to the inverting junction at x+120, then on to the inverting input
    float rg_top_x, rg_top_y;
    component_get_terminal_pos(rg, 1, &rg_top_x, &rg_top_y);
    int rg_top_node = circuit_find_or_create_node(circuit, rg_top_x, rg_top_y, 5.0f);
    int corner_inv = circuit_find_or_create_node(circuit, x + 120, opamp_inv_y, 5.0f);
    circuit_add_wire(circuit, rg_top_node, corner_inv);
    circuit_add_wire(circuit, corner_inv, inv_node);
    rg->node_ids[1] = rg_top_node;

    // Rf left to inverting junction
    float rf_left_x, rf_left_y;
    component_get_terminal_pos(rf, 0, &rf_left_x, &rf_left_y);
    float rf_right_x, rf_right_y;
    component_get_terminal_pos(rf, 1, &rf_right_x, &rf_right_y);
    int rf_left_node = circuit_find_or_create_node(circuit, rf_left_x, rf_left_y, 5.0f);
    int corner_rf = circuit_find_or_create_node(circuit, x + 120, rf_left_y, 5.0f);
    circuit_add_wire(circuit, corner_inv, corner_rf);
    circuit_add_wire(circuit, corner_rf, rf_left_node);
    rf->node_ids[0] = rf_left_node;

    // Rf right to output
    int rf_right_node = circuit_find_or_create_node(circuit, rf_right_x, rf_right_y, 5.0f);
    int corner_rf_out = circuit_find_or_create_node(circuit, rf_right_x, opamp_out_y, 5.0f);
    circuit_add_wire(circuit, rf_right_node, corner_rf_out);
    circuit_add_wire(circuit, corner_rf_out, out_node);
    rf->node_ids[1] = rf_right_node;

    // R1 from output
    float r1_left_x, r1_left_y;
    component_get_terminal_pos(r1, 0, &r1_left_x, &r1_left_y);
    int r1_left_node = circuit_find_or_create_node(circuit, r1_left_x, r1_left_y, 5.0f);
    int corner_r1 = circuit_find_or_create_node(circuit, opamp_out_x, r1_left_y, 5.0f);
    circuit_add_wire(circuit, out_node, corner_r1);
    circuit_add_wire(circuit, corner_r1, r1_left_node);
    r1->node_ids[0] = r1_left_node;

    // R1 to C1
    connect_terminals(circuit, r1, 1, c1, 0);

    // C1 back to non-inverting input junction
    float c1_right_x, c1_right_y;
    component_get_terminal_pos(c1, 1, &c1_right_x, &c1_right_y);
    int c1_right_node = circuit_find_or_create_node(circuit, c1_right_x, c1_right_y, 5.0f);
    c1->node_ids[1] = c1_right_node;

    // Feedback path from C1 to non-inverting input (wrap around)
    int corner_fb1 = circuit_find_or_create_node(circuit, c1_right_x, y + 300, 5.0f);
    int corner_fb2 = circuit_find_or_create_node(circuit, x + 80, y + 300, 5.0f);
    int corner_fb3 = circuit_find_or_create_node(circuit, x + 80, opamp_noninv_y, 5.0f);
    circuit_add_wire(circuit, c1_right_node, corner_fb1);
    circuit_add_wire(circuit, corner_fb1, corner_fb2);
    circuit_add_wire(circuit, corner_fb2, corner_fb3);
    circuit_add_wire(circuit, corner_fb3, noninv_node);

    // Parallel RC (R2, C2) from non-inverting junction to ground
    float r2_top_x, r2_top_y;
    component_get_terminal_pos(r2, 0, &r2_top_x, &r2_top_y);
    float c2_top_x, c2_top_y;
    component_get_terminal_pos(c2, 0, &c2_top_x, &c2_top_y);

    int r2_top_node = circuit_find_or_create_node(circuit, r2_top_x, r2_top_y, 5.0f);
    int c2_top_node = circuit_find_or_create_node(circuit, c2_top_x, c2_top_y, 5.0f);

    // Connect non-inverting to parallel RC
    int corner_rc = circuit_find_or_create_node(circuit, r2_top_x, opamp_noninv_y, 5.0f);
    circuit_add_wire(circuit, noninv_node, corner_rc);
    circuit_add_wire(circuit, corner_rc, r2_top_node);
    r2->node_ids[0] = r2_top_node;

    int corner_c2 = circuit_find_or_create_node(circuit, c2_top_x, opamp_noninv_y, 5.0f);
    circuit_add_wire(circuit, corner_rc, corner_c2);
    circuit_add_wire(circuit, corner_c2, c2_top_node);
    c2->node_ids[0] = c2_top_node;

    // Output to load resistor
    float rload_top_x, rload_top_y;
    component_get_terminal_pos(rload, 0, &rload_top_x, &rload_top_y);
    int rload_top_node = circuit_find_or_create_node(circuit, rload_top_x, rload_top_y, 5.0f);
    int corner_load = circuit_find_or_create_node(circuit, rload_top_x, opamp_out_y, 5.0f);
    circuit_add_wire(circuit, out_node, corner_load);
    circuit_add_wire(circuit, corner_load, rload_top_node);
    rload->node_ids[0] = rload_top_node;
    return 17;
}

// BJT Constant Current Source
static int place_current_source(Circuit *circuit, float x, float y) {
    // Simple current source using BJT and voltage reference
    // I_out = (Vref - Vbe) / Re

    // === POWER SUPPLY SECTION ===
    Component *vcc = add_comp(circuit, COMP_DC_VOLTAGE, x, y - 40, 0);
    if (!vcc) return 0;
    vcc->props.dc_voltage.voltage = 12.0;

    Component *gnd1 = add_comp(circuit, COMP_GROUND, x, y + 20, 0);

    // Decoupling capacitor
    Component *c_dec = add_comp(circuit, COMP_CAPACITOR, x + 40, y - 140, 90);
    c_dec->props.capacitor.capacitance = 0.1e-6;  // 0.1uF decoupling

    Component *gnd_dec = add_comp(circuit, COMP_GROUND, x + 40, y - 80, 0);

    // Reference voltage divider
    Component *r1 = add_comp(circuit, COMP_RESISTOR, x + 120, y - 80, 90);
    r1->props.resistor.resistance = 10000.0;

    Component *r2 = add_comp(circuit, COMP_RESISTOR, x + 120, y, 90);
    r2->props.resistor.resistance = 2200.0;

    Component *gnd2 = add_comp(circuit, COMP_GROUND, x + 120, y + 60, 0);

    // NPN transistor
    Component *q1 = add_comp(circuit, COMP_NPN_BJT, x + 200, y - 40, 0);
    q1->props.bjt.bf = 100;

    // Emitter resistor (sets current)
    Component *re = add_comp(circuit, COMP_RESISTOR, x + 220, y + 20, 90);
    re->props.resistor.resistance = 470.0; // ~2mA with Vref ~1.8V

    Component *gnd3 = add_comp(circuit, COMP_GROUND, x + 220, y + 80, 0);

    // Load resistor (collector load)
    Component *rload = add_comp(circuit, COMP_RESISTOR, x + 220, y - 100, 90);
    rload->props.resistor.resistance = 1000.0;

    // Connect Vcc to ground
    connect_terminals(circuit, vcc, 1, gnd1, 0);

    // R2 to ground
    connect_terminals(circuit, r2, 1, gnd2, 0);

    // Re to ground
    connect_terminals(circuit, re, 1, gnd3, 0);

    // Decoupling cap to ground
    connect_terminals(circuit, c_dec, 1, gnd_dec, 0);

    // Vcc+ to R1 top and Rload top
    float vcc_pos_x, vcc_pos_y;
    component_get_terminal_pos(vcc, 0, &vcc_pos_x, &vcc_pos_y);
    float r1_top_x, r1_top_y;
    component_get_terminal_pos(r1, 0, &r1_top_x, &r1_top_y);
    float rload_top_x, rload_top_y;
    component_get_terminal_pos(rload, 0, &rload_top_x, &rload_top_y);
    float cdec_top_x, cdec_top_y;
    component_get_terminal_pos(c_dec, 0, &cdec_top_x, &cdec_top_y);

    /* The rail sits at y - 200, not y - 160. It had already been lifted once to clear the voltage
       source's body, and at 160 it ran straight through the decoupling capacitor instead: that
       part is at y - 140 and its symbol spans y - 174 to y - 106, so the rail crossed its top half
       and the wire from the rail down to its terminal started inside the component. --geom-test
       counted it as two wires passing through a body. At 200 the rail clears both, and every drop
       to a terminal runs downwards, which is how a supply rail is drawn.

       The same "rail at y - 160" line appears in seven other builders and is correct in all of
       them; only this one has a part tall enough to reach it. */
    int vcc_rail = circuit_find_or_create_node(circuit, vcc_pos_x, y - 200, 5.0f);
    int vcc_node = circuit_find_or_create_node(circuit, vcc_pos_x, vcc_pos_y, 5.0f);
    circuit_add_wire(circuit, vcc_node, vcc_rail);
    vcc->node_ids[0] = vcc_node;

    // Decoupling cap to power rail
    int cdec_top_node = circuit_find_or_create_node(circuit, cdec_top_x, cdec_top_y, 5.0f);
    int corner_dec = circuit_find_or_create_node(circuit, cdec_top_x, y - 200, 5.0f);
    circuit_add_wire(circuit, vcc_rail, corner_dec);
    circuit_add_wire(circuit, corner_dec, cdec_top_node);
    c_dec->node_ids[0] = cdec_top_node;

    int r1_top_node = circuit_find_or_create_node(circuit, r1_top_x, r1_top_y, 5.0f);
    int corner1 = circuit_find_or_create_node(circuit, r1_top_x, y - 200, 5.0f);
    circuit_add_wire(circuit, corner_dec, corner1);
    circuit_add_wire(circuit, corner1, r1_top_node);
    r1->node_ids[0] = r1_top_node;

    int rload_top_node = circuit_find_or_create_node(circuit, rload_top_x, rload_top_y, 5.0f);
    int corner2 = circuit_find_or_create_node(circuit, rload_top_x, y - 200, 5.0f);
    circuit_add_wire(circuit, corner1, corner2);
    circuit_add_wire(circuit, corner2, rload_top_node);
    rload->node_ids[0] = rload_top_node;

    // R1-R2 junction to base
    float r1_bot_x, r1_bot_y;
    component_get_terminal_pos(r1, 1, &r1_bot_x, &r1_bot_y);
    float r2_top_x, r2_top_y;
    component_get_terminal_pos(r2, 0, &r2_top_x, &r2_top_y);
    float base_x, base_y;
    component_get_terminal_pos(q1, 0, &base_x, &base_y);

    int bias_junc = circuit_find_or_create_node(circuit, r1_bot_x, r1_bot_y, 5.0f);
    int r2_top_node = circuit_find_or_create_node(circuit, r2_top_x, r2_top_y, 5.0f);
    circuit_add_wire(circuit, bias_junc, r2_top_node);
    r1->node_ids[1] = bias_junc;
    r2->node_ids[0] = r2_top_node;

    int base_node = circuit_find_or_create_node(circuit, base_x, base_y, 5.0f);
    circuit_add_wire(circuit, bias_junc, base_node);
    q1->node_ids[0] = base_node;

    // Collector to Rload
    float coll_x, coll_y;
    component_get_terminal_pos(q1, 1, &coll_x, &coll_y);
    float rload_bot_x, rload_bot_y;
    component_get_terminal_pos(rload, 1, &rload_bot_x, &rload_bot_y);

    int coll_node = circuit_find_or_create_node(circuit, coll_x, coll_y, 5.0f);
    int rload_bot_node = circuit_find_or_create_node(circuit, rload_bot_x, rload_bot_y, 5.0f);
    circuit_add_wire(circuit, coll_node, rload_bot_node);
    q1->node_ids[1] = coll_node;
    rload->node_ids[1] = rload_bot_node;

    // Emitter to Re
    float emit_x, emit_y;
    component_get_terminal_pos(q1, 2, &emit_x, &emit_y);
    float re_top_x, re_top_y;
    component_get_terminal_pos(re, 0, &re_top_x, &re_top_y);

    int emit_node = circuit_find_or_create_node(circuit, emit_x, emit_y, 5.0f);
    int re_top_node = circuit_find_or_create_node(circuit, re_top_x, re_top_y, 5.0f);
    circuit_add_wire(circuit, emit_node, re_top_node);
    q1->node_ids[2] = emit_node;
    re->node_ids[0] = re_top_node;

    return 11;  // vcc, gnd1, c_dec, gnd_dec, r1, r2, gnd2, q1, re, gnd3, rload
}

// Window Comparator (Overvoltage/Undervoltage detection)
static int place_window_comp(Circuit *circuit, float x, float y) {
    // Two comparators: one for high threshold, one for low threshold
    // Output goes low if input is outside window

    // Input voltage (to be monitored)
    Component *vin = add_comp(circuit, COMP_DC_VOLTAGE, x + 300, y - 20, 0);
    if (!vin) return 0;
    vin->props.dc_voltage.voltage = 2.5; // Mid-range

    Component *gnd1 = add_comp(circuit, COMP_GROUND, x + 300, y + 40, 0);

    // Reference voltage supply
    Component *vref = add_comp(circuit, COMP_DC_VOLTAGE, x - 60, y - 100, 0);
    vref->props.dc_voltage.voltage = 5.0;

    Component *gnd2 = add_comp(circuit, COMP_GROUND, x - 60, y - 40, 0);

    // Decoupling capacitor for power supply
    Component *c_dec = add_comp(circuit, COMP_CAPACITOR, x + 20, y - 80, 90);
    c_dec->props.capacitor.capacitance = 0.1e-6;  // 0.1uF decoupling

    Component *gnd_dec = add_comp(circuit, COMP_GROUND, x + 20, y - 20, 0);

    // Voltage divider for thresholds
    Component *r1 = add_comp(circuit, COMP_RESISTOR, x + 160, y - 140, 90);
    r1->props.resistor.resistance = 10000.0;

    Component *r2 = add_comp(circuit, COMP_RESISTOR, x + 160, y - 60, 90);
    r2->props.resistor.resistance = 10000.0;

    Component *r3 = add_comp(circuit, COMP_RESISTOR, x + 160, y + 20, 90);
    r3->props.resistor.resistance = 10000.0;

    Component *gnd3 = add_comp(circuit, COMP_GROUND, x + 160, y + 80, 0);

    // High comparator (input > high threshold -> output low)
    Component *comp_hi = add_comp(circuit, COMP_OPAMP_FLIPPED, x + 440, y - 100, 0);
    comp_hi->props.opamp.ideal = true;

    // Low comparator (input < low threshold -> output low)
    Component *comp_lo = add_comp(circuit, COMP_OPAMP_FLIPPED, x + 440, y + 60, 0);
    comp_lo->props.opamp.ideal = true;
    // Output summing resistors: each comparator drives the LED node through 10k, so the
    // LED only lights when BOTH outputs are high (inside the window). Tying two push-pull
    // op-amp outputs directly together would make them fight.
    Component *r_hi = add_comp(circuit, COMP_RESISTOR, x + 540, y - 60, 90);
    r_hi->props.resistor.resistance = 10000.0;
    Component *r_lo = add_comp(circuit, COMP_RESISTOR, x + 540, y + 20, 90);
    r_lo->props.resistor.resistance = 10000.0;

    // Pull-up resistor for output
    Component *rpu = add_comp(circuit, COMP_RESISTOR, x + 660, y - 60, 90);
    rpu->props.resistor.resistance = 10000.0;

    // LED indicator
    Component *led = add_comp(circuit, COMP_LED, x + 660, y + 20, 90);

    Component *gnd4 = add_comp(circuit, COMP_GROUND, x + 660, y + 80, 0);

    // Ground connections
    connect_terminals(circuit, vin, 1, gnd1, 0);
    connect_terminals(circuit, vref, 1, gnd2, 0);
    connect_terminals(circuit, c_dec, 1, gnd_dec, 0);
    connect_terminals(circuit, r3, 1, gnd3, 0);
    connect_terminals(circuit, led, 1, gnd4, 0);

    // Vref to R1 top and decoupling cap
    float vref_pos_x, vref_pos_y;
    component_get_terminal_pos(vref, 0, &vref_pos_x, &vref_pos_y);
    float r1_top_x, r1_top_y;
    component_get_terminal_pos(r1, 0, &r1_top_x, &r1_top_y);
    float cdec_top_x, cdec_top_y;
    component_get_terminal_pos(c_dec, 0, &cdec_top_x, &cdec_top_y);

    /* The rail runs at y-200, clear above the top of R1. At y-160 it was inside R1's body -
       the divider's top resistor reaches up to y-174 - so the rail arrived in the middle of it
       instead of at its terminal, and everything else that used that row went through it too. */
    int vref_node = circuit_find_or_create_node(circuit, vref_pos_x, vref_pos_y, 5.0f);
    int vref_rail = circuit_find_or_create_node(circuit, vref_pos_x, y - 200, 5.0f);
    circuit_add_wire(circuit, vref_node, vref_rail);
    vref->node_ids[0] = vref_node;

    // Decoupling cap to rail
    int cdec_node = circuit_find_or_create_node(circuit, cdec_top_x, cdec_top_y, 5.0f);
    int corner_dec = circuit_find_or_create_node(circuit, cdec_top_x, y - 200, 5.0f);
    circuit_add_wire(circuit, vref_rail, corner_dec);
    circuit_add_wire(circuit, corner_dec, cdec_node);
    c_dec->node_ids[0] = cdec_node;

    // R1 to rail
    int r1_top_node = circuit_find_or_create_node(circuit, r1_top_x, r1_top_y, 5.0f);
    int corner_r1 = circuit_find_or_create_node(circuit, r1_top_x, y - 200, 5.0f);
    circuit_add_wire(circuit, corner_dec, corner_r1);
    circuit_add_wire(circuit, corner_r1, r1_top_node);
    r1->node_ids[0] = r1_top_node;

    // The mirrored symbols put Vin on the two inner pins. The outer pins
    // take the high and low references without cutting across Vin.
    connect_terminals(circuit, r1, 1, r2, 0);
    connect_terminals(circuit, r2, 1, r3, 0);
    connect_terminals(circuit, r1, 1, comp_hi, 0);
    int low_turn = circuit_find_or_create_node(circuit, x + 200, y + 80, 5.0f);
    wire_ortho(circuit, r2->node_ids[1], low_turn);
    circuit_add_wire(circuit, low_turn, create_node_at(circuit, comp_lo, 1));

    int input = circuit_find_or_create_node(circuit, x + 360, y - 60, 5.0f);
    circuit_add_wire(circuit, create_node_at(circuit, vin, 0), input);
    wire_ortho(circuit, create_node_at(circuit, comp_hi, 1), input);
    wire_ortho(circuit, create_node_at(circuit, comp_lo, 0), input);

    // Outputs summed through R_hi / R_lo into the LED node (wired-AND behaviour):
    // both high -> ~2.9 mA into the LED; either low -> net current negative, LED off.
    float comp_hi_out_x, comp_hi_out_y;
    component_get_terminal_pos(comp_hi, 2, &comp_hi_out_x, &comp_hi_out_y);
    float comp_lo_out_x, comp_lo_out_y;
    component_get_terminal_pos(comp_lo, 2, &comp_lo_out_x, &comp_lo_out_y);
    float rpu_bot_x, rpu_bot_y;
    component_get_terminal_pos(rpu, 1, &rpu_bot_x, &rpu_bot_y);
    float led_top_x, led_top_y;
    component_get_terminal_pos(led, 0, &led_top_x, &led_top_y);
    float r_hi_top_x, r_hi_top_y, r_hi_bot_x, r_hi_bot_y;
    component_get_terminal_pos(r_hi, 0, &r_hi_top_x, &r_hi_top_y);
    component_get_terminal_pos(r_hi, 1, &r_hi_bot_x, &r_hi_bot_y);
    float r_lo_top_x, r_lo_top_y, r_lo_bot_x, r_lo_bot_y;
    component_get_terminal_pos(r_lo, 0, &r_lo_top_x, &r_lo_top_y);
    component_get_terminal_pos(r_lo, 1, &r_lo_bot_x, &r_lo_bot_y);

    // The junction sits at R_hi bottom == R_lo top
    int out_junc = circuit_find_or_create_node(circuit, r_hi_bot_x, r_hi_bot_y, 5.0f);
    r_hi->node_ids[1] = out_junc;
    r_lo->node_ids[0] = circuit_find_or_create_node(circuit, r_lo_top_x, r_lo_top_y, 5.0f);

    // comp_hi out -> R_hi top (straight horizontal), comp_lo out -> R_lo bottom (straight)
    int hi_out_node = circuit_find_or_create_node(circuit, comp_hi_out_x, comp_hi_out_y, 5.0f);
    int r_hi_top_node = circuit_find_or_create_node(circuit, r_hi_top_x, r_hi_top_y, 5.0f);
    circuit_add_wire(circuit, hi_out_node, r_hi_top_node);
    comp_hi->node_ids[2] = hi_out_node;
    r_hi->node_ids[0] = r_hi_top_node;

    int lo_out_node = circuit_find_or_create_node(circuit, comp_lo_out_x, comp_lo_out_y, 5.0f);
    int r_lo_bot_node = circuit_find_or_create_node(circuit, r_lo_bot_x, r_lo_bot_y, 5.0f);
    circuit_add_wire(circuit, lo_out_node, r_lo_bot_node);
    comp_lo->node_ids[2] = lo_out_node;
    r_lo->node_ids[1] = r_lo_bot_node;
    int rpu_bot_node = circuit_find_or_create_node(circuit, rpu_bot_x, rpu_bot_y, 5.0f);
    circuit_add_wire(circuit, out_junc, rpu_bot_node);
    rpu->node_ids[1] = rpu_bot_node;

    int led_top_node = circuit_find_or_create_node(circuit, led_top_x, led_top_y, 5.0f);
    circuit_add_wire(circuit, out_junc, led_top_node);
    led->node_ids[0] = led_top_node;

    // Pull-up to Vref
    float rpu_top_x, rpu_top_y;
    component_get_terminal_pos(rpu, 0, &rpu_top_x, &rpu_top_y);

    /* Up to the rail and along it, joining at the divider's column. Straight across at the
       pull-up's own height went through R1. */
    int rpu_top_node = circuit_find_or_create_node(circuit, rpu_top_x, rpu_top_y, 5.0f);
    int rpu_rail = circuit_find_or_create_node(circuit, rpu_top_x, y - 200, 5.0f);
    circuit_add_wire(circuit, rpu_top_node, rpu_rail);
    circuit_add_wire(circuit, rpu_rail, corner_r1);
    rpu->node_ids[0] = rpu_top_node;

    return 17;
}

// Schmitt Trigger (Comparator with Hysteresis)
static int place_hysteresis_comp(Circuit *circuit, float x, float y) {
    // Non-inverting Schmitt trigger with positive feedback
    // Clean layout: power top-left, input left, op-amp center, output right

    // === POWER SUPPLY SECTION (top-left) ===
    Component *vcc = add_comp(circuit, COMP_DC_VOLTAGE, x, y - 100, 0);
    if (!vcc) return 0;
    vcc->props.dc_voltage.voltage = 12.0;

    Component *gnd_vcc = add_comp(circuit, COMP_GROUND, x, y - 40, 0);
    connect_terminals(circuit, vcc, 1, gnd_vcc, 0);

    // Decoupling capacitor (near power supply, right of VCC)
    Component *c_dec = add_comp(circuit, COMP_CAPACITOR, x + 60, y - 80, 90);
    c_dec->props.capacitor.capacitance = 0.1e-6;  // 0.1uF

    Component *gnd_dec = add_comp(circuit, COMP_GROUND, x + 60, y - 20, 0);
    connect_terminals(circuit, c_dec, 1, gnd_dec, 0);

    // Wire decoupling cap to power rail
    float vcc_pos_x, vcc_pos_y;
    component_get_terminal_pos(vcc, 0, &vcc_pos_x, &vcc_pos_y);
    float cdec_top_x, cdec_top_y;
    component_get_terminal_pos(c_dec, 0, &cdec_top_x, &cdec_top_y);

    int vcc_node = circuit_find_or_create_node(circuit, vcc_pos_x, vcc_pos_y, 5.0f);
    int vcc_rail = circuit_find_or_create_node(circuit, vcc_pos_x, y - 160, 5.0f);   /* above the source body, not across it */
    circuit_add_wire(circuit, vcc_node, vcc_rail);
    vcc->node_ids[0] = vcc_node;

    int cdec_top_node = circuit_find_or_create_node(circuit, cdec_top_x, cdec_top_y, 5.0f);
    int corner_vcc = circuit_find_or_create_node(circuit, cdec_top_x, y - 160, 5.0f);
    circuit_add_wire(circuit, vcc_rail, corner_vcc);
    circuit_add_wire(circuit, corner_vcc, cdec_top_node);
    c_dec->node_ids[0] = cdec_top_node;

    // === INPUT SECTION (left side) ===
    Component *vin = add_comp(circuit, COMP_AC_VOLTAGE, x, y + 60, 0);
    vin->props.ac_voltage.amplitude = 3.0;
    vin->props.ac_voltage.frequency = 100.0;
    vin->props.ac_voltage.offset = 6.0;    // swing around the 6 V reference on the - input

    Component *gnd_in = add_comp(circuit, COMP_GROUND, x, y + 120, 0);
    connect_terminals(circuit, vin, 1, gnd_in, 0);

    // Input resistor (horizontal)
    Component *rin = add_comp(circuit, COMP_RESISTOR, x + 120, y + 20, 0);
    rin->props.resistor.resistance = 10000.0;

    // === OP-AMP SECTION (center) ===
    Component *opamp = add_comp(circuit, COMP_OPAMP, x + 280, y + 20, 0);
    opamp->props.opamp.ideal = true;

    // Positive feedback resistor (below op-amp, sets hysteresis)
    Component *rf = add_comp(circuit, COMP_RESISTOR, x + 280, y + 100, 0);
    rf->props.resistor.resistance = 100000.0;  // 100kΩ for hysteresis

    // The reference reaches the upper input above the feedback loop.
    Component *r1 = add_comp(circuit, COMP_RESISTOR, x - 80, y - 40, 90);  // Top resistor
    r1->props.resistor.resistance = 10000.0;

    Component *r2 = add_comp(circuit, COMP_RESISTOR, x - 80, y + 40, 90);  // Bottom resistor
    r2->props.resistor.resistance = 10000.0;

    Component *gnd_ref = add_comp(circuit, COMP_GROUND, x - 80, y + 100, 0);
    connect_terminals(circuit, r2, 1, gnd_ref, 0);

    // === OUTPUT SECTION (right side) ===
    Component *rload = add_comp(circuit, COMP_RESISTOR, x + 400, y + 60, 90);
    rload->props.resistor.resistance = 10000.0;

    Component *gnd_load = add_comp(circuit, COMP_GROUND, x + 400, y + 120, 0);
    connect_terminals(circuit, rload, 1, gnd_load, 0);

    // === WIRING ===

    // Input source to Rin
    float vin_pos_x, vin_pos_y;
    component_get_terminal_pos(vin, 0, &vin_pos_x, &vin_pos_y);
    float rin_left_x, rin_left_y;
    component_get_terminal_pos(rin, 0, &rin_left_x, &rin_left_y);

    wire_L_shape(circuit, vin_pos_x, vin_pos_y, rin_left_x, rin_left_y, true);

    // Rin right to non-inverting input
    float rin_right_x, rin_right_y;
    component_get_terminal_pos(rin, 1, &rin_right_x, &rin_right_y);
    float opamp_noninv_x, opamp_noninv_y;
    component_get_terminal_pos(opamp, 1, &opamp_noninv_x, &opamp_noninv_y);

    int rin_right_node = circuit_find_or_create_node(circuit, rin_right_x, rin_right_y, 5.0f);
    int noninv_junc = circuit_find_or_create_node(circuit, rin_right_x + 20, opamp_noninv_y, 5.0f);
    int corner_in = circuit_find_or_create_node(circuit, rin_right_x + 20, rin_right_y, 5.0f);
    circuit_add_wire(circuit, rin_right_node, corner_in);
    circuit_add_wire(circuit, corner_in, noninv_junc);
    rin->node_ids[1] = rin_right_node;

    int opamp_noninv_node = circuit_find_or_create_node(circuit, opamp_noninv_x, opamp_noninv_y, 5.0f);
    circuit_add_wire(circuit, noninv_junc, opamp_noninv_node);
    opamp->node_ids[1] = opamp_noninv_node;

    // Rf left to non-inverting junction (positive feedback)
    float rf_left_x, rf_left_y;
    component_get_terminal_pos(rf, 0, &rf_left_x, &rf_left_y);

    int rf_left_node = circuit_find_or_create_node(circuit, rf_left_x, rf_left_y, 5.0f);
    int corner_rf = circuit_find_or_create_node(circuit, rin_right_x + 20, rf_left_y, 5.0f);
    circuit_add_wire(circuit, noninv_junc, corner_rf);
    circuit_add_wire(circuit, corner_rf, rf_left_node);
    rf->node_ids[0] = rf_left_node;

    // Rf right to output
    float rf_right_x, rf_right_y;
    component_get_terminal_pos(rf, 1, &rf_right_x, &rf_right_y);
    float opamp_out_x, opamp_out_y;
    component_get_terminal_pos(opamp, 2, &opamp_out_x, &opamp_out_y);

    int rf_right_node = circuit_find_or_create_node(circuit, rf_right_x, rf_right_y, 5.0f);
    int out_node = circuit_find_or_create_node(circuit, opamp_out_x, opamp_out_y, 5.0f);
    int corner_out_top = circuit_find_or_create_node(circuit, rf_right_x, opamp_out_y, 5.0f);
    circuit_add_wire(circuit, rf_right_node, corner_out_top);
    circuit_add_wire(circuit, corner_out_top, out_node);
    rf->node_ids[1] = rf_right_node;
    opamp->node_ids[2] = out_node;

    // Power rail to R1 top
    float r1_top_x, r1_top_y;
    component_get_terminal_pos(r1, 0, &r1_top_x, &r1_top_y);

    int r1_top_node = circuit_find_or_create_node(circuit, r1_top_x, r1_top_y, 5.0f);
    int corner_pwr = circuit_find_or_create_node(circuit, r1_top_x, y - 160, 5.0f);
    /* from the supply end of the rail, not the decoupling end: the divider is on the far side
       now, and running from corner_vcc would lay this wire on top of the rail it already has */
    circuit_add_wire(circuit, vcc_rail, corner_pwr);
    circuit_add_wire(circuit, corner_pwr, r1_top_node);
    r1->node_ids[0] = r1_top_node;

    // R1-R2 junction to inverting input
    float r1_bot_x, r1_bot_y;
    component_get_terminal_pos(r1, 1, &r1_bot_x, &r1_bot_y);
    float r2_top_x, r2_top_y;
    component_get_terminal_pos(r2, 0, &r2_top_x, &r2_top_y);
    float opamp_inv_x, opamp_inv_y;
    component_get_terminal_pos(opamp, 0, &opamp_inv_x, &opamp_inv_y);

    int ref_junc = circuit_find_or_create_node(circuit, r1_bot_x, r1_bot_y, 5.0f);
    int r2_top_node = circuit_find_or_create_node(circuit, r2_top_x, r2_top_y, 5.0f);
    circuit_add_wire(circuit, ref_junc, r2_top_node);
    r1->node_ids[1] = ref_junc;
    r2->node_ids[0] = r2_top_node;

    /* Out along the divider's own junction first, then up the op-amp's column. Turning at
       the divider instead - (r1_bot_x, opamp_inv_y) - put this wire inside both resistors. */
    int opamp_inv_node = circuit_find_or_create_node(circuit, opamp_inv_x, opamp_inv_y, 5.0f);
    int corner_inv = circuit_find_or_create_node(circuit, opamp_inv_x, r1_bot_y, 5.0f);
    circuit_add_wire(circuit, ref_junc, corner_inv);
    circuit_add_wire(circuit, corner_inv, opamp_inv_node);
    opamp->node_ids[0] = opamp_inv_node;

    // Output to load resistor
    float rload_top_x, rload_top_y;
    component_get_terminal_pos(rload, 0, &rload_top_x, &rload_top_y);

    int rload_top_node = circuit_find_or_create_node(circuit, rload_top_x, rload_top_y, 5.0f);
    int corner_load = circuit_find_or_create_node(circuit, rload_top_x, opamp_out_y, 5.0f);
    circuit_add_wire(circuit, out_node, corner_load);
    circuit_add_wire(circuit, corner_load, rload_top_node);
    rload->node_ids[0] = rload_top_node;

    // Total: vcc, gnd_vcc, c_dec, gnd_dec, vin, gnd_in, rin, opamp, rf, r1, r2, gnd_ref, rload, gnd_load
    return 14;
}

// Zener Voltage Reference
static int place_zener_ref(Circuit *circuit, float x, float y) {
    // Simple Zener reference with current limiting resistor

    // Power supply
    Component *vcc = add_comp(circuit, COMP_DC_VOLTAGE, x, y - 40, 0);
    if (!vcc) return 0;
    vcc->props.dc_voltage.voltage = 12.0;

    Component *gnd1 = add_comp(circuit, COMP_GROUND, x, y + 20, 0);

    // Current limiting resistor
    Component *rs = add_comp(circuit, COMP_RESISTOR, x + 80, y - 80, 90);
    rs->props.resistor.resistance = 1000.0; // Limits Zener current

    // Zener diode (5.1V reference). Rotation 270 puts the cathode (terminal 1) on top,
    // toward Rs/+12V, and the anode (terminal 0) at the bottom toward ground, so the
    // diode operates in reverse breakdown as a reference (not forward-biased at 0.6 V).
    Component *zener = add_comp(circuit, COMP_ZENER, x + 80, y, 270);
    zener->props.zener.vz = 5.1;
    zener->props.zener.rz = 10.0;

    Component *gnd2 = add_comp(circuit, COMP_GROUND, x + 80, y + 60, 0);

    // Load resistor
    Component *rload = add_comp(circuit, COMP_RESISTOR, x + 160, y, 90);
    rload->props.resistor.resistance = 10000.0;

    Component *gnd3 = add_comp(circuit, COMP_GROUND, x + 160, y + 60, 0);

    // Ground connections
    connect_terminals(circuit, vcc, 1, gnd1, 0);
    connect_terminals(circuit, zener, 0, gnd2, 0);   // anode to ground
    connect_terminals(circuit, rload, 1, gnd3, 0);

    // Vcc to Rs top
    float vcc_pos_x, vcc_pos_y;
    component_get_terminal_pos(vcc, 0, &vcc_pos_x, &vcc_pos_y);
    float rs_top_x, rs_top_y;
    component_get_terminal_pos(rs, 0, &rs_top_x, &rs_top_y);

    wire_L_shape(circuit, vcc_pos_x, vcc_pos_y, rs_top_x, rs_top_y, false);

    // Rs to Zener junction and load
    float rs_bot_x, rs_bot_y;
    component_get_terminal_pos(rs, 1, &rs_bot_x, &rs_bot_y);
    float zener_top_x, zener_top_y;
    component_get_terminal_pos(zener, 1, &zener_top_x, &zener_top_y);   // cathode
    float rload_top_x, rload_top_y;
    component_get_terminal_pos(rload, 0, &rload_top_x, &rload_top_y);

    int ref_junc = circuit_find_or_create_node(circuit, rs_bot_x, rs_bot_y, 5.0f);
    rs->node_ids[1] = ref_junc;

    int zener_top_node = circuit_find_or_create_node(circuit, zener_top_x, zener_top_y, 5.0f);
    circuit_add_wire(circuit, ref_junc, zener_top_node);
    zener->node_ids[1] = zener_top_node;

    int rload_top_node = circuit_find_or_create_node(circuit, rload_top_x, rload_top_y, 5.0f);
    int corner1 = circuit_find_or_create_node(circuit, rload_top_x, rs_bot_y, 5.0f);
    circuit_add_wire(circuit, ref_junc, corner1);
    circuit_add_wire(circuit, corner1, rload_top_node);
    rload->node_ids[0] = rload_top_node;

    return 6;
}

// Precision Full-Wave Rectifier (Absolute Value Circuit)
static int place_precision_rect(Circuit *circuit, float x, float y) {
    // Two-op-amp precision full-wave rectifier (Sedra/Smith "absolute value" circuit).
    //
    //   Vin --R1--+--|-\           D2      P
    //             |  |  >--out1--|>|--+------R3(5k)--+--|-\
    //             +--|<|-- D1 ---+    |               |  |  >--out2 = -|Vin|
    //             |            R2(10k)+        Vin --R4(10k)--+--|+/
    //             +--------------------+                      Rf(10k) out2->inv2
    //
    // Stage 1 (op1): Vin > 0 -> out1 swings negative, D1 conducts and holds the inverting
    // input at 0, D2 is off so P = 0.  Vin < 0 -> out1 swings positive, D2 conducts and R2
    // closes the loop, so P = -Vin = |Vin|.  The diode drops sit inside the loop and vanish.
    // Stage 2 (op2) sums Vin (R4) and P (R3 = R/2): out2 = -(Vin + 2P) = -|Vin|.
    Component *vin = add_comp(circuit, COMP_AC_VOLTAGE, x, y + 60, 0);            // +(0,20) -(0,100)
    if (!vin) return 0;
    vin->props.ac_voltage.amplitude = 1.0;
    vin->props.ac_voltage.frequency = 100.0;
    Component *gnd_in = add_comp(circuit, COMP_GROUND, x, y + 120, 0);
    Component *r1 = add_comp(circuit, COMP_RESISTOR, x + 80, y + 20, 0);          // (40,20)-(120,20)
    r1->props.resistor.resistance = 10000.0;
    Component *op1 = add_comp(circuit, COMP_OPAMP, x + 200, y + 40, 0);           // -(160,20) +(160,60) out(240,40)
    op1->props.opamp.ideal = true;
    Component *gnd_op1 = add_comp(circuit, COMP_GROUND, x + 140, y + 100, 0);     // terminal (140,80)
    Component *d1 = add_comp(circuit, COMP_DIODE, x + 200, y - 40, 0);            // A(160,-40) K(240,-40)
    Component *r2 = add_comp(circuit, COMP_RESISTOR, x + 200, y - 100, 0);        // (160,-100)-(240,-100)
    r2->props.resistor.resistance = 10000.0;
    Component *d2 = add_comp(circuit, COMP_DIODE, x + 320, y + 40, 0);            // A(280,40) K(360,40) = P
    Component *r3 = add_comp(circuit, COMP_RESISTOR, x + 420, y + 60, 0);         // (380,60)-(460,60)
    r3->props.resistor.resistance = 5000.0;
    Component *r4 = add_comp(circuit, COMP_RESISTOR, x + 460, y - 40, 90);        // (460,-80)-(460,0)
    r4->props.resistor.resistance = 10000.0;
    Component *op2 = add_comp(circuit, COMP_OPAMP, x + 520, y + 80, 0);           // -(480,60) +(480,100) out(560,80)
    op2->props.opamp.ideal = true;
    Component *gnd_op2 = add_comp(circuit, COMP_GROUND, x + 460, y + 140, 0);     // terminal (460,120)
    Component *rf = add_comp(circuit, COMP_RESISTOR, x + 520, y - 20, 0);         // (480,-20)-(560,-20)
    rf->props.resistor.resistance = 10000.0;
    Component *rload = add_comp(circuit, COMP_RESISTOR, x + 620, y + 120, 90);    // (620,80)-(620,160)
    rload->props.resistor.resistance = 10000.0;
    Component *gnd_load = add_comp(circuit, COMP_GROUND, x + 620, y + 180, 0);
#define PN(cx, cy) circuit_find_or_create_node(circuit, (cx), (cy), 5.0f)
#define PW(a, b) circuit_add_wire(circuit, (a), (b))
    connect_terminals(circuit, vin, 1, gnd_in, 0);
    connect_terminals(circuit, rload, 1, gnd_load, 0);

    // Vin -> R1 (with a tap at x+20 for the R4 path)
    int n_vin = PN(x, y + 20), tap = PN(x + 20, y + 20), r1l = PN(x + 40, y + 20);
    PW(n_vin, tap); PW(tap, r1l);
    // R1 -> inverting input, with the feedback column at x+140
    int r1r = PN(x + 120, y + 20), fbcol = PN(x + 140, y + 20), inv1 = PN(x + 160, y + 20);
    PW(r1r, fbcol); PW(fbcol, inv1);
    // op1 + input to ground
    int ni1 = PN(x + 160, y + 60), g1c = PN(x + 140, y + 60), g1 = PN(x + 140, y + 80);
    PW(ni1, g1c); PW(g1c, g1);
    // D1: inverting node up the column to the anode; cathode round the right to out1
    int fb_d1 = PN(x + 140, y - 40), d1a = PN(x + 160, y - 40), d1k = PN(x + 240, y - 40);
    PW(fbcol, fb_d1); PW(fb_d1, d1a);
    int out1 = PN(x + 240, y + 40), o1r = PN(x + 260, y + 40), o1u = PN(x + 260, y - 40);
    PW(out1, o1r); PW(o1r, o1u); PW(o1u, d1k);
    // R2: from the feedback column top to P
    int fb_r2 = PN(x + 140, y - 100), r2l = PN(x + 160, y - 100), r2r = PN(x + 240, y - 100);
    PW(fb_d1, fb_r2); PW(fb_r2, r2l);
    int pcol_top = PN(x + 360, y - 100), P = PN(x + 360, y + 40);
    PW(r2r, pcol_top); PW(pcol_top, P);
    // D2: out1 -> P
    int d2a = PN(x + 280, y + 40);
    PW(o1r, d2a);
    // P -> R3 -> inv2 junction
    int p_dn = PN(x + 360, y + 60), r3l = PN(x + 380, y + 60), r3r = PN(x + 460, y + 60), inv2 = PN(x + 480, y + 60);
    PW(P, p_dn); PW(p_dn, r3l); PW(r3r, inv2);
    // Vin tap -> over the top -> R4 -> inv2 junction
    int tap_up = PN(x + 20, y - 160), r4top_c = PN(x + 460, y - 160), r4t = PN(x + 460, y - 80), r4b = PN(x + 460, y);
    PW(tap, tap_up); PW(tap_up, r4top_c); PW(r4top_c, r4t); PW(r4b, r3r);
    // op2 + input to ground
    int ni2 = PN(x + 480, y + 100), g2c = PN(x + 460, y + 100), g2 = PN(x + 460, y + 120);
    PW(ni2, g2c); PW(g2c, g2);
    // Rf: out2 -> right column -> above -> inv2 (via the Rf left drop at x+480)
    int out2 = PN(x + 560, y + 80), o2r = PN(x + 580, y + 80), o2u = PN(x + 580, y - 20), rfr = PN(x + 560, y - 20), rfl = PN(x + 480, y - 20);
    PW(out2, o2r); PW(o2r, o2u); PW(o2u, rfr); PW(rfl, inv2);
    // out2 -> load
    int ld = PN(x + 620, y + 80);
    PW(o2r, ld);
#undef PN
#undef PW
    return 16;
}
static int place_7805_reg(Circuit *circuit, float x, float y) {
    // Input voltage source (9V)
    Component *vin = add_comp(circuit, COMP_DC_VOLTAGE, x - 100, y, 0);
    if (!vin) return 0;
    vin->props.dc_voltage.voltage = 9.0;

    Component *gnd_in = add_comp(circuit, COMP_GROUND, x - 100, y + 60, 0);

    // Input filter capacitor
    Component *cin = add_comp(circuit, COMP_CAPACITOR, x, y + 30, 90);
    cin->props.capacitor.capacitance = 0.33e-6;  // 0.33uF

    // 7805 regulator - positioned horizontally
    Component *reg = add_comp(circuit, COMP_7805, x + 80, y, 0);

    // Output filter capacitor
    Component *cout = add_comp(circuit, COMP_CAPACITOR, x + 180, y + 30, 90);
    cout->props.capacitor.capacitance = 0.1e-6;  // 0.1uF

    // Load resistor (50 ohms for 100mA at 5V)
    Component *rload = add_comp(circuit, COMP_RESISTOR, x + 280, y + 30, 90);
    rload->props.resistor.resistance = 50.0; rload->props.resistor.power_rating = 1.0;    // 0.5 W at 5 V / 100 mA: 1 W part

    Component *gnd_load = add_comp(circuit, COMP_GROUND, x + 280, y + 90, 0);

    // Get terminal positions
    float vin_pos_x, vin_pos_y, vin_neg_x, vin_neg_y;
    component_get_terminal_pos(vin, 0, &vin_pos_x, &vin_pos_y);
    component_get_terminal_pos(vin, 1, &vin_neg_x, &vin_neg_y);

    float gnd_in_x, gnd_in_y;
    component_get_terminal_pos(gnd_in, 0, &gnd_in_x, &gnd_in_y);

    float cin_top_x, cin_top_y, cin_bot_x, cin_bot_y;
    component_get_terminal_pos(cin, 0, &cin_top_x, &cin_top_y);
    component_get_terminal_pos(cin, 1, &cin_bot_x, &cin_bot_y);

    float reg_in_x, reg_in_y, reg_out_x, reg_out_y, reg_gnd_x, reg_gnd_y;
    component_get_terminal_pos(reg, 0, &reg_in_x, &reg_in_y);
    component_get_terminal_pos(reg, 1, &reg_out_x, &reg_out_y);
    component_get_terminal_pos(reg, 2, &reg_gnd_x, &reg_gnd_y);

    float cout_top_x, cout_top_y, cout_bot_x, cout_bot_y;
    component_get_terminal_pos(cout, 0, &cout_top_x, &cout_top_y);
    component_get_terminal_pos(cout, 1, &cout_bot_x, &cout_bot_y);

    float rload_top_x, rload_top_y, rload_bot_x, rload_bot_y;
    component_get_terminal_pos(rload, 0, &rload_top_x, &rload_top_y);
    component_get_terminal_pos(rload, 1, &rload_bot_x, &rload_bot_y);

    float gnd_load_x, gnd_load_y;
    component_get_terminal_pos(gnd_load, 0, &gnd_load_x, &gnd_load_y);

    // Connect Vin+ to input bus (top rail)
    int vin_pos_node = circuit_find_or_create_node(circuit, vin_pos_x, vin_pos_y, 5.0f);
    int input_bus = circuit_find_or_create_node(circuit, vin_pos_x, y - 40, 5.0f);
    circuit_add_wire(circuit, vin_pos_node, input_bus);
    vin->node_ids[0] = vin_pos_node;

    // Input bus to Cin top
    int cin_top_node = circuit_find_or_create_node(circuit, cin_top_x, cin_top_y, 5.0f);
    int bus_to_cin = circuit_find_or_create_node(circuit, cin_top_x, y - 40, 5.0f);
    circuit_add_wire(circuit, input_bus, bus_to_cin);
    circuit_add_wire(circuit, bus_to_cin, cin_top_node);
    cin->node_ids[0] = cin_top_node;

    // Input bus to regulator IN
    int reg_in_node = circuit_find_or_create_node(circuit, reg_in_x, reg_in_y, 5.0f);
    int bus_to_reg = circuit_find_or_create_node(circuit, reg_in_x, y - 40, 5.0f);
    circuit_add_wire(circuit, bus_to_cin, bus_to_reg);
    int corner_reg_in = circuit_find_or_create_node(circuit, reg_in_x, reg_in_y, 5.0f);
    circuit_add_wire(circuit, bus_to_reg, corner_reg_in);
    reg->node_ids[0] = reg_in_node;

    // Regulator OUT to output bus
    int reg_out_node = circuit_find_or_create_node(circuit, reg_out_x, reg_out_y, 5.0f);
    int output_bus = circuit_find_or_create_node(circuit, reg_out_x, y - 40, 5.0f);
    circuit_add_wire(circuit, reg_out_node, output_bus);
    reg->node_ids[1] = reg_out_node;

    // Output bus to Cout top
    int cout_top_node = circuit_find_or_create_node(circuit, cout_top_x, cout_top_y, 5.0f);
    int bus_to_cout = circuit_find_or_create_node(circuit, cout_top_x, y - 40, 5.0f);
    circuit_add_wire(circuit, output_bus, bus_to_cout);
    circuit_add_wire(circuit, bus_to_cout, cout_top_node);
    cout->node_ids[0] = cout_top_node;

    // Output bus to load
    int rload_top_node = circuit_find_or_create_node(circuit, rload_top_x, rload_top_y, 5.0f);
    int bus_to_load = circuit_find_or_create_node(circuit, rload_top_x, y - 40, 5.0f);
    circuit_add_wire(circuit, bus_to_cout, bus_to_load);
    circuit_add_wire(circuit, bus_to_load, rload_top_node);
    rload->node_ids[0] = rload_top_node;

    // Ground rail
    int gnd_in_node = circuit_find_or_create_node(circuit, gnd_in_x, gnd_in_y, 5.0f);
    int vin_neg_node = circuit_find_or_create_node(circuit, vin_neg_x, vin_neg_y, 5.0f);
    circuit_add_wire(circuit, vin_neg_node, gnd_in_node);
    vin->node_ids[1] = vin_neg_node;
    gnd_in->node_ids[0] = gnd_in_node;

    // Cin bottom to ground
    int cin_bot_node = circuit_find_or_create_node(circuit, cin_bot_x, cin_bot_y, 5.0f);
    int gnd_rail = circuit_find_or_create_node(circuit, cin_bot_x, y + 80, 5.0f);
    circuit_add_wire(circuit, cin_bot_node, gnd_rail);
    cin->node_ids[1] = cin_bot_node;

    // Connect Vin- to ground rail
    int corner_vin_gnd = circuit_find_or_create_node(circuit, vin_neg_x, y + 80, 5.0f);
    circuit_add_wire(circuit, gnd_in_node, corner_vin_gnd);
    circuit_add_wire(circuit, corner_vin_gnd, gnd_rail);

    // Regulator GND to ground rail
    int reg_gnd_node = circuit_find_or_create_node(circuit, reg_gnd_x, reg_gnd_y, 5.0f);
    int gnd_rail_reg = circuit_find_or_create_node(circuit, reg_gnd_x, y + 80, 5.0f);
    circuit_add_wire(circuit, gnd_rail, gnd_rail_reg);
    circuit_add_wire(circuit, reg_gnd_node, gnd_rail_reg);
    reg->node_ids[2] = reg_gnd_node;

    // Cout bottom to ground rail
    int cout_bot_node = circuit_find_or_create_node(circuit, cout_bot_x, cout_bot_y, 5.0f);
    int gnd_rail_cout = circuit_find_or_create_node(circuit, cout_bot_x, y + 80, 5.0f);
    circuit_add_wire(circuit, gnd_rail_reg, gnd_rail_cout);
    circuit_add_wire(circuit, cout_bot_node, gnd_rail_cout);
    cout->node_ids[1] = cout_bot_node;

    // Load resistor bottom to ground
    int rload_bot_node = circuit_find_or_create_node(circuit, rload_bot_x, rload_bot_y, 5.0f);
    int gnd_load_node = circuit_find_or_create_node(circuit, gnd_load_x, gnd_load_y, 5.0f);
    circuit_add_wire(circuit, rload_bot_node, gnd_load_node);
    rload->node_ids[1] = rload_bot_node;
    gnd_load->node_ids[0] = gnd_load_node;

    // Connect ground rail to load ground
    int gnd_rail_load = circuit_find_or_create_node(circuit, rload_bot_x, y + 80, 5.0f);
    circuit_add_wire(circuit, gnd_rail_cout, gnd_rail_load);
    circuit_add_wire(circuit, gnd_rail_load, gnd_load_node);

    return 8;  // vin, gnd_in, cin, reg, cout, rload, gnd_load
}

// LM317 Adjustable Regulator Circuit
// Vout = 1.25V * (1 + R2/R1) with R1=240 ohm, R2=720 ohm -> Vout ~= 5V
static int place_lm317_reg(Circuit *circuit, float x, float y) {
    // Input voltage source (12V)
    Component *vin = add_comp(circuit, COMP_DC_VOLTAGE, x - 100, y, 0);
    if (!vin) return 0;
    vin->props.dc_voltage.voltage = 12.0;

    Component *gnd_in = add_comp(circuit, COMP_GROUND, x - 100, y + 60, 0);

    // Input filter capacitor
    Component *cin = add_comp(circuit, COMP_CAPACITOR, x, y + 30, 90);
    cin->props.capacitor.capacitance = 0.1e-6;  // 0.1uF

    // LM317 regulator
    Component *reg = add_comp(circuit, COMP_LM317, x + 80, y, 0);

    // R1 (between OUT and ADJ) - 240 ohm
    Component *r1 = add_comp(circuit, COMP_RESISTOR, x + 180, y + 50, 90);
    r1->props.resistor.resistance = 240.0;

    /* R2 sits a body-length below R1, not overlapping it: at y + 110 the two symbols shared
       twenty pixels and the wires to the ADJ junction ran across R2's body. */
    Component *r2 = add_comp(circuit, COMP_RESISTOR, x + 180, y + 140, 90);
    r2->props.resistor.resistance = 720.0;

    // Output filter capacitor
    Component *cout = add_comp(circuit, COMP_CAPACITOR, x + 260, y + 30, 90);
    cout->props.capacitor.capacitance = 1.0e-6;  // 1uF

    // Load resistor
    Component *rload = add_comp(circuit, COMP_RESISTOR, x + 340, y + 30, 90);
    rload->props.resistor.resistance = 100.0;

    Component *gnd_load = add_comp(circuit, COMP_GROUND, x + 260, y + 210, 0);

    // Get terminal positions
    float vin_pos_x, vin_pos_y, vin_neg_x, vin_neg_y;
    component_get_terminal_pos(vin, 0, &vin_pos_x, &vin_pos_y);
    component_get_terminal_pos(vin, 1, &vin_neg_x, &vin_neg_y);

    float gnd_in_x, gnd_in_y;
    component_get_terminal_pos(gnd_in, 0, &gnd_in_x, &gnd_in_y);

    float cin_top_x, cin_top_y, cin_bot_x, cin_bot_y;
    component_get_terminal_pos(cin, 0, &cin_top_x, &cin_top_y);
    component_get_terminal_pos(cin, 1, &cin_bot_x, &cin_bot_y);

    float reg_in_x, reg_in_y, reg_out_x, reg_out_y, reg_adj_x, reg_adj_y;
    component_get_terminal_pos(reg, 0, &reg_in_x, &reg_in_y);
    component_get_terminal_pos(reg, 1, &reg_out_x, &reg_out_y);
    component_get_terminal_pos(reg, 2, &reg_adj_x, &reg_adj_y);

    float r1_top_x, r1_top_y, r1_bot_x, r1_bot_y;
    component_get_terminal_pos(r1, 0, &r1_top_x, &r1_top_y);
    component_get_terminal_pos(r1, 1, &r1_bot_x, &r1_bot_y);

    float r2_top_x, r2_top_y, r2_bot_x, r2_bot_y;
    component_get_terminal_pos(r2, 0, &r2_top_x, &r2_top_y);
    component_get_terminal_pos(r2, 1, &r2_bot_x, &r2_bot_y);

    float cout_top_x, cout_top_y, cout_bot_x, cout_bot_y;
    component_get_terminal_pos(cout, 0, &cout_top_x, &cout_top_y);
    component_get_terminal_pos(cout, 1, &cout_bot_x, &cout_bot_y);

    float rload_top_x, rload_top_y, rload_bot_x, rload_bot_y;
    component_get_terminal_pos(rload, 0, &rload_top_x, &rload_top_y);
    component_get_terminal_pos(rload, 1, &rload_bot_x, &rload_bot_y);

    float gnd_load_x, gnd_load_y;
    component_get_terminal_pos(gnd_load, 0, &gnd_load_x, &gnd_load_y);

    // Input power rail
    int vin_pos_node = circuit_find_or_create_node(circuit, vin_pos_x, vin_pos_y, 5.0f);
    int input_bus = circuit_find_or_create_node(circuit, vin_pos_x, y - 40, 5.0f);
    wire_ortho(circuit, vin_pos_node, input_bus);
    vin->node_ids[0] = vin_pos_node;

    // Cin top to input bus
    int cin_top_node = circuit_find_or_create_node(circuit, cin_top_x, cin_top_y, 5.0f);
    int bus_to_cin = circuit_find_or_create_node(circuit, cin_top_x, y - 40, 5.0f);
    wire_ortho(circuit, input_bus, bus_to_cin);
    wire_ortho(circuit, bus_to_cin, cin_top_node);
    cin->node_ids[0] = cin_top_node;

    // Regulator IN to input bus
    int reg_in_node = circuit_find_or_create_node(circuit, reg_in_x, reg_in_y, 5.0f);
    int bus_to_reg = circuit_find_or_create_node(circuit, reg_in_x, y - 40, 5.0f);
    wire_ortho(circuit, bus_to_cin, bus_to_reg);
    wire_ortho(circuit, bus_to_reg, reg_in_node);
    reg->node_ids[0] = reg_in_node;

    // Output power rail from regulator OUT
    int reg_out_node = circuit_find_or_create_node(circuit, reg_out_x, reg_out_y, 5.0f);
    int output_bus = circuit_find_or_create_node(circuit, reg_out_x, y - 40, 5.0f);
    wire_ortho(circuit, reg_out_node, output_bus);
    reg->node_ids[1] = reg_out_node;

    // R1 top to output bus
    int r1_top_node = circuit_find_or_create_node(circuit, r1_top_x, r1_top_y, 5.0f);
    int bus_to_r1 = circuit_find_or_create_node(circuit, r1_top_x, y - 40, 5.0f);
    wire_ortho(circuit, output_bus, bus_to_r1);
    wire_ortho(circuit, bus_to_r1, r1_top_node);
    r1->node_ids[0] = r1_top_node;

    // Cout top to output bus
    int cout_top_node = circuit_find_or_create_node(circuit, cout_top_x, cout_top_y, 5.0f);
    int bus_to_cout = circuit_find_or_create_node(circuit, cout_top_x, y - 40, 5.0f);
    wire_ortho(circuit, bus_to_r1, bus_to_cout);
    wire_ortho(circuit, bus_to_cout, cout_top_node);
    cout->node_ids[0] = cout_top_node;

    // Rload top to output bus
    int rload_top_node = circuit_find_or_create_node(circuit, rload_top_x, rload_top_y, 5.0f);
    int bus_to_load = circuit_find_or_create_node(circuit, rload_top_x, y - 40, 5.0f);
    wire_ortho(circuit, bus_to_cout, bus_to_load);
    wire_ortho(circuit, bus_to_load, rload_top_node);
    rload->node_ids[0] = rload_top_node;

    // R1 bottom to ADJ and R2 top (feedback junction)
    int r1_bot_node = circuit_find_or_create_node(circuit, r1_bot_x, r1_bot_y, 5.0f);
    int reg_adj_node = circuit_find_or_create_node(circuit, reg_adj_x, reg_adj_y, 5.0f);
    int r2_top_node = circuit_find_or_create_node(circuit, r2_top_x, r2_top_y, 5.0f);
    r1->node_ids[1] = r1_bot_node;
    r2->node_ids[0] = r2_top_node;
    reg->node_ids[2] = reg_adj_node;

    // Connect R1 bottom to ADJ
    int adj_junction = circuit_find_or_create_node(circuit, reg_adj_x, r1_bot_y, 5.0f);
    wire_ortho(circuit, r1_bot_node, adj_junction);
    wire_ortho(circuit, adj_junction, reg_adj_node);

    // Connect R2 top to ADJ junction
    wire_ortho(circuit, adj_junction, r2_top_node);

    // Ground connections
    int gnd_in_node = circuit_find_or_create_node(circuit, gnd_in_x, gnd_in_y, 5.0f);
    int vin_neg_node = circuit_find_or_create_node(circuit, vin_neg_x, vin_neg_y, 5.0f);
    wire_ortho(circuit, vin_neg_node, gnd_in_node);
    vin->node_ids[1] = vin_neg_node;
    gnd_in->node_ids[0] = gnd_in_node;

    // Ground rail
    float gnd_y = y + 200;   /* below R2, not through the middle of it */
    int gnd_rail = circuit_find_or_create_node(circuit, cin_bot_x, gnd_y, 5.0f);

    // Cin bottom to ground
    int cin_bot_node = circuit_find_or_create_node(circuit, cin_bot_x, cin_bot_y, 5.0f);
    wire_ortho(circuit, cin_bot_node, gnd_rail);
    cin->node_ids[1] = cin_bot_node;

    // Connect vin- to ground rail
    int corner_vin_gnd = circuit_find_or_create_node(circuit, vin_neg_x, gnd_y, 5.0f);
    wire_ortho(circuit, gnd_in_node, corner_vin_gnd);
    wire_ortho(circuit, corner_vin_gnd, gnd_rail);

    // R2 bottom to ground rail
    int r2_bot_node = circuit_find_or_create_node(circuit, r2_bot_x, r2_bot_y, 5.0f);
    int gnd_rail_r2 = circuit_find_or_create_node(circuit, r2_bot_x, gnd_y, 5.0f);
    wire_ortho(circuit, gnd_rail, gnd_rail_r2);
    wire_ortho(circuit, r2_bot_node, gnd_rail_r2);
    r2->node_ids[1] = r2_bot_node;

    // Cout bottom to ground rail
    int cout_bot_node = circuit_find_or_create_node(circuit, cout_bot_x, cout_bot_y, 5.0f);
    int gnd_rail_cout = circuit_find_or_create_node(circuit, cout_bot_x, gnd_y, 5.0f);
    wire_ortho(circuit, gnd_rail_r2, gnd_rail_cout);
    wire_ortho(circuit, cout_bot_node, gnd_rail_cout);
    cout->node_ids[1] = cout_bot_node;

    // Rload bottom and ground symbol
    int rload_bot_node = circuit_find_or_create_node(circuit, rload_bot_x, rload_bot_y, 5.0f);
    int gnd_load_node = circuit_find_or_create_node(circuit, gnd_load_x, gnd_load_y, 5.0f);
    int gnd_rail_load = circuit_find_or_create_node(circuit, rload_bot_x, gnd_y, 5.0f);
    wire_ortho(circuit, gnd_rail_cout, gnd_rail_load);
    wire_ortho(circuit, rload_bot_node, gnd_rail_load);
    rload->node_ids[1] = rload_bot_node;

    // Ground symbol connection
    wire_ortho(circuit, gnd_rail_cout, gnd_load_node);
    gnd_load->node_ids[0] = gnd_load_node;

    return 10;  // vin, gnd_in, cin, reg, r1, r2, cout, rload, gnd_load
}

// TL431 Precision Shunt Reference Circuit
// Used as a precision 2.5V reference with external resistor setting
static int place_tl431_ref(Circuit *circuit, float x, float y) {
    // Input voltage source (5V)
    Component *vin = add_comp(circuit, COMP_DC_VOLTAGE, x - 80, y, 0);
    if (!vin) return 0;
    vin->props.dc_voltage.voltage = 5.0;

    Component *gnd_in = add_comp(circuit, COMP_GROUND, x - 80, y + 60, 0);

    // Series resistor (limits current through TL431)
    Component *rs = add_comp(circuit, COMP_RESISTOR, x + 20, y - 40, 0);
    rs->props.resistor.resistance = 470.0;  // 470 ohm

    // TL431 shunt reference
    Component *ref = add_comp(circuit, COMP_TL431, x + 100, y + 20, 0);

    // Load resistor to demonstrate voltage reference
    Component *rload = add_comp(circuit, COMP_RESISTOR, x + 180, y + 20, 90);
    rload->props.resistor.resistance = 1000.0;  // 1k ohm

    Component *gnd_load = add_comp(circuit, COMP_GROUND, x + 180, y + 100, 0);

    // Get terminal positions
    float vin_pos_x, vin_pos_y, vin_neg_x, vin_neg_y;
    component_get_terminal_pos(vin, 0, &vin_pos_x, &vin_pos_y);
    component_get_terminal_pos(vin, 1, &vin_neg_x, &vin_neg_y);

    float gnd_in_x, gnd_in_y;
    component_get_terminal_pos(gnd_in, 0, &gnd_in_x, &gnd_in_y);

    float rs_left_x, rs_left_y, rs_right_x, rs_right_y;
    component_get_terminal_pos(rs, 0, &rs_left_x, &rs_left_y);
    component_get_terminal_pos(rs, 1, &rs_right_x, &rs_right_y);

    // TL431: K(0)=cathode, A(1)=anode, REF(2)=reference
    float ref_k_x, ref_k_y, ref_a_x, ref_a_y, ref_ref_x, ref_ref_y;
    component_get_terminal_pos(ref, 0, &ref_k_x, &ref_k_y);
    component_get_terminal_pos(ref, 1, &ref_a_x, &ref_a_y);
    component_get_terminal_pos(ref, 2, &ref_ref_x, &ref_ref_y);

    float rload_top_x, rload_top_y, rload_bot_x, rload_bot_y;
    component_get_terminal_pos(rload, 0, &rload_top_x, &rload_top_y);
    component_get_terminal_pos(rload, 1, &rload_bot_x, &rload_bot_y);

    float gnd_load_x, gnd_load_y;
    component_get_terminal_pos(gnd_load, 0, &gnd_load_x, &gnd_load_y);

    // Vin+ to Rs left
    int vin_pos_node = circuit_find_or_create_node(circuit, vin_pos_x, vin_pos_y, 5.0f);
    int rs_left_node = circuit_find_or_create_node(circuit, rs_left_x, rs_left_y, 5.0f);
    vin->node_ids[0] = vin_pos_node;
    rs->node_ids[0] = rs_left_node;

    int corner_vin_rs = circuit_find_or_create_node(circuit, vin_pos_x, rs_left_y, 5.0f);
    circuit_add_wire(circuit, vin_pos_node, corner_vin_rs);
    circuit_add_wire(circuit, corner_vin_rs, rs_left_node);

    // Rs right to TL431 cathode (K) and Rload top
    int rs_right_node = circuit_find_or_create_node(circuit, rs_right_x, rs_right_y, 5.0f);
    int ref_k_node = circuit_find_or_create_node(circuit, ref_k_x, ref_k_y, 5.0f);
    int rload_top_node = circuit_find_or_create_node(circuit, rload_top_x, rload_top_y, 5.0f);
    rs->node_ids[1] = rs_right_node;
    ref->node_ids[0] = ref_k_node;
    rload->node_ids[0] = rload_top_node;

    // Output junction (cathode node is the reference voltage output)
    int output_junction = circuit_find_or_create_node(circuit, ref_k_x, rs_right_y, 5.0f);
    circuit_add_wire(circuit, rs_right_node, output_junction);
    circuit_add_wire(circuit, output_junction, ref_k_node);

    // Rload top to output junction
    int corner_load = circuit_find_or_create_node(circuit, rload_top_x, rs_right_y, 5.0f);
    circuit_add_wire(circuit, output_junction, corner_load);
    circuit_add_wire(circuit, corner_load, rload_top_node);

    // TL431 REF connected to cathode for 2.5V reference mode
    int ref_ref_node = circuit_find_or_create_node(circuit, ref_ref_x, ref_ref_y, 5.0f);
    ref->node_ids[2] = ref_ref_node;

    // Connect REF to cathode for basic 2.5V shunt mode
    int corner_ref_k = circuit_find_or_create_node(circuit, ref_k_x, ref_ref_y, 5.0f);
    circuit_add_wire(circuit, ref_ref_node, corner_ref_k);
    circuit_add_wire(circuit, corner_ref_k, ref_k_node);

    // Ground connections
    int gnd_in_node = circuit_find_or_create_node(circuit, gnd_in_x, gnd_in_y, 5.0f);
    int vin_neg_node = circuit_find_or_create_node(circuit, vin_neg_x, vin_neg_y, 5.0f);
    circuit_add_wire(circuit, vin_neg_node, gnd_in_node);
    vin->node_ids[1] = vin_neg_node;
    gnd_in->node_ids[0] = gnd_in_node;

    // Ground rail
    float gnd_y = y + 90;
    int gnd_rail = circuit_find_or_create_node(circuit, vin_neg_x, gnd_y, 5.0f);
    circuit_add_wire(circuit, gnd_in_node, gnd_rail);

    // TL431 anode to ground
    int ref_a_node = circuit_find_or_create_node(circuit, ref_a_x, ref_a_y, 5.0f);
    ref->node_ids[1] = ref_a_node;
    int gnd_rail_ref = circuit_find_or_create_node(circuit, ref_a_x, gnd_y, 5.0f);
    circuit_add_wire(circuit, gnd_rail, gnd_rail_ref);
    circuit_add_wire(circuit, ref_a_node, gnd_rail_ref);

    // Rload bottom to ground
    int rload_bot_node = circuit_find_or_create_node(circuit, rload_bot_x, rload_bot_y, 5.0f);
    int gnd_load_node = circuit_find_or_create_node(circuit, gnd_load_x, gnd_load_y, 5.0f);
    circuit_add_wire(circuit, rload_bot_node, gnd_load_node);
    rload->node_ids[1] = rload_bot_node;
    gnd_load->node_ids[0] = gnd_load_node;

    // Connect ground rail to load ground
    int gnd_rail_load = circuit_find_or_create_node(circuit, rload_bot_x, gnd_y, 5.0f);
    circuit_add_wire(circuit, gnd_rail_ref, gnd_rail_load);
    circuit_add_wire(circuit, gnd_rail_load, gnd_load_node);

    return 7;  // vin, gnd_in, rs, ref, rload, gnd_load
}

// =============================================================================
// RLC RESONANT CIRCUITS
// =============================================================================

// Series RLC: Vin --[R]--[L]--[C]-- GND
// f0 = 1/(2*pi*sqrt(LC)) = 159Hz with L=10mH, C=100uF
static int place_series_rlc(Circuit *circuit, float x, float y) {
    // Layout: AC source on left, R-L-C in series horizontally, ground below C

    // AC voltage source (+ terminal at y when placed at y+40)
    Component *vsrc = add_comp(circuit, COMP_AC_VOLTAGE, x, y + 40, 0);
    if (!vsrc) return 0;
    vsrc->props.ac_voltage.amplitude = 5.0;
    vsrc->props.ac_voltage.frequency = 159.0;  // Near resonance
    // Frequency sweep 50 Hz -> 500 Hz (log, 3 s each way): the resonance at 159 Hz shows as a peak
    vsrc->props.ac_voltage.frequency_sweep.enabled = true;
    vsrc->props.ac_voltage.frequency_sweep.mode = SWEEP_LOG;
    vsrc->props.ac_voltage.frequency_sweep.start_value = 30;
    vsrc->props.ac_voltage.frequency_sweep.end_value = 800;
    vsrc->props.ac_voltage.frequency_sweep.sweep_time = 3;
    vsrc->props.ac_voltage.frequency_sweep.repeat = true;
    vsrc->props.ac_voltage.frequency_sweep.bidirectional = true;

    // Ground for source (at y+100)
    Component *gnd1 = add_comp(circuit, COMP_GROUND, x, y + 100, 0);

    // Resistor horizontal at y (x+60 to x+140)
    Component *res = add_comp(circuit, COMP_RESISTOR, x + 100, y, 0);
    res->props.resistor.resistance = 3.3;   // Q = sqrt(L/C)/R = 3: Vc peaks at 3*Vin = 15 V on resonance

    // Inductor horizontal at y (x+180 to x+260)
    Component *ind = add_comp(circuit, COMP_INDUCTOR, x + 220, y, 0);
    ind->props.inductor.inductance = 10e-3;  // 10mH

    // Capacitor vertical (rotation 90) at x+300
    Component *cap = add_comp(circuit, COMP_CAPACITOR, x + 300, y + 40, 90);
    cap->props.capacitor.capacitance = 100e-6;  // 100uF

    // Ground for capacitor
    Component *gnd2 = add_comp(circuit, COMP_GROUND, x + 300, y + 100, 0);

    // Connect source negative to ground
    connect_terminals(circuit, vsrc, 1, gnd1, 0);

    // Connect source positive to resistor
    connect_terminals(circuit, vsrc, 0, res, 0);

    // Connect resistor to inductor
    connect_terminals(circuit, res, 1, ind, 0);

    // Connect inductor to capacitor top
    connect_terminals(circuit, ind, 1, cap, 0);

    // Connect capacitor to ground
    connect_terminals(circuit, cap, 1, gnd2, 0);

    return 6;
}

// Parallel RLC (Tank): Vin --+--[R]--+-- GND
//                           |       |
//                          [L]     [C]
//                           |       |
//                           +-------+
// f0 = 1/(2*pi*sqrt(LC)) = 159Hz
static int place_parallel_rlc(Circuit *circuit, float x, float y) {
    // Source drives the tank through R (1k). Tank impedance peaks at f0 = 1/(2*pi*sqrt(LC))
    // = 159 Hz, so the tank voltage is near the full source voltage there and small
    // elsewhere (Q = R*sqrt(C/L) = 100 with R = 1k). The source sweeps 30-800 Hz.
    Component *vsrc = add_comp(circuit, COMP_AC_VOLTAGE, x, y + 60, 0);             // +(0,20) -(0,100)
    if (!vsrc) return 0;
    vsrc->props.ac_voltage.amplitude = 5.0;
    vsrc->props.ac_voltage.frequency = 159.0;
    vsrc->props.ac_voltage.frequency_sweep.enabled = true;
    vsrc->props.ac_voltage.frequency_sweep.mode = SWEEP_LOG;
    vsrc->props.ac_voltage.frequency_sweep.start_value = 30;
    vsrc->props.ac_voltage.frequency_sweep.end_value = 800;
    vsrc->props.ac_voltage.frequency_sweep.sweep_time = 3;
    vsrc->props.ac_voltage.frequency_sweep.repeat = true;
    vsrc->props.ac_voltage.frequency_sweep.bidirectional = true;
    Component *gnd = add_comp(circuit, COMP_GROUND, x, y + 140, 0);
    Component *res = add_comp(circuit, COMP_RESISTOR, x + 100, y + 20, 0);           // (60,20)-(140,20)
    res->props.resistor.resistance = 1000.0;
    Component *ind = add_comp(circuit, COMP_INDUCTOR, x + 180, y + 60, 90);          // (180,20)-(180,100)
    ind->props.inductor.inductance = 10e-3;
    Component *cap = add_comp(circuit, COMP_CAPACITOR, x + 260, y + 60, 90);         // (260,20)-(260,100)
    cap->props.capacitor.capacitance = 100e-6;
    Component *gnd2 = add_comp(circuit, COMP_GROUND, x + 260, y + 140, 0);           // terminal (260,120)
    connect_terminals(circuit, vsrc, 1, gnd, 0);
    connect_terminals(circuit, vsrc, 0, res, 0);          // (0,20) -> (60,20)
    int tank = circuit_find_or_create_node(circuit, x + 180, y + 20, 5.0f);
    int r_r = circuit_find_or_create_node(circuit, x + 140, y + 20, 5.0f);
    int c_t = circuit_find_or_create_node(circuit, x + 260, y + 20, 5.0f);
    circuit_add_wire(circuit, r_r, tank);
    circuit_add_wire(circuit, tank, c_t);
    int l_b = circuit_find_or_create_node(circuit, x + 180, y + 100, 5.0f);
    int c_b = circuit_find_or_create_node(circuit, x + 260, y + 100, 5.0f);
    int g2 = circuit_find_or_create_node(circuit, x + 260, y + 120, 5.0f);
    circuit_add_wire(circuit, l_b, c_b);
    circuit_add_wire(circuit, c_b, g2);
    res->node_ids[1] = r_r; ind->node_ids[0] = tank; ind->node_ids[1] = l_b;
    cap->node_ids[0] = c_t; cap->node_ids[1] = c_b; gnd2->node_ids[0] = g2;
    return 7;
}
static int place_wheatstone_bridge(Circuit *circuit, float x, float y) {
    // Layout: DC source on left, diamond of resistors

    // DC voltage source (vertical). Its terminals sit at y+20 / y+100, clear of both
    // resistor rows (y and y+120) so no routing corner lands on a source terminal.
    Component *vsrc = add_comp(circuit, COMP_DC_VOLTAGE, x, y + 60, 0);
    if (!vsrc) return 0;
    vsrc->props.dc_voltage.voltage = 10.0;

    // Ground for source
    Component *gnd = add_comp(circuit, COMP_GROUND, x, y + 160, 0);

    // Bridge resistors - create diamond layout
    // R1 and R2 on top row (horizontal)
    // R3 and R4 on bottom row (horizontal)

    // Top-left resistor R1 (horizontal)
    Component *r1 = add_comp(circuit, COMP_RESISTOR, x + 100, y, 0);
    r1->props.resistor.resistance = 1000.0;

    // Top-right resistor R2 (horizontal)
    Component *r2 = add_comp(circuit, COMP_RESISTOR, x + 220, y, 0);
    r2->props.resistor.resistance = 1000.0;

    // Bottom-left resistor R3 (horizontal)
    Component *r3 = add_comp(circuit, COMP_RESISTOR, x + 100, y + 120, 0);
    r3->props.resistor.resistance = 1000.0;

    // Bottom-right resistor R4 (variable - use 1.1k to unbalance)
    Component *r4 = add_comp(circuit, COMP_RESISTOR, x + 220, y + 120, 0);
    r4->props.resistor.resistance = 1100.0;  // Slightly unbalanced

    // Get terminal positions
    float vsrc_pos_x, vsrc_pos_y, vsrc_neg_x, vsrc_neg_y;
    component_get_terminal_pos(vsrc, 0, &vsrc_pos_x, &vsrc_pos_y);
    component_get_terminal_pos(vsrc, 1, &vsrc_neg_x, &vsrc_neg_y);

    // Connect source to ground
    connect_terminals(circuit, vsrc, 1, gnd, 0);

    // Left side (source + connects to R1 left and R3 left)
    float r1_left_x, r1_left_y;
    component_get_terminal_pos(r1, 0, &r1_left_x, &r1_left_y);
    float r3_left_x, r3_left_y;
    component_get_terminal_pos(r3, 0, &r3_left_x, &r3_left_y);

    int node_vsrc_pos = circuit_find_or_create_node(circuit, vsrc_pos_x, vsrc_pos_y, 5.0f);
    vsrc->node_ids[0] = node_vsrc_pos;

    // Wire from vsrc+ up to top row height, then right to R1 left
    int corner_top_left = circuit_find_or_create_node(circuit, r1_left_x, vsrc_pos_y, 5.0f);
    circuit_add_wire(circuit, node_vsrc_pos, corner_top_left);

    int node_r1_left = circuit_find_or_create_node(circuit, r1_left_x, r1_left_y, 5.0f);
    r1->node_ids[0] = node_r1_left;
    circuit_add_wire(circuit, corner_top_left, node_r1_left);

    // Left rail: R1 left straight down to R3 left (both fed from vsrc+)
    int node_r3_left = circuit_find_or_create_node(circuit, r3_left_x, r3_left_y, 5.0f);
    r3->node_ids[0] = node_r3_left;
    circuit_add_wire(circuit, node_r1_left, node_r3_left);

    // Right side (R2 right and R4 right connect to ground rail)
    float r2_right_x, r2_right_y;
    component_get_terminal_pos(r2, 1, &r2_right_x, &r2_right_y);
    float r4_right_x, r4_right_y;
    component_get_terminal_pos(r4, 1, &r4_right_x, &r4_right_y);

    // Create right rail at x+300
    float rail_right_x = x + 300;

    int node_r2_right = circuit_find_or_create_node(circuit, r2_right_x, r2_right_y, 5.0f);
    r2->node_ids[1] = node_r2_right;
    int corner_top_right = circuit_find_or_create_node(circuit, rail_right_x, r2_right_y, 5.0f);
    circuit_add_wire(circuit, node_r2_right, corner_top_right);

    int node_r4_right = circuit_find_or_create_node(circuit, r4_right_x, r4_right_y, 5.0f);
    r4->node_ids[1] = node_r4_right;
    int corner_bot_right = circuit_find_or_create_node(circuit, rail_right_x, r4_right_y, 5.0f);
    circuit_add_wire(circuit, node_r4_right, corner_bot_right);

    // Connect right rail vertically
    circuit_add_wire(circuit, corner_top_right, corner_bot_right);

    // Connect right rail to ground
    float gnd_term_x, gnd_term_y;
    component_get_terminal_pos(gnd, 0, &gnd_term_x, &gnd_term_y);
    int node_gnd = circuit_find_or_create_node(circuit, gnd_term_x, gnd_term_y, 5.0f);
    gnd->node_ids[0] = node_gnd;

    int corner_gnd = circuit_find_or_create_node(circuit, rail_right_x, gnd_term_y, 5.0f);
    circuit_add_wire(circuit, corner_bot_right, corner_gnd);
    circuit_add_wire(circuit, corner_gnd, node_gnd);

    // Center connections: R1-R2 junction and R3-R4 junction (the bridge output)
    float r1_right_x, r1_right_y;
    component_get_terminal_pos(r1, 1, &r1_right_x, &r1_right_y);
    float r2_left_x, r2_left_y;
    component_get_terminal_pos(r2, 0, &r2_left_x, &r2_left_y);

    int node_r1_right = circuit_find_or_create_node(circuit, r1_right_x, r1_right_y, 5.0f);
    r1->node_ids[1] = node_r1_right;
    int node_r2_left = circuit_find_or_create_node(circuit, r2_left_x, r2_left_y, 5.0f);
    r2->node_ids[0] = node_r2_left;
    circuit_add_wire(circuit, node_r1_right, node_r2_left);

    float r3_right_x, r3_right_y;
    component_get_terminal_pos(r3, 1, &r3_right_x, &r3_right_y);
    float r4_left_x, r4_left_y;
    component_get_terminal_pos(r4, 0, &r4_left_x, &r4_left_y);

    int node_r3_right = circuit_find_or_create_node(circuit, r3_right_x, r3_right_y, 5.0f);
    r3->node_ids[1] = node_r3_right;
    int node_r4_left = circuit_find_or_create_node(circuit, r4_left_x, r4_left_y, 5.0f);
    r4->node_ids[0] = node_r4_left;
    circuit_add_wire(circuit, node_r3_right, node_r4_left);

    return 7;  // vsrc, gnd, r1, r2, r3, r4
}

// Peak Detector: Vin --[Op-Amp]--[D]--+--[C]-- GND
//                                     |
//                                    Vout
static int place_peak_detector(Circuit *circuit, float x, float y) {
    // Simple peak detector: op-amp buffer -> diode -> capacitor

    // AC voltage source (input signal)
    Component *vsrc = add_comp(circuit, COMP_AC_VOLTAGE, x, y + 60, 0);
    if (!vsrc) return 0;
    vsrc->props.ac_voltage.amplitude = 5.0;
    vsrc->props.ac_voltage.frequency = 1000.0;   // 1 kHz carrier
    // Amplitude sweeps 1 V -> 5 V -> 1 V every second (bidirectional, repeating)
    vsrc->props.ac_voltage.amplitude_sweep.enabled = true;
    vsrc->props.ac_voltage.amplitude_sweep.mode = SWEEP_LINEAR;
    vsrc->props.ac_voltage.amplitude_sweep.start_value = 1.0;
    vsrc->props.ac_voltage.amplitude_sweep.end_value = 5.0;
    vsrc->props.ac_voltage.amplitude_sweep.sweep_time = 0.5;
    vsrc->props.ac_voltage.amplitude_sweep.repeat = true;
    vsrc->props.ac_voltage.amplitude_sweep.bidirectional = true;

    // Ground for source
    Component *gnd1 = add_comp(circuit, COMP_GROUND, x, y + 140, 0);

    // Op-amp (voltage follower configuration)
    Component *opamp = add_comp(circuit, COMP_OPAMP, x + 140, y + 20, 0);

    // Diode (horizontal)
    Component *diode = add_comp(circuit, COMP_DIODE, x + 240, y + 20, 0);

    // Hold capacitor (vertical)
    Component *cap = add_comp(circuit, COMP_CAPACITOR, x + 320, y + 60, 90);
    cap->props.capacitor.capacitance = 1e-6;   // 1 uF (R*C with the bleed = 47 ms)

    // Ground for capacitor
    Component *gnd2 = add_comp(circuit, COMP_GROUND, x + 320, y + 140, 0);
    // Bleed resistor so the held peak decays and the output follows a falling envelope
    Component *rbleed = add_comp(circuit, COMP_RESISTOR, x + 380, y + 60, 90);
    rbleed->props.resistor.resistance = 47000.0;
    Component *gnd3 = add_comp(circuit, COMP_GROUND, x + 380, y + 140, 0);

    // Get terminal positions
    float vsrc_pos_x, vsrc_pos_y, vsrc_neg_x, vsrc_neg_y;
    component_get_terminal_pos(vsrc, 0, &vsrc_pos_x, &vsrc_pos_y);
    component_get_terminal_pos(vsrc, 1, &vsrc_neg_x, &vsrc_neg_y);

    float opamp_inv_x, opamp_inv_y;      // Inverting input (-)
    float opamp_noninv_x, opamp_noninv_y; // Non-inverting input (+)
    float opamp_out_x, opamp_out_y;       // Output
    component_get_terminal_pos(opamp, 0, &opamp_inv_x, &opamp_inv_y);
    component_get_terminal_pos(opamp, 1, &opamp_noninv_x, &opamp_noninv_y);
    component_get_terminal_pos(opamp, 2, &opamp_out_x, &opamp_out_y);

    // Source negative to ground
    connect_terminals(circuit, vsrc, 1, gnd1, 0);

    // Source positive to op-amp non-inverting input
    int node_vsrc_pos = circuit_find_or_create_node(circuit, vsrc_pos_x, vsrc_pos_y, 5.0f);
    vsrc->node_ids[0] = node_vsrc_pos;

    int node_opamp_noninv = circuit_find_or_create_node(circuit, opamp_noninv_x, opamp_noninv_y, 5.0f);
    opamp->node_ids[1] = node_opamp_noninv;

    // L-shape: right then down
    int corner1 = circuit_find_or_create_node(circuit, opamp_noninv_x, vsrc_pos_y, 5.0f);
    circuit_add_wire(circuit, node_vsrc_pos, corner1);
    circuit_add_wire(circuit, corner1, node_opamp_noninv);

    // Op-amp output to diode anode
    float diode_a_x, diode_a_y, diode_c_x, diode_c_y;
    component_get_terminal_pos(diode, 0, &diode_a_x, &diode_a_y);  // Anode
    component_get_terminal_pos(diode, 1, &diode_c_x, &diode_c_y);  // Cathode

    int node_opamp_out = circuit_find_or_create_node(circuit, opamp_out_x, opamp_out_y, 5.0f);
    opamp->node_ids[2] = node_opamp_out;
    int node_diode_a = circuit_find_or_create_node(circuit, diode_a_x, diode_a_y, 5.0f);
    diode->node_ids[0] = node_diode_a;
    circuit_add_wire(circuit, node_opamp_out, node_diode_a);

    // Feedback: diode cathode back to op-amp inverting input
    int node_opamp_inv = circuit_find_or_create_node(circuit, opamp_inv_x, opamp_inv_y, 5.0f);
    opamp->node_ids[0] = node_opamp_inv;
    int node_diode_c = circuit_find_or_create_node(circuit, diode_c_x, diode_c_y, 5.0f);
    diode->node_ids[1] = node_diode_c;

    // Bring feedback in from above, clear of the non-inverting input.
    float feedback_y = y - 60;
    int corner_fb1 = circuit_find_or_create_node(circuit, diode_c_x, feedback_y, 5.0f);
    circuit_add_wire(circuit, node_diode_c, corner_fb1);
    int corner_fb2 = circuit_find_or_create_node(circuit, opamp_inv_x, feedback_y, 5.0f);
    circuit_add_wire(circuit, corner_fb1, corner_fb2);
    circuit_add_wire(circuit, corner_fb2, node_opamp_inv);

    // Diode cathode to capacitor top
    float cap_top_x, cap_top_y, cap_bot_x, cap_bot_y;
    component_get_terminal_pos(cap, 0, &cap_top_x, &cap_top_y);
    component_get_terminal_pos(cap, 1, &cap_bot_x, &cap_bot_y);

    int node_cap_top = circuit_find_or_create_node(circuit, cap_top_x, cap_top_y, 5.0f);
    cap->node_ids[0] = node_cap_top;
    circuit_add_wire(circuit, node_diode_c, node_cap_top);

    // Capacitor to ground
    connect_terminals(circuit, cap, 1, gnd2, 0);
    connect_terminals(circuit, cap, 0, rbleed, 0);
    connect_terminals(circuit, rbleed, 1, gnd3, 0);

    return 8;  // vsrc, gnd1, opamp, diode, cap, gnd2, rbleed, gnd3
}

// =============================================================================
// SIGNAL PROCESSING CIRCUITS
// =============================================================================

// Positive Clamper: Vin --[C]--+--[D]-- GND
//                              |
//                             [R] (load)
//                              |
//                             GND
static int place_clamper(Circuit *circuit, float x, float y) {
    // Clamper (DC Restorer) - shifts AC waveform so negative peaks clamp at -0.7V
    // Grid-based layout with explicit node placement for clean orthogonal wires
    //
    // Layout (all on grid, no diagonal wires):
    //
    //     x        x+80      x+140     x+200
    //     |          |          |         |
    //  y: [AC+]-----[C]--------[bus]-----[R]
    //      |                     |         |
    // y+40:[GND]                [D]        |
    //                            |         |
    // y+80:                    [GND]     [GND]
    //
    // The bus node connects: cap output, diode cathode, resistor top

    // Create explicit grid nodes for clean wiring
    float grid_y = y;           // Signal line
    float grid_y2 = y + 40;     // Middle row
    float grid_y3 = y + 80;     // Ground row

    // === COMPONENTS ===

    // AC voltage source (vertical, rotation 0: + at top, - at bottom)
    Component *vsrc = add_comp(circuit, COMP_AC_VOLTAGE, x, grid_y + 20, 0);
    if (!vsrc) return 0;
    vsrc->props.ac_voltage.amplitude = 5.0;
    vsrc->props.ac_voltage.frequency = 1000.0;
    // Amplitude sweeps 1 V -> 5 V -> 1 V every second (bidirectional, repeating)
    vsrc->props.ac_voltage.amplitude_sweep.enabled = true;
    vsrc->props.ac_voltage.amplitude_sweep.mode = SWEEP_LINEAR;
    vsrc->props.ac_voltage.amplitude_sweep.start_value = 1.0;
    vsrc->props.ac_voltage.amplitude_sweep.end_value = 5.0;
    vsrc->props.ac_voltage.amplitude_sweep.sweep_time = 0.5;
    vsrc->props.ac_voltage.amplitude_sweep.repeat = true;
    vsrc->props.ac_voltage.amplitude_sweep.bidirectional = true;

    // Ground for AC source
    Component *gnd1 = add_comp(circuit, COMP_GROUND, x, grid_y2 + 60, 0);   // 40 px lower: clear of the source body

    // Coupling capacitor (horizontal, rotation 0)
    Component *cap = add_comp(circuit, COMP_CAPACITOR, x + 60, grid_y, 0);
    cap->props.capacitor.capacitance = 1e-6;  // 1uF - small enough for fast charging (τ=C/Gd ~33µs)

    // Clamping diode (vertical): it holds the bottom of the wave, so the whole wave moves up
    // Rotation 270: cathode at top (connects to signal bus), anode at bottom (to ground)
    // When signal goes negative, diode conducts and clamps output to ~-0.3V
    Component *diode = add_comp(circuit, COMP_DIODE, x + 140, grid_y2, 270);
    // Increase saturation current for sharper clamping behavior
    // Default Is=1e-12 is too small - results in soft exponential clamping
    diode->props.diode.is = 1e-9;  // 1nA - makes diode conduct more strongly

    // Load resistor (vertical, rotation 90: term0 at top)
    // Higher value reduces loading on capacitor for better clamping
    Component *rload = add_comp(circuit, COMP_RESISTOR, x + 200, grid_y2, 90);
    rload->props.resistor.resistance = 100000.0;  // 100k for reduced loading

    // Grounds for diode and resistor
    Component *gnd2 = add_comp(circuit, COMP_GROUND, x + 140, grid_y3 + 20, 0);
    Component *gnd3 = add_comp(circuit, COMP_GROUND, x + 200, grid_y3 + 20, 0);

    // === WIRING (all straight horizontal or vertical lines) ===

    // Get terminal positions and create nodes
    float tx, ty;

    // Node at vsrc+ (should be at grid_y)
    component_get_terminal_pos(vsrc, 0, &tx, &ty);
    int n_vsrc_plus = circuit_find_or_create_node(circuit, tx, ty, 5.0f);
    vsrc->node_ids[0] = n_vsrc_plus;

    // Node at vsrc-
    component_get_terminal_pos(vsrc, 1, &tx, &ty);
    int n_vsrc_minus = circuit_find_or_create_node(circuit, tx, ty, 5.0f);
    vsrc->node_ids[1] = n_vsrc_minus;

    // Node at gnd1
    component_get_terminal_pos(gnd1, 0, &tx, &ty);
    int n_gnd1 = circuit_find_or_create_node(circuit, tx, ty, 5.0f);
    gnd1->node_ids[0] = n_gnd1;

    // Node at cap left
    component_get_terminal_pos(cap, 0, &tx, &ty);
    int n_cap_left = circuit_find_or_create_node(circuit, tx, ty, 5.0f);
    cap->node_ids[0] = n_cap_left;

    // Node at cap right
    component_get_terminal_pos(cap, 1, &tx, &ty);
    int n_cap_right = circuit_find_or_create_node(circuit, tx, ty, 5.0f);
    cap->node_ids[1] = n_cap_right;

    // Node at diode anode (bottom for rotation 270 - negative clamper)
    component_get_terminal_pos(diode, 0, &tx, &ty);
    int n_diode_anode = circuit_find_or_create_node(circuit, tx, ty, 5.0f);
    diode->node_ids[0] = n_diode_anode;

    // Node at diode cathode (top for rotation 270 - negative clamper)
    component_get_terminal_pos(diode, 1, &tx, &ty);
    int n_diode_cathode = circuit_find_or_create_node(circuit, tx, ty, 5.0f);
    diode->node_ids[1] = n_diode_cathode;

    // Node at resistor top
    component_get_terminal_pos(rload, 0, &tx, &ty);
    int n_rload_top = circuit_find_or_create_node(circuit, tx, ty, 5.0f);
    rload->node_ids[0] = n_rload_top;

    // Node at resistor bottom
    component_get_terminal_pos(rload, 1, &tx, &ty);
    int n_rload_bottom = circuit_find_or_create_node(circuit, tx, ty, 5.0f);
    rload->node_ids[1] = n_rload_bottom;

    // Nodes at grounds
    component_get_terminal_pos(gnd2, 0, &tx, &ty);
    int n_gnd2 = circuit_find_or_create_node(circuit, tx, ty, 5.0f);
    gnd2->node_ids[0] = n_gnd2;

    component_get_terminal_pos(gnd3, 0, &tx, &ty);
    int n_gnd3 = circuit_find_or_create_node(circuit, tx, ty, 5.0f);
    gnd3->node_ids[0] = n_gnd3;

    // Create bus node on signal line (horizontal bus connecting cap, diode, resistor)
    // Position it at the cap_right x, signal line y
    component_get_terminal_pos(cap, 1, &tx, &ty);  // Get cap right position
    int n_bus = circuit_find_or_create_node(circuit, x + 140, grid_y, 5.0f);  // Bus at diode column, signal row

    // === WIRES ===

    // vsrc- to gnd1 (vertical)
    wire_ortho(circuit, n_vsrc_minus, n_gnd1);

    // vsrc+ to cap_left (horizontal - they should be at same y)
    wire_ortho(circuit, n_vsrc_plus, n_cap_left);

    // cap_right to bus (horizontal)
    wire_ortho(circuit, n_cap_right, n_bus);

    // bus to diode_cathode (for negative clamper - diode conducts when signal goes negative)
    wire_ortho(circuit, n_bus, n_diode_cathode);

    // Create another bus node at resistor column for horizontal extension
    int n_bus2 = circuit_find_or_create_node(circuit, x + 200, grid_y, 5.0f);
    wire_ortho(circuit, n_bus, n_bus2);  // bus to bus2 (horizontal)
    wire_ortho(circuit, n_bus2, n_rload_top);  // bus2 to resistor (vertical)

    // diode_anode to gnd2 (vertical - for negative clamper, anode goes to ground)
    wire_ortho(circuit, n_diode_anode, n_gnd2);

    // rload_bottom to gnd3 (vertical)
    wire_ortho(circuit, n_rload_bottom, n_gnd3);

    return 7;
}

// RC Phase Shift Oscillator:
// Classic analog oscillator using inverting opamp + 3-stage RC feedback network
// Theory: Each RC stage provides 60° phase shift × 3 = 180°
//         Inverting opamp provides 180° → Total = 360° = positive feedback
// Frequency formula: f = 1/(2πRC√(2N)) where N = number of RC stages
// For N=3: f = 1/(2πRC√6) ≈ 6.5 Hz with R=10kΩ, C=1µF
// CRITICAL: Minimum gain requirement Av ≥ 29 for 3 stages
static int place_phase_shift_osc(Circuit *circuit, float x, float y) {
    // RC phase-shift oscillator on a split +/-5 V supply (op-amp rails).
    //
    //            Rf 40k
    //      +----/\/\/\----+
    //      |              |
    //  INV o---|\         |   C   C   C
    //          | >--------+---||--+--||--+--||--+---(back to INV)
    //  GND o---|/             R|   R|   R|      |
    //                          gnd gnd gnd     Ck--PLS (start-up kick)
    //
    // f = 1/(2*pi*sqrt(6)*R*C) = 6.5 kHz for R=1k, C=10n; gain Rf/R = 40 (>= 29 needed).
    // The + input is grounded so the DC operating point is 0 V and the loop is in its
    // linear region; the +/-5 V rails then limit the amplitude. (A single-supply version
    // would need the ladder's shunt resistors returned to the mid-supply bias node,
    // otherwise the DC feedback through Rf/R3 latches the output at a rail.)
    if (!circuit) return 0;

    // --- op-amp and feedback ---
    Component *u = add_comp(circuit, COMP_OPAMP_REAL, x, y - 20, 0);          // -(-40,-40) +(-40,0) OUT(40,-20)
    if (!u) return 0;
    u->props.opamp.gain = 1e6;
    u->props.opamp.gbw = 10e6;
    u->props.opamp.vmax = 5.0;
    u->props.opamp.vmin = -5.0;
    Component *rf = add_comp(circuit, COMP_RESISTOR, x, y - 120, 0);           // (-40,-120)-(40,-120)
    /* Gain 33 against the 29 a phase-shift loop needs to start. Nothing controls the amplitude
       after that - no lamp, no JFET, no diode limiter - so the oscillation grows until the rails
       stop it, and the steady state is a lightly clipped sine. That is what this circuit does as
       drawn; a limiter across Rf is what would make it a clean one. */
    rf->props.resistor.resistance = 33000.0;

    // --- non-inverting input to ground ---
    Component *gnd_p = add_comp(circuit, COMP_GROUND, x - 80, y + 40, 0);      // terminal (-80,20)

    // --- RC ladder, left to right along y-20, shunt resistors down to ground ---
    Component *c1 = add_comp(circuit, COMP_CAPACITOR, x + 120, y - 20, 0);    // (80,-20)-(160,-20)
    Component *r1 = add_comp(circuit, COMP_RESISTOR,  x + 160, y + 20, 90);   // (160,-20)-(160,60)
    Component *g1 = add_comp(circuit, COMP_GROUND,    x + 160, y + 80, 0);
    Component *c2 = add_comp(circuit, COMP_CAPACITOR, x + 200, y - 20, 0);    // (160,-20)-(240,-20)
    Component *r2 = add_comp(circuit, COMP_RESISTOR,  x + 240, y + 20, 90);
    Component *g2 = add_comp(circuit, COMP_GROUND,    x + 240, y + 80, 0);
    Component *c3 = add_comp(circuit, COMP_CAPACITOR, x + 280, y - 20, 0);    // (240,-20)-(320,-20)
    Component *r3 = add_comp(circuit, COMP_RESISTOR,  x + 320, y + 20, 90);
    Component *g3 = add_comp(circuit, COMP_GROUND,    x + 320, y + 80, 0);
    Component *caps[3] = {c1, c2, c3};
    Component *res[3] = {r1, r2, r3};
    for (int i = 0; i < 3; i++) {
        caps[i]->props.capacitor.capacitance = 1e-8;   // 10 nF
        res[i]->props.resistor.resistance = 1000.0;    // 1 k
    }

    // --- start-up kick: one short pulse through a coupling cap into the ladder end ---
    Component *ck = add_comp(circuit, COMP_CAPACITOR, x + 360, y - 20, 0);    // (320,-20)-(400,-20)
    ck->props.capacitor.capacitance = 1e-7;
    Component *pls = add_comp(circuit, COMP_PULSE_SOURCE, x + 400, y + 20, 0); // +(400,-20) -(400,60)
    pls->props.pulse_source.v_low = 0.0;
    pls->props.pulse_source.v_high = 1.0;
    pls->props.pulse_source.period = 100.0;
    pls->props.pulse_source.pulse_width = 0.0001;
    Component *gnd_k = add_comp(circuit, COMP_GROUND, x + 400, y + 80, 0);

    // --- terminal-aligned connections (all straight) ---
    connect_terminals(circuit, u, 1, gnd_p, 0);         // + input left to x-80, then down to ground
    connect_terminals(circuit, rf, 0, u, 0);            // Rf left down to - input
    connect_terminals(circuit, rf, 1, u, 2);            // Rf right down to output
    connect_terminals(circuit, u, 2, c1, 0);            // output -> ladder
    for (int i = 0; i < 3; i++) {
        connect_terminals(circuit, caps[i], 1, res[i], 0);   // ladder node = cap right = R top
        connect_terminals(circuit, res[i], 1, (Component *[]){g1, g2, g3}[i], 0);
        if (i < 2) connect_terminals(circuit, res[i], 0, caps[i + 1], 0);
    }
    connect_terminals(circuit, r3, 0, ck, 0);           // ladder end -> kick cap
    connect_terminals(circuit, ck, 1, pls, 0);
    connect_terminals(circuit, pls, 1, gnd_k, 0);

    // --- ladder end back to the inverting input: up, across the top, down ---
    float n3_x, n3_y, inv_x, inv_y;
    component_get_terminal_pos(r3, 0, &n3_x, &n3_y);
    component_get_terminal_pos(u, 0, &inv_x, &inv_y);
    int n3 = circuit_find_or_create_node(circuit, n3_x, n3_y, 5.0f);
    int inv = circuit_find_or_create_node(circuit, inv_x, inv_y, 5.0f);
    int k1 = circuit_find_or_create_node(circuit, n3_x, y - 160, 5.0f);
    int k2 = circuit_find_or_create_node(circuit, x - 80, y - 160, 5.0f);
    int k3 = circuit_find_or_create_node(circuit, x - 80, inv_y, 5.0f);
    circuit_add_wire(circuit, n3, k1);
    circuit_add_wire(circuit, k1, k2);
    circuit_add_wire(circuit, k2, k3);
    circuit_add_wire(circuit, k3, inv);

    return 16;
}

static int place_io_push_pull(Circuit *circuit, float x, float y);
static int place_io_open_drain(Circuit *circuit, float x, float y);
static int place_io_open_collector(Circuit *circuit, float x, float y);
static int place_io_i2c_bus(Circuit *circuit, float x, float y);
static int place_io_i2c_level(Circuit *circuit, float x, float y);
static int place_io_input_debounce(Circuit *circuit, float x, float y);
static int place_io_low_side(Circuit *circuit, float x, float y);
static int place_io_high_side(Circuit *circuit, float x, float y);
static int place_io_spi(Circuit *circuit, float x, float y);
static int place_io_uart(Circuit *circuit, float x, float y);
static int place_io_rs485(Circuit *circuit, float x, float y);
static int place_io_spmi(Circuit *circuit, float x, float y);
static int place_tx_69kv(Circuit *circuit, float x, float y);
static int place_tx_ladder(Circuit *circuit, float x, float y);
static int place_tx_wind(Circuit *circuit, float x, float y);
static int place_tx_plant(Circuit *circuit, float x, float y);
static int place_res_service(Circuit *circuit, float x, float y);
static int place_res_branch(Circuit *circuit, float x, float y);
static int place_res_acstart(Circuit *circuit, float x, float y);
static int place_res_solar(Circuit *circuit, float x, float y);
static int place_com_480y(Circuit *circuit, float x, float y);
static int place_com_208y(Circuit *circuit, float x, float y);
static int place_com_pfc(Circuit *circuit, float x, float y);
static int place_com_ats(Circuit *circuit, float x, float y);
static int place_gs_n1(Circuit *circuit, float x, float y);
static int place_gs_ibr(Circuit *circuit, float x, float y);
static int place_gs_bold(Circuit *circuit, float x, float y);
static int place_gs_derate(Circuit *circuit, float x, float y);
static int place_gs_facrate(Circuit *circuit, float x, float y);
static int place_gs_kron(Circuit *circuit, float x, float y);
static int place_gs_rx(Circuit *circuit, float x, float y);
static int place_gs_governor(Circuit *circuit, float x, float y);
static int place_gs_pids(Circuit *circuit, float x, float y);
static int place_mos_idvgs(Circuit *circuit, float x, float y);
static int place_mos_idvds(Circuit *circuit, float x, float y);
static int place_mos_tuned(Circuit *circuit, float x, float y);
static int place_mos_cg(Circuit *circuit, float x, float y);
static int place_mos_cascode(Circuit *circuit, float x, float y);
static int place_mos_diff(Circuit *circuit, float x, float y);
static int place_mos_mirror(Circuit *circuit, float x, float y);
static int place_cmos_inv(Circuit *circuit, float x, float y);
static int place_cmos_nand(Circuit *circuit, float x, float y);
static int place_cmos_tgate(Circuit *circuit, float x, float y);
static int place_xy_lissajous(Circuit *circuit, float x, float y);
static int place_xy_plotter(Circuit *circuit, float x, float y);
static int place_hw_buck(Circuit *circuit, float x, float y);
static int place_hw_boost(Circuit *circuit, float x, float y);
static int place_hw_buckboost(Circuit *circuit, float x, float y);
static int place_hw_cuk(Circuit *circuit, float x, float y);
static int place_hw_interleaved(Circuit *circuit, float x, float y);
static int place_hw_pdn(Circuit *circuit, float x, float y);
static int place_hw_caps(Circuit *circuit, float x, float y);
static int place_hw_match(Circuit *circuit, float x, float y);
static int place_hw_reflect(Circuit *circuit, float x, float y);
static int place_hw_loop(Circuit *circuit, float x, float y);
static int place_hw_ccm_dcm(Circuit *circuit, float x, float y);
/* defined with the probe helpers, far below the builders that want it */
static void probe_named(Circuit *circuit, Component *c, int term, const char *name);
static int place_id_source(Circuit *circuit, float x, float y);
static int place_id_diode(Circuit *circuit, float x, float y);
static int place_id_cap(Circuit *circuit, float x, float y);
static int place_id_ind(Circuit *circuit, float x, float y);
static int place_id_opamp(Circuit *circuit, float x, float y);
static int place_id_bjt(Circuit *circuit, float x, float y);
static int place_id_mosfet(Circuit *circuit, float x, float y);
static int place_id_opamp_err(Circuit *circuit, float x, float y);
static int place_parts_mosfet(Circuit *circuit, float x, float y);
static int place_cap_dcbias(Circuit *circuit, float x, float y);
static int place_ne555_astable(Circuit *circuit, float x, float y);
static int place_tesla_coil(Circuit *circuit, float x, float y);
static int place_tesla_coil_big(Circuit *circuit, float x, float y);
/* Every builder is declared before the dispatch switch below uses it. Without these the
   compiler declares them implicitly (MSVC C4013) and cannot check a single argument. */
static int place_iv_probe_comp(Circuit *circuit, float x, float y);
static int place_iv_probe_loading(Circuit *circuit, float x, float y);
static int place_iv_ground_lead(Circuit *circuit, float x, float y);
static int place_iv_scope_input_z(Circuit *circuit, float x, float y);
static int place_iv_ac_coupling(Circuit *circuit, float x, float y);
static int place_iv_shunt_sense(Circuit *circuit, float x, float y);
static int place_iv_kelvin(Circuit *circuit, float x, float y);
static int place_iv_buck_nodes(Circuit *circuit, float x, float y);
static int place_iv_ldo_vs_buck(Circuit *circuit, float x, float y);
static int place_iv_bootstrap(Circuit *circuit, float x, float y);
static int place_iv_termination(Circuit *circuit, float x, float y);
static int place_iv_pullup_sizing(Circuit *circuit, float x, float y);
static int place_iv_ground_bounce(Circuit *circuit, float x, float y);
static int place_iv_crosstalk(Circuit *circuit, float x, float y);
static int place_iv_esd_clamp(Circuit *circuit, float x, float y);
static int place_iv_cap_energy(Circuit *circuit, float x, float y);
static int place_iv_miller(Circuit *circuit, float x, float y);
static int place_iv_switch_choice(Circuit *circuit, float x, float y);
static int place_iv_inrush(Circuit *circuit, float x, float y);
static int place_bmi_eload_cc(Circuit *circuit, float x, float y);
static int place_bmi_eload_cr(Circuit *circuit, float x, float y);
static int place_bmi_eload_cv(Circuit *circuit, float x, float y);
static int place_bmi_thermal_cutout(Circuit *circuit, float x, float y);
static int place_bmi_supercap(Circuit *circuit, float x, float y);

/* The next resistor off the shelf at or above what this one is being asked to dissipate.
 *
 * Every part in this program carries a power rating and burns when it is exceeded, and a
 * resistor gets 0.25 W unless the template says otherwise - which is right, because a quarter
 * watt is what an unmarked resistor is. It is wrong for a load bank: the battery templates put
 * 529 W through a 0.3 ohm load to show a 100C pack holding its voltage under it, and the load
 * came out on fire at 211,679 % of rating. Nothing about the electricity was wrong; the part
 * was mislabelled - and a demonstration circuit that is burning on the frame it appears teaches
 * the reader that burning is normal.
 *
 * Derived from the dissipation rather than typed in, so it stays right when a preset or a load
 * changes underneath it. 50 % headroom, which is how anyone specifies a resistor. */
static double std_power_rating(double watts) {
    static const double shelf[] = { 0.125, 0.25, 0.5, 1, 2, 3, 5, 10, 25, 50, 100, 200, 300, 500, 1000 };
    if (!(watts > 0)) return 0.25;
    for (unsigned i = 0; i < sizeof shelf / sizeof shelf[0]; i++)
        if (shelf[i] >= watts * 1.5) return shelf[i];
    return watts * 2.0;
}
static int place_bmi_charger_cc(Circuit *circuit, float x, float y);
static int place_bmi_charger_cv(Circuit *circuit, float x, float y);
static int place_bmi_instrument(Circuit *circuit, float x, float y);
static int place_bmi_cc_output(Circuit *circuit, float x, float y);
static int place_bmi_ocp(Circuit *circuit, float x, float y);
static int place_bmi_rail(Circuit *circuit, float x, float y);
static int place_mcu_blink(Circuit *circuit, float x, float y);
static int place_batt_packs(Circuit *circuit, float x, float y);
static int place_batt_crate(Circuit *circuit, float x, float y);
static int place_batt_charging(Circuit *circuit, float x, float y);
static int place_batt_lead_stages(Circuit *circuit, float x, float y);
static int place_batt_chemistries(Circuit *circuit, float x, float y);
static int place_ee_strain_bridge(Circuit *circuit, float x, float y);
static int place_ee_emitter_follower(Circuit *circuit, float x, float y);
static int place_ee_mos_cascode(Circuit *circuit, float x, float y);
static int place_ee_tc_cjc(Circuit *circuit, float x, float y);
static int place_ee_dac_r2r(Circuit *circuit, float x, float y);
static int place_ee_dac_string(Circuit *circuit, float x, float y);
static int place_tline_real(Circuit *circuit, float x, float y);
static int place_sevenseg_test(Circuit *circuit, float x, float y);
static int place_wireless_link(Circuit *circuit, float x, float y);
static int place_bcd_counter(Circuit *circuit, float x, float y);
static int place_pierce(Circuit *circuit, float x, float y);
static int place_digital_clock(Circuit *circuit, float x, float y);
static int place_hex_counter(Circuit *circuit, float x, float y);
static int place_3ph_345_line(Circuit *circuit, float x, float y);
static int place_3ph_rectifier(Circuit *circuit, float x, float y);
static int place_3ph_unbalanced(Circuit *circuit, float x, float y);
static int place_3ph_y_balanced(Circuit *circuit, float x, float y);
static int place_7805_reg(Circuit *circuit, float x, float y);
static int place_ac_dc_american(Circuit *circuit, float x, float y);
static int place_ac_dc_supply(Circuit *circuit, float x, float y);
static int place_bandpass_active(Circuit *circuit, float x, float y);
static int place_centertap_rectifier(Circuit *circuit, float x, float y);
static int place_clamper(Circuit *circuit, float x, float y);
static int place_clapp(Circuit *circuit, float x, float y);
static int place_cmos_inverter(Circuit *circuit, float x, float y);
static int place_colpitts(Circuit *circuit, float x, float y);
static int place_common_base(Circuit *circuit, float x, float y);
static int place_common_drain(Circuit *circuit, float x, float y);
static int place_common_emitter(Circuit *circuit, float x, float y);
static int place_common_source(Circuit *circuit, float x, float y);
static int place_comparator(Circuit *circuit, float x, float y);
static int place_current_mirror(Circuit *circuit, float x, float y);
static int place_current_source(Circuit *circuit, float x, float y);
static int place_darlington(Circuit *circuit, float x, float y);
static int place_dc_line_drop(Circuit *circuit, float x, float y);
static int place_difference_amp(Circuit *circuit, float x, float y);
static int place_differential_pair(Circuit *circuit, float x, float y);
static int place_differentiator(Circuit *circuit, float x, float y);
static int place_ferranti_line(Circuit *circuit, float x, float y);
static int place_fullwave_bridge(Circuit *circuit, float x, float y);
static int place_function_gen(Circuit *circuit, float x, float y);
static int place_gen_gsu(Circuit *circuit, float x, float y);
static int place_grid_chain(Circuit *circuit, float x, float y);
static int place_halfwave_filtered(Circuit *circuit, float x, float y);
static int place_halfwave_rectifier(Circuit *circuit, float x, float y);
static int place_hartley(Circuit *circuit, float x, float y);
static int place_hv_138_line_var(Circuit *circuit, float x, float y);
static int place_hv_345_line(Circuit *circuit, float x, float y);
static int place_hv_765_line(Circuit *circuit, float x, float y);
static int place_hysteresis_comp(Circuit *circuit, float x, float y);
static int place_instr_amp(Circuit *circuit, float x, float y);
static int place_integrator(Circuit *circuit, float x, float y);
static int place_inverting_amp(Circuit *circuit, float x, float y);
static int place_lc_lowpass(Circuit *circuit, float x, float y);
static int place_led_with_resistor(Circuit *circuit, float x, float y);
static int place_line_model_ladder(Circuit *circuit, float x, float y);
static int place_lm317_reg(Circuit *circuit, float x, float y);
static int place_multistage_amp(Circuit *circuit, float x, float y);
static int place_mv_feeder(Circuit *circuit, float x, float y);
static int place_noninverting_amp(Circuit *circuit, float x, float y);
static int place_notch_filter(Circuit *circuit, float x, float y);
static int place_opamp_sat(Circuit *circuit, float x, float y);
static int place_parallel_rlc(Circuit *circuit, float x, float y);
static int place_pc_breaker_fail(Circuit *circuit, float x, float y);
static int place_pc_differential(Circuit *circuit, float x, float y);
static int place_pc_distance(Circuit *circuit, float x, float y);
static int place_pc_overcurrent(Circuit *circuit, float x, float y);
static int place_peak_detector(Circuit *circuit, float x, float y);
static int place_phase_shift_osc(Circuit *circuit, float x, float y);
static int place_pole_xfmr(Circuit *circuit, float x, float y);
static int place_power_plant(Circuit *circuit, float x, float y);
static int place_precision_rect(Circuit *circuit, float x, float y);
static int place_push_pull(Circuit *circuit, float x, float y);
static int place_rc_bandpass(Circuit *circuit, float x, float y);
static int place_rc_highpass(Circuit *circuit, float x, float y);
static int place_rc_lowpass(Circuit *circuit, float x, float y);
static int place_rc_step(Circuit *circuit, float x, float y);
static int place_relaxation_osc(Circuit *circuit, float x, float y);
static int place_ring_osc(Circuit *circuit, float x, float y);
static int place_rl_highpass(Circuit *circuit, float x, float y);
static int place_rl_lowpass(Circuit *circuit, float x, float y);
static int place_rl_step(Circuit *circuit, float x, float y);
static int place_rlc_damping(Circuit *circuit, float x, float y);
static int place_rlc_ring(Circuit *circuit, float x, float y);
static int place_sallen_key_lp(Circuit *circuit, float x, float y);
static int place_schmitt_bistable(Circuit *circuit, float x, float y);
static int place_series_comp(Circuit *circuit, float x, float y);
static int place_series_rlc(Circuit *circuit, float x, float y);
static int place_sil_loading(Circuit *circuit, float x, float y);
static int place_single_tuned_amp(Circuit *circuit, float x, float y);
static int place_sr_latch(Circuit *circuit, float x, float y);
static int place_substation(Circuit *circuit, float x, float y);
static int place_summing_amp(Circuit *circuit, float x, float y);
static int place_superposition(Circuit *circuit, float x, float y);
static int place_tesla_coil_detuned(Circuit *circuit, float x, float y);
static int place_thevenin(Circuit *circuit, float x, float y);
static int place_tl431_ref(Circuit *circuit, float x, float y);
static int place_transimpedance(Circuit *circuit, float x, float y);
static int place_tri_square_gen(Circuit *circuit, float x, float y);
static int place_voltage_divider(Circuit *circuit, float x, float y);
static int place_voltage_doubler(Circuit *circuit, float x, float y);
static int place_voltage_follower(Circuit *circuit, float x, float y);
static int place_wheatstone_bridge(Circuit *circuit, float x, float y);
static int place_wien_oscillator(Circuit *circuit, float x, float y);
static int place_window_comp(Circuit *circuit, float x, float y);
static int place_zener_clipper(Circuit *circuit, float x, float y);
static int place_zener_ref(Circuit *circuit, float x, float y);

static int place_template_body(Circuit *circuit, CircuitTemplateType type, float x, float y) {
    if (!circuit) return 0;

    switch (type) {
        case CIRCUIT_RC_LOWPASS:
            return place_rc_lowpass(circuit, x, y);
        case CIRCUIT_RC_HIGHPASS:
            return place_rc_highpass(circuit, x, y);
        case CIRCUIT_RL_LOWPASS:
            return place_rl_lowpass(circuit, x, y);
        case CIRCUIT_RL_HIGHPASS:
            return place_rl_highpass(circuit, x, y);
        case CIRCUIT_VOLTAGE_DIVIDER:
            return place_voltage_divider(circuit, x, y);
        case CIRCUIT_INVERTING_AMP:
            return place_inverting_amp(circuit, x, y);
        case CIRCUIT_NONINVERTING_AMP:
            return place_noninverting_amp(circuit, x, y);
        case CIRCUIT_VOLTAGE_FOLLOWER:
            return place_voltage_follower(circuit, x, y);
        case CIRCUIT_HALFWAVE_RECT:
            return place_halfwave_rectifier(circuit, x, y);
        case CIRCUIT_LED_WITH_RESISTOR:
            return place_led_with_resistor(circuit, x, y);
        case CIRCUIT_COMMON_EMITTER:
            return place_common_emitter(circuit, x, y);
        case CIRCUIT_COMMON_SOURCE:
            return place_common_source(circuit, x, y);
        case CIRCUIT_COMMON_DRAIN:
            return place_common_drain(circuit, x, y);
        case CIRCUIT_MULTISTAGE_AMP:
            return place_multistage_amp(circuit, x, y);
        case CIRCUIT_DIFFERENTIAL_PAIR:
            return place_differential_pair(circuit, x, y);
        case CIRCUIT_CURRENT_MIRROR:
            return place_current_mirror(circuit, x, y);
        case CIRCUIT_PUSH_PULL:
            return place_push_pull(circuit, x, y);
        case CIRCUIT_CMOS_INVERTER:
            return place_cmos_inverter(circuit, x, y);
        case CIRCUIT_INTEGRATOR:
            return place_integrator(circuit, x, y);
        case CIRCUIT_DIFFERENTIATOR:
            return place_differentiator(circuit, x, y);
        case CIRCUIT_SUMMING_AMP:
            return place_summing_amp(circuit, x, y);
        case CIRCUIT_COMPARATOR:
            return place_comparator(circuit, x, y);
        case CIRCUIT_FULLWAVE_BRIDGE:
            return place_fullwave_bridge(circuit, x, y);
        case CIRCUIT_CENTERTAP_RECT:
            return place_centertap_rectifier(circuit, x, y);
        case CIRCUIT_AC_DC_SUPPLY:
            return place_ac_dc_supply(circuit, x, y);
        case CIRCUIT_AC_DC_AMERICAN:
            return place_ac_dc_american(circuit, x, y);
        // TI Analog Circuits - Amplifiers
        case CIRCUIT_DIFFERENCE_AMP:
            return place_difference_amp(circuit, x, y);
        case CIRCUIT_TRANSIMPEDANCE:
            return place_transimpedance(circuit, x, y);
        case CIRCUIT_INSTR_AMP:
            return place_instr_amp(circuit, x, y);
        // TI Analog Circuits - Filters
        case CIRCUIT_SALLEN_KEY_LP:
            return place_sallen_key_lp(circuit, x, y);
        case CIRCUIT_BANDPASS_ACTIVE:
            return place_bandpass_active(circuit, x, y);
        case CIRCUIT_NOTCH_FILTER:
            return place_notch_filter(circuit, x, y);
        // TI Analog Circuits - Signal Sources
        case CIRCUIT_WIEN_OSCILLATOR:
            return place_wien_oscillator(circuit, x, y);
        case CIRCUIT_CURRENT_SOURCE:
            return place_current_source(circuit, x, y);
        // TI Analog Circuits - Comparators/Detection
        case CIRCUIT_WINDOW_COMP:
            return place_window_comp(circuit, x, y);
        case CIRCUIT_HYSTERESIS_COMP:
            return place_hysteresis_comp(circuit, x, y);
        // TI Analog Circuits - Power/Voltage
        case CIRCUIT_ZENER_REF:
            return place_zener_ref(circuit, x, y);
        case CIRCUIT_PRECISION_RECT:
            return place_precision_rect(circuit, x, y);
        // Voltage Regulator Circuits
        case CIRCUIT_7805_REG:
            return place_7805_reg(circuit, x, y);
        case CIRCUIT_LM317_REG:
            return place_lm317_reg(circuit, x, y);
        case CIRCUIT_TL431_REF:
            return place_tl431_ref(circuit, x, y);
        // RLC Resonant Circuits
        case CIRCUIT_SERIES_RLC:
            return place_series_rlc(circuit, x, y);
        case CIRCUIT_PARALLEL_RLC:
            return place_parallel_rlc(circuit, x, y);
        // Measurement & Detection Circuits
        case CIRCUIT_WHEATSTONE:
            return place_wheatstone_bridge(circuit, x, y);
        case CIRCUIT_PEAK_DETECTOR:
            return place_peak_detector(circuit, x, y);
        // Signal Processing Circuits
        case CIRCUIT_CLAMPER:
            return place_clamper(circuit, x, y);
        case CIRCUIT_PHASE_SHIFT_OSC:
            return place_phase_shift_osc(circuit, x, y);
        case CIRCUIT_RC_BANDPASS:      return place_rc_bandpass(circuit, x, y);
        case CIRCUIT_LC_LOWPASS:       return place_lc_lowpass(circuit, x, y);
        case CIRCUIT_ZENER_CLIPPER:    return place_zener_clipper(circuit, x, y);
        case CIRCUIT_VOLTAGE_DOUBLER:  return place_voltage_doubler(circuit, x, y);
        case CIRCUIT_RELAXATION_OSC:   return place_relaxation_osc(circuit, x, y);
        case CIRCUIT_HALFWAVE_FILTERED:return place_halfwave_filtered(circuit, x, y);
        case CIRCUIT_HV_345_LINE:      return place_hv_345_line(circuit, x, y);
        case CIRCUIT_HV_138_LINE_VAR:  return place_hv_138_line_var(circuit, x, y);
        case CIRCUIT_MV_FEEDER:        return place_mv_feeder(circuit, x, y);
        case CIRCUIT_POLE_XFMR:        return place_pole_xfmr(circuit, x, y);
        case CIRCUIT_GEN_GSU:          return place_gen_gsu(circuit, x, y);
        case CIRCUIT_GRID_CHAIN:       return place_grid_chain(circuit, x, y);
        case CIRCUIT_FERRANTI_LINE:    return place_ferranti_line(circuit, x, y);
        case CIRCUIT_LINE_MODEL_LADDER: return place_line_model_ladder(circuit, x, y);
        case CIRCUIT_DC_LINE_DROP:     return place_dc_line_drop(circuit, x, y);
        case CIRCUIT_PC_OVERCURRENT:   return place_pc_overcurrent(circuit, x, y);
        case CIRCUIT_PC_DIFFERENTIAL:  return place_pc_differential(circuit, x, y);
        case CIRCUIT_PC_DISTANCE:      return place_pc_distance(circuit, x, y);
        case CIRCUIT_PC_BREAKER_FAIL:  return place_pc_breaker_fail(circuit, x, y);
        case CIRCUIT_SIL_LOADING:      return place_sil_loading(circuit, x, y);
        case CIRCUIT_SERIES_COMP:      return place_series_comp(circuit, x, y);
        case CIRCUIT_HV_765_LINE:      return place_hv_765_line(circuit, x, y);
        case CIRCUIT_3PH_Y_BALANCED:   return place_3ph_y_balanced(circuit, x, y);
        case CIRCUIT_3PH_UNBALANCED:   return place_3ph_unbalanced(circuit, x, y);
        case CIRCUIT_3PH_345_LINE:     return place_3ph_345_line(circuit, x, y);
        case CIRCUIT_3PH_RECTIFIER:    return place_3ph_rectifier(circuit, x, y);
        case CIRCUIT_SCHMITT_BISTABLE: return place_schmitt_bistable(circuit, x, y);
        case CIRCUIT_TRI_SQUARE_GEN:   return place_tri_square_gen(circuit, x, y);
        case CIRCUIT_FUNCTION_GEN:     return place_function_gen(circuit, x, y);
        case CIRCUIT_COLPITTS:         return place_colpitts(circuit, x, y);
        case CIRCUIT_RING_OSC:         return place_ring_osc(circuit, x, y);
        case CIRCUIT_HARTLEY:          return place_hartley(circuit, x, y);
        case CIRCUIT_CLAPP:            return place_clapp(circuit, x, y);
        case CIRCUIT_THEVENIN:         return place_thevenin(circuit, x, y);
        case CIRCUIT_SUPERPOSITION:    return place_superposition(circuit, x, y);
        case CIRCUIT_RC_STEP:          return place_rc_step(circuit, x, y);
        case CIRCUIT_RL_STEP:          return place_rl_step(circuit, x, y);
        case CIRCUIT_RLC_RING:         return place_rlc_ring(circuit, x, y);
        case CIRCUIT_RLC_DAMPING:      return place_rlc_damping(circuit, x, y);
        case CIRCUIT_OPAMP_SAT:        return place_opamp_sat(circuit, x, y);
        case CIRCUIT_SINGLE_TUNED_AMP: return place_single_tuned_amp(circuit, x, y);
        case CIRCUIT_COMMON_BASE:      return place_common_base(circuit, x, y);
        case CIRCUIT_DARLINGTON:       return place_darlington(circuit, x, y);
        case CIRCUIT_SR_LATCH:         return place_sr_latch(circuit, x, y);
        case CIRCUIT_POWER_PLANT:      return place_power_plant(circuit, x, y);
        case CIRCUIT_SUBSTATION:       return place_substation(circuit, x, y);
        case CIRCUIT_IO_PUSH_PULL:     return place_io_push_pull(circuit, x, y);
        case CIRCUIT_IO_OPEN_DRAIN:    return place_io_open_drain(circuit, x, y);
        case CIRCUIT_IO_OPEN_COLLECTOR: return place_io_open_collector(circuit, x, y);
        case CIRCUIT_IO_I2C_BUS:       return place_io_i2c_bus(circuit, x, y);
        case CIRCUIT_IO_I2C_LEVEL:     return place_io_i2c_level(circuit, x, y);
        case CIRCUIT_IO_INPUT_DEBOUNCE: return place_io_input_debounce(circuit, x, y);
        case CIRCUIT_IO_LOW_SIDE:      return place_io_low_side(circuit, x, y);
        case CIRCUIT_IO_HIGH_SIDE:     return place_io_high_side(circuit, x, y);
        case CIRCUIT_IO_SPI:           return place_io_spi(circuit, x, y);
        case CIRCUIT_IO_UART:          return place_io_uart(circuit, x, y);
        case CIRCUIT_IO_RS485:         return place_io_rs485(circuit, x, y);
        case CIRCUIT_IO_SPMI:          return place_io_spmi(circuit, x, y);
        case CIRCUIT_TX_69KV:          return place_tx_69kv(circuit, x, y);
        case CIRCUIT_TX_LADDER:        return place_tx_ladder(circuit, x, y);
        case CIRCUIT_TX_WIND:          return place_tx_wind(circuit, x, y);
        case CIRCUIT_TX_PLANT:         return place_tx_plant(circuit, x, y);
        case CIRCUIT_RES_SERVICE:      return place_res_service(circuit, x, y);
        case CIRCUIT_RES_BRANCH:       return place_res_branch(circuit, x, y);
        case CIRCUIT_RES_ACSTART:      return place_res_acstart(circuit, x, y);
        case CIRCUIT_RES_SOLAR:        return place_res_solar(circuit, x, y);
        case CIRCUIT_COM_480Y:         return place_com_480y(circuit, x, y);
        case CIRCUIT_COM_208Y:         return place_com_208y(circuit, x, y);
        case CIRCUIT_COM_PFC:          return place_com_pfc(circuit, x, y);
        case CIRCUIT_COM_ATS:          return place_com_ats(circuit, x, y);
        case CIRCUIT_GS_N1:            return place_gs_n1(circuit, x, y);
        case CIRCUIT_GS_IBR:           return place_gs_ibr(circuit, x, y);
        case CIRCUIT_GS_BOLD:          return place_gs_bold(circuit, x, y);
        case CIRCUIT_GS_DERATE:        return place_gs_derate(circuit, x, y);
        case CIRCUIT_GS_FACRATE:       return place_gs_facrate(circuit, x, y);
        case CIRCUIT_GS_KRON:          return place_gs_kron(circuit, x, y);
        case CIRCUIT_GS_RX:            return place_gs_rx(circuit, x, y);
        case CIRCUIT_GS_GOVERNOR:      return place_gs_governor(circuit, x, y);
        case CIRCUIT_GS_PIDS:          return place_gs_pids(circuit, x, y);
        case CIRCUIT_MOS_IDVGS:    return place_mos_idvgs(circuit, x, y);
        case CIRCUIT_MOS_IDVDS:    return place_mos_idvds(circuit, x, y);
        case CIRCUIT_MOS_TUNED:          return place_mos_tuned(circuit, x, y);
        case CIRCUIT_MOS_CG:             return place_mos_cg(circuit, x, y);
        case CIRCUIT_MOS_CASCODE:        return place_mos_cascode(circuit, x, y);
        case CIRCUIT_MOS_DIFF:           return place_mos_diff(circuit, x, y);
        case CIRCUIT_MOS_MIRROR:         return place_mos_mirror(circuit, x, y);
        case CIRCUIT_CMOS_INV:           return place_cmos_inv(circuit, x, y);
        case CIRCUIT_CMOS_NAND:          return place_cmos_nand(circuit, x, y);
        case CIRCUIT_CMOS_TGATE:         return place_cmos_tgate(circuit, x, y);
        case CIRCUIT_XY_LISSAJOUS:  return place_xy_lissajous(circuit, x, y);
        case CIRCUIT_XY_PLOTTER:    return place_xy_plotter(circuit, x, y);
        case CIRCUIT_HW_BUCK:            return place_hw_buck(circuit, x, y);
        case CIRCUIT_HW_BOOST:           return place_hw_boost(circuit, x, y);
        case CIRCUIT_HW_BUCKBOOST:       return place_hw_buckboost(circuit, x, y);
        case CIRCUIT_HW_CUK:             return place_hw_cuk(circuit, x, y);
        case CIRCUIT_HW_INTERLEAVED:     return place_hw_interleaved(circuit, x, y);
        case CIRCUIT_HW_PDN:             return place_hw_pdn(circuit, x, y);
        case CIRCUIT_HW_CAPS:            return place_hw_caps(circuit, x, y);
        case CIRCUIT_HW_MATCH:           return place_hw_match(circuit, x, y);
        case CIRCUIT_HW_REFLECT:         return place_hw_reflect(circuit, x, y);
        case CIRCUIT_HW_LOOP:            return place_hw_loop(circuit, x, y);
        case CIRCUIT_HW_CCM_DCM:         return place_hw_ccm_dcm(circuit, x, y);
        case CIRCUIT_ID_SOURCE:          return place_id_source(circuit, x, y);
        case CIRCUIT_ID_DIODE:           return place_id_diode(circuit, x, y);
        case CIRCUIT_ID_CAP:             return place_id_cap(circuit, x, y);
        case CIRCUIT_ID_IND:             return place_id_ind(circuit, x, y);
        case CIRCUIT_ID_OPAMP:           return place_id_opamp(circuit, x, y);
        case CIRCUIT_ID_BJT:             return place_id_bjt(circuit, x, y);
        case CIRCUIT_ID_MOSFET:          return place_id_mosfet(circuit, x, y);
        case CIRCUIT_ID_OPAMP_ERR:       return place_id_opamp_err(circuit, x, y);
        case CIRCUIT_PARTS_MOSFET:       return place_parts_mosfet(circuit, x, y);
        case CIRCUIT_CAP_DCBIAS:         return place_cap_dcbias(circuit, x, y);
        case CIRCUIT_NE555_ASTABLE:      return place_ne555_astable(circuit, x, y);
        case CIRCUIT_PIERCE:             return place_pierce(circuit, x, y);
        case CIRCUIT_IV_PROBE_COMP:      return place_iv_probe_comp(circuit, x, y);
        case CIRCUIT_IV_PROBE_LOADING:   return place_iv_probe_loading(circuit, x, y);
        case CIRCUIT_IV_GROUND_LEAD:     return place_iv_ground_lead(circuit, x, y);
        case CIRCUIT_IV_SCOPE_INPUT_Z:   return place_iv_scope_input_z(circuit, x, y);
        case CIRCUIT_IV_AC_COUPLING:     return place_iv_ac_coupling(circuit, x, y);
        case CIRCUIT_IV_SHUNT_SENSE:     return place_iv_shunt_sense(circuit, x, y);
        case CIRCUIT_IV_KELVIN:          return place_iv_kelvin(circuit, x, y);
        case CIRCUIT_IV_BUCK_NODES:      return place_iv_buck_nodes(circuit, x, y);
        case CIRCUIT_IV_LDO_VS_BUCK:     return place_iv_ldo_vs_buck(circuit, x, y);
        case CIRCUIT_IV_BOOTSTRAP:       return place_iv_bootstrap(circuit, x, y);
        case CIRCUIT_IV_TERMINATION:     return place_iv_termination(circuit, x, y);
        case CIRCUIT_IV_PULLUP_SIZING:   return place_iv_pullup_sizing(circuit, x, y);
        case CIRCUIT_IV_GROUND_BOUNCE:   return place_iv_ground_bounce(circuit, x, y);
        case CIRCUIT_IV_CROSSTALK:       return place_iv_crosstalk(circuit, x, y);
        case CIRCUIT_IV_ESD_CLAMP:       return place_iv_esd_clamp(circuit, x, y);
        case CIRCUIT_IV_CAP_ENERGY:      return place_iv_cap_energy(circuit, x, y);
        case CIRCUIT_IV_MILLER:          return place_iv_miller(circuit, x, y);
        case CIRCUIT_IV_SWITCH_CHOICE:   return place_iv_switch_choice(circuit, x, y);
        case CIRCUIT_IV_INRUSH:          return place_iv_inrush(circuit, x, y);
        case CIRCUIT_BMI_ELOAD_CC:       return place_bmi_eload_cc(circuit, x, y);
        case CIRCUIT_BMI_ELOAD_CR:       return place_bmi_eload_cr(circuit, x, y);
        case CIRCUIT_BMI_ELOAD_CV:       return place_bmi_eload_cv(circuit, x, y);
        case CIRCUIT_BMI_THERMAL_CUTOUT: return place_bmi_thermal_cutout(circuit, x, y);
        case CIRCUIT_BMI_SUPERCAP:       return place_bmi_supercap(circuit, x, y);
        case CIRCUIT_BMI_CHARGER_CC:     return place_bmi_charger_cc(circuit, x, y);
        case CIRCUIT_BMI_CHARGER_CV:     return place_bmi_charger_cv(circuit, x, y);
        case CIRCUIT_BMI_INSTRUMENT:     return place_bmi_instrument(circuit, x, y);
        case CIRCUIT_BMI_CC_OUTPUT:      return place_bmi_cc_output(circuit, x, y);
        case CIRCUIT_BMI_OCP:            return place_bmi_ocp(circuit, x, y);
        case CIRCUIT_MCU_BLINK:          return place_mcu_blink(circuit, x, y);
        case CIRCUIT_BATT_PACKS:         return place_batt_packs(circuit, x, y);
        case CIRCUIT_BATT_CRATE:         return place_batt_crate(circuit, x, y);
        case CIRCUIT_BATT_CHARGING:      return place_batt_charging(circuit, x, y);
        case CIRCUIT_BATT_LEAD_STAGES:   return place_batt_lead_stages(circuit, x, y);
        case CIRCUIT_BATT_CHEMISTRIES:   return place_batt_chemistries(circuit, x, y);
        case CIRCUIT_EE_STRAIN_BRIDGE:   return place_ee_strain_bridge(circuit, x, y);
        case CIRCUIT_EE_EMITTER_FOLLOWER: return place_ee_emitter_follower(circuit, x, y);
        case CIRCUIT_EE_MOS_CASCODE:     return place_ee_mos_cascode(circuit, x, y);
        case CIRCUIT_EE_TC_CJC:          return place_ee_tc_cjc(circuit, x, y);
        case CIRCUIT_EE_DAC_R2R:         return place_ee_dac_r2r(circuit, x, y);
        case CIRCUIT_EE_DAC_STRING:      return place_ee_dac_string(circuit, x, y);
        case CIRCUIT_BMI_RAIL:           return place_bmi_rail(circuit, x, y);
        case CIRCUIT_TLINE_REAL:         return place_tline_real(circuit, x, y);
        case CIRCUIT_SEVENSEG_TEST:      return place_sevenseg_test(circuit, x, y);
        case CIRCUIT_WIRELESS_LINK:      return place_wireless_link(circuit, x, y);
        case CIRCUIT_BCD_COUNTER:        return place_bcd_counter(circuit, x, y);
        case CIRCUIT_DIGITAL_CLOCK:      return place_digital_clock(circuit, x, y);
        case CIRCUIT_HEX_COUNTER:        return place_hex_counter(circuit, x, y);
        case CIRCUIT_TESLA_COIL:       return place_tesla_coil(circuit, x, y);
        case CIRCUIT_TESLA_COIL_BIG:   return place_tesla_coil_big(circuit, x, y);
        case CIRCUIT_TESLA_COIL_DETUNED: return place_tesla_coil_detuned(circuit, x, y);
        default:
            return 0;
    }
}

/* The note under every built-in circuit: what it is, the equation it runs on, why it works, and
   one thing to try or to look at. Numbers belong in the drawing, where the probes and the value
   labels show them; a note keeps the few it cannot do without. --text-test holds them to that. */
typedef struct {
    const char *title;
    const char *law;
    const char *why;
    const char *last;
} TemplateNote;

static const TemplateNote template_notes[CIRCUIT_TYPE_COUNT] = {
    [CIRCUIT_RC_LOWPASS] = {
        "RC low-pass filter", "$f_c = \\frac{1}{2\\pi RC} = 1.6\\,\\text{kHz}$",
        "The capacitor needs time to charge. A slow signal gives it that time, so the output follows the input. A "
        "fast one reverses too soon, so little of it gets through.",
        "Watch: the source sweeps upward, and the output fades once f passes fc."},
    [CIRCUIT_RC_HIGHPASS] = {
        "RC high-pass filter", "$f_c = \\frac{1}{2\\pi RC} = 1.6\\,\\text{kHz}$",
        "A slow signal gives the capacitor time to charge and cancel it, so DC never gets through. A fast one "
        "passes before the capacitor can react.",
        "Watch: the source sweeps upward, and the output grows until f passes fc."},
    [CIRCUIT_RL_LOWPASS] = {
        "RL low-pass filter", "$f_c = \\frac{R}{2\\pi L} = 1.6\\,\\text{kHz}$",
        "The inductor resists changes in current. A slow signal gets its current through to the resistor. A fast "
        "one reverses before much current has built up.",
        "Watch: the source sweeps upward, and the output fades once f passes fc."},
    [CIRCUIT_RL_HIGHPASS] = {
        "RL high-pass filter", "$f_c = \\frac{R}{2\\pi L} = 1.6\\,\\text{kHz}$",
        "At low frequency the inductor acts like a wire and holds the output near zero. At high frequency it acts "
        "like an open circuit, so the output follows the input.",
        "Watch: the source sweeps upward, and the output grows until f passes fc."},
    [CIRCUIT_VOLTAGE_DIVIDER] = {
        "Voltage divider", "$V_\\text{out} = V_\\text{in}\\,\\frac{R_2}{R_1 + R_2} = 5\\,\\text{V}$",
        "The same current flows through both resistors, so each takes a share of the voltage in proportion to its "
        "resistance.",
        "Try: add a load across R2. Vout drops, which is why dividers make references and not power supplies."},
    [CIRCUIT_INVERTING_AMP] = {
        "Inverting amplifier", "$V_\\text{out} = -\\frac{R_f}{R_\\text{in}}\\,V_\\text{in} = -10\\,V_\\text{in}$",
        "The op-amp holds its - input at 0 V. The current through Rin can only go on through Rf, so the two "
        "resistors alone set the gain.",
        "Try: set Rf to 100k. The gain becomes 100 and the output hits the supply rails."},
    [CIRCUIT_NONINVERTING_AMP] = {
        "Non-inverting amplifier", "$V_\\text{out} = \\left(1 + \\frac{R_f}{R_g}\\right) V_\\text{in} = 11\\,V_\\text{in}$",
        "Rf and Rg feed a fraction of the output back to the - input. The op-amp raises its output until that "
        "fraction equals Vin.",
        "Try: double Rf and check that the gain follows the equation."},
    [CIRCUIT_VOLTAGE_FOLLOWER] = {
        "Voltage follower", "$V_\\text{out} = V_\\text{in}$",
        "The output is wired straight to the - input, so the op-amp moves it until it equals Vin. The source "
        "supplies almost no current, and the op-amp drives the load.",
        "Watch: the two traces sit on top of each other."},
    [CIRCUIT_HALFWAVE_RECT] = {
        "Half-wave rectifier", "$V_\\text{out} = V_\\text{in} - 0.7\\,\\text{V}\\text{, positive half-cycles only}$",
        "The diode conducts only while its anode is about 0.7 V above its cathode, so the negative half-cycles "
        "never reach the load.",
        "Try: put a capacitor across the load to smooth the humps into DC."},
    [CIRCUIT_LED_WITH_RESISTOR] = {
        "LED with a series resistor", "$I = \\frac{V_s - V_f}{R} = 9\\,\\text{mA}$",
        "The LED holds a nearly fixed voltage, about 1.9 V for red. The resistor takes the rest, and that sets "
        "the current. Without it the LED would burn out.",
        "Try: change the LED's color. Vf changes, and the current with it."},
    [CIRCUIT_COMMON_EMITTER] = {
        "Common-emitter amplifier", "$A_v = -\\frac{R_C}{R_E + r_e} \\approx -2$",
        "R1 and R2 hold the transistor partly on. A small change at the base changes the collector current, and "
        "Rc turns that into a larger, inverted voltage. The capacitors pass the signal and leave the DC bias "
        "alone.",
        "Try: move the IN probe to the base to see the bias voltage."},
    [CIRCUIT_COMMON_SOURCE] = {
        "Common-source amplifier", "$A_v = -\\frac{g_m R_D}{1 + g_m R_S}$",
        "The divider holds the gate above its threshold, so some current always flows. A small change at the gate "
        "changes that current, and Rd turns it into an inverted voltage. Rs steadies the bias and costs some "
        "gain.",
        "Watch: the drain moves opposite to the gate."},
    [CIRCUIT_COMMON_DRAIN] = {
        "Source follower", "$V_\\text{out} = V_G - V_{GS}\\text{, so the gain is just under 1}$",
        "The output is the source, and it follows the gate one Vgs lower. The gate takes no DC current, and the "
        "source can drive a load.",
        "Watch: the output has the input's shape and sits lower, not inverted."},
    [CIRCUIT_MULTISTAGE_AMP] = {
        "Two-stage amplifier", "$A = A_1 A_2 \\approx 13$",
        "Each stage inverts, so after two the output is back in phase. The second stage loads the first, so the "
        "total is less than the two unloaded gains multiplied. C2 passes the signal and keeps the bias of the "
        "stages apart.",
        "Watch: a 10 mV input comes out at about 130 mV, in phase."},
    [CIRCUIT_DIFFERENTIAL_PAIR] = {
        "Differential pair", "$A_v = \\frac{g_m R_C}{2} = 25\\text{ on each side}$",
        "Both transistors share one tail current. A difference between the inputs steers it from one side to the "
        "other, so the outputs move in opposite directions. A change common to both inputs has little effect.",
        "Try: raise the input to 50 mV. The tail current switches over completely and the outputs flatten."},
    [CIRCUIT_CURRENT_MIRROR] = {
        "Current mirror", "$I_\\text{out} = I_\\text{ref} = \\frac{12\\,\\text{V} - V_{BE}}{R_\\text{ref}} = 1.1\\,\\text{mA}$",
        "Q1 turns the reference current into a base voltage. Q2 gets the same base voltage, so it carries the "
        "same current whatever its load is.",
        "Try: change Rload. Its voltage moves, its current stays."},
    [CIRCUIT_PUSH_PULL] = {
        "Push-pull output (class B)", "$V_\\text{out} = V_\\text{in} \\mp 0.7\\,\\text{V}$",
        "The NPN drives the positive half and the PNP the negative half. Neither conducts within about 0.7 V of "
        "zero, which leaves a flat step at each crossing: crossover distortion.",
        "Watch: the step at zero. Two bias diodes between the bases would remove it."},
    [CIRCUIT_CMOS_INVERTER] = {
        "CMOS inverter", "$\\text{OUT} = \\overline{\\text{IN}}$",
        "A low input turns on the PMOS, which pulls the output up. A high input turns on the NMOS, which pulls it "
        "down. Only one is on at a time, so almost no current flows between edges.",
        "Try: raise the load capacitor and watch the edges slow down."},
    [CIRCUIT_INTEGRATOR] = {
        "Op-amp integrator", "$\\frac{dV_\\text{out}}{dt} = -\\frac{V_\\text{in}}{RC}$",
        "The current through R can only go into the capacitor, so the output ramps at a rate set by Vin. A square "
        "wave in gives a triangle out.",
        "Watch: the triangle drifts toward a rail, because any offset is integrated too. A large resistor across "
        "C stops that."},
    [CIRCUIT_DIFFERENTIATOR] = {
        "Op-amp differentiator", "$V_\\text{out} = -RC\\,\\frac{dV_\\text{in}}{dt}$",
        "The capacitor passes a current that depends on how fast the input changes, and R turns it into a "
        "voltage. A steady slope gives a constant output.",
        "Watch: the triangle in becomes a square wave out."},
    [CIRCUIT_SUMMING_AMP] = {
        "Summing amplifier", "$V_\\text{out} = -(V_1 + V_2 + V_3) = -6\\,\\text{V}$",
        "The op-amp holds its - input at 0 V, so the inputs do not disturb each other. Their currents add up and "
        "all flow through Rf.",
        "Try: change one input. The output moves by the same amount, the other way."},
    [CIRCUIT_COMPARATOR] = {
        "Comparator", "$V_\\text{out} = \\pm 15\\,\\text{V}\\text{, by which input is higher}$",
        "Without feedback, even a tiny difference between the inputs drives the output all the way to a rail. The "
        "divider sets the threshold at 5 V.",
        "Try: change a divider resistor. The threshold moves and the pulses get wider or narrower."},
    [CIRCUIT_FULLWAVE_BRIDGE] = {
        "Bridge rectifier", "$V_\\text{ripple} = \\frac{I}{2fC} = 0.9\\,\\text{V}$",
        "On each half-cycle a different pair of diodes conducts, so both halves reach the load the same way up. "
        "The capacitor holds the voltage between the peaks.",
        "Try: double C. The ripple halves."},
    [CIRCUIT_CENTERTAP_RECT] = {
        "Center-tap rectifier", "$V_\\text{out} = V_\\text{peak} - 0.7\\,\\text{V} = 5.3\\,\\text{V}\\text{, with the peak of one half}$",
        "The grounded tap splits the secondary into two halves of opposite phase. Each diode takes its own "
        "half-cycle, so the load gets both through a single diode drop.",
        "Watch: the ripple runs at twice the line frequency."},
    [CIRCUIT_AC_DC_SUPPLY] = {
        "AC to DC supply", "$V_\\text{dc} = V_\\text{peak}\\,\\frac{N_s}{N_p} - 2 \\times 0.7\\,\\text{V} = 15.6\\,\\text{V}$",
        "The transformer lowers the voltage, the bridge turns both half-cycles the same way up, and the capacitor "
        "fills the gaps between peaks. A regulator would normally follow.",
        "Try: lower the load resistance. More current means more ripple."},
    [CIRCUIT_AC_DC_AMERICAN] = {
        "120 V AC to 12 V DC supply", "$V_\\text{ripple} = \\frac{I}{2fC} = 0.6\\,\\text{V}$",
        "A transformer steps the wall voltage down, a bridge rectifies it, and a large capacitor carries the load "
        "between peaks. The larger the capacitor, the less the voltage sags.",
        "Try: use a smaller capacitor and watch the ripple grow."},
    [CIRCUIT_DIFFERENCE_AMP] = {
        "Difference amplifier", "$V_\\text{out} = V_2 - V_1$",
        "With four equal resistors, anything common to both inputs cancels. Only the difference reaches the "
        "output.",
        "Try: change one resistor by 10%. The common part starts to leak through."},
    [CIRCUIT_TRANSIMPEDANCE] = {
        "Transimpedance amplifier", "$V_\\text{out} = I R_f = 10\\,\\text{V}$",
        "The source draws its current out of the - input. The op-amp holds that input at 0 V, so all of the "
        "current has to come through Rf.",
        "Try: change the source current. The output follows in proportion."},
    [CIRCUIT_INSTR_AMP] = {
        "Instrumentation amplifier", "$A = 1 + \\frac{2R}{R_g} = 21$",
        "Two buffers read the inputs without loading them, and Rg between them sets the gain. The last stage "
        "subtracts, so whatever is common to both inputs cancels.",
        "Try: change Rg. That one resistor sets the whole gain."},
    [CIRCUIT_SALLEN_KEY_LP] = {
        "Sallen-Key low-pass filter", "$f_c = \\frac{1}{2\\pi RC} = 1.6\\,\\text{kHz}$",
        "Two RC sections fall twice as steeply as one. The op-amp feeds its output back through the first "
        "capacitor, which sharpens the corner.",
        "Watch: the source sweeps upward, and the output drops quickly past fc."},
    [CIRCUIT_BANDPASS_ACTIVE] = {
        "Active band-pass filter", "$f_0 = \\frac{1}{2\\pi RC} = 1.6\\,\\text{kHz}$",
        "The input capacitor blocks low frequencies and the feedback capacitor removes high ones. Only signals "
        "near f0 get through.",
        "Watch: the output peaks as the sweep passes f0."},
    [CIRCUIT_NOTCH_FILTER] = {
        "Twin-T notch filter", "$f_0 = \\frac{1}{2\\pi RC} = 60\\,\\text{Hz}$",
        "The signal takes two paths. At f0 they arrive equal and opposite, so they cancel. Everything else "
        "passes, which makes this the classic hum filter.",
        "Try: change one resistor. The notch fills in."},
    [CIRCUIT_WIEN_OSCILLATOR] = {
        "Wien bridge oscillator", "$f = \\frac{1}{2\\pi RC} = 1.6\\,\\text{kHz}\\text{, with a gain above 3}$",
        "Only at f does the RC network return the signal in phase, at a third of its size. The amplifier makes up "
        "for that with a little over 3, so the signal grows until the rails limit it.",
        "Try: lower the gain below 3. The oscillation dies out."},
    [CIRCUIT_CURRENT_SOURCE] = {
        "Constant-current source", "$I = \\frac{V_B - V_{BE}}{R_E} = 3.1\\,\\text{mA}$",
        "The divider fixes the base voltage, so the voltage across Re is fixed too. That sets the current, and "
        "the collector passes it on whatever the load is.",
        "Try: change Rload. Its voltage changes, its current does not."},
    [CIRCUIT_WINDOW_COMP] = {
        "Window comparator", "$\\text{LED on while }1.67\\,\\text{V} < V_\\text{in} < 3.33\\,\\text{V}$",
        "Three equal resistors set the two limits, and a comparator watches each one. The LED lights only when "
        "both say Vin is inside.",
        "Try: move Vin above or below the window. The LED goes out."},
    [CIRCUIT_HYSTERESIS_COMP] = {
        "Schmitt trigger", "$V_\\text{th} = 6\\,\\text{V} \\pm 1.4\\,\\text{V}\\text{, set by }\\frac{R}{R_f}$",
        "Feedback to the + input moves the threshold each time the output switches. The input has to cross the "
        "far one to switch back, so noise cannot make the output chatter.",
        "Try: raise Rf. The two thresholds move closer together."},
    [CIRCUIT_ZENER_REF] = {
        "Zener reference", "$I = \\frac{V_\\text{in} - V_z}{R_s}$",
        "In breakdown the zener holds about 5.1 V. Rs takes the rest, so a change at the input changes the "
        "current and hardly moves the output.",
        "Try: change Vin between 8 V and 20 V."},
    [CIRCUIT_PRECISION_RECT] = {
        "Precision rectifier", "$V_\\text{out} = -|V_\\text{in}|$",
        "The diodes sit inside the first op-amp's feedback loop, which makes up for their 0.7 V drop. The second "
        "op-amp adds the halves, so even millivolt signals are rectified.",
        "Try: lower the input to a few millivolts. A plain diode would pass nothing."},
    [CIRCUIT_7805_REG] = {
        "7805 regulator", "$V_\\text{out} = 5\\,\\text{V}\\text{, while }V_\\text{in}\\text{ is above about 7 V}$",
        "The regulator compares its output with a built-in reference and corrects it. It needs about 2 V of "
        "headroom to do that.",
        "Try: lower Vin to 6 V. The output drops with it."},
    [CIRCUIT_LM317_REG] = {
        "LM317 adjustable regulator", "$V_\\text{out} = 1.25\\,\\text{V}\\left(1 + \\frac{R_2}{R_1}\\right) = 5\\,\\text{V}$",
        "The LM317 always keeps 1.25 V between its OUT and ADJ pins. That sets a fixed current through R1, the "
        "same current flows through R2, and their voltages add up to the output.",
        "Try: change R2 to 1.2k for 7.5 V."},
    [CIRCUIT_TL431_REF] = {
        "TL431 shunt reference", "$V_\\text{out} = 2.5\\,\\text{V}\\text{, with REF tied to the cathode}$",
        "The TL431 works like an adjustable zener. It draws just enough current through Rs to hold its REF pin at "
        "2.5 V.",
        "Try: add a divider between the output and REF for a higher voltage."},
    [CIRCUIT_SERIES_RLC] = {
        "Series RLC", "$f_0 = \\frac{1}{2\\pi\\sqrt{LC}} = 159\\,\\text{Hz}$",
        "At resonance the voltages across L and C are equal and opposite, so they cancel and only R limits the "
        "current. That large current makes the capacitor voltage Q times the source.",
        "Watch: the capacitor voltage peaks as the sweep passes f0."},
    [CIRCUIT_PARALLEL_RLC] = {
        "Parallel RLC (tank)", "$f_0 = \\frac{1}{2\\pi\\sqrt{LC}} = 159\\,\\text{Hz}$",
        "At resonance the currents in L and C cancel, so the tank draws almost nothing from the source and nearly "
        "the whole voltage appears across it. Away from f0 it is close to a short.",
        "Watch: the tank voltage only rises near f0. A high Q makes that peak narrow."},
    [CIRCUIT_WHEATSTONE] = {
        "Wheatstone bridge", "$V_\\text{diff} = V_s\\left(\\frac{R_4}{R_3 + R_4} - \\frac{R_2}{R_1 + R_2}\\right) = 0.24\\,\\text{V}$",
        "Two dividers sit side by side. When their ratios match, both midpoints are at the same voltage. A small "
        "change in one resistor shows up directly as a difference.",
        "Try: set R4 to 1k. The bridge balances and the difference goes to zero."},
    [CIRCUIT_PEAK_DETECTOR] = {
        "Peak detector", "$\\tau = RC = 47\\,\\text{ms}$",
        "The op-amp charges C through the diode whenever the input is above the stored voltage. When the input "
        "falls the diode blocks, so C keeps the peak. The resistor lets it decay slowly.",
        "Watch: the capacitor voltage follows the outline of the 1 kHz signal."},
    [CIRCUIT_CLAMPER] = {
        "Positive clamper", "$V_\\text{out} = V_\\text{in} + (V_\\text{peak} - 0.7\\,\\text{V})$",
        "On the negative peak the diode charges the capacitor. After that the capacitor acts like a battery in "
        "series with the signal and lifts all of it.",
        "Watch: the bottom of the sine stays at about -0.7 V while its size changes."},
    [CIRCUIT_PHASE_SHIFT_OSC] = {
        "RC phase-shift oscillator", "$f = \\frac{1}{2\\pi\\sqrt{6}\\,RC} = 6.5\\,\\text{kHz}$",
        "At f the three RC sections turn the signal by 180 degrees together, and the inverting amplifier adds the "
        "other 180. The signal comes back in phase and keeps itself going.",
        "Try: lower Rf. Below a gain of 29 the oscillation dies out."},
    [CIRCUIT_RC_BANDPASS] = {
        "RC band-pass", "$f_0 = \\sqrt{f_1 f_2} = 1.6\\,\\text{kHz}$",
        "C1 and R1 remove what is below f1 = 800 Hz. R2 and C2 remove what is above f2 = 3.2 kHz. The band "
        "between them passes.",
        "Watch: the output rises, peaks near f0 and falls again as the source sweeps upward."},
    [CIRCUIT_LC_LOWPASS] = {
        "LC low-pass filter", "$f_0 = \\frac{1}{2\\pi\\sqrt{LC}} = 1.6\\,\\text{kHz}$",
        "The inductor blocks fast changes and the capacitor shorts what is left, so the slope is twice that of an "
        "RC filter. The load sets how much the response peaks at f0.",
        "Try: raise the load resistance. The peak at f0 grows."},
    [CIRCUIT_ZENER_CLIPPER] = {
        "Zener clipper", "$V_\\text{limit} = V_z + 0.7\\,\\text{V} = 5.8\\,\\text{V}\\text{, both ways}$",
        "Below the limit neither zener conducts and the output follows the input. Above it one breaks down while "
        "the other conducts forward, and R takes the rest of the voltage.",
        "Watch: the tops flatten once the input passes the limit."},
    [CIRCUIT_VOLTAGE_DOUBLER] = {
        "Voltage doubler", "$V_\\text{out} = 2V_\\text{peak} - 1.4\\,\\text{V}$",
        "On the negative half-cycle C1 charges to the peak. On the positive one that stored voltage adds to the "
        "source, and D2 passes the sum to C2.",
        "Try: add another diode and capacitor pair for one more Vpeak."},
    [CIRCUIT_RELAXATION_OSC] = {
        "Relaxation oscillator", "$f = \\frac{1}{2RC\\,\\ln\\frac{1 + \\beta}{1 - \\beta}} = 455\\,\\text{Hz}$",
        "The capacitor charges toward the output voltage. When it crosses the threshold the output flips, and it "
        "charges the other way. The fraction beta is the part of the output that R1 and R2 feed back.",
        "Try: double C. The frequency halves."},
    [CIRCUIT_HALFWAVE_FILTERED] = {
        "Half-wave rectifier with a capacitor", "$V_\\text{ripple} = \\frac{I}{fC}$",
        "The diode charges C at each peak. Between peaks the load drains it, which leaves a sawtooth. This is the "
        "simplest DC supply.",
        "Try: make C larger or the load lighter. The ripple shrinks."},
    [CIRCUIT_HV_345_LINE] = {
        "345 kV line, 100 miles, 600 MW", "$V_\\text{drop} = I\\,(R + jX)$",
        "A long line has about nine times more reactance than resistance. The drop is therefore mostly I x X, "
        "which delays the voltage at the far end more than it lowers it.",
        "Watch: the load end is 6% lower and lags the source."},
    [CIRCUIT_HV_138_LINE_VAR] = {
        "138 kV line with a capacitor bank", "$V_\\text{drop} \\approx \\frac{PR + QX}{V}$",
        "The load needs reactive power Q, and sending it down the line costs voltage. A capacitor bank next to "
        "the load supplies Q on the spot, so the line no longer has to.",
        "Try: close SW. The load voltage recovers from 74 kV to 78 kV."},
    [CIRCUIT_MV_FEEDER] = {
        "12.47 kV feeder, 5 miles", "$V_\\text{drop} = I Z_\\text{feeder} = 3\\%$",
        "Every customer's current flows through the same feeder, so the voltage falls with distance. Utilities "
        "keep it within 5% using regulators and capacitor banks.",
        "Try: lower the load resistance and see the far end sag."},
    [CIRCUIT_POLE_XFMR] = {
        "Pole transformer, 7.2 kV to 240 V", "$\\frac{V_1}{V_2} = \\frac{N_1}{N_2} = \\frac{I_2}{I_1} = 30$",
        "The transformer trades voltage for current. The house draws about 21 A at 240 V, but the 7.2 kV side "
        "carries only 0.7 A, so its wires can be thin.",
        "Watch: compare the two currents, one on each side."},
    [CIRCUIT_GEN_GSU] = {
        "Generator and step-up transformer", "$I = \\frac{P}{\\sqrt{3}\\,V}$",
        "Generators make about 18 kV, because higher voltage is hard to insulate inside a machine. The "
        "transformer raises it to 345 kV, which cuts the current by 19 and the line losses by 19 squared.",
        "Watch: the two scope channels differ by a factor of 19."},
    [CIRCUIT_GRID_CHAIN] = {
        "From the generator to a house", "$V \\times I\\text{ stays nearly the same at every transformer}$",
        "The voltage goes up for the long distances, where a small current keeps the losses low, and comes down "
        "in steps until it is safe to use. Each line in between costs a little voltage.",
        "Try: lower the house load's resistance and see which part of the chain drops most."},
    [CIRCUIT_FERRANTI_LINE] = {
        "Ferranti effect: an open line", "$\\frac{V_\\text{far}}{V_\\text{source}} = \\frac{1}{1 - \\omega^2 LC/2} = 1.10$",
        "A long line with no load is mostly a capacitor. Its charging current flows through the line's own "
        "inductance and raises the voltage, so the open end sits higher than the source.",
        "Try: close SW. The shunt reactor takes the charging current and the rise disappears."},
    [CIRCUIT_LINE_MODEL_LADDER] = {
        "Three models of one line", "$R\\text{ only, then }R + jX\\text{, then a }\\pi\\text{ with its capacitance}$",
        "The same 30-mile line feeds three equal loads. Each row adds one more effect: the wire's resistance, "
        "then its inductance, then its capacitance to ground.",
        "Try: click a line and change its length. The longer it is, the more the rows disagree."},
    [CIRCUIT_DC_LINE_DROP] = {
        "Voltage drop in a wire", "$I = \\frac{V}{R_\\text{wire} + R_\\text{load}} = 1.09\\,\\text{A}$",
        "The wire is a resistor too. It shares the battery voltage with the load, so the load gets 10.9 V of the "
        "12 V and the wire turns the rest into heat.",
        "Try: double the wire's resistance, as if it were twice as long."},
    [CIRCUIT_PC_OVERCURRENT] = {
        "Overcurrent relay (50/51)", "$\\text{TRIP when }I > 738\\,\\text{A}$",
        "A current transformer scales the feeder current down to a small voltage. A diode and capacitor hold its "
        "peak, and a comparator trips when that passes the setting.",
        "Watch: the fault doubles the current at 40 ms and TRIP goes high."},
    [CIRCUIT_PC_DIFFERENTIAL] = {
        "Line differential relay (87L)", "$\\text{TRIP when }|I_1 - I_2| > I_\\text{pickup}$",
        "What flows into a healthy line also flows out. Two current transformers, wired against each other, "
        "cancel for any load or fault outside the zone. Only a fault between them leaves a difference.",
        "Watch: the inside fault at 100 ms trips. The outside one at 240 ms does not."},
    [CIRCUIT_PC_DISTANCE] = {
        "Distance relay, zone 1 (21)", "$\\text{TRIP when }\\frac{|V|}{|I|} < Z_\\text{set}$",
        "Voltage divided by current gives the impedance up to the fault, and so the distance. Zone 1 is set to "
        "80% of the line, so a small error cannot make it trip for a fault beyond the far end.",
        "Watch: the fault at 40% of the line trips. The one at 100% does not."},
    [CIRCUIT_PC_BREAKER_FAIL] = {
        "Breaker failure relay (50BF)", "BFT = TRIP and current still flowing after 150 ms",
        "After a trip the current should stop within a few cycles. If it does not, the breaker is stuck. The "
        "timer capacitor runs out and the relay trips the breakers around it.",
        "Try: shorten the 50BF pulse to 83 ms, a healthy breaker. BFT stays low."},
    [CIRCUIT_SIL_LOADING] = {
        "Surge impedance loading", "$\\text{SIL} = \\frac{V^2}{Z_c} = 420\\,\\text{MW}\\text{, with }Z_c = \\sqrt{L/C}$",
        "At this load the line's capacitance makes exactly the reactive power its inductance uses, so the voltage "
        "stays level from end to end. With more load the far end sags.",
        "Try: close SW for twice the load. The far end drops to 80%."},
    [CIRCUIT_SERIES_COMP] = {
        "Series compensation", "$X = X_\\text{line} - X_C$",
        "A long line's reactance limits how much power it can carry before the far end sags. A capacitor in "
        "series cancels half of that reactance, as if the line were half as long.",
        "Try: close SW to bypass the capacitor. The load end drops."},
    [CIRCUIT_HV_765_LINE] = {
        "765 kV line, 300 miles", "$\\text{SIL} = \\frac{V^2}{Z_c} = 2340\\,\\text{MW}$",
        "Power at the surge impedance load grows with the square of the voltage. One 765 kV line carries as much "
        "as about six at 345 kV, with half the losses per megawatt.",
        "Try: set the load to 125 ohm, twice the SIL, and see the far end sag."},
    [CIRCUIT_3PH_Y_BALANCED] = {
        "Balanced three-phase Y", "$I_a + I_b + I_c = 0\\text{, and }V_{LL} = \\sqrt{3}\\,V_{LN}$",
        "The three currents are equal and 120 degrees apart, so they add up to zero and the neutral carries "
        "nothing. The total power is constant, which is why large motors are three-phase.",
        "Watch: the neutral stays at 0 V."},
    [CIRCUIT_3PH_UNBALANCED] = {
        "Unbalanced three-phase Y", "$I_n = I_a + I_b + I_c\\text{, no longer zero}$",
        "With different loads the currents stop cancelling, and the neutral carries what is left. Its resistance "
        "then shifts the neutral voltage, and the lightly loaded phases rise.",
        "Try: set the neutral to 1 Mohm, a lost neutral. The phase voltages spread apart."},
    [CIRCUIT_3PH_345_LINE] = {
        "Three-phase 345 kV line", "$P = 3\\,V_{LN}\\,I\\cos\\varphi = 600\\,\\text{MW}$",
        "In a balanced system each phase behaves the same, only shifted by 120 degrees. You can work out one "
        "phase and multiply by three.",
        "Try: change one load. The neutral starts to carry current."},
    [CIRCUIT_3PH_RECTIFIER] = {
        "Six-pulse rectifier", "$V_\\text{dc} = 1.35\\,V_{LL} = 280\\,\\text{V}$",
        "The plus bus follows whichever phase is highest and the minus bus whichever is lowest. The gaps between "
        "six pulses per cycle are small, so the ripple is only 4% without a capacitor.",
        "Watch: the two buses. Motor drives start with this circuit."},
    [CIRCUIT_SCHMITT_BISTABLE] = {
        "Bistable (Schmitt trigger)", "$V_\\text{th} = \\pm 15\\,\\text{V}\\,\\frac{R_1}{R_1 + R_2} = \\pm 7.5\\,\\text{V}$",
        "Positive feedback makes the op-amp hold its state. The input has to pass the far threshold before the "
        "output flips, so noise near one threshold does nothing.",
        "Try: switch the scope to X-Y. Output against input draws the hysteresis loop."},
    [CIRCUIT_TRI_SQUARE_GEN] = {
        "Triangle and square generator", "$f = \\frac{R_2}{4RCR_1} = 5\\,\\text{kHz}$",
        "The integrator ramps until it reaches the Schmitt trigger's threshold. The trigger flips, and the ramp "
        "turns around. The supply voltage cancels out of f.",
        "Try: change C. The frequency moves, the size of the triangle does not."},
    [CIRCUIT_FUNCTION_GEN] = {
        "Triangle to sine shaper", "slope 1, then 0.69, then 0.31",
        "Diodes switch in extra load resistors as the triangle rises, so its slope drops in steps. Three slopes "
        "are enough to bend a triangle into something close to a sine.",
        "Try: turn on the FFT. The third harmonic is more than 30 dB down."},
    [CIRCUIT_COLPITTS] = {
        "Colpitts oscillator", "$f = \\frac{1}{2\\pi\\sqrt{LC_s}} = 712\\,\\text{kHz}\\text{, }C_s = \\frac{C_1 C_2}{C_1 + C_2}$",
        "L and the two capacitors form a tank. The capacitors also divide its voltage and feed part of it back to "
        "the gate, which replaces what the tank loses each cycle.",
        "Try: change C1 to 2 nF for 616 kHz."},
    [CIRCUIT_RING_OSC] = {
        "Ring oscillator", "$f = \\frac{1}{2Nt_d}\\text{, with }N = 5\\text{ inverters}$",
        "With an odd number of inverters in a loop no state is stable, so a change keeps running around. One trip "
        "takes N delays, and a full cycle takes two trips.",
        "Try: change any C. That stage gets slower, and f drops."},
    [CIRCUIT_HARTLEY] = {
        "Hartley oscillator", "$f = \\frac{1}{2\\pi\\sqrt{(L_1 + L_2)\\,C}} = 503\\,\\text{kHz}$",
        "This is the Colpitts turned around: a tapped inductor divides the tank voltage and feeds part of it back "
        "to the gate. It runs about 6% above the equation, because the tap is not a perfect ground.",
        "Try: change C and compare the frequency with the equation."},
    [CIRCUIT_CLAPP] = {
        "Clapp oscillator", "$f = \\frac{1}{2\\pi\\sqrt{LC_t}} = 1.74\\,\\text{MHz}$",
        "It is a Colpitts with a small capacitor C3 in series with L. Ct is the three capacitors in series, so C3 "
        "sets it almost alone and the transistor's own capacitances barely matter. That keeps f stable.",
        "Try: change C3 to 47 pF for 2.4 MHz."},
    [CIRCUIT_THEVENIN] = {
        "Thevenin equivalent", "$V_L = V_\\text{th}\\,\\frac{R_L}{R_L + R_\\text{th}} = 3\\,\\text{V}$",
        "Any network of sources and resistors behaves like one source Vth behind one resistor Rth. Vth is the "
        "voltage with the load removed. Rth is what you measure with the sources turned off.",
        "Try: remove the load to see Vth = 6 V. RL = Rth gets the most power."},
    [CIRCUIT_SUPERPOSITION] = {
        "Superposition", "$V = 4\\,\\text{V} + 2\\,\\text{V} + 1.33\\,\\text{V} = 7.33\\,\\text{V}$",
        "In a linear circuit each source adds its own share. Take one at a time, with the other voltage sources "
        "shorted and the current sources open, then add the results.",
        "Try: set the current source to 0. V drops by its share, to 6 V."},
    [CIRCUIT_RC_STEP] = {
        "RC step response", "$V_C = 5\\,\\text{V}\\left(1 - e^{-t/RC}\\right)\\text{, with }RC = 1\\,\\text{ms}$",
        "The capacitor charges fast at first, when the voltage across R is large, and slower as it fills. After "
        "one RC it has 63% of the step, and after five it has settled.",
        "Try: double R and measure the new time to 63% with the cursors."},
    [CIRCUIT_RL_STEP] = {
        "RL step response", "$i = \\frac{V}{R}\\left(1 - e^{-tR/L}\\right)\\text{, with }\\frac{L}{R} = 100\\,\\mu\\text{s}$",
        "The inductor lets the current change only gradually. At first it takes the whole 5 V, and the current "
        "climbs. As the current settles, the voltage moves over to the resistor.",
        "Try: double L. The current takes twice as long to rise."},
    [CIRCUIT_RLC_RING] = {
        "RLC step response", "$f = \\frac{1}{2\\pi\\sqrt{LC}} = 5\\,\\text{kHz}$",
        "The energy keeps moving between the inductor and the capacitor, so the voltage overshoots and rings. "
        "Only the small resistor removes some of it each cycle.",
        "Try: raise R to 632 ohm. The ringing stops."},
    [CIRCUIT_RLC_DAMPING] = {
        "Three kinds of damping", "$R_\\text{critical} = 2\\sqrt{\\frac{L}{C}} = 632\\,\\Omega$",
        "The same L and C respond in three ways. A small R lets them ring. A large R makes them slow. The "
        "critical value is the fastest one that does not overshoot.",
        "Watch: compare the three capacitor voltages in Stack view."},
    [CIRCUIT_OPAMP_SAT] = {
        "Op-amp saturation", "$V_\\text{out} = -10\\,V_\\text{in}\\text{, but never beyond the }\\pm 15\\,\\text{V supply}$",
        "A 2 V peak at the input would need 20 V at the output. The op-amp stops at its rails, and from there it "
        "can no longer hold the - input at 0 V.",
        "Try: lower the input to 1 V. The clipping is gone."},
    [CIRCUIT_SINGLE_TUNED_AMP] = {
        "Single-tuned amplifier", "$f_0 = \\frac{1}{2\\pi\\sqrt{LC}} = 100\\,\\text{kHz}\\text{, bandwidth} = \\frac{f_0}{Q}$",
        "The load is an LC tank. At f0 its impedance is high, so the gain is high. Away from f0 the coil or the "
        "capacitor shorts the signal. Radios pick one station this way.",
        "Try: change C. The peak moves to another frequency."},
    [CIRCUIT_COMMON_BASE] = {
        "Common-base amplifier", "$A_v = g_m R_C = 188\\text{, }R_\\text{in} = \\frac{1}{g_m} = 25\\,\\Omega$",
        "The base is held still and the signal drives the emitter. The same current comes out of the collector, "
        "where Rc turns it into a large voltage of the same polarity. The input resistance is very low.",
        "Try: add 50 ohm in series with the source. Two thirds of the signal is lost."},
    [CIRCUIT_DARLINGTON] = {
        "Darlington follower", "$R_\\text{in} = \\beta_1 \\beta_2 R_E = 1\\,\\text{M}\\Omega$",
        "The first transistor drives the base of the second, so their current gains multiply. The input takes so "
        "little current that even a 100k source is hardly loaded.",
        "Watch: the output follows the input, two Vbe drops lower."},
    [CIRCUIT_SR_LATCH] = {
        "SR latch from two NOR gates", "$S\\text{ sets }Q\\text{ to 1, }R\\text{ resets it to 0, }S = R = 0\\text{ keeps it}$",
        "Each gate's output feeds the other gate. Once Q is high it holds the other output low, and that keeps Q "
        "high. The loop remembers one bit.",
        "Watch: Q stays high after the S pulse ends, until R comes."},
    [CIRCUIT_POWER_PLANT] = {
        "Power plant, three-phase", "$P = \\sqrt{3}\\,V I\\cos\\varphi = 600\\,\\text{MW}$",
        "The generator makes 18 kV and the transformers raise it to 345 kV, so the same power leaves with a much "
        "smaller current. A breaker in each phase can disconnect its line.",
        "Try: open one breaker. That phase loses its load and the other two carry on."},
    [CIRCUIT_SUBSTATION] = {
        "Transmission substation", "$V_2 = V_1\\,\\frac{N_2}{N_1}\\text{, from 345 kV to 138 kV}$",
        "Lines come in at 345 kV and pass a breaker. Autotransformers step them down for the 138 kV feeders. The "
        "loads also need reactive power, which pulls the far bus down.",
        "Try: close the capacitor switches. The far bus recovers by about 5%."},
    [CIRCUIT_IO_PUSH_PULL] = {
        "Push-pull output", "$\\text{OUT} = \\overline{\\text{IN}}\\text{, driven both ways}$",
        "The PMOS connects the pin to the supply and the NMOS connects it to ground. One of them is always on, so "
        "both edges are fast. This is the inside of a normal GPIO pin.",
        "Never join two such outputs: if they disagree, they short the supply."},
    [CIRCUIT_IO_OPEN_DRAIN] = {
        "Open-drain output", "$\\tau_\\text{rise} = R_\\text{pullup}\\,C = 470\\,\\text{ns}$",
        "The transistor can only pull the line low. The resistor brings it back up, and it has to charge the "
        "line's capacitance, so the rising edge is slow. Several such pins can share one wire.",
        "Try: use a smaller pull-up. The line rises faster but costs more current when low."},
    [CIRCUIT_IO_OPEN_COLLECTOR] = {
        "Open-collector level shift", "$\\text{OUT} = \\overline{\\text{IN}}\\text{, 3.3 V in and 5 V out}$",
        "The 3.3 V signal only has to turn the transistor on. The high level comes from the pull-up, and that can "
        "go to any supply you like.",
        "Try: connect the pull-up to 12 V. The output swings to 12 V."},
    [CIRCUIT_IO_I2C_BUS] = {
        "I2C bus", "the line is high only when every device lets go",
        "All outputs are open-drain and share one pull-up. Any device can hold the line low without a conflict. "
        "Acknowledge and clock stretching depend on that.",
        "Watch: SDA is low whenever the master or the slave pulls."},
    [CIRCUIT_IO_I2C_LEVEL] = {
        "I2C level shifter", "MOSFET on when one side is pulled low",
        "The gate sits at 3.3 V. With both sides high the MOSFET is off and each pull-up holds its own level. "
        "When one side goes low the MOSFET turns on and pulls the other side down too.",
        "Watch: both sides switch together, one at 3.3 V and one at 5 V."},
    [CIRCUIT_IO_INPUT_DEBOUNCE] = {
        "Button input with debounce", "$\\tau = RC = 1\\,\\text{ms}$",
        "A button's contacts bounce for about a millisecond. The capacitor needs longer than that to change, so "
        "the short bounces never reach the inverter's threshold.",
        "Try: use a 10 nF capacitor and compare the delay."},
    [CIRCUIT_IO_LOW_SIDE] = {
        "Low-side switch for a coil", "$V = L\\,\\frac{dI}{dt}\\text{, held to 12.7 V by the diode}$",
        "The MOSFET connects the coil to ground. When it turns off, the coil keeps its current flowing and would "
        "push the drain up to a destructive voltage. The diode gives the current a path back to the supply.",
        "Watch: the drain goes just above 12 V at turn-off, not higher."},
    [CIRCUIT_IO_HIGH_SIDE] = {
        "High-side switch", "PMOS on when its gate is well below 12 V",
        "The switch sits between the supply and the load. A 3.3 V pin cannot reach the 12 V needed to turn a PMOS "
        "off, so an NPN pulls the gate low and a resistor pulls it back up.",
        "Watch: a high input gives the load 12 V, a low one gives 0 V."},
    [CIRCUIT_IO_SPI] = {
        "SPI lines", "$\\tau_\\text{edge} = R\\,C_\\text{cable} = 6.6\\,\\text{ns}$",
        "Push-pull outputs drive the clock and the data. The 33 ohm resistor at the driver absorbs reflections, "
        "but with the cable's capacitance it also rounds the edges.",
        "Try: set the cable to 1 nF. The clock no longer reaches 3.3 V."},
    [CIRCUIT_IO_UART] = {
        "UART between 5 V and 3.3 V", "$V_{RX} = 5\\,\\text{V}\\,\\frac{2\\,\\text{k}}{1\\,\\text{k} + 2\\,\\text{k}} = 3.3\\,\\text{V}$",
        "A 5 V output would damage a 3.3 V input, so a divider lowers it. The other direction needs nothing, "
        "because a 5 V TTL input already reads anything above 2 V as high.",
        "Watch: the two directions side by side in Stack view."},
    [CIRCUIT_IO_RS485] = {
        "RS-485 differential link", "$\\text{OUT depends on }A - B\\text{ only}$",
        "The data travels on two wires, one the inverse of the other. Noise hits both of them equally, so it "
        "cancels when the receiver subtracts. That is why long industrial cables use it.",
        "Watch: A and B wobble by 1 V, and the output stays clean."},
    [CIRCUIT_IO_SPMI] = {
        "SPMI bus at 1.8 V", "$\\text{noise margin} = 1.8\\,\\text{V} - 1.2\\,\\text{V} = 0.6\\,\\text{V}$",
        "This bus connects a processor to its power chip on the same board. The low voltage saves power, but it "
        "leaves little room for noise, so the wires and their return path must be short.",
        "Try: raise the load capacitance and watch the levels suffer."},
    [CIRCUIT_TX_69KV] = {
        "69 kV line, 20 miles", "$V_\\text{drop} \\approx \\frac{PR + QX}{V} = 4\\%$",
        "Both the real and the reactive power of the load cost voltage on the way. The far bus has to stay above "
        "95% of its rating, and this line just makes it.",
        "Try: raise the load by a quarter. The far bus falls below the limit."},
    [CIRCUIT_TX_LADDER] = {
        "Texas voltage ladder", "$I = \\frac{P}{\\sqrt{3}\\,V}$",
        "Power crosses Texas at 345 kV and steps down through 138, 69 and 12.47 kV to the 240 V at a house. The "
        "transformer at 12.47 kV has adjustable taps that make up for the losses before it.",
        "Watch: every bus stays within a few percent of its rated voltage."},
    [CIRCUIT_TX_WIND] = {
        "Wind farm collector", "$P = \\frac{V_1 V_2}{X}\\sin\\delta$",
        "Two rows of turbines feed one cable, and a transformer raises that to 345 kV. Their voltage runs 6 "
        "degrees ahead of the grid, and that angle is what pushes the power out.",
        "Try: open the switch of string B. The export drops, and so does the collector voltage."},
    [CIRCUIT_TX_PLANT] = {
        "Industrial service at 13.8 kV", "$I = \\frac{P}{\\sqrt{3}\\,V\\cos\\varphi}$",
        "Large motors run at 4.16 kV, because the current would be too high at 480 V. A second transformer makes "
        "480 V for the shop. Everything hangs on the same source, so heavy motor load pulls down both.",
        "Try: lower the motor resistance and see both buses sag."},
    [CIRCUIT_RES_SERVICE] = {
        "240/120 V house service", "$I_n = I_1 - I_2 = 5\\,\\text{A}$",
        "The transformer's center tap is the neutral, so the two legs are 120 V each and 240 V apart. The neutral "
        "only carries the difference between them.",
        "Try: set the neutral to 5 ohm, a corroded joint. One leg drops and the other rises."},
    [CIRCUIT_RES_BRANCH] = {
        "Voltage drop in house wiring", "$V_\\text{drop} = IR\\text{, over both conductors}$",
        "The same 12 A load sits 100 ft away on thin #14 wire and on thicker #10 wire. The thin wire loses 4.8% "
        "and the thick one 2%. The NEC suggests no more than 3%.",
        "Try: halve the load current. The thin wire is then fine too."},
    [CIRCUIT_RES_ACSTART] = {
        "Air conditioner starting", "$V_\\text{drop} = I_\\text{start}\\,Z_\\text{service} = 7\\%$",
        "A motor that is not yet turning draws several times its normal current. On a long, thin service line "
        "that pulls the voltage down for everyone in the house, and the lights dim.",
        "Try: lower the service resistance to 0.05 ohm. The dip shrinks."},
    [CIRCUIT_RES_SOLAR] = {
        "Rooftop solar feeding back", "$V_\\text{rise} = IR = 7.9\\,\\text{V}$",
        "Current flowing out of the house reverses the usual drop, so the voltage at the house rises above the "
        "utility's. Standards allow this up to 126 V per leg.",
        "Try: double the inverter current. The voltage passes the limit."},
    [CIRCUIT_COM_480Y] = {
        "480Y/277 V service", "$V_{LL} = \\sqrt{3}\\,V_{LN} = \\sqrt{3} \\times 277\\,\\text{V} = 480\\,\\text{V}$",
        "Motors connect across all three phases. Lights use one phase and neutral at 277 V, which needs less "
        "current than 120 V. Here only phase A has lights.",
        "Watch: phase A sits slightly lower, because it carries more load."},
    [CIRCUIT_COM_208Y] = {
        "208Y/120 V panel", "$I_n = \\sqrt{a^2 + b^2 + c^2 - ab - bc - ca} = 12\\,\\text{A}$",
        "The three phase currents are 120 degrees apart, so in the neutral they mostly cancel. It carries only "
        "the imbalance, here 12 A and not the 38 A you get by adding them.",
        "Try: set the neutral to 1 ohm. The three voltages spread apart."},
    [CIRCUIT_COM_PFC] = {
        "Power factor correction", "$I = \\frac{P}{V\\cos\\varphi}$",
        "The motor needs reactive current for its magnetic field. A capacitor next to it can supply that, so the "
        "utility only has to deliver the current that does work.",
        "Try: close the switch. The line current falls from 120 A to 95 A for the same power."},
    [CIRCUIT_COM_ATS] = {
        "Standby generator transfer", "utility opens at 50 ms, generator closes at 70 ms",
        "The two sources must never be connected together, or the generator would feed into the dead utility "
        "line. The switch therefore opens one before it closes the other.",
        "Watch: the load has no power for 20 ms. Codes allow 10 s for emergency systems."},
    [CIRCUIT_GS_N1] = {
        "Losing one of two lines (N-1)", "$V_\\text{load} = V_s - IZ\\text{, and }Z\\text{ doubles}$",
        "Two equal lines share the load. The grid must stay within limits even when any one of them fails, so "
        "planners check every such case (NERC TPL-001).",
        "Try: open the breaker. The load voltage falls from 97% to 92.5%, still inside the limit."},
    [CIRCUIT_GS_IBR] = {
        "Inverter ride-through", "after a fault, full power again within 1 s",
        "A short circuit nearby pulls the voltage down to about 30% for 150 ms. Solar and wind inverters used to "
        "switch off then. The newer rules (NERC PRC-029) require them to stay on and keep feeding current.",
        "Try: open the inverter's breaker to see the old behavior."},
    [CIRCUIT_GS_BOLD] = {
        "Compact line against a normal one", "$\\text{SIL} = \\frac{V^2}{Z_c}\\text{, with }Z_c = \\sqrt{L/C}$",
        "Moving the three phases closer together lowers the inductance and raises the capacitance. The line then "
        "carries 62% more at its natural load, on the same strip of land. AEP calls its version BOLD.",
        "Watch: with the same 600 MW, the compact line holds its voltage better."},
    [CIRCUIT_GS_DERATE] = {
        "A hot power line", "$R = R_{25}\\,(1 + 0.004\\,(T - 25))$",
        "Aluminum gains about 0.4% resistance per degree. On a hot day the line drops more voltage, just when the "
        "air conditioners ask for the most current.",
        "Try: drag the Tmp slider up, then close the switch to add the summer load."},
    [CIRCUIT_GS_FACRATE] = {
        "The weakest part sets the rating", "path rating = the lowest rating in the path",
        "A line, a breaker, a current transformer and a bus carry the same current, but each has its own limit. "
        "The path can carry only what the weakest one allows (NERC FAC-008).",
        "Try: close the switch for 500 A. Only the current transformer goes over its limit."},
    [CIRCUIT_GS_KRON] = {
        "Kron reduction", "$R_{ab} = R_a + R_b + \\frac{R_a R_b}{R_c} = 30\\,\\Omega$",
        "A node where nothing connects from outside can be removed without changing what the other nodes see. For "
        "one node this is the Y-to-delta transform. Large grid models shrink this way.",
        "Watch: both halves give exactly the same load voltages."},
    [CIRCUIT_GS_RX] = {
        "R/X ratio of lines", "$V_\\text{drop} \\approx \\frac{PR + QX}{V}$",
        "On a transmission line X is far larger than R, so reactive power sets the voltage and real power only "
        "the angle. On a distribution feeder R and X are similar, so both affect the voltage.",
        "Try: close each reactive load and compare how far the two voltages move."},
    [CIRCUIT_GS_GOVERNOR] = {
        "Grid frequency and governor", "$\\Delta f = -\\frac{\\Delta P}{1/R + D} = -0.14\\,\\text{Hz}$",
        "When load is added the generators slow down, and the frequency falls. The governor sees that and opens "
        "the steam valves. It stops the fall but leaves a small error, the droop. Here 1 V stands for 1 Hz.",
        "Try: double U3's input resistor. The droop doubles, and so does the final error."},
    [CIRCUIT_GS_PIDS] = {
        "Supervised alarm loop", "$V_\\text{in} = 12\\,\\text{V}\\,\\frac{R_\\text{loop}}{R + R_\\text{loop}}$",
        "Resistors at the far end give every state its own voltage: normal 8.5 V, alarm 9.2 V, cut cable 12 V, "
        "short 0 V. Nobody can silence the alarm by cutting or shorting the wire.",
        "Try: open the integrity switch, as if the cable were cut."},
    [CIRCUIT_MOS_IDVGS] = {
        "MOSFET transfer curves", "$I_D = \\frac{k_n}{2}\\,(V_{GS} - V_\\text{th})^2$",
        "One gate ramp drives three different MOSFETs. Each starts to conduct at its own threshold and climbs "
        "with its own kn. Every source resistor is 1 ohm, so 1 V on the scope means 1 A.",
        "Try: switch the scope to X-Y to see current against gate voltage."},
    [CIRCUIT_MOS_IDVDS] = {
        "MOSFET output curves", "$I_D = \\frac{k_n}{2}\\,(V_{GS} - V_\\text{th})^2\\text{, once }V_{DS} > V_{GS} - V_\\text{th}$",
        "The same MOSFET is held at three gate voltages while the drain voltage sweeps. At first the current "
        "rises with Vds, as in a resistor. Then it levels off, and only the gate decides how high.",
        "Try: switch the scope to X-Y to see the usual family of curves."},
    [CIRCUIT_MOS_TUNED] = {
        "MOSFET tuned amplifier", "$f_0 = \\frac{1}{2\\pi\\sqrt{LC}} = 100\\,\\text{kHz}\\text{, }A_v = g_m R_\\text{tank}$",
        "The load is an LC tank. Its impedance is high only near f0, so only signals near f0 are amplified.",
        "Try: raise the tank's resistor. The peak gets taller and narrower."},
    [CIRCUIT_MOS_CG] = {
        "Common-gate amplifier", "$A_v = g_m R_D\\text{, }R_\\text{in} = \\frac{1}{g_m}$",
        "The gate is held still and the signal drives the source. The same current comes out of the drain, where "
        "Rd turns it into a larger voltage of the same polarity. The input resistance is low.",
        "Try: raise the resistor in series with the source. More of the signal is lost before the transistor."},
    [CIRCUIT_MOS_CASCODE] = {
        "MOSFET cascode", "$A_v = -g_m R_D\\text{, without the Miller effect}$",
        "The upper transistor holds the lower one's drain almost still. The lower one's gate-drain capacitance "
        "then sees little voltage change, so it no longer slows the stage down.",
        "Try: compare its bandwidth with the plain Common Source circuit."},
    [CIRCUIT_MOS_DIFF] = {
        "MOSFET differential pair", "$A_v = \\frac{g_m R_D}{2}\\text{ on each side}$",
        "Both transistors share one tail current. A difference between the gates steers it from one side to the "
        "other, so the drains swing in opposite directions. A change common to both gates mostly cancels.",
        "Try: set both sources to the same phase. The output almost disappears."},
    [CIRCUIT_MOS_MIRROR] = {
        "MOSFET current mirror", "$I_\\text{out} = I_\\text{ref} = \\frac{V_{DD} - V_{GS}}{R_\\text{ref}}$",
        "M1 turns the reference current into a gate voltage. M2 gets the same gate voltage, so it carries the "
        "same current, as long as its drain voltage is high enough.",
        "Try: change the load resistor. The current hardly moves until M2 runs out of voltage."},
    [CIRCUIT_CMOS_INV] = {
        "CMOS inverter transfer curve", "$\\text{OUT} = \\overline{\\text{IN}}\\text{, switching near }\\frac{V_{DD}}{2}$",
        "A slow ramp at the input shows the whole curve. Near the middle both transistors conduct at once and the "
        "output falls steeply. Only there does current flow straight through both.",
        "Try: switch the scope to X-Y to see output against input."},
    [CIRCUIT_CMOS_NAND] = {
        "CMOS NAND gate", "$\\text{OUT} = \\overline{A \\cdot B}$",
        "The two PMOS are in parallel, so either low input pulls the output up. The two NMOS are in series, so "
        "the output goes low only when both inputs are high.",
        "Watch: A and B run at different speeds, so all four combinations appear."},
    [CIRCUIT_CMOS_TGATE] = {
        "Transmission gate", "$\\text{a single NMOS stops at }V_{DD} - V_\\text{th}$",
        "An NMOS passes low voltages well but stops one threshold below its gate. A PMOS passes the high ones. "
        "Together they pass the whole range.",
        "Watch: the single NMOS cuts off the top of the ramp, the pair does not."},
    [CIRCUIT_XY_LISSAJOUS] = {
        "Lissajous figures", "$\\frac{f_y}{f_x} = 2$",
        "One sine moves the spot sideways, the other moves it up and down. The shape shows how the two "
        "frequencies compare: a line, ellipse or circle for equal ones, a figure of eight for double.",
        "Try: switch the scope to X-Y, then change the second source's frequency or phase."},
    [CIRCUIT_XY_PLOTTER] = {
        "X-Y plotter", "$x(t)\\text{ on one channel, }y(t)\\text{ on the other}$",
        "Two sources play back a table of coordinates, so in X-Y mode the scope draws any shape you give it.",
        "Try: start the app with --xy points.txt, a text file with one x y pair per line."},
    [CIRCUIT_HW_BUCK] = {
        "Buck converter: 12 V down to 6 V", "$V_\\text{out} = D\\,V_\\text{in}$",
        "The switch connects the inductor to the input for a fraction D of each cycle. When it opens, the "
        "inductor keeps its current flowing through the diode. L and C smooth these pulses into a steady voltage. "
        "The real output is a little lower, because the switch and the diode each drop some voltage.",
        "Try: change the duty cycle D. The output follows it."},
    [CIRCUIT_HW_BOOST] = {
        "Boost converter: 5 V up to 10 V", "$V_\\text{out} = \\frac{V_\\text{in}}{1 - D}$",
        "While the switch is closed, current builds up in the inductor. When it opens, that current has to keep "
        "flowing, so the inductor's voltage adds to the input and pushes charge through the diode.",
        "Try: raise D from 0.5 to 0.75. The ideal output doubles to 20 V."},
    [CIRCUIT_HW_BUCKBOOST] = {
        "Buck-boost converter", "$V_\\text{out} = -V_\\text{in}\\,\\frac{D}{1 - D}$",
        "The inductor first takes energy from the input, then hands it to the output. It is connected the other "
        "way round for the second part, so the output is negative. Its size can be above or below the input.",
        "Try: set D to 0.33 for half the input voltage, or 0.67 for double."},
    [CIRCUIT_HW_CUK] = {
        "Cuk converter", "$V_\\text{out} = -V_\\text{in}\\,\\frac{D}{1 - D}$",
        "The energy crosses in a capacitor, with an inductor on each side. Both the input and the output current "
        "therefore flow without breaks, which makes this one of the quietest converters.",
        "Try: set C1 to 1 uF and see how much more the voltages ripple."},
    [CIRCUIT_HW_INTERLEAVED] = {
        "Two-phase buck", "$f_\\text{ripple} = 2 f_\\text{sw}$",
        "Two buck converters share one output and switch half a cycle apart. One inductor current rises while the "
        "other falls, so their ripples partly cancel. Processor supplies use many such phases.",
        "Try: set phase B's delay to 0. Both switch together and the ripple doubles."},
    [CIRCUIT_HW_PDN] = {
        "Power delivery to a chip", "$\\Delta V = L\\,\\frac{dI}{dt} + IR$",
        "When a chip suddenly draws current, the inductance of the board keeps the supply from answering at once. "
        "The small ceramic capacitor next to the chip covers the first moment, the large one the time after it.",
        "Try: delete the ceramic capacitor. A sharp spike appears at each step."},
    [CIRCUIT_HW_CAPS] = {
        "Where to put the capacitor", "$\\Delta V = L\\,\\frac{dI}{dt}$",
        "Both supplies see the same load step and have the same capacitor. Before the lead it cannot help, "
        "because the lead's inductance is in the way. Next to the load it can.",
        "Watch: compare the two supply voltages at the load step."},
    [CIRCUIT_HW_MATCH] = {
        "Impedance matching", "$P_\\text{load}\\text{ is highest when }R_L = R_s$",
        "A small load gets a lot of current but little voltage. A large one gets the voltage but little current. "
        "Power needs both, and the best balance is where the two resistances are equal.",
        "Watch: the 5 ohm and 500 ohm loads each get a third of the power of the 50 ohm one."},
    [CIRCUIT_HW_REFLECT] = {
        "Signal reflections", "$\\Gamma = \\frac{R_L - Z_0}{R_L + Z_0}\\text{, the part that reflects}$",
        "An edge travels down the line and arrives 400 ns later. If the end does not match the line's impedance, "
        "part of it bounces back, and the driver end shows a staircase.",
        "Try: close the switch to match the end. The reflection disappears."},
    [CIRCUIT_HW_LOOP] = {
        "Loop stability", "$\\text{phase margin} = 180\\degree - \\text{phase lag at the crossover}$",
        "The capacitive load delays the feedback. If it comes back almost half a cycle late, the amplifier pushes "
        "in the wrong direction and rings. A small capacitor across Rf gives some of that phase back.",
        "Try: run the Bode tool on both and compare the phase margins."},
    [CIRCUIT_HW_CCM_DCM] = {
        "Light load on a buck converter", "$V_\\text{out} = D\\,V_\\text{in}\\text{ only while the inductor current never stops}$",
        "With a light load the inductor empties before the cycle ends. For the rest of it nothing pulls the "
        "output down, so it settles higher than D x Vin.",
        "Try: lower the 30 ohm load. Below about 9 ohm both outputs agree."},
    [CIRCUIT_ID_SOURCE] = {
        "Ideal and real voltage source", "$V = V_s\\,\\frac{R_L}{R_L + r}$",
        "A real supply behaves like an ideal one behind a small resistor r. The more current the load takes, the "
        "more voltage stays behind in r.",
        "Try: tick Ideal on the second source. Its load gets the full 5 V."},
    [CIRCUIT_ID_DIODE] = {
        "Ideal and real diode", "$I = I_s\\left(e^{V/(nV_T)} - 1\\right)$",
        "The ideal diode is a switch that needs 0.7 V. The real one follows an exponential curve and already "
        "conducts a little at 0.5 V, so more of a small signal gets through.",
        "Try: raise the input to 10 V. The difference hardly matters any more."},
    [CIRCUIT_ID_CAP] = {
        "Ideal and real capacitor", "$V_\\text{ripple} = \\frac{I t}{C} + I \\times \\text{ESR}$",
        "A real capacitor has some series resistance (ESR). The capacitance turns the current into a triangle, "
        "and the ESR adds a square step on top. A larger C does not remove that step.",
        "Try: lower the ESR and compare that with doubling C."},
    [CIRCUIT_ID_IND] = {
        "Ideal and real inductor", "$\\zeta = \\frac{R}{2}\\sqrt{\\frac{C}{L}}$",
        "A real inductor's winding has resistance (DCR). It turns some energy into heat each cycle, so the "
        "ringing is smaller and ends sooner.",
        "Try: change the DCR and count the rings."},
    [CIRCUIT_ID_OPAMP] = {
        "Ideal and real op-amp", "$\\text{bandwidth} = \\frac{\\text{GBW}}{\\text{gain}} = 100\\,\\text{kHz}$",
        "A real op-amp runs out of gain as the frequency rises, so at 100 kHz its output is 30% too small. A "
        "large output also needs a steep slope, and past the slew rate the sine turns into a triangle.",
        "Try: lower the frequency to 5 kHz. All three rows then behave."},
    [CIRCUIT_ID_BJT] = {
        "Ideal and real BJT", "$I_C = \\beta I_B\\left(1 + \\frac{V_{CE}}{V_{AF}}\\right)$",
        "In the ideal model only the base sets the collector current. In a real transistor it also rises a little "
        "with Vce, the Early effect. The current is higher, so the collector sits lower.",
        "Try: raise Vaf. The real stage moves toward the ideal one."},
    [CIRCUIT_ID_MOSFET] = {
        "Ideal and real MOSFET", "$I_D = \\frac{K}{2}\\,(V_{GS} - V_\\text{th})^2\\,(1 + \\lambda V_{DS})$",
        "In the ideal model the drain voltage does not change the current. In a real MOSFET a higher drain "
        "voltage shortens the channel, and the current rises a little.",
        "Try: set lambda to 0 on the second MOSFET. Both drains then agree."},
    [CIRCUIT_ID_OPAMP_ERR] = {
        "Op-amp DC errors", "$V_\\text{out} = 100\\,\\left(V_{OS} - I_B\\,(R_s - R_1 \\parallel R_f)\\right)$",
        "The input is grounded, so the output should be 0 V. The real op-amp has a small offset, and its bias "
        "current makes a voltage across the source resistance. Both are amplified by 100.",
        "Try: close the switch. Both inputs then see the same resistance, and most of the error cancels."},
    [CIRCUIT_PARTS_MOSFET] = {
        "Three real MOSFETs as switches", "$V_{DS} = I\\,R_{DS(\\text{on})}$",
        "A MOSFET that is fully on acts like a small resistor. Each of these is set up from its data sheet, and "
        "the bigger the part, the lower that resistance.",
        "Try: close the switch to double the current in the first one. Its drop doubles too."},
    [CIRCUIT_CAP_DCBIAS] = {
        "Ceramic capacitors under DC", "$V_\\text{ripple} = \\frac{I t}{C}\\text{, with }C\\text{ falling as the DC voltage rises}$",
        "An X5R ceramic loses capacitance when a DC voltage is across it. This 10 uF part keeps only half of it "
        "at 2 V and less than a third at 5 V. C0G parts do not do this.",
        "Watch: the same current gives more ripple on the capacitors with more DC."},
    [CIRCUIT_NE555_ASTABLE] = {
        "555 timer as an oscillator", "$f = \\frac{1.44}{(R_A + 2R_B)\\,C} = 4.8\\,\\text{kHz}$",
        "The capacitor charges through Ra and Rb until it reaches 2/3 of the supply. The 555 then discharges it "
        "through Rb down to 1/3, and starts again.",
        "Try: double-click the block to see the parts inside."},
    [CIRCUIT_PIERCE] = {
        "Pierce crystal oscillator", "$f\\text{ is just above }f_s = \\frac{1}{2\\pi\\sqrt{L_s C_s}} = 100\\,\\text{kHz}$",
        "The inverting amplifier needs another 180 degrees to keep itself going. The crystal and two capacitors "
        "only provide that in a very narrow band, so the frequency can hardly move.",
        "Watch: it settles at 100.5 kHz. The two capacitors pull it slightly off fs."},
    [CIRCUIT_IV_PROBE_COMP] = {
        "Scope probe compensation", "$R_\\text{probe}\\,C_\\text{probe} = R_\\text{scope}\\,C_\\text{scope}$",
        "A 10x probe is a divider, and it only divides fast and slow signals alike when both halves have the same "
        "RC. The trimmer sets that. Set wrong, it bends the edges of a perfect square wave.",
        "Watch: the same signal through three trimmer settings."},
    [CIRCUIT_IV_PROBE_LOADING] = {
        "What a scope probe does to a circuit", "$\\tau_\\text{rise} = R\\,(C_\\text{node} + C_\\text{probe})$",
        "A probe adds its own capacitance to the node. A 1x probe has about 100 pF, far more than the node "
        "itself, so the edge you measure is the probe's. A 10x probe adds only about 12 pF.",
        "Watch: the same edge without a probe, with a 1x and with a 10x."},
    [CIRCUIT_IV_GROUND_LEAD] = {
        "Ringing from a long ground lead", "$f = \\frac{1}{2\\pi\\sqrt{L_\\text{lead}\\,C_\\text{probe}}}$",
        "The signal's return current flows through the probe's ground lead, and that wire has inductance. "
        "Together with the probe's capacitance it rings on every fast edge. The board itself does nothing wrong.",
        "Watch: a 6 inch clip rings at 119 MHz. A half inch tip is too fast for the probe to show."},
    [CIRCUIT_IV_SCOPE_INPUT_Z] = {
        "Scope input: 1 Mohm or 50 ohm", "$V = 2\\,\\text{V}\\,\\frac{R_\\text{scope}}{50\\,\\Omega + R_\\text{scope}}$",
        "A generator set to 1 V is really a 2 V source behind 50 ohm. Into a 50 ohm input you read 1 V. Into 1 "
        "Mohm nothing divides it, so you read 2 V.",
        "If a generator seems to give twice its setting, check this first."},
    [CIRCUIT_IV_AC_COUPLING] = {
        "Small ripple on a large voltage", "$f_c = \\frac{1}{2\\pi RC} = 1.6\\,\\text{Hz}$",
        "At a scale that shows 12 V, a ripple of 0.2 V is invisible. AC coupling puts a capacitor in series with "
        "the scope input. It blocks the 12 V, so you can zoom in on the rest.",
        "Watch: the same node on both channels. The AC-coupled one has lost the DC level."},
    [CIRCUIT_IV_SHUNT_SENSE] = {
        "Current sensing: high or low side", "$V_\\text{shunt} = I\\,R_\\text{shunt} = 100\\,\\text{mV}$",
        "In the ground wire the shunt is easy to read, but it lifts the load off ground and misses a short to "
        "ground. In the supply wire it avoids both, but the 100 mV then rides on 12 V and needs a difference "
        "amplifier.",
        "Try: change the load and check that both outputs follow the current."},
    [CIRCUIT_IV_KELVIN] = {
        "4-wire (Kelvin) sensing", "$\\text{2 wires: }V = I\\,(R + 2R_\\text{lead})\\text{. 4 wires: }V = IR$",
        "The leads have more resistance than the part. A second pair of wires, connected right at the part, "
        "carries almost no current. Nothing is lost in them, so they read the part alone.",
        "Watch: two wires read 110 mohm, four wires read the true 10 mohm."},
    [CIRCUIT_IV_BUCK_NODES] = {
        "Buck converter from real parts", "$V_\\text{out} = D\\,V_\\text{in}\\text{, and the coil current slopes at }\\frac{V}{L}$",
        "The NPN pulls the PMOS gate low and the PMOS connects the coil to 12 V. When it turns off, the coil's "
        "current continues through the Schottky diode. The coil and capacitor average the two states.",
        "Watch: the switch node jumps between 12 V and -0.5 V."},
    [CIRCUIT_IV_LDO_VS_BUCK] = {
        "Linear regulator or switcher", "$\\eta_\\text{linear} = \\frac{V_\\text{out}}{V_\\text{in}} = 41\\%$",
        "The linear regulator passes the full load current and burns the extra voltage as heat. The switcher "
        "stores energy in a coil instead, so it draws less than half the input current.",
        "Watch: the two input meters. The linear one is simpler and has no switching ripple."},
    [CIRCUIT_IV_BOOTSTRAP] = {
        "Bootstrap for a high-side MOSFET", "$V_\\text{boot} = V_\\text{sw} + 11.5\\,\\text{V}$",
        "An N-channel MOSFET at the top needs a gate voltage above the supply. A capacitor charges while the "
        "switch node is low and rides up with it when it goes high.",
        "Watch: in the second copy the switch stays on. Nothing recharges the capacitor, so the MOSFET turns off "
        "by itself."},
    [CIRCUIT_IV_TERMINATION] = {
        "Three ways to end a line", "$\\text{no reflection when the end matches }Z_0 = 50\\,\\Omega$",
        "Without termination the edge bounces between the ends. A resistor at the source absorbs what comes back "
        "and uses no DC power. A resistor at the load stops the reflection, but takes current all the time and "
        "lowers the level.",
        "Watch: compare the three receivers. The source resistor suits one receiver at the far end."},
    [CIRCUIT_IV_PULLUP_SIZING] = {
        "Choosing a pull-up resistor", "$t_\\text{rise} = 2.2\\,RC\\text{, current when low} = \\frac{V}{R}$",
        "The resistor alone has to charge the bus capacitance. A small one makes fast edges, but the pin must "
        "sink more current to pull the bus low. Every value is a compromise.",
        "Watch: 1k, 4.7k and 10k on the same 400 pF bus."},
    [CIRCUIT_IV_GROUND_BOUNCE] = {
        "Ground bounce", "$V = L\\,\\frac{dI}{dt}$",
        "All pins of a chip share one short ground wire. When one output switches fast, its current pulse makes a "
        "voltage across that wire's inductance. The chip's whole ground moves, and a pin that is low appears to "
        "pulse.",
        "Try: halve the inductance, as if there were more ground pins."},
    [CIRCUIT_IV_CROSSTALK] = {
        "Crosstalk between two lines", "$\\Delta V = 3.3\\,\\text{V}\\,\\frac{C_m}{C_m + C_\\text{victim}} = 0.94\\,\\text{V}$",
        "A fast edge pushes a small charge into the line next to it. If only a large resistor holds that line, "
        "the charge stays for a while and looks like a signal. A strong driver removes it at once.",
        "Watch: the same coupling, once on a weakly held line and once on a driven one."},
    [CIRCUIT_IV_ESD_CLAMP] = {
        "Input protection diodes", "$I = \\frac{6\\,\\text{V} - V_\\text{pin}}{R_\\text{series}}$",
        "Every chip input has diodes to both supplies. If the input goes above the supply, the upper diode "
        "conducts and holds the pin about half a volt above it. Only the series resistor limits the current.",
        "Try: change the series resistor and watch the diode current."},
    [CIRCUIT_IV_CAP_ENERGY] = {
        "The two-capacitor problem", "$E = \\frac{CV^2}{2}\\text{: 5 mJ before, 2.5 mJ after}$",
        "The charge spreads over both capacitors, so the voltage halves. Half of the energy is gone, whatever the "
        "resistance is: a small resistor only makes the current larger and the transfer shorter.",
        "Watch: 1 ohm and 100 ohm end at the same 5 V."},
    [CIRCUIT_IV_MILLER] = {
        "The Miller effect", "$C_\\text{in} = C\\,(1 + A) = 130\\,\\text{pF}\\text{, for a gain of }A$",
        "The capacitor sits between the input and an output that moves 12 times as far the other way. The source "
        "has to supply charge for both ends, so 10 pF feels like 130 pF and the stage gets slow.",
        "Watch: at 1 MHz the stage with the capacitor has lost most of its signal."},
    [CIRCUIT_IV_SWITCH_CHOICE] = {
        "BJT or MOSFET as a switch", "$\\text{BJT: }V_{CE(\\text{sat})}\\text{. MOSFET: }I\\,R_{DS(\\text{on})}$",
        "The BJT drops less voltage here but needs base current all the time. The MOSFET's gate takes current "
        "only while it switches, but at 5 V this one is not fully on.",
        "Try: raise the gate voltage to 10 V. The MOSFET's drop falls."},
    [CIRCUIT_IV_INRUSH] = {
        "Inrush when plugging in", "$I_\\text{peak} = \\frac{V}{R} = 200\\,\\text{A}$",
        "An empty capacitor acts like a short circuit. Only the resistance of the connector and the supply limits "
        "the current, so the first moment can damage contacts and pull the supply down.",
        "Watch: 4.7 ohm in series keeps the peak at 2.5 A, and charging takes 20 ms."},
    [CIRCUIT_TLINE_REAL] = {
        "A cable with a real delay", "far end = near end, 5 ns later",
        "What enters one end comes out of the other after the cable's delay. A matched end absorbs it. A short "
        "sends it back inverted, and an open end sends it back unchanged, which doubles the voltage there.",
        "Watch: the far end stays at exactly 0 V until the 5 ns are over."},
    [CIRCUIT_SEVENSEG_TEST] = {
        "7-segment display", "$I = \\frac{5\\,\\text{V} - V_f}{150\\,\\Omega} = 19\\,\\text{mA}\\text{ per segment}$",
        "Each segment is a separate LED with its own resistor, and all of them share one cathode. A digit is a "
        "choice of which ones to light.",
        "Try: open a switch. That segment goes out and the others stay lit."},
    [CIRCUIT_WIRELESS_LINK] = {
        "Wireless link", "$V_\\text{load} = V_{TX}\\,\\frac{50}{50 + 50} = \\frac{V_{TX}}{2}$",
        "The transmitter puts its voltage on a numbered channel and a receiver on the same channel plays it back. "
        "Both have 50 ohm inside, so a 50 ohm load gets half. Distance and losses are not modeled.",
        "Try: change one channel number. The link goes quiet."},
    [CIRCUIT_BCD_COUNTER] = {
        "Counter with a 7-segment display", "count = 0 to 9, then 0 again",
        "Each rising clock edge adds one to the counter. The decoder turns its four bits into the seven segments "
        "that draw that digit.",
        "Watch: the decimal point lights when the count goes from 9 back to 0."},
    [CIRCUIT_DIGITAL_CLOCK] = {
        "Digital clock", "10 x 6 seconds, 10 x 6 minutes, 24 hours",
        "Each counter clocks the next digit when it starts over. Seconds and minutes count to 59 that way. The "
        "hours need one extra gate, which resets both digits when they reach 24.",
        "Try: raise the simulation speed to see the minutes and hours turn over."},
    [CIRCUIT_HEX_COUNTER] = {
        "Hex and BCD displays", "count = 0 to 15, in hex 0 to F",
        "Three counters share one clock. Four bits count to 15, so a hex display goes on after 9 with the letters "
        "A to F. A BCD display only knows 0 to 9 and stays dark. The decoder draws other shapes. The point lights when the count starts over.",
        "Try: select the decoder and set Codes to Hex. Its digit then shows A to F as well."},
    [CIRCUIT_BMI_ELOAD_CC] = {
        "Electronic load: constant current", "$I = \\frac{V_\\text{ref}}{R_\\text{sense}} = 1\\,\\text{A}$",
        "The op-amp turns the MOSFET on until the voltage across the sense resistor equals the reference. The "
        "battery's voltage does not matter, so the current stays the same while it empties.",
        "Try: change the reference. The current follows it."},
    [CIRCUIT_BMI_ELOAD_CR] = {
        "Electronic load: constant resistance", "$R = \\frac{R_\\text{sense}}{0.1} = 10\\,\\Omega$",
        "The reference is now a tenth of the battery voltage. When the battery sags the current drops in "
        "proportion, just as with a plain resistor.",
        "Try: change the battery voltage. Voltage divided by current stays 10 ohm."},
    [CIRCUIT_BMI_ELOAD_CV] = {
        "Electronic load: constant voltage", "$I = \\frac{V_\\text{source} - V_\\text{set}}{R_\\text{source}} = 1\\,\\text{A}$",
        "The op-amp draws whatever current it takes to pull the terminal down to the set voltage. If the terminal "
        "is too high, it draws more. This mode is used to test chargers.",
        "Try: change the set voltage. The current adjusts by itself."},
    [CIRCUIT_BMI_THERMAL_CUTOUT] = {
        "Battery over-temperature cutout", "$\\text{trips when }R_{NTC} < 6.7\\,\\text{k}\\Omega\\text{, at about 34 }\\degree\\text{C}$",
        "The sensor's resistance falls as it warms, and with it the voltage at the divider. Below 2.4 V the "
        "comparator switches, and that signal stops the charger.",
        "Try: drag the Tmp slider past 35 C."},
    [CIRCUIT_BMI_SUPERCAP] = {
        "A capacitor in place of a battery", "$V_\\text{final} = 5\\,\\text{V}\\,\\frac{10}{2 + 10} = 4.2\\,\\text{V}$",
        "To test a charger you need a battery that fills in a second. A large capacitor does that. The resistor "
        "across it stands for the battery's leakage, so it settles a little below the supply.",
        "Watch: it fills quickly and drains more slowly."},
    [CIRCUIT_BMI_CHARGER_CC] = {
        "Charger, first stage: constant current", "$I = \\frac{V_\\text{ref}}{R_\\text{sense}} = 1.1\\,\\text{A}$",
        "An empty lithium cell is charged with a steady current while its voltage climbs. The sense resistor sits "
        "in the ground wire, so a single op-amp can read it and control the MOSFET.",
        "Try: change the reference to set another charge current."},
    [CIRCUIT_BMI_CHARGER_CV] = {
        "Charger, second stage: constant voltage", "$V_\\text{out} = 1.25\\,\\text{V}\\left(1 + \\frac{R_2}{R_1}\\right) = 4.2\\,\\text{V}\\text{ at the load}$",
        "When the cell is nearly full, its voltage is held at 4.2 V and the current fades by itself. Two "
        "regulators in a row share the heat.",
        "Try: change R2 a little. A lithium cell needs this voltage to be exact."},
    [CIRCUIT_BMI_INSTRUMENT] = {
        "Battery monitor", "$\\text{load on while }2.8\\,\\text{V} < V_\\text{cell} < 3.2\\,\\text{V}$",
        "Three resistors set the two limits, and a comparator checks each one. The MOSFET connects the load only "
        "if both agree and the controller has enabled it.",
        "Try: set the cell to 2.7 V or 3.3 V. The load switches off."},
    [CIRCUIT_BMI_CC_OUTPUT] = {
        "LM317 as a current source", "$I = \\frac{1.25\\,\\text{V}}{R} = 617\\,\\mu\\text{A}$",
        "The LM317 keeps 1.25 V between its OUT and ADJ pins. With only one resistor there, the current through "
        "it is fixed, and the same current goes on to the load.",
        "Try: change the load from 1k to 5k. The voltage grows five times, the current stays."},
    [CIRCUIT_BMI_OCP] = {
        "Over-current protection", "$I_\\text{trip} = \\frac{0.65\\,\\text{V}}{0.65 \\times 1\\,\\Omega} = 1\\,\\text{A}$",
        "The load current makes a voltage across 1 ohm. When enough of it reaches the transistor's base, the "
        "transistor pulls in a relay that turns the MOSFET off. The current stops, and it tries again.",
        "Try: lower the load to 2 ohm."},
    [CIRCUIT_BATT_PACKS] = {
        "Battery packs: 1 to 4 cells in series", "$V = S\\,V_\\text{cell}$",
        "Cells in series add their voltages and also their internal resistances. The capacity stays that of one "
        "cell. Cells in parallel do the opposite.",
        "Try: select a pack and change its chemistry."},
    [CIRCUIT_BATT_CRATE] = {
        "What a battery's C rating means", "$I_\\text{max} = \\text{C rating} \\times \\text{capacity}$",
        "Both packs hold the same charge. The one with the higher C rating has less resistance inside, so its "
        "voltage drops less under a heavy load.",
        "Watch: the gap between the two voltages."},
    [CIRCUIT_BATT_LEAD_STAGES] = {
        "Charging lead-acid in three stages", "14.4 V to fill, then 13.5 V to hold",
        "Bulk pushes a limited current into the empty battery. Absorption holds a higher voltage while the "
        "current fades. Float lowers it, so the battery can stay connected without harm.",
        "Watch: a real charger moves one battery through these three. Here each has its own."},
    [CIRCUIT_EE_STRAIN_BRIDGE] = {
        "Strain gauge bridge", "$V_\\text{diff} = 5\\,\\text{V}\\,\\frac{\\Delta R}{4R} = 12.4\\,\\text{mV}$",
        "Stretching the gauge changes its resistance by only 1%. The bridge subtracts the large steady part and "
        "leaves the change, which the amplifier makes 100 times larger.",
        "Try: set R3 back to 350 ohm, no strain. The output goes to zero."},
    [CIRCUIT_EE_EMITTER_FOLLOWER] = {
        "Emitter follower", "$A_v = \\frac{R_L}{R_L + r_e} = 0.98$",
        "The emitter follows the base, about 0.7 V lower. The base only needs a small current, so the source is "
        "hardly loaded while the transistor drives the load.",
        "Try: use a smaller load resistor. The gain drops a little further below 1."},
    [CIRCUIT_EE_MOS_CASCODE] = {
        "Cascode current mirror", "$\\text{error} = \\lambda \\times \\text{difference in }V_{DS}$",
        "A mirror copies exactly only when both transistors have the same drain voltage. On the right, an extra "
        "pair of transistors holds the two drains closer together, and the copy gets four times better.",
        "Watch: the two output currents against the 200 uA reference."},
    [CIRCUIT_EE_TC_CJC] = {
        "Thermocouple and its cold junction", "$V = 40\\,\\mu\\text{V}\\,(T_\\text{hot} - T_\\text{cold})$",
        "A thermocouple measures only the difference between its two ends. The cold end sits at 25 C here, so the "
        "plain reading is 25 C too low. The second amplifier adds that part back.",
        "Watch: 275 C without the correction and 300 C with it."},
    [CIRCUIT_EE_DAC_R2R] = {
        "R-2R ladder DAC", "$V_\\text{out} = 5\\,\\text{V}\\,\\frac{\\text{code}}{16} = 3.125\\,\\text{V}$",
        "Seen from any node, the ladder has the same resistance. Each bit therefore adds exactly half as much as "
        "the one above it, using only two resistor values.",
        "Try: set b0 to 5 V. The output rises by a sixteenth of 5 V."},
    [CIRCUIT_EE_DAC_STRING] = {
        "String DAC and its errors", "$\\text{ideal step} = \\frac{2.5\\,\\text{V}}{4} = 0.625\\,\\text{V}$",
        "A row of equal resistors divides the reference into equal steps. One of them is 50% too large here. That "
        "makes its own step too big (DNL) and shifts the levels around it (INL).",
        "Try: set R3 to 1k. Both errors disappear."},
    [CIRCUIT_BATT_CHEMISTRIES] = {
        "Battery types compared", "$V = V_\\text{cell}(\\text{charge}) - I\\,R_\\text{internal}$",
        "Each chemistry has its own voltage and its own way of running down. LiFePO4 stays level almost to the "
        "end, while an alkaline cell falls from the start.",
        "Try: select a cell and change its Chemistry."},
    [CIRCUIT_BATT_CHARGING] = {
        "Charge voltage by battery type", "$I = \\frac{V_\\text{charge} - V_\\text{battery}}{R}$",
        "All three are charged from a fixed voltage through a resistor. Only that voltage differs. Too high "
        "damages the battery, and too low never fills it.",
        "Watch: the current fades as each battery's voltage nears the charger's."},
    [CIRCUIT_MCU_BLINK] = {
        "Blink", "$f = \\frac{1}{t_\\text{on} + t_\\text{off}} = 100\\,\\text{Hz}$",
        "The sketch sets pin D13 high, waits, sets it low and waits again. The resistor limits the LED current.",
        "Try: copy your own sketch, select the block and press Paste."},
    [CIRCUIT_BMI_RAIL] = {
        "Switching supply with a comparator", "$V_\\text{out} = 1.25\\,\\text{V}\\left(1 + \\frac{R_2}{R_1}\\right) = 3.36\\,\\text{V}$",
        "Nothing here sets a duty cycle. A comparator closes the switch whenever the output has dropped below its "
        "target, so the switch works exactly as much as the load needs.",
        "Try: change the load. The switching changes, the voltage does not."},
    [CIRCUIT_TESLA_COIL] = {
        "Tesla coil", "$f = \\frac{1}{2\\pi\\sqrt{L_1 C_1}} = 186\\,\\text{kHz}\\text{, on both sides}$",
        "A transformer charges C1 until the spark gap fires. C1 and L1 then ring at the frequency of the "
        "secondary, so the energy moves across and builds up a very high voltage on the toroid.",
        "Watch: one burst after each spark, at 10 us per division."},
    [CIRCUIT_TESLA_COIL_BIG] = {
        "Tesla coil with a larger toroid", "$f = \\frac{1}{2\\pi\\sqrt{LC}} = 152\\,\\text{kHz}$",
        "The larger toroid has more capacitance, which lowers the secondary's frequency. A larger C1 brings the "
        "primary down to match, and also stores more energy for each spark.",
        "Try: select the toroid, change its size and see its capacitance move."},
    [CIRCUIT_TESLA_COIL_DETUNED] = {
        "Tesla coil out of tune", "primary 220 kHz, secondary 152 kHz",
        "The two sides ring at different frequencies, so the energy goes back to the primary before it can build "
        "up on the toroid. The voltage stays low and the gap does not fire.",
        "Try: set C1 to 38 nF. The two sides match again."},
};


// ---------------------------------------------------------------------------------------
// Additional teaching circuits (2026-08). All use straight, terminal-aligned wiring.
// ---------------------------------------------------------------------------------------
#define TN(cx, cy) circuit_find_or_create_node(circuit, (cx), (cy), 5.0f)
#define TW(a_, b_) circuit_add_wire(circuit, (a_), (b_))

static void set_freq_sweep(Component *v, double f0, double f1, double t) {
    v->props.ac_voltage.frequency_sweep.enabled = true;
    v->props.ac_voltage.frequency_sweep.mode = SWEEP_LOG;
    v->props.ac_voltage.frequency_sweep.start_value = f0;
    v->props.ac_voltage.frequency_sweep.end_value = f1;
    v->props.ac_voltage.frequency_sweep.sweep_time = t;
    v->props.ac_voltage.frequency_sweep.repeat = true;
    v->props.ac_voltage.frequency_sweep.bidirectional = true;
}
static void set_amp_sweep(Component *v, double a0, double a1, double t) {
    v->props.ac_voltage.amplitude_sweep.enabled = true;
    v->props.ac_voltage.amplitude_sweep.mode = SWEEP_LINEAR;
    v->props.ac_voltage.amplitude_sweep.start_value = a0;
    v->props.ac_voltage.amplitude_sweep.end_value = a1;
    v->props.ac_voltage.amplitude_sweep.sweep_time = t;
    v->props.ac_voltage.amplitude_sweep.repeat = true;
    v->props.ac_voltage.amplitude_sweep.bidirectional = true;
}
/* A 1N4007: it blocks 1000 V, and between 25 C and the 150 C its junction stands, 50 C/W to the air lets 2.5 W out. */
static void rectifier(Component *d) {
    if (!d) return;
    d->props.diode.bv = 1000.0;
    d->props.diode.watts = 2.5;
}

static Component *add_label(Circuit *circuit, float x, float y, const char *text) {
    Component *l = add_comp(circuit, COMP_TEXT, x, y, 0);
    if (l) { strncpy(l->props.text.text, text, sizeof(l->props.text.text)-1); l->props.text.font_size = 1; }
    return l;
}

// RC band-pass: C1/R1 high-pass (fc 800 Hz) followed by R2/C2 low-pass (fc 3.2 kHz)
static int place_rc_bandpass(Circuit *circuit, float x, float y) {
    Component *v = add_comp(circuit, COMP_AC_VOLTAGE, x, y + 60, 0);            // +(0,20) -(0,100)
    if (!v) return 0;
    v->props.ac_voltage.amplitude = 1.0; v->props.ac_voltage.frequency = 1600.0;
    set_freq_sweep(v, 100, 20000, 3);
    Component *g0 = add_comp(circuit, COMP_GROUND, x, y + 140, 0);
    Component *c1 = add_comp(circuit, COMP_CAPACITOR, x + 60, y + 20, 0);        // (20,20)-(100,20)
    c1->props.capacitor.capacitance = 200e-9;
    Component *r1 = add_comp(circuit, COMP_RESISTOR, x + 100, y + 60, 90);       // (100,20)-(100,100)
    r1->props.resistor.resistance = 1000.0;
    Component *g1 = add_comp(circuit, COMP_GROUND, x + 100, y + 120, 0);
    Component *r2 = add_comp(circuit, COMP_RESISTOR, x + 160, y + 20, 0);        // (120,20)-(200,20)
    r2->props.resistor.resistance = 10000.0;
    Component *c2 = add_comp(circuit, COMP_CAPACITOR, x + 200, y + 60, 90);      // (200,20)-(200,100)
    c2->props.capacitor.capacitance = 5e-9;
    Component *g2 = add_comp(circuit, COMP_GROUND, x + 200, y + 120, 0);
    connect_terminals(circuit, v, 1, g0, 0);
    connect_terminals(circuit, v, 0, c1, 0);
    connect_terminals(circuit, r1, 1, g1, 0);
    connect_terminals(circuit, c2, 1, g2, 0);
    int n1 = TN(x + 100, y + 20), r2l = TN(x + 120, y + 20), n2 = TN(x + 200, y + 20);
    TW(n1, r2l);
    c1->node_ids[1] = n1; r1->node_ids[0] = n1; r2->node_ids[0] = r2l; r2->node_ids[1] = n2; c2->node_ids[0] = n2;
    return 9;
}

// LC low-pass: L series, C shunt, R load. f0 = 1/(2*pi*sqrt(LC)) = 1.59 kHz, Q = R*sqrt(C/L) = 1
static int place_lc_lowpass(Circuit *circuit, float x, float y) {
    Component *v = add_comp(circuit, COMP_AC_VOLTAGE, x, y + 60, 0);
    if (!v) return 0;
    v->props.ac_voltage.amplitude = 1.0; v->props.ac_voltage.frequency = 1000.0;
    set_freq_sweep(v, 100, 20000, 3);
    Component *g0 = add_comp(circuit, COMP_GROUND, x, y + 140, 0);
    Component *l = add_comp(circuit, COMP_INDUCTOR, x + 60, y + 20, 0);          // (20,20)-(100,20)
    l->props.inductor.inductance = 10e-3;
    Component *c = add_comp(circuit, COMP_CAPACITOR, x + 100, y + 60, 90);       // (100,20)-(100,100)
    c->props.capacitor.capacitance = 1e-6;
    Component *g1 = add_comp(circuit, COMP_GROUND, x + 100, y + 120, 0);
    Component *r = add_comp(circuit, COMP_RESISTOR, x + 180, y + 60, 90);        // (180,20)-(180,100)
    r->props.resistor.resistance = 100.0;
    Component *g2 = add_comp(circuit, COMP_GROUND, x + 180, y + 120, 0);
    connect_terminals(circuit, v, 1, g0, 0);
    connect_terminals(circuit, v, 0, l, 0);
    connect_terminals(circuit, c, 1, g1, 0);
    connect_terminals(circuit, r, 1, g2, 0);
    int n1 = TN(x + 100, y + 20), rt = TN(x + 180, y + 20);
    TW(n1, rt);
    l->node_ids[1] = n1; c->node_ids[0] = n1; r->node_ids[0] = rt;
    return 8;
}

// Zener clipper: 1k series, two 5.1 V zeners back to back clamp at about +/-5.8 V
static int place_zener_clipper(Circuit *circuit, float x, float y) {
    Component *v = add_comp(circuit, COMP_AC_VOLTAGE, x, y + 60, 0);
    if (!v) return 0;
    v->props.ac_voltage.amplitude = 10.0; v->props.ac_voltage.frequency = 1000.0;
    set_amp_sweep(v, 1.0, 10.0, 1.0);
    Component *g0 = add_comp(circuit, COMP_GROUND, x, y + 140, 0);
    Component *r = add_comp(circuit, COMP_RESISTOR, x + 60, y + 20, 0);          // (20,20)-(100,20)
    r->props.resistor.resistance = 1000.0;
    Component *z1 = add_comp(circuit, COMP_ZENER, x + 100, y + 60, 270);         // K top (100,20), A bottom (100,100)
    z1->props.zener.vz = 5.1;
    Component *z2 = add_comp(circuit, COMP_ZENER, x + 100, y + 140, 90);         // A top (100,100), K bottom (100,180)
    z2->props.zener.vz = 5.1;
    Component *g1 = add_comp(circuit, COMP_GROUND, x + 100, y + 200, 0);         // terminal (100,180)
    connect_terminals(circuit, v, 1, g0, 0);
    connect_terminals(circuit, v, 0, r, 0);
    int n = TN(x + 100, y + 20), mid = TN(x + 100, y + 100), gb = TN(x + 100, y + 180);
    r->node_ids[1] = n; z1->node_ids[1] = n; z1->node_ids[0] = mid; z2->node_ids[0] = mid; z2->node_ids[1] = gb; g1->node_ids[0] = gb;
    return 7;
}

// Voltage doubler (Villard/Greinacher): C1 + D1 clamp, D2 + C2 peak detect -> ~2*Vpk - 1.4 V
static int place_voltage_doubler(Circuit *circuit, float x, float y) {
    Component *v = add_comp(circuit, COMP_AC_VOLTAGE, x, y + 60, 0);
    if (!v) return 0;
    v->props.ac_voltage.amplitude = 5.0; v->props.ac_voltage.frequency = 1000.0;
    set_amp_sweep(v, 1.0, 5.0, 1.0);
    Component *g0 = add_comp(circuit, COMP_GROUND, x, y + 140, 0);
    Component *c1 = add_comp(circuit, COMP_CAPACITOR, x + 60, y + 20, 0);        // (20,20)-(100,20)
    c1->props.capacitor.capacitance = 1e-6;
    Component *d1 = add_comp(circuit, COMP_DIODE, x + 100, y + 60, 270);         // K top (100,20), A bottom (100,100)
    Component *g1 = add_comp(circuit, COMP_GROUND, x + 100, y + 120, 0);         // terminal (100,100)
    Component *d2 = add_comp(circuit, COMP_DIODE, x + 160, y + 20, 0);           // A (120,20), K (200,20)
    Component *c2 = add_comp(circuit, COMP_CAPACITOR, x + 200, y + 60, 90);      // (200,20)-(200,100)
    c2->props.capacitor.capacitance = 1e-6;
    Component *g2 = add_comp(circuit, COMP_GROUND, x + 200, y + 120, 0);
    Component *r = add_comp(circuit, COMP_RESISTOR, x + 280, y + 60, 90);        // (280,20)-(280,100)
    r->props.resistor.resistance = 100000.0;
    Component *g3 = add_comp(circuit, COMP_GROUND, x + 280, y + 120, 0);
    connect_terminals(circuit, v, 1, g0, 0);
    connect_terminals(circuit, v, 0, c1, 0);
    connect_terminals(circuit, d1, 0, g1, 0);
    connect_terminals(circuit, c2, 1, g2, 0);
    connect_terminals(circuit, r, 1, g3, 0);
    int A = TN(x + 100, y + 20), d2a = TN(x + 120, y + 20), out = TN(x + 200, y + 20), rt = TN(x + 280, y + 20);
    TW(A, d2a); TW(out, rt);
    c1->node_ids[1] = A; d1->node_ids[1] = A; d2->node_ids[0] = d2a; d2->node_ids[1] = out; c2->node_ids[0] = out; r->node_ids[0] = rt;
    return 11;
}

// Op-amp relaxation oscillator: Schmitt trigger (beta = 0.5) charging C through R
// f = 1/(2*R*C*ln((1+beta)/(1-beta))) = 1/(2*1e-3*ln3) = 455 Hz
static int place_relaxation_osc(Circuit *circuit, float x, float y) {
    Component *u = add_comp(circuit, COMP_OPAMP, x + 200, y + 40, 0);           // -(160,20) +(160,60) out(240,40)
    if (!u) return 0;
    u->props.opamp.ideal = true;
    Component *rc = add_comp(circuit, COMP_RESISTOR, x + 200, y - 40, 0);        // (160,-40)-(240,-40)
    rc->props.resistor.resistance = 10000.0;
    Component *c = add_comp(circuit, COMP_CAPACITOR, x + 120, y + 60, 90);       // (120,20)-(120,100)
    c->props.capacitor.capacitance = 100e-9;
    Component *gc = add_comp(circuit, COMP_GROUND, x + 120, y + 120, 0);
    Component *r1 = add_comp(circuit, COMP_RESISTOR, x + 300, y + 80, 90);       // (300,40)-(300,120)
    r1->props.resistor.resistance = 10000.0;
    Component *r2 = add_comp(circuit, COMP_RESISTOR, x + 140, y + 160, 90);      // (140,120)-(140,200)
    r2->props.resistor.resistance = 10000.0;
    Component *g2 = add_comp(circuit, COMP_GROUND, x + 140, y + 220, 0);
    Component *kick = add_comp(circuit, COMP_PULSE_SOURCE, x + 60, y + 180, 0);  // +(60,140) -(60,220): tiny start-up nudge on C
    kick->props.pulse_source.v_low = 0.0; kick->props.pulse_source.v_high = 0.1;
    kick->props.pulse_source.pulse_width = 20e-6; kick->props.pulse_source.period = 100.0;
    Component *rk = add_comp(circuit, COMP_RESISTOR, x + 60, y + 100, 90);       // (60,60)-(60,140)
    rk->props.resistor.resistance = 100000.0;
    Component *gk = add_comp(circuit, COMP_GROUND, x + 60, y + 240, 0);          // terminal (60,220)
    connect_terminals(circuit, c, 1, gc, 0);
    connect_terminals(circuit, r2, 1, g2, 0);
    connect_terminals(circuit, kick, 1, gk, 0);
    connect_terminals(circuit, rk, 1, kick, 0);
    int inv = TN(x + 160, y + 20), ct = TN(x + 120, y + 20), rkt = TN(x + 60, y + 60), rkc = TN(x + 60, y + 20);
    TW(inv, ct); TW(ct, rkc); TW(rkc, rkt);
    int out = TN(x + 240, y + 40), oc = TN(x + 260, y + 40), ou = TN(x + 260, y - 40), rcr = TN(x + 240, y - 40), rcl = TN(x + 160, y - 40);
    TW(out, oc); TW(oc, ou); TW(ou, rcr); TW(rcl, inv);
    int r1t = TN(x + 300, y + 40), r1b = TN(x + 300, y + 120), pl = TN(x + 140, y + 120), pc = TN(x + 140, y + 60), ni = TN(x + 160, y + 60);
    TW(oc, r1t); TW(r1b, pl); TW(pl, pc); TW(pc, ni);
    u->node_ids[0] = inv; u->node_ids[1] = ni; u->node_ids[2] = out;
    rc->node_ids[0] = rcl; rc->node_ids[1] = rcr; c->node_ids[0] = ct; r1->node_ids[0] = r1t; r1->node_ids[1] = r1b; r2->node_ids[0] = pl;
    rk->node_ids[0] = rkt;
    return 11;
}

// Half-wave rectifier with smoothing capacitor: DC ~ Vpk - 0.7 with ripple I/(f*C)
static int place_halfwave_filtered(Circuit *circuit, float x, float y) {
    Component *v = add_comp(circuit, COMP_AC_VOLTAGE, x, y + 60, 0);
    if (!v) return 0;
    v->props.ac_voltage.amplitude = 10.0; v->props.ac_voltage.frequency = 60.0;
    set_amp_sweep(v, 2.0, 10.0, 1.0);
    Component *g0 = add_comp(circuit, COMP_GROUND, x, y + 140, 0);
    Component *d = add_comp(circuit, COMP_DIODE, x + 60, y + 20, 0);             // A (20,20), K (100,20)
    Component *c = add_comp(circuit, COMP_CAPACITOR, x + 100, y + 60, 90);       // (100,20)-(100,100)
    c->props.capacitor.capacitance = 100e-6;
    Component *g1 = add_comp(circuit, COMP_GROUND, x + 100, y + 120, 0);
    Component *r = add_comp(circuit, COMP_RESISTOR, x + 180, y + 60, 90);        // (180,20)-(180,100)
    r->props.resistor.resistance = 1000.0;
    Component *g2 = add_comp(circuit, COMP_GROUND, x + 180, y + 120, 0);
    connect_terminals(circuit, v, 1, g0, 0);
    connect_terminals(circuit, v, 0, d, 0);
    connect_terminals(circuit, c, 1, g1, 0);
    connect_terminals(circuit, r, 1, g2, 0);
    int n = TN(x + 100, y + 20), rt = TN(x + 180, y + 20);
    TW(n, rt);
    d->node_ids[1] = n; c->node_ids[0] = n; r->node_ids[0] = rt;
    return 8;
}
#undef TN
#undef TW


// ---------------------------------------------------------------------------------------
// Power-system examples (Texas / ERCOT numbers, single-phase equivalent, 60 Hz).
// Sources are peak phase-to-neutral voltages; lines are series R-L; loads are resistors
// sized from MW per phase. See docs/RESEARCH_TEXAS_GRID.md for the derivations.
// ---------------------------------------------------------------------------------------
#define TN(cx, cy) circuit_find_or_create_node(circuit, (cx), (cy), 5.0f)
#define TW(a_, b_) circuit_add_wire(circuit, (a_), (b_))

// source -> transmission line -> node -> load, all on one row: returns the load node id
static Component *add_tline(Circuit *circuit, float x, float y, int rot, double len_mi, double r, double xr, double b_us, int model) {
    Component *t = add_comp(circuit, COMP_TLINE, x, y, rot);
    t->props.tline.length_mi = len_mi; t->props.tline.r_per_mi = r; t->props.tline.x_per_mi = xr;
    t->props.tline.b_us_per_mi = b_us; t->props.tline.model = model;
    return t;
}
static int chain_line_load(Circuit *circuit, float x, float y, Component *src, double len_mi, double r, double xr, double b_us, int model,
                           double Rload, Component **line_out, Component **load_out) {
    Component *t = add_tline(circuit, x + 130, y + 20, 0, len_mi, r, xr, b_us, model);     // (90,20)-(170,20)
    Component *ld = add_comp(circuit, COMP_RESISTOR, x + 280, y + 60, 90);                // (280,20)-(280,100)
    ld->props.resistor.resistance = Rload;
    Component *g = add_comp(circuit, COMP_GROUND, x + 280, y + 120, 0);
    int sp = TN(x, y + 20), tl = TN(x + 90, y + 20), tr = TN(x + 170, y + 20), n = TN(x + 280, y + 20);
    TW(sp, tl); TW(tr, n);
    connect_terminals(circuit, ld, 1, g, 0);
    src->node_ids[0] = sp; t->node_ids[0] = tl; t->node_ids[1] = tr; ld->node_ids[0] = n;
    if (line_out) *line_out = t; if (load_out) *load_out = ld;
    return n;
}

static Component *ac_source(Circuit *circuit, float x, float y, double vpk) {
    Component *v = add_comp(circuit, COMP_AC_VOLTAGE, x, y + 60, 0);              // +(0,20) -(0,100)
    if (!v) return NULL;
    v->props.ac_voltage.amplitude = vpk; v->props.ac_voltage.frequency = 60.0;
    Component *g = add_comp(circuit, COMP_GROUND, x, y + 140, 0);
    connect_terminals(circuit, v, 1, g, 0);
    return v;
}

// 345 kV, 100 mi twin-Drake, 600 MW at unity pf: Vpk 281.7 kV, R 6, L 145.9 mH, Rload 198.4
static int place_hv_345_line(Circuit *circuit, float x, float y) {
    Component *v = ac_source(circuit, x, y, 281700.0); if (!v) return 0;
    chain_line_load(circuit, x, y, v, 100.0, 0.06, 0.55, 8.0, 1, 198.4, NULL, NULL);   // R-L model (click the line: model 2 = pi)
    return 5;
}

// 138 kV, 30 mi single Drake, 90 MW at pf 0.9 lag; switchable 6.1 uF (per phase) cap bank
static int place_hv_138_line_var(Circuit *circuit, float x, float y) {
    Component *v = ac_source(circuit, x, y, 112700.0); if (!v) return 0;
    Component *tl = add_tline(circuit, x + 130, y + 20, 0, 30.0, 0.13, 0.72, 6.0, 1);   // (90,20)-(170,20) single Drake
    Component *ld = add_comp(circuit, COMP_RESISTOR, x + 280, y + 60, 90);        // (280,20)-(280,100)
    ld->props.resistor.resistance = 171.5;
    Component *xl = add_comp(circuit, COMP_INDUCTOR, x + 280, y + 140, 90);       // (280,100)-(280,180)
    xl->props.inductor.inductance = 0.22;
    Component *g = add_comp(circuit, COMP_GROUND, x + 280, y + 200, 0);
    Component *sw = add_comp(circuit, COMP_SPST_SWITCH, x + 380, y + 60, 90);     // (380,20)-(380,100)
    sw->props.switch_spst.closed = false;
    Component *cb = add_comp(circuit, COMP_CAPACITOR, x + 380, y + 140, 90);     // (380,100)-(380,180)
    cb->props.capacitor.capacitance = 6.1e-6;
    Component *gc = add_comp(circuit, COMP_GROUND, x + 380, y + 200, 0);
    connect_terminals(circuit, xl, 1, g, 0);
    connect_terminals(circuit, cb, 1, gc, 0);
    int sp = TN(x, y + 20), tll = TN(x + 90, y + 20), lr = TN(x + 170, y + 20), n = TN(x + 280, y + 20), swt = TN(x + 380, y + 20);
    TW(sp, tll); TW(lr, n); TW(n, swt);
    int mid = TN(x + 280, y + 100), swb = TN(x + 380, y + 100);
    v->node_ids[0] = sp; tl->node_ids[0] = tll; tl->node_ids[1] = lr; ld->node_ids[0] = n; ld->node_ids[1] = mid; xl->node_ids[0] = mid;
    sw->node_ids[0] = swt; sw->node_ids[1] = swb; cb->node_ids[0] = swb;
    return 10;
}

// 12.47 kV feeder (7.2 kV L-N), 5 mi, 1 MW per phase: Vpk 10.18 kV, R 1.53, L 8.22 mH, Rload 51.84
static int place_mv_feeder(Circuit *circuit, float x, float y) {
    Component *v = ac_source(circuit, x, y, 10182.0); if (!v) return 0;
    chain_line_load(circuit, x, y, v, 5.0, 0.306, 0.62, 0.0, 1, 51.84, NULL, NULL);      // 1/0 ACSR: 0.306 + j0.62 ohm/mi
    return 5;
}

// Pole transformer 7.2 kV -> 240 V (N = 1/30), 5 kW house load (11.52 ohm)
static int place_pole_xfmr(Circuit *circuit, float x, float y) {
    Component *v = ac_source(circuit, x, y, 10182.0); if (!v) return 0;
    Component *t = add_comp(circuit, COMP_TRANSFORMER, x + 150, y + 20, 0);      // P1(100,0) P2(100,40) S1(200,0) S2(200,40)
    t->props.transformer.turns_ratio = 1.0 / 30.0;
    Component *gp = add_comp(circuit, COMP_GROUND, x + 100, y + 80, 0);          // terminal (100,60)
    Component *house = add_comp(circuit, COMP_RESISTOR, x + 280, y + 60, 90);    // (280,20)-(280,100)
    house->props.resistor.resistance = 11.52;
    Component *gs = add_comp(circuit, COMP_GROUND, x + 200, y + 80, 0);          // S2 (200,40) -> (200,60)
    Component *gh = add_comp(circuit, COMP_GROUND, x + 280, y + 120, 0);
    int vp = TN(x, y + 20), p1 = TN(x + 100, y), c1 = TN(x + 60, y + 20), c2 = TN(x + 60, y);
    TW(vp, c1); TW(c1, c2); TW(c2, p1);
    int p2 = TN(x + 100, y + 40), gpt = TN(x + 100, y + 60);
    TW(p2, gpt);
    int s1 = TN(x + 200, y), ht = TN(x + 280, y + 20), hc = TN(x + 280, y);
    TW(s1, hc); TW(hc, ht);
    int s2 = TN(x + 200, y + 40), gst = TN(x + 200, y + 60);
    TW(s2, gst);
    connect_terminals(circuit, house, 1, gh, 0);
    t->node_ids[0] = p1; t->node_ids[1] = p2; t->node_ids[2] = s1; t->node_ids[3] = s2;
    gp->node_ids[0] = gpt; gs->node_ids[0] = gst; house->node_ids[0] = ht; v->node_ids[0] = vp;
    return 7;
}

// Generator (18 kV L-L -> 14.7 kV pk L-N) with X'' = 0.15 pu on 700 MVA, GSU 1:19.17 to 345 kV, 600 MW
static int place_gen_gsu(Circuit *circuit, float x, float y) {
    Component *v = ac_source(circuit, x, y, 14697.0); if (!v) return 0;
    Component *xd = add_comp(circuit, COMP_INDUCTOR, x + 60, y + 20, 0);         // (20,20)-(100,20)
    xd->props.inductor.inductance = 0.184e-3;
    Component *t = add_comp(circuit, COMP_TRANSFORMER, x + 190, y + 20, 0);      // P1(140,0) P2(140,40) S1(240,0) S2(240,40)
    t->props.transformer.turns_ratio = 19.17;
    Component *gp = add_comp(circuit, COMP_GROUND, x + 140, y + 80, 0);
    Component *gs = add_comp(circuit, COMP_GROUND, x + 240, y + 80, 0);
    Component *ld = add_comp(circuit, COMP_RESISTOR, x + 320, y + 60, 90);       // (320,20)-(320,100)
    ld->props.resistor.resistance = 198.4;
    Component *gl = add_comp(circuit, COMP_GROUND, x + 320, y + 120, 0);
    connect_terminals(circuit, v, 0, xd, 0);
    int xr = TN(x + 100, y + 20), c = TN(x + 120, y + 20), c2 = TN(x + 120, y), p1 = TN(x + 140, y);
    TW(xr, c); TW(c, c2); TW(c2, p1);
    int p2 = TN(x + 140, y + 40), gpt = TN(x + 140, y + 60); TW(p2, gpt);
    int s1 = TN(x + 240, y), lc = TN(x + 320, y), lt = TN(x + 320, y + 20); TW(s1, lc); TW(lc, lt);
    int s2 = TN(x + 240, y + 40), gst = TN(x + 240, y + 60); TW(s2, gst);
    connect_terminals(circuit, ld, 1, gl, 0);
    xd->node_ids[1] = xr; t->node_ids[0] = p1; t->node_ids[1] = p2; t->node_ids[2] = s1; t->node_ids[3] = s2;
    gp->node_ids[0] = gpt; gs->node_ids[0] = gst; ld->node_ids[0] = lt;
    return 8;
}

// Full chain: gen -> GSU -> 345 kV line -> 345/138 -> 138 kV line -> 138/12.47 -> feeder -> pole -> house
static int place_grid_chain(Circuit *circuit, float x, float y) {
    Component *v = ac_source(circuit, x, y, 14697.0); if (!v) return 0;
    float cx = x;                   // running x of the "bus" node on row y
    int bus = TN(x, y + 20);
    int count = 2;
    // helper lambdas as macros
#define SERIES_LINE(LEN, RR, XX, BB) do { \
        Component *t_ = add_tline(circuit, cx + 80, y + 20, 0, (LEN), (RR), (XX), (BB), 1); \
        int a_ = TN(cx + 40, y + 20); TW(bus, a_); t_->node_ids[0] = a_; \
        bus = TN(cx + 120, y + 20); t_->node_ids[1] = bus; cx += 120; count += 1; } while (0)
#define XFMR(NN) do { \
        Component *t_ = add_comp(circuit, COMP_TRANSFORMER, cx + 90, y + 20, 0); t_->props.transformer.turns_ratio = (NN); \
        int p1_ = TN(cx + 40, y), c1_ = TN(cx + 20, y + 20), c2_ = TN(cx + 20, y); TW(bus, c1_); TW(c1_, c2_); TW(c2_, p1_); \
        int p2_ = TN(cx + 40, y + 40), gp_ = TN(cx + 40, y + 60); TW(p2_, gp_); \
        Component *g1_ = add_comp(circuit, COMP_GROUND, cx + 40, y + 80, 0); g1_->node_ids[0] = gp_; \
        int s1_ = TN(cx + 140, y), s2_ = TN(cx + 140, y + 40), gs_ = TN(cx + 140, y + 60); TW(s2_, gs_); \
        Component *g2_ = add_comp(circuit, COMP_GROUND, cx + 140, y + 80, 0); g2_->node_ids[0] = gs_; \
        int o1_ = TN(cx + 160, y), o2_ = TN(cx + 160, y + 20); TW(s1_, o1_); TW(o1_, o2_); \
        t_->node_ids[0] = p1_; t_->node_ids[1] = p2_; t_->node_ids[2] = s1_; t_->node_ids[3] = s2_; \
        bus = o2_; cx += 160; count += 3; } while (0)
    XFMR(19.17);                       // GSU 18 kV -> 345 kV
    SERIES_LINE(100.0, 0.06, 0.55, 8.0);   // 345 kV, 100 mi twin Drake
    XFMR(0.4);                             // 345/138 kV autotransformer
    SERIES_LINE(30.0, 0.13, 0.72, 6.0);    // 138 kV, 30 mi Drake
    /* The second half on a row of its own: in one line the chain is far too wide to be read */
    {
        int right = TN(cx + 20, y + 20), low = TN(cx + 20, y + 190), back = TN(x, y + 190);
        TW(bus, right); TW(right, low); TW(low, back);
        y += 250;
        cx = x;
        bus = TN(x, y + 20);
        TW(back, bus);
    }
    XFMR(1.0 / 11.07);                     // 138 kV -> 12.47 kV (7.2 kV L-N)
    SERIES_LINE(5.0, 0.306, 0.62, 0.0);    // 5-mile feeder, 1/0 ACSR
    XFMR(1.0 / 30.0);                      // pole transformer -> 240 V
#undef SERIES_LINE
#undef XFMR
    Component *house = add_comp(circuit, COMP_RESISTOR, cx + 40, y + 60, 90);    // (cx+40,20)-(cx+40,100)
    house->props.resistor.resistance = 11.52;
    Component *gh = add_comp(circuit, COMP_GROUND, cx + 40, y + 120, 0);
    int ht = TN(cx + 40, y + 20); TW(bus, ht); house->node_ids[0] = ht;
    connect_terminals(circuit, house, 1, gh, 0);
    return count + 2;
}

// Ferranti effect: 200-mi 345 kV line as a pi section, open at the far end (10 MOhm), with a
// switchable 3.54 H shunt reactor. Receiving end rises to about +9.9 %.
static int place_ferranti_line(Circuit *circuit, float x, float y) {
    Component *v = ac_source(circuit, x, y, 281700.0); if (!v) return 0;
    Component *tl = add_tline(circuit, x + 130, y + 20, 0, 200.0, 0.06, 0.55, 8.0, 2);   // pi model: 12 ohm + 291.8 mH, 2.12 uF each end
    Component *open_load = add_comp(circuit, COMP_RESISTOR, x + 280, y + 60, 90);       // (280,20)-(280,100)
    open_load->props.resistor.resistance = 1e7;
    Component *g3 = add_comp(circuit, COMP_GROUND, x + 280, y + 120, 0);
    Component *sw = add_comp(circuit, COMP_SPST_SWITCH, x + 380, y + 60, 90);           // (380,20)-(380,100)
    sw->props.switch_spst.closed = false;
    Component *xr = add_comp(circuit, COMP_INDUCTOR, x + 380, y + 140, 90);             // (380,100)-(380,180)
    xr->props.inductor.inductance = 3.54;
    Component *g4 = add_comp(circuit, COMP_GROUND, x + 380, y + 200, 0);
    int sp = TN(x, y + 20), tll = TN(x + 90, y + 20), tlr = TN(x + 170, y + 20), ot = TN(x + 280, y + 20), swt = TN(x + 380, y + 20), swb = TN(x + 380, y + 100);
    TW(sp, tll); TW(tlr, ot); TW(ot, swt);
    connect_terminals(circuit, open_load, 1, g3, 0);
    connect_terminals(circuit, xr, 1, g4, 0);
    v->node_ids[0] = sp; tl->node_ids[0] = tll; tl->node_ids[1] = tlr; open_load->node_ids[0] = ot;
    sw->node_ids[0] = swt; sw->node_ids[1] = swb; xr->node_ids[0] = swb;
    return 8;
}

// Realism ladder: the same 138 kV, 30-mile line three ways from one source, same 90 MW load:
//   row 1 resistance only, row 2 R-L (reactance), row 3 nominal pi (adds line charging).
static int place_line_model_ladder(Circuit *circuit, float x, float y) {
    Component *v = ac_source(circuit, x, y, 112700.0); if (!v) return 0;
    int sp = TN(x, y + 20);
    v->node_ids[0] = sp;
    const char *names[3] = { "model 0: R only", "model 1: R + jX", "model 2: pi (R, X, B)" };
    int prev = sp;
    for (int row = 0; row < 3; row++) {
        float ry = y + 20 + row * 140;                                   // bus row y
        int bl = TN(x + 60, ry);
        TW(prev, bl); prev = bl;
        Component *t = add_tline(circuit, x + 130, ry, 0, 30.0, 0.13, 0.72, 6.0, row);   // (90,ry)-(170,ry)
        Component *ld = add_comp(circuit, COMP_RESISTOR, x + 280, ry + 40, 90);          // (280,ry)-(280,ry+80)
        ld->props.resistor.resistance = 211.6;
        Component *g = add_comp(circuit, COMP_GROUND, x + 280, ry + 100, 0);
        int tl = TN(x + 90, ry), tr = TN(x + 170, ry), n = TN(x + 280, ry);
        TW(bl, tl); TW(tr, n);
        connect_terminals(circuit, ld, 1, g, 0);
        t->node_ids[0] = tl; t->node_ids[1] = tr; ld->node_ids[0] = n;
        add_label(circuit, x + 80, ry - 70, names[row]);   /* right of the bus at x+60, in the gap above the row it names */
    }
    return 13;
}

// Fundamentals: a battery, the wire's own resistance and the load. V_load = V R_load / (R_wire + R_load).
static int place_dc_line_drop(Circuit *circuit, float x, float y) {
    Component *v = add_comp(circuit, COMP_DC_VOLTAGE, x, y + 60, 0);                   // +(0,20) -(0,100)
    if (!v) return 0;
    v->props.dc_voltage.voltage = 12.0;
    Component *g0 = add_comp(circuit, COMP_GROUND, x, y + 140, 0);
    Component *rw = add_comp(circuit, COMP_RESISTOR, x + 100, y + 20, 0);               // (60,20)-(140,20) wire
    rw->props.resistor.resistance = 1.0; rw->props.resistor.power_rating = 5.0;         // 1.2 W in the wire: a 5 W part
    Component *rl = add_comp(circuit, COMP_RESISTOR, x + 200, y + 60, 90);              // (200,20)-(200,100) load
    rl->props.resistor.resistance = 10.0; rl->props.resistor.power_rating = 25.0;       // 12 W load: 25 W wirewound
    Component *g1 = add_comp(circuit, COMP_GROUND, x + 200, y + 120, 0);
    Component *rw2 = add_comp(circuit, COMP_RESISTOR, x + 100, y + 120, 0);             // (60,120)-(140,120) return wire (drawn, grounded both ends)
    rw2->props.resistor.resistance = 1.0; rw2->props.resistor.power_rating = 5.0;
    connect_terminals(circuit, v, 1, g0, 0);
    connect_terminals(circuit, rl, 1, g1, 0);
    int sp = TN(x, y + 20), wl = TN(x + 60, y + 20), wr = TN(x + 140, y + 20), lt = TN(x + 200, y + 20);
    TW(sp, wl); TW(wr, lt);
    /* the ground symbols' terminals are 20 px above their origin: at y + 100, not y + 120.
       gnd1 used to be the latter, which is outside the 5 px merge, so the return conductor's
       far end sat on a node of its own with nothing else on it. */
    int gl = TN(x + 60, y + 120), gr = TN(x + 140, y + 120), gnd0 = TN(x, y + 120), gnd1 = TN(x + 200, y + 100);
    TW(gnd0, gl); TW(gr, TN(x + 140, y + 100)); TW(TN(x + 140, y + 100), gnd1);   /* up to the ground terminal, orthogonally */
    v->node_ids[0] = sp; rw->node_ids[0] = wl; rw->node_ids[1] = wr; rl->node_ids[0] = lt; rw2->node_ids[0] = gl; rw2->node_ids[1] = gr;
    return 7;
}
#undef TN
#undef TW


// ---------------------------------------------------------------------------------------
// Spark-gap Tesla coil. NST (120 V -> 9 kV rms) charges C1; the gap fires near the peak and
// the primary tank rings at f1 = 1/(2 pi sqrt(L1 C1)). Coupling k = 0.2 is modelled with the
// T-equivalent: L1(1-k) series, k L1 shunt, ideal 1:sqrt(L2/L1), L2(1-k) series. The
// secondary resonates with the toroid + self capacitance. A second gap to a grounded rod is
// the streamer. See docs/RESEARCH_TEXAS_GRID.md (not Texas, but the same modelling notes).
// ---------------------------------------------------------------------------------------
#define TN(cx, cy) circuit_find_or_create_node(circuit, (cx), (cy), 5.0f)
#define TW(a_, b_) circuit_add_wire(circuit, (a_), (b_))
static int place_tesla(Circuit *circuit, float x, float y, double c1, double toroid_D, double toroid_d, double rod_gap_mm) {
    const double L1 = 29e-6, L2 = 30e-3, k = 0.2;
    // NST -> junction A. Gap: A -> ground. Tank: A -> C1 -> R -> L1(1-k) -> nc -> k L1 -> ground,
    // so the RF loop C1-L1-gap closes on itself and the NST (281 kOhm referred) only recharges C1.
    Component *v = add_comp(circuit, COMP_AC_VOLTAGE, x, y + 60, 0);              // +(0,20) -(0,100)
    if (!v) return 0;
    v->props.ac_voltage.amplitude = 170.0; v->props.ac_voltage.frequency = 60.0;
    Component *g0 = add_comp(circuit, COMP_GROUND, x, y + 140, 0);
    Component *rn = add_comp(circuit, COMP_RESISTOR, x + 60, y + 20, 0);          // (20,20)-(100,20) NST current limit (10 ohm -> 56 k on the HV side)
    rn->props.resistor.resistance = 10.0;                                        // 56 kOhm referred: tau = 1.4 ms into 25 nF
    Component *nst = add_comp(circuit, COMP_TRANSFORMER, x + 150, y + 20, 0);     // P1(100,0) P2(100,40) S1(200,0) S2(200,40)
    nst->props.transformer.turns_ratio = 75.0;
    Component *gp = add_comp(circuit, COMP_GROUND, x + 100, y + 80, 0);
    Component *gs = add_comp(circuit, COMP_GROUND, x + 200, y + 80, 0);
    Component *gap = add_comp(circuit, COMP_SPARK_GAP, x + 240, y + 40, 90);     // (240,0)-(240,80)
    gap->props.spark_gap.gap_mm = 3.2; gap->props.spark_gap.r_on = 1.0; gap->props.spark_gap.hold_current = 20.0; gap->props.spark_gap.quench_time = 1e-6;
    Component *ggap = add_comp(circuit, COMP_GROUND, x + 240, y + 100, 0);
    Component *c1c = add_comp(circuit, COMP_CAPACITOR, x + 300, y, 0);           // (260,0)-(340,0)
    c1c->props.capacitor.capacitance = c1;
    Component *rl = add_comp(circuit, COMP_RESISTOR, x + 400, y, 0);             // (360,0)-(440,0) primary loss
    rl->props.resistor.resistance = 2.0;
    Component *l1a = add_comp(circuit, COMP_INDUCTOR, x + 500, y, 0);            // (460,0)-(540,0)
    l1a->props.inductor.inductance = L1 * (1 - k);
    Component *lk = add_comp(circuit, COMP_INDUCTOR, x + 540, y + 40, 90);       // (540,0)-(540,80)
    lk->props.inductor.inductance = L1 * k;
    Component *gk = add_comp(circuit, COMP_GROUND, x + 540, y + 100, 0);
    Component *t = add_comp(circuit, COMP_TRANSFORMER, x + 640, y + 20, 0);      // P1(590,0) P2(590,40) S1(690,0) S2(690,40)
    t->props.transformer.turns_ratio = sqrt(L2 / L1);
    Component *gtp = add_comp(circuit, COMP_GROUND, x + 590, y + 80, 0);
    Component *gts = add_comp(circuit, COMP_GROUND, x + 690, y + 80, 0);
    /* The secondary on a row of its own, back towards the left: in one line the coil is too wide to be read */
    const float low = y + 240;
    Component *l2 = add_comp(circuit, COMP_INDUCTOR, x + 650, low, 180);         // (690,low)-(610,low)
    l2->props.inductor.inductance = L2 * (1 - k);
    Component *rs = add_comp(circuit, COMP_RESISTOR, x + 550, low, 180);         // (590,low)-(510,low) coil resistance
    rs->props.resistor.resistance = 50.0;
    Component *cs = add_comp(circuit, COMP_CAPACITOR, x + 510, low + 40, 90);    // (510,low)-(510,low+80) coil self-C
    cs->props.capacitor.capacitance = 10e-12;
    Component *gcs = add_comp(circuit, COMP_GROUND, x + 510, low + 100, 0);
    Component *top = add_comp(circuit, COMP_TOROID, x + 410, low - 40, 0);       // terminal (410,low)
    top->props.toroid.major_in = toroid_D; top->props.toroid.minor_in = toroid_d;
    Component *rod = add_comp(circuit, COMP_SPARK_GAP, x + 290, low + 40, 90);   // (290,low)-(290,low+80) streamer to the rod
    rod->props.spark_gap.gap_mm = rod_gap_mm; rod->props.spark_gap.r_on = 2e5; rod->props.spark_gap.hold_current = 0.05; rod->props.spark_gap.quench_time = 20e-6;
    Component *grod = add_comp(circuit, COMP_GROUND, x + 290, low + 100, 0);
    add_label(circuit, x + 160, low + 95, "grounded rod");
    // wiring
    connect_terminals(circuit, v, 1, g0, 0);
    connect_terminals(circuit, v, 0, rn, 0);
    int p1 = TN(x + 100, y), rnr = TN(x + 100, y + 20); TW(rnr, p1);
    int p2 = TN(x + 100, y + 40), gpt = TN(x + 100, y + 60); TW(p2, gpt);
    int s1 = TN(x + 200, y), na = TN(x + 240, y), c1l = TN(x + 260, y); TW(s1, na); TW(na, c1l);
    int s2 = TN(x + 200, y + 40), gst = TN(x + 200, y + 60); TW(s2, gst);
    connect_terminals(circuit, gap, 1, ggap, 0);
    connect_terminals(circuit, c1c, 1, rl, 0);
    connect_terminals(circuit, rl, 1, l1a, 0);
    int nc = TN(x + 540, y), tp1 = TN(x + 590, y); TW(nc, tp1);
    connect_terminals(circuit, lk, 1, gk, 0);
    int tp2 = TN(x + 590, y + 40), gtpt = TN(x + 590, y + 60); TW(tp2, gtpt);
    int ts1 = TN(x + 690, y), out = TN(x + 740, y), down = TN(x + 740, low), l2l = TN(x + 690, low); TW(ts1, out); TW(out, down); TW(down, l2l);
    int ts2 = TN(x + 690, y + 40), gtst = TN(x + 690, y + 60); TW(ts2, gtst);
    connect_terminals(circuit, l2, 1, rs, 0);
    int ne = TN(x + 510, low), topt = TN(x + 410, low), rodt = TN(x + 290, low); TW(ne, topt); TW(topt, rodt);
    connect_terminals(circuit, cs, 1, gcs, 0);
    connect_terminals(circuit, rod, 1, grod, 0);
    rn->node_ids[1] = rnr; nst->node_ids[0] = p1; nst->node_ids[1] = p2; nst->node_ids[2] = s1; nst->node_ids[3] = s2;
    gp->node_ids[0] = gpt; gs->node_ids[0] = gst; gap->node_ids[0] = na; c1c->node_ids[0] = c1l;
    l1a->node_ids[1] = nc; lk->node_ids[0] = nc; t->node_ids[0] = tp1; t->node_ids[1] = tp2; t->node_ids[2] = ts1; t->node_ids[3] = ts2;
    gtp->node_ids[0] = gtpt; gts->node_ids[0] = gtst; l2->node_ids[0] = l2l; rs->node_ids[1] = ne; cs->node_ids[0] = ne;
    top->node_ids[0] = topt; rod->node_ids[0] = rodt;
    return 25;
}
static int place_tesla_coil(Circuit *circuit, float x, float y)         { return place_tesla(circuit, x, y, 25e-9, 13.0, 4.0, 40.0); }
static int place_tesla_coil_big(Circuit *circuit, float x, float y)     { return place_tesla(circuit, x, y, 38e-9, 24.0, 8.0, 45.0); }
static int place_tesla_coil_detuned(Circuit *circuit, float x, float y) { return place_tesla(circuit, x, y, 18e-9, 24.0, 8.0, 40.0); }
#undef TN
#undef TW


// ---------------------------------------------------------------------------------------
// Protection & control examples (AEP-style practice, see docs/RESEARCH_AEP_PC.md). Faults
// are applied by an analog switch driven by a pulse source so every demo runs by itself:
// pre-fault -> fault -> relay decision on one scope screen.
// ---------------------------------------------------------------------------------------
#define TN(cx, cy) circuit_find_or_create_node(circuit, (cx), (cy), 5.0f)
#define TW(a_, b_) circuit_add_wire(circuit, (a_), (b_))

// horizontal analog switch at (x,y): IN (x-40,y) OUT (x+40,y) CTL (x,y+20); pulse source below it
static Component *fault_switch(Circuit *circuit, float x, float y, double delay, double width, double period) {
    Component *sw = add_comp(circuit, COMP_ANALOG_SWITCH, x, y, 0);
    sw->props.analog_switch.r_on = 0.3; sw->props.analog_switch.r_off = 1e9; sw->props.analog_switch.v_on = 2.5;
    Component *pl = add_comp(circuit, COMP_PULSE_SOURCE, x, y + 80, 0);         // +(x,y+40) -(x,y+120)
    pl->props.pulse_source.v_low = 0; pl->props.pulse_source.v_high = 5.0;
    pl->props.pulse_source.delay = delay; pl->props.pulse_source.pulse_width = width; pl->props.pulse_source.period = period;
    Component *g = add_comp(circuit, COMP_GROUND, x, y + 140, 0);
    int ctl = TN(x, y + 20), pp = TN(x, y + 40);
    TW(ctl, pp);
    sw->node_ids[2] = ctl; pl->node_ids[0] = pp;
    connect_terminals(circuit, pl, 1, g, 0);
    return sw;
}
// Peak detector. Space the bleed resistor clear of the capacitor value.
static int peak_hold(Circuit *circuit, float x0, float y, double C, double R) {
    Component *d = add_comp(circuit, COMP_DIODE, x0 + 60, y, 0);                // (x0+20,y)-(x0+100,y)
    /* It holds a peak, so it stands off up to twice that peak: more than 100 V off a 345 kV line's voltage
       transformer. */
    rectifier(d);
    Component *c = add_comp(circuit, COMP_CAPACITOR, x0 + 100, y + 40, 90);     // (x0+100,y)-(x0+100,y+80)
    c->props.capacitor.capacitance = C;
    Component *gc = add_comp(circuit, COMP_GROUND, x0 + 100, y + 100, 0);
    Component *r = add_comp(circuit, COMP_RESISTOR, x0 + 200, y + 40, 90);
    r->props.resistor.resistance = R;
    Component *gr = add_comp(circuit, COMP_GROUND, x0 + 200, y + 100, 0);
    int a = TN(x0, y), da = TN(x0 + 20, y), k = TN(x0 + 100, y), rt = TN(x0 + 200, y);
    TW(a, da); TW(k, rt);
    d->node_ids[0] = da; d->node_ids[1] = k; c->node_ids[0] = k; r->node_ids[0] = rt;
    connect_terminals(circuit, c, 1, gc, 0);
    connect_terminals(circuit, r, 1, gr, 0);
    return rt;
}
// ideal op-amp comparator at (x,y): -(x-40,y-20) +(x-40,y+20) out(x+40,y); DC reference vref wired to the - input
static Component *comparator_with_ref(Circuit *circuit, float x, float y, double vref, int plus_node) {
    Component *u = add_comp(circuit, COMP_OPAMP, x, y, 0);
    u->props.opamp.ideal = true;                  // open-loop comparator: finite gain (1e5) + hard rails, algebraic
    u->props.opamp.gain = 1e5;
    Component *v = add_comp(circuit, COMP_DC_VOLTAGE, x + 100, y - 100, 0);      // +(x+100,y-140) -(x+100,y-60)
    v->props.dc_voltage.voltage = vref;
    Component *g = add_comp(circuit, COMP_GROUND, x + 100, y - 40, 0);           // terminal (x+100,y-60)
    int minus = TN(x - 40, y - 20), vp = TN(x + 100, y - 140), c1 = TN(x - 60, y - 140), c2 = TN(x - 60, y - 20);
    TW(vp, c1); TW(c1, c2); TW(c2, minus);
    // output load so TRIP is a real node with a wire (100 k to ground, right of the op-amp)
    Component *rl = add_comp(circuit, COMP_RESISTOR, x + 80, y + 40, 90);        // (x+80,y)-(x+80,y+80)
    rl->props.resistor.resistance = 100e3;
    Component *gl = add_comp(circuit, COMP_GROUND, x + 80, y + 100, 0);
    int out = TN(x + 40, y), lt = TN(x + 80, y);
    TW(out, lt);
    rl->node_ids[0] = lt;
    connect_terminals(circuit, rl, 1, gl, 0);
    u->node_ids[0] = minus; u->node_ids[1] = plus_node; u->node_ids[2] = out;
    v->node_ids[0] = vp;
    connect_terminals(circuit, v, 1, g, 0);
    return u;
}

// 5.1: 7.97 kV rms feeder, 13.3 ohm load (600 A), CT 600:5 into 1 ohm, rectify-hold, 8 V pickup (738 A)
static int place_pc_overcurrent(Circuit *circuit, float x, float y) {
    Component *v = ac_source(circuit, x, y, 11270.0); if (!v) return 0;
    Component *ct = add_comp(circuit, COMP_TRANSFORMER, x + 150, y + 40, 0);     // P1(100,20) P2(100,60) S1(200,20) S2(200,60)
    ct->props.transformer.turns_ratio = 120.0;
    Component *gs2 = add_comp(circuit, COMP_GROUND, x + 200, y + 80, 0);
    Component *rb = add_comp(circuit, COMP_RESISTOR, x + 260, y + 60, 90);       // burden (260,20)-(260,100)
    rb->props.resistor.resistance = 1.0;
    Component *gb = add_comp(circuit, COMP_GROUND, x + 260, y + 120, 0);
    Component *ld = add_comp(circuit, COMP_RESISTOR, x + 200, y + 180, 90);      // load (200,140)-(200,220)
    ld->props.resistor.resistance = 13.3;
    Component *gl = add_comp(circuit, COMP_GROUND, x + 200, y + 240, 0);
    Component *rf = add_comp(circuit, COMP_RESISTOR, x + 300, y + 180, 90);      // fault R (300,140)-(300,220)
    rf->props.resistor.resistance = 13.0;                                        // 13 || 13.3 = 6.6 ohm -> 1200 A rms
    Component *sw = fault_switch(circuit, x + 340, y + 220, 0.040, 0.060, 0.200); // IN (300,220) OUT (380,220)
    Component *gsw = add_comp(circuit, COMP_GROUND, x + 380, y + 240, 0);
    int hold = peak_hold(circuit, x + 260, y + 20, 10e-6, 10e3);                 // tau 100 ms -> (460,20)
    int plus = TN(x + 680, y + 60), c1 = TN(x + 620, y + 20), c2 = TN(x + 620, y + 60);
    TW(hold, c1); TW(c1, c2); TW(c2, plus);
    Component *u = comparator_with_ref(circuit, x + 720, y + 40, 8.0, plus);     // -(680,20) +(680,60) out(760,40)
    (void)u;
    add_label(circuit, x + 820, y + 30, "TRIP");
    // wiring
    int sp = TN(x, y + 20), p1 = TN(x + 100, y + 20); TW(sp, p1);
    int p2 = TN(x + 100, y + 60), b0 = TN(x + 100, y + 140), bl = TN(x + 200, y + 140), br = TN(x + 300, y + 140);
    TW(p2, b0); TW(b0, bl); TW(bl, br);
    int s1 = TN(x + 200, y + 20), rbt = TN(x + 260, y + 20); TW(s1, rbt);
    int s2 = TN(x + 200, y + 60);
    int rfb = TN(x + 300, y + 220), swo = TN(x + 380, y + 220);
    v->node_ids[0] = sp; ct->node_ids[0] = p1; ct->node_ids[1] = p2; ct->node_ids[2] = s1; ct->node_ids[3] = s2;
    gs2->node_ids[0] = s2; rb->node_ids[0] = rbt; ld->node_ids[0] = bl; rf->node_ids[0] = br; rf->node_ids[1] = rfb;
    sw->node_ids[0] = rfb; sw->node_ids[1] = swo; gsw->node_ids[0] = swo;
    connect_terminals(circuit, rb, 1, gb, 0);
    connect_terminals(circuit, ld, 1, gl, 0);
    return 22;
}

// 5.2: two 120:1 CTs in opposition across a 1 ohm differential burden; internal fault at 40-100 ms,
// through fault beyond CT2 at 240-300 ms (period 400 ms)
static int place_pc_differential(Circuit *circuit, float x, float y) {
    Component *v = ac_source(circuit, x, y, 11270.0); if (!v) return 0;
    Component *rs = add_comp(circuit, COMP_RESISTOR, x + 60, y + 20, 0);         // (20,20)-(100,20) source R
    rs->props.resistor.resistance = 1.0;
    Component *ct1 = add_comp(circuit, COMP_TRANSFORMER, x + 150, y + 40, 0);    // P1(100,20) P2(100,60) S1(200,20) S2(200,60)
    ct1->props.transformer.turns_ratio = 120.0;
    Component *ct2 = add_comp(circuit, COMP_TRANSFORMER, x + 470, y + 160, 0);   // P1(420,140) P2(420,180) S1(520,140) S2(520,180)
    ct2->props.transformer.turns_ratio = 120.0;
    Component *ld = add_comp(circuit, COMP_RESISTOR, x + 500, y + 280, 90);      // (500,240)-(500,320)
    ld->props.resistor.resistance = 20.0;
    Component *gl = add_comp(circuit, COMP_GROUND, x + 500, y + 340, 0);
    Component *rfi = add_comp(circuit, COMP_RESISTOR, x + 250, y + 180, 90);     // internal fault R (250,140)-(250,220)
    rfi->props.resistor.resistance = 2.0;
    Component *swi = fault_switch(circuit, x + 290, y + 220, 0.100, 0.060, 0.400); // IN (250,220) OUT (330,220)
    Component *gi = add_comp(circuit, COMP_GROUND, x + 330, y + 240, 0);
    Component *rfe = add_comp(circuit, COMP_RESISTOR, x + 600, y + 280, 90);     // external fault R (600,240)-(600,320)
    rfe->props.resistor.resistance = 2.0;
    Component *swe = fault_switch(circuit, x + 640, y + 320, 0.240, 0.060, 0.400); // IN (600,320) OUT (680,320)
    Component *ge = add_comp(circuit, COMP_GROUND, x + 680, y + 340, 0);
    Component *gb = add_comp(circuit, COMP_GROUND, x + 300, y + 120, 0);         // B node ground, terminal (300,100)
    const float relay = y - 140;                                                 // the relay stands above the line it protects
    Component *rd = add_comp(circuit, COMP_RESISTOR, x + 260, relay + 40, 90);   // differential burden
    rd->props.resistor.resistance = 1.0;
    Component *gd = add_comp(circuit, COMP_GROUND, x + 260, relay + 100, 0);
    int hold = peak_hold(circuit, x + 260, relay, 2.2e-6, 10e3);                 // tau 22 ms -> (460,relay)
    int plus = TN(x + 600, relay + 40), c1 = TN(x + 560, relay), c2 = TN(x + 560, relay + 40);
    TW(hold, c1); TW(c1, c2); TW(c2, plus);
    comparator_with_ref(circuit, x + 640, relay + 20, 1.0, plus);
    add_label(circuit, x + 740, relay + 14, "TRIP");
    // primary path
    connect_terminals(circuit, v, 0, rs, 0);
    int p1 = TN(x + 100, y + 20), p2 = TN(x + 100, y + 60), z0 = TN(x + 100, y + 140), zf = TN(x + 250, y + 140), z1 = TN(x + 420, y + 140);
    TW(p2, z0); TW(z0, zf); TW(zf, z1);
    int q2 = TN(x + 420, y + 180), l0 = TN(x + 420, y + 240), lt = TN(x + 500, y + 240), et = TN(x + 600, y + 240);
    TW(q2, l0); TW(l0, lt); TW(lt, et);
    rs->node_ids[1] = p1; ct1->node_ids[0] = p1; ct1->node_ids[1] = p2; ct2->node_ids[0] = z1; ct2->node_ids[1] = q2;
    ld->node_ids[0] = lt; rfi->node_ids[0] = zf; rfe->node_ids[0] = et;
    int rfib = TN(x + 250, y + 220), swio = TN(x + 330, y + 220); rfi->node_ids[1] = rfib; swi->node_ids[0] = rfib; swi->node_ids[1] = swio; gi->node_ids[0] = swio;
    int rfeb = TN(x + 600, y + 320), sweo = TN(x + 680, y + 320); rfe->node_ids[1] = rfeb; swe->node_ids[0] = rfeb; swe->node_ids[1] = sweo; ge->node_ids[0] = sweo;
    connect_terminals(circuit, ld, 1, gl, 0);
    // secondaries: A = CT1 S1 + CT2 S2 -> R_d ; B = CT1 S2 + CT2 S1 -> ground
    int s1a = TN(x + 200, y + 20), a1 = TN(x + 560, y + 20), a2 = TN(x + 560, y + 180), s2b = TN(x + 520, y + 180), up = TN(x + 200, relay), rdt = TN(x + 260, relay);
    TW(s1a, a1); TW(a1, a2); TW(a2, s2b); TW(s1a, up); TW(up, rdt);
    int s2a = TN(x + 200, y + 60), b1 = TN(x + 200, y + 100), b2 = TN(x + 300, y + 100), b3 = TN(x + 540, y + 100), b4 = TN(x + 540, y + 140), s1b = TN(x + 520, y + 140);
    TW(s2a, b1); TW(b1, b2); TW(b2, b3); TW(b3, b4); TW(b4, s1b);
    ct1->node_ids[2] = s1a; ct1->node_ids[3] = s2a; ct2->node_ids[2] = s1b; ct2->node_ids[3] = s2b;
    gb->node_ids[0] = b2; rd->node_ids[0] = rdt;
    connect_terminals(circuit, rd, 1, gd, 0);
    return 30;
}

// 5.3: 345 kV, 50 mi line as 20 + 30 mi, faults at 40 % (t 40-100 ms) and 100 % (t 240-300 ms);
// VT 2875:1, CT 400:1 into a 3.35 ohm replica (= 80 % reach); trip if |I Z_set| > |V|
static int place_pc_distance(Circuit *circuit, float x, float y) {
    Component *v = ac_source(circuit, x, y, 281400.0); if (!v) return 0;
    Component *ls = add_comp(circuit, COMP_INDUCTOR, x + 60, y + 20, 0);         // (20,20)-(100,20) source X = 10 ohm
    ls->props.inductor.inductance = 26.5e-3;
    Component *ct = add_comp(circuit, COMP_TRANSFORMER, x + 150, y + 40, 0);     // P1(100,20) P2(100,60) S1(200,20) S2(200,60)
    ct->props.transformer.turns_ratio = 400.0;
    Component *gs2 = add_comp(circuit, COMP_GROUND, x + 220, y + 60, 270);
    Component *rrep = add_comp(circuit, COMP_RESISTOR, x + 260, y + 60, 90);     // replica (260,20)-(260,100)
    rrep->props.resistor.resistance = 3.35;
    Component *grep_ = add_comp(circuit, COMP_GROUND, x + 260, y + 120, 0);
    int vi = peak_hold(circuit, x + 340, y + 20, 2.2e-6, 10e3);                  // tau 22 ms -> (540,20)
    // Leave clearance above the line for the peak detector grounds and line labels.
    const float line_y = y + 200;
    Component *vt = add_comp(circuit, COMP_TRANSFORMER, x + 150, line_y + 80, 180);
    vt->props.transformer.turns_ratio = 1.0 / 2875.0;
    Component *gvt = add_comp(circuit, COMP_GROUND, x + 220, line_y + 100, 270);
    Component *gvs = add_comp(circuit, COMP_GROUND, x + 80, line_y + 60, 90);
    Component *seg1 = add_tline(circuit, x + 340, line_y, 0, 20.0, 0.06, 0.60, 0.0, 1);
    Component *seg2 = add_tline(circuit, x + 520, line_y, 0, 30.0, 0.06, 0.60, 0.0, 1);
    Component *sw1 = fault_switch(circuit, x + 440, line_y + 60, 0.100, 0.060, 0.400);
    Component *g1 = add_comp(circuit, COMP_GROUND, x + 480, line_y + 80, 0);
    Component *sw2 = fault_switch(circuit, x + 640, line_y + 60, 0.240, 0.060, 0.400);
    /* A fault on a line ends at a current zero, as its arc and the breaker that clears it do. Opened at once it
       would cut kiloamps off in the line's inductance, and the voltage that makes is no part of this lesson. */
    sw1->props.analog_switch.at_zero = sw2->props.analog_switch.at_zero = true;
    Component *g2 = add_comp(circuit, COMP_GROUND, x + 680, line_y + 80, 0);
    Component *ld = add_comp(circuit, COMP_RESISTOR, x + 730, line_y + 40, 90);
    ld->props.resistor.resistance = 500.0;
    Component *gl = add_comp(circuit, COMP_GROUND, x + 730, line_y + 100, 0);
    // VT secondary peak detector, routed below-left, then a long loop to the comparator's - input at the top.
    /* It holds its peak ten times as long as the current's detector does (tau 220 ms against 22 ms). The comparator
       reads both the whole time, and the current's peak comes most of a cycle after the voltage's. With 22 ms this
       detector had sagged from 73 V to 39 V by then, and the fault at the far end, past the reach, tripped. The
       longer hold is a larger bleed resistor, not a larger capacitor: recharging ten times the capacitance when a
       fault clears put 0.8 W through the diode. */
    int vv = peak_hold(circuit, x + 80, line_y + 260, 2.2e-6, 100e3);
    int vsec = TN(x + 100, line_y + 100), vs1 = TN(x + 40, line_y + 100), vs2 = TN(x + 40, line_y + 260), vs3 = TN(x + 80, line_y + 260);
    TW(vsec, vs1); TW(vs1, vs2); TW(vs2, vs3);
    Component *u = add_comp(circuit, COMP_OPAMP, x + 640, y - 40, 0);            // -(600,-60) +(600,-20) out(680,-40)
    u->props.opamp.ideal = true; u->props.opamp.gain = 1e5;   /* algebraic model, finite gain: see sat_opamp */
    int plus = TN(x + 600, y - 20), i1 = TN(x + 560, y + 20), i2 = TN(x + 560, y - 20);
    TW(vi, i1); TW(i1, i2); TW(i2, plus);
    int minus = TN(x + 600, y - 60), m1 = TN(x + 500, line_y + 400), m2 = TN(x - 160, line_y + 400), m3 = TN(x - 160, y - 60);
    // Leave the peak detector sideways, clear of its discharge resistor.
    wire_ortho(circuit, vv, m1);
    TW(m1, m2); TW(m2, m3); TW(m3, minus);
    int uout = TN(x + 680, y - 40), ult = TN(x + 720, y - 40);
    TW(uout, ult);
    Component *url = add_comp(circuit, COMP_RESISTOR, x + 720, y, 90);           // (720,-40)-(720,40)
    url->props.resistor.resistance = 100e3;
    Component *ugl = add_comp(circuit, COMP_GROUND, x + 720, y + 60, 0);
    url->node_ids[0] = ult;
    connect_terminals(circuit, url, 1, ugl, 0);
    u->node_ids[0] = minus; u->node_ids[1] = plus; u->node_ids[2] = uout;
    add_label(circuit, x + 740, y - 60, "TRIP");
    add_label(circuit, x + 330, y - 20, "$|I| \\cdot Z_\\text{set}$");
    add_label(circuit, x + 90, line_y + 230, "|V| (VT)");
    // wiring
    connect_terminals(circuit, v, 0, ls, 0);
    int p1 = TN(x + 100, y + 20), p2 = TN(x + 100, y + 60), r0 = TN(x + 100, line_y), r1 = TN(x + 200, line_y), r2 = TN(x + 300, line_y);
    TW(p2, r0); TW(r0, r1); TW(r1, r2);
    int vtp2 = TN(x + 200, line_y + 60); TW(r1, vtp2);
    int vtp1 = TN(x + 200, line_y + 100), vts2 = TN(x + 100, line_y + 60);
    ls->node_ids[1] = p1; ct->node_ids[0] = p1; ct->node_ids[1] = p2;
    vt->node_ids[0] = vtp1; vt->node_ids[1] = vtp2; vt->node_ids[2] = vsec; vt->node_ids[3] = vts2;
    gvt->node_ids[0] = vtp1; gvs->node_ids[0] = vts2;
    int s1 = TN(x + 200, y + 20), s2 = TN(x + 200, y + 60), rt = TN(x + 260, y + 20), rj = TN(x + 340, y + 20);
    TW(s1, rt); TW(rt, rj);   // the replica resistor moved left, clear of the line below
    ct->node_ids[2] = s1; ct->node_ids[3] = s2; gs2->node_ids[0] = s2; rrep->node_ids[0] = rt;
    connect_terminals(circuit, rrep, 1, grep_, 0);
    int e1 = TN(x + 380, line_y), mid = TN(x + 400, line_y), e2 = TN(x + 480, line_y), f1 = TN(x + 400, line_y + 60);
    TW(e1, mid); TW(mid, e2); TW(mid, f1);
    seg1->node_ids[0] = r2; seg1->node_ids[1] = e1; seg2->node_ids[0] = e2;
    int e3 = TN(x + 560, line_y), end = TN(x + 600, line_y), f2 = TN(x + 600, line_y + 60), lt = TN(x + 730, line_y);
    TW(e3, end); TW(end, f2); TW(end, lt);
    seg2->node_ids[1] = e3; ld->node_ids[0] = lt;
    int o1 = TN(x + 480, line_y + 60), o2 = TN(x + 680, line_y + 60);
    sw1->node_ids[0] = f1; sw1->node_ids[1] = o1; g1->node_ids[0] = o1;
    sw2->node_ids[0] = f2; sw2->node_ids[1] = o2; g2->node_ids[0] = o2;
    connect_terminals(circuit, ld, 1, gl, 0);
    return 34;
}

// 5.8: breaker failure: START = TRIP AND 50BF -> 150 ms timer -> BFT = timer AND 50BF
static int place_pc_breaker_fail(Circuit *circuit, float x, float y) {
    Component *trip = add_comp(circuit, COMP_PULSE_SOURCE, x, y + 60, 0);        // +(0,20) -(0,100)
    if (!trip) return 0;
    trip->props.pulse_source.v_low = 0; trip->props.pulse_source.v_high = 5; trip->props.pulse_source.delay = 0.050; trip->props.pulse_source.pulse_width = 0.300; trip->props.pulse_source.period = 0.600;
    Component *g0 = add_comp(circuit, COMP_GROUND, x, y + 120, 0);
    Component *cur = add_comp(circuit, COMP_PULSE_SOURCE, x, y + 220, 0);        // +(0,180) -(0,260)
    cur->props.pulse_source.v_low = 0; cur->props.pulse_source.v_high = 5; cur->props.pulse_source.delay = 0.050; cur->props.pulse_source.pulse_width = 0.300; cur->props.pulse_source.period = 0.600;
    Component *g1 = add_comp(circuit, COMP_GROUND, x, y + 280, 0);
    Component *and1 = add_comp(circuit, COMP_AND_GATE, x + 120, y + 40, 0);      // A(80,20) B(80,60) OUT(160,40)
    Component *rt = add_comp(circuit, COMP_RESISTOR, x + 220, y + 40, 0);        // (180,40)-(260,40)
    rt->props.resistor.resistance = 10e3;
    Component *ct = add_comp(circuit, COMP_CAPACITOR, x + 260, y + 80, 90);      // (260,40)-(260,120)
    ct->props.capacitor.capacitance = 15e-6;
    Component *gc = add_comp(circuit, COMP_GROUND, x + 260, y + 140, 0);
    int plus = TN(x + 360, y + 80), ctop = TN(x + 260, y + 40), c1 = TN(x + 300, y + 40), c2 = TN(x + 300, y + 80);
    TW(ctop, c1); TW(c1, c2); TW(c2, plus);
    Component *u = comparator_with_ref(circuit, x + 400, y + 60, 3.16, plus);   // -(360,40) +(360,80) out(440,60), load at (480,60..140)
    Component *and2 = add_comp(circuit, COMP_AND_GATE, x + 600, y + 70, 0);      // A(560,50) B(560,90) OUT(640,70)
    Component *rl = add_comp(circuit, COMP_RESISTOR, x + 700, y + 110, 90);      // (700,70)-(700,150)
    rl->props.resistor.resistance = 100e3;
    Component *gl = add_comp(circuit, COMP_GROUND, x + 700, y + 170, 0);
    add_label(circuit, x + 720, y + 60, "BFT");
    add_label(circuit, x + 20, y + 310, "TRIP pulse above, breaker current below");
    // wiring
    int tp = TN(x, y + 20), ga = TN(x + 80, y + 20); TW(tp, ga);
    int cp = TN(x, y + 180), b1 = TN(x + 60, y + 180), b2 = TN(x + 60, y + 60), gb = TN(x + 80, y + 60); TW(cp, b1); TW(b1, b2); TW(b2, gb);
    int o1 = TN(x + 160, y + 40), rl0 = TN(x + 180, y + 40); TW(o1, rl0);
    trip->node_ids[0] = tp; cur->node_ids[0] = cp;
    connect_terminals(circuit, trip, 1, g0, 0);
    connect_terminals(circuit, cur, 1, g1, 0);
    and1->node_ids[0] = ga; and1->node_ids[1] = gb; and1->node_ids[2] = o1;
    rt->node_ids[0] = rl0; rt->node_ids[1] = ctop; ct->node_ids[0] = ctop;
    connect_terminals(circuit, ct, 1, gc, 0);
    int uo = TN(x + 440, y + 60), j1 = TN(x + 520, y + 60), j2 = TN(x + 520, y + 50), a2a = TN(x + 560, y + 50);
    TW(uo, j1); TW(j1, j2); TW(j2, a2a);
    int k1 = TN(x + 540, y + 180), k2 = TN(x + 540, y + 90), a2b = TN(x + 560, y + 90);
    TW(b1, k1); TW(k1, k2); TW(k2, a2b);
    (void)u;
    int bft = TN(x + 640, y + 70), lt = TN(x + 700, y + 70); TW(bft, lt);
    and2->node_ids[0] = a2a; and2->node_ids[1] = a2b; and2->node_ids[2] = bft;
    rl->node_ids[0] = lt;
    connect_terminals(circuit, rl, 1, gl, 0);
    return 17;
}

// 5.6: 200 mi 345 kV pi line loaded at SIL (283 ohm); close SW to add a second 283 ohm -> 2 x SIL
static int place_sil_loading(Circuit *circuit, float x, float y) {
    Component *v = ac_source(circuit, x, y, 281700.0); if (!v) return 0;
    Component *tl = add_tline(circuit, x + 130, y + 20, 0, 200.0, 0.06, 0.60, 7.5, 2);   // (90,20)-(170,20)
    Component *ld = add_comp(circuit, COMP_RESISTOR, x + 280, y + 60, 90);       // (280,20)-(280,100)
    ld->props.resistor.resistance = 283.0;
    Component *gl = add_comp(circuit, COMP_GROUND, x + 280, y + 120, 0);
    Component *sw = add_comp(circuit, COMP_SPST_SWITCH, x + 380, y + 60, 90);    // (380,20)-(380,100)
    sw->props.switch_spst.closed = false;
    Component *l2 = add_comp(circuit, COMP_RESISTOR, x + 380, y + 140, 90);      // (380,100)-(380,180)
    l2->props.resistor.resistance = 283.0;
    Component *g2 = add_comp(circuit, COMP_GROUND, x + 380, y + 200, 0);
    int sp = TN(x, y + 20), tll = TN(x + 90, y + 20), tlr = TN(x + 170, y + 20), lt = TN(x + 280, y + 20), swt = TN(x + 380, y + 20), swb = TN(x + 380, y + 100);
    TW(sp, tll); TW(tlr, lt); TW(lt, swt);
    v->node_ids[0] = sp; tl->node_ids[0] = tll; tl->node_ids[1] = tlr; ld->node_ids[0] = lt; sw->node_ids[0] = swt; sw->node_ids[1] = swb; l2->node_ids[0] = swb;
    connect_terminals(circuit, ld, 1, gl, 0);
    connect_terminals(circuit, l2, 1, g2, 0);
    return 8;
}

// 5.5: two 100 mi pi sections with a 50 % series capacitor in the middle, 2 x SIL load; SW bypasses the cap
static int place_series_comp(Circuit *circuit, float x, float y) {
    Component *v = ac_source(circuit, x, y, 281700.0); if (!v) return 0;
    Component *t1 = add_tline(circuit, x + 130, y + 20, 0, 100.0, 0.06, 0.60, 7.5, 2);   // (90,20)-(170,20)
    Component *c = add_comp(circuit, COMP_CAPACITOR, x + 250, y + 20, 0);        // (210,20)-(290,20)
    c->props.capacitor.capacitance = 4.4210e-05;
    Component *sw = add_comp(circuit, COMP_SPST_SWITCH, x + 250, y - 40, 0);     // bypass (210,-40)-(290,-40)
    sw->props.switch_spst.closed = false;
    Component *t2 = add_tline(circuit, x + 370, y + 20, 0, 100.0, 0.06, 0.60, 7.5, 2);   // (330,20)-(410,20)
    Component *ld = add_comp(circuit, COMP_RESISTOR, x + 480, y + 60, 90);       // (480,20)-(480,100)
    ld->props.resistor.resistance = 141.5;
    Component *gl = add_comp(circuit, COMP_GROUND, x + 480, y + 120, 0);
    int sp = TN(x, y + 20), a = TN(x + 90, y + 20), b = TN(x + 170, y + 20), cl = TN(x + 210, y + 20), cr = TN(x + 290, y + 20), d = TN(x + 330, y + 20), e = TN(x + 410, y + 20), lt = TN(x + 480, y + 20);
    int swl = TN(x + 210, y - 40), swr = TN(x + 290, y - 40);
    TW(sp, a); TW(b, cl); TW(cr, d); TW(e, lt); TW(cl, swl); TW(cr, swr);
    v->node_ids[0] = sp; t1->node_ids[0] = a; t1->node_ids[1] = b; c->node_ids[0] = cl; c->node_ids[1] = cr;
    sw->node_ids[0] = swl; sw->node_ids[1] = swr; t2->node_ids[0] = d; t2->node_ids[1] = e; ld->node_ids[0] = lt;
    connect_terminals(circuit, ld, 1, gl, 0);
    return 8;
}

// AEP 765 kV: 300 mi six-conductor bundle (0.02 + j0.53 ohm/mi, 8.5 uS/mi) at SIL (250 ohm, ~2300 MW)
static int place_hv_765_line(Circuit *circuit, float x, float y) {
    Component *v = ac_source(circuit, x, y, 624600.0); if (!v) return 0;
    chain_line_load(circuit, x, y, v, 300.0, 0.02, 0.53, 8.5, 2, 250.0, NULL, NULL);
    return 5;
}
#undef TN
#undef TW


// ---------------------------------------------------------------------------------------
// Three-phase examples: three AC sources at 0 / -120 / +120 degrees, one row per phase.
// ---------------------------------------------------------------------------------------
#define TN(cx, cy) circuit_find_or_create_node(circuit, (cx), (cy), 5.0f)
#define TW(a_, b_) circuit_add_wire(circuit, (a_), (b_))
static Component *ph_source(Circuit *circuit, float x, float y, double vpk, double deg) {
    Component *v = ac_source(circuit, x, y, vpk);
    if (v) v->props.ac_voltage.phase = deg;
    return v;
}
// rows at y, y+140, y+280: source -> series R -> load R -> neutral bus at x+300 -> R_n -> ground
static int place_3ph_y(Circuit *circuit, float x, float y, const double *loads) {
    static const double deg[3] = { 0, -120, 120 };
    int bus_prev = -1;
    for (int k = 0; k < 3; k++) {
        float ry = y + k * 140;
        Component *v = ph_source(circuit, x, ry, 392.0, deg[k]); if (!v) return 0;
        Component *rl = add_comp(circuit, COMP_RESISTOR, x + 100, ry + 20, 0);   // (60,20)-(140,20)
        rl->props.resistor.resistance = 0.5;
        Component *ld = add_comp(circuit, COMP_RESISTOR, x + 220, ry + 20, 0);   // (180,20)-(260,20)
        ld->props.resistor.resistance = loads[k];
        int sp = TN(x, ry + 20), a = TN(x + 60, ry + 20), b = TN(x + 140, ry + 20), c = TN(x + 180, ry + 20), d = TN(x + 260, ry + 20), bus = TN(x + 300, ry + 20);
        TW(sp, a); TW(b, c); TW(d, bus);
        if (bus_prev >= 0) TW(bus_prev, bus);
        bus_prev = bus;
        v->node_ids[0] = sp; rl->node_ids[0] = a; rl->node_ids[1] = b; ld->node_ids[0] = c; ld->node_ids[1] = d;
    }
    Component *rn = add_comp(circuit, COMP_RESISTOR, x + 300, y + 340, 90);     // (300,300)-(300,380)
    rn->props.resistor.resistance = 1.0;
    Component *gn = add_comp(circuit, COMP_GROUND, x + 300, y + 400, 0);
    rn->node_ids[0] = bus_prev;
    connect_terminals(circuit, rn, 1, gn, 0);
    add_label(circuit, x + 370, y + 330, "neutral (1 ohm to ground)");
    return 11;
}
static int place_3ph_y_balanced(Circuit *circuit, float x, float y) {
    static const double loads[3] = { 10.0, 10.0, 10.0 };
    return place_3ph_y(circuit, x, y, loads);
}
static int place_3ph_unbalanced(Circuit *circuit, float x, float y) {
    static const double loads[3] = { 10.0, 20.0, 40.0 };
    return place_3ph_y(circuit, x, y, loads);
}
// three per-phase 345 kV lines (100 mi, R-L) into 198.4 ohm loads, neutral through 1 ohm
static int place_3ph_345_line(Circuit *circuit, float x, float y) {
    static const double deg[3] = { 0, -120, 120 };
    int bus_prev = -1;
    for (int k = 0; k < 3; k++) {
        float ry = y + k * 140;
        Component *v = ph_source(circuit, x, ry, 281700.0, deg[k]); if (!v) return 0;
        Component *tl = add_tline(circuit, x + 130, ry + 20, 0, 100.0, 0.06, 0.55, 8.0, 1);   // (90,20)-(170,20)
        /* at x+240, where its wires end. It sat at x+280, pins at 240 and 320, while the nodes
           it was given are at 200 and 280: the line's wire stopped 40 px short of anything and
           the bus wire started inside the resistor body - six loose ends, one per phase end. */
        Component *ld = add_comp(circuit, COMP_RESISTOR, x + 240, ry + 20, 0);   // (200,20)-(280,20)
        ld->props.resistor.resistance = 198.4;
        int sp = TN(x, ry + 20), a = TN(x + 90, ry + 20), b = TN(x + 170, ry + 20), c = TN(x + 200, ry + 20), d = TN(x + 280, ry + 20), bus = TN(x + 320, ry + 20);
        TW(sp, a); TW(b, c); TW(d, bus);
        if (bus_prev >= 0) TW(bus_prev, bus);
        bus_prev = bus;
        v->node_ids[0] = sp; tl->node_ids[0] = a; tl->node_ids[1] = b; ld->node_ids[0] = c; ld->node_ids[1] = d;
    }
    Component *rn = add_comp(circuit, COMP_RESISTOR, x + 320, y + 340, 90);
    rn->props.resistor.resistance = 1.0;
    Component *gn = add_comp(circuit, COMP_GROUND, x + 320, y + 400, 0);
    rn->node_ids[0] = bus_prev;
    connect_terminals(circuit, rn, 1, gn, 0);
    return 11;
}
// six-pulse bridge: phase columns at x+100/200/300, plus bus y=0, minus bus y=260 (neutral grounded)
static int place_3ph_rectifier(Circuit *circuit, float x, float y) {
    static const double deg[3] = { 0, -120, 120 };
    int plus_prev = -1, minus_prev = -1;
    for (int k = 0; k < 3; k++) {
        float cx = x + 100 + k * 180;
        Component *du = add_comp(circuit, COMP_DIODE, cx, y + 60, 270);          // A (cx,100) K (cx,20)
        Component *v = add_comp(circuit, COMP_AC_VOLTAGE, cx, y + 160, 0);       // +(cx,120) -(cx,200)
        if (!v) return 0;
        v->props.ac_voltage.amplitude = 170.0; v->props.ac_voltage.frequency = 60.0; v->props.ac_voltage.phase = deg[k];
        Component *g = add_comp(circuit, COMP_GROUND, cx, y + 220, 0);
        Component *dl = add_comp(circuit, COMP_DIODE, cx + 40, y + 180, 270);    // K (cx+40,140) A (cx+40,220)
        /* 294 V from line to line at the peak, and an amp each: rectifiers. */
        rectifier(du);
        rectifier(dl);
        int kt = TN(cx, y + 20), plus = TN(cx, y), an = TN(cx, y + 100), vp = TN(cx, y + 120);
        TW(kt, plus); TW(an, vp);
        int j = TN(cx + 40, y + 120), kl = TN(cx + 40, y + 140), al = TN(cx + 40, y + 220), minus = TN(cx + 40, y + 260);
        TW(vp, j); TW(j, kl); TW(al, minus);
        if (plus_prev >= 0) TW(plus_prev, plus);
        if (minus_prev >= 0) TW(minus_prev, minus);
        plus_prev = plus; minus_prev = minus;
        du->node_ids[0] = an; du->node_ids[1] = kt; v->node_ids[0] = vp; dl->node_ids[0] = al; dl->node_ids[1] = kl;
        connect_terminals(circuit, v, 1, g, 0);
    }
    Component *ld = add_comp(circuit, COMP_RESISTOR, x + 600, y + 130, 90);     // (600,90)-(600,170)
    ld->props.resistor.resistance = 100.0;
    int p1 = TN(x + 600, y), p2 = TN(x + 600, y + 90), m1 = TN(x + 600, y + 260), m2 = TN(x + 600, y + 170);
    TW(plus_prev, p1); TW(p1, p2); TW(minus_prev, m1); TW(m1, m2);
    ld->node_ids[0] = p2; ld->node_ids[1] = m2;
    add_label(circuit, x + 614, y + 150, "load, V+ to V-");
    return 13;
}
#undef TN
#undef TW


// ---------------------------------------------------------------------------------------
// Sedra & Smith ch. 18 signal generators (docs/RESEARCH_OSCILLATORS.md). Bistables use the
// finite-gain saturating op-amp (ideal = virtual short would not work with positive feedback).
// ---------------------------------------------------------------------------------------
#define TN(cx, cy) circuit_find_or_create_node(circuit, (cx), (cy), 5.0f)
#define TW(a_, b_) circuit_add_wire(circuit, (a_), (b_))
static Component *sat_opamp(Circuit *circuit, float x, float y) {
    Component *u = add_comp(circuit, COMP_OPAMP, x, y, 0);
    /* Open-loop / comparator use: finite gain (1e5, not a virtual short) and hard rails.
       `ideal` stays true so the part keeps the algebraic model: these templates are about
       saturation and switching thresholds, not about a 741's GBW and slew rate. The
       Ideal vs Real Op-Amp template is where the dynamic model is the point. */
    u->props.opamp.ideal = true; u->props.opamp.gain = 1e5;
    return u;
}
// ground the op-amp terminal at (tx,ty) via a wire to (gx,ty) and a ground symbol there
static void gnd_at(Circuit *circuit, int node, float gx, float gy) {
    Component *g = add_comp(circuit, COMP_GROUND, gx, gy + 20, 0);
    int gt = TN(gx, gy);
    if (gt != node) TW(node, gt);
    g->node_ids[0] = gt;
}

// 18.4: inverting bistable, R1 = R2 = 10k -> thresholds +/- 7.5 V, driven by a 10 V 100 Hz triangle
static int place_schmitt_bistable(Circuit *circuit, float x, float y) {
    Component *v = add_comp(circuit, COMP_TRIANGLE_WAVE, x, y + 60, 0);         // +(0,20) -(0,100)
    if (!v) return 0;
    v->props.triangle_wave.amplitude = 10.0; v->props.triangle_wave.frequency = 100.0;
    Component *g0 = add_comp(circuit, COMP_GROUND, x, y + 140, 0);
    Component *u = sat_opamp(circuit, x + 200, y + 40);                          // -(160,20) +(160,60) out(240,40)
    Component *r1 = add_comp(circuit, COMP_RESISTOR, x + 220, y + 100, 0);       // (180,100)-(260,100) out -> +
    r1->props.resistor.resistance = 10e3;
    Component *r2 = add_comp(circuit, COMP_RESISTOR, x + 120, y + 100, 90);      // (120,60)-(120,140) + -> gnd
    r2->props.resistor.resistance = 10e3;
    Component *g2 = add_comp(circuit, COMP_GROUND, x + 120, y + 160, 0);
    Component *rl = add_comp(circuit, COMP_RESISTOR, x + 320, y + 80, 90);       // (320,40)-(320,120) load
    rl->props.resistor.resistance = 100e3;
    Component *gl = add_comp(circuit, COMP_GROUND, x + 320, y + 140, 0);
    int in = TN(x, y + 20), minus = TN(x + 160, y + 20); TW(in, minus);
    int out = TN(x + 240, y + 40), o1 = TN(x + 280, y + 40), o2 = TN(x + 280, y + 100), r1r = TN(x + 260, y + 100), r1l = TN(x + 180, y + 100), p1 = TN(x + 160, y + 100), plus = TN(x + 160, y + 60), r2t = TN(x + 120, y + 60);
    TW(out, o1); TW(o1, o2); TW(o2, r1r); TW(r1l, p1); TW(p1, plus); TW(plus, r2t);
    int lt = TN(x + 320, y + 40); TW(o1, lt);
    v->node_ids[0] = in; u->node_ids[0] = minus; u->node_ids[1] = plus; u->node_ids[2] = out;
    r1->node_ids[0] = r1l; r1->node_ids[1] = r1r; r2->node_ids[0] = r2t; rl->node_ids[0] = lt;
    connect_terminals(circuit, v, 1, g0, 0);
    connect_terminals(circuit, r2, 1, g2, 0);
    connect_terminals(circuit, rl, 1, gl, 0);
    return 9;
}

// 18.5.2: non-inverting bistable (R1 10k, R2 20k) + inverting integrator (R 10k, C 10 nF): f = R2/(4 R C R1) = 5 kHz
// returns the integrator output node; *u2_out receives the integrator output node id
static int place_tri_square_core(Circuit *circuit, float x, float y, int *tri_node) {
    Component *u1 = sat_opamp(circuit, x + 200, y + 40);                         // -(160,20) +(160,60) out(240,40)
    if (!u1) return 0;
    Component *kick = add_comp(circuit, COMP_PULSE_SOURCE, x + 100, y + 20, 90); // rot 90: +(140,20) -(60,20)
    kick->props.pulse_source.v_low = 0; kick->props.pulse_source.v_high = 0.5; kick->props.pulse_source.pulse_width = 50e-6; kick->props.pulse_source.period = 100.0;
    Component *gk = add_comp(circuit, COMP_GROUND, x + 20, y + 40, 0);          // terminal (20,20): clear of the pulse body
    Component *r1 = add_comp(circuit, COMP_RESISTOR, x + 100, y + 60, 0);        // (60,60)-(140,60) tri -> +
    r1->props.resistor.resistance = 10e3;
    Component *r2 = add_comp(circuit, COMP_RESISTOR, x + 220, y + 120, 0);       // (180,120)-(260,120) out -> +
    r2->props.resistor.resistance = 20e3;
    Component *r = add_comp(circuit, COMP_RESISTOR, x + 320, y + 120, 0);        // (280,120)-(360,120) out -> integ -
    r->props.resistor.resistance = 10e3;
    Component *u2 = sat_opamp(circuit, x + 400, y + 140);                        // -(360,120) +(360,160) out(440,140); finite gain integrates fine
    Component *c = add_comp(circuit, COMP_CAPACITOR, x + 420, y + 60, 0);        // (380,60)-(460,60)
    c->props.capacitor.capacitance = 10e-9;
    Component *g2 = add_comp(circuit, COMP_GROUND, x + 340, y + 180, 0);         // integrator + at (360,160) -> (340,160)
    int minus1 = TN(x + 160, y + 20), kp = TN(x + 140, y + 20), kn = TN(x + 60, y + 20);
    TW(kp, minus1);
    kick->node_ids[0] = kp; kick->node_ids[1] = kn;
    { int gkn = TN(x + 20, y + 20); TW(kn, gkn); gk->node_ids[0] = gkn; }
    int plus1 = TN(x + 160, y + 60), r1r = TN(x + 140, y + 60), r1l = TN(x + 60, y + 60);
    TW(r1r, plus1);
    int out1 = TN(x + 240, y + 40), o1 = TN(x + 280, y + 40), o2 = TN(x + 280, y + 120), r2r = TN(x + 260, y + 120), r2l = TN(x + 180, y + 120), p2 = TN(x + 160, y + 120);
    TW(out1, o1); TW(o1, o2); TW(o2, r2r); TW(r2l, p2); TW(p2, plus1);
    int minus2 = TN(x + 360, y + 120);
    int cl = TN(x + 380, y + 60), c1 = TN(x + 360, y + 60), cr = TN(x + 460, y + 60), c2 = TN(x + 480, y + 60), out2 = TN(x + 440, y + 140), o3 = TN(x + 480, y + 140);
    TW(cl, c1); TW(c1, minus2); TW(cr, c2); TW(c2, o3); TW(out2, o3);
    int plus2 = TN(x + 360, y + 160), g2t = TN(x + 340, y + 160); TW(plus2, g2t); g2->node_ids[0] = g2t;
    int f1 = TN(x + 480, y + 220), f2 = TN(x + 60, y + 220); TW(o3, f1); TW(f1, f2); TW(f2, r1l);
    u1->node_ids[0] = minus1; u1->node_ids[1] = plus1; u1->node_ids[2] = out1;
    r1->node_ids[0] = r1l; r1->node_ids[1] = r1r; r2->node_ids[0] = r2l; r2->node_ids[1] = r2r; r->node_ids[0] = o2; r->node_ids[1] = minus2;
    u2->node_ids[0] = minus2; u2->node_ids[1] = plus2; u2->node_ids[2] = out2; c->node_ids[0] = cl; c->node_ids[1] = cr;
    *tri_node = o3;
    return 10;
}
static int place_tri_square_gen(Circuit *circuit, float x, float y) {
    int tri; int n = place_tri_square_core(circuit, x, y, &tri);
    if (!n) return 0;
    return n;
}
// 18.8.2: + R_in 10k and a 3-breakpoint diode shaper (22k to +/-2.0 V, 5.6k to +/-3.7 V)
static int place_function_gen(Circuit *circuit, float x, float y) {
    int tri; int n = place_tri_square_core(circuit, x, y, &tri);
    if (!n) return 0;
    Component *rin = add_comp(circuit, COMP_RESISTOR, x + 540, y + 140, 0);      // (500,140)-(580,140)
    rin->props.resistor.resistance = 10e3;
    int o3 = TN(x + 480, y + 140), ril = TN(x + 500, y + 140), sn = TN(x + 580, y + 140), s2 = TN(x + 600, y + 140);
    TW(o3, ril); TW(sn, s2);
    rin->node_ids[0] = ril; rin->node_ids[1] = sn;
    struct { double r, vb; int neg; } br[4] = { {22e3, 2.0, 0}, {5.6e3, 3.7, 0}, {22e3, -2.0, 1}, {5.6e3, -3.7, 1} };
    int prev = s2;
    for (int k = 0; k < 4; k++) {
        /* 80 px columns, not 60: each branch's bias source carries a voltage label ("3.7V")
           drawn beside its circle, and at 60 px it was drawn across the neighbouring source. */
        float bx = x + 600 + k * 80;
        int top = TN(bx, y + 140);
        if (k) TW(prev, top);
        prev = top;
        Component *rb = add_comp(circuit, COMP_RESISTOR, bx, y + 180, 90);      // (bx,140)-(bx,220)
        rb->props.resistor.resistance = br[k].r;
        Component *d = add_comp(circuit, COMP_DIODE, bx, y + 260, br[k].neg ? 270 : 90);   // 90: A top (bx,220) K bottom (bx,300); 270: K top, A bottom
        Component *vb = add_comp(circuit, COMP_DC_VOLTAGE, bx, y + 340, 0);      // +(bx,300) -(bx,380)
        vb->props.dc_voltage.voltage = br[k].vb;
        Component *g = add_comp(circuit, COMP_GROUND, bx, y + 400, 0);
        int mid = TN(bx, y + 220), bot = TN(bx, y + 300);
        rb->node_ids[0] = top; rb->node_ids[1] = mid;
        if (br[k].neg) { d->node_ids[1] = mid; d->node_ids[0] = bot; } else { d->node_ids[0] = mid; d->node_ids[1] = bot; }
        vb->node_ids[0] = bot;
        connect_terminals(circuit, vb, 1, g, 0);
    }
    add_label(circuit, x + 590, y + 110, "sine out");
    return n + 13;
}

// 18.3.1: common-source Colpitts, L 100 uH, C1 = C2 = 1 nF -> f = 1/(2 pi sqrt(L C1C2/(C1+C2))) = 712 kHz
static int place_lc_core(Circuit *circuit, float x, float y, int hartley, double cc_val) {
    Component *vdd = add_comp(circuit, COMP_DC_VOLTAGE, x + 100, y - 80, 0);    // +(100,-120) -(100,-40)
    if (!vdd) return 0;
    vdd->props.dc_voltage.voltage = 12.0;
    Component *gv = add_comp(circuit, COMP_GROUND, x + 100, y - 20, 0);
    Component *m = add_comp(circuit, COMP_NMOS, x + 200, y + 100, 0);           // G(180,100) D(220,80) S(220,120)
    Component *gs = add_comp(circuit, COMP_GROUND, x + 220, y + 140, 0);
    Component *rfc = add_comp(circuit, COMP_INDUCTOR, x + 220, y, 90);           // (220,-40)-(220,40): RFC, or L1 of the Hartley (tap = Vdd = AC ground)
    rfc->props.inductor.inductance = hartley ? 50e-6 : 1e-3;
    // tank: Colpitts = C1 (drain-gnd), L (series), C2 (gate-gnd); Hartley = L1, C, L2 (gate side via 10 nF)
    Component *c1 = NULL, *g1 = NULL;
    if (!hartley) {
        c1 = add_comp(circuit, COMP_CAPACITOR, x + 300, y + 80, 90);             // (300,40)-(300,120)
        c1->props.capacitor.capacitance = 1e-9;
        g1 = add_comp(circuit, COMP_GROUND, x + 300, y + 140, 0);
    }
    Component *l = add_comp(circuit, hartley ? COMP_CAPACITOR : COMP_INDUCTOR, x + 360, y + 40, 0);      // (320,40)-(400,40)
    if (hartley) l->props.capacitor.capacitance = 1e-9; else l->props.inductor.inductance = 100e-6;
    Component *cc = add_comp(circuit, COMP_CAPACITOR, x + 440, y + 40, 0);       // (400,40)-(480,40)
    cc->props.capacitor.capacitance = cc_val;
    Component *c2 = add_comp(circuit, hartley ? COMP_INDUCTOR : COMP_CAPACITOR, x + 100, y + 140, 90);   // (100,100)-(100,180)
    if (hartley) c2->props.inductor.inductance = 50e-6; else c2->props.capacitor.capacitance = 1e-9;
    Component *kick = add_comp(circuit, COMP_PULSE_SOURCE, x + 100, y + 220, 0); // +(100,180) -(100,260)
    kick->props.pulse_source.v_low = 0; kick->props.pulse_source.v_high = 0.3; kick->props.pulse_source.pulse_width = 50e-9; kick->props.pulse_source.period = 100.0;
    Component *gk = add_comp(circuit, COMP_GROUND, x + 100, y + 280, 0);
    Component *rt = add_comp(circuit, COMP_RESISTOR, x + 60, y - 80, 90);        // (60,-120)-(60,-40)
    rt->props.resistor.resistance = 1e6;
    Component *rb = add_comp(circuit, COMP_RESISTOR, x + 60, y + 140, 90);       // (60,100)-(60,180)
    rb->props.resistor.resistance = 1e6;
    Component *gb = add_comp(circuit, COMP_GROUND, x + 60, y + 200, 0);
    int vp = TN(x + 100, y - 120), rt0 = TN(x + 60, y - 120), rail = TN(x + 220, y - 120), rfct = TN(x + 220, y - 40);
    TW(vp, rt0); TW(vp, rail); TW(rail, rfct);
    int rfcb = TN(x + 220, y + 40), d = TN(x + 220, y + 80), tank = TN(x + 300, y + 40), lt = TN(x + 320, y + 40);
    TW(rfcb, d); TW(rfcb, tank); TW(tank, lt);
    int lr = TN(x + 400, y + 40), ccr = TN(x + 480, y + 40), f1 = TN(x + 480, y + 180), f2 = TN(x + 160, y + 180), f3 = TN(x + 160, y + 100), gate = TN(x + 180, y + 100), gn = TN(x + 100, y + 100), rb0 = TN(x + 60, y + 100), rt1 = TN(x + 60, y - 40);
    TW(ccr, f1); TW(f1, f2); TW(f2, f3); TW(f3, gate);
    if (hartley) {
        // gate node -> 10 nF -> L2 top (gn): keeps the 6 V bias off the inductor; bias joins the gate at (60,20)
        Component *cg = add_comp(circuit, COMP_CAPACITOR, x + 100, y + 60, 90);  // (100,20)-(100,100)
        cg->props.capacitor.capacitance = 10e-9;
        int cgt = TN(x + 100, y + 20), b1 = TN(x + 160, y + 20), mid = TN(x + 60, y + 20);
        TW(f3, b1); TW(b1, cgt); TW(rt1, mid); TW(mid, rb0); TW(mid, cgt);
        cg->node_ids[0] = cgt; cg->node_ids[1] = gn;
    } else {
        TW(f3, gn); TW(gn, rb0); TW(rt1, rb0);
    }
    vdd->node_ids[0] = vp; rt->node_ids[0] = rt0; rt->node_ids[1] = rt1; rfc->node_ids[0] = rfct; rfc->node_ids[1] = rfcb;
    m->node_ids[0] = gate; m->node_ids[1] = d; if (c1) c1->node_ids[0] = tank; l->node_ids[0] = lt; l->node_ids[1] = lr; cc->node_ids[0] = lr; cc->node_ids[1] = ccr;
    c2->node_ids[0] = gn; rb->node_ids[0] = rb0;
    int c2b = TN(x + 100, y + 180); c2->node_ids[1] = c2b; kick->node_ids[0] = c2b;
    connect_terminals(circuit, vdd, 1, gv, 0);
    connect_terminals(circuit, m, 2, gs, 0);
    if (c1) connect_terminals(circuit, c1, 1, g1, 0);
    connect_terminals(circuit, kick, 1, gk, 0);
    connect_terminals(circuit, rb, 1, gb, 0);
    return 15;
}
static int place_colpitts(Circuit *circuit, float x, float y) {
    return place_lc_core(circuit, x, y, 0, 10e-9);
}
static int place_hartley(Circuit *circuit, float x, float y) {
    return place_lc_core(circuit, x, y, 1, 220e-9);
}
static int place_clapp(Circuit *circuit, float x, float y) {
    return place_lc_core(circuit, x, y, 0, 100e-12);
}

// Pierce with a "teaching crystal": Ls 100 mH, Cs 25.33 pF (f_s = 100.0 kHz), Rs 200 (Q ~ 314), Cp 1 nF;
// inverting op-amp stage (gain -100) + 100 ohm drive R + C2 / crystal / C1 pi network. f = f_s (1 + Cs/(2(Cp + C_L))) = 100.63 kHz
static int place_pierce(Circuit *circuit, float x, float y);
static int place_pierce(Circuit *circuit, float x, float y) {
    Component *u = sat_opamp(circuit, x + 200, y + 40);                          // -(160,20) +(160,60) out(240,40)
    if (!u) return 0;
    Component *r1 = add_comp(circuit, COMP_RESISTOR, x + 100, y + 20, 0);        // (60,20)-(140,20)
    r1->props.resistor.resistance = 22e3;                                     // 100k, not 10k: at 100 kHz a 10k input would load the pi network down below unity loop gain
    Component *r2 = add_comp(circuit, COMP_RESISTOR, x + 200, y - 40, 0);        // (160,-40)-(240,-40)
    r2->props.resistor.resistance = 10e6;                                      // gain -100, well past the network's loss
    Component *gp = add_comp(circuit, COMP_GROUND, x + 140, y + 80, 0);         // + input grounded at (140,60)
    Component *ro = add_comp(circuit, COMP_RESISTOR, x + 320, y + 40, 0);        // (280,40)-(360,40): output R (with C3: the extra pole a real inverter has)
    ro->props.resistor.resistance = 220.0;
    Component *c3 = add_comp(circuit, COMP_CAPACITOR, x + 360, y + 80, 90);      // (360,40)-(360,120)
    c3->props.capacitor.capacitance = 100e-12;                                 // just the inverter's own output capacitance - 2.2 nF here was a 72 kHz pole sitting on top of the crystal
    Component *g3 = add_comp(circuit, COMP_GROUND, x + 360, y + 140, 0);
    Component *rd = add_comp(circuit, COMP_RESISTOR, x + 400, y + 40, 0);        // (360,40)-(440,40)
    rd->props.resistor.resistance = 100.0;
    Component *c2 = add_comp(circuit, COMP_CAPACITOR, x + 440, y + 80, 90);      // (440,40)-(440,120)
    c2->props.capacitor.capacitance = 4.7e-9;                                 // C2 of the pi network: with C1 the pair sets the load capacitance the crystal is pulled by
    Component *kick = add_comp(circuit, COMP_PULSE_SOURCE, x + 440, y + 160, 0); // +(440,120) -(440,200): start-up kick under C2
    kick->props.pulse_source.v_low = 0; kick->props.pulse_source.v_high = 0.5; kick->props.pulse_source.pulse_width = 2e-6; kick->props.pulse_source.period = 100.0;
    Component *gk = add_comp(circuit, COMP_GROUND, x + 440, y + 220, 0);
    /* One crystal, not four parts pretending to be one: the component integrates its motional
       arm trapezoidally, which is what keeps a Q of 314 alive at these time steps. */
    Component *xtal = add_comp(circuit, COMP_CRYSTAL, x + 580, y + 40, 0);       // (540,40)-(620,40)
    xtal->props.crystal.ls = 100e-3;
    xtal->props.crystal.cs = 2.5330e-11;    /* fs = 100.0 kHz */
    xtal->props.crystal.rs = 200.0;         /* Q = 2 pi fs Ls / Rs = 314 */
    xtal->props.crystal.cp = 33e-12;        /* holder capacitance. This one matters: at 1 nF it shunts
                                               the motional arm hard enough that the loop locks onto the
                                               parallel resonance instead, or dies - which is exactly the
                                               reason a data sheet gives you C0 and a maximum load. */
    xtal->props.crystal.ideal = false;
    Component *c1 = add_comp(circuit, COMP_CAPACITOR, x + 780, y + 80, 90);      // (780,40)-(780,120)
    c1->props.capacitor.capacitance = 4.7e-9;                                 // C1 of the pi network
    Component *g1 = add_comp(circuit, COMP_GROUND, x + 780, y + 140, 0);
    int minus = TN(x + 160, y + 20), r1r = TN(x + 140, y + 20), r1l = TN(x + 60, y + 20), plus = TN(x + 160, y + 60), gpt = TN(x + 140, y + 60);
    TW(r1r, minus); TW(plus, gpt); gp->node_ids[0] = gpt;
    int out = TN(x + 240, y + 40), o1 = TN(x + 280, y + 40), o2 = TN(x + 280, y - 40), r2r = TN(x + 240, y - 40), r2l = TN(x + 160, y - 40);
    TW(out, o1); TW(o1, o2); TW(o2, r2r); TW(r2l, minus);
    int n3 = TN(x + 360, y + 40), na = TN(x + 440, y + 40), lsl = TN(x + 460, y + 40), rsr = TN(x + 700, y + 40), nb = TN(x + 740, y + 40), c1t = TN(x + 780, y + 40);
    TW(na, lsl); TW(rsr, nb); TW(nb, c1t);
    int xl = TN(x + 540, y + 40), xr = TN(x + 620, y + 40);
    TW(lsl, xl); TW(xr, rsr);
    xtal->node_ids[0] = xl; xtal->node_ids[1] = xr;
    int f1 = TN(x + 740, y + 260), f2 = TN(x + 20, y + 260), f3 = TN(x + 20, y + 20);
    TW(nb, f1); TW(f1, f2); TW(f2, f3); TW(f3, r1l);
    u->node_ids[0] = minus; u->node_ids[1] = plus; u->node_ids[2] = out;
    r1->node_ids[0] = r1l; r1->node_ids[1] = r1r; r2->node_ids[0] = r2l; r2->node_ids[1] = r2r;
    ro->node_ids[0] = o1; ro->node_ids[1] = n3; c3->node_ids[0] = n3; rd->node_ids[0] = n3; rd->node_ids[1] = na; c2->node_ids[0] = na; int c2b = TN(x + 440, y + 120); c2->node_ids[1] = c2b; kick->node_ids[0] = c2b;
    c1->node_ids[0] = c1t;
    connect_terminals(circuit, c3, 1, g3, 0);
    connect_terminals(circuit, kick, 1, gk, 0);
    connect_terminals(circuit, c1, 1, g1, 0);
    return 14;
}

// ring oscillator: five inverters, each followed by R 1k / C 1 nF -> f ~ 1/(2 N 0.69 RC) ~ 145 kHz
static int place_ring_osc(Circuit *circuit, float x, float y) {
    int first_in = -1, prev = -1, kick_node = -1;
    for (int k = 0; k < 5; k++) {
        float gx = x + 100 + k * 160;
        Component *g = add_comp(circuit, COMP_NOT_GATE, gx, y + 20, 0);         // IN (gx-40,20) OUT (gx+40,20)
        if (!g) return 0;
        Component *r = add_comp(circuit, COMP_RESISTOR, gx + 80, y + 20, 0);     // (gx+40,20)-(gx+120,20)
        r->props.resistor.resistance = 1e3;
        Component *c = add_comp(circuit, COMP_CAPACITOR, gx + 120, y + 60, 90);  // (gx+120,20)-(gx+120,100)
        c->props.capacitor.capacitance = 1e-9;
        int in = TN(gx - 40, y + 20), out = TN(gx + 40, y + 20), nd = TN(gx + 120, y + 20);
        if (k == 0) first_in = in; else TW(prev, in);
        g->node_ids[0] = in; g->node_ids[1] = out; r->node_ids[0] = out; r->node_ids[1] = nd; c->node_ids[0] = nd;
        if (k == 0) {
            Component *kick = add_comp(circuit, COMP_PULSE_SOURCE, gx + 120, y + 140, 0);   // +(gx+120,100) -(gx+120,180)
            kick->props.pulse_source.v_low = 0; kick->props.pulse_source.v_high = 3.0; kick->props.pulse_source.pulse_width = 2e-6; kick->props.pulse_source.period = 100.0;
            Component *gk = add_comp(circuit, COMP_GROUND, gx + 120, y + 200, 0);
            kick_node = TN(gx + 120, y + 100); c->node_ids[1] = kick_node; kick->node_ids[0] = kick_node;
            connect_terminals(circuit, kick, 1, gk, 0);
        } else {
            Component *gc = add_comp(circuit, COMP_GROUND, gx + 120, y + 120, 0);
            connect_terminals(circuit, c, 1, gc, 0);
        }
        prev = nd;
    }
    int f1 = TN(x + 880, y + 20), f2 = TN(x + 880, y - 40), f3 = TN(x + 40, y - 40), f4 = TN(x + 40, y + 20);
    TW(prev, f1); TW(f1, f2); TW(f2, f3); TW(f3, f4); TW(f4, first_in);
    return 18;
}
#undef TN
#undef TW


// ---------------------------------------------------------------------------------------
// Textbook basics and transients (Agarwal & Lang ch. 3, 10, 12; Sedra & Smith app. D/E).
// ---------------------------------------------------------------------------------------
#define TN(cx, cy) circuit_find_or_create_node(circuit, (cx), (cy), 5.0f)
#define TW(a_, b_) circuit_add_wire(circuit, (a_), (b_))
static Component *square_source(Circuit *circuit, float x, float y, double f) {
    Component *v = add_comp(circuit, COMP_SQUARE_WAVE, x, y + 60, 0);            // +(0,20) -(0,100)
    if (!v) return NULL;
    v->props.square_wave.amplitude = 2.5; v->props.square_wave.offset = 2.5; v->props.square_wave.frequency = f; v->props.square_wave.duty = 0.5;
    Component *g = add_comp(circuit, COMP_GROUND, x, y + 140, 0);
    connect_terminals(circuit, v, 1, g, 0);
    return v;
}
// source(0,20) -> series part A (horizontal at x+60) -> series part B (x+160) -> node (x+220) -> shunt part (vertical) -> gnd
static int series_series_shunt(Circuit *circuit, float x, float y, Component *src, Component *a, Component *b, Component *sh) {
    /* bl and br are created only when there IS a middle part. TN() makes a node whether or not
       anything ends up using it, so declaring all six up front left two unused nodes at
       (120,20) and (200,20) - sitting in the middle of the single wire that spans 100 to 220
       when b is NULL. Two false junctions on a picture with nothing wrong in it, in the two
       step-response templates and anything else that passes NULL here. */
    int sp = TN(x, y + 20), al = TN(x + 20, y + 20), ar = TN(x + 100, y + 20), n = TN(x + 220, y + 20);
    TW(sp, al);
    if (b) {
        int bl = TN(x + 120, y + 20), br = TN(x + 200, y + 20);
        TW(ar, bl); TW(br, n);
        b->node_ids[0] = bl; b->node_ids[1] = br;
    } else {
        TW(ar, n);
    }
    src->node_ids[0] = sp; a->node_ids[0] = al; a->node_ids[1] = ar;
    sh->node_ids[0] = n;
    Component *g = add_comp(circuit, COMP_GROUND, x + 220, y + 120, 0);
    connect_terminals(circuit, sh, 1, g, 0);
    return n;
}

static int place_thevenin(Circuit *circuit, float x, float y) {
    Component *v = add_comp(circuit, COMP_DC_VOLTAGE, x, y + 60, 0); if (!v) return 0;   // +(0,20) -(0,100)
    v->props.dc_voltage.voltage = 10.0;
    Component *g0 = add_comp(circuit, COMP_GROUND, x, y + 140, 0);
    Component *r1 = add_comp(circuit, COMP_RESISTOR, x + 100, y + 60, 90);       // (100,20)-(100,100)
    r1->props.resistor.resistance = 2e3;
    Component *r2 = add_comp(circuit, COMP_RESISTOR, x + 100, y + 140, 90);      // (100,100)-(100,180)
    r2->props.resistor.resistance = 3e3;
    Component *g2 = add_comp(circuit, COMP_GROUND, x + 100, y + 200, 0);
    Component *r3 = add_comp(circuit, COMP_RESISTOR, x + 160, y + 100, 0);       // (120,100)-(200,100)
    r3->props.resistor.resistance = 1e3;
    Component *rl = add_comp(circuit, COMP_RESISTOR, x + 240, y + 140, 90);      // (240,100)-(240,180)
    rl->props.resistor.resistance = 2.2e3;
    Component *gl = add_comp(circuit, COMP_GROUND, x + 240, y + 200, 0);
    int sp = TN(x, y + 20), r1t = TN(x + 100, y + 20), tap = TN(x + 100, y + 100), r3l = TN(x + 120, y + 100), r3r = TN(x + 200, y + 100), lt = TN(x + 240, y + 100);
    TW(sp, r1t); TW(tap, r3l); TW(r3r, lt);
    v->node_ids[0] = sp; r1->node_ids[0] = r1t; r1->node_ids[1] = tap; r2->node_ids[0] = tap; r3->node_ids[0] = r3l; r3->node_ids[1] = r3r; rl->node_ids[0] = lt;
    connect_terminals(circuit, v, 1, g0, 0);
    connect_terminals(circuit, r2, 1, g2, 0);
    connect_terminals(circuit, rl, 1, gl, 0);
    return 8;
}

static int place_superposition(Circuit *circuit, float x, float y) {
    Component *v1 = add_comp(circuit, COMP_DC_VOLTAGE, x, y + 60, 0); if (!v1) return 0;
    v1->props.dc_voltage.voltage = 12.0;
    Component *g1 = add_comp(circuit, COMP_GROUND, x, y + 140, 0);
    Component *r1 = add_comp(circuit, COMP_RESISTOR, x + 80, y + 20, 0);         // (40,20)-(120,20)
    r1->props.resistor.resistance = 4e3;
    Component *r2 = add_comp(circuit, COMP_RESISTOR, x + 240, y + 20, 0);        // (200,20)-(280,20)
    r2->props.resistor.resistance = 4e3;
    Component *v2 = add_comp(circuit, COMP_DC_VOLTAGE, x + 320, y + 60, 0);      // +(320,20) -(320,100)
    v2->props.dc_voltage.voltage = 6.0;
    Component *g2 = add_comp(circuit, COMP_GROUND, x + 320, y + 140, 0);
    Component *r3 = add_comp(circuit, COMP_RESISTOR, x + 160, y + 60, 90);       // (160,20)-(160,100)
    r3->props.resistor.resistance = 4e3;
    Component *g3 = add_comp(circuit, COMP_GROUND, x + 160, y + 120, 0);
    Component *i1 = add_comp(circuit, COMP_DC_CURRENT, x + 120, y + 100, 180);   // rotated: -(120,60) top, +(120,140) bottom: injects into the node
    i1->props.dc_current.current = 1e-3;
    Component *g4 = add_comp(circuit, COMP_GROUND, x + 120, y + 160, 0);
    int sp = TN(x, y + 20), r1l = TN(x + 40, y + 20), n = TN(x + 120, y + 20), r3t = TN(x + 160, y + 20), r2l = TN(x + 200, y + 20), r2r = TN(x + 280, y + 20), v2p = TN(x + 320, y + 20);
    TW(sp, r1l); TW(n, r3t); TW(r3t, r2l); TW(r2r, v2p);
    int it = TN(x + 120, y + 60); TW(n, it);
    v1->node_ids[0] = sp; r1->node_ids[0] = r1l; r1->node_ids[1] = n; r2->node_ids[0] = r2l; r2->node_ids[1] = r2r; v2->node_ids[0] = v2p;
    r3->node_ids[0] = r3t; i1->node_ids[1] = it;
    connect_terminals(circuit, v1, 1, g1, 0);
    connect_terminals(circuit, v2, 1, g2, 0);
    connect_terminals(circuit, r3, 1, g3, 0);
    connect_terminals(circuit, i1, 0, g4, 0);
    return 10;
}

static int place_rc_step(Circuit *circuit, float x, float y) {
    Component *v = square_source(circuit, x, y, 100.0); if (!v) return 0;
    Component *r = add_comp(circuit, COMP_RESISTOR, x + 60, y + 20, 0); r->props.resistor.resistance = 10e3;
    Component *c = add_comp(circuit, COMP_CAPACITOR, x + 220, y + 60, 90); c->props.capacitor.capacitance = 100e-9;
    series_series_shunt(circuit, x, y, v, r, NULL, c);
    return 5;
}
static int place_rl_step(Circuit *circuit, float x, float y) {
    Component *v = square_source(circuit, x, y, 1000.0); if (!v) return 0;
    Component *l = add_comp(circuit, COMP_INDUCTOR, x + 60, y + 20, 0); l->props.inductor.inductance = 10e-3;
    Component *r = add_comp(circuit, COMP_RESISTOR, x + 220, y + 60, 90); r->props.resistor.resistance = 100.0; r->props.resistor.power_rating = 0.5;   // 0.25 W peak: 1/2 W part
    series_series_shunt(circuit, x, y, v, l, NULL, r);
    return 5;
}
static int place_rlc_ring(Circuit *circuit, float x, float y) {
    Component *v = square_source(circuit, x, y, 200.0); if (!v) return 0;
    Component *r = add_comp(circuit, COMP_RESISTOR, x + 60, y + 20, 0); r->props.resistor.resistance = 20.0;
    Component *l = add_comp(circuit, COMP_INDUCTOR, x + 160, y + 20, 0); l->props.inductor.inductance = 10e-3;
    Component *c = add_comp(circuit, COMP_CAPACITOR, x + 220, y + 60, 90); c->props.capacitor.capacitance = 100e-9;
    series_series_shunt(circuit, x, y, v, r, l, c);
    return 6;
}
static int place_rlc_damping(Circuit *circuit, float x, float y) {
    static const double rs[3] = { 20.0, 632.0, 2000.0 };
    static const char *names[3] = { "20 ohm: rings", "632 ohm: critical", "2k: slow" };
    for (int k = 0; k < 3; k++) {
        float ry = y + k * 140;
        Component *v = square_source(circuit, x, ry, 200.0); if (!v) return 0;
        Component *r = add_comp(circuit, COMP_RESISTOR, x + 60, ry + 20, 0); r->props.resistor.resistance = rs[k];
        Component *l = add_comp(circuit, COMP_INDUCTOR, x + 160, ry + 20, 0); l->props.inductor.inductance = 10e-3;
        Component *c = add_comp(circuit, COMP_CAPACITOR, x + 220, ry + 60, 90); c->props.capacitor.capacitance = 100e-9;
        series_series_shunt(circuit, x, ry, v, r, l, c);
        add_label(circuit, x + 330, ry + 50, names[k]);
    }
    return 18;
}

static int place_opamp_sat(Circuit *circuit, float x, float y) {
    Component *v = ac_source(circuit, x, y, 2.0); if (!v) return 0;
    v->props.ac_voltage.frequency = 1000.0;
    Component *r1 = add_comp(circuit, COMP_RESISTOR, x + 80, y + 20, 0);         // (40,20)-(120,20)
    r1->props.resistor.resistance = 10e3;
    Component *u = add_comp(circuit, COMP_OPAMP, x + 200, y + 40, 0);           // -(160,20) +(160,60) out(240,40)
    u->props.opamp.ideal = true; u->props.opamp.gain = 1e5;   /* algebraic model, finite gain: see sat_opamp */
    Component *g = add_comp(circuit, COMP_GROUND, x + 140, y + 80, 0);          // + at (160,60) -> (140,60)
    Component *r2 = add_comp(circuit, COMP_RESISTOR, x + 200, y - 40, 0);        // (160,-40)-(240,-40)
    r2->props.resistor.resistance = 100e3;
    Component *rl = add_comp(circuit, COMP_RESISTOR, x + 320, y + 80, 90);       // (320,40)-(320,120)
    rl->props.resistor.resistance = 10e3;
    Component *gl = add_comp(circuit, COMP_GROUND, x + 320, y + 140, 0);
    int sp = TN(x, y + 20), r1l = TN(x + 40, y + 20), minus = TN(x + 160, y + 20), plus = TN(x + 160, y + 60), gt = TN(x + 140, y + 60);
    TW(sp, r1l); TW(plus, gt);
    int out = TN(x + 240, y + 40), o1 = TN(x + 280, y + 40), o2 = TN(x + 280, y - 40), r2r = TN(x + 240, y - 40), r2l = TN(x + 160, y - 40), lt = TN(x + 320, y + 40);
    TW(out, o1); TW(o1, o2); TW(o2, r2r); TW(r2l, minus); TW(o1, lt);
    v->node_ids[0] = sp; r1->node_ids[0] = r1l;
    connect_terminals(circuit, r1, 1, u, 0);
    u->node_ids[1] = plus; u->node_ids[2] = out;
    g->node_ids[0] = gt; r2->node_ids[0] = r2l; r2->node_ids[1] = r2r; rl->node_ids[0] = lt;
    connect_terminals(circuit, rl, 1, gl, 0);
    return 8;
}
#undef TN
#undef TW


// ---------------------------------------------------------------------------------------
// Batch 5: tuned / CB / Darlington amplifiers, an SR latch, and two three-phase "plants".
// ---------------------------------------------------------------------------------------
#define TN(cx, cy) circuit_find_or_create_node(circuit, (cx), (cy), 5.0f)
#define TW(a_, b_) circuit_add_wire(circuit, (a_), (b_))
/* An output coupling capacitor with nothing on the far side is not an output: the pin has no
   node at all, so the schematic shows a lead going nowhere and the node cannot be probed. This
   gives it the load a real stage would drive - high enough not to move the gain, real enough to
   be a circuit. Placed from the capacitor's own terminal position, so it follows the layout. */
static void cap_output_load(Circuit *circuit, Component *cap, double r_load) {
    if (!cap) return;
    float ox, oy;
    component_get_terminal_pos(cap, 1, &ox, &oy);
    int out = circuit_find_or_create_node(circuit, ox, oy, 5.0f);
    cap->node_ids[1] = out;
    Component *rl = add_comp(circuit, COMP_RESISTOR, ox + 80, oy + 60, 90);   /* (ox+80,oy+20)-(ox+80,oy+100) */
    if (!rl) return;
    rl->props.resistor.resistance = r_load;
    int corner = circuit_find_or_create_node(circuit, ox + 80, oy, 5.0f);
    int rt = circuit_find_or_create_node(circuit, ox + 80, oy + 20, 5.0f);
    int rb = circuit_find_or_create_node(circuit, ox + 80, oy + 100, 5.0f);
    circuit_add_wire(circuit, out, corner);
    circuit_add_wire(circuit, corner, rt);
    rl->node_ids[0] = rt; rl->node_ids[1] = rb;
    Component *g = add_comp(circuit, COMP_GROUND, ox + 80, oy + 160, 0);
    if (!g) return;
    int gt = circuit_find_or_create_node(circuit, ox + 80, oy + 140, 5.0f);
    circuit_add_wire(circuit, rb, gt);
    g->node_ids[0] = gt;
}

static Component *dc_rail(Circuit *circuit, float x, float y, double v) {   // DC source at (x,y+40): +(x,y) -(x,y+80) -> gnd
    Component *vcc = add_comp(circuit, COMP_DC_VOLTAGE, x, y + 40, 0);
    vcc->props.dc_voltage.voltage = v;
    Component *g = add_comp(circuit, COMP_GROUND, x, y + 120, 0);
    connect_terminals(circuit, vcc, 1, g, 0);
    return vcc;
}
static Component *vres(Circuit *circuit, float x, float y, double r) {      // vertical resistor, terminals (x,y-40)/(x,y+40)
    Component *c = add_comp(circuit, COMP_RESISTOR, x, y, 90); c->props.resistor.resistance = r; return c;
}
static Component *hres(Circuit *circuit, float x, float y, double r) {
    Component *c = add_comp(circuit, COMP_RESISTOR, x, y, 0); c->props.resistor.resistance = r; return c;
}
static Component *vcap(Circuit *circuit, float x, float y, double c) {
    Component *k = add_comp(circuit, COMP_CAPACITOR, x, y, 90); k->props.capacitor.capacitance = c; return k;
}
static Component *hcap(Circuit *circuit, float x, float y, double c) {
    Component *k = add_comp(circuit, COMP_CAPACITOR, x, y, 0); k->props.capacitor.capacitance = c; return k;
}
static void gnd_below(Circuit *circuit, Component *c, int term, float x, float y) {   // ground symbol at (x,y), terminal (x,y-20)
    Component *g = add_comp(circuit, COMP_GROUND, x, y, 0);
    connect_terminals(circuit, c, term, g, 0);
}

// Single-tuned amplifier: CE stage (R1 47k, R2 10k, Re 1k || 10 uF), collector load L 1 mH || C 2.53 nF || Rq 10k
static int place_single_tuned_amp(Circuit *circuit, float x, float y) {
    Component *vcc = dc_rail(circuit, x - 180, y - 100, 12.0); if (!vcc) return 0;         // +(-180,-100): clear of the input cap
    Component *vin = add_comp(circuit, COMP_AC_VOLTAGE, x - 100, y + 80, 0);              // +(-100,40) -(-100,120)
    vin->props.ac_voltage.amplitude = 0.01; vin->props.ac_voltage.frequency = 100059.9;
    set_freq_sweep(vin, 20e3, 500e3, 0.5);                                               // fast sweep: 100 kHz needs sub-us steps
    Component *gi = add_comp(circuit, COMP_GROUND, x - 100, y + 140, 0);
    connect_terminals(circuit, vin, 1, gi, 0);
    Component *cc = hcap(circuit, x, y + 40, 10e-9);                                       // (-40,40)-(40,40)
    Component *r1 = vres(circuit, x + 100, y - 60, 47e3);                                  // (100,-100)-(100,-20)
    Component *r2 = vres(circuit, x + 100, y + 60, 10e3);                                  // (100,20)-(100,100)
    gnd_below(circuit, r2, 1, x + 100, y + 120);
    Component *q = add_comp(circuit, COMP_NPN_BJT, x + 200, y, 0);                        // B(180,0) C(220,-20) E(220,20)
    Component *re = vres(circuit, x + 220, y + 80, 1e3);                                   // (220,40)-(220,120)
    gnd_below(circuit, re, 1, x + 220, y + 140);
    Component *ce = vcap(circuit, x + 280, y + 60, 10e-6);                                 // (280,20)-(280,100)
    gnd_below(circuit, ce, 1, x + 280, y + 120);
    Component *l = add_comp(circuit, COMP_INDUCTOR, x + 300, y - 60, 90); l->props.inductor.inductance = 1e-3;   // (300,-100)-(300,-20)
    Component *ct = vcap(circuit, x + 360, y - 60, 2.53e-9);                               // (360,-100)-(360,-20)
    Component *rq = vres(circuit, x + 480, y - 60, 10e3);
    Component *co = hcap(circuit, x + 520, y - 20, 10e-9);
    Component *rl = vres(circuit, x + 640, y + 20, 100e3);
    gnd_below(circuit, rl, 1, x + 640, y + 80);
    int rail0 = TN(x, y - 100), rail1 = TN(x + 100, y - 100), rail2 = TN(x + 300, y - 100), rail3 = TN(x + 360, y - 100), rail4 = create_node_at(circuit, rq, 0);
    TW(rail0, rail1); TW(rail1, rail2); TW(rail2, rail3); TW(rail3, rail4);
    int r1b = TN(x + 100, y - 20), bn = TN(x + 100, y), r2t = TN(x + 100, y + 20), base = TN(x + 180, y);
    TW(r1b, bn); TW(bn, r2t); TW(bn, base);
    int sp = TN(x - 100, y + 40), ccl = TN(x - 40, y + 40), ccr = TN(x + 40, y + 40), j1 = TN(x + 60, y + 40), j2 = TN(x + 60, y);
    TW(sp, ccl); TW(ccr, j1); TW(j1, j2); TW(j2, bn);
    int col = TN(x + 220, y - 20), lb = TN(x + 300, y - 20), ctb = TN(x + 360, y - 20), rqb = create_node_at(circuit, rq, 1);
    TW(col, lb); TW(lb, ctb); TW(ctb, rqb);
    int e = TN(x + 220, y + 20), cet = TN(x + 280, y + 20), ret = TN(x + 220, y + 40); TW(e, cet); TW(e, ret);
    { int vt = TN(x - 180, y - 100); TW(vt, rail0); vcc->node_ids[0] = vt; } r1->node_ids[0] = rail1; r1->node_ids[1] = r1b; r2->node_ids[0] = r2t; q->node_ids[0] = base; q->node_ids[1] = col; q->node_ids[2] = e;
    re->node_ids[0] = ret; ce->node_ids[0] = cet; l->node_ids[0] = rail2; l->node_ids[1] = lb; ct->node_ids[0] = rail3; ct->node_ids[1] = ctb;
    connect_terminals(circuit, rq, 1, co, 0);
    connect_terminals(circuit, co, 1, rl, 0);
    vin->node_ids[0] = sp; cc->node_ids[0] = ccl; cc->node_ids[1] = ccr;
    return 16;
}

// Common base: base held at 3.75 V (22k/10k, bypassed), Re 3k (1 mA), Rc 4.7k; input into the emitter via 10 uF
static int place_common_base(Circuit *circuit, float x, float y) {
    Component *vcc = dc_rail(circuit, x, y - 100, 12.0); if (!vcc) return 0;               // +(0,-100)
    Component *vin = add_comp(circuit, COMP_AC_VOLTAGE, x - 100, y + 200, 0);             // +(-100,160) -(-100,240)
    vin->props.ac_voltage.amplitude = 0.01; vin->props.ac_voltage.frequency = 10e3;
    Component *gi = add_comp(circuit, COMP_GROUND, x - 100, y + 260, 0);
    connect_terminals(circuit, vin, 1, gi, 0);
    Component *r1 = vres(circuit, x + 100, y - 60, 22e3);                                  // (100,-100)-(100,-20)
    Component *r2 = vres(circuit, x + 100, y + 60, 10e3);                                  // (100,20)-(100,100)
    gnd_below(circuit, r2, 1, x + 100, y + 120);
    Component *cb = vcap(circuit, x + 40, y + 60, 10e-6);                                  // (40,20)-(40,100) base bypass
    gnd_below(circuit, cb, 1, x + 40, y + 120);
    Component *q = add_comp(circuit, COMP_NPN_BJT, x + 200, y, 0);                        // B(180,0) C(220,-20) E(220,20)
    Component *re = vres(circuit, x + 220, y + 100, 3e3);                                  // (220,60)-(220,140)
    gnd_below(circuit, re, 1, x + 220, y + 160);
    Component *ci = vcap(circuit, x + 160, y + 120, 10e-6);                                // (160,80)-(160,160) input coupling
    Component *rc = vres(circuit, x + 300, y - 60, 4.7e3);                                 // (300,-100)-(300,-20)
    Component *co = hcap(circuit, x + 380, y - 20, 10e-6);                                 // (340,-20)-(420,-20)
    Component *rl = vres(circuit, x + 420, y + 20, 100e3);                                 // (420,-20)-(420,60)
    gnd_below(circuit, rl, 1, x + 420, y + 80);
    int rail0 = TN(x, y - 100), rail1 = TN(x + 100, y - 100), rail2 = TN(x + 300, y - 100); TW(rail0, rail1); TW(rail1, rail2);
    int r1b = TN(x + 100, y - 20), bn = TN(x + 100, y), r2t = TN(x + 100, y + 20), base = TN(x + 180, y), cbt = TN(x + 40, y + 20), cbj = TN(x + 40, y);
    TW(r1b, bn); TW(bn, r2t); TW(bn, base); TW(bn, cbj); TW(cbj, cbt);
    int sp = TN(x - 100, y + 160), s1 = TN(x + 160, y + 160), cit = TN(x + 160, y + 80), cij = TN(x + 160, y + 60), e = TN(x + 220, y + 20), ej = TN(x + 220, y + 60);
    TW(sp, s1); TW(cit, cij); TW(cij, ej); TW(e, ej);
    int col = TN(x + 220, y - 20), rcb = TN(x + 300, y - 20), col2 = TN(x + 340, y - 20); TW(col, rcb); TW(rcb, col2);
    vcc->node_ids[0] = rail0; r1->node_ids[0] = rail1; r1->node_ids[1] = r1b; r2->node_ids[0] = r2t; cb->node_ids[0] = cbt;
    q->node_ids[0] = base; q->node_ids[1] = col; q->node_ids[2] = e; re->node_ids[0] = ej; ci->node_ids[0] = cit; ci->node_ids[1] = s1;
    rc->node_ids[0] = rail2; rc->node_ids[1] = rcb; co->node_ids[0] = col2; co->node_ids[1] = TN(x + 420, y - 20); rl->node_ids[0] = co->node_ids[1]; vin->node_ids[0] = sp;
    return 15;
}

// Darlington emitter follower driven through 100k; Re 100 ohm; 6 V DC + 1 Vpk input
static int place_darlington(Circuit *circuit, float x, float y) {
    Component *vcc = dc_rail(circuit, x, y - 100, 12.0); if (!vcc) return 0;               // +(0,-100)
    Component *vin = add_comp(circuit, COMP_AC_VOLTAGE, x, y + 100, 0);                   // +(0,60) -(0,140)
    vin->props.ac_voltage.amplitude = 1.0; vin->props.ac_voltage.frequency = 1000.0; vin->props.ac_voltage.offset = 6.0;
    Component *gi = add_comp(circuit, COMP_GROUND, x, y + 160, 0);
    connect_terminals(circuit, vin, 1, gi, 0);
    Component *rs = hres(circuit, x + 100, y + 60, 100e3);                                 // (60,60)-(140,60)
    Component *q1 = add_comp(circuit, COMP_NPN_BJT, x + 200, y, 0);                       // B(180,0) C(220,-20) E(220,20)
    Component *q2 = add_comp(circuit, COMP_NPN_BJT, x + 280, y + 60, 0);                  // B(260,60) C(300,40) E(300,80)
    Component *re = vres(circuit, x + 300, y + 120, 100.0); re->props.resistor.power_rating = 1.0;   // 46 mA emitter current: 1 W part
    gnd_below(circuit, re, 1, x + 300, y + 180);
    int rail0 = TN(x, y - 100), rail1 = TN(x + 220, y - 100), rail2 = TN(x + 300, y - 100), c1 = TN(x + 220, y - 20), c2 = TN(x + 300, y + 40);
    TW(rail0, rail1); TW(rail1, rail2); TW(rail1, c1); TW(rail2, c2);
    int sp = TN(x, y + 60), rsl = TN(x + 60, y + 60), rsr = TN(x + 140, y + 60), j1 = TN(x + 160, y + 60), j2 = TN(x + 160, y), b1 = TN(x + 180, y);
    TW(sp, rsl); TW(rsr, j1); TW(j1, j2); TW(j2, b1);
    int e1 = TN(x + 220, y + 20), e1j = TN(x + 220, y + 60), b2 = TN(x + 260, y + 60), e2 = TN(x + 300, y + 80);
    TW(e1, e1j); TW(e1j, b2);
    vcc->node_ids[0] = rail0; vin->node_ids[0] = sp; rs->node_ids[0] = rsl; rs->node_ids[1] = rsr;
    q1->node_ids[0] = b1; q1->node_ids[1] = c1; q1->node_ids[2] = e1; q2->node_ids[0] = b2; q2->node_ids[1] = c2; q2->node_ids[2] = e2; re->node_ids[0] = e2;
    return 9;
}

// SR latch: two NOR gates cross-coupled; S and R pulses 50 us wide at 0.2 / 0.6 ms (1 ms period)
static int place_sr_latch(Circuit *circuit, float x, float y) {
    Component *g1 = add_comp(circuit, COMP_NOR_GATE, x + 200, y + 40, 0);                 // A(160,20)=S B(160,60)=Q  OUT(240,40) = Qbar
    if (!g1) return 0;
    Component *g2 = add_comp(circuit, COMP_NOR_GATE, x + 200, y + 160, 0);                // A(160,140)=Qbar B(160,180)=R OUT(240,160) = Q
    Component *ps = add_comp(circuit, COMP_PULSE_SOURCE, x + 60, y - 20, 0);              // +(60,-60) -(60,20)
    ps->props.pulse_source.v_low = 0; ps->props.pulse_source.v_high = 5; ps->props.pulse_source.delay = 0.2e-3; ps->props.pulse_source.pulse_width = 50e-6; ps->props.pulse_source.period = 1e-3;
    Component *gs = add_comp(circuit, COMP_GROUND, x + 60, y + 40, 0);
    Component *pr = add_comp(circuit, COMP_PULSE_SOURCE, x + 40, y + 190, 0);             // +(40,150) -(40,230)
    pr->props.pulse_source.v_low = 0; pr->props.pulse_source.v_high = 5; pr->props.pulse_source.delay = 0.6e-3; pr->props.pulse_source.pulse_width = 50e-6; pr->props.pulse_source.period = 1e-3;
    Component *gr = add_comp(circuit, COMP_GROUND, x + 40, y + 250, 0);
    Component *lq = vres(circuit, x + 340, y + 200, 100e3);                                // (340,160)-(340,240) load on Q
    gnd_below(circuit, lq, 1, x + 340, y + 260);
    add_label(circuit, x + 250, y + 25, "Qbar"); add_label(circuit, x + 250, y + 145, "Q");
    int spp = TN(x + 60, y - 60), s1 = TN(x + 140, y - 60), s2 = TN(x + 140, y + 20), a1 = TN(x + 160, y + 20);
    TW(spp, s1); TW(s1, s2); TW(s2, a1);
    // Qbar (G1 out) -> G2 A: right, down, left, into (160,140)
    int qb = TN(x + 240, y + 40), q1 = TN(x + 280, y + 40), q2 = TN(x + 280, y + 100), q3 = TN(x + 130, y + 100), q4 = TN(x + 130, y + 140), a2 = TN(x + 160, y + 140);
    TW(qb, q1); TW(q1, q2); TW(q2, q3); TW(q3, q4); TW(q4, a2);
    // Q (G2 out) -> G1 B: right, down below everything, far left, up, into (160,60)
    int q = TN(x + 240, y + 160), n1 = TN(x + 300, y + 160), n2 = TN(x + 300, y + 300), n3 = TN(x, y + 300), n4 = TN(x, y + 60), b1 = TN(x + 160, y + 60), lqt = TN(x + 340, y + 160);
    TW(q, n1); TW(n1, n2); TW(n2, n3); TW(n3, n4); TW(n4, b1); TW(n1, lqt);
    int rpp = TN(x + 40, y + 150), r1 = TN(x + 110, y + 150), r2 = TN(x + 110, y + 180), b2 = TN(x + 160, y + 180);
    TW(rpp, r1); TW(r1, r2); TW(r2, b2);
    g1->node_ids[0] = a1; g1->node_ids[1] = b1; g1->node_ids[2] = qb; g2->node_ids[0] = a2; g2->node_ids[1] = b2; g2->node_ids[2] = q;
    ps->node_ids[0] = spp; pr->node_ids[0] = rpp; lq->node_ids[0] = lqt;
    connect_terminals(circuit, ps, 1, gs, 0);
    connect_terminals(circuit, pr, 1, gr, 0);
    return 8;
}

// three-phase fan-out from a SOURCE_3PH at (x+60,y+60): rows at ry[k]; returns the row start node ids in out[3]
static Component *three_phase_fanout(Circuit *circuit, float x, float y, double vpk, double lseries, const float ry[3], int out[3]) {
    Component *g = add_comp(circuit, COMP_SOURCE_3PH, x + 60, y + 60, 0);                 // A(100,40) B(100,60) C(100,80) N(60,100)
    if (!g) return NULL;
    g->props.source_3ph.v_peak = vpk; g->props.source_3ph.l_series = lseries;
    Component *gn = add_comp(circuit, COMP_GROUND, x + 60, y + 120, 0);
    int a = TN(x + 100, y + 40), b = TN(x + 100, y + 60), c = TN(x + 100, y + 80), nn = TN(x + 60, y + 100);
    g->node_ids[0] = a; g->node_ids[1] = b; g->node_ids[2] = c; g->node_ids[3] = nn; gn->node_ids[0] = nn;
    int a1 = TN(x + 120, y + 40), a2 = TN(x + 120, ry[0]), a3 = TN(x + 160, ry[0]); TW(a, a1); TW(a1, a2); TW(a2, a3);
    int b1 = TN(x + 140, y + 60), b2 = TN(x + 140, ry[1]), b3 = TN(x + 160, ry[1]); TW(b, b1); TW(b1, b2); TW(b2, b3);
    int c1 = TN(x + 120, y + 80), c2 = TN(x + 120, ry[2]), c3 = TN(x + 160, ry[2]); TW(c, c1); TW(c1, c2); TW(c2, c3);   // x+160,y+80 is transformer B's P2
    out[0] = a3; out[1] = b3; out[2] = c3;
    return g;
}
// transformer at (tx, ry+20): P1 (tx-50,ry) P2 (tx-50,ry+40)->gnd, S1 (tx+50,ry) S2 (tx+50,ry+40)->gnd; returns S1 node
static int xfmr_row(Circuit *circuit, float tx, float ry, double n_ratio, int in_node) {
    Component *t = add_comp(circuit, COMP_TRANSFORMER, tx, ry + 20, 0);
    t->props.transformer.turns_ratio = n_ratio;
    int p1 = TN(tx - 50, ry), p2 = TN(tx - 50, ry + 40), s1 = TN(tx + 50, ry), s2 = TN(tx + 50, ry + 40);
    if (in_node != p1) TW(in_node, p1);
    Component *g1 = add_comp(circuit, COMP_GROUND, tx - 50, ry + 80, 0), *g2 = add_comp(circuit, COMP_GROUND, tx + 50, ry + 80, 0);
    int gp = TN(tx - 50, ry + 60), gs = TN(tx + 50, ry + 60); TW(p2, gp); TW(s2, gs);
    g1->node_ids[0] = gp; g2->node_ids[0] = gs;
    t->node_ids[0] = p1; t->node_ids[1] = p2; t->node_ids[2] = s1; t->node_ids[3] = s2;
    return s1;
}

// Power plant: 18 kV generator (X'' 0.184 mH per phase) -> GSU bank 1:19.17 -> breakers -> 3 x 100 mi 345 kV lines -> 600 MW load
static int place_power_plant(Circuit *circuit, float x, float y) {
    static const float ry[3] = { -100, 40, 180 };
    float rows[3] = { y + ry[0], y + ry[1], y + ry[2] };
    int start[3];
    Component *g = three_phase_fanout(circuit, x, y, 14697.0, 0.184e-3, rows, start);
    if (!g) return 0;
    for (int k = 0; k < 3; k++) {
        float r = rows[k];
        int s1 = xfmr_row(circuit, x + 210, r, 19.17, start[k]);                          // P1 (160,r) S1 (260,r)
        Component *br = add_comp(circuit, COMP_SPST_SWITCH, x + 300, r, 0);               // (260,r)-(340,r) breaker
        br->props.switch_spst.closed = true;
        Component *tl = add_tline(circuit, x + 380, r, 0, 100.0, 0.06, 0.55, 8.0, 1);      // (340,r)-(420,r)
        Component *ld = vres(circuit, x + 460, r + 40, 198.4);                             // (460,r)-(460,r+80)
        gnd_below(circuit, ld, 1, x + 460, r + 100);
        int bl = TN(x + 340, r), tr = TN(x + 420, r), lt = TN(x + 460, r);
        TW(tr, lt);
        br->node_ids[0] = s1; br->node_ids[1] = bl; tl->node_ids[0] = bl; tl->node_ids[1] = tr; ld->node_ids[0] = lt;
    }
    return 22;
}

// Transmission substation: 345 kV grid -> 3 x 50 mi lines -> breakers -> 345/138 kV autos -> 138 kV bus ->
// 30 mi feeders into 90 MW pf 0.9 loads, with a switchable 6.1 uF cap bank per phase on the far bus
static int place_substation(Circuit *circuit, float x, float y) {
    static const float ry[3] = { -140, 80, 300 };
    float rows[3] = { y + ry[0], y + ry[1], y + ry[2] };
    int start[3];
    Component *g = three_phase_fanout(circuit, x, y, 281700.0, 0.0, rows, start);
    if (!g) return 0;
    for (int k = 0; k < 3; k++) {
        float r = rows[k];
        Component *tl = add_tline(circuit, x + 200, r, 0, 50.0, 0.06, 0.55, 8.0, 1);       // (160,r)-(240,r)
        Component *br = add_comp(circuit, COMP_SPST_SWITCH, x + 280, r, 0);               // (240,r)-(320,r)
        br->props.switch_spst.closed = true;
        int brl = TN(x + 240, r), brr = TN(x + 320, r);
        tl->node_ids[0] = start[k]; tl->node_ids[1] = brl; br->node_ids[0] = brl; br->node_ids[1] = brr;
        int s1 = xfmr_row(circuit, x + 370, r, 0.4, brr);                                  // P1 (320,r) S1 (420,r)
        Component *fd = add_tline(circuit, x + 480, r, 0, 30.0, 0.13, 0.72, 6.0, 1);       // (440,r)-(520,r)
        int fl = TN(x + 440, r), fr = TN(x + 520, r), lt = TN(x + 560, r), ct = TN(x + 620, r);
        TW(s1, fl); TW(fr, lt); TW(lt, ct);
        fd->node_ids[0] = fl; fd->node_ids[1] = fr;
        Component *rl = vres(circuit, x + 560, r + 40, 171.5);                             // (560,r)-(560,r+80)
        Component *ll = add_comp(circuit, COMP_INDUCTOR, x + 560, r + 120, 90); ll->props.inductor.inductance = 0.22;   // (560,r+80)-(560,r+160)
        gnd_below(circuit, ll, 1, x + 560, r + 180);
        int mid = TN(x + 560, r + 80);
        rl->node_ids[0] = lt; rl->node_ids[1] = mid; ll->node_ids[0] = mid;
        Component *sw = add_comp(circuit, COMP_SPST_SWITCH, x + 620, r + 40, 90);         // (620,r)-(620,r+80)
        sw->props.switch_spst.closed = false;
        Component *cb = vcap(circuit, x + 620, r + 120, 6.1e-6);                           // (620,r+80)-(620,r+160)
        gnd_below(circuit, cb, 1, x + 620, r + 180);
        int swb = TN(x + 620, r + 80);
        sw->node_ids[0] = ct; sw->node_ids[1] = swb; cb->node_ids[0] = swb;
    }
    return 34;
}
#undef TN
#undef TW

// Output node to probe for each template (component type, ordinal among that type, terminal)
/* A probe the template places. `name` is what it is called on the schematic and on the scope -
   "CH1" says which trace it is but not what it is on, which is the thing you actually want to
   know when you look at a circuit you did not draw. Left NULL, a name is derived from the part
   and terminal it sits on, so no probe is ever unnamed. */
typedef struct { ComponentType ct; int ord, term; const char *name; } TemplateProbeSpec;
// ---------------------------------------------------------------------------------------
// IC I/O and drivers: what a GPIO pin is made of and how it talks to the outside world.
// Push-pull / open-drain / open-collector outputs, wired-AND buses, level shifting, input
// pull-ups and debouncing, low- and high-side load switches, SPI/UART/RS-485/SPMI signalling.
// Every builder keeps a 20 px minimum between distinct nodes (10 px auto-merge).
// ---------------------------------------------------------------------------------------
#define TN(cx, cy) circuit_find_or_create_node(circuit, (cx), (cy), 5.0f)
#define TW(a_, b_) circuit_add_wire(circuit, (a_), (b_))
// logic pulse source at (x,y+40): +(x,y) -(x,y+80) -> ground
static Component *logic_pulse(Circuit *circuit, float x, float y, double v, double f, double duty, double delay) {
    Component *p = add_comp(circuit, COMP_PULSE_SOURCE, x, y + 40, 0);
    if (!p) return NULL;
    p->props.pulse_source.v_low = 0; p->props.pulse_source.v_high = v; p->props.pulse_source.delay = delay;
    p->props.pulse_source.period = 1.0 / f; p->props.pulse_source.pulse_width = duty / f;
    p->props.pulse_source.rise_time = p->props.pulse_source.fall_time = 0.01 / f;   // 1 % of the period: realistic GPIO edges, and the BJT stages stay solvable
    Component *g = add_comp(circuit, COMP_GROUND, x, y + 120, 0);
    connect_terminals(circuit, p, 1, g, 0);
    return p;
}
static Component *io_nmos(Circuit *circuit, float x, float y, double w) {   // G(x-20,y) D(x+20,y-20) S(x+20,y+20), source grounded below
    Component *m = add_comp(circuit, COMP_NMOS, x, y, 0); m->props.mosfet.w = w;
    gnd_below(circuit, m, 2, x + 20, y + 40);
    return m;
}

// 1. Push-pull (CMOS totem-pole) output: PMOS to 3.3 V, NMOS to ground, one input drives both gates
static int place_io_push_pull(Circuit *circuit, float x, float y) {
    Component *vdd = dc_rail(circuit, x, y - 140, 3.3); if (!vdd) return 0;               // +(0,-140)
    Component *in = logic_pulse(circuit, x, y + 40, 3.3, 1e6, 0.5, 0);                     // +(0,40)
    Component *rin = hres(circuit, x + 100, y + 40, 100.0);                                // (60,40)-(140,40)
    Component *mp = add_comp(circuit, COMP_PMOS, x + 240, y - 40, 0); mp->props.mosfet.w = 200e-6;
    mp->props.mosfet.source_on_top = true;
    Component *mn = io_nmos(circuit, x + 240, y + 120, 100e-6);                             // G(220,120) D(260,100) S(260,140)
    Component *rl = vres(circuit, x + 420, y + 60, 10e3);                                  // (420,20)-(420,100)
    gnd_below(circuit, rl, 1, x + 420, y + 120);
    Component *cl = vcap(circuit, x + 500, y + 60, 20e-12);                                // (500,20)-(500,100)
    gnd_below(circuit, cl, 1, x + 500, y + 120);
    int rail0 = TN(x, y - 140), rail1 = TN(x + 260, y - 140), ps = TN(x + 260, y - 60);
    TW(rail0, rail1); TW(rail1, ps);
    int sp = TN(x, y + 40), rl_ = TN(x + 60, y + 40), rr = TN(x + 140, y + 40), gb = TN(x + 180, y + 40), gp = TN(x + 180, y - 40), gn = TN(x + 180, y + 120), gpt = TN(x + 220, y - 40), gnt = TN(x + 220, y + 120);
    TW(sp, rl_); TW(rr, gb); TW(gb, gp); TW(gb, gn); TW(gp, gpt); TW(gn, gnt);
    int pd = TN(x + 260, y - 20), ob0 = TN(x + 340, y - 20), ob1 = TN(x + 340, y + 100), nd = TN(x + 260, y + 100), out = TN(x + 340, y + 20), lt = TN(x + 420, y + 20), ct = TN(x + 500, y + 20);
    TW(pd, ob0); TW(ob0, out); TW(out, ob1); TW(ob1, nd); TW(out, lt); TW(lt, ct);
    vdd->node_ids[0] = rail0; in->node_ids[0] = sp; rin->node_ids[0] = rl_; rin->node_ids[1] = rr;
    mp->node_ids[0] = gpt; mp->node_ids[1] = pd; mp->node_ids[2] = ps; mn->node_ids[0] = gnt; mn->node_ids[1] = nd;
    rl->node_ids[0] = lt; cl->node_ids[0] = ct;
    return 12;
}

// 2. Open-drain output with an external pull-up: fast fall through the NMOS, RC rise through the pull-up
static int place_io_open_drain(Circuit *circuit, float x, float y) {
    Component *vdd = dc_rail(circuit, x, y - 140, 3.3); if (!vdd) return 0;
    Component *in = logic_pulse(circuit, x, y + 40, 3.3, 200e3, 0.5, 0);
    Component *rin = hres(circuit, x + 100, y + 40, 100.0);                                // (60,40)-(140,40)
    Component *mn = io_nmos(circuit, x + 240, y + 40, 100e-6);                              // G(220,40) D(260,20) S(260,60)
    Component *rpu = vres(circuit, x + 340, y - 60, 4.7e3);                                // (340,-100)-(340,-20)
    Component *cl = vcap(circuit, x + 420, y + 20, 100e-12);                               // (420,-20)-(420,60)
    gnd_below(circuit, cl, 1, x + 420, y + 80);
    int rail0 = TN(x, y - 140), rail1 = TN(x + 340, y - 140), rt = TN(x + 340, y - 100); TW(rail0, rail1); TW(rail1, rt);
    int sp = TN(x, y + 40), rl_ = TN(x + 60, y + 40), rr = TN(x + 140, y + 40), g = TN(x + 220, y + 40); TW(sp, rl_); TW(rr, g);
    int d = TN(x + 260, y + 20), dj = TN(x + 340, y + 20), out = TN(x + 340, y - 20), ct = TN(x + 420, y - 20); TW(d, dj); TW(dj, out); TW(out, ct);
    vdd->node_ids[0] = rail0; in->node_ids[0] = sp; rin->node_ids[0] = rl_; rin->node_ids[1] = rr; mn->node_ids[0] = g; mn->node_ids[1] = d;
    rpu->node_ids[0] = rt; rpu->node_ids[1] = out; cl->node_ids[0] = ct;
    return 10;
}

// 3. Open-collector NPN with the pull-up on a different rail: 3.3 V logic drives a 5 V line (inverted)
static int place_io_open_collector(Circuit *circuit, float x, float y) {
    Component *v5 = dc_rail(circuit, x, y - 140, 5.0); if (!v5) return 0;
    Component *in = logic_pulse(circuit, x, y + 40, 3.3, 100e3, 0.5, 0);
    Component *rb = hres(circuit, x + 100, y + 40, 1e3);                                   // (60,40)-(140,40)
    Component *q = add_comp(circuit, COMP_NPN_BJT, x + 240, y + 40, 0);                   // B(220,40) C(260,20) E(260,60)
    gnd_below(circuit, q, 2, x + 260, y + 80);
    Component *rpu = vres(circuit, x + 340, y - 60, 4.7e3);                                // (340,-100)-(340,-20)
    Component *cl = vres(circuit, x + 420, y + 20, 100e3);                                 // 5 V receiver input
    gnd_below(circuit, cl, 1, x + 420, y + 80);
    int rail0 = TN(x, y - 140), rail1 = TN(x + 340, y - 140), rt = TN(x + 340, y - 100); TW(rail0, rail1); TW(rail1, rt);
    int sp = TN(x, y + 40), rl_ = TN(x + 60, y + 40), rr = TN(x + 140, y + 40), b = TN(x + 220, y + 40); TW(sp, rl_); TW(rr, b);
    int c = TN(x + 260, y + 20), cj = TN(x + 340, y + 20), out = TN(x + 340, y - 20), ct = TN(x + 420, y - 20); TW(c, cj); TW(cj, out); TW(out, ct);
    v5->node_ids[0] = rail0; in->node_ids[0] = sp; rb->node_ids[0] = rl_; rb->node_ids[1] = rr; q->node_ids[0] = b; q->node_ids[1] = c;
    rpu->node_ids[0] = rt; rpu->node_ids[1] = out; cl->node_ids[0] = ct;
    return 10;
}

// 4. I2C SDA: two open-drain devices on one pulled-up wire (wired-AND) - whoever pulls, the line is low
static int place_io_i2c_bus(Circuit *circuit, float x, float y) {
    Component *vdd = dc_rail(circuit, x, y - 140, 3.3); if (!vdd) return 0;
    Component *ma = logic_pulse(circuit, x, y + 40, 3.3, 50e3, 0.3, 0);                    // master, +(0,40)
    Component *ra = hres(circuit, x + 100, y + 40, 100.0);
    Component *mna = io_nmos(circuit, x + 240, y + 40, 100e-6);                             // D(260,20)
    Component *sb = logic_pulse(circuit, x, y + 240, 3.3, 20e3, 0.2, 15e-6);               // slave, +(0,240)
    Component *rb_ = hres(circuit, x + 100, y + 240, 100.0);
    Component *mnb = io_nmos(circuit, x + 240, y + 240, 100e-6);                            // D(260,220)
    Component *rpu = vres(circuit, x + 340, y - 60, 4.7e3);                                // (340,-100)-(340,-20)
    Component *cb = vcap(circuit, x + 420, y + 20, 200e-12);                               // bus capacitance
    gnd_below(circuit, cb, 1, x + 420, y + 80);
    int rail0 = TN(x, y - 140), rail1 = TN(x + 340, y - 140), rt = TN(x + 340, y - 100); TW(rail0, rail1); TW(rail1, rt);
    int spa = TN(x, y + 40), ral = TN(x + 60, y + 40), rar = TN(x + 140, y + 40), ga = TN(x + 220, y + 40); TW(spa, ral); TW(rar, ga);
    int spb = TN(x, y + 240), rbl = TN(x + 60, y + 240), rbr = TN(x + 140, y + 240), gb = TN(x + 220, y + 240); TW(spb, rbl); TW(rbr, gb);
    int da = TN(x + 260, y + 20), daj = TN(x + 340, y + 20), db = TN(x + 260, y + 220), dbj = TN(x + 340, y + 220), sda = TN(x + 340, y - 20), ct = TN(x + 420, y - 20);
    TW(da, daj); TW(db, dbj); TW(sda, daj); TW(daj, dbj); TW(sda, ct);
    vdd->node_ids[0] = rail0; ma->node_ids[0] = spa; ra->node_ids[0] = ral; ra->node_ids[1] = rar; mna->node_ids[0] = ga; mna->node_ids[1] = da;
    sb->node_ids[0] = spb; rb_->node_ids[0] = rbl; rb_->node_ids[1] = rbr; mnb->node_ids[0] = gb; mnb->node_ids[1] = db;
    rpu->node_ids[0] = rt; rpu->node_ids[1] = sda; cb->node_ids[0] = ct;
    return 15;
}

// 5. Bidirectional I2C level shifter: one NMOS, gate at 3.3 V, pull-ups on both sides
static int place_io_i2c_level(Circuit *circuit, float x, float y) {
    Component *v33 = dc_rail(circuit, x, y - 140, 3.3); if (!v33) return 0;                // +(0,-140)
    Component *in = logic_pulse(circuit, x, y + 40, 3.3, 100e3, 0.5, 0);
    Component *rin = hres(circuit, x + 100, y + 40, 100.0);
    Component *mdrv = io_nmos(circuit, x + 240, y + 40, 100e-6);                            // D(260,20)
    Component *rpul = vres(circuit, x + 340, y - 60, 4.7e3);                               // (340,-100)-(340,-20) low side pull-up
    Component *cl = vcap(circuit, x + 400, y + 20, 50e-12);                                // (400,-20)-(400,60)
    gnd_below(circuit, cl, 1, x + 400, y + 80);
    Component *msh = add_comp(circuit, COMP_NMOS, x + 500, y + 20, 0); msh->props.mosfet.w = 100e-6;   // G(480,20) D(520,0) S(520,40)
    Component *rpuh = vres(circuit, x + 600, y - 60, 4.7e3);                               // (600,-100)-(600,-20) high side pull-up
    Component *v5 = dc_rail(circuit, x + 700, y - 140, 5.0);                               // +(700,-140)
    Component *ch = vcap(circuit, x + 660, y + 20, 50e-12);                                // (660,-20)-(660,60)
    gnd_below(circuit, ch, 1, x + 660, y + 80);
    int rail0 = TN(x, y - 140), rail1 = TN(x + 340, y - 140), rlt = TN(x + 340, y - 100); TW(rail0, rail1); TW(rail1, rlt);
    int sp = TN(x, y + 40), rl_ = TN(x + 60, y + 40), rr = TN(x + 140, y + 40), g = TN(x + 220, y + 40); TW(sp, rl_); TW(rr, g);
    int d = TN(x + 260, y + 20), dj = TN(x + 340, y + 20), low = TN(x + 340, y - 20), clt = TN(x + 400, y - 20), lj = TN(x + 440, y - 20), lj2 = TN(x + 440, y + 40), ssh = TN(x + 520, y + 40);
    TW(d, dj); TW(dj, low); TW(low, clt); TW(clt, lj); TW(lj, lj2); TW(lj2, ssh);
    int gsh = TN(x + 480, y + 20), gj = TN(x + 480, y - 100); TW(gsh, gj); TW(gj, rlt);           // gate tied to the 3.3 V rail
    int dsh = TN(x + 520, y), hj = TN(x + 600, y), high = TN(x + 600, y - 20), rht = TN(x + 600, y - 100), rail5 = TN(x + 700, y - 140), rail5j = TN(x + 600, y - 140), cht = TN(x + 660, y - 20);
    TW(dsh, hj); TW(hj, high); TW(rail5, rail5j); TW(rail5j, rht); TW(high, cht);
    v33->node_ids[0] = rail0; in->node_ids[0] = sp; rin->node_ids[0] = rl_; rin->node_ids[1] = rr; mdrv->node_ids[0] = g; mdrv->node_ids[1] = d;
    rpul->node_ids[0] = rlt; rpul->node_ids[1] = low; cl->node_ids[0] = clt; msh->node_ids[0] = gsh; msh->node_ids[1] = dsh; msh->node_ids[2] = ssh;
    rpuh->node_ids[0] = rht; rpuh->node_ids[1] = high; v5->node_ids[0] = rail5; ch->node_ids[0] = cht;
    return 16;
}

// 6. GPIO input: pull-up, push-button to ground, RC debounce, Schmitt-style inverter
static int place_io_input_debounce(Circuit *circuit, float x, float y) {
    Component *vdd = dc_rail(circuit, x, y - 140, 3.3); if (!vdd) return 0;
    Component *rpu = vres(circuit, x + 200, y - 60, 10e3);                                 // (200,-100)-(200,-20)
    Component *sw = add_comp(circuit, COMP_ANALOG_SWITCH, x + 260, y + 20, 0);            // IN(220,20) OUT(300,20) CTL(260,40)
    sw->props.analog_switch.v_on = 2.5; sw->props.analog_switch.v_off = 0.8; sw->props.analog_switch.r_on = 1.0; sw->props.analog_switch.ideal = false;
    gnd_below(circuit, sw, 1, x + 300, y + 40);
    Component *btn = logic_pulse(circuit, x + 260, y + 100, 3.3, 50.0, 0.5, 0);            // "press" = high for 10 ms, +(260,100)
    Component *rd = hres(circuit, x + 400, y - 20, 10e3);                                  // (360,-20)-(440,-20)
    Component *cd = vcap(circuit, x + 440, y + 20, 100e-9);                                // (440,-20)-(440,60)
    gnd_below(circuit, cd, 1, x + 440, y + 80);
    Component *inv = add_comp(circuit, COMP_NOT_GATE, x + 540, y - 20, 0);                // IN(500,-20) OUT(580,-20)
    inv->props.logic_gate.v_high = 3.3; inv->props.logic_gate.v_threshold = 1.65;
    Component *rl = vres(circuit, x + 620, y + 20, 100e3);                                 // (620,-20)-(620,60)
    gnd_below(circuit, rl, 1, x + 620, y + 80);
    int rail0 = TN(x, y - 140), rail1 = TN(x + 200, y - 140), rt = TN(x + 200, y - 100); TW(rail0, rail1); TW(rail1, rt);
    int pin = TN(x + 200, y - 20), pj = TN(x + 200, y + 20), swin = TN(x + 220, y + 20), ctl = TN(x + 260, y + 40), bp = TN(x + 260, y + 100);
    TW(pin, pj); TW(pj, swin); TW(ctl, bp);
    int rdl = TN(x + 360, y - 20), rdr = TN(x + 440, y - 20), gi = TN(x + 500, y - 20), go = TN(x + 580, y - 20), lt = TN(x + 620, y - 20);
    TW(pin, rdl); TW(rdr, gi); TW(go, lt);
    vdd->node_ids[0] = rail0; rpu->node_ids[0] = rt; rpu->node_ids[1] = pin; sw->node_ids[0] = swin; sw->node_ids[2] = ctl; btn->node_ids[0] = bp;
    rd->node_ids[0] = rdl; rd->node_ids[1] = rdr; cd->node_ids[0] = rdr; inv->node_ids[0] = gi; inv->node_ids[1] = go; rl->node_ids[0] = lt;
    return 13;
}

// 7. Low-side NMOS switch on an inductive load (relay coil) with a flyback diode
static int place_io_low_side(Circuit *circuit, float x, float y) {
    Component *v12 = dc_rail(circuit, x, y - 220, 12.0); if (!v12) return 0;               // +(0,-220)
    Component *in = logic_pulse(circuit, x, y + 40, 5.0, 500.0, 0.5, 0);
    Component *rg = hres(circuit, x + 100, y + 40, 100.0);
    Component *mn = io_nmos(circuit, x + 240, y + 40, 1e-3);                                // D(260,20)
    Component *rcoil = vres(circuit, x + 340, y - 180, 50.0); rcoil->props.resistor.power_rating = 5.0;   // (340,-220)-(340,-140); 2.9 W coil resistance
    Component *lcoil = add_comp(circuit, COMP_INDUCTOR, x + 340, y - 100, 90); lcoil->props.inductor.inductance = 10e-3;   // (340,-140)-(340,-60)
    Component *dfb = add_comp(circuit, COMP_DIODE, x + 420, y - 140, 270);                // A(420,-100) K(420,-180)
    int rail0 = TN(x, y - 220), rail1 = TN(x + 340, y - 220), rail2 = TN(x + 420, y - 220), kt = TN(x + 420, y - 180); TW(rail0, rail1); TW(rail1, rail2); TW(rail2, kt);
    int sp = TN(x, y + 40), rl_ = TN(x + 60, y + 40), rr = TN(x + 140, y + 40), g = TN(x + 220, y + 40); TW(sp, rl_); TW(rr, g);
    int lb = TN(x + 340, y - 60), dj = TN(x + 340, y + 20), d = TN(x + 260, y + 20), at = TN(x + 420, y - 100), aj = TN(x + 420, y - 60);
    TW(lb, dj); TW(dj, d); TW(at, aj); TW(aj, lb);
    v12->node_ids[0] = rail0; in->node_ids[0] = sp; rg->node_ids[0] = rl_; rg->node_ids[1] = rr; mn->node_ids[0] = g; mn->node_ids[1] = d;
    rcoil->node_ids[0] = rail1; rcoil->node_ids[1] = TN(x + 340, y - 140); lcoil->node_ids[0] = rcoil->node_ids[1]; lcoil->node_ids[1] = lb;
    dfb->node_ids[0] = at; dfb->node_ids[1] = kt;
    return 10;
}

// 8. High-side PMOS switch driven from 3.3 V logic through an NPN level shifter
static int place_io_high_side(Circuit *circuit, float x, float y) {
    Component *v12 = dc_rail(circuit, x, y - 140, 12.0); if (!v12) return 0;               // +(0,-140)
    Component *in = logic_pulse(circuit, x, y + 100, 3.3, 500.0, 0.5, 0);                  // +(0,100)
    Component *rb = hres(circuit, x + 100, y + 100, 10e3);                                 // (60,100)-(140,100)
    Component *q = add_comp(circuit, COMP_NPN_BJT, x + 180, y + 100, 0);                  // B(160,100) C(200,80) E(200,120)
    gnd_below(circuit, q, 2, x + 200, y + 140);
    Component *rgate = vres(circuit, x + 200, y - 40, 10e3);                               // (200,-80)-(200,0)
    Component *mp = add_comp(circuit, COMP_PMOS, x + 300, y - 20, 0); mp->props.mosfet.w = 1e-3;
    mp->props.mosfet.source_on_top = true;
    Component *rload = vres(circuit, x + 420, y + 40, 100.0); rload->props.resistor.power_rating = 3.0;    // (420,0)-(420,80); 1.44 W at 12 V
    gnd_below(circuit, rload, 1, x + 420, y + 100);
    int rail0 = TN(x, y - 140), rail1 = TN(x + 200, y - 140), rail2 = TN(x + 320, y - 140), rgt = TN(x + 200, y - 80), s = TN(x + 320, y - 40);
    TW(rail0, rail1); TW(rail1, rail2); TW(rail1, rgt); TW(rail2, s);
    int sp = TN(x, y + 100), rbl = TN(x + 60, y + 100), rbr = TN(x + 140, y + 100), b = TN(x + 160, y + 100); TW(sp, rbl); TW(rbr, b);
    int rgb = TN(x + 200, y), c = TN(x + 200, y + 80), gj = TN(x + 240, y + 80), gj2 = TN(x + 240, y - 20), g = TN(x + 280, y - 20);
    TW(rgb, c); TW(c, gj); TW(gj, gj2); TW(gj2, g);
    int d = TN(x + 320, y), lt = TN(x + 420, y); TW(d, lt);
    v12->node_ids[0] = rail0; in->node_ids[0] = sp; rb->node_ids[0] = rbl; rb->node_ids[1] = rbr; q->node_ids[0] = b; q->node_ids[1] = c;
    rgate->node_ids[0] = rgt; rgate->node_ids[1] = rgb; mp->node_ids[0] = g; mp->node_ids[1] = d; mp->node_ids[2] = s; rload->node_ids[0] = lt;
    return 10;
}

// two push-pull lines through series resistors into a cable/trace capacitance (SPI, SPMI)
static int io_two_lines(Circuit *circuit, float x, float y, double v, double f1, double f2, double delay2, double rs, double cline) {
    Component *a = logic_pulse(circuit, x, y + 40, v, f1, 0.5, 0); if (!a) return 0;      // +(0,40)
    Component *ra = hres(circuit, x + 100, y + 40, rs); ra->props.resistor.power_rating = 0.5;
    Component *ca = vcap(circuit, x + 200, y + 80, cline);                                 // (200,40)-(200,120)
    gnd_below(circuit, ca, 1, x + 200, y + 140);
    Component *b = logic_pulse(circuit, x, y + 240, v, f2, 0.5, delay2);                   // +(0,240)
    Component *rb_ = hres(circuit, x + 100, y + 240, rs); rb_->props.resistor.power_rating = 0.5;
    Component *cb = vcap(circuit, x + 200, y + 280, cline);
    gnd_below(circuit, cb, 1, x + 200, y + 340);
    int spa = TN(x, y + 40), ral = TN(x + 60, y + 40), rar = TN(x + 140, y + 40), cat = TN(x + 200, y + 40); TW(spa, ral); TW(rar, cat);
    int spb = TN(x, y + 240), rbl = TN(x + 60, y + 240), rbr = TN(x + 140, y + 240), cbt = TN(x + 200, y + 240); TW(spb, rbl); TW(rbr, cbt);
    a->node_ids[0] = spa; ra->node_ids[0] = ral; ra->node_ids[1] = rar; ca->node_ids[0] = cat;
    b->node_ids[0] = spb; rb_->node_ids[0] = rbl; rb_->node_ids[1] = rbr; cb->node_ids[0] = cbt;
    return 10;
}
// 9. SPI: SCLK 10 MHz and MOSI 5 MHz push-pull, 33 ohm series termination into 200 pF of ribbon cable
static int place_io_spi(Circuit *circuit, float x, float y) {
    int n = io_two_lines(circuit, x, y, 3.3, 10e6, 5e6, 0, 33.0, 200e-12);
    return n;
}
// 12. SPMI (MIPI): 1.8 V two-wire, SCLK 5 MHz push-pull, SDATA 2.5 MHz, 15 pF on-board loads
static int place_io_spmi(Circuit *circuit, float x, float y) {
    int n = io_two_lines(circuit, x, y, 1.8, 5e6, 2.5e6, 50e-9, 33.0, 15e-12);
    return n;
}

// 10. UART between 5 V and 3.3 V parts: a divider one way, direct the other way (5 V V_IH = 2 V)
static int place_io_uart(Circuit *circuit, float x, float y) {
    Component *tx5 = logic_pulse(circuit, x, y + 40, 5.0, 4800.0, 0.5, 0); if (!tx5) return 0;   // +(0,40): 9600 baud alternating bits
    Component *rt = hres(circuit, x + 100, y + 40, 1e3);                                   // (60,40)-(140,40)
    Component *rbt = vres(circuit, x + 140, y + 80, 2e3);                                  // (140,40)-(140,120)
    gnd_below(circuit, rbt, 1, x + 140, y + 140);
    Component *crx = vcap(circuit, x + 220, y + 80, 10e-12);                               // (220,40)-(220,120) RX pin
    gnd_below(circuit, crx, 1, x + 220, y + 140);
    Component *tx33 = logic_pulse(circuit, x, y + 240, 3.3, 4800.0, 0.5, 52e-6);          // +(0,240)
    Component *rx5 = add_comp(circuit, COMP_NOT_GATE, x + 180, y + 240, 0);               // IN(140,240) OUT(220,240): 5 V logic input
    rx5->props.logic_gate.v_high = 5.0; rx5->props.logic_gate.v_threshold = 2.0;
    Component *rl = vres(circuit, x + 260, y + 280, 100e3);                                // (260,240)-(260,320)
    gnd_below(circuit, rl, 1, x + 260, y + 320);
    add_label(circuit, x - 40, y - 40, "5 V to 3.3 V: divider");
    add_label(circuit, x - 40, y + 380, "3.3 V to 5 V: direct");
    int sp = TN(x, y + 40), rl_ = TN(x + 60, y + 40), rr = TN(x + 140, y + 40), ct = TN(x + 220, y + 40); TW(sp, rl_); TW(rr, ct);
    int sp2 = TN(x, y + 240), gi = TN(x + 140, y + 240), go = TN(x + 220, y + 240), lt = TN(x + 260, y + 240); TW(sp2, gi); TW(go, lt);
    tx5->node_ids[0] = sp; rt->node_ids[0] = rl_; rt->node_ids[1] = rr; rbt->node_ids[0] = rr; crx->node_ids[0] = ct;
    tx33->node_ids[0] = sp2; rx5->node_ids[0] = gi; rx5->node_ids[1] = go; rl->node_ids[0] = lt;
    return 11;
}

// 11. RS-485 differential link: A and B driven in antiphase, 120 ohm at both ends, common-mode noise cancels at the receiver
static int place_io_rs485(Circuit *circuit, float x, float y) {
    Component *data = logic_pulse(circuit, x, y + 40, 5.0, 500e3, 0.5, 0); if (!data) return 0;   // +(0,40) = A driver
    Component *invb = add_comp(circuit, COMP_NOT_GATE, x + 100, y + 120, 0);              // IN(60,120) OUT(140,120) = B driver
    invb->props.logic_gate.v_high = 5.0; invb->props.logic_gate.v_threshold = 2.5; invb->props.logic_gate.r_out = 10.0;
    Component *rla = hres(circuit, x + 240, y + 40, 10.0);                                 // (200,40)-(280,40)
    Component *rlb = hres(circuit, x + 240, y + 120, 10.0);                                // (200,120)-(280,120)
    Component *rt0 = vres(circuit, x + 180, y + 80, 120.0);                                // (180,40)-(180,120) driver-end termination
    Component *rt = vres(circuit, x + 480, y + 80, 120.0);                                 // (480,40)-(480,120) far-end termination
    Component *na = add_comp(circuit, COMP_AC_VOLTAGE, x + 320, y, 0);                    // +(320,-40) -(320,40): noise into A
    na->props.ac_voltage.amplitude = 1.0; na->props.ac_voltage.frequency = 100e3;
    Component *nb = add_comp(circuit, COMP_AC_VOLTAGE, x + 340, y + 160, 0);              // +(340,120) -(340,200): same noise into B
    nb->props.ac_voltage.amplitude = 1.0; nb->props.ac_voltage.frequency = 100e3;
    // A feeds +, B feeds -. Use the same finite-gain rail limits as sat_opamp.
    Component *rx = add_comp(circuit, COMP_OPAMP_FLIPPED, x + 580, y + 80, 0);
    rx->props.opamp.ideal = true; rx->props.opamp.gain = 1e5;
    rx->props.opamp.slew_rate = 1000.0; rx->props.opamp.gbw = 1e9; rx->props.opamp.vmax = 5.0; rx->props.opamp.vmin = 0.0;
    Component *rl = vres(circuit, x + 660, y + 120, 10e3);                                 // (660,80)-(660,160)
    gnd_below(circuit, rl, 1, x + 660, y + 180);
    int sp = TN(x, y + 40), ij = TN(x + 60, y + 40), gi = TN(x + 60, y + 120), t0a = TN(x + 180, y + 40), ral = TN(x + 200, y + 40);
    TW(sp, ij); TW(ij, gi); TW(ij, t0a); TW(t0a, ral);
    int go = TN(x + 140, y + 120), t0b = TN(x + 180, y + 120), rbl = TN(x + 200, y + 120); TW(go, t0b); TW(t0b, rbl);
    int rar = TN(x + 280, y + 40), nam = TN(x + 320, y + 40), nap = TN(x + 320, y - 40), aj = TN(x + 360, y - 40), aj2 = TN(x + 360, y + 40), ta = TN(x + 480, y + 40);
    TW(rar, nam); TW(nap, aj); TW(aj, aj2); TW(aj2, ta);
    int rbr = TN(x + 280, y + 120), bj = TN(x + 300, y + 120), bj2 = TN(x + 300, y + 200), nbm = TN(x + 340, y + 200), nbp = TN(x + 340, y + 120), tb = TN(x + 480, y + 120);
    TW(rbr, bj); TW(bj, bj2); TW(bj2, nbm); TW(nbp, tb);
    int rxp = TN(x + 540, y + 60), rxm = TN(x + 540, y + 100), out = TN(x + 620, y + 80), lt = TN(x + 660, y + 80);
    wire_ortho(circuit, ta, rxp); wire_ortho(circuit, tb, rxm); TW(out, lt);
    data->node_ids[0] = sp; invb->node_ids[0] = gi; invb->node_ids[1] = go; rla->node_ids[0] = ral; rla->node_ids[1] = rar; rlb->node_ids[0] = rbl; rlb->node_ids[1] = rbr;
    rt0->node_ids[0] = t0a; rt0->node_ids[1] = t0b; rt->node_ids[0] = ta; rt->node_ids[1] = tb;
    na->node_ids[0] = nap; na->node_ids[1] = nam; nb->node_ids[0] = nbp; nb->node_ids[1] = nbm;
    rx->node_ids[0] = rxp; rx->node_ids[1] = rxm; rx->node_ids[2] = out; rl->node_ids[0] = lt;
    return 12;
}
#undef TN
#undef TW

// ---------------------------------------------------------------------------------------
// Texas voltage levels, and the residential / commercial services at the end of the line.
//
// Standards the numbers are sized against (see docs/RESEARCH_ERCOT_STANDARDS.md):
//   ERCOT Planning Guide 4 / Nodal Operating Guide 2 - transmission bus 0.95-1.05 pu system
//     normal (NERC TPL-001-5.1 P0), 0.90-1.10 pu post-contingency (P1-P7).
//   NERC PRC-023 relay loadability (150 % of the highest emergency rating), VAR-001 reactive
//     planning, PRC-006 / ERCOT UFLS 59.3 / 58.9 / 58.5 Hz, PRC-024 ride-through.
//   AEP Texas: 345 / 138 / 69 kV transmission and subtransmission, 34.5 / 12.47 kV distribution,
//     LTC +/-10 % in 32 steps of 0.625 %, 0.95 pf design point at the delivery point.
//   ANSI C84.1 Range A: service 114-126 V, utilization 110-125 V (120 V base); 456-504 V for 480 V.
//   NEC 210.19(A)/215.2(A) informational notes: 3 % branch, 5 % feeder + branch voltage drop.
//   IEEE 1547-2018 / ERCOT DG: the PCC stays inside ANSI C84.1 Range A while exporting.
//   IEEE 1453 / AEP distribution planning: ~3 % voltage dip for infrequent motor starts.
//
// Everything transmission-side is a single-phase (phase-to-neutral) equivalent at 60 Hz.
// ---------------------------------------------------------------------------------------
#define TN(cx, cy) circuit_find_or_create_node(circuit, (cx), (cy), 5.0f)
#define TW(a_, b_) circuit_add_wire(circuit, (a_), (b_))

// horizontal transmission line: terminals (x-40,y) and (x+40,y); returns the far node
static int line_seg(Circuit *circuit, float x, float y, int in, double mi, double r, double xr, double b_us, int model) {
    Component *t = add_tline(circuit, x, y, 0, mi, r, xr, b_us, model);
    int l = TN(x - 40, y), rr = TN(x + 40, y);
    if (in >= 0 && in != l) TW(in, l);
    t->node_ids[0] = l; t->node_ids[1] = rr;
    return rr;
}
// horizontal resistance (conductor / service drop): terminals (x-40,y),(x+40,y)
static int res_seg(Circuit *circuit, float x, float y, int in, double R) {
    Component *r = hres(circuit, x, y, R);
    int l = TN(x - 40, y), rr = TN(x + 40, y);
    if (in >= 0 && in != l) TW(in, l);
    r->node_ids[0] = l; r->node_ids[1] = rr;
    return rr;
}
// series R-L shunt load from node `n` at (x,y) down to ground (L = 0 -> resistor only)
static Component *rl_load(Circuit *circuit, float x, float y, int n, double R, double L) {
    Component *r = add_comp(circuit, COMP_RESISTOR, x, y + 40, 90);          // (x,y)-(x,y+80)
    r->props.resistor.resistance = R;
    int t = TN(x, y), m = TN(x, y + 80);
    if (n >= 0 && n != t) TW(n, t);
    r->node_ids[0] = t;
    if (L > 0) {
        Component *l = add_comp(circuit, COMP_INDUCTOR, x, y + 120, 90);     // (x,y+80)-(x,y+160)
        l->props.inductor.inductance = L;
        int bt = TN(x, y + 160);
        Component *g = add_comp(circuit, COMP_GROUND, x, y + 180, 0);
        r->node_ids[1] = m; l->node_ids[0] = m; l->node_ids[1] = bt; g->node_ids[0] = bt;
    } else {
        Component *g = add_comp(circuit, COMP_GROUND, x, y + 100, 0);        // terminal (x,y+80)
        r->node_ids[1] = m; g->node_ids[0] = m;
    }
    return r;
}

// 1. AEP Texas 69 kV subtransmission: 20 mi of 336 ACSR into 20 MVA at 0.95 pf lag
static int place_tx_69kv(Circuit *circuit, float x, float y) {
    Component *v = ac_source(circuit, x, y, 56340.0); if (!v) return 0;      // 69 kV L-L -> 39.84 kV L-N -> 56.34 kVpk
    int sp = TN(x, y + 20);
    v->node_ids[0] = sp;
    int bus = line_seg(circuit, x + 160, y + 20, sp, 20.0, 0.306, 0.75, 5.4, 1);   // 336.4 ACSR Linnet
    int b2 = TN(x + 300, y + 20); TW(bus, b2);
    rl_load(circuit, x + 300, y + 20, b2, 226.2, 197.1e-3);                  // 20 MVA 3ph at 0.95 pf lag
    return 8;
}

// 2. Texas voltage ladder: 345 -> 138 -> 69 -> 12.47 kV -> 240 V, a tap load at every level
static int place_tx_ladder(Circuit *circuit, float x, float y) {
    // per row: [0] line mi, r, x, b; [1] tap R; [2] transformer ratio
    Component *v = ac_source(circuit, x, y, 281700.0); if (!v) return 0;     // 345 kV L-L -> 199.2 kV L-N
    int in = TN(x, y + 20); v->node_ids[0] = in;
    static const double mi[4] = { 30, 20, 10, 3 };
    static const double rr[4] = { 0.06, 0.13, 0.306, 0.30 };
    static const double xx[4] = { 0.55, 0.72, 0.75, 0.65 };
    static const double bb[4] = { 8.0, 6.0, 5.4, 0.0 };
    static const double tap[4] = { 396.8, 190.4, 317.4, 51.84 };             // 300 / 100 / 15 / 3 MW three-phase
    static const double ratio[4] = { 0.4, 0.5, 0.189735, 0.0333333 };        // 345/138, 138/69, 69/12.47 with LTC +5 %, 7.2 kV/240 V
    static const char *lbl[4] = { "345 kV bus (0.99 pu)", "138 kV bus (0.97 pu)", "69 kV bus (0.96 pu)", "12.47 kV bus (0.99 pu, LTC +5 %)" };
    for (int k = 0; k < 4; k++) {
        float ry = y + 20 + k * 260;
        int bus = line_seg(circuit, x + 160, ry, in, mi[k], rr[k], xx[k], bb[k], 1);
        int b2 = TN(x + 300, ry); TW(bus, b2);
        rl_load(circuit, x + 300, ry, b2, tap[k], 0);
        add_label(circuit, x + 120, ry - 60, lbl[k]);   /* the line label now sits above its symbol */
        int sec = xfmr_row(circuit, x + 520, ry, ratio[k], b2);              // P1(x+470,ry) S1(x+570,ry)
        if (k < 3) {                                                        // carry the secondary down to the next row
            int d1 = TN(x + 620, ry), d2 = TN(x + 620, ry + 220), d3 = TN(x, ry + 220), d4 = TN(x, ry + 260);
            TW(sec, d1); TW(d1, d2); TW(d2, d3); TW(d3, d4);
            in = d4;
        } else {
            int serv = res_seg(circuit, x + 660, ry, sec, 0.05);             // 100 ft 4/0 AL service drop
            int h = TN(x + 800, ry); TW(serv, h);
            rl_load(circuit, x + 800, ry, h, 5.76, 0);                       // 10 kW house at 240 V
            add_label(circuit, x + 640, ry - 30, "240 V service (117.7 V per leg)");
        }
    }
    return 40;
}

// 3. CREZ wind collector: two 34.5 kV strings -> 6 mi collector -> 34.5/345 kV GSU -> 30 mi 345 kV to the grid
static int place_tx_wind(Circuit *circuit, float x, float y) {
    Component *g1 = ac_source(circuit, x, y, 29300.0); if (!g1) return 0;    // string A behind its pad transformer, +3.5 %
    g1->props.ac_voltage.phase = 6.0;
    Component *g2 = ac_source(circuit, x, y + 200, 29300.0);
    g2->props.ac_voltage.phase = 6.0;
    int s1 = TN(x, y + 20), s2 = TN(x, y + 220);
    g1->node_ids[0] = s1; g2->node_ids[0] = s2;
    int a1 = res_seg(circuit, x + 100, y + 20, s1, 1.0);                     // string A pad transformer + cable
    Component *la = add_comp(circuit, COMP_INDUCTOR, x + 200, y + 20, 0); la->props.inductor.inductance = 5.3e-3;
    int al = TN(x + 160, y + 20), ar = TN(x + 240, y + 20); TW(a1, al);
    la->node_ids[0] = al; la->node_ids[1] = ar;
    Component *sw = add_comp(circuit, COMP_SPST_SWITCH, x + 320, y + 220, 0);   // string B disconnect (closed)
    sw->props.switch_spst.closed = true;
    int b1 = res_seg(circuit, x + 100, y + 220, s2, 1.0);
    Component *lb = add_comp(circuit, COMP_INDUCTOR, x + 200, y + 220, 0); lb->props.inductor.inductance = 5.3e-3;
    int bl = TN(x + 160, y + 220), br = TN(x + 240, y + 220); TW(b1, bl);
    lb->node_ids[0] = bl; lb->node_ids[1] = br;
    int swl = TN(x + 280, y + 220), swr = TN(x + 360, y + 220); TW(br, swl);
    sw->node_ids[0] = swl; sw->node_ids[1] = swr;
    int coll = TN(x + 420, y + 20), cb = TN(x + 420, y + 220);              // 34.5 kV collector bus
    TW(ar, coll); TW(swr, cb); TW(cb, coll);
    int cf = line_seg(circuit, x + 520, y + 20, coll, 6.0, 0.15, 0.12, 0.0, 0);   // 6 mi 1000 kcmil collector cable
    int gsu = xfmr_row(circuit, x + 700, y + 20, 10.0, cf);                 // 34.5 -> 345 kV GSU (P1 x+650, S1 x+750)
    int poi = line_seg(circuit, x + 840, y + 20, gsu, 30.0, 0.06, 0.55, 8.0, 1);  // 30 mi 345 kV to the POI
    Component *grid = ac_source(circuit, x + 920, y + 60, 281700.0);        // ERCOT 345 kV bus, + terminal (x+920,y+80)
    int gp = TN(x + 920, y + 80), pj = TN(x + 920, y + 20);
    TW(poi, pj); TW(pj, gp);
    grid->node_ids[0] = gp;
    return 20;
}

// 4. AEP 13.8 kV industrial service: 13.8/4.16 kV plant transformer, motor bus + 480 V shop feeder
static int place_tx_plant(Circuit *circuit, float x, float y) {
    Component *v = ac_source(circuit, x, y, 11267.0); if (!v) return 0;      // 13.8 kV L-L -> 7.97 kV L-N -> 11.27 kVpk
    int sp = TN(x, y + 20); v->node_ids[0] = sp;
    int feed = res_seg(circuit, x + 120, y + 20, sp, 1.2);                   // 2 mi 4/0 primary
    int bus = TN(x + 200, y + 20); TW(feed, bus);
    int mv = xfmr_row(circuit, x + 340, y + 20, 0.30145, bus);              // 13.8/4.16 kV (4.16/13.8)
    int m2 = TN(x + 460, y + 20); TW(mv, m2);
    rl_load(circuit, x + 460, y + 20, m2, 5.77, 3.06e-3);                    // 2500 hp motor bus, 0.88 pf
    int lv = xfmr_row(circuit, x + 640, y + 20, 0.11538, m2);               // 4.16 kV -> 480 V shop
    int l2 = res_seg(circuit, x + 760, y + 20, lv, 0.02);                   // 200 ft of 480 V feeder
    rl_load(circuit, x + 840, y + 20, l2, 2.56, 0.84e-3);                    // 300 kVA shop load at 0.95 pf
    return 16;
}

// 5. 240/120 V residential service: centre-tapped pole transformer, unbalanced legs, neutral conductor
static int place_res_service(Circuit *circuit, float x, float y) {
    Component *v = ac_source(circuit, x, y, 10182.0); if (!v) return 0;      // 12.47Y/7.2 kV primary, 7.2 kV L-N
    int pri = TN(x, y + 20); v->node_ids[0] = pri;
    Component *ta = add_comp(circuit, COMP_TRANSFORMER, x + 200, y + 40, 0);   // P1(150,20) P2(150,60) S1(250,20) S2(250,60)
    Component *tb = add_comp(circuit, COMP_TRANSFORMER, x + 200, y + 200, 0);  // P1(150,180) P2(150,220) S1(250,180) S2(250,220)
    ta->props.transformer.turns_ratio = 0.0166667; tb->props.transformer.turns_ratio = 0.0166667;
    int p1a = TN(x + 150, y + 20), p2a = TN(x + 150, y + 60), p1b = TN(x + 150, y + 180), p2b = TN(x + 150, y + 220);
    // Branch upstream of both primary windings. Each P2 has its own
    // neutral symbol so the P1 feed never runs through a return pin.
    int feed = TN(x + 60, y + 20);
    TW(pri, feed); TW(feed, p1a);
    wire_ortho(circuit, p1b, feed);
    Component *ga = add_comp(circuit, COMP_GROUND, x + 110, y + 120, 0);
    Component *gb = add_comp(circuit, COMP_GROUND, x + 110, y + 280, 0);
    connect_terminals(circuit, ta, 1, ga, 0);
    connect_terminals(circuit, tb, 1, gb, 0);
    int s1a = TN(x + 250, y + 20), s2a = TN(x + 250, y + 60), s1b = TN(x + 250, y + 180), s2b = TN(x + 250, y + 220);
    ta->node_ids[0] = p1a; ta->node_ids[1] = p2a; ta->node_ids[2] = s1a; ta->node_ids[3] = s2a;
    tb->node_ids[0] = p1b; tb->node_ids[1] = p2b; tb->node_ids[2] = s1b; tb->node_ids[3] = s2b;
    int ct = TN(x + 300, y + 120);                                           // centre tap = system neutral
    TW(s2a, TN(x + 300, y + 60)); TW(TN(x + 300, y + 60), ct); TW(ct, TN(x + 300, y + 180)); TW(TN(x + 300, y + 180), s1b);
    int l1 = res_seg(circuit, x + 400, y + 20, s1a, 0.02);                   // 100 ft 4/0 AL triplex, L1
    int l2 = res_seg(circuit, x + 400, y + 220, s2b, 0.02);                  // L2
    int nn = res_seg(circuit, x + 400, y + 120, ct, 0.02);                   // neutral conductor
    Component *gn = add_comp(circuit, COMP_GROUND, x + 440, y + 160, 0);     // grounded neutral at the panel, terminal (440,140)
    int np = TN(x + 440, y + 120), ng = TN(x + 440, y + 140); TW(nn, np); TW(np, ng);
    gn->node_ids[0] = ng;
    Component *r1 = add_comp(circuit, COMP_RESISTOR, x + 520, y + 60, 90);   // L1-N 1.2 kW: (520,20)-(520,100)
    r1->props.resistor.resistance = 12.0;
    int r1t = TN(x + 520, y + 20), r1b = TN(x + 520, y + 100);
    TW(l1, r1t);
    r1->node_ids[0] = r1t; r1->node_ids[1] = r1b;
    Component *r2 = add_comp(circuit, COMP_RESISTOR, x + 520, y + 160, 90);  // L2-N 600 W: (520,120)-(520,200)
    r2->props.resistor.resistance = 24.0;
    int r2t = TN(x + 520, y + 120), r2b = TN(x + 520, y + 200);
    TW(r1b, r2t); TW(np, r2t);                                               // both returns land on the neutral
    int l2j = TN(x + 520, y + 220); TW(r2b, l2j); TW(l2j, l2);
    r2->node_ids[0] = r2t; r2->node_ids[1] = r2b;
    Component *r3 = add_comp(circuit, COMP_RESISTOR, x + 620, y + 120, 90);  // 240 V range 4.8 kW: (620,80)-(620,160)
    r3->props.resistor.resistance = 12.0;
    int r3t = TN(x + 620, y + 80), r3b = TN(x + 620, y + 160), r3j = TN(x + 620, y + 20), r3k = TN(x + 620, y + 220);
    TW(r1t, r3j); TW(r3j, r3t);
    TW(r3b, r3k); TW(r3k, l2j);
    r3->node_ids[0] = r3t; r3->node_ids[1] = r3b;
    return 19;
}

// 6. 120 V branch circuits: 100 ft of #14 and 100 ft of #10 feeding the same 12 A load (NEC 210.19(A))
static int place_res_branch(Circuit *circuit, float x, float y) {
    Component *v = ac_source(circuit, x, y, 169.71); if (!v) return 0;       // 120 V rms
    int sp = TN(x, y + 20); v->node_ids[0] = sp;
    int p14 = res_seg(circuit, x + 140, y + 20, sp, 0.505);                  // #14 Cu, 100 ft, both conductors
    int n14 = TN(x + 240, y + 20); TW(p14, n14);
    rl_load(circuit, x + 240, y + 20, n14, 10.0, 0);                         // 12 A load
    int t1 = TN(x + 100, y + 20), b2 = TN(x + 100, y + 220); TW(t1, b2);    // tap the panel, not the source's return
    int p10 = res_seg(circuit, x + 140, y + 220, b2, 0.200);                 // #10 Cu, 100 ft
    int n10 = TN(x + 240, y + 220); TW(p10, n10);
    rl_load(circuit, x + 240, y + 220, n10, 10.0, 0);
    return 10;
}

// 7. AC compressor start: 5-ton unit, LRA 104 A, on a long rural 240 V service (IEEE 1453 flicker)
static int place_res_acstart(Circuit *circuit, float x, float y) {
    Component *v = ac_source(circuit, x, y, 339.41); if (!v) return 0;       // 240 V rms
    int sp = TN(x, y + 20); v->node_ids[0] = sp;
    int sr = res_seg(circuit, x + 120, y + 20, sp, 0.20);                    // transformer + 200 ft service
    Component *ls = add_comp(circuit, COMP_INDUCTOR, x + 220, y + 20, 0); ls->props.inductor.inductance = 0.318e-3;
    int ll = TN(x + 180, y + 20), lr = TN(x + 260, y + 20); TW(sr, ll);
    ls->node_ids[0] = ll; ls->node_ids[1] = lr;
    int bus = TN(x + 320, y + 20); TW(lr, bus);                              // house panel
    rl_load(circuit, x + 320, y + 20, bus, 28.8, 0);                         // 2 kW of lighting / receptacles
    Component *sw = fault_switch(circuit, x + 460, y + 20, 0.050, 0.120, 0.400);   // IN(420,20) OUT(500,20): compressor contactor
    TW(bus, TN(x + 420, y + 20)); sw->node_ids[0] = TN(x + 420, y + 20);
    int mtr = TN(x + 500, y + 20); sw->node_ids[1] = mtr;
    int m2 = TN(x + 560, y + 20); TW(mtr, m2);
    rl_load(circuit, x + 560, y + 20, m2, 1.15, 5.30e-3);                    // locked rotor: 104 A at 0.5 pf
    return 14;
}

// 8. Rooftop solar backfeed: 7.6 kW inverter exporting into the service impedance (IEEE 1547 / ANSI C84.1)
static int place_res_solar(Circuit *circuit, float x, float y) {
    Component *v = ac_source(circuit, x, y, 339.41); if (!v) return 0;       // utility 240 V
    int sp = TN(x, y + 20); v->node_ids[0] = sp;
    int sr = res_seg(circuit, x + 140, y + 20, sp, 0.25);                    // 25 kVA transformer + 150 ft drop
    int pcc = TN(x + 240, y + 20); TW(sr, pcc);                              // point of common coupling
    rl_load(circuit, x + 240, y + 20, pcc, 57.6, 0);                         // 1 kW house load
    Component *inv = add_comp(circuit, COMP_AC_CURRENT, x + 400, y + 100, 180);   // rotated: -(400,60) +(400,140) injects up
    inv->props.ac_current.amplitude = 44.8; inv->props.ac_current.frequency = 60.0;   // 7.6 kW at unity pf
    Component *gi = add_comp(circuit, COMP_GROUND, x + 400, y + 160, 0);
    wire_ortho(circuit, pcc, create_node_at(circuit, inv, 1));
    connect_terminals(circuit, inv, 0, gi, 0);
    return 11;
}

// 9. 480Y/277 V commercial service: 3-phase motor plus 277 V lighting
static int place_com_480y(Circuit *circuit, float x, float y) {
    static const float ry[3] = { 40, 260, 480 };   // R-L loads are 160 px tall: keep the rows clear
    int out[3];
    Component *g = three_phase_fanout(circuit, x, y, 391.9, 0.0, ry, out);   // 277 V L-N
    if (!g) return 0;
    static const char *ph[3] = { "A", "B", "C" };
    for (int k = 0; k < 3; k++) {
        float py = y + ry[k];
        int f = res_seg(circuit, x + 240, py, out[k], 0.03);                 // 200 ft feeder per phase
        int bus = TN(x + 320, py); TW(f, bus);
        rl_load(circuit, x + 320, py, bus, 3.62, 6.42e-3);                   // 30 hp motor, 0.85 pf, per phase
        add_label(circuit, x + 270, py - 30, ph[k]);
        if (k == 0) {                                                        // 277 V lighting on phase A only
            int lt = TN(x + 480, py); TW(bus, TN(x + 440, py)); TW(TN(x + 440, py), lt);
            rl_load(circuit, x + 480, py, lt, 12.8, 0);                      // 6 kW of 277 V lighting
        }
    }
    return 24;
}

// 10. 208Y/120 V panel: unbalanced loads and the neutral conductor (NEC 220.61)
static int place_com_208y(Circuit *circuit, float x, float y) {
    static const float ry[3] = { 40, 180, 320 };
    int out[3];
    Component *g = three_phase_fanout(circuit, x, y, 169.71, 0.0, ry, out);  // 120 V L-N
    if (!g) return 0;
    static const double load[3] = { 6.0, 10.0, 20.0 };                       // 20 A, 12 A, 6 A
    static const char *ph[3] = { "A 20 A", "B 12 A", "C 6 A" };
    int neutral = TN(x + 520, y + 180);
    for (int k = 0; k < 3; k++) {
        float py = y + ry[k];
        int f = res_seg(circuit, x + 240, py, out[k], 0.05);                 // branch conductors
        int bus = TN(x + 320, py); TW(f, bus);
        Component *r = add_comp(circuit, COMP_RESISTOR, x + 400, py, 0);     // (360,py)-(440,py)
        r->props.resistor.resistance = load[k];
        int rl_ = TN(x + 360, py), rr_ = TN(x + 440, py); TW(bus, rl_);
        r->node_ids[0] = rl_; r->node_ids[1] = rr_;
        int j = TN(x + 480, py), j2 = TN(x + 520, py); TW(rr_, j); TW(j, j2); if (j2 != neutral) TW(j2, neutral);
        add_label(circuit, x + 340, py - 30, ph[k]);
    }
    Component *rn = add_comp(circuit, COMP_RESISTOR, x + 600, y + 180, 0);   // shared neutral back to the transformer
    rn->props.resistor.resistance = 0.05;
    TW(neutral, create_node_at(circuit, rn, 0));
    Component *gn = add_comp(circuit, COMP_GROUND, x + 680, y + 220, 0);
    connect_terminals(circuit, rn, 1, gn, 0);
    return 22;
}

// 11. Power factor correction: 277 V commercial motor with a switchable capacitor bank
static int place_com_pfc(Circuit *circuit, float x, float y) {
    Component *v = add_comp(circuit, COMP_AC_VOLTAGE, x, y + 60, 0);        // +(x,y+20) -(x,y+100)
    if (!v) return 0;
    v->props.ac_voltage.amplitude = 391.9; v->props.ac_voltage.frequency = 60.0;   // 277 V L-N
    Component *sense = add_comp(circuit, COMP_RESISTOR, x, y + 160, 90);     // supply-return shunt: (x,y+120)-(x,y+200)
    sense->props.resistor.resistance = 0.05;
    Component *gs = add_comp(circuit, COMP_GROUND, x, y + 220, 0);
    int sp = TN(x, y + 20), vm = TN(x, y + 100), st = TN(x, y + 120), sb = TN(x, y + 200);
    TW(vm, st);
    v->node_ids[0] = sp; v->node_ids[1] = vm;
    sense->node_ids[0] = st; sense->node_ids[1] = sb; gs->node_ids[0] = sb;
    int bus = TN(x + 240, y + 20); TW(sp, bus);
    rl_load(circuit, x + 240, y + 20, bus, 1.727, 4.04e-3);                  // 33 kVA at 0.75 pf lag
    Component *sw = add_comp(circuit, COMP_SPST_SWITCH, x + 420, y + 20, 0); // capacitor bank switch (open)
    sw->props.switch_spst.closed = false;
    int swl = TN(x + 380, y + 20), swr = TN(x + 460, y + 20); TW(bus, swl);
    sw->node_ids[0] = swl; sw->node_ids[1] = swr;
    Component *c = add_comp(circuit, COMP_CAPACITOR, x + 520, y + 60, 90);   // (520,20)-(520,100)
    c->props.capacitor.capacitance = 478e-6;
    int ct = TN(x + 520, y + 20), cb = TN(x + 520, y + 100); TW(swr, ct);
    Component *gc = add_comp(circuit, COMP_GROUND, x + 520, y + 120, 0);
    c->node_ids[0] = ct; c->node_ids[1] = cb; gc->node_ids[0] = cb;
    add_label(circuit, x + 60, y + 300, "50 mV here = 1 A");
    return 12;
}

// 12. Standby generator transfer switch (NEC 700 / NFPA 110): utility drops, the generator picks the load up
static int place_com_ats(Circuit *circuit, float x, float y) {
    Component *u = ac_source(circuit, x, y, 339.41); if (!u) return 0;       // utility 240 V
    int up = TN(x, y + 20); u->node_ids[0] = up;
    Component *swu = fault_switch(circuit, x + 200, y + 20, 0.0, 0.050, 1.0);      // utility contactor: closed 0-50 ms
    TW(up, TN(x + 160, y + 20)); swu->node_ids[0] = TN(x + 160, y + 20);
    Component *gsrc = ac_source(circuit, x, y + 240, 339.41);               // standby generator
    int gp = TN(x, y + 260); gsrc->node_ids[0] = gp;
    Component *swg = fault_switch(circuit, x + 200, y + 260, 0.070, 0.300, 1.0);   // generator contactor: closed from 70 ms
    TW(gp, TN(x + 160, y + 260)); swg->node_ids[0] = TN(x + 160, y + 260);
    int bus = TN(x + 340, y + 20), gb = TN(x + 340, y + 260);
    swu->node_ids[1] = TN(x + 240, y + 20); TW(TN(x + 240, y + 20), bus);
    swg->node_ids[1] = TN(x + 240, y + 260); TW(TN(x + 240, y + 260), gb); TW(gb, bus);
    int f = res_seg(circuit, x + 440, y + 20, bus, 0.05);
    int lb = TN(x + 520, y + 20); TW(f, lb);
    rl_load(circuit, x + 520, y + 20, lb, 11.52, 0);                         // 5 kW life-safety load
    return 16;
}
#undef TN
#undef TW

// ---------------------------------------------------------------------------------------
// Reliability standards and simulation methods, built from four utility technical reports
// (see docs/RESEARCH_GRID_STANDARDS.md):
//   NERC TPL-001-5.1 contingency voltage envelopes, TPL-008-1 extreme temperature,
//   PRC-029-1 / ERCOT NOGRR-245 / IEEE 2800 inverter ride-through, FAC-008-5 facility
//   ratings, AEP BOLD line geometry, BAL-001-TRE-2 governor droop and the swing equation,
//   Kron reduction and the R/X limits of fast decoupled power flow, and the CIP-014-2
//   supervised perimeter alarm loop.
// ---------------------------------------------------------------------------------------
#define TN(cx, cy) circuit_find_or_create_node(circuit, (cx), (cy), 5.0f)
#define TW(a_, b_) circuit_add_wire(circuit, (a_), (b_))

// 1. NERC TPL-001-5.1: two parallel 345 kV lines; open one and the bus leaves the P0 envelope
static int place_gs_n1(Circuit *circuit, float x, float y) {
    Component *v = ac_source(circuit, x, y, 281700.0); if (!v) return 0;
    int sp = TN(x, y + 20); v->node_ids[0] = sp;
    int tap = TN(x + 60, y + 20); TW(sp, tap);                                      // shared tap for both circuits
    int a = line_seg(circuit, x + 160, y + 20, tap, 200.0, 0.06, 0.55, 8.0, 1);     // circuit 1
    Component *sw = add_comp(circuit, COMP_SPST_SWITCH, x + 300, y + 180, 0);       // circuit 2 breaker (closed)
    sw->props.switch_spst.closed = true;
    int b1 = TN(x + 60, y + 180); TW(tap, b1);
    int b = line_seg(circuit, x + 160, y + 180, b1, 200.0, 0.06, 0.55, 8.0, 1);      // circuit 2
    int swl = TN(x + 260, y + 180), swr = TN(x + 340, y + 180); TW(b, swl);
    sw->node_ids[0] = swl; sw->node_ids[1] = swr;
    int bus = TN(x + 400, y + 20), bj = TN(x + 400, y + 180); TW(a, bus); TW(swr, bj); TW(bj, bus);
    rl_load(circuit, x + 520, y + 20, bus, 350.0, 0);                                // 340 MW three-phase
    return 12;
}

// 2. PRC-029-1 / ERCOT NOGRR-245: a fault drags the POI down; the inverter must keep injecting
static int place_gs_ibr(Circuit *circuit, float x, float y) {
    Component *v = ac_source(circuit, x, y, 281700.0); if (!v) return 0;             // 345 kV grid
    int sp = TN(x, y + 20); v->node_ids[0] = sp;
    int poi = res_seg(circuit, x + 120, y + 20, sp, 20.0);                           // grid source impedance
    int bus = TN(x + 220, y + 20); TW(poi, bus);
    rl_load(circuit, x + 220, y + 20, bus, 400.0, 0);                                // local load
    Component *fs = fault_switch(circuit, x + 380, y + 20, 0.100, 0.150, 1.0);       // 150 ms fault at 100 ms
    TW(bus, TN(x + 340, y + 20)); fs->node_ids[0] = TN(x + 340, y + 20);
    int fo = TN(x + 420, y + 20); fs->node_ids[1] = fo;
    Component *rf = add_comp(circuit, COMP_RESISTOR, x + 460, y + 60, 90);           // fault impedance
    rf->props.resistor.resistance = 8.0;
    int rft = TN(x + 460, y + 20), rfb = TN(x + 460, y + 100); TW(fo, rft);
    Component *gf = add_comp(circuit, COMP_GROUND, x + 460, y + 120, 0);
    rf->node_ids[0] = rft; rf->node_ids[1] = rfb; gf->node_ids[0] = rfb;
    Component *trip = add_comp(circuit, COMP_SPST_SWITCH, x + 620, y + 20, 0);       // inverter breaker (closed)
    trip->props.switch_spst.closed = true;
    int tl = TN(x + 580, y + 20), tr = TN(x + 660, y + 20);
    int tap0 = TN(x + 280, y + 20), tap1 = TN(x + 280, y + 220), tap2 = TN(x + 560, y + 220), tap3 = TN(x + 560, y + 20);
    TW(bus, tap0); TW(tap0, tap1); TW(tap1, tap2); TW(tap2, tap3); TW(tap3, tl);   // route clear of the fault switch
    trip->node_ids[0] = tl; trip->node_ids[1] = tr;
    Component *inv = add_comp(circuit, COMP_AC_CURRENT, x + 720, y + 100, 180);      // -(720,60) +(720,140)
    inv->props.ac_current.amplitude = 400.0; inv->props.ac_current.frequency = 60.0;
    Component *gi = add_comp(circuit, COMP_GROUND, x + 720, y + 160, 0);
    wire_ortho(circuit, tr, create_node_at(circuit, inv, 1));
    connect_terminals(circuit, inv, 0, gi, 0);
    return 16;
}

// 3. AEP BOLD: compacted phase spacing lowers Zc = sqrt(L/C) and raises SIL by ~60 %
static int place_gs_bold(Circuit *circuit, float x, float y) {
    Component *v = ac_source(circuit, x, y, 281700.0); if (!v) return 0;
    int sp = TN(x, y + 20); v->node_ids[0] = sp;
    int tap = TN(x + 60, y + 20); TW(sp, tap);
    int a = line_seg(circuit, x + 200, y + 20, tap, 150.0, 0.06, 0.55, 8.0, 2);      // conventional: Zc 262 ohm
    int ba = TN(x + 320, y + 20); TW(a, ba);
    rl_load(circuit, x + 320, y + 20, ba, 198.4, 0);                                 // 600 MW
    int d1 = TN(x + 60, y + 260); TW(tap, d1);
    int b = line_seg(circuit, x + 200, y + 260, d1, 150.0, 0.036, 0.38, 14.5, 2);    // BOLD: Zc 162 ohm
    int bb = TN(x + 320, y + 260); TW(b, bb);
    rl_load(circuit, x + 320, y + 260, bb, 198.4, 0);
    add_label(circuit, x + 120, y - 70, "normal line: Zc 262 ohm, SIL 454 MW");
    add_label(circuit, x + 120, y + 170, "compact line: Zc 162 ohm, SIL 735 MW");
    return 14;
}

// 4. NERC TPL-008-1 / PUCT 25.55: conductor resistance rises with temperature (drag the Tmp slider)
static int place_gs_derate(Circuit *circuit, float x, float y) {
    Component *v = ac_source(circuit, x, y, 10182.0); if (!v) return 0;              // 12.47 kV feeder
    int sp = TN(x, y + 20); v->node_ids[0] = sp;
    Component *rc = hres(circuit, x + 140, y + 20, 6.0);                             // 20 mi of 1/0 ACSR
    rc->props.resistor.ideal = false;                                                // enable the temperature model
    rc->props.resistor.temp_coeff = 4030.0;                                          // aluminium: 0.00403 /degC
    int cl = TN(x + 100, y + 20), cr = TN(x + 180, y + 20); TW(sp, cl);
    rc->node_ids[0] = cl; rc->node_ids[1] = cr;
    Component *lx = add_comp(circuit, COMP_INDUCTOR, x + 260, y + 20, 0); lx->props.inductor.inductance = 34.5e-3;
    int ll = TN(x + 220, y + 20), lr = TN(x + 300, y + 20); TW(cr, ll);
    lx->node_ids[0] = ll; lx->node_ids[1] = lr;
    int bus = TN(x + 360, y + 20); TW(lr, bus);
    rl_load(circuit, x + 360, y + 20, bus, 150.0, 0);                                // 1 MW base feeder load
    Component *sw = add_comp(circuit, COMP_SPST_SWITCH, x + 500, y + 20, 0);         // summer peak block (open)
    sw->props.switch_spst.closed = false;
    int swl = TN(x + 460, y + 20), swr = TN(x + 540, y + 20); TW(bus, swl);
    sw->node_ids[0] = swl; sw->node_ids[1] = swr;
    rl_load(circuit, x + 600, y + 20, swr, 150.0, 0);                                // the summer air-conditioning block
    return 14;
}

// 5. NERC FAC-008-5: the rating of a path is the rating of its most limiting element
static int place_gs_facrate(Circuit *circuit, float x, float y) {
    Component *v = ac_source(circuit, x, y, 112670.0); if (!v) return 0;             // 138 kV
    int sp = TN(x, y + 20); v->node_ids[0] = sp;
    static const double R[4]   = { 2.0, 0.05, 0.02, 0.03 };
    static const double rate[4] = { 1600e3, 40e3, 8e3, 50e3 };   // peak limits: the simulator compares instantaneous P, which is 2x the average for a sine
    static const char *nm[4] = { "line conductor 800 kW", "breaker 20 kW", "CT 4 kW", "buswork 25 kW" };   // average ratings, shown to the reader
    int n = sp;
    for (int k = 0; k < 4; k++) {
        Component *r = hres(circuit, x + 120 + k * 140, y + 20, R[k]);
        r->props.resistor.power_rating = rate[k];                                    // explicit: the post-pass leaves these alone
        int l = TN(x + 80 + k * 140, y + 20), rr = TN(x + 160 + k * 140, y + 20);
        if (n != l) TW(n, l);
        r->node_ids[0] = l; r->node_ids[1] = rr;
        add_label(circuit, x + 80 + k * 140, y - 20 - (k % 2) * 26, nm[k]);
        n = rr;
    }
    int bus = TN(x + 640, y + 20); TW(n, bus);
    rl_load(circuit, x + 640, y + 20, bus, 199.0, 0);                                // 400 A
    Component *sw = add_comp(circuit, COMP_SPST_SWITCH, x + 740, y + 20, 0);         // extra block (open)
    sw->props.switch_spst.closed = false;
    int swl = TN(x + 700, y + 20), swr = TN(x + 780, y + 20); TW(bus, swl);
    sw->node_ids[0] = swl; sw->node_ids[1] = swr;
    rl_load(circuit, x + 820, y + 20, swr, 799.0, 0);                               // closing the switch takes the path to 500 A
    return 16;
}

// 6. Kron reduction: eliminating an interior node is exactly the Y -> delta transform
static int place_gs_kron(Circuit *circuit, float x, float y) {
    // -- Y network: source -> Ra -> interior -> Rb -> load 1, interior -> Rc -> load 2
    Component *v1 = ac_source(circuit, x, y, 169.71); if (!v1) return 0;
    int s1 = TN(x, y + 20); v1->node_ids[0] = s1;
    int ia = res_seg(circuit, x + 140, y + 20, s1, 10.0);                            // Ra
    int mid = TN(x + 220, y + 20); TW(ia, mid);                                      // the interior (zero-injection) node
    int b1 = res_seg(circuit, x + 320, y + 20, mid, 10.0);                           // Rb
    int l1 = TN(x + 400, y + 20); TW(b1, l1);
    rl_load(circuit, x + 400, y + 20, l1, 40.0, 0);
    int mj = TN(x + 220, y + 140); TW(mid, mj);
    int c1 = res_seg(circuit, x + 320, y + 140, mj, 10.0);                           // Rc
    int l2 = TN(x + 400, y + 140); TW(c1, l2);
    rl_load(circuit, x + 400, y + 140, l2, 25.0, 0);
    add_label(circuit, x + 60, y - 20, "Y network");
    // -- the Kron-reduced (delta) equivalent, driven identically
    Component *v2 = ac_source(circuit, x, y + 320, 169.71);
    int s2 = TN(x, y + 340); v2->node_ids[0] = s2;
    int s2b = TN(x + 60, y + 340), s2c = TN(x + 60, y + 460); TW(s2, s2b); TW(s2b, s2c);
    int d1 = res_seg(circuit, x + 200, y + 340, s2b, 30.0);                          // R12 = Ra + Rb + Ra Rb / Rc
    int m1 = TN(x + 280, y + 340); TW(d1, m1);
    rl_load(circuit, x + 280, y + 340, m1, 40.0, 0);
    int d2 = res_seg(circuit, x + 200, y + 460, s2c, 30.0);                          // R13
    int m2 = TN(x + 280, y + 460); TW(d2, m2);
    rl_load(circuit, x + 280, y + 460, m2, 25.0, 0);
    Component *r23 = add_comp(circuit, COMP_RESISTOR, x + 400, y + 400, 90);         // R23 between the two boundary buses
    r23->props.resistor.resistance = 30.0;
    int rt = TN(x + 400, y + 360), rb = TN(x + 400, y + 440);
    TW(m1, TN(x + 400, y + 340)); TW(TN(x + 400, y + 340), rt);
    TW(rb, TN(x + 400, y + 460)); TW(TN(x + 400, y + 460), m2);
    r23->node_ids[0] = rt; r23->node_ids[1] = rb;
    add_label(circuit, x + 60, y + 300, "reduced to a delta");
    return 22;
}

// 7. Fast decoupled power flow assumes R/X << 1: watch it break on a distribution feeder
static int place_gs_rx(Circuit *circuit, float x, float y) {
    Component *v = ac_source(circuit, x, y, 169.71); if (!v) return 0;
    int sp = TN(x, y + 20); v->node_ids[0] = sp;
    int rxtap = TN(x + 60, y + 20); TW(sp, rxtap);
    Component *rt = hres(circuit, x + 140, y + 20, 1.0);                             // transmission-like: R/X = 0.09
    int tl = TN(x + 100, y + 20), tr = TN(x + 180, y + 20); TW(rxtap, tl);
    rt->node_ids[0] = tl; rt->node_ids[1] = tr;
    Component *lt = add_comp(circuit, COMP_INDUCTOR, x + 260, y + 20, 0); lt->props.inductor.inductance = 29.0e-3;
    int ll = TN(x + 220, y + 20), lr = TN(x + 300, y + 20); TW(tr, ll);
    lt->node_ids[0] = ll; lt->node_ids[1] = lr;
    int bt = TN(x + 360, y + 20); TW(lr, bt);
    rl_load(circuit, x + 360, y + 20, bt, 200.0, 0);
    Component *sw1 = add_comp(circuit, COMP_SPST_SWITCH, x + 480, y + 20, 0);        // reactive block (open)
    sw1->props.switch_spst.closed = false;
    int s1l = TN(x + 440, y + 20), s1r = TN(x + 520, y + 20); TW(bt, s1l);
    sw1->node_ids[0] = s1l; sw1->node_ids[1] = s1r;
    rl_load(circuit, x + 580, y + 20, s1r, 0.1, 32.0e-3);                            // mostly reactive
    int d1 = TN(x + 60, y + 300); TW(rxtap, d1);
    Component *rd = hres(circuit, x + 140, y + 300, 11.0);                           // distribution-like: R/X = 1.5
    int dl = TN(x + 100, y + 300), dr = TN(x + 180, y + 300); TW(d1, dl);
    rd->node_ids[0] = dl; rd->node_ids[1] = dr;
    Component *ld = add_comp(circuit, COMP_INDUCTOR, x + 260, y + 300, 0); ld->props.inductor.inductance = 19.4e-3;
    int l2l = TN(x + 220, y + 300), l2r = TN(x + 300, y + 300); TW(dr, l2l);
    ld->node_ids[0] = l2l; ld->node_ids[1] = l2r;
    int bd = TN(x + 360, y + 300); TW(l2r, bd);
    rl_load(circuit, x + 360, y + 300, bd, 200.0, 0);
    Component *sw2 = add_comp(circuit, COMP_SPST_SWITCH, x + 480, y + 300, 0);
    sw2->props.switch_spst.closed = false;
    int s2l = TN(x + 440, y + 300), s2r = TN(x + 520, y + 300); TW(bd, s2l);
    sw2->node_ids[0] = s2l; sw2->node_ids[1] = s2r;
    rl_load(circuit, x + 580, y + 300, s2r, 0.1, 32.0e-3);
    add_label(circuit, x - 40, y - 60, "transmission line: R/X = 0.09");
    add_label(circuit, x + 60, y - 20, "distribution feeder: R/X = 1.5");
    return 24;
}

// inverting op-amp stage: Rin from in_node (input and output share y so stages chain with one wire),
// Rf and optional Cf in feedback, + input grounded. Returns the output node.
static int inv_stage(Circuit *circuit, float x, float y, int in_node, double rin, double rf, double cf) {
    Component *u = sat_opamp(circuit, x, y);                                         // -(x-40,y-20) +(x-40,y+20) OUT(x+40,y)
    if (!u) return -1;
    Component *ri = add_comp(circuit, COMP_RESISTOR, x - 100, y, 0);                 // (x-140,y)-(x-60,y)
    ri->props.resistor.resistance = rin;
    Component *rff = add_comp(circuit, COMP_RESISTOR, x - 20, y - 100, 0);           // (x-60,y-100)-(x+20,y-100)
    rff->props.resistor.resistance = rf;
    int inl = TN(x - 140, y), sj = TN(x - 60, y), sj2 = TN(x - 60, y - 20), minus = TN(x - 40, y - 20);
    int fl = TN(x - 60, y - 100), fr = TN(x + 20, y - 100), out = TN(x + 40, y);
    int oj2 = TN(x + 80, y - 100), oj = TN(x + 80, y);
    if (in_node >= 0 && in_node != inl) TW(in_node, inl);
    TW(sj, sj2); TW(sj2, minus); TW(fl, sj2); TW(fr, oj2); TW(oj2, oj); TW(oj, out);
    ri->node_ids[0] = inl; ri->node_ids[1] = sj; rff->node_ids[0] = fl; rff->node_ids[1] = fr;
    if (cf > 0) {
        Component *cc = add_comp(circuit, COMP_CAPACITOR, x - 20, y - 160, 0);       // (x-60,y-160)-(x+20,y-160)
        cc->props.capacitor.capacitance = cf;
        int cl = TN(x - 60, y - 160), cr = TN(x + 20, y - 160);
        TW(cl, fl); TW(cr, fr);
        cc->node_ids[0] = cl; cc->node_ids[1] = cr;
    }
    Component *g = add_comp(circuit, COMP_GROUND, x - 40, y + 60, 0);                // terminal (x-40,y+40)
    int gp = TN(x - 40, y + 20), gt = TN(x - 40, y + 40);
    TW(gp, gt);
    u->node_ids[0] = minus; u->node_ids[1] = gp; u->node_ids[2] = out; g->node_ids[0] = gt;
    return out;
}

// 8. BAL-001-TRE-2: the swing equation and a droop governor as an op-amp analog computer
static int place_gs_governor(Circuit *circuit, float x, float y) {
    // 1 V = 1 Hz of frequency deviation, 1 V = 0.1 pu of power
    Component *step = add_comp(circuit, COMP_PULSE_SOURCE, x, y + 60, 0);            // +(x,y+20) -(x,y+100)
    if (!step) return 0;
    step->props.pulse_source.v_low = 0; step->props.pulse_source.v_high = 0.5;       // 0.05 pu load step
    step->props.pulse_source.delay = 0.2; step->props.pulse_source.pulse_width = 8.0; step->props.pulse_source.period = 20.0;
    step->props.pulse_source.rise_time = 1e-3; step->props.pulse_source.fall_time = 1e-3;
    Component *gs = add_comp(circuit, COMP_GROUND, x, y + 140, 0);
    int sp = TN(x, y + 20); step->node_ids[0] = sp;
    connect_terminals(circuit, step, 1, gs, 0);
    int s0 = TN(x, y), in0 = TN(x + 160, y); TW(sp, s0); TW(s0, in0);
    // swing equation: 2H/f0 dDf/dt = Pm - Pe - D Df/f0   (H = 4 s, D = 1 pu, f0 = 60)
    int df = inv_stage(circuit, x + 300, y, in0, 133e3, 800e3, 10e-6);               // integrator with damping
    if (df < 0) return 0;
    Component *r2 = add_comp(circuit, COMP_RESISTOR, x + 200, y - 60, 0);            // the governor's summing input
    r2->props.resistor.resistance = 133e3;
    int r2l = TN(x + 160, y - 60), r2r = TN(x + 240, y - 60);
    r2->node_ids[0] = r2l; r2->node_ids[1] = r2r;
    TW(r2r, TN(x + 240, y));                                                         // straight down onto the summing junction
    int nf = inv_stage(circuit, x + 620, y, df, 100e3, 100e3, 0);                    // unity inverter -> -Df
    if (nf < 0) return 0;
    int pm = inv_stage(circuit, x + 940, y, nf, 90e3, 300e3, 1e-6);                  // 5 % droop + 0.3 s steam chest
    if (pm < 0) return 0;
    int f1 = TN(x + 980, y + 180), f2 = TN(x - 100, y + 180), f3 = TN(x - 100, y - 60);
    TW(pm, f1); TW(f1, f2); TW(f2, f3); TW(f3, r2l);
    return 26;
}

// 9. CIP-014-2: a supervised fence-zone loop reporting to the substation RTU
static int place_gs_pids(Circuit *circuit, float x, float y) {
    Component *v = dc_rail(circuit, x, y, 12.0); if (!v) return 0;                   // +(x,y) RTU supply
    int rail = TN(x, y);
    Component *rp = hres(circuit, x + 140, y, 2.2e3);                                // RTU input pull-up
    int pl = TN(x + 100, y), pr = TN(x + 180, y); TW(rail, pl);
    rp->node_ids[0] = pl; rp->node_ids[1] = pr;
    int di = TN(x + 240, y); TW(pr, di);                                             // the RTU digital input
    Component *rin = vres(circuit, x + 240, y + 100, 100e3);                          // RTU input impedance
    gnd_below(circuit, rin, 1, x + 240, y + 180);
    rin->node_ids[0] = TN(x + 240, y + 60); TW(di, rin->node_ids[0]);
    Component *cut = add_comp(circuit, COMP_SPST_SWITCH, x + 340, y, 0);             // fibre / cable integrity (closed)
    cut->props.switch_spst.closed = true;
    int cl = TN(x + 300, y), cr = TN(x + 380, y); TW(di, cl);
    cut->node_ids[0] = cl; cut->node_ids[1] = cr;
    Component *rz = hres(circuit, x + 460, y, 2.2e3);                                 // zone resistor, shorted by the contact
    int zl = TN(x + 420, y), zr = TN(x + 500, y); TW(cr, zl);
    rz->node_ids[0] = zl; rz->node_ids[1] = zr;
    Component *zone = fault_switch(circuit, x + 460, y + 120, 0.0, 4.0, 7.0);        // closed 0-4 s, open (alarm) 4-7 s
    zone->props.analog_switch.r_on = 1.0;
    TW(zl, TN(x + 420, y + 120)); zone->node_ids[0] = TN(x + 420, y + 120);
    TW(TN(x + 500, y + 120), zr); zone->node_ids[1] = TN(x + 500, y + 120);
    Component *eol = vres(circuit, x + 560, y + 100, 5.6e3);                          // end-of-line supervision resistor
    int et = TN(x + 560, y + 60), eb = TN(x + 560, y + 140);
    TW(zr, TN(x + 560, y)); TW(TN(x + 560, y), et);
    Component *ge = add_comp(circuit, COMP_GROUND, x + 560, y + 160, 0);
    eol->node_ids[0] = et; eol->node_ids[1] = eb; ge->node_ids[0] = eb;
    return 18;
}
#undef TN
#undef TW

// ---------------------------------------------------------------------------------------
// MOSFET curve tracers. Each device sits over a small source-sense resistor, so the probed
// node is I_D times that resistance - press the scope's Y-T button for X-Y and the traces
// become real transfer and output characteristics.
// ---------------------------------------------------------------------------------------
#define TN(cx, cy) circuit_find_or_create_node(circuit, (cx), (cy), 5.0f)
#define TW(a_, b_) circuit_add_wire(circuit, (a_), (b_))

// one device: gate on gate_node, drain through rd to the rail, source through rs to ground
static Component *curve_device(Circuit *circuit, float x, float y, int gate_node, int rail_node,
                               double vth, double kn, double rd, double rs) {
    Component *m = add_comp(circuit, COMP_NMOS, x, y, 0);                    // G(x-20,y) D(x+20,y-20) S(x+20,y+20)
    if (!m) return NULL;
    m->props.mosfet.vth = vth;
    m->props.mosfet.l = 1e-6;
    m->props.mosfet.w = (kn / m->props.mosfet.kp) * m->props.mosfet.l;       // W/L set from the device k_n
    m->props.mosfet.ideal = false;
    Component *rdr = add_comp(circuit, COMP_RESISTOR, x + 40, y - 100, 90);  // (x+40,y-140)-(x+40,y-60)
    rdr->props.resistor.resistance = rd;
    rdr->props.resistor.power_rating = 5.0;                                  // a curve tracer's load resistor is a real 5 W part
    Component *rsr = add_comp(circuit, COMP_RESISTOR, x + 40, y + 100, 90);  // (x+40,y+60)-(x+40,y+140)
    rsr->props.resistor.resistance = rs;
    Component *g = add_comp(circuit, COMP_GROUND, x + 40, y + 160, 0);
    int gt = TN(x - 20, y), d = TN(x + 20, y - 20), sN = TN(x + 20, y + 20);
    int dj = TN(x + 40, y - 20), dt = TN(x + 40, y - 60), rt = TN(x + 40, y - 140);
    int sj = TN(x + 40, y + 20), st = TN(x + 40, y + 60), sb = TN(x + 40, y + 140);
    TW(gate_node, gt); TW(d, dj); TW(dj, dt); TW(rt, rail_node);
    TW(sN, sj); TW(sj, st);
    m->node_ids[0] = gt; m->node_ids[1] = d; m->node_ids[2] = sN;
    rdr->node_ids[0] = rt; rdr->node_ids[1] = dt;
    rsr->node_ids[0] = st; rsr->node_ids[1] = sb;
    /* The ground's pin is 20 px above where it is placed, which is exactly sb. A wire to
       (x+40, y+160) ran past the pin into the symbol - a loose end per device, six across the
       two curve-tracer templates that share this. */
    g->node_ids[0] = sb;
    return m;
}

// 1. Transfer curves: one gate ramp, three different devices, each over its own sense resistor
static int place_mos_idvgs(Circuit *circuit, float x, float y) {
    Component *vdd = dc_rail(circuit, x, y - 260, 10.0); if (!vdd) return 0;   // +(x,y-260)
    int rail = TN(x, y - 260);
    Component *sweep = add_comp(circuit, COMP_TRIANGLE_WAVE, x, y + 60, 0);    // +(x,y+20) -(x,y+100)
    sweep->props.triangle_wave.amplitude = 2.0; sweep->props.triangle_wave.offset = 2.0;
    sweep->props.triangle_wave.frequency = 100.0;
    Component *gg = add_comp(circuit, COMP_GROUND, x, y + 140, 0);
    int gate = TN(x, y + 20); sweep->node_ids[0] = gate;
    connect_terminals(circuit, sweep, 1, gg, 0);
    static const double vth[3] = { 2.1,   1.6,   0.7 };
    static const double kn[3]  = { 0.105, 0.060, 1.1e-3 };
    static const double rd[3]  = { 22.0,  33.0,  1000.0 };
    static const char *nm[3] = { "2N7000: Vth 2.1 V, kn 105 mA/V2", "2N7002: Vth 1.6 V, kn 60 mA/V2", "1 um NMOS: Vth 0.7 V, kn 1.1 mA/V2" };
    int gb0 = TN(x + 60, y + 20), gb1 = TN(x + 60, y + 200);                  // gate bus runs below the devices
    TW(gate, gb0); TW(gb0, gb1);
    int gj = gb1;
    for (int k = 0; k < 3; k++) {
        float dx = x + 200 + k * 220;
        int gn = TN(dx - 60, y + 200), gu = TN(dx - 60, y), gt = TN(dx - 20, y);
        TW(gj, gn); TW(gn, gu); TW(gu, gt);
        int rn = TN(dx + 40, y - 260); TW(rail, rn);
        curve_device(circuit, dx, y, gt, rn, vth[k], kn[k], rd[k], 1.0);
        add_label(circuit, x - 80, y + 240 + k * 30, nm[k]);
        gj = gn;
        rail = rn;
    }
    return 20;
}

// 2. Output characteristics: one drain sweep, the same device at three gate voltages
static int place_mos_idvds(Circuit *circuit, float x, float y) {
    Component *sweep = add_comp(circuit, COMP_TRIANGLE_WAVE, x, y - 200, 0);   // +(x,y-240) -(x,y-160)
    if (!sweep) return 0;
    sweep->props.triangle_wave.amplitude = 3.0; sweep->props.triangle_wave.offset = 3.0;
    sweep->props.triangle_wave.frequency = 100.0;
    Component *sg = add_comp(circuit, COMP_GROUND, x, y - 120, 0);
    int rail = TN(x, y - 240); sweep->node_ids[0] = rail;
    connect_terminals(circuit, sweep, 1, sg, 0);
    static const double vgs[3] = { 2.5, 3.0, 3.5 };
    static const char *nm[3] = { "Vgs 2.5 V", "Vgs 3.0 V", "Vgs 3.5 V" };
    for (int k = 0; k < 3; k++) {
        float dx = x + 220 + k * 220;
        Component *vg = add_comp(circuit, COMP_DC_VOLTAGE, dx - 60, y + 60, 0);   // +(dx-60,y+20) -(dx-60,y+100)
        vg->props.dc_voltage.voltage = vgs[k];
        Component *gg = add_comp(circuit, COMP_GROUND, dx - 60, y + 140, 0);
        int gp = TN(dx - 60, y + 20), gu = TN(dx - 60, y), gt = TN(dx - 20, y);
        vg->node_ids[0] = gp; TW(gp, gu); TW(gu, gt);
        connect_terminals(circuit, vg, 1, gg, 0);
        int rn = TN(dx + 40, y - 240); TW(rail, rn);
        curve_device(circuit, dx, y, gt, rn, 2.1, 0.105, 0.001, 2.0);             // drain straight onto the sweep
        add_label(circuit, dx - 60, y + 200, nm[k]);
        rail = rn;
    }
    return 22;
}
#undef TN
#undef TW

// ---------------------------------------------------------------------------------------
// MOSFET amplifier family and CMOS logic at the transistor level. Shared geometry: the gate
// line is y, the NMOS sits at (x,y) with G(x-20,y) D(x+20,y-20) S(x+20,y+20), the supply rail
// runs at y-180 and ground returns are at y+160 or below.
// ---------------------------------------------------------------------------------------
#define TN(cx, cy) circuit_find_or_create_node(circuit, (cx), (cy), 5.0f)
#define TW(a_, b_) circuit_add_wire(circuit, (a_), (b_))

// gate bias divider from rail to ground, gate taken at (gx, y); returns the gate node
static int mos_gate_bias(Circuit *circuit, float gx, float y, float rail_y, int rail, double r1, double r2) {
    Component *rg1 = add_comp(circuit, COMP_RESISTOR, gx, y - 100, 90);   // (gx,y-140)-(gx,y-60)
    rg1->props.resistor.resistance = r1;
    Component *rg2 = add_comp(circuit, COMP_RESISTOR, gx, y + 60, 90);    // (gx,y+20)-(gx,y+100)
    rg2->props.resistor.resistance = r2;
    Component *g = add_comp(circuit, COMP_GROUND, gx, y + 120, 0);        // terminal (gx,y+100)
    int t1 = TN(gx, y - 140), b1 = TN(gx, y - 60), gate = TN(gx, y), t2 = TN(gx, y + 20), b2 = TN(gx, y + 100);
    int up = TN(gx, rail_y); TW(rail, up); TW(up, t1);   // along the rail, then down: no diagonal
    TW(b1, gate); TW(gate, t2);
    rg1->node_ids[0] = t1; rg1->node_ids[1] = b1; rg2->node_ids[0] = t2; rg2->node_ids[1] = b2; g->node_ids[0] = b2;
    return gate;
}
// source resistor (optionally bypassed) from the device source at (sx,y+20) down to ground
static void mos_source_leg(Circuit *circuit, float sx, float y, int src_node, double rs, double cbyp) {
    Component *r = add_comp(circuit, COMP_RESISTOR, sx, y + 100, 90);     // (sx,y+60)-(sx,y+140)
    r->props.resistor.resistance = rs;
    Component *g = add_comp(circuit, COMP_GROUND, sx, y + 160, 0);        // terminal (sx,y+140)
    int t = TN(sx, y + 60), b = TN(sx, y + 140), j = TN(sx, y + 20);
    TW(src_node, j); TW(j, t);
    r->node_ids[0] = t; r->node_ids[1] = b; g->node_ids[0] = b;
    if (cbyp > 0) {
        Component *c = add_comp(circuit, COMP_CAPACITOR, sx + 80, y + 100, 90);
        c->props.capacitor.capacitance = cbyp;
        Component *g2 = add_comp(circuit, COMP_GROUND, sx + 80, y + 160, 0);
        int ct = TN(sx + 80, y + 60), cb = TN(sx + 80, y + 140);
        TW(t, ct);
        c->node_ids[0] = ct; c->node_ids[1] = cb; g2->node_ids[0] = cb;
    }
}
/* With its gate on the right the pins are drain (x - 20, y - 20), source (x - 20, y + 20) and gate (x + 20, y). */
static Component *mos_facing(Circuit *circuit, float x, float y, double vth, double kp, bool gate_right) {
    Component *m = add_comp(circuit, COMP_NMOS, x, y, gate_right ? 180 : 0);
    if (!m) return NULL;
    m->props.mosfet.vth = vth; m->props.mosfet.kp = kp; m->props.mosfet.ideal = false;
    m->props.mosfet.source_on_top = gate_right;     /* turned round, that puts the drain back on top */
    return m;
}
static Component *mos_dev(Circuit *circuit, float x, float y, double vth, double kp) {
    return mos_facing(circuit, x, y, vth, kp, false);
}

// 1. MOSFET single-tuned amplifier: the MOSFET counterpart of the BJT one, LC tank drain load
static int place_mos_tuned(Circuit *circuit, float x, float y) {
    Component *vdd = dc_rail(circuit, x - 320, y - 180, 12.0); if (!vdd) return 0;   // +(-320,-180)
    int rail = TN(x - 320, y - 180), rgb = TN(x - 60, y - 180); TW(rail, rgb);   // chained taps
    Component *vin = add_comp(circuit, COMP_AC_VOLTAGE, x - 260, y + 60, 0);        // +(-260,20) -(-260,100)
    vin->props.ac_voltage.amplitude = 0.01; vin->props.ac_voltage.frequency = 100059.9;
    set_freq_sweep(vin, 20e3, 500e3, 0.5);
    Component *gi = add_comp(circuit, COMP_GROUND, x - 260, y + 140, 0);
    connect_terminals(circuit, vin, 1, gi, 0);
    int sp = TN(x - 260, y + 20), s1 = TN(x - 200, y + 20), s2 = TN(x - 200, y); TW(sp, s1); TW(s1, s2);
    vin->node_ids[0] = sp;
    Component *cin = add_comp(circuit, COMP_CAPACITOR, x - 160, y, 0);              // (-200,0)-(-120,0)
    cin->props.capacitor.capacitance = 10e-9;
    int cl = TN(x - 200, y), cr = TN(x - 120, y);
    cin->node_ids[0] = cl; cin->node_ids[1] = cr;
    int gate = mos_gate_bias(circuit, x - 60, y, y - 180, rgb, 1e6, 330e3);
    TW(cr, gate);
    Component *m = mos_dev(circuit, x, y, 1.5, 0.01); if (!m) return 0;
    int d = TN(x + 20, y - 20), dj = TN(x + 40, y - 20), tankb = TN(x + 40, y - 60);
    TW(d, dj); TW(dj, tankb);
    TW(gate, create_node_at(circuit, m, 0));
    m->node_ids[1] = d; m->node_ids[2] = TN(x + 20, y + 20);
    static const double val[3] = { 1e-3, 2.53e-9, 10e3 };
    int rprev = rgb;
    for (int k = 0; k < 3; k++) {                                                   // L, C, Rq in parallel
        float px = x + 40 + k * 80;   /* 60 was narrower than the tank capacitor's own label */
        Component *c = add_comp(circuit, k == 0 ? COMP_INDUCTOR : (k == 1 ? COMP_CAPACITOR : COMP_RESISTOR), px, y - 100, 90);
        if (k == 0) c->props.inductor.inductance = val[0];
        else if (k == 1) c->props.capacitor.capacitance = val[1];
        else c->props.resistor.resistance = val[2];
        int t = TN(px, y - 140), b = TN(px, y - 60), rn = TN(px, y - 180);
        TW(rprev, rn); TW(rn, t); TW(b, tankb);
        rprev = rn;
        c->node_ids[0] = t; c->node_ids[1] = b;
    }
    mos_source_leg(circuit, x + 40, y, TN(x + 20, y + 20), 470.0, 10e-6);
    Component *co = add_comp(circuit, COMP_CAPACITOR, x + 280, y - 60, 0);          // (240,-60)-(320,-60)
    co->props.capacitor.capacitance = 10e-9;
    int col = TN(x + 240, y - 60), cor = TN(x + 320, y - 60); TW(tankb, TN(x + 200, y - 60)); TW(TN(x + 200, y - 60), col);
    co->node_ids[0] = col; co->node_ids[1] = cor;
    Component *rl = add_comp(circuit, COMP_RESISTOR, x + 360, y - 20, 90);          // (360,-60)-(360,20)
    rl->props.resistor.resistance = 100e3;
    Component *gl = add_comp(circuit, COMP_GROUND, x + 360, y + 40, 0);
    int rt = TN(x + 360, y - 60), rb = TN(x + 360, y + 20); TW(cor, rt);
    rl->node_ids[0] = rt; rl->node_ids[1] = rb; gl->node_ids[0] = rb;
    return 20;
}

// 2. Common gate: signal into the source, gate held at AC ground, output at the drain
static int place_mos_cg(Circuit *circuit, float x, float y) {
    Component *vdd = dc_rail(circuit, x - 320, y - 180, 12.0); if (!vdd) return 0;
    int rail = TN(x - 320, y - 180), rail2 = TN(x + 40, y - 180); TW(rail, rail2);
    int gate = mos_gate_bias(circuit, x - 60, y, y - 180, rail, 1e6, 470e3);
    TW(gate, TN(x - 20, y));
    Component *cg = add_comp(circuit, COMP_CAPACITOR, x - 140, y + 60, 90);         // (-140,20)-(-140,100) gate bypass
    cg->props.capacitor.capacitance = 10e-6;
    Component *gg = add_comp(circuit, COMP_GROUND, x - 140, y + 120, 0);
    int ct = TN(x - 140, y + 20), cb = TN(x - 140, y + 100);
    TW(gate, TN(x - 140, y)); TW(TN(x - 140, y), ct);
    cg->node_ids[0] = ct; cg->node_ids[1] = cb; gg->node_ids[0] = cb;
    Component *m = mos_dev(circuit, x, y, 1.5, 0.01); if (!m) return 0;
    int d = TN(x + 20, y - 20), sN = TN(x + 20, y + 20);
    m->node_ids[0] = gate; m->node_ids[1] = d; m->node_ids[2] = sN;
    Component *rd = add_comp(circuit, COMP_RESISTOR, x + 40, y - 100, 90);
    rd->props.resistor.resistance = 2.2e3;
    int rt = TN(x + 40, y - 140), rb = TN(x + 40, y - 60);
    TW(rt, rail2); TW(d, TN(x + 40, y - 20)); TW(TN(x + 40, y - 20), rb);
    rd->node_ids[0] = rt; rd->node_ids[1] = rb;
    mos_source_leg(circuit, x + 40, y, sN, 3.3e3, 0);   // 0.65 mA keeps V_DS ~9 V, well into saturation
    Component *vin = add_comp(circuit, COMP_AC_VOLTAGE, x + 200, y + 220, 0);       // +(200,180) -(200,260)
    vin->props.ac_voltage.amplitude = 0.02; vin->props.ac_voltage.frequency = 10e3;
    Component *gvi = add_comp(circuit, COMP_GROUND, x + 200, y + 300, 0);
    connect_terminals(circuit, vin, 1, gvi, 0);
    Component *ci = add_comp(circuit, COMP_CAPACITOR, x + 140, y + 60, 0);
    ci->props.capacitor.capacitance = 10e-6;
    TW(TN(x + 40, y + 60), create_node_at(circuit, ci, 0));
    connect_terminals(circuit, ci, 1, vin, 0);
    Component *co = add_comp(circuit, COMP_CAPACITOR, x + 160, y - 60, 0);          // (120,-60)-(200,-60)
    co->props.capacitor.capacitance = 10e-6;
    int ol = TN(x + 120, y - 60), orr = TN(x + 200, y - 60);
    TW(rb, ol);
    co->node_ids[0] = ol; co->node_ids[1] = orr;
    Component *rl = add_comp(circuit, COMP_RESISTOR, x + 240, y - 20, 90);
    rl->props.resistor.resistance = 100e3;
    Component *gl = add_comp(circuit, COMP_GROUND, x + 240, y + 40, 0);
    int lt = TN(x + 240, y - 60), lb = TN(x + 240, y + 20); TW(orr, lt);
    rl->node_ids[0] = lt; rl->node_ids[1] = lb; gl->node_ids[0] = lb;
    return 18;
}

// 3. Cascode: a common-source device with a common-gate device stacked on its drain
static int place_mos_cascode(Circuit *circuit, float x, float y) {
    Component *vdd = dc_rail(circuit, x - 320, y - 320, 12.0); if (!vdd) return 0;
    int rail = TN(x - 320, y - 320), rail2 = TN(x + 40, y - 320); TW(rail, rail2);
    Component *vin = add_comp(circuit, COMP_AC_VOLTAGE, x - 340, y + 60, 0);
    vin->props.ac_voltage.amplitude = 0.01; vin->props.ac_voltage.frequency = 10e3;
    Component *gi = add_comp(circuit, COMP_GROUND, x - 340, y + 140, 0);
    connect_terminals(circuit, vin, 1, gi, 0);
    int sp = TN(x - 340, y + 20), s2 = TN(x - 280, y + 20); TW(sp, s2); TW(s2, TN(x - 280, y));
    vin->node_ids[0] = sp;
    Component *cin = add_comp(circuit, COMP_CAPACITOR, x - 240, y, 0);
    cin->props.capacitor.capacitance = 10e-6;
    int cl = TN(x - 280, y), cr = TN(x - 200, y);
    cin->node_ids[0] = cl; cin->node_ids[1] = cr;
    int gate1 = mos_gate_bias(circuit, x - 140, y, y - 320, rail, 1e6, 330e3);
    TW(cr, gate1);
    Component *m1 = mos_dev(circuit, x, y, 1.5, 0.01); if (!m1) return 0;           // common source
    m1->props.mosfet.ideal = true;
    int d1 = TN(x + 20, y - 20), s1n = TN(x + 20, y + 20);
    TW(gate1, create_node_at(circuit, m1, 0));
    m1->node_ids[1] = d1; m1->node_ids[2] = s1n;
    mos_source_leg(circuit, x + 40, y, s1n, 2.2e3, 10e-6);   // 0.62 mA leaves both devices saturated
    Component *m2 = mos_dev(circuit, x, y - 160, 1.5, 0.01);                        // common gate on top
    if (m2) m2->props.mosfet.ideal = true;
    int d2 = TN(x + 20, y - 180), s2n = TN(x + 20, y - 140);
    TW(d1, TN(x + 40, y - 20)); TW(TN(x + 40, y - 20), TN(x + 40, y - 140)); TW(TN(x + 40, y - 140), s2n);
    int gate2 = mos_gate_bias(circuit, x - 60, y - 160, y - 320, rail, 470e3, 1e6);
    TW(gate2, TN(x - 20, y - 160));
    m2->node_ids[0] = gate2; m2->node_ids[1] = d2; m2->node_ids[2] = s2n;
    Component *rd = add_comp(circuit, COMP_RESISTOR, x + 40, y - 260, 90);          // (40,-300)-(40,-220)
    rd->props.resistor.resistance = 3.3e3;
    int rt = TN(x + 40, y - 300), rb = TN(x + 40, y - 220);
    TW(rt, rail2); TW(d2, TN(x + 40, y - 180)); TW(TN(x + 40, y - 180), rb);
    rd->node_ids[0] = rt; rd->node_ids[1] = rb;
    Component *co = add_comp(circuit, COMP_CAPACITOR, x + 160, y - 220, 0);
    co->props.capacitor.capacitance = 10e-6;
    int ol = TN(x + 120, y - 220), orr = TN(x + 200, y - 220); TW(rb, TN(x + 80, y - 220)); TW(TN(x + 80, y - 220), ol);
    co->node_ids[0] = ol; co->node_ids[1] = orr;
    Component *rl = add_comp(circuit, COMP_RESISTOR, x + 240, y - 180, 90);
    rl->props.resistor.resistance = 100e3;
    Component *gl = add_comp(circuit, COMP_GROUND, x + 240, y - 120, 0);
    int lt = TN(x + 240, y - 220), lb = TN(x + 240, y - 140); TW(orr, lt);
    rl->node_ids[0] = lt; rl->node_ids[1] = lb; gl->node_ids[0] = lb;
    return 22;
}

// 4. MOSFET differential pair
static int place_mos_diff(Circuit *circuit, float x, float y) {
    Component *vdd = dc_rail(circuit, x - 260, y - 180, 12.0); if (!vdd) return 0;
    int rail = TN(x - 260, y - 180), railA = TN(x + 40, y - 180), railB = TN(x + 240, y - 180);
    TW(rail, railA); TW(railA, railB);
    const float mid = x + 140;
    int tail = TN(mid, y + 60);
    for (int k = 0; k < 2; k++) {
        /* The right half is the left one mirrored about the tail, so each input comes in from its own outside. */
        float side = k ? 1.0f : -1.0f, pin = mid + side * 120, load = mid + side * 100, sx2 = mid + side * 260;
        Component *m = mos_facing(circuit, mid + side * 140, y, 1.5, 0.01, k == 1); if (!m) return 0;
        int d = TN(pin, y - 20), sN = TN(pin, y + 20), gt = TN(mid + side * 160, y);
        Component *rd = add_comp(circuit, COMP_RESISTOR, load, y - 100, 90);
        rd->props.resistor.resistance = 2.2e3;
        int rt = TN(load, y - 140), rb = TN(load, y - 60);
        TW(rt, TN(load, y - 180)); TW(d, TN(load, y - 20)); TW(TN(load, y - 20), rb);
        rd->node_ids[0] = rt; rd->node_ids[1] = rb;
        m->node_ids[1] = d; m->node_ids[2] = sN;
        TW(sN, TN(pin, y + 60)); TW(TN(pin, y + 60), tail);
        Component *vin = add_comp(circuit, COMP_AC_VOLTAGE, sx2, y + 60, 0);        // +(sx2,y+20)
        vin->props.ac_voltage.amplitude = 0.02; vin->props.ac_voltage.frequency = 1000.0;
        vin->props.ac_voltage.phase = k ? 180.0 : 0.0; vin->props.ac_voltage.offset = 3.0;
        Component *gv = add_comp(circuit, COMP_GROUND, sx2, y + 140, 0);
        connect_terminals(circuit, vin, 1, gv, 0);
        int vp = TN(sx2, y + 20), vj = TN(sx2, y);
        TW(vp, vj); TW(vj, gt);
        vin->node_ids[0] = vp; m->node_ids[0] = gt;
    }
    Component *rt2 = add_comp(circuit, COMP_RESISTOR, x + 140, y + 140, 90);        // tail resistor
    rt2->props.resistor.resistance = 2.2e3;
    Component *gt2 = add_comp(circuit, COMP_GROUND, x + 140, y + 200, 0);
    int tt = TN(x + 140, y + 100), tb = TN(x + 140, y + 180); TW(tail, tt);
    rt2->node_ids[0] = tt; rt2->node_ids[1] = tb; gt2->node_ids[0] = tb;
    return 20;
}

// 5. MOSFET current mirror: a diode-connected reference device copied into a load
static int place_mos_mirror(Circuit *circuit, float x, float y) {
    Component *vdd = dc_rail(circuit, x - 260, y - 180, 12.0); if (!vdd) return 0;
    int rail = TN(x - 260, y - 180), railA = TN(x - 60, y - 180), railB = TN(x + 200, y - 180);
    TW(rail, railA); TW(railA, railB);
    Component *rref = add_comp(circuit, COMP_RESISTOR, x - 60, y - 100, 90);
    rref->props.resistor.resistance = 10e3;
    int rt = TN(x - 60, y - 140), rb = TN(x - 60, y - 60); TW(rt, railA);
    rref->node_ids[0] = rt; rref->node_ids[1] = rb;
    Component *m1 = mos_dev(circuit, x, y, 1.5, 0.01); if (!m1) return 0;
    int d1 = TN(x + 20, y - 20), s1 = TN(x + 20, y + 20), g1 = TN(x - 20, y);
    /* straight into the drain; it used to overshoot to x+40 and come back, which drew the wire
       out through the far side of the transistor */
    TW(rb, TN(x - 60, y - 20)); TW(TN(x - 60, y - 20), d1);
    TW(TN(x - 60, y - 20), TN(x - 60, y)); TW(TN(x - 60, y), g1);                   // diode connection
    m1->node_ids[0] = g1; m1->node_ids[1] = d1; m1->node_ids[2] = s1;
    Component *gs1 = add_comp(circuit, COMP_GROUND, x + 20, y + 60, 0);
    connect_terminals(circuit, m1, 2, gs1, 0);
    Component *m2 = mos_dev(circuit, x + 200, y, 1.5, 0.01);
    int d2 = TN(x + 220, y - 20), s2 = TN(x + 220, y + 20), g2 = TN(x + 180, y);
    TW(g1, TN(x - 20, y + 100)); TW(TN(x - 20, y + 100), TN(x + 180, y + 100)); TW(TN(x + 180, y + 100), g2);
    m2->node_ids[0] = g2; m2->node_ids[1] = d2; m2->node_ids[2] = s2;
    Component *gs2 = add_comp(circuit, COMP_GROUND, x + 220, y + 60, 0);
    connect_terminals(circuit, m2, 2, gs2, 0);
    Component *rl = add_comp(circuit, COMP_RESISTOR, x + 240, y - 100, 90);
    rl->props.resistor.resistance = 4.7e3;
    int lt = TN(x + 240, y - 140), lb = TN(x + 240, y - 60);
    TW(lt, TN(x + 240, y - 180)); TW(TN(x + 240, y - 180), railB); TW(d2, TN(x + 240, y - 20)); TW(TN(x + 240, y - 20), lb);
    rl->node_ids[0] = lt; rl->node_ids[1] = lb;
    return 14;
}

// 6. CMOS inverter: sweep the input and read the voltage transfer characteristic
static int place_cmos_inv(Circuit *circuit, float x, float y) {
    Component *vdd = dc_rail(circuit, x - 200, y - 180, 5.0); if (!vdd) return 0;
    int rail = TN(x - 200, y - 180), railA = TN(x + 20, y - 180); TW(rail, railA);
    Component *sweep = add_comp(circuit, COMP_TRIANGLE_WAVE, x - 200, y + 60, 0);   // +(-200,20) -(-200,100)
    sweep->props.triangle_wave.amplitude = 2.5; sweep->props.triangle_wave.offset = 2.5;
    sweep->props.triangle_wave.frequency = 1000.0;
    Component *gs = add_comp(circuit, COMP_GROUND, x - 200, y + 140, 0);
    int inn = TN(x - 200, y + 20); sweep->node_ids[0] = inn;
    connect_terminals(circuit, sweep, 1, gs, 0);
    int ij = TN(x - 200, y), gp = TN(x - 20, y - 80), gn = TN(x - 20, y + 80);
    TW(inn, ij); TW(ij, TN(x - 100, y)); TW(TN(x - 100, y), TN(x - 100, y - 80)); TW(TN(x - 100, y - 80), gp);
    TW(TN(x - 100, y), TN(x - 100, y + 80)); TW(TN(x - 100, y + 80), gn);
    Component *mp = add_comp(circuit, COMP_PMOS, x, y - 80, 0);
    mp->props.mosfet.source_on_top = true;
    mp->props.mosfet.vth = -1.0; mp->props.mosfet.kp = 0.005; mp->props.mosfet.ideal = true;
    Component *mn = add_comp(circuit, COMP_NMOS, x, y + 80, 0);                     // G(-20,80) D(20,60) S(20,100)
    mn->props.mosfet.vth = 1.0; mn->props.mosfet.kp = 0.01; mn->props.mosfet.ideal = true;
    TW(railA, create_node_at(circuit, mp, 2));
    int out = TN(x + 20, y);
    TW(create_node_at(circuit, mp, 1), out);
    TW(out, create_node_at(circuit, mn, 1));
    Component *gnd = add_comp(circuit, COMP_GROUND, x + 20, y + 140, 0);
    connect_terminals(circuit, mn, 2, gnd, 0);
    mp->node_ids[0] = gp;
    mn->node_ids[0] = gn;
    Component *cl = add_comp(circuit, COMP_CAPACITOR, x + 140, y + 40, 90);         // (140,0)-(140,80)
    cl->props.capacitor.capacitance = 20e-12;
    Component *gc = add_comp(circuit, COMP_GROUND, x + 140, y + 140, 0);
    int clt = TN(x + 140, y), clb = TN(x + 140, y + 80), gct = TN(x + 140, y + 120);
    TW(out, clt); TW(clb, gct);
    cl->node_ids[0] = clt; cl->node_ids[1] = clb; gc->node_ids[0] = gct;
    return 14;
}

// 7. CMOS NAND: two PMOS in parallel above, two NMOS in series below
static int place_cmos_nand(Circuit *circuit, float x, float y) {
    Component *vdd = dc_rail(circuit, x - 260, y - 200, 5.0); if (!vdd) return 0;
    int rail = TN(x - 260, y - 200), railA = TN(x + 20, y - 200); TW(rail, railA);
    Component *pa = logic_pulse(circuit, x - 260, y + 60, 5.0, 1e3, 0.5, 0);        // A
    Component *pb = logic_pulse(circuit, x - 260, y + 260, 5.0, 500.0, 0.5, 0);     // B, half the rate
    int an = TN(x - 260, y + 60), bn = TN(x - 260, y + 260);
    pa->node_ids[0] = an; pb->node_ids[0] = bn;
    Component *mp1 = add_comp(circuit, COMP_PMOS, x, y - 120, 0);                   // G(-20,-120) D(20,-140) S(20,-100)
    Component *mp2 = add_comp(circuit, COMP_PMOS, x + 160, y - 120, 180);
    mp1->props.mosfet.source_on_top = true;
    Component *mn1 = add_comp(circuit, COMP_NMOS, x, y + 40, 0);                    // G(-20,40) D(20,20) S(20,60)
    Component *mn2 = add_comp(circuit, COMP_NMOS, x, y + 160, 0);
    mp1->props.mosfet.vth = -1.0; mp2->props.mosfet.vth = -1.0;
    mp1->props.mosfet.kp = 0.005; mp2->props.mosfet.kp = 0.005;
    mn1->props.mosfet.kp = 0.01; mn2->props.mosfet.kp = 0.01;
    mp1->props.mosfet.ideal = mp2->props.mosfet.ideal = mn1->props.mosfet.ideal = mn2->props.mosfet.ideal = true;   // logic demo: the plain square-law model converges cleanly
    int out = TN(x + 20, y - 40);
    // The gates face outwards. Sources share the upper rail and drains share OUT.
    int p1d = TN(x + 20, y - 100), p1s = TN(x + 20, y - 140), p2d = TN(x + 140, y - 100), p2s = TN(x + 140, y - 140);
    TW(p1s, railA); TW(railA, TN(x + 140, y - 200)); TW(TN(x + 140, y - 200), p2s);
    TW(p1d, out); TW(p2d, TN(x + 140, y - 40)); TW(TN(x + 140, y - 40), out);
    int n1d = TN(x + 20, y + 20), n1s = TN(x + 20, y + 60), n2d = TN(x + 20, y + 140), n2s = TN(x + 20, y + 180);
    TW(out, n1d); TW(n1s, n2d);
    Component *gnd = add_comp(circuit, COMP_GROUND, x + 20, y + 220, 0);
    connect_terminals(circuit, mn2, 2, gnd, 0);
    Component *rbl = add_comp(circuit, COMP_RESISTOR, x + 100, y + 100, 90);        // (100,60)-(100,140): keeps the
    rbl->props.resistor.resistance = 1e6;                                           // series-stack mid node defined
    Component *gbl = add_comp(circuit, COMP_GROUND, x + 100, y + 180, 0);
    int bt = TN(x + 100, y + 60), bb = TN(x + 100, y + 140), bg = TN(x + 100, y + 160);
    TW(n1s, bt); TW(bb, bg);
    rbl->node_ids[0] = bt; rbl->node_ids[1] = bb; gbl->node_ids[0] = bg;
    int ga1 = TN(x - 20, y - 120), ga2 = TN(x - 20, y + 40), gb1 = TN(x - 20, y + 160), gb2 = TN(x + 180, y - 120);
    int a_tap = TN(x - 160, y + 40), b_tap = TN(x - 100, y + 260);
    wire_ortho(circuit, an, a_tap); TW(a_tap, ga2); wire_ortho(circuit, ga1, a_tap);
    TW(bn, b_tap); wire_ortho(circuit, gb1, b_tap);
    int far = TN(x + 400, y + 260);
    TW(b_tap, far); wire_ortho(circuit, gb2, far);
    mp1->node_ids[0] = ga1; mp1->node_ids[1] = p1d; mp1->node_ids[2] = p1s;
    mp2->node_ids[0] = gb2; mp2->node_ids[1] = p2d; mp2->node_ids[2] = p2s;
    mn1->node_ids[0] = ga2; mn1->node_ids[1] = n1d; mn1->node_ids[2] = n1s;
    mn2->node_ids[0] = gb1; mn2->node_ids[1] = n2d; mn2->node_ids[2] = n2s;
    Component *rl = add_comp(circuit, COMP_RESISTOR, x + 240, y - 40, 90);
    rl->props.resistor.resistance = 100e3;
    Component *gl = add_comp(circuit, COMP_GROUND, x + 240, y + 40, 0);
    int lt = TN(x + 240, y - 80), lb = TN(x + 240, y), lg = TN(x + 240, y + 20);
    /* Up to the load resistor's own top terminal. Running along y-40 to x+240 arrived at the
       middle of the resistor body, because that is the resistor's centre, not a pin. */
    TW(TN(x + 140, y - 40), TN(x + 200, y - 40));
    TW(TN(x + 200, y - 40), TN(x + 200, y - 80));
    TW(TN(x + 200, y - 80), lt); TW(lb, lg);
    rl->node_ids[0] = lt; rl->node_ids[1] = lb; gl->node_ids[0] = lg;
    Component *cld = add_comp(circuit, COMP_CAPACITOR, x + 320, y - 40, 90);        // (320,-80)-(320,0)
    cld->props.capacitor.capacitance = 20e-12;
    Component *gcl = add_comp(circuit, COMP_GROUND, x + 320, y + 40, 0);
    int ct2 = TN(x + 320, y - 80), cb2 = TN(x + 320, y), cg2 = TN(x + 320, y + 20);
    TW(lt, ct2); TW(cb2, cg2);
    cld->node_ids[0] = ct2; cld->node_ids[1] = cb2; gcl->node_ids[0] = cg2;
    return 18;
}

// 8. Transmission gate against a lone NMOS pass transistor
static int place_cmos_tgate(Circuit *circuit, float x, float y) {
    Component *vdd = dc_rail(circuit, x + 320, y - 200, 5.0); if (!vdd) return 0;
    int rail = TN(x + 320, y - 200);
    Component *vin = add_comp(circuit, COMP_TRIANGLE_WAVE, x - 300, y + 60, 0);
    vin->props.triangle_wave.amplitude = 2.5; vin->props.triangle_wave.offset = 2.5;
    vin->props.triangle_wave.frequency = 1000.0;
    Component *gi = add_comp(circuit, COMP_GROUND, x - 300, y + 140, 0);
    int sp = TN(x - 300, y + 20); vin->node_ids[0] = sp;
    connect_terminals(circuit, vin, 1, gi, 0);
    int sig = TN(x - 200, y + 20); TW(sp, sig);
    // -- transmission gate: NMOS gate at Vdd, PMOS gate at ground, in parallel
    Component *mn = add_comp(circuit, COMP_NMOS, x, y, 90);                          // rot 90: G(0,-20) D(-20,20) S(20,20)
    Component *mp = add_comp(circuit, COMP_PMOS, x, y + 120, 90);
    mn->props.mosfet.kp = 0.01; mp->props.mosfet.vth = -1.0; mp->props.mosfet.kp = 0.005;
    mn->props.mosfet.ideal = mp->props.mosfet.ideal = true;
    int ns = TN(x - 20, y + 20), nd = TN(x + 20, y + 20), ng = TN(x, y - 20);   // rot 90: S left, D right
    int ps = TN(x - 20, y + 140), pd = TN(x + 20, y + 140), pg = TN(x, y + 100);
    TW(sig, TN(x - 60, y + 20)); TW(TN(x - 60, y + 20), ns);
    TW(TN(x - 60, y + 20), TN(x - 60, y + 140)); TW(TN(x - 60, y + 140), ps);
    int tout = TN(x + 80, y + 20); TW(nd, tout); TW(pd, TN(x + 80, y + 140)); TW(TN(x + 80, y + 140), tout);
    int supply = TN(x + 420, y - 200);
    TW(ng, TN(x, y - 200)); TW(TN(x, y - 200), rail); TW(rail, supply);
    Component *gpg = add_comp(circuit, COMP_GROUND, x, y + 60, 180);
    connect_terminals(circuit, mp, 0, gpg, 0);
    mn->node_ids[0] = ng; mn->node_ids[1] = nd; mn->node_ids[2] = ns;
    mp->node_ids[0] = pg; mp->node_ids[1] = pd; mp->node_ids[2] = ps;
    Component *rl1 = add_comp(circuit, COMP_RESISTOR, x + 140, y + 60, 90);
    rl1->props.resistor.resistance = 100e3;
    Component *gl1 = add_comp(circuit, COMP_GROUND, x + 140, y + 120, 0);
    int l1t = TN(x + 140, y + 20), l1b = TN(x + 140, y + 100); TW(tout, l1t);
    rl1->node_ids[0] = l1t; rl1->node_ids[1] = l1b; gl1->node_ids[0] = l1b;
    Component *cg1 = add_comp(circuit, COMP_CAPACITOR, x + 220, y + 60, 90);        // (220,20)-(220,100)
    cg1->props.capacitor.capacitance = 20e-12;
    Component *ggc1 = add_comp(circuit, COMP_GROUND, x + 220, y + 140, 0);
    int cc1t = TN(x + 220, y + 20), cc1b = TN(x + 220, y + 100), cc1g = TN(x + 220, y + 120);
    TW(tout, cc1t); TW(cc1b, cc1g);
    cg1->node_ids[0] = cc1t; cg1->node_ids[1] = cc1b; ggc1->node_ids[0] = cc1g;
    // -- lone NMOS pass transistor for comparison
    Component *mn2 = add_comp(circuit, COMP_NMOS, x, y + 320, 90);
    mn2->props.mosfet.kp = 0.01; mn2->props.mosfet.ideal = true;
    int n2s = TN(x - 20, y + 340), n2d = TN(x + 20, y + 340), n2g = TN(x, y + 300);
    TW(TN(x - 60, y + 140), TN(x - 60, y + 340)); TW(TN(x - 60, y + 340), n2s);
    wire_ortho(circuit, n2g, supply);
    mn2->node_ids[0] = n2g; mn2->node_ids[1] = n2d; mn2->node_ids[2] = n2s;
    Component *rl2 = add_comp(circuit, COMP_RESISTOR, x + 140, y + 380, 90);
    rl2->props.resistor.resistance = 100e3;
    Component *gl2 = add_comp(circuit, COMP_GROUND, x + 140, y + 440, 0);
    int l2t = TN(x + 140, y + 340), l2b = TN(x + 140, y + 420); TW(n2d, TN(x + 80, y + 340)); TW(TN(x + 80, y + 340), l2t);
    rl2->node_ids[0] = l2t; rl2->node_ids[1] = l2b; gl2->node_ids[0] = l2b;
    Component *cg2 = add_comp(circuit, COMP_CAPACITOR, x + 220, y + 380, 90);       // (220,340)-(220,420)
    cg2->props.capacitor.capacitance = 20e-12;
    Component *ggc2 = add_comp(circuit, COMP_GROUND, x + 220, y + 460, 0);
    int cc2t = TN(x + 220, y + 340), cc2b = TN(x + 220, y + 420), cc2g = TN(x + 220, y + 440);
    TW(l2t, cc2t); TW(cc2b, cc2g);
    cg2->node_ids[0] = cc2t; cg2->node_ids[1] = cc2b; ggc2->node_ids[0] = cc2g;
    return 18;
}
#undef TN
#undef TW

// ---------------------------------------------------------------------------------------
// X-Y mode: Lissajous figures from two sources, and a plotter that replays an uploaded
// table of coordinates through two arbitrary-waveform sources.
// ---------------------------------------------------------------------------------------
#define TN(cx, cy) circuit_find_or_create_node(circuit, (cx), (cy), 5.0f)
#define TW(a_, b_) circuit_add_wire(circuit, (a_), (b_))

// a source driving its own load, probed at the load: one scope channel
static Component *xy_channel(Circuit *circuit, float x, float y, ComponentType t) {
    Component *v = add_comp(circuit, t, x, y + 60, 0);                    // +(x,y+20) -(x,y+100)
    if (!v) return NULL;
    Component *g = add_comp(circuit, COMP_GROUND, x, y + 140, 0);
    connect_terminals(circuit, v, 1, g, 0);
    Component *r = add_comp(circuit, COMP_RESISTOR, x + 140, y + 60, 90); // (140,20)-(140,100)
    r->props.resistor.resistance = 10e3;
    Component *g2 = add_comp(circuit, COMP_GROUND, x + 140, y + 160, 0);
    int sp = TN(x, y + 20), rt = TN(x + 140, y + 20), rb = TN(x + 140, y + 100), gt = TN(x + 140, y + 140);
    TW(sp, rt); TW(rb, gt);
    v->node_ids[0] = sp; r->node_ids[0] = rt; r->node_ids[1] = rb; g2->node_ids[0] = gt;
    return v;
}

// 1. Lissajous: two sine sources whose ratio and phase you edit
static int place_xy_lissajous(Circuit *circuit, float x, float y) {
    Component *vx = xy_channel(circuit, x, y, COMP_AC_VOLTAGE); if (!vx) return 0;
    vx->props.ac_voltage.amplitude = 5.0; vx->props.ac_voltage.frequency = 1000.0;
    Component *vy = xy_channel(circuit, x, y + 260, COMP_AC_VOLTAGE);
    vy->props.ac_voltage.amplitude = 5.0; vy->props.ac_voltage.frequency = 2000.0;
    vy->props.ac_voltage.phase = 90.0;
    return 10;
}

// 2. X-Y plotter: two arbitrary sources replaying an uploaded coordinate table
static int place_xy_plotter(Circuit *circuit, float x, float y) {
    Component *vx = xy_channel(circuit, x, y, COMP_ARB_SOURCE); if (!vx) return 0;
    vx->props.arb_source.table = 0; vx->props.arb_source.period = 0.01; vx->props.arb_source.amplitude = 5.0;
    Component *vy = xy_channel(circuit, x, y + 260, COMP_ARB_SOURCE);
    vy->props.arb_source.table = 1; vy->props.arb_source.period = 0.01; vy->props.arb_source.amplitude = 5.0;
    return 10;
}
#undef TN
#undef TW

// ---------------------------------------------------------------------------------------
// Hardware engineering: switching converters, power delivery, signal integrity and loop
// stability. The converters use an ideal switch (COMP_ANALOG_SWITCH driven by a PWM pulse)
// the way a textbook does, so the waveforms are the converter's, not a gate driver's.
// ---------------------------------------------------------------------------------------
#define TN(cx, cy) circuit_find_or_create_node(circuit, (cx), (cy), 5.0f)
#define TW(a_, b_) circuit_add_wire(circuit, (a_), (b_))

// PWM-driven ideal switch between (x-40,y) and (x+40,y); duty 0..1 at f_sw
static Component *pwm_switch(Circuit *circuit, float x, float y, double fsw, double duty) {
    Component *sw = add_comp(circuit, COMP_ANALOG_SWITCH, x, y, 0);       // IN(x-40,y) OUT(x+40,y) CTL(x,y+20)
    if (!sw) return NULL;
    sw->props.analog_switch.r_on = 0.05; sw->props.analog_switch.r_off = 1e9;
    sw->props.analog_switch.v_on = 2.5; sw->props.analog_switch.ideal = false;
    Component *p = add_comp(circuit, COMP_PULSE_SOURCE, x, y + 100, 0);   // +(x,y+60) -(x,y+140)
    p->props.pulse_source.v_low = 0; p->props.pulse_source.v_high = 5.0;
    p->props.pulse_source.period = 1.0 / fsw; p->props.pulse_source.pulse_width = duty / fsw;
    p->props.pulse_source.rise_time = p->props.pulse_source.fall_time = 0.002 / fsw;
    Component *g = add_comp(circuit, COMP_GROUND, x, y + 180, 0);
    int ctl = TN(x, y + 20), pp = TN(x, y + 60);
    TW(ctl, pp);
    sw->node_ids[2] = ctl; p->node_ids[0] = pp;
    connect_terminals(circuit, p, 1, g, 0);
    return sw;
}
// vertical inductor at (x,y): terminals (x,y-40),(x,y+40)
static Component *vind(Circuit *circuit, float x, float y, double l) {
    Component *c = add_comp(circuit, COMP_INDUCTOR, x, y, 90); c->props.inductor.inductance = l;
    c->props.inductor.dcr = 0.2; c->props.inductor.ideal = false;    /* real windings lose a little: without it an L-C loop rings for ever */
    return c;
}
static Component *hind(Circuit *circuit, float x, float y, double l) {
    Component *c = add_comp(circuit, COMP_INDUCTOR, x, y, 0); c->props.inductor.inductance = l;
    c->props.inductor.dcr = 0.2; c->props.inductor.ideal = false;
    return c;
}
// output filter cap + load from node `n` at (x,y) to ground; returns the load component
static Component *out_stage(Circuit *circuit, float x, float y, int n, double c_out, double r_load, double v0) {
    Component *c = add_comp(circuit, COMP_CAPACITOR, x, y + 60, 90);      // (x,y+20)-(x,y+100)
    c->props.capacitor.capacitance = c_out;
    c->props.capacitor.voltage = v0;   /* start near steady state: a cold start rings for many ms */
    Component *gc = add_comp(circuit, COMP_GROUND, x, y + 140, 0);
    int ct = TN(x, y + 20), cb = TN(x, y + 100), cg = TN(x, y + 120);
    TW(n, ct); TW(cb, cg);
    c->node_ids[0] = ct; c->node_ids[1] = cb; gc->node_ids[0] = cg;
    Component *r = add_comp(circuit, COMP_RESISTOR, x + 100, y + 60, 90); // (x+100,y+20)-(x+100,y+100)
    r->props.resistor.resistance = r_load;
    Component *gr = add_comp(circuit, COMP_GROUND, x + 100, y + 140, 0);
    int rt = TN(x + 100, y + 20), rb = TN(x + 100, y + 100), rg = TN(x + 100, y + 120);
    TW(ct, rt); TW(rb, rg);
    r->node_ids[0] = rt; r->node_ids[1] = rb; gr->node_ids[0] = rg;
    return r;
}

/* What decides how the switch node rings once a coil has run dry. The diodes placed since `from` get the
   17 pF at 4 V of a 1 A fast rectifier (Vishay UF4001), and the coils a core that loses what the Power 10uH
   part loses, which goes with the inductance. */
static void power_parts(Circuit *circuit, int from) {
    for (int i = from; i < circuit->num_components; i++) {
        Component *c = circuit->components[i];
        if (c->type == COMP_DIODE) {
            c->props.diode.vj = 0.75;
            c->props.diode.grading = 0.5;
            c->props.diode.cjo = 17e-12 * sqrt(1 + 4 / 0.75);
        } else if (c->type == COMP_INDUCTOR) {
            c->props.inductor.r_parallel = 900 * c->props.inductor.inductance / 10e-6;
            c->props.inductor.ideal = false;
        }
    }
}

/* Freewheel path from ground to the switch node. Rotate the actual diode
   so its cathode faces up, including when a user moves it after placement. */
static bool buck_catch_diode(Circuit *circuit, float x, float y, int sw) {
    Component *d = add_comp(circuit, COMP_DIODE, x, y + 80, 270);
    Component *g = add_comp(circuit, COMP_GROUND, x, y + 160, 0);
    if (!d || !g) return false;
    TW(sw, create_node_at(circuit, d, 1));
    connect_terminals(circuit, d, 0, g, 0);
    return true;
}

// 1. Buck: switch chops Vin, the diode freewheels, L-C averages. Vout = D Vin
static int place_hw_buck(Circuit *circuit, float x, float y) {
    int from = circuit->num_components;
    Component *vin = dc_rail(circuit, x, y, 12.0); if (!vin) return 0;      // +(x,y)
    int in = TN(x, y);
    Component *sw = pwm_switch(circuit, x + 140, y, 100e3, 0.5);
    int si = TN(x + 100, y), so = TN(x + 180, y); TW(in, si);
    sw->node_ids[0] = si; sw->node_ids[1] = so;
    int node_sw = TN(x + 240, y); TW(so, node_sw);
    if (!buck_catch_diode(circuit, x + 240, y, node_sw)) return 0;
    Component *l = hind(circuit, x + 340, y, 22e-6);                       // (300,y)-(380,y)
    int ll = TN(x + 300, y), lr = TN(x + 380, y); TW(node_sw, ll);
    l->node_ids[0] = ll; l->node_ids[1] = lr;
    int out = TN(x + 440, y); TW(lr, out);
    out_stage(circuit, x + 440, y, out, 47e-6, 6.0, 6.0);
    power_parts(circuit, from);
    return 16;
}

/* CCM vs DCM: the same converter twice, differing only in what it is asked to supply.
 *
 * Both halves are a 12 V buck at 100 kHz and 50 % duty, 22 uH, identical in every part value. The
 * top one drives 6 ohm and the bottom one 30 ohm. Textbook says Vout = D Vin = 6 V, and the top one
 * very nearly obeys at 5.44 V (the diode drop and the winding resistance take the rest). The
 * bottom one settles at 8.37 V, and the reason is the whole lesson: at that load the
 * inductor current reaches zero before the cycle ends, the diode stops conducting, and for the
 * rest of the period neither device carries anything. The output does not get pulled back down
 * during that third interval, so it drifts up toward Vin. D Vin is a continuous-conduction
 * result, and it stops being true the moment conduction stops being continuous.
 *
 * Boundary for these values: DCM begins below about I_out = (Vin - Vout) D / (2 L fsw) = 680 mA,
 * which is a load resistance of roughly 9 ohm. 6 ohm is comfortably continuous and 30 ohm is clearly
 * discontinuous without being pinned at Vin - lighter still and it simply walks up toward 12 V,
 * which is the same lesson with less to look at (2 k settles at 11.89 V).
 *
 * This template was blocked for two days on docs/ROADMAP.md's note that a buck in DCM ran away to
 * kilovolts, the switch node being undefined during that third interval. It was retried with
 * measurements (--dcm-test) across load, time step, junction capacitance and ideal-versus-real
 * parts: nine configurations, no runaway in any of them. Whatever caused it has been fixed by one
 * of the stamp corrections since.
 */
static int place_hw_ccm_dcm(Circuit *circuit, float x, float y) {
    int from = circuit->num_components;
    for (int half = 0; half < 2; half++) {
        float yy = y + half * 320.0f;
        double rload = half ? 30.0 : 6.0;
        double v0 = half ? 8.4 : 5.4;      /* measured settled values, so it does not open cold */

        Component *vin = dc_rail(circuit, x, yy, 12.0); if (!vin) return 0;
        int in = TN(x, yy);
        Component *sw = pwm_switch(circuit, x + 140, yy, 100e3, 0.5);
        int si = TN(x + 100, yy), so = TN(x + 180, yy); TW(in, si);
        sw->node_ids[0] = si; sw->node_ids[1] = so;
        int node_sw = TN(x + 240, yy); TW(so, node_sw);

        if (!buck_catch_diode(circuit, x + 240, yy, node_sw)) return 0;

        Component *l = hind(circuit, x + 340, yy, 22e-6);
        int ll = TN(x + 300, yy), lr = TN(x + 380, yy); TW(node_sw, ll);
        l->node_ids[0] = ll; l->node_ids[1] = lr;
        int out = TN(x + 440, yy); TW(lr, out);
        Component *load = out_stage(circuit, x + 440, yy, out, 47e-6, rload, v0);

        probe_named(circuit, load, 0, half ? "DCM" : "CCM");
        add_label(circuit, x + 560, yy - 10, half ? "30 ohm load: 8.4 V"
                                                  : "6 ohm load: 5.4 V");
    }
    power_parts(circuit, from);
    return 32;
}

// 2. Boost: Vout = Vin / (1 - D)
static int place_hw_boost(Circuit *circuit, float x, float y) {
    int from = circuit->num_components;
    Component *vin = dc_rail(circuit, x, y, 5.0); if (!vin) return 0;
    int in = TN(x, y);
    Component *l = hind(circuit, x + 100, y, 22e-6);                       // (60,y)-(140,y)
    int ll = TN(x + 60, y), lr = TN(x + 140, y); TW(in, ll);
    l->node_ids[0] = ll; l->node_ids[1] = lr;
    int node_sw = TN(x + 200, y); TW(lr, node_sw);
    Component *sw = pwm_switch(circuit, x + 200, y + 80, 100e3, 0.5);      // IN(160,80) OUT(240,80)
    int si = TN(x + 160, y + 80), so = TN(x + 240, y + 80);
    TW(node_sw, TN(x + 160, y)); TW(TN(x + 160, y), si);
    Component *gs = add_comp(circuit, COMP_GROUND, x + 280, y + 100, 0);
    TW(so, TN(x + 280, y + 80)); gs->node_ids[0] = TN(x + 280, y + 80);
    sw->node_ids[0] = si; sw->node_ids[1] = so;
    Component *d = add_comp(circuit, COMP_DIODE, x + 320, y, 0);           // A(280,y) K(360,y)
    int da = TN(x + 280, y), dk = TN(x + 360, y); TW(node_sw, da);
    d->node_ids[0] = da; d->node_ids[1] = dk;
    int out = TN(x + 420, y); TW(dk, out);
    out_stage(circuit, x + 420, y, out, 47e-6, 20.0, 10.0);
    power_parts(circuit, from);
    return 16;
}

// 3. Buck-boost: Vout = -D/(1-D) Vin
static int place_hw_buckboost(Circuit *circuit, float x, float y) {
    int from = circuit->num_components;
    Component *vin = dc_rail(circuit, x, y, 12.0); if (!vin) return 0;
    int in = TN(x, y);
    Component *sw = pwm_switch(circuit, x + 140, y, 100e3, 0.5);
    int si = TN(x + 100, y), so = TN(x + 180, y); TW(in, si);
    sw->node_ids[0] = si; sw->node_ids[1] = so;
    int node_sw = TN(x + 240, y); TW(so, node_sw);
    Component *l = add_comp(circuit, COMP_INDUCTOR, x + 240, y + 80, 90);  // (240,40)-(240,120)
    l->props.inductor.inductance = 22e-6;
    int lt = TN(x + 240, y + 40), lb = TN(x + 240, y + 120);
    Component *gl = add_comp(circuit, COMP_GROUND, x + 240, y + 160, 0);
    TW(node_sw, lt); TW(lb, TN(x + 240, y + 140)); gl->node_ids[0] = TN(x + 240, y + 140);
    l->node_ids[0] = lt; l->node_ids[1] = lb;
    Component *d = add_comp(circuit, COMP_DIODE, x + 340, y, 180);         // rotated: K(300,y) A(380,y)
    d->props.diode.watts = 2.5;                                            /* half a watt goes into it: a 1 A diode, not a small glass one */
    int dk = TN(x + 300, y), da = TN(x + 380, y); TW(node_sw, dk);
    d->node_ids[0] = da; d->node_ids[1] = dk;
    int out = TN(x + 440, y); TW(da, out);
    out_stage(circuit, x + 440, y, out, 47e-6, 20.0, -12.0);
    power_parts(circuit, from);
    return 16;
}

// 4. Cuk: capacitive energy transfer, both currents continuous, inverted output
static int place_hw_cuk(Circuit *circuit, float x, float y) {
    int from = circuit->num_components;
    Component *vin = dc_rail(circuit, x, y, 12.0); if (!vin) return 0;
    int in = TN(x, y);
    Component *l1 = hind(circuit, x + 100, y, 47e-6);
    l1->props.inductor.dcr = 0.1; l1->props.inductor.ideal = false;
    int l1l = TN(x + 60, y), l1r = TN(x + 140, y); TW(in, l1l);
    l1->node_ids[0] = l1l; l1->node_ids[1] = l1r;
    int node_a = TN(x + 200, y); TW(l1r, node_a);
    Component *sw = pwm_switch(circuit, x + 200, y + 80, 100e3, 0.5);
    int si = TN(x + 160, y + 80), so = TN(x + 240, y + 80);
    TW(node_a, TN(x + 160, y)); TW(TN(x + 160, y), si);
    Component *gs = add_comp(circuit, COMP_GROUND, x + 280, y + 100, 0);
    TW(so, TN(x + 280, y + 80)); gs->node_ids[0] = TN(x + 280, y + 80);
    sw->node_ids[0] = si; sw->node_ids[1] = so;
    Component *c1 = add_comp(circuit, COMP_CAPACITOR, x + 300, y, 0);      // (260,y)-(340,y) transfer cap
    c1->props.capacitor.capacitance = 220e-6;
    /* No initial condition on the transfer capacitor. Its DC level is a slow free integrator
       here - nothing in the loop forces the volt-second balance quickly - so pre-charging it to
       the theoretical Vin + |Vout| = 24 V does not settle it faster, it settles it somewhere
       else (15.5 V out instead of 13.3). See docs/ROADMAP.md; the output capacitors of the
       other converters do take their initial condition, and it changes only their startup. */
    int c1l = TN(x + 260, y), c1r = TN(x + 340, y); TW(node_a, c1l);
    c1->node_ids[0] = c1l; c1->node_ids[1] = c1r;
    Component *resr = hres(circuit, x + 400, y, 0.2);                      // (360,y)-(440,y): the cap's ESR
    int esl = TN(x + 360, y), esr2 = TN(x + 440, y); TW(c1r, esl);
    resr->node_ids[0] = esl; resr->node_ids[1] = esr2;
    int node_b = TN(x + 500, y); TW(esr2, node_b);
    Component *d = add_comp(circuit, COMP_DIODE, x + 500, y + 80, 90);     // rot 90: A(500,40) K(500,120)
    d->props.diode.watts = 2.5;                                            /* half a watt goes into it: a 1 A diode, not a small glass one */
    int da2 = TN(x + 500, y + 40), dk2 = TN(x + 500, y + 120);
    Component *gd = add_comp(circuit, COMP_GROUND, x + 500, y + 160, 0);
    TW(node_b, da2); TW(dk2, TN(x + 500, y + 140)); gd->node_ids[0] = TN(x + 500, y + 140);
    d->node_ids[0] = da2; d->node_ids[1] = dk2;   // anode on the switch node, cathode to ground
    Component *l2 = hind(circuit, x + 600, y, 47e-6);
    l2->props.inductor.dcr = 0.1; l2->props.inductor.ideal = false;
    int l2l = TN(x + 560, y), l2r = TN(x + 640, y); TW(node_b, l2l);
    l2->node_ids[0] = l2l; l2->node_ids[1] = l2r;
    int out = TN(x + 700, y); TW(l2r, out);
    out_stage(circuit, x + 700, y, out, 100e-6, 20.0, -12.0);   /* 2 ms of output filter: the converter settles inside the visible window */
    power_parts(circuit, from);
    return 22;
}

// 5. Two-phase interleaved buck: the ripple the CLVR idea is built on
static int place_hw_interleaved(Circuit *circuit, float x, float y) {
    int from = circuit->num_components;
    Component *vin = dc_rail(circuit, x, y - 120, 12.0); if (!vin) return 0;
    int in = TN(x, y - 120);
    int out = TN(x + 520, y);
    for (int k = 0; k < 2; k++) {
        float py = y + k * 220;
        Component *sw = pwm_switch(circuit, x + 140, py, 100e3, 0.5);
        int si = TN(x + 100, py), so = TN(x + 180, py);
        TW(in, TN(x + 100, y - 120)); TW(TN(x + 100, y - 120), TN(x + 100, py));
        sw->node_ids[0] = si; sw->node_ids[1] = so;
        if (k) {   /* phase B runs 180 degrees later */
            Component *p = NULL;
            for (int i = circuit->num_components - 1; i >= 0 && !p; i--)
                if (circuit->components[i]->type == COMP_PULSE_SOURCE) p = circuit->components[i];
            if (p) p->props.pulse_source.delay = 5e-6;
        }
        int nsw = TN(x + 240, py); TW(so, nsw);
        if (!buck_catch_diode(circuit, x + 240, py, nsw)) return 0;
        Component *l = hind(circuit, x + 340, py, 22e-6);
        int ll = TN(x + 300, py), lr = TN(x + 380, py); TW(nsw, ll);
        l->node_ids[0] = ll; l->node_ids[1] = lr;
        TW(lr, TN(x + 440, py)); TW(TN(x + 440, py), TN(x + 440, y)); TW(TN(x + 440, y), out);
    }
    out_stage(circuit, x + 520, y, out, 47e-6, 3.0, 6.0);
    power_parts(circuit, from);
    return 26;
}

// 6. Power delivery network: bulk, ceramic and plane inductance against a load step
static int place_hw_pdn(Circuit *circuit, float x, float y) {
    Component *vin = dc_rail(circuit, x, y, 1.8); if (!vin) return 0;
    int in = TN(x, y);
    Component *rp = hres(circuit, x + 100, y, 0.02);                       // regulator + plane resistance
    int rl = TN(x + 60, y), rr = TN(x + 140, y); TW(in, rl);
    rp->node_ids[0] = rl; rp->node_ids[1] = rr;
    Component *lp = hind(circuit, x + 200, y, 2e-9);                       // 2 nH of plane/via inductance
    int lpl = TN(x + 160, y), lpr = TN(x + 240, y); TW(rr, lpl);
    lp->node_ids[0] = lpl; lp->node_ids[1] = lpr;
    int rail = TN(x + 300, y); TW(lpr, rail);
    /* bulk 100 uF with 20 mOhm ESR, then a 1 uF ceramic with 5 mOhm, right at the die */
    static const double cval[2] = { 100e-6, 1e-6 };
    static const double esr[2]  = { 0.02, 0.005 };
    for (int k = 0; k < 2; k++) {
        float px = x + 300 + k * 120;
        Component *c = add_comp(circuit, COMP_CAPACITOR, px, y + 80, 90);   // (px,y+40)-(px,y+120)
        c->props.capacitor.capacitance = cval[k];
        Component *r = add_comp(circuit, COMP_RESISTOR, px, y + 180, 90);   // (px,y+140)-(px,y+220)
        r->props.resistor.resistance = esr[k];
        Component *g = add_comp(circuit, COMP_GROUND, px, y + 260, 0);
        int ct = TN(px, y + 40), cb = TN(px, y + 120), rt = TN(px, y + 140), rb = TN(px, y + 220), gt = TN(px, y + 240);
        int tap = TN(px, y); TW(rail, tap); TW(tap, ct); TW(cb, rt); TW(rb, gt);
        c->node_ids[0] = ct; c->node_ids[1] = cb; r->node_ids[0] = rt; r->node_ids[1] = rb; g->node_ids[0] = gt;
    }
    /* the load: a steady 0.9 A plus a switched 0.9 A step */
    Component *rdc = add_comp(circuit, COMP_RESISTOR, x + 560, y + 80, 90);
    rdc->props.resistor.resistance = 2.0;
    Component *gdc = add_comp(circuit, COMP_GROUND, x + 560, y + 160, 0);
    int dt = TN(x + 560, y + 40), db = TN(x + 560, y + 120), dg = TN(x + 560, y + 140);
    int dtap = TN(x + 560, y); TW(rail, dtap); TW(dtap, dt); TW(db, dg);
    rdc->node_ids[0] = dt; rdc->node_ids[1] = db; gdc->node_ids[0] = dg;
    Component *sw = fault_switch(circuit, x + 720, y, 20e-6, 20e-6, 80e-6);  // IN(680,y) OUT(760,y)
    TW(rail, TN(x + 680, y)); sw->node_ids[0] = TN(x + 680, y);
    Component *rstep = add_comp(circuit, COMP_RESISTOR, x + 820, y + 80, 90);
    rstep->props.resistor.resistance = 2.0;
    Component *gst = add_comp(circuit, COMP_GROUND, x + 820, y + 160, 0);
    int st = TN(x + 820, y + 40), sb = TN(x + 820, y + 120), sg = TN(x + 820, y + 140);
    TW(TN(x + 760, y), TN(x + 820, y)); TW(TN(x + 820, y), st); TW(sb, sg);
    sw->node_ids[1] = TN(x + 760, y);
    rstep->node_ids[0] = st; rstep->node_ids[1] = sb; gst->node_ids[0] = sg;
    return 22;
}

// 7. Input vs output capacitance: the same 1 A step with the cap in each place
static int place_hw_caps(Circuit *circuit, float x, float y) {
    for (int k = 0; k < 2; k++) {
        float py = y + k * 300;
        Component *v = dc_rail(circuit, x, py, 5.0); if (!v) return 0;
        int in = TN(x, py);
        Component *r = hres(circuit, x + 100, py, 0.5);                    // source/wiring impedance
        int rl = TN(x + 60, py), rr = TN(x + 140, py); TW(in, rl);
        r->node_ids[0] = rl; r->node_ids[1] = rr;
        Component *l = hind(circuit, x + 200, py, 1e-6);                   // 1 uH of lead inductance
        int ll = TN(x + 160, py), lr = TN(x + 240, py); TW(rr, ll);
        l->node_ids[0] = ll; l->node_ids[1] = lr;
        int rail = TN(x + 300, py); TW(lr, rail);
        float cx = k ? x + 300 : x + 60;                                   /* output side vs input side */
        Component *c = add_comp(circuit, COMP_CAPACITOR, cx, py + 80, 90);
        c->props.capacitor.capacitance = 100e-6;
        Component *g = add_comp(circuit, COMP_GROUND, cx, py + 160, 0);
        int ct = TN(cx, py + 40), cb = TN(cx, py + 120), gt = TN(cx, py + 140);
        TW(k ? rail : rl, ct); TW(cb, gt);
        c->node_ids[0] = ct; c->node_ids[1] = cb; g->node_ids[0] = gt;
        Component *sw = fault_switch(circuit, x + 400, py, 50e-6, 50e-6, 200e-6);
        TW(rail, TN(x + 360, py)); sw->node_ids[0] = TN(x + 360, py);
        Component *rs = add_comp(circuit, COMP_RESISTOR, x + 480, py + 80, 90);
        rs->props.resistor.resistance = 5.0;
        Component *gs = add_comp(circuit, COMP_GROUND, x + 480, py + 160, 0);
        int st = TN(x + 480, py + 40), sb = TN(x + 480, py + 120), sg = TN(x + 480, py + 140);
        TW(TN(x + 440, py), TN(x + 480, py)); TW(TN(x + 480, py), st); TW(sb, sg);
        sw->node_ids[1] = TN(x + 440, py);
        rs->node_ids[0] = st; rs->node_ids[1] = sb; gs->node_ids[0] = sg;
        add_label(circuit, x - 40, py - 50, k ? "capacitor at the load"
                                              : "capacitor at the source");
    }
    return 26;
}

// 8. Impedance matching: a source into three loads, one of them matched
static int place_hw_match(Circuit *circuit, float x, float y) {
    static const double rl[3] = { 5.0, 50.0, 500.0 };
    static const char *nm[3] = { "5 ohm: too low", "50 ohm: matched", "500 ohm: too high" };
    for (int k = 0; k < 3; k++) {
        float py = y + k * 220;
        Component *v = add_comp(circuit, COMP_AC_VOLTAGE, x, py + 60, 0);   // +(x,py+20)
        if (!v) return 0;
        v->props.ac_voltage.amplitude = 2.0; v->props.ac_voltage.frequency = 1e6;
        Component *g = add_comp(circuit, COMP_GROUND, x, py + 140, 0);
        connect_terminals(circuit, v, 1, g, 0);
        int sp = TN(x, py + 20);
        v->node_ids[0] = sp;
        Component *rs = hres(circuit, x + 140, py + 20, 50.0);              // source resistance
        int sl = TN(x + 100, py + 20), sr = TN(x + 180, py + 20); TW(sp, sl);
        rs->node_ids[0] = sl; rs->node_ids[1] = sr;
        int node = TN(x + 240, py + 20); TW(sr, node);
        Component *r = add_comp(circuit, COMP_RESISTOR, x + 240, py + 80, 90);
        r->props.resistor.resistance = rl[k];
        Component *g2 = add_comp(circuit, COMP_GROUND, x + 240, py + 160, 0);
        int rt = TN(x + 240, py + 40), rb = TN(x + 240, py + 120), gt = TN(x + 240, py + 140);
        TW(node, rt); TW(rb, gt);
        r->node_ids[0] = rt; r->node_ids[1] = rb; g2->node_ids[0] = gt;
        add_label(circuit, x + 300, py + 20, nm[k]);
    }
    return 22;
}

// 9. Reflections on an artificial (lumped LC) line with a switchable termination
static int place_hw_reflect(Circuit *circuit, float x, float y) {
    Component *src = add_comp(circuit, COMP_PULSE_SOURCE, x, y + 60, 0);    // +(x,y+20) -(x,y+100)
    if (!src) return 0;
    src->props.pulse_source.v_low = 0; src->props.pulse_source.v_high = 5.0;
    src->props.pulse_source.period = 4e-6; src->props.pulse_source.pulse_width = 2e-6;
    src->props.pulse_source.rise_time = src->props.pulse_source.fall_time = 20e-9;
    Component *g = add_comp(circuit, COMP_GROUND, x, y + 140, 0);
    int sp = TN(x, y + 20); src->node_ids[0] = sp;
    connect_terminals(circuit, src, 1, g, 0);
    Component *rs = hres(circuit, x + 100, y + 20, 50.0);                   // source termination
    int sl = TN(x + 60, y + 20), sr = TN(x + 140, y + 20); TW(sp, sl);
    rs->node_ids[0] = sl; rs->node_ids[1] = sr;
    /* One 50 ohm, 400 ns line. This used to be eight L-C sections making an artificial one;
       the Delay Line carries the delay in its history instead, so the far end sits at exactly
       zero for 400 ns and then steps, rather than starting to move with the driver. */
    Component *line = add_comp(circuit, COMP_DELAY_LINE, x + 400, y + 20, 0);   // (360,20)-(440,20)
    line->props.delay_line.z0 = 50.0;
    line->props.delay_line.delay = 400e-9;
    line->props.delay_line.ideal = true;
    int near = TN(x + 360, y + 20), farend = TN(x + 440, y + 20);
    TW(sr, near);
    line->node_ids[0] = near; line->node_ids[1] = farend;
    int n = farend;

    Component *sw = add_comp(circuit, COMP_SPST_SWITCH, x + 560, y + 20, 0);   // termination switch (open = reflect)
    sw->props.switch_spst.closed = false;
    int swl = TN(x + 520, y + 20), swr = TN(x + 600, y + 20); TW(n, swl);
    sw->node_ids[0] = swl; sw->node_ids[1] = swr;
    Component *rt = add_comp(circuit, COMP_RESISTOR, x + 660, y + 80, 90);
    rt->props.resistor.resistance = 50.0;
    Component *gt2 = add_comp(circuit, COMP_GROUND, x + 660, y + 160, 0);
    int tt = TN(x + 660, y + 40), tb = TN(x + 660, y + 120), tg = TN(x + 660, y + 140);
    TW(swr, TN(x + 660, y + 20)); TW(TN(x + 660, y + 20), tt); TW(tb, tg);
    rt->node_ids[0] = tt; rt->node_ids[1] = tb; gt2->node_ids[0] = tg;
    return 7;
}

// 10. Loop stability: the same amplifier with and without a compensation capacitor
static int place_hw_loop(Circuit *circuit, float x, float y) {
    for (int k = 0; k < 2; k++) {
        float py = y + k * 320;
        Component *v = add_comp(circuit, COMP_SQUARE_WAVE, x, py + 60, 0);  // +(x,py+20)
        if (!v) return 0;
        v->props.square_wave.amplitude = 0.5; v->props.square_wave.offset = 0.5;
        v->props.square_wave.frequency = 2e3; v->props.square_wave.duty = 0.5;
        Component *g = add_comp(circuit, COMP_GROUND, x, py + 140, 0);
        int sp = TN(x, py + 20); v->node_ids[0] = sp;
        connect_terminals(circuit, v, 1, g, 0);
        Component *u = sat_opamp(circuit, x + 260, py + 20);                // -(220,0) +(220,40) out(300,20)
        Component *rin = hres(circuit, x + 140, py, 10e3);                  // (100,py)-(180,py)
        int il = TN(x + 100, py), ir = TN(x + 180, py), minus = TN(x + 220, py);
        TW(sp, TN(x + 60, py + 20)); TW(TN(x + 60, py + 20), TN(x + 60, py)); TW(TN(x + 60, py), il);
        TW(ir, minus);
        rin->node_ids[0] = il; rin->node_ids[1] = ir;
        Component *rf = hres(circuit, x + 260, py - 100, 100e3);            // (220,py-100)-(300,py-100)
        int fl = TN(x + 220, py - 100), fr = TN(x + 300, py - 100), out = TN(x + 300, py + 20);
        TW(fl, TN(x + 220, py - 60)); TW(TN(x + 220, py - 60), minus);
        TW(fr, TN(x + 340, py - 100)); TW(TN(x + 340, py - 100), TN(x + 340, py + 20)); TW(TN(x + 340, py + 20), out);
        rf->node_ids[0] = fl; rf->node_ids[1] = fr;
        Component *gp = add_comp(circuit, COMP_GROUND, x + 220, py + 100, 0);
        int plus = TN(x + 220, py + 40), pg = TN(x + 220, py + 80);
        TW(plus, pg); gp->node_ids[0] = pg;
        u->node_ids[0] = minus; u->node_ids[1] = plus; u->node_ids[2] = out;
        /* the load the loop has to drive: 1 nF, which adds the extra pole */
        Component *rl2 = hres(circuit, x + 420, py + 20, 1e3);
        int rll = TN(x + 380, py + 20), rlr = TN(x + 460, py + 20); TW(out, rll);
        rl2->node_ids[0] = rll; rl2->node_ids[1] = rlr;
        Component *cl = add_comp(circuit, COMP_CAPACITOR, x + 520, py + 80, 90);
        cl->props.capacitor.capacitance = 1e-9;
        Component *gc = add_comp(circuit, COMP_GROUND, x + 520, py + 160, 0);
        int ct = TN(x + 520, py + 40), cb = TN(x + 520, py + 120), gt = TN(x + 520, py + 140);
        TW(rlr, TN(x + 520, py + 20)); TW(TN(x + 520, py + 20), ct); TW(cb, gt);
        cl->node_ids[0] = ct; cl->node_ids[1] = cb; gc->node_ids[0] = gt;
        if (k) {   /* compensated: a feedback capacitor across Rf adds a zero and lifts the phase margin */
            Component *cf = add_comp(circuit, COMP_CAPACITOR, x + 260, py - 180, 0);
            cf->props.capacitor.capacitance = 100e-12;
            int cfl = TN(x + 220, py - 180), cfr = TN(x + 300, py - 180);
            TW(cfl, fl); TW(cfr, fr);
            cf->node_ids[0] = cfl; cf->node_ids[1] = cfr;
        }
        add_label(circuit, x + 560, py + 20, k ? "100 pF across Rf: settles" : "no capacitor: rings");
    }
    return 30;
}

/* ======================= Ideal vs real component models =======================
   Each builder places the same circuit two or three times and swaps ONE part for its
   non-ideal model, so both traces sit on the scope together. Every number quoted in the
   notes is a hand calculation that --probe-test checks against the solver. */

// 1. A source is a voltage BEHIND a resistance
static int place_id_source(Circuit *circuit, float x, float y) {
    static const double rl[3] = { 1000.0, 1000.0, 100.0 };
    static const int idl[3] = { 1, 0, 0 };
    static const char *nm[3] = { "ideal source, 1k load: 5.00 V",
                                 "r = 200 ohm, 1k load: 4.17 V",
                                 "r = 200 ohm, 100 ohm load: 1.67 V" };
    for (int k = 0; k < 3; k++) {
        float py = y + k * 220;
        Component *v = add_comp(circuit, COMP_DC_VOLTAGE, x, py + 60, 0);       // +(x,py+20) -(x,py+100)
        if (!v) return 0;
        v->props.dc_voltage.voltage = 5.0;
        v->props.dc_voltage.ideal = idl[k] ? true : false;
        v->props.dc_voltage.r_series = 200.0;
        Component *g = add_comp(circuit, COMP_GROUND, x, py + 140, 0);
        connect_terminals(circuit, v, 1, g, 0);
        int sp = TN(x, py + 20); v->node_ids[0] = sp;
        int node = TN(x + 240, py + 20); TW(sp, node);
        Component *r = add_comp(circuit, COMP_RESISTOR, x + 240, py + 80, 90);  // (240,py+40)-(240,py+120)
        r->props.resistor.resistance = rl[k];
        Component *g2 = add_comp(circuit, COMP_GROUND, x + 240, py + 160, 0);
        int rt = TN(x + 240, py + 40), rb = TN(x + 240, py + 120), gt = TN(x + 240, py + 140);
        TW(node, rt); TW(rb, gt);
        r->node_ids[0] = rt; r->node_ids[1] = rb; g2->node_ids[0] = gt;
        add_label(circuit, x + 300, py + 20, nm[k]);
    }
    return 12;
}

// 2. The 0.7 V brick wall against the Shockley knee
static int place_id_diode(Circuit *circuit, float x, float y) {
    static const int idl[2] = { 1, 0 };
    static const char *nm[2] = { "ideal diode: 0.30 V peak",
                                 "real diode: 0.48 V peak" };
    for (int k = 0; k < 2; k++) {
        float py = y + k * 220;
        Component *v = add_comp(circuit, COMP_AC_VOLTAGE, x, py + 60, 0);
        if (!v) return 0;
        v->props.ac_voltage.amplitude = 1.0; v->props.ac_voltage.frequency = 1000.0;
        Component *g = add_comp(circuit, COMP_GROUND, x, py + 140, 0);
        connect_terminals(circuit, v, 1, g, 0);
        int sp = TN(x, py + 20); v->node_ids[0] = sp;
        Component *d = add_comp(circuit, COMP_DIODE, x + 140, py + 20, 0);      // A(100,py+20) K(180,py+20)
        d->props.diode.ideal = idl[k] ? true : false;
        int da = TN(x + 100, py + 20), dk = TN(x + 180, py + 20); TW(sp, da);
        d->node_ids[0] = da; d->node_ids[1] = dk;
        int node = TN(x + 240, py + 20); TW(dk, node);
        Component *r = add_comp(circuit, COMP_RESISTOR, x + 240, py + 80, 90);
        r->props.resistor.resistance = 1000.0;
        Component *g2 = add_comp(circuit, COMP_GROUND, x + 240, py + 160, 0);
        int rt = TN(x + 240, py + 40), rb = TN(x + 240, py + 120), gt = TN(x + 240, py + 140);
        TW(node, rt); TW(rb, gt);
        r->node_ids[0] = rt; r->node_ids[1] = rb; g2->node_ids[0] = gt;
        add_label(circuit, x + 300, py + 20, nm[k]);
    }
    return 10;
}

// 3. ESR: the resistance that turns ripple into a square
static int place_id_cap(Circuit *circuit, float x, float y) {
    static const double esr[3] = { 0.0, 0.5, 2.0 };
    static const char *nm[3] = { "ideal: a clean triangle",
                                 "ESR 0.5 ohm: small steps",
                                 "ESR 2 ohm: mostly steps" };
    for (int k = 0; k < 3; k++) {
        float py = y + k * 220;
        Component *v = add_comp(circuit, COMP_SQUARE_WAVE, x, py + 60, 0);
        if (!v) return 0;
        v->props.square_wave.amplitude = 5.0; v->props.square_wave.frequency = 20e3;
        v->props.square_wave.duty = 0.5;
        Component *g = add_comp(circuit, COMP_GROUND, x, py + 140, 0);
        connect_terminals(circuit, v, 1, g, 0);
        int sp = TN(x, py + 20); v->node_ids[0] = sp;
        Component *rs = hres(circuit, x + 140, py + 20, 100.0);
        rs->props.resistor.power_rating = 1.0;      /* 10 Vpp across 100 ohm: a real 1 W part */
        int sl = TN(x + 100, py + 20), sr = TN(x + 180, py + 20); TW(sp, sl);
        rs->node_ids[0] = sl; rs->node_ids[1] = sr;
        int node = TN(x + 240, py + 20); TW(sr, node);
        Component *cc = add_comp(circuit, COMP_CAPACITOR, x + 240, py + 80, 90);
        cc->props.capacitor.capacitance = 5e-6;    /* RC = 0.5 ms, so the mean settles inside the run */
        cc->props.capacitor.ideal = (k == 0);
        cc->props.capacitor.esr = esr[k];
        cc->props.capacitor.esl = 0.0;              /* ESR only, so the step is exactly I x ESR */
        cc->props.capacitor.leakage = 1e9;
        Component *g2 = add_comp(circuit, COMP_GROUND, x + 240, py + 160, 0);
        int rt = TN(x + 240, py + 40), rb = TN(x + 240, py + 120), gt = TN(x + 240, py + 140);
        TW(node, rt); TW(rb, gt);
        cc->node_ids[0] = rt; cc->node_ids[1] = rb; g2->node_ids[0] = gt;
        add_label(circuit, x + 300, py + 20, nm[k]);
    }
    return 15;
}

// 4. DCR: the winding resistance that stops an L-C loop ringing for ever
static int place_id_ind(Circuit *circuit, float x, float y) {
    static const int idl[2] = { 1, 0 };
    static const char *nm[2] = { "ideal inductor: 9.3 V peak",
                                 "DCR 50 ohm: 6.9 V peak" };
    for (int k = 0; k < 2; k++) {
        float py = y + k * 260;
        Component *v = add_comp(circuit, COMP_PULSE_SOURCE, x, py + 60, 0);
        if (!v) return 0;
        v->props.pulse_source.v_low = 0; v->props.pulse_source.v_high = 5.0;
        v->props.pulse_source.period = 8e-3; v->props.pulse_source.pulse_width = 3e-3;
        v->props.pulse_source.rise_time = v->props.pulse_source.fall_time = 1e-6;
        Component *g = add_comp(circuit, COMP_GROUND, x, py + 140, 0);
        connect_terminals(circuit, v, 1, g, 0);
        int sp = TN(x, py + 20); v->node_ids[0] = sp;
        Component *rs = hres(circuit, x + 140, py + 20, 10.0);
        int sl = TN(x + 100, py + 20), sr = TN(x + 180, py + 20); TW(sp, sl);
        rs->node_ids[0] = sl; rs->node_ids[1] = sr;
        Component *l = add_comp(circuit, COMP_INDUCTOR, x + 280, py + 20, 0);   // (240,py+20)-(320,py+20)
        l->props.inductor.inductance = 10e-3;
        l->props.inductor.ideal = idl[k] ? true : false;
        l->props.inductor.dcr = 50.0;
        int ll = TN(x + 240, py + 20), lr = TN(x + 320, py + 20); TW(sr, ll);
        l->node_ids[0] = ll; l->node_ids[1] = lr;
        int node = TN(x + 400, py + 20); TW(lr, node);
        Component *cc = add_comp(circuit, COMP_CAPACITOR, x + 400, py + 80, 90);
        cc->props.capacitor.capacitance = 1e-6;
        Component *g2 = add_comp(circuit, COMP_GROUND, x + 400, py + 160, 0);
        int rt = TN(x + 400, py + 40), rb = TN(x + 400, py + 120), gt = TN(x + 400, py + 140);
        TW(node, rt); TW(rb, gt);
        cc->node_ids[0] = rt; cc->node_ids[1] = rb; g2->node_ids[0] = gt;
        add_label(circuit, x + 460, py + 20, nm[k]);
    }
    return 12;
}

// 5. Gain-bandwidth product and slew rate against an infinite op-amp
static int place_id_opamp(Circuit *circuit, float x, float y) {
    static const int idl[3] = { 1, 0, 0 };
    static const double amp[3] = { 0.05, 0.05, 0.5 };
    static const char *nm[3] = { "ideal: 500 mV out",
                                 "real, small signal: 354 mV out",
                                 "real, large signal: a triangle" };
    for (int k = 0; k < 3; k++) {
        float py = y + k * 300;
        Component *v = add_comp(circuit, COMP_AC_VOLTAGE, x, py + 100, 0);      // +(x,py+60) -(x,py+140)
        if (!v) return 0;
        v->props.ac_voltage.amplitude = amp[k]; v->props.ac_voltage.frequency = 100e3;
        Component *g = add_comp(circuit, COMP_GROUND, x, py + 180, 0);
        connect_terminals(circuit, v, 1, g, 0);
        int sp = TN(x, py + 60); v->node_ids[0] = sp;
        Component *u = add_comp(circuit, COMP_OPAMP, x + 240, py + 40, 0);      // -(200,py+20) +(200,py+60) out(280,py+40)
        u->props.opamp.ideal = idl[k] ? true : false;
        u->props.opamp.gain = 1e5; u->props.opamp.gbw = 1e6; u->props.opamp.slew_rate = 0.5;
        int plus = TN(x + 200, py + 60); TW(sp, plus);        /* clear corridor: nothing sits on py+60 */
        int minus = TN(x + 200, py + 20);
        /* The gain network lives in its own column to the LEFT of the source, so the wire that
           feeds the + input never has to cross R1 (running the input along a resistor's own
           line reads - correctly - as a wire straight through the part). */
        Component *r1 = add_comp(circuit, COMP_RESISTOR, x - 100, py + 80, 90);  // (-100,py+40)-(-100,py+120)
        r1->props.resistor.resistance = 1000.0;
        Component *g1 = add_comp(circuit, COMP_GROUND, x - 100, py + 160, 0);
        int mleft = TN(x - 100, py + 20);
        int r1t = TN(x - 100, py + 40), r1b = TN(x - 100, py + 120), g1t = TN(x - 100, py + 140);
        TW(minus, mleft); TW(mleft, r1t); TW(r1b, g1t);
        r1->node_ids[0] = r1t; r1->node_ids[1] = r1b; g1->node_ids[0] = g1t;
        /* feedback over the top: out -> right -> up -> left through R2 -> down the same column */
        Component *r2 = add_comp(circuit, COMP_RESISTOR, x + 235, py - 40, 0);   // (195,py-40)-(275,py-40)
        r2->props.resistor.resistance = 9000.0;
        int out = TN(x + 280, py + 40), oright = TN(x + 320, py + 40), otop = TN(x + 320, py - 40);
        int r2r = TN(x + 275, py - 40), r2l = TN(x + 195, py - 40), fbl = TN(x - 100, py - 40);
        TW(out, oright); TW(oright, otop); TW(otop, r2r); TW(r2l, fbl); TW(fbl, mleft);
        r2->node_ids[0] = r2l; r2->node_ids[1] = r2r;
        u->node_ids[0] = minus; u->node_ids[1] = plus; u->node_ids[2] = out;
        int lnode = TN(x + 400, py + 40); TW(oright, lnode);
        Component *rl = add_comp(circuit, COMP_RESISTOR, x + 400, py + 100, 90);  // (400,py+60)-(400,py+140)
        rl->props.resistor.resistance = 10000.0;
        Component *gl = add_comp(circuit, COMP_GROUND, x + 400, py + 180, 0);
        int lt = TN(x + 400, py + 60), lb = TN(x + 400, py + 140), glt = TN(x + 400, py + 160);
        TW(lnode, lt); TW(lb, glt);
        rl->node_ids[0] = lt; rl->node_ids[1] = lb; gl->node_ids[0] = glt;
        add_label(circuit, x + 470, py + 40, nm[k]);
    }
    return 24;
}

// 6. The Early effect moves the operating point
static int place_id_bjt(Circuit *circuit, float x, float y) {
    static const int idl[2] = { 1, 0 };
    static const char *nm[2] = { "ideal: collector at 7.30 V",
                                 "real: collector sits lower" };
    for (int k = 0; k < 2; k++) {
        float py = y + k * 320;
        Component *vcc = add_comp(circuit, COMP_DC_VOLTAGE, x, py + 60, 0);     // +(x,py+20)
        if (!vcc) return 0;
        vcc->props.dc_voltage.voltage = 12.0;
        Component *g0 = add_comp(circuit, COMP_GROUND, x, py + 140, 0);
        connect_terminals(circuit, vcc, 1, g0, 0);
        int rail = TN(x, py + 20); vcc->node_ids[0] = rail;
        int rbtop = TN(x + 140, py + 20), rctop = TN(x + 340, py + 20);
        TW(rail, rbtop); TW(rbtop, rctop);
        Component *rb = add_comp(circuit, COMP_RESISTOR, x + 140, py + 80, 90); // (140,py+40)-(140,py+120)
        rb->props.resistor.resistance = 1.13e6;
        Component *rc = add_comp(circuit, COMP_RESISTOR, x + 340, py + 80, 90);
        rc->props.resistor.resistance = 4700.0;
        int rbt = TN(x + 140, py + 40), rbb = TN(x + 140, py + 120);
        int rct = TN(x + 340, py + 40), rcb = TN(x + 340, py + 120);
        TW(rbtop, rbt); TW(rctop, rct);
        rb->node_ids[0] = rbt; rb->node_ids[1] = rbb;
        rc->node_ids[0] = rct; rc->node_ids[1] = rcb;
        Component *q = add_comp(circuit, COMP_NPN_BJT, x + 260, py + 160, 0);   // B(240,py+160) C(280,py+140) E(280,py+180)
        q->props.bjt.bf = 100.0; q->props.bjt.vaf = 80.0;
        q->props.bjt.ideal = idl[k] ? true : false;
        int base = TN(x + 240, py + 160), bdrop = TN(x + 140, py + 160);
        TW(rbb, bdrop); TW(bdrop, base);
        int coll = TN(x + 280, py + 140), cdrop = TN(x + 340, py + 140);
        TW(rcb, cdrop); TW(cdrop, coll);
        int emit = TN(x + 280, py + 180), eb = TN(x + 280, py + 220);
        TW(emit, eb);
        Component *ge = add_comp(circuit, COMP_GROUND, x + 280, py + 240, 0);
        ge->node_ids[0] = eb;
        q->node_ids[0] = base; q->node_ids[1] = coll; q->node_ids[2] = emit;
        add_label(circuit, x + 420, py + 140, nm[k]);
    }
    return 12;
}

// 7. Channel-length modulation
static int place_id_mosfet(Circuit *circuit, float x, float y) {
    static const int idl[2] = { 1, 0 };
    static const double lam[2] = { 0.0, 0.05 };
    static const char *nm[2] = { "ideal: drain at 7.05 V",
                                 "real: drain at 5.65 V" };
    for (int k = 0; k < 2; k++) {
        float py = y + k * 340;
        Component *vdd = add_comp(circuit, COMP_DC_VOLTAGE, x, py + 60, 0);
        if (!vdd) return 0;
        vdd->props.dc_voltage.voltage = 12.0;
        Component *g0 = add_comp(circuit, COMP_GROUND, x, py + 140, 0);
        connect_terminals(circuit, vdd, 1, g0, 0);
        int rail = TN(x, py + 20); vdd->node_ids[0] = rail;
        int gtop = TN(x + 140, py + 20), rdtop = TN(x + 340, py + 20);
        TW(rail, gtop); TW(gtop, rdtop);
        Component *rg1 = add_comp(circuit, COMP_RESISTOR, x + 140, py + 80, 90);   // (140,py+40)-(140,py+120)
        rg1->props.resistor.resistance = 900e3;
        Component *rg2 = add_comp(circuit, COMP_RESISTOR, x + 140, py + 200, 90);  // (140,py+160)-(140,py+240)
        rg2->props.resistor.resistance = 300e3;
        Component *rd = add_comp(circuit, COMP_RESISTOR, x + 340, py + 80, 90);
        rd->props.resistor.resistance = 2200.0;
        int g1t = TN(x + 140, py + 40), g1b = TN(x + 140, py + 120);
        int g2t = TN(x + 140, py + 160), g2b = TN(x + 140, py + 240);
        int rdt = TN(x + 340, py + 40), rdb = TN(x + 340, py + 120);
        TW(gtop, g1t); TW(rdtop, rdt); TW(g1b, g2t);
        rg1->node_ids[0] = g1t; rg1->node_ids[1] = g1b;
        rg2->node_ids[0] = g2t; rg2->node_ids[1] = g2b;
        rd->node_ids[0] = rdt; rd->node_ids[1] = rdb;
        Component *gg = add_comp(circuit, COMP_GROUND, x + 140, py + 260, 0);
        gg->node_ids[0] = g2b;
        Component *m = add_comp(circuit, COMP_NMOS, x + 260, py + 160, 0);         // G(240,py+160) D(280,py+140) S(280,py+180)
        m->props.mosfet.vth = 1.5; m->props.mosfet.kp = 2e-3;
        m->props.mosfet.w = 1e-6; m->props.mosfet.l = 1e-6;    /* W/L = 1, so K = u_Cox(W/L) = 2 mA/V^2 */
        m->props.mosfet.lambda = lam[k];
        m->props.mosfet.ideal = idl[k] ? true : false;
        int gate = TN(x + 240, py + 160); TW(g2t, gate);
        int drain = TN(x + 280, py + 140), ddrop = TN(x + 340, py + 140);
        TW(rdb, ddrop); TW(ddrop, drain);
        int src = TN(x + 280, py + 180), sb = TN(x + 280, py + 220);
        TW(src, sb);
        Component *gs = add_comp(circuit, COMP_GROUND, x + 280, py + 240, 0);
        gs->node_ids[0] = sb;
        m->node_ids[0] = gate; m->node_ids[1] = drain; m->node_ids[2] = src;
        add_label(circuit, x + 420, py + 140, nm[k]);
    }
    return 16;
}


// 8. What a real op-amp gets wrong at DC, and the resistor that fixes half of it
static int place_id_opamp_err(Circuit *circuit, float x, float y) {
    for (int k = 0; k < 2; k++) {
        float py = y + k * 380;
        bool real = (k == 1);
        Component *u = add_comp(circuit, COMP_OPAMP, x + 240, py + 40, 0);   // -(200,py+20) +(200,py+60) out(280,py+40)
        if (!u) return 0;
        u->props.opamp.ideal = !real;
        u->props.opamp.gain = 1e5;
        u->props.opamp.voffset = 1e-3;      /* 1 mV input offset, a jellybean bipolar part */
        u->props.opamp.i_bias = 100e-9;     /* 100 nA into each input */
        int minus = TN(x + 200, py + 20), plus = TN(x + 200, py + 60);

        /* gain network: R1 to ground, Rf from the output, both in the left column */
        Component *r1 = add_comp(circuit, COMP_RESISTOR, x - 100, py + 80, 90);   // (-100,py+40)-(-100,py+120)
        r1->props.resistor.resistance = 1000.0;
        Component *g1 = add_comp(circuit, COMP_GROUND, x - 100, py + 160, 0);
        int mleft = TN(x - 100, py + 20), r1t = TN(x - 100, py + 40), r1b = TN(x - 100, py + 120), g1t = TN(x - 100, py + 140);
        TW(minus, mleft); TW(mleft, r1t); TW(r1b, g1t);
        r1->node_ids[0] = r1t; r1->node_ids[1] = r1b; g1->node_ids[0] = g1t;
        Component *rf = add_comp(circuit, COMP_RESISTOR, x + 235, py - 40, 0);    // (195,py-40)-(275,py-40)
        rf->props.resistor.resistance = 99000.0;                                  /* 1 + 99k/1k = x100 */
        int out = TN(x + 280, py + 40), oright = TN(x + 320, py + 40), otop = TN(x + 320, py - 40);
        int rfr = TN(x + 275, py - 40), rfl = TN(x + 195, py - 40), fbl = TN(x - 100, py - 40);
        TW(out, oright); TW(oright, otop); TW(otop, rfr); TW(rfl, fbl); TW(fbl, mleft);
        rf->node_ids[0] = rfl; rf->node_ids[1] = rfr;
        u->node_ids[0] = minus; u->node_ids[1] = plus; u->node_ids[2] = out;

        /* source resistance on the + input: 99k + 1k to ground, with a switch across the 99k */
        int ptap = TN(x + 120, py + 60), ptop = TN(x + 120, py + 100);
        TW(plus, ptap); TW(ptap, ptop);
        Component *rs_big = add_comp(circuit, COMP_RESISTOR, x + 120, py + 140, 90);  // (120,py+100)-(120,py+180)
        rs_big->props.resistor.resistance = 99000.0;
        Component *rs_small = add_comp(circuit, COMP_RESISTOR, x + 120, py + 220, 90); // (120,py+180)-(120,py+260)
        rs_small->props.resistor.resistance = 1000.0;
        Component *gs = add_comp(circuit, COMP_GROUND, x + 120, py + 280, 0);
        int mid = TN(x + 120, py + 180), sbot = TN(x + 120, py + 260);
        rs_big->node_ids[0] = ptop; rs_big->node_ids[1] = mid;
        rs_small->node_ids[0] = mid; rs_small->node_ids[1] = sbot;
        gs->node_ids[0] = sbot;
        if (real) {
            /* only the real stage gets the matching switch - it is the only one the error
               depends on, and it keeps exactly one switch in the template for --switch-test */
            Component *sw = add_comp(circuit, COMP_SPST_SWITCH, x + 40, py + 140, 90);  // (40,py+100)-(40,py+180)
            sw->props.switch_spst.closed = false;
            int swt = TN(x + 40, py + 100), swb = TN(x + 40, py + 180);
            TW(ptop, swt); TW(swb, mid);
            sw->node_ids[0] = swt; sw->node_ids[1] = swb;
            add_label(circuit, x + 360, py + 100, "close: Rs = 1k");
        }
        add_label(circuit, x + 360, py + 40,
                  real ? "real: -0.89 V"
                       : "ideal: 0 V");
    }
    return 15;
}


// 9. The same low-side switch built with three real devices from the part library
static int place_parts_mosfet(Circuit *circuit, float x, float y) {
    static const char *parts[3] = { "2N7000", "2N7002", "IRF540N" };
    static const char *nm[3] = {
        "2N7000: 143 mV",
        "2N7002: 233 mV",
        "IRF540N: 5 mV"
    };
    for (int k = 0; k < 3; k++) {
        float py = y + k * 360;
        Component *vdd = add_comp(circuit, COMP_DC_VOLTAGE, x, py + 60, 0);   // +(x,py+20)
        if (!vdd) return 0;
        vdd->props.dc_voltage.voltage = 12.0;
        Component *g0 = add_comp(circuit, COMP_GROUND, x, py + 140, 0);
        connect_terminals(circuit, vdd, 1, g0, 0);
        int rail = TN(x, py + 20), rt = TN(x + 200, py + 20);
        vdd->node_ids[0] = rail; TW(rail, rt);

        Component *rl = add_comp(circuit, COMP_RESISTOR, x + 200, py + 60, 90);   // (200,py+20)-(200,py+100)
        rl->props.resistor.resistance = 100.0;
        rl->props.resistor.power_rating = 5.0;                                    /* 1.4 W in this circuit */
        int rb = TN(x + 200, py + 100), rdrop = TN(x + 200, py + 140);
        rl->node_ids[0] = rt; rl->node_ids[1] = rb;
        TW(rb, rdrop);

        Component *m = add_comp(circuit, COMP_NMOS, x + 280, py + 160, 0);   // G(260,py+160) D(300,py+140) S(300,py+180)
        component_apply_part(m, parts[k]);                                   /* the data sheet model, by name */
        int drain = TN(x + 300, py + 140), gate = TN(x + 260, py + 160), src = TN(x + 300, py + 180);
        TW(rdrop, drain);
        m->node_ids[0] = gate; m->node_ids[1] = drain; m->node_ids[2] = src;
        int sb = TN(x + 300, py + 220);
        TW(src, sb);
        Component *gm = add_comp(circuit, COMP_GROUND, x + 300, py + 240, 0);
        gm->node_ids[0] = sb;

        /* gate held at the data sheet's 10 V test condition */
        Component *vg = add_comp(circuit, COMP_DC_VOLTAGE, x + 140, py + 240, 0);  // +(140,py+200) -(140,py+280)
        vg->props.dc_voltage.voltage = 10.0;
        Component *gg = add_comp(circuit, COMP_GROUND, x + 140, py + 320, 0);
        connect_terminals(circuit, vg, 1, gg, 0);
        int gp = TN(x + 140, py + 200), gu = TN(x + 140, py + 160);
        vg->node_ids[0] = gp;
        TW(gp, gu); TW(gu, gate);

        if (k == 0) {
            /* a second load the switch can bring in: twice the current through the same device */
            Component *r2 = add_comp(circuit, COMP_RESISTOR, x + 400, py + 60, 90);  // (400,py+20)-(400,py+100)
            r2->props.resistor.resistance = 100.0;
            r2->props.resistor.power_rating = 5.0;
            Component *sw = add_comp(circuit, COMP_SPST_SWITCH, x + 400, py + 160, 90); // (400,py+120)-(400,py+200)
            sw->props.switch_spst.closed = false;
            int r2t = TN(x + 400, py + 20), r2b = TN(x + 400, py + 100);
            int swt = TN(x + 400, py + 120), swb = TN(x + 400, py + 200), sj = TN(x + 400, py + 220);
            TW(rt, r2t); TW(r2b, swt); TW(swb, sj);
            int dj = TN(x + 350, py + 220), dd = TN(x + 350, py + 140);
            TW(sj, dj); TW(dj, dd); TW(dd, drain);
            r2->node_ids[0] = r2t; r2->node_ids[1] = r2b;
            sw->node_ids[0] = swt; sw->node_ids[1] = swb;
            add_label(circuit, x + 220, py - 2, "close: twice the current");
        }
        add_label(circuit, x + 30, py - 2, nm[k]);
    }
    return 24;
}


// 10. What a class-II ceramic actually gives you once there is voltage across it
static int place_cap_dcbias(Circuit *circuit, float x, float y) {
    static const double bias[3] = { 0.0, 2.0, 5.0 };
    static const char *nm[3] = {
        "no DC: 62 mV of ripple",
        "2 V DC: 125 mV",
        "5 V DC: 219 mV"
    };
    for (int k = 0; k < 3; k++) {
        float py = y + k * 300;
        Component *v = add_comp(circuit, COMP_SQUARE_WAVE, x, py + 60, 0);   // +(x,py+20)
        if (!v) return 0;
        v->props.square_wave.amplitude = 0.5; v->props.square_wave.frequency = 20e3;
        v->props.square_wave.duty = 0.5;
        Component *g0 = add_comp(circuit, COMP_GROUND, x, py + 140, 0);
        connect_terminals(circuit, v, 1, g0, 0);
        int sp = TN(x, py + 20); v->node_ids[0] = sp;
        Component *rs = hres(circuit, x + 140, py + 20, 20.0);               /* 0.5 V / 20 ohm = 25 mA */
        int sl = TN(x + 100, py + 20), sr = TN(x + 180, py + 20); TW(sp, sl);
        rs->node_ids[0] = sl; rs->node_ids[1] = sr;
        int node = TN(x + 240, py + 20); TW(sr, node);

        Component *cc = add_comp(circuit, COMP_CAPACITOR, x + 240, py + 80, 90);  // (240,py+40)-(240,py+120)
        component_apply_part(cc, "X5R 10uF");                                /* 10 uF, half at 2 V */
        int ct = TN(x + 240, py + 40), cb = TN(x + 240, py + 120);
        TW(node, ct);
        cc->node_ids[0] = ct; cc->node_ids[1] = cb;

        /* the bias sits under the capacitor, and is a short to the ripple */
        Component *vb = add_comp(circuit, COMP_DC_VOLTAGE, x + 240, py + 180, 0);  // +(240,py+140) -(240,py+220)
        vb->props.dc_voltage.voltage = bias[k];
        Component *gb = add_comp(circuit, COMP_GROUND, x + 240, py + 260, 0);
        connect_terminals(circuit, vb, 1, gb, 0);
        int bp = TN(x + 240, py + 140); vb->node_ids[0] = bp;
        TW(cb, bp);
        add_label(circuit, x + 320, py + 20, nm[k]);
    }
    return 18;
}


/* ======================= The 555, as a subcircuit =======================
   The block placed by the 555 template is a real definition: three 5k resistors setting 1/3
   and 2/3 of the supply, two comparators watching TRIGGER and THRESHOLD against them, the NOR
   latch they drive, and the discharge transistor. It is registered once and reused, so it
   behaves like any block a user builds with Ctrl+G - including being visible in the library.

   Internal node ids: 1 VCC, 2 TRIG, 3 THRES, 5 DISCH, 6 GND, 7 = 2/3 V+, 8 = 1/3 V+,
   9 SET, 10 RESET, 11 Q (this is the OUT pin), 12 QBAR (drives the discharge transistor). */
static int ne555_def_id(void) {
    static const struct { ComponentType t; float x, y; int a, b, c2; } spec[8] = {
        { COMP_RESISTOR, 100, 60,  1, 7, -1 },      /* R1  V+ -> 2/3 */
        { COMP_RESISTOR, 100, 180, 7, 8, -1 },      /* R2  2/3 -> 1/3 */
        { COMP_RESISTOR, 100, 300, 8, 6, -1 },      /* R3  1/3 -> GND */
        { COMP_OPAMP,    300, 100, 7, 3, 10 },      /* comparator A: -=2/3, +=THRES, out=RESET */
        { COMP_OPAMP,    300, 240, 2, 8, 9  },      /* comparator B: -=TRIG, +=1/3, out=SET */
        { COMP_NOR_GATE, 480, 120, 9, 11, 12 },     /* QBAR = NOR(SET, Q) */
        { COMP_NOR_GATE, 480, 240, 12, 10, 11 },    /* Q    = NOR(QBAR, RESET) */
        { COMP_NMOS,     660, 240, 12, 5, 6 },      /* discharge: gate QBAR, drain DISCH */
    };
    const int NPARTS = 8;

    SubCircuitDef one = {0}, *def = &one;
    def->component_data = calloc((size_t)NPARTS, sizeof(Component));
    if (!def->component_data) return 0;
    Component *parts = (Component *)def->component_data;

    for (int i = 0; i < NPARTS; i++) {
        Component *proto = component_create(spec[i].t, spec[i].x, spec[i].y);
        if (!proto) { free(def->component_data); def->component_data = NULL; return 0; }
        parts[i] = *proto;
        free(proto);
        Component *p = &parts[i];
        if (spec[i].t == COMP_RESISTOR) { p->props.resistor.resistance = 5000.0; p->props.resistor.power_rating = 1.0; }
        if (spec[i].t == COMP_OPAMP) {
            /* a comparator, and its rails are the logic levels the gates expect */
            p->props.opamp.ideal = true; p->props.opamp.gain = 1e5;
            p->props.opamp.vmax = 5.0; p->props.opamp.vmin = 0.0;
        }
        if (spec[i].t == COMP_NMOS) {
            p->props.mosfet.vth = 1.0; p->props.mosfet.kp = 0.05;
            p->props.mosfet.w = 1e-6; p->props.mosfet.l = 1e-6; p->props.mosfet.ideal = false;
        }
        p->node_ids[0] = spec[i].a;
        p->node_ids[1] = spec[i].b;
        if (spec[i].c2 >= 0) p->node_ids[2] = spec[i].c2;
        snprintf(p->label, sizeof p->label, "%c%d",
                 (spec[i].t == COMP_RESISTOR) ? 'R' : (spec[i].t == COMP_OPAMP) ? 'U' :
                 (spec[i].t == COMP_NOR_GATE) ? 'G' : 'M', i + 1);
    }

    snprintf(def->name, sizeof def->name, "NE555");
    def->component_data_size = (size_t)NPARTS * sizeof(Component);
    def->num_components = NPARTS;

    /* Laid out the way a 555 is actually drawn: TRIG, THRES and DISCH down the left, OUT on the
       right, V+ on top and GND underneath. It used to be the first three pins left and the last
       three right, purely by index, which put THRES and DISCH on the opposite side of the block
       from the RC network they connect to - so the wires to them could not be drawn without
       crossing the block or each other, and the template simply did not draw them at all.
       The three left pins are ordered by the HEIGHT of what they connect to - DISCH to the
       R_A/R_B junction at the top, then TRIG and THRES to the capacitor below - so the wires
       run to their nets without crossing one another. */
    static const struct { const char *name; int node; int side; int pos; } pins[6] = {
        /* Both supply pins sit right of centre. Centred, the top label landed on the same row as
           DISCH and printed through it, and the bottom pin's wire ran straight down through the
           block's own name. */
        { "V+",    1, 2, 5 },   /* top    */
        { "GND",   6, 3, 5 },   /* bottom */
        { "TRIG",  2, 0, 1 },
        { "THRES", 3, 0, 2 },
        { "OUT",  11, 1, 1 },   /* right  */
        { "DISCH", 5, 0, 0 },
    };
    def->num_pins = 6;
    for (int i = 0; i < 6; i++) {
        snprintf(def->pins[i].name, sizeof def->pins[i].name, "%s", pins[i].name);
        def->pins[i].internal_node_id = pins[i].node;
        def->pins[i].side = pins[i].side;
        def->pins[i].position = pins[i].pos;
    }
    def->internal_width = 760; def->internal_height = 400;
    /* Wide enough for its own pin names. THRES and DISCH are five characters each and the label
       text is a fixed size on SCREEN, so it does not shrink with the block: at the zoom this
       template opens at, a 120-wide block left TRIG and DISCH meeting in the middle and reading
       as one word. Nothing is drawn to these pins - the template assigns the block's node_ids
       directly - so the width is free to follow the labels. */
    def->block_width = 168; def->block_height = 120;
    return block_keep(def);
}

/* ===================================================================================
 * The BMI discharge stage AS THE PROJECT DREW IT - not as it should be drawn.
 *
 * This is the senior-design schematic transcribed without correction: a P-channel
 * IRF9540 passing the cell current down into R_Sense, an op-amp comparing the sense
 * voltage against a reference, and its output driving the gate through 1k.
 *
 * The loop runs the wrong way. A P-channel passes MORE current as its gate goes DOWN,
 * and the reference is on + with the sense on -, so a current that is too high drives
 * the output down, which asks for more current still. That is positive feedback and it
 * latches at one rail. The corrected version is the "E-Load: Constant Current Sink"
 * template, which is the same circuit with an N-channel low side and the inputs the
 * other way round. Both are here on purpose: the parts and their models are the same,
 * and the only difference is the sign of the loop.
 *
 * Internal nodes: 1 BAT, 2 GND, 3 VREF, 4 SENSE, 5 op-amp output, 6 gate.
 * =================================================================================== */
int circuits_register_bmi_block(void) {
    static const struct { ComponentType t; float x, y; int a, b, c2; } spec[4] = {
        { COMP_OPAMP,    260, 120,  4, 3, 5 },   /* -(sense) +(vref) out - as drawn */
        { COMP_RESISTOR, 440, 120,  5, 6, -1 },  /* R1, 1k into the gate */
        { COMP_PMOS,     600, 220,  6, 4, 1 },   /* G, D(sense), S(cell) */
        { COMP_RESISTOR, 600, 380,  4, 2, -1 },  /* R_Sense to ground */
    };
    const int NPARTS = 4;

    SubCircuitDef one = {0}, *def = &one;
    def->component_data = calloc((size_t)NPARTS, sizeof(Component));
    if (!def->component_data) return 0;
    Component *parts = (Component *)def->component_data;

    for (int i = 0; i < NPARTS; i++) {
        Component *proto = component_create(spec[i].t, spec[i].x, spec[i].y);
        if (!proto) { free(def->component_data); def->component_data = NULL; return 0; }
        parts[i] = *proto;
        free(proto);
        Component *p = &parts[i];
        if (spec[i].t == COMP_OPAMP) { p->props.opamp.ideal = true; p->props.opamp.gain = 1e5; }
        if (spec[i].t == COMP_PMOS) {
            component_apply_part(p, "IRF9540N");   /* the part the project specified */
            p->props.mosfet.external_gate_caps = true;
        }
        if (spec[i].t == COMP_RESISTOR) {
            p->props.resistor.resistance = (i == 1) ? 1000.0 : 3.2;   /* gate stopper, then sense */
            p->props.resistor.power_rating = 10.0;
        }
        p->node_ids[0] = spec[i].a;
        p->node_ids[1] = spec[i].b;
        if (spec[i].c2 >= 0) p->node_ids[2] = spec[i].c2;
        snprintf(p->label, sizeof p->label, "%c%d",
                 (spec[i].t == COMP_RESISTOR) ? 'R' : (spec[i].t == COMP_OPAMP) ? 'U' : 'M', i + 1);
    }

    snprintf(def->name, sizeof def->name, "BMI");
    def->component_data_size = (size_t)NPARTS * sizeof(Component);
    def->num_components = NPARTS;

    static const struct { const char *name; int node; } pins[4] = {
        { "BAT", 1 }, { "VREF", 3 }, { "GND", 2 }, { "SENSE", 4 }
    };
    def->num_pins = 4;
    for (int i = 0; i < 4; i++) {
        snprintf(def->pins[i].name, sizeof def->pins[i].name, "%s", pins[i].name);
        def->pins[i].internal_node_id = pins[i].node;
        def->pins[i].side = (i < 2) ? 0 : 1;
        def->pins[i].position = i % 2;
    }
    def->internal_width = 760; def->internal_height = 480;
    def->block_width = 120; def->block_height = 100;
    return block_keep(def);
}

int circuits_builtin_block(const char *name) {
    return !strcmp(name, "NE555") ? ne555_def_id() : !strcmp(name, "BMI") ? circuits_register_bmi_block() : 0;
}

// 11. The classic astable, with the 555 as a block that really contains a 555
static int place_ne555_astable(Circuit *circuit, float x, float y) {
    int def_id = ne555_def_id();
    if (!def_id) return 0;

    Component *vcc = add_comp(circuit, COMP_DC_VOLTAGE, x, y + 60, 0);        // +(x,y+20)
    if (!vcc) return 0;
    vcc->props.dc_voltage.voltage = 5.0;
    Component *g0 = add_comp(circuit, COMP_GROUND, x, y + 140, 0);
    connect_terminals(circuit, vcc, 1, g0, 0);
    int rail = TN(x, y + 20), rt = TN(x + 160, y + 20); vcc->node_ids[0] = rail; TW(rail, rt);

    Component *ra = add_comp(circuit, COMP_RESISTOR, x + 160, y + 80, 90);    // (160,y+40)-(160,y+120)
    ra->props.resistor.resistance = 10e3;
    int rab = TN(x + 160, y + 120);
    ra->node_ids[0] = TN(x + 160, y + 40); ra->node_ids[1] = rab;
    TW(rt, ra->node_ids[0]);

    Component *rb = add_comp(circuit, COMP_RESISTOR, x + 160, y + 200, 90);   // (160,y+160)-(160,y+240)
    rb->props.resistor.resistance = 10e3;
    int rbt = TN(x + 160, y + 160), rbb = TN(x + 160, y + 240);
    rb->node_ids[0] = rbt; rb->node_ids[1] = rbb;
    TW(rab, rbt);

    Component *ct = add_comp(circuit, COMP_CAPACITOR, x + 160, y + 320, 90);  // (160,y+280)-(160,y+360)
    ct->props.capacitor.capacitance = 10e-9;
    int ctt = TN(x + 160, y + 280), ctb = TN(x + 160, y + 360);
    ct->node_ids[0] = ctt; ct->node_ids[1] = ctb;
    TW(rbb, ctt);
    Component *gc = add_comp(circuit, COMP_GROUND, x + 160, y + 400, 0);
    connect_terminals(circuit, ct, 1, gc, 0);

    /* the block: V+, GND, TRIG, THRES, OUT, DISCH */
    /* Set the pin layout before insertion. Adding a generic block first
       would leave four unused terminal nodes inside the NE555 symbol. */
    Component *ic = component_create(COMP_SUBCIRCUIT, x + 400, y + 200);
    if (!ic) return 0;
    ic->props.subcircuit.def_id = def_id;
    ic->num_terminals = 6;
    snprintf(ic->props.subcircuit.name, sizeof ic->props.subcircuit.name, "NE555");
    if (circuit_add_component(circuit, ic) < 0) {
        component_free(ic);
        return 0;
    }
    int pin_vp = ic->node_ids[0], pin_gnd = ic->node_ids[1];
    int pin_trig = ic->node_ids[2], pin_thres = ic->node_ids[3];
    int pin_out = ic->node_ids[4], pin_disch = ic->node_ids[5];
    float supply_x, supply_y;
    component_get_terminal_pos(ic, 0, &supply_x, &supply_y);

    /* V+ up to the supply rail, which now runs the width of the sheet above everything. */
    TW(rt, TN(supply_x, y + 20));
    TW(TN(supply_x, y + 20), pin_vp);

    /* GND straight down to its own symbol, clear of the block. */
    Component *gi = add_comp(circuit, COMP_GROUND, supply_x, y + 440, 0);
    TW(pin_gnd, create_node_at(circuit, gi, 0));

    /* DISCH back to the R_A / R_B junction, above the two wires below it. */
    TW(pin_disch, TN(x + 240, y + 160));
    TW(TN(x + 240, y + 160), TN(x + 240, y + 120));
    TW(TN(x + 240, y + 120), rab);

    /* TRIG and THRES strapped at the pins - which is the thing that makes it astable - and one
       wire from there down to the top of the capacitor. */
    TW(pin_trig, pin_thres);
    TW(pin_thres, TN(x + 200, y + 200));
    TW(TN(x + 200, y + 200), TN(x + 200, y + 280));
    TW(TN(x + 200, y + 280), ctt);

    /* OUT to the load, stepping down one row so nothing runs diagonally. */
    int out_n = TN(x + 620, y + 180);
    TW(pin_out, out_n);
    TW(out_n, TN(x + 620, y + 200));

    Component *rl = add_comp(circuit, COMP_RESISTOR, x + 700, y + 260, 90);   // (700,y+220)-(700,y+300)
    rl->props.resistor.resistance = 10e3;
    int lt = TN(x + 700, y + 220), lb = TN(x + 700, y + 300);
    rl->node_ids[0] = lt; rl->node_ids[1] = lb;
    TW(TN(x + 620, y + 200), TN(x + 700, y + 200)); TW(TN(x + 700, y + 200), lt);
    Component *gl = add_comp(circuit, COMP_GROUND, x + 700, y + 340, 0);
    connect_terminals(circuit, rl, 1, gl, 0);

    return 10;
}

/* =====================================================================================
 * Interview prep: instrumentation and the oscilloscope.
 *
 * These are the measurement questions - the ones where the circuit is fine and the
 * answer on the screen is wrong because of how it was measured. Every one of them is a
 * real interview question at a company that builds or tests hardware, and every one is
 * a mistake that costs a day in the lab the first time you make it.
 *
 * Nothing here duplicates an existing template: the signal-integrity templates
 * (Signal Reflections, Impedance Matching, SPI Lines) are about what the BOARD does,
 * and these are about what the INSTRUMENT does to what the board did.
 * =================================================================================== */

/* A 10x probe and a scope input, as a network: 9M in parallel with the compensation
   trimmer, feeding the scope's 1M in parallel with its 15 pF. The divider is flat only
   when 9M * Ccomp = 1M * 15 pF, i.e. Ccomp = 1.67 pF. */
static void probe_channel(Circuit *circuit, float x, float y, double ccomp, int src_node, const char *tag) {
    Component *rp = hres(circuit, x + 80, y, 9e6);                      // (40,0)-(120,0)
    Component *cp = hcap(circuit, x + 80, y - 80, ccomp);               // (40,-80)-(120,-80)
    int pl = TN(x + 40, y), pr = TN(x + 120, y);
    int cl = TN(x + 40, y - 80), cr = TN(x + 120, y - 80);
    TW(src_node, pl); TW(pl, cl); TW(pr, cr);
    rp->node_ids[0] = pl; rp->node_ids[1] = pr;
    cp->node_ids[0] = cl; cp->node_ids[1] = cr;

    int tip = TN(x + 200, y);
    TW(pr, tip);
    Component *rin = vres(circuit, x + 200, y + 100, 1e6);              // (200,60)-(200,140)
    Component *cin = vcap(circuit, x + 280, y + 100, 15e-12);           // (280,60)-(280,140)
    int rt = TN(x + 200, y + 60), rb = TN(x + 200, y + 140);
    int ct = TN(x + 280, y + 60), cb = TN(x + 280, y + 140);
    TW(tip, rt); TW(rt, ct); TW(rb, cb);
    rin->node_ids[0] = rt; rin->node_ids[1] = rb;
    cin->node_ids[0] = ct; cin->node_ids[1] = cb;
    Component *g = add_comp(circuit, COMP_GROUND, x + 200, y + 200, 0);
    g->node_ids[0] = TN(x + 200, y + 180);
    TW(rb, TN(x + 200, y + 180));
    add_label(circuit, x + 380, y + 100, tag);
}

static int place_iv_probe_comp(Circuit *circuit, float x, float y) {
    /* the scope's own CAL output: 1 kHz square, 0..5 V, out of about 1 k */
    static const double ccomp[3] = { 0.8e-12, 1.67e-12, 3.3e-12 };
    static const char *tag[3] = {
        "trimmer too low: rounded edge",
        "trimmer right: square",
        "trimmer too high: overshoot"
    };
    for (int k = 0; k < 3; k++) {
        float py = y + k * 320;
        Component *cal = add_comp(circuit, COMP_SQUARE_WAVE, x, py + 60, 0);   // +(x,py+20) -(x,py+100)
        if (!cal) return 0;
        cal->props.square_wave.amplitude = 2.5; cal->props.square_wave.offset = 2.5;
        cal->props.square_wave.frequency = 1000.0; cal->props.square_wave.duty = 0.5;
        Component *gc = add_comp(circuit, COMP_GROUND, x, py + 160, 0);
        connect_terminals(circuit, cal, 1, gc, 0);
        int sp = TN(x, py + 20); cal->node_ids[0] = sp;
        Component *rsrc = hres(circuit, x + 100, py + 20, 1000.0);             // (60,20)-(140,20)
        int sl = TN(x + 60, py + 20), sr = TN(x + 140, py + 20);
        TW(sp, sl); rsrc->node_ids[0] = sl; rsrc->node_ids[1] = sr;
        probe_channel(circuit, x + 180, py + 20, ccomp[k], sr, tag[k]);
    }
    return 24;
}

static int place_iv_probe_loading(Circuit *circuit, float x, float y) {
    /* 3.3 V, 1 MHz square out of 10 k with 5 pF of board stray: 50 ns natural edge */
    static const double cprobe[3] = { 0.0, 100e-12, 12e-12 };
    static const double rprobe[3] = { 0.0, 1e6, 10e6 };
    static const char *tag[3] = {
        "no probe: 50 ns",
        "1x probe: 1050 ns",
        "10x probe: 170 ns"
    };
    for (int k = 0; k < 3; k++) {
        float py = y + k * 260;
        Component *src = add_comp(circuit, COMP_SQUARE_WAVE, x, py + 60, 0);
        if (!src) return 0;
        src->props.square_wave.amplitude = 1.65; src->props.square_wave.offset = 1.65;
        src->props.square_wave.frequency = 1e6; src->props.square_wave.duty = 0.5;
        Component *gs = add_comp(circuit, COMP_GROUND, x, py + 160, 0);
        connect_terminals(circuit, src, 1, gs, 0);
        int sp = TN(x, py + 20); src->node_ids[0] = sp;
        Component *rs = hres(circuit, x + 100, py + 20, 10e3);
        int sl = TN(x + 60, py + 20), sr = TN(x + 140, py + 20);
        TW(sp, sl); rs->node_ids[0] = sl; rs->node_ids[1] = sr;
        int node = TN(x + 220, py + 20); TW(sr, node);

        Component *cstray = vcap(circuit, x + 220, py + 80, 5e-12);            // (220,20)-(220,140) wait: 40 tall each way
        int st = TN(x + 220, py + 40), sb = TN(x + 220, py + 120);
        TW(node, st); cstray->node_ids[0] = st; cstray->node_ids[1] = sb;
        Component *g1 = add_comp(circuit, COMP_GROUND, x + 220, py + 180, 0);
        g1->node_ids[0] = TN(x + 220, py + 160); TW(sb, TN(x + 220, py + 160));

        if (cprobe[k] > 0) {
            Component *rp = vres(circuit, x + 320, py + 80, rprobe[k]);
            Component *cp = vcap(circuit, x + 400, py + 80, cprobe[k]);
            int rt = TN(x + 320, py + 40), rb = TN(x + 320, py + 120);
            int ct = TN(x + 400, py + 40), cb = TN(x + 400, py + 120);
            TW(node, TN(x + 320, py + 20)); TW(TN(x + 320, py + 20), rt); TW(rt, ct); TW(rb, cb);
            rp->node_ids[0] = rt; rp->node_ids[1] = rb;
            cp->node_ids[0] = ct; cp->node_ids[1] = cb;
            Component *g2 = add_comp(circuit, COMP_GROUND, x + 320, py + 180, 0);
            g2->node_ids[0] = TN(x + 320, py + 160); TW(rb, TN(x + 320, py + 160));
        }
        add_label(circuit, x + 480, py + 80, tag[k]);
    }
    return 20;
}

static int place_iv_ground_lead(Circuit *circuit, float x, float y) {
    /* 12 pF of probe tip resonating with the inductance of the return path */
    static const double lead[2] = { 150e-9, 15e-9 };
    static const char *tag[2] = {
        "6 inch clip: rings at 119 MHz",
        "half inch tip: 375 MHz"
    };
    for (int k = 0; k < 2; k++) {
        float py = y + k * 300;
        Component *src = add_comp(circuit, COMP_PULSE_SOURCE, x, py + 60, 0);
        if (!src) return 0;
        src->props.pulse_source.v_low = 0; src->props.pulse_source.v_high = 3.3;
        src->props.pulse_source.pulse_width = 60e-9; src->props.pulse_source.period = 120e-9;
        src->props.pulse_source.rise_time = 1e-9; src->props.pulse_source.fall_time = 1e-9;
        Component *gs = add_comp(circuit, COMP_GROUND, x, py + 160, 0);
        connect_terminals(circuit, src, 1, gs, 0);
        int sp = TN(x, py + 20); src->node_ids[0] = sp;
        Component *rs = hres(circuit, x + 100, py + 20, 50.0);
        int sl = TN(x + 60, py + 20), sr = TN(x + 140, py + 20);
        TW(sp, sl); rs->node_ids[0] = sl; rs->node_ids[1] = sr;
        int tip = TN(x + 220, py + 20); TW(sr, tip);

        Component *ctip = vcap(circuit, x + 220, py + 80, 12e-12);
        int ct = TN(x + 220, py + 40), cb = TN(x + 220, py + 120);
        TW(tip, ct); ctip->node_ids[0] = ct; ctip->node_ids[1] = cb;
        Component *lg = add_comp(circuit, COMP_INDUCTOR, x + 220, py + 180, 90);   // (220,140)-(220,220)
        lg->props.inductor.inductance = lead[k];
        lg->props.inductor.dcr = 1.0;
        int lt = TN(x + 220, py + 140), lb = TN(x + 220, py + 220);
        TW(cb, lt); lg->node_ids[0] = lt; lg->node_ids[1] = lb;
        Component *g2 = add_comp(circuit, COMP_GROUND, x + 220, py + 260, 0);
        g2->node_ids[0] = TN(x + 220, py + 240); TW(lb, TN(x + 220, py + 240));
        add_label(circuit, x + 300, py + 120, tag[k]);
    }
    return 14;
}

static int place_iv_scope_input_z(Circuit *circuit, float x, float y) {
    /* a 50 ohm generator into 3 ft of 50 ohm coax (five LC sections), read two ways */
    static const double rterm[2] = { 1e6, 50.0 };
    static const char *tag[2] = {
        "1 Mohm input: reads 2 V",
        "50 ohm input: reads 1 V"
    };
    for (int k = 0; k < 2; k++) {
        float py = y + k * 340;
        Component *src = add_comp(circuit, COMP_PULSE_SOURCE, x, py + 60, 0);
        if (!src) return 0;
        src->props.pulse_source.v_low = 0; src->props.pulse_source.v_high = 2.0;   /* 2 V open-circuit = 1 V into 50 */
        src->props.pulse_source.pulse_width = 40e-9; src->props.pulse_source.period = 100e-9;
        src->props.pulse_source.rise_time = 1e-9; src->props.pulse_source.fall_time = 1e-9;
        Component *gs = add_comp(circuit, COMP_GROUND, x, py + 160, 0);
        connect_terminals(circuit, src, 1, gs, 0);
        int sp = TN(x, py + 20); src->node_ids[0] = sp;
        Component *rout = hres(circuit, x + 100, py + 20, 50.0);
        int sl = TN(x + 60, py + 20), sr = TN(x + 140, py + 20);
        TW(sp, sl); rout->node_ids[0] = sl; rout->node_ids[1] = sr;

        /* 3 ft of RG-58: one Delay Line, Z0 = 50 ohm and 5 ns one way. It used to be five L-C
           sections standing in for the cable; the part carries the delay itself, so the far end
           stays at zero until the wave gets there instead of ramping with the driver. */
        Component *cable = add_comp(circuit, COMP_DELAY_LINE, x + 300, py + 20, 0);   // (260,20)-(340,20)
        cable->props.delay_line.z0 = 50.0;
        cable->props.delay_line.delay = 5e-9;
        cable->props.delay_line.ideal = true;
        int ca = TN(x + 260, py + 20), cb2 = TN(x + 340, py + 20);
        TW(sr, ca);
        cable->node_ids[0] = ca; cable->node_ids[1] = cb2;
        int prev = cb2;
        Component *rin = vres(circuit, x + 460, py + 80, rterm[k]);
        int rt = TN(x + 460, py + 40), rb = TN(x + 460, py + 120);
        TW(prev, TN(x + 420, py + 20)); TW(TN(x + 420, py + 20), TN(x + 460, py + 20)); TW(TN(x + 460, py + 20), rt);
        rin->node_ids[0] = rt; rin->node_ids[1] = rb;
        Component *g2 = add_comp(circuit, COMP_GROUND, x + 460, py + 180, 0);
        g2->node_ids[0] = TN(x + 460, py + 160); TW(rb, TN(x + 460, py + 160));
        add_label(circuit, x + 540, py + 80, tag[k]);
    }
    return 12;
}

static int place_iv_ac_coupling(Circuit *circuit, float x, float y) {
    /* 12 V rail with 200 mVpp of 100 kHz ripple on it, read DC-coupled and AC-coupled */
    Component *rail = add_comp(circuit, COMP_DC_VOLTAGE, x - 140, y + 60, 0);
    if (!rail) return 0;
    rail->props.dc_voltage.voltage = 12.0;
    Component *gr = add_comp(circuit, COMP_GROUND, x - 140, y + 160, 0);
    connect_terminals(circuit, rail, 1, gr, 0);
    Component *ripple = add_comp(circuit, COMP_AC_VOLTAGE, x + 60, y + 60, 0);
    ripple->props.ac_voltage.amplitude = 0.1; ripple->props.ac_voltage.frequency = 100e3;
    connect_terminals(circuit, rail, 0, ripple, 0);
    int b = create_node_at(circuit, ripple, 1);
    int node = TN(x + 220, y + 20);
    int corner = TN(x + 160, y + 20);
    wire_ortho(circuit, b, corner);
    TW(corner, node);
    Component *rload = vres(circuit, x + 220, y + 100, 1000.0);
    int lt = TN(x + 220, y + 60), lb = TN(x + 220, y + 140);
    TW(node, lt); rload->node_ids[0] = lt; rload->node_ids[1] = lb;
    Component *gl = add_comp(circuit, COMP_GROUND, x + 220, y + 200, 0);
    gl->node_ids[0] = TN(x + 220, y + 180); TW(lb, TN(x + 220, y + 180));

    /* DC-coupled channel: straight to a 1 M input */
    Component *rdc = vres(circuit, x + 360, y + 100, 1e6);
    int dt = TN(x + 360, y + 60), db = TN(x + 360, y + 140);
    TW(node, TN(x + 360, y + 20)); TW(TN(x + 360, y + 20), dt);
    rdc->node_ids[0] = dt; rdc->node_ids[1] = db;
    Component *gd = add_comp(circuit, COMP_GROUND, x + 360, y + 200, 0);
    gd->node_ids[0] = TN(x + 360, y + 180); TW(db, TN(x + 360, y + 180));

    /* AC-coupled channel: the scope's own 0.1 uF blocking cap ahead of the same 1 M */
    Component *cblk = hcap(circuit, x + 520, y + 20, 0.1e-6);      // (480,20)-(560,20)
    int cl = TN(x + 480, y + 20), cr = TN(x + 560, y + 20);
    TW(node, cl); cblk->node_ids[0] = cl; cblk->node_ids[1] = cr;
    Component *rac = vres(circuit, x + 640, y + 100, 1e6);
    int at = TN(x + 640, y + 60), ab = TN(x + 640, y + 140);
    TW(cr, TN(x + 640, y + 20)); TW(TN(x + 640, y + 20), at);
    rac->node_ids[0] = at; rac->node_ids[1] = ab;
    Component *ga = add_comp(circuit, COMP_GROUND, x + 640, y + 200, 0);
    ga->node_ids[0] = TN(x + 640, y + 180); TW(ab, TN(x + 640, y + 180));

    add_label(circuit, x + 300, y + 260, "DC-coupled: 12 V, ripple too small to see");
    add_label(circuit, x + 300, y + 290, "AC-coupled: only the ripple");
    return 12;
}

static int place_iv_shunt_sense(Circuit *circuit, float x, float y) {
    /* the same 12 V, 1 A load measured with a 100 mohm shunt, low side and high side */
    Component *v1 = dc_rail(circuit, x, y, 12.0); if (!v1) return 0;
    int rail1 = TN(x, y);
    Component *rl1 = vres(circuit, x + 160, y + 220, 11.9);   // (160,180)-(160,260): 1 A with the shunt in series
    rl1->props.resistor.power_rating = 15.0;                 /* a 12 W load, so rate it like one */
    int l1t = TN(x + 160, y + 180), l1b = TN(x + 160, y + 260);
    TW(rail1, TN(x + 160, y)); TW(TN(x + 160, y), l1t);
    rl1->node_ids[0] = l1t; rl1->node_ids[1] = l1b;
    Component *sh1 = vres(circuit, x + 160, y + 380, 0.1);    // (160,340)-(160,420): the LOW-SIDE shunt
    int s1t = TN(x + 160, y + 340), s1b = TN(x + 160, y + 420);
    TW(l1b, s1t); sh1->node_ids[0] = s1t; sh1->node_ids[1] = s1b;
    Component *g1 = add_comp(circuit, COMP_GROUND, x + 160, y + 480, 0);
    g1->node_ids[0] = TN(x + 160, y + 460); TW(s1b, TN(x + 160, y + 460));
    add_label(circuit, x - 40, y + 520, "low side: lifts the load's ground");

    /* high side: same shunt at the top of the rail, read by a difference amp */
    float hx = x + 900;
    Component *v2 = dc_rail(circuit, hx, y, 12.0);
    int rail2 = TN(hx, y);
    Component *sh2 = hres(circuit, hx + 100, y + 100, 0.1);   // (60,100)-(140,100): HIGH-SIDE shunt
    int s2l = TN(hx + 60, y + 100), s2r = TN(hx + 140, y + 100);
    TW(rail2, TN(hx + 60, y)); TW(TN(hx + 60, y), s2l);
    sh2->node_ids[0] = s2l; sh2->node_ids[1] = s2r;
    // Put the load above the shunt, leaving both sense leads below it.
    Component *rl2 = hres(circuit, hx + 200, y, 11.9);
    rl2->props.resistor.power_rating = 15.0;
    Component *g2 = add_comp(circuit, COMP_GROUND, hx + 240, y + 60, 0);
    wire_ortho(circuit, s2r, create_node_at(circuit, rl2, 0));
    connect_terminals(circuit, rl2, 1, g2, 0);

    /* difference amp, gain 20: 100 mV of difference on a 12 V common mode -> 2 V out */
    Component *u = add_comp(circuit, COMP_OPAMP, hx + 500, y + 140, 0);   // -(460,120) +(460,160) out(540,140)
    u->props.opamp.ideal = true; u->props.opamp.gain = 1e5;
    Component *rin1 = hres(circuit, hx + 340, y + 120, 10e3);
    Component *rin2 = hres(circuit, hx + 340, y + 160, 10e3);
    Component *rfb = hres(circuit, hx + 500, y + 40, 200e3);
    Component *rgn = vres(circuit, hx + 420, y + 240, 200e3);
    int minus = TN(hx + 460, y + 120), plus = TN(hx + 460, y + 160);
    int i1l = TN(hx + 300, y + 120), i1r = TN(hx + 380, y + 120);
    int i2l = TN(hx + 300, y + 160), i2r = TN(hx + 380, y + 160);
    /* load side to the inverting input, rail side to the non-inverting one, so a current
       flowing INTO the load comes out of the amplifier positive */
    TW(s2r, TN(hx + 140, y + 120)); TW(TN(hx + 140, y + 120), i1l);
    TW(s2l, TN(hx + 60, y + 160)); TW(TN(hx + 60, y + 160), i2l);
    TW(i1r, minus); TW(i2r, plus);
    rin1->node_ids[0] = i1l; rin1->node_ids[1] = i1r;
    rin2->node_ids[0] = i2l; rin2->node_ids[1] = i2r;
    int out = TN(hx + 540, y + 140), o1 = TN(hx + 580, y + 140), o2 = TN(hx + 580, y + 40), fr = TN(hx + 540, y + 40), fl = TN(hx + 460, y + 40);
    TW(out, o1); TW(o1, o2); TW(o2, fr); TW(fl, minus);
    rfb->node_ids[0] = fl; rfb->node_ids[1] = fr;
    int gt = TN(hx + 420, y + 200), gb = TN(hx + 420, y + 280);
    TW(plus, TN(hx + 420, y + 160)); TW(TN(hx + 420, y + 160), gt);
    rgn->node_ids[0] = gt; rgn->node_ids[1] = gb;
    Component *g3 = add_comp(circuit, COMP_GROUND, hx + 420, y + 340, 0);
    g3->node_ids[0] = TN(hx + 420, y + 320); TW(gb, TN(hx + 420, y + 320));
    u->node_ids[0] = minus; u->node_ids[1] = plus; u->node_ids[2] = out;
    add_label(circuit, hx - 20, y + 240, "high side: load stays grounded");

    return 20;
}

static int place_iv_kelvin(Circuit *circuit, float x, float y) {
    /* 1 A forced through a 10 mohm shunt that has 50 mohm of lead each side */
    Component *isrc = add_comp(circuit, COMP_DC_CURRENT, x, y + 100, 180);   /* source pushes 1 A up through the chain */
    if (!isrc) return 0;
    isrc->props.dc_current.current = 1.0;
    int itop = create_node_at(circuit, isrc, 1);
    Component *gi = add_comp(circuit, COMP_GROUND, x, y + 200, 0);
    connect_terminals(circuit, isrc, 0, gi, 0);

    Component *lead1 = hres(circuit, x + 140, y + 60, 0.05);      // (100,60)-(180,60)
    Component *rsh = hres(circuit, x + 300, y + 60, 0.010);       // (260,60)-(340,60): the part under test
    Component *lead2 = hres(circuit, x + 460, y + 60, 0.05);      // (420,60)-(500,60)
    int a = TN(x + 100, y + 60), b = TN(x + 180, y + 60), c = TN(x + 260, y + 60), d = TN(x + 340, y + 60), e = TN(x + 420, y + 60), f = TN(x + 500, y + 60);
    TW(itop, a); TW(b, c); TW(d, e);
    lead1->node_ids[0] = a; lead1->node_ids[1] = b;
    rsh->node_ids[0] = c; rsh->node_ids[1] = d;
    lead2->node_ids[0] = e; lead2->node_ids[1] = f;
    Component *gf = add_comp(circuit, COMP_GROUND, x + 560, y + 120, 0);
    connect_terminals(circuit, lead2, 1, gf, 0);

    /* 2-wire: measure at the connector, outside both leads */
    Component *m2 = vres(circuit, x + 100, y + 220, 10e6);
    int m2t = TN(x + 100, y + 180), m2b = TN(x + 100, y + 260);
    TW(a, TN(x + 100, y + 100)); TW(TN(x + 100, y + 100), m2t);
    m2->node_ids[0] = m2t; m2->node_ids[1] = m2b;
    Component *g2 = add_comp(circuit, COMP_GROUND, x + 100, y + 320, 0);
    g2->node_ids[0] = TN(x + 100, y + 300); TW(m2b, TN(x + 100, y + 300));

    /* 4-wire: two more leads land on the body of the part and go to a differential input.
       They have the same 50 mohm, but they carry no current, so they drop nothing - and the
       input has to be differential, because neither sense point is at ground. */
    Component *s1 = vres(circuit, x + 260, y + 200, 0.05);        // sense lead from the shunt's high side
    Component *s2 = vres(circuit, x + 340, y + 200, 0.05);        // sense lead from its low side
    int s1t = TN(x + 260, y + 160), s1b = TN(x + 260, y + 240);
    int s2t = TN(x + 340, y + 160), s2b = TN(x + 340, y + 240);
    TW(c, TN(x + 260, y + 100)); TW(TN(x + 260, y + 100), s1t);
    TW(d, TN(x + 340, y + 100)); TW(TN(x + 340, y + 100), s2t);
    s1->node_ids[0] = s1t; s1->node_ids[1] = s1b;
    s2->node_ids[0] = s2t; s2->node_ids[1] = s2b;

    Component *u = add_comp(circuit, COMP_OPAMP, x + 500, y + 360, 0);   // -(460,340) +(460,380) out(540,360)
    u->props.opamp.ideal = true; u->props.opamp.gain = 1e5;
    Component *ri1 = hres(circuit, x + 380, y + 340, 100e3);
    Component *ri2 = hres(circuit, x + 380, y + 380, 100e3);
    Component *rf = hres(circuit, x + 500, y + 260, 100e3);
    Component *rg = vres(circuit, x + 420, y + 460, 100e3);
    int minus = TN(x + 460, y + 340), plus = TN(x + 460, y + 380);
    int i1l = TN(x + 340, y + 340), i1r = TN(x + 420, y + 340);
    int i2l = TN(x + 340, y + 380), i2r = TN(x + 420, y + 380);
    TW(s2b, TN(x + 340, y + 300)); TW(TN(x + 340, y + 300), i1l);
    TW(s1b, TN(x + 260, y + 380)); TW(TN(x + 260, y + 380), i2l);
    TW(i1r, minus); TW(i2r, plus);
    ri1->node_ids[0] = i1l; ri1->node_ids[1] = i1r;
    ri2->node_ids[0] = i2l; ri2->node_ids[1] = i2r;
    int out = TN(x + 540, y + 360), o1 = TN(x + 580, y + 360), o2 = TN(x + 580, y + 260), fr = TN(x + 540, y + 260), fl = TN(x + 460, y + 260);
    TW(out, o1); TW(o1, o2); TW(o2, fr); TW(fl, minus);
    rf->node_ids[0] = fl; rf->node_ids[1] = fr;
    int gt = TN(x + 420, y + 420), gb = TN(x + 420, y + 500);
    TW(plus, TN(x + 420, y + 380)); TW(TN(x + 420, y + 380), gt);
    rg->node_ids[0] = gt; rg->node_ids[1] = gb;
    Component *g4 = add_comp(circuit, COMP_GROUND, x + 420, y + 560, 0);
    g4->node_ids[0] = TN(x + 420, y + 540); TW(gb, TN(x + 420, y + 540));
    u->node_ids[0] = minus; u->node_ids[1] = plus; u->node_ids[2] = out;

    add_label(circuit, x + 620, y + 220, "2 wires: 110 mV");
    add_label(circuit, x + 620, y + 360, "4 wires: 10 mV");
    return 22;
}

/* =====================================================================================
 * Interview prep: converters and power delivery.
 *
 * Buck Converter already shows that Vout = D Vin with an ideal switch. These four are the
 * questions asked ABOUT that circuit: draw me the waveform at every node of a DISCRETE
 * one, what happens at light load, why not just use a linear regulator, and how does the
 * high-side gate get above the rail.
 * =================================================================================== */

static int place_iv_buck_nodes(Circuit *circuit, float x, float y) {
    Component *vin = dc_rail(circuit, x, y, 12.0); if (!vin) return 0;      // +(x,y)
    int in = TN(x, y);

    /* high-side PMOS: source on the rail, gate held off by Rg, pulled down by an NPN.
       This is the discrete version of what a controller IC does inside. */
    Component *m = add_comp(circuit, COMP_PMOS, x + 300, y, 0);
    component_apply_part(m, "IRF9540N");   /* a real power P-channel. The generic PMOS default is a
                                             small-signal device - R_DS(on) near 180 ohm - and it
                                             cannot switch an amp, which is the whole template. */
    m->props.mosfet.source_on_top = true;
    /* This preset isolates the power stage from gate-drive delays. */
    m->props.mosfet.external_gate_caps = true;
    int gate = create_node_at(circuit, m, 0);
    int drain = create_node_at(circuit, m, 1);
    int source = create_node_at(circuit, m, 2);
    TW(in, TN(x, y - 120));
    TW(TN(x, y - 120), TN(x + 320, y - 120));
    TW(TN(x + 320, y - 120), source);
    Component *rg = hres(circuit, x + 100, y, 1000.0);
    int drive = TN(x + 220, y);
    TW(in, create_node_at(circuit, rg, 0));
    TW(create_node_at(circuit, rg, 1), drive);
    TW(drive, gate);
    rg->props.resistor.power_rating = 0.5;      /* 12 V across 1 k every time the NPN pulls it down */

    Component *q = add_comp(circuit, COMP_NPN_BJT, x + 200, y + 160, 0);    // B(180,160) C(220,140) E(220,180)
    int qb = TN(x + 180, y + 160), qc = TN(x + 220, y + 140), qe = TN(x + 220, y + 180);
    TW(drive, qc);
    Component *gq = add_comp(circuit, COMP_GROUND, x + 220, y + 240, 0);
    gq->node_ids[0] = TN(x + 220, y + 220); TW(qe, TN(x + 220, y + 220));
    Component *rb = hres(circuit, x + 120, y + 160, 1000.0);                // (80,160)-(160,160)
    int rbl = TN(x + 80, y + 160), rbr = TN(x + 160, y + 160);
    TW(rbr, qb); rb->node_ids[0] = rbl; rb->node_ids[1] = rbr;
    Component *pwm = add_comp(circuit, COMP_PULSE_SOURCE, x, y + 220, 0);   // +(x,y+180) -(x,y+260)
    pwm->props.pulse_source.v_low = 0; pwm->props.pulse_source.v_high = 5.0;
    pwm->props.pulse_source.period = 20e-6; pwm->props.pulse_source.pulse_width = 10e-6;
    pwm->props.pulse_source.rise_time = pwm->props.pulse_source.fall_time = 1e-6;   /* a discrete driver has real edges: 1 us of a 20 us period */
    int pp = TN(x, y + 180);
    pwm->node_ids[0] = pp;
    TW(pp, TN(x, y + 160)); TW(TN(x, y + 160), rbl);
    Component *gp = add_comp(circuit, COMP_GROUND, x, y + 320, 0);
    connect_terminals(circuit, pwm, 1, gp, 0);

    /* switching node, catch diode, and the L-C that averages it */
    int sw = TN(x + 400, y + 20); TW(drain, sw);
    Component *d = add_comp(circuit, COMP_SCHOTTKY, x + 400, y + 100, 270);
    Component *gd = add_comp(circuit, COMP_GROUND, x + 400, y + 200, 0);
    TW(sw, create_node_at(circuit, d, 1));   /* cathode to SW */
    connect_terminals(circuit, d, 0, gd, 0);
    Component *l = hind(circuit, x + 520, y + 20, 220e-6);                  // (480,20)-(560,20)
    l->props.inductor.current = 0.9;   /* start at the current it will settle at: a cold start is a
                                          10 A L-C inrush that has nothing to do with the lesson */
    int ll = TN(x + 480, y + 20), lr = TN(x + 560, y + 20);
    TW(sw, ll); l->node_ids[0] = ll; l->node_ids[1] = lr;
    int out = TN(x + 640, y + 20); TW(lr, out);
    Component *ldb = out_stage(circuit, x + 640, y + 20, out, 100e-6, 6.0, 0.0);
    ldb->props.resistor.power_rating = 30.0;    /* 5 W steady - and it rings to 12 V before the L-C settles */

    return 20;
}

static int place_iv_ldo_vs_buck(Circuit *circuit, float x, float y) {
    /* 12 V in, 5 V out, 1 A. The same job done two ways, with the input current measured */
    Component *v1 = dc_rail(circuit, x, y, 12.0); if (!v1) return 0;
    int in1 = TN(x, y);
    Component *sh1 = add_comp(circuit, COMP_AMMETER, x + 100, y, 0);       // (60,0)-(140,0): input current
    int s1l = TN(x + 60, y), s1r = TN(x + 140, y);
    TW(in1, s1l); sh1->node_ids[0] = s1l; sh1->node_ids[1] = s1r;
    Component *cin1 = vcap(circuit, x + 170, y + 80, 10e-6);               // (170,40)-(170,120): the input cap every regulator needs
    int ci1t = TN(x + 170, y + 40), ci1b = TN(x + 170, y + 120);
    TW(s1r, TN(x + 170, y)); TW(TN(x + 170, y), ci1t);
    cin1->node_ids[0] = ci1t; cin1->node_ids[1] = ci1b;
    Component *gci1 = add_comp(circuit, COMP_GROUND, x + 170, y + 180, 0);
    gci1->node_ids[0] = TN(x + 170, y + 160); TW(ci1b, TN(x + 170, y + 160));
    Component *reg = add_comp(circuit, COMP_7805, x + 240, y, 0);          // IN(200,0) OUT(280,0) GND(240,30)
    int ri = TN(x + 200, y), ro = TN(x + 280, y), rgn = TN(x + 240, y + 30);
    TW(s1r, ri);
    reg->node_ids[0] = ri; reg->node_ids[1] = ro; reg->node_ids[2] = rgn;
    Component *gr = add_comp(circuit, COMP_GROUND, x + 240, y + 100, 0);
    gr->node_ids[0] = TN(x + 240, y + 80); TW(rgn, TN(x + 240, y + 80));
    int o1 = TN(x + 360, y); TW(ro, o1);
    Component *ld1 = out_stage(circuit, x + 360, y, o1, 10e-6, 5.0, 5.0);
    ld1->props.resistor.power_rating = 10.0;      /* a 5 W load */

    /* the same 5 V from a switcher: 12 V chopped at 42 % duty */
    float by = y + 360;
    Component *v2 = dc_rail(circuit, x, by, 12.0);
    int in2 = TN(x, by);
    Component *sh2 = add_comp(circuit, COMP_AMMETER, x + 100, by, 0);
    // Display mean input currents over 100 PWM periods, independent of frame timing.
    sh1->props.ammeter.average_period = sh2->props.ammeter.average_period = 1e-3;
    int s2l = TN(x + 60, by), s2r = TN(x + 140, by);
    TW(in2, s2l); sh2->node_ids[0] = s2l; sh2->node_ids[1] = s2r;
    // The input capacitor is on the converter side of the current shunt.
    Component *cin2 = vcap(circuit, x + 170, by + 80, 10e-6);
    int ci2t = TN(x + 170, by + 40), ci2b = TN(x + 170, by + 120);
    TW(s2r, TN(x + 170, by)); TW(TN(x + 170, by), ci2t);
    cin2->node_ids[0] = ci2t; cin2->node_ids[1] = ci2b;
    Component *gci2 = add_comp(circuit, COMP_GROUND, x + 170, by + 180, 0);
    gci2->node_ids[0] = TN(x + 170, by + 160); TW(ci2b, TN(x + 170, by + 160));
    Component *sw = pwm_switch(circuit, x + 240, by, 100e3, 0.44);
    int si = TN(x + 200, by), so = TN(x + 280, by); TW(s2r, si);
    sw->node_ids[0] = si; sw->node_ids[1] = so;
    int node_sw = TN(x + 340, by); TW(so, node_sw);
    Component *d = add_comp(circuit, COMP_SCHOTTKY, x + 340, by + 80, 90);
    int da = TN(x + 340, by + 40), dk = TN(x + 340, by + 120);
    TW(node_sw, da);
    d->node_ids[0] = dk; d->node_ids[1] = da;
    Component *gd = add_comp(circuit, COMP_GROUND, x + 340, by + 180, 0);
    gd->node_ids[0] = TN(x + 340, by + 160); TW(dk, TN(x + 340, by + 160));
    Component *l = hind(circuit, x + 440, by, 47e-6);
    int ll = TN(x + 400, by), lr = TN(x + 480, by); TW(node_sw, ll);
    l->node_ids[0] = ll; l->node_ids[1] = lr;
    int o2 = TN(x + 560, by); TW(lr, o2);
    Component *ld2 = out_stage(circuit, x + 560, by, o2, 220e-6, 5.0, 5.0);
    ld2->props.resistor.power_rating = 15.0;   /* 4.8 W steady, and it rings a little on the way there */

    add_label(circuit, x + 560, y + 60, "linear: about 980 mA in");
    add_label(circuit, x + 760, by + 60, "switcher: about 420 mA in");
    return 30;
}

static int place_iv_bootstrap(Circuit *circuit, float x, float y) {
    /* A high-side N-channel gate has to go ABOVE the rail. The bootstrap capacitor is how,
       and this shows what it costs: it only refills while the switch node is low. */
    static const double duty[2] = { 0.5, 0.999 };
    static const double period[2] = { 10e-6, 100e-3 };  /* the second one simply never comes back down */
    static const char *tag[2] = {
        "switching: the capacitor refills every cycle",
        "always on: the capacitor runs empty"
    };
    for (int k = 0; k < 2; k++) {
        float py = y + k * 320;
        Component *rail = dc_rail(circuit, x, py, 12.0); if (!rail) return 0;
        int vdd = TN(x, py);
        Component *d = add_comp(circuit, COMP_DIODE, x + 160, py, 0);      // A(120,0) K(200,0)
        int da = TN(x + 120, py), dk = TN(x + 200, py);
        TW(vdd, da); d->node_ids[0] = da; d->node_ids[1] = dk;
        int boot = TN(x + 280, py); TW(dk, boot);

        Component *cb = vcap(circuit, x + 280, py + 100, 100e-9);          // (280,60)-(280,140)
        int cbt = TN(x + 280, py + 60), cbb = TN(x + 280, py + 140);
        TW(boot, cbt); cb->node_ids[0] = cbt; cb->node_ids[1] = cbb;
        /* the driver's quiescent current, as the load that empties the cap */
        Component *rq = vres(circuit, x + 380, py + 100, 2e3);
        int rqt = TN(x + 380, py + 60), rqb = TN(x + 380, py + 140);
        TW(cbt, rqt); TW(cbb, rqb);
        rq->node_ids[0] = rqt; rq->node_ids[1] = rqb;

        /* the switch node itself, driven as the power stage would drive it */
        Component *swn = add_comp(circuit, COMP_PULSE_SOURCE, x + 280, py + 220, 0);  // +(280,180) -(280,260)
        swn->props.pulse_source.v_low = 0; swn->props.pulse_source.v_high = 12.0;
        swn->props.pulse_source.period = period[k];
        swn->props.pulse_source.pulse_width = duty[k] * period[k];
        swn->props.pulse_source.rise_time = swn->props.pulse_source.fall_time = 1e-6;
        int swp = TN(x + 280, py + 180);
        swn->node_ids[0] = swp;
        TW(cbb, swp);
        Component *gs = add_comp(circuit, COMP_GROUND, x + 280, py + 320, 0);
        connect_terminals(circuit, swn, 1, gs, 0);
        add_label(circuit, x + 460, py + 100, tag[k]);
    }
    return 16;
}

/* =====================================================================================
 * Interview prep: I/O, termination and signal integrity.
 *
 * Signal Reflections shows a line terminated or not; SPI Lines and RS-485 show real buses.
 * These five are the questions asked about them: what SERIES termination does that parallel
 * does not, how you pick a pull-up, and the two ways a neighbouring signal ruins yours.
 * =================================================================================== */

/* A 3.3 V CMOS driver into a metre of 50 ohm coax: one Delay Line part, 5 ns one way. This
   used to be five L-C sections approximating the same cable; the part carries the delay in its
   own history instead, so the far end stays at exactly zero until the wave arrives and the
   time step no longer has to be short against a section. Returns the far-end node. */
static int fast_line(Circuit *circuit, float x, float y, int src, double rs_val, Component **rs_out) {
    Component *rs = hres(circuit, x + 60, y, rs_val);
    int sl = TN(x + 20, y), sr = TN(x + 100, y);
    TW(src, sl); rs->node_ids[0] = sl; rs->node_ids[1] = sr;
    if (rs_out) *rs_out = rs;
    Component *ln = add_comp(circuit, COMP_DELAY_LINE, x + 220, y, 0);   // (180,0)-(260,0)
    ln->props.delay_line.z0 = 50.0;
    ln->props.delay_line.delay = 5e-9;
    ln->props.delay_line.ideal = true;
    int a = TN(x + 180, y), b = TN(x + 260, y);
    TW(sr, a);
    ln->node_ids[0] = a; ln->node_ids[1] = b;
    return b;
}

static int place_iv_termination(Circuit *circuit, float x, float y) {
    /* one driver, one line, three ways of ending it */
    static const double rser[3] = { 25.0, 58.0, 25.0 };   /* driver alone, driver + 33 series, driver alone */
    static const double rpar[3] = { 0.0,  0.0,  50.0 };
    static const char *tag[3] = {
        "no termination: overshoots to 4.4 V",
        "33 ohm at the source: clean 3.3 V",
        "50 ohm at the load: clean, but only 2.2 V"
    };
    for (int k = 0; k < 3; k++) {
        float py = y + k * 320;
        Component *drv = add_comp(circuit, COMP_PULSE_SOURCE, x, py + 60, 0);   // +(x,py+20) -(x,py+100)
        if (!drv) return 0;
        drv->props.pulse_source.v_low = 0; drv->props.pulse_source.v_high = 3.3;
        drv->props.pulse_source.pulse_width = 20e-9; drv->props.pulse_source.period = 40e-9;
        drv->props.pulse_source.rise_time = drv->props.pulse_source.fall_time = 200e-12;   /* 200 ps: far shorter than the 1.5 ns the line takes, which is when termination starts to matter */
        Component *gd = add_comp(circuit, COMP_GROUND, x, py + 160, 0);
        connect_terminals(circuit, drv, 1, gd, 0);
        int sp = TN(x, py + 20); drv->node_ids[0] = sp;
        int far = fast_line(circuit, x, py + 20, sp, rser[k], NULL);
        int rx = TN(x + 1060, py + 20); TW(far, rx);
        if (rpar[k] > 0) {
            Component *rt = vres(circuit, x + 1060, py + 80, rpar[k]);
            int rtt = TN(x + 1060, py + 40), rtb = TN(x + 1060, py + 120);
            TW(rx, rtt); rt->node_ids[0] = rtt; rt->node_ids[1] = rtb;
            Component *gt = add_comp(circuit, COMP_GROUND, x + 1060, py + 180, 0);
            gt->node_ids[0] = TN(x + 1060, py + 160); TW(rtb, TN(x + 1060, py + 160));
        }
        Component *crx = vcap(circuit, x + 1160, py + 80, 10e-12);   /* the receiver's input pin */
        int ct = TN(x + 1160, py + 40), cb = TN(x + 1160, py + 120);
        TW(rx, TN(x + 1160, py + 20)); TW(TN(x + 1160, py + 20), ct);
        crx->node_ids[0] = ct; crx->node_ids[1] = cb;
        Component *gr = add_comp(circuit, COMP_GROUND, x + 1160, py + 180, 0);
        gr->node_ids[0] = TN(x + 1160, py + 160); TW(cb, TN(x + 1160, py + 160));
        add_label(circuit, x + 1240, py + 60, tag[k]);
    }
    return 42;
}

static int place_iv_pullup_sizing(Circuit *circuit, float x, float y) {
    /* the same open-drain bus, three pull-ups, 400 pF of bus capacitance */
    static const double rp[3] = { 10e3, 4.7e3, 1e3 };
    static const char *tag[3] = {
        "10k: 8.8 us, 0.33 mA",
        "4.7k: 4.1 us, 0.7 mA",
        "1k: 0.88 us, 3.3 mA"
    };
    for (int k = 0; k < 3; k++) {
        float py = y + k * 380;
        Component *rail = dc_rail(circuit, x, py, 3.3); if (!rail) return 0;
        int vdd = TN(x, py);
        Component *r = vres(circuit, x + 100, py + 60, rp[k]);            // (100,py+20)-(100,py+100)
        int rt = TN(x + 100, py + 20), rb = TN(x + 100, py + 100);
        TW(vdd, TN(x + 100, py)); TW(TN(x + 100, py), rt);
        r->node_ids[0] = rt; r->node_ids[1] = rb;
        int bus = TN(x + 100, py + 140); TW(rb, bus);

        Component *cb = vcap(circuit, x + 200, py + 200, 400e-12);        // (200,py+160)-(200,py+240)
        int ct = TN(x + 200, py + 160), cbm = TN(x + 200, py + 240);
        TW(bus, TN(x + 200, py + 140)); TW(TN(x + 200, py + 140), ct);
        cb->node_ids[0] = ct; cb->node_ids[1] = cbm;
        Component *gc = add_comp(circuit, COMP_GROUND, x + 200, py + 300, 0);
        gc->node_ids[0] = TN(x + 200, py + 280); TW(cbm, TN(x + 200, py + 280));

        /* the open-drain device that pulls the bus down */
        Component *m = add_comp(circuit, COMP_NMOS, x + 360, py + 160, 0);  // G(340,160) D(380,140) S(380,180)
        component_apply_part(m, "2N7000");
        /* Isolate the pull-up and the explicitly placed bus capacitance. */
        m->props.mosfet.external_gate_caps = true;
        m->props.mosfet.cds = 0;
        int gate = TN(x + 340, py + 160), drain = TN(x + 380, py + 140), srcn = TN(x + 380, py + 180);
        TW(TN(x + 200, py + 140), TN(x + 380, py + 140));   /* through the junction, not across it: a wire that passes over a node makes the flow display guess */
        m->node_ids[0] = gate; m->node_ids[1] = drain; m->node_ids[2] = srcn;
        Component *gm = add_comp(circuit, COMP_GROUND, x + 380, py + 240, 0);
        gm->node_ids[0] = TN(x + 380, py + 220); TW(srcn, TN(x + 380, py + 220));
        Component *pw = add_comp(circuit, COMP_PULSE_SOURCE, x + 280, py + 240, 0);  // +(280,200) -(280,280)
        pw->props.pulse_source.v_low = 0; pw->props.pulse_source.v_high = 5.0;
        pw->props.pulse_source.period = 40e-6; pw->props.pulse_source.pulse_width = 20e-6;
        pw->props.pulse_source.rise_time = pw->props.pulse_source.fall_time = 1e-6;
        int pp = TN(x + 280, py + 200); pw->node_ids[0] = pp;
        TW(pp, TN(x + 280, py + 160)); TW(TN(x + 280, py + 160), gate);
        Component *gp = add_comp(circuit, COMP_GROUND, x + 280, py + 300, 0);
        connect_terminals(circuit, pw, 1, gp, 0);
        add_label(circuit, x + 165, py + 10, tag[k]);
    }
    return 33;
}

static int place_iv_ground_bounce(Circuit *circuit, float x, float y) {
    /* one driver switching hard, one quiet line, one shared return inductance */
    /* The driver is a pulse source, so there is no separate rail to draw - one used to be
       placed here and its + terminal connected to nothing at all. */
    Component *drv = add_comp(circuit, COMP_PULSE_SOURCE, x + 160, y + 60, 0);   // +(160,20) -(160,100)
    if (!drv) return 0;
    drv->props.pulse_source.v_low = 0; drv->props.pulse_source.v_high = 3.3;
    drv->props.pulse_source.pulse_width = 20e-9; drv->props.pulse_source.period = 50e-9;
    drv->props.pulse_source.rise_time = drv->props.pulse_source.fall_time = 1e-9;
    int dp = TN(x + 160, y + 20), dn = TN(x + 160, y + 100);
    drv->node_ids[0] = dp; drv->node_ids[1] = dn;
    Component *rout = hres(circuit, x + 280, y + 20, 10.0);       // (240,20)-(320,20)
    rout->props.resistor.power_rating = 1.0;
    int rl = TN(x + 240, y + 20), rr = TN(x + 320, y + 20);
    TW(dp, rl); rout->node_ids[0] = rl; rout->node_ids[1] = rr;
    int load = TN(x + 400, y + 20); TW(rr, load);
    Component *cl = vcap(circuit, x + 400, y + 80, 100e-12);      // (400,40)-(400,120)
    int clt = TN(x + 400, y + 40), clb = TN(x + 400, y + 120);
    TW(load, clt); cl->node_ids[0] = clt; cl->node_ids[1] = clb;

    /* The load capacitor returns to the BOARD ground - it is off-chip. The driver returns to the
       chip's own ground, and that reaches the board through one 5 nH bond wire. So the charging
       current has to cross the bond wire, which is the entire point. */
    Component *gload = add_comp(circuit, COMP_GROUND, x + 480, y + 180, 0);
    gload->node_ids[0] = TN(x + 480, y + 160);
    TW(clb, TN(x + 480, y + 120)); TW(TN(x + 480, y + 120), TN(x + 480, y + 160));
    int localgnd = TN(x + 400, y + 200);
    TW(dn, TN(x + 160, y + 200)); TW(TN(x + 160, y + 200), localgnd);
    Component *lb = add_comp(circuit, COMP_INDUCTOR, x + 400, y + 280, 90);   // (400,240)-(400,320)
    lb->props.inductor.inductance = 5e-9; lb->props.inductor.dcr = 0.05;
    int lt = TN(x + 400, y + 240), lbm = TN(x + 400, y + 320);
    TW(localgnd, lt); lb->node_ids[0] = lt; lb->node_ids[1] = lbm;
    Component *gb = add_comp(circuit, COMP_GROUND, x + 400, y + 380, 0);
    gb->node_ids[0] = TN(x + 400, y + 360); TW(lbm, TN(x + 400, y + 360));

    /* the quiet output: a pin held low, referred to the SAME local ground */
    Component *rq = vres(circuit, x + 620, y + 120, 50.0);        // (620,80)-(620,160)
    rq->props.resistor.power_rating = 1.0;
    int rqt = TN(x + 620, y + 80), rqb = TN(x + 620, y + 160);
    TW(rqb, TN(x + 620, y + 200)); TW(TN(x + 620, y + 200), localgnd);
    rq->node_ids[0] = rqt; rq->node_ids[1] = rqb;
    Component *cq = vcap(circuit, x + 760, y + 120, 10e-12);      // (760,80)-(760,160)
    int cqt = TN(x + 760, y + 80), cqb = TN(x + 760, y + 160);
    TW(rqt, TN(x + 760, y + 80)); cq->node_ids[0] = cqt; cq->node_ids[1] = cqb;
    Component *gq = add_comp(circuit, COMP_GROUND, x + 760, y + 220, 0);
    gq->node_ids[0] = TN(x + 760, y + 200); TW(cqb, TN(x + 760, y + 200));

    add_label(circuit, x + 840, y + 100, "quiet pin: held low");
    add_label(circuit, x + 480, y + 280, "shared ground lead, 5 nH");
    return 13;
}

static int place_iv_crosstalk(Circuit *circuit, float x, float y) {
    /* one aggressor, two victims: the difference is what drives the victim */
    static const double rv[2] = { 10e3, 10.0 };
    static const char *tag[2] = {
        "weakly held by 10k: jumps 0.94 V",
        "held by a 10 ohm driver: no glitch"
    };
    for (int k = 0; k < 2; k++) {
        float py = y + k * 320;
        Component *agg = add_comp(circuit, COMP_PULSE_SOURCE, x, py + 60, 0);
        if (!agg) return 0;
        agg->props.pulse_source.v_low = 0; agg->props.pulse_source.v_high = 3.3;
        agg->props.pulse_source.pulse_width = 20e-9; agg->props.pulse_source.period = 50e-9;
        agg->props.pulse_source.rise_time = agg->props.pulse_source.fall_time = 1e-9;
        Component *ga = add_comp(circuit, COMP_GROUND, x, py + 160, 0);
        connect_terminals(circuit, agg, 1, ga, 0);
        int ap = TN(x, py + 20); agg->node_ids[0] = ap;
        Component *ra = hres(circuit, x + 100, py + 20, 25.0);
        int al = TN(x + 60, py + 20), ar = TN(x + 140, py + 20);
        TW(ap, al); ra->node_ids[0] = al; ra->node_ids[1] = ar;
        int agn = TN(x + 240, py + 20); TW(ar, agn);
        Component *ca = vcap(circuit, x + 240, py + 80, 5e-12);           /* the aggressor's own trace C */
        int cat = TN(x + 240, py + 40), cab = TN(x + 240, py + 120);
        TW(agn, cat); ca->node_ids[0] = cat; ca->node_ids[1] = cab;
        Component *gca = add_comp(circuit, COMP_GROUND, x + 240, py + 180, 0);
        gca->node_ids[0] = TN(x + 240, py + 160); TW(cab, TN(x + 240, py + 160));

        /* the coupling between the two traces: 2 pF of running side by side */
        Component *cm = hcap(circuit, x + 360, py + 20, 2e-12);           // (320,20)-(400,20)
        int cml = TN(x + 320, py + 20), cmr = TN(x + 400, py + 20);
        TW(agn, cml); cm->node_ids[0] = cml; cm->node_ids[1] = cmr;
        int vic = TN(x + 500, py + 20); TW(cmr, vic);

        Component *cv = vcap(circuit, x + 500, py + 80, 5e-12);
        int cvt = TN(x + 500, py + 40), cvb = TN(x + 500, py + 120);
        TW(vic, cvt); cv->node_ids[0] = cvt; cv->node_ids[1] = cvb;
        Component *gcv = add_comp(circuit, COMP_GROUND, x + 500, py + 180, 0);
        gcv->node_ids[0] = TN(x + 500, py + 160); TW(cvb, TN(x + 500, py + 160));
        Component *rvv = vres(circuit, x + 620, py + 80, rv[k]);
        int rvt = TN(x + 620, py + 40), rvb = TN(x + 620, py + 120);
        TW(vic, TN(x + 620, py + 20)); TW(TN(x + 620, py + 20), rvt);
        rvv->node_ids[0] = rvt; rvv->node_ids[1] = rvb;
        Component *grv = add_comp(circuit, COMP_GROUND, x + 620, py + 180, 0);
        grv->node_ids[0] = TN(x + 620, py + 160); TW(rvb, TN(x + 620, py + 160));
        add_label(circuit, x + 700, py + 80, tag[k]);
    }
    return 24;
}

static int place_iv_esd_clamp(Circuit *circuit, float x, float y) {
    /* an input pin with rail clamps, overdriven two ways */
    static const double rlim[2] = { 1e3, 220e3 };
    static const char *tag[2] = {
        "1k: 2.1 mA in the diode",
        "220k: 6.7 uA in the diode"
    };
    for (int k = 0; k < 2; k++) {
        float py = y + k * 460;
        Component *rail = dc_rail(circuit, x, py, 3.3); if (!rail) return 0;
        int vdd = TN(x, py);
        Component *ext = add_comp(circuit, COMP_DC_VOLTAGE, x + 160, py + 220, 0);   // +(160,180) -(160,260)
        ext->props.dc_voltage.voltage = 6.0;
        Component *ge = add_comp(circuit, COMP_GROUND, x + 160, py + 320, 0);
        connect_terminals(circuit, ext, 1, ge, 0);
        int ep = TN(x + 160, py + 180); ext->node_ids[0] = ep;
        Component *rl = vres(circuit, x + 160, py + 100, rlim[k]);       // (160,60)-(160,140)
        int rlt = TN(x + 160, py + 60), rlb = TN(x + 160, py + 140);
        TW(ep, rlb); rl->node_ids[0] = rlt; rl->node_ids[1] = rlb;
        int pin = TN(x + 300, py + 60); TW(rlt, pin);

        /* Both diode cathodes face up. The upper diode feeds VDD, the lower one feeds the pin. */
        Component *d1 = add_comp(circuit, COMP_DIODE, x + 300, py - 40, 270);
        TW(pin, create_node_at(circuit, d1, 0));
        wire_ortho(circuit, create_node_at(circuit, d1, 1), vdd);
        Component *d2 = add_comp(circuit, COMP_DIODE, x + 420, py + 120, 270);
        wire_ortho(circuit, pin, create_node_at(circuit, d2, 1));
        Component *gd2 = add_comp(circuit, COMP_GROUND, x + 420, py + 220, 0);
        connect_terminals(circuit, d2, 0, gd2, 0);
        Component *rin = vres(circuit, x + 560, py + 120, 1e6);          /* the gate the pin drives */
        int rit = TN(x + 560, py + 80), rib = TN(x + 560, py + 160);
        TW(pin, TN(x + 560, py + 60)); TW(TN(x + 560, py + 60), rit);
        rin->node_ids[0] = rit; rin->node_ids[1] = rib;
        Component *gri = add_comp(circuit, COMP_GROUND, x + 560, py + 220, 0);
        gri->node_ids[0] = TN(x + 560, py + 200); TW(rib, TN(x + 560, py + 200));
        add_label(circuit, x + 660, py + 120, tag[k]);
    }
    return 20;
}

/* =====================================================================================
 * Interview prep: analog fundamentals.
 *
 * The four questions that come up whatever the job is. Thevenin Equivalent, RC Step
 * Response and Cascode already cover the textbook versions; these are the ones where the
 * textbook answer and the interview answer are different.
 * =================================================================================== */

static int place_iv_cap_energy(Circuit *circuit, float x, float y) {
    /* C1 charged to 10 V, switched onto an equal empty C2. Twice, through very different
       resistances, to make the point that the resistance is not what decides the loss. */
    static const double rt[2] = { 1.0, 100.0 };
    static const char *tag[2] = {
        "1 ohm: done in 100 us",
        "100 ohm: done in 10 ms"
    };
    for (int k = 0; k < 2; k++) {
        float py = y + k * 320;
        Component *c1 = vcap(circuit, x, py + 100, 100e-6);              // (x,py+60)-(x,py+140)
        if (!c1) return 0;
        c1->props.capacitor.voltage = 10.0;                             /* charged before the switch closes */
        int c1t = TN(x, py + 60), c1b = TN(x, py + 140);
        c1->node_ids[0] = c1t; c1->node_ids[1] = c1b;
        Component *g1 = add_comp(circuit, COMP_GROUND, x, py + 200, 0);
        g1->node_ids[0] = TN(x, py + 180); TW(c1b, TN(x, py + 180));

        /* An NMOS, turned so its channel lies along the row and its gate hangs below: the drain
           on the left where the charged capacitor is, the source on the right. K is set so the
           channel is rt[k] at the middle of the transfer, where V_gs is about 12.5 V. */
        Component *sw = add_comp(circuit, COMP_NMOS, x + 180, py + 40, 270);   // D(160,20) S(200,20) G(180,60)
        sw->props.mosfet.vth = 1.0;
        sw->props.mosfet.kp = 1.0 / (11.5 * rt[k]);
        sw->props.mosfet.lambda = 0.0;
        sw->props.mosfet.ideal = true;              /* square law, no parasitics: this is the switch */
        int si = TN(x + 160, py + 20), so = TN(x + 200, py + 20), ctl = TN(x + 180, py + 60);
        TW(c1t, TN(x, py + 20)); TW(TN(x, py + 20), si);
        sw->node_ids[1] = si; sw->node_ids[2] = so; sw->node_ids[0] = ctl;   /* D, S, G */
        Component *pw = add_comp(circuit, COMP_PULSE_SOURCE, x + 180, py + 140, 0);  // +(180,100) -(180,180)
        /* 15 V, not 5: an NMOS pass transistor stops conducting when its source reaches
           V_gate - V_th, so a gate at the rail would leave the transfer unfinished. This is
           what a gate driver or a bootstrap is for. */
        pw->props.pulse_source.v_low = 0; pw->props.pulse_source.v_high = 15.0;
        pw->props.pulse_source.delay = 20e-3;      /* close it well after the scope has started */
        pw->props.pulse_source.rise_time = pw->props.pulse_source.fall_time = 1e-6;
        pw->props.pulse_source.pulse_width = 10.0; pw->props.pulse_source.period = 100.0;
        int pp = TN(x + 180, py + 100); pw->node_ids[0] = pp;
        TW(ctl, pp);   /* gate straight down to the pulse source */
        Component *gp = add_comp(circuit, COMP_GROUND, x + 180, py + 240, 0);
        connect_terminals(circuit, pw, 1, gp, 0);

        Component *c2 = vcap(circuit, x + 340, py + 100, 100e-6);
        int c2t = TN(x + 340, py + 60), c2b = TN(x + 340, py + 140);
        TW(so, TN(x + 340, py + 20)); TW(TN(x + 340, py + 20), c2t);
        c2->node_ids[0] = c2t; c2->node_ids[1] = c2b;
        Component *g2 = add_comp(circuit, COMP_GROUND, x + 340, py + 200, 0);
        g2->node_ids[0] = TN(x + 340, py + 180); TW(c2b, TN(x + 340, py + 180));
        add_label(circuit, x + 420, py + 100, tag[k]);
    }
    return 16;
}

static int place_iv_miller(Circuit *circuit, float x, float y) {
    /* the same common-source stage twice; the second one has its C_gd made explicit */
    static const double cgd[2] = { 0.0, 10e-12 };
    static const char *tag[2] = {
        "no drain-gate capacitor: full gain",
        "10 pF drain to gate: slow"
    };
    for (int k = 0; k < 2; k++) {
        float py = y + k * 400;
        Component *vdd = dc_rail(circuit, x + 120, py - 160, 12.0); if (!vdd) return 0;
        int rail = TN(x + 120, py - 160);
        Component *vin = add_comp(circuit, COMP_AC_VOLTAGE, x, py + 60, 0);   // +(x,py+20) -(x,py+100)
        vin->props.ac_voltage.amplitude = 0.05; vin->props.ac_voltage.frequency = 1e6;
        Component *gi = add_comp(circuit, COMP_GROUND, x, py + 160, 0);
        connect_terminals(circuit, vin, 1, gi, 0);
        int sp = TN(x, py + 20); vin->node_ids[0] = sp;
        Component *rs = hres(circuit, x + 100, py + 20, 10e3);               /* the source impedance that Miller works against */
        int rsl = TN(x + 60, py + 20), rsr = TN(x + 140, py + 20);
        TW(sp, rsl); rs->node_ids[0] = rsl; rs->node_ids[1] = rsr;
        /* the signal has to be coupled in: without this the 10 k source drags the bias divider
           down to a tenth of a volt and the stage is simply off */
        Component *cc = hcap(circuit, x + 180, py + 20, 100e-9);             // (140,20)-(220,20)
        int ccl = TN(x + 140, py + 20), ccr = TN(x + 220, py + 20);
        TW(rsr, ccl); cc->node_ids[0] = ccl; cc->node_ids[1] = ccr;
        int gate = ccr;

        /* bias: 1M / 330k from the rail, so the gate sits at 3 V */
        Component *rb1 = vres(circuit, x + 220, py - 60, 1e6);
        int b1t = TN(x + 220, py - 100), b1b = TN(x + 220, py - 20);
        TW(rail, TN(x + 220, py - 160)); TW(TN(x + 220, py - 160), b1t); TW(b1b, gate);
        rb1->node_ids[0] = b1t; rb1->node_ids[1] = b1b;
        Component *rb2 = vres(circuit, x + 220, py + 100, 330e3);
        int b2t = TN(x + 220, py + 60), b2b = TN(x + 220, py + 140);
        TW(gate, b2t); rb2->node_ids[0] = b2t; rb2->node_ids[1] = b2b;
        Component *gb = add_comp(circuit, COMP_GROUND, x + 220, py + 200, 0);
        gb->node_ids[0] = TN(x + 220, py + 180); TW(b2b, TN(x + 220, py + 180));

        Component *m = add_comp(circuit, COMP_NMOS, x + 320, py + 20, 0);    // G(300,20) D(340,0) S(340,40)
        m->props.mosfet.vth = 1.5; m->props.mosfet.kp = 3.8e-3;
        m->props.mosfet.w = 1e-6; m->props.mosfet.l = 1e-6;   /* W/L = 1: the stamp multiplies kp by W/L, and
                                                                 the default 10 um device would be ten times
                                                                 this transconductance and sit in triode */
        m->props.mosfet.lambda = 0.02; m->props.mosfet.ideal = false;
        int mg = TN(x + 300, py + 20), md = TN(x + 340, py), ms = TN(x + 340, py + 40);
        int gtap = TN(x + 260, py + 20);          /* the C_gd tap, on the gate run */
        TW(gate, gtap); TW(gtap, mg);
        m->node_ids[0] = mg; m->node_ids[1] = md; m->node_ids[2] = ms;
        Component *gs = add_comp(circuit, COMP_GROUND, x + 340, py + 100, 0);
        gs->node_ids[0] = TN(x + 340, py + 80); TW(ms, TN(x + 340, py + 80));
        Component *rd = vres(circuit, x + 420, py - 80, 2200.0);
        int rdt = TN(x + 420, py - 120), rdb = TN(x + 420, py - 40);
        TW(TN(x + 220, py - 160), TN(x + 420, py - 160)); TW(TN(x + 420, py - 160), rdt);
        rd->node_ids[0] = rdt; rd->node_ids[1] = rdb;

        if (cgd[k] > 0) {
            // A short gate-drain link beside the load resistor.
            Component *cm = add_comp(circuit, COMP_CAPACITOR, x + 300, py - 80, 0);
            cm->props.capacitor.capacitance = cgd[k];
            int tap = create_node_at(circuit, cm, 1);
            TW(gtap, create_node_at(circuit, cm, 0));
            TW(tap, md);
        }
        wire_ortho(circuit, md, rdb);
        add_label(circuit, x + 480, py + 20, tag[k]);
    }
    return 22;
}

static int place_iv_switch_choice(Circuit *circuit, float x, float y) {
    /* the same 100 ohm load switched by a saturated BJT and by a MOSFET */
    Component *v1 = dc_rail(circuit, x, y, 12.0); if (!v1) return 0;
    int rail1 = TN(x, y);
    Component *rl1 = vres(circuit, x + 200, y + 80, 100.0);        // (200,40)-(200,120)
    rl1->props.resistor.power_rating = 5.0;
    int l1t = TN(x + 200, y + 40), l1b = TN(x + 200, y + 120);
    TW(rail1, TN(x + 200, y)); TW(TN(x + 200, y), l1t);
    rl1->node_ids[0] = l1t; rl1->node_ids[1] = l1b;
    Component *q = add_comp(circuit, COMP_NPN_BJT, x + 220, y + 200, 0);   // B(200,200) C(240,180) E(240,220)
    component_apply_part(q, "2N3904");
    int qb = TN(x + 200, y + 200), qc = TN(x + 240, y + 180), qe = TN(x + 240, y + 220);
    TW(l1b, TN(x + 200, y + 160)); TW(TN(x + 200, y + 160), TN(x + 240, y + 160)); TW(TN(x + 240, y + 160), qc);
    q->node_ids[0] = qb; q->node_ids[1] = qc; q->node_ids[2] = qe;
    Component *gq = add_comp(circuit, COMP_GROUND, x + 240, y + 280, 0);
    gq->node_ids[0] = TN(x + 240, y + 260); TW(qe, TN(x + 240, y + 260));
    Component *rb = hres(circuit, x + 100, y + 200, 470.0);        // (60,200)-(140,200)
    int rbl = TN(x + 60, y + 200), rbr = TN(x + 140, y + 200);
    TW(rbr, qb); rb->node_ids[0] = rbl; rb->node_ids[1] = rbr;
    Component *d1 = dc_rail(circuit, x - 100, y + 200, 5.0);
    TW(TN(x - 100, y + 200), rbl);

    /* the same job with a logic-level MOSFET */
    float mx = x + 700;
    Component *v2 = dc_rail(circuit, mx, y, 12.0);
    int rail2 = TN(mx, y);
    Component *rl2 = vres(circuit, mx + 200, y + 80, 100.0);
    rl2->props.resistor.power_rating = 5.0;
    int l2t = TN(mx + 200, y + 40), l2b = TN(mx + 200, y + 120);
    TW(rail2, TN(mx + 200, y)); TW(TN(mx + 200, y), l2t);
    rl2->node_ids[0] = l2t; rl2->node_ids[1] = l2b;
    Component *m = add_comp(circuit, COMP_NMOS, mx + 220, y + 200, 0);
    component_apply_part(m, "2N7000");
    int mg = TN(mx + 200, y + 200), md = TN(mx + 240, y + 180), ms = TN(mx + 240, y + 220);
    TW(l2b, TN(mx + 200, y + 160)); TW(TN(mx + 200, y + 160), TN(mx + 240, y + 160)); TW(TN(mx + 240, y + 160), md);
    m->node_ids[0] = mg; m->node_ids[1] = md; m->node_ids[2] = ms;
    Component *gm = add_comp(circuit, COMP_GROUND, mx + 240, y + 280, 0);
    gm->node_ids[0] = TN(mx + 240, y + 260); TW(ms, TN(mx + 240, y + 260));
    Component *rg = hres(circuit, mx + 100, y + 200, 470.0);
    int rgl = TN(mx + 60, y + 200), rgr = TN(mx + 140, y + 200);
    TW(rgr, mg); rg->node_ids[0] = rgl; rg->node_ids[1] = rgr;
    Component *d2 = dc_rail(circuit, mx - 100, y + 200, 5.0);
    TW(TN(mx - 100, y + 200), rgl);
    (void)d1; (void)d2;

    add_label(circuit, x + 320, y + 360, "2N3904: drops 0.16 V, 9 mA of base current");
    add_label(circuit, mx + 320, y + 180, "2N7000: drops 0.41 V, no gate current");
    return 20;
}

/* =====================================================================================
 * Battery monitoring and electronic load.
 *
 * These are the circuits of a senior-design Battery Monitoring Instrument: an electronic load
 * that pulls a set current out of a cell, a two-stage LiPo charger, a thermal cutout and a
 * capacitor standing in for the cell so the whole thing can be exercised in minutes instead of
 * hours. The values are the ones the project measured, and the notes say where the simulated
 * answer and the bench answer differ.
 * =================================================================================== */

static int place_bmi_eload_cc(Circuit *circuit, float x, float y) {
    /* The op-amp holds the sense resistor at the reference voltage, so the current is
       V_ref / R_sense and does not care what the cell's voltage is. */

    /* the cell under test - a 2S LiPo at 7.4 V */
    Component *cell = add_comp(circuit, COMP_DC_VOLTAGE, x + 400, y + 60, 0);  // +(400,20) -(400,100)
    if (!cell) return 0;
    cell->props.dc_voltage.voltage = 7.4;
    cell->props.dc_voltage.r_series = 0.05;      /* a real cell has some */
    cell->props.dc_voltage.ideal = false;
    Component *gcell = add_comp(circuit, COMP_GROUND, x + 400, y + 160, 0);
    gcell->node_ids[0] = TN(x + 400, y + 140);
    cell->node_ids[0] = TN(x + 400, y + 20); cell->node_ids[1] = TN(x + 400, y + 100);
    TW(cell->node_ids[1], gcell->node_ids[0]);

    /* the reference the current is set by */
    Component *vref = add_comp(circuit, COMP_DC_VOLTAGE, x, y + 60, 0);
    vref->props.dc_voltage.voltage = 3.2;
    Component *gref = add_comp(circuit, COMP_GROUND, x, y + 160, 0);
    gref->node_ids[0] = TN(x, y + 140);
    vref->node_ids[0] = TN(x, y + 20); vref->node_ids[1] = TN(x, y + 100);
    TW(vref->node_ids[1], gref->node_ids[0]);

    /* the op-amp: + on the reference, - on the sense resistor, out through 1k to the gate */
    Component *u1 = add_comp(circuit, COMP_OPAMP, x + 160, y + 60, 0);   // -(120,40) +(120,80) out(200,60)
    u1->props.opamp.ideal = true;
    u1->props.opamp.ideal = true; u1->props.opamp.gain = 1e5;
    int minus = TN(x + 120, y + 40), plus = TN(x + 120, y + 80), uout = TN(x + 200, y + 60);
    u1->node_ids[0] = minus; u1->node_ids[1] = plus; u1->node_ids[2] = uout;
    /* out to the side before dropping to the + input: straight down from the reference's own
       terminal would run the wire through the middle of the source symbol */
    TW(vref->node_ids[0], TN(x + 60, y + 20));
    TW(TN(x + 60, y + 20), TN(x + 60, y + 80));
    TW(TN(x + 60, y + 80), plus);

    /* gate resistor, and the pull-down that holds the gate off when the op-amp is not driving */
    Component *rg = hres(circuit, x + 260, y + 60, 1000.0);              // (220,60)-(300,60)
    int rgl = TN(x + 220, y + 60), rgr = TN(x + 300, y + 60);
    rg->node_ids[0] = rgl; rg->node_ids[1] = rgr;
    TW(uout, rgl);

    Component *rpd = vres(circuit, x + 300, y + 160, 100000.0);          // (300,120)-(300,200)
    int rpt = TN(x + 300, y + 120), rpb = TN(x + 300, y + 200);
    rpd->node_ids[0] = rpt; rpd->node_ids[1] = rpb;
    TW(rgr, rpt);
    Component *gpd = add_comp(circuit, COMP_GROUND, x + 300, y + 260, 0);
    gpd->node_ids[0] = TN(x + 300, y + 240);
    TW(rpb, gpd->node_ids[0]);

    /* the pass device: drain to the cell, source to the sense resistor */
    Component *m1 = add_comp(circuit, COMP_NMOS, x + 400, y + 260, 0);   // G(380,260) D(420,240) S(420,280)
    component_apply_part(m1, "IRF540N");     /* a real power N-channel, and the N counterpart of
                                                the IRF9540 the instrument used on its high side.
                                                Set by hand it is easy to write a device that
                                                reaches an amp on 30 mV of overdrive - a thousand
                                                times steeper than anything real, and steep enough
                                                that the solver cannot settle it once the loop is
                                                opened. The part preset is the honest answer. */
    m1->props.mosfet.cgso = m1->props.mosfet.cgdo = m1->props.mosfet.cgbo = 0.0;
    int mg = TN(x + 380, y + 260), md = TN(x + 420, y + 240), ms = TN(x + 420, y + 280);
    m1->node_ids[0] = mg; m1->node_ids[1] = md; m1->node_ids[2] = ms;
    /* down a column of its own. x + 300 is the pull-down's column, and a wire straight down it
       from the gate resistor passes through that resistor's body. */
    TW(rgr, TN(x + 340, y + 60));
    TW(TN(x + 340, y + 60), TN(x + 340, y + 260));
    TW(TN(x + 340, y + 260), mg);
    TW(cell->node_ids[0], TN(x + 420, y + 20));
    TW(TN(x + 420, y + 20), md);

    /* the sense resistor: 3.2 V across 3.2 ohm is 1 A */
    Component *rs = vres(circuit, x + 420, y + 360, 3.2);                // (420,320)-(420,400)
    rs->props.resistor.power_rating = 10.0;
    int rst = TN(x + 420, y + 320), rsb = TN(x + 420, y + 400);
    rs->node_ids[0] = rst; rs->node_ids[1] = rsb;
    TW(ms, rst);
    Component *grs = add_comp(circuit, COMP_GROUND, x + 420, y + 460, 0);
    grs->node_ids[0] = TN(x + 420, y + 440);
    TW(rsb, grs->node_ids[0]);

    /* the feedback that makes it constant: the sense voltage back to the inverting input */
    /* returns above everything. y + 20 is the cell's own top terminal row, and a return along it
       would lie on top of the cell's drain wire - collinear, touching, and with no junction to say
       whether they meet. */
    TW(rst, TN(x + 540, y + 320));
    TW(TN(x + 540, y + 320), TN(x + 540, y - 20));
    TW(TN(x + 540, y - 20), TN(x + 80, y - 20));
    TW(TN(x + 80, y - 20), TN(x + 80, y + 40));
    TW(TN(x + 80, y + 40), minus);

    add_label(circuit, x + 560, y + 300, "Rsense sets the current");
    return 14;
}

static int place_bmi_eload_cr(Circuit *circuit, float x, float y) {
    /* Constant resistance. Identical to the current sink except for where the reference comes
       from: a divider off the cell instead of a fixed source. I = k*V/R_sense, so V/I is
       R_sense/k whatever the cell does. No multiplier needed - that is the point of the mode. */
    Component *cell = add_comp(circuit, COMP_DC_VOLTAGE, x, y + 60, 0);   // +(0,20) -(0,100)
    if (!cell) return 0;
    cell->props.dc_voltage.voltage = 7.4;
    cell->props.dc_voltage.r_series = 0.05;
    cell->props.dc_voltage.ideal = false;
    cell->node_ids[0] = TN(x, y + 20); cell->node_ids[1] = TN(x, y + 100);
    Component *gcell = add_comp(circuit, COMP_GROUND, x, y + 160, 0);
    gcell->node_ids[0] = TN(x, y + 140);
    TW(cell->node_ids[1], gcell->node_ids[0]);

    /* the divider that makes the reference track: k = 10k / (90k + 10k) = 0.1 */
    Component *ra = vres(circuit, x + 120, y + 60, 90000.0);              // (120,20)-(120,100)
    int rat = TN(x + 120, y + 20), rab = TN(x + 120, y + 100);
    ra->node_ids[0] = rat; ra->node_ids[1] = rab;
    TW(cell->node_ids[0], rat);
    Component *rb = vres(circuit, x + 120, y + 180, 10000.0);             // (120,140)-(120,220)
    int rbt = TN(x + 120, y + 140), rbb = TN(x + 120, y + 220);
    rb->node_ids[0] = rbt; rb->node_ids[1] = rbb;
    TW(rab, rbt);
    Component *gdiv = add_comp(circuit, COMP_GROUND, x + 120, y + 280, 0);
    gdiv->node_ids[0] = TN(x + 120, y + 260);
    TW(rbb, gdiv->node_ids[0]);

    /* flipped: + on top, - on the bottom. The tap comes down from the divider and the sense
       returns from underneath, and with the pins this way round neither run crosses the other. */
    Component *u1 = add_comp(circuit, COMP_OPAMP_FLIPPED, x + 280, y + 140, 0); // +(240,120) -(240,160) out(320,140)
    u1->props.opamp.ideal = true; u1->props.opamp.gain = 1e5;
    int plus = TN(x + 240, y + 120), minus = TN(x + 240, y + 160), uout = TN(x + 320, y + 140);
    u1->node_ids[0] = plus; u1->node_ids[1] = minus; u1->node_ids[2] = uout;
    TW(rab, TN(x + 180, y + 100));
    TW(TN(x + 180, y + 100), TN(x + 180, y + 120));
    TW(TN(x + 180, y + 120), plus);

    Component *rg = hres(circuit, x + 380, y + 140, 1000.0);              // (340,140)-(420,140)
    int rgl = TN(x + 340, y + 140), rgr = TN(x + 420, y + 140);
    rg->node_ids[0] = rgl; rg->node_ids[1] = rgr;
    TW(uout, rgl);
    Component *rpd = vres(circuit, x + 420, y + 240, 100000.0);           // (420,200)-(420,280)
    int rpt = TN(x + 420, y + 200), rpb = TN(x + 420, y + 280);
    rpd->node_ids[0] = rpt; rpd->node_ids[1] = rpb;
    TW(rgr, rpt);
    Component *gpd = add_comp(circuit, COMP_GROUND, x + 420, y + 340, 0);
    gpd->node_ids[0] = TN(x + 420, y + 320);
    TW(rpb, gpd->node_ids[0]);

    Component *m1 = add_comp(circuit, COMP_NMOS, x + 520, y + 140, 0);    // G(500,140) D(540,120) S(540,160)
    component_apply_part(m1, "IRF540N");     /* a real power N-channel, and the N counterpart of
                                                the IRF9540 the instrument used on its high side */
    m1->props.mosfet.cgso = m1->props.mosfet.cgdo = m1->props.mosfet.cgbo = 0.0;
    int mg = TN(x + 500, y + 140), md = TN(x + 540, y + 120), ms = TN(x + 540, y + 160);
    m1->node_ids[0] = mg; m1->node_ids[1] = md; m1->node_ids[2] = ms;
    TW(rgr, mg);
    /* the drain back to the cell, over the top of everything */
    TW(md, TN(x + 540, y - 40));
    TW(TN(x + 540, y - 40), TN(x, y - 40));
    TW(TN(x, y - 40), cell->node_ids[0]);

    Component *rs = vres(circuit, x + 540, y + 240, 1.0);                 // (540,200)-(540,280)
    rs->props.resistor.power_rating = 10.0;
    int rst = TN(x + 540, y + 200), rsb = TN(x + 540, y + 280);
    rs->node_ids[0] = rst; rs->node_ids[1] = rsb;
    TW(ms, rst);
    Component *grs = add_comp(circuit, COMP_GROUND, x + 540, y + 340, 0);
    grs->node_ids[0] = TN(x + 540, y + 320);
    TW(rsb, grs->node_ids[0]);

    /* the sense voltage back to the inverting input, round the bottom - the top is taken by the
       drain's run back to the cell, and a return over it would cross it */
    TW(rst, TN(x + 620, y + 200));
    TW(TN(x + 620, y + 200), TN(x + 620, y + 400));
    TW(TN(x + 620, y + 400), TN(x + 200, y + 400));
    TW(TN(x + 200, y + 400), TN(x + 200, y + 160));
    TW(TN(x + 200, y + 160), minus);

    return 16;
}

static int place_bmi_eload_cv(Circuit *circuit, float x, float y) {
    /* Constant voltage. The load holds its own terminal at a setpoint and takes whatever that
       needs. The inputs go the other way round from the current sink: terminal on +, setpoint
       on -, because a terminal that is too HIGH needs MORE current to bring it down. */
    Component *cell = add_comp(circuit, COMP_DC_VOLTAGE, x + 400, y + 60, 0);  // +(400,20) -(400,100)
    if (!cell) return 0;
    cell->props.dc_voltage.voltage = 7.4;
    cell->props.dc_voltage.ideal = true;    /* the source impedance is R_src, drawn, not hidden */
    cell->node_ids[0] = TN(x + 400, y + 20); cell->node_ids[1] = TN(x + 400, y + 100);
    Component *gcell = add_comp(circuit, COMP_GROUND, x + 400, y + 160, 0);
    gcell->node_ids[0] = TN(x + 400, y + 140);
    TW(cell->node_ids[1], gcell->node_ids[0]);

    Component *vset = add_comp(circuit, COMP_DC_VOLTAGE, x, y + 60, 0);
    vset->props.dc_voltage.voltage = 3.0;
    vset->node_ids[0] = TN(x, y + 20); vset->node_ids[1] = TN(x, y + 100);
    Component *gset = add_comp(circuit, COMP_GROUND, x, y + 160, 0);
    gset->node_ids[0] = TN(x, y + 140);
    TW(vset->node_ids[1], gset->node_ids[0]);

    /* flipped op-amp: + on top, - on the bottom, so the feedback comes down from above into +
       and the setpoint arrives from the left into - without the two runs crossing */
    Component *u1 = add_comp(circuit, COMP_OPAMP_FLIPPED, x + 160, y + 60, 0); // +(120,40) -(120,80) out(200,60)
    u1->props.opamp.ideal = true; u1->props.opamp.gain = 1e5;
    int plus = TN(x + 120, y + 40), minus = TN(x + 120, y + 80), uout = TN(x + 200, y + 60);
    u1->node_ids[0] = plus; u1->node_ids[1] = minus; u1->node_ids[2] = uout;
    TW(vset->node_ids[0], TN(x + 60, y + 20));
    TW(TN(x + 60, y + 20), TN(x + 60, y + 80));
    TW(TN(x + 60, y + 80), minus);

    Component *rg = hres(circuit, x + 260, y + 60, 1000.0);               // (220,60)-(300,60)
    int rgl = TN(x + 220, y + 60), rgr = TN(x + 300, y + 60);
    rg->node_ids[0] = rgl; rg->node_ids[1] = rgr;
    TW(uout, rgl);
    Component *rpd = vres(circuit, x + 300, y + 160, 100000.0);           // (300,120)-(300,200)
    int rpt = TN(x + 300, y + 120), rpb = TN(x + 300, y + 200);
    rpd->node_ids[0] = rpt; rpd->node_ids[1] = rpb;
    TW(rgr, rpt);
    Component *gpd = add_comp(circuit, COMP_GROUND, x + 300, y + 260, 0);
    gpd->node_ids[0] = TN(x + 300, y + 240);
    TW(rpb, gpd->node_ids[0]);

    Component *m1 = add_comp(circuit, COMP_NMOS, x + 400, y + 260, 0);    // G(380,260) D(420,240) S(420,280)
    component_apply_part(m1, "IRF540N");     /* a real power N-channel, and the N counterpart of
                                                the IRF9540 the instrument used on its high side */
    m1->props.mosfet.cgso = m1->props.mosfet.cgdo = m1->props.mosfet.cgbo = 0.0;
    int mg = TN(x + 380, y + 260), md = TN(x + 420, y + 240), ms = TN(x + 420, y + 280);
    m1->node_ids[0] = mg; m1->node_ids[1] = md; m1->node_ids[2] = ms;
    TW(rgr, TN(x + 340, y + 60));
    TW(TN(x + 340, y + 60), TN(x + 340, y + 260));
    TW(TN(x + 340, y + 260), mg);

    /* the source impedance the load is working into, drawn rather than hidden in the cell */
    Component *rsrc = vres(circuit, x + 480, y + 120, 4.4);               // (480,80)-(480,160)
    rsrc->props.resistor.power_rating = 10.0;
    int rsrct = TN(x + 480, y + 80), rsrcb = TN(x + 480, y + 160);
    rsrc->node_ids[0] = rsrct; rsrc->node_ids[1] = rsrcb;
    TW(cell->node_ids[0], TN(x + 480, y + 20));
    TW(TN(x + 480, y + 20), rsrct);
    TW(rsrcb, TN(x + 480, y + 240));
    TW(TN(x + 480, y + 240), md);

    Component *rs = vres(circuit, x + 420, y + 360, 0.1);                 // (420,320)-(420,400)
    rs->props.resistor.power_rating = 10.0;
    int rst = TN(x + 420, y + 320), rsb = TN(x + 420, y + 400);
    rs->node_ids[0] = rst; rs->node_ids[1] = rsb;
    TW(ms, rst);
    Component *grs = add_comp(circuit, COMP_GROUND, x + 420, y + 460, 0);
    grs->node_ids[0] = TN(x + 420, y + 440);
    TW(rsb, grs->node_ids[0]);

    /* the terminal itself back to the non-inverting input */
    TW(rsrcb, TN(x + 560, y + 160));
    TW(TN(x + 560, y + 160), TN(x + 560, y - 20));
    TW(TN(x + 560, y - 20), TN(x + 80, y - 20));
    TW(TN(x + 80, y - 20), TN(x + 80, y + 40));
    TW(TN(x + 80, y + 40), plus);

    return 15;
}

static int place_bmi_thermal_cutout(Circuit *circuit, float x, float y) {
    /* The one protection a battery instrument cannot do without. An NTC falls as it warms, so
       the divider midpoint falls, and a comparator against a fixed reference gives the edge a
       microcontroller stops the charge on. */
    Component *vcc = dc_rail(circuit, x, y, 6.0);   if (!vcc) return 0;   // +(x,y)
    int rail = TN(x, y);

    Component *r4 = vres(circuit, x + 160, y + 80, 10000.0);              // (160,40)-(160,120)
    int r4t = TN(x + 160, y + 40), r4b = TN(x + 160, y + 120);
    r4->node_ids[0] = r4t; r4->node_ids[1] = r4b;
    TW(rail, TN(x + 160, y));
    TW(TN(x + 160, y), r4t);

    /* rotated upright: a thermistor's own terminals are left and right */
    Component *ntc = add_comp(circuit, COMP_THERMISTOR, x + 160, y + 220, 90);  // (160,180)-(160,260)
    ntc->props.thermistor.r_25 = 10000.0;
    ntc->props.thermistor.beta = 3950.0;
    ntc->props.thermistor.type = 0;          /* NTC */
    int ntct = TN(x + 160, y + 180), ntcb = TN(x + 160, y + 260);
    ntc->node_ids[0] = ntct; ntc->node_ids[1] = ntcb;
    TW(r4b, ntct);
    Component *gntc = add_comp(circuit, COMP_GROUND, x + 160, y + 320, 0);
    gntc->node_ids[0] = TN(x + 160, y + 300);
    TW(ntcb, gntc->node_ids[0]);

    Component *u1 = add_comp(circuit, COMP_OPAMP, x + 400, y + 220, 0);   // -(360,200) +(360,240) out(440,220)
    u1->props.opamp.ideal = true; u1->props.opamp.gain = 1e5;
    u1->props.opamp.ideal = false;           /* the rails are the whole output here */
    int minus = TN(x + 360, y + 200), plus = TN(x + 360, y + 240), uout = TN(x + 440, y + 220);
    u1->node_ids[0] = minus; u1->node_ids[1] = plus; u1->node_ids[2] = uout;
    /* the midpoint round the bottom into +, so it does not cross the reference's run into - */
    TW(r4b, TN(x + 200, y + 120));
    TW(TN(x + 200, y + 120), TN(x + 200, y + 300));
    TW(TN(x + 200, y + 300), TN(x + 340, y + 300));
    TW(TN(x + 340, y + 300), TN(x + 340, y + 240));
    TW(TN(x + 340, y + 240), plus);

    Component *vref = add_comp(circuit, COMP_DC_VOLTAGE, x + 560, y + 220, 0); // +(560,180) -(560,260)
    vref->props.dc_voltage.voltage = 2.4;
    vref->node_ids[0] = TN(x + 560, y + 180); vref->node_ids[1] = TN(x + 560, y + 260);
    Component *gvr = add_comp(circuit, COMP_GROUND, x + 560, y + 320, 0);
    gvr->node_ids[0] = TN(x + 560, y + 300);
    TW(vref->node_ids[1], gvr->node_ids[0]);
    TW(vref->node_ids[0], TN(x + 560, y + 140));
    TW(TN(x + 560, y + 140), TN(x + 300, y + 140));
    TW(TN(x + 300, y + 140), TN(x + 300, y + 200));
    TW(TN(x + 300, y + 200), minus);

    Component *rout = vres(circuit, x + 480, y + 400, 10000.0);           // (480,360)-(480,440)
    int routt = TN(x + 480, y + 360), routb = TN(x + 480, y + 440);
    rout->node_ids[0] = routt; rout->node_ids[1] = routb;
    TW(uout, TN(x + 480, y + 220));
    TW(TN(x + 480, y + 220), routt);
    Component *grout = add_comp(circuit, COMP_GROUND, x + 480, y + 500, 0);
    grout->node_ids[0] = TN(x + 480, y + 480);
    TW(routb, grout->node_ids[0]);

    return 14;
}

static int place_bmi_supercap(Circuit *circuit, float x, float y) {
    /* A bench stand-in for a cell: charges and settles on the same curve, in a fraction of the
       time. The bleed resistor is what makes it settle below the supply, as a cell's own
       leakage does, and it is also the discharge path when the supply is taken away. */
    /* A plain DC rail would show nothing: the solver starts a capacitor at its operating point,
       so the cap would already be sitting at 4.167 V on the first frame. Stepping the supply
       0 -> 5 -> 0 at 0.2 Hz puts the charge AND the discharge on the screen, once every 5 s. */
    Component *vs = square_source(circuit, x, y - 20, 0.2);  if (!vs) return 0;   // +(x,y)
    int rail = TN(x, y);

    Component *rchg = hres(circuit, x + 160, y, 2.0);                     // (120,0)-(200,0)
    /* An empty cap is a short, so at the instant the supply steps this resistor has the whole
       5 V across it: 25/2 = 12.5 W, and a 10 W part was on fire for the first few milliseconds
       of every cycle. The inrush IS the circuit here - it is what charges the cap - so the part
       is rated for it rather than the steady state being pretended at. */
    rchg->props.resistor.power_rating = std_power_rating(5.0 * 5.0 / 2.0);
    int rcl = TN(x + 120, y), rcr = TN(x + 200, y);
    rchg->node_ids[0] = rcl; rchg->node_ids[1] = rcr;
    TW(rail, rcl);

    Component *cap = add_comp(circuit, COMP_CAPACITOR_ELEC, x + 300, y + 100, 90); // (300,60)-(300,140)
    cap->props.capacitor.capacitance = 0.1;      /* 0.1 F - a real supercapacitor */
    int capt = TN(x + 300, y + 60), capb = TN(x + 300, y + 140);
    cap->node_ids[0] = capt; cap->node_ids[1] = capb;
    TW(rcr, TN(x + 300, y));
    TW(TN(x + 300, y), capt);
    Component *gcap = add_comp(circuit, COMP_GROUND, x + 300, y + 200, 0);
    gcap->node_ids[0] = TN(x + 300, y + 180);
    TW(capb, gcap->node_ids[0]);

    Component *rload = vres(circuit, x + 440, y + 100, 10.0);             // (440,60)-(440,140)
    rload->props.resistor.power_rating = 10.0;
    int rlt = TN(x + 440, y + 60), rlb = TN(x + 440, y + 140);
    rload->node_ids[0] = rlt; rload->node_ids[1] = rlb;
    TW(TN(x + 300, y), TN(x + 440, y));
    TW(TN(x + 440, y), rlt);
    Component *grl = add_comp(circuit, COMP_GROUND, x + 440, y + 200, 0);
    grl->node_ids[0] = TN(x + 440, y + 180);
    TW(rlb, grl->node_ids[0]);

    add_label(circuit, x + 500, y + 60, "stands for leakage");
    return 11;
}

/* The pass device, the cell, the sense resistor and the current loop - shared by the constant
   current stage and by the handover, which is that circuit with a second loop bolted on. The
   gate is left on a node of its own at (x+460, y+100) so the caller can join to it. */
static Component *bmi_cc_core(Circuit *circuit, float x, float y, int *gate_join, int *cell_pos,
                              int *cell_neg) {
    Component *vcc = dc_rail(circuit, x, y, 15.0);  if (!vcc) return NULL;   // +(x,y)
    int rail = TN(x, y);

    /* rotated 180 so the source sits at the TOP, where a high-side P-channel belongs. The gate
       comes out on the right; a rotation cannot mirror, and this is the closest to convention. */
    Component *m1 = add_comp(circuit, COMP_PMOS, x + 400, y + 100, 180);  // S(380,80) D(380,120) G(420,100)
    component_apply_part(m1, "IRF9540N");    /* the part the instrument actually used */
    m1->props.mosfet.cgso = m1->props.mosfet.cgdo = m1->props.mosfet.cgbo = 0.0;
    /* gate charge off: the displacement current through C_gs and C_gd is not reported as a
       terminal current, so it makes the gate net fail a KCL audit by a current the audit cannot
       see. Nothing here is switching - this is a linear regulator with a battery for a load. */
    int mg = TN(x + 420, y + 100), md = TN(x + 380, y + 120), ms = TN(x + 380, y + 80);
    m1->node_ids[0] = mg; m1->node_ids[1] = md; m1->node_ids[2] = ms;
    TW(rail, TN(x + 380, y));
    TW(TN(x + 380, y), ms);

    Component *bat = add_comp(circuit, COMP_BATTERY, x + 380, y + 260, 0);  // +(380,220) -(380,300)
    bat->props.battery.nominal_voltage = 3.9;
    bat->props.battery.ideal = true;         /* a fixed cell, not a discharge model, so the
                                                current is exactly what the loop asks for */
    int bp = TN(x + 380, y + 220), bn = TN(x + 380, y + 300);
    bat->node_ids[0] = bp; bat->node_ids[1] = bn;
    TW(md, bp);

    Component *rs = vres(circuit, x + 380, y + 380, 4.5);                 // (380,340)-(380,420)
    rs->props.resistor.power_rating = 10.0;
    int rst = TN(x + 380, y + 340), rsb = TN(x + 380, y + 420);
    rs->node_ids[0] = rst; rs->node_ids[1] = rsb;
    TW(bn, rst);
    Component *grs = add_comp(circuit, COMP_GROUND, x + 380, y + 480, 0);
    grs->node_ids[0] = TN(x + 380, y + 460);
    TW(rsb, grs->node_ids[0]);

    /* sense on +, reference on - : the opposite of the e-load, because a P-channel passes MORE
       current as its gate goes DOWN, so the loop needs the other sign to stay negative */
    Component *u1 = add_comp(circuit, COMP_OPAMP, x + 620, y + 400, 0);   // -(580,380) +(580,420) out(660,400)
    u1->props.opamp.ideal = true; u1->props.opamp.gain = 1e5;
    int minus = TN(x + 580, y + 380), plus = TN(x + 580, y + 420), uout = TN(x + 660, y + 400);
    u1->node_ids[0] = minus; u1->node_ids[1] = plus; u1->node_ids[2] = uout;
    TW(rst, TN(x + 500, y + 340));
    TW(TN(x + 500, y + 340), TN(x + 500, y + 420));
    TW(TN(x + 500, y + 420), plus);

    Component *vref = add_comp(circuit, COMP_DC_VOLTAGE, x + 620, y + 180, 0); // +(620,140) -(620,220)
    vref->props.dc_voltage.voltage = 4.95;   /* 1.1 A x 4.5 ohm */
    vref->node_ids[0] = TN(x + 620, y + 140); vref->node_ids[1] = TN(x + 620, y + 220);
    Component *gvr = add_comp(circuit, COMP_GROUND, x + 620, y + 280, 0);
    gvr->node_ids[0] = TN(x + 620, y + 260);
    TW(vref->node_ids[1], gvr->node_ids[0]);
    TW(vref->node_ids[0], TN(x + 560, y + 140));
    TW(TN(x + 560, y + 140), TN(x + 560, y + 380));
    TW(TN(x + 560, y + 380), minus);

    /* out and over the top to the gate, stopping short at a junction the voltage loop can join */
    int join = TN(x + 460, y + 100);
    TW(uout, TN(x + 760, y + 400));
    TW(TN(x + 760, y + 400), TN(x + 760, y + 100));
    TW(TN(x + 760, y + 100), join);
    TW(join, mg);

    if (gate_join) *gate_join = join;
    if (cell_pos)  *cell_pos = bp;
    if (cell_neg)  *cell_neg = bn;
    return vcc;
}

static int place_bmi_charger_cc(Circuit *circuit, float x, float y) {
    if (!bmi_cc_core(circuit, x, y, NULL, NULL, NULL)) return 0;
    return 12;
}

static int place_bmi_charger_cv(Circuit *circuit, float x, float y) {
    /* Two LM317s in cascade. The first is a pre-regulator: it drops 15 V to about 8 V so the
       second one is not asked to hold 4.2 V across an 11 V drop on its own. */
    Component *vcc = dc_rail(circuit, x, y, 15.0);  if (!vcc) return 0;    // +(x,y)
    int rail = TN(x, y);
    int n100 = TN(x + 100, y);
    TW(rail, n100);

    Component *cin = vcap(circuit, x + 100, y + 80, 0.1e-6);              // (100,40)-(100,120)
    int cint = TN(x + 100, y + 40), cinb = TN(x + 100, y + 120);
    cin->node_ids[0] = cint; cin->node_ids[1] = cinb;
    TW(n100, cint);
    Component *gci = add_comp(circuit, COMP_GROUND, x + 100, y + 180, 0);
    gci->node_ids[0] = TN(x + 100, y + 160);
    TW(cinb, gci->node_ids[0]);

    Component *u1 = add_comp(circuit, COMP_LM317, x + 200, y, 0);         // IN(160,0) OUT(240,0) ADJ(200,30)
    int u1in = TN(x + 160, y), u1out = TN(x + 240, y), u1adj = TN(x + 200, y + 30);
    u1->node_ids[0] = u1in; u1->node_ids[1] = u1out; u1->node_ids[2] = u1adj;
    TW(n100, u1in);

    int n280 = TN(x + 280, y);
    TW(u1out, n280);
    Component *r1a = vres(circuit, x + 280, y + 60, 240.0);               // (280,20)-(280,100)
    int r1at = TN(x + 280, y + 20), r1ab = TN(x + 280, y + 100);
    r1a->node_ids[0] = r1at; r1a->node_ids[1] = r1ab;
    TW(n280, r1at);
    int adj1 = TN(x + 200, y + 100);
    TW(r1ab, adj1);
    TW(adj1, u1adj);
    Component *r2a = vres(circuit, x + 200, y + 180, 1300.0);             // (200,140)-(200,220)
    int r2at = TN(x + 200, y + 140), r2ab = TN(x + 200, y + 220);
    r2a->node_ids[0] = r2at; r2a->node_ids[1] = r2ab;
    TW(adj1, r2at);
    Component *gr2a = add_comp(circuit, COMP_GROUND, x + 200, y + 280, 0);
    gr2a->node_ids[0] = TN(x + 200, y + 260);
    TW(r2ab, gr2a->node_ids[0]);

    Component *u2 = add_comp(circuit, COMP_LM317, x + 480, y, 0);         // IN(440,0) OUT(520,0) ADJ(480,30)
    int u2in = TN(x + 440, y), u2out = TN(x + 520, y), u2adj = TN(x + 480, y + 30);
    u2->node_ids[0] = u2in; u2->node_ids[1] = u2out; u2->node_ids[2] = u2adj;
    TW(n280, u2in);

    int n560 = TN(x + 560, y);
    TW(u2out, n560);
    Component *r1b = vres(circuit, x + 560, y + 60, 240.0);               // (560,20)-(560,100)
    int r1bt = TN(x + 560, y + 20), r1bb = TN(x + 560, y + 100);
    r1b->node_ids[0] = r1bt; r1b->node_ids[1] = r1bb;
    TW(n560, r1bt);
    int adj2 = TN(x + 480, y + 100);
    TW(r1bb, adj2);
    TW(adj2, u2adj);
    /* 566 is the textbook value for 4.198 V and it arrives as 4.13. This LM317 model puts its
       0.1 ohm of output impedance OUTSIDE the divider, so the drop at 200 mA is not sensed and
       not corrected - 1.6 % of load regulation where a real part manages 0.1 %. 580 is what
       delivers 4.20 V AT THE LOAD, which is the number the cell cares about. */
    Component *r2b = vres(circuit, x + 480, y + 180, 580.0);              // (480,140)-(480,220)
    int r2bt = TN(x + 480, y + 140), r2bb = TN(x + 480, y + 220);
    r2b->node_ids[0] = r2bt; r2b->node_ids[1] = r2bb;
    TW(adj2, r2bt);
    Component *gr2b = add_comp(circuit, COMP_GROUND, x + 480, y + 280, 0);
    gr2b->node_ids[0] = TN(x + 480, y + 260);
    TW(r2bb, gr2b->node_ids[0]);

    int n640 = TN(x + 640, y);
    TW(n560, n640);
    Component *cout = vcap(circuit, x + 640, y + 80, 1.0e-6);             // (640,40)-(640,120)
    int coutt = TN(x + 640, y + 40), coutb = TN(x + 640, y + 120);
    cout->node_ids[0] = coutt; cout->node_ids[1] = coutb;
    TW(n640, coutt);
    Component *gco = add_comp(circuit, COMP_GROUND, x + 640, y + 180, 0);
    gco->node_ids[0] = TN(x + 640, y + 160);
    TW(coutb, gco->node_ids[0]);

    Component *rload = vres(circuit, x + 760, y + 80, 21.0);              // (760,40)-(760,120)
    rload->props.resistor.power_rating = 5.0;
    int rlt = TN(x + 760, y + 40), rlb = TN(x + 760, y + 120);
    rload->node_ids[0] = rlt; rload->node_ids[1] = rlb;
    TW(n640, TN(x + 760, y));
    TW(TN(x + 760, y), rlt);
    Component *grl = add_comp(circuit, COMP_GROUND, x + 760, y + 180, 0);
    grl->node_ids[0] = TN(x + 760, y + 160);
    TW(rlb, grl->node_ids[0]);

    return 20;
}

static int place_bmi_instrument(Circuit *circuit, float x, float y) {
    /* The battery instrument's decision path, transcribed from its schematic: the threshold
       divider, the two comparators that bracket the cell, the AND with the microcontroller's
       enable, and the pass device all of that exists to switch. The rails are drawn as plain
       sources rather than as their MC34063 buck converters - what those produce is 3.3 V and
       5 V, and the switching that produces it is a different lesson. */
    Component *v5 = dc_rail(circuit, x, y, 5.0);   if (!v5) return 0;    // +(x,y)
    int rail = TN(x, y);

    /* 6437 + 1420 + 10k across 5 V: 280 uA, so the taps land at 3.197 V and 2.800 V. Those two
       numbers are the whole specification of the cell chemistry's safe range. */
    Component *r10 = vres(circuit, x + 160, y + 60, 6437.0);             // (160,20)-(160,100)
    int r10t = TN(x + 160, y + 20), r10b = TN(x + 160, y + 100);
    r10->node_ids[0] = r10t; r10->node_ids[1] = r10b;
    TW(rail, TN(x + 160, y));
    TW(TN(x + 160, y), r10t);
    Component *r11 = vres(circuit, x + 160, y + 180, 1420.0);            // (160,140)-(160,220)
    int r11t = TN(x + 160, y + 140), r11b = TN(x + 160, y + 220);
    r11->node_ids[0] = r11t; r11->node_ids[1] = r11b;
    TW(r10b, r11t);
    Component *r12 = vres(circuit, x + 160, y + 300, 10000.0);           // (160,260)-(160,340)
    int r12t = TN(x + 160, y + 260), r12b = TN(x + 160, y + 340);
    r12->node_ids[0] = r12t; r12->node_ids[1] = r12b;
    TW(r11b, r12t);
    Component *gdiv = add_comp(circuit, COMP_GROUND, x + 160, y + 400, 0);
    gdiv->node_ids[0] = TN(x + 160, y + 380);
    TW(r12b, gdiv->node_ids[0]);

    /* the cell, and the sense line that every comparator watches */
    Component *bat = add_comp(circuit, COMP_BATTERY, x + 920, y + 120, 0);  // +(920,80) -(920,160)
    /* The comparators see the actual cell voltage. A full cell with a
       nominal 3 V rating can already be above the 3.20 V cutoff. */
    component_battery_set_open_circuit(bat, 3.0);
    bat->props.battery.ideal = true;
    int bp = TN(x + 920, y + 80), bn = TN(x + 920, y + 160);
    bat->node_ids[0] = bp; bat->node_ids[1] = bn;
    Component *gbat = add_comp(circuit, COMP_GROUND, x + 920, y + 220, 0);
    gbat->node_ids[0] = TN(x + 920, y + 200);
    TW(bn, gbat->node_ids[0]);
    /* The sense line runs above everything and drops to each comparator on its own column.
       One long vertical with the two inputs tapped off its middle looks the same and is not:
       a wire connects at its ends, so a node placed part way along it belongs to nothing, and
       --conn-test says so. Every tap here is the end of a segment. */
    TW(bp, TN(x + 920, y - 40));
    TW(TN(x + 920, y - 40), TN(x + 300, y - 40));
    TW(TN(x + 300, y - 40), TN(x - 60, y - 40));
    TW(TN(x + 300, y - 40), TN(x + 300, y + 100));
    TW(TN(x - 60, y - 40), TN(x - 60, y + 440));
    TW(TN(x - 60, y + 440), TN(x + 310, y + 440));
    TW(TN(x + 310, y + 440), TN(x + 310, y + 320));

    /* U7: is the cell BELOW the top of the window? + on the upper tap, - on the cell. */
    Component *u7 = add_comp(circuit, COMP_OPAMP, x + 380, y + 120, 0);  // -(340,100) +(340,140) out(420,120)
    u7->props.opamp.gain = 1e5;
    u7->props.opamp.vmax = 5.0; u7->props.opamp.vmin = 0.0;   /* the levels the gate expects */
    int u7m = TN(x + 340, y + 100), u7p = TN(x + 340, y + 140), u7o = TN(x + 420, y + 120);
    u7->node_ids[0] = u7m; u7->node_ids[1] = u7p; u7->node_ids[2] = u7o;
    TW(r11t, TN(x + 340, y + 140));
    TW(TN(x + 300, y + 100), u7m);

    /* U8: is it ABOVE the bottom? The inputs are the other way round, which is the whole
       difference between an over-voltage check and an under-voltage one. */
    Component *u8 = add_comp(circuit, COMP_OPAMP, x + 380, y + 300, 0);  // -(340,280) +(340,320) out(420,300)
    u8->props.opamp.gain = 1e5;
    u8->props.opamp.vmax = 5.0; u8->props.opamp.vmin = 0.0;
    int u8m = TN(x + 340, y + 280), u8p = TN(x + 340, y + 320), u8o = TN(x + 420, y + 300);
    u8->node_ids[0] = u8m; u8->node_ids[1] = u8p; u8->node_ids[2] = u8o;
    TW(r12t, TN(x + 260, y + 260));
    TW(TN(x + 260, y + 260), TN(x + 260, y + 280));
    TW(TN(x + 260, y + 280), u8m);
    TW(TN(x + 310, y + 320), u8p);

    Component *and1 = add_comp(circuit, COMP_AND_GATE, x + 560, y + 210, 0);  // A(520,190) B(520,230) OUT(600,210)
    int a1a = TN(x + 520, y + 190), a1b = TN(x + 520, y + 230), a1o = TN(x + 600, y + 210);
    and1->node_ids[0] = a1a; and1->node_ids[1] = a1b; and1->node_ids[2] = a1o;
    TW(u7o, TN(x + 480, y + 120));
    TW(TN(x + 480, y + 120), TN(x + 480, y + 190));
    TW(TN(x + 480, y + 190), a1a);
    TW(u8o, TN(x + 480, y + 300));
    TW(TN(x + 480, y + 300), TN(x + 480, y + 230));
    TW(TN(x + 480, y + 230), a1b);

    /* the microcontroller's enable. On the real sheet this is a pin on an ESP PICO W called
       Signal 1; here it is the 5 V it drives, because what the firmware decides is not a
       circuit question. Set it to 0 and the instrument refuses to conduct however good the
       cell is, which is the point of it being in series. */
    Component *ven = add_comp(circuit, COMP_DC_VOLTAGE, x + 560, y + 480, 0);
    ven->props.dc_voltage.voltage = 5.0;
    ven->node_ids[0] = TN(x + 560, y + 440); ven->node_ids[1] = TN(x + 560, y + 520);
    Component *gen = add_comp(circuit, COMP_GROUND, x + 560, y + 560, 0);
    gen->node_ids[0] = TN(x + 560, y + 540);
    TW(ven->node_ids[1], gen->node_ids[0]);

    Component *and2 = add_comp(circuit, COMP_AND_GATE, x + 720, y + 300, 0);  // A(680,280) B(680,320) OUT(760,300)
    int a2a = TN(x + 680, y + 280), a2b = TN(x + 680, y + 320), a2o = TN(x + 760, y + 300);
    and2->node_ids[0] = a2a; and2->node_ids[1] = a2b; and2->node_ids[2] = a2o;
    TW(a1o, TN(x + 650, y + 210));
    TW(TN(x + 650, y + 210), TN(x + 650, y + 280));
    TW(TN(x + 650, y + 280), a2a);
    TW(ven->node_ids[0], TN(x + 630, y + 440));
    TW(TN(x + 630, y + 440), TN(x + 630, y + 320));
    TW(TN(x + 630, y + 320), a2b);

    Component *q2 = add_comp(circuit, COMP_NMOS, x + 820, y + 300, 0);  // G(800,300) D(840,280) S(840,320)
    component_apply_part(q2, "IRLZ44N");
    q2->props.mosfet.cgso = q2->props.mosfet.cgdo = q2->props.mosfet.cgbo = 0.0;
    int qg = TN(x + 800, y + 300), qd = TN(x + 840, y + 280), qs = TN(x + 840, y + 320);
    q2->node_ids[0] = qg; q2->node_ids[1] = qd; q2->node_ids[2] = qs;
    TW(a2o, qg);
    TW(bp, TN(x + 840, y + 80));
    TW(TN(x + 840, y + 80), qd);

    Component *r19 = vres(circuit, x + 840, y + 400, 10.0);             // (840,360)-(840,440)
    r19->props.resistor.power_rating = 5.0;
    int r19t = TN(x + 840, y + 360), r19b = TN(x + 840, y + 440);
    r19->node_ids[0] = r19t; r19->node_ids[1] = r19b;
    TW(qs, r19t);
    Component *gr19 = add_comp(circuit, COMP_GROUND, x + 840, y + 500, 0);
    gr19->node_ids[0] = TN(x + 840, y + 480);
    TW(r19b, gr19->node_ids[0]);

    add_label(circuit, x + 100, y + 470, "upper limit 3.2 V");
    add_label(circuit, x + 100, y + 500, "lower limit 2.8 V");
    add_label(circuit, x + 870, y + 250, "cell, 3.0 V");
    return 18;
}

static int place_bmi_cc_output(Circuit *circuit, float x, float y) {
    /* Two regulators from the same family doing opposite jobs. The 7805 holds a voltage; the
       LM317 below it, with nothing between OUT and ADJ but a single resistor, holds a CURRENT.
       Both are the same trick - the part drives its output until the reference voltage appears
       across whatever is in the feedback path - and which one you get depends only on where
       that path goes. */
    Component *vss = dc_rail(circuit, x, y, 15.0);  if (!vss) return 0;   // +(x,y)
    int rail = TN(x, y);

    /* Through the LM317's tap on the way, not past it. Two wires from the rail along the same
       row - one to x+60 and one to x+100 - share the stretch between them, which is a wire
       lying on a wire and reads as one line with no way to tell where anything joins. */
    int n60 = TN(x + 60, y), n100 = TN(x + 100, y);
    TW(rail, n60);
    TW(n60, n100);
    Component *c5 = vcap(circuit, x + 100, y + 80, 0.1e-6);              // (100,40)-(100,120)
    c5->node_ids[0] = TN(x + 100, y + 40); c5->node_ids[1] = TN(x + 100, y + 120);
    TW(n100, c5->node_ids[0]);
    Component *gc5 = add_comp(circuit, COMP_GROUND, x + 100, y + 180, 0);
    gc5->node_ids[0] = TN(x + 100, y + 160);
    TW(c5->node_ids[1], gc5->node_ids[0]);

    Component *u3 = add_comp(circuit, COMP_7805, x + 200, y, 0);          // IN(160,0) OUT(240,0) GND(200,30)
    int u3in = TN(x + 160, y), u3out = TN(x + 240, y), u3g = TN(x + 200, y + 30);
    u3->node_ids[0] = u3in; u3->node_ids[1] = u3out; u3->node_ids[2] = u3g;
    TW(n100, u3in);
    Component *gu3 = add_comp(circuit, COMP_GROUND, x + 200, y + 120, 0);
    gu3->node_ids[0] = TN(x + 200, y + 100);
    TW(u3g, gu3->node_ids[0]);

    int n300 = TN(x + 300, y);
    TW(u3out, n300);
    Component *c6 = vcap(circuit, x + 300, y + 80, 100e-9);              // (300,40)-(300,120)
    c6->node_ids[0] = TN(x + 300, y + 40); c6->node_ids[1] = TN(x + 300, y + 120);
    TW(n300, c6->node_ids[0]);
    Component *gc6 = add_comp(circuit, COMP_GROUND, x + 300, y + 180, 0);
    gc6->node_ids[0] = TN(x + 300, y + 160);
    TW(c6->node_ids[1], gc6->node_ids[0]);

    /* something for the 5 V rail to drive, so the node has a value rather than floating */
    Component *rvcc = vres(circuit, x + 400, y + 80, 1000.0);            // (400,40)-(400,120)
    rvcc->node_ids[0] = TN(x + 400, y + 40); rvcc->node_ids[1] = TN(x + 400, y + 120);
    TW(n300, TN(x + 400, y));
    TW(TN(x + 400, y), rvcc->node_ids[0]);
    Component *grv = add_comp(circuit, COMP_GROUND, x + 400, y + 180, 0);
    grv->node_ids[0] = TN(x + 400, y + 160);
    TW(rvcc->node_ids[1], grv->node_ids[0]);

    /* the current source. Down its own column from the rail, well clear of the 7805's parts. */
    Component *u4 = add_comp(circuit, COMP_LM317, x + 200, y + 300, 0);   // IN(160,300) OUT(240,300) ADJ(200,330)
    int u4in = TN(x + 160, y + 300), u4out = TN(x + 240, y + 300), u4adj = TN(x + 200, y + 330);
    u4->node_ids[0] = u4in; u4->node_ids[1] = u4out; u4->node_ids[2] = u4adj;
    TW(n60, TN(x + 60, y + 300));
    TW(TN(x + 60, y + 300), u4in);

    Component *r6 = hres(circuit, x + 320, y + 300, 2025.6);             // (280,300)-(360,300)
    int r6l = TN(x + 280, y + 300), r6r = TN(x + 360, y + 300);
    r6->node_ids[0] = r6l; r6->node_ids[1] = r6r;
    TW(u4out, r6l);

    /* ADJ to the far side of R6, and NOT to ground: that is the whole difference. The part now
       has 1.25 V to hold across R6 and no say in the voltage anywhere else. */
    TW(u4adj, TN(x + 200, y + 380));
    TW(TN(x + 200, y + 380), TN(x + 400, y + 380));
    TW(TN(x + 400, y + 380), TN(x + 400, y + 300));
    TW(TN(x + 400, y + 300), r6r);

    Component *rl = vres(circuit, x + 460, y + 380, 1000.0);             // (460,340)-(460,420)
    rl->props.resistor.power_rating = 1.0;
    int rlt = TN(x + 460, y + 340), rlb = TN(x + 460, y + 420);
    rl->node_ids[0] = rlt; rl->node_ids[1] = rlb;
    TW(TN(x + 400, y + 300), TN(x + 460, y + 300));
    TW(TN(x + 460, y + 300), rlt);
    Component *grl = add_comp(circuit, COMP_GROUND, x + 460, y + 480, 0);
    grl->node_ids[0] = TN(x + 460, y + 460);
    TW(rlb, grl->node_ids[0]);

    return 16;
}

static int place_bmi_ocp(Circuit *circuit, float x, float y) {
    /* Every protection circuit is these four things in a row: something that turns current into
       a voltage, something that decides the voltage is too big, something that acts, and a
       switch in the path. Here they are a 1 ohm shunt, a divider and a BC547's base-emitter
       drop, a relay coil, and a P-channel whose gate that relay shorts to its own source. */
    Component *vbms = dc_rail(circuit, x, y, 5.0);  if (!vbms) return 0;  // +(x,y)
    int rail = TN(x, y);
    int n280 = TN(x + 280, y), n480 = TN(x + 480, y), n560 = TN(x + 560, y);
    TW(rail, n280); TW(n280, n480); TW(n480, n560);

    /* the pass device, on unless something turns it off */
    Component *m1 = add_comp(circuit, COMP_PMOS, x + 300, y + 100, 180);  // S(280,80) D(280,120) G(320,100)
    component_apply_part(m1, "IRF9540N");
    m1->props.mosfet.cgso = m1->props.mosfet.cgdo = m1->props.mosfet.cgbo = 0.0;
    int mg = TN(x + 320, y + 100), md = TN(x + 280, y + 120), ms = TN(x + 280, y + 80);
    m1->node_ids[0] = mg; m1->node_ids[1] = md; m1->node_ids[2] = ms;
    TW(n280, ms);

    int gate = TN(x + 400, y + 100);
    TW(mg, gate);
    /* pulled down, so the default state is conducting: a protection that fails off protects
       nothing anyone will keep using */
    Component *rg = vres(circuit, x + 400, y + 180, 10000.0);             // (400,140)-(400,220)
    int rgt = TN(x + 400, y + 140), rgb = TN(x + 400, y + 220);
    rg->node_ids[0] = rgt; rg->node_ids[1] = rgb;
    TW(gate, rgt);
    Component *ggr = add_comp(circuit, COMP_GROUND, x + 400, y + 280, 0);
    ggr->node_ids[0] = TN(x + 400, y + 260);
    TW(rgb, ggr->node_ids[0]);

    Component *rl = vres(circuit, x + 280, y + 280, 10.0);                // (280,240)-(280,320)
    rl->props.resistor.power_rating = 10.0;
    int rlt = TN(x + 280, y + 240), rlb = TN(x + 280, y + 320);
    rl->node_ids[0] = rlt; rl->node_ids[1] = rlb;
    TW(md, rlt);

    Component *rs = vres(circuit, x + 280, y + 400, 1.0);                 // (280,360)-(280,440)
    rs->props.resistor.power_rating = 10.0;
    int rst = TN(x + 280, y + 360), rsb = TN(x + 280, y + 440);
    rs->node_ids[0] = rst; rs->node_ids[1] = rsb;
    TW(rlb, rst);
    Component *grs = add_comp(circuit, COMP_GROUND, x + 280, y + 500, 0);
    grs->node_ids[0] = TN(x + 280, y + 480);
    TW(rsb, grs->node_ids[0]);

    /* the threshold. The board puts a trimmer here; two resistors say the same thing with the
       ratio written down: 650/(350+650) = 0.65, so 0.65 V of base drive wants 1 V of shunt. */
    Component *ra = hres(circuit, x + 400, y + 360, 350.0);               // (360,360)-(440,360)
    int ral = TN(x + 360, y + 360), rar = TN(x + 440, y + 360);
    ra->node_ids[0] = ral; ra->node_ids[1] = rar;
    TW(rst, ral);
    Component *rb = vres(circuit, x + 440, y + 440, 650.0);               // (440,400)-(440,480)
    int rbt = TN(x + 440, y + 400), rbb = TN(x + 440, y + 480);
    rb->node_ids[0] = rbt; rb->node_ids[1] = rbb;
    TW(rar, rbt);
    Component *grb = add_comp(circuit, COMP_GROUND, x + 440, y + 540, 0);
    grb->node_ids[0] = TN(x + 440, y + 520);
    TW(rbb, grb->node_ids[0]);

    Component *q1 = add_comp(circuit, COMP_NPN_BJT, x + 660, y + 220, 0); // B(640,220) C(680,200) E(680,240)
    component_apply_part(q1, "BC547B");
    int qb = TN(x + 640, y + 220), qc = TN(x + 680, y + 200), qe = TN(x + 680, y + 240);
    q1->node_ids[0] = qb; q1->node_ids[1] = qc; q1->node_ids[2] = qe;
    TW(rar, TN(x + 640, y + 360));
    TW(TN(x + 640, y + 360), qb);
    Component *gqe = add_comp(circuit, COMP_GROUND, x + 680, y + 360, 0);
    gqe->node_ids[0] = TN(x + 680, y + 340);
    TW(qe, TN(x + 680, y + 340));

    /* Turned round so the contact faces the gate it has to short. The coil is wound for this
       rail: 100 ohm and a 30 mA pickup pulls in on 5 V, where the 200 ohm default would not. */
    Component *k1 = add_comp(circuit, COMP_RELAY, x + 520, y + 60, 180);  // C+(560,80) C-(560,40) NO(480,80) COM(480,40)
    k1->props.relay.r_coil = 100.0;
    k1->props.relay.i_pickup = 0.03;
    k1->props.relay.i_dropout = 0.008;
    int kcp = TN(x + 560, y + 80), kcm = TN(x + 560, y + 40);
    int kno = TN(x + 480, y + 80), kcom = TN(x + 480, y + 40);
    k1->node_ids[0] = kcp; k1->node_ids[1] = kcm; k1->node_ids[2] = kno; k1->node_ids[3] = kcom;
    TW(kcom, n480);
    TW(kno, TN(x + 400, y + 80));
    TW(TN(x + 400, y + 80), gate);
    TW(kcm, n560);
    TW(kcp, TN(x + 560, y + 140));
    TW(TN(x + 560, y + 140), TN(x + 600, y + 140));
    TW(TN(x + 600, y + 140), TN(x + 600, y + 200));
    TW(TN(x + 600, y + 200), qc);

    return 19;
}



/* One pack, its load and its return, in a column starting at (x, y). Returns the number of parts
   placed. The four columns of the arrangement template are this four times over, which is the
   point being made: the same cell, wired differently. */
static int place_batt_column(Circuit *circuit, float x, float y, const char *preset, double rload) {
    Component *b = add_comp(circuit, COMP_BATTERY, x, y + 60, 0);      /* +(x,y+20) -(x,y+100) */
    if (!b) return 0;
    component_apply_part(b, preset);
    b->node_ids[0] = TN(x, y + 20);
    b->node_ids[1] = TN(x, y + 100);

    Component *r = vres(circuit, x + 120, y + 80, rload);              /* (x+120,y+40)-(x+120,y+120) */
    /* A load bank, sized for the pack it is loading. See std_power_rating. */
    if (r && rload > 0) {
        double v = component_battery_open_circuit(b);
        r->props.resistor.power_rating = std_power_rating(v * v / rload);
    }
    TW(TN(x, y + 20), TN(x + 120, y + 20));
    TW(TN(x + 120, y + 20), TN(x + 120, y + 40));

    int bot = TN(x + 120, y + 200);
    TW(TN(x + 120, y + 120), bot);
    Component *g = add_comp(circuit, COMP_GROUND, x + 120, y + 220, 0);
    g->node_ids[0] = bot;

    TW(TN(x, y + 100), TN(x, y + 200));
    TW(TN(x, y + 200), bot);
    return 4;
}


/* One chemistry being charged: a rail held at the voltage that chemistry needs, a series
   resistor setting the current, and a half-charged pack at the bottom. */
static int place_batt_charge_column(Circuit *circuit, float x, float y,
                                    double v_charge, const char *preset, int chem,
                                    double r_series, const char *label) {
    Component *rail = dc_rail(circuit, x, y, v_charge);          /* +(x,y) -(x,y+80) gnd(x,y+120) */
    if (!rail) return 0;

    Component *r = vres(circuit, x + 140, y + 60, r_series);     /* (x+140,y+20)-(x+140,y+100) */
    (void)r;
    TW(TN(x, y), TN(x + 140, y));
    TW(TN(x + 140, y), TN(x + 140, y + 20));

    Component *b = add_comp(circuit, COMP_BATTERY, x + 140, y + 180, 0);  /* +(.,y+140) -(.,y+220) */
    component_apply_part(b, preset);
    b->props.battery.chemistry = chem;
    /* Half charged, so it is actually taking current: a full pack sits at the charge voltage and
       the whole circuit reads zero, which teaches nothing. */
    b->props.battery.initial_depth = 0.5;
    b->props.battery.charge_state = 0.5;
    b->props.battery.charge_coulombs = b->props.battery.capacity_mah * 3.6 * 0.5;
    b->props.battery.discharged = false;
    b->node_ids[0] = TN(x + 140, y + 140);
    b->node_ids[1] = TN(x + 140, y + 220);
    TW(TN(x + 140, y + 100), TN(x + 140, y + 140));

    /* The series resistor sets the charge current, so it takes the whole difference between the
       rail and the pack - which is what it has to be rated for. */
    if (r && r_series > 0) {
        double dv = v_charge - component_battery_open_circuit(b);
        r->props.resistor.power_rating = std_power_rating(dv * dv / r_series);
    }

    int bot = TN(x + 140, y + 280);
    TW(TN(x + 140, y + 220), bot);
    Component *g = add_comp(circuit, COMP_GROUND, x + 140, y + 300, 0);
    g->node_ids[0] = bot;

    add_label(circuit, x - 10, y - 40, label);
    return 5;
}


/* One charging stage: a rail at this setpoint into a pack at this state of charge. */
static int place_batt_stage(Circuit *circuit, float x, float y, double v_rail,
                            const char *preset, double soc, double r_series, const char *label) {
    Component *rail = dc_rail(circuit, x, y, v_rail);
    if (!rail) return 0;
    Component *r = vres(circuit, x + 140, y + 60, r_series);
    (void)r;
    TW(TN(x, y), TN(x + 140, y));
    TW(TN(x + 140, y), TN(x + 140, y + 20));

    Component *b = add_comp(circuit, COMP_BATTERY, x + 140, y + 180, 0);
    component_apply_part(b, preset);
    b->props.battery.initial_depth = 1.0 - soc;
    b->props.battery.charge_state = soc;
    b->props.battery.charge_coulombs = b->props.battery.capacity_mah * 3.6 * soc;
    b->props.battery.discharged = false;
    b->node_ids[0] = TN(x + 140, y + 140);
    b->node_ids[1] = TN(x + 140, y + 220);
    TW(TN(x + 140, y + 100), TN(x + 140, y + 140));

    /* Same as the charging columns: the resistor carries the rail-to-pack difference, and in
       bulk - a flat pack under a 14.4 V rail - that is the largest it ever gets. */
    if (r && r_series > 0) {
        double dv = v_rail - component_battery_open_circuit(b);
        r->props.resistor.power_rating = std_power_rating(dv * dv / r_series);
    }

    int bot = TN(x + 140, y + 280);
    TW(TN(x + 140, y + 220), bot);
    Component *g = add_comp(circuit, COMP_GROUND, x + 140, y + 300, 0);
    g->node_ids[0] = bot;
    add_label(circuit, x - 10, y - 40, label);
    return 5;
}

static int place_batt_lead_stages(Circuit *circuit, float x, float y) {
    /* The three stages of a lead-acid charger, side by side, each with the pack where that stage
       finds it. A real charger is one rail that moves between these on current and voltage
       thresholds; what it DOES at each is what these show. */
    int n = 0;
    n += place_batt_stage(circuit, x,       y, 14.40, "SLA 12V 7Ah", 0.20, 1.0,
                          "BULK: flat pack");
    n += place_batt_stage(circuit, x + 360, y, 14.40, "SLA 12V 7Ah", 0.90, 1.0,
                          "ABSORPTION: 14.4 V");
    n += place_batt_stage(circuit, x + 720, y, 13.50, "SLA 12V 7Ah", 1.00, 1.0,
                          "FLOAT: 13.5 V");
    return n;
}

/* A high-impedance measurement point keeps the probe clear of the amplifier
   and leaves the lesson's output unloaded. Terminal 2 is the positive output. */
static Component *vcvs_output_point(Circuit *circuit, Component *amp) {
    float x, y;
    component_get_terminal_pos(amp, 2, &x, &y);
    Component *point = add_comp(circuit, COMP_TEST_POINT, x + 100, y, 0);
    if (point) connect_terminals(circuit, amp, 2, point, 0);
    return point;
}

/* EE_Review module 18, lesson 07: "Strain Gauge Bridges".
 *
 * A Wheatstone bridge of 350 ohm gauges across 5 V, with one arm strained. The course states
 * the numbers this produces and holds them to its own solver on every commit, so the values
 * here are the document's and are not free to be tidied: R3 is 353.5 ohm because 5 milli-strain
 * on a gauge factor of 2 is +1 % of 350, and the whole point of the lesson is how small the
 * result is.
 *
 *   vminus = 5 * 350/700       = 2.5 V exactly, the reference half
 *   vplus  = 5 * 353.5/703.5   = 2.512438 V
 *   out    = 100 * (vplus - vminus) = 1.2438 V
 *
 * Twelve millivolts out of a five volt excitation, which is why the amplifier is not optional
 * and why the bridge is arranged so both halves drift together with temperature.
 */
static int place_ee_strain_bridge(Circuit *circuit, float x, float y) {
    int first = circuit->num_components;
    /* The two legs. Left is the strained one, right is the reference. */
    Component *r1 = vres(circuit, x - 120, y - 60, 350.0);      /* top left  */
    Component *r3 = vres(circuit, x - 120, y + 60, 353.5);      /* the active gauge */
    Component *r2 = vres(circuit, x + 120, y - 60, 350.0);      /* top right */
    Component *r4 = vres(circuit, x + 120, y + 60, 350.0);      /* bottom right */
    if (!r1 || !r2 || !r3 || !r4) return 0;

    int top   = TN(x, y - 160);
    int botm  = TN(x, y + 160);
    int vplus  = TN(x - 120, y);
    int vminus = TN(x + 120, y);

    /* left leg */
    TW(TN(x - 120, y - 100), TN(x - 120, y - 160));
    TW(TN(x - 120, y - 160), top);
    TW(TN(x - 120, y - 20), vplus);
    TW(vplus, TN(x - 120, y + 20));
    TW(TN(x - 120, y + 100), TN(x - 120, y + 160));
    TW(TN(x - 120, y + 160), botm);
    /* right leg */
    TW(TN(x + 120, y - 100), TN(x + 120, y - 160));
    TW(TN(x + 120, y - 160), top);
    TW(TN(x + 120, y - 20), vminus);
    TW(vminus, TN(x + 120, y + 20));
    TW(TN(x + 120, y + 100), TN(x + 120, y + 160));
    TW(TN(x + 120, y + 160), botm);

    // Excite the bridge down its centre, leaving both sense leads outside.
    Component *vex = add_comp(circuit, COMP_DC_VOLTAGE, x, y, 0);
    if (!vex) return 0;
    vex->props.dc_voltage.voltage = 5.0;
    TW(create_node_at(circuit, vex, 0), top);
    TW(create_node_at(circuit, vex, 1), botm);

    /* A ground's PIN is at (0,-20) from its origin, so a wire run to the origin passes straight
       through the pin and carries on 20 px past it: a false junction at the pin and a loose end
       beyond. The wire stops at the pin. */
    Component *gnd = add_comp(circuit, COMP_GROUND, x, y + 220, 0);
    if (gnd) { gnd->node_ids[0] = TN(x, y + 200); TW(botm, TN(x, y + 200)); }

    /* The instrumentation amplifier the lesson uses, as an ideal difference amplifier of gain
       100: control terminals sense vplus against vminus, output drives `out` against ground.
       Terminals are (-40,-20) +in, (-40,+20) -in, (+40,-20) +out, (+40,+20) -out. */
    Component *e = add_comp(circuit, COMP_VCVS, x + 400, y, 0);
    if (!e) return 0;
    e->props.controlled_source.gain = 100.0;
    Component *point = vcvs_output_point(circuit, e);
    if (!point) return 0;

    /* The sense pair leaves each mid-point sideways before turning, so neither runs back along
       the leg it came from - two wires on one line read as one wire and hide a connection. */
    TW(vplus, TN(x - 180, y));
    TW(TN(x - 180, y), TN(x - 180, y - 240));
    TW(TN(x - 180, y - 240), TN(x + 360, y - 240));
    TW(TN(x + 360, y - 240), create_node_at(circuit, e, 0));
    TW(vminus, TN(x + 180, y));
    TW(TN(x + 180, y), TN(x + 180, y + 240));
    TW(TN(x + 180, y + 240), TN(x + 360, y + 240));
    TW(TN(x + 360, y + 240), create_node_at(circuit, e, 1));

    /* The amplifier's own return, to its own ground symbol rather than a long diagonal back to
       the bridge's bottom rail. */
    Component *g2 = add_comp(circuit, COMP_GROUND, x + 440, y + 80, 0);
    if (g2) {
        int aret = TN(x + 440, y + 20);
        e->node_ids[3] = aret;
        g2->node_ids[0] = TN(x + 440, y + 60);
        TW(aret, TN(x + 440, y + 60));
    } else {
        e->node_ids[3] = botm;
    }

    /* Clear of every symbol and every wire: the geometry audit fails a template whose text sits
       on top of either, because a label over a part is a label about nothing. */
    add_label(circuit, x - 100, y - 200, "5 V excitation");
    add_label(circuit, x - 460, y + 220, "R3 353.5: strained");
    add_label(circuit, x + 300, y - 120, "x100");

    /* The three nodes the lesson's `watch` field names, named after the nodes rather than left
       as CH1..CH3 - the scope legend is what the reader matches against the lesson's text. */
    probe_named(circuit, r1, 1, "vplus");
    probe_named(circuit, r2, 1, "vminus");
    probe_named(circuit, point, 0, "out");
    return circuit->num_components - first;
}

/* EE_Review module 17 lesson 01: the R-2R ladder.
 *
 * Four bits driven as 1010 - b3 and b1 at 5 V, b2 and b0 at 0 - which is 10 of 16, so the output
 * is 3.125 V. The ladder is the point of the lesson rather than the output: every rung sees 20k
 * to its bit and 10k along the chain, so each node is the running half-sum of everything above
 * it, and the course tabulates all four. Those four values are what --ee-test holds.
 *
 * RTERM carries no current, because the buffer's input draws none - so `out` sits at V(n3) and
 * the termination resistor is there to define the impedance, not to divide anything. The buffer
 * is an ideal unity VCVS: the lesson's op-amp is a follower, and a follower with its loop closed
 * is a gain of one to within 1/A. */
/* Emitter follower (EE_Review m05l07), the lesson's table exactly.
 *
 * Verified against the bias equations before it was written down, not against this program's
 * own output. With the 2N3904 model's beta of 234.5 at 7 V and V_BE = 0.6906 V, the Thevenin bias
 * (11k, 6 V) gives Ib = 5.3094/(11k + 235.5*2.2k) = 10.04 uA, Ie = 2.363 mA, VE = 5.199 V, which
 * is what the solver returns. The gain then falls out of r_e: 687.5/(687.5+10.9) = 0.984 against
 * a measured 0.981, the difference being r_e moving across the cycle in a large signal run where
 * the small-signal figure holds it at the bias point.
 */
static int place_ee_emitter_follower(Circuit *circuit, float x, float y) {
    const float rail_y = y - 260;

    Component *vcc = dc_rail(circuit, x - 460, rail_y, 12.0);
    if (!vcc) return 0;
    TW(TN(x - 460, rail_y), TN(x - 120, rail_y));
    TW(TN(x - 120, rail_y), TN(x + 80, rail_y));   /* x+80, where the collector riser lands */

    /* the divider: 22k and 22k, so the base sits at half the rail before base current */
    Component *r1 = vres(circuit, x - 120, rail_y + 100, 22e3);
    Component *r2 = vres(circuit, x - 120, y + 60, 22e3);
    if (!r1 || !r2) return 0;
    int base = TN(x - 120, y - 40);
    r1->node_ids[0] = TN(x - 120, rail_y + 60); r1->node_ids[1] = TN(x - 120, rail_y + 140);
    r2->node_ids[0] = TN(x - 120, y + 20);      r2->node_ids[1] = TN(x - 120, y + 100);
    TW(TN(x - 120, rail_y + 60), TN(x - 120, rail_y));
    TW(TN(x - 120, rail_y + 140), base);
    TW(base, TN(x - 120, y + 20));

    Component *gdiv = add_comp(circuit, COMP_GROUND, x - 120, y + 120, 0);
    if (!gdiv) return 0;
    gdiv->node_ids[0] = TN(x - 120, y + 100);

    /* Q1, collector to the rail, emitter down through RE */
    Component *q = add_comp(circuit, COMP_NPN_BJT, x + 60, y - 40, 0);
    if (!q) return 0;
    component_apply_part(q, "2N3904");
    int qb = TN(x + 40, y - 40), qc = TN(x + 80, y - 60), qe = TN(x + 80, y - 20);
    q->node_ids[0] = qb; q->node_ids[1] = qc; q->node_ids[2] = qe;
    TW(base, qb);
    TW(qc, TN(x + 80, rail_y));

    Component *re = vres(circuit, x + 80, y + 60, 2.2e3);
    if (!re) return 0;
    re->node_ids[0] = TN(x + 80, y + 20); re->node_ids[1] = TN(x + 80, y + 100);
    TW(qe, TN(x + 80, y + 20));
    Component *gre = add_comp(circuit, COMP_GROUND, x + 80, y + 120, 0);
    if (!gre) return 0;
    gre->node_ids[0] = TN(x + 80, y + 100);

    /* the source, coupled in */
    Component *vin = add_comp(circuit, COMP_AC_VOLTAGE, x - 420, y - 40, 0);
    if (!vin) return 0;
    vin->props.ac_voltage.amplitude = 1.0;
    vin->props.ac_voltage.frequency = 1000.0;
    vin->props.ac_voltage.offset = 0.0;
    int inode = TN(x - 420, y - 80);
    vin->node_ids[0] = inode; vin->node_ids[1] = TN(x - 420, y);
    Component *gin = add_comp(circuit, COMP_GROUND, x - 420, y + 20, 0);
    if (!gin) return 0;
    gin->node_ids[0] = TN(x - 420, y);

    Component *cin = hcap(circuit, x - 280, y - 120, 10e-6);
    if (!cin) return 0;
    cin->node_ids[0] = TN(x - 320, y - 120); cin->node_ids[1] = TN(x - 240, y - 120);
    TW(inode, TN(x - 420, y - 120));
    TW(TN(x - 420, y - 120), TN(x - 320, y - 120));
    TW(TN(x - 240, y - 120), TN(x - 120, y - 120));
    TW(TN(x - 120, y - 120), base);

    /* and the load, coupled out */
    Component *cout = hcap(circuit, x + 240, y - 20, 10e-6);
    if (!cout) return 0;
    cout->node_ids[0] = TN(x + 200, y - 20); cout->node_ids[1] = TN(x + 280, y - 20);
    TW(qe, TN(x + 200, y - 20));
    int onode = TN(x + 360, y - 20);
    TW(TN(x + 280, y - 20), onode);

    Component *rl = vres(circuit, x + 360, y + 60, 1e3);
    if (!rl) return 0;
    rl->node_ids[0] = TN(x + 360, y + 20); rl->node_ids[1] = TN(x + 360, y + 100);
    TW(onode, TN(x + 360, y + 20));
    Component *grl = add_comp(circuit, COMP_GROUND, x + 360, y + 120, 0);
    if (!grl) return 0;
    grl->node_ids[0] = TN(x + 360, y + 100);


    probe_named(circuit, cin, 0, "in");
    probe_named(circuit, rl, 0, "out");
    /* The bias, which is the half that can be checked against closed form - in and out are AC
       and sit at 0 V DC, so an operating-point oracle has to read the base and the emitter. */
    probe_named(circuit, q, 0, "base");
    probe_named(circuit, q, 2, "emit");
    return 11;
}

/* Cascode current mirror (EE_Review m06l09), built from the lesson's own parts table.
 *
 * Every device is the course's: W/L = 90 (W 90 um over L 1 um), lambda 0.020, and NOT ideal -
 * `mos_dev` already clears that flag, which matters more here than anywhere else in the set,
 * because an ideal MOSFET has infinite output resistance and mirrors its reference exactly. The
 * whole lesson is the error that only exists when Id depends on Vds.
 *
 * Both halves are the same 200 uA reference into the same 20k load, so the only difference
 * between the numbers is the topology. Verified against closed form before it was written down:
 * the diode-connected reference solves to Vgs = 0.899224 V, and the mirror law
 * Iout/Iref = (1 + lambda*Vds,out)/(1 + lambda*Vds,ref) reproduces both errors from the node
 * voltages alone - +0.184 % on the left, -0.045 % on the right.
 */
static Component *cascode_fet(Circuit *circuit, float x, float y, bool gate_right) {
    Component *m = mos_facing(circuit, x, y, 0.7, 110e-6, gate_right);   /* clears `ideal` for us */
    if (m) {
        m->props.mosfet.w = 90e-6;
        m->props.mosfet.l = 1e-6;
        m->props.mosfet.lambda = 0.020;
    }
    return m;
}

static int place_ee_mos_cascode(Circuit *circuit, float x, float y) {
    const float rail_y = y - 300;

    /* 5 V across the top. One segment per junction: a node part-way along a longer wire is not
       connected to it, which is how four bit sources once came back floating. */
    Component *vdd = dc_rail(circuit, x - 700, rail_y, 5.0);
    if (!vdd) return 0;
    TW(TN(x - 700, rail_y), TN(x - 500, rail_y));
    TW(TN(x - 500, rail_y), TN(x - 220, rail_y));
    TW(TN(x - 220, rail_y), TN(x + 100, rail_y));
    TW(TN(x + 100, rail_y), TN(x + 280, rail_y));   /* the clamp's cathode lands here, and a */
    TW(TN(x + 280, rail_y), TN(x + 440, rail_y));   /* node part-way along a wire joins nothing */

    /* ---- the simple mirror ---- */
    Component *m1 = cascode_fet(circuit, x - 520, y, false);
    Component *m2 = cascode_fet(circuit, x - 280, y, false);
    if (!m1 || !m2) return 0;
    int g1 = TN(x - 540, y), d1 = TN(x - 500, y - 20), s1 = TN(x - 500, y + 20);
    int g2 = TN(x - 300, y), d2 = TN(x - 260, y - 20), s2 = TN(x - 260, y + 20);
    m1->node_ids[0] = g1; m1->node_ids[1] = d1; m1->node_ids[2] = s1;
    m2->node_ids[0] = g2; m2->node_ids[1] = d2; m2->node_ids[2] = s2;

    Component *i1 = add_comp(circuit, COMP_DC_CURRENT, x - 500, y - 160, 0);
    if (!i1) return 0;
    i1->props.dc_current.current = 200e-6;
    TW(TN(x - 500, rail_y), create_node_at(circuit, i1, 0));
    create_node_at(circuit, i1, 1);
    TW(TN(x - 500, y - 120), d1);

    /* diode connection, taken off ABOVE the device so no wire crosses its body */
    TW(TN(x - 500, y - 120), TN(x - 580, y - 120));
    TW(TN(x - 580, y - 120), TN(x - 580, y));
    TW(TN(x - 580, y), g1);
    /* and the shared gate, along a bus below both devices */
    TW(g1, TN(x - 540, y + 100));
    TW(TN(x - 540, y + 100), TN(x - 300, y + 100));
    TW(TN(x - 300, y + 100), g2);

    /* Grounds placed so the terminal LANDS on the source: the ground's own pin is at (0,-20),
       so a symbol at y+40 puts it exactly on a source at y+20. Assigning the node without that
       draws nothing, which is what --pin-test counts. */
    Component *gs1 = add_comp(circuit, COMP_GROUND, x - 500, y + 40, 0);
    Component *gs2 = add_comp(circuit, COMP_GROUND, x - 260, y + 40, 0);
    if (!gs1 || !gs2) return 0;
    gs1->node_ids[0] = s1;
    gs2->node_ids[0] = s2;

    Component *r1 = add_comp(circuit, COMP_RESISTOR, x - 220, y - 160, 90);
    if (!r1) return 0;
    r1->props.resistor.resistance = 20e3;
    r1->props.resistor.power_rating = 1.0;
    r1->node_ids[0] = TN(x - 220, y - 200); r1->node_ids[1] = TN(x - 220, y - 120);
    TW(TN(x - 220, y - 200), TN(x - 220, rail_y));
    TW(TN(x - 220, y - 120), TN(x - 220, y - 20));
    TW(TN(x - 220, y - 20), d2);

    /* ---- the cascode ---- */
    Component *m1c = cascode_fet(circuit, x + 80,  y, false);
    Component *m3c = cascode_fet(circuit, x + 80,  y - 140, false);
    Component *m2c = cascode_fet(circuit, x + 340, y, false);
    Component *m4c = cascode_fet(circuit, x + 380, y - 140, true);    /* its gate faces the bias wire */
    if (!m1c || !m3c || !m2c || !m4c) return 0;
    int g1c = TN(x + 60,  y),       d1c = TN(x + 100, y - 20),   s1c = TN(x + 100, y + 20);
    int g3c = TN(x + 60,  y - 140), d3c = TN(x + 100, y - 160), s3c = TN(x + 100, y - 120);
    int g2c = TN(x + 320, y),       d2c = TN(x + 360, y - 20),   s2c = TN(x + 360, y + 20);
    int g4c = TN(x + 400, y - 140), d4c = TN(x + 360, y - 160), s4c = TN(x + 360, y - 120);
    m1c->node_ids[0] = g1c; m1c->node_ids[1] = d1c; m1c->node_ids[2] = s1c;
    m3c->node_ids[0] = g3c; m3c->node_ids[1] = d3c; m3c->node_ids[2] = s3c;
    m2c->node_ids[0] = g2c; m2c->node_ids[1] = d2c; m2c->node_ids[2] = s2c;
    m4c->node_ids[0] = g4c; m4c->node_ids[1] = d4c; m4c->node_ids[2] = s4c;

    TW(d1c, s3c);                                   /* the reference stack */
    TW(d2c, s4c);                                   /* and the output stack */

    Component *i2 = add_comp(circuit, COMP_DC_CURRENT, x + 100, y - 260, 0);
    if (!i2) return 0;
    i2->props.dc_current.current = 200e-6;
    i2->node_ids[0] = TN(x + 100, rail_y);
    i2->node_ids[1] = TN(x + 100, y - 220);
    TW(TN(x + 100, y - 220), d3c);

    /* M1C is the diode-connected one: its gate goes to its OWN drain, which is the stack node */
    TW(s3c, TN(x + 40, y - 120));
    TW(TN(x + 40, y - 120), TN(x + 40, y));
    TW(TN(x + 40, y), g1c);
    TW(g1c, TN(x + 60, y + 100));
    TW(TN(x + 60, y + 100), TN(x + 320, y + 100));
    TW(TN(x + 320, y + 100), g2c);

    Component *gs1c = add_comp(circuit, COMP_GROUND, x + 100, y + 40, 0);
    Component *gs2c = add_comp(circuit, COMP_GROUND, x + 360, y + 40, 0);
    if (!gs1c || !gs2c) return 0;
    gs1c->node_ids[0] = s1c;
    gs2c->node_ids[0] = s2c;

    Component *r2 = add_comp(circuit, COMP_RESISTOR, x + 440, y - 230, 90);
    if (!r2) return 0;
    r2->props.resistor.resistance = 20e3;
    r2->props.resistor.power_rating = 1.0;
    r2->node_ids[0] = TN(x + 440, y - 270); r2->node_ids[1] = TN(x + 440, y - 190);
    TW(TN(x + 440, y - 270), TN(x + 440, rail_y));
    TW(TN(x + 440, y - 190), TN(x + 360, y - 190));
    TW(TN(x + 360, y - 190), d4c);

    /* The cascode bias, out to both upper gates around the OUTSIDE of each stack rather than
       between the rows, where it would have to cross both stack wires. */
    Component *vb = add_comp(circuit, COMP_DC_VOLTAGE, x + 180, y + 240, 0);
    if (!vb) return 0;
    vb->props.dc_voltage.voltage = 1.80;
    vb->node_ids[0] = TN(x + 180, y + 200);
    vb->node_ids[1] = TN(x + 180, y + 280);
    Component *gvb = add_comp(circuit, COMP_GROUND, x + 180, y + 300, 0);
    if (!gvb) return 0;
    gvb->node_ids[0] = TN(x + 180, y + 280);

    TW(TN(x + 180, y + 200), TN(x + 180, y + 160));
    TW(TN(x + 180, y + 160), TN(x + 20, y + 160));
    TW(TN(x + 20, y + 160), TN(x + 20, y - 140));
    TW(TN(x + 20, y - 140), g3c);
    TW(TN(x + 180, y + 160), TN(x + 400, y + 160));
    TW(TN(x + 400, y + 160), g4c);

    /* The one part not in the lesson's table, and it is inert at the lesson's values.
     *
     * The cascode conducts only while Vb is high enough to hold M3C on - and 1.80 V is close to
     * the minimum that does, since M3C needs about 0.901 V of Vgs above an n1 that already sits
     * at 0.899. Turn Vb down and the stack switches off, and an IDEAL current source then has
     * nowhere to put 200 uA: not a wrong answer, no answer at all, which is what --knob-test
     * found the moment it halved the bias.
     *
     * A real reference cannot drive its node above the supply it is built from. This says so.
     * Reverse-biased by 3.9 V at the operating point, so it carries leakage and nothing else -
     * the four probed voltages are unchanged to every digit the oracle holds - and it only
     * conducts in the case that otherwise has no solution. A shunt resistance cannot do this
     * job: large enough to leave the mirror alone is large enough to reach 200 kV when the
     * stack opens, and small enough to clamp is large enough to steal the reference. */
    Component *dclamp = add_comp(circuit, COMP_DIODE, x + 240, y - 220, 0);
    if (!dclamp) return 0;
    dclamp->node_ids[0] = TN(x + 200, y - 220);          /* anode on nref2 */
    dclamp->node_ids[1] = TN(x + 280, y - 220);          /* cathode on the rail */
    TW(TN(x + 100, y - 220), TN(x + 200, y - 220));
    TW(TN(x + 280, y - 220), TN(x + 280, rail_y));

    /* Short, and starting left of R2: at about 11 px a character the first version of this
       label was 470 px wide and ran straight across the load resistor. */
    add_label(circuit, x - 640, y - 380, "simple mirror: 200.4 uA");
    add_label(circuit, x + 20,  y - 380, "cascode: 199.9 uA");
    add_label(circuit, x + 180, y + 340, "Vb 1.80 V");

    probe_named(circuit, m2,  1, "nout1");
    probe_named(circuit, m1,  1, "nref1");
    probe_named(circuit, m4c, 1, "nout2");
    probe_named(circuit, m1c, 1, "n1");
    return 18;
}

/* Thermocouple and the cold junction (EE_Review m18l06).
 *
 * Two identical chains, one above the other. Both carry the same Seebeck EMF, because both
 * junctions are at the same 300 C with terminals at the same 25 C - what differs is only
 * whether anything tells the amplifier how cold its own terminals are.
 *
 * Seebeck is the course's linear 40 uV/degC rather than a Type K polynomial. That is a real
 * simplification and the note on the sheet says so: a Type K table gives 12.209 mV at 300 C
 * where 40 uV/degC gives 12.000. The lesson is the missing 25 C, not the fourth digit.
 *
 * The RTD half of m18l06 is deliberately not here. CIRCUIT_IV_KELVIN already forces 1 A
 * through a 10 mohm shunt with 50 mohm of lead each side and reads it 2-wire and 4-wire, which
 * is the same lesson with a different sensor on the end of it.
 */
static int place_ee_tc_cjc(Circuit *circuit, float x, float y) {
    const double seebeck = 40e-6;          /* V per degree C, the course's linear figure */
    const double t_hot = 300.0, t_cold = 25.0;
    const double v_tc = seebeck * (t_hot - t_cold);        /* 11.00 mV: a DIFFERENCE */
    const double v_cj = seebeck * t_cold;                  /*  1.00 mV: what it is blind to */

    int first = circuit->num_components;
    Component *point[2];
    for (int leg = 0; leg < 2; leg++) {
        const float ly = y + (leg == 0 ? -200.0f : 200.0f);
        const float rail = ly - 220.0f;

        /* The junction itself. Its low side is the instrument's ground. */
        /* Rotation 0, NOT 90. A DC source is already vertical - its terminals are (0,-40) and
           (0,+40) - and rotation 90 maps (dx,dy) to (-dy,dx), which lays it on its side and puts
           the terminals at (+-40,0). Builders elsewhere pass 90 here and then wire the vertical
           positions anyway, which is part of what --pin-test's 68 is counting. */
        Component *tc = add_comp(circuit, COMP_DC_VOLTAGE, x - 340, ly, 0);
        if (!tc) return 0;
        tc->props.dc_voltage.voltage = v_tc;
        tc->node_ids[0] = TN(x - 340, ly - 40);
        tc->node_ids[1] = TN(x - 340, ly + 40);

        Component *g0 = add_comp(circuit, COMP_GROUND, x - 340, ly + 120, 0);
        if (!g0) return 0;
        g0->node_ids[0] = TN(x - 340, ly + 100);
        TW(TN(x - 340, ly + 40), TN(x - 340, ly + 100));

        /* The compensation, in series above it: 40 uV/degC times the terminals' own 25 C. */
        int top = TN(x - 340, ly - 40);
        if (leg == 1) {
            Component *cj = add_comp(circuit, COMP_DC_VOLTAGE, x - 340, ly - 120, 0);
            if (!cj) return 0;
            cj->props.dc_voltage.voltage = v_cj;
            cj->node_ids[0] = TN(x - 340, ly - 160);
            cj->node_ids[1] = TN(x - 340, ly - 80);
            TW(TN(x - 340, ly - 40), TN(x - 340, ly - 80));
            top = TN(x - 340, ly - 160);
        }

        /* Up and over to the amplifier rather than straight across the sources. */
        TW(top, TN(x - 340, rail));
        TW(TN(x - 340, rail), TN(x + 160, rail));
        TW(TN(x + 160, rail), TN(x + 160, ly - 20));

        /* Gain of 100, as an ideal difference amplifier: 12 mV in, 1.2 V out, 4 mV per degree. */
        Component *e = add_comp(circuit, COMP_VCVS, x + 200, ly, 0);
        if (!e) return 0;
        e->props.controlled_source.gain = 100.0;
        e->node_ids[0] = TN(x + 160, ly - 20);
        e->node_ids[1] = TN(x + 160, ly + 20);
        e->node_ids[3] = TN(x + 240, ly + 20);

        Component *gi = add_comp(circuit, COMP_GROUND, x + 100, ly + 120, 0);
        if (!gi) return 0;
        gi->node_ids[0] = TN(x + 100, ly + 100);
        TW(TN(x + 160, ly + 20), TN(x + 100, ly + 20));
        TW(TN(x + 100, ly + 20), TN(x + 100, ly + 100));

        Component *go = add_comp(circuit, COMP_GROUND, x + 340, ly + 120, 0);
        if (!go) return 0;
        go->node_ids[0] = TN(x + 340, ly + 100);
        TW(TN(x + 240, ly + 20), TN(x + 340, ly + 20));
        TW(TN(x + 340, ly + 20), TN(x + 340, ly + 100));

        point[leg] = vcvs_output_point(circuit, e);
        if (!point[leg]) return 0;
    }

    add_label(circuit, x - 460, y - 460, "without correction: 275 C");
    add_label(circuit, x - 460, y - 60,  "with correction: 300 C");
    add_label(circuit, x + 300, y - 300, "x100");
    add_label(circuit, x + 300, y + 100, "x100");

    /* Both outputs, named as the note names them. The whole lesson is the gap between the two
       numbers, so a sheet showing only the compensated one would be telling half of it. */
    probe_named(circuit, point[0], 0, "raw");
    probe_named(circuit, point[1], 0, "comp");
    return circuit->num_components - first;
}

static int place_ee_dac_r2r(Circuit *circuit, float x, float y) {
    int first = circuit->num_components;
    /* The chain: n0 .. n3 left to right along one rail, 10k between neighbours. */
    Component *ra = hres(circuit, x - 160, y, 10e3);
    Component *rb = hres(circuit, x,       y, 10e3);
    Component *rc = hres(circuit, x + 160, y, 10e3);
    Component *rt = hres(circuit, x + 320, y, 10e3);      /* RTERM */
    if (!ra || !rb || !rc || !rt) return 0;

    TW(TN(x - 240, y), TN(x - 200, y));  TW(TN(x - 120, y), TN(x - 80, y));
    TW(TN(x - 80, y), TN(x - 40, y));  TW(TN(x + 40, y), TN(x + 80, y));
    TW(TN(x + 80, y), TN(x + 120, y));  TW(TN(x + 200, y), TN(x + 240, y));
    TW(TN(x + 240, y), TN(x + 280, y));

    /* The 2R rungs, one per bit, hanging below their node. */
    Component *r0 = vres(circuit, x - 240, y + 100, 20e3);
    Component *r1 = vres(circuit, x - 80, y + 100, 20e3);
    Component *r2 = vres(circuit, x + 80, y + 100, 20e3);
    Component *r3 = vres(circuit, x + 240, y + 100, 20e3);
    if (!r0 || !r1 || !r2 || !r3) return 0;
    TW(TN(x - 240, y), TN(x - 240, y + 60));  TW(TN(x - 80, y), TN(x - 80, y + 60));
    TW(TN(x + 80, y), TN(x + 80, y + 60));  TW(TN(x + 240, y), TN(x + 240, y + 60));

    /* The terminating 2R at the bottom of the ladder, out to the left so it does not sit under
       a rung and get read as one. */
    Component *r0a = vres(circuit, x - 360, y + 100, 20e3);
    if (!r0a) return 0;
    TW(TN(x - 240, y), TN(x - 360, y));
    TW(TN(x - 360, y), TN(x - 360, y + 60));
    TW(TN(x - 360, y + 140), TN(x - 360, y + 300));
    TW(TN(x - 360, y + 300), TN(x - 240, y + 300));

    /* The four bit sources. 1010: b3 and b1 high. */
    static const double bit[4] = { 0.0, 5.0, 0.0, 5.0 };     /* b0, b1, b2, b3 */
    for (int i = 0; i < 4; i++) {
        float bx = x - 240 + 160.0f * i;
        /* Rotation 0: a DC source is already vertical, pins at (0,-40) and (0,+40). At 90 it
           lies down and its pins move to (-40,0) and (+40,0), leaving all eight wire ends below
           in open space beside the four symbols. */
        Component *v = add_comp(circuit, COMP_DC_VOLTAGE, bx, y + 220, 0);
        if (!v) return 0;
        v->props.dc_voltage.voltage = bit[i];
        v->node_ids[0] = TN(bx, y + 180);
        v->node_ids[1] = TN(bx, y + 260);
        TW(TN(bx, y + 140), TN(bx, y + 180));
        TW(TN(bx, y + 260), TN(bx, y + 300));
    }
    /* The return rail, drawn as one segment BETWEEN each junction rather than one long wire
       across all of them. A wire joins its two endpoints and nothing else, so a node that merely
       lies along a longer wire is not connected to it - the four bit sources came back floating
       in series and the ladder solved as a plain chain with equal steps. It looks identical on
       the canvas either way, which is what makes it worth a comment. */
    TW(TN(x - 240, y + 300), TN(x - 80, y + 300));
    TW(TN(x - 80, y + 300), TN(x,       y + 300));
    TW(TN(x,       y + 300), TN(x + 80, y + 300));
    TW(TN(x + 80, y + 300), TN(x + 240, y + 300));

    Component *gnd = add_comp(circuit, COMP_GROUND, x, y + 360, 0);
    /* to the ground's PIN, which is (0,-20) from its origin, and not to the origin: a wire run
       to the origin passes straight through the pin and hangs 20 px past it - a false junction
       at the pin and a loose end beyond. */
    if (gnd) { gnd->node_ids[0] = TN(x, y + 340); TW(TN(x, y + 300), TN(x, y + 340)); }

    /* The follower. Its + input is the ladder's output; the loop is closed by the unity gain
       itself, which is what makes 1/A the whole error. */
    Component *e = add_comp(circuit, COMP_VCVS, x + 440, y - 60, 0);
    if (!e) return 0;
    e->props.controlled_source.gain = 1.0;
    TW(TN(x + 360, y), TN(x + 360, y - 80));
    TW(TN(x + 360, y - 80), TN(x + 400, y - 80));
    e->node_ids[0] = TN(x + 400, y - 80);
    e->node_ids[1] = TN(x + 400, y - 40);
    e->node_ids[3] = TN(x + 480, y - 40);
    Component *point = vcvs_output_point(circuit, e);
    if (!point) return 0;

    Component *g2 = add_comp(circuit, COMP_GROUND, x + 440, y + 140, 0);
    if (g2) {
        g2->node_ids[0] = TN(x + 440, y + 120);      /* the PIN, 20 px above the origin */
        TW(TN(x + 400, y - 40), TN(x + 400, y + 80));
        TW(TN(x + 400, y + 80), TN(x + 440, y + 80));
        TW(TN(x + 480, y - 40), TN(x + 480, y + 80));
        TW(TN(x + 480, y + 80), TN(x + 440, y + 80));
        TW(TN(x + 440, y + 80), TN(x + 440, y + 120));
    }

    add_label(circuit, x - 360, y - 140, "code 1010 = 10 of 16");
    add_label(circuit, x - 360, y + 340, "b0=0  b1=5  b2=0  b3=5");
    add_label(circuit, x + 385, y - 130, "unity buffer");

    probe_named(circuit, r0, 0, "n0");
    probe_named(circuit, r1, 0, "n1");
    probe_named(circuit, r2, 0, "n2");
    probe_named(circuit, r3, 0, "n3");
    probe_named(circuit, point, 0, "vout");
    return circuit->num_components - first;
}

/* EE_Review module 17 lesson 16: DNL, INL and missing codes, on a resistor-string DAC.
 *
 * Four taps that should each be a quarter of 2.5 V, except R3 is 1.5k where the others are 1k.
 * That single wrong resistor is the whole lesson: the step from t1 to t2 becomes 1.33 LSB
 * instead of 1, and t2 lands 138.9 mV above where the code says it should. The three tap
 * voltages are the course's verified numbers and --ee-test holds them.
 *
 * Worth keeping straight when reading this: R3 being 1.5k is not a mistake to fix. */
static int place_ee_dac_string(Circuit *circuit, float x, float y) {
    int first = circuit->num_components;
    Component *r1 = vres(circuit, x, y - 180, 1000.0);
    Component *r2 = vres(circuit, x, y -  60, 1000.0);
    Component *r3 = vres(circuit, x, y +  60, 1500.0);    /* the wide one - the lesson */
    Component *r4 = vres(circuit, x, y + 180, 1000.0);
    if (!r1 || !r2 || !r3 || !r4) return 0;

    TW(TN(x, y - 140), TN(x, y - 100));      /* t3 */
    TW(TN(x, y -  20), TN(x, y +  20));      /* t2 */
    TW(TN(x, y + 100), TN(x, y + 140));      /* t1 */

    /* 2.5 V reference, out to the left so its return does not run back down the string. */
    /* Rotation 0: a DC source is already vertical, and at 90 its pins move to (-40,0)/(+40,0)
       while the two wires below still run to where a vertical source's pins would be. */
    Component *vref = add_comp(circuit, COMP_DC_VOLTAGE, x - 240, y - 180, 0);
    if (!vref) return 0;
    vref->props.dc_voltage.voltage = 2.5;
    vref->node_ids[0] = TN(x - 240, y - 220);
    vref->node_ids[1] = TN(x - 240, y - 140);
    TW(TN(x - 240, y - 220), TN(x, y - 220));
    TW(TN(x - 240, y - 140), TN(x - 240, y + 300));
    TW(TN(x - 240, y + 300), TN(x, y + 300));
    TW(TN(x, y + 220), TN(x, y + 300));

    Component *gnd = add_comp(circuit, COMP_GROUND, x, y + 360, 0);
    /* to the ground's PIN, which is (0,-20) from its origin, and not to the origin: a wire run
       to the origin passes straight through the pin and hangs 20 px past it - a false junction
       at the pin and a loose end beyond. */
    if (gnd) { gnd->node_ids[0] = TN(x, y + 340); TW(TN(x, y + 300), TN(x, y + 340)); }

    /* The buffer sits on t2, the tap the lesson measures the error at. */
    Component *e = add_comp(circuit, COMP_VCVS, x + 300, y, 0);
    if (!e) return 0;
    e->props.controlled_source.gain = 1.0;
    TW(TN(x, y - 20), TN(x + 260, y - 20));
    e->node_ids[0] = TN(x + 260, y - 20);
    e->node_ids[1] = TN(x + 260, y + 20);
    e->node_ids[3] = TN(x + 340, y + 20);
    Component *point = vcvs_output_point(circuit, e);
    if (!point) return 0;

    Component *g2 = add_comp(circuit, COMP_GROUND, x + 300, y + 220, 0);
    if (g2) {
        g2->node_ids[0] = TN(x + 300, y + 200);      /* the PIN, 20 px above the origin */
        TW(TN(x + 260, y + 20), TN(x + 260, y + 160));
        TW(TN(x + 260, y + 160), TN(x + 300, y + 160));
        TW(TN(x + 340, y + 20), TN(x + 340, y + 160));
        TW(TN(x + 340, y + 160), TN(x + 300, y + 160));
        TW(TN(x + 300, y + 160), TN(x + 300, y + 200));
    }

    add_label(circuit, x - 460, y - 280, "2.5 V reference");
    add_label(circuit, x - 460, y + 60,  "R3 1.5k, not 1k");
    add_label(circuit, x + 240, y - 140, "unity buffer");

    probe_named(circuit, r1, 1, "t3");
    probe_named(circuit, r2, 1, "t2");
    probe_named(circuit, r3, 1, "t1");
    probe_named(circuit, point, 0, "buf");
    return circuit->num_components - first;
}

static int place_batt_chemistries(Circuit *circuit, float x, float y) {
    /* Four chemistries at the same state of charge into the same load. The voltages differ, and
       so does what happens as they empty - which is the reason chemistry is a property and not a
       label. Step the Chemistry row on any of them and watch the terminal move. */
    int n = 0;
    n += place_batt_column(circuit, x,       y, "AA Alkaline", 10.0);
    add_label(circuit, x - 10, y - 30, "Alkaline 1.5 V");
    n += place_batt_column(circuit, x + 360, y, "AA NiMH", 10.0);
    add_label(circuit, x + 350, y - 30, "NiMH 1.2 V");
    n += place_batt_column(circuit, x + 720, y, "LiFePO4 1S", 10.0);
    add_label(circuit, x + 710, y - 30, "LiFePO4 3.2 V");
    n += place_batt_column(circuit, x + 1080, y, "18650", 10.0);
    add_label(circuit, x + 1070, y - 30, "Li-ion 3.7 V");
    return n;
}

static int place_batt_charging(Circuit *circuit, float x, float y) {
    /* Three chemistries, three charge voltages, one circuit each. What a charger has to DO
       differs less than what it has to do it TO: the topology is the same constant-voltage rail
       every time, and the number it is set to is the whole of the chemistry's requirement.
       Charge a LiFePO4 to 4.2 V a cell and it is damaged; charge a Li-ion to 3.65 and it is
       never full. */
    int n = 0;
    n += place_batt_charge_column(circuit, x, y, 4.20, "LiPo 1S", BATT_LIION, 4.7,
                                  "Li-ion: 4.20 V per cell");
    n += place_batt_charge_column(circuit, x + 360, y, 3.65, "LiFePO4 1S", BATT_LIFEPO4, 4.7,
                                  "LiFePO4: 3.65 V per cell");
    n += place_batt_charge_column(circuit, x + 720, y, 14.40, "SLA 12V 7Ah", BATT_LEAD_ACID, 4.7,
                                  "lead-acid: 2.40 V per cell");
    return n;
}

static int place_batt_packs(Circuit *circuit, float x, float y) {
    /* The same LiPo cell wired one, two, three and four deep. Series multiplies voltage and
       nothing else: every one of these is 2200 mAh, and the fourth is 14.8 V because four times
       3.7 is 14.8. It is the arithmetic on the label of every pack anybody has ever bought. */
    static const struct { const char *preset; const char *label; double r; } col[4] = {
        { "LiPo 1S",       "1S  3.7 V",  10.0 },
        { "LiPo 2S 7.4V",  "2S  7.4 V",  20.0 },
        { "LiPo 3S 11.1V", "3S 11.1 V",  30.0 },
        { "LiPo 4S 14.8V", "4S 14.8 V",  40.0 },
    };
    int n = 0;
    for (int i = 0; i < 4; i++) {
        float cx = x + i * 260.0f;
        n += place_batt_column(circuit, cx, y, col[i].preset, col[i].r);
        add_label(circuit, cx - 10, y - 30, col[i].label);
    }
    return n;
}

static int place_batt_crate(Circuit *circuit, float x, float y) {
    /* Two packs a catalogue would describe almost identically - 3S, 2200 mAh, 11.1 V - into the
       same load. Everything about them is the same except the C rating, and that is the number
       that decides whether the thing they are powering works. */
    int n = 0;
    n += place_batt_column(circuit, x, y, "LiPo 3S 11.1V", 0.3);
    add_label(circuit, x - 10, y - 30, "25C: 55 A");
    n += place_batt_column(circuit, x + 360, y, "LiPo 3S 100C", 0.3);
    add_label(circuit, x + 350, y - 30, "100C: 220 A");
    return n;
}

static int place_mcu_blink(Circuit *circuit, float x, float y) {
    /* The first sketch anybody writes, wired to something that shows it. The point of the
       template is not the LED - it is that the code is a part of the circuit: the block is
       solved with everything else, its pin has a real 25 ohm of output resistance, and the
       scope trace is the node, not an animation of what the code intended.

       The 5 ms delays give two cycles across the default 20 ms window. Only
       D13 and GND are wired. Keep the spare inputs available for editing. */
    Component *mcu = add_comp(circuit, COMP_MCU, x + 140, y + 180, 0);
    if (!mcu) return 0;
    snprintf(mcu->props.mcu.source, MCU_SRC_MAX,
             "void setup() {\n"
             "  pinMode(13, OUTPUT);\n"
             "}\n"
             "\n"
             "void loop() {\n"
             "  digitalWrite(13, HIGH);\n"
             "  delay(5);\n"
             "  digitalWrite(13, LOW);\n"
             "  delay(5);\n"
             "}\n");
    const ComponentTypeInfo *ci = component_get_info(COMP_MCU);
    for (int k = 0; k < MCU_PINS; k++)
        mcu->node_ids[k] = TN(mcu->x + ci->terminals[k].dx, mcu->y + ci->terminals[k].dy);

    /* D13 out through the series resistor and the LED to ground */
    int d13 = mcu->node_ids[11];
    Component *r1 = hres(circuit, x + 320, y + 220, 220.0);   /* (280,220)-(360,220) */
    TW(d13, TN(x + 280, y + 220));

    Component *led = add_comp(circuit, COMP_LED, x + 440, y + 220, 0);   /* A(400) K(480) */
    led->node_ids[0] = TN(x + 400, y + 220);
    led->node_ids[1] = TN(x + 480, y + 220);
    TW(TN(x + 360, y + 220), led->node_ids[0]);
    (void)r1;

    int kdown = TN(x + 480, y + 320);
    TW(led->node_ids[1], kdown);
    Component *g1 = add_comp(circuit, COMP_GROUND, x + 480, y + 340, 0);
    g1->node_ids[0] = kdown;

    /* the block's own ground pin - an output drives against it, so it has to be wired */
    Component *g2 = add_comp(circuit, COMP_GROUND, x + 140, y + 380, 0);
    g2->node_ids[0] = TN(x + 140, y + 360);
    TW(mcu->node_ids[MCU_GND_PIN], g2->node_ids[0]);

    return 6;
}

static int place_bmi_rail(Circuit *circuit, float x, float y) {
    /* The power stage is an ordinary buck - switch, catch diode, inductor, output capacitor.
       What makes it the instrument's rail is the loop around it: a comparator holding a divider
       at 1.25 V by opening and closing the switch. An MC34063 is that comparator, that
       reference and that switch in one package, and the duty cycle it runs at is a consequence
       rather than a setting. */
    Component *vin = dc_rail(circuit, x, y, 12.0);  if (!vin) return 0;    // +(x,y)
    int in = TN(x, y);

    Component *sw = add_comp(circuit, COMP_ANALOG_SWITCH, x + 160, y, 0);  // IN(120,0) OUT(200,0) CTL(160,20)
    sw->props.analog_switch.r_on = 0.2;
    sw->props.analog_switch.r_off = 1e6;
    sw->props.analog_switch.v_on = 2.5;
    sw->props.analog_switch.v_off = 1.0;    /* the hysteresis that sets the switching rate */
    int swi = TN(x + 120, y), swo = TN(x + 200, y), swc = TN(x + 160, y + 20);
    sw->node_ids[0] = swi; sw->node_ids[1] = swo; sw->node_ids[2] = swc;
    TW(in, swi);

    int node_sw = TN(x + 260, y);
    TW(swo, node_sw);

    /* the catch diode, cathode up: it takes the inductor current over when the switch opens */
    Component *d1 = add_comp(circuit, COMP_SCHOTTKY, x + 260, y + 80, 270); // K(260,40) A(260,120)
    int dk = TN(x + 260, y + 40), da = TN(x + 260, y + 120);
    d1->node_ids[0] = da; d1->node_ids[1] = dk;
    TW(node_sw, dk);
    Component *gd = add_comp(circuit, COMP_GROUND, x + 260, y + 180, 0);
    gd->node_ids[0] = TN(x + 260, y + 160);
    TW(da, gd->node_ids[0]);

    Component *l1 = hind(circuit, x + 360, y, 149e-6);                     // (320,0)-(400,0)
    int ll = TN(x + 320, y), lr = TN(x + 400, y);
    l1->node_ids[0] = ll; l1->node_ids[1] = lr;
    TW(node_sw, ll);

    int out = TN(x + 460, y);
    TW(lr, out);
    Component *co = vcap(circuit, x + 460, y + 80, 100e-6);                // (460,40)-(460,120)
    co->node_ids[0] = TN(x + 460, y + 40); co->node_ids[1] = TN(x + 460, y + 120);
    TW(out, co->node_ids[0]);
    Component *gco = add_comp(circuit, COMP_GROUND, x + 460, y + 180, 0);
    gco->node_ids[0] = TN(x + 460, y + 160);
    TW(co->node_ids[1], gco->node_ids[0]);

    Component *rl = vres(circuit, x + 560, y + 80, 33.0);                  // (560,40)-(560,120)
    rl->props.resistor.power_rating = 5.0;
    rl->node_ids[0] = TN(x + 560, y + 40); rl->node_ids[1] = TN(x + 560, y + 120);
    TW(out, TN(x + 560, y));
    TW(TN(x + 560, y), rl->node_ids[0]);
    Component *grl = add_comp(circuit, COMP_GROUND, x + 560, y + 180, 0);
    grl->node_ids[0] = TN(x + 560, y + 160);
    TW(rl->node_ids[1], grl->node_ids[0]);

    /* the divider that decides everything: 1.25 x (1 + 2025.6/1200) = 3.36 V */
    Component *r5 = vres(circuit, x + 660, y + 80, 2025.6);                // (660,40)-(660,120)
    int r5t = TN(x + 660, y + 40), r5b = TN(x + 660, y + 120);
    r5->node_ids[0] = r5t; r5->node_ids[1] = r5b;
    TW(TN(x + 560, y), TN(x + 660, y));
    TW(TN(x + 660, y), r5t);
    int fb = TN(x + 660, y + 150);
    Component *r4 = vres(circuit, x + 660, y + 220, 1200.0);               // (660,180)-(660,260)
    int r4t = TN(x + 660, y + 180), r4b = TN(x + 660, y + 260);
    r4->node_ids[0] = r4t; r4->node_ids[1] = r4b;
    TW(r5b, fb); TW(fb, r4t);
    Component *gr4 = add_comp(circuit, COMP_GROUND, x + 660, y + 320, 0);
    gr4->node_ids[0] = TN(x + 660, y + 300);
    TW(r4b, gr4->node_ids[0]);

    /* the comparator, and the 1.25 V it is comparing against */
    Component *u1 = add_comp(circuit, COMP_OPAMP_FLIPPED, x + 340, y + 420, 0);    // +(300,400) -(300,440) out(380,420)
    u1->props.opamp.gain = 1e5;
    u1->props.opamp.vmax = 5.0; u1->props.opamp.vmin = 0.0;
    int um = TN(x + 300, y + 440), up = TN(x + 300, y + 400), uo = TN(x + 380, y + 420);
    u1->node_ids[0] = up; u1->node_ids[1] = um; u1->node_ids[2] = uo;
    TW(fb, TN(x + 760, y + 150));
    TW(TN(x + 760, y + 150), TN(x + 760, y + 500));
    TW(TN(x + 760, y + 500), TN(x + 280, y + 500));
    TW(TN(x + 280, y + 500), TN(x + 280, y + 440));
    TW(TN(x + 280, y + 440), um);

    Component *vref = add_comp(circuit, COMP_DC_VOLTAGE, x + 180, y + 420, 0);
    vref->props.dc_voltage.voltage = 1.25;
    vref->node_ids[0] = TN(x + 180, y + 380); vref->node_ids[1] = TN(x + 180, y + 460);
    Component *gvr = add_comp(circuit, COMP_GROUND, x + 180, y + 520, 0);
    gvr->node_ids[0] = TN(x + 180, y + 500);
    TW(vref->node_ids[1], gvr->node_ids[0]);
    TW(vref->node_ids[0], TN(x + 240, y + 380));
    TW(TN(x + 240, y + 380), TN(x + 240, y + 400));
    TW(TN(x + 240, y + 400), up);

    /* and back up to the switch, over the comparator and under the power stage */
    TW(uo, TN(x + 420, y + 420));
    TW(TN(x + 420, y + 420), TN(x + 420, y + 280));
    TW(TN(x + 420, y + 280), TN(x + 160, y + 280));
    TW(TN(x + 160, y + 280), swc);

    return 20;
}

static int place_tline_real(Circuit *circuit, float x, float y) {
    /* One driver, one 5 ns cable, three ways of ending it - the same experiment as the
       Termination template, but with a line that actually delays rather than five L-C
       sections pretending to. The difference is visible: here the far end stays at zero
       for a full 5 ns and then steps, instead of ramping the moment the driver moves. */
    static const double rl[3] = { 50.0, 0.0, 1e6 };     /* matched, short, open */
    static const char *tag[3] = {
        "matched, 50 ohm: arrives once",
        "shorted: comes back inverted",
        "open: doubles"
    };
    for (int k = 0; k < 3; k++) {
        float py = y + k * 260;
        Component *drv = add_comp(circuit, COMP_PULSE_SOURCE, x, py + 60, 0);   // +(x,py+20) -(x,py+100)
        if (!drv) return 0;
        drv->props.pulse_source.v_low = 0; drv->props.pulse_source.v_high = 2.0;
        drv->props.pulse_source.pulse_width = 40e-9; drv->props.pulse_source.period = 80e-9;
        drv->props.pulse_source.rise_time = drv->props.pulse_source.fall_time = 250e-12;
        Component *gd = add_comp(circuit, COMP_GROUND, x, py + 160, 0);
        connect_terminals(circuit, drv, 1, gd, 0);
        int sp = TN(x, py + 20); drv->node_ids[0] = sp;

        Component *rs = hres(circuit, x + 100, py + 20, 50.0);      // (60,20)-(140,20)
        int sl = TN(x + 60, py + 20), sr = TN(x + 140, py + 20);
        TW(sp, sl); rs->node_ids[0] = sl; rs->node_ids[1] = sr;

        Component *ln = add_comp(circuit, COMP_DELAY_LINE, x + 280, py + 20, 0);   // (240,20)-(320,20)
        ln->props.delay_line.z0 = 50.0;
        ln->props.delay_line.delay = 5e-9;      /* about a metre of coax */
        ln->props.delay_line.ideal = true;
        int near = TN(x + 240, py + 20), far = TN(x + 320, py + 20);
        TW(sr, near);
        ln->node_ids[0] = near; ln->node_ids[1] = far;

        int rx = TN(x + 420, py + 20); TW(far, rx);
        Component *rt = vres(circuit, x + 420, py + 80, rl[k] > 0 ? rl[k] : 0.001);
        rt->props.resistor.power_rating = 5.0;
        int rtt = TN(x + 420, py + 40), rtb = TN(x + 420, py + 120);
        TW(rx, rtt); rt->node_ids[0] = rtt; rt->node_ids[1] = rtb;
        Component *gt = add_comp(circuit, COMP_GROUND, x + 420, py + 180, 0);
        gt->node_ids[0] = TN(x + 420, py + 160); TW(rtb, TN(x + 420, py + 160));
        add_label(circuit, x + 500, py + 60, tag[k]);
    }
    return 21;
}

static int place_iv_inrush(Circuit *circuit, float x, float y) {
    /* the same bulk capacitor hot-plugged onto the same supply, with and without a limiter */
    static const double rlim[2] = { 0.0, 4.7 };
    static const char *tag[2] = {
        "straight in: 200 A peak",
        "through 4.7 ohm: 2.5 A peak"
    };
    for (int k = 0; k < 2; k++) {
        float py = y + k * 300;
        Component *v = add_comp(circuit, COMP_DC_VOLTAGE, x, py + 60, 0);   // +(x,py+20) -(x,py+100)
        if (!v) return 0;
        v->props.dc_voltage.voltage = 12.0;
        v->props.dc_voltage.r_series = 0.01;      /* the supply's own output impedance */
        v->props.dc_voltage.ideal = false;
        Component *gv = add_comp(circuit, COMP_GROUND, x, py + 160, 0);
        connect_terminals(circuit, v, 1, gv, 0);
        int sp = TN(x, py + 20); v->node_ids[0] = sp;

        /* the connector itself. Closing it IS the hot plug, and its on-resistance is the only
           thing between 12 V and an empty capacitor. */
        Component *sw = add_comp(circuit, COMP_ANALOG_SWITCH, x + 160, py + 20, 0);  // IN(120,20) OUT(200,20) CTL(160,40)
        sw->props.analog_switch.r_on = (rlim[k] > 0) ? rlim[k] : 0.05;
        sw->props.analog_switch.r_off = 1e9; sw->props.analog_switch.v_on = 2.5;
        sw->props.analog_switch.ideal = false;
        int si = TN(x + 120, py + 20), so = TN(x + 200, py + 20), ctl = TN(x + 160, py + 40);
        TW(sp, si);
        sw->node_ids[0] = si; sw->node_ids[1] = so; sw->node_ids[2] = ctl;
        Component *pw = add_comp(circuit, COMP_PULSE_SOURCE, x + 160, py + 140, 0);  // +(160,100) -(160,180)
        pw->props.pulse_source.v_low = 0; pw->props.pulse_source.v_high = 5.0;
        /* 20 ms, not 2: close it well after the scope has started, the same reason the Two-Capacitor
           Problem uses. With the single-shot trigger armed, an edge at 2 ms happens before the scope
           is capturing, the trigger never fires, and because the switch closes once every 100 s it
           never fires again either - an armed scope showing WAIT over a blank screen for ever. */
        pw->props.pulse_source.delay = 20e-3;
        pw->props.pulse_source.rise_time = pw->props.pulse_source.fall_time = 1e-6;
        pw->props.pulse_source.pulse_width = 10.0; pw->props.pulse_source.period = 100.0;
        int pp = TN(x + 160, py + 100); pw->node_ids[0] = pp;
        TW(ctl, TN(x + 160, py + 80)); TW(TN(x + 160, py + 80), pp);
        Component *gpw = add_comp(circuit, COMP_GROUND, x + 160, py + 240, 0);
        connect_terminals(circuit, pw, 1, gpw, 0);
        int bulk = TN(x + 300, py + 20); TW(so, bulk);
        Component *cb = vcap(circuit, x + 300, py + 100, 1000e-6);
        int cbt = TN(x + 300, py + 60), cbb = TN(x + 300, py + 140);
        TW(bulk, cbt); cb->node_ids[0] = cbt; cb->node_ids[1] = cbb;
        Component *gc = add_comp(circuit, COMP_GROUND, x + 300, py + 200, 0);
        gc->node_ids[0] = TN(x + 300, py + 180); TW(cbb, TN(x + 300, py + 180));
        Component *rload = vres(circuit, x + 420, py + 100, 100.0);
        int rlt = TN(x + 420, py + 60), rlb = TN(x + 420, py + 140);
        TW(bulk, TN(x + 420, py + 20)); TW(TN(x + 420, py + 20), rlt);
        rload->props.resistor.power_rating = 5.0;
        rload->node_ids[0] = rlt; rload->node_ids[1] = rlb;
        Component *gl = add_comp(circuit, COMP_GROUND, x + 420, py + 200, 0);
        gl->node_ids[0] = TN(x + 420, py + 180); TW(rlb, TN(x + 420, py + 180));
        add_label(circuit, x + 520, py + 100, tag[k]);
    }
    return 15;
}

/* === 7-SEGMENT SEGMENT TEST ===
   One switch and one resistor per segment, so every one of the eight can be lit and blanked by
   hand. The display had no template at all before this, which is how it kept a renderer that
   was never handed the segment currents and therefore lit nothing, whatever it was driven with.
   a,b,c,d leave the package on the left and e,f,g,DP on the right, so each side fans out to its
   own column of drivers: the pin nearest the top turns first and travels furthest up, which is
   what keeps the eight feeds from crossing one another. */
static int place_sevenseg_test(Circuit *circuit, float x, float y) {
    Component *disp = add_comp(circuit, COMP_7SEG_DISPLAY, x, y, 0);
    if (!disp) return 0;
    disp->props.seven_seg.common_cathode = true;


    /* terminal index on the package, and which side of it that pin comes out on */
    static const struct { int term; int side; const char *name; } seg[8] = {
        { 0, -1, "a" }, { 1, -1, "b" }, { 2, -1, "c" }, { 3, -1, "d" },
        { 5, +1, "e" }, { 6, +1, "f" }, { 7, +1, "g" }, { 8, +1, "DP" },
    };

    Component *gnd = add_comp(circuit, COMP_GROUND, x - 40, y + 160, 0);
    int gnd_node = TN(x - 40, y + 140);
    gnd->node_ids[0] = gnd_node;

    /* COM straight down to ground - common cathode, so every segment returns through it */
    float com_x, com_y;
    component_get_terminal_pos(disp, 4, &com_x, &com_y);
    TW(TN(com_x, com_y), gnd_node);
    disp->node_ids[4] = gnd_node;

    for (int i = 0; i < 8; i++) {
        int s = seg[i].side;
        int k = i % 4;                              /* position within its side, top to bottom */
        float px, py;
        component_get_terminal_pos(disp, seg[i].term, &px, &py);
        float tx = x + s * (80.0f + 20.0f * k);     /* turn column: innermost pin turns first */
        float ry = y - 180.0f + 40.0f * k;          /* driver row: innermost pin goes highest */

        Component *r = add_comp(circuit, COMP_RESISTOR, x + s * 280.0f, ry, 0);
        r->props.resistor.resistance = 150.0;       /* (5 - 2.2) / 150 = 19 mA, a normal segment */
        Component *sw = add_comp(circuit, COMP_SPST_SWITCH, x + s * 420.0f, ry, 0);
        sw->props.switch_spst.closed = true;        /* all eight lit on load; open one to blank it */

        int pin = TN(px, py);
        disp->node_ids[seg[i].term] = pin;
        TW(pin, TN(tx, py));
        TW(TN(tx, py), TN(tx, ry));
        TW(TN(tx, ry), TN(x + s * 240.0f, ry));

        int r_in = (s < 0) ? 1 : 0;                 /* the resistor terminal facing the display */
        r->node_ids[r_in] = TN(x + s * 240.0f, ry);
        r->node_ids[1 - r_in] = TN(x + s * 320.0f, ry);
        TW(TN(x + s * 320.0f, ry), TN(x + s * 380.0f, ry));

        int sw_in = (s < 0) ? 1 : 0;
        sw->node_ids[sw_in] = TN(x + s * 380.0f, ry);
        sw->node_ids[1 - sw_in] = TN(x + s * 460.0f, ry);
        TW(TN(x + s * 460.0f, ry), TN(x + s * 540.0f, ry));

        add_label(circuit, tx - 12.0f, ry - 24.0f, seg[i].name);   /* top of this pin's turn column, above its driver row */

        /* Rail column, drawn as a chain between the rows that tap it. A node sitting on top of
           a wire is not a connection here - only wire ends and coincident nodes are - so the
           rail has to be built one segment at a time. */
        if (k > 0) TW(TN(x + s * 540.0f, ry - 40.0f), TN(x + s * 540.0f, ry));
    }

    /* The two rails join over the top of the display */
    TW(TN(x - 540, y - 180), TN(x - 540, y - 260));
    TW(TN(x - 540, y - 260), TN(x + 540, y - 260));
    TW(TN(x + 540, y - 260), TN(x + 540, y - 180));

    /* 5 V supply at the foot of the left rail */
    Component *v5 = add_comp(circuit, COMP_DC_VOLTAGE, x - 540, y + 20, 0);
    v5->props.dc_voltage.voltage = 5.0;
    int vpos = TN(x - 540, y - 20);
    v5->node_ids[0] = vpos;
    TW(vpos, TN(x - 540, y - 60));
    TW(TN(x - 540, y + 60), TN(x - 540, y + 140));
    TW(TN(x - 540, y + 140), gnd_node);
    v5->node_ids[1] = gnd_node;

    return 12;
}

// Match both ends of each bus by pin number. On the two hour digits the bit
// needed for the 24-hour reset takes the outer row, with a real junction.
static Component *digit_block(Circuit *circuit, Component *cnt, float pitch, int *reset_tap) {
    float x = cnt->x, y = cnt->y;
    Component *dec = add_comp(circuit, COMP_BCD_DECODER, x + pitch, y, 0);
    if (!dec) return NULL;
    dec->props.bcd_decoder.active_low = false;
    dec->props.bcd_decoder.top_bit = cnt->props.counter.top_bit;

    // Adding a component creates a node at every pin. Select the package
    // first so that the unused DIP pin locations never become junction dots.
    Component *disp = component_create(COMP_7SEG_DISPLAY, x + 2 * pitch, y);
    if (!disp) return NULL;
    disp->props.seven_seg.common_cathode = true;
    disp->props.seven_seg.inline_inputs = true;
    if (circuit_add_component(circuit, disp) < 0) {
        component_free(disp);
        return NULL;
    }

    for (int b = 0; b < 4; b++) {
        if (reset_tap && b == cnt->props.counter.top_bit) {
            *reset_tap = TN(x + pitch / 2, y - 60);
            TW(create_node_at(circuit, cnt, 2 + b), *reset_tap);
            TW(*reset_tap, create_node_at(circuit, dec, b));
        } else {
            connect_terminals(circuit, cnt, 2 + b, dec, b);
        }
    }
    static const int segment[7] = { 0, 1, 2, 3, 5, 6, 7 }; // skip COM
    for (int i = 0; i < 7; i++)
        connect_terminals(circuit, dec, 4 + i, disp, segment[i]);
    return disp;
}

/* === BCD COUNTER DRIVING A 7-SEGMENT DISPLAY === */
static int place_bcd_counter(Circuit *circuit, float x, float y) {
    Component *clk = add_comp(circuit, COMP_CLOCK, x - 180, y, 0);
    Component *cnt = add_comp(circuit, COMP_COUNTER, x, y, 0);
    Component *gnd = add_comp(circuit, COMP_GROUND, x - 180, y + 220, 0);
    if (!clk || !cnt || !gnd) return 0;
    clk->props.clock.frequency = 2.0;
    clk->props.clock.v_high = 5.0;
    cnt->props.counter.modulus = 10;
    connect_terminals(circuit, clk, 0, cnt, 0);
    connect_terminals(circuit, clk, 1, gnd, 0);
    int low = TN(x - 40, y + 200);
    TW(gnd->node_ids[0], low);
    TW(create_node_at(circuit, cnt, 1), low);

    Component *disp = digit_block(circuit, cnt, 160, NULL);
    if (!disp) return 0;
    int ret = TN(x + 460, y + 200);
    TW(low, ret);
    wire_ortho(circuit, create_node_at(circuit, disp, 4), ret);

    // Drive DP from carry for one count at each rollover.
    Component *rdp = hres(circuit, x + 180, y + 140, 150.0);
    connect_terminals(circuit, rdp, 0, cnt, 6);
    connect_terminals(circuit, rdp, 1, disp, 8);

    return 9;
}

/* === THE SAME COUNT ON THREE KINDS OF DIGIT === */
static int place_hex_counter(Circuit *circuit, float x, float y) {
    static const char *const after_nine[2] = { "A to F after 9", "dark after 9" };
    Component *clk = add_comp(circuit, COMP_CLOCK, x - 200, y, 0);          // +(-200,-40) -(-200,40)
    Component *gnd = add_comp(circuit, COMP_GROUND, x - 200, y + 80, 0);
    if (!clk || !gnd) return 0;
    clk->props.clock.frequency = 2.0;
    clk->props.clock.v_high = 5.0;
    connect_terminals(circuit, clk, 1, gnd, 0);
    int above = TN(x - 100, y - 40);
    TW(create_node_at(circuit, clk, 0), above);
    for (int k = 0; k < 3; k++) {
        float py = y + 200 * k;
        Component *cnt = add_comp(circuit, COMP_COUNTER, x, py, 0);
        Component *low = add_comp(circuit, COMP_GROUND, x - 60, py + 80, 0);
        if (!cnt || !low) return 0;
        cnt->props.counter.modulus = 16;
        int tap = TN(x - 100, py - 40), corner = TN(x - 60, py + 40);
        if (k) TW(above, tap);
        above = tap;
        TW(tap, create_node_at(circuit, cnt, 0));
        TW(create_node_at(circuit, cnt, 1), corner);
        TW(corner, create_node_at(circuit, low, 0));
        if (k == 2) {
            Component *disp = digit_block(circuit, cnt, 160, NULL), *com = add_comp(circuit, COMP_GROUND, x + 420, py + 20, 0);
            Component *limit = hres(circuit, x + 180, py + 100, 150.0);
            if (!disp || !com || !limit) return 0;
            connect_terminals(circuit, disp, 4, com, 0);
            connect_terminals(circuit, limit, 0, cnt, 6);
            int under = TN(x + 380, py + 100), beside = TN(x + 380, py + 20);
            TW(create_node_at(circuit, limit, 1), under);
            TW(under, beside);
            TW(beside, create_node_at(circuit, disp, 8));
            break;
        }
        Component *digit = add_comp(circuit, k ? COMP_BCD_DISPLAY : COMP_HEX_DISPLAY, x + 160, py, 0);
        if (!digit) return 0;
        for (int b = 0; b < 4; b++) connect_terminals(circuit, cnt, 2 + b, digit, b);
        /* The carry, which is high for one count when it starts over, lights the point */
        int out = TN(x, py + 90), under = TN(x + 220, py + 90), beside = TN(x + 220, py + 60);
        TW(create_node_at(circuit, cnt, 6), out);
        TW(out, under);
        TW(under, beside);
        TW(beside, create_node_at(circuit, digit, 4));
        add_label(circuit, x + 230, py, after_nine[k]);
    }
    return 13;
}

/* === DIGITAL CLOCK, HH:MM:SS ===
   Six digits, each one a counter, a decoder and a display. One second in, and each digit clocks
   the one to its left when it rolls over - which is all a digital clock is. The moduli do the
   work: 10 and 6 give 0-59 for seconds and minutes, and the hours would run 0-29 on 10 and 3, so
   an AND gate watching for 2 and 4 resets both hour digits at 24:00:00. That gate is the whole
   difference between a counter chain and a clock. */
static int place_digital_clock(Circuit *circuit, float x, float y) {
    static const int modulus[6] = { 3, 10, 6, 10, 6, 10 };
    static const char *const digit_name[6] = { "H10", "H1", "M10", "M1", "S10", "S1" };
    /* Hours, minutes and seconds each on a row of their own, as wide as the canvas is */
    static const float row[3] = { 0, 260, 500 };
    const float pitch = 460.0f, part = 120.0f;
    int start = circuit->num_components;
    Component *cnt[6];
    int tap[2];
    for (int i = 0; i < 6; i++) {
        float cx = x + pitch * (i % 2), cy = y + row[i / 2];
        cnt[i] = add_comp(circuit, COMP_COUNTER, cx, cy, 0);
        if (!cnt[i]) return 0;
        cnt[i]->props.counter.modulus = modulus[i];
        cnt[i]->props.counter.cascade_pins = true;
        cnt[i]->props.counter.top_bit = i < 2 ? i + 1 : 0;
        Component *disp = digit_block(circuit, cnt[i], part, i < 2 ? &tap[i] : NULL);
        if (!disp) return 0;

        // Ground COM and DP locally, leaving a clear path below for carry.
        float tx = cx + 2 * part + 80;
        Component *gnd = add_comp(circuit, COMP_GROUND, tx, cy + 80, 0);
        if (!gnd) return 0;
        int tie = TN(tx, cy + 20);
        wire_ortho(circuit, create_node_at(circuit, disp, 4), tie);
        TW(create_node_at(circuit, disp, 8), tie);
        TW(tie, create_node_at(circuit, gnd, 0));
        add_label(circuit, cx + 2 * part - 12, cy - 88, digit_name[i]);

        if (i >= 2) {
            Component *low = add_comp(circuit, COMP_GROUND, cx - 60, cy + 100, 0);
            if (!low) return 0;
            connect_terminals(circuit, cnt[i], 1, low, 0);
        }
        if (i > 0) {
            // CY leaves on the left and feeds the previous digit from below, on its own row or the one above.
            float link = i % 2 ? cy + 120 : y + row[i / 2 - 1] + (i == 2 ? 160 : 140);
            int turn = TN(cx - 100, link);
            wire_ortho(circuit, create_node_at(circuit, cnt[i], 6), turn);
            wire_ortho(circuit, turn, create_node_at(circuit, cnt[i - 1], 0));
        }
    }

    float tick_x = x + pitch + 140, tick_y = y + row[2] + 150;
    Component *src = add_comp(circuit, COMP_CLOCK, tick_x, tick_y, 0);
    Component *ret = add_comp(circuit, COMP_GROUND, tick_x, tick_y + 60, 0);
    if (!src || !ret) return 0;
    src->props.clock.frequency = 1.0;
    src->props.clock.v_high = 5.0;
    wire_ortho(circuit, create_node_at(circuit, src, 0), create_node_at(circuit, cnt[5], 0));
    connect_terminals(circuit, src, 1, ret, 0);

    // Q1 of the tens and Q2 of the units first coincide at 24. Return the
    // reset outside the two digits and split it below their carry link.
    Component *rst = add_comp(circuit, COMP_AND_GATE, x + pitch + 140, y - 120, 0);
    if (!rst) return 0;
    wire_ortho(circuit, create_node_at(circuit, rst, 0), tap[0]);
    wire_ortho(circuit, create_node_at(circuit, rst, 1), tap[1]);
    int above = TN(x + pitch + 180, y - 160);
    int split = TN(x - 160, y + 40);
    TW(create_node_at(circuit, rst, 2), above);
    wire_ortho(circuit, above, split);
    TW(split, create_node_at(circuit, cnt[0], 1));
    int below = TN(x - 160, y + 140);
    TW(split, below);
    TW(below, TN(x + pitch - 60, y + 140));
    wire_ortho(circuit, create_node_at(circuit, cnt[1], 1), TN(x + pitch - 60, y + 140));

    Component *day = add_comp(circuit, COMP_PIN, x - 110, y - 40, 0);
    if (!day) return 0;
    strncpy(day->props.pin.pin_name, "DAY", sizeof(day->props.pin.pin_name) - 1);
    connect_terminals(circuit, cnt[0], 6, day, 0);
    add_label(circuit, tick_x + 40, tick_y + 15, "1 Hz in");
    return circuit->num_components - start;
}

/* === WIRELESS LINK (TX/RX) ===
   What the two antenna parts actually do, which is not obvious from the symbols: TX measures the
   voltage across itself and publishes it on a channel, RX becomes a source of whatever is on that
   channel. Both present 50 ohm, so a matched load gets half the transmitted amplitude. */
static int place_wireless_link(Circuit *circuit, float x, float y) {
    Component *vsrc = add_comp(circuit, COMP_AC_VOLTAGE, x - 160, y + 40, 0);
    if (!vsrc) return 0;
    vsrc->props.ac_voltage.amplitude = 2.0;
    vsrc->props.ac_voltage.frequency = 1000.0;

    Component *tx = add_comp(circuit, COMP_ANTENNA_TX, x - 40, y, 0);
    tx->props.antenna.channel = 0;
    Component *rx = add_comp(circuit, COMP_ANTENNA_RX, x + 280, y, 180);
    rx->props.antenna.channel = 0;

    Component *rl = add_comp(circuit, COMP_RESISTOR, x + 400, y + 60, 90);
    rl->props.resistor.resistance = 50.0;

    Component *gnd = add_comp(circuit, COMP_GROUND, x - 160, y + 140, 0);
    int gnd_node = TN(x - 160, y + 120);
    gnd->node_ids[0] = gnd_node;

    /* Source across the transmitter */
    int src_hi = TN(x - 160, y);
    vsrc->node_ids[0] = src_hi;
    TW(src_hi, TN(x - 80, y));
    tx->node_ids[0] = src_hi;

    TW(TN(x - 160, y + 80), gnd_node);
    vsrc->node_ids[1] = gnd_node;

    /* Transmitter's cold end down to the ground rail */
    TW(TN(x, y), TN(x, y + 120));
    TW(TN(x, y + 120), gnd_node);
    tx->node_ids[1] = gnd_node;

    /* Put RX positive on the load side. Measure at the far end of the
       output wire so the probe handle clears the receiver. */
    TW(TN(x + 240, y), TN(x + 180, y));
    TW(TN(x + 180, y), TN(x + 180, y + 120));
    TW(TN(x + 180, y + 120), TN(x, y + 120));
    rx->node_ids[1] = gnd_node;

    int out = TN(x + 400, y);
    rx->node_ids[0] = TN(x + 320, y);
    TW(rx->node_ids[0], out);
    TW(out, TN(x + 400, y + 20));
    rl->node_ids[0] = out;
    TW(TN(x + 400, y + 100), TN(x + 400, y + 120));
    TW(TN(x + 400, y + 120), TN(x + 180, y + 120));
    rl->node_ids[1] = gnd_node;

    return 12;
}

#undef TN
#undef TW

static const TemplateProbeSpec template_output[CIRCUIT_TYPE_COUNT] = {
    [CIRCUIT_RC_LOWPASS]       = { COMP_CAPACITOR, 0, 0 },
    [CIRCUIT_RC_HIGHPASS]      = { COMP_RESISTOR, 0, 0 },
    [CIRCUIT_RL_LOWPASS]       = { COMP_RESISTOR, 0, 0 },
    [CIRCUIT_RL_HIGHPASS]      = { COMP_INDUCTOR, 0, 0 },
    [CIRCUIT_VOLTAGE_DIVIDER]  = { COMP_RESISTOR, 1, 0 },
    [CIRCUIT_INVERTING_AMP]    = { COMP_OPAMP, 0, 2 },
    [CIRCUIT_NONINVERTING_AMP] = { COMP_OPAMP_FLIPPED, 0, 2 },
    [CIRCUIT_VOLTAGE_FOLLOWER] = { COMP_OPAMP, 0, 2 },
    [CIRCUIT_HALFWAVE_RECT]    = { COMP_RESISTOR, 0, 0 },
    [CIRCUIT_LED_WITH_RESISTOR]= { COMP_LED, 0, 0 },
    [CIRCUIT_COMMON_EMITTER]   = { COMP_NPN_BJT, 0, 1 },
    [CIRCUIT_COMMON_SOURCE]    = { COMP_NMOS, 0, 1 },
    [CIRCUIT_COMMON_DRAIN]     = { COMP_NMOS, 0, 2 },
    [CIRCUIT_MULTISTAGE_AMP]   = { COMP_NPN_BJT, 1, 1 },
    [CIRCUIT_DIFFERENTIAL_PAIR]= { COMP_NPN_BJT, 0, 1 },
    [CIRCUIT_CURRENT_MIRROR]   = { COMP_NPN_BJT, 1, 1 },
    [CIRCUIT_PUSH_PULL]        = { COMP_RESISTOR, 0, 0 },
    [CIRCUIT_CMOS_INVERTER]    = { COMP_NMOS, 0, 1 },
    [CIRCUIT_INTEGRATOR]       = { COMP_OPAMP, 0, 2 },
    [CIRCUIT_DIFFERENTIATOR]   = { COMP_OPAMP, 0, 2 },
    [CIRCUIT_SUMMING_AMP]      = { COMP_OPAMP, 0, 2 },
    [CIRCUIT_COMPARATOR]       = { COMP_OPAMP, 0, 2 },
    [CIRCUIT_FULLWAVE_BRIDGE]  = { COMP_CAPACITOR_ELEC, 0, 0 },
    [CIRCUIT_CENTERTAP_RECT]   = { COMP_CAPACITOR_ELEC, 0, 0 },
    [CIRCUIT_AC_DC_SUPPLY]     = { COMP_CAPACITOR_ELEC, 0, 0 },
    [CIRCUIT_AC_DC_AMERICAN]   = { COMP_CAPACITOR_ELEC, 0, 0 },
    [CIRCUIT_DIFFERENCE_AMP]   = { COMP_OPAMP, 0, 2 },
    [CIRCUIT_TRANSIMPEDANCE]   = { COMP_OPAMP, 0, 2 },
    [CIRCUIT_INSTR_AMP]        = { COMP_OPAMP, 2, 2 },
    [CIRCUIT_SALLEN_KEY_LP]    = { COMP_OPAMP, 0, 2 },
    [CIRCUIT_BANDPASS_ACTIVE]  = { COMP_OPAMP, 0, 2 },
    [CIRCUIT_NOTCH_FILTER]     = { COMP_RESISTOR, 3, 0 },
    [CIRCUIT_WIEN_OSCILLATOR]  = { COMP_OPAMP, 0, 2 },
    [CIRCUIT_CURRENT_SOURCE]   = { COMP_NPN_BJT, 0, 1 },
    [CIRCUIT_WINDOW_COMP]      = { COMP_LED, 0, 0 },
    [CIRCUIT_HYSTERESIS_COMP]  = { COMP_OPAMP, 0, 2 },
    [CIRCUIT_ZENER_REF]        = { COMP_ZENER, 0, 1 },
    [CIRCUIT_PRECISION_RECT]   = { COMP_OPAMP, 1, 2 },
    [CIRCUIT_7805_REG]         = { COMP_7805, 0, 1 },
    [CIRCUIT_LM317_REG]        = { COMP_LM317, 0, 1 },
    [CIRCUIT_TL431_REF]        = { COMP_TL431, 0, 0 },
    [CIRCUIT_SERIES_RLC]       = { COMP_CAPACITOR, 0, 0 },
    [CIRCUIT_PARALLEL_RLC]     = { COMP_INDUCTOR, 0, 0 },
    [CIRCUIT_WHEATSTONE]       = { COMP_RESISTOR, 3, 0 },
    [CIRCUIT_PEAK_DETECTOR]    = { COMP_CAPACITOR, 0, 0 },
    [CIRCUIT_CLAMPER]          = { COMP_DIODE, 0, 1 },
    [CIRCUIT_PHASE_SHIFT_OSC]  = { COMP_OPAMP_REAL, 0, 2 },
    [CIRCUIT_RC_BANDPASS]      = { COMP_CAPACITOR, 1, 0 },
    [CIRCUIT_LC_LOWPASS]       = { COMP_CAPACITOR, 0, 0 },
    [CIRCUIT_ZENER_CLIPPER]    = { COMP_RESISTOR, 0, 1 },
    [CIRCUIT_VOLTAGE_DOUBLER]  = { COMP_CAPACITOR, 1, 0 },
    [CIRCUIT_RELAXATION_OSC]   = { COMP_OPAMP, 0, 2 },
    [CIRCUIT_HALFWAVE_FILTERED]= { COMP_CAPACITOR, 0, 0 },
    [CIRCUIT_HV_345_LINE]      = { COMP_RESISTOR, 0, 0 },
    [CIRCUIT_HV_138_LINE_VAR]  = { COMP_RESISTOR, 0, 0 },
    [CIRCUIT_MV_FEEDER]        = { COMP_RESISTOR, 0, 0 },
    [CIRCUIT_POLE_XFMR]        = { COMP_RESISTOR, 0, 0 },
    [CIRCUIT_GEN_GSU]          = { COMP_RESISTOR, 0, 0 },
    [CIRCUIT_GRID_CHAIN]       = { COMP_RESISTOR, 0, 0 },
    [CIRCUIT_FERRANTI_LINE]    = { COMP_RESISTOR, 0, 0 },
    [CIRCUIT_LINE_MODEL_LADDER] = { COMP_RESISTOR, 1, 0 },
    [CIRCUIT_DC_LINE_DROP]     = { COMP_RESISTOR, 1, 0 },
    [CIRCUIT_PC_OVERCURRENT]   = { COMP_OPAMP, 0, 2 },
    [CIRCUIT_PC_DIFFERENTIAL]  = { COMP_OPAMP, 0, 2 },
    [CIRCUIT_PC_DISTANCE]      = { COMP_OPAMP, 0, 2 },
    [CIRCUIT_PC_BREAKER_FAIL]  = { COMP_AND_GATE, 1, 2 },
    [CIRCUIT_SIL_LOADING]      = { COMP_RESISTOR, 0, 0 },
    [CIRCUIT_SERIES_COMP]      = { COMP_RESISTOR, 0, 0 },
    [CIRCUIT_HV_765_LINE]      = { COMP_RESISTOR, 0, 0 },
    [CIRCUIT_3PH_Y_BALANCED]   = { COMP_RESISTOR, 3, 0 },   // phase B load
    [CIRCUIT_3PH_UNBALANCED]   = { COMP_RESISTOR, 6, 0, "NEUT" },   /* the neutral shift, not an output */
    [CIRCUIT_3PH_345_LINE]     = { COMP_RESISTOR, 1, 0 },   // phase B load
    [CIRCUIT_3PH_RECTIFIER]    = { COMP_RESISTOR, 0, 0 },   // plus bus
    [CIRCUIT_SCHMITT_BISTABLE] = { COMP_OPAMP, 0, 2 },
    [CIRCUIT_TRI_SQUARE_GEN]   = { COMP_OPAMP, 1, 2 },      // triangle
    [CIRCUIT_FUNCTION_GEN]     = { COMP_RESISTOR, 3, 1 },   // shaper output
    [CIRCUIT_COLPITTS]         = { COMP_NMOS, 0, 1 },       // drain
    [CIRCUIT_RING_OSC]         = { COMP_NOT_GATE, 4, 1 },
    [CIRCUIT_HARTLEY]          = { COMP_NMOS, 0, 1 },
    [CIRCUIT_CLAPP]            = { COMP_NMOS, 0, 1 },
    [CIRCUIT_THEVENIN]         = { COMP_RESISTOR, 3, 0 },
    [CIRCUIT_SUPERPOSITION]    = { COMP_RESISTOR, 0, 1 },
    [CIRCUIT_RC_STEP]          = { COMP_CAPACITOR, 0, 0 },
    [CIRCUIT_RL_STEP]          = { COMP_RESISTOR, 0, 0 },
    [CIRCUIT_RLC_RING]         = { COMP_CAPACITOR, 0, 0 },
    [CIRCUIT_RLC_DAMPING]      = { COMP_CAPACITOR, 1, 0 },   // critical row
    [CIRCUIT_OPAMP_SAT]        = { COMP_OPAMP, 0, 2 },
    [CIRCUIT_SINGLE_TUNED_AMP] = { COMP_RESISTOR, 4, 0 },
    [CIRCUIT_COMMON_BASE]      = { COMP_RESISTOR, 4, 0 },
    [CIRCUIT_DARLINGTON]       = { COMP_RESISTOR, 1, 0 },
    [CIRCUIT_SR_LATCH]         = { COMP_NOR_GATE, 1, 2 },   // Q
    [CIRCUIT_POWER_PLANT]      = { COMP_RESISTOR, 0, 0 },
    [CIRCUIT_SUBSTATION]       = { COMP_RESISTOR, 0, 0 },
    [CIRCUIT_IO_PUSH_PULL]     = { COMP_RESISTOR, 1, 0 },
    [CIRCUIT_IO_OPEN_DRAIN]    = { COMP_RESISTOR, 1, 1 },
    [CIRCUIT_IO_OPEN_COLLECTOR]= { COMP_RESISTOR, 1, 1 },
    [CIRCUIT_IO_I2C_BUS]       = { COMP_RESISTOR, 2, 1 },
    [CIRCUIT_IO_I2C_LEVEL]     = { COMP_RESISTOR, 2, 1 },
    [CIRCUIT_IO_INPUT_DEBOUNCE]= { COMP_NOT_GATE, 0, 1 },
    [CIRCUIT_IO_LOW_SIDE]      = { COMP_INDUCTOR, 0, 1 },
    [CIRCUIT_IO_HIGH_SIDE]     = { COMP_RESISTOR, 2, 0 },
    [CIRCUIT_IO_SPI]           = { COMP_CAPACITOR, 0, 0 },
    [CIRCUIT_IO_UART]          = { COMP_RESISTOR, 1, 0 },
    [CIRCUIT_IO_RS485]         = { COMP_OPAMP_FLIPPED, 0, 2 },
    [CIRCUIT_IO_SPMI]          = { COMP_CAPACITOR, 1, 0 },
    [CIRCUIT_TX_69KV]          = { COMP_RESISTOR, 0, 0 },
    [CIRCUIT_TX_LADDER]        = { COMP_RESISTOR, 5, 0 },
    [CIRCUIT_TX_WIND]          = { COMP_TLINE, 0, 0 },        // 34.5 kV collector bus
    [CIRCUIT_TX_PLANT]         = { COMP_RESISTOR, 3, 0 },      // 480 V shop bus
    [CIRCUIT_RES_SERVICE]      = { COMP_RESISTOR, 3, 0 },
    [CIRCUIT_RES_BRANCH]       = { COMP_RESISTOR, 1, 0 },
    [CIRCUIT_RES_ACSTART]      = { COMP_RESISTOR, 1, 0 },      // house panel
    [CIRCUIT_RES_SOLAR]        = { COMP_RESISTOR, 1, 0 },
    [CIRCUIT_COM_480Y]         = { COMP_RESISTOR, 1, 0 },
    [CIRCUIT_COM_208Y]         = { COMP_RESISTOR, 1, 0 },
    [CIRCUIT_COM_PFC]          = { COMP_RESISTOR, 0, 0 },
    [CIRCUIT_COM_ATS]          = { COMP_RESISTOR, 1, 0 },
    [CIRCUIT_GS_N1]            = { COMP_RESISTOR, 0, 0 },
    [CIRCUIT_GS_IBR]           = { COMP_RESISTOR, 1, 0 },
    [CIRCUIT_GS_BOLD]          = { COMP_RESISTOR, 0, 0 },      // the conventional line
    [CIRCUIT_GS_DERATE]        = { COMP_RESISTOR, 1, 0 },
    [CIRCUIT_GS_FACRATE]       = { COMP_RESISTOR, 4, 0 },
    [CIRCUIT_GS_KRON]          = { COMP_RESISTOR, 2, 0 },
    [CIRCUIT_GS_RX]            = { COMP_RESISTOR, 1, 0 },
    [CIRCUIT_GS_GOVERNOR]      = { COMP_OPAMP, 0, 2 },
    [CIRCUIT_GS_PIDS]          = { COMP_RESISTOR, 1, 0 },
    [CIRCUIT_MOS_IDVGS]        = { COMP_RESISTOR, 1, 0 },      // the first device's sense resistor
    [CIRCUIT_MOS_IDVDS]        = { COMP_RESISTOR, 5, 0 },      // the Vgs 3.5 V device carries the most current
    [CIRCUIT_MOS_TUNED]        = { COMP_RESISTOR, 4, 0 },
    [CIRCUIT_MOS_CG]           = { COMP_RESISTOR, 4, 0 },
    [CIRCUIT_MOS_CASCODE]      = { COMP_RESISTOR, 6, 0 },
    [CIRCUIT_MOS_DIFF]         = { COMP_RESISTOR, 0, 1 },
    [CIRCUIT_MOS_MIRROR]       = { COMP_RESISTOR, 1, 1 },
    [CIRCUIT_CMOS_INV]         = { COMP_CAPACITOR, 0, 0 },
    [CIRCUIT_CMOS_NAND]        = { COMP_RESISTOR, 1, 0 },      // the load, not the stack bleed
    [CIRCUIT_CMOS_TGATE]       = { COMP_RESISTOR, 0, 0 },
    [CIRCUIT_XY_LISSAJOUS]     = { COMP_RESISTOR, 1, 0 },
    [CIRCUIT_XY_PLOTTER]       = { COMP_RESISTOR, 1, 0 },
    [CIRCUIT_HW_BUCK]          = { COMP_RESISTOR, 0, 0 },
    [CIRCUIT_HW_CCM_DCM]       = { COMP_RESISTOR, 0, 0 },   /* the CCM half's load */
    [CIRCUIT_HW_BOOST]         = { COMP_RESISTOR, 0, 0 },
    [CIRCUIT_HW_BUCKBOOST]     = { COMP_RESISTOR, 0, 0 },
    [CIRCUIT_HW_CUK]           = { COMP_RESISTOR, 0, 0 },
    [CIRCUIT_HW_INTERLEAVED]   = { COMP_RESISTOR, 0, 0 },
    [CIRCUIT_HW_PDN]           = { COMP_RESISTOR, 3, 0 },
    [CIRCUIT_HW_CAPS]          = { COMP_INDUCTOR, 0, 1, "C-IN" },
    [CIRCUIT_HW_MATCH]         = { COMP_RESISTOR, 3, 0 },
    [CIRCUIT_HW_REFLECT]       = { COMP_DELAY_LINE, 0, 1 },   /* the far end of the line */
    [CIRCUIT_HW_LOOP]          = { COMP_OPAMP, 0, 2 },
    [CIRCUIT_ID_SOURCE]        = { COMP_RESISTOR, 0, 0 },
    [CIRCUIT_ID_DIODE]         = { COMP_RESISTOR, 0, 0 },
    [CIRCUIT_ID_CAP]           = { COMP_CAPACITOR, 0, 0 },
    [CIRCUIT_ID_IND]           = { COMP_CAPACITOR, 0, 0 },
    [CIRCUIT_ID_OPAMP]         = { COMP_RESISTOR, 2, 0 },
    [CIRCUIT_ID_BJT]           = { COMP_RESISTOR, 1, 1 },
    [CIRCUIT_ID_MOSFET]        = { COMP_RESISTOR, 2, 1 },
    [CIRCUIT_ID_OPAMP_ERR]     = { COMP_OPAMP, 1, 2 },
    [CIRCUIT_PARTS_MOSFET]     = { COMP_NMOS, 0, 1 },
    [CIRCUIT_CAP_DCBIAS]       = { COMP_CAPACITOR, 0, 0 },
    [CIRCUIT_NE555_ASTABLE]    = { COMP_RESISTOR, 2, 0 },
    [CIRCUIT_PIERCE]           = { COMP_OPAMP, 0, 2 },
    [CIRCUIT_IV_PROBE_COMP]    = { COMP_RESISTOR, 5, 0 },     /* the correctly compensated channel's scope input */
    [CIRCUIT_IV_PROBE_LOADING] = { COMP_CAPACITOR, 0, 0 },    /* the unprobed node */
    [CIRCUIT_IV_GROUND_LEAD]   = { COMP_CAPACITOR, 0, 0 },    /* probe tip, 6 inch clip */
    [CIRCUIT_IV_SCOPE_INPUT_Z] = { COMP_RESISTOR, 1, 0 },     /* the 1 M input at the end of the cable */
    [CIRCUIT_IV_AC_COUPLING]   = { COMP_RESISTOR, 2, 0 },     /* the AC-coupled channel */
    [CIRCUIT_IV_SHUNT_SENSE]   = { COMP_OPAMP, 0, 2 },        /* high-side difference amp output */
    [CIRCUIT_IV_KELVIN]        = { COMP_OPAMP, 0, 2 },        /* the 4-wire differential reading */
    [CIRCUIT_BMI_ELOAD_CC]     = { COMP_RESISTOR, 2, 0 },     /* the sense resistor: this is the current */
    [CIRCUIT_BMI_ELOAD_CR]     = { COMP_RESISTOR, 4, 0 },     /* sense: one tenth of the cell, by construction */
    [CIRCUIT_BMI_ELOAD_CV]     = { COMP_RESISTOR, 2, 1 },     /* the regulated terminal, below R_src */
    [CIRCUIT_BMI_THERMAL_CUTOUT] = { COMP_RESISTOR, 1, 0 },   /* the comparator output */
    [CIRCUIT_BMI_SUPERCAP]     = { COMP_RESISTOR, 1, 0 },     /* the cap terminal, across the bleed resistor */
    [CIRCUIT_BMI_CHARGER_CC]   = { COMP_RESISTOR, 0, 0 },     /* the sense: 4.95 V over 4.5 ohm is the 1.1 A */
    [CIRCUIT_BMI_CHARGER_CV]   = { COMP_RESISTOR, 4, 0 },     /* the regulated 4.2 V at the load */
    [CIRCUIT_BMI_INSTRUMENT]   = { COMP_RESISTOR, 3, 0 },     /* across the load: on when the cell is in range */
    [CIRCUIT_BMI_CC_OUTPUT]    = { COMP_RESISTOR, 2, 0 },     /* the load the current source is driving */
    [CIRCUIT_BMI_OCP]          = { COMP_RESISTOR, 1, 0 },     /* the load: live until the trip takes it away */
    [CIRCUIT_BATT_PACKS]       = { COMP_RESISTOR, 0, 0 },    /* the 1S column: 3.7 V */
    [CIRCUIT_BATT_CRATE]       = { COMP_RESISTOR, 0, 0 },    /* the 25C pack under load: the one that sags */
    [CIRCUIT_BATT_CHARGING]    = { COMP_RESISTOR, 0, 1 },    /* below the Li-ion series resistor: the pack terminal */
    [CIRCUIT_BATT_LEAD_STAGES] = { COMP_RESISTOR, 0, 1 },    /* the bulk pack's terminal */
    [CIRCUIT_BATT_CHEMISTRIES] = { COMP_RESISTOR, 0, 0 },    /* the alkaline column */
    [CIRCUIT_EE_STRAIN_BRIDGE] = { COMP_TEST_POINT, 0, 0 },  /* amplified difference, already named out */
    [CIRCUIT_EE_EMITTER_FOLLOWER] = { COMP_RESISTOR, 3, 0 },  /* RL top: the load the follower drives */
    [CIRCUIT_EE_MOS_CASCODE]   = { COMP_NMOS, 5, 1 },        /* M4C drain: the cascode output */
    [CIRCUIT_EE_TC_CJC]        = { COMP_TEST_POINT, 1, 0 },        /* the COMPENSATED chain's output */
    [CIRCUIT_EE_DAC_R2R]       = { COMP_TEST_POINT, 0, 0 },  /* the follower's output */
    [CIRCUIT_EE_DAC_STRING]    = { COMP_TEST_POINT, 0, 0 },  /* the follower on t2 */
    [CIRCUIT_MCU_BLINK]        = { COMP_RESISTOR, 0, 0 },    /* the driven pin: a square wave the code made */
    [CIRCUIT_BMI_RAIL]         = { COMP_RESISTOR, 0, 0 },     /* the rail the divider is holding up */
    [CIRCUIT_IV_BUCK_NODES]    = { COMP_RESISTOR, 2, 0 },     /* the output, after L and C */
    /* Resistor 0 is the linear regulator's load, resistor 1 the switcher's. The output probe was
       on 1, so the whole point of the circuit - the two 5 V rails side by side - had a probe on
       one half and nothing on the other. Both are probed now. */
    [CIRCUIT_IV_LDO_VS_BUCK]   = { COMP_RESISTOR, 0, 0, "LDO" },
    [CIRCUIT_IV_BOOTSTRAP]     = { COMP_CAPACITOR, 0, 0 },    /* BOOT, riding on the switch node */
    [CIRCUIT_IV_TERMINATION]   = { COMP_CAPACITOR, 0, 0 },    /* unterminated receiver: the overshoot */
    [CIRCUIT_IV_PULLUP_SIZING] = { COMP_CAPACITOR, 0, 0 },    /* the 10 k bus */
    [CIRCUIT_IV_GROUND_BOUNCE] = { COMP_INDUCTOR, 0, 0 },     /* the local ground, above the bond wire */
    [CIRCUIT_IV_CROSSTALK]     = { COMP_CAPACITOR, 2, 0 },    /* the weakly held victim */
    [CIRCUIT_IV_ESD_CLAMP]     = { COMP_DIODE, 0, 0 },        /* the pin, clamped one diode above the rail */
    [CIRCUIT_IV_CAP_ENERGY]    = { COMP_CAPACITOR, 1, 0 },    /* C2 in the fast copy: 0 V, then 5 V */
    [CIRCUIT_IV_MILLER]        = { COMP_NMOS, 0, 1 },         /* the drain of the stage without C_gd */
    [CIRCUIT_IV_SWITCH_CHOICE] = { COMP_NPN_BJT, 0, 1 },      /* the saturated collector */
    [CIRCUIT_IV_INRUSH]        = { COMP_CAPACITOR, 0, 0 },    /* the bulk cap, straight in */
    [CIRCUIT_TLINE_REAL]       = { COMP_RESISTOR, 1, 0 },     /* the matched far end */
    [CIRCUIT_SEVENSEG_TEST]    = { COMP_7SEG_DISPLAY, 0, 0 }, /* segment a's pin: its forward drop */
    [CIRCUIT_WIRELESS_LINK]    = { COMP_RESISTOR, 0, 0 },     /* across the matched load */
    [CIRCUIT_BCD_COUNTER]      = { COMP_7SEG_DISPLAY, 0, 0 }, /* segment a: on for 0,2,3,5,6,7,8,9 */
    [CIRCUIT_DIGITAL_CLOCK]    = { COMP_7SEG_DISPLAY, 5, 0 }, /* the seconds digit, segment a */
    [CIRCUIT_HEX_COUNTER]      = { COMP_HEX_DISPLAY, 0, 0 },  /* the lowest bit of the count */
    [CIRCUIT_TESLA_COIL]       = { COMP_TOROID, 0, 0 },
    [CIRCUIT_TESLA_COIL_BIG]   = { COMP_TOROID, 0, 0 },
    [CIRCUIT_TESLA_COIL_DETUNED] = { COMP_TOROID, 0, 0 },
};

// Extra probes (up to 3) for templates that need more than input + output on the scope
/* Channel names are at most SEVEN characters. Probe.label is char[8], so a longer one is
   truncated on the way in and there is nothing at the drawing end that can recover it: "PARALLEL"
   reached the scope as "PARALLE" and "LOW SIDE" as "LOW SID". Three per template, and the scope
   right-aligns them against the graticule, so a short name is worth more than a precise one. */
static const TemplateProbeSpec template_extra_probes[CIRCUIT_TYPE_COUNT][3] = {
    [CIRCUIT_3PH_Y_BALANCED]   = { { COMP_RESISTOR, 5, 0, "PH C" }, { COMP_RESISTOR, 6, 0, "NEUT" } },      // phase C load, neutral (A = source probe)
    /* The LED anode as well as the pin. The block is its own stimulus - there is no source
       component to put CH1 on - and the two traces together are the useful pair: the pin
       squaring between 0 and 4.69 V, and what is left of it after the 220 ohm. */
    [CIRCUIT_BATT_PACKS]       = { { COMP_RESISTOR, 1, 0, "2S" }, { COMP_RESISTOR, 2, 0, "3S" },
                                   { COMP_RESISTOR, 3, 0, "4S" } },
    [CIRCUIT_BATT_CRATE]       = { { COMP_RESISTOR, 1, 0, "100C" } },
    [CIRCUIT_BATT_CHARGING]    = { { COMP_RESISTOR, 1, 1, "LFP" }, { COMP_RESISTOR, 2, 1, "SLA" } },
    [CIRCUIT_BATT_LEAD_STAGES] = { { COMP_RESISTOR, 1, 1, "ABS" }, { COMP_RESISTOR, 2, 1, "FLOAT" } },
    [CIRCUIT_BATT_CHEMISTRIES] = { { COMP_RESISTOR, 1, 0, "NiMH" }, { COMP_RESISTOR, 2, 0, "LFP" },
                                   { COMP_RESISTOR, 3, 0, "Li-ion" } },
    [CIRCUIT_MCU_BLINK]        = { { COMP_LED, 0, 0, "LED" } },
    [CIRCUIT_DIFFERENTIAL_PAIR] = { { COMP_NPN_BJT, 1, 1, "VC2" } },                                // Q2 collector: the mirror image
    [CIRCUIT_3PH_UNBALANCED]   = { { COMP_RESISTOR, 3, 0, "PH B" }, { COMP_RESISTOR, 5, 0, "PH C" } },
    [CIRCUIT_3PH_345_LINE]     = { { COMP_RESISTOR, 0, 0, "PH A" }, { COMP_RESISTOR, 2, 0, "PH C" } },      // phase A, C loads
    [CIRCUIT_3PH_RECTIFIER]    = { { COMP_DIODE, 5, 0, "V-" } },                                   // minus bus
    [CIRCUIT_TRI_SQUARE_GEN]   = { { COMP_OPAMP, 0, 2, "SQUARE" } },                                   // square
    [CIRCUIT_FUNCTION_GEN]     = { { COMP_OPAMP, 1, 2, "TRI" } },                                   // triangle
    [CIRCUIT_RLC_DAMPING]      = { { COMP_CAPACITOR, 0, 0, "UNDER" }, { COMP_CAPACITOR, 2, 0, "OVER" } },      // under / over rows
    [CIRCUIT_OPAMP_SAT]        = { { COMP_OPAMP, 0, 0, "V-" } },                                   // inverting input
    [CIRCUIT_SR_LATCH]         = { { COMP_NOR_GATE, 0, 2, "QBAR" }, { COMP_PULSE_SOURCE, 1, 0, "R" } },   // Qbar, R
    [CIRCUIT_POWER_PLANT]      = { { COMP_RESISTOR, 1, 0, "PH B" }, { COMP_RESISTOR, 2, 0, "PH C" } },      // phases B, C
    [CIRCUIT_SUBSTATION]       = { { COMP_RESISTOR, 1, 0, "PH B" }, { COMP_RESISTOR, 2, 0, "PH C" } },
    [CIRCUIT_IO_I2C_BUS]       = { { COMP_PULSE_SOURCE, 1, 0, "SLAVE" } },                             // slave driver
    [CIRCUIT_IO_I2C_LEVEL]     = { { COMP_RESISTOR, 1, 1, "3V3" } },                                 // 3.3 V side
    [CIRCUIT_IO_INPUT_DEBOUNCE]= { { COMP_RESISTOR, 0, 1, "PIN" }, { COMP_CAPACITOR, 0, 0, "RC" } },       // pin, RC node
    [CIRCUIT_IO_HIGH_SIDE]     = { { COMP_RESISTOR, 1, 1, "PGATE" } },                                 // PMOS gate
    [CIRCUIT_IO_SPI]           = { { COMP_PULSE_SOURCE, 1, 0, "MOSI" }, { COMP_CAPACITOR, 1, 0, "MOSIRX" } },   // MOSI source, MOSI at load
    [CIRCUIT_IO_UART]          = { { COMP_PULSE_SOURCE, 1, 0, "TX3V3" }, { COMP_NOT_GATE, 0, 1, "RX5V" } },    // 3.3 V TX, 5 V receiver out
    [CIRCUIT_IO_RS485]         = { { COMP_RESISTOR, 3, 0, "A FAR" }, { COMP_RESISTOR, 3, 1, "B FAR" } },        // A, B at the far termination
    [CIRCUIT_IO_SPMI]          = { { COMP_CAPACITOR, 0, 0, "BUS" } },
    [CIRCUIT_IV_LDO_VS_BUCK]   = { { COMP_RESISTOR, 1, 0, "SW OUT" } },   /* the switcher's rail */
    /* The interview templates are comparisons - the same question answered two or three ways side
       by side - and the auto-probe places one channel on the source and one on the "output". On a
       comparison that lands both channels in the SAME copy, and the branch that carries the point
       has no trace at all. The Two-Capacitor Problem probed the 1 ohm copy, whose transfer is over
       in 100 us on a 50 ms screen, and showed two flat lines; Hot-Plug Inrush did the same with the
       unlimited copy. A template that draws a flat line where its own annotation promises a curve
       is not teaching anything. */
    [CIRCUIT_IV_CAP_ENERGY]    = { { COMP_CAPACITOR, 2, 0, "100R A" },    /* the 100 ohm copy: the */
                                   { COMP_CAPACITOR, 3, 0, "100R B" } },  /* 10 ms transfer, visible */

    /* The rest of the interview set, for the same reason. Each of these is one question answered
       two or three ways, and with IN and OUT alone the scope showed one answer and left the others
       undrawn - the comparison was on the canvas and not on the instrument. Ordinals are per type
       and were read off --trace; if a builder gains a part ahead of one of these, the name on the
       channel stops matching what it points at, which --iv-test and --view-test will show. */
    [CIRCUIT_IV_PROBE_COMP]    = { { COMP_CAPACITOR, 1, 0, "UNDER" },
                                   { COMP_CAPACITOR, 5, 0, "OVER" } },
    [CIRCUIT_IV_PROBE_LOADING] = { { COMP_CAPACITOR, 1, 0, "1x" },
                                   { COMP_CAPACITOR, 3, 0, "10x" } },
    [CIRCUIT_IV_GROUND_LEAD]   = { { COMP_CAPACITOR, 1, 0, "SPRING" } },
    [CIRCUIT_IV_SCOPE_INPUT_Z] = { { COMP_RESISTOR,  3, 0, "50 OHM" } },
    [CIRCUIT_IV_SHUNT_SENSE]   = { { COMP_RESISTOR,  0, 1, "LO SIDE" } },
    [CIRCUIT_IV_BUCK_NODES]    = { { COMP_INDUCTOR,  0, 0, "SW NODE" },
                                   { COMP_RESISTOR,  0, 1, "GATE" } },  /* gate end of the pull-up, clear of the PMOS */
    [CIRCUIT_IV_BOOTSTRAP]     = { { COMP_CAPACITOR, 1, 0, "STUCK" } },
    [CIRCUIT_IV_TERMINATION]   = { { COMP_CAPACITOR, 1, 0, "SERIES" },
                                   { COMP_CAPACITOR, 2, 0, "SHUNT" } },
    [CIRCUIT_IV_PULLUP_SIZING] = { { COMP_CAPACITOR, 1, 0, "4k7" },
                                   { COMP_CAPACITOR, 2, 0, "1k" } },
    [CIRCUIT_IV_GROUND_BOUNCE] = { { COMP_RESISTOR,  1, 0, "QUIET" } },
    [CIRCUIT_IV_CROSSTALK]     = { { COMP_CAPACITOR, 4, 1, "DRIVEN" } },
    [CIRCUIT_IV_INRUSH]        = { { COMP_CAPACITOR, 1, 0, "LIMITED" } }, /* the 4.7 ohm copy charging */
    [CIRCUIT_IV_SWITCH_CHOICE] = { { COMP_RESISTOR, 2, 1, "MOSFET" } },   /* the 2N7000's drop, beside the BJT's */
    [CIRCUIT_IV_ESD_CLAMP]     = { { COMP_RESISTOR, 2, 0, "220k" } }, /* the same 6 V through 220 k */
    [CIRCUIT_IV_MILLER]        = { { COMP_RESISTOR, 7, 1, "C_gd" } },     /* the stage that has the 10 pF */
    /* the digit templates: the clock that drives them, so the scope shows the input that makes
       the count advance next to the segment it lights */
    [CIRCUIT_BCD_COUNTER]      = { { COMP_CLOCK, 0, 0, "CLK" } },
    [CIRCUIT_DIGITAL_CLOCK]    = { { COMP_CLOCK, 0, 0, "CLK" } },                                // SCLK at load
    [CIRCUIT_HEX_COUNTER]      = { { COMP_CLOCK, 0, 0, "CLK" } },
    [CIRCUIT_TX_LADDER]        = { { COMP_RESISTOR, 1, 0, "138KV" }, { COMP_RESISTOR, 2, 0, "69KV" }, { COMP_RESISTOR, 3, 0, "12KV" } },   // 138 / 69 / 12.47 kV buses
    [CIRCUIT_TX_WIND]          = { { COMP_TLINE, 1, 0, "345KV" }, { COMP_TLINE, 1, 1, "POI" } },               // 345 kV sending end, POI
    [CIRCUIT_TX_PLANT]         = { { COMP_RESISTOR, 1, 0, "4160V" } },                                 // 4.16 kV motor bus
    [CIRCUIT_RES_SERVICE]      = { { COMP_RESISTOR, 4, 1, "L2" }, { COMP_RESISTOR, 2, 0, "NEUT" } },        // L2 at the panel, the neutral conductor
    [CIRCUIT_RES_BRANCH]       = { { COMP_RESISTOR, 3, 0, "BR10" } },                                 // #10 load
    [CIRCUIT_RES_ACSTART]      = { { COMP_RESISTOR, 2, 0, "MOTOR" } },                                 // motor branch
    [CIRCUIT_COM_480Y]         = { { COMP_RESISTOR, 4, 0, "PH B" }, { COMP_RESISTOR, 6, 0, "PH C" } },        // phase B, phase C buses
    [CIRCUIT_COM_208Y]         = { { COMP_RESISTOR, 3, 0, "PH B" }, { COMP_RESISTOR, 5, 0, "PH C" } },        // phase B, C branch buses
    [CIRCUIT_COM_ATS]          = { { COMP_AC_VOLTAGE, 1, 0, "GEN" } },                               // the standby generator
    [CIRCUIT_GS_BOLD]          = { { COMP_RESISTOR, 1, 0, "BOLD" } },                                 // the BOLD receiving bus
    [CIRCUIT_GS_KRON]          = { { COMP_RESISTOR, 6, 0, "DELTA" }, { COMP_RESISTOR, 4, 0, "SEC" } },        // the delta-side load (overlays the Y one) and the second Y load
    [CIRCUIT_GS_RX]            = { { COMP_RESISTOR, 4, 0, "FEEDER" } },                                 // the feeder bus
    [CIRCUIT_GS_IBR]           = { { COMP_RESISTOR, 2, 0, "FAULT" } },                                 // the fault branch
    [CIRCUIT_MOS_IDVGS]        = { { COMP_RESISTOR, 3, 0, "DEV2" }, { COMP_RESISTOR, 5, 0, "DEV3" } },        // the other two devices
    [CIRCUIT_MOS_IDVDS]        = { { COMP_RESISTOR, 1, 0, "DEV2" }, { COMP_RESISTOR, 3, 0, "DEV3" } },
    [CIRCUIT_MOS_DIFF]         = { { COMP_RESISTOR, 1, 1, "OUT2" } },
    [CIRCUIT_CMOS_TGATE]       = { { COMP_RESISTOR, 1, 0, "PASS" } },
    [CIRCUIT_XY_LISSAJOUS]     = { { COMP_RESISTOR, 0, 0, "Y" } },
    [CIRCUIT_XY_PLOTTER]       = { { COMP_RESISTOR, 0, 0, "Y" } },
    [CIRCUIT_HW_CAPS]          = { { COMP_INDUCTOR, 1, 1, "C-OUT" } },
    [CIRCUIT_HW_MATCH]         = { { COMP_RESISTOR, 1, 0, "NEAR" }, { COMP_RESISTOR, 5, 0, "FAR" } },
    [CIRCUIT_HW_REFLECT]       = { { COMP_DELAY_LINE, 0, 0, "DRIVER" } },   /* and the driver end */
    [CIRCUIT_HW_LOOP]          = { { COMP_OPAMP, 1, 2, "COMP" } },
    [CIRCUIT_HW_PDN]           = { { COMP_RESISTOR, 0, 0, "PDN" } },
    /* ideal vs real: the whole point is seeing both models at once, so every copy is probed */
    [CIRCUIT_ID_SOURCE]        = { { COMP_RESISTOR, 1, 0, "MODEL2" }, { COMP_RESISTOR, 2, 0, "MODEL3" } },
    [CIRCUIT_ID_DIODE]         = { { COMP_RESISTOR, 1, 0, "MODEL2" } },
    [CIRCUIT_ID_CAP]           = { { COMP_CAPACITOR, 1, 0, "MODEL2" }, { COMP_CAPACITOR, 2, 0, "MODEL3" } },
    [CIRCUIT_ID_IND]           = { { COMP_CAPACITOR, 1, 0, "MODEL2" } },
    [CIRCUIT_ID_OPAMP]         = { { COMP_RESISTOR, 5, 0, "MODEL2" }, { COMP_RESISTOR, 8, 0, "MODEL3" } },
    [CIRCUIT_ID_BJT]           = { { COMP_RESISTOR, 3, 1, "MODEL2" } },
    [CIRCUIT_ID_MOSFET]        = { { COMP_RESISTOR, 5, 1, "MODEL2" } },
    [CIRCUIT_ID_OPAMP_ERR]     = { { COMP_OPAMP, 0, 2, "OUT2" } },
    [CIRCUIT_PARTS_MOSFET]     = { { COMP_NMOS, 1, 1, "DRAIN2" }, { COMP_NMOS, 2, 1, "DRAIN3" } },
    [CIRCUIT_CAP_DCBIAS]       = { { COMP_CAPACITOR, 1, 0, "CAP2" }, { COMP_CAPACITOR, 2, 0, "CAP3" } },
    [CIRCUIT_NE555_ASTABLE]    = { { COMP_CAPACITOR, 0, 0, "VCAP" } },
    [CIRCUIT_CMOS_NAND]        = { { COMP_PULSE_SOURCE, 1, 0, "B IN" } },
    // multi-input circuits: every input on its own channel
    [CIRCUIT_SUMMING_AMP]      = { { COMP_DC_VOLTAGE, 1, 0, "V2" }, { COMP_DC_VOLTAGE, 2, 0, "V3" } },    // V2, V3 (V1 = source probe)
    [CIRCUIT_DIFFERENCE_AMP]   = { { COMP_DC_VOLTAGE, 1, 0, "V2" } },                               // V2 (0.5 V DC)
    [CIRCUIT_INSTR_AMP]        = { { COMP_DC_VOLTAGE, 0, 0, "V2" } },                               // V2 (50 mV DC)
    [CIRCUIT_SUPERPOSITION]    = { { COMP_DC_VOLTAGE, 1, 0, "V6" } },                               // the 6 V source
};

// Scope time/div that shows the interesting behaviour of each template
static const double template_time_div[CIRCUIT_TYPE_COUNT] = {
    [CIRCUIT_RC_LOWPASS] = 200e-6, [CIRCUIT_RC_HIGHPASS] = 200e-6, [CIRCUIT_RL_LOWPASS] = 200e-6,
    [CIRCUIT_RL_HIGHPASS] = 200e-6, [CIRCUIT_VOLTAGE_DIVIDER] = 1e-3, [CIRCUIT_INVERTING_AMP] = 200e-6,
    [CIRCUIT_NONINVERTING_AMP] = 200e-6, [CIRCUIT_VOLTAGE_FOLLOWER] = 200e-6, [CIRCUIT_HALFWAVE_RECT] = 5e-3,
    [CIRCUIT_LED_WITH_RESISTOR] = 1e-3, [CIRCUIT_COMMON_EMITTER] = 200e-6, [CIRCUIT_COMMON_SOURCE] = 200e-6,
    [CIRCUIT_COMMON_DRAIN] = 200e-6, [CIRCUIT_MULTISTAGE_AMP] = 200e-6, [CIRCUIT_DIFFERENTIAL_PAIR] = 200e-6,
    [CIRCUIT_CURRENT_MIRROR] = 1e-3, [CIRCUIT_PUSH_PULL] = 200e-6, [CIRCUIT_CMOS_INVERTER] = 200e-6,
    [CIRCUIT_INTEGRATOR] = 2e-3, [CIRCUIT_DIFFERENTIATOR] = 2e-3, [CIRCUIT_SUMMING_AMP] = 1e-3,
    [CIRCUIT_COMPARATOR] = 2e-3, [CIRCUIT_FULLWAVE_BRIDGE] = 5e-3, [CIRCUIT_CENTERTAP_RECT] = 5e-3,
    [CIRCUIT_AC_DC_SUPPLY] = 5e-3, [CIRCUIT_AC_DC_AMERICAN] = 5e-3, [CIRCUIT_DIFFERENCE_AMP] = 200e-6,
    [CIRCUIT_TRANSIMPEDANCE] = 1e-3, [CIRCUIT_INSTR_AMP] = 200e-6, [CIRCUIT_SALLEN_KEY_LP] = 200e-6,
    [CIRCUIT_BANDPASS_ACTIVE] = 200e-6, [CIRCUIT_NOTCH_FILTER] = 5e-3, [CIRCUIT_WIEN_OSCILLATOR] = 500e-6,
    [CIRCUIT_CURRENT_SOURCE] = 1e-3, [CIRCUIT_WINDOW_COMP] = 1e-3, [CIRCUIT_HYSTERESIS_COMP] = 2e-3,
    [CIRCUIT_ZENER_REF] = 1e-3, [CIRCUIT_PRECISION_RECT] = 2e-3, [CIRCUIT_7805_REG] = 1e-3,
    [CIRCUIT_LM317_REG] = 1e-3, [CIRCUIT_TL431_REF] = 1e-3, [CIRCUIT_SERIES_RLC] = 2e-3,
    [CIRCUIT_PARALLEL_RLC] = 2e-3, [CIRCUIT_WHEATSTONE] = 1e-3, [CIRCUIT_PEAK_DETECTOR] = 50e-3,
    [CIRCUIT_CLAMPER] = 50e-3, [CIRCUIT_PHASE_SHIFT_OSC] = 50e-6,
    [CIRCUIT_RC_BANDPASS] = 200e-6, [CIRCUIT_LC_LOWPASS] = 200e-6, [CIRCUIT_ZENER_CLIPPER] = 50e-3,
    [CIRCUIT_VOLTAGE_DOUBLER] = 50e-3, [CIRCUIT_RELAXATION_OSC] = 1e-3, [CIRCUIT_HALFWAVE_FILTERED] = 50e-3,
    [CIRCUIT_HV_345_LINE] = 5e-3, [CIRCUIT_HV_138_LINE_VAR] = 5e-3, [CIRCUIT_MV_FEEDER] = 5e-3, [CIRCUIT_POLE_XFMR] = 5e-3,
    [CIRCUIT_GEN_GSU] = 5e-3, [CIRCUIT_GRID_CHAIN] = 5e-3, [CIRCUIT_FERRANTI_LINE] = 5e-3,
    [CIRCUIT_TESLA_COIL] = 10e-6, [CIRCUIT_TESLA_COIL_BIG] = 10e-6, [CIRCUIT_TESLA_COIL_DETUNED] = 10e-6,
    [CIRCUIT_LINE_MODEL_LADDER] = 5e-3, [CIRCUIT_DC_LINE_DROP] = 1e-3,
    [CIRCUIT_PC_OVERCURRENT] = 10e-3, [CIRCUIT_PC_DIFFERENTIAL] = 20e-3, [CIRCUIT_PC_DISTANCE] = 20e-3, [CIRCUIT_PC_BREAKER_FAIL] = 100e-3,
    [CIRCUIT_SIL_LOADING] = 5e-3, [CIRCUIT_SERIES_COMP] = 5e-3, [CIRCUIT_HV_765_LINE] = 5e-3,
    [CIRCUIT_3PH_Y_BALANCED] = 5e-3, [CIRCUIT_3PH_UNBALANCED] = 5e-3, [CIRCUIT_3PH_345_LINE] = 5e-3, [CIRCUIT_3PH_RECTIFIER] = 5e-3,
    [CIRCUIT_SCHMITT_BISTABLE] = 2e-3, [CIRCUIT_TRI_SQUARE_GEN] = 100e-6, [CIRCUIT_FUNCTION_GEN] = 100e-6, [CIRCUIT_COLPITTS] = 500e-9, [CIRCUIT_RING_OSC] = 2e-6,
    [CIRCUIT_HARTLEY] = 500e-9, [CIRCUIT_CLAPP] = 100e-9,
    [CIRCUIT_THEVENIN] = 1e-3, [CIRCUIT_SUPERPOSITION] = 1e-3, [CIRCUIT_RC_STEP] = 1e-3, [CIRCUIT_RL_STEP] = 100e-6, [CIRCUIT_RLC_RING] = 50e-6, [CIRCUIT_RLC_DAMPING] = 100e-6, [CIRCUIT_OPAMP_SAT] = 200e-6,
    [CIRCUIT_SINGLE_TUNED_AMP] = 5e-6, [CIRCUIT_COMMON_BASE] = 20e-6, [CIRCUIT_DARLINGTON] = 200e-6, [CIRCUIT_SR_LATCH] = 200e-6, [CIRCUIT_POWER_PLANT] = 5e-3, [CIRCUIT_SUBSTATION] = 5e-3,
    [CIRCUIT_IO_PUSH_PULL] = 200e-9, [CIRCUIT_IO_OPEN_DRAIN] = 1e-6, [CIRCUIT_IO_OPEN_COLLECTOR] = 2e-6, [CIRCUIT_IO_I2C_BUS] = 10e-6,
    [CIRCUIT_IO_I2C_LEVEL] = 2e-6, [CIRCUIT_IO_INPUT_DEBOUNCE] = 5e-3, [CIRCUIT_IO_LOW_SIDE] = 500e-6, [CIRCUIT_IO_HIGH_SIDE] = 500e-6,
    [CIRCUIT_IO_SPI] = 50e-9, [CIRCUIT_IO_UART] = 100e-6, [CIRCUIT_IO_RS485] = 500e-9, [CIRCUIT_IO_SPMI] = 50e-9,
    [CIRCUIT_TX_69KV] = 5e-3, [CIRCUIT_TX_LADDER] = 5e-3, [CIRCUIT_TX_WIND] = 5e-3, [CIRCUIT_TX_PLANT] = 5e-3,
    [CIRCUIT_RES_SERVICE] = 5e-3, [CIRCUIT_RES_BRANCH] = 5e-3, [CIRCUIT_RES_ACSTART] = 20e-3, [CIRCUIT_RES_SOLAR] = 5e-3,
    [CIRCUIT_COM_480Y] = 5e-3, [CIRCUIT_COM_208Y] = 5e-3, [CIRCUIT_COM_PFC] = 5e-3, [CIRCUIT_COM_ATS] = 20e-3,
    [CIRCUIT_GS_N1] = 5e-3, [CIRCUIT_GS_IBR] = 50e-3, [CIRCUIT_GS_BOLD] = 5e-3, [CIRCUIT_GS_DERATE] = 5e-3,
    [CIRCUIT_GS_FACRATE] = 5e-3, [CIRCUIT_GS_KRON] = 5e-3, [CIRCUIT_GS_RX] = 5e-3, [CIRCUIT_GS_GOVERNOR] = 0.5,
    [CIRCUIT_GS_PIDS] = 1.0,
    [CIRCUIT_MOS_IDVGS] = 1e-3, [CIRCUIT_MOS_IDVDS] = 1e-3,
    [CIRCUIT_MOS_TUNED] = 2e-6, [CIRCUIT_MOS_CG] = 20e-6, [CIRCUIT_MOS_CASCODE] = 20e-6,
    [CIRCUIT_MOS_DIFF] = 200e-6, [CIRCUIT_MOS_MIRROR] = 1e-3, [CIRCUIT_CMOS_INV] = 200e-6,
    [CIRCUIT_CMOS_NAND] = 500e-6, [CIRCUIT_CMOS_TGATE] = 200e-6,
    [CIRCUIT_XY_LISSAJOUS] = 200e-6, [CIRCUIT_XY_PLOTTER] = 1e-3,
    [CIRCUIT_HW_CCM_DCM] = 5e-6,
    [CIRCUIT_HW_BUCK] = 5e-6, [CIRCUIT_HW_BOOST] = 5e-6, [CIRCUIT_HW_BUCKBOOST] = 5e-6, [CIRCUIT_HW_CUK] = 5e-6,
    [CIRCUIT_HW_INTERLEAVED] = 5e-6, [CIRCUIT_HW_PDN] = 20e-6, [CIRCUIT_HW_CAPS] = 50e-6,
    [CIRCUIT_HW_MATCH] = 500e-9, [CIRCUIT_HW_REFLECT] = 500e-9, [CIRCUIT_HW_LOOP] = 100e-6,
    [CIRCUIT_ID_SOURCE] = 1e-3, [CIRCUIT_ID_DIODE] = 200e-6, [CIRCUIT_ID_CAP] = 10e-6,
    [CIRCUIT_ID_IND] = 200e-6, [CIRCUIT_ID_OPAMP] = 2e-6, [CIRCUIT_ID_BJT] = 1e-3, [CIRCUIT_ID_MOSFET] = 1e-3,
    [CIRCUIT_ID_OPAMP_ERR] = 1e-3, [CIRCUIT_PARTS_MOSFET] = 1e-3, [CIRCUIT_CAP_DCBIAS] = 10e-6, [CIRCUIT_NE555_ASTABLE] = 100e-6, [CIRCUIT_PIERCE] = 5e-6,
    [CIRCUIT_IV_PROBE_COMP] = 200e-6, [CIRCUIT_IV_PROBE_LOADING] = 200e-9,
    [CIRCUIT_IV_GROUND_LEAD] = 20e-9, [CIRCUIT_IV_SCOPE_INPUT_Z] = 20e-9,
    [CIRCUIT_IV_AC_COUPLING] = 2e-6, [CIRCUIT_IV_SHUNT_SENSE] = 1e-3, [CIRCUIT_IV_KELVIN] = 1e-3,
    [CIRCUIT_BMI_ELOAD_CC] = 1e-3, [CIRCUIT_BMI_ELOAD_CR] = 1e-3, [CIRCUIT_BMI_ELOAD_CV] = 1e-3,
    [CIRCUIT_BMI_THERMAL_CUTOUT] = 1e-3, [CIRCUIT_BMI_SUPERCAP] = 0.5,
    [CIRCUIT_BMI_CHARGER_CC] = 1e-3, [CIRCUIT_BMI_CHARGER_CV] = 1e-3, [CIRCUIT_BMI_INSTRUMENT] = 1e-3,
    [CIRCUIT_MCU_BLINK] = 2e-3,     /* ten divisions is 20 ms: two cycles of the 100 Hz default */
    [CIRCUIT_BMI_CC_OUTPUT] = 1e-3, [CIRCUIT_BMI_OCP] = 1e-3, [CIRCUIT_BMI_RAIL] = 2e-5,
    [CIRCUIT_IV_BUCK_NODES] = 2e-6,
    [CIRCUIT_IV_LDO_VS_BUCK] = 2e-6, [CIRCUIT_IV_BOOTSTRAP] = 2e-6,
    [CIRCUIT_IV_TERMINATION] = 5e-9, [CIRCUIT_IV_PULLUP_SIZING] = 5e-6,
    [CIRCUIT_IV_GROUND_BOUNCE] = 5e-9, [CIRCUIT_IV_CROSSTALK] = 5e-9, [CIRCUIT_IV_ESD_CLAMP] = 1e-3,
    [CIRCUIT_IV_CAP_ENERGY] = 5e-3, [CIRCUIT_IV_MILLER] = 200e-9,
    [CIRCUIT_IV_SWITCH_CHOICE] = 1e-3, [CIRCUIT_IV_INRUSH] = 5e-3, [CIRCUIT_TLINE_REAL] = 20e-9,
    [CIRCUIT_SEVENSEG_TEST] = 1e-3, [CIRCUIT_WIRELESS_LINK] = 200e-6, [CIRCUIT_BCD_COUNTER] = 0.1, [CIRCUIT_DIGITAL_CLOCK] = 1.0, [CIRCUIT_HEX_COUNTER] = 0.2,
};

// Scope volts/div preset (0 = leave as is)
static const double template_volt_div[CIRCUIT_TYPE_COUNT] = {
    [CIRCUIT_RC_LOWPASS] = 0.5, [CIRCUIT_RC_HIGHPASS] = 0.5, [CIRCUIT_RL_LOWPASS] = 0.5, [CIRCUIT_RL_HIGHPASS] = 0.5,
    [CIRCUIT_SALLEN_KEY_LP] = 0.5, [CIRCUIT_BANDPASS_ACTIVE] = 0.5, [CIRCUIT_NOTCH_FILTER] = 0.5,
    [CIRCUIT_VOLTAGE_FOLLOWER] = 0.5, [CIRCUIT_INVERTING_AMP] = 2.0, [CIRCUIT_NONINVERTING_AMP] = 2.0,
    [CIRCUIT_DIFFERENTIATOR] = 0.5, [CIRCUIT_INSTR_AMP] = 1.0, [CIRCUIT_DIFFERENCE_AMP] = 0.5,
    [CIRCUIT_PRECISION_RECT] = 0.5, [CIRCUIT_PEAK_DETECTOR] = 2.0, [CIRCUIT_CLAMPER] = 5.0,
    [CIRCUIT_COMPARATOR] = 5.0, [CIRCUIT_HYSTERESIS_COMP] = 5.0, [CIRCUIT_WIEN_OSCILLATOR] = 5.0,
    [CIRCUIT_PHASE_SHIFT_OSC] = 2.0, [CIRCUIT_CMOS_INVERTER] = 2.0, [CIRCUIT_SERIES_RLC] = 2.0,
    [CIRCUIT_PARALLEL_RLC] = 2.0, [CIRCUIT_FULLWAVE_BRIDGE] = 5.0, [CIRCUIT_AC_DC_SUPPLY] = 5.0,
    [CIRCUIT_AC_DC_AMERICAN] = 5.0, [CIRCUIT_CENTERTAP_RECT] = 2.0, [CIRCUIT_HALFWAVE_RECT] = 2.0,
    [CIRCUIT_RC_BANDPASS] = 0.5, [CIRCUIT_LC_LOWPASS] = 0.5, [CIRCUIT_ZENER_CLIPPER] = 5.0,
    [CIRCUIT_VOLTAGE_DOUBLER] = 5.0, [CIRCUIT_RELAXATION_OSC] = 5.0, [CIRCUIT_HALFWAVE_FILTERED] = 5.0,
    [CIRCUIT_HV_345_LINE] = 100e3, [CIRCUIT_HV_138_LINE_VAR] = 50e3, [CIRCUIT_MV_FEEDER] = 5e3, [CIRCUIT_POLE_XFMR] = 100.0,
    [CIRCUIT_GEN_GSU] = 100e3, [CIRCUIT_GRID_CHAIN] = 100.0, [CIRCUIT_FERRANTI_LINE] = 100e3,
    [CIRCUIT_TESLA_COIL] = 50e3, [CIRCUIT_TESLA_COIL_BIG] = 50e3, [CIRCUIT_TESLA_COIL_DETUNED] = 50e3,
    [CIRCUIT_LINE_MODEL_LADDER] = 50e3, [CIRCUIT_DC_LINE_DROP] = 5.0,
    [CIRCUIT_PC_OVERCURRENT] = 5.0, [CIRCUIT_PC_DIFFERENTIAL] = 5.0, [CIRCUIT_PC_DISTANCE] = 5.0, [CIRCUIT_PC_BREAKER_FAIL] = 2.0,
    [CIRCUIT_SIL_LOADING] = 100e3, [CIRCUIT_SERIES_COMP] = 100e3, [CIRCUIT_HV_765_LINE] = 200e3,
    [CIRCUIT_3PH_Y_BALANCED] = 100.0, [CIRCUIT_3PH_UNBALANCED] = 100.0, [CIRCUIT_3PH_345_LINE] = 100e3, [CIRCUIT_3PH_RECTIFIER] = 50.0,
    [CIRCUIT_SCHMITT_BISTABLE] = 5.0, [CIRCUIT_TRI_SQUARE_GEN] = 5.0, [CIRCUIT_FUNCTION_GEN] = 2.0, [CIRCUIT_COLPITTS] = 10.0, [CIRCUIT_RING_OSC] = 2.0,
    [CIRCUIT_HARTLEY] = 10.0, [CIRCUIT_CLAPP] = 5.0,
    [CIRCUIT_THEVENIN] = 2.0, [CIRCUIT_SUPERPOSITION] = 2.0, [CIRCUIT_RC_STEP] = 2.0, [CIRCUIT_RL_STEP] = 2.0, [CIRCUIT_RLC_RING] = 5.0, [CIRCUIT_RLC_DAMPING] = 5.0, [CIRCUIT_OPAMP_SAT] = 5.0,
    [CIRCUIT_SINGLE_TUNED_AMP] = 2.0, [CIRCUIT_COMMON_BASE] = 1.0, [CIRCUIT_DARLINGTON] = 2.0, [CIRCUIT_SR_LATCH] = 2.0, [CIRCUIT_POWER_PLANT] = 100e3, [CIRCUIT_SUBSTATION] = 50e3,
    [CIRCUIT_IO_PUSH_PULL] = 1.0, [CIRCUIT_IO_OPEN_DRAIN] = 1.0, [CIRCUIT_IO_OPEN_COLLECTOR] = 2.0, [CIRCUIT_IO_I2C_BUS] = 1.0,
    [CIRCUIT_IO_I2C_LEVEL] = 2.0, [CIRCUIT_IO_INPUT_DEBOUNCE] = 1.0, [CIRCUIT_IO_LOW_SIDE] = 5.0, [CIRCUIT_IO_HIGH_SIDE] = 5,
    [CIRCUIT_IO_SPI] = 1.0, [CIRCUIT_IO_UART] = 1.0, [CIRCUIT_IO_RS485] = 2.0, [CIRCUIT_IO_SPMI] = 0.5,
    [CIRCUIT_TX_69KV] = 20e3, [CIRCUIT_TX_LADDER] = 100e3, [CIRCUIT_TX_WIND] = 100e3, [CIRCUIT_TX_PLANT] = 5e3,
    [CIRCUIT_RES_SERVICE] = 100.0, [CIRCUIT_RES_BRANCH] = 50.0, [CIRCUIT_RES_ACSTART] = 200.0, [CIRCUIT_RES_SOLAR] = 100.0,
    [CIRCUIT_COM_480Y] = 100.0, [CIRCUIT_COM_208Y] = 50.0, [CIRCUIT_COM_PFC] = 5.0, [CIRCUIT_COM_ATS] = 100.0,
    [CIRCUIT_GS_N1] = 100e3, [CIRCUIT_GS_IBR] = 100e3, [CIRCUIT_GS_BOLD] = 100e3, [CIRCUIT_GS_DERATE] = 5e3,
    [CIRCUIT_GS_FACRATE] = 50e3, [CIRCUIT_GS_KRON] = 50.0, [CIRCUIT_GS_RX] = 50.0, [CIRCUIT_GS_GOVERNOR] = 0.1,
    [CIRCUIT_GS_PIDS] = 5,
    [CIRCUIT_MOS_IDVGS] = 0.1, [CIRCUIT_MOS_IDVDS] = 0.1,
    [CIRCUIT_MOS_TUNED] = 2.0, [CIRCUIT_MOS_CG] = 1.0, [CIRCUIT_MOS_CASCODE] = 1.0,
    [CIRCUIT_MOS_DIFF] = 5.0, [CIRCUIT_MOS_MIRROR] = 5.0, [CIRCUIT_CMOS_INV] = 2.0,
    [CIRCUIT_CMOS_NAND] = 2.0, [CIRCUIT_CMOS_TGATE] = 2.0,
    [CIRCUIT_XY_LISSAJOUS] = 2.0, [CIRCUIT_XY_PLOTTER] = 2.0,
    [CIRCUIT_HW_BUCK] = 2.0, [CIRCUIT_HW_BOOST] = 5.0, [CIRCUIT_HW_BUCKBOOST] = 5.0, [CIRCUIT_HW_CUK] = 10,
    [CIRCUIT_HW_INTERLEAVED] = 2.0, [CIRCUIT_HW_PDN] = 0.5, [CIRCUIT_HW_CAPS] = 1.0,
    [CIRCUIT_HW_MATCH] = 0.5, [CIRCUIT_HW_REFLECT] = 2, [CIRCUIT_HW_LOOP] = 5,
    [CIRCUIT_ID_SOURCE] = 2, [CIRCUIT_ID_DIODE] = 0.2, [CIRCUIT_ID_CAP] = 0.1,
    [CIRCUIT_ID_IND] = 5, [CIRCUIT_ID_OPAMP] = 0.5, [CIRCUIT_ID_BJT] = 2.0, [CIRCUIT_ID_MOSFET] = 2.0,
    [CIRCUIT_ID_OPAMP_ERR] = 0.5, [CIRCUIT_PARTS_MOSFET] = 0.1, [CIRCUIT_CAP_DCBIAS] = 0.05, [CIRCUIT_NE555_ASTABLE] = 1.0, [CIRCUIT_PIERCE] = 5.0,
    [CIRCUIT_IV_PROBE_COMP] = 0.2, [CIRCUIT_IV_PROBE_LOADING] = 1.0,
    [CIRCUIT_IV_GROUND_LEAD] = 1.0, [CIRCUIT_IV_SCOPE_INPUT_Z] = 0.5,
    [CIRCUIT_IV_AC_COUPLING] = 0.05, [CIRCUIT_IV_SHUNT_SENSE] = 0.5, [CIRCUIT_IV_KELVIN] = 0.05,
    [CIRCUIT_BMI_ELOAD_CC] = 2.0, [CIRCUIT_BMI_ELOAD_CR] = 0.5, [CIRCUIT_BMI_ELOAD_CV] = 1.0,
    [CIRCUIT_BMI_THERMAL_CUTOUT] = 5.0, [CIRCUIT_BMI_SUPERCAP] = 2.0,
    [CIRCUIT_BMI_CHARGER_CC] = 5.0, [CIRCUIT_BMI_CHARGER_CV] = 5.0, [CIRCUIT_BMI_INSTRUMENT] = 1.0,
    [CIRCUIT_MCU_BLINK] = 2.0,       /* 0 to 4.9 V: the pin, full scale */
    [CIRCUIT_BMI_CC_OUTPUT] = 0.5, [CIRCUIT_BMI_OCP] = 2.0, [CIRCUIT_BMI_RAIL] = 2.0,
    [CIRCUIT_IV_BUCK_NODES] = 2.0,
    [CIRCUIT_IV_LDO_VS_BUCK] = 2.0, [CIRCUIT_IV_BOOTSTRAP] = 10,
    [CIRCUIT_IV_TERMINATION] = 2, [CIRCUIT_IV_PULLUP_SIZING] = 1.0,
    [CIRCUIT_IV_GROUND_BOUNCE] = 0.5, [CIRCUIT_IV_CROSSTALK] = 0.5, [CIRCUIT_IV_ESD_CLAMP] = 1.0,
    [CIRCUIT_IV_CAP_ENERGY] = 2.0, [CIRCUIT_IV_MILLER] = 0.5,
    [CIRCUIT_IV_SWITCH_CHOICE] = 2.0, [CIRCUIT_IV_INRUSH] = 5, [CIRCUIT_TLINE_REAL] = 0.5,
    [CIRCUIT_SEVENSEG_TEST] = 1.0, [CIRCUIT_WIRELESS_LINK] = 0.5, [CIRCUIT_BCD_COUNTER] = 2.0, [CIRCUIT_DIGITAL_CLOCK] = 2.0, [CIRCUIT_HEX_COUNTER] = 2.0,
};

// Demonstration contract per template (see DemoKind in circuits.h)
static const TemplateDemo template_demo[CIRCUIT_TYPE_COUNT] = {
    [CIRCUIT_RC_LOWPASS]       = { DEMO_LOWPASS, 1591.5 },
    [CIRCUIT_RC_HIGHPASS]      = { DEMO_HIGHPASS, 1591.5 },
    [CIRCUIT_RL_LOWPASS]       = { DEMO_LOWPASS, 1591.5 },
    [CIRCUIT_RL_HIGHPASS]      = { DEMO_HIGHPASS, 1591.5 },
    [CIRCUIT_VOLTAGE_DIVIDER]  = { DEMO_DC, 0 },
    [CIRCUIT_INVERTING_AMP]    = { DEMO_WAVEFORM, 1000 },
    [CIRCUIT_NONINVERTING_AMP] = { DEMO_WAVEFORM, 1000 },
    [CIRCUIT_VOLTAGE_FOLLOWER] = { DEMO_WAVEFORM, 1000 },
    [CIRCUIT_HALFWAVE_RECT]    = { DEMO_WAVEFORM, 60 },
    [CIRCUIT_LED_WITH_RESISTOR]= { DEMO_DC, 0 },
    [CIRCUIT_COMMON_EMITTER]   = { DEMO_WAVEFORM, 1000 },
    [CIRCUIT_COMMON_SOURCE]    = { DEMO_WAVEFORM, 1000 },
    [CIRCUIT_COMMON_DRAIN]     = { DEMO_WAVEFORM, 1000 },
    [CIRCUIT_MULTISTAGE_AMP]   = { DEMO_WAVEFORM, 1000 },
    [CIRCUIT_DIFFERENTIAL_PAIR]= { DEMO_WAVEFORM, 1000 },
    [CIRCUIT_CURRENT_MIRROR]   = { DEMO_DC, 0 },
    [CIRCUIT_PUSH_PULL]        = { DEMO_WAVEFORM, 1000 },
    [CIRCUIT_CMOS_INVERTER]    = { DEMO_SWITCH, 1000 },
    [CIRCUIT_INTEGRATOR]       = { DEMO_WAVEFORM, 100 },
    [CIRCUIT_DIFFERENTIATOR]   = { DEMO_WAVEFORM, 100 },
    [CIRCUIT_SUMMING_AMP]      = { DEMO_DC, 0 },
    [CIRCUIT_COMPARATOR]       = { DEMO_SWITCH, 100 },
    [CIRCUIT_FULLWAVE_BRIDGE]  = { DEMO_WAVEFORM, 60 },
    [CIRCUIT_CENTERTAP_RECT]   = { DEMO_DC, 0 },
    [CIRCUIT_AC_DC_SUPPLY]     = { DEMO_WAVEFORM, 60 },
    [CIRCUIT_AC_DC_AMERICAN]   = { DEMO_WAVEFORM, 60 },
    [CIRCUIT_DIFFERENCE_AMP]   = { DEMO_WAVEFORM, 1000 },
    [CIRCUIT_TRANSIMPEDANCE]   = { DEMO_DC, 0 },
    [CIRCUIT_INSTR_AMP]        = { DEMO_WAVEFORM, 1000 },
    [CIRCUIT_SALLEN_KEY_LP]    = { DEMO_LOWPASS, 1591.5 },
    [CIRCUIT_BANDPASS_ACTIVE]  = { DEMO_BANDPASS, 1591.5 },
    [CIRCUIT_NOTCH_FILTER]     = { DEMO_NOTCH, 60 },
    [CIRCUIT_WIEN_OSCILLATOR]  = { DEMO_OSC, 1591.5 },
    [CIRCUIT_CURRENT_SOURCE]   = { DEMO_DC, 0 },
    [CIRCUIT_WINDOW_COMP]      = { DEMO_DC, 0 },
    [CIRCUIT_HYSTERESIS_COMP]  = { DEMO_SWITCH, 100 },
    [CIRCUIT_ZENER_REF]        = { DEMO_DC, 0 },
    [CIRCUIT_PRECISION_RECT]   = { DEMO_WAVEFORM, 100 },
    [CIRCUIT_7805_REG]         = { DEMO_DC, 0 },
    [CIRCUIT_LM317_REG]        = { DEMO_DC, 0 },
    [CIRCUIT_TL431_REF]        = { DEMO_DC, 0 },
    [CIRCUIT_SERIES_RLC]       = { DEMO_BANDPASS, 159.15 },
    [CIRCUIT_PARALLEL_RLC]     = { DEMO_BANDPASS, 159.15 },
    [CIRCUIT_WHEATSTONE]       = { DEMO_DC, 0 },
    [CIRCUIT_PEAK_DETECTOR]    = { DEMO_ENVELOPE, 1000 },
    [CIRCUIT_CLAMPER]          = { DEMO_ENVELOPE, 1000 },
    [CIRCUIT_PHASE_SHIFT_OSC]  = { DEMO_OSC, 6497 },
    [CIRCUIT_RC_BANDPASS]      = { DEMO_BANDPASS, 1600 },
    [CIRCUIT_LC_LOWPASS]       = { DEMO_LOWPASS, 1591.5 },
    [CIRCUIT_ZENER_CLIPPER]    = { DEMO_LIMITER, 1000 },
    [CIRCUIT_VOLTAGE_DOUBLER]  = { DEMO_ENVELOPE, 1000 },
    [CIRCUIT_RELAXATION_OSC]   = { DEMO_OSC, 455 },
    [CIRCUIT_HALFWAVE_FILTERED]= { DEMO_ENVELOPE, 60 },
    [CIRCUIT_HV_345_LINE]      = { DEMO_WAVEFORM, 60 },
    [CIRCUIT_HV_138_LINE_VAR]  = { DEMO_WAVEFORM, 60 },
    [CIRCUIT_MV_FEEDER]        = { DEMO_WAVEFORM, 60 },
    [CIRCUIT_POLE_XFMR]        = { DEMO_WAVEFORM, 60 },
    [CIRCUIT_GEN_GSU]          = { DEMO_WAVEFORM, 60 },
    [CIRCUIT_GRID_CHAIN]       = { DEMO_WAVEFORM, 60 },
    [CIRCUIT_FERRANTI_LINE]    = { DEMO_WAVEFORM, 60 },
    [CIRCUIT_TESLA_COIL]       = { DEMO_OSC, 186e3 },
    [CIRCUIT_TESLA_COIL_BIG]   = { DEMO_OSC, 152e3 },
    [CIRCUIT_TESLA_COIL_DETUNED] = { DEMO_OSC, 152e3 },
    [CIRCUIT_LINE_MODEL_LADDER] = { DEMO_WAVEFORM, 60 },
    [CIRCUIT_DC_LINE_DROP]     = { DEMO_DC, 0 },
    [CIRCUIT_PC_OVERCURRENT]   = { DEMO_SWITCH, 30 },   // run 6/f = 200 ms: window 100-200 ms sees TRIP drop at 100 ms
    [CIRCUIT_PC_DIFFERENTIAL]  = { DEMO_SWITCH, 20 },   // 300 ms: window 150-300 sees the release after the 100-160 ms fault
    [CIRCUIT_PC_DISTANCE]      = { DEMO_SWITCH, 20 },
    [CIRCUIT_PC_BREAKER_FAIL]  = { DEMO_SWITCH, 5 },    // 1.2 s: BFT pulses at 200-350 ms and 800-950 ms
    [CIRCUIT_SIL_LOADING]      = { DEMO_WAVEFORM, 60 },
    [CIRCUIT_SERIES_COMP]      = { DEMO_WAVEFORM, 60 },
    [CIRCUIT_HV_765_LINE]      = { DEMO_WAVEFORM, 60 },
    [CIRCUIT_3PH_Y_BALANCED]   = { DEMO_WAVEFORM, 60 },
    [CIRCUIT_3PH_UNBALANCED]   = { DEMO_WAVEFORM, 60 },
    [CIRCUIT_3PH_345_LINE]     = { DEMO_WAVEFORM, 60 },
    [CIRCUIT_3PH_RECTIFIER]    = { DEMO_WAVEFORM, 60 },
    [CIRCUIT_SCHMITT_BISTABLE] = { DEMO_SWITCH, 100 },
    [CIRCUIT_TRI_SQUARE_GEN]   = { DEMO_OSC, 5000 },
    [CIRCUIT_FUNCTION_GEN]     = { DEMO_OSC, 5000 },
    [CIRCUIT_COLPITTS]         = { DEMO_OSC, 712e3 },
    [CIRCUIT_RING_OSC]         = { DEMO_OSC, 145e3 },
    [CIRCUIT_HARTLEY]          = { DEMO_OSC, 503292 },
    [CIRCUIT_CLAPP]            = { DEMO_OSC, 1743455 },
    [CIRCUIT_THEVENIN]         = { DEMO_DC, 0 },
    [CIRCUIT_SUPERPOSITION]    = { DEMO_DC, 0 },
    [CIRCUIT_RC_STEP]          = { DEMO_WAVEFORM, 100 },
    [CIRCUIT_RL_STEP]          = { DEMO_WAVEFORM, 1000 },
    [CIRCUIT_RLC_RING]         = { DEMO_WAVEFORM, 5030 },   // the ring frequency: 6 cycles of ringing in the demo window
    [CIRCUIT_RLC_DAMPING]      = { DEMO_WAVEFORM, 5030 },
    [CIRCUIT_OPAMP_SAT]        = { DEMO_WAVEFORM, 1000 },
    [CIRCUIT_SINGLE_TUNED_AMP] = { DEMO_BANDPASS, 100060 },
    [CIRCUIT_COMMON_BASE]      = { DEMO_WAVEFORM, 10000 },
    [CIRCUIT_DARLINGTON]       = { DEMO_WAVEFORM, 1000 },
    [CIRCUIT_SR_LATCH]         = { DEMO_SWITCH, 1000 },
    [CIRCUIT_POWER_PLANT]      = { DEMO_WAVEFORM, 60 },
    [CIRCUIT_SUBSTATION]       = { DEMO_WAVEFORM, 60 },
    [CIRCUIT_IO_PUSH_PULL]     = { DEMO_WAVEFORM, 1e6 },
    [CIRCUIT_IO_OPEN_DRAIN]    = { DEMO_WAVEFORM, 200e3 },
    [CIRCUIT_IO_OPEN_COLLECTOR]= { DEMO_WAVEFORM, 100e3 },
    [CIRCUIT_IO_I2C_BUS]       = { DEMO_WAVEFORM, 20e3 },
    [CIRCUIT_IO_I2C_LEVEL]     = { DEMO_WAVEFORM, 100e3 },
    [CIRCUIT_IO_INPUT_DEBOUNCE]= { DEMO_WAVEFORM, 50 },
    [CIRCUIT_IO_LOW_SIDE]      = { DEMO_WAVEFORM, 500 },
    [CIRCUIT_IO_HIGH_SIDE]     = { DEMO_WAVEFORM, 500 },
    [CIRCUIT_IO_SPI]           = { DEMO_WAVEFORM, 5e6 },
    [CIRCUIT_IO_UART]          = { DEMO_WAVEFORM, 4800 },
    [CIRCUIT_IO_RS485]         = { DEMO_WAVEFORM, 500e3 },
    [CIRCUIT_IO_SPMI]          = { DEMO_WAVEFORM, 2.5e6 },
    [CIRCUIT_TX_69KV]          = { DEMO_WAVEFORM, 60 },
    [CIRCUIT_TX_LADDER]        = { DEMO_WAVEFORM, 60 },
    [CIRCUIT_TX_WIND]          = { DEMO_WAVEFORM, 60 },
    [CIRCUIT_TX_PLANT]         = { DEMO_WAVEFORM, 60 },
    [CIRCUIT_RES_SERVICE]      = { DEMO_WAVEFORM, 60 },
    [CIRCUIT_RES_BRANCH]       = { DEMO_WAVEFORM, 60 },
    [CIRCUIT_RES_ACSTART]      = { DEMO_WAVEFORM, 60 },
    [CIRCUIT_RES_SOLAR]        = { DEMO_WAVEFORM, 60 },
    [CIRCUIT_COM_480Y]         = { DEMO_WAVEFORM, 60 },
    [CIRCUIT_COM_208Y]         = { DEMO_WAVEFORM, 60 },
    [CIRCUIT_COM_PFC]          = { DEMO_WAVEFORM, 60 },
    [CIRCUIT_COM_ATS]          = { DEMO_WAVEFORM, 60 },
    [CIRCUIT_GS_N1]            = { DEMO_WAVEFORM, 60 },
    [CIRCUIT_GS_IBR]           = { DEMO_WAVEFORM, 60 },
    [CIRCUIT_GS_BOLD]          = { DEMO_WAVEFORM, 60 },
    [CIRCUIT_GS_DERATE]        = { DEMO_WAVEFORM, 60 },
    [CIRCUIT_GS_FACRATE]       = { DEMO_WAVEFORM, 60 },
    [CIRCUIT_GS_KRON]          = { DEMO_WAVEFORM, 60 },
    [CIRCUIT_GS_RX]            = { DEMO_WAVEFORM, 60 },
    [CIRCUIT_GS_GOVERNOR]      = { DEMO_WAVEFORM, 0.5 },
    [CIRCUIT_GS_PIDS]          = { DEMO_WAVEFORM, 0.2 },
    [CIRCUIT_MOS_IDVGS]        = { DEMO_WAVEFORM, 100 },
    [CIRCUIT_MOS_IDVDS]        = { DEMO_WAVEFORM, 100 },
    [CIRCUIT_MOS_TUNED]        = { DEMO_BANDPASS, 100e3 },
    [CIRCUIT_MOS_CG]           = { DEMO_WAVEFORM, 10e3 },
    [CIRCUIT_MOS_CASCODE]      = { DEMO_WAVEFORM, 10e3 },
    [CIRCUIT_MOS_DIFF]         = { DEMO_WAVEFORM, 1000 },
    [CIRCUIT_MOS_MIRROR]       = { DEMO_DC, 0 },
    [CIRCUIT_CMOS_INV]         = { DEMO_WAVEFORM, 1000 },
    [CIRCUIT_CMOS_NAND]        = { DEMO_WAVEFORM, 500 },
    [CIRCUIT_CMOS_TGATE]       = { DEMO_WAVEFORM, 1000 },
    [CIRCUIT_XY_LISSAJOUS]     = { DEMO_WAVEFORM, 1000 },
    [CIRCUIT_XY_PLOTTER]       = { DEMO_WAVEFORM, 100 },
    [CIRCUIT_HW_BUCK]          = { DEMO_DC, 0 },
    [CIRCUIT_HW_CCM_DCM]       = { DEMO_DC, 0 },   /* both halves settle to a DC output */
    [CIRCUIT_HW_BOOST]         = { DEMO_DC, 0 },
    [CIRCUIT_HW_BUCKBOOST]     = { DEMO_DC, 0 },
    [CIRCUIT_HW_CUK]           = { DEMO_WAVEFORM, 100e3 },   // settles to the right mean but still ripples: see ROADMAP
    [CIRCUIT_HW_INTERLEAVED]   = { DEMO_DC, 0 },
    [CIRCUIT_HW_PDN]           = { DEMO_DC, 0 },
    [CIRCUIT_HW_CAPS]          = { DEMO_WAVEFORM, 5000 },
    [CIRCUIT_HW_MATCH]         = { DEMO_WAVEFORM, 1e6 },
    [CIRCUIT_HW_REFLECT]       = { DEMO_WAVEFORM, 250e3 },
    [CIRCUIT_HW_LOOP]          = { DEMO_WAVEFORM, 2e3 },
    [CIRCUIT_ID_SOURCE]        = { DEMO_DC, 0 },
    [CIRCUIT_ID_DIODE]         = { DEMO_WAVEFORM, 1e3 },
    [CIRCUIT_ID_CAP]           = { DEMO_WAVEFORM, 20e3 },   /* the ripple rides the 20 kHz square */
    [CIRCUIT_ID_IND]           = { DEMO_WAVEFORM, 1592 },   /* the ring, not the 125 Hz pulse rate */
    [CIRCUIT_ID_OPAMP]         = { DEMO_WAVEFORM, 100e3 },
    [CIRCUIT_ID_BJT]           = { DEMO_DC, 0 },
    [CIRCUIT_ID_MOSFET]        = { DEMO_DC, 0 },
    [CIRCUIT_ID_OPAMP_ERR]     = { DEMO_DC, 0 },
    [CIRCUIT_PARTS_MOSFET]     = { DEMO_DC, 0 },
    [CIRCUIT_CAP_DCBIAS]       = { DEMO_WAVEFORM, 20e3 },
    [CIRCUIT_NE555_ASTABLE]    = { DEMO_OSC, 4800 },
    [CIRCUIT_PIERCE]           = { DEMO_OSC, 100000 },
    [CIRCUIT_IV_PROBE_COMP]    = { DEMO_WAVEFORM, 1000 },
    [CIRCUIT_IV_PROBE_LOADING] = { DEMO_WAVEFORM, 1000000 },
    [CIRCUIT_IV_GROUND_LEAD]   = { DEMO_WAVEFORM, 8333333 },
    [CIRCUIT_IV_SCOPE_INPUT_Z] = { DEMO_WAVEFORM, 10000000 },
    [CIRCUIT_IV_AC_COUPLING]   = { DEMO_WAVEFORM, 100000 },
    [CIRCUIT_IV_SHUNT_SENSE]   = { DEMO_DC, 0 },
    [CIRCUIT_IV_KELVIN]        = { DEMO_DC, 0 },
    [CIRCUIT_BMI_ELOAD_CC]     = { DEMO_DC, 0 },
    [CIRCUIT_BMI_ELOAD_CR]     = { DEMO_DC, 0 },
    [CIRCUIT_BMI_ELOAD_CV]     = { DEMO_DC, 0 },
    [CIRCUIT_BMI_THERMAL_CUTOUT] = { DEMO_DC, 0 },
    [CIRCUIT_BMI_SUPERCAP]     = { DEMO_WAVEFORM, 0 },
    [CIRCUIT_BMI_CHARGER_CC]   = { DEMO_DC, 0 },
    [CIRCUIT_BMI_CHARGER_CV]   = { DEMO_DC, 0 },
    [CIRCUIT_BMI_INSTRUMENT]   = { DEMO_DC, 0 },
    [CIRCUIT_BMI_CC_OUTPUT]    = { DEMO_DC, 0 },
    [CIRCUIT_BMI_OCP]          = { DEMO_DC, 0 },
    [CIRCUIT_BATT_PACKS]       = { DEMO_DC, 0 },
    [CIRCUIT_BATT_CRATE]       = { DEMO_DC, 0 },
    [CIRCUIT_BATT_CHARGING]    = { DEMO_DC, 0 },
    [CIRCUIT_BATT_LEAD_STAGES] = { DEMO_DC, 0 },
    [CIRCUIT_BATT_CHEMISTRIES] = { DEMO_DC, 0 },
    [CIRCUIT_EE_STRAIN_BRIDGE] = { DEMO_DC, 0 },
    /* Both converters are bias networks with fixed codes: nothing moves, so DC is the contract. */
    [CIRCUIT_EE_EMITTER_FOLLOWER] = { DEMO_WAVEFORM, 1000.0 },
    [CIRCUIT_EE_MOS_CASCODE]   = { DEMO_DC, 0 },
    [CIRCUIT_EE_TC_CJC]        = { DEMO_DC, 0 },
    [CIRCUIT_EE_DAC_R2R]       = { DEMO_DC, 0 },
    [CIRCUIT_EE_DAC_STRING]    = { DEMO_DC, 0 },
    [CIRCUIT_MCU_BLINK]        = { DEMO_WAVEFORM, 0 },
    [CIRCUIT_BMI_RAIL]         = { DEMO_DC, 0 },
    [CIRCUIT_IV_BUCK_NODES]    = { DEMO_DC, 0 },
    [CIRCUIT_IV_LDO_VS_BUCK]   = { DEMO_DC, 0 },
    [CIRCUIT_IV_BOOTSTRAP]     = { DEMO_WAVEFORM, 100000 },
    [CIRCUIT_IV_TERMINATION]   = { DEMO_WAVEFORM, 25000000 },
    [CIRCUIT_IV_PULLUP_SIZING] = { DEMO_WAVEFORM, 25000 },
    [CIRCUIT_IV_GROUND_BOUNCE] = { DEMO_WAVEFORM, 20000000 },
    [CIRCUIT_IV_CROSSTALK]     = { DEMO_WAVEFORM, 20000000 },
    [CIRCUIT_IV_ESD_CLAMP]     = { DEMO_DC, 0 },
    [CIRCUIT_IV_CAP_ENERGY]    = { DEMO_DC, 0 },
    [CIRCUIT_IV_MILLER]        = { DEMO_WAVEFORM, 1000000 },
    [CIRCUIT_IV_SWITCH_CHOICE] = { DEMO_DC, 0 },
    [CIRCUIT_IV_INRUSH]        = { DEMO_DC, 0 },
    [CIRCUIT_TLINE_REAL]       = { DEMO_WAVEFORM, 12500000 },
    [CIRCUIT_SEVENSEG_TEST]    = { DEMO_DC, 0 },
    [CIRCUIT_WIRELESS_LINK]    = { DEMO_WAVEFORM, 1000 },
    [CIRCUIT_BCD_COUNTER]      = { DEMO_WAVEFORM, 2 },
    [CIRCUIT_DIGITAL_CLOCK]    = { DEMO_WAVEFORM, 1 },
    [CIRCUIT_HEX_COUNTER]      = { DEMO_WAVEFORM, 2 },
};

const TemplateDemo *circuit_template_demo(CircuitTemplateType type) {
    static const TemplateDemo none = { DEMO_NONE, 0 };
    if (type <= CIRCUIT_NONE || type >= CIRCUIT_TYPE_COUNT) return &none;
    return &template_demo[type];
}

// Amplifier stages whose input and output sit on different DC levels: stacked + fitted bands
// (each band centred on its own mean and scaled to its own swing) so a 10 mV input and a
// 250 mV output riding on 6 V are both readable.
static const int template_scope_flags[CIRCUIT_TYPE_COUNT] = {
    [CIRCUIT_BANDPASS_ACTIVE] = SCOPE_FLAG_STACK | SCOPE_FLAG_FIT,
    [CIRCUIT_AC_DC_SUPPLY] = SCOPE_FLAG_STACK | SCOPE_FLAG_FIT,
    [CIRCUIT_PARALLEL_RLC] = SCOPE_FLAG_STACK | SCOPE_FLAG_FIT,
    [CIRCUIT_PC_OVERCURRENT] = SCOPE_FLAG_STACK | SCOPE_FLAG_FIT,
    [CIRCUIT_COMMON_EMITTER] = SCOPE_FLAG_STACK | SCOPE_FLAG_FIT, [CIRCUIT_COMMON_SOURCE] = SCOPE_FLAG_STACK | SCOPE_FLAG_FIT,
    [CIRCUIT_COMMON_DRAIN] = SCOPE_FLAG_STACK | SCOPE_FLAG_FIT, [CIRCUIT_MULTISTAGE_AMP] = SCOPE_FLAG_STACK | SCOPE_FLAG_FIT,
    [CIRCUIT_DIFFERENTIAL_PAIR] = SCOPE_FLAG_STACK | SCOPE_FLAG_FIT, [CIRCUIT_SINGLE_TUNED_AMP] = SCOPE_FLAG_STACK | SCOPE_FLAG_FIT,
    [CIRCUIT_COMMON_BASE] = SCOPE_FLAG_STACK | SCOPE_FLAG_FIT, [CIRCUIT_DARLINGTON] = SCOPE_FLAG_STACK | SCOPE_FLAG_FIT,
    [CIRCUIT_IO_I2C_BUS] = SCOPE_FLAG_STACK, [CIRCUIT_IO_I2C_LEVEL] = SCOPE_FLAG_STACK, [CIRCUIT_IO_INPUT_DEBOUNCE] = SCOPE_FLAG_STACK,
    [CIRCUIT_IO_HIGH_SIDE] = SCOPE_FLAG_STACK, [CIRCUIT_IO_SPI] = SCOPE_FLAG_STACK, [CIRCUIT_IO_UART] = SCOPE_FLAG_STACK,
    [CIRCUIT_IO_RS485] = SCOPE_FLAG_STACK, [CIRCUIT_IO_SPMI] = SCOPE_FLAG_STACK,
    [CIRCUIT_TX_LADDER] = SCOPE_FLAG_STACK | SCOPE_FLAG_FIT, [CIRCUIT_TX_PLANT] = SCOPE_FLAG_STACK | SCOPE_FLAG_FIT,
    [CIRCUIT_TX_WIND] = SCOPE_FLAG_STACK | SCOPE_FLAG_FIT, [CIRCUIT_RES_SERVICE] = SCOPE_FLAG_STACK | SCOPE_FLAG_FIT,
    [CIRCUIT_RES_BRANCH] = SCOPE_FLAG_STACK, [CIRCUIT_RES_SOLAR] = SCOPE_FLAG_STACK,
    [CIRCUIT_RES_ACSTART] = SCOPE_FLAG_STACK | SCOPE_FLAG_FIT, [CIRCUIT_COM_PFC] = SCOPE_FLAG_STACK | SCOPE_FLAG_FIT,
    [CIRCUIT_COM_480Y] = SCOPE_FLAG_STACK, [CIRCUIT_COM_208Y] = SCOPE_FLAG_STACK, [CIRCUIT_COM_ATS] = SCOPE_FLAG_STACK,
    [CIRCUIT_GS_BOLD] = SCOPE_FLAG_STACK, [CIRCUIT_GS_KRON] = SCOPE_FLAG_STACK, [CIRCUIT_GS_RX] = SCOPE_FLAG_STACK,
    [CIRCUIT_GS_IBR] = SCOPE_FLAG_STACK, [CIRCUIT_GS_GOVERNOR] = SCOPE_FLAG_STACK | SCOPE_FLAG_FIT,
    [CIRCUIT_MOS_IDVGS] = SCOPE_FLAG_STACK | SCOPE_FLAG_FIT, [CIRCUIT_MOS_IDVDS] = SCOPE_FLAG_STACK | SCOPE_FLAG_FIT,
    [CIRCUIT_MOS_TUNED] = SCOPE_FLAG_STACK | SCOPE_FLAG_FIT, [CIRCUIT_MOS_CG] = SCOPE_FLAG_STACK | SCOPE_FLAG_FIT,
    [CIRCUIT_MOS_CASCODE] = SCOPE_FLAG_STACK | SCOPE_FLAG_FIT, [CIRCUIT_MOS_DIFF] = SCOPE_FLAG_STACK | SCOPE_FLAG_FIT,
    [CIRCUIT_CMOS_INV] = SCOPE_FLAG_STACK, [CIRCUIT_CMOS_NAND] = SCOPE_FLAG_STACK, [CIRCUIT_CMOS_TGATE] = SCOPE_FLAG_STACK,
    /* A converter's output ripple is what the circuit is about, and it is tens of millivolts on a
       rail of several volts: three hundredths of a division on one shared scale, which reads as
       "this buck has no ripple". Each channel gets its own fitted band, so the rail's ripple
       fills its band and the switching node keeps its own. --probe-audit's RIPPLE flag finds
       these: a trace on the screen whose every movement is thinner than a tenth of a division. */
    [CIRCUIT_HW_BUCK] = SCOPE_FLAG_STACK | SCOPE_FLAG_FIT,
    [CIRCUIT_HW_CCM_DCM] = SCOPE_FLAG_STACK | SCOPE_FLAG_FIT,
    [CIRCUIT_HW_BOOST] = SCOPE_FLAG_STACK | SCOPE_FLAG_FIT,
    [CIRCUIT_HW_BUCKBOOST] = SCOPE_FLAG_STACK | SCOPE_FLAG_FIT,
    [CIRCUIT_HW_CUK] = SCOPE_FLAG_STACK | SCOPE_FLAG_FIT,
    [CIRCUIT_HW_INTERLEAVED] = SCOPE_FLAG_STACK | SCOPE_FLAG_FIT,
    [CIRCUIT_CENTERTAP_RECT] = SCOPE_FLAG_STACK | SCOPE_FLAG_FIT,
    /* The bridge's real ripple, now that it is a bridge: 0.72 Vpp at 120 Hz on 10.4 V, which at a
       shared 5 V/div is a seventh of a division and reads as a flat line. The half-wave fault it
       had before rippled twice as much and so never needed this. */
    [CIRCUIT_FULLWAVE_BRIDGE] = SCOPE_FLAG_STACK | SCOPE_FLAG_FIT,
    [CIRCUIT_AC_DC_AMERICAN] = SCOPE_FLAG_STACK | SCOPE_FLAG_FIT,
    [CIRCUIT_GS_PIDS] = SCOPE_FLAG_STACK | SCOPE_FLAG_FIT,
    [CIRCUIT_MOS_MIRROR] = SCOPE_FLAG_STACK | SCOPE_FLAG_FIT,
    [CIRCUIT_HW_PDN] = SCOPE_FLAG_STACK | SCOPE_FLAG_FIT, [CIRCUIT_HW_CAPS] = SCOPE_FLAG_STACK | SCOPE_FLAG_FIT,
    [CIRCUIT_HW_MATCH] = SCOPE_FLAG_STACK | SCOPE_FLAG_FIT, [CIRCUIT_HW_REFLECT] = SCOPE_FLAG_STACK,
    [CIRCUIT_HW_LOOP] = SCOPE_FLAG_STACK,
    [CIRCUIT_ID_SOURCE] = SCOPE_FLAG_STACK, [CIRCUIT_ID_DIODE] = SCOPE_FLAG_STACK,
    [CIRCUIT_ID_CAP] = SCOPE_FLAG_STACK | SCOPE_FLAG_FIT, [CIRCUIT_ID_IND] = SCOPE_FLAG_STACK,
    [CIRCUIT_ID_OPAMP] = SCOPE_FLAG_STACK | SCOPE_FLAG_FIT,
    [CIRCUIT_ID_BJT] = SCOPE_FLAG_STACK | SCOPE_FLAG_FIT, [CIRCUIT_ID_MOSFET] = SCOPE_FLAG_STACK | SCOPE_FLAG_FIT,
    [CIRCUIT_ID_OPAMP_ERR] = SCOPE_FLAG_STACK | SCOPE_FLAG_FIT,
    [CIRCUIT_PARTS_MOSFET] = SCOPE_FLAG_STACK | SCOPE_FLAG_FIT,
    [CIRCUIT_CAP_DCBIAS] = SCOPE_FLAG_STACK | SCOPE_FLAG_FIT,
    [CIRCUIT_NE555_ASTABLE] = SCOPE_FLAG_STACK,
    [CIRCUIT_PIERCE] = SCOPE_FLAG_AC,
    [CIRCUIT_IV_PROBE_COMP] = SCOPE_FLAG_STACK,
    [CIRCUIT_IV_PROBE_LOADING] = SCOPE_FLAG_STACK,
    [CIRCUIT_IV_GROUND_LEAD] = SCOPE_FLAG_STACK,
    [CIRCUIT_IV_SCOPE_INPUT_Z] = SCOPE_FLAG_STACK,
    [CIRCUIT_IV_AC_COUPLING] = SCOPE_FLAG_STACK | SCOPE_FLAG_FIT,
    [CIRCUIT_IV_BUCK_NODES] = SCOPE_FLAG_STACK | SCOPE_FLAG_FIT,
    [CIRCUIT_IV_LDO_VS_BUCK] = SCOPE_FLAG_STACK | SCOPE_FLAG_FIT,
    [CIRCUIT_IV_BOOTSTRAP] = SCOPE_FLAG_STACK,
    [CIRCUIT_IV_TERMINATION] = SCOPE_FLAG_STACK,
    [CIRCUIT_IV_PULLUP_SIZING] = SCOPE_FLAG_STACK,
    [CIRCUIT_IV_GROUND_BOUNCE] = SCOPE_FLAG_STACK | SCOPE_FLAG_FIT,
    [CIRCUIT_IV_CROSSTALK] = SCOPE_FLAG_STACK | SCOPE_FLAG_FIT,
    [CIRCUIT_TESLA_COIL] = SCOPE_FLAG_SINGLE | SCOPE_FLAG_BURST,
    [CIRCUIT_TESLA_COIL_BIG] = SCOPE_FLAG_SINGLE | SCOPE_FLAG_BURST,
    [CIRCUIT_TESLA_COIL_DETUNED] = SCOPE_FLAG_SINGLE | SCOPE_FLAG_BURST,
    [CIRCUIT_IV_CAP_ENERGY] = SCOPE_FLAG_STACK | SCOPE_FLAG_FIT | SCOPE_FLAG_SINGLE,
    [CIRCUIT_IV_MILLER] = SCOPE_FLAG_STACK | SCOPE_FLAG_FIT,
    [CIRCUIT_IV_INRUSH] = SCOPE_FLAG_STACK | SCOPE_FLAG_SINGLE,
    /* Governor Droop is a one-shot too and does NOT get the flag: its trigger level sits at the top
       of its own swing, so an armed single shot never fires and the screen stays blank behind a
       WAIT. Arming a single shot is only right where the trigger provably catches the event, and
       that one needs its trigger level sorted out first. AUTO free-runs and shows the trace. */
    [CIRCUIT_TLINE_REAL] = SCOPE_FLAG_STACK,
    /* The neutral shift is the whole point of the unbalanced Y, and it is tens of volts beside
       phases of four hundred: on one shared scale it is a fifth of a division and invisible.
       Each channel gets its own band so the small one is readable next to the large ones. */
    [CIRCUIT_3PH_UNBALANCED] = SCOPE_FLAG_STACK | SCOPE_FLAG_FIT,
    [CIRCUIT_SEVENSEG_TEST] = SCOPE_FLAG_FIT, [CIRCUIT_WIRELESS_LINK] = SCOPE_FLAG_FIT,
    [CIRCUIT_BCD_COUNTER] = SCOPE_FLAG_FIT, [CIRCUIT_DIGITAL_CLOCK] = SCOPE_FLAG_FIT, [CIRCUIT_HEX_COUNTER] = SCOPE_FLAG_FIT,
    /* LC oscillators swing about a 12 V rail: AC-couple them so the tank waveform is centred */
    [CIRCUIT_COLPITTS] = SCOPE_FLAG_AC, [CIRCUIT_HARTLEY] = SCOPE_FLAG_AC, [CIRCUIT_CLAPP] = SCOPE_FLAG_AC,
    /* The switching rail's whole subject is a 7 mV ripple sitting on 3.36 V. At any volts/div
       that shows the rail, that ripple is a fraction of a pixel - which is the case --probe-audit
       flags, and it is right to. Each channel gets its own band so the ripple is legible beside
       the 12 V input rather than a flat line under it. */
    [CIRCUIT_BATT_PACKS] = SCOPE_FLAG_FIT,
    [CIRCUIT_BATT_CRATE] = SCOPE_FLAG_FIT,
    [CIRCUIT_BATT_CHARGING] = SCOPE_FLAG_FIT,
    [CIRCUIT_BATT_LEAD_STAGES] = SCOPE_FLAG_FIT,
    [CIRCUIT_BATT_CHEMISTRIES] = SCOPE_FLAG_FIT,
    [CIRCUIT_MCU_BLINK] = SCOPE_FLAG_FIT,
    [CIRCUIT_BMI_RAIL] = SCOPE_FLAG_STACK | SCOPE_FLAG_FIT,
    [CIRCUIT_SUMMING_AMP] = SCOPE_FLAG_STACK, [CIRCUIT_DIFFERENCE_AMP] = SCOPE_FLAG_STACK | SCOPE_FLAG_FIT, [CIRCUIT_INSTR_AMP] = SCOPE_FLAG_STACK | SCOPE_FLAG_FIT, [CIRCUIT_SUPERPOSITION] = SCOPE_FLAG_STACK,
};
int circuit_template_scope_flags(CircuitTemplateType type) {
    if (type <= CIRCUIT_NONE || type >= CIRCUIT_TYPE_COUNT) return 0;
    return template_scope_flags[type];
}

double circuit_template_scope_volt_div(CircuitTemplateType type) {
    if (type <= CIRCUIT_NONE || type >= CIRCUIT_TYPE_COUNT) return 0.0;
    return template_volt_div[type];
}

bool circuit_template_output_spec(CircuitTemplateType type, ComponentType *ct, int *ord, int *term) {
    if (type <= CIRCUIT_NONE || type >= CIRCUIT_TYPE_COUNT || !template_output[type].ct) return false;
    *ct = template_output[type].ct; *ord = template_output[type].ord; *term = template_output[type].term;
    return true;
}

double circuit_template_scope_time_div(CircuitTemplateType type) {
    if (type <= CIRCUIT_NONE || type >= CIRCUIT_TYPE_COUNT) return 0.0;
    return template_time_div[type];
}

static Component *nth_of_type(Circuit *circuit, int first, ComponentType ct, int ord) {
    int k = 0;
    for (int i = first; i < circuit->num_components; i++)
        if (circuit->components[i]->type == ct) { if (k == ord) return circuit->components[i]; k++; }
    return NULL;
}

/* What a probe is sitting on, in the seven characters a probe label holds. Every part that has
   named terminals says which one; anything else is a node in the middle of the circuit. */
static const char *derived_probe_name(ComponentType ct, int term) {
    switch (ct) {
        case COMP_NPN_BJT: case COMP_PNP_BJT:
        case COMP_NPN_DARLINGTON: case COMP_PNP_DARLINGTON:
            return term == 0 ? "BASE" : term == 1 ? "COLL" : "EMIT";
        case COMP_NMOS: case COMP_PMOS: case COMP_NJFET: case COMP_PJFET:
            return term == 0 ? "GATE" : term == 1 ? "DRAIN" : "SRC";
        case COMP_DIODE: case COMP_ZENER: case COMP_LED: case COMP_SCHOTTKY:
            return term == 0 ? "ANODE" : "CATH";
        case COMP_CAPACITOR: return "VCAP";
        case COMP_INDUCTOR:  return "VL";
        case COMP_OPAMP:     return term == 2 ? "OUT" : term == 0 ? "V-" : "V+";
        case COMP_AND_GATE: case COMP_OR_GATE: case COMP_NAND_GATE: case COMP_NOR_GATE:
        case COMP_XOR_GATE: case COMP_NOT_GATE:
            return term >= 2 ? "Q" : term == 0 ? "A" : "B";
        case COMP_TRANSFORMER: return term < 2 ? "PRI" : "SEC";
        case COMP_RESISTOR:  return "VR";
        default:             return "NODE";
    }
}

/* Place a probe and give it a name. Names have to be unique inside a circuit, because they are
   also the scope's channel names: two traces both called VCAP cannot be told apart. */
/* Are these two node ids the same piece of copper? Same id, one wire apart, or sitting on the same
   spot - which is the whole of how a template joins anything, since the builders wire ground with a
   single TW() and the node merger treats coincident terminals as connected.

   Deliberately NOT circuit_build_node_map: that indexes its union-find by node ID, and
   --place-test reuses one Circuit across 188 clear-and-place cycles, so the ids climb past
   MAX_NODES while num_nodes stays small. Calling it from inside template placement segfaulted on
   the 60th template. One hop is all these builders ever need. */
static bool nodes_joined(Circuit *circuit, int a, int b) {
    if (a == b) return true;
    if (a < 0 || b < 0) return false;
    for (int i = 0; i < circuit->num_wires; i++) {
        Wire *w = &circuit->wires[i];
        if ((w->start_node_id == a && w->end_node_id == b) ||
            (w->start_node_id == b && w->end_node_id == a)) return true;
    }
    Node *na = circuit_get_node(circuit, a), *nb = circuit_get_node(circuit, b);
    if (na && nb) {
        float dx = na->x - nb->x, dy = na->y - nb->y;
        if (dx * dx + dy * dy <= 100.0f) return true;   /* the 10 px the node merger uses */
    }
    return false;
}

static void probe_named(Circuit *circuit, Component *c, int term, const char *name) {
    if (!c || term < 0 || term >= c->num_terminals) return;
    Node *n = circuit_get_node(circuit, c->node_ids[term]);
    if (!n) return;
    for (int i = 0; i < circuit->num_probes; i++)
        if (circuit->probes[i].node_id == n->id) return;   // already probed
    int id = circuit_add_probe(circuit, n->id, n->x, n->y);   /* returns the probe's id, = index+1 */
    int idx = id - 1;
    if (id <= 0 || idx >= circuit->num_probes) return;
    Probe *p = &circuit->probes[idx];
    const char *want = (name && name[0]) ? name : derived_probe_name(c->type, term);
    for (int attempt = 0; attempt < 9; attempt++) {
        char cand[8];
        if (attempt == 0) snprintf(cand, sizeof cand, "%s", want);
        else snprintf(cand, sizeof cand, "%.*s%d", (int)sizeof cand - 2, want, attempt + 1);
        bool taken = false;
        for (int i = 0; i < circuit->num_probes; i++)
            if (i != idx && strcmp(circuit->probes[i].label, cand) == 0) { taken = true; break; }
        if (!taken) { snprintf(p->label, sizeof p->label, "%s", cand); return; }
    }
}

static void probe_component_terminal(Circuit *circuit, Component *c, int term) {
    probe_named(circuit, c, term, NULL);
}

#define NOTE_GAP 8.0f
#define NOTE_TITLE_COLOR 0xFFFFFFFFu
#define NOTE_LAW_COLOR   0xFFD166FFu
#define NOTE_TEXT_COLOR  0xD0D7E2FFu

/* One paragraph of a note from *y down, a text for each of its rows: a text holds 127 characters
   and a paragraph is longer than that. Math lines are placed whole in one text part with their
   true typeset height. Returns how many it placed. */
static int place_note_rows(Circuit *circuit, float x, float *y, const char *s, int cols, uint32_t color) {
    if (!s || !s[0]) return 0;
    if (mathtext_has_math(s)) {
        Component *t = add_comp(circuit, COMP_TEXT, x, *y, 0);
        if (!t) return 0;
        snprintf(t->props.text.text, sizeof t->props.text.text, "%s", s);
        t->props.text.font_size = 1;
        t->props.text.color = color;
        float mw = 0.0f, mh = 0.0f;
        mathtext_measure(s, 1, &mw, &mh);
        *y += fmaxf(mh + 4.0f, (float)CANVAS_TEXT_ROW);
        return 1;
    }
    int st[CANVAS_TEXT_MAX_LINES], ln[CANVAS_TEXT_MAX_LINES], placed = 0;
    int rows = label_wrap(s, cols, st, ln, CANVAS_TEXT_MAX_LINES);
    for (int r = 0; r < rows; r++) {
        Component *t = add_comp(circuit, COMP_TEXT, x, *y, 0);
        if (!t) break;
        snprintf(t->props.text.text, sizeof t->props.text.text, "%.*s", ln[r], s + st[r]);
        t->props.text.font_size = 1;
        t->props.text.color = color;
        *y += CANVAS_TEXT_ROW;
        placed++;
    }
    return placed;
}

static void note_para_size(const char *s, int cols, float *w, float *h) {
    if (!s || !s[0]) return;
    if (mathtext_has_math(s)) {
        float mw = 0.0f, mh = 0.0f;
        mathtext_measure(s, 1, &mw, &mh);
        if (mw > *w) *w = mw;
        *h += fmaxf(mh + 4.0f, (float)CANVAS_TEXT_ROW);
        return;
    }
    int st[CANVAS_TEXT_MAX_LINES], ln[CANVAS_TEXT_MAX_LINES];
    int rows = label_wrap(s, cols, st, ln, CANVAS_TEXT_MAX_LINES);
    *h += (float)(rows * CANVAS_TEXT_ROW);
}

static void note_size(const TemplateNote *n, int cols, float *out_w, float *out_h) {
    float w = (float)(cols * CANVAS_TEXT_STEP);
    float h = 3.0f * NOTE_GAP;
    note_para_size(n->title, cols, &w, &h);
    note_para_size(n->law, cols, &w, &h);
    note_para_size(n->why, cols, &w, &h);
    note_para_size(n->last, cols, &w, &h);
    *out_w = w;
    *out_h = h;
}

/* --- Setting out a drawing that is too large for the canvas ---

   One thing that is drawn, and a node of the net it hangs on: 0 for a caption, which hangs on none. */
typedef struct {
    float box[4];
    int node;
    const Component *caption;
    bool wire, says;            /* a wire, or something written */
} DrawnThing;

/* What a circuit placed just now consists of: everything from these numbers on */
typedef struct { Circuit *c; int part, node, probe; } Placed;

enum { DRAWN_MOST = 6000 };

static int drawn_things(const Placed *p, DrawnThing *out) {
    static CanvasTextBox text[2048];
    Circuit *c = p->c;
    int n = 0;
#define ADD(x0, y0, x1, y1, at, cap, isw, isn) do { \
        if (n < DRAWN_MOST) out[n++] = (DrawnThing){ { (x0), (y0), (x1), (y1) }, (at), (cap), (isw), (isn) }; } while (0)
    for (int i = p->part; i < c->num_components; i++) {
        Component *q = c->components[i];
        if (q->type == COMP_TEXT) continue;             /* among the texts below */
        float x0 = q->x, y0 = q->y, x1 = q->x, y1 = q->y, a0, b0, a1, b1;
        if (component_drawn_box(q, &a0, &b0, &a1, &b1)) { x0 = fminf(x0, a0); y0 = fminf(y0, b0); x1 = fmaxf(x1, a1); y1 = fmaxf(y1, b1); }
        for (int k = 0; k < q->num_terminals; k++) {
            component_get_terminal_pos(q, k, &a0, &b0);
            x0 = fminf(x0, a0); y0 = fminf(y0, b0); x1 = fmaxf(x1, a0); y1 = fmaxf(y1, b0);
        }
        ADD(x0, y0, x1, y1, q->num_terminals ? q->node_ids[0] : 0, NULL, false, false);
    }
    for (int i = 0; i < c->num_nodes; i++) {
        const Node *q = &c->nodes[i];
        if (q->id >= p->node) ADD(q->x - 10, q->y - 10, q->x + 10, q->y + 10, q->id, NULL, false, false);
    }
    for (int i = 0; i < c->num_wires; i++) {
        const Node *u = circuit_get_node(c, c->wires[i].start_node_id), *v = circuit_get_node(c, c->wires[i].end_node_id);
        if (u && v && u->id >= p->node && v->id >= p->node)
            ADD(fminf(u->x, v->x), fminf(u->y, v->y), fmaxf(u->x, v->x), fmaxf(u->y, v->y), u->id, NULL, true, false);
    }
    int all = canvas_text_boxes(c, text, 2048, 1), still = all - 2 * c->num_probes;      /* the probes come last, two texts each */
    for (int i = 0; i < all; i++) {
        const Component *q = text[i].owner;
        int node = 0, k = p->part;
        if (i < still) {
            while (k < c->num_components && c->components[k] != q) k++;
            if (k == c->num_components) continue;
            if (q->type != COMP_TEXT && q->num_terminals) node = q->node_ids[0];
        } else {                                        /* what a probe says: its reading, then its name */
            k = (i - still) / 2;
            if (k < p->probe || k >= c->num_probes) continue;
            node = c->probes[k].node_id;
        }
        ADD(text[i].x0, text[i].y0, text[i].x1, text[i].y1, node, i < still && q->type == COMP_TEXT ? q : NULL, false, true);
    }
    for (int i = p->probe; i < c->num_probes; i++) {
        const Probe *q = &c->probes[i];
        ADD(q->x - PROBE_BODY_X, q->y - PROBE_BODY_Y, q->x + PROBE_BODY_X, q->y + PROBE_BODY_Y, q->node_id, NULL, false, true);
    }
#undef ADD
    return n;
}

static void box_join(float to[4], const float b[4]) {
    to[0] = fminf(to[0], b[0]); to[1] = fminf(to[1], b[1]);
    to[2] = fmaxf(to[2], b[2]); to[3] = fmaxf(to[3], b[3]);
}

typedef struct { float from, to; } Strip;

static int strip_order(const void *a, const void *b) {
    float d = ((const Strip *)a)->from - ((const Strip *)b)->from;
    return d < 0 ? -1 : d > 0;
}

/* Close the empty strips of a drawing, those that nothing but straight wires crosses, down to
   STRIP_LEFT. Every part, node and probe beyond a strip moves by the same whole number of grid
   steps, so what is joined and what turns where stays as it was. Across the drawing, or down it. */
#define STRIP_LEFT 20.0f
static void close_strips(const Placed *p, bool down) {
    static DrawnThing thing[DRAWN_MOST];
    static Strip used[DRAWN_MOST], cut[DRAWN_MOST];     /* a cut: from here on, move by this much */
    Circuit *c = p->c;
    int things = drawn_things(p, thing), n = 0, cuts = 0;
    for (int i = 0; i < things; i++)
        if (!thing[i].wire) used[n++] = (Strip){ thing[i].box[down], thing[i].box[down + 2] };
    if (n < 2) return;
    qsort(used, (size_t)n, sizeof used[0], strip_order);
    float end = used[0].to, moved = 0;
    for (int i = 1; i < n; i++) {
        float spare = floorf((used[i].from - end - STRIP_LEFT) / 20) * 20;
        if (spare > 0) cut[cuts++] = (Strip){ used[i].from - 0.5f, moved += spare };
        end = fmaxf(end, used[i].to);
    }
    if (!cuts) return;
#define MOVE(v) do { float by = 0; for (int q = 0; q < cuts && (v) >= cut[q].from; q++) by = cut[q].to; (v) -= by; } while (0)
    for (int i = p->part; i < c->num_components; i++) { if (down) MOVE(c->components[i]->y); else MOVE(c->components[i]->x); }
    for (int i = 0; i < c->num_nodes; i++)
        if (c->nodes[i].id >= p->node) { if (down) MOVE(c->nodes[i].y); else MOVE(c->nodes[i].x); }
    for (int i = p->probe; i < c->num_probes; i++) { if (down) MOVE(c->probes[i].y); else MOVE(c->probes[i].x); }
#undef MOVE
}

typedef struct { float x, y, zoom; int cols; } NotePlace;

/* Where the note stands: under the drawing, beside one that is tall already, or in a corner that is
   empty anyway. Whichever opens the largest on the canvas of a small window, and under it if that
   makes no difference. */
static NotePlace note_place(const Placed *p, const TemplateNote *note) {
    static DrawnThing thing[DRAWN_MOST];
    static const int widths[] = { 0, 46, 54, 64, CANVAS_TEXT_WRAP, 34, 40 };
    const float w0 = CANVAS_WIDTH, h0 = CANVAS_HEIGHT, gap = 44, clear = 30;
    NotePlace best = { 0 };
    int n = drawn_things(p, thing);
    if (!n) return best;
    float box[4] = { thing[0].box[0], thing[0].box[1], thing[0].box[2], thing[0].box[3] };
    for (int i = 1; i < n; i++) box_join(box, thing[i].box);
    enum { UNDER, BESIDE, CORNER, WAYS };
    for (int way = UNDER; way < WAYS; way++) {
        /* a corner is only looked for when the drawing would open small otherwise */
        if (way == CORNER && best.zoom >= 1) break;
        for (int k = 0; k < (int)(sizeof widths / sizeof widths[0]); k++) {
            int cols = widths[k];
            if (!cols) cols = (int)fminf(64, fmaxf(46, (box[2] - box[0]) / CANVAS_TEXT_STEP));
            if (way == UNDER && cols < 46) continue;
            float w = 0.0f, h = 0.0f;
            note_size(note, cols, &w, &h);
            float to_x = way == CORNER ? box[2] : box[0], to_y = way == CORNER ? box[3] : box[1];
            for (float dy = box[1]; dy <= to_y; dy += 20)
                for (float dx = box[0]; dx <= to_x; dx += 20) {
                    float x = way == BESIDE ? box[2] + gap : dx, y = way == UNDER ? box[3] + gap : dy;
                    float all[4] = { box[0], box[1], box[2], box[3] }, own[4] = { x, y, x + w, y + h };
                    box_join(all, own);
                    float zoom = circuit_fit_zoom(all, w0, h0);
                    if (zoom <= best.zoom * (way == CORNER ? 1.05f : 1.02f)) continue;
                    bool free_of = true;
                    for (int i = 0; free_of && way == CORNER && i < n; i++) {
                        const float *b = thing[i].box;
                        free_of = b[0] > own[2] + clear || b[2] < x - clear || b[1] > own[3] + clear || b[3] < y - clear;
                    }
                    if (free_of) best = (NotePlace){ x, y, zoom, cols };
                }
        }
    }
    return best;
}

/* Pieces of a drawing that no wire joins can stand anywhere: circuits shown for comparison, mostly.
   Set them out in as many columns as open the largest, with their parts in line. */
enum { PIECES_MOST = 12 };

static int net_of(int *up, int i) {
    while (up[i] != i) i = up[i] = up[up[i]];
    return i;
}

static void pack_pieces(const Placed *p, const TemplateNote *note) {
    static DrawnThing thing[DRAWN_MOST];
    static int up[MAX_NODES], piece_of_net[MAX_NODES];
    typedef struct { float all[4], parts[4], x, y; } Piece;
    Piece piece[PIECES_MOST];
    Circuit *c = p->c;
    int pieces = 0;
    if (c->next_node_id > MAX_NODES) return;
#define JOIN(i, j) (up[net_of(up, i)] = net_of(up, j))
    for (int i = 0; i < c->next_node_id; i++) { up[i] = i; piece_of_net[i] = -1; }
    for (int i = p->part; i < c->num_components; i++)
        for (int k = 1; k < c->components[i]->num_terminals; k++)
            if (c->components[i]->node_ids[0] > 0 && c->components[i]->node_ids[k] > 0) JOIN(c->components[i]->node_ids[0], c->components[i]->node_ids[k]);
    for (int i = 0; i < c->num_wires; i++) JOIN(c->wires[i].start_node_id, c->wires[i].end_node_id);
    /* What stands on the same spot or overlaps stays together */
    int n = drawn_things(p, thing);
    for (int i = 0; i < n; i++)
        for (int k = 0; k < i; k++) {
            const float *a = thing[i].box, *b = thing[k].box;
            if (!thing[i].says && !thing[k].says && a[0] < b[2] && b[0] < a[2] && a[1] < b[3] && b[1] < a[3] && thing[i].node && thing[k].node)
                JOIN(thing[i].node, thing[k].node);
        }
#undef JOIN
    for (int i = 0; i < n; i++) {
        if (!thing[i].node) continue;
        int net = net_of(up, thing[i].node);
        if (piece_of_net[net] < 0) {
            if (pieces == PIECES_MOST) return;
            piece_of_net[net] = pieces;
            memcpy(piece[pieces].all, thing[i].box, sizeof thing[i].box);
            memcpy(piece[pieces++].parts, thing[i].box, sizeof thing[i].box);
        }
        box_join(piece[piece_of_net[net]].parts, thing[i].box);
        box_join(piece[piece_of_net[net]].all, thing[i].box);
    }
    if (pieces < 2) return;
    /* A caption goes with the piece it stands closest to */
    static int piece_of_part[MAX_COMPONENTS];
    for (int i = p->part; i < c->num_components; i++) {
        const Component *q = c->components[i];
        piece_of_part[i] = q->num_terminals && q->node_ids[0] > 0 ? piece_of_net[net_of(up, q->node_ids[0])] : -1;
        if (q->type != COMP_TEXT) continue;
        float nearest = 1e30f, own[4] = { 1e30f, 1e30f, -1e30f, -1e30f };
        for (int k = 0; k < n; k++) if (thing[k].caption == q) box_join(own, thing[k].box);
        for (int k = 0; k < pieces; k++) {
            const float *b = piece[k].parts;
            float dx = fmaxf(0, fmaxf(b[0] - own[2], own[0] - b[2])), dy = fmaxf(0, fmaxf(b[1] - own[3], own[1] - b[3]));
            if (dx * dx + dy * dy < nearest) { nearest = dx * dx + dy * dy; piece_of_part[i] = k; }
        }
        if (piece_of_part[i] >= 0) box_join(piece[piece_of_part[i]].all, own);
    }
    /* As they are read: row by row where they stand clear of each other, else from left to right */
    int order[PIECES_MOST];
    for (int i = 0; i < pieces; i++) {
        int k = i;
        for (; k > 0; k--) {
            const float *a = piece[i].parts, *b = piece[order[k - 1]].parts;
            if (!(a[3] <= b[1] || (a[1] < b[3] && a[0] < b[0]))) break;
            order[k] = order[k - 1];
        }
        order[k] = i;
        piece[i].x = piece[i].y = 0;
    }
#define SHIFT(sign) do { \
        for (int i = p->part; i < c->num_components; i++) if (piece_of_part[i] >= 0) { \
            c->components[i]->x += sign piece[piece_of_part[i]].x; c->components[i]->y += sign piece[piece_of_part[i]].y; } \
        for (int i = 0; i < c->num_nodes; i++) if (c->nodes[i].id >= p->node) { \
            const Piece *q = &piece[piece_of_net[net_of(up, c->nodes[i].id)]]; c->nodes[i].x += sign q->x; c->nodes[i].y += sign q->y; } \
        for (int i = p->probe; i < c->num_probes; i++) { \
            const Piece *q = &piece[piece_of_net[net_of(up, c->probes[i].node_id)]]; c->probes[i].x += sign q->x; c->probes[i].y += sign q->y; } \
    } while (0)
    int best = 0;
    float largest = note_place(p, note).zoom;
    for (int turn = 1; turn <= pieces + 1; turn++) {
        int cols = turn <= pieces ? turn : best;        /* after trying them all, the best one */
        if (!cols) break;
        float at_y = piece[order[0]].all[1], before[PIECES_MOST] = {0}, after[PIECES_MOST] = {0};
        for (int i = 0; i < pieces; i++) {
            const Piece *q = &piece[order[i]];
            before[i % cols] = fmaxf(before[i % cols], q->parts[0] - q->all[0]);
            after[i % cols] = fmaxf(after[i % cols], q->all[2] - q->parts[0]);
        }
        for (int row = 0; row * cols < pieces; row++) {
            float above = 0, below = 0, at_x = piece[order[0]].all[0];
            for (int i = row * cols; i < pieces && i < (row + 1) * cols; i++) {
                const Piece *q = &piece[order[i]];
                above = fmaxf(above, q->parts[1] - q->all[1]);
                below = fmaxf(below, q->all[3] - q->parts[1]);
            }
            for (int i = row * cols; i < pieces && i < (row + 1) * cols; i++) {
                Piece *q = &piece[order[i]];
                q->x = ceilf((at_x + before[i % cols] - q->parts[0]) / 20) * 20;
                q->y = ceilf((at_y + above - q->parts[1]) / 20) * 20;
                at_x += before[i % cols] + after[i % cols] + 40;
            }
            at_y += above + below + 40;
        }
        SHIFT(+);
        if (turn > pieces) break;
        float zoom = note_place(p, note).zoom;
        if (zoom > largest * 1.05f) { largest = zoom; best = cols; }
        SHIFT(-);
    }
#undef SHIFT
}

static int place_note(const Placed *p, const TemplateNote *note) {
    NotePlace at = note_place(p, note);
    if (at.zoom < 1) {
        close_strips(p, false);
        close_strips(p, true);
        pack_pieces(p, note);
        at = note_place(p, note);
    }
    if (!at.cols) return 0;
    float y = at.y;
    int count = place_note_rows(p->c, at.x, &y, note->title, at.cols, NOTE_TITLE_COLOR);
    y += NOTE_GAP;
    count += place_note_rows(p->c, at.x, &y, note->law, at.cols, NOTE_LAW_COLOR);
    y += NOTE_GAP;
    count += place_note_rows(p->c, at.x, &y, note->why, at.cols, NOTE_TEXT_COLOR);
    y += NOTE_GAP;
    return count + place_note_rows(p->c, at.x, &y, note->last, at.cols, NOTE_TEXT_COLOR);
}

int circuit_place_template(Circuit *circuit, CircuitTemplateType type, float x, float y) {
    if (!circuit) return 0;
    const Placed placed = { circuit, circuit->num_components, circuit->next_node_id, circuit->num_probes };
    int first = placed.part;
    int count = place_template_body(circuit, type, x, y);
    /* Lay any wires that ended up on top of each other out as the bus they were meant to be.
       The star-to-one-node idiom is all over the builders and is invisible until something
       counts it: --geom-test found 114 overlaps across 39 templates. */
    circuit_tidy_collinear_wires(circuit);
    if (count <= 0 || type <= CIRCUIT_NONE || type >= CIRCUIT_TYPE_COUNT) return count;
    if (!template_notes[type].title) return count;

    // Power-system / high-voltage templates: loads, line, fault and even CT-burden resistors
    // dissipate 100s of W to MW. Make them all high-power loads (box symbol, no thermal warning);
    // low-voltage templates keep the normal resistor and its overload warning (--burn-test enforces).
    {
        const CircuitTemplateInfo *tinfo = circuit_template_get_info(type);
        if (tinfo && (tinfo->group == TG_POWER_SYSTEMS || tinfo->group == TG_HIGH_VOLTAGE || tinfo->group == TG_BUILDING || tinfo->group == TG_GRID_STD ||
                      tinfo->group == TG_HARDWARE)) {
            // Building services: a resistor is either a load (>= 1 ohm: an appliance, a motor, a
            // lighting circuit - draw it as a load box) or a conductor / shunt (< 1 ohm: keep the
            // resistor symbol, but it is wire, not a 1/4 W part, so it has no thermal limit either).
            bool building = (tinfo->group == TG_BUILDING || tinfo->group == TG_GRID_STD || tinfo->group == TG_HARDWARE);
            for (int i = first; i < circuit->num_components; i++) {
                Component *c = circuit->components[i];
                if (c->type == COMP_RESISTOR && c->props.resistor.power_rating <= 0.2501) {   // an explicit rating (FAC-008) is left alone
                    if (!building || c->props.resistor.resistance >= 1.0) c->props.resistor.high_power = true;
                    c->props.resistor.power_rating = 1e12;
                    c->thermal.max_temperature = 0.0;
                }
            }
        }
    }

    // Auto-place probes: CH1 on the input source (+ terminal), CH2 on the output node,
    // so the scope shows the circuit working the moment it is run.
    {
        static const ComponentType src_types[] = { COMP_AC_VOLTAGE, COMP_SOURCE_3PH, COMP_SQUARE_WAVE, COMP_TRIANGLE_WAVE,
                                                   COMP_PULSE_SOURCE, COMP_DC_CURRENT, COMP_DC_VOLTAGE };
        Component *src = NULL;
        for (unsigned k = 0; k < sizeof src_types / sizeof src_types[0] && !src; k++)
            src = nth_of_type(circuit, first, src_types[k], 0);
        const TemplateProbeSpec *spec = &template_output[type];
        Component *out = spec->ct ? nth_of_type(circuit, first, spec->ct, spec->ord) : NULL;
        const TemplateDemo *dm = &template_demo[type];
        bool osc = (dm->kind == DEMO_OSC);   // oscillators: the only 'source' is a start-up kick - do not probe it
        if (src && !osc) {
            /* Probe the source terminal that is not ground (a rotated current source has its '+'
               on ground). Which terminal that is has to be asked of the NET, not of the node id:
               the old test looked for a COMP_GROUND whose own node id equalled the source's, and a
               template that reaches its ground through a short wire - most of them - has two
               different ids on one net, so the test never fired. On 4-Wire (Kelvin) Sensing that
               put CH1 on the current source's grounded return, and the scope showed a flat 0 V for
               the 110 mV two-wire reading the whole template is about. node_map resolves wires and
               coincident terminals and reserves 0 for the ground net, which is exactly the
               question being asked. */
            int st = 0;
            for (int i = 0; i < circuit->num_components && !st; i++) {
                Component *g = circuit->components[i];
                if (!g || g->type != COMP_GROUND) continue;
                if (nodes_joined(circuit, g->node_ids[0], src->node_ids[0])) st = 1;
            }
            probe_named(circuit, src, st, "IN");
        }
        if (out) probe_named(circuit, out, spec->term, spec->name ? spec->name : "OUT");
        for (int e = 0; e < 3; e++) {
            const TemplateProbeSpec *xs = &template_extra_probes[type][e];
            if (!xs->ct) continue;
            Component *xc = nth_of_type(circuit, first, xs->ct, xs->ord);
            if (xc) probe_named(circuit, xc, xs->term, xs->name);
        }
    }

    return count + place_note(&placed, &template_notes[type]);
}

const char *circuit_template_group_name(TemplateGroup g) {
    static const char *names[TG_COUNT] = {
        "Basics", "Filters", "Op-amps", "Transistors", "Oscillators", "Power supplies", "Digital", "Power systems", "High voltage", "Transients", "IC I/O & drivers", "Residential & commercial", "Grid standards & methods", "Hardware engineering", "Ideal vs real models",
        "Interview: instrumentation & scope", "Interview: fundamentals",
        "Interview: power & converters", "Interview: I/O & signal integrity",
        "Battery monitoring & e-load",
        "Sensors & bridges",
        "Data conversion"
    };
    return (g >= 0 && g < TG_COUNT) ? names[g] : "?";
}
