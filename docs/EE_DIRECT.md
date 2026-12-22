# EE Review circuits with the original wiring

See the [full lesson behavior report](EE_BEHAVIOR.md) for the latest comparison across all 178 tables. This page covers 30 focused comparisons and checks that each desktop scope preview opens paused with data.

The default export reads the EE Review HTML build tables without writing to the course checkout. It preserves the listed components, connections, source timing and values. Circuit Toy supplies device models, initial conditions and scope settings. The [optional lab variants](EE_LABS.md) are separate and sometimes change the experiment.

On Windows, EE Review revision `6b3d6f6` produces **178 build tables and 180 decks**. Two tables have alternative AC and pulse sources. **All 178 tables pass DC initialization** for every variant, with no skipped parts. Initial conditions can differ from steady DC bias. Each lesson still needs its own tests for gain, timing or other intended behavior.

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

## Recheck of 18 original tables

The [behavior report](EE_BEHAVIOR.md) includes 192 paired observations on these 18 tables. The filter has separate pulse and AC experiments. Both engines produced measurements for 18 of the 19 experiments. Both rejected the ideal sources in the microphone preamp. The results below use the original circuit connections. The [companion experiments](EE_EXAMPLES.md) have separate scores.

We reran all 16 unresolved tables, including both filter analyses. The original source models yielded readings for 16 of 17 experiments. The 164 paired measurements include 10 from a separate microphone test with 50 Ω generators. The two previously verified tables retain their earlier measurements.

To investigate the microphone preamp without editing the deck, specify a positive generator resistance in ohms and a scope capture. The default keeps the sources ideal. `--ac-rser` applies to all imported sine and AC voltage sources. `--scope` selects the duration, step count and nets for this run.

```powershell
./build/circuit-playground.exe --netlist out/direct/m16l03.cir --ac-rser 50 --scope "50m steps=40000 inP inN out"
./build/tools/template_smoke.exe --netlist-trace-dense out/direct/m16l03.cir .05 1000 --ac-rser 50
```

| Table | Result | What the two simulations established |
|---|---|---|
| [Flyback](EE_BEHAVIOR.md#module-14) `m14l06` | Verified for startup | With the opposite dots specified in the figure, mean secondary current magnitude is about 36.5 A during switch-off and 10 A during switch-on. Halving the step from 10 to 5 ns confirms the effect. The output is still rising at 500 µs. The roughly 2 kV switch peak depends on the models. |
| [SAR front end](EE_BEHAVIOR.md#module-17) `m17l02` | Verified for sample-and-hold | All 100 held samples track the input at the falling edge within 0.53 mV. The op-amp settles at 5 V. The table contains no SAR logic. Digital codes in the report are instrument readings only. |
| [Active load](EE_BEHAVIOR.md#module-05) `m05l11-4` | Partial | The −0.505 V DC bias and 0.138 V transistor drop agree with the lesson. With the specified sine the output clips over a 6.53 V range, contradicting the flat transient described in the text. With a 100 V forward Early voltage, the bias moves to 4.75 V and gain at 1 kHz is about 2,000 V/V. The 1 mA tail splits into about 0.5 mA per side, so each output resistance is about 200 kΩ. Their parallel value times 20 mS explains the gain. |
| [Class AB](EE_BEHAVIOR.md#module-07) `m07l02` | Partial | Efficiency is about 47%. The load receives 5.37–5.39 W against a 6.25 W target. Each transistor dissipates about 2.9 W. |
| [Colpitts](EE_BEHAVIOR.md#module-09) `m09l01`, `m09l01-3` | Partial × 2 | The 7.12 MHz frequency is present at startup. The final fifth of the 10 µs capture retains only 8.5–9.8% of the initial swing. At 5 µs the shorter capture retains 31–33%. The emitter bias agrees with the stated 1.35 V. In separate trials on `m09l01`, changing C2 to 33 pF or L1 to 40 µH shifts the frequency to 10.0 or 3.56 MHz respectively. Both signals decay. |
| [Low-power amplifiers](EE_BEHAVIOR.md#module-11) `m11l02` | Partial | Both 200 mV steps have the same rise time within each engine. The three-pin op-amps have identical models and the external 3.3 V rail feeds no device. Its current cannot measure their power. A 200 pF compensation model gives 3.2, 1.63 and 0.71 µs rise times at 10, 20 and 100 µA. |
| [SPI chain](EE_BEHAVIOR.md#module-20) `m20l08` | Partial | Both engines put the first bit at successive outputs on edges 8, 16, 24 and 32. With the requested first edge at 25 ns, the original 45 ns period puts edge 32 at 1.420 µs. There are 36 edges before select releases. The 50 ns period from the prose gives 32 edges in a separate timing test. |
| [Two-stage amplifier](EE_BEHAVIOR.md#module-05) `m05l11-5` | Blocked | Q5 draws 334 mA at the base and dissipates 2.51 W. The output stays near −14.32 V under three startup conditions. |
| [RC oscillator](EE_BEHAVIOR.md#module-09) `m09l01-5` | Blocked | The loaded feedback network attenuates too much for gain 29. Both a 1 mV seed and an uncharged start die out. |
| [Crystal oscillator](EE_BEHAVIOR.md#module-09) `m09l03` | Blocked | RF is explicitly 1 mΩ across the resonator. The input and output stay essentially tied together. |
| [Gate drive](EE_BEHAVIOR.md#module-12) `m12l12` | Blocked | The 10 V gate pulse is present. The drain is fixed at 48 V and the load inductor ends on an open net. Both load currents are negligible. |
| [Load step](EE_BEHAVIOR.md#module-13) `m13l01-3` | Blocked | The 10 µF capacitor loses 1.25 V during the first pulse. Starting at 5 V leaves 3.75 V after 25 µs. No regulator or other supply replenishes the charge. |
| [Ferrite bead](EE_BEHAVIOR.md#module-14) `m14l02` | Blocked | The 100 mV AC source drives `in`. The bead input `in_filt` is on a separate net. |
| [LC filter](EE_BEHAVIOR.md#module-14) `m14l07` | Blocked | The 20 mΩ resistor bridges the choke. The output retains 71% of the input at 10 MHz and 172 mV of the 200 mV pulse swing. |
| [Microphone preamp](EE_BEHAVIOR.md#module-16) `m16l03` | Blocked | Parallel ideal sources demand different voltages at the same node. With 50 Ω generators, both simulators show a 2 mV peak-to-peak differential input. Both input amplifiers lack feedback and spend 99.8% of the time at the rails. |
| [Class D](EE_BEHAVIOR.md#module-16) `m16l04` | Blocked | The PMOS drain is tied to the positive rail and the opposed gate drives enable the two devices together. The importer flags M1. Switch swings disagree at 1 ns (2.48 V versus 0.82 V) and 100 ps (1.44 V versus 0.82 V). Both models draw about 292 A from the positive rail, indicating cross-conduction. The ideal sources and simplified devices limit the physical meaning of that figure. |
| [Delta-sigma](EE_BEHAVIOR.md#module-17) `m17l04` | Blocked | The capacitor returns to ground. There is no clocked quantizer and both outputs settle to DC. |

For the RC oscillator, let `x = sRC` with R = 10 kΩ and C = 10 nF. The 1 kΩ load into an ideal virtual ground gives a normalized ladder denominator of `(x+2)((x+2)(x+11)−1)−(x+11) = x³+15x²+46x+31`. At phase reversal, `x = j√46`, so feedback is −1/659. The specified inverting gain of −29 gives a loop magnitude of just 29/659.

## Cases that need interpretation

| Table | Observable | Limit |
|---|---|---|
| `m05l11-5` | Q2's base-collector junction and Q5's base-emitter junction conduct from the grounded input toward VEE. Circuit Toy reports a Q5 overload of 2.51 W against its 0.625 W rating. | The output stays near the negative rail. This operating point cannot establish amplifier gain or slew rate. The separate lab changes the bias and compensation. |
| `m13l01-3` | A pulsed current sink discharges the 10 µF capacitor by about 5.5 V in 200 µs. | No regulator, replenishing supply or starting voltage is specified. The zero-charge capture measures voltage change only. |
| `m17l02` | Measure the hold capacitor. | The op-amp negative input is grounded. Its output saturates, so the circuit cannot demonstrate a unity-gain buffer. |
| `m17l17` | With zero net charge on the isolated plate, code 1000 gives 2.5 × 8.08 / 16.08 = 1.25622 V. | The written input is static. There is no code transition or full monotonicity sweep. |
| `m20l08` | Measure first MISO rise with the written 45 ns clock and 95 ns data period. The first rising clock starts at 25 ns. | The prose calls for 50 ns and 100 ns periods. |
| `m22l04` | Follow N2 and N4 through the 2 kV pulse and recovery. With a 1.2 µs rise and a 50 µs plateau, the input starts falling at 51.2 µs. | The model covers electrical response only. Pulse energy ratings and survival are outside this check. |

## Direct measurements

The 30 comparisons below met the limits in [the test driver](../tools/ltspice_review.py). Measurements use the command-line samples. The desktop preview uses display decimation. The flyback and SPI previews span the full requested 500 µs and 5 µs. These spot checks sample the first 45 µs and 2 µs respectively. A flat line is expected for a DC result.

| Table | Signal and measurement | Window | Circuit Toy | LTspice |
|---|---|---|---|---|
| `m02l04` | out peak-to-peak | 20 ms | 4.77406 V | 4.77406 V |
| `m05l11-5` | output last sample | 1 ms | −14.3204 V | −14.3155 V |
| `m05l11-5` | VEE current | DC | −339.242 mA | −338.962 mA |
| `m08l01` | vco frequency | 4 µs | 19.3651 MHz | 19.3743 MHz |
| `m08l03` | output last sample | 4 ms | 1.0003 V | 1.00031 V |
| `m08l06` | out_buf peak-to-peak | 40 µs | 2.99997 V | 2.99997 V |
| `m08l07` | out peak | 2 ms | 2.00019 V | 1.99998 V |
| `m08l08` | cap frequency | 16 µs | 224.215 kHz | 219.821 kHz |
| `m09l04` | out frequency | 10 ms | 468.75 Hz | 469.994 Hz |
| `m12l14` | out peak-to-peak | 33.3333 ms | 63.2444 µV | 63.2454 µV |
| `m12l15` | adc_in peak-to-peak | 200 ms | 4.096 V | 4.096 V |
| `m13l01` | vout peak-to-peak | 100 µs | 39.5788 mV | 39.5799 mV |
| `m13l01-3` | vout peak-to-peak | 200 µs | 5.49994 V | 5.50018 V |
| `m13l04` | vout last sample | 30 µs | 869.058 mV | 871.487 mV |
| `m14l06` | out last sample | 45 µs | 0.485255 V | 0.48561 V |
| `m14l09` | out DC | DC | 1.99998 V | 2 V |
| `m14l10` | v3 first rise | 40 ms | 13.9 ms | 13.8629 ms |
| `m14l12-2` | rail last sample | 100 ms | 40.1852 mV | 40.1694 mV |
| `m15l03` | cs DC | DC | 3.60596 V | 3.60596 V |
| `m15l04` | bat_term last sample | 100 s | 3.06 V | 3.06 V |
| `m17l02` | hold peak-to-peak | 1 ms | 3.14983 V | 3.14999 V |
| `m17l17` | vcm last sample | 2 µs | 1.25622 V | 1.25622 V |
| `m18l04` | hp_in peak-to-peak | 4 ms | 6.01495 V | 6.01651 V |
| `m20l02` | receiver_in peak | 60 ns | 3.29994 V | 3.29994 V |
| `m20l05` | rxout peak-to-peak | 8.68 µs | 5 V | 5 V |
| `m20l06` | rxd2 peak-to-peak | 3 µs | 5 V | 5 V |
| `m20l08` | miso first rise | 2 µs | 1.425 µs | 1.420645 µs |
| `m20l09` | dp_rx − dn_rx peak-to-peak | 10 ns | 699.65 mV | 699.65 mV |
| `m22l04` | N4 peak | 200 µs | 711.001 V | 711.007 V |
| `m22l04` | N2 peak | 200 µs | 1256.76 V | 1256.86 V |
| `m22l04` | Rdamp current at 30 µs | 200 µs | 381.205 A | 381.204 A |
| `m22l05` | N3 − N2 peak-to-peak | 33.3333 ms | 2 V | 2 V |
| `m23l06` | out peak-to-peak | 2 s | 200.303 mV | 200.318 mV |

### Interpreting the two model changes

- The built-in 2N3904 and 2N3906 models now put 20 Ω between the base lead and the internal transistor junctions. The table above uses corresponding simplified LTspice models. An independent run with the stock LTspice 26.2.1 library gave −14.277 V and −336.136 mA at DC. Both show overload. Circuit Toy omits some high-current effects and the stock models' collector and emitter resistances.
- The imported `ZENER BV=... RZ=...` model assumes 1 GΩ of off-state leakage across each junction. This gives a grounded anti-series pair a finite midpoint impedance at zero bias. No midpoint is wired to ground by the importer. An isolated pair still triggers the floating-node diagnostic. LTspice splits the series resistance equally between the two diodes, so the comparison uses external terminals and load current. The internal midpoint voltages depend on how the model distributes resistance.
- For the surge, `--netlist-trace out/direct/m22l04.cir 0.0002 500` uses 10 ns integration steps. At 500 common sample times the largest absolute differences were 0.150 V at N2, 0.230 V at N4 and 0.102 A through Rdamp, rounded up. At 5 ns (1,000 samples), all three differences decreased.

## What the importer supplies

- Signed magnetic coupling with `0 < abs(K) < 1` expands into leakage inductors, magnetizing inductance and an ideal transformer. Positive K dots the first pins. Negative K reverses the secondary dot while retaining both winding current references. For `m14l06`, the figure specifies opposite dots and the table supplies the magnitude 0.98. Shared windings and arbitrary coupling matrices are unsupported.
- [Named blocks](../src/netlist_models.h) expand into editable parts with separate internal nodes per instance. These are functional models. Examples include the LM311 collector, switch networks, an INA128 with external gain resistor, a line driver, CAN, RS-485 and LVDS. Logic thresholds, output resistance, common mode and comparator behavior are simplified. Transmission lines are lossless.
- `SHIFT_REGISTER` is a native eight-bit serial component. The first three of four stages in the SPI chain feed the next stage and the last one drives MISO. All sample on the same rising clock edge with select low. Each uses a midpoint threshold and a 10 Ω output driver referenced to the connected rails. LTspice uses a separate circuit of eight D flip-flops per stage.
- The 3.3 V LDO has 0.2 V dropout and 100 mΩ output resistance. Current limiting uses a 1 V reference and a 10,000× current mirror. The protection IC models voltage thresholds only. Power MOSFET geometry, body diodes and 100 pF switch capacitance are model choices where the table supplies only a class. The logic-level discharge switch uses the built-in IRLZ44N.
- `.option cold_start` starts otherwise unspecified capacitors at zero volts for the peak detector, pulsed load and hold circuit. `IC=0` also works on an individual capacitor. `.option neutral_plates` enforces zero net charge on isolated ideal capacitor plates at initialization. `.option electrical_only` disables generic thermal cutoffs on the imported surge circuit.
- Imported SPICE voltage and current pulses count PW from the end of the rise. Built-in preset voltage sources keep their original duty cycle convention.
- Bare AC magnitudes use a 60 Hz preview tone. The export for `m12l14` uses 90 dB output-referred rejection at noise gain two, with a 10 kHz corner. See the [frequency sweep](EE_BEHAVIOR.md#module-12) for the full response.
