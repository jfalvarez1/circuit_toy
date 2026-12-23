# Circuit Toy — analog and digital circuit simulator for Windows

**Circuit Playground** is a free, open-source electronics simulator for Windows. Draw a schematic, connect voltage probes and watch the signal on a real-time oscilloscope. Start with one of 211 guided circuits or import a SPICE netlist.

**[Download the portable Windows app](https://github.com/jfalvarez1/circuit_toy/releases/latest/download/circuit-playground-windows.zip)** · Unzip and run `circuit-playground.exe`. No installer required.

<!-- That link has no version in it on purpose. GitHub resolves /releases/latest/download/<name>
     to whichever release is newest, and CI uploads the zip a second time under this fixed name
     alongside the versioned one, so the link never needs editing and never goes stale. The
     versioned copy stays because the updater asks for it by name. -->

[Latest release and notes](https://github.com/jfalvarez1/circuit_toy/releases/latest) · [All releases](https://github.com/jfalvarez1/circuit_toy/releases) · Automatic updates available since v3.4.0

**Circuit Playground v3.35.0** brings sharper Windows text, scope controls that follow each fitted trace, and clearer wiring across the 211 guided circuits. It also improves battery charging, regulator current readings and simulation resets.

[Browse 211 vector schematics](docs/SCHEMATICS.md) · [Import EE Review circuits](docs/EE_DIRECT.md) · [Release history](https://github.com/jfalvarez1/circuit_toy/releases)

Explore RC filters, op-amps, digital logic, switching power supplies, Tesla coils and power grids. Use triggering, FFT and THD measurements to study signals. The native C and SDL2 app uses modified nodal analysis (MNA) and includes 77 simulator test suites.

The look is deliberately **synthwave** - magenta and cyan on deep violet, a CRT-style graticule
in a recessed bezel, and knobs that look like the front of an instrument from about 1984. It is
an aesthetic choice, and it is also a legible one: every channel has its own colour, and the
scope reads the way a scope reads.

### Save a scalable schematic

On the current `main` build, **SVG** exports the full circuit at any zoom. Wires, symbols, values and test points scale with the page. Text stays selectable in an SVG viewer. Use **BW** first for a black-on-white drawing. To include the live scope trace, select **Cnv+Sc** and take a screenshot.

```powershell
./build/circuit-playground.exe --template "RC Low Pass" --svg rc.svg
./build/circuit-playground.exe --template "Wien Oscillator" --style schematic --svg wien.svg
```

The Windows build also uses higher-resolution font outlines and filtered sizes for the toolbar, canvas and scope. Display scaling and circuit zoom still work independently.

In the spirit of [Paul Falstad's circuit.js](https://www.falstad.com/circuit/), with the sandbox
feel of [The Powder Toy](https://github.com/The-Powder-Toy/The-Powder-Toy) - a shelf of parts, a
blank sheet, and no wrong way to start.

![Circuit Playground schematic editor and real-time oscilloscope for analog and digital circuits](screenshot.png)

![Three RLC step responses with underdamping, critical damping and overdamping](gifs/circuit_example.gif)

### Spotlight Search (Ctrl+K)

Type `SPI 8`, press Enter and click the canvas to place an eight-bit shift register. Select the part to see the stored byte and the logic state at Q. The output resistance defaults to 10 Ω and can be edited in **Properties**.

![Search for SPI 8 and place a shift register](gifs/spotlight_search.gif)

For the current development state and next steps, see [the handoff](docs/HANDOFF.md).
The external course corpus can be checked with
`python tools/spice_run.py <corpus-directory> --output build/corpus.json`; the JSON report keeps
raw diagnostics, including results rejected after the solver prints a small residual.

### Run the EE Review labs

With a local [EE Review](https://github.com/jfalvarez1/EE_Review) checkout, Node.js, Python and
the two compiled executables, run these commands from the Circuit Toy root on Windows.

```powershell
node tools/ee_review.js ../EE_Review out/current
python tools/spice_run.py out/current --output out/current-report.json
./build/circuit-playground.exe --netlist out/current/m01l02.cir
```

Choose a fresh output directory for each export. The exporter reads the course's build tables
and separates alternative AC and pulse experiments. The report counts a table only when every
variant solves at DC without omitted parts, flattened sources, floating nodes or a Newton warning.
Rejected decks give the runner a nonzero exit status. Check transient and frequency behavior
separately. Lessons without build tables are outside this count.

The [import guide](docs/EE_DIRECT.md) explains device models, initial conditions and warnings. To try a different circuit without changing the original, generate the [18 companion experiments](docs/EE_EXAMPLES.md). Each file lists its changes.

The importer flags parallel voltage sources, open inductor ends, low-resistance shunts across coils or crystals, undriven passive networks, current sinks without a DC path, unused op-amp supply rails and a high-side PMOS with its drain on the upper rail of a complementary bridge. `template_smoke --netlist-noise circuit.cir out 100 1000` reports the resistor contribution in V/√Hz at 100 Hz and 1 kHz.

**SPI 8** in the digital palette is a supply-powered eight-bit shift register. Import it with `X1 mosi miso clk cs vcc 0 SHIFT_REGISTER`. It shifts on rising clock edges while `cs` is low and holds its data while deselected. Its output stays driven. The scope frequency readout can now exclude a single long startup gap when at least four subsequent periods agree.

For amplifier experiments, `Q1 c b e EM_2N3904 VAF=100` sets forward Early voltage to 100 V. `XU1 in fb out REAL_OPAMP ISLEW=10u CCOMP=200p` limits slew to 0.05 V/µs using the specified charging current and capacitance. The three-pin model has internal rails. A separate supply on the sheet cannot measure its power.

- `K1 L1 L2 -0.98` models opposite dots without swapping the winding terminals. In the flyback lesson, secondary current is strongest during switch-off. The 500 µs startup run still shows a large switch spike.
- `.scope 10u steps=100000 collector` previews a 10 µs capture at 100 ps between samples. Specify 400 to 100,000 steps or omit the count to start at 16,000. For pulse sources the preview can automatically increase the count to resolve short edges.
- Use `--netlist file.cir --no-ac-preview` for a transient run with no added preview tone. A line such as `VIN in 0 DC 2 AC 1m` then holds at 2 V. The 1 mV magnitude belongs to the AC sweep. The default preview plays a 60 Hz tone for voltage and current sources that specify only a sweep amplitude and optional DC bias. Explicit waveforms such as `SIN` and `PULSE` play in either mode. The `--netlist-trace` commands accept the same switch after the sample count.
- When opening a netlist with `PULSE` or `PWL` and a reactive or semiconductor device, Circuit Toy can take smaller internal steps at edges and where the waveform bends. Use `.option adaptive` to request this for other netlists or `.option fixed_step` to use one step per sample. Adaptive sources use the end of each step. The fixed mode keeps the original start-of-step timing.
- The scope keeps a uniform sample interval of at least 10 ps. The solver can refine an interval down to 0.1 ps and stops after 4096 internal steps per interval. `--state-out` reports `integration_steps`, `step_retries` and `accuracy_limited_steps`. A paused preview also reports each probe's `step_min` and `step_max` across all accepted steps. Shorten the capture to inspect peaks between samples.
- A paused preview keeps every output sample for measurements, Autoset and triggering. On long traces, peak detection keeps each channel's high and low points aligned in time. Deselect components to see probe ranges and warnings in **Properties**. Rise and fall times use the first complete 10–90% or 90–10% transition.
- For an LC startup with `.option zero_inductors`, autonomous RLC and bipolar transistor networks use trapezoidal integration to reduce numerical damping. Real op-amps also use it for the dominant pole when the step resolves the response and the previous state is within the slew and rail limits.
- If a pulse rises or falls in fewer than four sample intervals, the preview warns that a peak could be missed. Hover over **More** in the status bar for the full message. Increase `steps` or shorten the capture, then repeat at a finer step to check the peak.
- `D1 anode cathode DIODE IS=2.52n N=1.752 CJO=4p VJ=1 M=0.4 TT=20n` sets the junction current, depletion capacitance and forward transit time. `TT=0` disables diffusion charge. The `1N4148` preset uses these values, based on a [published model example](https://leda.elfak.ni.ac.rs/education/PEK_Elektronika/literatura/predavanja%20EKS/2019-20/05/LTSpice%20-%20uputstvo.pdf#page=7) with an assumed 1 V junction potential. Actual recovery time depends on the circuit. Series resistance and reverse breakdown are outside this approximation.
- `Q1 c b e EM_NPN IKF=50m IKR=0.5m` adds forward and reverse [high-current gain roll-off](https://www.mathworks.com/help/simscape-electrical/ref/spicenpn.html) to the transport current and small-signal gain. Omit either parameter to leave that direction unchanged. For transistors with forward transit time, stored diffusion charge follows the same base-charge factor as the current. The forward Early term uses the intrinsic base-to-collector voltage.
- `Q1 c b e NPN PMAX=5` specifies 5 W dissipation at 25 °C. The thermal model derates linearly to zero at 150 °C. The [2N3904](https://www.onsemi.com/download/data-sheet/pdf/2n3904-d.pdf) and [2N3906](https://www.onsemi.com/pdf/datasheet/2n3906-d.pdf) use 625 mW at 25 °C. **BJT OVERLOAD** flags DC or mean power above a package rating or the bench default. When base drive dominates, the report includes the current and the part of the total dissipated in the model's base resistance.
- Generic netlist transistors have no assumed package rating or failure time. **BJT DISSIPATION** lists up to two of the largest readings separately. Select a transistor to see its instantaneous dissipation. A missing rating leaves overload status unknown. These readings count only power lost as heat in the base and collector resistances, the junctions and the collector current. Charging a junction moves energy without dissipating it, so on an abrupt start or a fast edge only the loss its current causes in those resistances counts. Capture summaries include the highest sampled dissipation and its time-weighted mean. A single peak cannot establish whether a pulse meets a device's safe operating limits.
- The 2N3904 and 2N3906 presets follow the typical curves in their data sheets from 0.1 to 100 mA. Gain falls at high and low current, saturation voltage rises with collector current through a series collector resistance, and gain, base-emitter voltage and leakage change with ambient temperature. Gain at 125 °C reads too high above 50 mA, and storage time at 100 mA reads two to three times too long. A real part's gain can lie anywhere from 100 to 300 at 10 mA.
- The simplified course models `EM_NPN`, `EM_PNP`, `EM_2N3904` and `EM_2N3906` use the fixed thermal voltage of 25.852 mV in the course calculations. For a physical temperature sweep, select a nonideal model. Ambient temperature still affects package derating.
- If the base path, including its series resistance and junction currents, accounts for more than half the reported power, the warning includes the base current magnitude. A transient preview reports its time average over the capture. Check for a low-resistance path through forward-biased base junctions, especially when the collector voltage is close to the emitter voltage.
- `D1 0 out VARACTOR CJO=50p VJ=0.75 M=0.5` models a tunable diode. In reverse bias its capacitance is `CJO / (1 + Vreverse / VJ)^M`. The example falls from 50 pF at zero bias to 25 pF at 2.25 V reverse bias. Edit the parameters in **Properties** and read **Last C** after a simulation. The same model works in AC analysis and transient previews.
- `M1 d g s NMOS W=1m L=1u TOX=20n CGSO=100p CGDO=200p` sets the oxide thickness in metres and the two gate overlaps in F/m. These options enable the non-ideal model. The body connects to the source, so the gate still draws charging current in accumulation.
- `M1 d g s NMOS CGS=800p CGD=50p CDS=200p` sets fixed terminal capacitances. Specify both gate values together. They replace the geometry model and cannot be combined with `TOX`, `CGSO` or `CGDO`. You can set `CDS` independently. The gate capacitance switch leaves it active.
- `M1 d g s NMOS CGS=800p CGD=40p CGD0=400p VGD=2` makes gate-drain capacitance voltage dependent. For reverse gate-drain bias of magnitude `v`, the capacitance is `CGD + (CGD0 - CGD)/(1 + v/VGD)^2`. It stays at `CGD0` in forward bias. Supply `CGD0` and `VGD` together using a lumped gate model. The polarity reverses for PMOS.
- `M1 d g s NMOS CDS=30p CDS0=180p VDS=2` uses the same curve for drain-source capacitance, with maximum `CDS0` at zero drain bias and floor `CDS`. Integrating the curve from 0 to 8 V gives 480 pC in this example. Supply the drain-source contribution separately from `CGD` to avoid counting reverse transfer twice.
- The generic `POWER_NMOS` and `POWER_PMOS` switch models use an assumed width to set on-resistance. They default to **External only** for gate capacitance. Use the **Gate C** switch to enable the geometry estimate, or choose a named device with known capacitances.
- When the two channels of a complementary switch are on together, a paused capture reports the number of overlapping steps. The check looks for a PMOS above an NMOS between known DC rails, with each device reaching cutoff during the capture. It reports the pair with the most overlap. Check the gate timing and the pin order.
- A transient preview reports how many steps reached the iteration limit, if any. If you see this warning, shorten the capture or increase the step count and check whether the result changes.
- The trace summary measures rising overshoot from the maximum and falling overshoot from the minimum. It reports `no step` if the net change is at most 1% of the excursion or 1 nV, and `unsettled` if the final tenth varies by more than 2% of the net change.
- For non-ideal MOSFETs other than the two generic power switches, **Gate C** defaults to **Include model**. Choose **External only** when the schematic already supplies all gate capacitance. The switch keeps any capacitors you placed. Use `--external-mos-caps` with `--netlist` to apply the choice to all non-ideal MOSFETs in that session.
- `template_smoke --netlist-trace-dense out/current/m07l02.cir 0.005 400` includes winding, source and resistor currents plus `ic(Q1)`, `ib(Q1)` and `p(Q1)` for BJTs and `id(M1)` and `ig(M1)` for MOSFETs with distinct pins. Positive current enters the named terminal. Each reported current averages one nominal interval. `p(Q1)` is the signed terminal power in watts at the interval endpoint, including stored energy flowing into or out of the device. With ideal sources and no charge at the start, its first sample grows as the time step shrinks. Use `heat(Q1)` for dissipation. Above 50,000 nominal intervals, dense mode skips some rows. Use `--netlist-trace-steps` to integrate across every accepted step.
- Both detailed traces report instantaneous loss in watts as `heat(Q1)` for BJTs, `heat(D1)` for silicon, Zener and Schottky diodes, and `heat(C1)` and `heat(L1)` for nonideal capacitors and inductors. Self-heating MOSFETs and LM741s also report heat and estimated junction temperature in °C, for example `heat(X1)` and `tj(X1)`. These columns use the end of each interval. Add `--temp 50` to any trace command to start at 50 °C ambient. The directive `.option electrical_only` disables thermal updates and hides these columns.
- `template_smoke --netlist-trace-steps example.cir 2.2e-6 550` prints every accepted step, including the first positive-time sample. The last argument sets the nominal sample count in groups of 40. Time spacing can vary. Multiply each current by its own step duration when calculating charge. The peak and minimum summary includes intermediate steps in all trace modes.

Two optional netlist forms let you specify the device model. The existing short forms keep their defaults.

- `X1 in out CRYSTAL 40 12.665147955m 20f 5p` sets motional resistance, inductance and capacitance, followed by parallel holder capacitance. AC analysis includes both arms.
- `X2 plus minus out REAL_OPAMP 100k 0.05` sets gain-bandwidth in Hz and slew rate in V/µs. Append `ROUT=100` to set 100 Ω output resistance. The internal drive obeys the rail and slew limits, so the voltage at the pin also depends on the load.
- `X3 in out out REAL_OPAMP ROUT=75 ISOURCE=10m ISINK=6m` models a follower that can deliver 10 mA and absorb 6 mA. With a 500 Ω load to ground, the current limits constrain the output to +5 V and −3 V. Either omitted limit is disabled. Use positive output resistance with these limits. This simplified output stage omits thermal foldback and current-limit variation with supply voltage.

The optional [32 lab experiments](docs/EE_LABS.md) include alternative wiring, extra parts or different stimuli where needed. Run them separately with `--labs`.

```powershell
node tools/ee_review.js ../EE_Review out/ee-review-labs --labs
python tools/spice_run.py out/ee-review-labs --exe build/tools/template_smoke.exe --output out/ee-review-labs-report.json
./build/circuit-playground.exe --netlist out/ee-review-labs/m14l10.cir
```

To check the built-in library on its own, run
`python tools/gallery_outputs.py build/circuit-playground.exe --output out/gallery.json`.
The test loads each preset in a fresh app, renders the scope, and checks samples inside the
displayed window. The three Tesla examples must capture both polarities of the discharge.

[Four small video examples](examples/ee-review) cover source loading, a jumper and phase lag.
Open any of them with the same `--netlist` option.

## Gallery

[Open the complete gallery of 211 vector schematics](docs/SCHEMATICS.md). Choose a drawing to zoom in on the wiring and read the notes. The RC filter below has a 1 kΩ resistor and a 100 nF capacitor, so its cutoff is about 1.59 kHz.

[![RC low-pass filter with the output measured across the capacitor](docs/schematics/001-rc-low-pass.svg)](docs/schematics/001-rc-low-pass.svg)

### In the simulator

| | |
|---|---|
| ![RC low-pass sweep](screenshots/auto/rc_lowpass_sweep.png) RC low-pass with a 100 Hz-20 kHz sweep and tracking scope | ![Wien oscillator](screenshots/auto/wien_oscillator.png) Wien bridge oscillator |
| ![Grid chain](screenshots/auto/grid_chain.png) 18 kV generator to a 240 V house | ![Ferranti](screenshots/auto/ferranti.png) Ferranti rise on an open 200-mile line |
| ![Line model ladder](screenshots/auto/line_model_ladder.png) The same line as R, R-L and pi | ![Relaxation oscillator](screenshots/auto/relaxation_osc.png) Op-amp relaxation oscillator |
| ![50/51 overcurrent](screenshots/auto/relay_overcurrent.png) CT + 50/51 overcurrent relay | ![21 distance](screenshots/auto/relay_distance.png) 21 distance zone 1 reach |
| ![50BF](screenshots/auto/breaker_failure.png) 50BF breaker-failure timer | ![765 kV](screenshots/auto/line_765kv.png) AEP 765 kV line at SIL |
| ![Three-phase](screenshots/auto/three_phase_balanced.png) Balanced three-phase Y (A, B, C, neutral) | ![6-pulse](screenshots/auto/six_pulse_rectifier.png) Three-phase six-pulse rectifier |
| ![Triangle/square](screenshots/auto/triangle_square_gen.png) Bistable + integrator triangle/square generator | ![Function generator](screenshots/auto/function_generator.png) Triangle-to-sine diode shaper (function generator) |
| ![Colpitts](screenshots/auto/colpitts.png) MOSFET Colpitts at 712 kHz | ![Ring](screenshots/auto/ring_oscillator.png) Five-inverter ring oscillator |
| ![Hartley](screenshots/auto/hartley.png) Hartley (tapped inductor) | ![RLC ringing](screenshots/auto/rlc_ringing.png) Series RLC step: 90 % overshoot, 199 us ring |
| ![Damping ladder](screenshots/auto/damping_ladder.png) Under / critical / over-damped on one screen | ![Op-amp saturation](screenshots/auto/opamp_saturation.png) Clipping at the rails and the lost virtual ground |
| ![Power plant](screenshots/auto/power_plant.png) Three-phase power plant: generator, GSU bank, breakers, lines | ![Substation](screenshots/auto/substation.png) Transmission substation: 345/138 kV autos, feeders, cap banks |

### Reliability Standards & Simulation Methods

![Governor droop](screenshots/auto/governor.png)

Nine templates built directly from utility technical reports, with the citations and numbers in
`docs/RESEARCH_GRID_STANDARDS.md`:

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
| ![N-1 contingency](screenshots/auto/n1_contingency.png) Open a breaker and watch the bus leave the P0 envelope | ![AEP BOLD](screenshots/auto/bold_line.png) BOLD against a conventional 345 kV line, same corridor and load |
| ![Kron reduction](screenshots/auto/kron.png) Y and delta halves overlay exactly | ![Supervised loop](screenshots/auto/pids_loop.png) Four states on one pair into the RTU |

### Texas Voltages, Residential & Commercial

![Texas voltage ladder](screenshots/auto/tx_ladder.png)

Every voltage a Texas electron passes through has a template, and every number is sized against a
published criterion rather than picked to look good - the full table of standards, conductor data and
documented exceptions is in `docs/RESEARCH_ERCOT_STANDARDS.md`:

- **765 kV** (AEP backbone, outside ERCOT) - **345 kV** (ERCOT's highest transmission voltage, the CREZ
  build-out) - **138 kV** - **69 kV** subtransmission - **34.5 kV** wind collector - **13.8 kV**
  industrial primary - **12.47Y/7.2 kV** distribution - **4.16 kV** plant motor bus - **480Y/277 V** and
  **208Y/120 V** commercial - **240/120 V** residential.
- The **Texas Voltage Ladder** puts 345 / 138 / 69 / 12.47 kV and the 240 V service on one canvas with a
  tap load at each level, and the scope shows all five at once in Stack + Fit (each band with its own
  V/div in the tag). Its 69/12.47 kV transformer runs its LTC 8 steps up (+5 %); set it back to neutral
  and the house drops to 112 V, below ANSI C84.1 Range A - which is exactly why LTCs exist.
- **Residential & commercial**: the centre-tapped 240/120 V service (and the open-neutral failure), the
  NEC 3 % branch-circuit rule on #14 vs #10, AC compressor start flicker, rooftop solar raising the point
  of common coupling, 480Y/277 V and 208Y/120 V panels, power factor correction with a switched capacitor
  bank, and an NEC 700 open-transition generator transfer.

| | |
|---|---|
| ![240/120 V service](screenshots/auto/res_service.png) The centre-tapped pole transformer: L1 and L2 180 degrees apart | ![AC compressor start](screenshots/auto/ac_start.png) Locked-rotor current sags the panel 7 % - motor-start flicker |
| ![CREZ wind collector](screenshots/auto/wind_collector.png) 34.5 kV strings into a 345 kV POI, and the collector voltage rise | ![Power factor correction](screenshots/auto/pfc.png) A shunt in the supply return: 123 A falls to 95 A when the bank closes |

`template_smoke --std-test` measures 19 steady-state buses and reports each against its band (ERCOT
Planning Guide 4 / NERC TPL-001-5.1 P0 at 0.95-1.05 pu, ANSI C84.1 Range A at 114-126 V, NEC 210.19(A)
at 3 % on a branch), and pins the measured value so nothing drifts off its design point unnoticed.

### IC I/O & drivers

What a GPIO pin is made of and how it talks to the outside world - twelve templates in the **IC I/O & drivers** group:
push-pull (CMOS) output, open-drain + pull-up, open-collector level shift, the I2C wired-AND bus and the NXP one-MOSFET
level shifter, a debounced pull-up input, low-side (flyback) and high-side (PMOS) load switches, SPI series termination,
UART between 5 V and 3.3 V parts, an RS-485 differential link with common-mode noise, and the 1.8 V SPMI bus. Each one
probes every signal that matters (Stack view) and its text says what to change to break it.

| | |
|---|---|
| ![I2C bus](screenshots/auto/i2c_bus.png) I2C SDA: master and slave open-drain, the line is LOW when either pulls | ![RS-485](screenshots/auto/rs485.png) RS-485: A/B carry the data plus 1 V of common-mode noise, the receiver sees only A-B |
| ![High-side switch](screenshots/auto/high_side.png) High-side PMOS switch driven from 3.3 V through an NPN | ![GPIO input](screenshots/auto/gpio_input.png) Pull-up input, button, RC debounce, inverter |
| ![Two-stage amp](screenshots/auto/two_stage_fit.png) Scope **Fit**: 10 mV input and 130 mV output on 6 V DC, each band on its own scale | ![SPI](screenshots/auto/spi.png) SPI at 10 MHz through 33 ohm into 200 pF of cable |
| ![Single-tuned amplifier](screenshots/auto/single_tuned_amp.png) Single-tuned (LC collector load) amplifier | ![SR latch](screenshots/auto/sr_latch.png) SR latch from cross-coupled NOR gates |


### Interview Prep

<details>
<summary><b>The interview circuits, with the answer to check against</b> - click to expand</summary>

Four groups of templates aimed at the questions a hardware interview actually asks - the kind
Apple, Texas Instruments, Cirrus Logic and National Instruments put to board-level and analog
candidates. Nothing in these groups repeats a circuit that already exists elsewhere in the
library: where the ground is already covered, the notes name the template that covers it, so
"how does a buck converter work" sends you to **Buck Converter** and the interview group adds
the discrete version, the gate drive and the efficiency argument instead.

**Interview: instrumentation & scope** - the measurement questions, where the circuit is fine
and the answer on the screen is wrong because of how it was measured.

- **Probe Compensation** (`PrbCmp`) - under, correct and over on one 1 kHz CAL square. The
  trimmer sets 9M x Cp = 1M x 15 pF; get it wrong and you report ringing that is not there
- **Probe Loading (1x vs 10x)** (`PrbLd`) - a 1 MHz square out of 10 k: 3.3 Vpp bare, 0.77 Vpp
  once a 1x probe's 100 pF is on the node. The probe is part of the circuit
- **Ground Lead Ringing** (`GndLd`) - a 6 inch clip is 150 nH and rings at 119 MHz against the
  probe tip; a half-inch spring tip is 15 nH and does not
- **Scope Input: 1 M vs 50 ohm** (`InpZ`) - a generator marked 1 V is 1 V *into 50 ohms*. Leave
  the scope on 1 M and the cable end is open: you read 2.2 V and blame the generator
- **AC Coupling: 200 mV on 12 V** (`ACcpl`) - the ripple you cannot see at 5 V/div, and the
  0.1 uF into 1 M that lets you turn the gain up
- **Current Sense: High vs Low Side** (`Isense`) - burden voltage, ground lift, common mode,
  and why a short to ground is invisible to a low-side shunt
- **4-Wire (Kelvin) Sensing** (`Kelvin`) - a 10 mohm shunt with 50 mohm leads reads 110 mohm
  two-wire and 10 mohm four-wire, because the sense leads carry no current

**Interview: power & converters**

- **Discrete Buck, Node by Node** (`BuckN`) - an IRF9540N, an NPN driving its gate and a
  Schottky catching the current, so the gate, switch node, inductor and output each have their
  own answer to "draw me the waveform there"
- **LDO vs Switcher** (`LDOsw`) - 12 V to 5 V at 1 A both ways, with an ammeter in each input:
  1 A in and 7 W of heat, against about 440 mA
- **Bootstrap High-Side Drive** (`Boot`) - C_boot rides the switch node to 23 V so an N-channel
  gate can sit above the rail, and the second copy holds the node high until the cap drains and
  the high side turns itself off. This is why a bootstrapped buck has a maximum duty cycle

**Interview: I/O & signal integrity**

- **Termination: none / series / parallel** (`Term`) - one driver, one 50 ohm line, three
  endings. Unterminated the far end doubles to 4.75 V; series 33 ohm gives a clean 3.36 V and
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

**Interview: fundamentals**

- **The Two-Capacitor Problem** (`CapE`) - 100 uF at 10 V switched onto an equal empty one.
  Both end at 5 V and half the energy is gone, and it is the same half through 1 ohm as
  through 100
- **The Miller Effect** (`Miller`) - two identical common-source stages at 1 MHz; the one with
  10 pF of C_gd sees 130 pF at its input and is down to a seventh of the other
- **BJT or MOSFET as a Switch** (`SwSel`) - V_CE(sat) against I x R_DS(on), and what each
  costs: continuous base current, or gate charge per edge. R_DS(on) is 3.4 ohm at V_GS = 5 V,
  not the data sheet's 1.2 at 10 V, which is the whole "logic level" point
- **Hot-Plug Inrush** (`Inrush`) - 1000 uF meeting 12 V through a closing connector: 240 A for
  50 us, or 2.5 A through a 4.7 ohm limiter

</details>

### Battery monitoring & electronic load

<details>
<summary><b>The battery instrument, circuit by circuit</b> - click to expand</summary>

The circuits of a battery instrument: the load that discharges a cell at a set rate, the two
stages that charge it back up, the sensor that stops the charge if it gets hot, and a bench
stand-in for the cell itself. Every one of them has an answer you can check on paper, and the
notes give it.

- **E-Load: Constant Current Sink** (`ELoad`) - the circuit an electronic load is built round.
  An op-amp holds the sense resistor at a reference, so the current is V_ref / R_sense and the
  cell's voltage does not enter into it: 3.2 V across 3.2 ohm is 1 A
- **E-Load: Constant Resistance** (`ELoadCR`) - the same sink with the reference taken from a
  90k/10k divider off the cell instead of a fixed source. The current now tracks the cell, so
  V/I stays at R_sense/k = 10 ohm however far it sags. A constant-resistance mode with no
  multiplier in it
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

**My Circuits** also carries **BMI**, the same discharge stage transcribed from the original
senior-design schematic *without* correction - a P-channel low side with the reference on + and
the sense on -, which is positive feedback and latches. It is there on purpose next to the
corrected one: the parts and their models are identical and only the sign of the loop differs.

</details>

### Sensors & bridges, and data conversion

<details>
<summary><b>The three EE_Review circuits and their published numbers</b> - click to expand</summary>

Three circuits taken from the [EE_Review](https://github.com/jfalvarez1/EE_Review) course,
which ends each lesson with a "Build it in Circuit Toy" table of numbers computed from its own
netlists. Bringing one in here creates a second copy of the same claim, and two copies of a
number drift - so the course's values are checked against these templates on every commit by
`--ee-test`, and if either side changes a component value it fails. Thirteen values, none of
them transcribed twice.

- **Strain Gauge Bridge** (`Strain`) - four 350 ohm arms across 5 V with R3 strained to 353.5,
  which is 5 milli-strain on a gauge factor of 2. The reference half sits at exactly 2.5 V and
  the strained half at 2.51244, so the output is 12.44 mV - a quarter of a percent of the
  excitation, which is why the x100 amplifier is not optional. Both halves drift together with
  temperature, which is the reason for the bridge at all
- **Thermocouple: Cold Junction** (`TC-CJC`) - a Type K junction makes ~40 uV per degree between
  its hot end and its cold end, which is a *difference* and never a temperature. Hot at 300 C
  with terminals at 25 C is 11.00 mV, and a gain of 100 reads 1.100 V: 275 C, wrong by exactly
  the ambient. The second chain adds 1.00 mV back and reads 1.200 V. Wire that compensation
  backwards and the error doubles instead of vanishing, which is what `--ee-test` checks
- **R-2R Ladder DAC** (`R2R`) - four bits set to 1010, so 10 of 16 and the output is 3.125 V.
  Looking back from any node the ladder presents the same resistance, which is the whole trick:
  each bit contributes exactly half the one above it. The four ladder nodes are the lesson.
  RTERM carries no current, because the buffer draws none, so `out` sits at V(n3)
- **String DAC: DNL and INL** (`StrDAC`) - four taps off 2.5 V that should each be a quarter,
  except R3 is 1.5k where the others are 1k. That one resistor is the whole lesson: the step
  from t1 to t2 becomes 1.33 LSB instead of 1, and t2 lands 138.9 mV above where its code says.
  A step over 2 LSB would skip a code entirely. Set R3 to 1k and all three errors go to zero

</details>

### Ideal vs real models

| | |
|---|---|
| ![Ideal vs real capacitor](screenshots/auto/id_cap.png) ESR turns the ripple triangle into a square step | ![Ideal vs real op-amp](screenshots/auto/id_opamp.png) Gain-bandwidth, then slew rate: the sine leaves as a triangle |
| ![Ideal vs real inductor](screenshots/auto/id_ind.png) Winding resistance takes the ring from zeta 0.05 to 0.30 | ![Ideal vs real diode](screenshots/auto/id_diode.png) The 0.7 V brick wall against the Shockley knee |


![Function generator](gifs/auto_function_generator.gif)

![Three-phase](gifs/auto_three_phase_balanced.gif)

![RC sweep](gifs/auto_rc_lowpass_sweep.gif)

![Tesla coil](gifs/auto_tesla_coil.gif)

![Spotlight: type "mosfet", Enter places the NMOS](gifs/auto_spotlight_search.gif)

![87 line differential](gifs/auto_relay_differential.gif)

![50BF breaker failure](gifs/auto_breaker_failure.gif)

## Features

### Extensive Component Library

<details>
<summary><b>Every part, by category</b> - click to expand</summary>

**Sources**
- Ground reference
- DC Voltage Source (adjustable voltage, internal resistance)
- AC Voltage Source (amplitude, frequency, phase, DC offset, frequency sweep)
- DC Current Source (adjustable current)
- Square Wave Generator (frequency, duty cycle, rise/fall time)
- Triangle Wave Generator (frequency, amplitude)
- Sawtooth Wave Generator (frequency, amplitude)
- Noise Source (white noise)
- Arbitrary waveform source (`ARB`) - replays a sample table; load your own x/y coordinate list and the scope draws it in X-Y mode

**Passive Components**
- Resistor (with optional temperature coefficient)
- Capacitor (with ESR, ESL, leakage resistance models)
- Inductor (with DCR, saturation current models)
- Potentiometer (adjustable wiper position 0-100%)
- Photoresistor (light-dependent resistance)
- Thermistor (NTC with beta model)
- Fuse (with current rating, blow state)
- Transformer (primary/secondary turns ratio)

**Diodes**
- Standard Diode (Shockley equation model)
- LED (multiple colors: red, green, blue, yellow, white)
- Zener Diode (adjustable Vz, Rz)
- Schottky Diode (lower forward voltage)
- Photodiode (light-sensitive)
- Varactor (voltage-variable capacitance)

**Transistors - BJT**
- NPN BJT (Ebers-Moll model, adjustable beta, Is, VAF)
- PNP BJT (complementary to NPN)
- Darlington NPN/PNP pairs

**Transistors - FET**
- N-Channel MOSFET (square-law model, Vth, Kn, lambda)
- P-Channel MOSFET (complementary)
- N-Channel JFET (IDSS, VP parameters)
- P-Channel JFET (complementary)
- N-Channel Enhancement MOSFET
- P-Channel Enhancement MOSFET

**Thyristors**
- SCR (Silicon Controlled Rectifier)
- TRIAC (bidirectional thyristor)
- DIAC (trigger diode)

**Op-Amps**
- Ideal Op-Amp (adjustable gain, GBW, slew rate)
- Real Op-Amp model (input/output impedance, rail voltages)
- Rail-to-rail option

**Controlled Sources** - four pins each, named on the canvas: `C+`/`C-` for a voltage-controlled
input, `I+`/`I-` for a current-controlled one, `+`/`-` for the output. The control port is drawn
open where it draws no current and closed where the current passes through a sense element, so
you can tell the two families apart without reading the label.
- VCVS (Voltage Controlled Voltage Source)
- VCCS (Voltage Controlled Current Source)
- CCVS (Current Controlled Voltage Source)
- CCCS (Current Controlled Current Source)

**Switches**
- SPST Switch (single pole, single throw)
- SPDT Switch (single pole, double throw)
- Push Button (momentary)
- Relay (with coil voltage and resistance)

**Logic Gates**
- AND, OR, NOT, NAND, NOR, XOR, XNOR gates
- Adjustable logic levels (V_low, V_high, V_threshold)

**Digital**
- 555 Timer IC (astable/monostable modes)
- 7-Segment Display - every segment lights from its own current, decimal point included
- BCD to 7-segment decoder (7447)
- Counter - four bits, a reset and a carry-out, with a settable modulus
- Flip-Flops

**Wireless**
- Antenna TX - publishes the voltage across itself on a channel number
- Antenna RX - set to the same channel, becomes a source of that voltage (both 50 ohm)

**Display & Measurement**
- LED indicators (multiple colors)
- Lamp (power/voltage ratings)
- Voltmeter (virtual)
- Ammeter (virtual)

**Regulators**
- 7805 (5V fixed regulator with IN/OUT/GND terminal labels)
- 7812 (12V fixed regulator)
- LM317 (adjustable regulator with IN/OUT/ADJ terminal labels)
- TL431 (programmable shunt reference with K/A/REF terminal labels)

**Subcircuits**
- Pin Marker (mark nodes as subcircuit pins with customizable names)
- IC Block (user-defined subcircuit/integrated circuit)

**Other**
- Text Annotation (with font size, bold, italic, underline options)
- Voltage Probe (connect to oscilloscope)

</details>

### Pre-Built Circuit Templates

![Example Circuits](gifs/example_circuits.gif)

<details>
<summary><b>The full template catalogue, group by group</b> - click to expand</summary>

Schematic text is antialiased and drawn in the notation a schematic uses - `10k`, `100nF`,
`170V 60Hz` - and an audit checks that no label lands on a symbol or on another label.

211 ready-made circuits live in the **Circuits** tab of the left panel, grouped by topic
(type in the filter box to find one). Every template carries an on-canvas note with the theory,
the governing equation and a **PROBE:** line; loading one places scope probes on its input and
output, presets time/div and V/div, and starts the simulation. Each template also declares a
*demo contract* (`DemoKind`: low-pass, band-pass, envelope, limiter, oscillator, ...) that the
smoke tests enforce, so the example really shows the behaviour it is named after.

**Basics**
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

**Filters**
- **RC Low Pass** (`LP`) - RC low-pass filter (fc=1.6kHz)
- **RC High Pass** (`HP`) - RC high-pass filter (fc=1.6kHz)
- **RL Low Pass** (`RL-LP`) - RL low-pass filter
- **RL High Pass** (`RL-HP`) - RL high-pass filter
- **Sallen-Key LP** (`S-K`) - 2nd order Sallen-Key low pass filter
- **Active Bandpass** (`BPF`) - Active band pass filter
- **Notch Filter** (`Notc`) - Twin-T 60Hz notch filter
- **RC Band-Pass** (`RC BP`) - Passive RC high-pass into low-pass
- **LC Low-Pass** (`LC LP`) - 2nd-order LC low-pass with load

**Op-amps**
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

**Transistors**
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
- **Darlington Follower** (`Darl`) - beta^2 input resistance: a 100k source still drives 100 ohm
- **MOSFET Transfer Curves** (`IdVgs`) - One gate ramp, three devices: Vth and kn compared
- **MOSFET Output Curves** (`IdVds`) - Drain sweep at three gate voltages: triode to saturation
- **MOSFET Tuned Amplifier** (`MTund`) - Common-source stage with the same 100 kHz LC tank
- **Common Gate (MOSFET)** (`CG`) - Signal into the source, output in phase, low R_in
- **Cascode (MOSFET)** (`Casc`) - CS under CG: high gain, almost no Miller effect
- **MOSFET Differential Pair** (`MDiff`) - Tail resistor sets the current, gates steer it
- **MOSFET Current Mirror** (`MMirr`) - Diode-connected reference copied by a matched device

**Oscillators**
- **Wien Oscillator** (`Wien`) - Wien bridge sine wave oscillator
- **Phase Shift Osc** (`PhOsc`) - RC phase shift oscillator (keep noise on)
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

**Power supplies**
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
- **Neg Clamper** (`Clmp`) - Negative clamper (DC restorer)
- **Zener Clipper** (`ZClip`) - Back-to-back zeners limit the swing
- **Voltage Doubler** (`Dblr`) - Villard/Greinacher diode-capacitor doubler
- **HW Rect + Cap** (`HW+C`) - Half-wave rectifier with smoothing capacitor

**Digital**
- **CMOS Inverter** (`CMOS`) - CMOS logic inverter
- **SR Latch (NOR)** (`SRlat`) - Cross-coupled NOR gates remember S and R pulses
- **CMOS Inverter (VTC)** (`CMOSi`) - Sweep the gates and read the transfer characteristic
- **CMOS NAND (transistor level)** (`CMOSn`) - PMOS in parallel, NMOS in series
- **Transmission Gate** (`TGate`) - Complementary pair vs a lone NMOS pass transistor
- **7-Segment Segment Test** (`7Seg`) - Every segment on its own switch: open one and it goes out
- **BCD Counter to 7-Segment** (`Count`) - Clock, decade counter, decoder, digit: ten counts light every segment
- **Digital Clock (HH:MM:SS)** (`Clock`) - Six digits carry-chained, an AND gate resetting the hours at 24

**Power systems (Texas / ERCOT numbers)**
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

**High voltage**
- **Tesla Coil** (`Tesla`) - Spark-gap Tesla coil, 4x13 in toroid, streamer to a rod
- **Tesla Coil (big top)** (`TeslaB`) - Retuned for an 8x24 in toroid: more energy, longer arc
- **Tesla Coil (detuned)** (`TeslaX`) - Big toroid but the primary was not retuned: weak output

**Transients**
- **RC Step Response** (`RCstp`) - 63 % at one time constant, 10-90 % rise = 2.2 tau
- **RL Step Response** (`RLstp`) - Inductor current rises with tau = L/R
- **RLC Step (Ringing)** (`RLCst`) - Underdamped series RLC: 90 % overshoot, 199 us period
- **RLC Damping Ladder** (`Damp`) - Same L, C with R = 20 / 632 / 2000: under, critical, over

**IC I/O & drivers**
- **Push-Pull Output** (`PPout`) - CMOS totem-pole GPIO: PMOS sources, NMOS sinks, 1 MHz into 20 pF
- **Open-Drain + Pull-up** (`OD`) - Pin only pulls low; 4.7k pull-up makes the slow RC rise
- **Open-Collector Level Shift** (`OC`) - 3.3 V logic drives a 5 V line through an NPN (inverting)
- **I2C Bus (wired-AND)** (`I2C`) - Master and slave open-drain on one SDA, 4.7k / 200 pF
- **I2C Level Shifter** (`I2Clv`) - One NMOS, gate at 3.3 V, pull-ups both sides: 3.3 V <-> 5 V
- **GPIO Input + Debounce** (`Btn`) - Pull-up, button to ground, RC debounce, inverter
- **Low-side Switch + Flyback** (`LoSw`) - NMOS sinks a relay coil; flyback diode clamps the spike
- **High-side PMOS Switch** (`HiSw`) - 3.3 V logic -> NPN -> PMOS gate: load switched from the 12 V rail
- **Wireless Link (TX/RX)** (`Wless`) - What the antenna pair does: a channel shared, 2 V in and 1 V across a matched load
- **SPI Lines** (`SPI`) - SCLK 10 MHz / MOSI 5 MHz, 33 ohm series termination, 200 pF cable
- **UART 5 V <-> 3.3 V** (`UART`) - Divider one way, direct the other way (TTL V_IH = 2 V)
- **RS-485 Differential Link** (`RS485`) - A/B antiphase, 120 ohm both ends, common-mode noise rejected
- **SPMI Bus (1.8 V)** (`SPMI`) - MIPI two-wire: 1.8 V SCLK 5 MHz + SDATA, 33 ohm into 15 pF

**Residential & commercial**
- **240/120 V Service** (`Split`) - Centre-tapped pole transformer, unbalanced legs, neutral
- **120 V Branch Circuits** (`Branch`) - #14 vs #10, 100 ft, 12 A: the NEC 3 % voltage drop
- **AC Compressor Start** (`ACstart`) - LRA 104 A on a weak service: a 10 % flicker dip
- **Rooftop Solar Backfeed** (`Solar`) - 7.6 kW export raises the PCC (IEEE 1547 / C84.1)
- **480Y/277 V Service** (`480Y`) - 3-phase 30 hp motor plus 277 V lighting
- **208Y/120 V Panel** (`208Y`) - Unbalanced 20/12/6 A and the shared neutral (NEC 220.61)
- **Power Factor Correction** (`PFC`) - 0.75 -> 0.95 pf with a switched 478 uF bank
- **Standby Generator Transfer** (`ATS`) - Utility drops, the generator picks the load up (NEC 700)

**Grid standards & methods**
- **N-1 Contingency** (`N-1`) - Two 345 kV circuits: open one and watch the P0 envelope break
- **IBR Ride-Through** (`IBR`) - PRC-029-1 / NOGRR-245: a 150 ms fault at the POI
- **AEP BOLD vs Conventional** (`BOLD`) - Compact phasing lowers Zc and raises SIL by 62 %
- **Extreme Temperature Derating** (`Derate`) - TPL-008-1: conductor R rises with the Tmp slider
- **Facility Rating (limiting element)** (`FacRt`) - FAC-008-5: the CT, not the conductor, sets the rating
- **Kron Reduction (Y to delta)** (`Kron`) - Eliminating an interior bus leaves the boundary identical
- **R/X Ratio and Decoupling** (`R/X`) - Why fast decoupled power flow diverges on feeders
- **Governor Droop & Swing Equation** (`Gov`) - BAL-001-TRE-2 frequency nadir on an op-amp patch
- **Supervised Alarm Loop** (`PIDS`) - CIP-014-2: four states on one pair into the RTU

**Hardware engineering**
- **Buck Converter** (`Buck`) - Vout = D Vin: 12 V to 6 V at 100 kHz
- **Boost Converter** (`Boost`) - Vout = Vin/(1-D): 5 V to 10 V
- **Buck-Boost Converter** (`BuckB`) - Inverted output, above or below the input
- **Cuk Converter** (`Cuk`) - Capacitive transfer: both currents continuous
- **Two-Phase Interleaved Buck** (`2Ph`) - 180 deg phases cancel ripple (the CLVR idea)
- **Power Delivery Network** (`PDN`) - Bulk, ceramic and plane inductance against a load step
- **Input vs Output Capacitance** (`Ccomp`) - Same cap, two places, very different result
- **Impedance Matching** (`Zmatch`) - 5 / 50 / 500 ohm on a 50 ohm source
- **Signal Reflections** (`Refl`) - Artificial 50 ohm line, terminated or not
- **Loop Stability & Phase Margin** (`Loop`) - The same stage with and without compensation
- **CCM vs DCM** (`CCMDCM`) - The same buck twice, 6 ohm and 30 ohm: D x Vin holds only while conduction is continuous

**Ideal vs real models**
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

</details>

### Power Systems & High Voltage

![345 kV line](screenshots/auto/line_345kv.png)

The power-system examples use real per-mile conductor data (twin Drake 345 kV, Drake 138 kV,
1/0 ACSR feeders) and Texas/ERCOT sizes researched in `docs/RESEARCH_TEXAS_GRID.md` and
`docs/RESEARCH_AEP_PC.md`: a 100-mile 345 kV line at 600 MW, a 138 kV line with a lagging
load and a switchable capacitor bank, a 12.47 kV feeder, a pole transformer, a generator with
its step-up transformer, the whole chain from an 18 kV generator to a 240 V house, the Ferranti
rise of an open 200-mile line, and a *realism ladder* that shows the same line as R only, R-L,
and a nominal pi section. Each one has a hand-calculated oracle in the probe test.

New components make this possible:

- **Transmission line** (`TLine`) - length in miles times per-mile R, X and B; model 0 = resistance
  only, 1 = series R-L, 2 = nominal pi. All parameters are editable, so line length and conductor
  resistance can be explored live.
- **Ideal transformer** - now reflects current (Ip = -N Is), so generator, line and load currents
  are consistent through every voltage level.
- **Spark gap** - hysteretic arc: breaks down at 3 kV/mm x gap, conducts through `R arc`, quenches
  when the current stays below the hold level; arcs are drawn while it conducts.
- **Toroid** - Tesla-coil topload whose capacitance follows its outer/tube diameter (Bert Pool
  formula); corona streaks appear above ~50 kV.
- **HP load** (`R_HP`) - a resistor drawn as a box with no thermal limit, for loads, line and fault
  resistors that dissipate kilowatts to megawatts; the power-system and Tesla templates use it
  automatically (small sense resistors keep the normal part and its overload warning). Its label
  shows the real dissipation (e.g. `198 Ohm 221 MW`).
- **3-phase source** - a generator / grid block with A, B, C at 0 / -120 / +120 degrees and a common
  neutral, per-phase series R and L (a machine's X''); the Power Plant and Transmission Substation
  templates are built from it.

Every part shows its value on the canvas (ohms, farads, henries, source volts, line miles and
impedance, transformer ratio, 3-phase kV); **F2** toggles the labels.

![Tesla coil](screenshots/auto/tesla_coil.png)

Three **Tesla coil** examples (tuned, retuned for a bigger toroid, and deliberately detuned) use an
NST, a spark gap, the tank capacitor, a k = 0.2 coupled secondary and a streamer gap to a grounded
rod. The scope V/div range now reaches 500 kV/div with kV labels.

### Protection & Control (AEP practice)

![87 line differential](screenshots/auto/relay_differential.png)

Self-running relay examples built from the same parts (the fault is applied by a pulse-driven analog
switch, so one scope screen shows pre-fault, fault and the relay decision):

- **CT + 50/51 Overcurrent** - 600:5 CT into a 1 ohm burden, diode peak-hold, comparator pickup at 738 A.
- **87 Line Differential** - two CTs in opposition across a differential burden: an internal fault trips,
  a through fault beyond the second CT does not.
- **21 Distance Zone 1** - replica impedance (|I| x Z_set) against the VT voltage; a fault at 40 % of the
  line trips, one at 100 % is left to zone 2.
- **50BF Breaker Failure** - TRIP AND current-present starts a 150 ms timer; a stuck breaker produces BFT.
- **SIL Loading**, **Series Compensation**, **765 kV Line** - surge-impedance loading (flat profile vs 20 %
  sag at 2 x SIL), a 50 % series capacitor restoring the far end, and AEP's 765 kV six-bundle backbone.

The design numbers and the utility context (redundant A/B relaying, 87L over fiber, DNP3 / IEC 61850,
UFLS stages, St. Clair loadability) are collected in `docs/RESEARCH_AEP_PC.md`.

### Advanced Oscilloscope

![Pop-out Scope](gifs/pop_out_scope.gif)

Full-featured virtual oscilloscope with:
- **8 Channels** - connect multiple voltage probes, and **name them**: click a probe, type `Vout`, and every place the scope said CH2 says Vout
- **Adjustable Scales** - time/div (10 ns to 100 s), volts/div (1 mV to 500 kV), and **per-channel volts/div**: each input has its own knob on the pop-out panel, and a channel you have not touched follows the main one
- **Time step follows the scope** - changing time/div re-maps the simulation step to ~50 samples per division (never coarser than the signal-accuracy step); the dt +/- buttons still override until the next time/div change
- **A circuit with no source sets its own step.** An oscillator is not told how fast it runs by
  anything in its netlist, so its step used to fall through to the display rule - about twenty
  samples a cycle, which draws a waveform well and times one badly. Where the period is set by when
  a threshold is crossed (a comparator flipping, an inverter chain propagating) that quantised the
  period: the Function Generator and the Triangle/Square generator were shown 10 % fast and the
  Ring Oscillator 9.4 %. The simulation now measures its own probes as it runs and tightens to a
  hundred samples a cycle once it has a period to measure - only ever finer, and it keeps looking
  until there is something to see, because a crystal takes a thousand times longer to start than a
  comparator
- **Stacked view** - `Stack` button gives every channel its own band with its own zero line and name tag, so identical signals can be told apart; toggles back to overlay
- **Time-Based Display** - History decimation follows the visible time window (20 x time/div is kept), so the trace is smooth at every time/div setting
- **Voltage Scale Labels** - Y-axis shows voltage marks dynamically based on V/div setting
- **Trigger System** (Tektronix-style)
  - Auto, Normal, Single-shot modes
  - Rising, Falling, Both edge triggers
  - Backward edge search for stable display
  - Trigger-centered data capture
  - Adjustable trigger level
  - Per-channel trigger source selection
- **Mouse control** - left-drag inside the screen sets the trigger level where you drop it, the
  wheel is volts/div, shift-wheel is time/div, and middle-drag pans: sideways moves the time
  window, up and down moves every channel
- **A scale per channel** - the `ALL` / channel chips under V+ / V- say what the vertical
  controls move. Pick a channel by its probe name and V+ / V- and the wheel move that one
  alone, which is how a 5 V rail and the 50 mV of ripple on it are legible at once; its band
  still centres itself, so it cannot drift off the screen
- **Knobs or sliders** - the pop-out panel's `KNOBS / SLIDERS` button swaps its controls
  between the two; both drag the same way and the choice is remembered
- **Display Modes**
  - Y-T (voltage vs time)
  - X-Y (Lissajous patterns)
- **Live mouse readout** - move over the Y-T screen for a crosshair, simulation time, pointer voltage, signal voltage, and the input's actual V/div and time/div. Near a trace it identifies the channel; click the trace (with CUR off) to select and highlight that input. Works in stacked, AC/Fit and popped-out views. Missing samples are shown as unavailable.
- **Small-signal visibility** - millivolt ripple is drawn from the captured samples, with no 10 mV flattening threshold. Division marks stay aligned when the scope is resized; stacked channels each get eight voltage divisions.
- **Measurement Cursors** (Tektronix-style) - `CUR` cycles Off → Waveform → Screen. Waveform cursors a/b ride the source (trigger-channel) trace and read t, V, Δt, 1/Δt, ΔV and dV/dt, plus gated Vpp / mean / RMS between the cursors; Screen cursors add independent horizontal amplitude bars. Drag any bar; the active cursor is marked `*`
- **Waveform Measurements** - Vpp, Vrms, Vavg, frequency, period, duty cycle
- **FFT Analysis** - Frequency spectrum view with THD and SNR
- **Math Channels** - Combine probe signals with operations:
  - Add (A + B), Subtract (A - B), Multiply (A × B), Divide (A / B)
  - Derivative (dA/dt), Integral (∫A dt)
  - Absolute value, Invert, Log, Square root
- **Persistence Mode** - Phosphor-like trace decay for visualizing signal variations
- **Autoset** - Automatic scale adjustment
- **Screenshot** - Save oscilloscope display as BMP
- **Pop-out Window** - Detach the oscilloscope into its own resizable window, laid out as a bench instrument with working knobs (see below)

### Device Models You Can Actually Edit

![Ideal vs real MOSFET](screenshots/auto/id_mosfet.png)

Every part carries the parameters a textbook gives you, and an **Ideal** switch that says exactly
what is being left out:

- **MOSFET** - type `u*Cox`, `W`, `L`, `W/L`, `Kn = u*Cox(W/L)`, `lambda` or `tox` and each field
  back-solves the others, so a problem set's numbers go straight in whichever form it states them.
  Below them is the live operating point: region (cutoff / triode / saturation), Vgs, Vds, Id, gm
  and the overdrive Vov. `Type:` flips between enhancement and depletion.
- **BJT** - beta, Is, the forward Early voltage VAF, emission coefficients and leakage currents;
  ideal mode is Ebers-Moll transport with no Early effect.
- **Diode / Schottky** - Is, the emission coefficient, the reverse breakdown, and the junction
  capacitance `cjo`, which is stamped: a reverse-biased junction carries displacement current, so
  a switching node's charge is accounted for. The companion is stamped the way an ordinary
  capacitor is, `+Ieq` at the anode; written the other way round it injects the charge instead of
  remembering it, and every conservation check in the suite still passes, because a terminal
  current is read back out of the same stamp that produced it.
- **Capacitor** - ESR, ESL and leakage resistance affect ripple and settling. The solver
  integrates charge as voltage changes. **Bias 1/2** sets the voltage where the incremental
  capacitance falls to half its zero-bias value. Set it to zero for a constant capacitance.
- **Inductor** - winding resistance (DCR) and current-dependent inductance. Set **I_sat**
  to the current where incremental inductance drops by 30%. Zero disables saturation.
  The solver integrates flux through positive and negative current swings.
- **Source** - internal series resistance, so the terminal voltage sags with the load.
- **Diode** - Shockley by default; ideal mode is the switch-behind-a-0.7 V-battery model.
- **Op-amp** - open-loop gain, gain-bandwidth product, slew rate and rails. The GBW pole and the
  slew limit are imposed inside the solve, not clamped afterwards, so the node voltages and the
  branch currents stay consistent with each other.

The **Ideal vs real models** group builds each of those into a side-by-side circuit: the same
schematic two or three times with one part swapped, both on the scope at once. Every value in the
notes is a hand calculation that the regression suite checks - both halves of every comparison.

### Subcircuits That Contain Real Circuits

![555 astable](screenshots/auto/ne555.png)

The **555 Astable** template places a 555 that really is one: inside the block are the three
5k resistors that set 1/3 and 2/3 of the supply, the two comparators watching TRIGGER and
THRESHOLD against them, the NOR latch they drive, and the discharge transistor. Nothing about
its behaviour is hard-coded - it oscillates at **4818 Hz** because 1.44/((R_A + 2 R_B) C) says
4800, and the capacitor ramps between 1.67 V and 3.33 V because the divider inside says so.

Change R_A, R_B or C on the canvas and the frequency follows. This is the same machinery
`Ctrl+G` gives you and the same machinery a SPICE import lands in.

### Vendor Models (SPICE .SUBCKT import)

Manufacturers publish their parts as SPICE subcircuits - a Murata capacitor is an R-L-C ladder,
which is why a real 100 nF stops being a capacitor somewhere around 20 MHz. Those models import:

```bash
build/circuit-playground.exe --import-spice GRM188R71H104.cir
```

Each `.SUBCKT` becomes an entry in the subcircuit library, placeable as an IC block and solved
like any other. R, L and C instances, `X` instances of another subcircuit in the same file
(nested), `+` continuations, `*` and `;` comments and the usual value suffixes are supported -
including the trap that `M` is milli while `MEG` is mega. Anything else is reported and skipped
rather than guessed at.

`template_smoke --spice-test` imports a vendor-style ceramic model and measures it against the
hand calculation across three decades: 15.91 ohm at 100 kHz (still a capacitor), 0.033 ohm at
its 19 MHz series resonance (just the ESR), 0.442 ohm at 100 MHz (now an inductor), and two in
parallel at 7.957 ohm against 7.96 - which also proves the nesting.

### Named Parts

![Named parts](screenshots/auto/named_parts.png)

Pick a device from the **Part** row to load its model and label the symbol on the canvas. The library includes these parts.

| | |
|---|---|
| **MOSFETs** | 2N7000, 2N7002, IRF540N, IRLZ44N, BS250, IRF9540N |
| **BJTs** | 2N3904, BC547B, 2N3906 |
| **Diodes** | 1N4148, 1N4001, 1N4733A (5.1 V zener) |
| **Capacitors** | X5R 10uF, X5R soft, C0G 10nF, Alu 100uF |
| **Inductors** | Power 10uH, XAL1080-103, Loop 100uH |
| **Op-amps** | LM358, LM741, LM741_DS, TL072, MCP6001, OPA197 |
| **Regulators** | LM317, LM7805, TL431 |

**X5R soft** represents a nominal 10 µF ceramic with 8.2 µF effective at zero bias and
half that at 5.8 V. **Power 10uH** models a small winding with 430 mΩ DCR and a 1.5 A
saturation current. The [Coilcraft XAL1080-103](https://www.coilcraft.com/en-us/products/power/high-voltage-inductors/xal/xal1080/xal1080-103/)
preset uses typical 25 °C winding resistance and an approximate fit to the published
inductance drop currents. Use the inductor models below self-resonance.

In a netlist, use an underscore for a space in a preset name, as in `C1 rail 0 X5R_soft`
or `L1 sw out Power_10uH`. To specify values directly, use `C1 rail 0 8.2u VHALF=5.8 BIAS=SMOOTH ESR=4m ESL=.7n RPAR=100Meg`
or `L1 sw out 10u DCR=.43 ISAT=1.5`. Omit `BIAS=SMOOTH` for the original reciprocal
bias curve. Omitted parasitics are disabled. AC analysis uses the slope at the DC
operating point. Noise analysis includes the resistive losses at the requested frequency.

**Frequency-dependent losses**

- `C1 out 0 1u ESR=.1 RLOSS=3 FLOSS=50k` adds a 3 Ω resistor bypassed by a capacitor with a 50 kHz corner. The pair sits in series with the main capacitor. Its impedance is `RLOSS / (1 + j f/FLOSS)`. The X5R soft preset uses three such sections to approximate room-temperature losses from 1 kHz to 1 MHz. The transient solver tracks the voltage of each section through charge and discharge.
- `L1 sw out 10u DCR=.43 ISAT=1.5 RCORE=900` places a 900 Ω loss path across the magnetic winding, behind the copper resistance. Only the magnetizing current sets saturation. The Power 10uH preset uses this approximation near 100 kHz.

**Magnetic hysteresis**

Select **Loop 100uH** or enter `L1 out 0 100u DCR=.1 ISAT=1 ICOERC=.2`. Drive the winding with alternating current. In `--netlist-trace-steps`, plot `flux(L1)` (flux linkage in Wb-turn) against `im(L1)` (magnetizing current in A). At zero current the core retains flux, and reversing partway through a cycle traces a minor loop. The DC solve starts from a demagnetized core and follows the initial magnetization curve.

- `ICOERC` sets the central half-width in amperes for three [magnetic play operators](https://www.mdpi.com/1996-1944/16/6/2422). Their thresholds are 0.5, 1 and 1.5 times that value. The measured coercive field depends on core geometry and the whole loop. `ISAT` sets the underlying saturation curve. Omitting `ICOERC` keeps the original reversible model.
- `hyst(L1)` gives the irreversible work over each accepted interval divided by its duration, in watts. Integrate it over a closed cycle to recover the loop area in joules. `heat(L1)` also includes copper and optional `RCORE` losses. Avoid counting the same measured core loss twice.
- The preset is illustrative. This scalar, rate-independent model describes one winding. Use the transient solver for finite excursions. Small-signal AC uses the reversible slope and cannot reproduce a loop.

The named MOSFETs match the typical data sheet capacitances at 1 MHz, zero gate bias and a drain bias of 25 V in magnitude. The sources are [onsemi 2N7000 and 2N7002](https://www.onsemi.com/pdf/datasheet/nds7002a-d.pdf#page=3), [Vishay BS250](https://www.alldatasheet.com/html-pdf/86995/VISHAY/BS250/363/2/BS250.html), [IRF540N](https://www.infineon.com/assets/row/public/documents/24/49/infineon-irf540n-datasheet-en.pdf#page=2), [IRLZ44N](https://www.infineon.com/assets/row/public/documents/24/49/infineon-irlz44n-datasheet-en.pdf#page=2) and [IRF9540N](https://www.infineon.com/assets/row/public/documents/24/49/infineon-irf9540n-datasheet-en.pdf#page=2).

The 2N7000, 2N7002 and BS250 use constant terminal capacitances. The three power devices use voltage-dependent `Cgd` and `Cds`. At zero gate bias, `Cgd = Crss` and `Cds = Coss − Crss`. The curves pass through the table values at 25 V and approximate readings at 1 V from Figure 5. The knee fits the curve near 10 V. `Cgs` stays at the 25 V estimate of `Ciss − Crss`. Entering a constant capacitance replaces that branch's fitted curve.

The power presets include a channel behind a series drain resistance and a separate body diode. Channel gain and threshold approximate the transfer knee. Series resistance and its temperature coefficient approximate the on-state curves. The diode stores diffusion charge, which briefly reverses current when the device switches off. Its transit time is fitted to typical reverse recovery charge at 25 °C and about 100 A/µs, with terminal capacitances disabled to isolate the diode.

**MOSFET self-heating** starts at ambient after the DC solve. During a transient, channel and body conduction drive a Foster thermal network. Each stage receives the same power and the temperature rises add. Junction temperature affects threshold, mobility, drain resistance and the body junction on the next step. Gate and drain capacitance currents do not heat the junction directly.

The three power presets use three fast stages fitted approximately to the single-pulse junction-to-case curves in Figure 11 of the linked data sheets. A fourth, illustrative mounting stage brings each free-air total to 62 K/W. The stage temperatures are mathematical contributions to the total rise. DC and small-signal AC use ambient temperature.

Supply one to four consecutive pairs to replace the **entire** preset network. For example, `M1 d g 0 IRF540N RTH=2 CTH=.001 RTH2=10 CTH2=.2` has time constants of 2 ms and 2 s. Resistance is in K/W and thermal capacitance in J/K. Single-pair decks still use one stage.

| Device | Gate drive magnitude | Drain current magnitude | Maximum on-resistance | Typical recovery charge |
|---|---|---|---|---|
| IRF540N | 10 V | 16 A | 44 mΩ | 505 nC |
| IRLZ44N | 4 / 5 / 10 V | 21 / 25 / 25 A | 35 / 25 / 22 mΩ | 210 nC at 25 A |
| IRF9540N | 10 V | 11 A | 117 mΩ | 830 nC |

The fits do not predict avalanche, internal temperature gradients, process spread or the full gate-charge plateau. Saved binary schematics keep their stored parameters. Reselect the named part to load a revised fit.

#### Named op-amps

Use the **Part** control or enter a three-pin netlist call such as `X1 in out out LM741` for a follower. The inputs are non-inverting then inverting, followed by the output. Each part has internal supplies. Output swing depends on load, with separate source and sink limits. A supply symbol elsewhere on the sheet cannot measure the amplifier's power.

| Preset and model source | Default rails | Bandwidth product | Slew rate | Output model |
|---|---|---|---|---|
| [LM358](https://www.ti.com/lit/ds/symlink/lm358.pdf#page=10) | 0 to 5 V | 0.7 MHz | 0.3 V/µs | 30 mA source, 20 mA sink, weak pull-down near ground |
| [LM741](https://www.ti.com/lit/ds/symlink/lm741.pdf#page=5) | ±15 V | 1 MHz | 0.5 V/µs | Class AB output, 25 Ω series resistance, 25.5 mA ceiling |
| [TL072](https://www.st.com/resource/en/datasheet/tl072.pdf#page=5) | ±15 V | 4 MHz | 16 V/µs | ±12 V into 2 kΩ, ±13.5 V into 10 kΩ, 40 mA limit |
| [OPA197](https://www.ti.com/lit/ds/symlink/opa197.pdf#page=8) | ±18 V | 10 MHz | 20 V/µs | 5 mV unloaded headroom, 49 Ω effective, 65 mA limit |
| [MCP6001](https://ww1.microchip.com/downloads/en/devicedoc/mcp6001-1r-1u-2-4-1-mhz-low-power-op-amp-ds20001733l.pdf#page=3) | 0 to 5.5 V | 1 MHz | 0.6 V/µs | 6 to 23 mA over 1.8 to 5.5 V |

- The LM358 inputs source 20 nA each. A 30 µA pull-down models weak sinking near the negative rail. A second sink path starts about 0.55 V above it. The large-current limits use the 15 V test values as estimates.
- The LM358 takes about 2 µs to recover from high saturation. After low saturation, the delay depends on the non-inverting input voltage. The fit uses [TI Figure 6-1](https://www.ti.com/lit/an/sloa277b/sloa277b.pdf#page=24), measured with a 30 V supply and 200 mV overdrive. Try `X1 plus minus out LM358 VS=30`. The same curve is an approximation at other supplies (3–30 V).
- The LM741 models a class AB output stage. The pin voltage depends on the total current through the external load and the feedback network. The incremental resistance rises near zero current and again under heavy load. The **R series** field shows only the fixed 25 Ω contribution.
- `X1 in out out LM741 VS=10` sets symmetric ±10 V rails. The LM741 accepts 10 to 22 V per rail and defaults to ±15 V. To model a measured unity-gain slew rate, add `SR` in V/µs, for example `SR=0.55`. This sets the ordinary slew limit. The initial recovery from saturation has its own rate.
- `TNOM` specifies the reference temperature for the LM741 output junction parameters in °C. It defaults to 27 and accepts 20 through 30. For parameters characterized at 25 °C, use `X1 plus minus out LM741 TNOM=25`. Changing this reference adjusts the crossover current and internal headroom together. The ambient temperature setting stays separate.
- At ±15 V and 25 °C, the LM741 model initially delivers or sinks about 25.44 mA into a grounded short at full drive. An external source forcing the pin against the drive can reach the 25.5 mA ceiling. Sustained loading warms the junction and changes the available current.
- To reproduce the typical LM741 datasheet swing of ±13 V into 2 kΩ and ±14 V into 10 kΩ, select `LM741_DS` or use `X1 plus minus out LM741_DS`. This preset keeps the earlier two-point fit, 42 Ω incremental resistance and recovery settings. The TL072 also uses a two-point swing fit.
- `X1 in out out MCP6001 VS=3.3` selects a 3.3 V supply. The model interpolates drive linearly and input leakage logarithmically between the listed temperature points of 1 pA at 25 °C, 19 pA at 85 °C and 1.1 nA at 125 °C. It uses a 4.5 mV offset magnitude at the specified limit, 3 pF between inputs and 6 pF from each input to ground. The solver also adds 1 pS per node to ground, which matters for picoamp measurements.

**Overload recovery** builds while the internal drive is pinned to a rail. Short visits store less delay. Slew and output-current limits still apply after release. The [TL072](https://www.ti.com/lit/ds/symlink/tl072.pdf#page=16) and [OPA197](https://www.ti.com/lit/ds/symlink/opa197.pdf#page=26) use nominal delays of 300 ns and 200 ns, with empirical extensions for deep saturation.

After sustained clipping, the LM741 estimates 19 ns of storage for a step on the non-inverting input and 36 ns for a step on the inverting input. The internal drive recovers at about 0.325 V/µs near mid-supply. The solver integrates the dominant pole over the part of each step remaining after storage. Adaptive stepping tracks the output current as well as node voltages, so it can resolve a current reversal even when the pin voltage stays at zero.

The MCP6001 estimates separate high and low rail delays and ramp speeds across 1.8 to 5.5 V. At 5 V, allow about 27 µs after high saturation and 24 µs after low saturation. These are compact model estimates for a large step toward mid-supply at 25 °C. Normal slew rates resume after the first ramp. Actual devices can vary with overdrive, loading and temperature.

Use `TREC=2u` for a common delay, `TREC=0` to disable storage, or specify both rails separately, as in `X1 plus minus out REAL_OPAMP TRECHI=200n TRECLO=2u`. These overrides replace the preset curve. The compact models omit input common-mode violations and thermal shutdown.

#### LM741 variation and self-heating

Select the LM741 to see estimated junction temperature and internal dissipation in **Properties**. A DC solve starts at ambient. During a transient, the package heats from quiescent power plus the output current times the voltage dropped between the active rail and the pin. The external load dissipates its own power. With the load removed, the amplifier cools toward its idle temperature. `TREC=0` leaves heating active. Use `.option electrical_only` for fixed ambient operation.

Each instance can have its own measurements. For example, `X1 in out out LM741 VOS=-1.5m TCVOS=10u IBIAS=100n ISOURCE=28m ISINK=22m RTH=150 CTH=0.08` describes one illustrative follower. The settings stay fixed across runs.

| Parameter | Default | Meaning |
|---|---:|---|
| `VOS`, `TCVOS` | +1 mV, 0 V/K | Offset added to the differential input at 25 °C and signed drift |
| `IBIAS`, `IQ` | 80 nA, 1.7 mA | Bias into each input and quiescent supply current at 25 °C |
| `ISOURCE`, `ISINK` | 25.5 mA each | Positive magnitudes of the two current ceilings at 25 °C |
| `TCISC` | −0.00345/K | Fractional drift of both ceilings and their compression curves |
| `RTH`, `CTH` | 100 K/W, 0.1 J/K | Junction-to-ambient thermal resistance and estimated heat capacity |

The defaults use [TI's PDIP thermal resistance and typical electrical values](https://www.ti.com/lit/ds/symlink/lm741.pdf#page=4). Approximate temperature trends for bias, input resistance, supply current and short-circuit current come from [Fairchild's LM741 curves, figures 3, 6, 7 and 10](https://www.eecs.umich.edu/courses/eecs311/f08/labs/lm741.pdf#page=5). The model uses junction temperature as a proxy for the temperature in those ambient sweeps. Electrical coefficients stop changing outside 0–70 °C. The temperature estimate continues and Properties flags the limit.

The single thermal time constant is `RTH × CTH`. The default 10 s is an engineering estimate. Mounting and airflow affect both peak temperature and timing. A steady temperature rise at known power determines thermal resistance alone. This model cannot predict damage or a safe short duration. `LM741_DS` retains the separate swing fit.

To fit a package, use a CSV with `time_s,junction_c` columns. Start at equilibrium at constant ambient. The first row marks a single step in **internal dissipation**. Hold that power constant for the rest of the record. Use at least eight readings in increasing time order, with three in the first time constant and coverage of at least two time constants. For a 0.15 W increase, run `python tools/fit_thermal.py warmup.csv --step-w 0.15`. Use a negative step for cooling. If thermal resistance is known independently, use `--rth 100` instead of the power change.

For a calibrated on-chip diode or transistor, supply `time_s,sensor_v` and the signed voltage slope at the measurement bias. For example, add `--sensor-v-per-k -0.002` only if the measured slope is −2 mV/K. A differential reading against a stable reference also works if calibrated as a pair. Keep the sensing current fixed and stay within the linear calibration range. A fixed voltage offset cancels.

The tool fits a baseline, temperature change and time constant. It prints the RMS error and `RTH` and `CTH` values for the part line. It rejects poorly resolved records and fits with RMS error above 3% of the fitted temperature change. A changing load, an external surface sensor or an ambient air step can give a different time constant from a junction measurement.

`template_smoke --part-test` checks device behavior at specified bias points. The netlist tests also recover MOSFET capacitances from AC terminal currents and check transient charging currents.

### The Pop-Out Bench Scope

![Pop-out bench scope](screenshots/auto/scope_panel.png)

`PopOut` detaches the oscilloscope into its own 1120 x 700 window laid out like a real
instrument: the graticule sits in a recessed bezel with the whole width of the window, and a
front panel runs down the right with six **working knobs**, and an input strip below them with
one knob per channel. Drag any of them up or down:

| Knob | What it does |
|------|--------------|
| **VOLTS/DIV** | detented through the 1-2-5 sequence, 1 mV to 500 kV per division |
| **TIME/DIV** | detented, 1 ns to 100 s per division (the simulation step follows it) |
| **POSITION** | moves the selected channel up and down the screen |
| **TRIG LEVEL** | the trigger threshold, in volts |
| **INTENSITY** | screen brightness, the same setting as the status bar's `Brt` |
| **CHANNEL** | which channel the position knob and the trigger follow |

Under the status plate is an **INPUTS** strip: one small knob per channel, wearing that channel's
own trace colour and greyed out when the input is off. Turning one sets **that channel's own
volts/div** and selects it, so POSITION and TRIG LEVEL follow the input you just touched - the way
a bench scope works, where every input has its own vertical control. A channel you have not touched
keeps `volt_div = 0`, meaning "follow the main VOLTS/DIV knob", so a scope nobody has adjusted
draws exactly what it always drew. The name plate says 8-CHANNEL because `MAX_PROBES` is 8; it
used to say DUAL-TRACE, which was never true.

Each pointer sits where the value is on its travel, and the value is printed under the knob.
Below them a status plate shows the settings that are switches rather than knobs - trigger mode
and edge, Y-T or X-Y, AC or DC, stacked or overlay, and RUN / HOLD with the channel count.

The knobs are not a second copy of the state: they move the same variables the docked buttons
do, so the two views can never disagree. `--layout-test` checks every knob is inside the panel,
hit-tests at its own centre, does not overlap its neighbours, is inert while the scope is
docked, and actually moves its value in the right direction.

![Pop-out scope in X-Y mode](screenshots/auto/scope_panel_xy.png)

### Getting Around the Canvas

Middle-drag pans and the wheel zooms, which needs a mouse. For a laptop trackpad there is a
**Pan** tool beside Select/Wire/Delete/Probe - pick it and left-drag moves the canvas - and
**-**, **+** and **Fit** on the toolbar. Fit frames everything placed, at any zoom.

The palette opens as a table of contents: only **Tools** is expanded, and the other 20 part
categories and all 19 template groups start closed. Click a heading to open it.

### Taking It Back (Ctrl+Z)

Everything you do to a circuit can be undone: placing a part, moving one, deleting anything at
all, typing a value, cycling a part number, toggling a model, rotating, pasting, duplicating,
placing or removing a probe, clearing the canvas - and picking a circuit from the palette, which
replaces everything on it. One press takes back one act, so deleting a selection of thirty parts
comes back in one press rather than thirty, and a circuit picked by mistake is one press from the
circuit you had. **Ctrl+Y** or **Ctrl+Shift+Z** puts it forward again.

A part that comes back comes back on the nets it was on: its nodes are found from its own
terminals, and a wire brings back the two nodes it joined. The scope resets when a whole circuit
returns, because its time base belonged to the circuit that replaced it.

### Naming Probes

Click a probe and the properties panel offers one field: its name. Type `Vout` and every place
the scope said CH2 says Vout - the stacked band tag, the measurement list, the trigger readout
and the per-channel knob on the pop-out panel. Blank restores CHn. Adding or deleting probes
renumbers the ones still called CHn and leaves the named ones alone.

Switches say what state they are in, on the schematic: `CLOSED` / `OPEN` for an SPST, `POS n`
for an SPDT, `ON` / `OFF` (plus `MAN` under manual control) for an analog switch. A closed
switch is otherwise a straight line between two small dots, which on a busy schematic reads as
a wire - and then a template that says "open the breaker" gives you nothing to look for.

### Bode Plot Analysis

![Bode Plot](gifs/bode_plot.gif)

Frequency response analysis tool:
- Configurable frequency range (1Hz to 1GHz)
- Magnitude plot (dB)
- Phase plot (degrees)
- Cursor for precise measurements
- Automatic frequency sweep

### Monte Carlo Analysis

Statistical tolerance analysis for worst-case design:
- Run up to 1000 iterations with randomized component values
- Gaussian distribution based on component tolerances
- Statistical results: mean, standard deviation, min/max
- 1% and 99% percentile calculations
- Visualize output variation due to component tolerances
- Trigger from "MC" button in oscilloscope toolbar

### Environment Controls

Simulate real-world environmental conditions:
- **Light Level** - Adjust ambient light (0-100%) for photoresistors and photodiodes
- **Temperature** - Adjust ambient temperature (-40°C to +125°C) for temperature-sensitive components
- Sliders in status bar for quick adjustment

### Current Flow Visualization

Press **I** to toggle conventional current on wires and two-terminal parts.

- **Moving dots** follow the signed current, reversing as slow AC changes direction. Speed increases logarithmically with current. Rectified current keeps its forward direction during conduction.
- **Stationary paired arrows** (`< >`) indicate rapid reversals in display time. A stronger arrow indicates a sustained directional bias. Short segments and small symbols omit the arrows to keep terminals visible. Use the scope to read frequency and phase.
- The display samples signed terminal and wire currents at up to two varying steps within each frame, then checks the final direction. The second sample reuses currents already calculated for heating. This reduces aliasing at harmonics of the frame rate. Very brief pulses can still fall between samples. The overlay never requests smaller simulation steps.

### Subcircuit Creation (Ctrl+G)

Create reusable subcircuits from your designs:

1. **Place Pin Markers** - Add Pin markers from the palette to nodes that will become subcircuit pins
2. **Set Pin Names** - Configure pin names (e.g., "VCC", "IN", "OUT", "GND") in the properties panel
3. **Select Components** - Select all components including Pin markers
4. **Open Dialog** - Press Ctrl+G to open the subcircuit creation dialog
5. **Auto-Detection** - Pin markers are automatically detected and their names populated in the dialog

### Simulation Engine

- **Modified Nodal Analysis (MNA)** for accurate DC and transient simulation
- **Newton-Raphson iteration** for nonlinear component convergence
- **Backward Euler integration** for capacitors and inductors
- **Adaptive time step** - Automatically adjusts for frequency (50-300 samples/period)
- Adjustable simulation speed (0.1x to 100x real-time)
- Step-by-step simulation mode
- Auto-adjusting time step for high-frequency accuracy

### User Interface

![Collapsible Sections](gifs/collapsible_sections.gif)

- **High-DPI rendering** - The canvas and detached scope use the display's native pixels. On Windows, Circuit Toy renders text from system font outlines and falls back to its built-in font when needed.
- **Display settings** - Try `--ui-scale 0.85` for more workspace or `--ui-scale 1.25` for larger controls. The main window uses 2× supersampling by default and reduces it if the graphics card cannot allocate the larger image. Use `--ss 1` to save memory.
- **Synthwave color theme** - Neon pink, cyan, and purple accents
- **Animated neon border** - Dual smooth chasers flow around window edges with thick glowing bars
- **Spotlight Search (Ctrl+K)** - Quick component search with fuzzy matching, keyboard navigation, and mouse click selection
- **Tabbed left panel** - *Parts* and *Circuits* tabs with a type-to-filter box; parts keep their collapsible categories, circuits are grouped by topic
- **Compact scope controls** - one primary row (V/T scale, Autoset, cursors, stacked view, sweep tracking, pop-out) plus Display / Trigger / Analysis tabs; the same layout drives the pop-out window
- **Collapsible properties panel** - click its header to give the room to the scope
- **Hover tooltips** on every button and palette item
- **Search anywhere** - Ctrl+K or Ctrl+Space opens Spotlight, `/` jumps into the left-panel filter box; both understand plain words (`mosfet`, `coil`, `transistor`, `battery`, `power line`) as well as part names; F2 toggles the on-canvas value labels
- **Scope AC / Fit** - Display tab: `AC` draws each trace minus its DC level, `Fit` (stacked view) gives every band its own V/div centred on its mean, shown in the band tag; the amplifier templates preset Stack + Fit, and stacked logic signals sit one division above the band bottom
- **Brightness** - `Brt` slider in the status bar (25-100 %) or F3 / F4; dims the whole window including the popped-out scope
- **Remembered between runs** - window size, brightness, Parts/Circuits tab, value labels / voltages / current-flow / grid toggles, collapsed properties panel, speed, Lux and Tmp sliders are saved to `%APPDATA%\circuit_toy\circuit-playground\settings.json` on exit and restored at launch (independent of the exe folder, so updates never reset them; scripted `--shot`/`--record` runs never write it)
- **Collapsible palette categories** - Click to expand/collapse component groups
- **Grid-based placement** with snap-to-grid (toggle with 'S')
- **Pan and zoom** - Middle mouse or Shift+drag to pan, scroll to zoom
- **Component rotation** - Double-click or 'R' key (0°, 90°, 180°, 270°)
- **Wire routing** - Click to start wire, click again to route
- **Property editor** - Right panel for adjusting component values
- **Engineering notation** - Supports k, M, G, m, µ, n, p suffixes
- **Resizable panels** - Drag the scope's top edge (taller, may cover the properties list) or left edge (wider, out over the canvas up to the palette); the properties panel edge resizes too
- **Scrollable scope controls** - Mouse wheel scrolls oscilloscope buttons when window is small
- **Status bar** - Shows simulation time, voltmeter/ammeter readings, Lux/Temp sliders, node count, component count
- **Live measurements** - Voltmeter (VM) and Ammeter (AM) readings displayed in status bar

### Auto-Update (Windows)


On start-up the app asks GitHub for the latest release in a background thread (PowerShell
`Invoke-RestMethod`, nothing new is linked). **If a newer version exists it installs itself.** The
status bar counts down for six seconds, then the updater downloads
`circuit-playground-windows-vX.Y.Z.zip`, waits for the app to close, extracts it over the install
folder and **starts the new binary**. No clicking, and no "now go and relaunch it".

Two things hold it back, both deliberate:

- **A circuit with unsaved changes is never interrupted.** If `modified` is set the countdown is
  cancelled and the status bar says to save first; the **Update** button in the toolbar is still
  there for when you are ready.
- **Esc cancels it** for the rest of the session, and again leaves the button.

`--no-auto-update` (or `CIRCUIT_TOY_NO_AUTO_UPDATE=1`) keeps the check but never installs by
itself. `--no-update-check` (or `CIRCUIT_TOY_NO_UPDATE=1`) turns the check off entirely, and any
run that takes a screenshot or records frames skips it automatically. `--update-check` /
`--update-now` do it from the command line.

The zip is attached to the release by CI: pushing a `v*` tag builds the static Windows binary,
runs the whole suite against it, and only then uploads `circuit-playground.exe`, the README and
the guide as `circuit-playground-windows-vX.Y.Z.zip`. A release with a red build has no download.

### File Operations

- **Save/Load circuits** - Binary format (.ckt) and JSON; **Load** opens the system file dialog
- **Auto-save** - Periodic backup during work
- **Circuit templates** - Pre-built example circuits

## Building

### Requirements

- Meson build system (0.60+)
- Ninja build tool
- SDL2 library
- C11 compatible compiler (GCC, Clang, or MSVC)

### Windows (with Meson)

```bash
# Clone the repository
git clone https://github.com/yourusername/circuit-playground.git
cd circuit-playground

# Setup build directory (SDL2 is fetched automatically)
meson setup build

# Build
meson compile -C build

# Run
./build/circuit-playground.exe
```

### Linux

```bash
# Install dependencies (Ubuntu/Debian). libsdl2-dev is optional: without it the SDL2 copy in
# subprojects/ is built instead.
sudo apt-get install meson ninja-build libsdl2-dev

# Setup and build
meson setup build
meson compile -C build

# Run
./build/circuit-playground

# The whole audit battery, with no display (pip install pillow numpy for the image gates)
SDL_VIDEODRIVER=dummy bash tools/run_audits.sh
```

### macOS

```bash
# Install dependencies
brew install meson ninja sdl2

# Setup and build
meson setup build
meson compile -C build

# Run
./build/circuit-playground
```

## Testing

`tools/template_smoke.c` is a headless regression check built alongside the app
(`build/tools/template_smoke.exe`). It places every prebuilt circuit, runs the DC operating
point and a short transient, and reports solver errors, NaN/runaway voltages and the bias
point of every transistor / op-amp / regulator:

The whole battery is one command, and it is what CI runs:

```bash
bash tools/run_audits.sh                   # every suite below, several at a time, ~4 minutes
bash tools/run_audits.sh build-static      # or against any other build tree
```

Each suite is its own process over its own copy of the templates, so they run concurrently; the
two longest are split into shards (`--shard 0/4`) because a battery can never finish faster than
its slowest single suite.

```bash
build/tools/template_smoke.exe             # 211/211 templates passed
build/tools/template_smoke.exe --verbose   # + bias voltages per active device
build/tools/template_smoke.exe --nodes "Wien"   # + node -> matrix mapping for one template
build/tools/template_smoke.exe --probe-test      # output node of every template vs hand calculation (204 oracles)
build/tools/template_smoke.exe --knob-test       # every template still converges with every value x0.5 and x2
build/tools/template_smoke.exe --trace "87 " 0.3 # per-node min/max over a run (debugging a template)
build/tools/template_smoke.exe --netlist-solve x.net       # DC on a written-down circuit, with the residual
build/tools/template_smoke.exe --netlist-trace x.net 60e-9 20  # transient on one, as numbers: waveform, peak, overshoot
build/tools/template_smoke.exe --netlist-bode x.net 100 5e6 31 out 0.001  # frequency response: midband, both -3 dB corners, phase
NEWTON_TRACE=1 build/tools/template_smoke.exe --netlist-solve x.net   # per-pass step size and where it lands, when a solve will not converge
build/tools/template_smoke.exe --demo-test       # every template demonstrates its DemoKind contract
build/tools/template_smoke.exe --osc-test        # oscillators really oscillate (add --osc-dt 5e-6)
build/tools/template_smoke.exe --tesla-test      # spark-gap firings, ring frequency, toroid peak, streamer, tuned vs detuned
build/tools/template_smoke.exe --param-test      # spark gap / toroid / line / transformer limits vs phasor oracles; scope presets
build/tools/template_smoke.exe --flow-test       # current-flow display: KCL, conservation, series uniformity
build/tools/template_smoke.exe --pair-test       # two circuits on one sheet: a neighbour must not move your currents
build/tools/template_smoke.exe --ic-test         # a capacitor built pre-charged holds that voltage at the operating point
build/tools/template_smoke.exe --sketch-test     # the Arduino interpreter: blink duty, timing, and sketches that must be rejected
build/tools/template_smoke.exe --mcu-test        # the programmable block driving a load, measured at the node
build/tools/template_smoke.exe --direction-test  # a passive part cannot generate power: current direction as a law
build/tools/template_smoke.exe --thermal-test    # over its rating a part burns, inside it a part does not
build/tools/template_smoke.exe --battery-test    # pack arrangements, C ratings and the sag that separates them
build/tools/template_smoke.exe --gallery-test    # circuits clicked one after another into one canvas, as a user does
build/circuit-playground.exe --value-sweep       # every panel row of every part, swept across the decades and simulated
build/tools/template_smoke.exe --burn-test       # no resistor/LED over its rating (HV templates use R_HP loads)
build/tools/template_smoke.exe --std-test        # bus voltages vs ERCOT / NERC / ANSI C84.1 / NEC limits
build/tools/template_smoke.exe --switch-test     # every switch in both states, measured at the probed output
build/tools/template_smoke.exe --part-test       # every named device at its data sheet's own test condition
build/tools/template_smoke.exe --op-test         # the operating point the properties panel shows, per device
build/tools/template_smoke.exe --param-test      # scope presets: the window really shows the circuit's own frequency
build/circuit-playground.exe --keys "^mosfet|" 24 8 --record DIR N EVERY   # scripted typing: ^ opens Spotlight, | is Enter
build/tools/template_smoke.exe --geom-test       # schematic audit: diagonals, crossings, wires through bodies
build/tools/template_smoke.exe --wire-test       # a wire drawn through a node it is not joined to, and wires ending nowhere
build/tools/template_smoke.exe --scope-test      # scope time/div <-> dt mapping
build/tools/template_smoke.exe --view-test       # every template puts something on the scope, every switch is clickable
build/tools/template_smoke.exe --xtal-test       # the crystal's |Z| at, below and above series resonance
build/tools/template_smoke.exe --spice-test      # SPICE .SUBCKT import
build/tools/template_smoke.exe --sub-test        # subcircuits used as IC blocks
build/tools/template_smoke.exe --response "RC BP"   # amplitude vs frequency of every node during the sweep
build/tools/template_smoke.exe --svg screenshots/templates   # export every template as SVG
build/circuit-playground.exe --layout-test       # headless UI layout check (no overlaps, every template fits)
build/tools/template_smoke.exe --label-test      # every probe named for the node it sits on, unique, 7 chars
build/tools/template_smoke.exe --span-test       # turning the time/div up does not blank the scope
build/tools/template_smoke.exe --parts-file-test # one of all 124 component types, through both file formats
build/tools/template_smoke.exe --undo-test       # 13 kinds of edit over every template, undone and redone
build/tools/template_smoke.exe --dvdt-test       # every storage element against C dv/dt, computed outside the solver
build/tools/template_smoke.exe --flow-test       # current arrows close on every node of every template
build/tools/template_smoke.exe --restamp-test    # reading a circuit's currents does not change the circuit
build/tools/template_smoke.exe --meas-test       # the measurements panel's Vpp/Vrms/f/duty, against closed forms
build/tools/template_smoke.exe --fft-test        # the spectrum view and THD, against known spectra
python tools/edge_gui.py build/circuit-playground.exe   # nothing a template draws is cut off at the canvas edge
python tools/svg_audit.py                        # every template's SVG export, opened by a real XML parser
python tools/svg_audit.py --app build/circuit-playground.exe --output out/drawings  # export and check the desktop SVGs in a new folder
build/tools/template_smoke.exe --class-test      # what each circuit is, and whether it says the same at a finer step
build/circuit-playground.exe --place-test        # every circuit is recognised from its click and replaces the last
build/circuit-playground.exe --trig-test         # a repeating waveform stands still, and is drawn from enough samples
build/circuit-playground.exe --prop-test         # every row the properties panel offers can actually be applied
build/circuit-playground.exe --autoset-test      # Autoset leaves every channel on the screen and triggerable
build/circuit-playground.exe --bounce-test       # a settled trace holds its vertical position, not just its horizontal one
```

Two of those exist because of faults nothing else could see.

`--dvdt-test` compares what a capacitor, an electrolytic, an inductor, both junction capacitances
and a MOSFET's gate against `C dv/dt` worked out **outside** the solver. Every conservation check in
the suite is blind to what it catches: a terminal current is recovered by re-stamping the device and
reading its residual, so the report agrees with the stamp whatever the stamp says, and KCL closes
around an error exactly as it closes around the truth. It has found three faults nothing else could
see - a junction capacitance stamped with its sign inverted, a crystal read with the next step's
state, and a MOSFET gate whose companion advanced once per Newton iteration and turned a DC gate
bias into 24 mA of current that was not there. With all three fixed, `--flow-test` closes on every
node of all 195 templates with **no exemptions and no skipped nodes**, where it used to carry two
exemptions and skip every MOSFET gate.

`--class-test` runs every template at the app's own step and again at a finer one, and asks whether
it comes back the same circuit. Judging 188 circuits by one rule - run thirty divisions, expect a
repeating waveform - flatters the ones that fit it and libels the rest: a curve tracer has no
frequency, a bias network never moves, a crystal takes a thousand times longer to start than a
comparator. So each one is measured and reported as what it is: **29 static, 147 periodic, 4
one-shot, 8 stepped**, with its real period, when it settled, and how many samples a cycle it was
drawn with. Five templates answer differently at a finer step, which means the step is the answer
rather than the circuit; they are listed with their measured numbers in `docs/ROADMAP.md`.

Two flags help when a suite has something to say: `--only SUBSTRING` runs one template's cases,
and `--probe-dt N` forces the time step so an expectation can be asked whether it is converged or
merely repeatable at one step.

### Driving the app itself

Three checks go through the program rather than its parts - the tool, the key handler, the undo
stack and what is actually drawn:

```bash
python tools/undo_gui.py build/circuit-playground.exe    # delete with the tool, press Ctrl+Z, look
python tools/keys_gui.py build/circuit-playground.exe    # ten shortcuts, checked against the app's own state
python tools/trace_stability.py build/circuit-playground.exe   # a triggered trace stands still between frames
```

They are possible because a scripted run can now press things and be asked what it is:
`--keys "~z"` is Ctrl+Z (`#` is Delete, `%` is Escape, `^` opens Spotlight, `|` is Enter), and
`--state-out FILE` writes what the app is in numbers next to the screenshot - parts, wires,
probes, which tool is in hand, how deep the undo stack is, what the scope is set to. A picture
cannot say whether a part was duplicated or which of two identical parts is selected.

Scripted runs are also reproducible: `--shot` and `--record` step a fixed frame and a fixed
number of solver steps rather than following the wall clock, so the same command draws the same
scope twice.

`--template` takes the full name, the short name, or any unique case-insensitive piece of the
name - `--template Pierce` and `--template "Digital Clock"` both work. A name that matches
nothing, or more than one thing, is an **error and exit code 2**, with the candidates listed.
It used to print the list and then carry on with an empty canvas, which is the worst thing a
scripted flag can do: the run exited 0, the screenshot existed, and it was a picture of nothing.

### GUI smoke test

The modes above link the simulation and ask it questions. `tools/gui_smoke.py` does not: it
launches `circuit-playground.exe`, lets it place a template and run, reads the screenshot the app
saves and looks at the pixels. That is the only way to catch the bug where the physics is right
and the user still sees an empty screen - a probe on a node that never moves, a preset that puts
the trace off the display, a panel drawn over the canvas.

```bash
python tools/gui_smoke.py                 # every template, then the interaction checks
python tools/gui_smoke.py --quick         # a spread of 12
python tools/gui_smoke.py --only Pierce   # substring match on the name
python tools/gui_smoke.py --keep          # leave the screenshots behind
```

It needs a real display: `SDL_VIDEODRIVER=dummy` has no renderer to read pixels back from,
so this one is a local check rather than a CI job. Everything CI runs is in the list above.

Per template it checks the window is not one flat colour, the canvas has a schematic on it, and
the graticule has trace-coloured pixels in it. Then it presses things, through injected SDL mouse
events rather than by calling the functions behind the buttons:

| Check | What it drives |
|---|---|
| `zoom-in` / `zoom-out` / `fit` | the three toolbar buttons; the canvas has to change |
| `pan-tool` | select Pan in the palette, drag the canvas, the view has to move |
| `switch-click` | click the N-1 breaker; the pixels around it have to change |

The app grew `--click X,Y,FRAME` and `--drag X1,Y1,X2,Y2,FRAME` for this. They push real
`SDL_MOUSEBUTTONDOWN` / `SDL_MOUSEMOTION` / `SDL_MOUSEBUTTONUP` events, so a scripted click takes
exactly the path a pointer takes - including the parts of `input.c` that decide whether you hit a
button, a component, a terminal or empty canvas.

The app itself has automation flags for reproducible screenshots (used by `tools/make_media.py`,
which produced the images in this README):

```bash
build/circuit-playground.exe --template Tesla --size 1400x900 --shot out.bmp --frame 300 --exit
build/circuit-playground.exe --template LP --record frames 48 3 --exit    # 48 frames, one every 3
build/circuit-playground.exe --template LP --click 867,22,40 --shot z.bmp --exit   # click the toolbar +
build/circuit-playground.exe --template LP --drag 600,500,900,560,50 --shot p.bmp --exit
build/circuit-playground.exe --help
```

Every example circuit carries an on-canvas note explaining how it works, the governing
equation, and a **PROBE:** line saying where to put the scope probes and what to expect.
Loading a template also places probes on its input and output, presets the scope time/div
and starts the simulation, so the scope shows the circuit working immediately. The filter
examples (RC/RL, Sallen-Key, band-pass, notch) drive a **frequency-sweeping** source and the
peak detector / clamper an **amplitude-sweeping** one; a live `f=` / `A=` readout under the
source shows the instantaneous value.

`TEST_PLAN.md` (feature-by-feature manual plan) and `TEMPLATE_AUDIT.md` (per-template
hand-calculated expectations and value variations) track the interactive test campaign;
`docs/UI_DECLUTTER_PLAN.md` records the UI restructuring.

## Usage Guide

### Getting Started

1. **Launch the application** - The main window shows a grid canvas with component palette on the left, oscilloscope on the right.

2. **Place components** - Click a component in the left palette, then click on the canvas to place it. Press 'R' to rotate before placing.

3. **Connect with wires** - Select the Wire tool (or press 'W'), click on a component terminal, then click on another terminal to connect them.

4. **Set component values** - Click on a placed component to select it. Use the Properties panel on the right to adjust values (resistance, voltage, frequency, etc.).

5. **Run simulation** - Click the "Run" button in the toolbar or press Space. The oscilloscope will show voltage waveforms from any connected probes.

### Working with the Oscilloscope

1. **Add probes** - Select the Probe tool from the palette and click on a node to measure its voltage.

2. **Adjust scales** - Use the V/div and Time/div buttons, or click on the scale values to adjust manually.

3. **Set trigger** - Choose trigger mode (Auto/Normal/Single), edge (Rising/Falling), and level. Click on a channel to set it as trigger source.

4. **Use cursors** - Enable cursor mode to measure time intervals and voltage differences.

5. **FFT mode** - Toggle FFT to see frequency spectrum of the signal.

### Running Bode Analysis

1. Add an AC voltage source as input and a probe at the output.
2. Click the "Bode" button to open the Bode plot panel.
3. Set frequency range and click "Recalc" to run the analysis.
4. View magnitude and phase response across frequency.

### Tips

- Use **engineering notation** when entering values: 1k = 1000, 4.7u = 4.7µ, 10n = 10 nano
- **Double-click** a component to rotate it
- Press **F1** to see keyboard shortcuts
- **Middle-click and drag** to pan the canvas
- **Scroll wheel** to zoom in/out
- Click category headers in the palette to **collapse/expand** sections

## Keyboard Shortcuts

| Key | Action |
|-----|--------|
| Escape | Cancel current action, return to select tool - and cancel an auto-update that is counting down |
| Delete/Backspace | Delete the selection - one act, whatever it holds, and undoable |
| R | Rotate component (while placing or selected) |
| W | Switch to Wire tool |
| G | Toggle grid visibility |
| S | Toggle snap-to-grid |
| Ctrl+C | Copy selected component |
| Ctrl+X | Cut selected component |
| Ctrl+V | Paste component |
| Ctrl+D | Duplicate selected component |
| Ctrl+S | Save circuit |
| Ctrl+O | Open circuit |
| Ctrl+Z | Undo - any edit, including a delete, a value, a rotation or a whole circuit swap |
| Ctrl+Shift+Z / Ctrl+Y | Redo |
| Ctrl+A | Select everything, parts and wires: Delete then removes all of it, one Ctrl+Z brings it back |
| Space | Start/pause simulation |
| + / - | Adjust simulation speed |
| Ctrl+K | Open spotlight search |
| Ctrl+G | Open subcircuit creation dialog (with selection) |
| F1 | Show keyboard shortcuts dialog |

Mouse: middle-drag pans and the wheel zooms. Without a middle button, pick the **Pan** tool and
left-drag, or use the toolbar's **-** / **+** / **Fit**. Over the scope the wheel changes time/div
(Shift+wheel volts/div); over the palette or properties it scrolls them.

## Technical Details

### Circuit Solver

The simulator uses Modified Nodal Analysis (MNA) to solve circuit equations:

1. Build conductance matrix $G$ and current vector $I$
2. Each component "stamps" its contribution to the matrix
3. Solve $Gx = I$ using Gaussian elimination with partial pivoting
4. Iterate with Newton-Raphson for nonlinear components until convergence

### Transient Analysis

For time-domain simulation:
- Capacitors use companion model: $I = C \frac{V - V_{prev}}{\Delta t}$
- Inductors use companion model: $V = L \frac{I - I_{prev}}{\Delta t}$
- Adaptive time step based on highest frequency signal
- 50-300 samples per period for smooth waveforms

### Component Models

- **Diode**: Shockley equation $I = I_s \left( e^{\frac{V}{nV_t}} - 1 \right)$
- **LED**: Diode model with forward voltage drop based on color
- **Zener**: Reverse breakdown with knee resistance $R_z$
- **BJT**: Ebers-Moll model with $\beta$, Early voltage $V_{AF}$, saturation current $I_s$
- **MOSFET**: Square-law model $I_D = K_n(V_{GS} - V_{th})^2$ with cutoff, triode, and saturation regions
- **JFET**: Shockley equation with $I_{DSS}$ and pinch-off voltage $V_P$
- **Op-Amp**: VCVS with gain $A_{OL}$, GBW, slew rate, and rail limiting
- **Thyristor**: Latching behavior with trigger conditions

## File Structure

```
circuit_toy/
├── meson.build              # Meson build configuration
├── README.md                # This file
├── include/                 # Header files
│   ├── types.h              # Common type definitions
│   ├── matrix.h             # Matrix/Vector operations
│   ├── component.h          # Component definitions
│   ├── circuit.h            # Circuit container
│   ├── circuits.h           # Pre-built circuit templates
│   ├── simulation.h         # Simulation engine
│   ├── analysis.h           # Bode plot analysis
│   ├── render.h             # SDL2 rendering
│   ├── ui.h                 # UI system
│   ├── input.h              # Input handling
│   ├── file_io.h            # File I/O
│   └── app.h                # Main application
├── src/                     # Source files
│   ├── main.c               # Entry point
│   ├── app.c                # Application logic
│   ├── matrix.c             # Linear algebra
│   ├── component.c          # Component implementation
│   ├── circuit.c            # Circuit management
│   ├── circuits.c           # Circuit template implementations
│   ├── simulation.c         # Simulation engine
│   ├── analysis.c           # Bode plot and frequency analysis
│   ├── render.c             # SDL2 rendering
│   ├── ui.c                 # UI rendering
│   ├── input.c              # Input handling
│   └── file_io.c            # File save/load
└── subprojects/             # Dependencies (SDL2)
```

## Platform Support

- Windows (x64) - Primary development platform
  - No VC++ Redistributable required - standalone executable with static CRT linking
- Linux (x64) - Tested on Ubuntu
- macOS (x64, arm64) - Should work with SDL2

## Known Issues / Work in Progress

- **Subcircuits now simulate.** Select some components, press Ctrl+G, and the block you place
  is solved along with everything else: each instance owns its internal components (so two
  blocks of the same type keep separate capacitor charges), internal sources and inductors get
  their own matrix rows, and the pins carry current so the flow animation runs through the
  block instead of stopping at its edge. `template_smoke --sub-test` builds three definitions
  the way the dialog does and drives each one: a divider, an RC that has to hold its charge,
  a block with a voltage source inside it, and a block nested inside another block, which is
  expanded to eight levels deep.

- **SPICE import covers the passive subset.** `.SUBCKT` bodies made of R, L, C and `X`
  instances import and simulate; `.MODEL` cards, semiconductor instances, `.PARAM`
  expressions and parameterised subcircuits do not, and each unsupported line is counted and
  named in the import summary rather than being silently dropped. There is a **SPICE** button on
  the toolbar now: it opens the system file dialog, imports every `.SUBCKT` it understands and
  puts them in the Circuits tab, reporting what it skipped in the status bar. `--import-spice`
  still works from the command line.

- **Current flow display** uses terminal currents from the converged solution. The display sums branch currents for tree-shaped wire networks and uses a minimum-norm solution for parallel paths and loops. `--flow-test` checks current conservation on the template library and an AC circuit with parallel ground returns. `--flowdir-test` checks slow reversals, fast AC, DC bias and ripple.

- **DCM in an asynchronous converter** - a buck in discontinuous conduction has an interval
  where neither the switch nor the diode conducts, and with an ideal switch that leaves the
  switch node undefined; it runs away to kilovolts at every time step the template system can
  offer. What it needs is a switch model with a defined off-state capacitance, or local time
  step control across a commutation. Written up in `docs/ROADMAP.md`; the lesson lives in the
  notes of **Discrete Buck, Node by Node** instead of in a template of its own.

- **Two transmission line models, for two different jobs.** `COMP_DELAY_LINE` is a signal line:
  Bergeron's method, with the propagation delay carried in a history buffer, so it is exact for
  a lossless line at any time step (`--line-test` is the oracle). Every template that needs
  propagation now uses it - Signal Reflections, Termination, Scope Input Impedance and
  Transmission Line (real delay). `COMP_TLINE` remains the power-line model - per-mile R, X and
  B at 60 Hz, nominal pi - which is the right thing for a 345 kV circuit and the wrong thing for
  a 5 ns cable. Neither models loss with frequency, so neither shows dispersion.

## License

MIT License - See LICENSE file for details.

## Acknowledgments

- Inspired by **[Paul Falstad's circuit.js](https://www.falstad.com/circuit/)** ([source](https://github.com/pfalstad/circuitjs1)) - the example-first library, the current dots, the click-anything feel
- Inspired by **[The Powder Toy](https://github.com/The-Powder-Toy/The-Powder-Toy)** - the sandbox feel: a
  shelf of parts, a blank sheet, and no wrong way to start. Drop things down, wire them up, break
  them on purpose and watch what happens. Nothing here asks you to declare what you are building
  before you build it
- Architecture follows the same C/SDL2 pattern
- Synthwave color theme inspired by 1980s aesthetics
- Component models based on SPICE simulation principles
