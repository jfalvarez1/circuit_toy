# Built-in circuits

There are 214 circuits in the **Circuits** tab, grouped by topic. Type in the filter box to find one. Each loads running, with probes on its input and output and a note that gives the main equation, why the circuit works and one thing to try. [Schematics](SCHEMATICS.md) has a drawing of every one.

**The list:** [all circuits by group](#all-circuits)

**Notes on a set:** [Power systems](#power-systems) · [Protection](#protection-and-control) · [Grid standards](#grid-standards) · [Texas voltages](#texas-voltages-homes-and-businesses) · [IC inputs and outputs](#ic-inputs-and-outputs) · [Interview circuits](#interview-circuits) · [Batteries](#battery-instruments-and-loads) · [Sensors and data conversion](#sensors-and-data-conversion) · [Ideal and real parts](#ideal-and-real-parts)

## Screenshots

<table>
<tr>
<td width="50%"><img src="../screenshots/auto/rc_lowpass_sweep.png" alt="RC low-pass sweep"><br>RC low-pass with a 100 Hz-20 kHz sweep and tracking scope</td>
<td width="50%"><img src="../screenshots/auto/wien_oscillator.png" alt="Wien oscillator"><br>Wien bridge oscillator</td>
</tr>
<tr>
<td width="50%"><img src="../screenshots/auto/grid_chain.png" alt="Grid chain"><br>18 kV generator to a 240 V house</td>
<td width="50%"><img src="../screenshots/auto/ferranti.png" alt="Ferranti"><br>Ferranti rise on an open 200-mile line</td>
</tr>
<tr>
<td width="50%"><img src="../screenshots/auto/line_model_ladder.png" alt="Line model ladder"><br>The same line as R, R-L and pi</td>
<td width="50%"><img src="../screenshots/auto/relaxation_osc.png" alt="Relaxation oscillator"><br>Op-amp relaxation oscillator</td>
</tr>
<tr>
<td width="50%"><img src="../screenshots/auto/relay_overcurrent.png" alt="50/51 overcurrent"><br>CT + 50/51 overcurrent relay</td>
<td width="50%"><img src="../screenshots/auto/relay_distance.png" alt="21 distance"><br>21 distance zone 1 reach</td>
</tr>
<tr>
<td width="50%"><img src="../screenshots/auto/breaker_failure.png" alt="50BF"><br>50BF breaker-failure timer</td>
<td width="50%"><img src="../screenshots/auto/line_765kv.png" alt="765 kV"><br>AEP 765 kV line at SIL</td>
</tr>
<tr>
<td width="50%"><img src="../screenshots/auto/three_phase_balanced.png" alt="Three-phase"><br>Balanced three-phase Y (A, B, C, neutral)</td>
<td width="50%"><img src="../screenshots/auto/six_pulse_rectifier.png" alt="6-pulse"><br>Three-phase six-pulse rectifier</td>
</tr>
<tr>
<td width="50%"><img src="../screenshots/auto/triangle_square_gen.png" alt="Triangle/square"><br>Bistable + integrator triangle/square generator</td>
<td width="50%"><img src="../screenshots/auto/function_generator.png" alt="Function generator"><br>Triangle-to-sine diode shaper (function generator)</td>
</tr>
<tr>
<td width="50%"><img src="../screenshots/auto/colpitts.png" alt="Colpitts"><br>MOSFET Colpitts at 712 kHz</td>
<td width="50%"><img src="../screenshots/auto/ring_oscillator.png" alt="Ring"><br>Five-inverter ring oscillator</td>
</tr>
<tr>
<td width="50%"><img src="../screenshots/auto/hartley.png" alt="Hartley"><br>Hartley (tapped inductor)</td>
<td width="50%"><img src="../screenshots/auto/rlc_ringing.png" alt="RLC ringing"><br>Series RLC step: 90 % overshoot, 199 us ring</td>
</tr>
<tr>
<td width="50%"><img src="../screenshots/auto/damping_ladder.png" alt="Damping ladder"><br>Under / critical / over-damped on one screen</td>
<td width="50%"><img src="../screenshots/auto/opamp_saturation.png" alt="Op-amp saturation"><br>Clipping at the rails and the lost virtual ground</td>
</tr>
<tr>
<td width="50%"><img src="../screenshots/auto/power_plant.png" alt="Power plant"><br>Three-phase power plant: generator, GSU bank, breakers, lines</td>
<td width="50%"><img src="../screenshots/auto/substation.png" alt="Substation"><br>Transmission substation: 345/138 kV autos, feeders, cap banks</td>
</tr>
</table>

Running:

<table>
<tr>
<td width="50%"><img src="../gifs/auto_function_generator.gif" alt="Function generator"><br>Function generator</td>
<td width="50%"><img src="../gifs/auto_three_phase_balanced.gif" alt="Three-phase source"><br>Three-phase source</td>
</tr>
<tr>
<td width="50%"><img src="../gifs/auto_rc_lowpass_sweep.gif" alt="RC filter during a frequency sweep"><br>RC filter during a frequency sweep</td>
<td width="50%"><img src="../gifs/auto_tesla_coil.gif" alt="Tesla coil"><br>Tesla coil</td>
</tr>
<tr>
<td width="50%"><img src="../gifs/auto_relay_differential.gif" alt="Line differential relay tripping"><br>Line differential relay tripping</td>
<td width="50%"><img src="../gifs/auto_breaker_failure.gif" alt="Breaker failure relay"><br>Breaker failure relay</td>
</tr>
</table>

## All circuits

The name in code style is the short name on the button. It also works with `--template`.

### Basics

- **Voltage Divider** (`Div`) - Two equal resistors: half the input comes out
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
- **Phase Shift Osc** (`PhOsc`) - RC phase shift oscillator, about 5.8 kHz
- **Relaxation Osc** (`RelOsc`) - Op-amp Schmitt + RC relaxation oscillator
- **Bistable (Schmitt)** (`Schmit`) - Inverting op-amp bistable: +/-7.5 V thresholds, hysteresis loop
- **Triangle/Square Gen** (`TriSq`) - Bistable + integrator: 5 kHz triangle and square
- **Function Generator** (`FuncGn`) - Triangle -> 2-breakpoint diode shaper -> sine; R sets f, thresholds set A
- **Colpitts (MOSFET)** (`Colpit`) - LC tank C1-C2 capacitive divider, 712 kHz
- **Ring Oscillator** (`Ring`) - Five inverters with RC delay stages, ~139 kHz
- **Hartley (MOSFET)** (`Hartly`) - Tapped-inductor tank L1 + L2 with C: 503 kHz
- **Clapp (MOSFET)** (`Clapp`) - Colpitts with a small series cap setting f: 1.74 MHz
- **555 Astable** (`555`) - The 555 as a block, built from its own comparators and latch
- **Pierce Crystal Oscillator** (`Pierce`) - A real quartz model: motional arm (Ls 100 mH, Cs 25.33 pF,
  Rs 200, Q 314) in parallel with 33 pF of holder. It runs at 100.7 kHz, just above f_s, where the arm
  looks inductive - the only band where the pi network gives the inverter its 180 degrees

### Power supplies

- **Half-Wave Rect** (`HW`) - Half-wave rectifier
- **Bridge Rectifier** (`Brdg`) - Full-wave bridge rectifier with filter
- **Center-Tap Rect** (`CTap`) - Center-tap transformer rectifier
- **AC-DC Supply** (`ACDC`) - Complete AC to DC power supply
- **US 120V-12V** (`US12`) - American 120 V/60 Hz to 14 V DC through a 12 V transformer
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

- **345 kV Line** (`345kV`) - 100-mile 345 kV line, one phase of a 600 MW load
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
- **Transformer Inrush** (`XfInrush`) - The same transformer switched on at the zero and at the crest of the mains

### High voltage

- **Tesla Coil** (`Tesla`) - Spark-gap Tesla coil, 4x13 in toroid, streamer to a rod
- **Tesla Coil (big top)** (`TeslaB`) - Retuned for an 8x24 in toroid: more energy, longer arc
- **Tesla Coil (detuned)** (`TeslaX`) - Big toroid and a primary out of tune: weak output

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
- **AC Compressor Start** (`ACstart`) - LRA 104 A on a weak service: an 8 % flicker dip
- **Rooftop Solar Backfeed** (`Solar`) - A 7.6 kW inverter raises the PCC (IEEE 1547 / C84.1)
- **480Y/277 V Service** (`480Y`) - 3-phase 50 hp motor plus 277 V lighting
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

- **Buck Converter** (`Buck`) - 12 V input at 100 kHz, 6 V ideal and about 5.45 V simulated
- **Boost Converter** (`Boost`) - 5 V input at 100 kHz, 10 V ideal and about 8.9 V simulated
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

<img src="../screenshots/auto/line_345kv.png" alt="345 kV line" width="480">

These use real per-mile conductor data and Texas voltage levels. The sources are in [RESEARCH_TEXAS_GRID.md](RESEARCH_TEXAS_GRID.md) and [RESEARCH_AEP_PC.md](RESEARCH_AEP_PC.md). Parts made for them:

- **Transmission line** (`TLine`): length in miles with per-mile R, X and B. Model 0 is resistance only, 1 is series R-L and 2 is a nominal pi.
- **Transformer**: reflects current as well as voltage, so currents agree at every voltage level. The grid circuits use ideal ones.
- **Spark gap**: breaks down at the [voltage measured for air](DEVICE_MODELS.md#spark-gap), 4.5 kV for 1 mm, conducts through `R arc`, and stops when the current falls below its hold level.
- **Toroid**: a Tesla coil topload whose capacitance follows its two diameters. Corona appears above about 50 kV.
- **HP load** (`R_HP`): a resistor with no thermal limit, for loads and faults that take kilowatts to megawatts. Its label shows the power, for example `198 Ohm 221 MW`.
- **3-phase source**: A, B and C at 0, −120 and +120 degrees with a common neutral, and series R and L in each phase.

<img src="../screenshots/auto/tesla_coil.png" alt="Tesla coil" width="480">

The three Tesla coils share a neon sign transformer, a spark gap, a tank capacitor, a secondary coupled at k = 0.2 and a streamer gap to a grounded rod. One is tuned, one is retuned for a bigger toroid and one is left out of tune.

## Protection and control

<img src="../screenshots/auto/relay_differential.png" alt="87 line differential" width="480">

A timed switch applies the fault, so one scope screen shows the system before the fault, the fault and the relay's decision. The design numbers are in [RESEARCH_AEP_PC.md](RESEARCH_AEP_PC.md).

- **CT + 50/51 Overcurrent**: a 600:5 CT into a 1 ohm burden, a diode peak hold and a comparator that picks up at 725 A RMS.
- **87 Line Differential**: two CTs in opposition. A fault between them trips. A fault beyond them does not.
- **21 Distance Zone 1**: compares the current through a replica impedance with the line voltage. A fault at 40% of the line trips. One at 100% is left to zone 2.
- **50BF Breaker Failure**: a trip signal with current still flowing starts a 150 ms timer.
- **SIL Loading**, **Series Compensation** and **765 kV Line**: a flat voltage profile at surge impedance loading, a 20% sag at twice that, and a 50% series capacitor that restores it.

## Grid standards

<img src="../screenshots/auto/governor.png" alt="Governor droop" width="480">

Nine circuits built from utility technical reports. The citations and numbers are in
[RESEARCH_GRID_STANDARDS.md](RESEARCH_GRID_STANDARDS.md).

- **N-1 Contingency** - NERC TPL-001-5.1: two 345 kV circuits at 0.972 pu; open one breaker and the
  bus goes to 0.925 pu, below the P0 floor but inside the 0.92-1.05 post-contingency envelope.
- **IBR Ride-Through** - PRC-029-1 / ERCOT NOGRR-245 / IEEE 2800: a 150 ms fault holds the point of
  interconnection near 0.30 pu while the inverter keeps injecting. Open its breaker for the legacy trip.
- **AEP BOLD vs Conventional** - the same 150 mi corridor at 600 MW built twice. Compact phasing takes
  Zc from 262 to 162 ohm, SIL from 454 to 735 MW (+62 %), and the bus from 0.925 to 0.991 pu - and with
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
  A 0.05 pu load step gives a -0.169 Hz nadir and settles at -0.143 Hz, the analytic -0.05/(1/R + D).
- **Supervised Alarm Loop** - CIP-014-2: one twisted pair into the substation RTU carrying four
  distinguishable states, so a cut or a short cannot look like "all clear".

<table>
<tr>
<td width="50%"><img src="../screenshots/auto/n1_contingency.png" alt="N-1 contingency"><br>Open a breaker and watch the bus leave the P0 envelope</td>
<td width="50%"><img src="../screenshots/auto/bold_line.png" alt="AEP BOLD"><br>BOLD against a conventional 345 kV line, same corridor and load</td>
</tr>
<tr>
<td width="50%"><img src="../screenshots/auto/kron.png" alt="Kron reduction"><br>Y and delta halves overlay exactly</td>
<td width="50%"><img src="../screenshots/auto/pids_loop.png" alt="Supervised loop"><br>Four states on one pair into the RTU</td>
</tr>
</table>

## Texas voltages, homes and businesses

<img src="../screenshots/auto/tx_ladder.png" alt="Texas voltage ladder" width="480">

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

<table>
<tr>
<td width="50%"><img src="../screenshots/auto/res_service.png" alt="240/120 V service"><br>The centre-tapped pole transformer: L1 and L2 180 degrees apart</td>
<td width="50%"><img src="../screenshots/auto/ac_start.png" alt="AC compressor start"><br>Locked-rotor current sags the panel 8 % - motor-start flicker</td>
</tr>
<tr>
<td width="50%"><img src="../screenshots/auto/wind_collector.png" alt="CREZ wind collector"><br>34.5 kV strings into a 345 kV POI, and the collector voltage rise</td>
<td width="50%"><img src="../screenshots/auto/pfc.png" alt="Power factor correction"><br>A shunt in the supply return: 118 A falls to 94 A when the bank closes</td>
</tr>
</table>

`template_smoke --std-test` measures 19 steady-state buses and reports each against its band (ERCOT
Planning Guide 4 / NERC TPL-001-5.1 P0 at 0.95-1.05 pu, ANSI C84.1 Range A at 114-126 V, NEC 210.19(A)
at 3 % on a branch).

## IC inputs and outputs

Thirteen circuits show what a GPIO pin is made of and how it connects to the outside. Each one probes the main signals, and its note says what to change to break it.

<table>
<tr>
<td width="50%"><img src="../screenshots/auto/i2c_bus.png" alt="I2C bus"><br>I2C SDA: master and slave open-drain, the line is LOW when either pulls</td>
<td width="50%"><img src="../screenshots/auto/rs485.png" alt="RS-485"><br>RS-485: A/B carry the data plus 1 V of common-mode noise, the receiver sees only A-B</td>
</tr>
<tr>
<td width="50%"><img src="../screenshots/auto/high_side.png" alt="High-side switch"><br>High-side PMOS switch driven from 3.3 V through an NPN</td>
<td width="50%"><img src="../screenshots/auto/gpio_input.png" alt="GPIO input"><br>Pull-up input, button, RC debounce, inverter</td>
</tr>
<tr>
<td width="50%"><img src="../screenshots/auto/two_stage_fit.png" alt="Two-stage amp"><br>Scope <b>Fit</b>: 10 mV input and 120 mV output on 6 V DC, each band on its own scale</td>
<td width="50%"><img src="../screenshots/auto/spi.png" alt="SPI"><br>SPI at 10 MHz through 33 ohm into 200 pF of cable</td>
</tr>
<tr>
<td width="50%"><img src="../screenshots/auto/single_tuned_amp.png" alt="Single-tuned amplifier"><br>Single-tuned (LC collector load) amplifier</td>
<td width="50%"><img src="../screenshots/auto/sr_latch.png" alt="SR latch"><br>SR latch from cross-coupled NOR gates</td>
</tr>
</table>

## Interview circuits

Circuits for the questions hardware interviews ask, each with an answer you can check. If another circuit already covers a topic, the note names it.

### Instruments and scope

The circuit is fine, and the reading is wrong because of how it was taken.

- **Probe Compensation** (`PrbCmp`) - under, correct and over on one 1 kHz CAL square. The
  trimmer sets 9M x Cp = 1M x 15 pF; get it wrong and you see ringing that is not there
- **Probe Loading (1x vs 10x)** (`PrbLd`) - a 1 MHz square out of 10 k: 3.3 Vpp bare, 0.77 Vpp
  once a 1x probe's 100 pF is on the node
- **Ground Lead Ringing** (`GndLd`) - a 6 inch clip is 150 nH and rings near 119 MHz against the
  probe tip; a half-inch spring tip is 15 nH and hardly does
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
  endings. Unterminated the far end overshoots to 4.6 V; series 33 ohm gives a clean 3.3 V and
  absorbs what comes back; parallel 50 ohm is cleanest and costs the receiver a third of its
  amplitude forever
- **Pull-up Sizing** (`PullUp`) - 10k / 4.7k / 1k against 400 pF: 8.8 us at 330 uA, 4.1 us at
  700 uA, 880 ns at 3.3 mA. Both ends of the I2C specification, and why the bus is capped at
  400 pF
- **Ground Bounce** (`Bounce`) - 330 mA in a nanosecond through 5 nH of shared return swings
  the chip's ground 2.1 V pk-pk, and the pin that is holding LOW moves with it
- **Crosstalk** (`Xtalk`) - the same 6.6 pC of coupled charge into a 10 k victim (0.93 V for
  70 ns) and a 10 ohm one (66 mV, gone). Coupling is only a fault when the victim lets it be
- **ESD Clamp Diodes** (`ESD`) - 6 V into a 3.3 V pin: through 1 k it sits at 3.85 V and pushes
  current into the rail, which is how a live signal back-powers a board that is switched off

### Fundamentals

- **The Two-Capacitor Problem** (`CapE`) - 100 uF at 10 V switched onto an equal empty one.
  Both end at 5 V and half the energy is gone, and it is the same half through 0.1 ohm as
  through 10
- **The Miller Effect** (`Miller`) - two identical common-source stages at 1 MHz; the one with
  10 pF of C_gd sees 120 pF at its input and is down to a seventh of the other
- **BJT or MOSFET as a Switch** (`SwSel`) - V_CE(sat) against I x R_DS(on), and what each
  costs: continuous base current, or gate charge per edge. R_DS(on) is 3.4 ohm at V_GS = 5 V,
  not the data sheet's 1.2 at 10 V
- **Hot-Plug Inrush** (`Inrush`) - 1000 uF meeting 12 V through a closing connector: 200 A that
  falls with a 60 us time constant, or 2.5 A through a 4.7 ohm limiter

## Battery instruments and loads

<img src="../screenshots/auto/bms.png" alt="Battery management system" width="50%">

The battery management system above runs on its own program: it measures, balances and protects three cells. Its control lines and taps are joined by [net names](EDITOR_AND_SCOPE.md#build-a-circuit) such as `BAL1` and `TAP1`. The rest are the stages of a battery tester: the load that discharges a cell, the two stages that charge it, the sensor that stops the charge when it gets hot, and a stand-in for the cell.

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
- **Battery Management System (3 cells)** (`BMS`) - a programmable block reads the current and
  each cell in turn. It drains the fuller cells through 4.7 ohm until all three match, stops the
  charger at 4.20 V per cell or above 45 C, and disconnects the load at 3.2 V per cell or 3 A.
  The digit is the charge left, in tens of percent. The cells hold 40 mAh, so a charge takes
  minutes
- **Battery Packs: 1S to 4S** (`Packs`) - the same LiPo cell wired one to four deep
- **Battery: 25C vs 100C** (`C-rate`) - two packs with the same label into the same load
- **Battery Chemistries Compared** (`Chem`) - alkaline, NiMH, LiFePO4 and Li-ion into one load
- **Charging by Chemistry** (`Charge`) - the charge voltage and taper for each chemistry
- **Lead-Acid: Bulk, Absorption, Float** (`3Stage`) - the three stages of a lead-acid charger

**My Circuits** also has **BMI**, the discharge stage as first drawn, with its feedback reversed.
It latches. Compare it with **E-Load: Constant Current Sink**, which has the same parts and the feedback the right way round.

## Sensors and data conversion

These come from the [EE_Review](https://github.com/jfalvarez1/EE_Review) course. `--ee-test` checks them against the course's published values.

- **Strain Gauge Bridge** (`Strain`) - four 350 ohm arms across 5 V with one strained to 353.5,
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

<table>
<tr>
<td width="50%"><img src="../screenshots/auto/id_cap.png" alt="Ideal vs real capacitor"><br>ESR turns the ripple triangle into a square step</td>
<td width="50%"><img src="../screenshots/auto/id_opamp.png" alt="Ideal vs real op-amp"><br>Gain-bandwidth, then slew rate: the sine leaves as a triangle</td>
</tr>
<tr>
<td width="50%"><img src="../screenshots/auto/id_ind.png" alt="Ideal vs real inductor"><br>Winding resistance takes the ring from zeta 0.05 to 0.30</td>
<td width="50%"><img src="../screenshots/auto/id_diode.png" alt="Ideal vs real diode"><br>The 0.7 V brick wall against the Shockley knee</td>
</tr>
</table>
