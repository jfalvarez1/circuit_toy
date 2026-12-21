# Prebuilt Circuit Template Audit (211 templates, 22 palette groups)

## v3.35.0 schematic and scope checks

- Run `--geom-test`, `--wire-test`, `--conn-test` and `--pin-test` across all 211 templates. Check for zero wire crossings, shared wire segments, false junctions, loose ends and unintended open pins. Blink has 13 spare GPIO inputs.
- Load Buck Converter and open the detached scope. The fitted input should read 1 V/div and the output 10 mV/div. Select OUT and increase the scale by one step. Only OUT should move to 20 mV/div.
- Check that the catch diode points toward the switch node and the control arrow meets its wire. The simulated output should be about 5.44 V with 38 mV peak-to-peak ripple.

## v3.34.0 scope checks

Load each of the 211 presets on an empty canvas. The gallery output test checks
the captured probe values and visible samples. DC examples can show a steady trace.
The three Tesla coil circuits need the first burst in view. Check the paused capture
before resuming the run, then try Autoset. A single discharge can disappear when
the display advances past it. Reload the preset to repeat its startup.

## Added since the blocks below were written

The per-template blocks in this file were extracted on 2026-08-24, when there were 96. The
templates added since are audited by the oracles in `tools/template_smoke.c` rather than by a
block here - each one carries its expected output in `probe_cases[]`, its behaviour contract in
`template_demo[]` and its scope preset in `template_time_div[]` / `template_volt_div[]`, and all
three are checked on every run. What a block adds over that is the *value variations to try*,
which is a manual exercise; for the newer templates that lives in the on-canvas notes instead,
where every one ends with a TRY or an INTERVIEW line.

| Group | Templates |
|---|---|
| Oscillators | 555 Astable, Pierce Crystal Oscillator |
| Ideal vs real | Op-Amp Error Sources, Named Parts: MOSFET Switches, Ceramic DC Bias |
| Interview: instrumentation & scope | Probe Compensation, Probe Loading (1x vs 10x), Ground Lead Ringing, Scope Input: 1 M vs 50 ohm, AC Coupling, Current Sense: High vs Low Side, 4-Wire (Kelvin) Sensing |
| Interview: power & converters | Discrete Buck Node by Node, LDO vs Switcher, Bootstrap High-Side Drive |
| Interview: I/O & signal integrity | Termination none/series/parallel, Pull-up Sizing, Ground Bounce, Crosstalk, ESD Clamp Diodes |
| Battery monitoring & e-load | E-Load: Constant Current Sink, E-Load: Constant Resistance, E-Load: Constant Voltage, LiPo Charger: CC Stage, LiPo Charger: CV Stage, BMI: NTC Thermal Cutout, BMI: Supercap Cell Simulator |
| Interview: fundamentals | The Two-Capacitor Problem, The Miller Effect, BJT or MOSFET as a Switch, Hot-Plug Inrush |
| Sensors & bridges | Strain Gauge Bridge, Thermocouple: Cold Junction |
| Data conversion | R-2R Ladder DAC, String DAC: DNL and INL |
| Transistors (EE_Review additions) | **Cascode Current Mirror** — the only template whose devices MUST be non-ideal: an ideal MOSFET mirrors perfectly, and a cascode of them has no DC operating point at all. **Emitter Follower** — the set had a follower for an op-amp, a MOSFET and a Darlington and none for a plain BJT, which three lessons ask for (m05l07, m05l23, m07l01) |

The six EE_Review templates are audited a second way as well, by `--ee-test`: their node
voltages are held to the numbers the course publishes for the same netlists, so a value changed
on either side fails. That is an agreement between two programs rather than a block here.

## Drawings corrected, no nets changed (2026-09-09, v3.32.0)

`--wire-test` reads GEOMETRY rather than nets, and the ten templates below were drawing
something their netlists did not say. Every one of them solved correctly before and after -
each carried a `node_ids` assignment putting every terminal on the right net - so `--pin-test`,
`--conn-test` and `--demo-test` all passed them and the answers were right. Only the picture
was wrong, which is the whole reason that suite exists.

Three idioms, repeated:

| Idiom | Templates | What a reader saw |
|---|---|---|
| A wire run to a ground's ORIGIN, 20 px past its pin | Strain Gauge Bridge, R-2R Ladder DAC, String DAC (x2 each) | a junction at the pin and a lead hanging past it |
| A DC source at rotation 90, which lays it on its side | Strain Gauge Bridge, R-2R (four sources), String DAC | two leads ending in open space beside the symbol |
| Two NETS drawn down one LINE | Current Mirror, CMOS Inverter | the mirror's bases shorted to ground; the input shorted to the supply return |

The last row is the serious one and it is the Digital Clock's fault in new places. Current
Mirror routed its base bus at `emit1_y + 40` and the ground pin landed on that exact row; CMOS
Inverter ran its gate line along `y - 20` with Vdd's negative pin sitting on it.

Also fixed once in a shared helper rather than twice in templates: `series_series_shunt`
declared six nodes and used four, and `TN()` creates a node whether or not anything wires to it,
so the two spares sat in the middle of the wire that spans them - RC Step Response and RL Step
Response, and any future template that passes NULL for the middle part.

Ratchet: 66 -> 34 -> 24 -> 20 false junctions, 47 -> 27 loose ends. 211/211 demo checks and an
unchanged residual gate are what say no net moved.

Nothing on that list is outstanding any more. **CCM vs DCM** came off it on 2026-08-30, when the
runaway it was blocked on turned out not to reproduce in nine measured configurations. The
**delay-line transmission line** came off it too and this line went stale saying otherwise until
2026-09-05: `COMP_DELAY_LINE` takes a characteristic impedance and a one-way delay, **Transmission
Line (real delay)** (`TLdly`) ships it with three terminations, and `--line-test` holds it to the
physics - matched, open and short reflect the right amplitudes, the far end lags by the cable's
delay and the source end by 2T, and the delay follows the cable rather than the time step. The
L-C ladder is still there as **Signal Reflections** (`Refl`), now as a comparison rather than a
stand-in. The line is lossless: no skin effect, no dielectric loss, and Z0 is a value you give it,
not one it derives from geometry.

---


Companion to `TEST_PLAN.md` §8. Every template gets the same five passes; the per-template
block adds the hand-calculated nominal, the **value variations** to try, and specific traps.

Values below were extracted from `src/circuits.c` `place_*` builders on 2026-08-24 — if a
template's BOM changes, update its block.

### Fixes applied 2026-08-24 (headless smoke test now reports 47/47; 65/65 after the 18 templates added later the same day; 72/72 after the 7 protection & control templates; 81/81 after the 4 three-phase and 5 signal-generator templates; 90/90 after the Hartley / Clapp and the 7 textbook templates #82–#90; 96/96 after the tuned / CB / Darlington / SR latch / three-phase plant templates #91–#96, see the added sections)
Engine: BJT stamp was missing the collector Newton equivalent current and flipped the PNP
transconductance sign (every BJT template ran away to MV); PMOS had the same sign bug (CMOS
inverter); zener breakdown and TL431 were hard switches that chattered (now smooth models);
op-amp rails were not modelled for the ideal op-amp and the real op-amp's post-solve clamp
indexed the wrong solution entry (now stamped as rail voltage sources inside Newton);
LED display current used "the first series resistor" instead of the diode equation.
Templates: Common Source / Source Follower had no DC gate bias (divider added); Differential
Pair had no base DC path (direct-coupled, 6 V-biased inputs); Push-Pull's VEE wire ran through
Q2's emitter (rebuilt, PNP rotated 180, VEE = −12 V); Wien's Rg grounded the + input and had no
start-up kick (Rg moved, Rf 22k, pulse kick); Window comparator tied two op-amp outputs together
(10k summing resistors); Zener reference was forward-biased (rotation fixed); Wheatstone's
source terminal collided with a routing corner (source moved). Blocks below are updated.

## Standard passes (run on every template)

| Pass | What | Pass criteria |
|------|------|---------------|
| **L** Load | Load from Circuits menu with canvas empty, then with a circuit already present, then while sim running | Placed centred in view; no overlapping symbols/labels/wires; all terminals connected (status-bar node count = expected); no dangling decoupling cap / unconnected supply |
| **N** Nominal | Run as-is, probe output, read scope measurements | Matches hand-calc in block below (±5 %, ±10 % for transistor circuits) |
| **V** Variations | Apply each variation in the block **(a) before Run** and **(b) live while running** | Result tracks the new hand-calc; no NaN, no convergence error, no time reset, waveform continuous at change instant |
| **M** Model matrix | Toggle `ideal` per component (see matrix) | Realistic results differ from ideal in the *expected direction* and by a plausible amount; never diverge/oscillate spuriously |
| **T** Time base | Run at dt = auto, 1 µs, 100 µs, 10 ms; time/div at 3 settings around signal period | Shape stable; document where dt aliasing is expected (dt·20 > period) |
| **S** Save/Load | Save `.ckt` + JSON, reload, re-run N | Identical readings; `ideal` flags and probes preserved |

### Model matrix (pass M) — run all five on every template that has an active device
| Config | Passives (R/L/C/xfmr) | Semis (D/LED/Z/BJT/MOS) | Op-amps / sources |
|--------|----------------------|------------------------|-------------------|
| M0 | ideal | ideal | ideal |
| M1 | real | real | real |
| M2 | ideal | real | ideal |
| M3 | real | ideal | ideal |
| M4 | ideal | ideal | real (`COMP_OPAMP_REAL` swap / `ideal=false` on sources ⇒ Rint) |

Expected realistic deltas to look for: cap ESR → ripple step & reduced peak; inductor DCR →
lower Q, DC offset; source Rint → droop under load; diode Shockley → Vf rises with I; BJT VAF →
finite output R (gain a bit lower); MOSFET λ → same; real op-amp → finite gain error
(gain/(1+gain/A)), GBW roll-off, slew limiting on square edges, output R droop, rail clamp
(post-solve clamp in pending diff — verify node V and VCVS var agree, §3.6.2 in TEST_PLAN).

**Mixed-model traps to watch:** ideal source + ideal cap in parallel (Rint=0 into a cap →
impulse current, NaN); ideal diode (fixed Vf) in a loop with ideal op-amp (no series R →
non-convergence); ideal switch/relay shorting ideal source; realistic transformer (leakage L)
with ideal rectifier diodes → ringing.

---

### Second pass 2026-08-24 (probe oracle `--probe-test`, 42/42)
Engine: inductor companion had the memory term with the wrong sign (every inductor looked
~30x too large - RL filters and RLC were wrong); capacitors now use theta-method (0.6)
trapezoidal integration, op-amp rail flip-flop falls back to the linear stamp (Wien no
longer latches at a rail), the real op-amp no longer silently caps its gain at 150.
Templates: Schmitt input biased at the 6 V reference (it could never cross it); instr amp
input wire had landed on op1's inverting terminal; precision rectifier rebuilt with the
textbook two-op-amp absolute-value topology (out = -|Vin|); phase-shift oscillator moved
to +/-5 V rails (single-supply DC feedback latched it) and Rf 33k; every template now
carries an on-canvas "how it works / PROBE" note.

### OPEN schematic-geometry items (`--geom-test`: crossings and wires through bodies; 74/96 clean — all 18 added templates, the 7 protection & control templates #66–#72, the 9 three-phase / signal-generator templates #73–#81, the 9 Hartley / Clapp / textbook templates #82–#90 and the 6 batch-five templates #91–#96 are clean)
```
[WARN] geom  Common Emitter               diag=0 cross=0 through=1 touch=0 through:Q104
[WARN] geom  Source Follower              diag=0 cross=0 through=1 touch=0 through:M142
[WARN] geom  Two-Stage Amp                diag=0 cross=0 through=2 touch=0 through:Q159 through:Q167
[WARN] geom  Differential Pair            diag=0 cross=0 through=4 touch=0 through:Q181 through:R183 through:Q182 through:R183
[WARN] geom  Current Mirror               diag=0 cross=0 through=4 touch=0 through:Q197 through:Q197 through:Q198 through:Q198
[WARN] geom  Push-Pull                    diag=0 cross=1 through=5 touch=0 through:Q210 cross@(-90,25) through:Q211 through:Q210 through:Q211 through:Q211
[WARN] geom  CMOS Inverter                diag=0 cross=0 through=4 touch=0 through:M223 through:M223 through:M224 through:M224
[WARN] geom  Summing Amp                  diag=0 cross=2 through=0 touch=0 cross@(-30,45) cross@(50,45)
[WARN] geom  Comparator                   diag=0 cross=1 through=1 touch=0 cross@(-50,50) through:R271
[WARN] geom  Center-Tap Rect              diag=0 cross=1 through=0 touch=0 cross@(205,85)
[WARN] geom  AC-DC Supply                 diag=0 cross=1 through=0 touch=0 cross@(342,108)
[WARN] geom  US 120V-12V                  diag=0 cross=1 through=0 touch=0 cross@(342,108)
[WARN] geom  Difference Amp               diag=0 cross=0 through=2 touch=0 through:V338 through:~V342
[WARN] geom  Transimpedance               diag=0 cross=0 through=1 touch=0 through:V358
[WARN] geom  Instr. Amp                   diag=0 cross=2 through=0 touch=0 cross@(190,-75) cross@(240,-35)
[WARN] geom  Sallen-Key LP                diag=0 cross=0 through=4 touch=0 through:V392 through:~V396 through:C400 through:C401
[WARN] geom  Active Bandpass              diag=0 cross=0 through=2 touch=0 through:V410 through:~V414
[WARN] geom  Notch Filter                 diag=0 cross=0 through=3 touch=0 through:C431 through:R434 through:R434
[WARN] geom  Wien Oscillator              diag=0 cross=0 through=1 touch=0 through:V444
[WARN] geom  Current Source               diag=0 cross=0 through=1 touch=0 through:R476
[WARN] geom  Window Comp                  diag=0 cross=1 through=4 touch=0 cross@(180,-140) through:R488 through:V484 through:R488 through:R488
[WARN] geom  Schmitt Trigger              diag=0 cross=0 through=3 touch=0 through:V503 through:R513 through:R512
[WARN] geom  LM317 Adj Reg                diag=0 cross=0 through=4 touch=0 through:R568 through:R568 through:R568 through:R568
```

## Basic

### 1. Voltage Divider — 10 V, R1=10k, R2=10k
- **N:** Vout = 5.000 V; I = 0.5 mA.
- **V:** R2→1k ⇒ 0.909 V · R1→0 ⇒ 10 V (zero-ohm resistor must not break solve) · R2→10M ⇒ 9.999 V · V→−10 ⇒ −5 V · V→0 ⇒ 0 V exactly.
- **M:** M1 source Rint (default?) shifts Vout by Rint/(Rint+20k)·10.
- **Trap:** R=0 exactly; both R = 1e12 (GMIN-dominated node).

### 2. LED with Resistor — 5 V, 330 Ω, LED (red default)
- **N:** I = (5−Vf)/330; red Vf≈1.9 ⇒ ≈9.4 mA; LED lit.
- **V:** Cycle all 9 colours ⇒ I falls as Vf rises (blue/white ≈3 V ⇒ 6 mA) · R→10 Ω ⇒ ~300 mA over-current visual/burn-out state · R→100k ⇒ 30 µA dim/off threshold · V→1.5 ⇒ below Vf, off, I≈0 · V→−5 ⇒ reverse, off, no breakdown blow-up.
- **M:** M2 real diode: Vf changes with I (log); ideal: fixed Vf. Compare I at R=10 Ω.

---

## Passive filters (AC 1 Vpk 1 kHz)

### 3. RC Low-Pass — R=1k, C=100n ⇒ fc = 1591.5 Hz
- **N:** |H(1 kHz)| = 0.846 ⇒ 0.846 Vpk, phase −32.1°. Bode −3 dB @ 1.59 kHz, −20 dB/dec.
- **V:** f→1.59k ⇒ 0.707 Vpk / −45° · f→16 kHz ⇒ 0.099 · C→1µ ⇒ fc 159 Hz, 1 kHz out 0.157 · R→10 ⇒ fc 159 kHz, needs auto-dt (T pass!).
- **M:** M3 cap ESR 0.01 Ω negligible; set ESR=100 Ω ⇒ HF floor 100/1100 = −20.8 dB.

### 4. RC High-Pass — C=100n, R=1k ⇒ fc 1591.5 Hz
- **N:** |H| = 0.532, phase +57.9°.
- **V:** f→10 Hz ⇒ 0.0063 (check scope V/div autoset at mV) · f→100 kHz ⇒ 1.0 · C→10n ⇒ fc 15.9 kHz.
- **Trap:** DC offset on source 5 V ⇒ output must settle to 0 V mean (cap blocks DC); watch initial transient at t=0 (DC op point should pre-charge cap).

### 5. RL Low-Pass — L=10m, R=100 ⇒ fc = R/2πL = 1591.5 Hz (output across R)
- **N:** 0.846 Vpk, −32°. Same numbers as #3.
- **V:** L→1m ⇒ fc 15.9 kHz · R→1k ⇒ fc 15.9 kHz · L→1 H ⇒ fc 16 Hz.
- **M:** inductor DCR 0.1 Ω (real) adds to R — negligible; set DCR=100 ⇒ passband 0.5. i_sat=1 A: raise source to 200 V to hit saturation, expect distortion not NaN.
- **Trap:** ideal L + ideal source at t=0 step (source starts at phase 0 so fine); set phase=90° ⇒ step into inductor — must not spike.

### 6. RL High-Pass — R=100, L=10m (output across L)
- **N:** 0.532 Vpk, +58°.
- **V:** as #5 inverted.

---

## RLC & bridges

### 7. Series RLC — 5 Vpk 159 Hz, R=100, L=10m, C=100µ
- **N:** f0 = 1/(2π√LC) = 159.15 Hz — source is at resonance. Q = (1/R)√(L/C) = 0.1. I = 50 mA; V_C = V_L = 0.5 Vpk (Q·Vin).
- **V:** R→1 ⇒ Q=10, V_C = 50 Vpk (voltage magnification — scope V/div 10 V) · f→50 Hz and 500 Hz ⇒ current falls · L→100m ⇒ f0 50.3 Hz.
- **M:** M1: cap ESR + DCR add to R — with R→1 the difference is visible (Q 10 → ~9).
- **T:** with R→1 the ring-up takes Q cycles ≈ 60 ms; verify at 10 ms/div.

### 8. Parallel RLC (tank) — 5 Vpk 159 Hz via 1k, L=10m, C=100µ
- **N:** at f0 tank Z→∞ (ideal) ⇒ Vout → 5 Vpk. Q = R√(C/L) = 100. BW ≈ 1.6 Hz.
- **V:** f→161 Hz (just outside BW) ⇒ Vout drops sharply — good numeric stress · f→1 kHz ⇒ Vout ≈ 5·|Z|/1k small · C→10µ ⇒ f0 503 Hz.
- **M:** DCR 0.1 Ω limits tank Z to L/(C·DCR) = 1 kΩ ⇒ Vout 2.5 Vpk at resonance — big, visible ideal-vs-real delta. **This is the best template for the mixed-model check.**
- **Trap:** ideal L across ideal C with ideal source at exactly f0 for >Q cycles — amplitude must not grow unbounded.

### 9. Wheatstone Bridge — 10 V, 1k/1k/1k/1.1k
- **N:** V_left = 5.000, V_right = 10·1100/2100 = 5.238 ⇒ ΔV = 0.238 V (sign per layout).
- **V:** R4→1000 ⇒ ΔV = 0 exactly (null) · R4→900 ⇒ −0.262 · add a 10k galvanometer resistor across the bridge ⇒ loaded ΔV ≈ 0.227.
- **Trap:** balanced bridge — mid-node with no current path difference; solver must give exactly 0, not ±1e-9 flicker on display.

---

## Rectifiers & power

### 10. Half-Wave — 5 Vpk 60 Hz, D, 1k
- **N:** Vpk_out ≈ 4.3 V, Vavg ≈ 1.37 V (Vpk/π), f = 60 Hz.
- **V:** amp→0.5 ⇒ output ≈ 0 (below Vf) · add 100 µ across R ⇒ DC ≈ 4.2 V, ripple ≈ I/(fC) = 4.3m/(60·100µ) = 0.72 V · reverse diode ⇒ negative half.
- **M:** M2 real diode: at 0.5 Vpk shows exponential turn-on rather than hard cut.

### 11. Full-Wave Bridge — 12 Vpk 60 Hz, 4×D, 100µ elec, 1k
- **N:** Vpk = 12−1.4 = 10.6 V, ripple f = 120 Hz, ΔV ≈ 10.6m/(120·100µ) = 0.88 Vpp, Vdc ≈ 10.2.
- **V:** C→1000µ ⇒ ripple 0.088 · R→100 ⇒ ripple 8.8 V (deep) · f→50 Hz ⇒ ripple 1.06 · amp→170 V ⇒ elec cap max_voltage check (should flag over-voltage).
- **M:** M3 electrolytic ESR ⇒ small step at diode turn-on; M1 vs M0 ripple bottom shape.
- **Trap:** two grounds in template — confirm both on the same net (isolated ground = floating output).
- **Fixed 2026-10-18 — the trap above was nearly the fault.** The source was grounded from its
  negative pin AND DC− was grounded, so this was never a bridge: the right-hand diode pair had
  nothing to drive, and on every negative half-cycle D2 sat forward-biased from ground straight
  across the source (6.1 kA peaks, 205 kA in the source). Output was half-wave, ripple 60 Hz,
  while the DC oracle (10.2 V) passed. The source now floats across the two AC junctions and DC−
  has its own ground. Measured: all four diodes conduct, ripple 120 Hz, ~0.72 Vpp (the 0.88 above
  is the I/(fC) bound — the cap recharges before the half-period ends), and `probe_cases[]` now
  checks the ripple, which a half-wave bridge fails at twice the amplitude.

### 12. Center-Tap Rectifier — 120 Vpk 60 Hz, CT xfmr ratio 0.1, 2×D, 470µ, 1k
- **N:** verify how `turns_ratio` applies to CT: full secondary 12 Vpk ⇒ each half 6 Vpk ⇒ Vout ≈ 5.3 V; **or** each half 12 ⇒ 11.3 V. Read the model, then hand-calc ripple = I/(120·470µ).
- **V:** ratio→0.05 · load→100 · swap a diode orientation ⇒ half-wave only.
- **M:** real transformer (leakage/winding R) with ideal diodes ⇒ ringing check.

### 13. AC-DC Supply — 170 Vpk 60 Hz, xfmr 0.1, bridge, 1000µ, 100 Ω
- **N:** 17 Vpk − 1.4 = 15.6 V; I ≈ 156 mA; ripple ≈ 0.156/(120·1e-3) = 1.3 Vpp.
- **V:** load→10 Ω ⇒ ripple 13 V, sag · C→100µ ⇒ ripple 13 V · ratio→0.2 ⇒ 32.6 V.
- **T:** 60 Hz with default dt 100 ns ⇒ 166 k steps/cycle; confirm auto-dt raises dt and history decimation still shows ≥3 cycles at 5 ms/div.

### 14. 120V/60Hz → 12 V DC (American) — as #13 but 2200µ (25 V rating)
- **N:** 15.6 V, ripple ≈ 0.59 Vpp.
- **V:** ratio→0.2 ⇒ 32.6 V > 25 V rating ⇒ expect cap over-voltage indication/failure, and Reset must repair.
- **Trap:** peak inrush into 2200µ at t=0 with ideal source+xfmr ⇒ huge first-step diode current; must not NaN.

### 15. Zener Reference — 12 V, 1k, Z(5.1 V, Rz 10), load 10k
- **N:** Iz ≈ (12−5.1)/1k − 0.51m ≈ 6.4 mA; Vout ≈ 5.1 + 10·6.4m = 5.16 V.
- **V:** Vin 6→20 V sweep ⇒ Vout 5.10→5.25 (line reg = Rz/(R+Rz)) · load→100 Ω ⇒ Iload 51 mA > available ⇒ zener drops out, Vout = 12·100/1100 = 1.09 · Vin→4 ⇒ below knee, Vout = 4·10k/11k = 3.64.
- **M:** ideal zener = hard 5.1; real = knee/Rz slope. Compare the 6→20 V sweep slope.

### 16. 7805 — 9 V in, 0.33µ/0.1µ, 50 Ω
- **N:** 5.00 V, 100 mA.
- **V:** Vin→6.5 (below 7 V dropout) ⇒ Vout < 5, tracks Vin−2 · Vin→35 ⇒ still 5 · load→2 Ω ⇒ 2.5 A > limit ⇒ current-limit/thermal behaviour, no NaN · load→open ⇒ 5 V.
- **T:** check no startup overshoot at dt=10 ms.

### 17. LM317 — 12 V, R1=240, R2=720, 1µ out, 100 Ω
- **N:** 1.25(1+720/240) = 5.00 V (+ Iadj·720 ≈ 0.04) ⇒ ≈5.04 V; 50 mA.
- **V:** R2→2.4k ⇒ 13.75 > Vin−dropout ⇒ clips at ≈10 V · R2→0 ⇒ 1.25 V · R1→0 ⇒ divide-by-zero guard.
- **M:** source Rint at 50 mA droop.

### 18. TL431 — 5 V, 470 Ω, TL431, 1k load
- **N:** Vk = 2.50 V (ref tied to K); I_R = 5.3 mA, load 2.5 mA, shunt 2.8 mA (> 1 mA min).
- **V:** R→4.7k ⇒ 0.53 mA < 1 mA min ⇒ regulation lost, Vk rises toward divider value · add divider ref (10k/10k) ⇒ Vk = 5.0 (clips near Vin) · Vin→2 ⇒ Vk ≈ 2 (no regulation).

---

## Op-amp circuits (ideal `COMP_OPAMP` unless noted)

**Common trap (check on every one):** several op-amp templates place a **12 V DC source + 0.1 µF
cap** as a "supply" that the ideal op-amp model does not actually use. Verify it's wired to a
real net (or is intentionally decorative and clearly labelled); a floating source/cap pair
inflates node count and can produce a GMIN-only node. Also confirm `vmax/vmin` defaults so
clipping expectations below hold.

### 19. Voltage Follower — 1 Vpk 1 kHz
- **N:** 1 Vpk, 0° phase.
- **V:** amp→20 V ⇒ clips at rails · f→1 MHz ⇒ ideal: still 1 Vpk; M4 real (GBW 1 M): −3 dB at 1 MHz, phase −45° · f→10 MHz + real: slew 0.5 V/µs ⇒ triangle.
- **M4** is the main event here: gain error 1/(1+A) with A=1e5.

### 20. Inverting Amp — 0.5 Vpk, Rin=1k, Rf=10k
- **N:** −10 ⇒ 5 Vpk, 180°.
- **V:** Rf→100k ⇒ −100 ⇒ 50 Vpk ⇒ rail clip (square-ish; check clip level = vmax) · Rin→10k ⇒ −1 · Rf→0 ⇒ 0 V · Rin→0 ⇒ ideal op-amp with zero input R — must not NaN (expected: rail).
- **M4:** real op-amp Rout 75 Ω into Rf 10k negligible; add 100 Ω load ⇒ 57 % droop... wait, closed loop corrects it — expect ≈ no change (that's the point of feedback). Open-loop test: remove Rf ⇒ rail.

### 21. Non-Inverting Amp — 0.5 Vpk, Rg=1k, Rf=10k, uses `COMP_OPAMP_FLIPPED`
- **N:** 1+10 = 11 ⇒ 5.5 Vpk, 0°.
- **V:** Rf→0 ⇒ ×1 · Rg→open (delete) ⇒ ×1 · Rf→1M ⇒ ×1001 ⇒ clip.
- **Trap:** flipped symbol — replace with normal `COMP_OPAMP` and re-wire; result must be identical.

### 22. Summing Amp — 1 V, 2 V, 3 V, 4×10k
- **N:** −(1+2+3) = −6.000 V.
- **V:** V3→−3 ⇒ 0.000 · R_f→20k ⇒ −12 (rails?) · R1→5k ⇒ −(2+2+3) = −7.
- **Trap:** three ideal DC sources into ideal op-amp virtual ground — pure resistive, must converge in 1–2 NR iterations.

### 23. Difference Amp — 1 Vpk sine vs 0.5 V DC, 4×10k, gain=1e5
- **N:** Vout = (V+) − (V−) ⇒ ±1 Vpk sine with −0.5 or +0.5 V offset depending on which input is which. Vavg = ∓0.5, Vpp = 2.
- **V:** make one R 11k ⇒ CMRR degrades: feed both inputs the same 1 V sine (delete DC, add wire) ⇒ output should be ≈0 with matched R, ≈ 0.05 Vpk with 11k.
- **M4:** finite CMRR.

### 24. Transimpedance — 1 mA DC current source, Rf=10k
- **N:** Vout = ∓10 V (sign by current direction).
- **V:** I→10 mA ⇒ 100 V ⇒ rail clip · I→−1 mA ⇒ sign flips · Rf→1M with I=1µA ⇒ 1 V · replace source with photodiode + Lux slider ⇒ Vout tracks lux 0→100 % live.
- **Trap:** ideal current source into ideal virtual ground — if op-amp deleted while running, current source has no path ⇒ must error cleanly (TEST_PLAN 2.14).

### 25. Instrumentation Amp — 0.1 Vpk vs 0.05 V DC, Rg=1k, 6×10k
- **N:** stage-1 gain 1+2·10k/1k = 21; diff stage 1 ⇒ Vout = 21·(0.1 sin − 0.05) ⇒ 2.1 Vpk on −1.05 V offset (sign per wiring).
- **V:** Rg→10k ⇒ gain 3 · Rg→100 ⇒ 201 ⇒ clip · common-mode test as #23.

### 26. Integrator — square ±1 V 100 Hz, R=10k, C=100n (τ = 1 ms)
- **N:** slope = 1 V/1 ms = 1000 V/s; half period 5 ms ⇒ 5 V excursion ⇒ triangle ≈ 10 Vpp (may hit rails). Phase: triangle peaks at square edges.
- **V:** f→1 kHz ⇒ 1 Vpp triangle · C→1µ ⇒ 1 Vpp · offset→0.1 V ⇒ integrator drifts to rail in ≈ (rail/0.1)·τ·... ⇒ ~ 0.12 s — **verify it drifts** (that's correct physics) and that Reset recovers.
- **Trap:** no DC feedback resistor ⇒ DC op-point is undefined (cap open) — solver must not fail at t=0 (GMIN should pin it). Add 1M across C ⇒ drift stops, corner at 1.6 Hz.
- **T:** dt=10 ms > edge spacing ⇒ aliased; document.

### 27. Differentiator — triangle 1 Vpk 100 Hz, C=100n, R=10k
- **N:** dv/dt = 4·A·f = 400 V/s ⇒ Vout = −RC·dv/dt = −1e-3·400 = ∓0.4 V square.
- **V:** f→1 kHz ⇒ ±4 V · R→100k ⇒ ±4 V · feed square wave ⇒ spikes at edges (ideal: huge — check clamp, no NaN).
- **M4:** real op-amp GBW/slew turns spikes into finite pulses — classic realistic delta.
- **T:** spike width depends on dt — record spike amplitude at dt = 1 µs vs 100 µs (expected to change; that's a dt artefact to document, not a bug).

### 28. Comparator — 10 V ref via 10k/10k (=5 V), sine 6 Vpk offset 5 V 100 Hz
- **N:** input crosses 5 V at 0° and 180° ⇒ square 50 % duty at 100 Hz, rail-to-rail.
- **V:** offset→7 ⇒ duty = fraction above 5 V: crossing at asin(−2/6) ⇒ 60.6 % · offset→11 ⇒ never below 5 ⇒ constant high · amp→0.01 ⇒ tiny signal around 5 V + 5 V ref: noisy chatter? (ideal gain 1e5 ⇒ 0.1 mV resolves) · ref divider 10k→20k ⇒ 6.67 V threshold.
- **M4:** real: slew-limited edges; measure rise time = (vmax−vmin)/slew.

### 29. Window Comparator — 5 V via 3×10k (1.67 V / 3.33 V), input 2.5 V DC, 2 op-amps, 2×10k summing + 10k pull-up, LED
- **N:** 2.5 V inside window ⇒ both outputs +15 V ⇒ LED ON at ≈2.9 mA (Vf ≈ 1.88 V). Either output −15 V ⇒ net LED current negative ⇒ OFF. 
- **V:** input→1 V ⇒ outside · 4 V ⇒ outside · 1.67 V exactly ⇒ boundary, no oscillation · replace input with triangle 0–5 V 10 Hz ⇒ LED pulses twice per cycle; scope output shows window pulse width = 1/3 period.
- **Trap (fixed):** outputs now sum through R_hi/R_lo; if you delete one of them the remaining path still lights the LED weakly (0.3 mA via the pull-up).

### 30. Schmitt Trigger — sine 3 Vpk 100 Hz, Rin 10k, Rf 100k, R 10k
- **N:** hysteresis ≈ ±Vsat·10k/(10k+100k) = ±Vsat/11; with ±12 V ⇒ ±1.09 V thresholds; output square, edges at ±1.09 V crossings (not 0).
- **V:** Rf→10k ⇒ ±6 V thresholds ⇒ with 3 Vpk input **never switches** (good test) · amp→1 ⇒ below ±1.09 ⇒ holds last state · Rf→1M ⇒ ±0.12 V.
- **M4:** Vsat = real vmax ⇒ thresholds change; verify they track.

### 31. Precision Rectifier — 1 Vpk 100 Hz, 2 op-amps, 2 diodes, 10k/10k/10k/5k/10k
- **N:** Vout = |Vin| (1 Vpk, 200 Hz fundamental in FFT, Vavg = 0.637).
- **V:** amp→10 mV ⇒ still rectifies (this is the point vs #10) · f→10 kHz ⇒ ideal fine; M4 real: diode-switch delay/slew distorts zero crossing · swap diodes ⇒ −|Vin|.
- **Trap:** ideal diodes inside ideal op-amp loops = worst-case NR problem; log iteration counts.

### 32. Peak Detector — 5 Vpk 100 Hz, op-amp, D, 10µ
- **N:** holds 5.00 V (op-amp inside loop cancels Vf). Ripple ≈ 0 (no bleed).
- **V:** add 100k bleed ⇒ droop τ = 1 s ⇒ ripple ≈ 5·10 ms/1 s = 50 mV · amp→2 then back to 5 live ⇒ must never drop (no bleed) then rise · negative input only ⇒ 0.
- **M2:** real diode reverse leakage ⇒ slight droop.

### 33. Sallen-Key LPF — R=10k×2, C=10n×2, unity gain ⇒ fc = 1591.5 Hz, Q = 0.5
- **N:** at 1 kHz |H| = 0.717 (−2.9 dB); Bode: −40 dB/dec above fc, −3 dB at ≈ 1.0 kHz·(Q=0.5 ⇒ −3 dB at 0.644·fc = 1.02 kHz — so nearly exactly at the stimulus!). Phase −90° at fc.
- **V:** C1→100n (10:1) ⇒ Q ↑ peaking; verify Bode peak · R→1k ⇒ fc 15.9 kHz (T pass: needs auto-dt).
- **Trap:** stimulus sits at −3 dB; small model differences show — good sensitivity test for M4.

### 34. Active Band-Pass — 10k/10n pairs ⇒ f0 ≈ 1591 Hz
- **N:** peak near 1.59 kHz; at 1 kHz below peak; read Bode for gain/Q and record as baseline.
- **V:** f→f0 ⇒ max · f→100 Hz / 20 kHz ⇒ −20 dB/dec skirts.

### 35. Twin-T Notch — R=26525×2, R/2=13262, C=100n×3 ⇒ f = 1/(2πRC) = 60.0 Hz, 60 Hz stimulus
- **N:** output ≈ 0 (> 30 dB notch ideal); measure residual.
- **V:** f→30 / 120 Hz ⇒ passes ≈ 1 Vpk · R/2→13k (mismatch 2 %) ⇒ notch depth drops to ~ −25 dB · C→110n on one ⇒ notch shifts.
- **M3:** cap ESR fills the notch — measure depth M0 vs M3.

### 36. Wien Bridge Oscillator — R=10k, C=10n ⇒ f = 1591.5 Hz, gain 1+22k/10k = 3.2, 0.5 V/50 µs start-up pulse in R2's ground leg
- **N:** grows ≈6.7 %/cycle from the kick, reaches the ±15 V rails after ≈30 ms, then runs rail-limited (no AGC) ⇒ flat-topped sine at ≈1.59 kHz; measure THD.
- **V:** Rf 22k→18k (gain 2.8) ⇒ decays to 0 · Rf→30k ⇒ square-ish · C→100n ⇒ 159 Hz · R→1k ⇒ 15.9 kHz · delete the pulse ⇒ never starts (ideal noiseless loop).
- **M4 / pending-diff focus:** swap to `COMP_OPAMP_REAL` ⇒ post-solve clamp path. Run 10 min (TEST_PLAN 2.17). Change vmax live.
- **Trap:** startup needs noise/asymmetry; if it never starts with ideal parts that's a model issue to note (real op-amp offset should start it).

### 37. RC Phase-Shift Oscillator (**new, uncommitted**) — pulse kick 1 V/0.1 ms, `OPAMP_REAL` gain 1e6 GBW 10 M rails 0–5 V, bias 2.5 V (10k/10k), Rf=40k, 3×(1k,10n), coupling 100n
- **N:** f = 1/(2π√6·RC) = 6.50 kHz; gain 40 ≥ 29 ⇒ grows to rail limits (0–5 V) ⇒ expect clipped sine centred on 2.5 V. Autostart flag fires once.
- **V:** Rf→25k ⇒ dies out · Rf→29k ⇒ marginal · C→100n ⇒ 650 Hz · bias divider 10k/20k ⇒ centre 1.67 V ⇒ asymmetric clipping · rails→±12 ⇒ verify clamp uses new values live · delete pulse source ⇒ does it still start?
- **Load pass extra:** it was hand-positioned from `debug_circuit.json` — check overlaps carefully; stderr must not flood with `[CLAMP]`/`[DC ANALYSIS]`.

---

## Transistor circuits (BJT `bf=100`, `ideal=true` by default ⇒ M2 flips to Gummel-Poon)

### 38. Common Emitter — 12 V, 47k/10k bias, Rc 2.2k, Re 1k, 10µ in/out, 0.1 Vpk in
- **N (bias):** Vb = 12·10/57 = 2.105 V; Ve = 1.40; Ie ≈ 1.40 mA; Vc = 12 − 1.40·2.2 = 8.9 V.
  **Gain:** Re unbypassed ⇒ Av ≈ −Rc/(Re+re) = −2.2k/1018 ≈ −2.2 ⇒ 0.22 Vpk out. If the template has an emitter bypass cap ⇒ ≈ −Rc/re ≈ −120 (clips). Read the schematic and pin the expectation.
- **V:** amp→1 V ⇒ clipping asymmetric · bf→300 ⇒ bias shifts slightly (Vb loaded less), gain ≈ same · Rc→10k ⇒ Vc < Ve ⇒ saturation, output collapses · Re→0 ⇒ thermal-runaway-ish bias; gain ≈ −Rc/re, clips.
- **M2:** VAF=100 ⇒ gain ≈ 2 % lower; `ise/isc` leakage.
- **T:** coupling caps 10µ with 47k‖10k ≈ 8.2k ⇒ input corner ≈ 2 Hz ⇒ settle time ~0.5 s — verify DC op-point pre-charges caps (no 0.5 s startup wobble) or document.

### 39. Common Source — 12 V, NMOS vth 1.5 kp 0.01, gate divider 1M/330k (Vg = 2.98 V), Rd 2.2k, Rs 470, AC 0.1 Vpk via 10µ
- **N (measured):** Vg 2.98, Vs 1.25, Vd 6.16 ⇒ Id = 2.65 mA, Vov = 0.23 V (model uses Id = ½·kp·(W/L)·Vov²). Gain ≈ −gm·Rd/(1+gm·Rs).
- **V:** vth→0.5 · kp→0.001 · Rs→0 · offset→3 V (if it reaches the gate).
- **M2:** λ=0.04 ⇒ output R 1/(λId).

### 40. Common Drain (source follower) — NMOS vth 1.5 kp 0.02, gate divider 1M/1M (Vg = 6 V), Rs 1k, 1 Vpk via 10µ
- **N (measured):** Vg 6.00, Vs 4.29 ⇒ Id 4.3 mA; gain ≈ gm·Rs/(1+gm·Rs) ≈ 0.9, no inversion.
- **V:** amp→5 V ⇒ cutoff clipping on negative side · Rs→100.

### 41. Multistage (2× CE 4.7k/1k, 47k/10k) — 10 mVpk in
- **N:** per stage Vb 2.105, Ie 1.4 mA, Vc = 12 − 6.6 = 5.4 V; Av per stage ≈ −4.7k/1018 ≈ −4.6 (unbypassed) ⇒ total ≈ +21 ⇒ 0.21 Vpk, 0° phase (two inversions).
- **V:** amp→100 mV ⇒ 2.1 Vpk ok · amp→1 V ⇒ stage 2 clips · interstage cap 10µ→10n ⇒ HPF corner ≈ 1/(2π·10n·(4.7k‖8.2k)) ≈ 5.3 kHz ⇒ 1 kHz attenuated ~5×.

### 42. Differential Pair — 12 V, Rc 4.7k×2, tail 10k to ground, inputs 50 mVpk anti-phase **DC-biased at 6 V** through 1k base resistors
- **N (measured):** Vb 6.00, Ve 5.38 ⇒ Itail 0.54 mA, Ic 0.27 mA each, Vc 10.75 V. Ad ≈ Rc/(2·re) = 4.7k/(2·96) ≈ 24 ⇒ ≈1.2 Vpk differential output.
- **V:** common-mode test (both sources same phase) ⇒ output ≈ 0 · mismatch Rc 4.7k/5.6k ⇒ offset · tail→1k.

### 43. Current Mirror — 12 V, Rref 10k, 2 NPN, Rload 1k
- **N:** Iref = (12−0.7)/10k = 1.13 mA (ideal β) ⇒ Iout = Iref·β/(β+2) = 1.108 mA; V_load = 1.11 V; Vc2 = 10.9 V.
- **V:** Rload→10k ⇒ still 1.1 mA (compliance ok) · Rload→15k ⇒ needs 16.6 V ⇒ saturates, Iout drops · bf→10 ⇒ Iout = 0.94 mA (17 % error — nice check of β/(β+2)) · Rref→1k ⇒ 11.3 mA.
- **M2:** VAF=100 ⇒ Iout rises with Vce2 (Early): Rload 1k vs 9k should differ by ≈ 8 %.

### 44. Push-Pull — ±12 V (VEE source value −12), NPN + PNP (rotated 180, emitters joined), 5 Vpk in, 100 Ω load
- **N:** crossover dead-band ±0.7 V ⇒ output ≈ 4.3 Vpk with flat notch at zero; FFT shows odd harmonics.
- **V:** amp→0.5 ⇒ output ≈ 0 (all in dead-band) · amp→13 ⇒ clips at ≈ 11.3 · load→8 Ω ⇒ 0.54 A, check β-limited base drive (ideal source drives base directly so no limit) · add bias diodes (2×D between bases + resistors) ⇒ notch disappears.
- **Trap:** ideal AC source driving two bases directly — base current unlimited; check for absurd currents in status bar.

### 45. CMOS Inverter — 5 V, PMOS vth −1 kp 50µ, NMOS vth 1 kp 110µ, 100 pF load, square 0–5 V 1 kHz
- **N:** inverted square; switching threshold where currents match: solve ½·110µ(Vin−1)² = ½·50µ(4−Vin)² ⇒ Vin ≈ 2.19 V. Rise/fall ≈ C·ΔV/I with I ≈ ½·50µ·9 = 225 µA ⇒ t ≈ 100p·5/225µ ≈ 2.2 µs (fall faster: 495 µA ⇒ 1 µs).
- **V:** drive with triangle 0–5 V 100 Hz ⇒ transfer curve on X-Y mode, threshold 2.19 V · load→10 nF ⇒ 220 µs edges, visible at 1 kHz · kp equal ⇒ threshold 2.5 · Vdd→3 V.
- **T:** edge time 1–2 µs vs dt: at dt=10 µs edges vanish (expected) — key time-base sensitivity case.
- **M2:** λ ⇒ slight slope on plateaus.

### 46. Constant Current Source — 12 V, 10k/2.2k, NPN, Re 470, load 1k
- **N:** Vb = 12·2.2/12.2 = 2.164; Ve = 1.464; I = 3.11 mA; V_load = 3.11 V; Vce = 12 − 3.11 − 1.46 = 7.4 V.
- **V:** load 1k→2k ⇒ I unchanged 3.11 mA (Vload 6.2) · load→3.5k ⇒ needs 10.9 V > available ⇒ saturates ⇒ I drops · Re→100 ⇒ 14.6 mA · bf→20 ⇒ base current loads divider (Ib = 0.73 mA vs divider 1 mA) ⇒ I drops noticeably (ideal-vs-real β sensitivity).

---

## Misc

### 47. Clamper (DC restorer) — 5 Vpk 1 kHz, C 1µ, D (Is=1e-9), R 100k
- **N:** τ = 0.1 s ≫ 1 ms ⇒ output shifted to ≈ −0.7…+9.3 V (positive clamper) after ~2 cycles.
- **V:** R→1k ⇒ τ = 1 ms ≈ period ⇒ clamp sags, tilt visible · C→1n ⇒ τ 0.1 ms ⇒ barely clamps · flip diode ⇒ negative clamper · f→10 Hz ⇒ τ/period = 1 ⇒ tilt.
- **M2:** ideal diode (fixed Vf) vs real: offset differs by the Is-dependent Vf.
- **T:** settling takes ≈ 3 cycles; single-shot trigger at t=0 should capture the ramp.

---

## Added 2026-08-24 (18 templates: #48–#65)

Every block below carries the **demo contract** (`template_demo[]` DemoKind + f_char checked by
`--demo-test`), the **auto-probe** (`template_output[]`) with the scope presets
(`template_time_div[]` / `template_volt_div[]`), and the **oracle** number from
`tools/template_smoke.c` `probe_cases[]` (tolerance and sample time in brackets). Geometry:
all 18 are clean under `--geom-test` (0 diagonal, 0 crossings, 0 wires through bodies) —
the WARN list above is unchanged. Power-system oracles come from `docs/RESEARCH_TEXAS_GRID.md`
(ERCOT/CREZ 345 kV, 138 kV, 12.47 kV feeder) and `docs/RESEARCH_AEP_PC.md`.

## Passive filters & diode circuits (added)

### 48. RC Band-Pass — 1 Vpk sweep 100 Hz–20 kHz, C1=200n, R1=1k (HP fc1 = 796 Hz), R2=10k, C2=5n (LP fc2 = 3.18 kHz)
- **Demo:** `DEMO_BANDPASS`, f_char 1600 Hz. Probe: C2 (output). Presets 200 µs/div, 0.5 V/div.
- **N:** peak near √(fc1·fc2) = 1.59 kHz; |H| ≈ 0.79 there (the 10k/1k stage separation costs the 1/(1+R1/R2) loading). Oracle: **0.79 Vpk** at 1.6 kHz (±15 %, sampled 6 ms).
- **V:** C1→2µ ⇒ fc1 80 Hz, peak flattens to ~0.9 across 100 Hz–3 kHz · C2→50n ⇒ fc2 318 Hz < fc1 ⇒ peak drops to ~0.2 (overlapping skirts) · R2→1k ⇒ HP stage loaded 2:1, peak ≈ 0.45 · disable the sweep and set f = 796 / 1590 / 3180 Hz ⇒ −3 dB / peak / −3 dB.
- **M:** M3 cap ESR negligible; set C2 ESR = 1k ⇒ HF floor ≈ 1k/11k.
- **T:** `Trk` steps time/div with the sweep; aliasing expected past 10 kHz at dt 10 µs.

### 49. LC Low-Pass — 1 Vpk sweep 100 Hz–20 kHz, L=10m series, C=1µ shunt, R=100 load ⇒ f0 = 1591.5 Hz, Q = R√(C/L) = 1
- **Demo:** `DEMO_LOWPASS`, f_char 1591.5 Hz. Probe: C (output). Presets 200 µs/div, 0.5 V/div.
- **N:** 2nd order: |H(1 kHz)| = 1/√((1−0.395)² + 0.628²) = 1.15 (slight peak below f0); −40 dB/dec above. Oracle: **1.15 Vpk** at 1 kHz (±15 %, 8 ms).
- **V:** R→1k ⇒ Q = 10, resonant peak ≈ 10 Vpk at f0 (scope 2 V/div) · R→10 ⇒ Q 0.1, over-damped, looks first-order · L→100m ⇒ f0 503 Hz · C→100n ⇒ f0 5.03 kHz.
- **M:** M1 inductor DCR 0.1 Ω + cap ESR reduce the Q=10 peak to ~9 — visible; M0 ideal at R→1k with sweep parked on f0 must not grow unbounded.
- **Trap:** ideal L in series with ideal source at t=0 with source phase 90° ⇒ step into L; must not spike.

### 50. Zener Clipper — 10 Vpk 1 kHz, amplitude sweep 1–10 V, R=1k, 2× Zener 5.1 V back-to-back
- **Demo:** `DEMO_LIMITER`, f_char 1000 Hz (output stops growing once the input passes the clamp). Probe: node between R and the zener pair (`COMP_RESISTOR` 0, terminal 1). Presets 50 ms/div, 5 V/div. No `probe_cases[]` oracle (checked by the limiter contract).
- **N:** clamp at ±(Vz + Vf) = ±5.8 V; below 5.8 Vpk the output follows the input, at 10 Vpk the tops flatten and the zener current is (10−5.8)/1k = 4.2 mA.
- **V:** Vz→3.3 ⇒ clamp ±4.0 · remove one zener (short it) ⇒ asymmetric: +5.1 / −0.7 · R→100 ⇒ 42 mA, Rz·I visible slope on the flat top · R→100k ⇒ clamp still ±5.8 but the source sees almost no load.
- **M:** M2 real zener: knee is soft (smooth breakdown model) so the corner rounds; ideal: hard corner. Compare at 6–7 Vpk where the difference is largest.

### 51. Voltage Doubler — 5 Vpk 1 kHz, amplitude sweep 1–5 V, D1/D2, C1=C2=1µ, R load 100k
- **Demo:** `DEMO_ENVELOPE`, f_char 1000 Hz. Probe: source (CH1) and C2 (CH2). Presets 50 ms/div, 2 V/div.
- **N:** Vout = 2·Vpk − 2·0.7. Oracle: **7.4 V DC** at t = 1.0 s (±15 %) where the sweep is at A ≈ 4.4 V.
- **V:** disable the sweep, A = 5 ⇒ 8.6 V · R→1k ⇒ heavy load: ripple I/(fC) = 8.6m/(1k·1µ) ≈ 8 V, output collapses to ~3 V · C→10µ ⇒ ripple 10× smaller, slower rise (τ = RC = 1 s) · add a third D/C stage ⇒ 3·Vpk − 2.1 (Cockcroft-Walton).
- **M:** M2 real diode: Vf ≈ 0.55 at these µA currents ⇒ output ≈ 0.3 V higher than ideal.
- **T:** rise time ≈ 5·RC = 0.5 s — at 50 ms/div you see the charge-up staircase.

### 52. Relaxation Osc — ideal op-amp ±15 V, R=10k, C=100n, R1=R2=10k (β = 0.5), 0.1 V/20 µs start-up pulse via 100k
- **Demo:** `DEMO_OSC`, f_char 455 Hz (also in `--osc-test` at 40 ms window). Probe: op-amp OUT. Presets 1 ms/div, 5 V/div.
- **N:** f = 1/(2RC·ln((1+β)/(1−β))) = 1/(2·1 ms·ln 3) = **455 Hz**, square ±15 V; the C node is an exponential "triangle" between ±7.5 V.
- **V:** R→100k ⇒ 45.5 Hz · C→10n ⇒ 4.55 kHz (dt auto should follow) · R2→1k (β = 0.09) ⇒ f rises to 2.7 kHz and the triangle shrinks to ±1.4 V · R1→1k (β = 0.91) ⇒ 164 Hz.
- **M:** M4 real op-amp: slew rate rounds the edges, rails drop to ±14; f changes a few %. M0 ideal: exact.
- **Trap:** without the 100k kick an ideal op-amp sits at the metastable 0 V point — verify the pulse source restarts the oscillation after Reset.

### 53. HW Rect + Cap — 10 Vpk 60 Hz, amplitude sweep 2–10 V, D, C=100µ, R=1k
- **Demo:** `DEMO_ENVELOPE`, f_char 60 Hz. Probe: C (output). Presets 50 ms/div, 5 V/div.
- **N:** Vdc ≈ Vpk − 0.7 − ripple/2, ripple = I/(fC) = 9.3m/(60·100µ) = 1.55 V. Oracle: **8.0 V DC** at t = 1.0 s (±15 %) late in the sweep.
- **V:** C→10µ ⇒ ripple 15 V ⇒ output is nearly the raw half-wave · R→100 ⇒ ripple 15 V at full amplitude · C→1000µ ⇒ ripple 0.15 V · f→50 Hz ⇒ ripple ×1.2.
- **M:** M3 electrolytic ESR: the diode's current pulse produces a small step at each peak.
- **T:** at 50 ms/div the sawtooth is visible; at 5 ms/div count 60 Hz (not 120 Hz — half-wave).

---

## Power systems (added; 60 Hz, single-phase equivalents, phase-to-neutral peaks)

Source values are 60 Hz phase-to-neutral peaks: 345 kV → 281.7 kVpk, 138 kV → 112.7 kVpk,
12.47 kV → 10.18 kVpk, 18 kV → 14.7 kVpk. Lines are `COMP_TLINE` (length_mi × R/mi, X/mi,
B µS/mi; model 0 = R, 1 = R-L, 2 = nominal π). Transformers are ideal (V ratio N, current 1/N,
reflected). Load buses are probed on the load resistor (`COMP_RESISTOR` 0, terminal 0).

### 54. 345 kV Line — 281.7 kVpk, 100 mi twin Drake (R 0.06 Ω/mi, X 0.55 Ω/mi ⇒ 6 Ω + 145.9 mH), load 198.4 Ω (600 MW 3-φ)
- **Demo:** `DEMO_WAVEFORM`, 60 Hz. Probe: both ends. Presets 5 ms/div, 100 kV/div.
- **N:** I = 941 A rms; load 186.7 kV rms = **264 kVpk** (−6.3 %, mostly I·X, lagging). Oracle 264.0e3 (±5 %, 60 ms).
- **V:** length→200 mi ⇒ drop ~13 % · length→0.001 mi ⇒ load = source · model→0 (R only) ⇒ 0.03 % drop, no phase lag · model→2 (π) ⇒ +0.5 % charging rise · load→99 Ω (1200 MW) ⇒ ~13 % drop; load→10 MΩ ⇒ open line, no drop (Ferranti only with π model).
- **M:** all ideal already; the line's R is the only loss. Add an ideal 0 Ω load ⇒ fault current 281.7k/|6 + j55| = 5.1 kA pk, must stay finite.
- **T:** dt auto picks ~100 µs; 5 ms/div shows 1.2 cycles — set 20 ms/div for the phase-lag comparison.

### 55. 138 kV Line + VAR — 112.7 kVpk, 30 mi single Drake (3.9 Ω + 57.3 mH), load 171.5 Ω + 0.22 H (90 MW, pf 0.9 lag), SW → 6.1 µF cap bank
- **Demo:** `DEMO_WAVEFORM`, 60 Hz. Probe: source and load bus. Presets 5 ms/div, 50 kV/div.
- **N:** switch open: 74.3 kV rms = **105 kVpk** (−6.7 %). Oracle 105.0e3 (±6 %, 60 ms). Switch closed: bus recovers to ~78 kV rms (110 kVpk), phase lag shrinks.
- **V:** **toggle SW while running** — amplitude steps up within one cycle, no transient blow-up · cap bank→12 µF ⇒ over-compensated, bus above 80 kV (leading) · load L→0 (unity pf) ⇒ only 3 % drop · length→60 mi ⇒ −13 % open, cap bank recovers ~7 points.
- **M:** ideal switch closing an ideal C onto a bus with a series L: expect a damped ring at the cap/line resonance (√ of 57 mH·6.1 µF ⇒ 270 Hz) — plausible, not NaN.

### 56. 12.47 kV Feeder — 10.18 kVpk, 5 mi 1/0 ACSR (1.53 Ω + 8.22 mH), load 51.84 Ω (1 MW/phase)
- **Demo:** `DEMO_WAVEFORM`, 60 Hz. Probe: substation and feeder end. Presets 5 ms/div, 5 kV/div.
- **N:** I = 134.5 A; end 6,973 V rms = **9.86 kVpk** (−3.2 %). Oracle 9.86e3 (±4 %, 60 ms). Inside ANSI C84.1 ±5 %.
- **V:** load→26 Ω (2 MW) ⇒ −6.4 %, out of band · length→10 mi ⇒ −6.3 % · add a 2nd load resistor mid-line (rebuild as two 2.5 mi lines) ⇒ two-step profile · model→0 ⇒ 2.9 % (R dominates on a distribution feeder, unlike #54).
- **M:** n/a (ideal passives).

### 57. Pole Xfmr 120/240 — 7.2 kV feeder phase (10.18 kVpk), ideal xfmr N = 1/30, 240 V service, load 11.5 Ω (5 kW)
- **Demo:** `DEMO_WAVEFORM`, 60 Hz. Probe: 7.2 kV side (CH1, 5 kV/div manually) and 240 V side (CH2). Presets 5 ms/div, 100 V/div.
- **N:** 240 V rms = **339.4 Vpk**; 20.8 A rms on the house side, 0.69 A on the 7.2 kV side (ideal transformer: reflected current = I·N; the current view should show the 30:1 density change). Oracle 339.4 (±4 %, 60 ms).
- **V:** N→1/60 ⇒ 120 V · load→1.15 Ω (50 kW, 2× the can's rating) ⇒ still 240 V (ideal xfmr, no leakage) — document that sag needs a feeder in front (see #59) · N→30 (reversed) ⇒ 216 kV: scope must autoset to 100 kV/div, no overflow · load→open (10 MΩ) ⇒ 240 V, primary current ≈ 0.
- **M:** ideal transformer only. The realistic-transformer knobs (leakage) are gone — note in the block if they return.

### 58. Generator + GSU — 18 kV machine (14.7 kVpk), X'' 0.15 pu on 700 MVA (0.184 mH), GSU N = 19.17, 345 kV bus, load 198.4 Ω (600 MW)
- **Demo:** `DEMO_WAVEFORM`, 60 Hz. Probe: 18 kV terminals (CH1) and 345 kV bus (CH2) — 19× scale change. Presets 5 ms/div, 100 kV/div.
- **N:** referred X'' = 0.184 mH·19.17² ⇒ 25 Ω at 345 kV; at unity pf the bus is 281.7k·198.4/|198.4 + j25| = **279.4 kVpk** (−0.8 %). Oracle 279.4e3 (±4 %, 60 ms).
- **V:** load→99 Ω ⇒ −3 % · make the load lagging (add 0.5 H in series) ⇒ drop grows (the I·X of the machine now aligns with V) · X''→0.5 pu (0.61 mH) ⇒ −8 % · N→1 ⇒ 14.7 kVpk bus, 200× the current.
- **Trap:** ideal source + ideal L + ideal transformer: DC op point must not leave a current in the 0.184 mH.

### 59. Grid: 18 kV to 240 V — gen 18 kV → GSU 19.17 → 100 mi 345 kV → auto 345/138 (N 0.4) → 30 mi 138 kV → 138/12.47 (N 0.0903) → 5 mi feeder → pole xfmr (1/30) → house 11.5 Ω
- **Demo:** `DEMO_WAVEFORM`, 60 Hz. Probe: the house. Presets 5 ms/div, 100 V/div. Also probe every bus: 14.7 kVpk, 282, 113, 10.2 kVpk, 339 Vpk left to right.
- **N:** one house does not load the lines: house = 239 V rms = **339.4 Vpk** (−0.4 %). Oracle 339.4 (±4 %, 60 ms).
- **V:** scale the house to a town: load→11.5 mΩ (5 MW) ⇒ the 12.47 kV feeder and 138 kV line sag several % and the house sees ~225 V · scale further to 0.115 mΩ (500 MW) ⇒ the 345 kV drop of #54 appears at the house (~5 %) · set the 345 kV line model→2 ⇒ +0.5 % Ferranti rise propagates to the house · edit any length live ⇒ house amplitude steps.
- **T:** 7 transformers/lines in one loop; dt auto ~100 µs. Watch for the solver's condition number: 18 kV and 240 V nodes in one matrix (10⁵ dynamic range in V, 10⁴ in Ω) — any drift in the 240 V node is a scaling bug.

### 60. Ferranti (open line) — 281.7 kVpk, 200 mi 345 kV as π: 12 Ω + 291.8 mH, 2.12 µF each end, open end (10 MΩ), SW → 3.54 H shunt reactor
- **Demo:** `DEMO_WAVEFORM`, 60 Hz. Probe: both ends — far end is HIGHER than the source. Presets 5 ms/div, 100 kV/div.
- **N:** receiving end 1/(1 − ω²LC) with C = 2.12 µF, L = 291.8 mH ⇒ +9.9 % = **309.6 kVpk**. Oracle 309.6e3 (±5 %, 80 ms). Switch closed: the 3.54 H reactor (X = 1.33 kΩ) absorbs the far-end charging VARs ⇒ rise cancels (≈ 282 kVpk).
- **V:** **toggle SW while running** — rise collapses within a cycle; no ring-up · length→400 mi ⇒ +50 % (ω²LC → 0.33) — a real line this long is compensated · reactor→1 H ⇒ over-compensated, far end below the source · model→1 (R-L) ⇒ no C, rise vanishes (this is the point of the ladder, #64) · load the far end with 198 Ω ⇒ the rise turns into the −13 % drop.
- **Trap:** the switch closes an ideal 3.54 H across a charged 2.12 µF: L-C resonance at 58 Hz ≈ line frequency — a slow beat is expected, divergence is not.

### 64. Line Model Ladder — 112.7 kVpk source, three 30 mi 138 kV lines (0.13 Ω/mi, 0.72 Ω/mi, 6 µS/mi) into equal 90 MW loads; row 1 model 0 (R), row 2 model 1 (R-L), row 3 model 2 (π)
- **Demo:** `DEMO_WAVEFORM`, 60 Hz. Probe: row 2 load (`COMP_RESISTOR` 1). Presets 5 ms/div, 50 kV/div.
- **N:** row 1 (R only): 112.7·211.6/215.5 = **110.7 kVpk** · row 2 (R-L): **110.1 kVpk** (77.84 kV rms, oracle B in RESEARCH_TEXAS_GRID) · row 3 (π): **110.5 kVpk** (R-L plus a little charging rise). Oracles ±3 %, 60 ms; three `probe_cases[]` entries (resistor 0/1/2).
- **V:** click a line: length→100 mi ⇒ all three rows drop, row 3 rises relative to row 2 · X/mi→0 on row 2 ⇒ equals row 1 · B→60 µS/mi on row 3 ⇒ Ferranti visible even loaded · model→2 on row 1 ⇒ identical to row 3.
- **M:** n/a. **T:** all three loads share a source — the rows are independent (no coupling), verify by opening one load (10 MΩ).

### 65. Line Drop Basics — 12 V DC, wire R = 1 Ω, load 10 Ω
- **Demo:** `DEMO_DC`. Probe: load (`COMP_RESISTOR` 1). Presets 1 ms/div, 5 V/div.
- **N:** I = 12/11 = 1.09 A; load **10.909 V**; wire burns 1.19 W. Oracle 10.909 (±2 %, 5 ms).
- **V:** wire→2 Ω (double length) ⇒ 10.0 V · wire→0 ⇒ 12 V (zero-ohm resistor must not break the solve) · load→1 Ω ⇒ 6 V, wire burns 36 W · V→0 ⇒ 0 V.
- **M:** M1 source Rint adds to the wire; the wattmeter/ammeter reading must agree with V/R.

---

## Tesla coils (added; spark gap, toroid, coupled T-model)

Common to #61–#63 (`place_tesla`): NST = 170 Vpk 60 Hz through 10 Ω, ideal xfmr N = 75 ⇒ 12.75 kVpk
(9 kV rms), 56 kΩ referred (τ = 1.4 ms into 25 nF). Primary gap `COMP_SPARK_GAP` 3.2 mm ⇒ breakdown
3 kV/mm × 3.2 = 9.6 kV, r_on 1 Ω, hold 20 A, quench 1 µs. L1 = 29 µH, L2 = 30 mH, k = 0.2, T-model
(L1(1−k), k·L1, ideal 1:√(L2/L1) = 32, L2(1−k)), 2 Ω primary loss, 50 Ω secondary loss, 10 pF
secondary self-C, `COMP_TOROID` D×d inches (Bert Pool: C = (1.2781 − d/D)·2.8·√(π(D−d)d/4) pF),
streamer rod gap r_on 200 kΩ, hold 50 mA. Presets 20 µs/div, 100 kV/div. `DEMO_OSC` at the
secondary frequency; `--tesla-test` runs 20 ms at 100 ns and counts gap firings, streamer firings,
toroid peak and the ring frequency in the 60 µs after the first firing (±20 %).

### 61. Tesla Coil — C1 = 25 nF, toroid 4×13 in (14.5 pF), rod gap 40 mm
- **N:** f1 = 1/(2π√(29µ·25n)) = **186 kHz**; secondary 30 mH with 24.5 pF ⇒ 186 kHz (tuned). E = ½·25n·9.6k² = 1.15 J per bang; toroid ≥ **115 kV** (tesla_test vtop_min), streamer fires (≥1), gap fires ≥ 2 in 20 ms (every 8.3 ms half-cycle of the NST).
- **V:** gap→2 mm ⇒ 6 kV breakdown ⇒ bangs earlier in the NST cycle, more of them, less energy each (0.45 J) ⇒ lower toroid peak · gap→5 mm (15 kV > 12.75 kVpk) ⇒ never fires, C1 just follows the NST · C1→38n ⇒ primary at 152 kHz, detuned from the 186 kHz secondary (see #63 logic) · k→0.05 ⇒ slow energy transfer, many more ring cycles before the peak · toroid D/d→24×8 ⇒ this becomes #63.
- **M:** ideal everything except the 2 Ω / 50 Ω losses. quench_time→100 µs ⇒ the gap stays on through the whole burst (no "quench"), energy sloshes primary↔secondary with a beat.
- **T:** dt must be ≤ 100 ns (186 kHz ⇒ 54 samples/cycle); at dt 1 µs the ring aliases and the peak reads low. 20 µs/div shows one burst; 5 ms/div shows the 8.3 ms firing cadence.

### 62. Tesla Coil (big top) — C1 = 38 nF, toroid 8×24 in (26.5 pF), rod gap 45 mm
- **N:** secondary 30 mH with 36.5 pF ⇒ **152 kHz**; primary retuned 29 µH·38 nF ⇒ 152 kHz. E = 1.75 J per bang; toroid ≥ **130 kV** (vtop_min), streamer jumps 45 mm (135 kV) ≥ 1.
- **V:** edit the toroid D/d live and watch C and the ring frequency move · rod gap→60 mm (180 kV) ⇒ streamer never fires, toroid peak rises slightly (no streamer load) · C1→25n ⇒ detuned upward to 186 kHz.
- **Trap:** the streamer gap's 200 kΩ r_on across 26.5 pF: τ = 5 µs — a firing must decay the toroid, not instantly short it.

### 63. Tesla Coil (detuned) — C1 = 18 nF, toroid 8×24 in, rod gap 40 mm
- **N:** primary 29 µH·18 nF ⇒ **220 kHz**, secondary 152 kHz (45 % apart). Energy sloshes back; toroid peak must be **< 75 % of #62** (tesla_test pass rule) and the 40 mm rod (120 kV) never fires (rod_min 0). The ring frequency measured on the toroid is still ~152 kHz (the secondary's own resonance) — the test expects 152e3.
- **V:** fix it: C1→38n ⇒ becomes #62 · or toroid→4×13 in ⇒ secondary 186 kHz, still detuned from 220 kHz · C1→10n ⇒ 295 kHz, even worse · the sweep-free way to see tuning: step C1 18→25→30→38 nF while running and watch the envelope grow.
- **T:** as #61.

---

## Protection & control (added; AEP-style practice, `docs/RESEARCH_AEP_PC.md` §5.1–§5.8, 7 templates: #66–#72)

Status when this batch landed: 72/72 templates, 72/72 `--demo-test`, 66/66 `--probe-test`, 72/72 `--flow-test`,
50/72 `--geom-test` clean (all seven below are clean), `--param-test` all OK (now also §4b analog
switch as a fault switch, r_on 0.01 … 1e6 Ω under a 0/5 V pulse control, and §4c transformer as a
CT with N = 120 / 400 / 2875 into a 1 Ω burden), `--tesla-test` 3/3, layout-test 0 failures.

Common building blocks (`src/circuits.c`, above `place_pc_overcurrent`):
- **Fault switch** `fault_switch()`: `COMP_ANALOG_SWITCH` (r_on 0.3 Ω, r_off 1 GΩ, v_on 2.5 V) whose
  CTL pin is driven by a `COMP_PULSE_SOURCE` 0 → 5 V with `delay` / `pulse_width` / `period` set per
  template. The fault repeats every period, so the demo runs by itself: pre-fault → fault → relay
  decision on one scope screen. The fault resistance is the series R above the switch plus r_on.
- **Peak-hold detector** `peak_hold(C, R)`: diode → C to ground, bleed R to ground. Held value ≈ Vpk − 0.7 V
  (ideal diode: Vpk), decays with τ = RC after the input drops. Hold τ must be **shorter than the
  demo window** (see the traps) — 10 µF/10 k (τ 100 ms) on 50/51, 2.2 µF/10 k (τ 22 ms) on 87 and 21.
- **Comparator** `comparator_with_ref(vref)`: `COMP_OPAMP` with `ideal = false`, gain 1e5, ±15 V rails,
  DC reference on the − input, detector on the + input, 100 k load to ground on the output so
  TRIP is a real probed node. Output = +15 V (trip) / −15 V (no trip).
- **Instrument transformers**: ideal `COMP_TRANSFORMER` — CT turns_ratio 120 (600:5) or 400 (2000:5)
  with one secondary end grounded and a 1 Ω / 3.35 Ω burden; VT turns_ratio 1/2875 (345 kV / 120 V).
  §4c of `--param-test` confirms secondary current = primary / N into 1 Ω within 3 %.
- Sources are phase-to-neutral peaks: 13.8 kV → 11.27 kVpk (7.97 kV rms), 345 kV → 281.4/281.7 kVpk
  (199 kV rms), 765 kV → 624.6 kVpk (441.7 kV rms). Logic high is 5 V (`COMP_PULSE_SOURCE` v_high).

**Traps discovered while building these (apply to any future template):**
- Component terminal nodes snap to a **10 px grid** and `circuit_find_or_create_node` merges nodes
  **within 10 px** (5 px radius each side): a wire corner routed 10 px from a terminal silently
  shorts to it. Keep routing corners ≥ 20 px from any terminal and from other corners (the 87
  secondary loop and the 21 VT loop were both rebuilt for this; logic gates were placed at y+35 /
  y+65 so their ±15 px pins land on the grid).
- `ideal = true` op-amps are a **virtual-short model** (the solver forces V+ = V−) and cannot be used
  open-loop as comparators — the output just floats to whatever satisfies the constraint. Use
  `ideal = false` with gain 1e5; the rails then give a clean ±15 V decision.
- **Hold time constants must be shorter than the demo window.** `--demo-test` for `DEMO_SWITCH`
  measures the output only over the second half of a 6/f_char run and needs a > 2 V swing; if
  τ_hold keeps TRIP high past the end of the run the contract fails even though the relay is
  correct. That is why f_char was set per template (below) and why 87/21 use τ = 22 ms.
- Behavioural logic gates (`COMP_AND_GATE` …) have **no terminal currents**: the current view shows
  nothing in/out of the gate, the timer R sees the gate output as an ideal 0/5 V source, and
  `--flow-test` KCL is checked only on the passive nodes. Do not put an ammeter on a gate pin.
- The demo harness forces a usable dt for pulse-only circuits (no AC source ⇒ auto-dt has no
  frequency to work from): if auto dt is 0, > run/200 or < run/100000 it uses run/1000. In the GUI
  set dt manually (≈ 100 µs) on 50BF if the auto pick looks wrong.

### 66. CT + 50/51 Overcurrent — 11.27 kVpk (7.97 kV rms) 60 Hz, load 13.3 Ω (600 A), CT 120:1 into 1 Ω, hold 10 µF/10 k (τ 100 ms), ref 8.0 V, fault R 5 Ω via analog switch 40–100 ms (period 200 ms)
- **Demonstrates:** an instantaneous overcurrent (50) element: CT secondary current through a burden gives a voltage proportional to line current, the peak-hold turns it into a DC level, the comparator trips above the pickup. The 51 (time) curve is just a longer RC on V_hold (§5.1: R_t 100 k, C_t 10 µF ⇒ t_trip = τ·ln(V_c/(V_c − 8)): 1.65 s at 900 A, 0.90 s at 1200 A, 0.34 s at 2400 A).
- **Demo:** `DEMO_SWITCH`, f_char 30 ⇒ run 6/30 = 200 ms; the harness measures the second half (100–200 ms), so it sees TRIP high at 100 ms (end of the fault) and the release when the hold decays through 8 V — f_char 30 was chosen precisely so the 200 ms run contains that drop. Probe: op-amp OUT (TRIP). Presets 10 ms/div, 5 V/div.
- **N:** normal I1 = 7970/13.3 = 599 A rms ⇒ I2 = 5.0 A ⇒ V_b = 5.0 V rms = **7.07 Vpk**; hold ≈ 6.4 V < 8 V ⇒ TRIP = −15 V. Pickup: V_hold ≥ 8 ⇒ V_b ≥ 8.7 Vpk ⇒ I1 ≥ (8.7/7.07)·600 = **738 A**. During the fault the burden swings well above 8.7 Vpk ⇒ TRIP = **+15 V**. Oracles: burden (`COMP_RESISTOR` 0, term 0) **7.07 Vpk** (±6 %, 39 ms, pre-fault); op-amp OUT **max 15.0 V** (±5 %, 80 ms, during the fault).
- **Note the fault current:** the builder's R_f is 5 Ω (+0.3 Ω r_on) in parallel with the 13.3 Ω load ⇒ I1 ≈ 599 + 1504 ≈ **2.1 kA rms** (burden ≈ 25 Vpk), not the 1200 A quoted in the on-canvas note / §5.1 (1200 A total would need R_f ≈ 13 Ω). Pickup either way; the hold then needs τ·ln(25/8) ≈ 110 ms after 100 ms to release. If the release ever lands past the demo window, raise R_f to 13 Ω (V_b 14 Vpk ⇒ release ≈ 56 ms after the fault clears).
- **V:** pulse `delay` 40 → 120 ms ⇒ TRIP moves with it; `pulse_width` 60 → 10 ms ⇒ TRIP still fires (hold catches one peak), release timing unchanged · `period` 200 → 1000 ms ⇒ one fault per second · R_f 5 → 13 → 60 Ω ⇒ 2.1 kA / 1.2 kA / 700 A (700 A is just below pickup: no trip — the sharpest demo of the 738 A setting) · ref 8.0 → 12 V ⇒ pickup 1.1 kA; 8.0 → 5 V ⇒ trips on normal load (V_hold 6.4 V) · CT ratio 120 → 400 ⇒ V_b 2.1 Vpk normal, 7.4 Vpk fault: nothing trips until ref ≈ 6 · hold R 10 k → 100 k ⇒ τ 1 s: TRIP latches through several fault periods (this is the 51 behaviour in the wrong place) · C 10 µF → 1 µF ⇒ τ 10 ms, V_hold ripples at 60 Hz and TRIP chatters near pickup.
- **M:** M2 real diode: hold ≈ Vpk − 0.7 (6.4 V) vs ideal Vpk (7.07 V) — the ideal diode brings the normal-load hold within 0.9 V of the 8 V pickup; do not lower the reference below 7.5 V with ideal diodes. M4 op-amp is already `ideal=false`; setting it `ideal=true` breaks the comparator (virtual short) — expected, see traps.
- **T:** 10 ms/div shows 200 ms = one fault period; at 1 ms/div the 60 Hz burden waveform and the diode charging spikes are visible; dt auto (~100 µs) is fine, dt 10 ms aliases the 60 Hz input and the hold reads low.

### 67. 87 Line Differential — 11.27 kVpk, Rs 1 Ω, two CTs 120:1 bracketing the zone, load 20 Ω (380 A), 1 Ω differential burden R_d, hold 2.2 µF/10 k (τ 22 ms), ref 1.0 V; internal fault 2 Ω at 100–160 ms, through fault 2 Ω beyond CT2 at 240–300 ms (period 400 ms)
- **Demonstrates:** a current-differential zone. The CT secondaries are wired in opposition (A = CT1·S1 + CT2·S2 → R_d, B = CT1·S2 + CT2·S1 → ground) so equal current at both ends circulates and R_d sees I1 − I2. Only a fault *inside* the zone unbalances them.
- **Demo:** `DEMO_SWITCH`, f_char 20 ⇒ run 300 ms; the harness window (150–300 ms) sees TRIP high after the internal fault (100–160 ms) and the release ≈ 22·ln(30/1) ≈ 75 ms later (~235 ms) — hence τ 22 ms and f_char 20. The through fault at 240–300 ms must leave TRIP low. Probe: op-amp OUT (TRIP). Presets 20 ms/div, 5 V/div.
- **N:** no fault: I = 7970/21 = 380 A ⇒ 3.16 A in both secondaries, V_d = 0 ⇒ TRIP −15 V. Internal fault: R_par = 2.3 ∥ 20 = 2.06 Ω, I1 = 7970/3.06 ≈ 2.6 kA, I2 ≈ 260 A ⇒ (I1 − I2)/120 ≈ 20 A rms ⇒ **≈ 30 Vpk on R_d** ≫ 1 V ⇒ TRIP +15 V. Oracle: R_d (`COMP_RESISTOR` 4, term 0) **30.3 Vpk** (±10 %, 150 ms — the research value with a 2 Ω bolted fault: (2828 − 257)/120 × 1 Ω × √2). Through fault: ≈ 2.6 kA flows through both CTs, V_d ≈ 0 — no trip.
- **V:** swap the two `delay` values (internal 240, through 100) ⇒ TRIP appears in the second half instead · R_fi 2 → 20 Ω (high-resistance internal fault) ⇒ V_d ≈ 4 Vpk, still trips; 2 → 200 Ω ⇒ V_d ≈ 0.4 Vpk < 1 V ⇒ **misses** (the sensitivity limit of a plain 87 without slope) · ref 1.0 → 0.1 V and CT2 ratio 120 → 110 (9 % mismatch) ⇒ V_d ≈ 0.4 Vpk on load, ≈ 3 Vpk on the through fault ⇒ false trip — this is why real 87s add a slope (I_op > 0.3·I_restraint) · hold τ 22 → 220 ms ⇒ TRIP stays high into the through fault (looks like a mis-operation, it is only the hold) · R_d 1 → 10 Ω ⇒ V_d ×10 (the CTs are ideal so the burden does not saturate them).
- **M:** all ideal apart from the diode. Ideal transformers have no magnetising branch, so CT saturation on the through fault (the classic 87 problem) cannot be shown — note it on the canvas if a magnetising L is ever added.
- **T:** 20 ms/div shows one 400 ms period; 2 ms/div on R_d shows the 60 Hz difference current during the internal fault and its absence during the through fault.

### 68. 21 Distance Zone 1 — 281.4 kVpk (199 kV rms), source j10 Ω (26.5 mH), 50 mi line as 20 mi + 30 mi R-L segments (0.06 + j0.60 Ω/mi ⇒ Z1 = 3 + j30 Ω), load 500 Ω, CT 400:1 into a 3.35 Ω replica, VT 1/2875, holds 2.2 µF/10 k (τ 22 ms); bolted faults at 40 % (100–160 ms) and 100 % (240–300 ms), period 400 ms
- **Demonstrates:** a zone-1 impedance element. Reach = 0.8·|Z1| = 24.1 Ω primary ⇒ 24.1·400/2875 = **3.35 Ω secondary**; the replica R converts I_sec into |I|·Z_set, the VT gives |V|; TRIP when |I·Z_set| > |V|, i.e. |Z_app| = V/I < reach. The comparator's + input is the |I·Z| hold, the − input is the |V| hold (no DC reference — this template does not use `comparator_with_ref`).
- **Demo:** `DEMO_SWITCH`, f_char 20 ⇒ run 300 ms, window 150–300 ms: TRIP high at the end of the 40 % fault (160 ms), released ≈ 22 ms·ln(107/54) ≈ 15 ms later; the 100 % fault starts at 240 ms and must not trip. Probe: op-amp OUT (TRIP). Presets 20 ms/div, 5 V/div.
- **N:** pre-fault: V_sec = 281.4k/2875 = **97.9 Vpk**; I = 199k/|500 + 3 + j40| ≈ 397 A ⇒ I_sec ≈ 1 A ⇒ |I·Z| ≈ 4.7 Vpk ⇒ no trip. 40 % fault (1.2 + j12 Ω plus source j10): I = 199k/|1.2 + j22| = 9.03 kA, V_relay = 108.9 kV ⇒ V_sec 37.9 V rms (53.6 Vpk), V_I = 22.6 A × 3.35 = 75.6 V rms (107 Vpk) ⇒ **trip**. 80 %: 48.98 V vs 48.9 V — the balance point. 100 %: I = 4.96 kA, V_sec 52.0 V, V_I 41.6 V ⇒ **no trip** (zone 2's job, with a 0.3 s timer and 1.25·Z1 reach = 5.24 Ω secondary). Oracles: VT secondary (`COMP_TRANSFORMER` 1, term 2) **97.9 Vpk** (±6 %, 39 ms); op-amp OUT **max 15.0 V** (±5 %, 150 ms).
- **V:** **move the fault by editing the segment lengths** (keep the sum 50 mi): seg1 20 → 40 mi puts the first fault at 80 % ⇒ marginal, TRIP may flicker (balance point); seg1 20 → 45 mi (90 %) ⇒ no trip on either fault · replica 3.35 → 4.2 Ω (reach 100 %) ⇒ the 100 % fault now trips too — overreach, which is what zone 1 must never do · CT ratio 400 → 200 ⇒ |I·Z| doubles ⇒ effective reach doubles (same overreach) · VT ratio 1/2875 → 1/1437 ⇒ |V| doubles ⇒ reach halves · add fault resistance: put 5 Ω in series with sw1 ⇒ Z_app gains a real part, the 40 % fault still trips; 30 Ω ⇒ |Z_app| ≈ 33 Ω > 24.1 ⇒ misses (resistive-fault underreach) · pulse `delay` on sw1 100 → 240 and sw2 240 → 100 ⇒ the order flips; the second half must then be quiet · hold τ 22 → 220 ms ⇒ the trip from the 40 % fault is still latched when the 100 % fault arrives (false "overreach"; only the hold).
- **M:** ideal L/transformers; line segments are model 1 (R-L, B = 0) so no charging current disturbs the relay. Set model 2 on seg2 ⇒ ~0.2 % change, invisible.
- **T:** 20 ms/div; dt auto (~100 µs). The VT-side hold is routed below-left and its 60 Hz ripple is ~10 % at τ 22 ms — the comparator margin at 40 % (107 vs 54 Vpk) is far larger than the ripple.

### 69. 50BF Breaker Failure — TRIP pulse 5 V, delay 50 ms, width 300 ms, period 600 ms; 50BF current-present pulse identical; START = AND(TRIP, 50BF) → 10 k / 15 µF (τ 150 ms) → comparator ref 3.16 V (= 0.632 × 5 V) → BFT = AND(timer, 50BF), 100 k load
- **Demonstrates:** the breaker-failure timing chain (§5.8): a trip must make the current vanish within ~5 cycles; if TRIP AND current-present persists for a timer interval, BFT trips the adjacent breakers. The research write-up uses 12 V logic / 7.58 V; the builder uses the 5 V pulse sources and scales the reference to 0.632 × 5 = 3.16 V so the timer still expires at exactly one τ.
- **Demo:** `DEMO_SWITCH`, f_char 5 ⇒ run 1.2 s, window 0.6–1.2 s sees the second BFT pulse (800–950 ms); f_char 5 was chosen so a full 600 ms period plus the next pulse fit the run. Probe: AND gate 1 OUT (BFT). Presets 20 ms/div, 2 V/div. This is the only pulse-only template: the demo harness forces dt = run/1000 (auto-dt has no AC source to key on).
- **N:** stuck breaker (current pulse stays on): START at 50 ms, C reaches 3.16 V at 50 + 150 = **200 ms**, BFT high 200–350 ms (until the pulses end), repeats at 800–950 ms. Oracle: AND gate 1 OUT (`COMP_AND_GATE` 1, term 2) **max 5.0 V** (±5 %, 0.30 s). Healthy breaker: set the 50BF `pulse_width` 300 → **83 ms** (5 cycles): START drops at 133 ms, C only reaches 5·(1 − e^(−0.083/0.15)) = **2.13 V** < 3.16 ⇒ no BFT (§5.8 quotes 5.1 V vs 7.58 V on 12 V logic — same 42 %).
- **V:** 50BF width 300 → 83 → 120 → 150 ms ⇒ no BFT / no BFT (2.75 V) / BFT (3.16 V at 200 ms, marginal one-sample pulse) — the margin around 5 cycles · R 10 k → 5 k ⇒ τ 75 ms ⇒ BFT at 125 ms (would misoperate on a healthy 83 ms breaker) · C 15 µF → 30 µF ⇒ τ 300 ms, C reaches only 3.16 V at 350 ms = exactly when the pulses end ⇒ marginal · ref 3.16 → 4.5 V ⇒ C needs 2.3 τ = 345 ms ⇒ marginal · TRIP `delay` 50 → 100 ms with the current pulse unchanged ⇒ START starts 50 ms later, BFT at 250 ms · remove the current pulse (v_high 0) ⇒ no START, no BFT, C stays at 0 · period 600 → 400 ms with width 300 ⇒ only 100 ms off: C does not fully reset (τ 150) and the next BFT arrives early — the reset path is the R back into the gate's 0 V output.
- **M:** gates are behavioural (no terminal currents, ideal 0/5 V outputs); the comparator's +15 V into the AND input is read as logic high. No ideal/real toggle applies except the op-amp (must stay `ideal=false`).
- **T:** 20 ms/div shows 400 ms; set 100 ms/div to see two periods. dt auto may be coarse (no AC source): use 100 µs. The capacitor ramp is the best node to probe for the "healthy" case.

### 70. SIL Loading — 281.7 kVpk 60 Hz, 200 mi 345 kV nominal π (0.06 + j0.60 Ω/mi, 7.5 µS/mi ⇒ 12 Ω + 318 mH, 1.99 µF each end), load 283 Ω = Zc; SW adds a second 283 Ω (2 × SIL)
- **Demonstrates:** surge impedance loading — a line terminated in Zc = √(x/b) = √(0.60/7.5e-6) = 283 Ω generates exactly the VARs it absorbs: flat profile, small angle. P_SIL = 345²/283 = 420 MW. At 2 × SIL the line needs VARs it cannot supply and the far end sags (voltage-limited, St. Clair).
- **Demo:** `DEMO_WAVEFORM`, f_char 60. Probe: load (`COMP_RESISTOR` 0, term 0) plus the source end. Presets 5 ms/div, 100 kV/div.
- **N:** lossless π oracle at SIL (§5.6): Vr/Vs = 0.996; with R = 12 Ω and the single nominal π the probe oracle is **269.25 kVpk (0.956)** (±3 %, 60 ms). SW closed (141 Ω): Vr/Vs ≈ **0.80** (§5.6: 140.6/175.0 = 0.803). Open end: 1.099 (Ferranti, #60).
- **V:** **toggle SW while running** ⇒ far end steps 0.956 → 0.80 within a cycle, no growing ring · length 200 → 100 / 300 mi ⇒ at SIL the profile stays ≈ flat regardless (that is the point); at 2 × SIL the 300 mi drop is far worse — trace the St. Clair curve · load 283 → 566 Ω (0.5 SIL) ⇒ far end *rises* above the source (partial Ferranti) · line model 2 → 1 (no C) ⇒ SIL flatness disappears, plain R-L drop even at 283 Ω · B 7.5 → 0 µS/mi ⇒ same.
- **M:** ideal passives. An ideal SPST switch closing a resistor onto the far-end π capacitor: no transient issues expected (resistive).
- **T:** one π for 200 mi is coarse (the note on #72 says the same); split into 2 × 100 mi to see the mid-point voltage.

### 71. Series Compensation — 281.7 kVpk, two 100 mi 345 kV π sections (X_line = 120 Ω total), 44.21 µF series capacitor between them (Xc = 60 Ω = 50 % compensation), bypass SW across the cap, load 141.5 Ω (2 × SIL)
- **Demonstrates:** series capacitors cancel part of the line reactance and restore the voltage / power limit of a long line. AEP uses them on long 765/345 kV paths (with MOV bypass on faults and SSR protection).
- **Demo:** `DEMO_WAVEFORM`, f_char 60. Probe: load (`COMP_RESISTOR` 0, term 0) and the source end. Presets 5 ms/div, 100 kV/div.
- **N:** with the cap in: Vr/Vs = **0.890 ⇒ 250.6 kVpk** (±4 %, 60 ms, two-π phasor oracle). SW closed (bypass): back to the 2 × SIL drop of #70, ≈ **0.80** (§5.5: open-end rise halves from 1.099 to 1.047 with 50 % compensation — try it with the load at 10 MΩ).
- **V:** **close SW while running** ⇒ the load end drops 0.89 → 0.80 within a cycle, the source-side probe barely moves · C 44.2 → 22.1 µF (Xc 120 Ω, 100 % compensation) ⇒ far end ≈ source; → 14.7 µF (150 %, over-compensated) ⇒ far end *above* the source and the cap voltage (I·Xc) is huge — real installations stay at 25–70 % · C → 88 µF (25 %) ⇒ ≈ 0.85 · load 141.5 → 283 Ω (SIL) ⇒ ≈ flat with or without the cap · load → 10 MΩ ⇒ Ferranti 1.099 bypassed, 1.047 compensated.
- **M:** ideal capacitor in series with the ideal inductors of the two π sections: the series L-C (318 mH with 44 µF ⇒ 42 Hz, i.e. 60 Hz·√0.5) is below 60 Hz — a slow ~42 Hz beat after SW opens/closes is the subsynchronous-resonance mechanism in miniature; it must decay (12 Ω of line R), not grow. The bypass switch is ideal: closing it on a charged cap dumps the cap charge as a current spike, finite at r_on.
- **T:** dt auto ~100 µs; 5 ms/div for amplitude, 50 ms/div to see the ~42 Hz beat after a switch operation.

### 72. 765 kV Line (AEP) — 624.6 kVpk (441.7 kV rms = 765/√3), 300 mi six-conductor bundle as one nominal π (0.02 + j0.53 Ω/mi, 8.5 µS/mi ⇒ 6 Ω + 422 mH, 3.38 µF each end), load 250 Ω = Zc (SIL ≈ 2340 MW)
- **Demonstrates:** AEP's EHV backbone since 1969: bundling lowers X and raises B, Zc = √(0.53/8.5e-6) = 250 Ω, SIL = 765²/250 = 2340 MW ≈ 6 × a 345 kV circuit at about half the losses per MW. Built with `chain_line_load` (same shape as #54).
- **Demo:** `DEMO_WAVEFORM`, f_char 60. Probe: load (`COMP_RESISTOR` 0, term 0) and the source end. Presets 5 ms/div, **200 kV/div**.
- **N:** at SIL, single π: Vr/Vs = **0.958 ⇒ 598.6 kVpk** (±4 %, 60 ms). Lossless would be ~0.99: the 6 Ω R and the coarse 300 mi π account for the rest.
- **V:** load 250 → 125 Ω (2 × SIL, ~4700 MW) ⇒ the drop of #70 reappears at 765 kV scale (~0.8) · length 300 → 600 mi (one π) ⇒ ω²LC → 0.8 (the single π is near its own resonance and overstates everything): **split into 3 × 100 mi** `COMP_TLINE` parts and compare — the ladder of 3 sections sits ~1 % from the single π at 300 mi but diverges at 600 · R 0.02 → 0.06 Ω/mi (345 kV-class conductor) ⇒ losses ×3 · B 8.5 → 7.5 ⇒ Zc 266 Ω, no longer at SIL with 250 Ω · load → 10 MΩ ⇒ Ferranti at 300 mi: 1/(1 − ω²LC) ≈ 1.25 — the reason long 765 kV lines carry shunt reactors (#60).
- **M:** ideal passives. Scope autoset must reach 200 kV/div without overflow (largest voltage in any template).
- **T:** as #54; 20 ms/div for the phase-angle comparison between the two ends.

---

## Three-phase (added; 60 Hz, three `COMP_AC_VOLTAGE` sources at 0 / −120 / +120°, 4 templates: #73–#76)

Current status: 81/81 templates, 81/81 `--demo-test`, 73/73 `--probe-test`, 81/81 `--flow-test`,
59/81 `--geom-test` clean (all nine of #73–#81 are clean), `--osc-test` 7/7 (per-case dt, see the
signal-generator section), `--param-test` all OK, `--tesla-test` 3/3, knob test 970 runs 0 failed.

Common building blocks (`src/circuits.c`, `ph_source` / `place_3ph_y`):
- **Phase sources** `ph_source(vpk, deg)`: an `ac_source` with `props.ac_voltage.phase` set to 0, −120,
  +120 (A-B-C sequence). Swap two phase angles to reverse the sequence.
- **Y layout**: three rows 140 px apart, source → series line R → load R → neutral bus at x+300 →
  R_n (1 Ω, rotated 90) → ground. The neutral bus is a real probed node.
- **Extra probes**: a new `template_extra_probes[type][3]` table adds up to three scope probes on
  top of the auto probe so *all* phases appear on load — e.g. #73 auto-probes the phase B load
  (`COMP_RESISTOR` 3) and adds phase C (5) and the neutral (6); the source probe covers phase A.
  Use the scope **Stack** button to separate them.
- Sources are phase-to-neutral peaks: 277 V rms → 392 Vpk (480 V line-line), 345 kV → 281.7 kVpk,
  120 V rms → 170 Vpk (rectifier).

**Traps:** the 10 px node-merge rule applies to the three stacked rows (140 px pitch keeps corners
clear); the neutral resistor is the *seventh* resistor (ordinal 6) in the Y templates, so probe/oracle
ordinals shift if a resistor is inserted; an open neutral (1 MΩ) makes the neutral shift ~144 Vpk — set
the neutral channel to 50 V/div before trying it.

### 73. 3-Phase Y Balanced — 392 Vpk (277 V rms, 480 V L-L) × 3 at 0/−120/+120°, 0.5 Ω line R each, 10 Ω loads, neutral 1 Ω to ground
- **Demonstrates:** in a balanced Y the three load currents sum to zero at every instant, the neutral carries nothing and the total power is constant (not pulsating). V_LL = √3 · V_LN; phase order A-B-C sets motor direction.
- **Demo:** `DEMO_WAVEFORM`, f_char 60. Probe: phase B load (`COMP_RESISTOR` 3, term 0) auto; extras phase C load (5) and neutral (6); the source probe is phase A. Presets 5 ms/div, 100 V/div.
- **N:** each load = 392 · 10/10.5 = **373.3 Vpk** (`--probe-test` ±3 %, 60 ms), 120° apart; neutral ≈ **0 V** (< 1 V — solver noise only). Load current 37.3 Apk, I_n = 0.
- **V:** neutral R 1 → **1 mΩ** (solid) and → **1 MΩ** (open): balanced ⇒ nothing changes on any channel (that is the point) · load unbalance: phase C 10 → 40 Ω ⇒ neutral rises to ~10 Vpk and phase C load reads ≈ 386 Vpk (becomes #74) · swap the B and C phase angles (−120 ↔ +120) ⇒ same amplitudes, reversed sequence on the Stack view · line R 0.5 → 5 Ω ⇒ loads 261 Vpk · frequency 60 → 50 Hz ⇒ same amplitudes, 20 ms period.
- **M:** resistors only — no model matrix; the only "model" is the phase property, which must survive save/load.
- **T:** dt auto ~100 µs is fine; 5 ms/div shows 1.2 cycles, 2 ms/div to read the 120° spacing (5.56 ms) with cursors.

### 74. 3-Phase Unbalanced — as #73 but loads 10 / 20 / 40 Ω (A / B / C), neutral 1 Ω
- **Demonstrates:** unequal loads ⇒ I_A + I_B + I_C ≠ 0 and the difference returns through the neutral; with neutral impedance the star point shifts and the lightly loaded phases see *more* than nominal — the "lost neutral" hazard.
- **Demo:** `DEMO_WAVEFORM`, f_char 60. Probe: neutral (`COMP_RESISTOR` 6, term 0) auto; extras phase B load (3) and phase C load (5). Presets 5 ms/div, 100 V/div.
- **N:** phasor: V_n = Σ(V_k/Z_k) / (Σ 1/Z_k + 1/R_n) with Z_k = 10.5, 20.5, 40.5 Ω ⇒ |V_n| = **20.83 Vpk** (`--probe-test` ±5 %, 60 ms), lagging phase A by ≈ 20°. Loads: A ≈ 355 Vpk, B ≈ 387 Vpk, **C ≈ 403 Vpk** (above the 392 V source). I_n ≈ 20.8 Apk.
- **V:** neutral R → **1 mΩ** (solid neutral) ⇒ V_n ≈ 0.02 V, loads 373 / 382 / 387 Vpk (each phase independent) · neutral R → **1 MΩ** (open neutral) ⇒ V_n ≈ **144 Vpk**, phase C load ≈ 500 Vpk, phase A ≈ 250 Vpk — use 50 V/div on the neutral channel · load C 40 → 10 Ω ⇒ back to #73 (V_n → 0) · load A 10 → 1 Ω ⇒ V_n ≈ 100 Vpk and the neutral R dissipates 5 kW: extreme unbalance · reverse the sequence (swap B/C angles) ⇒ |V_n| unchanged, its phase mirrors.
- **M:** resistors only. Check the "lost neutral" case does not produce NaN — it is a plain resistive network at any R_n.
- **T:** as #73. Use the FFT on the neutral: pure 60 Hz (no harmonics — linear loads).

### 75. 3-Phase 345 kV Line — 281.7 kVpk × 3 at 0/−120/+120°, 100 mi twin Drake per phase (`COMP_TLINE` model 1: 6 Ω + 145.9 mH), 198.4 Ω loads (600 MW), neutral 1 Ω
- **Demonstrates:** the single-phase 345 kV example (#54) done for all three phases: a balanced system is solved per phase and multiplied by three, which is why the other power templates are single-phase equivalents. Unbalancing one load shows zero-sequence current in the neutral.
- **Demo:** `DEMO_WAVEFORM`, f_char 60. Probe: phase B load (`COMP_RESISTOR` 1, term 0) auto; extras phase A (0) and phase C (2). Presets 5 ms/div, **100 kV/div**.
- **N:** every phase drops the same 6.3 % as #54: **264 kVpk** (`--probe-test` ±5 %, 60 ms), 120° apart; neutral ≈ 0.
- **V:** load C 198.4 → 400 Ω ⇒ phase C ≈ 273 kVpk, neutral ≈ 25 kVpk at 60 Hz · load C → 10 MΩ (open phase) ⇒ neutral ≈ 90 kVpk · neutral R 1 → 1 MΩ with one load unbalanced ⇒ the star point floats and the healthy phases are overvolted (EHV systems are solidly grounded for exactly this reason) · length 100 → 200 mi on one phase only ⇒ that phase drops more, neutral current appears · all loads 198.4 → 99.2 Ω ⇒ 2 × 600 MW, each phase ≈ 0.88.
- **M:** tline model 1 (R-L) on all three; switch one phase to model 2 (π) and confirm the balanced answer barely moves at 100 mi (#64 shows the difference).
- **T:** as #54; 200 kV/div if the open-neutral variation is tried.

### 76. 3-Phase 6-Pulse Rect — 170 Vpk (120 V rms) × 3 at 0/−120/+120°, six diodes (upper K → plus bus, lower A → minus bus), neutral grounded, load 100 Ω between the buses
- **Demonstrates:** the plus bus follows the highest phase and the minus bus the lowest, so V+ − V− = V_LL,pk · cos(0…30°): DC ≈ 1.35 · V_LL,rms = 2.34 · V_LN,rms ≈ 280 V with only 4 % ripple at 6 × 60 = 360 Hz. Each diode conducts 120° per cycle. This is the front end of every VFD and HVDC pole.
- **Demo:** `DEMO_WAVEFORM`, f_char 60. Probe: plus bus (`COMP_RESISTOR` 0, term 0) auto; extra minus bus (`COMP_DIODE` 5, term 0); phase A from the source. Presets 5 ms/div, 50 V/div.
- **N:** plus bus peak = 170 − 0.7 = **169.3 V** (`--probe-test` "max" ±3 %, 60 ms); minus bus mirror −169.3 V; V+ − V− swings 294 · cos 30° − 1.4 ≈ **254 V** to 293 V (mean ≈ 279 V), 360 Hz ripple; load current ≈ 2.8 A; each diode 120° at ≈ 2.8 A.
- **V:** add 100 µF across the load ⇒ ripple shrinks from ~40 V to a few volts (the cap only bridges the ~30° dip between adjacent line-line peaks, not a full 1/360 s — the single-phase I/(fC) rule badly overestimates it; measure it) · remove one phase source (set amplitude 0) ⇒ the bridge degrades toward single-phase full-wave: 120 Hz ripple, deep 40 % dips · load 100 → 10 Ω ⇒ 28 A, diode drop matters (169.3 → ≈ 168.5) · reverse the sequence (swap B/C angles) ⇒ identical bus waveforms — a rectifier does not care about sequence · frequency 60 → 50 Hz ⇒ 300 Hz ripple.
- **M:** ideal diodes ⇒ plus bus peak 170.0 exactly; realistic Is = 1e-9 ⇒ 169.3. No NaN when two diodes commutate at the 30° crossover (Newton takes an extra iteration there).
- **T:** dt auto ~100 µs gives 46 points per ripple period — set 20 µs to resolve the commutation notch; 1 ms/div to count six pulses per 16.7 ms.

---

## Signal generators (added; Sedra & Smith ch. 18, `docs/RESEARCH_OSCILLATORS.md`, 5 templates: #77–#81)

Common building blocks (`src/circuits.c`, `sat_opamp` / `place_tri_square_core`):
- **Saturating op-amp** `sat_opamp()`: `COMP_OPAMP` with `ideal = false`, gain 1e5, ±15 V rails. The
  `ideal = true` virtual-short model **cannot** be used in a positive-feedback (bistable) or integrator
  role — the solver forces V+ = V− and the loop is dead or floats. Every op-amp in #77–#79 is finite-gain.
- **Kick sources**: a `COMP_PULSE_SOURCE` with `period` 100 s (one-shot) breaks the perfect
  equilibrium at t = 0: 0.5 V / 50 µs on the bistable input (#78, #79), 0.3 V / 50 ns on the Colpitts
  gate (#80), 3 V / 2 µs on the first RC of the ring (#81).
- `--osc-test` now carries a **per-case dt** (0 = the `--osc-dt` default of 1 µs): 200 ns for the
  5 kHz generators, 5 ns for the 712 kHz Colpitts, 20 ns for the ring, and it takes the output node
  from the template's `template_output[]` spec instead of "the first op-amp".
- `--flow-test` exempts behavioural logic gates (#81): KCL is asserted only on the passive nodes.

**Traps discovered while building these:**
- A **forgotten wire** (R2 of the bistable to the + input) made the triangle generator dead-quiet: the
  op-amp sat at a rail and nothing rang. `--trace "Triangle/Square Gen" 0.004` found it in one run
  (the + input node had min = max). Run `--trace` on every new oscillator before hunting in the engine.
- `ideal = true` op-amps in positive feedback: see above. The finite-gain op-amp integrates fine
  (gain 1e5 ⇒ 0.001 % droop per cycle).
- The Colpitts needs dt ≤ 10 ns (period 1.4 µs): the app's auto-dt has no AC source to work from, so
  the template's preset dt matters; the demo harness forces run/1000 if auto-dt is unusable.

### 77. Bistable (Schmitt) — 10 Vpk 100 Hz triangle in, inverting op-amp (finite gain, ±15 V), R1 = R2 = 10 k from OUT to + and + to ground, 100 k load
- **Demonstrates:** (S&S 18.4) positive feedback turns the op-amp into a latch. With OUT at +15 V the + input sits at +7.5 V, so the input must exceed +7.5 V to flip to −15 V and then fall below −7.5 V to flip back. V_TH = L+ · R1/(R1 + R2), V_TL = L− · R1/(R1 + R2) — 15 V of hysteresis rejects noise near the threshold.
- **Demo:** `DEMO_SWITCH`, f_char 100. Probe: OUT (`COMP_OPAMP` 0, term 2) auto; the triangle from the source probe. Presets 2 ms/div, 5 V/div.
- **N:** OUT = **±15 V** (`--probe-test` "max" 15.0 ±5 %, 30 ms); two edges per input cycle at input = **+7.5 V** (falling edge of OUT) and **−7.5 V** (rising edge), i.e. 2.5 ms apart then 7.5 ms. **X-Y view** (Y-T button, X = triangle, Y = OUT) draws the rectangular hysteresis loop 7.5 V wide, 30 V tall.
- **V:** **R1 10 → 20 k** (R2 10 k) ⇒ thresholds ±10 V: the 10 V triangle just barely reaches them, output may stop switching (raise the triangle to 12 V) · **R2 10 → 30 k** ⇒ thresholds ±3.75 V, edges 0.75 ms after each zero crossing · triangle 10 → 5 Vpk ⇒ never crosses ±7.5 V ⇒ OUT stays at one rail (the demo contract would fail — expected) · rails ±15 → ±10 V ⇒ thresholds ±5 V · frequency 100 → 1 kHz ⇒ same thresholds, edge timing scales.
- **M:** set the op-amp `ideal = true` ⇒ **latch dead** (virtual-short model, see the traps); back to `ideal = false`. Gain 1e5 → 1e3 ⇒ thresholds unchanged, the edges get a visible 30 mV slope.
- **T:** dt auto ~10 µs; 2 ms/div to see the edges, 500 µs/div with cursors to read the 7.5 V crossing on the triangle.

### 78. Triangle/Square Gen — non-inverting bistable (R1 10 k from integrator, R2 20 k from OUT ⇒ thresholds ±15 · R1/R2 = ±7.5 V) driving an inverting integrator (R 10 k, C 10 nF), 0.5 V/50 µs kick
- **Demonstrates:** (S&S 18.5.2) the integrator ramps at L/RC = 15 V/100 µs = 0.15 V/µs until it hits a bistable threshold, the bistable flips and the ramp reverses. f = R2/(4 R C R1) = 20 k/(4 · 10 k · 10 n · 10 k) = **5 kHz**; the rails cancel out of f. Frequency: R or C; amplitude: R1/R2.
- **Demo:** `DEMO_OSC`, f_char 5000; `--osc-test` 4 ms window, dt 200 ns, expects 5000 Hz (**measured 5000 Hz**). Probe: triangle (`COMP_OPAMP` 1, term 2) auto; extra square (`COMP_OPAMP` 0, term 2). Presets 100 µs/div, 5 V/div.
- **N:** triangle **±7.5 V** (`--probe-test` "amp" 7.5 ±8 %, 3 ms), square ±15 V, both at 5.00 kHz; the square edges sit exactly at the triangle peaks (Stack view).
- **V:** **R 10 → 20 k** ⇒ 2.5 kHz, amplitude unchanged · **C 10 → 4.7 nF** ⇒ 10.6 kHz · **R1 10 → 5 k** ⇒ triangle ±3.75 V and f doubles to 10 kHz (f ∝ R2/R1) · **R2 20 → 40 k** ⇒ ±3.75 V, 10 kHz likewise; R2 → 10 k ⇒ ±15 V thresholds equal the rails, the loop stalls — expected · rails ±15 → ±10 V ⇒ triangle ±5 V, f unchanged (the trick) · apply each **live**: the ramp continues from its current value, no time reset.
- **M:** both op-amps `ideal = false` gain 1e5. Either one at `ideal = true` ⇒ dead (see the traps; this is the failure the forgotten-wire trace also produced). Gain 1e5 → 1e3 ⇒ f drops ~1 % (finite-gain integrator).
- **T:** dt must be ≤ 1 µs (200 ns in `--osc-test`); at 5 µs the triangle peaks overshoot the thresholds by one step (≈ 0.75 V) and f reads low — a time-base check, not a model bug. 100 µs/div shows 2 cycles.

### 79. Function Generator — #78 core + R_in 10 k into a 3-breakpoint diode shaper: 22 k to +2.0 V, 5.6 k to +3.7 V, and mirror branches (22 k to −2.0 V, 5.6 k to −3.7 V, diodes reversed)
- **Demonstrates:** (S&S 18.8.2) piecewise-linear sine shaping. Below |2.6 V| nothing conducts (slope 1); above it the 22 k branch loads the node (slope 22/(10 + 22) = 0.69); above |4.3 V| the 5.6 k branch too (slope 0.31). Three breakpoints per half-cycle turn the ±7.5 V triangle into a **~4.9 V sine** with THD of a few %.
- **Demo:** `DEMO_OSC`, f_char 5000; `--osc-test` 4 ms, dt 200 ns, 5000 Hz. Probe: shaper output (`COMP_RESISTOR` 3, term 1) auto; extra triangle (`COMP_OPAMP` 1, term 2). Presets 100 µs/div, 2 V/div.
- **N:** sine **≈ 4.9 Vpk** (`--probe-test` "amp" 4.9 ±15 %, 3 ms) at 5.00 kHz. **FFT**: 3rd harmonic > 30 dB below the fundamental, no even harmonics (symmetric breakpoints).
- **V:** **R 10 → 20 k** ⇒ 2.5 kHz, shape unchanged (the shaper is amplitude-only) · **C 10 → 4.7 nF** ⇒ 10.6 kHz · **R2 20 → 40 k** (amplitude) ⇒ triangle ±3.75 V ⇒ only the first breakpoint is reached: output ≈ 3.4 Vpk triangle-with-rounded-tops, 3rd harmonic rises to ~−20 dB — then **re-scale the bias sources** (2.0 → 1.0 V, 3.7 → 1.85 V) to restore the sine at half amplitude · bias 3.7 → 5 V ⇒ second breakpoint never reached, pointed peaks · 22 k → 10 k ⇒ over-flattened tops (3rd harmonic phase flips) · set one diode ideal ⇒ that breakpoint moves by 0.6 V, asymmetric output ⇒ even harmonics appear in the FFT.
- **M:** op-amps as #78. Diodes: all ideal ⇒ breakpoints at exactly ±2.0 / ±3.7 V (slightly lower amplitude ≈ 4.6 V); realistic (Is = 1e-9) ⇒ ±2.6 / ±4.3 V as designed.
- **T:** as #78. Persistence + FFT at 100 µs/div; the FFT needs ≥ 10 cycles in the record — use 200 µs/div for a clean harmonic readout.

### 80. Colpitts (MOSFET) — 12 V, NMOS common source, tank L 100 µH with C1 = C2 = 1 nF (drain–ground / gate–ground), 1 mH RFC to the drain, 10 nF coupling cap, 1 M/1 M gate bias (6 V), 0.3 V/50 ns kick on the gate
- **Demonstrates:** (S&S 18.3.1) the capacitive divider feeds C1/C2 of the drain swing back to the gate; oscillation needs g_m R_tank > C2/C1 (= 1 here). f = 1/(2π √(L · C1C2/(C1 + C2))) = 1/(2π √(100 µ · 0.5 n)) = **712 kHz**. The RFC is open at RF but passes the drain DC; amplitude limits by cut-off each cycle (class C).
- **Demo:** `DEMO_OSC`, f_char 712e3; `--osc-test` 60 µs window, dt 5 ns, expects 712 kHz (**measured 710 kHz**). Probe: drain (`COMP_NMOS` 0, term 1) auto. Presets 500 ns/div, 5 V/div.
- **N:** drain swings several volts around the 12 V RFC rail (up to ≈ 2 × VDD on a good cycle), **710–712 kHz**; the gate rides on the 6 V bias with a C1/C2 = 1 share of the drain swing.
- **V:** **C1 1 → 2 nF** ⇒ C_eq = 0.667 nF ⇒ **616 kHz** (the on-canvas note says 581 kHz — that figure corresponds to C_eq = 0.75 nF, i.e. C1 = 3 nF; fix the note text in `template_notes[]` or accept 616) · C1 → 0.5 nF ⇒ C_eq 0.333 nF ⇒ 872 kHz, and the feedback fraction C1/C2 halves — check it still starts · **C2 1 → 2 nF** ⇒ 616 kHz too, but now C2/C1 = 2 needs g_m R_tank > 2 — may fail to start: raise kp or VDD · L 100 → 47 µH ⇒ 1.04 MHz (dt must follow) · RFC 1 mH → 10 µH ⇒ no longer an RF open: the tank is loaded, amplitude collapses · remove the kick (v_high 0) ⇒ starts from numerical noise only, much later.
- **M:** NMOS is the only nonlinear part — set vth 1.5 → 3 V to lower g_m until it stops (start-up criterion), kp × 10 to see hard class-C limiting (flat-bottomed drain). Ideal inductors/caps.
- **T:** **dt ≤ 10 ns** (5 ns in `--osc-test`, ~280 points per cycle); at 100 ns the tank is under-sampled and f reads 5 % low; at 1 µs it does not start at all — a time-base check. 500 ns/div shows 3.5 cycles; 20 µs/div for the start-up envelope.

### 81. Ring Oscillator — five `COMP_NOT_GATE` in a loop, each followed by R 1 k / C 1 nF to ground, 3 V/2 µs kick on the first RC
- **Demonstrates:** an odd number of inverters cannot settle: the signal returns inverted and the ring keeps flipping, period = 2 N t_pd. Here t_pd ≈ 0.69 RC = 0.69 µs (the gate flips when its RC input crosses the 2.5 V threshold) ⇒ f ≈ 1/(2 · 5 · 0.69 µs) ≈ **145 kHz**.
- **Demo:** `DEMO_OSC`, f_char 145e3; `--osc-test` 200 µs window, dt 20 ns, expects 145 kHz (**measured 139 kHz** — the RC output does not start from exactly 0/5 V each half-cycle, so the effective delay is a little more than 0.69 RC). Probe: last stage output (`COMP_NOT_GATE` 4, term 1) auto. Presets 2 µs/div, 2 V/div.
- **N:** 0/5 V square at **~139–145 kHz** on every gate output; probe several stages ⇒ five squares each shifted by one fifth of a half-period (0.7 µs); the RC nodes are exponential ramps between the rails.
- **V:** **per-stage C**: one C 1 → 2 nF ⇒ that stage delays 1.4 µs, period 6.9 → 8.3 µs ⇒ ≈ **120 kHz**; all five C → 2 nF ⇒ ≈ 72 kHz; one C → 0.1 nF ⇒ ≈ 160 kHz (the other four dominate) · one R 1 k → 10 k ⇒ same as C × 10 on that stage ⇒ ≈ 55 kHz · remove one stage (4 inverters, even) ⇒ **latches**, no oscillation — the demo contract fails, expected · add two stages (7) ⇒ ≈ 100 kHz · kick v_high 3 → 0 ⇒ the ring still starts (the gates' initial state is not the metastable 2.5 V) — note whether it does.
- **M:** gates are behavioural (no terminal currents): the current view shows nothing in/out of them and `--flow-test` checks only the RC nodes; an ammeter on a gate pin reads 0. No ideal/real toggle.
- **T:** **dt ≤ 50 ns** (20 ns in `--osc-test`); at 1 µs the RC ramps are 1-step staircases and f reads 20 % high. 2 µs/div shows ~2 cycles; 20 µs/div for the start-up.

---

## Oscillators II and the textbook set (added; Hartley / Clapp from Sedra & Smith 18.3, the rest from Agarwal & Lang / Sedra & Smith via `docs/RESEARCH_TEXTBOOK_CIRCUITS.md` items 1, 2, 6, 7, 8, 9, 26; 9 templates: #82–#90)

Palette: Hartley and Clapp join **Oscillators**; Thevenin and Superposition join **Basics**; Op-Amp Saturation
joins **Op-amps**; the four step responses live in a new tenth group **Transients** (`TG_TRANSIENTS`, "step
responses, Agarwal & Lang ch. 10/12"). The palette now has 10 groups.

Common building blocks (`src/circuits.c`):
- **`place_lc_core(hartley, cc_val)`** builds the Colpitts, the Hartley and the Clapp from one layout: 12 V, NMOS
  common source, 1 M/1 M gate bias (6 V), 0.3 V/50 ns one-shot kick on the gate-side tank leg. Colpitts/Clapp:
  RFC 1 mH, C1 (drain–ground), L 100 µH in series with the coupling cap `cc_val` (10 nF Colpitts, **100 pF Clapp**),
  C2 (gate–ground). Hartley: the RFC position *is* L1 = 50 µH (the drain inductor, tap = Vdd = AC ground), the
  series element is C = 1 nF, the gate-side leg is L2 = 50 µH, and a **10 nF cap** sits between the gate node and
  L2 so the 6 V bias is not shorted to ground through L2.
- **`square_source(f)`**: `COMP_SQUARE_WAVE` 0/5 V (amplitude 2.5, offset 2.5), 50 % duty, into
  `series_series_shunt()` — one or two series parts and a shunt part to ground, probe on the shunt part.
- **Engine change that came with this batch:** the inductor now uses the **theta = 0.6 method like the capacitor**
  (the old backward-Euler companion damped a high-Q LC by ≈ (ω dt)²/2 per step: a Q = 16 ring at 200 steps per
  period lost ~10 % per period, which is why the first RLC peak read low). All previous oracles still pass.
- **Probe-test dt rule:** `--probe-test` now never runs coarser than the template's own scope preset
  (`simulation_scope_time_step(circuit_template_scope_time_div(t))`, ~50 samples per division) — the ring
  templates need it (50 µs/div ⇒ dt 1 µs ⇒ 200 points per 199 µs ring period). A template with a 1 ms/div preset
  and a 100 µs feature would still be under-sampled: set the preset for the fastest feature, not the slowest.
- `--osc-test` cases: Hartley 80 µs window at dt 5 ns expecting 503 292 Hz, Clapp 30 µs at dt 2 ns expecting
  1 743 455 Hz; the pass band is **±25 %** for every case (the Hartley needs it, see the trap below).

**Traps discovered while building these:**
- **Missing wire, again:** the first Hartley build had no wire from the bias divider to the gate-side node —
  `--trace "Hartley (MOSFET)" 80e-6` showed the gate min = max = 0 V in one run. As with the generators: run
  `--trace` before touching the engine.
- **Current-source polarity (Superposition):** the model's current flows **out of its "−" terminal**. To inject
  1 mA *into* node N the `COMP_DC_CURRENT` is placed rotated 180° ("−" at the top on N, "+" to ground). Unrotated
  it sinks 1 mA and N reads 4.667 V instead of 7.333 V — a plausible-looking wrong number, so keep the oracle.
- **Hartley DC path through the drain inductor:** L1 is both tank half and drain load, so the drain (and the tank
  top) sits at 12 V DC through L1's zero DCR — there is no RFC. The gate side must *not* have a DC path to ground
  through L2 (the 1 M/1 M bias would be shorted to 0 V and g_m would be zero): that is what the 10 nF series cap
  is for. Remove it and the oscillator is dead; make it 1 nF and it pulls f far above the formula (see V).
- **Probe window straddling a falling edge:** `--probe-test` judges the last 25 % of the run. For a square-driven
  template pick `run` so that window is either a whole number of cycles (RC Step: 20 ms = 2 cycles, window 15–20 ms)
  or sits inside the settled high half (RL Step: 2 ms at 1 kHz); a window that straddles a falling edge makes
  "dc"/"mean" meaningless and can even clip "max" if the edge lands at the window start. Use "max" for steps.
- **dt resolution of ringing:** before the scope-preset dt rule the auto dt for a 200 Hz square (no AC source)
  was run/1000 = 6 µs ⇒ 33 points per ring period, and the 9.53 V first peak read ~9.0 V (peak between samples
  plus the integrator's damping). With dt 1 µs and theta 0.6 it reads 9.5 V. In the app: 50 µs/div ⇒ dt 1 µs
  automatically; if you set dt by hand keep it ≤ T_ring/100.
- **Hartley frequency pull:** measured **557 kHz vs 503 kHz** from f = 1/(2π√((L1 + L2) C)). Two real effects, not
  a bug: the 10 nF coupling cap is *in series with L2* in the loop (X_C = 32 Ω vs X_L2 = 157 Ω at 500 kHz ⇒
  L2_eff ≈ 40 µH ⇒ ≈ 525–530 kHz), and the MOSFET C_gs/C_gd across the tank halves shift the tap ratio. Raise
  the coupling cap to 100 nF and f falls back toward 510 kHz. The `--osc-test` tolerance of 25 % covers it.
- **Note text nit:** the Hartley's on-canvas title label says "tapped at ground" while the note (and the circuit)
  tap at Vdd = AC ground — same thing electrically; fix the label text in `place_hartley()` when convenient.

### 82. Hartley (MOSFET) — 12 V, NMOS common source, L1 = 50 µH drain inductor (tap at Vdd = AC ground), C = 1 nF series, L2 = 50 µH gate side via a 10 nF coupling cap, 1 M/1 M gate bias (6 V), 0.3 V/50 ns kick
- **Demonstrates:** (S&S 18.3.1) the Colpitts with the roles swapped: a tapped inductor L1 + L2 with a single C. f = 1/(2π √((L1 + L2) C)) = 1/(2π √(100 µ · 1 n)) = **503 kHz**; start-up needs g_m R_tank > L1/L2 (= 1). L1 doubles as the drain load, so there is no RFC.
- **Demo:** `DEMO_OSC`, f_char 503292; `--osc-test` 80 µs window, dt 5 ns, expects 503 kHz ±25 % (**measured 557 kHz** — see the pull trap above). Probe: drain (`COMP_NMOS` 0, term 1) auto. Presets 500 ns/div, 5 V/div.
- **N:** drain swings around the 12 V rail (up to ≈ 2 × VDD) at **~557 kHz**; the gate rides on 6 V with an L1/L2 = 1 share of the drain swing. Compare with the Colpitts at the same drive: the Hartley's drain has the same class-C flat bottom.
- **V:** **C 1 → 2 nF** ⇒ 356 kHz formula (expect ≈ 390 kHz measured, the same ~10 % pull) · C → 0.5 nF ⇒ 712 kHz formula, dt must follow · **L2 50 → 100 µH** ⇒ 411 kHz formula and the feedback ratio L1/L2 halves — starts more easily · L1 → 100 µH ⇒ 411 kHz but L1/L2 = 2 needs g_m R_tank > 2, may not start (raise kp) · **coupling cap 10 → 100 nF** ⇒ f drops toward ≈ 510 kHz (the series-C pull vanishes); 10 → 1 nF ⇒ L2_eff collapses, f jumps > 700 kHz or it fails to start; remove it ⇒ dead (gate bias shorted through L2) · kick v_high 0.3 → 0 ⇒ starts from noise much later.
- **M:** NMOS only. vth 1.5 → 3 V ⇒ stops (start-up criterion); kp × 10 ⇒ hard limiting. Inductor `ideal = false` with DCR ⇒ the drain DC sits below 12 V by I_D · DCR and Q drops — a few ohms is enough to stop it: the Hartley start-up margin is smaller than the Colpitts'.
- **T:** **dt ≤ 10 ns** (5 ns in `--osc-test`, ~360 points per cycle); at 100 ns f reads low and the amplitude sags; at 1 µs it does not start. 500 ns/div shows ~3 cycles; 20 µs/div for the envelope.

### 83. Clapp (MOSFET) — Colpitts (#80) with C3 = 100 pF in series with L = 100 µH: C1 = C2 = 1 nF, RFC 1 mH, 1 M/1 M bias, 0.3 V/50 ns kick
- **Demonstrates:** (S&S 18.3.1) C_eff = 1/(1/C1 + 1/C2 + 1/C3) = 1/(1 + 1 + 10) nF⁻¹ = **83.3 pF**, dominated by the small series cap, so f = 1/(2π √(L C_eff)) = **1.744 MHz** and the device capacitances (which sit across the big C1, C2) hardly move it — the Clapp's stability advantage. The price is a weaker feedback fraction: g_m must be higher.
- **Demo:** `DEMO_OSC`, f_char 1743455; `--osc-test` 30 µs window, dt 2 ns, expects 1.744 MHz (**measured 1.76 MHz**, +1 %). Probe: drain (`COMP_NMOS` 0, term 1) auto. Presets 200 ns/div, 5 V/div.
- **N:** drain swings around 12 V at **1.74–1.76 MHz** — within 1 % of the formula, against the Hartley's +10 % (that is the lesson: probe both, same drive, compare the pull).
- **V:** **C3 100 → 47 pF** ⇒ C_eff 43 pF ⇒ **2.43 MHz** (the note says 2.4) · C3 → 220 pF ⇒ C_eff 180 pF ⇒ 1.19 MHz · **C1 1 → 2 nF** ⇒ C_eff 87 pF ⇒ 1.707 MHz — only −2 % for doubling C1 (the stability demo; in the Colpitts the same edit gives −13 %) · C2 → 2 nF ⇒ same 1.707 MHz, C2/C1 = 2 may not start · L 100 → 47 µH ⇒ 2.54 MHz, dt must follow · C3 → 10 nF ⇒ it is the Colpitts again (712 kHz).
- **M:** NMOS only, as #80. Because the feedback fraction is small, vth 1.5 → 2.5 V may already stop it; kp × 10 restores it. Ideal L and C.
- **T:** **dt ≤ 5 ns** (2 ns in `--osc-test`, ~290 points per cycle); at 20 ns f reads a few % low; at 100 ns it does not start. 200 ns/div shows 3.5 cycles.

### 84. Thevenin Equivalent — 10 V DC, R1 2 k (top), R2 3 k (to ground), R3 1 k series, load R_L 2.2 k
- **Demonstrates:** (A&L 3.6) everything left of the load collapses to V_th = 10 · 3/(2 + 3) = **6 V** in series with R_th = 2 k‖3 k + 1 k = **2.2 k**; V_L = V_th · R_L/(R_L + R_th) = **3.00 V**. Norton: I_N = V_th/R_th = 2.73 mA. Maximum power transfer at R_L = R_th: 3²/2200 = 4.09 mW.
- **Demo:** `DEMO_DC`. Probe: load node (`COMP_RESISTOR` 3, term 0) auto (`--probe-test` "dc" 3.0 ±1 %, 5 ms). Presets 1 ms/div, 2 V/div.
- **N:** load **3.00 V** flat; the source probe reads 10 V (the divider does the rest). Power readout on R_L: 4.09 mW.
- **V:** **R_L 2.2 k → 1 k** ⇒ 1.875 V · R_L → 10 k ⇒ 4.918 V · R_L → 100 Ω ⇒ 0.261 V · R_L → 10 M (open) ⇒ **6.00 V** = V_th · R_L → 1 Ω ⇒ I ≈ 2.73 mA = I_N · **R2 3 → 6 k** ⇒ V_th 7.5 V, R_th 2.5 k ⇒ 3.51 V · source 10 → 20 V ⇒ 6.00 V (everything scales) · R3 1 k → 0 ⇒ R_th 1.2 k ⇒ 3.88 V · each live: instantaneous, no transient (resistive).
- **M:** resistors only. Source `ideal = false` with Rint 100 Ω ⇒ Rint adds to R1's branch: V_th = 10 · 3/5.1 = 5.88 V, R_th = (2.1 k‖3 k) + 1 k = 2.235 k ⇒ 2.92 V.
- **T:** DC — any dt; 1 ms/div. **S:** R_L and the divider values round-trip; the probe on R_L's top terminal is restored.

### 85. Superposition — V1 12 V through 4 k, V2 6 V through 4 k, 4 k to ground, 1 mA `COMP_DC_CURRENT` (rotated 180°) injecting into node N
- **Demonstrates:** (A&L 3.5) with linear elements V_N is the sum of each source acting alone (voltage sources shorted, current sources opened): 12 V alone ⇒ 12 · (4 k‖4 k)/(4 k + 4 k‖4 k) = 4 V; 6 V alone ⇒ 2 V; 1 mA into 4 k‖4 k‖4 k = 1.333 k ⇒ 1.333 V. Total **7.333 V**.
- **Demo:** `DEMO_DC`. Probe: node N (`COMP_RESISTOR` 0, term 1) auto (`--probe-test` "dc" 7.333 ±1 %, 5 ms). Presets 1 ms/div, 2 V/div.
- **N:** **7.33 V** flat.
- **V:** **current 1 → 0 mA** ⇒ 6.00 V · **V1 12 → 0** ⇒ 3.33 V · V2 6 → 0 ⇒ 5.33 V · current 1 → 2 mA ⇒ 8.67 V · **rotate the current source back to 0°** (sinks 1 mA) ⇒ **4.67 V** — the polarity trap; rotate it 180° again · V1 → 24 V ⇒ 11.33 V (linear) · replace the 1 mA source with a 1 mA 1 kHz AC current ⇒ 6 V DC with a 1.33 Vpk ripple riding on it — superposition of DC and AC.
- **M:** resistors and sources only. Sources `ideal = false` (Rint) ⇒ each contribution shrinks slightly; the sum still equals the full solve — superposition holds for any linear R.
- **T:** DC — any dt. **S:** the current source's rotation (180°) must round-trip; if a reload shows 4.67 V the rotation was lost.

### 86. RC Step Response — 0/5 V 100 Hz square, R 10 k, C 100 nF (τ = 1 ms), half period 5 ms = 5 τ
- **Demonstrates:** (A&L 10.1) V_C = 5 (1 − e^(−t/τ)); **63 % (3.16 V) at t = τ = 1.00 ms**, 90 % at 2.3 τ, 10–90 % rise = 2.2 τ = 2.2 ms, settled (99 %) at 5 τ — exactly the half period, so the discharge starts from 5 V and is the mirror image.
- **Demo:** `DEMO_WAVEFORM`, f_char 100. Probe: square input and capacitor (`COMP_CAPACITOR` 0, term 0) auto (`--probe-test` "max" 5.0 ±2 %, 20 ms — the window 15–20 ms is one whole cycle). Presets 1 ms/div, 1 V/div.
- **N:** exponential 0 → 5 V, **cursors**: A on the rising edge, B where V_C = 3.16 V ⇒ Δt = **1.00 ms**; rise-time measurement 2.2 ms.
- **V:** **R 10 → 20 k** ⇒ τ 2 ms, half period 2.5 τ ⇒ peaks at 4.59 V, never settles (the "max" oracle would read 4.59 — expected) · **C 100 → 10 nF** ⇒ τ 100 µs, looks like a square at 1 ms/div; 100 µs/div to see it · **f 100 → 1 kHz** ⇒ half period 0.5 τ ⇒ V_C is a rounded triangle between 1.89 and 3.11 V (steady-state formula 5 (1 − e^(−T/2τ))/(1 − e^(−T/τ))) · duty 50 → 20 % ⇒ charge 2 τ (4.32 V), discharge 8 τ · source amplitude 2.5 → 5 (0/10 V) ⇒ 6.32 V at τ, same τ · each live: V_C continues from its present value (state preserved).
- **M:** capacitor `ideal = false` with ESR 10 Ω ⇒ a 5 · 10/10 010 = 5 mV step at the edge; leakage 1 M ⇒ final value 5 · 1 M/1.01 M = 4.95 V. Source Rint 100 Ω ⇒ τ 1.01 ms.
- **T:** dt auto (~1 µs with 1 ms/div); at **dt 100 µs** τ is 10 steps and the 63 % point reads 1.05 ms (theta 0.6 error); at dt 1 ms one step per τ — document as expected. 1 ms/div = one cycle; 200 µs/div with cursors for the τ reading.

### 87. RL Step Response — 0/5 V 1 kHz square, L 10 mH series, R 100 Ω shunt (τ = L/R = 100 µs), half period 500 µs = 5 τ
- **Demonstrates:** (A&L 10.2) the **current** is the state that cannot jump: i_L = (V/R)(1 − e^(−t/τ)) ⇒ V_R = 100 · i_L rises to **5 V (50 mA)**, 3.16 V (31.6 mA) at t = τ = 100 µs; the inductor voltage V_in − V_R jumps to 5 V at the edge and decays to 0. Dual of #86.
- **Demo:** `DEMO_WAVEFORM`, f_char 1000. Probe: square input and resistor (`COMP_RESISTOR` 0, term 0) auto (`--probe-test` "max" 5.0 ±2 %, 2 ms — window 1.5–2 ms = one cycle). Presets 100 µs/div, 1 V/div.
- **N:** V_R exponential 0 → 5 V, 3.16 V at τ = **100 µs** by cursors. The L–R junction *is* the V_R node; for the inductor voltage use the math channel V_in − V_R: 5 V at the edge, decaying to 0 with the same τ.
- **V:** **L 10 → 20 mH** ⇒ τ 200 µs ⇒ peaks 4.59 V (2.5 τ per half) · **R 100 → 1 k** ⇒ τ 10 µs, final 5 V still (5 mA) — looks square at 100 µs/div · R → 10 Ω ⇒ τ 1 ms ⇒ V_R a rounded triangle 1.89–3.11 V (same formula as #86 with T/τ = 1), 500 mA final · f 1 kHz → 10 kHz ⇒ same triangle shape at R = 100 Ω · L → 1 mH ⇒ τ 10 µs · each live: i_L continues from its present value — no current jump, no spike.
- **M:** inductor `ideal = false` with DCR 10 Ω ⇒ final V_R = 5 · 100/110 = 4.55 V, τ = 10 mH/110 Ω = 91 µs; DCR 100 Ω ⇒ 2.5 V. Source Rint adds to R the same way.
- **T:** the **inductor now integrates with theta = 0.6** (was backward Euler): at dt 10 µs (= τ/10) the 63 % point reads 105 µs; at dt 100 µs (= τ) the exponential is a 1-step staircase — expected. 100 µs/div (dt 2 µs) shows one cycle; 20 µs/div for the τ reading.

### 88. RLC Step (Ringing) — 0/5 V 200 Hz square, R 20 Ω, L 10 mH, C 100 nF series; probe the capacitor
- **Demonstrates:** (A&L 12.2) ω0 = 1/√(LC) = 31.6 krad/s (**5.03 kHz, T = 199 µs**), α = R/2L = 1000 s⁻¹, ζ = α/ω0 = **0.032** ⇒ underdamped: V_C overshoots to 5 (1 + e^(−πζ/√(1 − ζ²))) = **9.53 V** on the first peak and rings with envelope τ = 1/α = 1 ms (Q = 1/2ζ ≈ 16). Half period 2.5 ms = 2.5 τ, so the ring has decayed to 8 % before the next edge.
- **Demo:** `DEMO_WAVEFORM`, f_char 5030 (the ring frequency: 6 ring cycles in the demo window). Probe: square input and capacitor (`COMP_CAPACITOR` 0, term 0) auto (`--probe-test` "max" 9.53 ±4 %, 6 ms — **runs at the 50 µs/div preset dt, 1 µs**, see the rule). Presets 50 µs/div, 2 V/div.
- **N:** first peak **9.5 V**, successive peaks 9.53 → 9.1 → 8.7 … (ratio e^(−0.199) = 0.82 per cycle); **cursors on two peaks: 199 µs**; at 500 µs/div the whole 1 ms envelope. Measured f 5.03 kHz.
- **V:** **R 20 → 632 Ω** ⇒ critical, 5 V, no overshoot · R → 2 k ⇒ overdamped, slow root τ 195 µs · R → 5 Ω ⇒ ζ 0.008, peak 9.88 V, envelope 4 ms — the ring no longer dies before the next edge and the edges superpose · R → 100 Ω ⇒ ζ 0.16, peak 8.0 V, ~5 visible cycles · **C 100 → 400 nF** ⇒ 2.52 kHz, ζ 0.063, peak 9.10 V · **L 10 → 40 mH** ⇒ 2.52 kHz, ζ 0.016, peak 9.75 V (L raises Q, C lowers it) · f 200 → 2 kHz ⇒ half period 250 µs ≈ 1.26 ring periods: the response of each edge rides on the previous ring — looks chaotic, is linear · each live: continuous, the ring keeps its phase.
- **M:** L `ideal = false` DCR 10 Ω ⇒ α doubles (R_total 30), peak 9.3 V, envelope 0.67 ms; C ESR 1 Ω ⇒ small step at the edge; source Rint 10 Ω ⇒ as DCR. All ideal is the textbook case.
- **T:** the dt-resolution trap: **dt ≤ 2 µs** (≥ 100 points per ring period); at dt 6 µs (the old auto value) the first peak read ≈ 9.0 V; at 20 µs the ring is a 10-point polygon and the peak is 15 % low; at 100 µs it is gone. Changing time/div to 50 µs/div re-maps dt to 1 µs (§2.9a) — the fix is one click. 50 µs/div shows 2.5 ring cycles, 500 µs/div the envelope, 1 ms/div the square.

### 89. RLC Damping Ladder — three rows, each 0/5 V 200 Hz square + R + L 10 mH + C 100 nF; R = 20 / 632 / 2000 Ω (under / critical / over)
- **Demonstrates:** (A&L 12.2–12.3) same ω0 = 31.6 krad/s in every row; only R sets the shape. Row 1 R = 20: ζ 0.032, rings (#88). Row 2 **R = 632 = 2 √(L/C)**: critically damped, V_C = 5 (1 − (1 + ω0 t) e^(−ω0 t)) — fastest rise with **no overshoot**, 4.0 V at t = 3/ω0 = 95 µs. Row 3 R = 2 k: overdamped, roots −5 132 s⁻¹ (**τ 195 µs**, dominant) and −195 000 s⁻¹ (5 µs); rises like an RC with τ ≈ RC = 200 µs.
- **Demo:** `DEMO_WAVEFORM`, f_char 5030. Probe: critical-row capacitor (`COMP_CAPACITOR` 1, term 0) auto (`--probe-test` "max" 5.0 ±2 %, 10 ms: "no overshoot"); **extra probes** on the underdamped (`COMP_CAPACITOR` 0) and overdamped (`COMP_CAPACITOR` 2) rows. Presets 100 µs/div, 2 V/div.
- **N:** **Stack view**, three channels: row 1 rings to 9.5 V, row 2 rises cleanly to 5 V (4.0 V at 95 µs by cursor), row 3 reaches 63 % at ≈ 200 µs. The three rows are electrically independent (each has its own source and ground) — the same input edge, three responses.
- **V:** **row 2 R 632 → 500** ⇒ ζ 0.79, overshoot 1.7 % (5.09 V — the 2 % oracle just passes); → 800 ⇒ ζ 1.27, slightly slower, no overshoot; → 300 ⇒ ζ 0.47, overshoot 19 % (5.9 V) · **row 3 R 2 k → 20 k** ⇒ τ ≈ RC = 2 ms > the 2.5 ms half period: never settles · row 1 R 20 → 100 ⇒ peak 8.0 V · change **L or C in one row only** ⇒ that row's ω0 moves and its critical R with it (C → 400 nF: critical R becomes 316 Ω, so row 2 at 632 is now overdamped ζ = 2) · square f 200 → 50 Hz ⇒ each row settles fully before the next edge.
- **M:** as #88 per row. Inductor DCR 10 Ω hardly changes rows 2–3 (632 → 642, 2000 → 2010) but changes row 1's ζ by 50 % — the low-R row is the sensitive one.
- **T:** as #88: dt ≤ 2 µs (100 µs/div ⇒ 2 µs by the scope rule); row 1 shows the dt aliasing first. Stack with 100 µs/div shows the first 1 ms of all three; 1 ms/div the square.

### 90. Op-Amp Saturation — 2 Vpk 1 kHz sine, inverting op-amp R1 10 k / R2 100 k (gain −10), `ideal = false` gain 1e5, ±15 V rails, 10 k load; extra probe on the inverting input
- **Demonstrates:** (S&S 2.8, A&L 15.5) the amplifier wants −20 Vpk but the output stops at the **±15 V rails**; clipping starts at |v_i| = 1.5 V, i.e. 46 % of each half-cycle is flat. While clipped the loop is open and the **inverting input is no longer a virtual ground**: v− = (v_i R2 + v_o R1)/(R1 + R2) = (2 · 100 k − 15 · 10 k)/110 k = **0.45 V** at the input peak (and −0.45 V at the negative peak).
- **Demo:** `DEMO_WAVEFORM`, f_char 1000. Probe: output (`COMP_OPAMP` 0, term 2) auto (`--probe-test` "max" 15.0 ±3 %, 3 ms: "clipped at the +15 V rail"); **extra probe** on the inverting input (`COMP_OPAMP` 0, term 0). Presets 200 µs/div, 5 V/div.
- **N:** output a −10× sine with flat tops at **±15.0 V** for 46 % of each half-cycle; the − input channel (set it to 0.2 V/div) is ≈ 0 while the loop is closed and rises to **±0.45 V** pulses exactly during the flats. FFT: odd harmonics from the clipping.
- **V:** **amplitude 2 → 1 Vpk** ⇒ clean −10 V sine, v− ≈ −100 µV (finite gain: v_o/A) · amplitude → 5 Vpk ⇒ near-square output, v− peaks at (500 k − 150 k)/110 k = 3.18 V · **R2 100 → 50 k** ⇒ gain −5, 10 Vpk, no clipping, v− ≈ 0 · R1 10 → 5 k ⇒ gain −20, clipping starts at 0.75 V, v− peak (2 · 100 k − 15 · 5 k)/105 k = 1.19 V · **rails ±15 → ±10 V** ⇒ flats at ±10 V from |v_i| = 1 V, v− peak 0.91 V · f 1 → 10 kHz ⇒ same picture with the finite-gain model; with `COMP_OPAMP_REAL` the slew rate rounds the corners (see M) · each live: the change is immediate, no transient.
- **M:** the finite-gain `ideal = false` model is the reference. Set `ideal = true`: the rails are stamped as rail sources for the ideal model too (fixes 2026-08-24) — record whether the output clips at 15 V and whether v− still shows the 0.45 V departure or is held at 0 by the virtual-short constraint (document; the finite-gain result is the physical one). `COMP_OPAMP_REAL` swap: GBW rolls off the gain a little at 10 kHz, the slew limit rounds the clip corners, output R droops the 15 V into a 100 Ω load. Load 10 k → 100 Ω with the ideal-rail model ⇒ still 15 V (no output R).
- **T:** dt auto ~2 µs (200 µs/div); at dt 100 µs the flats are 5 samples wide and the v− pulses are a single sample — expected. 200 µs/div shows 2 cycles; 50 µs/div with cursors to read the 1.5 V clip-start on the input channel.

### Not shipped: Pierce Crystal (builder kept, not in the palette)
`place_pierce()` in `src/circuits.c` builds an op-amp Pierce loop (inverting stage gain −100, 100 Ω drive R, C2 / crystal / C1
π network) around a "teaching crystal": Ls 100 mH, Cs 25.33 pF, Rs 200 Ω, Cp 1 nF ⇒ f_s = 100.0 kHz, Q ≈ 314, f ≈ 100.63 kHz
between f_s and f_p. It is **not in the palette** because it only sustains at **dt ≤ 10 ns** with the current theta = 0.6
integrator: the residual numerical damping per step is larger than the crystal's own loss per step at any usable dt, so the
loop dies unless the step is ~1000× finer than the app would ever pick for a 100 kHz signal. Logged in `docs/ROADMAP.md`
("Crystal (Pierce) oscillator — not shipped yet"): needs pure trapezoidal theta = 0.5 for L and C (with a start-up damping
ramp), a dedicated crystal component that stamps the motional arm analytically, or a lower-Q teaching crystal. No audit
block, no oracle, no `CIRCUIT_*` enum entry until one of those lands.

---

## Tuned / CB / Darlington amplifiers, SR latch and the three-phase plants (added; S&S 7.3.5, 7.3.7, 15.1.1 and the AEP power-system research; 6 templates: #91–#96)

Current status: 96/96 templates, 96/96 `--demo-test`, 86/86 `--probe-test`, 96/96 `--flow-test`, 74/96 `--geom-test` clean
(all six of #91–#96 are clean), `--osc-test` 9/9, `--param-test` all OK, `--tesla-test` 3/3, knob test 1182 runs 0 failed,
`--probe-audit` 10/96 flagged — every flag physically expected (HP outputs SMALL at the start of a sweep, etc.; see the tool note).

**Batch eight (2026-08-28) — reliability standards and simulation methods, templates #121–#129,
palette group "Grid standards & methods" (13th).** Built from four utility technical reports (see
`docs/RESEARCH_GRID_STANDARDS.md`): NERC TPL-001-5.1 contingency envelopes, TPL-008-1 extreme
temperature, PRC-029-1 / ERCOT NOGRR-245 / IEEE 2800 inverter ride-through, FAC-008-5 facility
ratings and AEP BOLD line physics, BAL-001-TRE-2 governor droop and the swing equation, Kron
reduction and the R/X limits of fast decoupled power flow, and the CIP-014-2 supervised perimeter
loop. `--std-test` grew to 23 buses. Two bugs were found and fixed while building this batch: a node
created on top of an existing wire is **not** electrically joined to it, which left the second branch
of four templates dead until each one tapped its source node explicitly; and the FAC-008 template
exposed that the overload marker compares *instantaneous* dissipation, so its element ratings are
entered as peak limits (2× the average rating quoted on the canvas). A new `"min"` probe metric was
added for the governor's settling point.

**Batch seven (2026-08-27) — Texas voltage levels and building services, templates #109–#120, palette
group "Residential & commercial" (12th).** Every voltage in Texas from 765 kV down to 120 V now has a
template, and the numbers are sized against published criteria rather than chosen to look good — see
`docs/RESEARCH_ERCOT_STANDARDS.md`. New test mode **`--std-test`** measures 19 steady-state bus voltages
and reports each against its band (ERCOT Planning Guide 4 / NERC TPL-001-5.1 P0 0.95–1.05 pu for
transmission, ANSI C84.1 Range A 114–126 V for services, NEC 210.19(A) 3 % for branch circuits), while
also pinning the measured value so a template cannot silently drift off its design point. Three buses
are documented exceptions and print as `[NOTE]`: the 345 kV line at 0.937 pu (600 MW is past SIL), the
Ferranti open line at 1.139 pu, and the #14 branch at 0.952 pu (the point of that template). The
building templates treat every resistor ≥ 1 Ω as a load box (`R_HP`) and everything below as conductor
resistance with no thermal limit, so `--burn-test` stays clean without pretending a 4.8 kW range is a
quarter-watt part.

**Batch six (2026-08-27) — IC I/O & drivers, templates #97–#108, palette group "IC I/O & drivers" (11th).** What a GPIO pin is
made of and how it talks to the world: push-pull / open-drain / open-collector outputs, the I2C wired-AND bus and level shifter,
a debounced input, low- and high-side load switches, SPI / UART / RS-485 / SPMI signalling. Two simulator changes came out of the
audit: (1) **BJT saturation** — the "ideal" BJT model stamped no base–collector junction, so a saturated transistor kept sinking
β·I_B and pulled its collector to −1 kV (seen on #99); both junctions are now stamped in both modes (Ebers-Moll transport), all 86
probe oracles unchanged. (2) **Scope AC / Fit** — Display tab: `AC` draws every trace minus its own mean; `Fit` (stacked view)
scales each band to its own signal and centres it on its mean, with the V/div shown in the band tag. Amplifier templates (CE, CS,
SF, 2-stage, diff pair, tuned, CB, Darlington, difference / instrumentation amp) preset Stack + Fit, so a 10 mV input and a 250 mV
output riding on 6 V are both readable (the two-stage amp used to look flat at 5 V/div). Stacked unipolar (logic) signals put 0 V
one division above the band bottom. **Multi-input circuits probe every input**: summing (V1, V2, V3), difference (V1, V2),
instrumentation (V1, V2), superposition (12 V, 6 V), differential pair (base + both collectors — inputs reduced 50 → 10 mV so the
pair stays linear; 50 mV saturates it into rounded squares, now stated in the text).

Palette: Single-Tuned Amplifier, Common Base and Darlington Follower join **Transistors**; SR Latch (NOR) joins **Digital**;
Power Plant (3-phase) and Transmission Substation join **Power systems**. Still 10 groups.

Common building blocks (`src/circuits.c`, batch 5):
- **`dc_rail(x, y, v)` / `vres` / `hres` / `vcap` / `hcap` / `gnd_below`**: 80 px-pitch vertical/horizontal parts with the
  terminal coordinates written in the comments; the three amplifiers are built from these plus `TN()` (= `circuit_find_or_create_node`
  at 5 px) and `TW()` wires.
- **`three_phase_fanout(vpk, l_series, ry[3], out[3])`**: one `COMP_SOURCE_3PH` at (x+60, y+60) with its N terminal grounded, and
  three L-shaped runs to the row starts at (x+160, ry[k]). Phases A and C drop at x+120, phase B at **x+140** — the 20 px offset is what
  keeps the three corners from merging (see traps).
- **`xfmr_row(tx, ry, N, in_node)`**: a `COMP_TRANSFORMER` per phase with P2 and S2 grounded (a bank of three single-phase units, i.e. a
  grounded-Y / grounded-Y bank); returns the S1 node.
- **Extra probes**: SR Latch adds Qbar (`COMP_NOR_GATE` 0 out) and R (`COMP_PULSE_SOURCE` 1); the two plants add the phase B and C load
  buses (`COMP_RESISTOR` 1 and 2) to the auto probe on phase A (`COMP_RESISTOR` 0) — use **Stack**.

### Component note: `COMP_SOURCE_3PH` (three-phase generator block, new with this batch)
- **Symbol / terminals:** 80 × 80 body, label "G"; A (40, −20), B (40, 0), C (40, 20) on the right, **N (0, 40)** at the bottom. Four terminals,
  so the terminal-current readout and the flow view treat it like a four-pin part.
- **Props:** `v_peak` (default 392 V = 277 V rms L-N), `frequency` (60 Hz), `phase` (deg, applies to A; B = phase − 120°, C = phase + 120°,
  i.e. A-B-C sequence — set `phase` to move all three together; there is no per-phase angle), `r_series` (1 mΩ) and `l_series` (0 H) —
  one R + L **per phase** between the internal EMF and the terminal; N is the common star point.
- **MNA:** the block needs **three auxiliary current variables** (one per phase EMF). `component_aux_count()` returns 3 for it and 1 for
  every other voltage-source-like part; the allocator (`simulation.c` num_volt_vars) and the terminal-current re-stamp iterate over that
  count. Any new multi-source component must go through the same function or its aux rows will be overwritten.
- **Engine fix that came with it:** the terminal-current re-stamp evaluated time-dependent sources at `sim->time` *after* the step had
  advanced (one dt of phase error). Through a 1 mΩ `r_series` that read as a **12 % KCL mismatch** in `--flow-test` on the plant. It now
  stamps at `sim->time − dt`; every source type benefits (the error was invisible behind ordinary source resistances).
- **Smoke-tool coverage:** listed among the source types for `--demo-test` amplitude sweeps and `--probe-audit` (`V3ph` knob in the knob
  test scales `v_peak`). Oscillator templates no longer auto-probe their kick source, so the source probe is always the real input.
- **Checks:** load Power Plant, probe A/B/C at the block (Stack): three 14.7 kVpk sines 120° apart, N at 0 V; `phase` 0 → 90 shifts all
  three; `r_series` 1 mΩ → 1 Ω **halves the 345 kV bus** (reflected × 19.17² = 367 Ω against a 198 Ω load — r_series sits on the 18 kV side,
  keep it in mΩ); `l_series` 0.184 → 0 mH ⇒ the bus rises to ≈ 262 kVpk (line drop only); Save/Load round-trips all five props.

**Traps discovered while building these:**
- **SR latch S/R swapped:** the first build fed S to the gate whose output is *Q* (so S cleared Q). `--probe-test` "max" on NOR ordinal 1
  at 0.5 ms read 0 V instead of 5 V. The convention now: **S drives the Qbar gate (NOR 0, A input), R drives the Q gate (NOR 1, B input)**,
  Q = NOR ordinal 1 output. The on-canvas note states it so the reader can check the wiring.
- **10 px node merge in the fan-out (again):** with A, B, C all dropping at x+120 the B and C corners merged, shorting phases B and C —
  the plant ran as a two-phase machine with a plausible-looking waveform. Phase B now drops at x+140.
- **Phase C onto a grounded P2:** the phase C row start (x+160, y+80) coincided with transformer B's P2 terminal (x+160, ry+40 for a row at
  y+40) — phase C was grounded through the bank. Rows are now at −100 / 40 / 180 (plant) and −140 / 80 / 300 (substation) so no row
  corner lands within 10 px of another row's transformer terminals. Any edit to `ry[]` must be re-checked with `--trace`.
- **Tuned amplifier dt:** a 100 kHz tank swept in 0.5 s needs sub-µs steps for the whole sweep (5 µs/div maps to dt 100 ns). `--probe-test`
  runs it 200 µs at f0; the app's `Trk` keeps the screen at ~3 cycles across 20–500 kHz.
- **Probe-audit SMALL flags:** high-pass / band-pass templates start their sweep far below f0, so the first screen's output is < 0.25 div —
  flagged SMALL by `--probe-audit`, physically right. Read the flags, do not "fix" them.

### 91. Single-Tuned Amplifier — 12 V CE (R1 47 k / R2 10 k, Re 1 k ‖ 10 µF), collector tank L 1 mH ‖ C 2.53 nF ‖ Rq 10 k, 10 nF coupling caps, 100 k load, 10 mVpk in, sweep 20–500 kHz in 0.5 s
- **Demonstrates:** (S&S 7.5 / radio IF stage) f0 = 1/(2π √(LC)) = 1/(2π √(1 m · 2.53 n)) = **100.06 kHz**; at resonance the tank is just Rq, so A_v = g_m (Rq ‖ RL). Bias: V_B = 12 · 10/57 = 2.1 V, V_E ≈ 1.4 V, I_E 1.4 mA, g_m ≈ 56 mA/V ⇒ A_v ≈ 56 · 9.09 k ≈ **500** (β / V_T dependent, r_o lowers it). Q = Rq/(2π f0 L) = 10 k / 629 = **15.9**, BW = f0/Q ≈ 6.3 kHz. Off resonance L (below) or C (above) shorts the collector and the gain collapses.
- **Demo:** `DEMO_BANDPASS`, f_char 100060 (sweep 20 k–500 k brackets it). Probe: load (`COMP_RESISTOR` 4, term 0) auto (`--probe-test` "amp" **4.5 V ±50 %**, 200 µs at f0). Presets 5 µs/div, 2 V/div; use `Trk`.
- **N:** output ≈ **4.5–5 Vpk** (10 mV × ~450–500) for the ~6 kHz around 100 kHz, dropping below 0.5 Vpk by 80 / 125 kHz; phase inverts through resonance (CE stage: 180° at f0). On the sweep the peak is a narrow spike near t = 0.5 · (100 − 20)/(500 − 20) ≈ 83 ms.
- **V:** **C 2.53 → 10 nF** ⇒ f0 50.3 kHz, Q 8 · L 1 → 4 mH ⇒ 50 kHz, Q 4, BW 12.6 kHz · **Rq 10 k → 1 k** ⇒ Q 1.6, gain ≈ 50, the sweep shows a broad hump · Rq → 100 k ⇒ tank ‖ RL = 50 k, gain limited by r_o (expect ~2–3× not 5×) · remove the emitter bypass cap ⇒ A_v ≈ (Rq ‖ RL) / Re ≈ 9 · sweep off and f = 100.06 / 94 / 106 kHz ⇒ peak / −3 dB / −3 dB · amplitude 10 → 100 mV ⇒ output wants 50 Vpk: clips against the 12 V rail (collector swings ~±10 V around 12 V through the inductor) · each live: the tank rings for ~Q cycles after a step edit.
- **M:** BJT `ideal` toggle: VAF ⇒ r_o ≈ 70 k across the tank, gain −10 %. Inductor `ideal = false` DCR 5 Ω ⇒ coil Q = 629/5 = 126 ≫ 16, negligible; DCR 50 Ω ⇒ loaded Q halves. Cap ESR irrelevant at 100 kHz. Source Rint 50 Ω into the 10 k base bias: no change.
- **T:** **dt ≤ 100 ns** (5 µs/div maps to it); at 1 µs (10 points per cycle) f0 reads ~1 % low and the peak ~10 % low; at 10 µs the tank is not resolved (aliased). 5 µs/div shows 5 cycles; 20 ms/div (Trk off) to see the whole sweep envelope.

### 92. Common Base — 12 V, base at 3.75 V (22 k / 10 k, 10 µF bypass), Re 3 k (1 mA), Rc 4.7 k, 10 µF input cap into the emitter, 10 µF output cap, 100 k load, 10 mVpk 10 kHz in
- **Demonstrates:** (S&S 7.3.5) the base is AC ground; the signal enters the emitter and leaves at the collector **in phase**. R_in = r_e = V_T / I_E = **25 Ω**, A_v = g_m (Rc ‖ RL) = 40 mA/V × 4.49 k ≈ **+180** (188 with Rc alone), no Miller effect. Bias: V_B 3.75 V, V_E 3.05 V, I_E 1.02 mA, V_C = 12 − 4.8 = 7.2 V.
- **Demo:** `DEMO_WAVEFORM`, f_char 10000. Probe: load (`COMP_RESISTOR` 4, term 0) auto (`--probe-test` "amp" **1.88 V ±30 %**, 1 ms). Presets 20 µs/div, 1 V/div.
- **N:** output ≈ **1.8–1.9 Vpk**, same polarity as the 10 mV input (compare with the Common Emitter's inversion). Headroom ≈ +4.8 / −4.2 V around 7.2 V.
- **V:** **source resistance:** put 50 Ω in series with the source ⇒ 25/(25 + 50) ⇒ output 0.63 Vpk (the low R_in *is* the lesson); 600 Ω ⇒ 0.075 Vpk · Rc 4.7 → 2.2 k ⇒ ≈ 88 · **Re 3 → 1.5 k** ⇒ I_E 2 mA, g_m 80 but V_C = 12 − 9.4 = 2.6 V < V_E 3.05 V: **saturated**, output collapses — raise R2 or lower Rc first · amplitude 10 → 100 mV ⇒ wants 18 Vpk, clips at ≈ +4.8 / −4.2 V · f 10 kHz → 100 Hz ⇒ X_C of the 10 µF input cap = 159 Ω ≫ 25 Ω ⇒ gain ÷ 6.5 (the coupling caps must be large *because* R_in is 25 Ω) · remove the base bypass cap ⇒ base sees 6.9 k, gain drops by ~(1 + 6.9 k/(β r_e)) · β 100 → 30 ⇒ α 0.97, gain −3 %, bias shifts a little.
- **M:** BJT VAF ⇒ r_o in parallel with Rc ‖ RL, gain −5 %. Cap ESR (10 µF, ~0.1 Ω) in series with 25 Ω: −0.4 %. Source Rint: same as the series-R variation above — `ideal = false` with 50 Ω Rint is the realistic 1/3 loss.
- **T:** dt auto ~400 ns (20 µs/div); at 10 µs (10 points per cycle) amplitude −5 %; at 100 µs aliased. 20 µs/div shows 2 cycles; 200 µs/div for the 100 Hz variation.

### 93. Darlington Follower — 12 V, 100 k source resistor, Q1 → Q2 emitter followers, Re 100 Ω, input 6 V DC + 1 Vpk 1 kHz
- **Demonstrates:** (S&S 7.3.7) R_in ≈ β1 β2 Re = 100 · 100 · 100 = **1 MΩ**, so a 100 k source loses only 1 M/(1.1 M) ⇒ **0.91 Vpk** out; a single transistor (β Re = 10 k) would pass 0.09 Vpk. DC: two V_BE drops, 6 − 1.3 ≈ 4.7 V minus I_B1 · 100 k (I_E ≈ 46 mA ⇒ I_B1 ≈ 4.6 µA ⇒ 0.46 V) ⇒ **≈ 4.2–4.6 V** at the emitter depending on β. I_E 46 mA through Re: 0.2 W — the Darlington is a *power* follower.
- **Demo:** `DEMO_WAVEFORM`, f_char 1000. Probe: Re (`COMP_RESISTOR` 1, term 0) auto (`--probe-test` "amp" **0.91 ±12 %**, 5 ms). Presets 200 µs/div, 2 V/div.
- **N:** output 1 kHz sine of **≈ 0.9 Vpk** on ≈ 4.4 V DC, in phase, no distortion; the input probe (6 V ± 1 V) and output overlap in shape — set the offsets or use Stack.
- **V:** **source 100 k → 10 k** ⇒ 0.99; → 1 M ⇒ 0.50 (the divider R_in/(R_in + R_s)); → 0 ⇒ 1.00 · **Re 100 → 1 k** ⇒ R_in 10 M, 0.99 · Re → 10 Ω ⇒ R_in 100 k, 0.50 and I_E 0.4 A (heat) · **β 100 → 50 on both** ⇒ R_in 250 k ⇒ 0.71; β → 300 ⇒ 0.99 · single follower: delete Q2, wire Q1's emitter to Re ⇒ 0.09 Vpk · offset 6 → 2 V ⇒ 0.7 V DC out, the negative half cuts off (the emitter cannot go below ~0 with Re to ground) — expected class-A limit · amplitude 1 → 5 Vpk ⇒ still follows (input peaks 11 V, Q1 collector at 12 V).
- **M:** BJT VAF: none (follower). Source Rint adds to the 100 k: invisible. Re `ideal = false`: none. This template's model matrix is essentially β only — vary β on Q1 and Q2 separately (R_in ≈ β1 β2 Re: either one halves it).
- **T:** dt auto ~4 µs (200 µs/div); at 100 µs (10 points per cycle) the sine is a polygon but the amplitude reads right. 200 µs/div shows 2 cycles.

### 94. SR Latch (NOR) — two `COMP_NOR_GATE`, S = 0/5 V pulse 50 µs at 0.2 ms into NOR 0 (Qbar gate), R = 50 µs at 0.6 ms into NOR 1 (Q gate), 1 ms period, 100 k load on Q
- **Demonstrates:** (S&S 15.1.1) S = 1 forces Qbar = 0 ⇒ Q = 1; when S returns to 0 the cross-coupling holds it (memory). R = 1 forces Q = 0. S = R = 1 is forbidden (both outputs 0; the state after release depends on which input drops last). Q is a **0.4 ms-wide pulse every 1 ms** (0.2 → 0.6 ms); Qbar is its complement.
- **Demo:** `DEMO_SWITCH`, f_char 1000 (6 ms run, second half judged). Probe: Q (`COMP_NOR_GATE` 1, term 2) auto (`--probe-test` "max" **5.0 V ±5 %**, 0.5 ms — the window sees the set state); S source auto; **extra probes** Qbar (`COMP_NOR_GATE` 0, term 2) and R (`COMP_PULSE_SOURCE` 1, term 0). Presets 200 µs/div, 2 V/div; use **Stack** (four channels).
- **N:** S (50 µs at 0.2 ms), Q rises with S and stays high, R (50 µs at 0.6 ms), Q falls with R; Qbar the complement. Before the first S pulse (t < 0.2 ms) the latch powers up in whatever state the behavioural gates settle to from 0/0 — record it (Q low is the expected outcome; a Q-high start is a benign race, not a bug, as long as the first S/R pair fixes it).
- **V:** **S/R timing:** R delay 0.6 → 0.3 ms ⇒ Q width 0.1 ms · R delay → 0.1 ms (R before S) ⇒ Q high from 0.2 ms to 1.1 ms, i.e. a 0.9 ms pulse that wraps the period · S and R delays swapped (S 0.6, R 0.2) ⇒ same picture · R delay → 0.2 ms (**overlap**, S = R = 1 for 50 µs) ⇒ both outputs 0 during the overlap, then a race on release: with identical widths the gate evaluation order decides — document, do not "fix" · S width 50 → 5 µs ⇒ still sets (behavioural gates have no minimum pulse width; dt must be ≤ 1 µs to *see* it) · S `v_high` 5 → 1 V ⇒ below the gate threshold ⇒ never sets, Q stays low · period 1 → 2 ms ⇒ Q 0.4 ms every 2 ms · load 100 k → 100 Ω ⇒ no change (behavioural output, no output resistance) · each live: edits take effect on the next pulse; the latch keeps its current state across the edit.
- **M:** gates are behavioural (no currents — `--flow-test` exempts them, KCL is asserted only at the load). No ideal/real toggle. Pulse source `ideal = false` Rint: none (gate inputs draw no current).
- **T:** pulse-only circuit ⇒ no AC source for auto-dt; the harness forces run/1000 (§0.11 rule) and the app maps 200 µs/div to ~4 µs, so a 50 µs pulse is ~12 samples. At dt 100 µs the 50 µs pulses can fall between samples — Q would never set: expected, set 200 µs/div or finer. 200 µs/div shows 2 periods.

### 95. Power Plant (3-phase) — `COMP_SOURCE_3PH` 14.7 kVpk (18 kV L-L) 60 Hz, `l_series` 0.184 mH (X'' 0.15 pu on 700 MVA), three GSU `COMP_TRANSFORMER` 1:19.17 (P2/S2 grounded), three 345 kV breakers (`COMP_SPST_SWITCH`, closed), three 100 mi 345 kV lines (`COMP_TLINE` model 1: 0.06 + j0.55 Ω/mi ⇒ 6 + j55 Ω), 198.4 Ω loads (600 MW)
- **Demonstrates:** the generator → GSU → line → load chain of #58/#59 done per phase with a real three-phase machine. Per phase (phasor): X'' 0.0694 Ω reflected × 19.17² = 25.5 Ω, plus the line 6 + j55 Ω, into 198.4 Ω ⇒ |V_load/V_s| = 198.4 / |204.4 + j80.5| ≈ **0.90 ⇒ ≈ 255–260 kVpk** at the load bus (281.7 kVpk ideal). Three independent grounded-Y circuits: opening one breaker drops that phase only — the other two are unaffected (the bank's neutrals are grounded), but the generator's phase currents no longer sum to zero (N current appears).
- **Demo:** `DEMO_WAVEFORM`, f_char 60 (100 ms run). Probe: phase A load (`COMP_RESISTOR` 0, term 0) auto (`--probe-test` "amp" **259.6 kVpk ±6 %**, 60 ms); source A auto; **extra probes** phases B and C (`COMP_RESISTOR` 1, 2). Presets 5 ms/div, 100 kV/div; **Stack**.
- **N:** three 60 Hz sines of **≈ 260 kVpk** 120° apart on the load buses; the source channel is 14.7 kVpk (0.15 div at 100 kV/div — set that channel to 5 kV/div). Load power 3 × 259.6² / (2 · 198.4) ≈ 510 MW (600 MW at nominal 281.7).
- **V:** **open breaker A** (live) ⇒ the ideal switch opens within a step, phase A load bus 0 V; B and C unchanged; close it again ⇒ back, no transient beyond the line's L/R (55 Ω/6 Ω at 60 Hz ⇒ τ ≈ 24 ms) · **`l_series` 0.184 → 1.84 mH** (X'' 1.5 pu — a weak machine) ⇒ reflected 255 Ω: 198.4 / |204.4 + j310| ≈ 0.53 ⇒ ≈ 150 kVpk · `l_series` → 0 ⇒ ≈ 262 kVpk (line drop only) · **loads 198.4 → 99.2 Ω** (1200 MW) ⇒ 0.75 ⇒ ≈ 211 kVpk · line 100 → 200 mi ⇒ 12 + j110 ⇒ 0.79 ⇒ ≈ 223 kVpk · turns 19.17 → 15 ⇒ 220 kVpk ideal, X'' reflected 15.6 Ω ⇒ ≈ 0.93 × 220 ≈ 205 kVpk · `phase` 0 → 30° ⇒ all three shift; `frequency` 60 → 50 Hz ⇒ reactances × 5/6, bus rises ~1 % · unbalance: load B 198.4 → 400 Ω ⇒ phase B rises to ≈ 271 kVpk, A and C unchanged (no neutral coupling with grounded banks — compare #75 where the loads share a 1 Ω neutral).
- **M:** transformer `ideal` toggle: leakage adds to the 25.5 Ω; ~10 % impedance on a 700 MVA base ≈ 17 Ω ⇒ bus drops a further ~3 %. Line model 1 → 2 (π, 8 µS/mi ⇒ 0.4 µF per end): slight rise (Ferranti, +1 %). Source `r_series` 1 mΩ → 1 Ω ⇒ reflected 367 Ω ⇒ bus halves — **r_series lives on the 18 kV side; keep it in mΩ**. Switch `ideal = false` r_on 1 Ω: −0.5 %.
- **T:** dt auto ~100 µs (5 ms/div); at 1 ms (17 points per cycle) amplitude −2 %; at 10 ms aliased. 5 ms/div shows 3 cycles; 50 ms/div for the breaker transient. The terminal-current fix (stamp at t − dt) matters here: `--flow-test` KCL through the 1 mΩ `r_series` read 12 % off before it.

### 96. Transmission Substation — `COMP_SOURCE_3PH` 281.7 kVpk (345 kV grid, `r_series` 1 mΩ, `l_series` 0), three 50 mi 345 kV lines (3 + j27.5 Ω), breakers (closed), 345/138 autotransformers (`COMP_TRANSFORMER` N = 0.4), 30 mi 138 kV feeders (`COMP_TLINE` model 1: 0.13 + j0.72 Ω/mi ⇒ 3.9 + j21.6 Ω), loads 171.5 Ω + 0.22 H (90 MW pf 0.9 lag), switchable 6.1 µF cap banks (`COMP_SPST_SWITCH` rotated 90, open) on the far bus
- **Demonstrates:** #55 (138 kV line + VAR) per phase behind a 345 kV grid and an autotransformer. Per phase: 112.7 kVpk ideal at the 138 kV bus; the 50 mi line reflected × 0.4² = 0.48 + j4.4 Ω plus the feeder 3.9 + j21.6 Ω into 171.5 + j82.9 Ω (|Z| 190.5 Ω, pf 0.9) ⇒ 112.7 · 190.5 / |175.9 + j108.9| = **103.8 kVpk** (−8 % — the lagging load drags the bus). **Cap bank in:** X_C = 435 Ω cancels the load's j82.9 (Y_load = 4.73 − j2.28 mS, Y_C = +j2.30 mS ⇒ unity pf, Z ≈ 212 Ω) ⇒ 112.7 · 212 / |216 + j26| ≈ **109.6 kVpk (+5.6 %)**.
- **Demo:** `DEMO_WAVEFORM`, f_char 60. Probe: phase A feeder bus (`COMP_RESISTOR` 0, term 0) auto (`--probe-test` "amp" **103.0 kVpk ±8 %**, 60 ms, banks open); source A auto; **extra probes** phases B and C (`COMP_RESISTOR` 1, 2). Presets 5 ms/div, 50 kV/div; **Stack**.
- **N:** three **≈ 103 kVpk** sines 120° apart on the 138 kV feeder buses, lagging the 281.7 kVpk grid channel (set it to 100 kV/div) by ≈ 30°. Close all three cap-bank switches: ≈ 109–110 kVpk, phase lag ≈ 8°.
- **V:** **close the cap banks one at a time** (live) ⇒ only that phase recovers (+5.6 %) — Stack makes it obvious; the switching transient is a half-cycle bump (the capacitor charges through the feeder L: ring at 1/(2π √(57 mH · 6.1 µF)) ≈ 270 Hz, damped in ~2 cycles) · **open breaker A** ⇒ phase A feeder bus 0 V, B and C unchanged (grounded banks, no neutral coupling) · cap 6.1 → 12.2 µF (over-compensated, leading) ⇒ ≈ 113 kVpk, the bus is *above* nominal — the reason banks are switched by voltage · load L 0.22 → 0 (unity-pf load) ⇒ 112.7 · 171.5 / |175.9 + j26| ≈ 108.7 kVpk, and the cap bank then *raises* it further (leading) · load R 171.5 → 85.7 Ω (180 MW) ⇒ ≈ 89 kVpk, bank brings back ≈ +8 % · auto N 0.4 → 0.36 (tap −10 %) ⇒ everything × 0.9 · feeder 30 → 60 mi ⇒ 7.8 + j43.2 ⇒ ≈ 96 kVpk · `phase` / `frequency` as #95.
- **M:** transformer `ideal` toggle: leakage j-ohms in series, bus −1–2 %. Line/feeder model 1 → 2 (π): line-charging 8 µS/mi × 50 mi and 6 µS/mi × 30 mi ⇒ +0.5 % (small Ferranti). Switch r_on 1 Ω on the cap branch: none (435 Ω). Capacitor ESR: none. Inductor DCR 5 Ω in the load: pf 0.89, −0.3 %.
- **T:** as #95: dt auto ~100 µs, 5 ms/div shows 3 cycles; 20 ms/div to watch the bank-switching bump; the 270 Hz ring needs dt ≤ 200 µs to be visible — it is at the preset.


### 97. Push-Pull Output — 3.3 V rail, `COMP_PULSE_SOURCE` 0/3.3 V 1 MHz (edges 1 % of period) → 100 Ω → gates of `COMP_PMOS` (w 200 µm, source on the rail) and `COMP_NMOS` (w 100 µm, source grounded); output node → 10 k ∥ 20 pF
- **Demonstrates:** the CMOS totem-pole that every GPIO pin is made of: input HIGH ⇒ NMOS on / PMOS off ⇒ 0 V; input LOW ⇒ PMOS on ⇒ 3.3 V. Actively driven both ways, inverting; 20 pF is charged through R_DS(on) in ~ns.
- **Demo:** `DEMO_WAVEFORM`, f_char 1 MHz (six periods, 6 µs). Probe: output (`COMP_RESISTOR` 1, term 0) — `--probe-test` "max" **3.3 V ±5 %**; source auto. Preset 200 ns/div, 1 V/div.
- **N:** inverted 0–3.3 V square, edges < 20 ns, no overshoot (no line inductance). **V:** load 20 pF → 1 nF: edges become RC ramps (R_DS(on) ~30 Ω ⇒ 30 ns). Delete the PMOS ⇒ the output only falls (open-drain without a pull-up: floats). **M:** PMOS `w` 200 µm → 20 µm: rising edge 10× slower than falling (real CMOS pads size the PMOS ~2.5× the NMOS for this reason). **T:** dt 10 ns auto; 200 ns/div shows 2 periods; geometry note: one drawn crossing (PMOS source rail vs drain bus) — no node.

### 98. Open-Drain + Pull-up — `COMP_NMOS` (w 100 µm) drain node with 4.7 k pull-up to 3.3 V and 100 pF; `COMP_PULSE_SOURCE` 0/3.3 V 200 kHz → 100 Ω → gate
- **Demonstrates:** the pin can only pull LOW; HIGH is the pull-up charging the line, τ = 4.7 k × 100 pF = 470 ns — fast fall, slow exponential rise (the I2C / reset-line signature).
- **Demo:** `DEMO_WAVEFORM`, f_char 200 kHz. Probe: drain (`COMP_RESISTOR` 1, term 1) — "max" **3.3 V ±5 %** at 30 µs. Preset 1 µs/div, 1 V/div.
- **N:** 0 V for 2.5 µs (MOSFET on), then 3.3 (1 − e^(−t/470 ns)). **V:** C 100 pF → 1 nF (τ 4.7 µs): the line never reaches 3.3 V in 2.5 µs — the "too much bus capacitance" failure. R 4.7 k → 1 k: τ 100 ns, but the MOSFET now sinks 3.3 mA when low. **M:** NMOS `w` 100 → 10 µm: V_OL rises (weak pull-down). **T:** dt 50 ns auto.

### 99. Open-Collector Level Shift — `COMP_PULSE_SOURCE` 0/3.3 V 100 kHz → 1 k → `COMP_NPN_BJT` base; collector pull-up 4.7 k to a **5 V** rail; 100 k receiver load
- **Demonstrates:** a 3.3 V pin driving a 5 V line through an NPN: I_B = 2.6 mA, saturated ⇒ V_OL = V_CE(sat) ≈ 20 mV; HIGH = 5 V; inverted. **Found by this template:** the "ideal" BJT model had no base–collector junction, so a saturated transistor kept sinking β·I_B and drove its collector to −1 kV; the model now stamps both junctions (Ebers-Moll transport) in both modes — every BJT template re-verified (`--probe-test` 86/86 unchanged).
- **Demo:** `DEMO_WAVEFORM`, f_char 100 kHz. Probe: collector (`COMP_RESISTOR` 1, term 1) — "max" **5.0 V ±5 %** at 60 µs. Preset 2 µs/div, 2 V/div.
- **N:** 0/5 V square, inverted w.r.t. the 3.3 V input, V_OL ≈ 20 mV. **V:** base R 1 k → 100 k: I_B 26 µA, β·I_B = 2.6 mA > 1 mA still saturates; 1 M: V_OL rises to volts (linear region). Pull-up rail 5 V → 12 V: same waveform at 12 V (the point of the circuit). **M:** BJT `bf` 100 → 10 with 100 k base: no longer saturates. **T:** dt 100 ns auto.

### 100. I2C Bus (wired-AND) — 3.3 V, 4.7 k pull-up, 200 pF bus; master `COMP_PULSE_SOURCE` 50 kHz 30 % and slave `COMP_PULSE_SOURCE` 20 kHz 20 % delayed 15 µs, each → 100 Ω → its own `COMP_NMOS` on SDA
- **Demonstrates:** wired-AND: SDA is LOW whenever **either** open-drain device pulls; HIGH only when both release (ACK, clock stretching). Rise τ = 0.94 µs (standard-mode limit 1 µs at 100 kHz).
- **Demo:** `DEMO_WAVEFORM`, f_char 20 kHz. Probe: SDA (`COMP_RESISTOR` 2, term 1) — "max" **3.3 V ±5 %** at 200 µs; master auto; **extra** slave pulse (`COMP_PULSE_SOURCE` 1). Preset 10 µs/div, 1 V/div, **Stack** (unipolar bands put 0 V one division above the bottom).
- **N:** CH1 master 50 kHz bursts, CH3 slave pulse at 15 µs, CH2 SDA = NOT(CH1 OR CH3) with exponential rises. **V:** slave delay 15 → 0 µs: overlaps the master pull — the line stays low longer (that is the AND). Bus C 200 pF → 1 nF: rise 4.7 µs, the 6 µs master lows barely recover. **M:** `v_high` of the slave 3.3 → 1 V: its NMOS (Vth 0.7) barely turns on — a weak pull. **T:** dt 200 ns auto.

### 101. I2C Level Shifter — NXP AN10441: `COMP_NMOS` (w 100 µm) gate on the 3.3 V rail, source on the 3.3 V bus (4.7 k pull-up, 50 pF), drain on the 5 V bus (4.7 k to a 5 V `COMP_DC_VOLTAGE`, 50 pF); low-side driver `COMP_NMOS` from a 100 kHz pulse
- **Demonstrates:** idle both high, V_GS = 0 ⇒ off; the 3.3 V side pulled low ⇒ V_GS = 3.3 ⇒ on ⇒ the 5 V side follows to ~0; release ⇒ each pull-up restores its own rail. Bidirectional (body diode not modelled: the 5 V → 3.3 V direction relies on it in silicon).
- **Demo:** `DEMO_WAVEFORM`, f_char 100 kHz. Probe: 5 V side (`COMP_RESISTOR` 2, term 1) — "max" **5.0 V ±5 %** at 40 µs; driver auto; **extra** 3.3 V side (`COMP_RESISTOR` 1, term 1). Preset 2 µs/div, 2 V/div, Stack.
- **N:** CH1 0/3.3, CH3 3.3 V side 0/3.3 (RC rise 235 ns), CH2 5 V side 0/5 with the same timing. **V:** gate rail 3.3 → 1.8 V: the shifter now translates 1.8 ↔ 5 V; 5 V rail → 12 V: still works (the MOSFET only sees V_GS). **M:** shifter `w` 100 → 5 µm: V_OL on the 5 V side rises (R_DS(on) vs 4.7 k). **T:** dt 100 ns auto.

### 102. GPIO Input + Debounce — 3.3 V, 10 k pull-up to the pin; `COMP_ANALOG_SWITCH` (r_on 1 Ω, v_on 2.5 V) from the pin to ground driven by a 50 Hz `COMP_PULSE_SOURCE` (10 ms press / 10 ms release); 10 k + 100 nF; `COMP_NOT_GATE` (v_high 3.3, threshold 1.65 V); 100 k load
- **Demonstrates:** pull-up idles the pin HIGH, the button shorts it LOW; the RC (discharge τ 1 ms through 10 k, recharge τ 2 ms through both 10 k) filters contact bounce before the inverter; latency ≈ 1–2 ms; the pin itself ramps while the RC loads it.
- **Demo:** `DEMO_WAVEFORM`, f_char 50. Probe: inverter output (`COMP_NOT_GATE` 0, term 1) — "max" **3.3 V ±5 %** at 40 ms; button pulse auto; **extra** pin (`COMP_RESISTOR` 0, term 1) and RC node (`COMP_CAPACITOR` 0, term 0). Preset 5 ms/div, 1 V/div, Stack.
- **N:** CH1 button 0/3.3 (HIGH = pressed), CH3 pin 3.3 → 0 sharp, back with a 2 ms ramp, CH4 RC node exponential, CH2 inverter output the delayed inverse of the pin (HIGH while pressed). **V:** C 100 nF → 10 nF: latency 0.1 ms — and a 1 ms bounce would now get through; 1 µF: 20 ms, the 10 ms press is missed entirely. **M:** switch `r_on` 1 → 1 k: the pin only drops to 0.3 V (a dirty contact), still below 1.65 V. Threshold 1.65 → 3 V: output chatters near the ramp top. **T:** dt 50 µs auto (pulse-only circuit: scope rule).

### 103. Low-side Switch + Flyback — 12 V rail → 50 Ω (5 W) + 10 mH coil → `COMP_NMOS` (w 1 mm) drain; source grounded; `COMP_DIODE` across the coil (cathode on the rail); gate from a 0/5 V 500 Hz pulse through 100 Ω
- **Demonstrates:** the MCU-side switch for coils/motors/LED strings; on: drain ≈ 0, I = 12/50 = 240 mA (τ = L/R = 200 µs rise); off: the coil current commutates into the diode and the drain sits at 12 + 0.65 = 12.65 V while I decays with τ 200 µs, then 12 V. Delete the diode ⇒ the drain flies to kV (the model then limits at the MOSFET's numerical breakdown).
- **Demo:** `DEMO_WAVEFORM`, f_char 500. Probe: drain (`COMP_INDUCTOR` 0, term 1) — "max" **12.6 V ±5 %** at 6 ms; gate auto. Preset 500 µs/div, 5 V/div.
- **N:** drain 0 V for 1 ms, 12.65 V plateau for ~1 ms (decay), 12 V. **V:** gate 5 V → 3.3 V: V_GS − V_th = 2.6 V, K = 55 mA/V² ⇒ 370 mA limit, still saturates at 240 mA but with more V_DS; 2 V: linear-region heater. L 10 mH → 100 mH: the plateau lasts the whole off-time (τ 2 ms). **M:** NMOS `w` 1 mm → 100 µm: V_DS(on) ≈ 2 V, 0.5 W in the MOSFET. **T:** dt 20 µs auto; 500 µs/div shows 2.5 periods.

### 104. High-side PMOS Switch — 12 V rail; `COMP_PMOS` (w 1 mm) source on the rail, drain → 100 Ω (3 W) load; gate pulled up 10 k, pulled down by `COMP_NPN_BJT` (base 10 k from a 0/3.3 V 500 Hz pulse)
- **Demonstrates:** switching the rail side of a load from a 3.3 V pin: logic HIGH ⇒ NPN on ⇒ gate ≈ 0 ⇒ V_GS = −12 ⇒ PMOS on ⇒ load 11.8 V; logic LOW ⇒ gate 12 V ⇒ off. Two inversions ⇒ non-inverting.
- **Demo:** `DEMO_WAVEFORM`, f_char 500. Probe: load (`COMP_RESISTOR` 2, term 0) — "max" **11.8 V ±5 %** at 6 ms; logic auto; **extra** PMOS gate (`COMP_RESISTOR` 1, term 1). Preset 500 µs/div, 5 V/div, Stack.
- **N:** CH1 0/3.3, CH3 gate 12/0.05 V (inverted), CH2 load 0/11.8 V in phase with CH1. **V:** rail 12 → 24 V: still works (V_GS = −24; real parts have a ±20 V gate limit — add a zener/divider). Load 100 → 10 Ω: 1.2 A, V_DS drop visible. **M:** PMOS `w` 1 mm → 50 µm: load only reaches ~8 V (R_DS(on)). Base 10 k → 1 M: NPN starves, gate never fully drops. **T:** dt 20 µs auto. One drawn crossing (rail vs drain bus).

### 105. SPI Lines — SCLK `COMP_PULSE_SOURCE` 0/3.3 V 10 MHz and MOSI 5 MHz (1010 pattern), each → 33 Ω → 200 pF (ribbon cable)
- **Demonstrates:** series termination at the driver; τ = 33 × 200 p = 6.6 ns rounds every edge; at 10 MHz (50 ns half-period ≈ 7.6 τ) the clock still reaches both rails; 1 nF (long cable, τ 33 ns) would not.
- **Demo:** `DEMO_WAVEFORM`, f_char 5 MHz. Probe: SCLK at the load (`COMP_CAPACITOR` 0, term 0) — "amp" **1.65 V ±8 %** at 1 µs; SCLK source auto; **extra** MOSI source (`COMP_PULSE_SOURCE` 1) and MOSI at load (`COMP_CAPACITOR` 1). Preset 50 ns/div, 1 V/div, Stack.
- **N:** four bands: SCLK square / SCLK rounded, MOSI square / MOSI rounded, MOSI edges aligned to every second SCLK edge. **V:** C 200 pF → 1 nF: SCLK triangle-ish, peak ~2.5 V. R 33 → 0 Ω: instant edges (no cable inductance modelled, so no ringing — noted in the template text). **M:** SCLK 10 → 50 MHz: τ ≈ 0.66 half-period, clock amplitude collapses to ~1 V — "why long SPI cables fail". **T:** dt 1 ns (period/100).

### 106. UART 5 V ↔ 3.3 V — TX5 `COMP_PULSE_SOURCE` 0/5 V 4.8 kHz (alternating bits at 9600 baud) → 1 k / 2 k divider → 10 pF RX pin; TX33 `COMP_PULSE_SOURCE` 0/3.3 V 4.8 kHz (delayed 52 µs) → `COMP_NOT_GATE` (v_high 5, threshold 2 V) → 100 k
- **Demonstrates:** 5 V → 3.3 V needs the divider (3.33 V at the RX pin; 5 V straight in would forward-bias the ESD diode); 3.3 V → 5 V TTL needs nothing (V_IH = 2 V). Idle HIGH.
- **Demo:** `DEMO_WAVEFORM`, f_char 4800. Probe: RX node (`COMP_RESISTOR` 1, term 0) — "max" **3.33 V ±5 %** at 1 ms; TX5 auto; **extra** TX33 (`COMP_PULSE_SOURCE` 1) and the 5 V receiver output (`COMP_NOT_GATE` 0, term 1). Preset 100 µs/div, 1 V/div, Stack.
- **N:** CH1 0/5, CH2 0/3.33, CH3 0/3.3 (half a bit later), CH4 5/0 (inverted copy of CH3: the inverter is the receiver's input stage). **V:** divider 1 k/2 k → 1 k/1 k: 2.5 V — still ≥ V_IH(3.3 V CMOS) = 2 V but no margin. Threshold 2 → 3.5 V: the 3.3 V TX no longer registers (a 5 V CMOS input, V_IH = 3.5 V: the case where direct drive fails). **M:** RX C 10 pF → 10 nF with 667 Ω Thevenin: 6.7 µs rounding at 104 µs bits — fine; 100 nF: bits smear. **T:** dt 2 µs auto.

### 107. RS-485 Differential Link — data `COMP_PULSE_SOURCE` 0/5 V 500 kHz = A; `COMP_NOT_GATE` (v_high 5, r_out 10 Ω) = B; 10 Ω line resistances; 120 Ω at the driver end and at the far end; two `COMP_AC_VOLTAGE` 1 Vpk 100 kHz in series with A and with B (same polarity: common-mode); receiver `sat_opamp` (gain 1e5, slew 1000 V/µs, rails 0/5 V) on A − B → 10 k
- **Demonstrates:** differential signalling: each wire carries data + noise, the receiver sees only A − B (≈ ±3 V), output a clean 0/5 V copy; 1 V of common-mode noise (ground shift) vanishes.
- **Demo:** `DEMO_WAVEFORM`, f_char 500 kHz. Probe: receiver out (`COMP_OPAMP` 0, term 2) — "amp" **2.5 V ±8 %** at 12 µs; data auto; **extra** A and B at the far termination (`COMP_RESISTOR` 3, terms 0 and 1). Preset 500 ns/div, 2 V/div, Stack.
- **N:** CH1 data, CH3/CH4 A and B: complementary squares with the same 100 kHz wobble on both, CH2 clean 0/5 V. **V:** noise 1 → 3 Vpk: still clean (real receivers: −7…+12 V common-mode range). Far termination 120 Ω → open: no reflection model, so only the level changes (5 V instead of ~2.6 V at the far end — the driver sees 60 Ω vs 120 Ω). **M:** inverter `r_out` 10 → 1 k: B is weak, A − B shrinks but the comparator still resolves it. **T:** dt 20 ns auto. One drawn crossing (A to + input vs B to − input).

### 108. SPMI Bus (1.8 V) — SCLK `COMP_PULSE_SOURCE` 0/1.8 V 5 MHz, SDATA 0/1.8 V 2.5 MHz delayed 50 ns, each → 33 Ω → 15 pF
- **Demonstrates:** the MIPI two-wire 1.8 V SoC ↔ PMIC bus: 0.5 ns edges into an on-board load, 1.8 V swing ⇒ V_IH ≈ 1.2 V and ~0.6 V of noise margin. Arbitration / bus-keeper are protocol-level and not modelled (stated in the template text).
- **Demo:** `DEMO_WAVEFORM`, f_char 2.5 MHz. Probe: SDATA at the load (`COMP_CAPACITOR` 1, term 0) — "amp" **0.9 V ±8 %** at 2 µs; SCLK auto; **extra** SCLK at load (`COMP_CAPACITOR` 0). Preset 50 ns/div, 0.5 V/div, Stack.
- **N:** three bands of 1.8 V squares, SDATA changing 50 ns after the SCLK edge. **V:** C 15 pF → 150 pF: τ 5 ns, edges visible; 1.8 → 1.2 V rail: the same picture with 0.4 V of margin. **M:** SCLK 5 → 26 MHz (SPMI max): still square at 15 pF. **T:** dt 2 ns.


### 109. 69 kV Subtransmission — `ac_source` 56.34 kVpk (69 kV L-L / 39.84 kV L-N), 20 mi `COMP_TLINE` model 1 at 0.306 + j0.75 Ω/mi (336.4 ACSR Linnet ⇒ 6.12 + j15 Ω), load 226.2 Ω + 197.1 mH (20 MVA three-phase at 0.95 pf lag)
- **Demonstrates:** AEP Texas subtransmission at its design power factor. |Z| = 248.9 Ω ⇒ I = 160 A, receiving bus 53.9 kVpk = **0.957 pu**, inside the ERCOT Planning Guide 4 / NERC TPL-001-5.1 P0 band (0.95–1.05) with 0.007 pu to spare.
- **Demo:** `DEMO_WAVEFORM`, f_char 60. Probe: load bus (`COMP_RESISTOR` 0, term 0) — `--probe-test` "amp" **53.9 kVpk ±5 %**; source auto. `--std-test` pins 0.957 pu. Preset 5 ms/div, 20 kV/div.
- **N:** two 60 Hz sines, the load bus 4.3 % below the source and lagging slightly. **V:** load 20 → 25 MVA (R 181, L 158 mH) ⇒ 0.946 pu, a steady-state violation. Line 20 → 40 mi ⇒ 0.92 pu. **M:** `model` 1 → 2 adds the 5.4 µS/mi charging (+0.2 %). **T:** dt auto ≈ 42 µs at 5 ms/div.

### 110. Texas Voltage Ladder — `ac_source` 281.7 kVpk, then four rows of (line → tap load → `xfmr_row`): 30 mi 345 kV + 396.8 Ω, N = 0.4; 20 mi 138 kV + 190.4 Ω, N = 0.5; 10 mi 69 kV + 317.4 Ω, N = 0.189735; 3 mi 12.47 kV + 51.84 Ω, N = 0.033333; then 0.05 Ω of service drop into 5.76 Ω
- **Demonstrates:** every voltage a Texas electron passes through, with a tap load at each level (300 / 100 / 15 / 3 MW three-phase and a 10 kW house). The 69/12.47 kV transformer carries its **LTC 8 steps up (+5 %, 0.625 % per step)**; without it the service lands at 112 V, below ANSI C84.1 Range A.
- **Measured:** 345 kV **0.991 pu**, 138 kV **0.971**, 69 kV **0.959**, 12.47 kV **0.988**, service **0.980 pu = 117.4 V per leg**. All inside ERCOT 0.95–1.05 / ANSI C84.1 114–126 V; `--std-test` pins all five.
- **Demo:** `DEMO_WAVEFORM`, f_char 60. Probe: house (`COMP_RESISTOR` 5, term 0) — "amp" **332 V ±5 %**; source auto; **extras** the 138 / 69 / 12.47 kV taps (`COMP_RESISTOR` 1, 2, 3). Preset 5 ms/div, 100 kV/div, **Stack + Fit** — five bands, each with its own V/div in the tag (100 kV, 200 V, 50 kV, 20 kV, 5 kV per division).
- **V:** set the 69/12.47 kV transformer ratio back to 0.1807 (LTC neutral) ⇒ the service falls to ≈ 112 V, an ANSI violation — that is what the LTC is for. Double the 12.47 kV tap load ⇒ the distribution bus alone sags. **M:** any transformer ratio, any line length. **T:** dt auto; the probe-audit SMALL flag is expected (a 240 V trace at 100 kV/div — Fit is what makes it readable).

### 111. CREZ Wind Collector — two `ac_source` 29.3 kVpk at +6° (34.5 kV strings), each through 1 Ω + 5.3 mH (pad transformer + string cable), a `COMP_SPST_SWITCH` on string B, 6 mi collector cable (`COMP_TLINE` model 0, 0.15 + j0.12 Ω/mi), `xfmr_row` N = 10 (34.5/345 kV GSU), 30 mi 345 kV line, and the ERCOT grid as a second 281.7 kVpk source
- **Demonstrates:** how generation injects power — the strings are held 6° ahead of the grid, and that angle (not the magnitude) is what pushes ≈ 50 MW out. The consequence is collector **voltage rise**: the bus sits at **1.043 pu** while the grid end is at 1.00, which is the constraint that limits how much a string can produce.
- **Demo:** `DEMO_WAVEFORM`, f_char 60. Probe: collector bus (`COMP_TLINE` 0, term 0) — "amp" **28.04 kVpk ±5 %** (measured at the cable's far end); string A auto; **extras** the 345 kV sending end and the POI (`COMP_TLINE` 1, terms 0 and 1). `--std-test` pins the collector at 1.043 pu (inside the band, but 4.3 % up).
- **V:** **open the string-B switch** ⇒ export and the voltage rise both halve. Set the string phase to 0° ⇒ export stops and the collector falls below the grid. **M:** ERCOT interconnection requires 0.95 lead/lag pf at the POI; give a string a lagging load to see the bus drop instead. **T:** 5 ms/div.

### 112. 13.8 kV Industrial Service — 11.267 kVpk source, 1.2 Ω primary feeder, `xfmr_row` N = 0.30145 (13.8/4.16 kV), motor bus 5.77 Ω + 3.06 mH (2500 hp at 0.88 pf), `xfmr_row` N = 0.11538 (4.16 kV/480 V), 0.02 Ω shop feeder, 2.56 Ω + 0.84 mH (300 kVA at 0.95 pf)
- **Demonstrates:** the standard industrial ladder — medium voltage for the big motors, 480 V for the rest. 13.8 kV bus 0.981 pu, 4.16 kV motor bus **0.981 pu**, 480 V shop bus **0.974 pu**, all inside ANSI C84.1 Range A.
- **Demo:** `DEMO_WAVEFORM`, f_char 60. Probe: 480 V shop bus (`COMP_RESISTOR` 3, term 0) — "amp" **381.7 V ±5 %**; source auto; **extra** the 4.16 kV motor bus (`COMP_RESISTOR` 1). Preset 5 ms/div, 5 kV/div, Stack + Fit.
- **V:** halve the motor resistance (more load) ⇒ both downstream buses sag together. **M:** either transformer ratio; the primary feeder length. **T:** dt auto. SMALL flag expected (480 V at 5 kV/div; Fit handles it).

### 113. 240/120 V Service — 10.182 kVpk primary (12.47Y/7.2 kV), two `COMP_TRANSFORMER` N = 0.0166667 with primaries in parallel and secondaries in series, the joint grounded (centre tap); 0.02 Ω per leg and 0.02 Ω of neutral; 12 Ω on L1 (1.2 kW), 24 Ω on L2 (600 W), 12 Ω across L1-L2 (4.8 kW range)
- **Demonstrates:** the American split-phase service. L1 and L2 come out **180° apart** (opposite secondary polarity), so L1-L2 is 240 V. The neutral carries only the difference of the two 120 V legs (10 A − 5 A = 5 A), which is why NEC lets it be smaller.
- **Measured:** L1 **168.7 Vpk = 119.3 V rms (0.994 pu)**, L2 **169.1 Vpk = 119.6 V (0.997)**, neutral shift 0.14 V. Both inside ANSI C84.1 Range A; `--std-test` pins both.
- **Demo:** `DEMO_WAVEFORM`, f_char 60. Probe: L1 (`COMP_RESISTOR` 3, term 0) — "amp" **168.7 V ±5 %**; primary auto; **extras** L2 (`COMP_RESISTOR` 4, term 1) and the neutral conductor (`COMP_RESISTOR` 2). Preset 5 ms/div, 100 V/div, Stack + Fit.
- **V:** **neutral 0.02 → 5 Ω** (a corroded splice): L1 collapses and L2 rises past 126 V — the open-neutral failure that destroys appliances. Unbalance the two legs further and watch the neutral current grow. **M:** any load; the transformer ratio (a 7620 V primary tap).

### 114. 120 V Branch Circuits — 169.71 Vpk source feeding two 10 Ω loads (12 A each), one through 0.505 Ω (#14 Cu, 100 ft, both conductors: 2 × 100 × 2.525 Ω/1000 ft) and one through 0.200 Ω (#10 Cu)
- **Demonstrates:** NEC 210.19(A)'s 3 % branch-circuit guideline, side by side. **#14 lands at 114.2 V (4.8 % drop) — over the guideline; #10 at 117.7 V (2.0 %) — compliant.** Both are still inside ANSI C84.1's 110 V utilisation minimum, which is why this is a guideline and not a violation.
- **Demo:** `DEMO_WAVEFORM`, f_char 60. Probe: #14 load (`COMP_RESISTOR` 1, term 0) — "amp" **161.6 Vpk ±5 %**; panel auto; **extra** the #10 load (`COMP_RESISTOR` 3). Preset 5 ms/div, 50 V/div, Stack. `--std-test` pins #10 at 0.980 (compliant) and #14 at 0.952 as a **documented exception**.
- **V:** halve the load current, or shorten the #14 run to 50 ft ⇒ it comes into compliance. Push the load to 20 A ⇒ #14 drops to 8 %. **M:** conductor R (the table of AWG values is in the note).

### 115. AC Compressor Start — 339.41 Vpk (240 V) behind 0.20 Ω + 0.318 mH (transformer + 200 ft of rural service), 28.8 Ω of house load, a `fault_switch` contactor closing at 50 ms for 120 ms into 1.15 Ω + 5.30 mH (locked rotor: 104 A at 0.5 pf)
- **Demonstrates:** motor-start flicker. The panel falls from **333 Vpk to 310 Vpk — a 7 % dip to 219 V (109.6 V per leg)** for the duration of the start. IEEE 1453 and AEP distribution practice allow roughly 3 % for an infrequent start, so this service is undersized.
- **Demo:** `DEMO_WAVEFORM`, f_char 60. Probe: panel (`COMP_RESISTOR` 1, term 0) — "max" **336.4 V ±5 %** over the first 40 ms (before the contactor); utility auto; **extra** the motor branch (`COMP_RESISTOR` 2). Preset 20 ms/div, 200 V/div, Stack + Fit.
- **N:** CH2 visibly shrinks between 50 and 170 ms and CH3 (the motor branch) is only alive in that window. **V:** service R 0.20 → 0.05 Ω (a bigger transformer and conductor) ⇒ the dip drops under 2 %. Raise the motor R (a soft starter) ⇒ same. **M:** contactor timing via the pulse source.

### 116. Rooftop Solar Backfeed — 339.41 Vpk utility behind 0.25 Ω (25 kVA transformer + 150 ft drop), 57.6 Ω house load, and a `COMP_AC_CURRENT` of 44.8 Apk (31.7 A rms, 7.6 kW at unity pf) injecting at the PCC
- **Demonstrates:** export raises voltage instead of dropping it. I × Z lifts the PCC by 9.7 Vpk to **349.1 Vpk = 123.4 V per leg (1.029 pu)** — inside ANSI C84.1 Range A, but with only 2.6 V of headroom. IEEE 1547-2018 and the ERCOT DG rules require the PCC to stay in Range A while exporting.
- **Demo:** `DEMO_WAVEFORM`, f_char 60. Probe: PCC (`COMP_RESISTOR` 1, term 0) — "amp" **349.1 V ±5 %**; utility auto. Preset 5 ms/div, 100 V/div, Stack. `--std-test` pins 1.029 pu.
- **V:** double the inverter current (or the service resistance) ⇒ the PCC passes 126 V, which is where 1547's volt-var and volt-watt curtailment take over. Give the current source a phase angle to see volt-var absorbing instead. **M:** house load, service R.

### 117. 480Y/277 V Service — `three_phase_fanout` at 391.9 Vpk (277 V L-N, 480 V L-L), 0.03 Ω per-phase feeder, 3.62 Ω + 6.42 mH per phase (30 hp motor at 0.85 pf), plus 12.8 Ω of 277 V lighting on phase A only
- **Demonstrates:** the standard American commercial system, and why phase A sits lower than B and C (it carries the lighting as well as its share of the motor). Bus A **388.7 Vpk = 274.9 V L-N = 476 V L-L (0.992 pu)**, inside ANSI C84.1's 456–504 V Range A for a 480 V service. NEC 210.6(C) is what allows 277 V luminaires.
- **Demo:** `DEMO_WAVEFORM`, f_char 60. Probe: bus A (`COMP_RESISTOR` 1, term 0) — "amp" **388.7 V ±5 %**; the 3-phase source auto; **extras** buses B and C (`COMP_RESISTOR` 4 and 6). Preset 5 ms/div, 100 V/div, Stack — the three bands are 120° apart.
- **V:** delete the lighting ⇒ A matches B and C. Unbalance the motor ⇒ neutral current appears. **M:** row spacing is 220 px because the R-L loads are 160 px tall (a 140 px pitch ran the next feeder through them — caught by `--geom-test`).

### 118. 208Y/120 V Panel — `three_phase_fanout` at 169.71 Vpk (120 V L-N, 208 V L-L), 0.05 Ω branch conductors, loads 6 / 10 / 20 Ω (20 / 12 / 6 A), all returning through one 0.05 Ω shared neutral to ground
- **Demonstrates:** NEC 220.61. Because the phases are 120° apart the neutral carries the **vector** unbalance, √(a²+b²+c²−ab−bc−ca) = 12.2 A, not the 38 A arithmetic sum. The shared neutral lifts the panel neutral slightly, so the heavily loaded phase sags and the light one rises.
- **Measured:** bus A **168.3 Vpk = 119.0 V (0.992 pu)**, bus B 168.8 Vpk = 119.4 V — all inside Range A. `--std-test` pins bus A.
- **Demo:** `DEMO_WAVEFORM`, f_char 60. Probe: bus A (`COMP_RESISTOR` 1, term 0) — "amp" **168.3 V ±5 %**; source auto; **extras** buses B and C (`COMP_RESISTOR` 3 and 5). Preset 5 ms/div, 50 V/div, Stack.
- **V:** **neutral 0.05 → 1 Ω** and the three 120 V branches spread apart badly. Balance the loads ⇒ the neutral current goes to zero.

### 119. Power Factor Correction — 391.9 Vpk (277 V) source whose **return** passes through a 0.05 Ω shunt to ground, 1.727 Ω + 4.04 mH bus load (33 kVA at 0.75 pf lag), and a `COMP_SPST_SWITCH` (open) in series with 478 µF to ground
- **Demonstrates:** the shunt is in the supply return so a single-ended scope channel reads the **line current** (50 mV per amp), not a bus voltage — that is the only way an ammeter-style measurement works here. Bank open: 8.7 Vpk on the shunt = 174 Apk = **123 A rms** for 25 kW of real power. Close the switch and 478 µF supplies 13.8 kvar locally, so the same kW needs ≈ 95 A.
- **Demo:** `DEMO_WAVEFORM`, f_char 60. Probe: the shunt (`COMP_RESISTOR` 0, term 0) — "amp" **8.7 V ±8 %**; source auto. Preset 5 ms/div, 5 V/div, Stack + Fit.
- **V:** **close the cap-bank switch** ⇒ CH2 shrinks by about a fifth and moves into phase with the voltage. 956 µF over-corrects into a leading pf and the current climbs again. **M:** ERCOT/AEP tariffs price reactive power; NERC VAR-001 makes it a planning obligation.

### 120. Standby Generator Transfer — two 339.41 Vpk sources (utility, generator), each behind a `fault_switch` contactor (utility closed 0–50 ms, generator closed from 70 ms), feeding a common bus, 0.05 Ω feeder and an 11.52 Ω life-safety load (5 kW)
- **Demonstrates:** an **open-transition** transfer: the two sources are never closed together, which is what stops a generator being back-fed into the utility. The load is dead for 20 ms. NEC 700 allows 10 s for emergency systems, NEC 701 allows 60 s for legally required standby, and NFPA 110 Type 10 is the 10 s class.
- **Demo:** `DEMO_WAVEFORM`, f_char 60. Probe: load bus (`COMP_RESISTOR` 1, term 0) — "max" **328.8 V ±5 %** over 300 ms; utility auto; **extra** the generator (`COMP_AC_VOLTAGE` 1). Preset 20 ms/div, 100 V/div, Stack.
- **N:** CH2 is a clean 240 V sine, dead from 50 to 70 ms, then back. **V:** **overlap the contactors** (generator delay 70 → 40 ms) and the two sources fight through 0.1 Ω — the closed-transition case that needs synchronising. Widen the gap to see a longer outage. **M:** contactor timings via the two pulse sources.


### 121. N-1 Contingency — 281.7 kVpk source, two 200 mi 345 kV `COMP_TLINE` model 1 (12 + j110 Ω each) in parallel through a `COMP_SPST_SWITCH` (closed) into a 350 Ω load
- **Standard:** NERC TPL-001-5.1 / AEP FERC Form 715 — P0 0.95–1.05 pu, P1–P7 0.92–1.05 pu, >8 % deviation forces an engineering review.
- **Measured:** both circuits **0.970 pu**; open the breaker and the single circuit gives **0.925 pu** — below the P0 floor, inside the post-contingency envelope, 4.8 % deviation.
- **Demo/probe:** `DEMO_WAVEFORM` 60 Hz; output = load bus (`COMP_RESISTOR` 0, term 0), "amp" **273.3 kVpk ±5 %**; `--std-test` pins the P0 case. 5 ms/div, 100 kV/div.
- **V:** open/close the breaker live; lengthen a circuit to 300 mi to push P1 under 0.92.

### 122. IBR Ride-Through — 345 kV grid behind 20 Ω, 400 Ω local load, `fault_switch` (100 ms, 150 ms wide) into 8 Ω, a `COMP_SPST_SWITCH` inverter breaker and a 400 Apk `COMP_AC_CURRENT`
- **Standard:** NERC PRC-029-1 (from 1 Oct 2026), ERCOT NOGRR-245, IEEE 2800-2022 Table 2.1 — continuous 0.90–1.10 pu, 0.15 s at zero volts, active current restored within 1.0 s.
- **Measured:** POI 275.9 kVpk (0.98 pu) pre-fault, **80.7 kVpk ≈ 0.29 pu** during the fault, with the inverter still injecting.
- **Demo/probe:** output = POI (`COMP_RESISTOR` 1, term 0), "max" **275.9 kVpk ±5 %** over the first 90 ms; extra = the fault branch. 50 ms/div, Stack.
- **V:** open the inverter breaker for the legacy trip; widen the fault beyond 150 ms.

### 123. AEP BOLD vs Conventional — the same 150 mi 345 kV corridor at 600 MW built twice: 0.06 + j0.55 Ω/mi with 8 µS/mi, and 0.036 + j0.38 Ω/mi with 14.5 µS/mi, both `COMP_TLINE` model 2
- **Standard:** NERC FAC-008-5 and AEP BOLD. Zc = √(L/C): 262 Ω conventional, 162 Ω BOLD; SIL = V²/Zc = 454 MW vs 735 MW (+62 %); losses −40 %; no series capacitors, so no SSR.
- **Measured:** conventional **259.5 kVpk = 0.921 pu** (a documented past-SIL case), BOLD **278.5 kVpk = 0.989 pu**. Both pinned by `--std-test`.
- **Demo/probe:** output = the conventional bus (`COMP_RESISTOR` 0), "amp" **259.5 kVpk ±5 %**; extra = the BOLD bus (`COMP_RESISTOR` 1). Stack.

### 124. Extreme Temperature Derating — 12.47 kV feeder, a 6 Ω conductor with `ideal = false` and `temp_coeff` 4030 ppm/°C, 34.5 mH of reactance, a 150 Ω base load and a switchable 150 Ω summer block
- **Standard:** NERC TPL-008-1 R3–R4 (temperature coupled with load growth and derating) and PUCT 16 TAC 25.55.
- **Measured:** 9.75 kVpk (0.958 pu) at 25 °C; the conductor rises to 7.2 Ω at 75 °C; closing the summer block takes the bus to ≈ 0.915 pu.
- **Demo/probe:** output = feeder bus (`COMP_RESISTOR` 1, term 0), "amp" **9.75 kVpk ±5 %**.
- **V:** **drag the status-bar Tmp slider** — this is the only template driven by the environment temperature. Neither effect alone breaks Range A; together they do.

### 125. Facility Rating (limiting element) — 138 kV source into four series elements (2 Ω line, 0.05 Ω breaker, 0.02 Ω CT, 0.03 Ω buswork), a 199 Ω load (400 A) and a switchable 799 Ω block (500 A)
- **Standard:** NERC FAC-008-5 — the path rating is the rating of its most limiting element.
- **Ratings:** 800 kW / 20 kW / 4 kW / 25 kW average, entered as 2× peak limits because the simulator compares instantaneous dissipation. At 400 A everything is inside; at 500 A **only the CT crosses 100 %** (125 %) while the conductor sits at 63 %.
- **Demo/probe:** output = load bus (`COMP_RESISTOR` 4, term 0), "amp" **111.5 kVpk ±5 %**; `--std-test` pins 0.990 pu. Explicit ratings are exempt from the load-box conversion so the overload marker still appears.

### 126. Kron Reduction (Y to delta) — a Y network (three 10 Ω arms, loads 40 Ω and 25 Ω) and its delta equivalent (three 30 Ω arms, same loads), each with its own 120 V source
- **Method:** Y_red = Y_aa − Y_ab Y_bb⁻¹ Y_ba is the Schur complement; for one interior node it is exactly the Y→Δ transform, R12 = Ra + Rb + Ra·Rb/Rc = 30 Ω.
- **Measured:** Y side 91.38 V and 81.59 V; delta side **91.38 V and 81.59 V** — identical, which is the "effective resistance invariance" the reduction guarantees.
- **Demo/probe:** output = Y load 1 (`COMP_RESISTOR` 2), "amp" **91.38 V ±2 %**; extras = the delta load 1 (`COMP_RESISTOR` 6, overlays it exactly) and Y load 2. Stack.

### 127. R/X Ratio and Decoupling — a transmission branch (1 + j10.9 Ω, R/X = 0.09) and a feeder branch (11 + j7.3 Ω, R/X = 1.5), each with a 200 Ω load and a switchable mostly-reactive block
- **Method:** fast decoupled power flow assumes G ≪ B so that ΔP/|V| = B′Δθ and ΔQ/|V| = B″Δ|V|. Above R/X ≈ 1 the cross-coupling grows and the decoupled Jacobian diverges; granular per-bus axis rotation is the fix.
- **Demo/probe:** output = the transmission bus (`COMP_RESISTOR` 1), "amp" **168.8 V ±5 %**; extra = the feeder bus (`COMP_RESISTOR` 4). Stack.
- **V:** close each reactive block in turn and compare how far each bus moves — comparable on the feeder, var-dominated on the transmission branch.

### 128. Governor Droop & Swing Equation — three `sat_opamp` stages: an integrator with damping (133 kΩ inputs, 800 kΩ ∥ 10 µF), a unity inverter, and a 5 % droop lag (90 kΩ in, 300 kΩ ∥ 1 µF); a 0.5 V pulse at 0.2 s is a 0.05 pu load step
- **Standard:** NERC BAL-001-TRE-2 (deadband ±0.017/±0.034 Hz, droop 5 %, PFR performance ≥ 0.75) and the ERCOT ancillary-service stack.
- **Scaling:** 1 V = 1 Hz of deviation, 1 V = 0.1 pu of power. H = 4 s, D = 1 pu, Tch = 0.3 s.
- **Measured:** nadir **−0.168 Hz at ≈ 1.2 s**, settling at **−0.143 Hz** = −0.05/(1/R + D) — the analytic answer to three digits. UFLS first stage is 59.3 Hz, load resources 59.7 Hz.
- **Demo/probe:** output = U1 (`COMP_OPAMP` 0, term 2), metric **"min" −0.1432 ±5 %** over 4 s (a new metric added for this). 0.5 s/div, Stack + Fit.
- **V:** droop 5 → 10 % (U3 input 90 k → 180 k) doubles the deviation; H 4 → 2 s (U1 cap 10 → 5 µF) deepens and quickens the nadir.

### 129. Supervised Alarm Loop — 12 V RTU supply, 2.2 kΩ pull-up, 100 kΩ input, a `COMP_SPST_SWITCH` cable-integrity link, a 2.2 kΩ zone resistor shorted by a `fault_switch` contact (closed 0–4 s, open 4–7 s) and a 5.6 kΩ end-of-line resistor
- **Standard:** NERC CIP-014-2 R5 layers 2 (detect) and 5 (communicate); passive loops and fibre are used because wireless sensors false-alarm in substation EMI.
- **Measured:** normal **8.48 V**, alarm **9.20 V**, cable cut 12 V, short 0 V — four states on one pair, so neither failure mode looks like "all clear".
- **Demo/probe:** output = the RTU input (`COMP_RESISTOR` 1, term 0), "max" **8.482 V ±3 %** over 3 s. 1 s/div.
- **V:** open the integrity switch (cable cut → 12 V); short the pair; watch the contact open at 4 s.

---

## Result log

| # | Template | L | N | V | M | T | S | Notes / issue link |
|---|----------|---|---|---|---|---|---|--------------------|
| 1 | Voltage Divider | | | | | | | |
| 2 | LED w/ Resistor | | | | | | | |
| 3 | RC Low-Pass | | | | | | | |
| 4 | RC High-Pass | | | | | | | |
| 5 | RL Low-Pass | | | | | | | |
| 6 | RL High-Pass | | | | | | | |
| 7 | Series RLC | | | | | | | |
| 8 | Parallel RLC | | | | | | | |
| 9 | Wheatstone | | | | | | | |
| 10 | Half-Wave Rect | | | | | | | |
| 11 | Full-Wave Bridge | | | | | | | |
| 12 | Center-Tap Rect | | | | | | | |
| 13 | AC-DC Supply | | | | | | | |
| 14 | 120V→12V DC | | | | | | | |
| 15 | Zener Ref | | | | | | | |
| 16 | 7805 | | | | | | | |
| 17 | LM317 | | | | | | | |
| 18 | TL431 | | | | | | | |
| 19 | Voltage Follower | | | | | | | |
| 20 | Inverting Amp | | | | | | | |
| 21 | Non-Inverting Amp | | | | | | | |
| 22 | Summing Amp | | | | | | | |
| 23 | Difference Amp | | | | | | | |
| 24 | Transimpedance | | | | | | | |
| 25 | Instrumentation Amp | | | | | | | |
| 26 | Integrator | | | | | | | |
| 27 | Differentiator | | | | | | | |
| 28 | Comparator | | | | | | | |
| 29 | Window Comparator | | | | | | | OPEN (visual): input/pull-up wires drawn through Vref, R1, gnd3 bodies — needs re-route (feed input from a bus at x+200, rail at y-200) |
| 30 | Schmitt Trigger | | | | | | | |
| 31 | Precision Rectifier | | | | | | | |
| 32 | Peak Detector | | | | | | | OPEN (engine): with the ideal op-amp pinned at +15 V into D+10 µF, Newton does not fully converge each step (diode current at the solved voltages ≠ linearised value). Candidate for pnjlim junction limiting / relative convergence criteria (see docs/RESEARCH_SIMULATORS.md) |
| 33 | Sallen-Key LP | | | | | | | |
| 34 | Active Band-Pass | | | | | | | |
| 35 | Twin-T Notch | | | | | | | |
| 36 | Wien Bridge Osc | | | | | | | |
| 37 | RC Phase-Shift Osc | | | | | | | |
| 38 | Common Emitter | | | | | | | |
| 39 | Common Source | | | | | | | gate divider added |
| 40 | Common Drain | | | | | | | gate divider added |
| 41 | Multistage Amp | | | | | | | |
| 42 | Differential Pair | | | | | | | direct-coupled, 6 V bias. OPEN (visual): Rc2/emitter wires overlap Q2 terminals, emitter bus crosses RE body — needs re-layout (Q2 rot 0 at x+180, RE lower) |
| 43 | Current Mirror | | | | | | | |
| 44 | Push-Pull | | | | | | | |
| 45 | CMOS Inverter | | | | | | | |
| 46 | Constant Current Src | | | | | | | |
| 47 | Clamper | | | | | | | |
| 48 | RC Band-Pass | | | | | | | |
| 49 | LC Low-Pass | | | | | | | |
| 50 | Zener Clipper | | | | | | | |
| 51 | Voltage Doubler | | | | | | | |
| 52 | Relaxation Osc | | | | | | | |
| 53 | HW Rect + Cap | | | | | | | |
| 54 | 345 kV Line | | | | | | | |
| 55 | 138 kV Line + VAR | | | | | | | toggle cap bank live |
| 56 | 12.47 kV Feeder | | | | | | | |
| 57 | Pole Xfmr 120/240 | | | | | | | |
| 58 | Generator + GSU | | | | | | | |
| 59 | Grid: 18 kV to 240 V | | | | | | | |
| 60 | Ferranti (open line) | | | | | | | toggle reactor live |
| 61 | Tesla Coil | | | | | | | `--tesla-test` |
| 62 | Tesla Coil (big top) | | | | | | | `--tesla-test` |
| 63 | Tesla Coil (detuned) | | | | | | | `--tesla-test` (peak < 75 % of #62) |
| 64 | Line Model Ladder | | | | | | | 3 probe oracles |
| 65 | Line Drop Basics | | | | | | | |
| 66 | CT + 50/51 Overcurrent | | | | | | | 2 probe oracles; R_f 5 Ω vs the 1200 A note (see block) |
| 67 | 87 Line Differential | | | | | | | internal vs through fault, R_d oracle |
| 68 | 21 Distance Zone 1 | | | | | | | 2 probe oracles; move the fault via segment lengths |
| 69 | 50BF Breaker Failure | | | | | | | pulse-only (forced dt); 83 ms = healthy breaker |
| 70 | SIL Loading | | | | | | | toggle 2 × SIL live |
| 71 | Series Compensation | | | | | | | toggle bypass live |
| 72 | 765 kV Line (AEP) | | | | | | | 200 kV/div |
| 73 | 3-Phase Y Balanced | | | | | | | Stack view; neutral ≈ 0; try R_n 1 mΩ / 1 MΩ (no change) |
| 74 | 3-Phase Unbalanced | | | | | | | neutral 20.83 Vpk oracle; R_n 1 mΩ (0 V) / 1 MΩ (~144 V, 50 V/div) |
| 75 | 3-Phase 345 kV Line | | | | | | | 264 kVpk per phase; unbalance one load for zero-sequence |
| 76 | 3-Phase 6-Pulse Rect | | | | | | | plus-bus max 169.3 V; 360 Hz ripple; add 100 µF |
| 77 | Bistable (Schmitt) | | | | | | | X-Y hysteresis loop; R1/R2 set ±7.5 V; `ideal=true` kills it |
| 78 | Triangle/Square Gen | | | | | | | `--osc-test` 5000 Hz @ dt 200 ns; R/C = f, R1/R2 = amplitude |
| 79 | Function Generator | | | | | | | FFT: 3rd harmonic > 30 dB down; re-scale bias V after R2 change |
| 80 | Colpitts (MOSFET) | | | | | | | `--osc-test` 712 kHz @ dt 5 ns (measured 710); C1 → 2 nF = 616 kHz (note says 581 — see block) |
| 81 | Ring Oscillator | | | | | | | `--osc-test` 145 kHz @ dt 20 ns (measured 139); per-stage C retune; gates have no currents |
| 82 | Hartley (MOSFET) | | | | | | | `--osc-test` 503 kHz @ dt 5 ns (measured 557, ±25 %); coupling cap + device C pull f; no DC path for the gate through L2 |
| 83 | Clapp (MOSFET) | | | | | | | `--osc-test` 1.744 MHz @ dt 2 ns (measured 1.76); C3 47 pF = 2.43 MHz; C1 × 2 moves f only −2 % |
| 84 | Thevenin Equivalent | | | | | | | 3.00 V oracle; R_L edits 1 k / 10 k / open / short (1.875 / 4.92 / 6.00 V / 2.73 mA) |
| 85 | Superposition | | | | | | | 7.333 V oracle; zero each source (6.00 / 3.33 / 5.33 V); current source rotated 180° — unrotated gives 4.67 V |
| 86 | RC Step Response | | | | | | | cursors at 63 % = 1.00 ms; 2.2 τ rise; R × 2 no longer settles (4.59 V) |
| 87 | RL Step Response | | | | | | | V_R = 100 · i_L, τ 100 µs; inductor now theta 0.6; DCR lowers the 5 V final |
| 88 | RLC Step (Ringing) | | | | | | | 9.53 V first peak oracle at the 50 µs/div preset dt (1 µs); ring period 199 µs by cursors; dt ≤ 2 µs |
| 89 | RLC Damping Ladder | | | | | | | Stack view, 3 probes; critical row 5.0 V no-overshoot oracle; R 500 ⇒ 1.7 % overshoot (oracle edge) |
| 90 | Op-Amp Saturation | | | | | | | 15 V clip oracle; extra probe on the − input: 0.45 V pulses while clipped; 1 Vpk ⇒ clean |
| 91 | Single-Tuned Amplifier | | | | | | | 4.5 V ±50 % oracle at f0 = 100.06 kHz; retune C / L / Rq; dt ≤ 100 ns; SMALL flag at the sweep start is expected |
| 92 | Common Base | | | | | | | 1.88 V ±30 % oracle, in phase; 50 Ω in series with the source ⇒ 1/3 lost; Re 1.5 k saturates |
| 93 | Darlington Follower | | | | | | | 0.91 ±12 % oracle; source 10 k / 1 M ⇒ 0.99 / 0.50; delete Q2 ⇒ 0.09; β halved ⇒ 0.71 |
| 94 | SR Latch (NOR) | | | | | | | Q max 5 V at 0.5 ms oracle (caught the S/R swap); Stack 4 channels; overlap S = R is a documented race; pulse-only dt |
| 95 | Power Plant (3-phase) | | | | | | | 259.6 kVpk ±6 %; open a breaker live; `l_series` 1.84 mH ⇒ ~150 kV; r_series stays in mΩ (18 kV side); fan-out 20 px trap |
| 96 | Transmission Substation | | | | | | | 103 kVpk ±8 % banks open; close banks one at a time ⇒ +5.6 % per phase, 270 Hz bump; open a breaker; 12.2 µF over-compensates |
| 97 | Push-Pull Output | | | | | | | 3.3 V max oracle; 20 pF → 1 nF ramps; delete the PMOS ⇒ floats high |
| 98 | Open-Drain + Pull-up | | | | | | | 3.3 V max; τ 470 ns rise vs instant fall; 1 nF never recovers |
| 99 | Open-Collector Level Shift | | | | | | | 5 V max; V_OL 20 mV; **BJT model fix** (B–C junction in ideal mode) found here |
| 100 | I2C Bus (wired-AND) | | | | | | | 3.3 V max; SDA = NOT(master OR slave); 3 channels Stack |
| 101 | I2C Level Shifter | | | | | | | 5 V max; 3.3 V side extra; works with 1.8 V gate rail |
| 102 | GPIO Input + Debounce | | | | | | | 3.3 V max; pin / RC / output bands; 50 Hz press, τ 1 / 2 ms |
| 103 | Low-side Switch + Flyback | | | | | | | 12.6 V clamp max; L/R 200 µs; 50 Ω rated 5 W (burn-test) |
| 104 | High-side PMOS Switch | | | | | | | 11.8 V max; gate band 12/0 V; 100 Ω rated 3 W |
| 105 | SPI Lines | | | | | | | 1.65 V amp at the load; 4 bands; 50 MHz collapses; demo run = 6 periods |
| 106 | UART 5 V ↔ 3.3 V | | | | | | | 3.33 V max at RX; 4 bands; threshold 3.5 V case |
| 107 | RS-485 Differential Link | | | | | | | 2.5 V amp at the receiver with 1 V common-mode noise; A/B far-end bands |
| 108 | SPMI Bus (1.8 V) | | | | | | | 0.9 V amp at SDATA load; 3 bands; 26 MHz still square |
| 109 | 69 kV Subtransmission | | | | | | | 53.9 kVpk oracle; 0.957 pu (ERCOT PG 4); 25 MVA -> 0.946 violation |
| 110 | Texas Voltage Ladder | | | | | | | 5 buses pinned by --std-test: 0.991 / 0.971 / 0.959 / 0.988 pu and 117.4 V; LTC neutral -> 112 V |
| 111 | CREZ Wind Collector | | | | | | | collector 1.043 pu (voltage rise); open string B; 6 deg angle sets the export |
| 112 | 13.8 kV Industrial Service | | | | | | | 4.16 kV 0.981 pu, 480 V 0.974 pu; SMALL flag expected at 5 kV/div |
| 113 | 240/120 V Service | | | | | | | L1 119.3 V, L2 119.6 V, 180 deg apart; neutral 5 ohm = the open-neutral failure |
| 114 | 120 V Branch Circuits | | | | | | | #14 114.2 V (4.8 %, documented NEC exception), #10 117.7 V (2.0 %) |
| 115 | AC Compressor Start | | | | | | | 7 % dip (333 -> 310 Vpk) at 50 ms; service R 0.20 -> 0.05 fixes it |
| 116 | Rooftop Solar Backfeed | | | | | | | PCC 1.029 pu (123.4 V) exporting 7.6 kW; double it to pass 126 V |
| 117 | 480Y/277 V Service | | | | | | | bus A 476 V L-L (0.992 pu); phase A lower because it carries the lighting |
| 118 | 208Y/120 V Panel | | | | | | | 119.0 V on the 20 A phase; neutral carries 12.2 A, not 38 A (NEC 220.61) |
| 119 | Power Factor Correction | | | | | | | shunt in the supply return: 123 A -> 95 A when the bank closes |
| 120 | Standby Generator Transfer | | | | | | | 20 ms open transition; overlap the contactors to see them fight |
| 121 | N-1 Contingency | | | | | | | P0 0.970 pu, P1 0.925 pu, 4.8 % deviation (TPL-001-5.1) |
| 122 | IBR Ride-Through | | | | | | | POI 0.29 pu for 150 ms, inverter keeps injecting (PRC-029-1) |
| 123 | AEP BOLD vs Conventional | | | | | | | Zc 262 -> 162 ohm, SIL +62 %, 0.921 vs 0.989 pu |
| 124 | Extreme Temperature Derating | | | | | | | 6.0 -> 7.2 ohm on the Tmp slider; summer block takes it to 0.915 pu |
| 125 | Facility Rating | | | | | | | only the CT crosses 100 % at 500 A (FAC-008-5) |
| 126 | Kron Reduction | | | | | | | Y and delta boundary voltages identical: 91.38 / 81.59 V |
| 127 | R/X Ratio and Decoupling | | | | | | | R/X 0.09 vs 1.5; why FDPF diverges on feeders |
| 128 | Governor Droop & Swing Equation | | | | | | | nadir -0.168 Hz, settles -0.143 Hz = -0.05/(1/R+D) (BAL-001-TRE-2) |
| 129 | Supervised Alarm Loop | | | | | | | four states on one pair: 8.5 / 9.2 / 12 / 0 V (CIP-014-2) |
| 130 | MOSFET Transfer Curves | | | | | | | 0.1886 max (2N7000 at Vgs 4 V: 189 mA through the 1 ohm sense) |
| 131 | MOSFET Output Curves | | | | | | | 0.1896 max (Vgs 3.5 V curve: 95 mA through the 2 ohm sense) |
| 132 | MOSFET Tuned Amplifier | | | | | | | 1.2458 amp (gain peaks as the sweep passes the 100 kHz tank) |
| 133 | Common Gate (MOSFET) | | | | | | | 0.5519 amp (common gate: 20 mV in, g_m R_D = 28x, in phase) |
| 134 | Cascode (MOSFET) | | | | | | | 0.3553 amp (cascode: 10 mV in, gain 36 with almost no Miller) |
| 135 | MOSFET Differential Pair | | | | | | | 0.3943 amp (one drain of the pair, 20 mV antiphase drive) |
| 136 | MOSFET Current Mirror | | | | | | | 6.2820 max (mirrored drain sits mid-rail, load current copied) |
| 137 | CMOS Inverter (VTC) | | | | | | | 5.0 max (inverter reaches the full rail) |
| 138 | CMOS NAND (transistor level) | | | | | | | 5.0 max (NAND output pulls to the rail unless both inputs are high) |
| 139 | Transmission Gate | | | | | | | 5.0 max (transmission gate passes the whole rail); 4.266 max (the lone NMOS stops one threshold short - the point of the template) |
| 140 | Lissajous Figures | | | | | | | 5.0 amp (CH2 of the Lissajous pair: 5 V at twice CH1's frequency) |
| 141 | X-Y Plotter (upload) | | | | | | | 4.2532 amp (the y table drives the full 5 V, so the shape fills the screen) |
| 142 | Buck Converter | | | | | | | 5.5152 absmean (Vout = D Vin minus the switch and diode drops) |
| 143 | Boost Converter | | | | | | | 9.0353 absmean (Vin/(1-D) minus the diode drop) |
| 144 | Buck-Boost Converter | | | | | | | 12.3182 absmean (-D/(1-D) Vin = -12 V (magnitude)) |
| 145 | Cuk Converter | | | | | | | 13.3024 absmean (settles near -12 V; closer since the DCR history fix, ripple still coarse (ROADMAP)) |
| 146 | Two-Phase Interleaved Buck | | | | | | | 5.5145 absmean (same 6 V rail, ripple shared between two phases) |
| 147 | Power Delivery Network | | | | | | | 1.5921 absmean (1.8 V rail sagging under the load step (deeper since the DCR history fix)) |
| 148 | Input vs Output Capacitance | | | | | | | 5.0 absmean (the input-capacitor rail) |
| 149 | Impedance Matching | | | | | | | 1.0 amp (matched 50 ohm load takes half the source voltage) |
| 150 | Signal Reflections | | | | | | | 5.0101 max (open far end doubles the incident 2.5 V step) |
| 151 | Loop Stability & Phase Margin | | | | | | | 4.9995 amp (uncompensated stage: x10 on a 1 Vpp step) |
| 152 | Ideal vs Real Source | | | | | | | 5.0 dc (ideal source: 5.000 V into 1k, no droop); 4.1667 dc (real source into 1k: 5 x 1000/1200); 1.6667 dc (same source into 100 ohm: 5 x 100/300) |
| 153 | Ideal vs Real Diode | | | | | | | 0.30 max (ideal diode: 1 Vpk - 0.7 V brick wall); 0.486 max (Shockley: soft knee near 0.52 V leaves 60 % more) |
| 154 | Ideal vs Real Capacitor | | | | | | | 0.125 amp (ideal 5 uF: I(T/2)/C = 250 mVpp triangle); 0.1495 amp (ESR 0.5 ohm adds a +/-25 mV square to the triangle); 0.2225 amp (ESR 2 ohm: +/-10... |
| 155 | Ideal vs Real Inductor | | | | | | | 8.94 max (lossless L: zeta = 0.05, overshoot to ~9.3 V (theta method shaves 3 %)); 6.86 max (DCR 50 ohm: zeta = 0.30, overshoot exp(-pi zeta/sqrt(1... |
| 156 | Ideal vs Real Op-Amp | | | | | | | 0.5 amp (ideal op-amp: gain 10 at any frequency); 0.354 amp (GBW 1 MHz at Acl 10: -3 dB at exactly 100 kHz); 1.25 amp (slew limited: a triangle of ... |
| 157 | Ideal vs Real BJT | | | | | | | 7.28 dc (no Early effect: V_C = 12 - beta I_B x 4.7k); 6.874 dc (V_AF = 80 V: (1 + V_CE/V_AF) adds ~9 % of collector current) |
| 158 | Ideal vs Real MOSFET | | | | | | | 7.05 dc (square law: I_D = K V_ov^2/2 = 2.25 mA into 2.2k); 5.652 dc (lambda = 0.05: V_D solves 12 - 2.2k I_D (1 + lambda V_D)) |
| 159 | Op-Amp Error Sources | | | | | | | -0.8892 dc (100 (V_os - I_B (100k - 990)) with the switch open) |
| 160 | Named Parts: MOSFET Switches | | | | | | | 0.1442 dc (2N7000: 12 x 1.2 / (100 + 1.2) at V_GS = 10 V); 0.234 dc (2N7002); 0.00526 dc (IRF540N); switch doubles the drop |
| 161 | Ceramic DC Bias | | | | | | | 0.03125 amp (10 uF unbiased: I(T/2)/C = 62.5 mVpp); 0.0625 amp (2 V bias halves it: twice the ripple); 0.1094 amp (5 V bias leaves 2.86 uF: 3.5x th... |
| 162 | 555 Astable | | | | | | | 2.475 amp (the block swings its output rail to rail: 0 to ~5 V) |

(Rows 130-162 cover the MOSFET amplifier set, transistor-level CMOS, the X-Y and
arbitrary-waveform pair, the hardware-engineering lab, the ideal-vs-real comparisons and
the 555 built as a subcircuit; their notes are the `--probe-test` oracles, so a row and
its check cannot disagree.)


(96 blocks = the 96 `CIRCUIT_*` entries in `include/circuits.h` excluding `CIRCUIT_NONE`/`_COUNT`; #48-#65 follow the enum order after `CIRCUIT_PHASE_SHIFT_OSC`, #66-#72 the enum order after `CIRCUIT_DC_LINE_DROP`, #73-#81 the enum order after `CIRCUIT_HV_765_LINE`, #82-#90 the enum order after `CIRCUIT_RING_OSC`, #91-#96 the enum order after `CIRCUIT_OPAMP_SAT`.)
