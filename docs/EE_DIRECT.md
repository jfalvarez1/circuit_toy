# EE Review circuits with the original wiring

The default export reads the EE Review HTML build tables without writing to the course checkout. It preserves the listed components, connections, source timing and values. Circuit Toy supplies device models, initial conditions and scope settings. The [optional lab variants](EE_LABS.md) are separate and sometimes change the experiment.

On the Windows v3.34.0 candidate, course revision `00d1056` produces **178 tables and 180 decks**. Two tables have alternative AC and pulse sources. **176 of 178 tables** pass the initialization checks for every variant, up from 148. No parts were skipped. The two exceptions are the amplifier and surge clamp below. Starting a circuit successfully does not verify its intended lesson.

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

## What the importer supplies

- Positive pairwise magnetic coupling with `0 < K < 1` expands into leakage inductors, magnetizing inductance and an ideal transformer. Dot polarity follows the first pin of each winding. Shared windings and arbitrary coupling matrices are unsupported.
- [Named blocks](../src/netlist_models.h) expand into editable parts with separate internal nodes per instance. These are functional models. Examples include the LM311 collector, switch networks, a shift register, an INA128 with external gain resistor, a line driver, CAN, RS-485 and LVDS. Logic thresholds, output resistance, common mode and comparator behavior are simplified. Transmission lines are lossless.
- The 3.3 V LDO has 0.2 V dropout and 100 mΩ output resistance. Current limiting uses a 1 V reference and a 10,000× current mirror. The protection IC models voltage thresholds only. Power MOSFET geometry, body diodes and 100 pF switch capacitance are model choices where the table supplies only a class. The logic-level discharge switch uses the built-in IRLZ44N.
- `.option cold_start` starts otherwise unspecified capacitors at zero volts for the peak detector, pulsed load and hold circuit. `IC=0` also works on an individual capacitor. `.option neutral_plates` enforces zero net charge on isolated ideal capacitor plates at initialization. `.option electrical_only` disables generic thermal cutoffs on the imported surge circuit.
- Bare AC magnitudes are previewed at the simulator's default 60 Hz. The PSRR check assumes 80 dB input-referred rejection at nominal 5 V. These captures provide one frequency point. The default export does not add a frequency sweep.
