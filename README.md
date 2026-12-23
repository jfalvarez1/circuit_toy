# Circuit Playground

A free circuit simulator for Windows. Draw a schematic, put probes on it and watch the signals on a live oscilloscope. It comes with 211 ready-made circuits, from an RC filter to a Tesla coil.

**[Download for Windows](https://github.com/jfalvarez1/circuit_toy/releases/latest/download/circuit-playground-windows.zip)** · unzip and run `circuit-playground.exe`. There is no installer. The app [updates itself](docs/EDITOR_AND_SCOPE.md#files-and-updates) when a new release comes out.

<!-- That link has no version in it on purpose. GitHub resolves /releases/latest/download/<name>
     to whichever release is newest, and CI uploads the zip a second time under this fixed name
     alongside the versioned one, so the link never needs editing and never goes stale. The
     versioned copy stays because the updater asks for it by name. -->

[Browse the circuits](docs/SCHEMATICS.md) · [Documentation](#documentation) · [Release notes](https://github.com/jfalvarez1/circuit_toy/releases)

![The schematic editor with a circuit running and its signals on the oscilloscope](screenshot.png)

## What you can do

- **Start from a working circuit.** Pick one from the **Circuits** tab. It loads already running, with probes in place and a note explaining how it works.
- **Measure it.** The scope has 8 channels, triggering, cursors, FFT and an X-Y mode. It also pops out into its own window.
- **Use real parts.** Choose a 2N3904, IRF540N, LM741 or LM317 and get its gain, limits and speed. Parts overheat when you overload them.
- **Analyze it.** Run Bode plots and Monte Carlo tolerance checks, or change the temperature and light level.
- **Bring in a netlist.** Open a SPICE `.cir` file, or import a vendor's model as a block you can place and save with the circuit.
- **Experiment freely.** Ctrl+Z takes back any edit, including replacing the whole circuit.

## Quick start

1. Open the **Circuits** tab on the left and click a circuit, or press **Ctrl+K** and type a part name to place it.
2. Press **W** and click two terminals to wire them together.
3. Press **P** and click a node to put a scope probe on it.
4. Click **Run**.
5. Select any part to change its values in **Properties**. You can type `4.7k`, `100n` or `10u`.

![Searching for a part and placing it with Ctrl+K](gifs/spotlight_search.gif)

## Shortcuts

| Key | Action |
|---|---|
| Ctrl+K | Search for a part or circuit |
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

| | |
|---|---|
| ![Wien bridge oscillator](screenshots/auto/wien_oscillator.png) Wien bridge oscillator | ![RLC damping](screenshots/auto/damping_ladder.png) Under, critical and over-damped |
| ![Tesla coil](screenshots/auto/tesla_coil.png) Spark-gap Tesla coil | ![Power plant](screenshots/auto/power_plant.png) Three-phase power plant |
| ![I2C bus](screenshots/auto/i2c_bus.png) I2C bus with two open-drain drivers | ![Pop-out scope](screenshots/auto/scope_panel.png) The scope in its own window |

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
| [Schematics](docs/SCHEMATICS.md) | All 211 circuits as vector drawings |
| [Device models](docs/DEVICE_MODELS.md) | What each part simulates, data sheet sources and known limits |
| [Netlists](docs/NETLISTS.md) | SPICE syntax, solver options and command-line traces |
| [EE Review circuits](docs/EE_DIRECT.md) | Running the [EE Review](https://github.com/jfalvarez1/EE_Review) course circuits |
| [Building and testing](docs/TESTING.md) | Linux and macOS builds, the test suite, scripting the app |

These pages describe the `main` branch. Some features, such as SVG export and the newest device models, are not in the v3.35.0 download yet. Build from source to use them.

## Known limits

- UJTs can be placed, but they do not trigger yet.
- Encrypted vendor models, BSIM4 MOSFET models and `LAPLACE` sources can't be read. The import message names every line it leaves out.
- Long power lines are modeled at 60 Hz, and signal cables are lossless. Neither shows dispersion.
- A buck converter with an ideal switch can run away when both the switch and the diode are off. The [roadmap](docs/ROADMAP.md) has the details.
- Device models follow typical data sheet values. A real part can differ from them by a wide margin.

## License and credits

MIT. See [LICENSE](LICENSE).

Inspired by [Paul Falstad's circuit simulator](https://www.falstad.com/circuit/) ([source](https://github.com/pfalstad/circuitjs1)) and [The Powder Toy](https://github.com/The-Powder-Toy/The-Powder-Toy).
