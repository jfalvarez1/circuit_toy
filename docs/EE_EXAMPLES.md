# Companion experiments for EE Review

Each experiment starts with the [original export](EE_DIRECT.md) and changes a connection, model, stimulus or measurement. Both the course and the exported originals stay untouched. The generator stops if it cannot find an expected line in the original.

## Open an experiment

Use fresh output directories. From the Circuit Toy repository root, run

```powershell
node tools/ee_review.js ../EE_Review out/current
python tools/ee_examples.py out/current out/examples
./build/circuit-playground.exe --netlist out/examples/m16l04.cir --scope "2.2u steps=22000 gate_h gate_l sw filt"
```

Open `out/current/m16l04.cir` separately to inspect the original bridge. In the companion file, follow the high-side source to the positive rail, then look at the two gate waveforms. Check that one transistor switches off before the other switches on. A fixed duty cycle lets you study the carrier and output filter. Testing audio reproduction requires modulation.

## What changes

The 18 source tables produce 19 files because the filter has separate AC and pulse tests. Each output file starts with a comment describing the change. The same notes appear in `index.json`.

| File | Experiment |
|---|---|
| `m05l11-4.cir` | Give the mirror a 10 kΩ output load to ground to set its DC level under sine drive. |
| `m05l11-5.cir` | Add 9.53 kΩ Q5 emitter degeneration, 1 nF compensation and a 1 kΩ crossover path. Ground the feedback divider and drive with 1 mV at 1 kHz. |
| `m07l02.cir` | Compare a light 1 kΩ load with the original 8 ohms using the same small-signal BJTs. |
| `m09l01.cir` | Move the divider tap to the emitter and bypass the base. |
| `m09l01-3.cir` | Move the divider tap to the emitter and bypass the base. |
| `m09l01-5.cir` | Lighten the RC ladder load with 100 kΩ input and set the inverting gain to 35. Seed C1 at 1 mV. |
| `m09l03.cir` | Characterize the crystal in isolation with a 1 V AC source and a 1 kΩ sense resistor. The original inverter, shunt and loads are disconnected for this impedance test. |
| `m11l02.cir` | Compare assumed 10 and 100 µA stage bias with 100 kHz and 1 MHz gain-bandwidth, and 0.05 and 0.5 V/µs slew. The supply sinks model quiescent power only. |
| `m12l12.cir` | Connect 48 V to the open end of LLOAD and use a power NMOS with 100 pF output capacitance. |
| `m13l01-3.cir` | Supply the capacitor and load with the 3.3 V regulator from the first table, driven from 5 V. |
| `m14l02.cir` | Join the undriven in_filt net to in. Retain the parallel loss and series resistance. |
| `m14l06.cir` | Keep the opposite winding dots, return the RCD clamp to the input rail and use 20% duty for the 150 V bus. |
| `m14l07-ac.cir` | Put winding resistance in series with L1 for the AC test. |
| `m14l07-tran.cir` | Put winding resistance in series with L1 for the pulse test. |
| `m16l03.cir` | Stack each differential source on its common-mode source and add matched 5 kΩ feedback to both input amplifiers. Retain the 100 ohm gain resistor between the inverting inputs. |
| `m16l04.cir` | Put the PMOS source at +12 V and drive the gates relative to their rails with non-overlapping pulses. Fixed duty tests the carrier and filter only. |
| `m17l02.cir` | Buffer the held voltage with unity feedback. Read the hold node with a virtual 8-bit, 3.3 V instrument. |
| `m17l04.cir` | First-order demonstration. Use a feedback capacitor, a clocked one-bit quantizer at 1 MHz and a bipolar 1 V feedback DAC. |
| `m20l08.cir` | Use the timing in the prose. Start the clock at 25 ns with a 50 ns period and alternate data every 50 ns. |
