# Alternate EE Review labs

Open a prepared circuit from the repository root with `./build/circuit-playground.exe --netlist out/ee-review-labs/m14l10.cir`. The display pauses on the first 40 ms. Measure from the first rail to the last, then change a delay resistor and run the experiment again. The [README](../README.md#run-the-ee-review-labs) has the export and test commands.

Use the [direct export](EE_DIRECT.md) for the original table connections and stimuli. The separate `--labs` option creates the experiments below. Read the comments in the generated file before changing a model parameter.

## How to interpret the models

The generator writes the assumptions into each deck and its manifest. Edits to a programming resistor whose value is used at export require re-exporting the model. The three-stage amplifier is a modified circuit. Its original version has no verified operating point. The flyback tests cover startup only. The surge experiment omits component failure. The communications examples check individual levels or timing and use lossless lines. The PSRR and emissions examples are single-tone observations. No margin, device rating or frequency sweep follows from these checks.

| Lab | Model or repair |
|---|---|
| `m02l04` | Inverting open collector with 10 ohm sink and the table feedback network. |
| `m05l11-5` | Add 1 nF from the differential-stage output to ground. Modified experiment. Add 9.53k emitter degeneration to Q5 for about 1.5 mA, excite with a 1 kHz tone. The original circuit overloads Q5. |
| `m06l09` | Original devices. The DC solver temporarily shunts an extreme initial voltage, removes the shunt, then verifies convergence. |
| `m08l01` | Restore ref and lf2 pin names. Scale XOR input and output between 1 and 5 V. Square VCO, 15 MHz + 10 MHz/V. |
| `m08l03` | Restore the input pin and Unicode minus on complementary gain. Each changeover is a pair of driven SPDT contacts. |
| `m08l06` | Three ideal changeovers. No charge injection or rail limiting. |
| `m08l07` | Assert reset at the operating point, release after 10 us. |
| `m08l08` | Restore S and R pin names. Active-high reset-priority SR latch sampled once per time step. |
| `m09l04` | Restore S and R pin names. Active-high reset-priority SR latch sampled once per time step. |
| `m12l14` | Illustrative 80 dB input-referred PSRR and 100k open-loop gain. Restore 5 V bias. Check at 1 kHz. |
| `m12l15` | Follow the 25 mV biased sine through the two ideal gain stages. Older tables use an INA gain of 1 + 50 kΩ/RG and matched 10 MΩ bias returns. |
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
| `m22l04` | Electrical response only. No pulse-energy or thermal ratings supplied for surge components. Extra 100 MΩ shunts from the clamp midpoints to ground in this variant. |
| `m22l05` | Coupled pair via leakage and magnetizing inductors. K=0.99, primary 10m, secondary 10m. 10 kHz differential tone for a time-domain spot check. |
| `m23l06` | Ideal unity-gain instrumentation amplifier. Common-mode rejection is ideal. |

## Netlist extensions

* `.scope 40m v1 v2 v3` requests a 40 ms preview with named probes when opened with `--netlist`. A plain file still loads into the editor without starting a simulation. Pasting parts does not start a preview.
* `C1 rail 0 2.2m IC=1.2` starts the capacitor charged to 1.2 V. `T1 a b 50 1n IC=1.2` initializes the common-mode voltage on a lossless line.
* `X1 ctl out 0 VCO 15MEG 10MEG` uses a square wave, with base frequency in Hz and slope in Hz/V. `X2 s r q SR_LATCH` uses active-high inputs. `X3 data clk q0 q1 SHIFT2 3.3` shifts two bits on rising edges at the stated logic level.
* `X4 p1 p2 s1 s2 TRANSFORMER 0.1` uses the secondary-to-primary turns ratio. The exporter adds leakage and magnetizing branches from the coupled pair.
* `.option electrical_only` disables thermal failure for imported parts in that deck. The surge lab needs this because the generic diode package ratings do not describe a pulse-rated assembly.
