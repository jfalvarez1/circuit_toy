# Circuit Toy companion experiments

18 tables, 18 verified. Both engines returned measurements for 19 of 19 experiments, with 66 paired observations.

**These examples deliberately change the circuit or its stimulus.** Their results are separate from the [original wiring checks](EE_BEHAVIOR.md). Each entry explains the change. Paired values give Circuit Toy / LTspice in SI units. Verified applies only to the listed [experiment targets](../tools/ee_examples.txt). The examples are demonstrations, without hardware ratings.

## Reproduce

Choose fresh output directories. Use the same dependencies as the original wiring checks.

```powershell
node tools/ee_review.js ../EE_Review out/decks
python tools/ee_examples.py out/decks out/examples
python tools/ee_behavior.py out/examples --examples --exe build-static/tools/template_smoke.exe --output out/example-checks --revision 6b3d6f62a83206d56b1e2820436516e2cb77d514
./build-static/circuit-playground.exe --netlist out/examples/m16l03.cir
```

Only the last command opens a window. Change the file name to select a different experiment. Use the batch runner for the crystal, bead and filter AC tests. Each generated file starts with a change description. The other 16 files include a paused scope preview.

The [measurement key](EE_BEHAVIOR.md#reading-the-measurements) also applies here. The crystal fixture uses a 10 MHz series resonance, 20 fF motional capacitance, 5 pF holder capacitance and an assumed 40 Ω motional resistance. The rail-current test uses independent bias sinks. The 8-bit readout is calculated from the measured hold waveform.

## Module 05

| Experiment | Result | Test and interpretation | Measurements |
| --- | --- | --- | --- |
| [m05l11-4](https://github.com/jfalvarez1/EE_Review/blob/6b3d6f62a83206d56b1e2820436516e2cb77d514/lessons/module-05/lesson-11.html)<br>`.005` | Verified | Give the mirror a 10 kOhm output load to ground to set its DC level under sine drive. The 5 mV input gives a 1 kHz output centered near ground. | `mean:out` 0.047625 / 0.047602<br>`pp:out` 1.4685 / 1.4685<br>`freq:out` 1000 / 1000 |
| [m05l11-5](https://github.com/jfalvarez1/EE_Review/blob/6b3d6f62a83206d56b1e2820436516e2cb77d514/lessons/module-05/lesson-11.html)<br>`.005 + dc` | Verified | Add 9.53 kOhm Q5 emitter degeneration, 1 nF compensation and a 1 kOhm crossover path. Ground the feedback divider and drive with 1 mV at 1 kHz. Check gain near two and a negative-rail supply current below 2 mA in magnitude. | **Test 1**<br>`mean:out` -0.0060507 / -0.0060729<br>`pp:out` 0.0039809 / 0.0039808<br>`freq:out` 1000 / 1000<br>**Test 2**<br>`out` -0.006051 / -0.0060729<br>`i(VEE)` -0.0016089 / -0.001609 |

## Module 07

| Experiment | Result | Test and interpretation | Measurements |
| --- | --- | --- | --- |
| [m07l02](https://github.com/jfalvarez1/EE_Review/blob/6b3d6f62a83206d56b1e2820436516e2cb77d514/lessons/module-07/lesson-02.html)<br>`.005` | Verified | Compare a light 1 kOhm load with the original 8 ohms using the same small-signal BJTs. The lighter load recovers nearly 10 V peak at about 11 mA per transistor. | `amp:out` 9.9321 / 9.932<br>`rms:out` 7.0268 / 7.0265<br>`collector=1000:i(VCC),vcc,base1` 0.011375 / 0.011355<br>`collector=1000:i(VEE),vee,base2` 0.011442 / 0.011422 |

## Module 09

| Experiment | Result | Test and interpretation | Measurements |
| --- | --- | --- | --- |
| [m09l01](https://github.com/jfalvarez1/EE_Review/blob/6b3d6f62a83206d56b1e2820436516e2cb77d514/lessons/module-09/lesson-01.html)<br>`20e-6/200000` | Verified | Common-base comparison. Move the divider tap to the emitter and bypass the base. The collector continues swinging in the second half of a 20 µs capture. | `amp:collector` 12.22 / 12.243<br>`freq:collector` 7.2832e+06 / 7.2835e+06 |
| [m09l01-3](https://github.com/jfalvarez1/EE_Review/blob/6b3d6f62a83206d56b1e2820436516e2cb77d514/lessons/module-09/lesson-01.html)<br>`20e-6/200000` | Verified | Common-base comparison. Move the divider tap to the emitter and bypass the base. The duplicate table shows the same oscillation over 20 µs. | `amp:collector` 12.22 / 12.243<br>`freq:collector` 7.2832e+06 / 7.2835e+06 |
| [m09l01-5](https://github.com/jfalvarez1/EE_Review/blob/6b3d6f62a83206d56b1e2820436516e2cb77d514/lessons/module-09/lesson-01.html)<br>`.02/40000` | Verified | Lighten the RC ladder load with 100 kOhm input and set the inverting gain to 35. Seed C1 at 1 mV. The RC stage sustains a clipped waveform. The extra gain drives the ideal model to its rails. | `amp:out` 15 / 15<br>`freq:out` 4120.3 / 4104.3 |
| [m09l03](https://github.com/jfalvarez1/EE_Review/blob/6b3d6f62a83206d56b1e2820436516e2cb77d514/lessons/module-09/lesson-03.html)<br>`ac:1e7,1.002e7` | Verified | Characterize the crystal in isolation with a 1 V AC source and a 1 kOhm sense resistor. The original inverter, shunt and loads are disconnected for this impedance test. Transmission peaks near series resonance and falls near parallel resonance. This fixture only tests the resonator. | `out@1e+07` 0.96154 / 0.96096<br>`out@1.002e+07` 0.0039562 / 0.0040184 |

## Module 11

| Experiment | Result | Test and interpretation | Measurements |
| --- | --- | --- | --- |
| [m11l02](https://github.com/jfalvarez1/EE_Review/blob/6b3d6f62a83206d56b1e2820436516e2cb77d514/lessons/module-11/lesson-02.html)<br>`5e-4/40000` | Verified | Compare assumed 10 and 100 uA stage bias with 100 kHz and 1 MHz gain-bandwidth, and 0.05 and 0.5 V/us slew. The supply sinks model quiescent power only. A tenfold speed change accompanies the assumed bias change. The two bias sinks use 363 µW combined at 3.3 V. | `pp:out1` 0.2 / 0.2<br>`pp:out2` 0.2 / 0.2<br>`rise1090:out1` 7.0569e-06 / 7.0454e-06<br>`rise1090:out2` 7.1741e-07 / 7.0451e-07<br>`avg:i(VCC)` -0.00011 / -0.00011 |

## Module 12

| Experiment | Result | Test and interpretation | Measurements |
| --- | --- | --- | --- |
| [m12l12](https://github.com/jfalvarez1/EE_Review/blob/6b3d6f62a83206d56b1e2820436516e2cb77d514/lessons/module-12/lesson-12.html)<br>`3e-6/30000` | Verified | Connect 48 V to the open end of LLOAD and use a power NMOS with 100 pF output capacitance. The drain moves between about 59 mV and 48 V. Load current is about 4.8 A against the indicated winding reference. Edge spikes differ. | `pp:drain` 53.634 / 50.289<br>`low:i(LLOAD)` -4.8802 / -4.7941<br>`t2.5e-7:drain` 0.058627 / 0.058627<br>`t7.5e-7:drain` 48 / 48 |

## Module 13

| Experiment | Result | Test and interpretation | Measurements |
| --- | --- | --- | --- |
| [m13l01-3](https://github.com/jfalvarez1/EE_Review/blob/6b3d6f62a83206d56b1e2820436516e2cb77d514/lessons/module-13/lesson-01.html)<br>`.0002 + ILOAD:0,.1,.2` | Verified | Supply the capacitor and load with the 3.3 V regulator from the first table, driven from 5 V. After the pulse test, the DC sweep gives 20 mV of load regulation over 0–200 mA. | **Test 1**<br>`low:vout` 3.25 / 3.25<br>`peak:vout` 3.295 / 3.295<br>**Test 2**<br>**0**<br>`vout` 3.3 / 3.3<br>**0.1**<br>`vout` 3.29 / 3.29<br>**0.2**<br>`vout` 3.28 / 3.28 |

## Module 14

| Experiment | Result | Test and interpretation | Measurements |
| --- | --- | --- | --- |
| [m14l02](https://github.com/jfalvarez1/EE_Review/blob/6b3d6f62a83206d56b1e2820436516e2cb77d514/lessons/module-14/lesson-02.html)<br>`ac:1e3,1e6,1e9` | Verified | Join the undriven in_filt net to in. Retain the parallel loss and series resistance. About 100 mV reaches the load at 1 kHz and 0.25 mV at 1 MHz. | `fb_out@1000` 0.099541 / 0.099541<br>`fb_out@1e+06` 0.00025439 / 0.00025439<br>`fb_out@1e+09` 1.3265e-08 / 1.3265e-08 |
| [m14l06](https://github.com/jfalvarez1/EE_Review/blob/6b3d6f62a83206d56b1e2820436516e2cb77d514/lessons/module-14/lesson-06.html)<br>`.0005/50000` | Verified | Keep the opposite winding dots, return the RCD clamp to the input rail and use 20% duty for the 150 V bus. The magnitude of mean secondary current is larger during switch-off. The 500 µs startup test does not establish regulation or switch ratings. | `avg:out` 6.4478 / 5.9979<br>`peak:sw` 746.23 / 696.5<br>`onavg:i(L2),pwm` -2.1722 / -2.4878<br>`offavg:i(L2),pwm` -9.5997 / -8.4439 |
| [m14l07-ac](https://github.com/jfalvarez1/EE_Review/blob/6b3d6f62a83206d56b1e2820436516e2cb77d514/lessons/module-14/lesson-07.html)<br>`ac:100,5000,1e6,1e7` | Verified | Put winding resistance in series with L1 for the AC test. The lightly damped LC section peaks near 5 kHz and rejects the 1 MHz carrier. | `out@100` 0.9964 / 0.9964<br>`out@5000` 3.5711 / 3.5673<br>`out@1e+06` 0.00078831 / 0.00078831<br>`out@1e+07` 7.879e-05 / 7.879e-05 |
| [m14l07-tran](https://github.com/jfalvarez1/EE_Review/blob/6b3d6f62a83206d56b1e2820436516e2cb77d514/lessons/module-14/lesson-07.html)<br>`.0001` | Verified | Put winding resistance in series with L1 for the pulse test. Turn-on excites the tank. In the last 5% of the run the output spans under 2 mV. | `pp:out` 0.16407 / 0.16441<br>`ripple:out` 0.00092354 / 0.00093245 |

## Module 16

| Experiment | Result | Test and interpretation | Measurements |
| --- | --- | --- | --- |
| [m16l03](https://github.com/jfalvarez1/EE_Review/blob/6b3d6f62a83206d56b1e2820436516e2cb77d514/lessons/module-16/lesson-03.html)<br>`.05/40000` | Verified | Stack each differential source on its common-mode source and add matched 5 kOhm feedback to both input amplifiers. Retain the 100 ohm gain resistor between the inverting inputs. The 2 mV differential signal produces about 202 mV peak at 1 kHz. | `amp:out` 0.20179 / 0.20179<br>`freq:out` 1000 / 1000 |
| [m16l04](https://github.com/jfalvarez1/EE_Review/blob/6b3d6f62a83206d56b1e2820436516e2cb77d514/lessons/module-16/lesson-04.html)<br>`.00011/110000` | Verified | Put the PMOS source at +12 V and drive the gates relative to their rails with non-overlapping pulses. Fixed duty tests the carrier and filter only. The bridge switches at about 909 kHz. The last 5% of the filtered trace spans under 100 mV. | `pp:sw` 25.761 / 25.587<br>`pp:filt` 0.41807 / 0.4294<br>`ripple:filt` 0.041283 / 0.041541<br>`freq:sw` 9.0909e+05 / 9.0909e+05 |

## Module 17

| Experiment | Result | Test and interpretation | Measurements |
| --- | --- | --- | --- |
| [m17l02](https://github.com/jfalvarez1/EE_Review/blob/6b3d6f62a83206d56b1e2820436516e2cb77d514/lessons/module-17/lesson-02.html)<br>`.001` | Verified | Buffer the held voltage with unity feedback. Read the hold node with a virtual 8-bit, 3.3 V instrument. The buffer tracks hold within 50 µV RMS. Virtual codes span 11–244. | `pp:hold` 3.1502 / 3.15<br>`pp:out` 3.1501 / 3.15<br>`rms:out,hold` 1.9614e-05 / 1.9615e-05<br>`adcmin:hold,sample` 11 / 11<br>`adcmax:hold,sample` 244 / 244 |
| [m17l04](https://github.com/jfalvarez1/EE_Review/blob/6b3d6f62a83206d56b1e2820436516e2cb77d514/lessons/module-17/lesson-04.html)<br>`.001/40000` | Verified | First-order demonstration. Use a feedback capacitor, a clocked one-bit quantizer at 1 MHz and a bipolar 1 V feedback DAC. A 0.5 V input gives about 75% ones and −0.5 V average feedback. | `pp:bit` 5 / 5<br>`avg:bit` 3.7499 / 3.75<br>`avg:fb` -0.49997 / -0.5<br>`pp:int` 0.1543 / 0.15482 |

## Module 20

| Experiment | Result | Test and interpretation | Measurements |
| --- | --- | --- | --- |
| [m20l08](https://github.com/jfalvarez1/EE_Review/blob/6b3d6f62a83206d56b1e2820436516e2cb77d514/lessons/module-20/lesson-08.html)<br>`2e-6/8000` | Verified | Use the timing in the prose. Start the clock at 25 ns with a 50 ns period and alternate data every 50 ns. The first bit appears on edge 32 and select spans exactly 32 rising edges. | `rise:miso` 1.5754e-06 / 1.5751e-06<br>`pp:miso` 3.3 / 3.3<br>`clocks:clk,miso` 32 / 32<br>`selected:clk,cs` 32 / 32 |
