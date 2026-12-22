# EE Review circuits with the original wiring

The [exporter](../tools/ee_review.js) reads the HTML build tables and leaves the course files untouched. Each netlist keeps the listed components, connections, source timing and values. Circuit Toy supplies device models, initial conditions and scope settings. Tables with alternative AC and pulse sources produce separate files.

## Open a circuit

Use a source checkout with Node.js, Python and both Circuit Toy executables. From the repository root, choose a fresh output directory and run

```powershell
node tools/ee_review.js ../EE_Review out/direct
python tools/spice_run.py out/direct --exe build/tools/template_smoke.exe --output out/init.json
./build/circuit-playground.exe --netlist out/direct/m13l04.cir
```

You can also open a generated file with the portable app. From its folder, run `./circuit-playground.exe --netlist path/to/lesson.cir`. A file with a `.scope` directive opens paused after the capture. Press **Run** to continue or **Reset** to start again.

## Read the trace

- Check the operating point, then test what the lesson asks you to observe. An oscillator can start with a short burst and decay. Look at the last few cycles as well as the first few.
- Check warnings before interpreting a flat trace. An open load, a short across a resonator or two ideal voltage sources driving the same node can prevent the expected response. Hover over **More** to read a long warning.
- If the time step is too large for a pulse edge, shorten the window or add steps. Try `--scope "2.2u steps=22000 gate_h gate_l sw filt"` with `m16l04.cir` to inspect switching at 100 ps per step. Repeat with a finer step to see whether the peak settles. The trace summary includes peaks between scope samples. Use `--netlist-trace-steps` to inspect their times. Gate voltages in this capture are relative to ground. Subtract the corresponding source voltage when reading gate drive.
- The small-signal BJT model has a 625 mW rating. If the simulator flags excess power, check the bias and device choice. Generic transistor names alone do not identify a package rating.

For separate experiments with revised wiring, device assumptions or stimuli, see the [alternate labs](EE_LABS.md) and [companion experiments](EE_EXAMPLES.md).

## Keep AC and transient inputs separate

For the precision sensor lesson, the following line gives the input a 25 mV DC bias and a 25 mV peak sine at 10 Hz. The last term specifies a 1 V small-signal drive for `--netlist-ac`.

```text
VSENS inp 0 DC 25m SIN(25m 25m 10) AC 1
```

The ideal stages have gains of 10 and 8.192. In the transient, the 0–50 mV input maps to 0–4.096 V at the ADC input. In the AC analysis, divide the output phasor by the input phasor to read the gain of 81.92 V/V. The ideal stages omit bandwidth and supply limits.

```powershell
./build/circuit-playground.exe --netlist out/direct/m12l15.cir
./build/tools/template_smoke.exe --netlist-ac out/direct/m12l15.cir 0.1 10 10000
```

For voltage and current sine sources, `AC 0` suppresses the small-signal drive. Omitting the AC term keeps the sine amplitude as the drive. A time-domain sweep uses the transient waveform.

## What the importer supplies

- Signed magnetic coupling with `0 < abs(K) < 1` expands into leakage inductors, magnetizing inductance and an ideal transformer. Positive K dots the first pins. Negative K reverses the secondary dot while retaining both winding current references. For `m14l06`, the figure specifies opposite dots and the table supplies the magnitude 0.98. Shared windings and arbitrary coupling matrices are unsupported.
- [Named blocks](../src/netlist_models.h) expand into editable parts with separate internal nodes per instance. These are functional models. Examples include the LM311 collector, switch networks, an INA128 with external gain resistor, a line driver, CAN, RS-485 and LVDS. Logic thresholds, output resistance, common mode and comparator behavior are simplified. Transmission lines are lossless.
- `SHIFT_REGISTER` is a native eight-bit serial component. The first three of four stages in the SPI chain feed the next stage and the last one drives MISO. All sample on the same rising clock edge with select low. Each uses a midpoint threshold and a 10 Ω output driver referenced to the connected rails.
- The 3.3 V LDO has 0.2 V dropout and 100 mΩ output resistance. Current limiting uses a 1 V reference and a 10,000× current mirror. The protection IC models voltage thresholds only. Power MOSFET geometry, body diodes and 100 pF switch capacitance are model choices where the table supplies only a class. For `POWER_NMOS` and `POWER_PMOS`, the width sets on-resistance only. The default excludes gate capacitance inferred from that width. **Gate C** can restore the estimate. The logic-level discharge switch uses the built-in IRLZ44N.
- `.option cold_start` starts otherwise unspecified capacitors at zero volts and clears initial PN junction charge for bipolar transistors, silicon diodes and varactors. Use `.option zero_junctions` to clear junction charge alone. Local capacitor presets still apply. Without either option a capacitor preset preserves the transistor bias charge. The simulator uses a DC solve for the initial bias and records transient samples only after time advances. `IC=0` also works on an individual capacitor. `.option neutral_plates` enforces zero net charge on isolated ideal capacitor plates at initialization. `.option electrical_only` disables generic thermal cutoffs on the imported surge circuit.
- Imported SPICE voltage and current pulses count PW from the end of the rise. Built-in preset voltage sources keep their original duty cycle convention.
- Bare AC magnitudes use a 60 Hz preview tone. The export for `m12l14` uses 90 dB output-referred rejection at noise gain two, with a 10 kHz corner.
