# Built-in circuits

There are 212 circuits in the **Circuits** tab, grouped by topic. Type in the filter box to find one. Each loads running, with probes on its input and output and a note that gives the main equation, why the circuit works and one thing to try. [Schematics](SCHEMATICS.md) has a drawing of every one.

**The list:** [all circuits by group](#all-circuits)

**Notes on a set:** [Power systems](#power-systems) · [Protection](#protection-and-control) · [Grid standards](#grid-standards) · [Texas voltages](#texas-voltages-homes-and-businesses) · [IC inputs and outputs](#ic-inputs-and-outputs) · [Interview circuits](#interview-circuits) · [Batteries](#battery-instruments-and-loads) · [Sensors and data conversion](#sensors-and-data-conversion) · [Ideal and real parts](#ideal-and-real-parts)

## Screenshots

| | |
|---|---|
| ![RC low-pass sweep](../screenshots/auto/rc_lowpass_sweep.png) RC low-pass with a 100 Hz-20 kHz sweep and tracking scope | ![Wien oscillator](../screenshots/auto/wien_oscillator.png) Wien bridge oscillator |
| ![Grid chain](../screenshots/auto/grid_chain.png) 18 kV generator to a 240 V house | ![Ferranti](../screenshots/auto/ferranti.png) Ferranti rise on an open 200-mile line |
| ![Line model ladder](../screenshots/auto/line_model_ladder.png) The same line as R, R-L and pi | ![Relaxation oscillator](../screenshots/auto/relaxation_osc.png) Op-amp relaxation oscillator |
| ![50/51 overcurrent](../screenshots/auto/relay_overcurrent.png) CT + 50/51 overcurrent relay | ![21 distance](../screenshots/auto/relay_distance.png) 21 distance zone 1 reach |
| ![50BF](../screenshots/auto/breaker_failure.png) 50BF breaker-failure timer | ![765 kV](../screenshots/auto/line_765kv.png) AEP 765 kV line at SIL |
| ![Three-phase](../screenshots/auto/three_phase_balanced.png) Balanced three-phase Y (A, B, C, neutral) | ![6-pulse](../screenshots/auto/six_pulse_rectifier.png) Three-phase six-pulse rectifier |
| ![Triangle/square](../screenshots/auto/triangle_square_gen.png) Bistable + integrator triangle/square generator | ![Function generator](../screenshots/auto/function_generator.png) Triangle-to-sine diode shaper (function generator) |
| ![Colpitts](../screenshots/auto/colpitts.png) MOSFET Colpitts at 712 kHz | ![Ring](../screenshots/auto/ring_oscillator.png) Five-inverter ring oscillator |
| ![Hartley](../screenshots/auto/hartley.png) Hartley (tapped inductor) | ![RLC ringing](../screenshots/auto/rlc_ringing.png) Series RLC step: 90 % overshoot, 199 us ring |
| ![Damping ladder](../screenshots/auto/damping_ladder.png) Under / critical / over-damped on one screen | ![Op-amp saturation](../screenshots/auto/opamp_saturation.png) Clipping at the rails and the lost virtual ground |
| ![Power plant](../screenshots/auto/power_plant.png) Three-phase power plant: generator, GSU bank, breakers, lines | ![Substation](../screenshots/auto/substation.png) Transmission substation: 345/138 kV autos, feeders, cap banks |

![Function generator](../gifs/auto_function_generator.gif)

![Three-phase source](../gifs/auto_three_phase_balanced.gif)

![RC filter during a frequency sweep](../gifs/auto_rc_lowpass_sweep.gif)

![Tesla coil](../gifs/auto_tesla_coil.gif)

![Line differential relay tripping](../gifs/auto_relay_differential.gif)

![Breaker failure relay](../gifs/auto_breaker_failure.gif)

![Three RLC step responses with underdamping, critical damping and overdamping](../gifs/circuit_example.gif)

## All circuits

The name in code style is the short name on the button. It also works with `--template`.

### Basics

- **Voltage Divider** (`Div`) - Resistive voltage divider (1:1)
- **LED + Resistor** (`LED`) - LED with current limiting resistor
- **Series RLC** (`sRLC`) - Series RLC resonant circuit
- **Parallel RLC** (`pRLC`) - Parallel RLC (tank) circuit
- **Wheatstone Bridge** (`Whst`) - Wheatstone bridge measurement circuit
- **Line Drop Basics** (`Drop`) - Battery, wire resistance, load: the simplest voltage drop
- **Thevenin Equivalent** (`Thev`) - Divider + series R seen by a load: Vth 6 V, Rth 2.2 k
- **Superposition** (`Super`) - Two voltage sources + a current source: responses add
- **Lissajous Figures** (`Lissa`) - Two sines into X-Y: the figure counts the frequency ratio
- **X-Y Plotter (upload)** (`XYplt`) - Replay a file of coordinates through two arb sources

### Filters

- **RC Low Pass** (`LP`) - RC low-pass filter (fc=1.6kHz)
- **RC High Pass** (`HP`) - RC high-pass filter (fc=1.6kHz)
- **RL Low Pass** (`RL-LP`) - RL low-pass filter
- **RL High Pass** (`RL-HP`) - RL high-pass filter
- **Sallen-Key LP** (`S-K`) - 2nd order Sallen-Key low pass filter
- **Active Bandpass** (`BPF`) - Active band pass filter
- **Notch Filter** (`Notc`) - Twin-T 60Hz notch filter
- **RC Band-Pass** (`RC BP`) - Passive RC high-pass into low-pass
- **LC Low-Pass** (`LC LP`) - 2nd-order LC low-pass with load

### Op-amps

- **Inverting Amp** (`Inv`) - Inverting op-amp (gain=-10)
- **Non-Inv Amp** (`NonI`) - Non-inverting op-amp (gain=11)
- **Voltage Follower** (`Fol`) - Unity gain buffer
- **Integrator** (`Int`) - Op-amp integrator circuit
- **Differentiator** (`Dif`) - Op-amp differentiator circuit
- **Summing Amp** (`Sum`) - Inverting summing amplifier
- **Comparator** (`Cmp`) - Op-amp voltage comparator
- **Difference Amp** (`DifA`) - Op-amp difference amplifier (subtractor)
- **Transimpedance** (`TIA`) - Transimpedance amplifier (I to V)
- **Instr. Amp** (`Inst`) - Three op-amp instrumentation amplifier
- **Window Comp** (`WCmp`) - Window comparator (OV/UV detection)
- **Schmitt Trigger** (`Schm`) - Comparator with hysteresis
- **Peak Detector** (`Peak`) - Op-amp peak detector circuit
- **Op-Amp Saturation** (`Sat`) - Gain -10 clips at the rails; the virtual short is lost

### Transistors

- **Common Emitter** (`CE`) - BJT common-emitter amplifier
- **Common Source** (`CS`) - MOSFET common-source amplifier
- **Source Follower** (`SF`) - MOSFET source follower (common-drain)
- **Two-Stage Amp** (`2Stg`) - Two-stage BJT amplifier
- **Differential Pair** (`Diff`) - BJT differential amplifier
- **Current Mirror** (`CMir`) - BJT current mirror
- **Push-Pull** (`PP`) - Complementary push-pull output stage
- **Current Source** (`Isrc`) - BJT constant current source
- **Single-Tuned Amplifier** (`Tuned`) - CE stage with an LC tank load: gain peaks at f0 = 100 kHz
- **Common Base** (`CB`) - Non-inverting, low input resistance, gain g_m R_C
- **Darlington Follower** (`Darl`) - Input resistance grows by beta^2: a 100k source still drives 100 ohm
- **MOSFET Transfer Curves** (`IdVgs`) - One gate ramp, three devices: Vth and kn compared
- **MOSFET Output Curves** (`IdVds`) - Drain sweep at three gate voltages: triode to saturation
- **MOSFET Tuned Amplifier** (`MTund`) - Common-source stage with the same 100 kHz LC tank
- **Common Gate (MOSFET)** (`CG`) - Signal into the source, output in phase, low R_in
- **Cascode (MOSFET)** (`Casc`) - CS under CG: high gain, almost no Miller effect
- **MOSFET Differential Pair** (`MDiff`) - Tail resistor sets the current, gates steer it
- **MOSFET Current Mirror** (`MMirr`) - Diode-connected reference copied by a matched device
- **Cascode Current Mirror** (`Cascode`) - Same 200 uA reference twice: +0.18 % of mirror error against -0.04 %
- **Emitter Follower** (`EmFol`) - Gain 0.98, not 1: the r_e a follower cannot get rid of

### Oscillators

- **Wien Oscillator** (`Wien`) - Wien bridge sine wave oscillator
- **Phase Shift Osc** (`PhOsc`) - RC phase shift oscillator, 6.5 kHz
- **Relaxation Osc** (`RelOsc`) - Op-amp Schmitt + RC relaxation oscillator
- **Bistable (Schmitt)** (`Schmit`) - Inverting op-amp bistable: +/-7.5 V thresholds, hysteresis loop
- **Triangle/Square Gen** (`TriSq`) - Bistable + integrator: 5 kHz triangle and square
- **Function Generator** (`FuncGn`) - Triangle -> 3-breakpoint diode shaper -> sine; R sets f, thresholds set A
- **Colpitts (MOSFET)** (`Colpit`) - LC tank C1-C2 capacitive divider, 712 kHz
- **Ring Oscillator** (`Ring`) - Five inverters with RC delay stages, ~145 kHz
- **Hartley (MOSFET)** (`Hartly`) - Tapped-inductor tank L1 + L2 with C: 503 kHz
- **Clapp (MOSFET)** (`Clapp`) - Colpitts with a small series cap setting f: 1.744 MHz
- **555 Astable** (`555`) - The 555 as a block, built from its own comparators and latch
- **Pierce Crystal Oscillator** (`Pierce`) - A real quartz model: motional arm (Ls 100 mH, Cs 25.33 pF,
  Rs 200, Q 314) in parallel with 33 pF of holder. It runs at 100.6 kHz, just above f_s, where the arm
  looks inductive - the only band where the pi network gives the inverter its 180 degrees

### Power supplies

- **Half-Wave Rect** (`HW`) - Half-wave rectifier
- **Bridge Rectifier** (`Brdg`) - Full-wave bridge rectifier with filter
- **Center-Tap Rect** (`CTap`) - Center-tap transformer rectifier
- **AC-DC Supply** (`ACDC`) - Complete AC to DC power supply
- **US 120V-12V** (`US12`) - American 120V/60Hz to 12V DC
- **Zener Reference** (`Zref`) - Zener diode voltage reference
- **Precision Rect** (`PRec`) - Precision full-wave rectifier
- **7805 Regulator** (`7805`) - 7805 fixed 5V regulator with filtering
- **LM317 Adj Reg** (`317`) - LM317 adjustable regulator with voltage set
- **TL431 Reference** (`431`) - TL431 precision shunt reference
- **Pos Clamper** (`Clmp`) - Positive clamper (DC restorer)
- **Zener Clipper** (`ZClip`) - Back-to-back zeners limit the swing
- **Voltage Doubler** (`Dblr`) - Villard/Greinacher diode-capacitor doubler
- **HW Rect + Cap** (`HW+C`) - Half-wave rectifier with smoothing capacitor

### Digital

- **CMOS Inverter** (`CMOS`) - CMOS logic inverter
- **SR Latch (NOR)** (`SRlat`) - Cross-coupled NOR gates remember S and R pulses
- **CMOS Inverter (VTC)** (`CMOSi`) - Sweep the gates and read the transfer characteristic
- **CMOS NAND (transistor level)** (`CMOSn`) - PMOS in parallel, NMOS in series
- **Transmission Gate** (`TGate`) - Complementary pair vs a lone NMOS pass transistor
- **7-Segment Segment Test** (`7Seg`) - Every segment on its own switch
- **BCD Counter to 7-Segment** (`Count`) - Clock, decade counter, decoder, digit
- **Blink (programmable block)** (`Blink`) - Arduino-style code driving an LED, solved with the circuit
- **Digital Clock (HH:MM:SS)** (`Clock`) - Six digits, carry chained, reset at 24
- **Hex and BCD Displays** (`Hex`) - Counting 0 to F on three kinds of digit

### Power systems (Texas / ERCOT numbers)

- **345 kV Line** (`345kV`) - 100-mile 345 kV line, 600 MW load (per-phase)
- **138 kV Line + VAR** (`138kV`) - 30-mile 138 kV line, lagging load, switchable cap bank
- **12.47 kV Feeder** (`Feedr`) - 5-mile distribution feeder, 1 MW per phase
- **Pole Xfmr 120/240** (`Pole`) - 7.2 kV to 240 V service transformer with a house load
- **Generator + GSU** (`GenSU`) - 18 kV generator, step-up to 345 kV, 600 MW
- **Grid: 18 kV to 240 V** (`Grid`) - Generator to house through every voltage level
- **Ferranti (open line)** (`Ferr`) - 200-mile 345 kV pi line, open end, switchable reactor
- **Line Model Ladder** (`Ladder`) - Same line as R, R-L and pi: compare the load buses
- **CT + 50/51 Overcurrent** (`50/51`) - CT 600:5, burden, rectify-hold, pickup comparator; pulsed fault
- **87 Line Differential** (`87L`) - Two CTs in opposition: internal fault trips, through fault does not
- **21 Distance Zone 1** (`21Z1`) - Replica impedance vs VT voltage: reach = 80 % of the line
- **50BF Breaker Failure** (`50BF`) - TRIP AND current-present starts a 150 ms timer -> BFT
- **SIL Loading** (`SIL`) - 200 mi 345 kV line at surge impedance load: flat voltage
- **Series Compensation** (`SerC`) - 50 % series capacitor restores the voltage at 2 x SIL
- **765 kV Line (AEP)** (`765kV`) - 300 mi six-bundle EHV line at ~2300 MW
- **3-Phase Y Balanced** (`3phY`) - Three 120-degree sources, Y load: neutral carries nothing
- **3-Phase Unbalanced** (`3phUn`) - Unequal Y loads: neutral current and neutral shift
- **3-Phase 345 kV Line** (`3ph345`) - Three per-phase lines from the 345 kV example
- **3-Phase 6-Pulse Rect** (`6Pulse`) - Three-phase diode bridge: 360 Hz ripple, 1.35 x V_LL
- **Power Plant (3-phase)** (`Plant`) - 3-phase generator, GSU bank, breakers, 345 kV line, load
- **Transmission Substation** (`Substn`) - 345 kV lines, breakers, 345/138 autos, feeders, cap banks
- **69 kV Subtransmission** (`69kV`) - AEP Texas 69 kV: 20 mi 336 ACSR into 20 MVA at 0.95 pf
- **Texas Voltage Ladder** (`TXLad`) - 345 / 138 / 69 / 12.47 kV and the 240 V service in one canvas
- **CREZ Wind Collector** (`Wind`) - 34.5 kV strings -> collector -> 345 kV GSU -> ERCOT grid
- **13.8 kV Industrial Service** (`13k8`) - 13.8/4.16 kV plant transformer, motor bus, 480 V shop

### High voltage

- **Tesla Coil** (`Tesla`) - Spark-gap Tesla coil, 4x13 in toroid, streamer to a rod
- **Tesla Coil (big top)** (`TeslaB`) - Retuned for an 8x24 in toroid: more energy, longer arc
- **Tesla Coil (detuned)** (`TeslaX`) - Big toroid but the primary was not retuned: weak output

### Transients

- **RC Step Response** (`RCstp`) - 63 % at one time constant, 10-90 % rise = 2.2 tau
- **RL Step Response** (`RLstp`) - Inductor current rises with tau = L/R
- **RLC Step (Ringing)** (`RLCst`) - Underdamped series RLC: 90 % overshoot, 199 us period
- **RLC Damping Ladder** (`Damp`) - Same L, C with R = 20 / 632 / 2000: under, critical, over

### IC I/O & drivers

- **Push-Pull Output** (`PPout`) - CMOS totem-pole GPIO: PMOS sources, NMOS sinks, 1 MHz into 20 pF
- **Open-Drain + Pull-up** (`OD`) - Pin only pulls low; 4.7k pull-up makes the slow RC rise
- **Open-Collector Level Shift** (`OC`) - 3.3 V logic drives a 5 V line through an NPN (inverting)
- **I2C Bus (wired-AND)** (`I2C`) - Master and slave open-drain on one SDA, 4.7k / 200 pF
- **I2C Level Shifter** (`I2Clv`) - One NMOS, gate at 3.3 V, pull-ups both sides: 3.3 V <-> 5 V
- **GPIO Input + Debounce** (`Btn`) - Pull-up, button to ground, RC debounce, inverter
- **Low-side Switch + Flyback** (`LoSw`) - NMOS sinks a relay coil; flyback diode clamps the spike
- **High-side PMOS Switch** (`HiSw`) - 3.3 V logic -> NPN -> PMOS gate: load switched from the 12 V rail
- **Wireless Link (TX/RX)** (`Wless`) - Antenna pair on a shared channel, 50 ohm both ends
- **SPI Lines** (`SPI`) - SCLK 10 MHz / MOSI 5 MHz, 33 ohm series termination, 200 pF cable
- **UART 5 V <-> 3.3 V** (`UART`) - Divider one way, direct the other way (TTL V_IH = 2 V)
- **RS-485 Differential Link** (`RS485`) - A/B antiphase, 120 ohm both ends, common-mode noise rejected
- **SPMI Bus (1.8 V)** (`SPMI`) - MIPI two-wire: 1.8 V SCLK 5 MHz + SDATA, 33 ohm into 15 pF

### Residential & commercial

- **240/120 V Service** (`Split`) - Centre-tapped pole transformer, unbalanced legs, neutral
- **120 V Branch Circuits** (`Branch`) - #14 vs #10, 100 ft, 12 A: the NEC 3 % voltage drop
- **AC Compressor Start** (`ACstart`) - LRA 104 A on a weak service: a 7 % flicker dip
- **Rooftop Solar Backfeed** (`Solar`) - 7.6 kW export raises the PCC (IEEE 1547 / C84.1)
- **480Y/277 V Service** (`480Y`) - 3-phase 30 hp motor plus 277 V lighting
- **208Y/120 V Panel** (`208Y`) - Unbalanced 20/12/6 A and the shared neutral (NEC 220.61)
- **Power Factor Correction** (`PFC`) - 0.75 -> 0.95 pf with a switched 478 uF bank
- **Standby Generator Transfer** (`ATS`) - Utility drops, the generator picks the load up (NEC 700)

### Grid standards & methods

- **N-1 Contingency** (`N-1`) - Two 345 kV circuits: open one and watch the P0 envelope break
- **IBR Ride-Through** (`IBR`) - PRC-029-1 / NOGRR-245: a 150 ms fault at the POI
- **AEP BOLD vs Conventional** (`BOLD`) - Compact phasing lowers Zc and raises SIL by 62 %
- **Extreme Temperature Derating** (`Derate`) - TPL-008-1: conductor R rises with the Tmp slider
- **Facility Rating (limiting element)** (`FacRt`) - FAC-008-5: the CT, not the conductor, sets the rating
- **Kron Reduction (Y to delta)** (`Kron`) - Eliminating an interior bus leaves the boundary identical
- **R/X Ratio and Decoupling** (`R/X`) - Why fast decoupled power flow diverges on feeders
- **Governor Droop & Swing Equation** (`Gov`) - BAL-001-TRE-2 frequency nadir on an op-amp patch
- **Supervised Alarm Loop** (`PIDS`) - CIP-014-2: four states on one pair into the RTU

### Hardware engineering

- **Buck Converter** (`Buck`) - 12 V input at 100 kHz, 6 V ideal and about 5.44 V simulated
- **Boost Converter** (`Boost`) - Vout = Vin/(1-D): 5 V to 10 V
- **Buck-Boost Converter** (`BuckB`) - Inverted output, above or below the input
- **Cuk Converter** (`Cuk`) - Capacitive transfer: both currents continuous
- **Two-Phase Interleaved Buck** (`2Ph`) - 180 deg phases cancel ripple (the CLVR idea)
- **Power Delivery Network** (`PDN`) - Bulk, ceramic and plane inductance against a load step
- **Input vs Output Capacitance** (`Ccomp`) - Same cap, two places, very different result
- **Impedance Matching** (`Zmatch`) - 5 / 50 / 500 ohm on a 50 ohm source
- **Signal Reflections** (`Refl`) - 50 ohm, 400 ns line, terminated or not
- **Transmission Line (real delay)** (`TLdly`) - One 5 ns cable, three terminations, actual propagation
- **Loop Stability & Phase Margin** (`Loop`) - The same stage with and without compensation
- **CCM vs DCM** (`CCMDCM`) - Same duty, two loads: continuous and discontinuous

### Ideal vs real models

- **Ideal vs Real Source** (`IdSrc`) - Internal resistance: the terminal voltage sags
- **Ideal vs Real Diode** (`IdDio`) - 0.7 V brick wall against the Shockley knee
- **Ideal vs Real Capacitor** (`IdCap`) - ESR turns the ripple triangle into a square step
- **Ideal vs Real Inductor** (`IdInd`) - Winding resistance damps the ring
- **Ideal vs Real Op-Amp** (`IdOA`) - Gain-bandwidth and slew rate against infinity
- **Ideal vs Real BJT** (`IdBJT`) - The Early effect moves the operating point
- **Ideal vs Real MOSFET** (`IdMOS`) - Channel-length modulation is not a rounding error
- **Op-Amp Error Sources** (`OAerr`) - Offset and bias current at DC, and how to cancel them
- **Named Parts: MOSFET Switches** (`Parts`) - 2N7000 / 2N7002 / IRF540N doing the same job
- **Ceramic DC Bias** (`Cbias`) - The same 10 uF X5R at 0, 2 and 5 V of bias

### Interview, battery and sensor circuits

- [Interview circuits](#interview-circuits), [battery instruments](#battery-instruments-and-loads) and [sensors](#sensors-and-data-conversion) are listed with their notes below

## Power systems

![345 kV line](../screenshots/auto/line_345kv.png)

These use real per-mile conductor data and Texas voltage levels. The sources are in [RESEARCH_TEXAS_GRID.md](RESEARCH_TEXAS_GRID.md) and [RESEARCH_AEP_PC.md](RESEARCH_AEP_PC.md). Parts made for them:

- **Transmission line** (`TLine`): length in miles with per-mile R, X and B. Model 0 is resistance only, 1 is series R-L and 2 is a nominal pi.
- **Transformer**: reflects current as well as voltage, so currents agree at every voltage level.
- **Spark gap**: breaks down at 3 kV/mm, conducts through `R arc`, and stops when the current falls below its hold level.
- **Toroid**: a Tesla coil topload whose capacitance follows its two diameters. Corona appears above about 50 kV.
- **HP load** (`R_HP`): a resistor with no thermal limit, for loads and faults that take kilowatts to megawatts. Its label shows the power, for example `198 Ohm 221 MW`.
- **3-phase source**: A, B and C at 0, −120 and +120 degrees with a common neutral, and series R and L in each phase.

![Tesla coil](../screenshots/auto/tesla_coil.png)

The three Tesla coils share a neon sign transformer, a spark gap, a tank capacitor, a secondary coupled at k = 0.2 and a streamer gap to a grounded rod. One is tuned, one is retuned for a bigger toroid and one is left out of tune.

## Protection and control

![87 line differential](../screenshots/auto/relay_differential.png)

A timed switch applies the fault, so one scope screen shows the system before the fault, the fault and the relay's decision. The design numbers are in [RESEARCH_AEP_PC.md](RESEARCH_AEP_PC.md).

- **CT + 50/51 Overcurrent**: a 600:5 CT into a 1 ohm burden, a diode peak hold and a comparator that picks up at 738 A.
- **87 Line Differential**: two CTs in opposition. A fault between them trips. A fault beyond them does not.
- **21 Distance Zone 1**: compares the current through a replica impedance with the line voltage. A fault at 40% of the line trips. One at 100% is left to zone 2.
- **50BF Breaker Failure**: a trip signal with current still flowing starts a 150 ms timer.
- **SIL Loading**, **Series Compensation** and **765 kV Line**: a flat voltage profile at surge impedance loading, a 20% sag at twice that, and a 50% series capacitor that restores it.

## Grid standards

![Governor droop](../screenshots/auto/governor.png)

Nine circuits built from utility technical reports. The citations and numbers are in
[RESEARCH_GRID_STANDARDS.md](RESEARCH_GRID_STANDARDS.md).

- **N-1 Contingency** - NERC TPL-001-5.1: two 345 kV circuits at 0.970 pu; open one breaker and the
  bus goes to 0.925 pu, below the P0 floor but inside the 0.92-1.05 post-contingency envelope.
- **IBR Ride-Through** - PRC-029-1 / ERCOT NOGRR-245 / IEEE 2800: a 150 ms fault holds the point of
  interconnection near 0.29 pu while the inverter keeps injecting. Open its breaker for the legacy trip.
- **AEP BOLD vs Conventional** - the same 150 mi corridor at 600 MW built twice. Compact phasing takes
  Zc from 262 to 162 ohm, SIL from 454 to 735 MW (+62 %), and the bus from 0.921 to 0.989 pu - and with
  no series capacitors there is no sub-synchronous resonance to worry about.
- **Extreme Temperature Derating** - TPL-008-1 / PUCT 25.55: a real 4030 ppm/degC aluminium conductor
  driven by the status-bar **Tmp slider**, plus a switchable summer air-conditioning block.
- **Facility Rating** - FAC-008-5: four elements in one path; at 500 A only the CT crosses 100 %, so it
  sets the rating no matter how strong the conductor is.
- **Kron Reduction** - a Y network and its delta equivalent driven identically; the boundary voltages
  match to the last digit (91.38 V and 81.59 V on both halves).
- **R/X Ratio and Decoupling** - a transmission branch at R/X = 0.09 beside a feeder at R/X = 1.5:
  the cross-coupling that makes fast decoupled power flow diverge below 100 kV.
- **Governor Droop & Swing Equation** - BAL-001-TRE-2 patched as an op-amp analog computer (1 V = 1 Hz).
  A 0.05 pu load step gives a -0.168 Hz nadir and settles at -0.143 Hz, the analytic -0.05/(1/R + D).
- **Supervised Alarm Loop** - CIP-014-2: one twisted pair into the substation RTU carrying four
  distinguishable states, so a cut or a short cannot look like "all clear".

| | |
|---|---|
| ![N-1 contingency](../screenshots/auto/n1_contingency.png) Open a breaker and watch the bus leave the P0 envelope | ![AEP BOLD](../screenshots/auto/bold_line.png) BOLD against a conventional 345 kV line, same corridor and load |
| ![Kron reduction](../screenshots/auto/kron.png) Y and delta halves overlay exactly | ![Supervised loop](../screenshots/auto/pids_loop.png) Four states on one pair into the RTU |

## Texas voltages, homes and businesses

![Texas voltage ladder](../screenshots/auto/tx_ladder.png)

Every voltage level between a Texas generator and a house has a circuit. The standards, conductor data
and exceptions are in [RESEARCH_ERCOT_STANDARDS.md](RESEARCH_ERCOT_STANDARDS.md).

- **765 kV** (AEP backbone, outside ERCOT) - **345 kV** (ERCOT's highest transmission voltage, the CREZ
  build-out) - **138 kV** - **69 kV** subtransmission - **34.5 kV** wind collector - **13.8 kV**
  industrial primary - **12.47Y/7.2 kV** distribution - **4.16 kV** plant motor bus - **480Y/277 V** and
  **208Y/120 V** commercial - **240/120 V** residential.
- The **Texas Voltage Ladder** puts 345 / 138 / 69 / 12.47 kV and the 240 V service on one canvas with a
  tap load at each level, and the scope shows all five at once in Stack + Fit (each band with its own
  V/div in the tag). Its 69/12.47 kV transformer runs its LTC 8 steps up (+5 %); set it back to neutral
  and the house drops to 112 V, below ANSI C84.1 Range A.
- **Residential & commercial**: the centre-tapped 240/120 V service (and the open-neutral failure), the
  NEC 3 % branch-circuit rule on #14 vs #10, AC compressor start flicker, rooftop solar raising the point
  of common coupling, 480Y/277 V and 208Y/120 V panels, power factor correction with a switched capacitor
  bank, and an NEC 700 open-transition generator transfer.

| | |
|---|---|
| ![240/120 V service](../screenshots/auto/res_service.png) The centre-tapped pole transformer: L1 and L2 180 degrees apart | ![AC compressor start](../screenshots/auto/ac_start.png) Locked-rotor current sags the panel 7 % - motor-start flicker |
| ![CREZ wind collector](../screenshots/auto/wind_collector.png) 34.5 kV strings into a 345 kV POI, and the collector voltage rise | ![Power factor correction](../screenshots/auto/pfc.png) A shunt in the supply return: 120 A falls to 95 A when the bank closes |

`template_smoke --std-test` measures 19 steady-state buses and reports each against its band (ERCOT
Planning Guide 4 / NERC TPL-001-5.1 P0 at 0.95-1.05 pu, ANSI C84.1 Range A at 114-126 V, NEC 210.19(A)
at 3 % on a branch).

## IC inputs and outputs

Thirteen circuits show what a GPIO pin is made of and how it connects to the outside. Each one probes the main signals, and its note says what to change to break it.

| | |
|---|---|
| ![I2C bus](../screenshots/auto/i2c_bus.png) I2C SDA: master and slave open-drain, the line is LOW when either pulls | ![RS-485](../screenshots/auto/rs485.png) RS-485: A/B carry the data plus 1 V of common-mode noise, the receiver sees only A-B |
| ![High-side switch](../screenshots/auto/high_side.png) High-side PMOS switch driven from 3.3 V through an NPN | ![GPIO input](../screenshots/auto/gpio_input.png) Pull-up input, button, RC debounce, inverter |
| ![Two-stage amp](../screenshots/auto/two_stage_fit.png) Scope **Fit**: 10 mV input and 130 mV output on 6 V DC, each band on its own scale | ![SPI](../screenshots/auto/spi.png) SPI at 10 MHz through 33 ohm into 200 pF of cable |
| ![Single-tuned amplifier](../screenshots/auto/single_tuned_amp.png) Single-tuned (LC collector load) amplifier | ![SR latch](../screenshots/auto/sr_latch.png) SR latch from cross-coupled NOR gates |

## Interview circuits

Circuits for the questions hardware interviews ask, each with an answer you can check. If another circuit already covers a topic, the note names it.

### Instruments and scope

The circuit is fine, and the reading is wrong because of how it was taken.

- **Probe Compensation** (`PrbCmp`) - under, correct and over on one 1 kHz CAL square. The
  trimmer sets 9M x Cp = 1M x 15 pF; get it wrong and you see ringing that is not there
- **Probe Loading (1x vs 10x)** (`PrbLd`) - a 1 MHz square out of 10 k: 3.3 Vpp bare, 0.77 Vpp
  once a 1x probe's 100 pF is on the node
- **Ground Lead Ringing** (`GndLd`) - a 6 inch clip is 150 nH and rings at 119 MHz against the
  probe tip; a half-inch spring tip is 15 nH and does not
- **Scope Input: 1 M vs 50 ohm** (`InpZ`) - a generator marked 1 V is 1 V *into 50 ohms*. Leave
  the scope on 1 M and the cable end is open: you read 2 V and blame the generator
- **AC Coupling: 200 mV on 12 V** (`ACcpl`) - the ripple you cannot see at 5 V/div, and the
  0.1 uF into 1 M that lets you turn the gain up
- **Current Sense: High vs Low Side** (`Isense`) - burden voltage, ground lift, common mode,
  and why a short to ground is invisible to a low-side shunt
- **4-Wire (Kelvin) Sensing** (`Kelvin`) - a 10 mohm shunt with 50 mohm leads reads 110 mohm
  two-wire and 10 mohm four-wire, because the sense leads carry no current

### Power and converters

- **Discrete Buck, Node by Node** (`BuckN`) - an IRF9540N, an NPN driving its gate and a
  Schottky catching the current, so the gate, switch node, inductor and output each have their
  own waveform to explain
- **LDO vs Switcher** (`LDOsw`) - 12 V to 5 V at 1 A both ways, with an ammeter in each input:
  about 980 mA and 7 W of heat, against about 420 mA
- **Bootstrap High-Side Drive** (`Boot`) - C_boot rides the switch node to 23 V so an N-channel
  gate can sit above the rail, and the second copy holds the node high until the cap drains and
  the high side turns itself off. This is why a bootstrapped buck has a maximum duty cycle

### I/O and signal integrity

- **Termination: none / series / parallel** (`Term`) - one driver, one 50 ohm line, three
  endings. Unterminated the far end doubles to 4.4 V; series 33 ohm gives a clean 3.3 V and
  absorbs what comes back; parallel 50 ohm is cleanest and costs the receiver a third of its
  amplitude forever
- **Pull-up Sizing** (`PullUp`) - 10k / 4.7k / 1k against 400 pF: 8.8 us at 330 uA, 4.1 us at
  700 uA, 880 ns at 3.3 mA. Both ends of the I2C specification, and why the bus is capped at
  400 pF
- **Ground Bounce** (`Bounce`) - 330 mA in a nanosecond through 5 nH of shared return swings
  the chip's ground 2.2 V pk-pk, and the pin that is holding LOW moves with it
- **Crosstalk** (`Xtalk`) - the same 6.6 pC of coupled charge into a 10 k victim (0.94 V for
  70 ns) and a 10 ohm one (76 mV, gone). Coupling is only a fault when the victim lets it be
- **ESD Clamp Diodes** (`ESD`) - 6 V into a 3.3 V pin: through 1 k it sits at 3.85 V and pushes
  current into the rail, which is how a live signal back-powers a board that is switched off

### Fundamentals

- **The Two-Capacitor Problem** (`CapE`) - 100 uF at 10 V switched onto an equal empty one.
  Both end at 5 V and half the energy is gone, and it is the same half through 1 ohm as
  through 100
- **The Miller Effect** (`Miller`) - two identical common-source stages at 1 MHz; the one with
  10 pF of C_gd sees 130 pF at its input and is down to a seventh of the other
- **BJT or MOSFET as a Switch** (`SwSel`) - V_CE(sat) against I x R_DS(on), and what each
  costs: continuous base current, or gate charge per edge. R_DS(on) is 3.4 ohm at V_GS = 5 V,
  not the data sheet's 1.2 at 10 V
- **Hot-Plug Inrush** (`Inrush`) - 1000 uF meeting 12 V through a closing connector: 200 A that
  falls with a 60 us time constant, or 2.5 A through a 4.7 ohm limiter

## Battery instruments and loads

The stages of a battery tester: the load that discharges a cell, the two stages that charge it, the sensor that stops the charge when it gets hot, and a stand-in for the cell.

- **E-Load: Constant Current Sink** (`ELoad`) - the circuit an electronic load is built round.
  An op-amp holds the sense resistor at a reference, so the current is V_ref / R_sense and the
  cell's voltage does not enter into it: 3.2 V across 3.2 ohm is 1 A
- **E-Load: Constant Resistance** (`ELoadCR`) - the same sink with the reference taken from a
  90k/10k divider off the cell instead of a fixed source. The current now tracks the cell, so
  V/I stays at R_sense/k = 10 ohm however far it sags
- **E-Load: Constant Voltage** (`ELoadCV`) - holds its own terminal at a setpoint and takes
  whatever that needs. The inputs go the opposite way round from the current sink, because a
  terminal that is too high needs MORE current to pull it down. 7.4 V behind 4.4 ohm held at
  3.0 V is exactly 1 A
- **LiPo Charger: CC Stage** (`ChgCC`) - a high-side IRF9540 passing 1.1 A, with the sense
  resistor in the RETURN leg where one op-amp can read it against ground. A high-side sense
  would need a difference amp and its CMRR
- **LiPo Charger: CV Stage** (`ChgCV`) - 4.20 V from two LM317s in cascade, the first dropping
  15 V to about 8 so the heat is split between two packages. 200 mA into 21 ohm
- **BMI: NTC Thermal Cutout** (`ThermCut`) - a 10k NTC against a 10k resistor on 6 V, compared
  with 2.4 V. Drag the **Tmp** slider at the bottom of the window past 35 C and the comparator
  flips; that edge is what stops the charge
- **BMI: Supercap Cell Simulator** (`SupCap`) - 0.1 F charging through 2 ohm with 10 ohm across
  it, settling at 4.167 V. The supply is stepped rather than held, because a solver starts a
  capacitor at its operating point and a DC rail would show the answer with no curve
- **BMI: CC Output (LM317 current source)** (`CCout`) - one resistor around an LM317 makes a
  current source
- **BMI: Over-current Trip** (`OCP`) - sense, threshold and relay: the load is disconnected
- **BMI: Switching Rail (MC34063)** (`Rail`) - a divider sets the output voltage
- **BMI: Full Instrument** (`BMI`) - the window comparator, the enable and the pass device
- **Battery Packs: 1S to 4S** (`Packs`) - the same LiPo cell wired one to four deep
- **Battery: 25C vs 100C** (`C-rate`) - two packs with the same label into the same load
- **Battery Chemistries Compared** (`Chem`) - alkaline, NiMH, LiFePO4 and Li-ion into one load
- **Charging by Chemistry** (`Charge`) - the charge voltage and taper for each chemistry
- **Lead-Acid: Bulk, Absorption, Float** (`3Stage`) - the three stages of a lead-acid charger

**My Circuits** also has **BMI**, the discharge stage as first drawn, with its feedback reversed.
It latches. Compare it with **E-Load: Constant Current Sink**, which has the same parts and the feedback the right way round.

## Sensors and data conversion

These come from the [EE_Review](https://github.com/jfalvarez1/EE_Review) course. `--ee-test` checks them against the course's published values.

- **Strain Gauge Bridge** (`Strain`) - four 350 ohm arms across 5 V with R3 strained to 353.5,
  which is 5 milli-strain on a gauge factor of 2. The reference half sits at exactly 2.5 V and
  the strained half at 2.51244, so the output is 12.44 mV - a quarter of a percent of the
  excitation, which is why the x100 amplifier is not optional. Both halves drift together with
  temperature
- **Thermocouple: Cold Junction** (`TC-CJC`) - a Type K junction makes ~40 uV per degree between
  its hot end and its cold end, which is a *difference* and never a temperature. Hot at 300 C
  with terminals at 25 C is 11.00 mV, and a gain of 100 reads 1.100 V: 275 C, wrong by exactly
  the ambient. The second chain adds 1.00 mV back and reads 1.200 V. Wire that compensation
  backwards and the error doubles instead of vanishing
- **R-2R Ladder DAC** (`R2R`) - four bits set to 1010, so 10 of 16 and the output is 3.125 V.
  The ladder presents the same resistance at every node, so
  each bit contributes exactly half the one above it.
  RTERM carries no current, because the buffer draws none, so `out` sits at V(n3)
- **String DAC: DNL and INL** (`StrDAC`) - four taps off 2.5 V that should each be a quarter,
  except R3 is 1.5k where the others are 1k. The step
  from t1 to t2 becomes 1.33 LSB instead of 1, and t2 lands 138.9 mV above where its code says.
  A step over 2 LSB would skip a code entirely. Set R3 to 1k and all three errors go to zero

## Ideal and real parts

| | |
|---|---|
| ![Ideal vs real capacitor](../screenshots/auto/id_cap.png) ESR turns the ripple triangle into a square step | ![Ideal vs real op-amp](../screenshots/auto/id_opamp.png) Gain-bandwidth, then slew rate: the sine leaves as a triangle |
| ![Ideal vs real inductor](../screenshots/auto/id_ind.png) Winding resistance takes the ring from zeta 0.05 to 0.30 | ![Ideal vs real diode](../screenshots/auto/id_diode.png) The 0.7 V brick wall against the Shockley knee |
