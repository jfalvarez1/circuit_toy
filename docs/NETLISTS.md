# Netlists

Circuit Playground opens SPICE-style netlists with one part per line. This page covers the part syntax, the solver options and the command-line traces.

[Open a netlist](#open-a-netlist) · [SPICE files](#spice-files) · [Capture settings](#capture-settings) · [Part syntax](#part-syntax) · [Warnings](#warnings) · [Command-line traces](#command-line-traces) · [How the solver steps](#how-the-solver-steps) · [Vendor subcircuits](#vendor-subcircuits) · [Verilog-A models](#verilog-a-models) · [Convert a file](#convert-a-file)

## Open a netlist

Press **Load** and pick the file, or drop it on the window. It takes the place of the circuit on the sheet, and Ctrl+Z brings that back. From the command line:

```powershell
./build/circuit-playground.exe --netlist examples/ee-review/01.01-loaded.cir
```

**Load** opens `.cir`, `.sp`, `.spi` and `.net` files as netlists. A file that holds only models goes through [**SPICE**](#vendor-subcircuits) instead.

The files in [hard-cases](../examples/hard-cases) are small circuits that are hard to solve, each with its right answer in the notes. The [four example files](../examples/ee-review) cover source loading, a jumper and phase lag. For the EE Review course circuits, see the [import guide](EE_DIRECT.md), the [32 lab experiments](EE_LABS.md) and the [18 companion experiments](EE_EXAMPLES.md).

A file with a `.scope` line opens paused after the capture. Press **Run** to continue or **Reset** to start again.

## SPICE files

A circuit file written for LTspice, PSpice or ngspice opens the same way. Every part in it lands on the sheet, where you can see and change it. A part from inside a subcircuit keeps its path in its name, so `R1` in `X2` becomes `R1.X2`. A deck with `.tran 1m` opens with a 1 ms capture, and each `V(net)` on a `.print`, `.plot`, `.probe` or `.save` line gets a probe, up to eight.

| Kind | What is read |
|---|---|
| Commands | `.param`, `.func`, `.subckt` with parameters and nesting, `.model` including `AKO`, `.include`, `.lib`, `.hdl`, `.global`, `.temp`, `.ic`, `.tran` with `uic`, and `temp`, `tnom`, `reltol` and `maxstep` from `.options` |
| Parts | `R C L K V I E G F H B D Q M J S W T X`, and `U` for the digital parts described below |
| Sources | `DC`, `AC`, `SIN`, `PULSE`, `PWL` with `REPEAT`, `EXP`, `SFFM`, formulas as `VALUE`, `TABLE`, `POLY` or `V=...` on a `B` line, and transfer functions as `LAPLACE` |
| Models | `D`, `NPN`, `PNP`, `NJF`, `PJF`, `VDMOS`, `NMOS` and `PMOS` of level 1 and 3 (level 2 runs as level 1, noted in the message), BSIM3 (level 7, 49 or 53, and 8 up to version 3) and BSIM4 (level 14 or 54, and 8 from version 4 or with `TOXE`), `SW`, `CSW`, `VSWITCH`, `ISWITCH` |

The message after opening names whatever was left out. Not supported:

- Encrypted models. Only the program that a model was encrypted for has the key, so its maker has to supply an open version. The message names each one, and nothing inside it is read
- MOSFET models other than those above, such as level 6
- BSIM4 cards in bins (`nch.1`, `nch.2`, ...) chosen by the size of each transistor, and `TRNQSMOD=1`
- Sources given by a table of their frequency response, `FREQ`
- Capacitors and inductors given as a formula
- Transmission lines whose shield is not grounded
- Digital parts other than those under **Digital parts** below: tri-state parts, `LOGICEXP`, `PINDLY`, delay lines, converters and memories
- A separate body connection on a MOSFET that has no model card. With a card, the body moves the threshold and has its own diodes
- `.dc`, `.tf`, `.four`, `.sens` and `.pz`. `.ac` and `.noise` are run only for a [measurement](#measurements-and-steps) or a `.step`. Without one, a [Bode plot](EDITOR_AND_SCOPE.md#bode-plots) shows the same. `.nodeset` is ignored, which can matter in a circuit with more than one resting state. The message after opening the file names each one it had

**Formulas.** `B1 out 0 V=V(a)*sin(6283*time)` sets a voltage and `B1 0 out I=1m*V(a,b)^2` a current. A formula can read `V(net)`, `V(a,b)`, `I(V1)`, `time` and `temp`, and use the usual functions along with `if`, `limit`, `min`, `max` and `table`. `if(x, y, z)` gives `z` where `x` is 0 and `y` everywhere else. `^` is a power and `log` is the natural logarithm. Where a file defines neither, `VT` is the thermal voltage kT/q and `GMIN` is 1 pS. In a formula `temp` and `VT` follow the circuit's temperature. In a value that has to be a number, such as a gain or a `.model` parameter, they are taken once at the nominal temperature, which is 27 °C unless `tnom` says otherwise. A `table` is read in the order of its points. A point whose `x` is no larger than an earlier one ends no segment and only sets where the next segment starts. Select the source and edit **Formula** in **Properties** to change it.

**Transfer functions.** `E1 out 0 LAPLACE {V(in)} = {1/(1+s*1u)}` can be any ratio of polynomials in `s`, up to the 12th power, times delays such as `exp(-s*2u)`. It becomes capacitors, sources and delay lines with the exact same response, so its output follows the error control like any other net. One more power of `s` above the line than below gives a derivative. `ddt(x)` and `sdt(x)` in the formula of an imported file work the same way.

**Libraries and parameters.** `.lib models.lib fast` reads only the part between `.lib fast` and `.endl` in that file. Of two `.param` lines with the same name, the last one counts.

**Ground net.** In a file with a net `0` or `gnd`, a net called `ground` is treated as an ordinary net.

**Settings of one part.** `TEMP=100` or `DTEMP=20` sets the temperature of one resistor, capacitor, inductor, diode, JFET or MOSFET. A bipolar transistor stays at the circuit's temperature, and the message names it. `M=2` puts two parts in parallel on `R`, `C`, `L`, linear `G`/`F`, and `.model` `D`, `Q`, `J`, `M` (not `X` subcircuits, `V`/`I`/`E`/`H`/`B` sources, switches or lines).

**Starting values.** `.ic V(n)=2` holds net `n` at 2 V while the operating point is found, then lets go. The net's label shows the value. `IC=2` on a capacitor holds the voltage across it the same way, with or without `uic`. With `uic` on the `.tran` line, an inductor starts from the current its `IC=` gives.

**Currents.** `I(R3)` or `I(D1)` in the formula of an imported file puts a source of 0 V in series with that part to measure it. In a netlist typed for this program, `I()` takes a voltage source or an inductor.

**Digital parts.** A `U` line such as `U1 AND(2) $G_DPWR $G_DGND a b y T1 IO_STD` becomes a [logic cell](#other-parts). The gates `BUF`, `INV`, `AND`, `NAND`, `OR`, `NOR`, `XOR` and `NXOR` are read with up to eight inputs, as are `DFF`, `JKFF`, `DLTCH` and `SRFF`, and a `STIM` source of one bit with its `REPEAT` or `GOTO` loop, which changes level at the moment the file gives, with no ramp. Delays are the typical ones of the `UGATE`, `UEFF` or `UGFF` card, or the least or greatest with `MNTYMXDLY`. A net that only digital parts are on carries 0 V or 1 V. On a net that other parts share, an input reads the levels and an output has the resistances of the file's `UIO`, `DINPUT` and `DOUTPUT` cards. Without those cards it is a 5 V logic family that reads 0 below 0.8 V and 1 above 2 V. The supply is 5 V from `$G_DPWR` to `$G_DGND` unless the file drives those nets itself.

A file may call gate blocks that it does not hold: `AND2` to `AND8`, `NAN2`, `OR2`, `NOR2` and so on, `BUF`, `INV` and `XOR`, and the D flip-flops from `DFF` to `DFFCRSH`, where `C` adds a clock enable, `R` a clear, `S` a preset and `H` makes those two act when high. None of them has a delay. A block in **My Circuits** with one of these names is used in its place.

Three things differ from a simulator with an unknown logic state. A flip-flop that nothing has set starts at 0. An output on a shared net changes at once, where the card's switching time would spread the edge over a few nanoseconds, and the fraction of a picofarad it adds is left out. Set-up, hold and pulse-width checks are not made.

**Temperature.** Model cards are for 27 °C unless `.options tnom` or a card's `TNOM` / `T_MEASURED` says otherwise. Junction capacitances, saturation currents and MOSFET thresholds follow silicon's band gap from there to the circuit's temperature. A file with `.temp`, `.options temp` or `tnom`, `.model` cards, resistors with `TC1` or `TC2`, or formulas using `temp` or `vt` sets the circuit temperature (27 °C unless `.temp` or `.options temp` names one); other files follow the **Tmp** slider.

## Capture settings

| Line or switch | Effect |
|---|---|
| `.scope 10u steps=100000 collector` | Captures 10 µs of the node `collector` at 100 ps per sample. Use 400 to 100,000 steps. Without a count it starts at 16,000 and can increase to resolve short pulse edges |
| `.option adaptive` | Stops with an error if one sample needs more than 4096 internal steps. By default, the solver takes the rest of a sample in one step after 4000 and reports it |
| `.option fixed_step` | Turns error control off and takes exactly one step per sample, even across an edge |
| `.option reltol=1e-5` | Sets how much error a solver step may leave, as other SPICE programs write it. 0.001 is the usual setting and what a netlist without the line gets. A smaller number takes more steps and leaves less error. A value from 1e-7 to 0.01 is used as given, and one outside is held to the nearer end |
| `.option maxstep=2u` | No solver step is longer than this. It is the **Max step** of **Properties**. The fourth number of `.tran` sets the same when it is shorter than the run, and the smaller of the two counts. The scope then takes a sample at least that often |
| `.option trapezoidal` | Keeps capacitors and inductors on the trapezoidal rule through jumps too, so currents may ring after an edge |
| `.option zero_inductors` | Starts an LC circuit from zero inductor current |
| `.option electrical_only` | Turns off self-heating and hides the heat columns |
| `--scope "5m steps=20000 in out"` | Overrides the `.scope` line |
| `--no-ac-preview` | Runs the transient without the preview tone described below |
| `--external-mos-caps` | Leaves out the built-in gate capacitance of every non-ideal MOSFET |

**Pulses that come once.** `PULSE` with a period of 0, or without one, fires a single time. A negative period is refused.

**AC sources in a transient.** A source with only an AC magnitude plays a 60 Hz preview tone. With `--no-ac-preview`, a line such as `VIN in 0 DC 2 AC 1m` holds at 2 V and the 1 mV applies only to the AC sweep. `SIN` and `PULSE` waveforms play either way.

**What could not be read.** A line that cannot be read is left out, and the message names the first one and why. A resistor or source whose value is no number is left out too: `R1 a b lots` does not become 1 kΩ. So is a part with a setting it does not have, one that is there twice, or a value it cannot take, such as `VOS=5` on an `LM741`. A transistor, MOSFET or diode whose model name is not known is placed as the generic part of its kind, and the message names it. A JFET with no model is left out.

## Measurements and steps

`.meas` works out a number when a run is over, and `.step` makes a run for each value of something. Open a file with either and the [Measurements window](EDITOR_AND_SCOPE.md#measurements) shows the results. [damping.cir](../examples/measurements/damping.cir) is a small example.

```
.param r=20
.step param r list 5 10 20 40 80
.meas tran peak MAX V(out)
.meas tran overshoot PARAM 100*(peak/5-1)
.meas tran rise TRIG V(out)=0.5 RISE=1 TARG V(out)=4.5 RISE=1
```

| Measurement | Result |
|---|---|
| `FIND x AT=1m`, `FIND x WHEN a=b` | The value of `x` at a time, or when `a` meets `b` |
| `DERIV x AT=1m` | Its slope there |
| `WHEN a=b` | The time at which they meet |
| `MAX`, `MIN`, `PP`, `AVG`, `RMS`, `INTEG` | Over the whole run, between `FROM=` and `TO=`, or from `TRIG` to `TARG` |
| `MAX_AT`, `MIN_AT` | Where the highest or the lowest value is |
| `TRIG a=b TARG c=d` | The time from one event to the other |
| `PARAM x` | A formula with the results of other measurements |

- `RISE=2`, `FALL=2` or `CROSS=2` picks the second crossing, and `LAST` the last one. `TD=1m` ignores everything before 1 ms.
- The word after `.meas` is the analysis: `tran`, `ac`, `noise` or `op`. Each needs its own line in the file, such as `.ac dec 50 10 1meg`.
- Over frequency, a voltage has a size and a phase. `mag`, `db`, `ph`, `re` and `im` pick one of them. Without one, `MAX`, `MIN`, `PP`, `AVG`, `RMS` and `INTEG` work with the size, and `WHEN` with the real part.
- Between two steps of the solver a value lies on a straight line. Over frequency the circuit is solved again at the exact place.
- `AT`, `FROM` and `TO` count from the start of the run, also when `.tran` begins to save later. A run takes 20 ps to 10<sup>7</sup> s.
- If a result has the name of a `.param`, the other measurements read the result.
- A run that stops early has no results from the analysis that stopped.

| Step | Runs |
|---|---|
| `.step param r list 1k 2k 5k` | These values of a `.param` |
| `.step param r 1k 5k 1k` | From 1 kΩ to 5 kΩ, 1 kΩ apart |
| `.step dec param r 1k 100k 5` | Five values for each factor of ten. `oct` counts factors of two |
| `.step temp -40 85 25` | Temperatures in °C |
| `.step V1 list 9 12 15` | The voltage of a steady source |
| `.step NPN QX(BF) list 50 100 200` | A value on a `.model` card |

With several `.step` lines every combination is run, up to 1000 in all, and the first line changes fastest. A stepped value has to leave the same parts in the circuit. A change on the sheet counts in every run, except in the values that are stepped.

## Part syntax

### Diodes

- `D1 a k DIODE IS=2.52n N=1.752 CJO=4p VJ=1 M=0.4 TT=20n` sets the junction current, depletion capacitance and forward transit time. `TT=0` turns off diffusion charge.
- The `1N4148` preset uses those values. They come from a [published model example](https://leda.elfak.ni.ac.rs/education/PEK_Elektronika/literatura/predavanja%20EKS/2019-20/05/LTSpice%20-%20uputstvo.pdf#page=7), with an assumed 1 V junction potential. Series resistance is not modeled; reverse breakdown is at 100 V.
- `D1 0 out VARACTOR CJO=50p VJ=0.75 M=0.5` is a tunable diode. Its reverse-bias capacitance is `CJO / (1 + Vreverse / VJ)^M`, so this one falls from 50 pF at 0 V to 25 pF at 2.25 V. Read **Last C** in **Properties** after a run.
- `D1 a k LED VF=2` is an LED that drops `VF` at 20 mA. `D1 a k PHOTODIODE LIGHT=70u` is a BPW34, and `LIGHT` is its current in full light. `D1 a k TUNNEL_DIODE` is a 1N3712. Options on `LED` and `PHOTODIODE` may be left out.

### Bipolar transistors

| Parameter | Example | Meaning |
|---|---|---|
| `VAF` | `Q1 c b e EM_2N3904 VAF=100` | Forward Early voltage in volts |
| `IKF`, `IKR` | `Q1 c b e EM_NPN IKF=50m IKR=0.5m` | Forward and reverse [high-current gain roll-off](https://www.mathworks.com/help/simscape-electrical/ref/spicenpn.html). Leave either out to keep that direction unchanged |
| `KF`, `AF` | `Q1 c b e GP_NPN KF=1f AF=1.2` | [Flicker noise](DEVICE_MODELS.md#noise). Diodes, JFETs and MOSFETs take them too |
| `PMAX` | `Q1 c b e NPN PMAX=5` | Power rating at 25 °C in watts, derated linearly to zero at 150 °C |

- `2N3904` and `2N3906` follow the typical data sheet curves. [Device models](DEVICE_MODELS.md#bipolar-transistors) lists their limits.
- `Q1 c b e NPN_DARLINGTON BF=50k` and `PNP_DARLINGTON` are [Darlington pairs](DEVICE_MODELS.md#darlington-pairs), with an unknown power rating unless you give `PMAX`. `MPSA14` and `MMBTA64` are the same two with the 625 mW and 225 mW of their data sheets. `BF` is the gain of the pair. The other values of a SPICE transistor card, such as `IS`, `VAF`, `IKF`, `TF` and `CJC`, set each of the two transistors, except `RB`, `RBM`, `IRB` and `RC`, which a pair does not have.
- `EM_NPN`, `EM_PNP`, `EM_2N3904` and `EM_2N3906` are the simplified models from the EE Review course. They use its fixed 25.852 mV thermal voltage, so choose another model for a temperature sweep.

### MOSFETs

Give the gate capacitance as a geometry or as lumped values, not both. The body connects to the source, except in the last two forms. `M1 d g s b NMOS` is read too, and the message says so if `b` is another net than `s`.

| Form | Meaning |
|---|---|
| `M1 d g s NMOS W=1m L=1u TOX=20n CGSO=100p CGDO=200p` | Gate geometry: oxide thickness in metres and overlaps in F/m |
| `M1 d g s NMOS CGS=800p CGD=50p CDS=200p` | Fixed terminal capacitances. `CGS` and `CGD` go together. `CDS` can be used alone |
| `M1 d g s NMOS CGS=800p CGD=40p CGD0=400p VGD=2` | Gate-drain capacitance that falls with reverse bias `v`: `CGD + (CGD0 - CGD)/(1 + v/VGD)^2`. It stays at `CGD0` in forward bias |
| `M1 d g s NMOS CDS=30p CDS0=180p VDS=2` | The same curve for drain-source capacitance. From 0 to 8 V this one holds 480 pC. Leave out the part already counted in `CGD` |
| `M1 d g 0 IRF540N RTH=2 CTH=.001 RTH2=10 CTH2=.2` | [Self-heating network](DEVICE_MODELS.md#mosfet-self-heating) of one to four stages |
| `M1 d g s NMOS W=1m L=1u TOX=20n GAMMA=.6 PHI=.7` | With `GAMMA`, a gate below threshold charges the depletion layer under it, and the threshold falls when current runs backwards, because the body is then above the end that acts as the source. Without, the gate-body capacitance falls in a straight line |
| `M1 d g s b BSIM3N W 10u L 1u M 2 VTH0 .5` | [BSIM3 transistor](DEVICE_MODELS.md#bsim3-transistors) with its body on a pin of its own, and any values of the model card. `BSIM3P` is the P channel |
| `M1 d g s b GATEN W 10u L 1u TOX 20n VTO 1 GAMMA .6 PHI .7` | Only the gate charge of a transistor, with no channel current. The body keeps its charge under a channel and trades it with the source and drain. Imported level 1 to 3 transistors use it when the body has its own net. `GATEP` is the P channel |

- `POWER_NMOS` and `POWER_PMOS` are generic switches with an assumed width that sets the on-resistance. Their **Gate C** switch defaults to **External only**. For real gate charge, choose a named device.
- Other non-ideal MOSFETs default to **Include model**. Choose **External only** if the schematic already supplies all the gate capacitance. Capacitors you placed stay either way.
- Polarities reverse for PMOS.

### Op-amps

| Form | Meaning |
|---|---|
| `X1 in out out LM741` | Named part. Pins are non-inverting input, inverting input, output |
| `X2 plus minus out REAL_OPAMP 100k 0.05` | Gain-bandwidth in Hz and slew rate in V/µs |
| `X2 plus minus out REAL_OPAMP 100k 0.05 ROUT=100` | Adds 100 Ω of output resistance |
| `XU1 in fb out REAL_OPAMP ISLEW=10u CCOMP=200p` | Slew limit from a charging current and a capacitance, here 0.05 V/µs |
| `X3 in out out REAL_OPAMP ROUT=75 ISOURCE=10m ISINK=6m` | Output current limits. Into 500 Ω this follower stops at +5 V and −3 V. Use a positive `ROUT` with these |

`REAL_OPAMP` also takes these by name, in any order. With the four values in the first row it is the **Real Op-Amp** of the parts panel.

| Setting | Unit | Without it |
|---|---|---|
| `VOS=1m IBIAS=100n CMRR=80 RIN=1MEG` | V, A, dB, Ω | 0 V, 1 pA, 90 dB, 1 TΩ |
| `GAIN=100k` | V/V at DC | 100,000 |
| `GBW=1MEG SR=0.5` | Hz, V/µs | 1 MHz, 0.5 V/µs. Instead of the two bare numbers, not with them |
| `VCC=12 VEE=-5` | V | ±15 V. The output stops 1.5 V inside each supply when they are more than 6 V apart |

Three-pin op-amps have internal supplies, so a supply drawn elsewhere on the sheet cannot measure their power. The generic current limits have no thermal foldback and do not change with supply voltage. [Named op-amps](DEVICE_MODELS.md#named-op-amps) covers the remaining options.

### Other parts

- `K1 L1 L2 -0.98` couples two windings with opposite dots, as in a flyback transformer.
- `X1 p1 p2 s1 s2 TRANSFORMER 0.1` is an ideal transformer with its turns ratio, secondary over primary. Any setting after the ratio makes it a [real one](DEVICE_MODELS.md#transformers), as in `X1 p1 p2 s1 s2 TRANSFORMER 0.1 LP=4.5 LLK=10m RP=88 RS=1.4 RCORE=20k ISAT=0.15 MU=1000`. `LP` is required then. What you leave out is not there, and `MU` is 10. `X1 p1 p2 s1 s2 ZD2024-AE` places a named one.
- `X1 in out CRYSTAL 40 12.665147955m 20f 5p` sets the motional resistance, inductance and capacitance, then the holder capacitance.
- `X1 a g k SCR VGT=0.7 IGT=10m IH=10m VF=1.2` lists the anode, gate and cathode. A TRIAC is `X1 mt2 g mt1 TRIAC` with the same options, and a DIAC is `X1 a b DIAC VBO=30 VF=2`. Every option can be left out. Without `VF` the part is ideal once it conducts. [Thyristors](DEVICE_MODELS.md#thyristors) describes the model.
- `X1 b2 e b1 UJT ETA=0.655 RBB=7k` is a [unijunction transistor](DEVICE_MODELS.md#unijunction-transistor) with its ratio and the resistance between its bases.
- `X1 plus minus out bias OTA VCC=15 VEE=-15` is a [transconductance amplifier](DEVICE_MODELS.md#transconductance-amplifier). The current into `bias` sets its gain.
- `X1 in fb out lock PLL FMIN=100 FMAX=10k VDD=5 FN=50 ZETA=0.7` is a [phase-locked loop](DEVICE_MODELS.md#the-pll): the frequencies at the two ends of its range, its supply, and the natural frequency and damping of its loop.
- The UJT, OTA and PLL lines above show the values you get without any settings.
- `X1 a b ctl ANALOG_SWITCH VON=0.6 VOFF=0.4 RON=1 ROFF=1T` closes above 0.6 V on `ctl` and opens below 0.4 V. Every option can be left out. Without `VOFF` it opens at the level it closed at. `ATZERO=1` has it wait for its current to reach zero before it opens, as a breaker does.
- `X1 in out NOT_GATE TPD=10n` answers 10 ns after its input. Without `TPD` it answers at once. `X1 in out SCHMITT_INVERTER` and `X1 in out SCHMITT_BUF` take the same option.
- These parts have a line of their own. The settings show the values you get without them.

  | Line | Part |
  |---|---|
  | `X1 in out adj LM317` | Adjustable regulator |
  | `X1 in out gnd LM7805` | 5 V regulator, also as `7805`. `LDO_REGULATOR` gives 3.3 V |
  | `X1 k a ref TL431` | Shunt reference |
  | `X1 a k c e OPTOCOUPLER` | Optocoupler |
  | `X1 a b w POTENTIOMETER R=10k POS=0.5` | Potentiometer, `POS` from 0 to 1 |
  | `X1 a b THERMISTOR R25=10k BETA=3950 PTC=0` | Thermistor, `PTC=1` for one that rises with heat |
  | `X1 a b PHOTORESISTOR RDARK=1MEG RLIGHT=100 GAMMA=0.7` | Photoresistor |
  | `X1 a b LAMP W=5 V=12` | Lamp whose filament heats up. `RCOLD` sets its cold resistance, `IDEAL=1` makes it a plain resistor |
  | `X1 a b FUSE RATING=1 R=0.01` | Fuse, `I2T=1` for one that takes time to melt |
  | `X1 c+ c- no com RELAY RCOIL=200 LCOIL=100m IPICKUP=50m IDROPOUT=10m RON=0.1 ROFF=1G` | Relay |
  | `X1 p m NOISE_SOURCE AMP=1 BW=1MEG SEED=12345` | Noise source |
  | `X1 p m BATTERY V=1.6 R=0.5` | Battery, a fresh alkaline AA cell. `SLOW=0.56 TAU=33` lets that part of `R` act slowly, see [batteries](DEVICE_MODELS.md#batteries) |
  | `X1 p1 p2 s1 ct s2 TRANSFORMER_CT 1` | Center-tapped transformer with its turns ratio over the whole secondary. It takes the same settings as `TRANSFORMER` |

- `U1 vcc gnd a b y NAND TR 27n TF 19n` is a logic cell: one output that follows up to eight inputs after a rise and a fall delay. The supply and ground come first, then the inputs, the output and the kind, which is `BUF`, `INV`, `AND`, `NAND`, `OR`, `NOR`, `XOR` or `XNOR`. `DFF` and `JKFF` take preset, clear, clock and data, `LATCH` and `SR` a gate in place of the clock, and an `N` after any of the four gives the complementary output. Preset and clear act when low, with their own delays `TSR` and `TSF`. A pulse shorter than the delay does not pass. Among cells a net carries 0 V or 1 V. `VIN` names the inputs that sit on nets of volts, as a sum of 1 for the first, 2 for the second, 4 for the third and so on: `VIN 3` is the first two. They read 0 below `LOW` and 1 above `HIGH` (0.8 V and 2 V). `VOUT 1` does the same for the output, which is then a resistance to ground and one to the supply for each state: `R0L`, `R0H`, `R1L` and `R1H`.
- `X1 d clk q qn D_FLIPFLOP VDD=5` is a clocked part. The digital parts list every pin in the order below. `VDD` sets the high output level, and the input threshold to half of it.

  | Part | Pins |
  |---|---|
  | `D_FLIPFLOP` | `d clk q qn` |
  | `JK_FLIPFLOP` | `j clk k q qn` |
  | `T_FLIPFLOP` | `t q qn` |
  | `COUNTER` (`MOD=10`) | `clk reset q0 q1 q2 q3 carry` |
  | `ONE_SHOT` (`WIDTH=1m`) | `trigger q qn` |
  | `MUX` | `a b select y` |
  | `DEMUX` | `in select y0 y1` |
  | `HALF_ADDER` | `a b sum carry` |
  | `FULL_ADDER` | `a b cin sum cout` |
  | `BCD_DECODER` (`HIGH=0`, `HEX=0`) | `a b c d` then segments `a` to `g` |
  | `TRISTATE` | `in out enable` |
  | `ADC`, `DAC` (no `VDD`) | `in ref d0 d1`, `d0 d1 out ref` |

- An output of `BCD_DECODER` goes low to light its segment, and high with `HIGH=1`. `HEX=1` gives 10 to 15 the letters A to F.
- `X1 vcc gnd trig thresh out TIMER_555` is the timer block. [Switching levels](DEVICE_MODELS.md#switching-levels) gives the Schmitt levels.
- `X1 mosi miso clk cs vcc 0 SHIFT_REGISTER` is an eight-bit register. It shifts on rising clock edges while `cs` is low, holds its data otherwise, and always drives its output.
- Use an underscore for a space in a preset name, as in `C1 rail 0 X5R_soft`. [Capacitor and inductor options](DEVICE_MODELS.md#capacitors-and-inductors) lists the loss and saturation terms.

## Warnings

Hover over **More** in the status bar to read a long warning in full. Deselect all parts to see probe ranges and warnings in **Properties**.

| Warning | What to do |
|---|---|
| **BJT OVERLOAD** | DC or mean power is above the rating. Check the bias and the device choice |
| **BJT DISSIPATION** | Reports up to two of the largest readings for parts with no known rating. It does not mean the part is safe |
| Base current named in either report | More than half the power comes from the base path. Look for a low-resistance path through a forward-biased base junction, especially with the collector close to the emitter voltage |
| A pulse edge spans fewer than four samples | A peak could be missed. Increase `steps` or shorten the capture, then repeat with a finer step |
| Steps reached the iteration limit | Shorten the capture or add steps, and check whether the result changes |
| Overlapping steps in a complementary switch | A PMOS and the NMOS below it conducted together. Check the gate timing and pin order |

The importer also flags parallel voltage sources, open inductor ends, low-resistance shunts across coils or crystals, passive networks with no drive, current sinks with no DC path, unused op-amp supply rails, and a high-side PMOS wired with its drain on the upper rail.

**What counts as BJT heat.** Power lost in the base and collector resistances, the junctions and the collector current. Charging a junction moves energy without dissipating it, so on a fast edge only the loss in those resistances counts. Capture summaries give the highest sampled value and the time-weighted mean. One peak cannot tell you whether a pulse is within a device's safe operating area.

## Command-line traces

`template_smoke` runs a netlist without a window and prints numbers.

| Command | Output |
|---|---|
| `--netlist-solve x.cir` | DC operating point and residual |
| `--netlist-trace x.cir 60e-9 20` | Transient waveform, peak and overshoot |
| `--netlist-trace-dense x.cir 0.005 400` | Adds winding, source, resistor, BJT and MOSFET currents, averaged over each interval |
| `--netlist-trace-steps x.cir 2.2e-6 550` | Every accepted step, including the first one after zero |
| `--netlist-ac x.cir 0.1 10 10000` | AC phasors at the listed frequencies |
| `--netlist-bode x.cir 100 5e6 31 out 0.001` | Midband gain, both −3 dB corners and phase |
| `--netlist-meas x.cir` | What each `.meas` line found, for every run of `.step` |
| `--netlist-noise x.cir out 100 1000` | [Noise](DEVICE_MODELS.md#noise) in V/√Hz at 100 Hz and 1 kHz, and which parts it is without |

Add `--temp 50` to any trace to start at 50 °C, or `--no-ac-preview` after the sample count. A trace runs on one processor core. `--cores 3` shares a large circuit between three, and `--cores 0` picks what is quicker. The numbers stay the same. `--save in,out` writes only those nets, which makes a long trace quicker.

### Trace columns

| Column | Meaning |
|---|---|
| `ic(Q1)`, `ib(Q1)`, `id(M1)`, `ig(M1)` | Terminal current. Positive current enters the named terminal |
| `p(Q1)` | Signed terminal power, including energy stored in or returned by the device |
| `heat(Q1)`, `heat(D1)`, `heat(C1)`, `heat(L1)` | Power lost as heat, in watts |
| `heat(X1)`, `tj(X1)` | Heat and junction temperature in °C for self-heating MOSFETs and the LM741 |
| `flux(L1)`, `im(L1)`, `hyst(L1)` | Flux linkage, magnetizing current and hysteresis loss |

- Power, heat and temperature are values at the end of each interval.
- Use `heat`, not `p`, for dissipation. From an uncharged start with ideal sources, the first `p` sample grows as the step shrinks.
- In `--netlist-trace-steps` the last argument counts groups of 40 samples and the spacing varies. To get charge, multiply each current by its own step.
- Above 50,000 intervals the dense trace skips rows. The step trace never does.
- The peak and minimum in the summary include intermediate steps in every mode.
- The summary prints `no step` if the net change is at most 1% of the excursion or 1 nV, and `unsettled` if the last tenth moves by more than 2% of the net change. Rising overshoot is measured from the maximum and falling overshoot from the minimum.

## How the solver steps

- The scope keeps an even sample interval of 10 ps or more. The solver can refine inside it down to 0.1 ps, up to 4096 internal steps per interval.
- `--state-out` reports `integration_steps`, `step_retries` and `accuracy_limited_steps`. For each trace on the scope, `min` and `max` are what is drawn, and `sample_min` and `sample_max` come from the samples alone. A paused capture also reports each probe's `step_min` and `step_max` over all accepted steps.
- A paused capture keeps every sample for measurements, Autoset and triggering. On long traces the drawing keeps each channel's highs and lows aligned in time.
- Every recorded point carries the lowest and highest value of each probe over the accepted steps since the point before. Steps the solver took back do not count. When a long recording keeps fewer points, or a settled circuit is shown from one recorded cycle, these values go along.
- Right after something jumps, the solver takes one very short step to find the new values. If a switch cuts off a coil whose current has no other path, the voltage in that instant is an impulse, and its height depends only on how short the step was. A value from such an instant counts only if the next step keeps at least half of the change. A kick that dies away through a resistor or charges a capacitor does.
- Autoset leaves a kick off the screen if it is above 1 kV and more than 20 times what any sample reaches. Otherwise the rest of the trace would be too flat to see. The measurements still show it.
- A circuit without a repeating source takes its sample interval from the time/div, from the width of its pulses, and from the frequency it runs at once that is measured. A small R times C does not shorten it, because the error control finds what happens in between.
- Rise and fall times use the first complete 10–90% or 90–10% transition. The frequency readout can ignore one long startup gap if at least four later periods agree.
- Every step is checked against the bend in each node voltage. Where the error would be too large, the solver goes back and takes a shorter step.
- No step is longer than a twelfth of any source's cycle, so a signal that repeats once per sample does not look like a steady level.
- Capacitors, inductors, transmission lines and the charge stored inside semiconductors all use the trapezoidal rule. It adds no damping of its own, so a high-Q tank rings as long as it should, and halving the step cuts the error to a quarter. Because they share one rule, a node that only charge can reach keeps its charge.
- The trapezoidal rule keeps the size of a ring but runs it slightly slow: 0.05 % at 80 steps per cycle, which adds up to a sixth of a turn over a few hundred cycles. The solver measures how fast a circuit swings and corrects the rule for that frequency. Circuits that do not swing are solved as before. Crystals and the charges inside semiconductors and Verilog-A parts are left out.
- A net fed only by resistors from sources, with only capacitors on it, relaxes with one known time constant. There the solver uses the exponential itself in place of the trapezoidal rule. While the sources stand still or move in a straight line, the answer is exact however long the step is, so an edge behind such a delay takes about half the steps. This is exponential fitting ([Liniger and Willoughby, 1970](https://doi.org/10.1137/0707002)). It applies to capacitors without series resistance or leakage and to sources without series resistance, as a netlist has them. Behind a sine source the trapezoidal rule stays.
- A run starts from the operating point, where every current balances. If Newton's method does not reach it from zero, the solver lets the circuit settle through time with a capacitor on each net. If that fails too, it ties every net to ground through a conductance and lets go in stages, going back half a stage whenever one is lost.
- A net that nothing holds at DC, such as the far plate of a capacitor, is kept near 0 V by a 1 pS leak and reported as floating. Nets that the circuit does hold are solved without that leak, so two 1 GΩ resistors divide a voltage exactly in half. The same goes for a net between two reverse-biased junctions: their leakage currents set its voltage.
- After a jump, the trapezoidal rule can make a current swing either side of the right value. The solver works out when that would happen and takes one short, damped step instead. With `.option fixed_step`, only the parts that would swing are damped.
- Logic gates, driven switches and the 555 change state at the moment their input crosses its level, to within 1/100,000 of a sample. Steps also end where a pulse, square, triangle, sawtooth or PWL source turns a corner. Two PWL points at the same time are a jump: one step ends just before it and the next just after, however long the samples are, so a fast clock keeps every pulse. In one sample this stops after 512 switchings, or after 16 that follow straight on from each other. It does not happen with `.option fixed_step`. Parts then switch at the end of a step.
- RLC and bipolar oscillators started with `.option zero_inductors` turn on `.option trapezoidal`. Real op-amps use that rule for their dominant pole while the output is within its slew and rail limits. Where a step is long next to the response, it leans towards its own end just enough that a follower does not swing.

## Vendor subcircuits

Manufacturers publish parts as SPICE subcircuits. Click **SPICE** on the toolbar to import a file, or use the command line:

```powershell
./build/circuit-playground.exe --import-spice GRM188R71H104.cir
```

Each `.SUBCKT` appears under **My Circuits** in the **Circuits** tab as a block you can place. Everything listed under [SPICE files](#spice-files) can be inside it: transistors, op-amp and converter models, formulas, `.param`, and files it includes. The block is solved as the parts inside it, so it gives the same result as the same lines in a netlist. Double-click a placed block to see them.

- A file with more than eight subcircuits usually brings its own helpers. You then get the one named like the file, or if there is none, those that no other subcircuit uses.
- A block has up to 128 pins and 8,192 parts inside. My Circuits holds 128 blocks.
- Saving a circuit saves the blocks in it. Whoever opens the file does not need the vendor's.
- A block starts with the parameters its file gives. To change them, select the placed block and type them in **Settings** in Properties, as `VOUT=3.3 SS=1`, or write them after the block's name on its line in a netlist: `X1 in out sw MYREG VOUT=3.3`. Properties lists what the file gives; a `?` there is a name the file uses and leaves to the circuit around it. A name the block does not have, or a value that is no number, is refused with the reason.
- A block with changed parameters is saved with the circuit and works when it is opened again. To change them once more, open its SPICE file again first.
- The import message names every line that was left out. Without those lines the block is not the vendor's model, so read it before trusting the block.

A netlist can use imported blocks as well: with `--import-spice opa.lib --netlist test.cir`, an `X` line in `test.cir` finds the block by name.

## Verilog-A models

A Verilog-A module is a device written as equations. The program reads the source text itself, so there is nothing to compile. Open a `.va` file with **Load** or **SPICE** to place its module as a part, or name it in a netlist:

```spice
.hdl "square.va"
.model sn square(K=2m VT=.5)
VDD vdd 0 5
VG g 0 1
RD vdd d 2k
N1 d g 0 sn
```

`.ahdl_include` is the same as `.hdl`. Select the part to set its parameters in **Properties**. The text of the module is saved in the circuit file, so check the license of a model before you share a circuit with it.

- The slopes that the solver needs come from the equations themselves and are exact.
- `ddt()` stores charge or flux, and the step size follows its error like that of a capacitor.
- `idt()` without a reset works in time but not in a frequency sweep.
- Noise sources are read and add nothing.
- Not supported: modules inside modules, buses, parameters with several values, events such as `@(cross())`, `$limit`, and compiled `.osdi` files.

If a file uses something that is not supported, the message gives the line and the part is not made. If a part is made but there is something to know about it, such as a variable that is read before it is set or a `$warning` of the module, Properties shows it in yellow and `--netlist-solve` prints it as a `NOTE`.

## Convert a file

**Convert** on the toolbar writes a SPICE file or a vendor library in the words of another simulator. Pick the file, then the simulator under **Save as type**. The same from the command line:

```powershell
./build/circuit-playground.exe --convert opa.lib --to ngspice -o opa-ngspice.lib
```

| Option | Effect |
|---|---|
| `--to ngspice`, `ltspice` or `pspice` | Which simulator the new file is for. ngspice if not given |
| `-o FILE` | Where to write it. On the screen if not given |
| `NAME=VALUE` | Sets a `.param`, or a parameter of a subcircuit, before it is worked out |
| `--allow-loss` | Exit code 0 even if something was left out |

The parts, cards and formulas are the ones this program would run. Formulas use only functions that the other simulator has, and get a small `.func` where one is missing. Parameters become numbers and subcircuits inside subcircuits are written out in place, so the new file is longer and has fewer names than the old one.

`.meas` lines are written in the words of LTspice or ngspice, and `.step` for LTspice or PSpice as a list of temperatures or source values. A stepped `.param` cannot be carried, because its value is already worked out in every part.

What the other simulator cannot do is listed as `Left out` on the screen and at the top of the new file, for example a parameter that its cards do not have, or a setting such as `.option zero_inductors` that only this program has. `.option reltol` is written, since all three have it, and the longest step becomes the fourth number of `.tran`. The exit code is 0 if everything was written, 3 if something was left out and 1 if nothing was written. Verilog-A models and parts that only this program has, such as `OPAMP`, are not converted.
