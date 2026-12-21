# EE Review lab checks

Open a prepared circuit from the repository root with `./build/circuit-playground.exe --netlist out/ee-review-labs/m14l10.cir`. The display pauses on the first 40 ms. Measure from the first rail to the last, then change a delay resistor and run the experiment again. The [README](../README.md#run-the-ee-review-labs) has the export and test commands.

The [direct import checks](EE_DIRECT.md) cover the current simulator with the original table connections and stimuli. The measurements below describe the separate `--labs` experiments.

## What was checked

The course snapshot `cd891be` has 178 build tables in 149 of 423 lessons. Two tables use alternative drives, giving 180 files. On Windows, the direct export passed 148 tables at DC, up from 146. The MOS mirror and discrete regulator now work directly. The optional `--labs` export passes the DC initialization checks for all 180 files. That includes 30 tables with model, wiring or stimulus changes. Only use the expanded files to draw conclusions about the stated experiment.

For each of the 32 previously flagged tables the runner opened the lab in the app, checked the named traces and compared one measurement with LTspice 26.2.1. All 32 were within the limits below. The reference uses the same modeling assumptions, native LTspice coupled inductors and transmission lines, and independent LTspice switches, logic and behavioral sources. Agreement checks the implementation of that model. It does not establish vendor accuracy, validate every waveform or cover the other lessons.

The CLI exports 400 samples from a transient and normally takes 40 solver steps between samples. The minimum step is 10 ps. The app uses the same duration and pauses after recording. Capture decimation can shift the visible peak. Frequency uses rising crossings after discarding the first fifth of the run. Rise is the first crossing of the midpoint. Last sample means the end of each sampled series. Values in the last column are absolute tolerance plus relative tolerance times the LTspice reading. Exact values are in the generated `comparison.json`.

| Lab | Signal and measure | Window | Circuit Toy | LTspice | Allowed difference |
|---|---|---:|---:|---:|---:|
| `m02l04` | out peak to peak | 20 ms | 4.77406 V | 4.77406 V | 0.195481 V |
| `m05l11-5` | out peak to peak | 1 ms | 0.68 mV | 0.675151 mV | 30.2545 µV |
| `m06l09` | nout2 DC | DC | 0.999984 V | 0.999984 V | 1.99998 mV |
| `m08l01` | vco frequency | 4 µs | 19.3651 MHz | 19.3743 MHz | 968.715 kHz |
| `m08l03` | output last sample | 4 ms | 1.00021 V | 1.00031 V | 30.0061 mV |
| `m08l06` | out_buf peak to peak | 40 µs | 2.99997 V | 3.01414 V | 60.1414 mV |
| `m08l07` | out peak | 2 ms | 2.00019 V | 1.99998 V | 99.9993 mV |
| `m08l08` | cap frequency | 16 µs | 224.215 kHz | 219.821 kHz | 10.9911 kHz |
| `m09l04` | out frequency | 10 ms | 468.75 Hz | 469.994 Hz | 23.4997 Hz |
| `m12l14` | out peak to peak | 2 ms | 0.4 mV | 0.399992 mV | 23.9999 µV |
| `m12l15` | adc_in peak to peak | 200 ms | 3.81281 V | 3.81296 V | 86.2592 mV |
| `m13l01` | vout peak to peak | 100 µs | 39.58 mV | 39.5799 mV | 2.7916 mV |
| `m13l01-2` | vout DC | DC | 4.99986 V | 4.99986 V | 5.99986 mV |
| `m13l01-3` | vout peak to peak | 200 µs | 45 mV | 45 mV | 2.9 mV |
| `m13l04` | vout last sample | 30 µs | 0.86319 V | 0.871487 V | 28.1446 mV |
| `m14l06` | out last sample | 45 µs | 1.62622 V | 1.6227 V | 50.6809 mV |
| `m14l09` | out DC | DC | 2 V | 2 V | 3 mV |
| `m14l10` | v3 first rise | 40 ms | 13.9 ms | 13.8629 ms | 158.629 µs |
| `m14l12-2` | rail last sample | 100 ms | 40.47 mV | 40.0807 mV | 7.00404 mV |
| `m15l03` | cs DC | DC | 3.60595 V | 3.60596 V | 46.0596 mV |
| `m15l04` | bat_term last sample | 100 s | 3.05997 V | 3.06 V | 1.306 mV |
| `m17l02` | out peak to peak | 1 ms | 3.14955 V | 3.14967 V | 0.11449 V |
| `m17l17` | vcm last sample | 2 µs | 1.25614 V | 1.25614 V | 3.25614 mV |
| `m18l04` | hp_in peak to peak | 4 ms | 6.01494 V | 6.01651 V | 0.14033 V |
| `m20l02` | receiver_in peak | 60 ns | 3.29991 V | 3.29994 V | 0.148998 V |
| `m20l05` | rxout peak to peak | 8.68 µs | 5 V | 5 V | 0.15 V |
| `m20l06` | rxd2 peak to peak | 3 µs | 5 V | 5 V | 0.15 V |
| `m20l08` | miso first rise | 2 µs | 1.58 µs | 1.57515 µs | 6 ns |
| `m20l09` | dp_rx − dn_rx peak to peak | 10 ns | 0.69964 V | 0.69965 V | 54.9825 mV |
| `m22l04` | N4 last sample | 30 µs | 710.983 V | 710.99 V | 36.5495 V |
| `m22l05` | N3 − N2 peak to peak | 500 µs | 2.09405 V | 2.09522 V | 93.8087 mV |
| `m23l06` | out peak to peak | 2 s | 0.2003 V | 0.200318 V | 4.00318 mV |

## How to interpret the models

The generator writes the assumptions into each deck and its manifest. Edits to a programming resistor whose value is used at export require re-exporting the model. The three-stage amplifier is a modified circuit. Its original version has no verified operating point. The flyback tests cover startup only. The surge experiment omits component failure. The communications examples check individual levels or timing and use lossless lines. The PSRR and emissions examples are single-tone observations. No margin, device rating or frequency sweep follows from these checks.

| Lab | Model or repair |
|---|---|
| `m02l04` | Inverting open collector with 10 ohm sink and the table feedback network. |
| `m05l11-5` | Add 1 nF from the differential-stage output to ground. Without it LTspice shows oscillation. Modified experiment. Add 9.53k emitter degeneration to Q5 for about 1.5 mA, excite with a 1 kHz tone. Original DC point unverified. |
| `m06l09` | Original devices. The DC solver temporarily shunts an extreme initial voltage, removes the shunt, then verifies convergence. |
| `m08l01` | Restore ref and lf2 pin names. Scale XOR input and output between 1 and 5 V. Square VCO, 15 MHz + 10 MHz/V. |
| `m08l03` | Restore the input pin and Unicode minus on complementary gain. Each changeover is a pair of driven SPDT contacts. |
| `m08l06` | Three ideal changeovers. No charge injection or rail limiting. |
| `m08l07` | Assert reset at the operating point, release after 10 us. |
| `m08l08` | Restore S and R pin names. Active-high reset-priority SR latch sampled once per time step. |
| `m09l04` | Restore S and R pin names. Active-high reset-priority SR latch sampled once per time step. |
| `m12l14` | Illustrative 80 dB input-referred PSRR and 100k open-loop gain. Restore 5 V bias. Check at 1 kHz. |
| `m12l15` | Ideal INA gain computed at export from 1 + 50k/RG. Matched 10 Mohm bias returns. No gain bandwidth or saturation. |
| `m13l01` | Load-step approximation only. 3.3 V at 5 V input and 100 mohm output impedance. No line regulation or loop dynamics. |
| `m13l01-2` | Original regulator. The reader uses the specified PMOS KP and threshold. The generic amplifier can drive the gate negative. |
| `m13l01-3` | Added bench supply. Original table contains only a capacitor and a current sink. Assume 5 V and 100 mohm for the missing regulator. |
| `m13l04` | Coupled pair via leakage and magnetizing inductors. K=0.98, primary 500u, secondary 5u. Assume power switch W/L 10000, body diode and 100 pF output capacitance. Unclamped leakage spikes are model dependent. |
| `m14l06` | Coupled pair via leakage and magnetizing inductors. K=0.98, primary 500u, secondary 50u. Add 100 pF switch capacitance. Retain the written dot polarity and snubber wiring. |
| `m14l09` | Current-limit branch only. Program 1 A at 10k, computed at export. Valid below compliance. |
| `m14l10` | 5 V pass stages, 2.5 V enable, buffered power good. Delays come from the actual RC networks. |
| `m14l12-2` | Precharged C1 at 1.2 V. Measure in transient. Use 10 Mohm rail leakage and a power NMOS with W/L 100000 for the low-resistance switch. |
| `m15l03` | Voltage protection only. Assume 2.5 / 4.25 V trip and milliohm pass MOSFETs. Measure shunt voltage, no overcurrent latch. |
| `m15l04` | Precharged Cbat at 3.0 V. Measure in transient. Switch charging on after initialization. 10 Mohm leakage, constant-current interval only. |
| `m17l02` | Reconnect the output as a follower, assume 10 Mohm hold leakage. |
| `m17l17` | Discharge the common plate, release reset, then switch the MSB to the written code. |
| `m18l04` | Linear audio stage with 100k open-loop gain. Use within supply and current limits. |
| `m20l02` | Buffered clock with the specified 25 ohm driver. |
| `m20l05` | Complementary driver with 30 ohms per leg, enabled differential receiver. Disabled output pulled low. |
| `m20l06` | Dominant 3.5/1.5 V drive. Recessive high impedance with weak 2.5 V bias and differential sensing. |
| `m20l08` | Follow the written timing exercise (first rise 25 ns, 50 ns period, 32 clocks), overriding the 45 ns table. Four rising-edge 8-bit registers. |
| `m20l09` | Steer +/-3.5 mA with weak 1.2 V common-mode bias into the written termination. Differential slicer. |
| `m22l04` | Electrical response only. No pulse-energy or thermal ratings supplied for surge components. 100 Mohm leakage on the otherwise floating clamp midpoints. |
| `m22l05` | Coupled pair via leakage and magnetizing inductors. K=0.99, primary 10m, secondary 10m. 10 kHz differential tone for a time-domain spot check. |
| `m23l06` | Ideal unity-gain instrumentation amplifier. Common-mode rejection is ideal. |

## Netlist extensions

* `.scope 40m v1 v2 v3` requests a 40 ms preview with named probes when opened with `--netlist`. A plain file still loads into the editor without starting a simulation. Pasting parts does not start a preview.
* `C1 rail 0 2.2m IC=1.2` starts the capacitor charged to 1.2 V. `T1 a b 50 1n IC=1.2` initializes the common-mode voltage on a lossless line.
* `X1 ctl out 0 VCO 15MEG 10MEG` uses a square wave, with base frequency in Hz and slope in Hz/V. `X2 s r q SR_LATCH` uses active-high inputs. `X3 data clk q0 q1 SHIFT2 3.3` shifts two bits on rising edges at the stated logic level.
* `X4 p1 p2 s1 s2 TRANSFORMER 0.1` uses the secondary-to-primary turns ratio. The exporter adds leakage and magnetizing branches from the coupled pair.
* `.option electrical_only` disables thermal failure for imported parts in that deck. The surge lab needs this because the generic diode package ratings do not describe a pulse-rated assembly.
