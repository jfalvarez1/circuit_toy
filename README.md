# Circuit Playground

A free circuit simulator for Windows. Draw a schematic, put probes on it and watch the signals on a live oscilloscope. It comes with 212 ready-made circuits, from an RC filter to a Tesla coil.

**[Download for Windows](https://github.com/jfalvarez1/circuit_toy/releases/latest/download/circuit-playground-windows.zip)** · unzip and run `circuit-playground.exe`. There is no installer. The app [updates itself](docs/EDITOR_AND_SCOPE.md#files-and-updates) when a new release comes out.

<!-- That link has no version in it on purpose. GitHub resolves /releases/latest/download/<name>
     to whichever release is newest, and CI uploads the zip a second time under this fixed name
     alongside the versioned one, so the link never needs editing and never goes stale. The
     versioned copy stays because the updater asks for it by name. -->

[Browse the circuits](docs/SCHEMATICS.md) · [Documentation](#documentation) · [Release notes](https://github.com/jfalvarez1/circuit_toy/releases)

![Circuit Playground running a Wien bridge oscillator with its clipped sine wave on the oscilloscope](screenshot.png)

## Dark screen or white paper

Click **BW** in the toolbar, or run `--style schematic`, to switch the schematic and oscilloscope from the dark default to black on white for printing and reports. Both views save as BMP screenshots or SVG schematics.

<table>
<tr>
<td width="50%"><img src="screenshots/auto/damping_ladder.png" alt="Three series RLC damping circuits and scope waveforms in dark view"><br>Dark view (default)</td>
<td width="50%"><img src="screenshots/auto/damping_ladder_schematic.png" alt="Three series RLC damping circuits and scope waveforms in black-on-white print view"><br>White print view (<code>BW</code> / <code>--style schematic</code>)</td>
</tr>
</table>

## What you can do

- **Start from a working circuit.** Pick one from the **Circuits** tab. It loads running, with probes in place and a note (most with a typeset equation) explaining how it works.
- **Measure it.** The scope has 8 channels, triggering, cursors, FFT and an X-Y mode. It also pops out into its own window.
- **Use real parts.** Choose a 2N3904, IRF540N, LM741 or LM317 and get its gain, limits and speed. Parts overheat when you overload them.
- **Analyze it.** Run Bode plots and Monte Carlo tolerance checks, or change the temperature and light level.
- **Bring in a netlist.** Load a SPICE `.cir` file, or import a vendor's model as a block you can place and save with the circuit. Compact models in Verilog-A work [from their source](docs/NETLISTS.md#verilog-a-models), and **Convert** [rewrites a file](docs/NETLISTS.md#convert-a-file) for ngspice, LTspice or PSpice.
- **Undo anything.** Ctrl+Z takes back any edit, including replacing the whole circuit.

## Beyond the basics

These circuits look simple and are hard to simulate. Press **Load** and pick one, or drop the file on the window. It opens with its signals on the scope, and the notes in the file say what the right answer is and why.

| File | What makes it hard | What you see |
|---|---|---|
| [even-latch.cir](examples/hard-cases/even-latch.cir) | Two identical halves that could balance in the middle | It falls to one side: 4.61 V and 0.07 V |
| [lossless-tank.cir](examples/hard-cases/lossless-tank.cir) | An LC circuit with nothing to lose energy in | After 100 cycles it still swings from 0 to 2 V |
| [trapped-charge.cir](examples/hard-cases/trapped-charge.cir) | A net that only a capacitor and a diode touch | It comes back to within 1 µV of 0 V, 100 times |
| [blocking-diodes.cir](examples/hard-cases/blocking-diodes.cir) | Two diodes that are both off | 80 fA of leakage sets the voltage: 9.998 V |
| [filter-with-delay.cir](examples/hard-cases/filter-with-delay.cir) | A Laplace transfer function with a delay in it | 0 V for 5 µs, then a 53% overshoot |

They need a build from `main`, which is newer than the v3.35.0 download. Some other things to try:

- **Exact switching.** Gates, the 555 and driven switches flip [when their input crosses the level](docs/NETLISTS.md#how-the-solver-steps), not at the next time step.
- **Heat.** Power MOSFETs and the LM741 warm up as they work, and [their behavior shifts with it](docs/DEVICE_MODELS.md#mosfet-self-heating). Overloaded parts burn out.
- **Magnetic memory.** An inductor core can follow a full [hysteresis loop](docs/DEVICE_MODELS.md#magnetic-hysteresis), minor loops included.
- **Code in the circuit.** A programmable block runs Arduino-style code and drives its pins from it. Open **Blink**.
- **Power grids.** 345 and 765 kV lines, three-phase plants and [the relays that protect them](docs/CIRCUITS.md).

## Quick start

1. Open the **Circuits** tab on the left and click a circuit, or press **Ctrl+K** and type a part name to place it.
2. Press **W** and click two terminals to wire them together.
3. Press **P** and click a node to put a scope probe on it.
4. Click **Run**.
5. Select any part to change its values in **Properties**. You can type `4.7k`, `100n` or `10u`.

![Searching for a part and placing it with Ctrl+K](gifs/auto_spotlight_search.gif)

## Shortcuts

| Key | Action |
|---|---|
| Ctrl+K | Find a part by type or part number and place it |
| W, P, S | Wire, probe and select tools |
| R, C, L, D, V, G | Place a resistor, capacitor, inductor, diode, DC source or ground |
| Ctrl+R | Rotate |
| Delete | Delete the selection |
| Ctrl+Z, Ctrl+Y | Undo, redo |
| F5, F6, F10 | Run, pause, single step |
| I | Show current flow |
| Wheel, middle-drag | Zoom, pan |

The [editor and scope guide](docs/EDITOR_AND_SCOPE.md#keyboard-and-mouse) has the full list.

## Gallery

<table>
<tr>
<td width="50%"><img src="screenshots/auto/power_plant.png" alt="Three-phase power plant stepping 18 kV up to 345 kV with its sine waves on the scope in dark view"><br>Three-phase power plant, 18 kV to 345 kV</td>
<td width="50%"><img src="screenshots/auto/relay_overcurrent_schematic.png" alt="50/51 overcurrent protection relay tripping on a feeder fault in white print view"><br>Overcurrent protection relay (50/51)</td>
</tr>
<tr>
<td width="50%"><img src="screenshots/auto/tesla_coil_schematic.png" alt="Spark-gap Tesla coil with damped 186 kHz high-voltage ring burst in white print view"><br>Spark-gap Tesla coil</td>
<td width="50%"><img src="screenshots/auto/buck_converter.png" alt="Buck converter stepping 12 V down to 6 V in dark view with 5 V switch drive and output ripple"><br>Buck converter, 12 V down to 6 V</td>
</tr>
<tr>
<td width="50%"><img src="screenshots/auto/colpitts.png" alt="MOSFET Colpitts oscillator running at 712 kHz in dark view"><br>Colpitts oscillator (MOSFET)</td>
<td width="50%"><img src="screenshots/auto/six_pulse_rectifier_schematic.png" alt="Six-pulse three-phase diode rectifier in white print view showing V+ and V- buses"><br>Six-pulse three-phase rectifier</td>
</tr>
</table>

[More screenshots and the full circuit list](docs/CIRCUITS.md)

## Build from source

You need Git, a C11 compiler, Meson 0.60 or newer, and Ninja. SDL2 is fetched for you if it is missing.

```powershell
git clone https://github.com/jfalvarez1/circuit_toy.git
cd circuit_toy
meson setup build
meson compile -C build
./build/circuit-playground.exe
```

Windows x64 is the main platform and the one CI tests. Linux and macOS build from the same source. [Building and testing](docs/TESTING.md) covers them and the test suite.

## Documentation

| Page | What is in it |
|---|---|
| User guide | The full manual. It comes with the download: open `guide.html` in a browser |
| [Editor and scope](docs/EDITOR_AND_SCOPE.md) | Tools, shortcuts, measurements, Bode plots, subcircuits |
| [Circuits](docs/CIRCUITS.md) | Every built-in circuit, with notes on the power, interview and battery sets |
| [Schematics](docs/SCHEMATICS.md) | All 212 circuits as vector drawings |
| [Device models](docs/DEVICE_MODELS.md) | What each part simulates, data sheet sources and known limits |
| [Netlists](docs/NETLISTS.md) | SPICE syntax, Verilog-A, file conversion, solver options and command-line traces |
| [EE Review circuits](docs/EE_DIRECT.md) | Running the [EE Review](https://github.com/jfalvarez1/EE_Review) course circuits |
| [Building and testing](docs/TESTING.md) | Linux and macOS builds, the test suite, scripting the app |

These pages describe the `main` branch. Some features, such as SVG export and the newest device models, are not in the v3.35.0 download yet. Build from source to use them.

## Known limits

- Encrypted vendor models can't be read. The import message names every line it leaves out.
- Long power lines are modeled at 60 Hz, and signal cables are lossless. Neither shows dispersion.
- Device models follow typical data sheet values. A real part can differ from them by a wide margin.

## License and credits

MIT. See [LICENSE](LICENSE).

The BSIM3 and BSIM4 transistor models follow the equations published by the BSIM Research Group at the University of California, Berkeley. The code is this project's own.

Inspired by [Paul Falstad's circuit simulator](https://www.falstad.com/circuit/) ([source](https://github.com/pfalstad/circuitjs1)) and [The Powder Toy](https://github.com/The-Powder-Toy/The-Powder-Toy).
