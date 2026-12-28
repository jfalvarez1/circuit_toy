# Device models

What each part simulates, where its numbers come from and where the model stops being accurate.

[Editable parameters](#editable-parameters) · [Named parts](#named-parts) · [Bipolar transistors](#bipolar-transistors) · [Capacitors and inductors](#capacitors-and-inductors) · [MOSFETs](#mosfets) · [Named op-amps](#named-op-amps) · [LM741 variation and self-heating](#lm741-variation-and-self-heating) · [Equations](#equations) · [Component list](#component-list)

## Editable parameters

<img src="../screenshots/auto/id_mosfet.png" alt="Ideal and real MOSFETs compared" width="480">

Select a part to edit its parameters. Most parts also have an **Ideal** switch that turns off the second-order effects.

| Part | Parameters | Ideal mode |
|---|---|---|
| **MOSFET** | `u*Cox`, `W`, `L`, `Kn = u*Cox(W/L)`, `lambda`, `tox`. Changing one updates the others. **Type** switches between enhancement and depletion. The panel shows the region, Vgs, Vds, Id, gm and Vov | No channel-length modulation, temperature effects or device capacitance |
| **BJT** | Beta, Is, Early voltage, emission coefficients and leakage | Transport model with no Early effect |
| **Diode** | Is, emission coefficient, reverse breakdown and junction capacitance | A switch with a 0.7 V drop |
| **Schottky** | Forward voltage at 1 mA and 25 °C, which sets Is. Emission coefficient and junction capacitance | No switch: one exponential model |
| **LED** | Color, forward voltage at 20 mA and rated current | No switch: one exponential model |
| **Lamp** | Rated voltage and power. **R_cold** is what a meter reads across it cold, and says how hot its filament runs | The one resistance its rating gives |
| **Capacitor** | ESR, ESL and leakage. **Bias 1/2** is the voltage where the capacitance halves. Zero keeps it constant | No parasitics |
| **Inductor** | Winding resistance. **I_sat** is the current where the inductance drops by 30%. Zero turns saturation off | No parasitics |
| **Source** | Series resistance | No sag |
| **Current source** | Resistance across it | None across it |
| **Op-amp** | Gain, gain-bandwidth, slew rate and rails | Unlimited bandwidth and slew rate |

An electrolytic capacitor held above its voltage rating burns out: after 20 seconds at 10% over, after 4 seconds at 50% over. It smokes and is marked burnt but goes on working as a capacitor. Reverse voltage is not checked.

A diode has a **Max heat** in watts at 25 °C, half a watt unless you set it. What counts is the average over a tenth of a second, so a short surge does no harm.

The solver integrates capacitor charge and inductor flux, so nonlinear parts conserve both. The **Ideal vs real models** circuits put each pair side by side on the scope.

## Named parts

<img src="../screenshots/auto/named_parts.png" alt="Three named MOSFETs in the same switch circuit" width="480">

Pick a device from the **Part** row to load its model and label the symbol.

| | |
|---|---|
| **MOSFETs** | 2N7000, 2N7002, IRF540N, IRLZ44N, BS250, IRF9540N |
| **BJTs** | 2N3904, BC547B, 2N3906 |
| **Diodes** | 1N4148, 1N4001, 1N4733A (5.1 V zener) |
| **Capacitors** | X5R 10uF, X5R soft, C0G 10nF, Alu 100uF |
| **Inductors** | Power 10uH, XAL1080-103, Loop 100uH |
| **Transformers** | TA7608-AL, ZD2024-AE, ZC1649-AE |
| **Op-amps** | LM358, LM741, LM741_DS, TL072, MCP6001, OPA197 |
| **Regulators** | LM317, LM7805, TL431 |

`template_smoke --part-test` checks these parts at their data sheet conditions. The 1N4001 is modeled as a slow rectifier: it keeps conducting backwards for 2 µs after 0.5 A turns into −1 A, and holds 15 pF at 4 V.

## Bipolar transistors

The [2N3904](https://www.onsemi.com/download/data-sheet/pdf/2n3904-d.pdf) and [2N3906](https://www.onsemi.com/pdf/datasheet/2n3906-d.pdf) follow the typical curves in their data sheets from 0.1 to 100 mA. Gain falls at high and low current. Saturation voltage rises with collector current through a series collector resistance. Gain, base-emitter voltage and leakage change with ambient temperature. Both are rated 625 mW at 25 °C, derated to zero at 150 °C.

Known limits:

- Gain at 125 °C reads too high above 50 mA.
- Storage time at 100 mA reads two to three times too long.
- A real 2N3904 can have a gain anywhere from 100 to 300 at 10 mA.
- Ambient temperature changes the curves, but a transistor's own heat does not feed back into them.

### Darlington pairs

Two of these transistors in one part, with the first one's emitter on the second one's base. **Beta** is the gain of the pair, and each half has about its square root. As placed, the NPN is an [MPSA14](https://www.onsemi.com/download/data-sheet/pdf/mpsa14-d.pdf) and the PNP an [MMBTA64](https://www.onsemi.com/download/data-sheet/pdf/mmbta63lt1-d.pdf), both fitted to their typical curves from 1 to 100 mA:

| At 25 °C | NPN | PNP |
|---|---|---|
| Base-emitter voltage at 10 mA | 1.23 V | 1.26 V |
| Gain at 10 mA | 101,000 | 34,000 |
| Saturation voltage at 10 mA, base at 10 µA | 0.70 V | 0.73 V |
| Bandwidth (fT) at 10 mA | 256 MHz | 209 MHz |

- At 10 mA the gain is within a quarter of the curves from the coldest one (−40 °C for the NPN, −55 °C for the PNP) to 125 °C. At 1 mA and −55 °C the PNP has 6,200 where its data sheet has 4,000.
- At 100 mA the PNP saturates at 0.79 V, where its data sheet has 0.92 V.
- Their power ratings at 25 °C are 625 mW and 225 mW. The second is that of a SOT-23 on an FR-5 board.
- Turn-off after saturation has not been compared with a data sheet.
- The resistors some Darlingtons have from base to emitter are not included. Add them outside.

## Unijunction transistor

The UJT is a bar of silicon with a junction part of the way up. The emitter takes next to nothing until its voltage reaches **Ratio** times the voltage between the bases, plus a diode drop. Then its carriers flood the lower part of the bar, the emitter's voltage falls as its current grows, and a capacitor on it discharges. As placed it is a 2N2646, from the data sheets of [SIC](https://datasheet.sic-components.com/2N2646.pdf) and [Comset](https://highered.mheducation.com/sites/dl/free/0073373796/443736/2N2647_UJT.pdf):

| | Here | Data sheet |
|---|---|---|
| Ratio | 0.655 | 0.56 to 0.75 |
| Resistance between the bases | 7 kΩ, 0.5 % more per °C | 4.7 to 9.1 kΩ, 0.1 to 0.9 % |
| Peak current at 25 V | 0.65 µA | 1 µA typical, 5 µA at most |
| Valley current at 20 V behind 100 Ω | 6.7 mA | 4 mA at least, 6 mA typical |
| Emitter at 50 mA, 10 V between the bases | 3.5 V | 3.5 V typical |

With 100 kΩ and 10 nF it oscillates with a period of 1.06 ms, where RC ln(1/(1 − 0.655)) is 1.064 ms. The 1 µs its bar takes to follow the emitter current is an estimate, since the sheets give no time. The two sheets disagree on the 3.5 V: the second allows 2.5 V at most.

## Optocoupler

The optocoupler is a typical [4N25](https://www.vishay.com/docs/83725/4n25.pdf) at 25 °C. Its LED follows the data sheet's forward-voltage curve, 0.93 V at 0.1 mA and 1.1 V at 10 mA, and the voltage falls as the part warms. The collector current follows the sheet's transfer curve, so the current transfer ratio is not one number: 17 % at 1 mA of LED current, 50 % at 10 mA and 63 % at 30 mA. The transistor stops conducting as its collector comes down to its emitter, and blocks the other way round.

Known limits:

- It responds at once. The data sheet gives about 2 µs to switch into 100 Ω.
- The data sheet promises only 20 % at 10 mA. 50 % is typical.
- Above about 10 mA of collector current a real one saturates at a higher voltage than this one.
- The transfer ratio does not change with temperature, and breakdown is not modelled.

## LEDs, Schottky and Zener diodes

An LED drops its forward voltage **Vf** at 20 mA and 25 °C. Picking a color sets it: 1.4 V for infrared, 2.0 V for red, 2.1 V for orange, yellow and green, 3.2 V for emerald, 3.4 V for blue, 3.3 V for white and 3.5 V for ultraviolet. Type another value to match a part.

The forward voltage falls as the room warms, by the typical figure on a data sheet of that color:

| Color | Change | At | Read from |
|---|---|---|---|
| Infrared | −1.8 mV/K | 1 mA | [TSAL6100](https://www.vishay.com/docs/81009/tsal6100.pdf) |
| Red | −2 mV/K | 50 mA | [TLCS5100](https://www.vishay.com/docs/81346/tlcx5100.pdf) |
| Orange, yellow, green | −3.5 mV/K | 50 mA | [TLCR5100 and TLCPG5100](https://www.vishay.com/docs/81346/tlcx5100.pdf), [TLCY5200](https://www.vishay.com/docs/81354/tlcy5200.pdf) |
| Blue, white, emerald, ultraviolet | −3 mV/K | 10 mA | [VLMB41](https://www.vishay.com/docs/81641/vlmb41.pdf), [VLMW41](https://www.vishay.com/docs/81370/vlmw41.pdf) |

A Schottky diode's saturation current grows with temperature as a metal junction's does, with a 0.69 eV barrier. As placed it drops 1.3 mV less for each kelvin at 10 mA. Given a 1N5819's numbers (`Is` 31.7 µA, `N` 1.37) it drops 0.23 V at 20 mA and 25 °C and 0.10 V at 100 °C, where the [data sheet's typical curve](https://www.onsemi.com/pdf/datasheet/1n5817-d.pdf) reads about 0.23 V and 0.11 V. **Vf at 1 mA** on its panel is its drop at 1 mA and 25 °C, 0.31 V as placed, and typing another sets the saturation current that gives it. A Zener conducting forward is a silicon junction and drops about 2 mV less for each kelvin.

Known limits:

- Makers differ. One maker's typical figures run from −1.8 to −4.5 mV/K, and two of its white parts give −3 and −4.
- No data sheet was read for an emerald or an ultraviolet part with a blue LED's junction. Both take the blue's figure.
- An LED does not heat itself. The temperature is the room's.
- The Schottky has no series resistance. At 0.1 A and 100 °C it drops 0.17 V where the data sheet reads 0.20 V.
- Every LED of a seven-segment display or an LED matrix is a red one, 2.17 V at 20 mA, whatever color it is drawn in.

## Photodiodes

As placed the photodiode is a [BPW34](https://led.det.polito.it/datasheet/bpw34.pdf). Light drives a current out of its anode, whatever voltage is across it. The **Lux** slider sets how much: 100% stands for 1000 lux and gives the **Full light** current, 70 µA, and half the light gives half. **Now** on its panel is the current at the slider's setting.

| | Data sheet | Here |
|---|---|---|
| Dark current at 10 V reverse | 2 nA | 2.06 nA |
| Open voltage at 47 µA of light | 0.35 V | 0.35 V |
| Change of that voltage | −2.6 mV/K | −2.8 mV/K |
| Capacitance at 0 V and at 3 V reverse | 70 pF, 25 pF | 70 pF, 25 pF |

The Ideal model keeps the junction and the light, and leaves out leakage, breakdown and capacitance. The color of the light and the time carriers take to cross the junction are not modeled.

## Tunnel diodes

As placed the tunnel diode is a [1N3712](https://w140.com/tekwiki/images/2/25/Ge_1n3712-1n3721.pdf). Its current rises to a peak of 1 mA at 65 mV, falls to 0.12 mA at 350 mV, and is back at 1 mA at 500 mV. Between the peak and the valley more voltage gives less current, about −8 mS, so with an inductor and a small supply it oscillates. In reverse it conducts at once.

Type a data sheet's **Peak I**, **Peak V**, **Valley I**, **Valley V** and **Forward V**, which is the voltage where the peak current flows again. A set of points that no such curve can pass through is refused.

- The slope between the points comes from the formula and not from the sheet. Over the ten types of that sheet it is within about 7% of the printed value.
- The curve is the one at 25 °C at any temperature.
- The sheet's series resistance and lead inductance are not in the part. Add them outside it.

## Reverse breakdown

A diode in Real mode breaks down in reverse at its **BV**, 100 V as placed: 0.1 nA flows there, and $e$ times more for each $nV_t$ past it. A 1N4148 breaks down at 100 V, a 1N4001 at 50 V, and a photodiode at 60 V. A tunnel diode has no breakdown voltage, since it conducts in reverse from the start. A diode in a netlist breaks down only where its named part or its model card gives a breakdown voltage.

A rectifier on the mains needs a diode rated for it. One that breaks down carries whatever the source will give, and burns.

## Lamps

A lamp is a tungsten filament sized by what is printed on it. At its rated voltage it draws its rated power, with the filament at 2500 K unless a cold resistance says otherwise. Away from the rating, the filament's temperature follows from the power going in and the heat it radiates, and its resistance is tungsten's at that temperature.

The lamp as placed, 12 V and 5 W:

| | |
|---|---|
| Resistance cold, and at its rating | 2.08 Ω and 28.8 Ω |
| Current as it is switched on, and settled | 5.8 A and 0.417 A |
| Time to 90 % of its light | 0.11 s |
| Time to fall to 10 % once off | 0.034 s |
| Current at half its voltage | 69 % of rated |

Type the **R_cold** a meter reads across a real lamp, and the filament's temperature at its rating follows from how many times tungsten's resistance has risen. The panel shows the filament's temperature, and the symbol glows with its light. A filament that passes 3695 K, where tungsten melts, burns out. **Ideal** makes the lamp the one resistance its rating gives.

Tungsten's resistivity and heat capacity are the fits collected by [Tolias et al.](https://arxiv.org/abs/1703.06302). Its emittance is the one [Cezairliyan and McClure](https://nvlpubs.nist.gov/nistpubs/jres/75A/jresv75An4p283_A1b.pdf) measured from 2300 to 3400 K.

Known limits:

- The filament is a straight wire in a vacuum. A coiled one in gas heats more slowly. A 120 V, 10 W lamp with a 2338 K filament reaches 90 % of its light in 0.049 s here. [Agrawal](https://bibliotekanauki.pl/articles/1113541.pdf) estimates 0.049 s for a straight wire too, and quotes 0.06 s from the maker's bulletin. Larger lamps fall further short.
- Below 2300 K the emittance is held at its 2300 K value, so a dim filament reads a little cool.
- The light is the filament's radiance at 555 nm against the same at its rating. Its color is not modelled.
- A lamp saved before this model loads as a 2500 K filament. Its saved cold and hot resistances are not read.

## Capacitors and inductors

**X5R soft** represents a nominal 10 µF ceramic with 8.2 µF effective at zero bias and
half that at 5.8 V. **Power 10uH** models a small winding with 430 mΩ DCR and a 1.5 A
saturation current. The [Coilcraft XAL1080-103](https://www.coilcraft.com/en-us/products/power/high-voltage-inductors/xal/xal1080/xal1080-103/)
preset uses typical 25 °C winding resistance and an approximate fit to the published
inductance drop currents. Use the inductor models below self-resonance.

In a netlist, use an underscore for a space in a preset name, as in `C1 rail 0 X5R_soft`
or `L1 sw out Power_10uH`. To specify values directly, use `C1 rail 0 8.2u VHALF=5.8 BIAS=SMOOTH ESR=4m ESL=.7n RPAR=100Meg`
or `L1 sw out 10u DCR=.43 ISAT=1.5`. Omit `BIAS=SMOOTH` for the original reciprocal
bias curve. Omitted parasitics are disabled. AC analysis uses the slope at the DC
operating point. Noise analysis includes the resistive losses at the requested frequency.

### Spark gap

A gap fires at the breakdown voltage of air, V = 24.36 d + 6.72 √d in kV with d in cm (Sohst and Schröder). A longer gap needs less for each millimeter: 1 mm holds 4.5 kV and 10 mm holds 31 kV, not ten times as much.

- It is within 3 % of the sphere-gap table of [IEC 60052](https://archive.org/details/gov.in.is.1876.2005) from 0.5 to 200 mm.
- d counts the air in the gap, so warm air breaks down sooner: 10 mm holds 33.5 kV at 0 °C and 28.1 kV at 60 °C.
- No gap fires below 327 V, the least there is for air.
- The electrodes are taken as smooth and round. A sharp point fires at much less.
- Circuits saved before this law keep the voltage they fired at. Their gap length is converted when they open.

### Transformers

A transformer is either **Ideal**, which is turns and nothing else, or **Real**. A real one magnetizes, leaks, warms up and saturates. You set:

| Row | Netlist | What it does |
|---|---|---|
| **L primary** | `LP` | Magnetizing inductance. It is what draws current with nothing connected, and it stops DC |
| **Leakage** | `LLK` | Flux that misses the other winding, seen from the primary. It limits a short circuit |
| **R primary**, **R secondary** | `RP`, `RS` | Winding resistance. With a tap, `RS` is both halves together |
| **Core loss** | `RCORE` | The resistance that would take the core's watts at the primary's voltage |
| **Saturates** | `ISAT` | Magnetizing current at which the inductance has dropped by 30 %, the number data sheets print |
| **Core mu** | `MU` | How many times more the core does than air. It sets the inductance left in saturation, `LP / MU` |

The part as you place it is a 1 kVA, 120 V, 1:1 toroid that was [measured open, shorted and switched on](https://doi.org/10.1109/TPWRD.2012.2208229). Three units from that paper against the model:

| Unit | No load, measured | Model | First peak when switched on, measured | Model |
|---|---|---|---|---|
| Toroid | 0.309 A, 10.2 W | 0.309 A, 10.2 W | 254.5 A | 254.0 A |
| Toroid wound in sectors | 0.255 A, 13.4 W | 0.255 A, 13.4 W | 201.4 A | 180.0 A |
| Standard core | 5.33 A, 39.1 W | 5.33 A, 38.9 W | 123.7 A | 140.0 A |

The no-load numbers set the model. The peaks are predictions. **Transformer Inrush** in the Circuits tab shows the first one.

The three named parts are flyback transformers: the [TA7608-AL](https://www.coilcraft.com/getmedia/b3d3ef9d-159f-4787-b616-2d155f7145b6/ta7608.pdf), [ZD2024-AE](https://www.coilcraft.com/getmedia/4e04ec4f-c459-4f98-a2e7-005ccd1b3247/zd2024.pdf) (one of its four secondaries) and [ZC1649-AE](https://www.coilcraft.com/getmedia/c3bdab4a-6d0a-4d30-9351-c273006ee8e6/zc1570.pdf). Their inductance follows the published saturation curves to within 7 % of its full value. Winding resistance and leakage are the sheets' maximum values, the core loss is not published and is left out, and the core mu is our estimate.

Known limits:

- The core loses watts as a resistor would. That is right at one frequency and one voltage.
- The core starts demagnetized and keeps no magnetism of its own.
- A transformer shows its watts but does not burn out.
- Files saved by an older version keep what they did: turns, and winding resistance where it was set.

### Programmable block

The block runs one sketch with `setup()` and `loop()`. `int`, `long`, `byte`, `bool`, `float`, functions, `if`, `for`, `while` and `a ? b : c` work as in C: `7 / 2` is 3, an `int` drops fractions and a `byte` wraps at 256. Arrays, strings and bit operators are not supported. A sketch can be up to 1023 characters long. A pin drives through 25 ohm and `analogRead` returns 0 to 1023 for 0 to 5 V.

### DC motor

A winding in series with the voltage the turning rotor makes:

`V = I R + L dI/dt + Kv w` and `J dw/dt = Kt I - b w - T`

**Load torque** `T` works against the motion whichever way it goes, so a reversed supply reverses the motor, too small a voltage does not start it, and a motor left alone slows to a stop. The friction of small brushes belongs in it as well: it is `Kt` times the no-load current. With the no-load and stall figures of a small 3 V hobby motor, the model finds the sheet's third point (5470 r/min and 0.36 A at 0.97 mNm) to about 1 %.

### Avalanche in power MOSFETs

The IRF540N, IRLZ44N and IRF9540N hold a coil that is switched off without a flyback diode. Their body diode breaks down at 1.2 times the rated voltage at 25 °C and rises with the data sheet's coefficient, which comes to [Vishay's 1.3 times](https://www.vishay.com/docs/90160/an1005.pdf) once the part is hot. The coil's energy heats the junction through the part's thermal model. Change it with **BV** in Properties, or type 0 for none.

### Batteries

A battery follows the open-circuit curve of its chemistry as it runs down. Its internal resistance has three parts. One acts at once. The other two are what you see when a load comes on and the voltage keeps sinking for minutes, then takes minutes to recover:

`V = OCV(charge) - I R0 - V1 - V2`, with `dV1/dt = (I R1 - V1) / T1` and the same for `V2`

**Slow part** is the share of **Internal R** that belongs to `R1` and `R2`, and **Slow time** is `T1`. `T2` is 6.8 times as long. After a long steady load the battery has lost `I x Internal R` whatever the two are set to.

Li-ion and LiPo cells start with a slow part of 56 % and 33 s, and all three resistances rise as the cell runs empty. These figures come from one measured 850 mAh lithium-ion polymer cell ([Chen and Rincon-Mora, 2006](https://rincon-mora.gatech.edu/publicat/jrnls/tec05_batt_mdl.pdf), equations 2 to 6). Other cells differ. The other chemistries start with no slow part, because no measured figures were at hand for them, and take one if you type it in. The part does not model temperature, aging or the capacity lost at high current. Files from older versions keep a plain resistance.

### Frequency-dependent losses

- `C1 out 0 1u ESR=.1 RLOSS=3 FLOSS=50k` adds a 3 Ω resistor bypassed by a capacitor with a 50 kHz corner. The pair sits in series with the main capacitor. Its impedance is `RLOSS / (1 + j f/FLOSS)`. The X5R soft preset uses three such sections to approximate room-temperature losses from 1 kHz to 1 MHz. The transient solver tracks the voltage of each section through charge and discharge.
- `L1 sw out 10u DCR=.43 ISAT=1.5 RCORE=900` places a 900 Ω loss path across the magnetic winding, behind the copper resistance. Only the magnetizing current sets saturation. The Power 10uH preset uses this approximation near 100 kHz.

### Magnetic hysteresis

Select **Loop 100uH** or enter `L1 out 0 100u DCR=.1 ISAT=1 ICOERC=.2`. Drive the winding with alternating current. In `--netlist-trace-steps`, plot `flux(L1)` (flux linkage in Wb-turn) against `im(L1)` (magnetizing current in A). At zero current the core retains flux, and reversing partway through a cycle traces a minor loop. The DC solve starts from a demagnetized core and follows the initial magnetization curve.

- `ICOERC` sets the central half-width in amperes for three [magnetic play operators](https://www.mdpi.com/1996-1944/16/6/2422). Their thresholds are 0.5, 1 and 1.5 times that value. The measured coercive field depends on core geometry and the whole loop. `ISAT` sets the underlying saturation curve. Omitting `ICOERC` keeps the original reversible model.
- `hyst(L1)` gives the irreversible work over each accepted interval divided by its duration, in watts. Integrate it over a closed cycle to recover the loop area in joules. `heat(L1)` also includes copper and optional `RCORE` losses. Avoid counting the same measured core loss twice.
- The preset is illustrative. This scalar, rate-independent model describes one winding. Use the transient solver for finite excursions. Small-signal AC uses the reversible slope and cannot reproduce a loop.

## MOSFETs

The named MOSFETs match the typical data sheet capacitances at 1 MHz, zero gate bias and a drain bias of 25 V in magnitude. The sources are [onsemi 2N7000 and 2N7002](https://www.onsemi.com/pdf/datasheet/nds7002a-d.pdf#page=3), [Vishay BS250](https://www.alldatasheet.com/html-pdf/86995/VISHAY/BS250/363/2/BS250.html), [IRF540N](https://www.infineon.com/assets/row/public/documents/24/49/infineon-irf540n-datasheet-en.pdf#page=2), [IRLZ44N](https://www.infineon.com/assets/row/public/documents/24/49/infineon-irlz44n-datasheet-en.pdf#page=2) and [IRF9540N](https://www.infineon.com/assets/row/public/documents/24/49/infineon-irf9540n-datasheet-en.pdf#page=2).

The 2N7000, 2N7002 and BS250 use constant terminal capacitances. The three power devices use voltage-dependent `Cgd` and `Cds`. At zero gate bias, `Cgd = Crss` and `Cds = Coss − Crss`. The curves pass through the table values at 25 V and approximate readings at 1 V from Figure 5. The knee fits the curve near 10 V. `Cgs` stays at the 25 V estimate of `Ciss − Crss`. Entering a constant capacitance replaces that branch's fitted curve.

The power presets include a channel behind a series drain resistance and a separate body diode. Channel gain and threshold approximate the transfer knee. Series resistance and its temperature coefficient approximate the on-state curves. The diode stores diffusion charge, which briefly reverses current when the device switches off. Its transit time is fitted to typical reverse recovery charge at 25 °C and about 100 A/µs, with terminal capacitances disabled to isolate the diode.

### Level 3 cards

An imported level 3 card with a doping, a junction depth, a narrow channel or a body of its own runs the full equations of Vladimirescu and Liu (UCB/ERL M80/7, 1980): `XJ`, `DELTA`, `NFS`, `ETA`, `THETA`, `KAPPA` and `VMAX`. Without `VMAX`, the triode region ends at the peak of the published equation.

### BSIM3 transistors

This part takes the values of a BSIM3 model card and has a fourth pin for the body. Place it from **Parts**, or [import a file](NETLISTS.md#spice-files) that contains a card. The panel edits width, length, the number in parallel and the channel type, and shows the operating point. Values the card leaves out take BSIM3's defaults. As placed its currents agree with a separate implementation of BSIM3v3.2 to 1 part in 100,000 at ten operating points, and its gate capacitance to 1 in 1,000 at three.

Its channel and its leakage make [noise](#noise), but `KF`, `NOIA`, `NOIB` and `NOIC` add no flicker noise. Not modeled: the delay of the channel itself (`NQSMOD`), and self-heating.

### BSIM4 transistors

A model card of level 14 or 54 becomes a BSIM4 transistor when a file is [imported](NETLISTS.md#spice-files). So does one of level 8 that gives a version from 4 on or has `TOXE`. In a netlist, or written into a SPICE file, the same part is an `N` line with four nodes (drain, gate, source and body) and the values after `VA bsim4`:

```spice
N1 out in 0 0 VA bsim4 W 1u L 0.18u VTH0 0.4 TOXE 4n
N2 out in vdd vdd VA bsim4 TYPE -1 W 2u L 0.18u VTH0 -0.42 TOXE 4n
```

`TYPE -1` makes a P channel and `M` puts several in parallel. Every other name is a parameter of the model or of the transistor (`W`, `L`, `NF`, `AD`, `AS`, `PD`, `PS`, `NRD`, `NRS` and so on), and a name BSIM4 does not have is an error that names it. Values left out take BSIM4's defaults.

The equations are those of the published BSIM4 manual, and the code is this project's own ([src/bsim4.c](../src/bsim4.c)). It covers the channel, what leaks through the gate and into the body, stored charge, junctions with their breakdown, mechanical stress (`SA`, `SB`) and nearby wells (`WPEMOD`). Gate resistance, the body network and the resistance of drain and source each add nodes inside the transistor. Every slope is the exact derivative of its current or charge.

A few things differ from the manual on purpose:

- The gate oxide never has more voltage across it than there is between the gate and the silicon, and the split of the gate's leak between source and drain (`PIGCD` left out) stays positive. Without those limits, a card used far from the sizes it was made for can leak amps through its gate.
- `XRCRG1=0` leaves out the channel's share of the gate resistance. It does not disconnect the gate.
- Layouts with merged ends (`GEOMOD` 4 to 8) count every inner diffusion when the number of fingers is even.
- A mode number that is not built here becomes the usual one (`MOBMOD` 4, 5 and 6 become 0, 1 and 2), and `A2` is kept between 0.01 and 1. Properties says so.
- Exponents are held where a number would overflow, so a pin far outside its normal range still gives finite currents.
- `DVT1`, `DVT1W`, `DROUT` or `DSUB` of 0 makes a short-channel effect without limit. The part is taken, and Properties says that its currents mean nothing.

Select the transistor to change its own values in **Properties**, written as `W=2u L=0.18u`. The values of its model card are shown below them.

Not modeled: noise, a channel whose charge lags (`TRNQSMOD=1` is refused, `ACNQSMOD` is ignored), channels and gates of other materials (`MTRLMOD=1` is refused), and self-heating. Cards in bins are not chosen by size.

### MOSFET self-heating

Self-heating starts at ambient after the DC solve. During a transient, channel and body conduction drive a Foster thermal network. Each stage receives the same power and the temperature rises add. Junction temperature affects threshold, mobility, drain resistance and the body junction on the next step. Gate and drain capacitance currents do not heat the junction directly.

The three power presets use three fast stages fitted approximately to the single-pulse junction-to-case curves in Figure 11 of the linked data sheets. A fourth, illustrative mounting stage brings each free-air total to 62 K/W. The stage temperatures are mathematical contributions to the total rise. DC and small-signal AC use ambient temperature.

Supply one to four consecutive pairs to replace the **entire** preset network. For example, `M1 d g 0 IRF540N RTH=2 CTH=.001 RTH2=10 CTH2=.2` has time constants of 2 ms and 2 s. Resistance is in K/W and thermal capacitance in J/K. Single-pair decks still use one stage.

### Power MOSFET fits

| Device | Gate drive magnitude | Drain current magnitude | Maximum on-resistance | Typical recovery charge |
|---|---|---|---|---|
| IRF540N | 10 V | 16 A | 44 mΩ | 505 nC |
| IRLZ44N | 4 / 5 / 10 V | 21 / 25 / 25 A | 35 / 25 / 22 mΩ | 210 nC at 25 A |
| IRF9540N | 10 V | 11 A | 117 mΩ | 830 nC |

The fits do not predict internal temperature gradients, process spread or the full gate-charge plateau. Saved binary schematics keep their stored parameters. Reselect the named part to load a revised fit.

## Named op-amps

Use the **Part** control or enter a three-pin netlist call such as `X1 in out out LM741` for a follower. The inputs are non-inverting then inverting, followed by the output. Each part has internal supplies. Output swing depends on load, with separate source and sink limits. A supply symbol elsewhere on the sheet cannot measure the amplifier's power.

| Preset and model source | Default rails | Bandwidth product | Slew rate | Output model |
|---|---|---|---|---|
| [LM358](https://www.ti.com/lit/ds/symlink/lm358.pdf#page=10) | 0 to 5 V | 0.7 MHz | 0.3 V/µs | 30 mA source, 20 mA sink, weak pull-down near ground |
| [LM741](https://www.ti.com/lit/ds/symlink/lm741.pdf#page=5) | ±15 V | 1 MHz | 0.5 V/µs | Class AB output, 25 Ω series resistance, 25.5 mA ceiling |
| [TL072](https://www.st.com/resource/en/datasheet/tl072.pdf#page=5) | ±15 V | 4 MHz | 16 V/µs | ±12 V into 2 kΩ, ±13.5 V into 10 kΩ, 40 mA limit |
| [OPA197](https://www.ti.com/lit/ds/symlink/opa197.pdf#page=8) | ±18 V | 10 MHz | 20 V/µs | 5 mV unloaded headroom, 49 Ω effective, 65 mA limit |
| [MCP6001](https://ww1.microchip.com/downloads/en/devicedoc/mcp6001-1r-1u-2-4-1-mhz-low-power-op-amp-ds20001733l.pdf#page=3) | 0 to 5.5 V | 1 MHz | 0.6 V/µs | 6 to 23 mA over 1.8 to 5.5 V |

- The LM358 inputs source 20 nA each. A 30 µA pull-down models weak sinking near the negative rail. A second sink path starts about 0.55 V above it. The large-current limits use the 15 V test values as estimates.
- The LM358 takes about 2 µs to recover from high saturation. After low saturation, the delay depends on the non-inverting input voltage. The fit uses [TI Figure 6-1](https://www.ti.com/lit/an/sloa277b/sloa277b.pdf#page=24), measured with a 30 V supply and 200 mV overdrive. Try `X1 plus minus out LM358 VS=30`. The same curve is an approximation at other supplies (3–30 V).
- The LM741 models a class AB output stage. The pin voltage depends on the total current through the external load and the feedback network. The incremental resistance rises near zero current and again under heavy load. The **R series** field shows only the fixed 25 Ω contribution.
- `X1 in out out LM741 VS=10` sets symmetric ±10 V rails. The LM741 accepts 10 to 22 V per rail and defaults to ±15 V. To model a measured unity-gain slew rate, add `SR` in V/µs, for example `SR=0.55`. This sets the ordinary slew limit. The initial recovery from saturation has its own rate.
- `TNOM` specifies the reference temperature for the LM741 output junction parameters in °C. It defaults to 27 and accepts 20 through 30. For parameters characterized at 25 °C, use `X1 plus minus out LM741 TNOM=25`. Changing this reference adjusts the crossover current and internal headroom together. The ambient temperature setting stays separate.
- At ±15 V and 25 °C, the LM741 model initially delivers or sinks about 25.44 mA into a grounded short at full drive. An external source forcing the pin against the drive can reach the 25.5 mA ceiling. Sustained loading warms the junction and changes the available current.
- To reproduce the typical LM741 datasheet swing of ±13 V into 2 kΩ and ±14 V into 10 kΩ, select `LM741_DS` or use `X1 plus minus out LM741_DS`. This preset keeps the earlier two-point fit, 42 Ω incremental resistance and recovery settings. The TL072 also uses a two-point swing fit.
- `X1 in out out MCP6001 VS=3.3` selects a 3.3 V supply. The model interpolates drive linearly and input leakage logarithmically between the listed temperature points of 1 pA at 25 °C, 19 pA at 85 °C and 1.1 nA at 125 °C. It uses a 4.5 mV offset magnitude at the specified limit, 3 pF between inputs and 6 pF from each input to ground. In a picoamp measurement, give each input a DC path: a net without one has a 1 pS leak to ground, and the others have none.

### Overload recovery

Recovery delay builds while the internal drive is pinned to a rail. Short visits store less delay. Slew and output-current limits still apply after release. The [TL072](https://www.ti.com/lit/ds/symlink/tl072.pdf#page=16) and [OPA197](https://www.ti.com/lit/ds/symlink/opa197.pdf#page=26) use nominal delays of 300 ns and 200 ns, with empirical extensions for deep saturation.

After sustained clipping, the LM741 estimates 19 ns of storage for a step on the non-inverting input and 36 ns for a step on the inverting input. The internal drive recovers at about 0.325 V/µs near mid-supply. The solver integrates the dominant pole over the part of each step remaining after storage. Adaptive stepping tracks the output current as well as node voltages, so it can resolve a current reversal even when the pin voltage stays at zero.

The MCP6001 estimates separate high and low rail delays and ramp speeds across 1.8 to 5.5 V. At 5 V, allow about 27 µs after high saturation and 24 µs after low saturation. These are compact model estimates for a large step toward mid-supply at 25 °C. Normal slew rates resume after the first ramp. Actual devices can vary with overdrive, loading and temperature.

Use `TREC=2u` for a common delay, `TREC=0` to disable storage, or specify both rails separately, as in `X1 plus minus out REAL_OPAMP TRECHI=200n TRECLO=2u`. These overrides replace the preset curve. The compact models omit input common-mode violations and thermal shutdown.

### Transconductance amplifier

The OTA puts out a current: the current into its bias pin times tanh((V+ − V−) / 2V_T), which is a transconductance of 19.5 per volt times the bias current for small inputs. It is half of an [LM13700](https://www.ti.com/lit/gpn/lm13700) between the supplies set in **Properties**.

- The bias pin sits two junctions above V−, at 1.23 V for 10 µA. Feed it through a resistor or a current source.
- The output swings to 0.8 V below V+ and 0.6 V above V−, and has 15 MΩ at 100 µA.
- Each input takes 1/250 of the bias current, and each pin has 5 pF. The data sheet's table gives a typical input current five times lower than its own Figure 3; this follows the figure.
- Offset, noise, the linearizing diodes and the buffer are not included.

## LM741 variation and self-heating

Select the LM741 to see estimated junction temperature and internal dissipation in **Properties**. A DC solve starts at ambient. During a transient, the package heats from quiescent power plus the output current times the voltage dropped between the active rail and the pin. The external load dissipates its own power. With the load removed, the amplifier cools toward its idle temperature. `TREC=0` leaves heating active. Use `.option electrical_only` for fixed ambient operation.

Each instance can have its own measurements. For example, `X1 in out out LM741 VOS=-1.5m TCVOS=10u IBIAS=100n ISOURCE=28m ISINK=22m RTH=150 CTH=0.08` describes one illustrative follower. The settings stay fixed across runs.

| Parameter | Default | Meaning |
|---|---:|---|
| `VOS`, `TCVOS` | +1 mV, 0 V/K | Offset added to the differential input at 25 °C and signed drift |
| `IBIAS`, `IQ` | 80 nA, 1.7 mA | Bias into each input and quiescent supply current at 25 °C |
| `ISOURCE`, `ISINK` | 25.5 mA each | Positive magnitudes of the two current ceilings at 25 °C |
| `TCISC` | −0.00345/K | Fractional drift of both ceilings and their compression curves |
| `RTH`, `CTH` | 100 K/W, 0.1 J/K | Junction-to-ambient thermal resistance and estimated heat capacity |

The defaults use [TI's PDIP thermal resistance and typical electrical values](https://www.ti.com/lit/ds/symlink/lm741.pdf#page=4). Approximate temperature trends for bias, input resistance, supply current and short-circuit current come from [Fairchild's LM741 curves, figures 3, 6, 7 and 10](https://www.eecs.umich.edu/courses/eecs311/f08/labs/lm741.pdf#page=5). The model uses junction temperature as a proxy for the temperature in those ambient sweeps. Electrical coefficients stop changing outside 0–70 °C. The temperature estimate continues and Properties flags the limit.

The single thermal time constant is `RTH × CTH`. The default 10 s is an engineering estimate. Mounting and airflow affect both peak temperature and timing. A steady temperature rise at known power determines thermal resistance alone. This model cannot predict damage or a safe short duration. `LM741_DS` retains the separate swing fit.

### Fit a package

Use a CSV with `time_s,junction_c` columns. Start at equilibrium at constant ambient. The first row marks a single step in **internal dissipation**. Hold that power constant for the rest of the record. Use at least eight readings in increasing time order, with three in the first time constant and coverage of at least two time constants. For a 0.15 W increase, run `python tools/fit_thermal.py warmup.csv --step-w 0.15`. Use a negative step for cooling. If thermal resistance is known independently, use `--rth 100` instead of the power change.

For a calibrated on-chip diode or transistor, supply `time_s,sensor_v` and the signed voltage slope at the measurement bias. For example, add `--sensor-v-per-k -0.002` only if the measured slope is −2 mV/K. A differential reading against a stable reference also works if calibrated as a pair. Keep the sensing current fixed and stay within the linear calibration range. A fixed voltage offset cancels.

The tool fits a baseline, temperature change and time constant. It prints the RMS error and `RTH` and `CTH` values for the part line. It rejects poorly resolved records and fits with RMS error above 3% of the fitted temperature change. A changing load, an external surface sensor or an ambient air step can give a different time constant from a junction measurement.

## Equations

The solver uses modified nodal analysis. Each part adds its terms to one matrix, and Newton-Raphson iteration handles the nonlinear parts. Capacitors, inductors and semiconductor charge use the trapezoidal rule, with a damped step [where a jump would make it ring](NETLISTS.md#how-the-solver-steps) and the exact exponential for a capacitor that only resistors feed. If rounding would swamp the leakage that sets a floating node's voltage, as in a charge pump between clock phases, that solve is repeated with about twice the digits.

| Part | Model |
|---|---|
| **Diode** | Shockley: $I = I_s \left( e^{V / nV_t} - 1 \right)$, with [reverse breakdown](#reverse-breakdown) |
| **LED** | Diode fitted to its forward voltage at 20 mA and 25 °C, which falls as the room warms. See [LEDs, Schottky and Zener diodes](#leds-schottky-and-zener-diodes) |
| **Zener** | Reverse breakdown that grows exponentially. The voltage is $V_z$ at the test current and moves by $R_z$ for each ampere there: 5 mA as placed, 49 mA for the 1N4733A. It follows the room's temperature the way data sheets show: a 3.3 V part loses 2 mV/°C, a 12 V part gains 8 mV/°C, and one near 5 V hardly moves. $R_z$ counts up to $V_z / 10$ at the test current |
| **BJT** | Gummel-Poon transport with Early effect, high-current roll-off, leakage, junction charge and series base and collector resistance |
| **MOSFET** | Square law with cutoff, triode and saturation regions |
| **MOSFET (BSIM3)** | BSIM3 version 3 with its charge model. See [BSIM3 transistors](#bsim3-transistors) |
| **MOSFET (BSIM4)** | BSIM4 with its charge model, from a model card or a netlist. See [BSIM4 transistors](#bsim4-transistors) |
| **JFET** | Shockley's square law with $I_{DSS}$ and $V_P$. As placed, the gate conducts when forward biased, holds 3 pF to the source and 2 pF to the drain at zero bias, and drifts with temperature: channel conductance drops 0.7 %/°C at 25 °C and $|V_P|$ widens by 2.2 mV/°C, holding current steady 0.63 V from pinch-off ([InterFET AN-107](https://rhopointcomponents.com/download/interfet-aen-biasing-jfets-to-achieve-zero-drift)). A JFET from a SPICE `.model` card uses its `BETA`, `VTO`, diodes and capacitances instead, so it can also be off at rest |
| **Op-amp** | Voltage-controlled source with finite gain, bandwidth, slew rate and rails. The limits apply inside the solve |
| **SCR, TRIAC** | Fired by gate current and latched until the main current falls below the holding current. See [Thyristors](#thyristors) |
| **DIAC** | Fires at its breakover voltage in either direction, then holds until the current falls below 1 mA |
| **Darlington** | Two BJTs with the middle node between them. See [Darlington pairs](#darlington-pairs) |
| **UJT** | A resistive bar whose lower part conducts better the more emitter current there is. See [Unijunction transistor](#unijunction-transistor) |
| **OTA** | $I_{out} = I_{bias} \tanh(V_d / 2V_t)$. See [Transconductance amplifier](#transconductance-amplifier) |
| **Lamp** | A tungsten filament that heats and cools, with tungsten's resistance at its temperature. See [Lamps](#lamps) |
| **Transmission line** | **Delay** is a lossless signal line with exact delay (Bergeron's method). What arrives was launched between two solver steps: it is read off the cubic through the four steps around that moment where the wave is smooth, and off a straight line at an edge. A cable shorter than the solver's step has both its ends in one step: they are then solved together, and a cable much shorter than the step is a wire. At DC it is a plain connection. **TLine** is a 60 Hz power line with per-mile R, X and B |

### Thyristors

The gate is a junction that drops V_GT at I_GT. At that current the part turns on, and it stays on without gate drive until the main current falls below I_H. A TRIAC does this in both directions, with gate current of either sign. An Ideal part is 10 mΩ when on. A Real part has a junction that drops the **V on** value at 1 A.

Two values are assumptions with no setting: the 1 mA holding current of the DIAC, and the 10 µs over which leftover charge fades after turn-off.

Not modeled:

- An SCR or TRIAC firing without gate current, from too much voltage or from voltage that rises too fast
- Turn-off time, so a part blocks sooner after a zero crossing than a real one
- A latching current higher than the holding current
- The different gate sensitivity of a TRIAC in each quadrant
- Heating

### Noise

The **Noise** button of a [Bode plot](EDITOR_AND_SCOPE.md#bode-plots) and `--netlist-noise` add up what every part makes by itself at its operating point:

| Source | Density |
|---|---|
| Every resistance, also those inside capacitors, coils, transformers and transistors | $4kTR$ in V²/Hz ([Nyquist, 1928](https://doi.org/10.1103/PhysRev.32.110)), at each frequency with the resistance it has there ([Twiss, 1955](https://doi.org/10.1063/1.1722048)) |
| A junction with current $I$ and voltage $V$ | $2qI \coth(V/2V_t)$ in A²/Hz. This is the shot noise $2qI$ of a junction that conducts, and at 0 V the heat noise of its resistance |
| The channel of a MOSFET or JFET | $4kT \cdot \frac{2}{3} \beta \frac{a^2 + ab + b^2}{a + b}$ in A²/Hz, where $a$ and $b$ are how far the gate is above the threshold at the source and at the drain. In saturation this is the usual $\frac{8}{3} kT g_m$, and with no voltage across the channel it is the heat noise of its resistance |
| Flicker noise of a diode, a base junction or a JFET, set with `KF` and `AF` | $K_F I^{A_F} / f$ in A²/Hz |
| Flicker noise of a MOSFET, set with `KF` and `AF` | $K_F g_m^2 / (C_{ox} W L f^{A_F})$ in A²/Hz |
| Noise Source | RMS/√Bandwidth in V/√Hz, up to close to its bandwidth |

`KF` is 0 unless a model or a netlist sets it.

Not modeled: the noise inside op-amps, transconductance amplifiers, current conveyors, regulators, BSIM4 and Verilog-A parts, and the flicker noise of a `VDMOS` card. The plot and the command name the parts they are without.

### Switching levels

- A Schmitt inverter or buffer switches 10% of its output swing above and below its **Midpoint**. The defaults are 2.75 V rising and 1.75 V falling with a 5 V swing. The width follows the typical 25 °C values in TI's [SN74HC14 data sheet](https://www.ti.com/lit/ds/symlink/sn74hc14.pdf), section 5.5: 0.9 V at 4.5 V and 1.3 V at 6 V. Set the levels from your own part's data sheet, since individual parts vary widely.
- An analog switch closes above its **On above** level and opens below its **Off below** level. Set both to the same value for no hysteresis.
- Told to open, an analog switch opens at once. With **Opens** set to *At zero current* it goes on carrying its current until that current reaches zero, as a fault arc or a circuit breaker does, and reads ARC until then. Opened at once in series with an inductance, a switch cuts the current off, and the voltage that step produces depends on the time step and means nothing. The setting has no arc voltage and no chopping current, and on DC, where the current has no zero, the switch stays closed.
- Other gates switch at a single **Threshold**.
- With **Model** set to Real, a gate's output follows its input after **Prop delay**, the same for both edges. A pulse shorter than the delay does not get through. An Ideal gate answers at once.

### Flip-flops, counters and converters

Each part switches at the moment an input crosses its level, not at the end of a time step. They answer at once, with no propagation, setup or hold time.

- Flip-flops, counters and shift registers act on the rising edge. They take the data that was there just before the edge, so a chain on one clock moves one bit per clock, even with ideal gates in the clock line.
- **SR latch:** reset wins when both inputs are high.
- **Decoder:** one input selects Y0 or Y1. Y2 is always low.
- **ADC:** two bits, stepping at 1/4, 1/2 and 3/4 of the voltage on REF. It converts continuously, with no clock.
- **DAC:** two bits, giving 0 to 3/4 of the voltage on REF.
- **Monostable:** a rising edge starts one pulse of length ln 3 × R × C, which you can type in as **Pulse**. Edges during the pulse are ignored.
- **VCO:** a square wave whose phase builds up from the control voltage, so changing the frequency never makes it jump.
- **PLL:** see below.

### The PLL

It follows the frequency of **IN**, like a [CD4046B](https://www.ti.com/lit/gpn/cd4046b) with its second phase comparator. Wire **OUT** to **FB** to copy the input, or put a divider between them to multiply it.

- Each rising edge at IN pushes the oscillator up and each one at FB pushes it down, so in lock the two edges fall together. **LOCK** is high while neither pushes.
- The oscillator goes from **F at 0 V** to **F at VDD** in a straight line. With no input it goes to the low end, and with one that is too fast to the high end.
- The loop filter is inside. **Loop F** and **Damping** set how it settles: a jump in the input's phase overshoots by exp(−2ζ acos ζ / √(1−ζ²)), 21 % at 0.7. That holds while the loop is much slower than the input.
- At a frequency off the middle of the range the comparator pushes harder one way than the other, as the real one does, so there the loop is somewhat off the values you set.

### The 555

<img src="../screenshots/auto/ne555.png" alt="A 555 astable circuit and its waveforms" width="480">

The NE555 block contains the actual circuit: three 5 kΩ resistors, two comparators, a latch of two NOR gates, a discharge transistor and the output stage. Double-click it to see them. With the default parts it runs at 4803 Hz, against 4800 Hz from 1.44/((R_A + 2 R_B) C).

The output does not reach the supply. Both the block and the **555 Timer** part follow the figures of [TI's data sheet](https://www.ti.com/lit/ds/symlink/ne555.pdf):

| Output | Load | Model | Data sheet |
|---|---|---|---|
| High, below the supply | 1 mA | 1.29 V | 1.3 V |
| | 100 mA | 1.64 V | 1.65 V |
| | 200 mA | 2.49 V | 2.5 V |
| Low, on 5 V | 5 mA | 0.028 V | 0.028 V |
| | 40 mA | 0.24 V | 0.23 V |
| Low, on 15 V | 90 mA | 0.41 V | 0.41 V |

- So on 5 V the output is high at about 3.7 V. An oscillator that charges its capacitor from the output spends longer above half the supply than below it.
- The drop shrinks as the chip warms, from -55 to 125 °C as in the figures.
- The supply current of the chip itself is not modelled.

### Segment displays

| Part | Takes | Shows |
|---|---|---|
| **7-Seg Display** | A pin for each segment, and COM | Whatever is lit |
| **14-Seg Display** | A pin for each segment, and COM | Letters as well as digits |
| **Hex Display** | Four bits | 0 to 9, then A b C d E F |
| **BCD Display** | Four bits | 0 to 9, dark above |
| **BCD Decoder** | Four bits | Drives the segments of a 7-Seg Display |

- **Common** says which side the LEDs share. With a common cathode COM goes to ground and a high pin lights its segment. With a common anode COM goes to the supply and a low pin does. The name under the part then ends in CA.
- **Lit by** on the decoder has to match: a high output for a common cathode, as on a [74LS248](https://www.ti.com/lit/ds/symlink/sn74ls247.pdf), or a low one for a common anode, as on a 74LS247. Otherwise the digit shows every segment that should be dark.
- **Codes** on the decoder picks what 10 to 15 look like: the shapes in the table of the 74LS247, or the letters A to F. The BCD display goes dark there, like a [CD4511B](https://www.ti.com/lit/ds/symlink/cd4511b.pdf).
- Every segment is an LED of its own, so it needs its own resistor unless a decoder drives it. It is drawn lit above 0.1 mA and brightest at 20 mA.

Known limits: the Hex and BCD displays only read their pins and draw no current. A display that is scanned one digit at a time shows each instant as it is, not the steady glow an eye sees.

## Component list

### Sources

- Ground reference
- DC Voltage Source (adjustable voltage, internal resistance)
- AC Voltage Source (amplitude, frequency, phase, DC offset, frequency sweep)
- DC Current Source (adjustable current)
- Square Wave Generator (frequency, duty cycle, rise/fall time)
- Triangle Wave Generator (frequency, amplitude)
- Sawtooth Wave Generator (frequency, amplitude)
- Noise Source: Gaussian noise. `RMS` is its RMS voltage and `Bandwidth` its equivalent noise bandwidth, so the density at low frequency is RMS/√Bandwidth and a filter with its corner fc far below the bandwidth passes RMS·√(π/2 · fc/Bandwidth). The voltage depends only on the seed, the part's name, its place and the time: a run repeats exactly, other time steps see the same noise, and every source has noise of its own, a pasted one and the one inside each copy of a block included
- Formula sources: a voltage or a current that is [a formula](NETLISTS.md#spice-files) of voltages, currents and time
- Arbitrary waveform source (`ARB`) - replays a sample table; load your own x/y coordinate list and the scope draws it in X-Y mode

### Passive Components

- Resistor (with optional temperature coefficient)
- Capacitor (with ESR, ESL, leakage resistance models)
- Inductor (with DCR, saturation current models)
- Potentiometer (adjustable wiper position 0-100%)
- Photoresistor (light-dependent resistance)
- Thermistor (NTC with beta model)
- Fuse (with current rating, blow state)
- Transformer, with or without a center tap: [ideal, or with a core that magnetizes, leaks and saturates](#transformers). An ideal one passes DC as well

### Diodes

- Standard Diode (Shockley equation model)
- LED (infrared, red, orange, yellow, green, emerald, blue, white and ultraviolet, with a settable forward voltage)
- Zener Diode (adjustable Vz, Rz)
- Schottky Diode (lower forward voltage)
- Photodiode (a BPW34 as placed, driven by the Lux slider)
- Tunnel Diode (a 1N3712 as placed, with its peak, valley and negative slope)
- Varactor (voltage-variable capacitance)

### Transistors - BJT

- NPN BJT (Gummel-Poon model, adjustable beta, Is, VAF)
- PNP BJT (complementary to NPN)
- Darlington NPN/PNP pairs (an MPSA14 and an MMBTA64 as placed)
- UJT (a 2N2646 as placed)

### Transistors - FET

- N-channel and P-channel MOSFET (square-law model, Vth, Kn, lambda, enhancement or depletion)
- BSIM3 MOSFET with a separate body pin
- N-channel and P-channel JFET (IDSS, VP)

### Thyristors

- SCR (Silicon Controlled Rectifier)
- TRIAC (bidirectional thyristor)
- DIAC (trigger diode)

### Op-Amps

- Op-Amp (gain and rails, and with **Ideal** off also bandwidth and slew rate)
- Real Op-Amp: the same model with 1 mV of offset, 100 nA of bias current, 80 dB of common-mode rejection, 1 MHz, 0.5 V/µs and 75 Ω
- OTA, a transconductance amplifier (half an LM13700)
- Rail-to-rail option

### Controlled Sources

Four pins each: `C+`/`C-` for a voltage input, `I+`/`I-` for a current input and `+`/`-` for the output.

- VCVS (Voltage Controlled Voltage Source)
- VCCS (Voltage Controlled Current Source)
- CCVS (Current Controlled Voltage Source)
- CCCS (Current Controlled Current Source)

### Switches

- SPST Switch (single pole, single throw)
- SPDT Switch (single pole, double throw)
- Push Button (momentary)
- Relay (with coil voltage and resistance)

### Logic Gates

- AND, OR, NOT, NAND, NOR, XOR, XNOR gates and a buffer
- Schmitt inverter and buffer, [with hysteresis](#switching-levels)
- Adjustable logic levels (V_low, V_high, V_threshold)

### Digital

- 555 Timer IC (astable/monostable modes). Without a supply its output stays off
- 7 and 14-segment displays - every segment lights from its own current, decimal point included
- Hex and BCD displays with the decoder built in
- BCD or hex to 7-segment decoder (74LS247, 74LS248), [as described above](#segment-displays)
- Counter - four bits, a reset and a carry-out, with a settable modulus
- D, JK and T flip-flops and an SR latch
- Logic cell - one output that follows up to eight inputs after a delay. The [digital parts of an imported model file](NETLISTS.md#spice-files) become these
- Shift registers (two and eight bits)
- 2:1 multiplexer, 1:2 demultiplexer and decoder
- Half and full adders and a tri-state buffer
- Two-bit ADC and DAC, monostable and VCO, [as described above](#flip-flops-counters-and-converters)

### Wireless

- Antenna TX - publishes the voltage across itself on a channel number
- Antenna RX - set to the same channel, becomes a source of that voltage (both 50 ohm)

### Display & Measurement

- LED indicators (multiple colors)
- 8x8 LED matrix - eight row pins and eight column pins, and each LED lights from its own current
- Lamp (a tungsten filament from its power and voltage ratings)
- Voltmeter (virtual)
- Ammeter (virtual)

### Regulators

- 7805 (5V fixed regulator with IN/OUT/GND terminal labels)
- LM317 (adjustable regulator with IN/OUT/ADJ terminal labels)
- TL431 (programmable shunt reference with K/A/REF terminal labels)

The 7805 and the LM317 pass current from IN to OUT only. Above 2.2 A (1.5 A for the 3.3 V `LDO_REGULATOR` netlist block), they hold the current and the output voltage falls. The TL431 only sinks current, from K to A.

### Subcircuits

- Pin Marker (mark nodes as subcircuit pins with customizable names)
- IC Block (user-defined subcircuit/integrated circuit)

### Other

- Text Annotation (with font size, bold, italic, underline options)
- Voltage Probe (connect to oscilloscope)
