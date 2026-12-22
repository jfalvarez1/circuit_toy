# EE Review circuit behavior

178 tables, 147 verified, 19 partial, 12 blocked. Both engines returned measurements for 179 of 180 experiments, with 500 paired observations.

Course revision [`e1f3d74b28`](https://github.com/jfalvarez1/EE_Review/tree/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4). Each link opens the lesson. Two tables have separate AC and transient drives. The table count uses the weaker result across variants.

Verified means both engines met the listed lesson objective within the numerical bands in [the plan](../tools/ee_behavior.txt). Partial means an observation is useful but a model, stimulus or quantitative discrepancy limits the conclusion. Blocked means the circuit failed to demonstrate the intended behavior. Review means an unexpected error or a missed bound. This checks representative exercises, without certifying every variation, device rating or hardware design.

## Tables needing attention

- **Blocked** [m05l11-5](#module-05), [m09l01](#module-09), [m09l01-3](#module-09), [m09l01-5](#module-09), [m09l03](#module-09), [m12l12](#module-12), [m13l01-3](#module-13), [m14l02](#module-14), [m14l07](#module-14), [m16l03](#module-16), [m16l04](#module-16), [m17l04](#module-17)
- **Partial** [m05l11-4](#module-05), [m05l23](#module-05), [m05l35](#module-05), [m06l23](#module-06), [m07l02](#module-07), [m08l01](#module-08), [m11l02](#module-11), [m11l04](#module-11), [m12l13](#module-12), [m12l14](#module-12), [m13l04](#module-13), [m14l05](#module-14), [m14l06](#module-14), [m17l02](#module-17), [m20l08](#module-20), [m23l08](#module-23), [m24l05](#module-24), [m24l11](#module-24), [m26l01](#module-26)

## Reading the measurements

Each pair gives **Circuit Toy / LTspice**. Values are volts except source currents in amperes, times in seconds, frequency in hertz, reflection magnitude (gamma) and the thermal analogue in °C. Comma-separated nodes indicate subtraction. AC entries are magnitudes at the indicated frequency. Sweep settings appear in bold in test order. A negative supply current means the source delivers current.

A decimal duration denotes a transient in seconds. A slash gives the integration step count (default 16,000). The measurements use the full window for mean, rms, pp, low and peak. The final half supplies avg and amp (half the range). Cycle uses the last 24 µs. The t prefix selects a time, rise is the first rising midpoint, rc is a 30–70% release on a 3.3 V bus, and freq uses midpoint crossings after the first fifth. Finite sampling can miss narrow peaks.

## Reproduce

From a Circuit Toy checkout with a built template_smoke runner, Node, Python, NumPy 2 and LTspice installed, choose two unused output directories.

```powershell
node tools/ee_review.js ../EE_Review out/decks
python tools/ee_behavior.py out/decks --exe build-static/tools/template_smoke.exe --output out/measurements --revision e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4
```

Use `--ltspice PATH` to override the executable or `--only m05l09 m24l01` to repeat selected tests. The runner creates circuit copies, LTspice inputs, raw results, metrics, results.json and report.md under the output directory. Course files are read only. The plan gives a deck, analysis, probes, result class (C verified, L partial, X blocked) and inclusive bounds as one-based measurement index, low, high. Values are numbered in display order. A dash leaves interpretation to the reviewer. The exit code flags new measurement errors and missed bounds. Known partial and blocked examples remain visible even on a clean run.

## Model and startup assumptions

- LTspice uses separately translated components and [functional block models](../tools/ee_models.lib). Both engines share the teaching assumptions. Agreement cannot validate physical device parameters. Nominal temperature is 25 °C. Circuit Toy uses a linearized AC solve at each bias point.
- Some experiments specify initial charge or clock phase in the prose. The multiplexer starts at address zero, the peak detector resets at 750 µs and the integrators start discharged. The zero-input oscillator tables are flat at exact equilibrium. To measure their response we preset C2 to 2 V in the Colpitts tests, C1 to 1 and 10 mV in the passive tanks (zero inductor current), C1 to 1 mV in the phase-shift test and C2 to 1 mV in the Wien test. These are startup experiments, not evidence of spontaneous oscillation.
- The real amplifier uses 1 MHz gain-bandwidth and 0.5 V/µs slew. The two wideband BJT lessons explicitly specify external capacitance only. The pump uses 50 mΩ contacts, and normalized 1 V PWM drives a 1 mΩ switch at 0.5 V. LTspice uses Gear for stiff power stages, 1 pF convergence shunts on ideal power-switch nets and 1 fF for the floating pump. Narrow switch spikes deserve separate convergence tests.
- Electrical-only startup, dump and surge runs suppress generic thermal failure. The DC check also flags BJT overload in m05l11-5, m07l01, m07l04 and m23l08. Electrical results do not imply safe dissipation.

## Module 01

| Experiment | Result | Test and interpretation | Measurements |
| --- | --- | --- | --- |
| [m01l02](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-01/lesson-02.html)<br>`5e-3` | Verified | The two paths deliver 1 and 1.1 V peak. The inverting node stays near ground. | `amp:out1` 0.99989 / 0.99989<br>`amp:out2` 1.0999 / 1.0999<br>`amp:vm1` 9.9989e-06 / 9.9989e-06<br>`amp:vm2` 0.099989 / 0.099989 |
| [m01l02-2](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-01/lesson-02.html)<br>`dc` | Verified | A 1 V reference produces 4 V with negative feedback. | `out` 3.9998 / 3.9998<br>`vminus` 0.99996 / 0.99996 |
| [m01l02-3](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-01/lesson-02.html)<br>`dc` | Verified | Inversion gives −5 V with a virtual ground. | `out` -4.9995 / -4.9995<br>`vminus` 5e-05 / 4.9995e-05 |
| [m01l02-4](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-01/lesson-02.html)<br>`dc` | Verified | The divider halves the signal before the gain of five. | `out` 7.4996 / 7.4996<br>`vplus` 1.5 / 1.5 |
| [m01l02-5](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-01/lesson-02.html)<br>`dc` | Verified | The summer holds its summing node near zero and delivers −3 V. | `out` -2.9999 / -2.9999<br>`sum` 3e-05 / 2.9999e-05 |
| [m01l03](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-01/lesson-03.html)<br>`5e-3` | Verified | Settled swings are 0.25 V and 8 V peak to peak. Ignore the initial differentiation edge. | `amp:int_out` 0.12607 / 0.12635<br>`amp:diff_out` 4 / 4 |
| [m01l04-ac](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-01/lesson-04.html)<br>`ac:1000,1e5,1e6,1e8` | Verified | A 100 mV drive gives gain 10 and a 100 kHz corner with the 1 MHz model. | `out@1000` 0.99988 / 0.99988<br>`out@100000` 0.70709 / 0.70418<br>`out@1e+06` 0.099505 / 0.098699<br>`out@1e+08` 0.001 / 0.00099183 |
| [m01l04-tran](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-01/lesson-04.html)<br>`50e-6` | Verified | The 2.5 µs half-cycle allows about 1.25 V of travel at 0.5 V/µs. | `amp:out` 0.625 / 0.63087<br>`t1e-6:out` -13 / -12.893<br>`t2e-6:out` -12.5 / -12.397 |
| [m01l05](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-01/lesson-05.html)<br>`VIN:-1,0,1` | Verified | Source resistance makes the signal gain −5. Device offsets depend on the model. | **-1**<br>`out` 4.9997 / 4.9997<br>**0**<br>`out` 0 / 0<br>**1**<br>`out` -4.9997 / -4.9997 |
| [m01l06](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-01/lesson-06.html)<br>`ac:10,159,1e4,1e7` | Verified | Supply ripple falls by 3 dB near 159 Hz. | `vsup@10` 0.99803 / 0.99803<br>`vsup@159` 0.70745 / 0.70745<br>`vsup@10000` 0.015913 / 0.015913<br>`vsup@1e+07` 1.5915e-05 / 1.5915e-05 |

## Module 02

| Experiment | Result | Test and interpretation | Measurements |
| --- | --- | --- | --- |
| [m02l01](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-02/lesson-01.html)<br>`5e-4` | Verified | At 10 kHz the output is about 1 V peak. | `amp:out` 0.99801 / 0.99802 |
| [m02l02](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-02/lesson-02.html)<br>`VIN_P:-.1,.01,.1` | Verified | Buffer outputs near ±1.01 V give 4.52 V after adding the reference. | **-0.1**<br>`vout` -6.5807 / -6.5807<br>`out1` -4.5954 / -4.5954<br>`out2` 4.4854 / 4.4854<br>**0.01**<br>`vout` 4.5179 / 4.5179<br>`out1` 1.009 / 1.009<br>`out2` -1.009 / -1.009<br>**0.1**<br>`vout` 13.599 / 13.599<br>`out1` 5.5944 / 5.5944<br>`out2` -5.5044 / -5.5044 |
| [m02l03](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-02/lesson-03.html)<br>`ac:10,1000,2000,1e4,1e5` | Verified | Unity passband, 1 kHz corner and roughly 40 dB attenuation at 10 kHz. | `out@10` 0.99999 / 0.99999<br>`out@1000` 0.70734 / 0.70734<br>`out@2000` 0.24269 / 0.2427<br>`out@10000` 0.010006 / 0.010006<br>`out@100000` 0.00010007 / 0.00010007 |
| [m02l04](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-02/lesson-04.html)<br>`.05` | Verified | Both hysteresis thresholds move with the output. | `low:ref` 2.4502 / 2.4502<br>`peak:ref` 2.5457 / 2.5457<br>`pp:out` 4.7741 / 4.7741 |

## Module 05

| Experiment | Result | Test and interpretation | Measurements |
| --- | --- | --- | --- |
| [m05l01](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-05/lesson-01.html)<br>`VBE:.5,.65,.71,.8` | Verified | A 60 mV rise produces about ten times the collector current. Supply current is negative. | **0.5**<br>`i(VCE)` -2.0256e-06 / -2.0112e-06<br>**0.65**<br>`i(VCE)` -0.00069354 / -0.00068714<br>**0.71**<br>`i(VCE)` -0.0070037 / -0.0069334<br>**0.8**<br>`i(VCE)` -0.14214 / -0.14061 |
| [m05l01-2](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-05/lesson-01.html)<br>`dc` | Verified | The fixed 650 mV base bias leaves the collector near 8.6 V. | `col` 8.5921 / 8.6212<br>`base` 0.65 / 0.65 |
| [m05l01-3](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-05/lesson-01.html)<br>`temp:-40,25,125` | Verified | Fixed base drive requires less base voltage as temperature rises. | **-40**<br>`base` 0.78785 / 0.78787<br>`col` 2.307 / 2.3957<br>**25**<br>`base` 0.67902 / 0.67905<br>`col` 2.307 / 2.3835<br>**125**<br>`base` 0.50464 / 0.50468<br>`col` 2.306 / 2.3631 |
| [m05l03](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-05/lesson-03.html)<br>`ac:100,1e3,1e4,1e6,1e8` | Verified | A 10 mV drive gives about 44 dB gain at 10 kHz. The response falls to 0.19 V at 100 MHz. | `out@100` 0.974 / 0.97153<br>`out@1000` 1.6 / 1.5978<br>`out@10000` 1.6134 / 1.6112<br>`out@1e+06` 1.6081 / 1.6059<br>`out@1e+08` 0.1925 / 0.19246 |
| [m05l05](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-05/lesson-05.html)<br>`.005` | Verified | Divider bias leaves collector headroom and a base-emitter drop near 0.67 V. | `avg:col` 5.5339 / 5.5373<br>`avg:base` 2.0502 / 2.0498<br>`avg:emit` 1.3823 / 1.3816<br>`amp:col` 0.045816 / 0.045813 |
| [m05l06](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-05/lesson-06.html)<br>`.005` | Verified | The loaded divider biases the emitter near 0.6 V and collector near mid-supply. | `avg:base` 1.2532 / 1.2531<br>`avg:emit` 0.59434 / 0.59394<br>`avg:col` 6.0795 / 6.0836<br>`amp:out` 0.059484 / 0.059478 |
| [m05l06-2](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-05/lesson-06.html)<br>`dc` | Verified | Common-emitter stage has a forward-biased junction and collector near 5.5 V. | `base` 2.0515 / 2.0511<br>`emit` 1.3835 / 1.3829<br>`col` 5.528 / 5.5314 |
| [m05l06-3](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-05/lesson-06.html)<br>`.01` | Verified | Emitter degeneration limits the AC swing to about 46 mV peak. | `amp:col` 0.045817 / 0.045814<br>`avg:col` 5.5281 / 5.5315 |
| [m05l06-4](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-05/lesson-06.html)<br>`.01` | Verified | Bypassing the emitter greatly increases AC gain at similar bias. | `amp:col` 2.2787 / 2.2753<br>`avg:col` 5.5264 / 5.5298 |
| [m05l06-5](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-05/lesson-06.html)<br>`.005` | Verified | Overdrive reaches the emitter-side limit and approaches the positive rail. | `low:col` 1.4293 / 1.4289<br>`peak:col` 11.601 / 11.6 |
| [m05l06-6](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-05/lesson-06.html)<br>`dc` | Verified | Bias is near 2.5 V at the base and 6 V at the collector. | `base` 2.5215 / 2.5205<br>`emit` 1.8363 / 1.8351<br>`col` 6.1304 / 6.1367 |
| [m05l07](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-05/lesson-07.html)<br>`.005` | Verified | The emitter follower reproduces nearly the input amplitude. | `amp:5` 0.98216 / 0.98215<br>`avg:3` 5.7526 / 5.7517<br>`avg:4` 5.0768 / 5.0756 |
| [m05l08](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-05/lesson-08.html)<br>`1e-5` | Verified | Common-base collector sits near 9 V and the coupled output approaches 1 V peak. | `amp:6` 0.94634 / 0.94555<br>`avg:3` 8.8851 / 8.8862 |
| [m05l09](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-05/lesson-09.html)<br>`.003/120000` | Verified | The 100 Ω winding reads about 26 mA before turn-off. The diode clamps near 12.7 V. | `low:3` 0.018025 / 0.01815<br>`peak:3` 12.765 / 12.765<br>`t.000249:3a,3` 2.6385 / 2.6385 |
| [m05l11](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-05/lesson-11.html)<br>`VIN1:-.1,0,.1` | Verified | The two collectors balance near 9.5 V and trade current as input polarity reverses. | **-0.1**<br>`col1` 11.894 / 11.894<br>`col2` 7.128 / 7.1284<br>`emit` -0.65787 / -0.6581<br>**0**<br>`col1` 9.5109 / 9.511<br>`col2` 9.5109 / 9.511<br>`emit` -0.63984 / -0.64006<br>**0.1**<br>`col1` 7.128 / 7.1284<br>`col2` 11.894 / 11.894<br>`emit` -0.5579 / -0.55813 |
| [m05l11-2](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-05/lesson-11.html)<br>`.01` | Verified | Cascading gain stages increases the second collector swing. | `amp:c1` 0.013889 / 0.013886<br>`amp:c2` 0.13049 / 0.13045 |
| [m05l11-3](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-05/lesson-11.html)<br>`.01` | Verified | The input buffer tracks 10 mV. Equal collector and emitter resistors give little extra gain. | `amp:e1` 0.0099519 / 0.0099519<br>`amp:c2` 0.0098375 / 0.0098369 |
| [m05l11-4](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-05/lesson-11.html)<br>`.005` | Partial | The lesson cautions against relying on the active-load bias. A trace alone cannot establish its intended operating point. | `pp:out` 6.4768 / 6.4764<br>`avg:out` 2.703 / 2.7089 |
| [m05l11-5](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-05/lesson-11.html)<br>`.001` | Blocked | The second stage is pinned near the negative rail and overloaded. No useful signal gain. | `avg:out` -14.32 / -14.32<br>`pp:out` 2.19e-07 / 2.1879e-07 |
| [m05l11-6](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-05/lesson-11.html)<br>`VIN:0,1,2,3` | Verified | Two junction drops separate input and output once the Darlington conducts. | **0**<br>`out` 3e-06 / 2.5648e-06<br>**1**<br>`out` 0.02198 / 0.021831<br>**2**<br>`out` 0.8343 / 0.83373<br>**3**<br>`out` 1.794 / 1.7934 |
| [m05l15](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-05/lesson-15.html)<br>`ac:1000,1e5,481000,1e6,1e7` | Verified | Miller roll-off occurs near half a MHz with only the explicit junction capacitors. | `6@1000` 55.612 / 55.514<br>`6@100000` 67.469 / 67.307<br>`6@481000` 50.682 / 50.611<br>`6@1e+06` 31.971 / 31.951<br>`6@1e+07` 3.6062 / 3.6057 |
| [m05l16](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-05/lesson-16.html)<br>`.01` | Verified | Split emitter resistance allows substantial AC swing around a 7 V bias. | `amp:col` 0.37069 / 0.37057<br>`avg:col` 7.1187 / 7.1213 |
| [m05l23](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-05/lesson-23.html)<br>`5e-6` | Partial | Both predict about 0.43 V peak. A pulse alone cannot establish the high-frequency stability margin. | `pp:out` 0.42882 / 0.43628<br>`peak:out` 0.42882 / 0.43628 |
| [m05l24](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-05/lesson-24.html)<br>`ac:1000,1e7,2e7,1e8` | Verified | With only the specified load capacitance, peaking preserves most gain through 20 MHz. | `out@1000` 2.9476 / 2.9473<br>`out@1e+07` 2.907 / 2.9068<br>`out@2e+07` 2.5434 / 2.5432<br>`out@1e+08` 0.4968 / 0.49677 |
| [m05l35](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-05/lesson-35.html)<br>`.1` | Partial | The emitter switches a 10 Ω load. Electrical agreement alone cannot establish thermal survival. | `peak:4` 3.8187 / 3.8785<br>`low:4` 7.2539e-13 / -9.9998e-16 |

## Module 06

| Experiment | Result | Test and interpretation | Measurements |
| --- | --- | --- | --- |
| [m06l01](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-06/lesson-01.html)<br>`VGS:0,.7,1.7,2.7,5,10` | Verified | Doubling overdrive from 1 to 2 V quadruples saturation current. | **0**<br>`i(VDS)` -8e-12 / -1.001e-11<br>**0.7**<br>`i(VDS)` -8e-12 / -1.001e-11<br>**1.7**<br>`i(VDS)` -0.00066 / -0.00066<br>**2.7**<br>`i(VDS)` -0.00264 / -0.00264<br>**5**<br>`i(VDS)` -0.012203 / -0.012203<br>**10**<br>`i(VDS)` -0.04488 / -0.04488 |
| [m06l01-2](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-06/lesson-01.html)<br>`dc` | Verified | Gate bias puts the loaded drain near 3.2 V. | `drain` 3.2373 / 3.2373 |
| [m06l01-3](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-06/lesson-01.html)<br>`VGS:0,2,4,6` | Verified | Transfer sweep moves from cutoff into strong conduction. | **0**<br>`i(VDS)` -8e-12 / -1.001e-11<br>**2**<br>`i(VDS)` -0.0011154 / -0.0011154<br>**4**<br>`i(VDS)` -0.0071874 / -0.0071874<br>**6**<br>`i(VDS)` -0.01848 / -0.01848 |
| [m06l01-4](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-06/lesson-01.html)<br>`VDS:0,1,3,10` | Verified | The output curve bends into saturation with finite slope. | **0**<br>`i(VDS)` 0 / 0<br>**1**<br>`i(VDS)` -0.0020592 / -0.0020592<br>**3**<br>`i(VDS)` -0.0032586 / -0.0032586<br>**10**<br>`i(VDS)` -0.0040733 / -0.0040733 |
| [m06l01-5](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-06/lesson-01.html)<br>`.005` | Verified | The drain amplifies around its DC bias without hitting a rail. | `avg:drain` 6.7615 / 6.7615<br>`amp:drain` 0.20873 / 0.20873 |
| [m06l01-6](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-06/lesson-01.html)<br>`dc` | Verified | Source follower sits below gate drive near 2.45 V. | `source` 2.4502 / 2.4502 |
| [m06l07](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-06/lesson-07.html)<br>`VIN:0,2,3.3` | Verified | The two three-terminal devices track together. Body effect must be calculated separately. | **0**<br>`s1` 0 / 6.61e-09<br>`s2` 0 / 6.61e-09<br>**2**<br>`s1` 0.43951 / 0.43952<br>`s2` 0.43951 / 0.43952<br>**3.3**<br>`s1` 0.90838 / 0.90837<br>`s2` 0.90838 / 0.90837 |
| [m06l08](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-06/lesson-08.html)<br>`.005` | Verified | Drain voltage plus four times source voltage reconstructs 12 V. | `mean:drain` 3.5768 / 3.5768<br>`mean:source` 2.1058 / 2.1058<br>`amp:drain` 0.023569 / 0.023569 |
| [m06l09](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-06/lesson-09.html)<br>`dc` | Verified | Cascode output is closer to 1 V than the simple mirror. | `nout1` 1.0214 / 1.0214<br>`nout2` 0.99998 / 0.99998 |
| [m06l10](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-06/lesson-10.html)<br>`VIN:0,1.65,3.3` | Verified | CMOS inverter reverses both rails through a symmetric midpoint. | **0**<br>`out` 3.3 / 3.3<br>**1.65**<br>`out` 1.65 / 1.65<br>**3.3**<br>`out` -0 / 2.3112e-09 |
| [m06l11](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-06/lesson-11.html)<br>`30e-6` | Verified | The high-side NMOS behaves as a source follower with a 10 V gate. | `peak:4` 8.4807 / 8.1738<br>`low:4` 9.9359e-14 / -0.01637 |
| [m06l12](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-06/lesson-12.html)<br>`30e-6/300000` | Verified | A driven gate switches the loaded drain from 12 V to near ground. | `low:drain` 0.11475 / 0.11603<br>`peak:drain` 12.094 / 12 |
| [m06l13](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-06/lesson-13.html)<br>`5e-6/100000` | Verified | A 10 V pulse pulls the drain below 250 mV. The brief undershoot is step dependent. | `low:drain` 0.088661 / 0.11615<br>`peak:gate` 10 / 10 |
| [m06l17](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-06/lesson-17.html)<br>`50e-6/200000` | Verified | Switching spans almost the entire 12 V rail. | `low:drain` 0.2308 / 0.23034<br>`peak:drain` 12 / 12 |
| [m06l23](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-06/lesson-23.html)<br>`.02` | Partial | The gate switches at 200 Hz. Default small-signal PMOS geometry barely drives the 5.98 Ω load. | `peak:drain` 0.089786 / 0.089786<br>`freq:gate` 200 / 200 |

## Module 07

| Experiment | Result | Test and interpretation | Measurements |
| --- | --- | --- | --- |
| [m07l01](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-07/lesson-01.html)<br>`.005` | Verified | Class A output swings about 6 V peak to peak around 5.2 V. | `mean:out` 5.2221 / 5.2236<br>`pp:out` 5.991 / 5.9895 |
| [m07l02](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-07/lesson-02.html)<br>`.005` | Partial | Both models fall short of the widget’s 9.9 V peak under load. | `amp:out` 8.7296 / 8.7002<br>`mean:out` 0.051246 / 0.05095 |
| [m07l03](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-07/lesson-03.html)<br>`.005` | Verified | The NMOS pulls low. The loaded PMOS falls short of the positive rail. | `low:out` -5.8911e-08 / 1.7889e-09<br>`peak:out` 2.2747 / 2.2747 |
| [m07l04](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-07/lesson-04.html)<br>`RLOAD:100,10,1,.1` | Verified | The sense drop approaches one junction drop as the load resistance falls. | **100**<br>`out` 12.955 / 12.969<br>`out,load` 0.12827 / 0.12841<br>**10**<br>`out` 7.0796 / 7.1654<br>`out,load` 0.64292 / 0.65048<br>**1**<br>`out` 1.3985 / 1.405<br>`out,load` 0.69628 / 0.69916<br>**0.1**<br>`out` 0.76932 / 0.77244<br>`out,load` 0.69879 / 0.70155 |

## Module 08

| Experiment | Result | Test and interpretation | Measurements |
| --- | --- | --- | --- |
| [m08l01](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-08/lesson-01.html)<br>`20e-6/40000` | Partial | The VCO runs near 20 MHz. A short observation alone cannot prove phase lock. | `freq:vco` 2.0012e+07 / 2.0009e+07<br>`avg:lf2` 0.50011 / 0.50017 |
| [m08l02](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-08/lesson-02.html)<br>`dc` | Verified | A decade of current yields 59 mV difference and a reference near 1.22 V. | `d1,d2` 0.059157 / 0.059159<br>`vref` 1.2184 / 1.2184 |
| [m08l03](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-08/lesson-03.html)<br>`.008/32000` | Verified | Chopping leaves about 20 mV ripple before filtering and 1 V at the output. | `avg:output` 1 / 1<br>`pp:demod` 0.02 / 0.02 |
| [m08l04](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-08/lesson-04.html)<br>`VIN:.001,.01,.1,1` | Verified | The logarithmic output drops about 59 mV per decade. | **0.001**<br>`vout` -0.41399 / -0.41401<br>**0.01**<br>`vout` -0.47324 / -0.47326<br>**0.1**<br>`vout` -0.53241 / -0.53243<br>**1**<br>`vout` -0.59157 / -0.59159 |
| [m08l05](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-08/lesson-05.html)<br>`40e-6/40000` | Verified | Both tracking levels reach the hold capacitor. | `low:hold` 0.999 / 1<br>`peak:hold` 3 / 3 |
| [m08l06](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-08/lesson-06.html)<br>`40e-6/40000` | Verified | With both bits initially low the buffered slots read 1, 2, 3 and 4 V. | `t2e-6:out_buf` 0.99999 / 0.99999<br>`t7e-6:out_buf` 2 / 2<br>`t12e-6:out_buf` 3 / 3<br>`t17e-6:out_buf` 4 / 4 |
| [m08l07](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-08/lesson-07.html)<br>`.012/120000` | Verified | The detector captures 2 V and resets near the negative crest at 0.75 ms. | `peak:cap` 2.0002 / 2<br>`t.000759:cap` 0.00027929 / 0.00024516 |
| [m08l08](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-08/lesson-08.html)<br>`1e-4/100000` | Verified | The capacitor cycles across the two thresholds below the 247 kHz charge-only ceiling. | `freq:cap` 2.2499e+05 / 2.1983e+05<br>`low:cap` 0.94235 / 0.92602<br>`amp:cap` 0.27889 / 0.28709 |
| [m08l09](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-08/lesson-09.html)<br>`.0002/40000` | Verified | The nonoverlapping 900 ns clocks produce nearly twice 3.3 V with low-resistance contacts. | `last:out` 6.5904 / 6.5904<br>`peak:clk2` 5 / 5 |
| [m08l10](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-08/lesson-10.html)<br>`.05` | Verified | The output falls 100 mV in 1 ms and spans about 250 mV. | `pp:out` 0.25104 / 0.25136<br>`t.001:out` -0.096069 / -0.09632<br>`t.002:out` -0.19607 / -0.19632 |

## Module 09

| Experiment | Result | Test and interpretation | Measurements |
| --- | --- | --- | --- |
| [m09l01](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-09/lesson-01.html)<br>`1e-5/100000` | Blocked | The transistor tank stays near bias after a base-capacitor preset. No sustained 7.12 MHz output. | `pp:collector` 0.00083992 / 0.0010791<br>`freq:collector` 0 / 0 |
| [m09l01-2](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-09/lesson-01.html)<br>`2e-6/20000` | Verified | The precharged 10 µH and 100 pF tank rings near 5.03 MHz. | `pp:tank` 0.001999 / 0.002<br>`freq:tank` 5.0329e+06 / 5.0329e+06 |
| [m09l01-3](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-09/lesson-01.html)<br>`5e-6/50000` | Blocked | The second Colpitts table has the same connections. Neither engine sustains the target oscillation. | `pp:collector` 0.00083992 / 0.0010791<br>`freq:collector` 0 / 0 |
| [m09l01-4](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-09/lesson-01.html)<br>`5e-5/50000` | Verified | The series loss damps the 100 µH and 1 nF tank near 503 kHz. | `pp:tank1` 0.01951 / 0.01952<br>`freq:tank1` 5.0294e+05 / 5.0296e+05 |
| [m09l01-5](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-09/lesson-01.html)<br>`.01` | Blocked | The RC phase-shift stage loses its initial perturbation. No sustained oscillation. | `pp:out` 0.0014083 / 0.0014085<br>`freq:out` 0 / 0 |
| [m09l01-6](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-09/lesson-01.html)<br>`.01` | Verified | With a small seed the Wien network rings at about 1.59 kHz. | `pp:out` 0.0084625 / 0.0084833<br>`freq:out` 1591.5 / 1591.5 |
| [m09l02](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-09/lesson-02.html)<br>`.01/100000` | Verified | The explicit current kick excites the 1.59 kHz network. Amplitude stays small. | `pp:out` 0.00084819 / 0.00084924<br>`freq:out` 1591.5 / 1591.5 |
| [m09l03](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-09/lesson-03.html)<br>`1e-5` | Blocked | The feedback resistor is 1 mΩ as written. No startup, and the generic crystal cannot establish the lesson frequency. | `pp:out` 0 / 4.2039e-11<br>`freq:out` 0 / 0 |
| [m09l04](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-09/lesson-04.html)<br>`.01` | Verified | The 555 divider provides both one-third and two-thirds thresholds and a repeating output. | `freq:out` 469.67 / 469.99<br>`low:ct` 3.3333 / 3.3333<br>`peak:cb` 1.6667 / 1.6667 |
| [m09l05](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-09/lesson-05.html)<br>`.01` | Verified | The 5 V Schmitt stage switches once per cycle with 2 and 3 V thresholds despite noise. | `pp:out` 5 / 5<br>`freq:out` 1000 / 1000<br>`low:fb` 2 / 2<br>`peak:fb` 3 / 3 |

## Module 11

| Experiment | Result | Test and interpretation | Measurements |
| --- | --- | --- | --- |
| [m11l01](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-11/lesson-01.html)<br>`5e-5` | Verified | Both gain-of-ten paths settle to 1 V. | `last:out1` 0.9999 / 0.9999<br>`last:out2` 0.9999 / 0.9999 |
| [m11l02](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-11/lesson-02.html)<br>`5e-4` | Partial | Both amplifiers have identical specifications. Equal output swing says little about power trade-offs. | `pp:out1` 0.2 / 0.2<br>`pp:out2` 0.2 / 0.2 |
| [m11l03](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-11/lesson-03.html)<br>`dc` | Verified | A 1.1 kΩ sensor and 1 kΩ reference divide 2.5 V to about 1.31 V. | `sensor` 1.3095 / 1.3095 |
| [m11l04](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-11/lesson-04.html)<br>`ac:1,1000,1e5` | Partial | Signal transfer only. AC gain does not measure noise spectral density. | `out1@1` 0.00999 / 0.00999<br>`out1@1000` 0.00999 / 0.00999<br>`out1@100000` 0.00999 / 0.00999<br>`out2@1` 0.02 / 0.02<br>`out2@1000` 0.02 / 0.02<br>`out2@100000` 0.02 / 0.02 |

## Module 12

| Experiment | Result | Test and interpretation | Measurements |
| --- | --- | --- | --- |
| [m12l11](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-12/lesson-11.html)<br>`VIN:0,5` | Verified | The Q2N2222 collector moves from 12 V to about 3.4 V at 5 V drive. | **0**<br>`coll` 12 / 12<br>`base` 1e-06 / 1.2005e-06<br>**5**<br>`coll` 3.3948 / 3.3948<br>`base` 0.69738 / 0.69741 |
| [m12l12](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-12/lesson-12.html)<br>`3e-6/30000` | Blocked | The 48 V source fixes the drain and the load branch ends at an unconnected supply node. No drain transition. | `pp:drain` 0 / 0<br>`pp:source` 1.0512 / 1.0451<br>`peak:gate` 10 / 10 |
| [m12l13](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-12/lesson-13.html)<br>`ac:1,1e5,1e8` | Partial | An ideal op-amp has flat gain here. It cannot demonstrate real phase margin with a capacitive load. | `out@1` 9.999 / 9.999<br>`out@100000` 9.999 / 9.999<br>`out@1e+08` 9.999 / 9.999 |
| [m12l14](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-12/lesson-14.html)<br>`ac:10,1e3,1e7` | Partial | The functional supply coupling gives −74 dB closed-loop feedthrough, with no frequency dependence. | `out@10` 0.0002 / 0.0002<br>`out@1000` 0.0002 / 0.0002<br>`out@1e+07` 0.0002 / 0.0002 |
| [m12l15](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-12/lesson-15.html)<br>`.5` | Verified | The revised sensor stages amplify 25 mV to 250 mV and then 2.048 V. | `amp:adc_in` 2.048 / 2.048<br>`amp:ina_out` 0.25 / 0.25 |

## Module 13

| Experiment | Result | Test and interpretation | Measurements |
| --- | --- | --- | --- |
| [m13l01](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-13/lesson-01.html)<br>`.0001` | Verified | A 400 mA step into a 0.1 Ω regulator model produces about 40 mV droop. | `pp:vout` 0.039579 / 0.03958 |
| [m13l01-2](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-13/lesson-01.html)<br>`dc` | Verified | The regulated node is at 5 V. | `vout` 4.9999 / 4.9999 |
| [m13l01-3](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-13/lesson-01.html)<br>`.0002` | Blocked | The table contains only a pulsed current sink and capacitor. There is no regulator to sweep. | `last:vout` -5.5 / -5.5002 |
| [m13l02](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-13/lesson-02.html)<br>`1e-4/200000` | Verified | The half-duty buck steps 12 V down with reduced high-side headroom. | `avg:vout` 5.677 / 5.6773<br>`pp:sw` 12.784 / 12.015 |
| [m13l03](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-13/lesson-03.html)<br>`.0002/20000` | Verified | The boost switch cycles and the output rises above its supply. | `avg:vout` 8.5821 / 8.5848<br>`pp:sw` 11.456 / 11.457 |
| [m13l04](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-13/lesson-04.html)<br>`.0005/50000` | Partial | Flyback transfers energy. The very high simulated drain spike needs a leakage and clamp model for stress estimates. | `avg:vout` 16.499 / 16.726<br>`peak:drain` 3243.9 / 3355.7 |

## Module 14

| Experiment | Result | Test and interpretation | Measurements |
| --- | --- | --- | --- |
| [m14l01](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-14/lesson-01.html)<br>`ac:1e3,1.59e6,5.03e6,15.9e6,1e8` | Verified | Current maxima mark the low-impedance regions of the three bypass branches. | `i(VAC)@1000` 0.069743 / 0.069743<br>`i(VAC)@1.59e+06` 101.96 / 101.94<br>`i(VAC)@5.03e+06` 114.46 / 114.35<br>`i(VAC)@1.59e+07` 103.96 / 102.91<br>`i(VAC)@1e+08` 4.8198 / 4.8198 |
| [m14l02](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-14/lesson-02.html)<br>`ac:1e3,1e6,1e9` | Blocked | The source drives in while the bead starts at in_filt. No AC path reaches fb_out. | `fb_out@1000` 0 / 0<br>`fb_out@1e+06` 0 / 0<br>`fb_out@1e+09` 0 / 0 |
| [m14l03](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-14/lesson-03.html)<br>`ac:1e3,1e6,1e9` | Verified | The split path develops much larger high-frequency ground voltage. | `gnd_a@1000` 0.001 / 0.001<br>`gnd_a@1e+06` 0.0032969 / 0.0032969<br>`gnd_a@1e+09` 3.1416 / 3.1416<br>`split_a@1000` 0.01 / 0.01<br>`split_a@1e+06` 0.063623 / 0.063623<br>`split_a@1e+09` 62.832 / 62.832 |
| [m14l04](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-14/lesson-04.html)<br>`.0005/200000` | Verified | The output rises above 3.7 V. This window includes startup overshoot. | `avg:out` 8.9243 / 9.0667<br>`pp:sw` 12.052 / 13.398 |
| [m14l05](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-14/lesson-05.html)<br>`.001/200000` | Partial | Both engines give less than the ideal 3.3 V, differing by about 150 mV under load. | `avg:out` 2.7513 / 2.8998<br>`pp:sw` 7.5971 / 7.6383 |
| [m14l06](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-14/lesson-06.html)<br>`.0005` | Partial | Flyback output is near 11 V. The multi-kilovolt switch spike is sensitive to parasitics. | `avg:out` 11.274 / 11.491<br>`peak:sw` 2147.3 / 2214.5 |
| [m14l07-ac](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-14/lesson-07.html)<br>`ac:100,5000,1e6,1e7` | Blocked | Rl bridges the choke instead of being in series. It bypasses the intended high-frequency filter. | `out@100` 1 / 1<br>`out@5000` 0.98855 / 0.98855<br>`out@1e+06` 0.71243 / 0.71243<br>`out@1e+07` 0.71225 / 0.71225 |
| [m14l07-tran](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-14/lesson-07.html)<br>`.0001` | Blocked | The same 20 mΩ bypass passes most of the 200 mV input ripple. | `pp:out` 0.17224 / 0.17231 |
| [m14l08](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-14/lesson-08.html)<br>`.03` | Verified | The 100 V/s soft-start ramp and 4.8× stage settle near 7.8 V. | `t.005:ss` 0.50023 / 0.50013<br>`last:ss` 1.623 / 1.623<br>`last:out` 7.7913 / 7.7928 |
| [m14l09](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-14/lesson-09.html)<br>`.01` | Verified | Current limiting gives 1 A into 2 Ω. | `last:out` 2 / 2 |
| [m14l10](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-14/lesson-10.html)<br>`.1` | Verified | Later rails follow the first at approximately 6.9 ms intervals. | `rise:v1` 3.125e-06 / 5.0888e-10<br>`rise:v2` 0.0069344 / 0.0069315<br>`rise:v3` 0.013866 / 0.013862 |
| [m14l12](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-14/lesson-12.html)<br>`.1` | Verified | Passive discharge crosses one time constant at 26.4 ms. | `t.0264:rail` 0.4414 / 0.44146<br>`last:rail` 0.027177 / 0.027172 |
| [m14l12-2](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-14/lesson-12.html)<br>`.1` | Verified | The rail holds before the gate pulse then discharges below 50 mV. | `t.009:rail` 1.2 / 1.2<br>`last:rail` 0.040185 / 0.040169 |

## Module 15

| Experiment | Result | Test and interpretation | Measurements |
| --- | --- | --- | --- |
| [m15l02](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-15/lesson-02.html)<br>`Ven1:0,5` | Verified | Enabling the bleed applies about 4.04 V to the balancing resistor. | **0**<br>`cell1_pos,bal1_r` 0 / 8.31e-11<br>`pack_pos` 16.38 / 16.38<br>**5**<br>`cell1_pos,bal1_r` 4.0437 / 4.0437<br>`pack_pos` 16.36 / 16.36 |
| [m15l03](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-15/lesson-03.html)<br>`Vcell:2,3.7,4.5` | Verified | The two protection outputs distinguish undervoltage, normal and overvoltage states. | **2**<br>`gate_d` 2 / 2<br>`gate_c` 0 / 0<br>`cs` 0 / 3.7102e-12<br>**3.7**<br>`gate_d` 0 / 0<br>`gate_c` 0 / 0<br>`cs` 3.606 / 3.606<br>**4.5**<br>`gate_d` 0 / 0<br>`gate_c` 4.5 / 4.5<br>`cs` 3.5595 / 3.5594 |
| [m15l04](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-15/lesson-04.html)<br>`7200/8000` | Verified | Two hours of charging increase the cell voltage with 50 mV of terminal drop. | `last:bat` 3.72 / 3.72<br>`last:bat_term` 3.77 / 3.77 |
| [m15l05](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-15/lesson-05.html)<br>`dc` | Verified | The 50 mΩ cell resistance drops the 3.9 V source to 3.714 V under load. | `pos` 3.7143 / 3.7143 |
| [m15l06](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-15/lesson-06.html)<br>`dc` | Verified | The sense resistor and two protection devices account for the pack return drop. | `sense` 0.034692 / 0.034692<br>`pack_minus` 0.090451 / 0.090451<br>`fet_mid,sense` 0.027914 / 0.027914 |
| [m15l07](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-15/lesson-07.html)<br>`Rload:4.62,2.31,1.54` | Verified | The harness and cells lose more voltage at higher load current. | **4.62**<br>`term` 47.271 / 47.271<br>`load` 47.118 / 47.118<br>**2.31**<br>`term` 46.475 / 46.475<br>`load` 46.175 / 46.175<br>**1.54**<br>`term` 45.71 / 45.71<br>`load` 45.269 / 45.269 |

## Module 16

| Experiment | Result | Test and interpretation | Measurements |
| --- | --- | --- | --- |
| [m16l01](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-16/lesson-01.html)<br>`.01` | Verified | The audio gain stage delivers about 2.1 V peak. | `amp:out` 2.0996 / 2.0996 |
| [m16l02](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-16/lesson-02.html)<br>`.005` | Verified | The driver delivers 2 V peak in the specified load model. | `amp:out` 1.9999 / 1.9999 |
| [m16l03](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-16/lesson-03.html)<br>`.05/40000` | Blocked | Both engines reject simultaneous differential and common-mode ideal sources across the same pins. | Both rejected |
| [m16l04](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-16/lesson-04.html)<br>`.001/1000000` | Blocked | Complementary gate voltages turn both devices on together and then off together. No ±12 V bridge swing. | `pp:sw` 2.4751 / 0.8223<br>`pp:filt` 0.41774 / 0.42235 |

## Module 17

| Experiment | Result | Test and interpretation | Measurements |
| --- | --- | --- | --- |
| [m17l01](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-17/lesson-01.html)<br>`dc` | Verified | Code 1010 gives 10/16 of 5 V before and after the buffer. | `out` 3.125 / 3.125<br>`vout` 3.125 / 3.125 |
| [m17l02](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-17/lesson-02.html)<br>`.001` | Partial | The sampling capacitor tracks. The open-loop amplifier compares against zero and remains high. | `pp:hold` 3.1503 / 3.15<br>`avg:out` 5 / 5 |
| [m17l03](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-17/lesson-03.html)<br>`5e-5/500000` | Verified | The hold node stores 1.5 V and the gain-of-two buffer delivers 3 V. | `last:hold` 1.5 / 1.5<br>`last:out` 2.9999 / 2.9999 |
| [m17l04](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-17/lesson-04.html)<br>`.001` | Blocked | The comparator and integrator settle at fixed levels. There is no delta-sigma bitstream. | `pp:comp` 0 / 0<br>`pp:int` 0 / 0 |
| [m17l15](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-17/lesson-15.html)<br>`4e-5` | Verified | The mismatched ladder still steps upward between codes 7 and 8. | `low:out` 2.1984 / 2.1984<br>`peak:out` 2.4876 / 2.4876 |
| [m17l16](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-17/lesson-16.html)<br>`dc` | Verified | The oversized step is 0.833 V or 1.33 ideal LSBs. | `t1` 0.55556 / 0.55556<br>`t2` 1.3889 / 1.3889<br>`t3` 1.9444 / 1.9444<br>`buf` 1.3889 / 1.3889 |
| [m17l17](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-17/lesson-17.html)<br>`code:0,7,8,15` | Verified | Charge redistribution increases across the major carry and reaches 2.344 V at full code. | **0**<br>`vcm` 2.3445e-18 / 4.6891e-18<br>**7**<br>`vcm` 1.0883 / 1.0883<br>**8**<br>`vcm` 1.2562 / 1.2562<br>**15**<br>`vcm` 2.3445 / 2.3445 |
| [m17l18](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-17/lesson-18.html)<br>`1` | Verified | The position reaches 63% after 100 ms and settles without overshoot. | `t.1:position` 1.5725 / 1.5722<br>`last:position` 2.4999 / 2.4999<br>`peak:position` 2.4999 / 2.4999 |

## Module 18

| Experiment | Result | Test and interpretation | Measurements |
| --- | --- | --- | --- |
| [m18l01](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-18/lesson-01.html)<br>`.1` | Verified | The additional 15 mA bursts produce 75 mV dips and about 1.5 mA mean load. | `mean:vbatt` 2.9925 / 2.9925<br>`low:vbatt` 2.925 / 2.925 |
| [m18l02](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-18/lesson-02.html)<br>`.25` | Verified | The electrical clamp limits the regulator input to about 30.5 V during the load dump. | `peak:prot` 30.531 / 30.532<br>`peak:filt2` 30.479 / 30.48 |
| [m18l03](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-18/lesson-03.html)<br>`dc` | Verified | The sensor gain brings both output and loaded ADC input near 1.096 V. | `amp_out` 1.0963 / 1.0963<br>`adc_in` 1.0963 / 1.0963 |
| [m18l04](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-18/lesson-04.html)<br>`.01` | Verified | AC coupling passes the gain-of-three output to the simulated headphone load. | `amp:hp_in` 3.005 / 3.005 |
| [m18l05](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-18/lesson-05.html)<br>`40e-6` | Verified | The 1 V core dips about 53 mV at the load step. | `low:vcore` 0.94733 / 0.94731<br>`peak:vcore` 1 / 1 |
| [m18l06](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-18/lesson-06.html)<br>`dc` | Verified | Four-wire sensing gives 138.5 mV and gain ten yields 1.385 V. | `out` 1.3851 / 1.3851<br>`sense_p,sense_n` 0.13851 / 0.13851 |
| [m18l07](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-18/lesson-07.html)<br>`dc` | Verified | Bridge imbalance is about 12.4 mV before gain of 100. | `out` 1.2438 / 1.2438<br>`vplus,vminus` 0.012438 / 0.012438 |
| [m18l08](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-18/lesson-08.html)<br>`1e-5` | Verified | The sense buffer reaches about 100 mV at 1 µs. | `t1e-6:v_out` 0.099454 / 0.099452 |
| [m18l09](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-18/lesson-09.html)<br>`V_field:-.1,0,.1` | Verified | The Hall channel moves symmetrically around its 2.5 V zero. | **-0.1**<br>`out` 2 / 2<br>**0**<br>`out` 2.5 / 2.5<br>**0.1**<br>`out` 3 / 3 |
| [m18l10](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-18/lesson-10.html)<br>`V_accel:-.25,0,.25` | Verified | The MEMS interface maps ±0.25 V to 0.5 through 4.5 V. | **-0.25**<br>`out` 0.5 / 0.5<br>**0**<br>`out` 2.5 / 2.5<br>**0.25**<br>`out` 4.5 / 4.5 |

## Module 20

| Experiment | Result | Test and interpretation | Measurements |
| --- | --- | --- | --- |
| [m20l01](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-20/lesson-01.html)<br>`1e-5` | Verified | Both bus lines take about 398 ns to rise from 30% to 70%. | `rc:scl` 3.9829e-07 / 3.9823e-07<br>`rc:sda` 3.9829e-07 / 3.9823e-07 |
| [m20l02](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-20/lesson-02.html)<br>`2e-7` | Verified | A terminated SPI line delivers the full 3.3 V logic level. | `peak:receiver_in` 3.2999 / 3.2999<br>`pp:tline_in` 3.2997 / 3.5134 |
| [m20l03](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-20/lesson-03.html)<br>`.02/200000` | Verified | At the positive plateau the two wires carry 4 and 3 V. Subtraction rejects common-mode noise. | `t.0041678:diff` 1.0001 / 1<br>`t.0041678:a_rcv_noisy` 4 / 4<br>`t.0041678:b_rcv_noisy` 3 / 3 |
| [m20l04](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-20/lesson-04.html)<br>`.005` | Verified | The filter preserves most of the amplified AC signal. | `amp:amp_out` 1.3996 / 1.3996<br>`amp:filt_out` 1.3857 / 1.3858 |
| [m20l05](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-20/lesson-05.html)<br>`5e-5` | Verified | The terminated pair reverses polarity and the receiver restores logic levels. | `pp:rxout` 5 / 5<br>`pp:lineA_rx,lineB_rx` 4.9999 / 4.9999 |
| [m20l06](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-20/lesson-06.html)<br>`1e-5` | Verified | The receiver detects the roughly 2 V dominant differential swing. | `pp:rxd2` 5 / 5<br>`pp:canh2,canl2` 1.9999 / 1.9999 |
| [m20l07](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-20/lesson-07.html)<br>`1e-5` | Verified | Splitting 400 pF into 100 and 300 pF shortens both rise times. | `rc:sda_unbuf` 7.4568e-07 / 7.4562e-07<br>`rc:sda_a` 1.8646e-07 / 1.8641e-07<br>`rc:sda_b` 5.5927e-07 / 5.5922e-07 |
| [m20l08](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-20/lesson-08.html)<br>`5e-6` | Partial | The listed 45 ns clock and 95 ns data period disagree with the prose’s 50 and 100 ns. The first bit arrives early. | `rise:miso` 1.3955e-06 / 1.3951e-06<br>`pp:miso` 3.3 / 3.3 |
| [m20l09](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-20/lesson-09.html)<br>`1e-8` | Verified | A ±350 mV differential pair restores a 3.3 V output. | `pp:dp_rx,dn_rx` 0.69965 / 0.69965<br>`pp:out` 3.3 / 3.3 |
| [m20l10](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-20/lesson-10.html)<br>`25e-6` | Verified | The asymmetrical pull-ups give about 186 ns and 93 ns. | `rc:sda` 1.8654e-07 / 1.864e-07<br>`rc:scl` 9.3332e-08 / 9.3199e-08 |

## Module 21

| Experiment | Result | Test and interpretation | Measurements |
| --- | --- | --- | --- |
| [m21l01](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-21/lesson-01.html)<br>`ac:1e8,433e6,1e9` | Verified | The 433 MHz match gives a reflection magnitude near 0.046 against 50 Ω. | `gamma:input,drive@1e+08` 0.47795 / 0.47795<br>`gamma:input,drive@4.33e+08` 0.045666 / 0.045678<br>`gamma:input,drive@1e+09` 0.93963 / 0.93963<br>`out@1e+08` 0.76071 / 0.76071<br>`out@4.33e+08` 0.86512 / 0.86508<br>`out@1e+09` 0.29635 / 0.29635 |
| [m21l02](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-21/lesson-02.html)<br>`ac:1e6,5.033e6,1e7` | Verified | The series branch reaches maximum current at the 5.03 MHz cancellation. | `drive,in@1e+06` 0.31087 / 0.31087<br>`drive,in@5.033e+06` 1 / 0.99995<br>`drive,in@1e+07` 0.72924 / 0.72924 |
| [m21l03](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-21/lesson-03.html)<br>`1e-6` | Verified | About 7.07 V RMS into 50 Ω dissipates 1 W. | `rms:out` 7.0713 / 7.0711 |
| [m21l04](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-21/lesson-04.html)<br>`2e-6` | Verified | The matched termination halves 20 mV peak to 10 mV, giving 1 µW. | `amp:rf` 0.01 / 0.01 |
| [m21l05](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-21/lesson-05.html)<br>`ac:1e6,1e8,2e8` | Verified | Normalized response is down 3 dB at 100 MHz. | `node2@1e+06` 0.5 / 0.5<br>`node2@1e+08` 0.35357 / 0.35357<br>`node2@2e+08` 0.062023 / 0.062023 |
| [m21l06](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-21/lesson-06.html)<br>`ac:1e6,1e8,862e6,2e9` | Verified | The five-cell ladder transforms the input near a quarter wavelength at 862 MHz. | `n0@1e+06` 0.66667 / 0.66667<br>`n0@1e+08` 0.65692 / 0.65692<br>`n0@8.62e+08` 0.35008 / 0.35009<br>`n0@2e+09` 0.47164 / 0.47164<br>`n5@1e+06` 0.66667 / 0.66667<br>`n5@1e+08` 0.66739 / 0.66739<br>`n5@8.62e+08` 0.65727 / 0.65726<br>`n5@2e+09` 0.69057 / 0.69057 |

## Module 22

| Experiment | Result | Test and interpretation | Measurements |
| --- | --- | --- | --- |
| [m22l04](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-22/lesson-04.html)<br>`.0002/20000` | Verified | The pulse drives both clamps. Divide the differential drop by 0.5 Ω for damping current. No survival claim. | `peak:n4` 711 / 711<br>`peak:n2` 1256.8 / 1256.9<br>`t30e-6:n3,n4` 190.6 / 190.6 |
| [m22l05](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-22/lesson-05.html)<br>`ac:1e3,1e6,1e8` | Verified | The conducted-noise path passes low frequencies and strongly suppresses 100 MHz. | `n3@1000` 1.001 / 1.001<br>`n3@1e+06` 0.088183 / 0.088183<br>`n3@1e+08` 5.7282e-06 / 5.7282e-06<br>`n3,n2@1000` 1.0005 / 1.0005<br>`n3,n2@1e+06` 0.00044685 / 0.00044685<br>`n3,n2@1e+08` 2.9166e-12 / 2.9166e-12 |

## Module 23

| Experiment | Result | Test and interpretation | Measurements |
| --- | --- | --- | --- |
| [m23l01](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-23/lesson-01.html)<br>`.04` | Verified | The enable node crosses half supply at 6.93 ms and 63% at 10 ms. | `t.00693:en` 1.6496 / 1.6498<br>`t.01:en` 2.0858 / 2.086 |
| [m23l02](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-23/lesson-02.html)<br>`.15` | Verified | Discharge leaves 37% after one time constant and 10% after 2.3. | `t.11:out` 1.2138 / 1.2139<br>`t.123:out` 0.33083 / 0.33084 |
| [m23l03](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-23/lesson-03.html)<br>`5e-6` | Verified | The reset node reaches 63% of 3.3 V in 1 µs. | `t1e-6:rst` 2.0854 / 2.0854 |
| [m23l04](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-23/lesson-04.html)<br>`dc` | Verified | The 3 V shunt signal drops to about 2.97 V under ADC loading. | `vsense` 2.9993 / 2.9993<br>`vfilt` 2.9696 / 2.9696 |
| [m23l05](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-23/lesson-05.html)<br>`dc` | Verified | The unloaded sensing divider gives about 1.255 V. | `adc` 1.2545 / 1.2545 |
| [m23l06](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-23/lesson-06.html)<br>`2/20000` | Verified | The simulated channel amplifies 1 mV to 100 mV with about 29 mV common mode. | `amp:out` 0.099631 / 0.099631<br>`amp:cm` 0.029126 / 0.029126<br>`amp:inap,inan` 0.001 / 0.001 |
| [m23l07](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-23/lesson-07.html)<br>`dc` | Verified | Supply impedance drops the node to 2.88 V. | `node` 2.88 / 2.88 |
| [m23l08](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-23/lesson-08.html)<br>`dc` | Partial | The multiplier is near 1.5 V. Millivolts of bias error materially change idle current and output offset. | `d1,d2` 1.5025 / 1.5019<br>`e4,out` 0.010828 / 0.013114<br>`out` -0.003527 / -0.0038164 |
| [m23l09](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-23/lesson-09.html)<br>`.00105/80000` | Verified | The immediate gap across ESR is about 240 mV, followed by further droop. | `t.001001:out` 4.7403 / 4.7403<br>`t.001001:cap` 4.98 / 4.98<br>`low:out` 4.5615 / 4.5609 |
| [m23l10](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-23/lesson-10.html)<br>`2e-5` | Verified | The differential RC response is down 3 dB at the applied frequency. | `amp:n1,n2` 0.70678 / 0.707 |

## Module 24

| Experiment | Result | Test and interpretation | Measurements |
| --- | --- | --- | --- |
| [m24l01](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-24/lesson-01.html)<br>`VIN:-15,0,12,15` | Verified | A 12 V input yields 11.8 V and a clamped −5.09 V gate bias. Channel model only. | **-15**<br>`vout` 0 / -3.6012e-10<br>`gate,vout` 0 / 3.6012e-10<br>**0**<br>`vout` -0 / 0<br>`gate,vout` 0 / 0<br>**12**<br>`vout` 11.802 / 11.802<br>`gate,vout` -5.0944 / -5.0944<br>**15**<br>`vout` 14.755 / 14.755<br>`gate,vout` -5.1058 / -5.1058 |
| [m24l02](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-24/lesson-02.html)<br>`.00012` | Verified | The clamp limits the transient and the protected node recovers to 12 V. | `peak:protected` 18.21 / 18.21<br>`last:protected` 12 / 12 |
| [m24l03](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-24/lesson-03.html)<br>`.05/50000` | Verified | The gate ramps on, the sense drop peaks near 56 mV and the load reaches 11.95 V. | `last:out` 11.946 / 11.946<br>`last:gate,out` 9.9325 / 9.9326<br>`peak:in,sense` 0.056516 / 0.056464 |
| [m24l04](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-24/lesson-04.html)<br>`.001/100000` | Verified | The fixed duty gives slightly below 4.8 V and feedback at one sixth. Switch peaks disagree. | `avg:vout` 4.568 / 4.6474<br>`avg:fb` 0.76134 / 0.77457<br>`pp:sw` 12.459 / 16.292 |
| [m24l05](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-24/lesson-05.html)<br>`5e-5/50000` | Partial | The stage settles at −100 mV. An ideal amplifier does not establish stability margin. | `last:out` -0.099998 / -0.099998 |
| [m24l06](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-24/lesson-06.html)<br>`.05/40000` | Verified | The local reference moves by 10 mV under a roughly 1 V signal. | `amp:local` 0.01 / 0.01<br>`amp:sig,local` 1.01 / 1.01 |
| [m24l07](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-24/lesson-07.html)<br>`600/6000` | Verified | The 2 W thermal analogue settles near 95, 75 and 65 °C. | `last:junction` 94.792 / 94.793<br>`last:case` 74.794 / 74.795<br>`last:sink` 64.8 / 64.8 |
| [m24l08](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-24/lesson-08.html)<br>`ac:1e4,1.59155e6,1e7` | Verified | The LC network peaks near 1.59 MHz and attenuates 10 MHz. | `out@10000` 0.99014 / 0.99014<br>`out@1.59155e+06` 4.9938 / 4.9785<br>`out@1e+07` 0.025981 / 0.025981 |
| [m24l09](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-24/lesson-09.html)<br>`3e-8` | Verified | A mismatched line overshoots its 2.83 V settled voltage at the load. | `peak:src` 2.9581 / 2.9591<br>`peak:load` 3.4035 / 3.4057 |
| [m24l11](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-24/lesson-11.html)<br>`5e-7/400000` | Partial | Ground-lead ringing is present. Peak amplitude depends on step size and integration damping. | `peak:scope,gnd_ref` 0.18831 / 0.21504<br>`pp:gnd_ref` 1.7523 / 2.2884 |
| [m24l12](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-24/lesson-12.html)<br>`12e-6/60000` | Verified | The two ESR paths drop about 3.3 mV initially and about 177.5 mV after 10 µs. | `t1.002e-6:out` 3.2966 / 3.2966<br>`t11e-6:out` 3.1225 / 3.1225 |
| [m24l13](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-24/lesson-13.html)<br>`3e-8` | Verified | The nearly open receiver overshoots well above 3.3 V with a 10 Ω source. | `peak:src` 3.6966 / 3.6978<br>`peak:load` 5.672 / 5.6758 |
| [m24l14](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-24/lesson-14.html)<br>`dc` | Verified | The feedback test point measures 100 mV. | `fb` 0.1 / 0.1 |

## Module 26

| Experiment | Result | Test and interpretation | Measurements |
| --- | --- | --- | --- |
| [m26l01](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-26/lesson-01.html)<br>`.002/120000` | Partial | Both give about 21.43 V and 6.87 A through 0.5 Ω, below the 7.9 A exercise estimate. | `cycle:vs` 21.432 / 21.434<br>`cycle:vmotor_mid,bemf` 3.4322 / 3.4345<br>`low:vs` -0.86503 / -0.86926 |
| [m26l02](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-26/lesson-02.html)<br>`.01/200000` | Verified | A 60% boost approaches 30 V or about 1 A into 30 Ω. | `avg:vout` 29.214 / 29.336<br>`pp:sw` 41.816 / 42.64 |
| [m26l06](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-26/lesson-06.html)<br>`ac:1,79.58,144.69,1000` | Verified | The cascaded low-pass sections attenuate more than the first stage alone. | `out@1` 0.063995 / 0.063995<br>`out@79.58` 0.045254 / 0.045254<br>`out@144.69` 0.030842 / 0.030842<br>`out@1000` 0.0050769 / 0.0050769<br>`vout@1` 0.063993 / 0.063993<br>`vout@79.58` 0.039652 / 0.039652<br>`vout@144.69` 0.021808 / 0.021809<br>`vout@1000` 0.00072699 / 0.00072699<br>`adc_in@1` 0.063993 / 0.063993<br>`adc_in@79.58` 0.039652 / 0.039652<br>`adc_in@144.69` 0.021808 / 0.021809<br>`adc_in@1000` 0.00072699 / 0.00072699 |
| [m26l10](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-26/lesson-10.html)<br>`.25` | Verified | The bus retains about 36.8% after 100 ms with diode isolation. | `t.05:bus` 37.329 / 37.329<br>`t.15:bus` 13.734 / 13.733 |

## Module 27

| Experiment | Result | Test and interpretation | Measurements |
| --- | --- | --- | --- |
| [m27l19](https://github.com/jfalvarez1/EE_Review/blob/e1f3d74b2856e4cfbd5c2d3200ca59d44409f3b4/lessons/module-27/lesson-19.html)<br>`.05` | Verified | In simulation the divider scales 170 V peak to 0.85 V. | `amp:line` 170 / 170<br>`amp:line,a` 0.85049 / 0.85041 |
