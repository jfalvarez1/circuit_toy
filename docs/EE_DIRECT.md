# EE Review circuits with the original wiring

The default export reads the EE Review HTML build tables without writing to the course checkout. It preserves the listed components, connections, source timing and values. Circuit Toy supplies device models, initial conditions and scope settings. The [optional lab variants](EE_LABS.md) are separate and sometimes change the experiment.

With Circuit Playground v3.34.0 for Windows, course revision `00d1056` produces **178 tables and 180 decks**. Two tables have alternative AC and pulse sources. **176 of 178 tables** pass the initialization checks for every variant, up from 148. No parts were skipped. The two exceptions are the amplifier and surge clamp below. Starting a circuit successfully does not verify its intended lesson.

## Run the checks

From the repository root, with Node.js, Python, NumPy, LTspice and both Circuit Toy executables installed, choose new output directories for each run.

```powershell
node tools/ee_review.js ../EE_Review out/direct
python tools/spice_run.py out/direct --exe build/tools/template_smoke.exe --output out/init.json
./build/circuit-playground.exe --netlist out/direct/m13l04.cir
python tools/ltspice_review.py out/direct --direct --exe build/tools/template_smoke.exe --app build/circuit-playground.exe --output out/lt-direct
```

The initialization command exits nonzero on the rejected amplifier. The comparison command checks that rejection separately, renders each other scope preview, and writes the LTspice input files, raw data, logs and `comparison.json`. Use `--only m13l04 m14l06` to repeat just the flyback checks. The comparison uses independent LTspice primitives and [functional subcircuits](../tools/ee_models.lib) with corresponding assumptions. A matching measurement covers that quantity and time window only.

## Cases that need interpretation

| Table | Observable | Limit |
|---|---|---|
| `m05l11-5` | Circuit Toy refuses an initial rail current of about 278 kA. LTspice 26.2.1 reports about 4 trillion A through VEE with the comparison models. | The input pair and Q5 create a forward junction path from the grounded input toward the negative supply. Convergence gives no credible small-signal bias. The teaching variant changes the bias and compensation. |
| `m13l01-3` | A pulsed current sink discharges the 10 µF capacitor by about 5.5 V in 200 µs. | No regulator, replenishing supply or starting voltage is specified. The zero-charge capture measures voltage change only. |
| `m17l02` | Measure the hold capacitor. | The op-amp negative input is grounded. Its output saturates, so the circuit cannot demonstrate a unity-gain buffer. |
| `m17l17` | With zero net charge on the isolated plate, code 1000 gives 2.5 × 8.08 / 16.08 = 1.25622 V. | The written input is static. There is no code transition or full monotonicity sweep. |
| `m20l08` | Measure first MISO rise with the written 45 ns clock and 95 ns data period. | The prose exercise uses different timing. |
| `m22l04` | The 2 kV surge drives the clamp. Measure N4 at 30 µs. | The two clamp midpoints are poorly defined at DC. The electrical model does not predict pulse energy ratings or survival. |

## Direct measurements

The 29 comparisons below met the limits in [the test driver](../tools/ltspice_review.py). The thirtieth table, `m05l11-5`, passed the rejection check. Measurements use the command-line samples. The desktop preview shows the same experiment with display decimation. A flat line is expected for a DC result.

| Table | Signal and measurement | Window | Circuit Toy | LTspice |
|---|---|---|---|---|
| `m02l04` | out peak-to-peak | 20 ms | 4.77406 V | 4.77406 V |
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
| `m13l04` | vout last sample | 30 µs | 863.19 mV | 871.487 mV |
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
| `m22l04` | N4 last sample | 30 µs | 710.979 V | 710.986 V |
| `m22l05` | N3 − N2 peak-to-peak | 33.3333 ms | 2 V | 2 V |
| `m23l06` | out peak-to-peak | 2 s | 200.3 mV | 200.318 mV |

## What the importer supplies

- Positive pairwise magnetic coupling with `0 < K < 1` expands into leakage inductors, magnetizing inductance and an ideal transformer. Dot polarity follows the first pin of each winding. Shared windings and arbitrary coupling matrices are unsupported.
- [Named blocks](../src/netlist_models.h) expand into editable parts with separate internal nodes per instance. These are functional models. Examples include the LM311 collector, switch networks, a shift register, an INA128 with external gain resistor, a line driver, CAN, RS-485 and LVDS. Logic thresholds, output resistance, common mode and comparator behavior are simplified. Transmission lines are lossless.
- The 3.3 V LDO has 0.2 V dropout and 100 mΩ output resistance. Current limiting uses a 1 V reference and a 10,000× current mirror. The protection IC models voltage thresholds only. Power MOSFET geometry, body diodes and 100 pF switch capacitance are model choices where the table supplies only a class. The logic-level discharge switch uses the built-in IRLZ44N.
- `.option cold_start` starts otherwise unspecified capacitors at zero volts for the peak detector, pulsed load and hold circuit. `IC=0` also works on an individual capacitor. `.option neutral_plates` enforces zero net charge on isolated ideal capacitor plates at initialization. `.option electrical_only` disables generic thermal cutoffs on the imported surge circuit.
- Bare AC magnitudes are previewed at the simulator's default 60 Hz. The PSRR check assumes 80 dB input-referred rejection at nominal 5 V. These captures provide one frequency point. The default export does not add a frequency sweep.
