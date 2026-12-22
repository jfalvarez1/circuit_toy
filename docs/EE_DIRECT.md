# EE Review circuits with the original wiring

See the [full lesson behavior report](EE_BEHAVIOR.md) for the latest comparison across all 178 tables. This page documents the original 30 focused checks and their earlier course revision.

The default export reads the EE Review HTML build tables without writing to the course checkout. It preserves the listed components, connections, source timing and values. Circuit Toy supplies device models, initial conditions and scope settings. The [optional lab variants](EE_LABS.md) are separate and sometimes change the experiment.

On Windows, EE Review revision `ee31bb5` produces **178 build tables and 180 decks**. Two tables have alternative AC and pulse sources. **All 178 tables pass DC initialization** for every variant, with no skipped parts. This checks the operating point. Each lesson still needs its own tests for gain, timing or other intended behavior.

The simulator reports excessive dissipation separately. Its 625 mW small-signal BJT model flags `m05l11-5`, `m07l01`, `m07l04` and `m23l08`. The latter three use generic transistor names. Their tables do not specify a package power rating.

## Run the checks

From the repository root, with Node.js, Python, NumPy, LTspice and both Circuit Toy executables installed, choose new output directories for each run.

```powershell
node tools/ee_review.js ../EE_Review out/direct
python tools/spice_run.py out/direct --exe build/tools/template_smoke.exe --output out/init.json
./build/circuit-playground.exe --netlist out/direct/m13l04.cir
python tools/ltspice_review.py out/direct --direct --exe build/tools/template_smoke.exe --app build/circuit-playground.exe --output out/lt-direct
```

The comparison command renders the scope previews and writes the LTspice input files, raw data, logs and `comparison.json`. Use `--only m05l11-5 m22l04` to repeat the amplifier and surge checks. The comparison uses LTspice primitives and [functional subcircuits](../tools/ee_models.lib) with corresponding assumptions. A matching measurement covers that quantity and time window only.

## Cases that need interpretation

| Table | Observable | Limit |
|---|---|---|
| `m05l11-5` | Q2's base-collector junction and Q5's base-emitter junction conduct from the grounded input toward VEE. Circuit Toy reports a Q5 overload of 2.51 W against its 0.625 W rating. | The output stays near the negative rail. This operating point cannot establish amplifier gain or slew rate. The separate lab changes the bias and compensation. |
| `m13l01-3` | A pulsed current sink discharges the 10 µF capacitor by about 5.5 V in 200 µs. | No regulator, replenishing supply or starting voltage is specified. The zero-charge capture measures voltage change only. |
| `m17l02` | Measure the hold capacitor. | The op-amp negative input is grounded. Its output saturates, so the circuit cannot demonstrate a unity-gain buffer. |
| `m17l17` | With zero net charge on the isolated plate, code 1000 gives 2.5 × 8.08 / 16.08 = 1.25622 V. | The written input is static. There is no code transition or full monotonicity sweep. |
| `m20l08` | Measure first MISO rise with the written 45 ns clock and 95 ns data period. | The prose exercise uses different timing. |
| `m22l04` | Follow N2 and N4 through the 2 kV pulse and recovery. With a 1.2 µs rise and a 50 µs plateau, the input starts falling at 51.2 µs. | The model covers electrical response only. Pulse energy ratings and survival are outside this check. |

## Direct measurements

The 30 comparisons below met the limits in [the test driver](../tools/ltspice_review.py). Measurements use the command-line samples. The desktop preview shows the same experiment with display decimation. A flat line is expected for a DC result.

| Table | Signal and measurement | Window | Circuit Toy | LTspice |
|---|---|---|---|---|
| `m02l04` | out peak-to-peak | 20 ms | 4.77406 V | 4.77406 V |
| `m05l11-5` | output last sample | 1 ms | −14.32043 V | −14.31554 V |
| `m05l11-5` | VEE current | DC | −339.242 mA | −338.962 mA |
| `m08l01` | vco frequency | 4 µs | 19.3651 MHz | 19.3743 MHz |
| `m08l03` | output last sample | 4 ms | 1.00021 V | 1.00031 V |
| `m08l06` | out_buf peak-to-peak | 40 µs | 2.99997 V | 3.01414 V |
| `m08l07` | out peak | 2 ms | 2.00019 V | 1.99998 V |
| `m08l08` | cap frequency | 16 µs | 224.215 kHz | 219.821 kHz |
| `m09l04` | out frequency | 10 ms | 468.75 Hz | 469.994 Hz |
| `m12l14` | out peak-to-peak | 33.3333 ms | 400 µV | 399.992 µV |
| `m12l15` | adc_in peak-to-peak | 200 ms | 3.81239 V | 3.81254 V |
| `m13l01` | vout peak-to-peak | 100 µs | 39.58 mV | 39.5799 mV |
| `m13l01-3` | vout peak-to-peak | 200 µs | 5.4975 V | 5.50018 V |
| `m13l04` | vout last sample | 30 µs | 863.47 mV | 871.487 mV |
| `m14l06` | out last sample | 45 µs | 1.62622 V | 1.6227 V |
| `m14l09` | out DC | DC | 1.99998 V | 2 V |
| `m14l10` | v3 first rise | 40 ms | 13.9 ms | 13.8629 ms |
| `m14l12-2` | rail last sample | 100 ms | 40.56 mV | 40.1694 mV |
| `m15l03` | cs DC | DC | 3.60595 V | 3.60596 V |
| `m15l04` | bat_term last sample | 100 s | 3.05998 V | 3.06 V |
| `m17l02` | hold peak-to-peak | 1 ms | 3.14983 V | 3.14999 V |
| `m17l17` | vcm last sample | 2 µs | 1.25622 V | 1.25622 V |
| `m18l04` | hp_in peak-to-peak | 4 ms | 6.01494 V | 6.01651 V |
| `m20l02` | receiver_in peak | 60 ns | 3.29994 V | 3.29994 V |
| `m20l05` | rxout peak-to-peak | 8.68 µs | 5 V | 5 V |
| `m20l06` | rxd2 peak-to-peak | 3 µs | 5 V | 5 V |
| `m20l08` | miso first rise | 2 µs | 1.4 µs | 1.39514 µs |
| `m20l09` | dp_rx − dn_rx peak-to-peak | 10 ns | 699.64 mV | 699.65 mV |
| `m22l04` | N4 peak | 200 µs | 711.001 V | 711.007 V |
| `m22l04` | N2 peak | 200 µs | 1256.76 V | 1256.86 V |
| `m22l04` | Rdamp current at 30 µs | 200 µs | 381.205 A | 381.204 A |
| `m22l05` | N3 − N2 peak-to-peak | 33.3333 ms | 2 V | 2 V |
| `m23l06` | out peak-to-peak | 2 s | 200.3 mV | 200.318 mV |

### Interpreting the two model changes

- The built-in 2N3904 and 2N3906 models now put 20 Ω between the base lead and the internal transistor junctions. The table above uses corresponding simplified LTspice models. An independent run with the stock LTspice 26.2.1 library gave −14.277 V and −336.136 mA at DC. Both show overload. Circuit Toy omits some high-current effects and the stock models' collector and emitter resistances.
- The imported `ZENER BV=... RZ=...` model assumes 1 GΩ of off-state leakage across each junction. This gives a grounded anti-series pair a finite midpoint impedance at zero bias. No midpoint is wired to ground by the importer. An isolated pair still triggers the floating-node diagnostic. LTspice splits the series resistance equally between the two diodes, so the comparison uses external terminals and load current. The internal midpoint voltages depend on how the model distributes resistance.
- For the surge, `--netlist-trace out/direct/m22l04.cir 0.0002 500` uses 10 ns integration steps. At 500 common sample times the largest absolute differences were 0.150 V at N2, 0.230 V at N4 and 0.102 A through Rdamp, rounded up. At 5 ns (1,000 samples), all three differences decreased.

## What the importer supplies

- Positive pairwise magnetic coupling with `0 < K < 1` expands into leakage inductors, magnetizing inductance and an ideal transformer. Dot polarity follows the first pin of each winding. Shared windings and arbitrary coupling matrices are unsupported.
- [Named blocks](../src/netlist_models.h) expand into editable parts with separate internal nodes per instance. These are functional models. Examples include the LM311 collector, switch networks, a shift register, an INA128 with external gain resistor, a line driver, CAN, RS-485 and LVDS. Logic thresholds, output resistance, common mode and comparator behavior are simplified. Transmission lines are lossless.
- The 3.3 V LDO has 0.2 V dropout and 100 mΩ output resistance. Current limiting uses a 1 V reference and a 10,000× current mirror. The protection IC models voltage thresholds only. Power MOSFET geometry, body diodes and 100 pF switch capacitance are model choices where the table supplies only a class. The logic-level discharge switch uses the built-in IRLZ44N.
- `.option cold_start` starts otherwise unspecified capacitors at zero volts for the peak detector, pulsed load and hold circuit. `IC=0` also works on an individual capacitor. `.option neutral_plates` enforces zero net charge on isolated ideal capacitor plates at initialization. `.option electrical_only` disables generic thermal cutoffs on the imported surge circuit.
- Imported SPICE voltage and current pulses count PW from the end of the rise. Built-in preset voltage sources keep their original duty cycle convention.
- Bare AC magnitudes use a 60 Hz preview tone. The older PSRR result above used 80 dB input-referred rejection. The current export for `m12l14` uses 90 dB output-referred rejection at noise gain two, with a 10 kHz corner. The new preview measures 63.244 µV peak-to-peak in Circuit Toy and 63.245 µV in LTspice. See the [frequency sweep](EE_BEHAVIOR.md#module-12) for the full response.
