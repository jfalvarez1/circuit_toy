# Building and testing

[Build](#build) · [Run the tests](#run-the-tests) · [Suites](#suites) · [Script the app](#script-the-app) · [Source layout](#source-layout)

## Build

You need Meson 0.60 or newer, Ninja, a C11 compiler (MSVC, GCC or Clang) and SDL2. If SDL2 is missing, Meson builds the copy in `subprojects/`.

```bash
git clone https://github.com/jfalvarez1/circuit_toy.git
cd circuit_toy
meson setup build
meson compile -C build
```

This builds with optimization. A `build` folder from before that was the default keeps its old setting, and large circuits run about three times slower in it. Switch it over with `meson configure build --buildtype=release`.

| System | Install first | Run |
|---|---|---|
| Windows x64 | Visual Studio Build Tools, Meson, Ninja | `./build/circuit-playground.exe` |
| Ubuntu or Debian | `sudo apt-get install meson ninja-build libsdl2-dev` | `./build/circuit-playground` |
| macOS | `brew install meson ninja sdl2` | `./build/circuit-playground` |

CI builds and tests Windows only. The release is a static build, so it needs no Visual C++ runtime.

## Run the tests

```bash
bash tools/run_audits.sh                # everything CI runs
bash tools/run_audits.sh build-static   # the same against another build folder
```

The image checks need `pip install pillow numpy`. On a machine without a display, set `SDL_VIDEODRIVER=dummy`. Suites run side by side, and CI splits them across four jobs with `AUDIT_SHARD`.

You can also run one suite at a time. `template_smoke` tests the simulator without a window, and `circuit-playground` tests the interface.

```bash
build/tools/template_smoke.exe --probe-test
build/tools/template_smoke.exe --probe-test --only Pierce     # one circuit
build/tools/template_smoke.exe --probe-test --probe-dt 1e-6   # a forced time step
```

If a value only matches at one time step, the step is producing the answer. `--probe-dt` is the quick way to find out.

### Only what a change reaches

```bash
python tools/affected.py --map               # once: which lines does each suite run?
python tools/affected.py                     # the suites that run the lines you changed, quickest first
python tools/affected.py --run build-static  # run them
```

The map needs Windows and a Visual Studio prompt, and takes about as long as the whole battery. After that, a change inside a function is placed on the suites that ran that branch, then on those that ran another branch of the same function. A change to a table, a macro or a struct can reach anything, so every suite is listed. The whole battery still runs before a push.

### A fix leaves a check behind

- Add or widen a check that fails without the fix, for the kind of mistake and not only for the one case.
- Hold a new part against its data sheet or its equation at three points or more, and name that check in `tools/part_proof.txt`. `tools/part_proof.py` fails on a part that is missing there. It also lists the parts nothing holds yet, and that list may only get shorter.
- Every row of **Properties**, model toggle and slider has to change a voltage or a current. `--effect-test` tries them all. What is only for the eye is listed there with the reason.
- Run anything that times, latches or oscillates at three time steps or more.

## Suites

### Circuits (`template_smoke`)

| Option | Checks |
|---|---|
| none, or `--verbose` | Every template solves at DC and runs without errors. `--verbose` adds bias voltages |
| `--probe-test` | Template outputs against hand calculations |
| `--demo-test` | Every template shows the behavior it is named for |
| `--class-test` | Each circuit is static, periodic, one-shot or stepped, and stays that way at a finer step |
| `--osc-test` | Oscillators oscillate |
| `--knob-test` | Templates still converge with every value halved and doubled |
| `--switch-test` | Every switch in both positions |
| `--std-test` | Bus voltages against ERCOT, NERC, ANSI C84.1 and NEC limits |
| `--ee-test` | Values shared with the EE Review course |
| `--tesla-test` | Spark-gap firing, ring frequency and tuning |
| `--noise-test` | The noise source: RMS, Gaussian spread, bandwidth, seed, name and time step. The noise of every kind of part against its formula, and kT/C on a capacitor |
| `--burn-test` | No template runs a resistor or LED over its rating |
| `--gallery-test` | Circuits loaded one after another into the same canvas |

### Devices and solver (`template_smoke`)

| Option | Checks |
|---|---|
| `--part-test` | Named parts at their data sheet conditions |
| `--stock-test` | Plain parts as placed, each against its equation: resistors, switches, controlled sources, gates, meters |
| `--sheet-test` | Darlingtons, UJT, OTA, PLL, 555, spark gap, Real Op-Amp, BSIM3, a DC motor, Zeners over temperature and power MOSFETs that take a coil's energy, against data sheets and published equations, at rest and at several step sizes |
| `--op-test` | Operating points shown in **Properties** |
| `--netlist-test` | Netlist parsing and device options |
| `--dvdt-test` | Stored charge against `C dv/dt` worked out outside the solver |
| `--flow-test`, `--direction-test` | Current balances at every node, and passive parts never generate power |
| `--restamp-test` | Reading a current does not change the circuit |
| `--slope-test` | The slopes each part gives the solver are the slopes of its own currents, in every built-in circuit and at points around |
| `--bms-test` | The battery management system: balancing, the charge shown, and each of its limits, at three step sizes |
| `--transformer-test` | Transformers against three measured units and data sheets: open, shorted, switched on, saturated, tapped, at three step sizes |
| `--swing-test` | Rings against their exact solutions at four step sizes, and circuits that do not swing left alone |
| `--accuracy-test` | The tolerance and the longest step: a ring gets closer to its exact solution as the tolerance shrinks, no step passes the longest one at any sample interval, netlists and files keep both, and built-in circuits of constant sources take few steps |
| `--relax-test` | Delays of one resistor and one capacitor against their exact answers, looked at from every tenth of the time constant to every ten: behind pulses, slopes, formulas and sines, on a net that moves, in front of a gate, and after a resistor burns |
| `--spike-test` | What happens between two samples is recorded: pulses, kicks and a capacitor's inrush at their worked-out height at three or more sample lengths, on thinned and decimated recordings and replayed cycles. Steps taken back and impulses without a height of their own do not count |
| `--param-test` | Spark gap, line and transformer limits, and scope presets |
| `--thermal-test`, `--battery-test` | Overload damage, battery packs and sag |
| `--xtal-test`, `--ic-test`, `--line-test` | Crystal impedance, pre-charged capacitors and transmission line delay |
| `--sub-test`, `--spice-test` | Subcircuit blocks and `.SUBCKT` import |
| `--va-test`, `--va-part-test` | The Verilog-A reader and its slopes, and parts made from modules |
| `--bsim4-test` | The BSIM4 transistor: currents, charges and slopes, model cards, ring oscillators and the steps they take |
| `--part-step-test` | A sample taken one solver step at a time ends where a whole sample does, and its steps are of even length |
| `--sketch-test`, `--mcu-test` | The Arduino-style interpreter and the programmable block |
| `--pair-test` | Two circuits on one sheet do not affect each other |
| `--shortcut-test` | The parts a step skips had nothing to do in it, and what the solver keeps from the round before is what it would have worked out again: every built-in circuit, every part and three large circuits, the app's way, with every part asked, with all kept and with three threads that share the work, agree to the last bit. No thread touches what only one may. A circuit gives the same after itself and after another one, and so does one with more formulas than are kept |
| `--steady-test`, `--steady-audit` | A circuit that has settled is shown from one recorded cycle: it matches the solver, an oscillator settles at three step sizes with the same period, it wakes in the middle of a cycle when something is changed, and never hides a part that is about to burn out |
| `--settled-test [NAME]` | It stops being solved only when it has nothing left to do: every built-in circuit, and one bench for each way to be slow, runs as the app shows it and solved all the way, and both are compared long after, the heat of the parts included |

### Scope, drawing and files

| Command | Checks |
|---|---|
| `template_smoke --meas-test`, `--fft-test` | Measurements and spectra against known signals |
| `template_smoke --scope-test`, `--span-test`, `--view-test` | Time base, visible traces and clickable switches |
| `template_smoke --text-test` | Every note and equation in the built-in circuits is well formed and can be drawn |
| `template_smoke --equation-test` | Every number in the notes and labels of the built-in circuits, against the values of the parts and a run of the circuit |
| `template_smoke --state-test` | Parts that hold a state, such as batteries, counters and capacitors, and regulators from a short circuit to almost no load |
| `template_smoke --bode-test` | Frequency sweeps against the exact response, with nothing carried over from one frequency to the next |
| `template_smoke --study-test` | The runs of `.step` and the results of `.meas`: saved, copied and undone with their circuit, at three step sizes, and without a trace in the simulation on the sheet |
| `template_smoke --geom-test`, `--wire-test`, `--label-test` | Wiring, crossings, wires through a symbol or a ground, pins beside their wire, stray junction dots, probe names and text that touches. Also inside the built-in blocks, on pasted netlists, and with every part turned four ways. A block of 1,000 parts has to open and draw without a wait |
| `template_smoke --undo-test`, `--parts-file-test` | Undo on every template, and every part type through both file formats |
| `circuit-playground --layout-test` | No overlapping controls, and the filter box finds what is typed |
| `circuit-playground --legible-test` | Every circuit opens readable, stays whole in twelve window sizes once it has run, and nothing is drawn over a text. Leads reach their pins, also on a diagonal |
| `circuit-playground --symbol-test` | Every part has a symbol with a lead at each pin, the outline of each gate closes, each display lights the right strokes, turned any way, and the name of a net stands in the middle of its tag |
| `circuit-playground --flowdir-test` | Current arrows with slow reversals, fast AC, DC bias and ripple |
| `circuit-playground --bode-view-test` | The curves, marks and readings in the Bode window against the exact response, at several window sizes, and what each click does |
| `circuit-playground --study-view-test` | The Measurements window: its numbers, what each click does, that nothing below it is clicked, and that no text covers another |
| `circuit-playground --autoset-test`, `--trig-test`, `--bounce-test` | Autoset, triggering and a steady trace |
| `circuit-playground --spike-view-test` | A spike between two samples is drawn at its height, measured and triggered on: docked, popped out, paused, on a long recording and on a replayed cycle |
| `circuit-playground --net-name-test` | The Net tool with real clicks and keys: joining by name, undo and redo, deletes taken back, names that are refused, files, and a circuit placed twice |
| `circuit-playground --place-test`, `--prop-test`, `--value-sweep` | Placing circuits and editing every property |
| `circuit-playground --effect-test` | Every property and model toggle changes the circuit, and the Tmp and Lux sliders reach the parts they should. A part's name after it tests that part alone |
| `python tools/svg_audit.py` | SVG exports are valid. `--app EXE --output DIR` checks the desktop export |
| `python tools/gallery_outputs.py EXE --output FILE` | Every circuit draws a visible trace in a fresh window |
| `python tools/fit_thermal.py FILE` | Not a test: [fits a thermal resistance and time constant](DEVICE_MODELS.md#fit-a-package) to a measurement |

`--dvdt-test` exists because current-balance checks cannot see a wrong sign in a device's charge: the reported current comes from the same equations, so it always agrees with itself.

### The app itself

These launch the real program, press things and look at the result.

```bash
python tools/gui_smoke.py --quick        # 12 circuits. Leave out --quick for all of them
python tools/gui_smoke.py --only Pierce  # match by name. Add --keep to keep the screenshots
python tools/undo_gui.py build/circuit-playground.exe
python tools/keys_gui.py build/circuit-playground.exe
python tools/trace_stability.py build/circuit-playground.exe
python tools/edge_gui.py build/circuit-playground.exe
```

`gui_smoke.py` checks that a schematic and a trace are drawn, then clicks zoom, fit, pan and a breaker.

### Debugging a circuit

```bash
build/tools/template_smoke.exe --nodes "Wien"        # node numbers for one template
build/tools/template_smoke.exe --trace "87 " 0.3     # each node's range over a run
build/tools/template_smoke.exe --trace-file my.ckt 0.3 1e-5   # the same for a saved circuit, at a step you choose
build/tools/template_smoke.exe --response "RC BP"    # amplitude against frequency
NEWTON_TRACE=1 build/tools/template_smoke.exe --netlist-solve x.cir   # each solver pass
```

[Command-line traces](NETLISTS.md#command-line-traces) covers the netlist commands. [TEST_PLAN.md](../TEST_PLAN.md) is the manual test plan and [TEMPLATE_AUDIT.md](../TEMPLATE_AUDIT.md) has the hand calculations for each template.

## Script the app

```bash
build/circuit-playground.exe --template Tesla --size 1400x900 --frame 300 --shot out.bmp --exit
build/circuit-playground.exe --template LP --record frames 48 3 --exit      # 48 frames, one in every 3
build/circuit-playground.exe --template LP --click 867,22,40 --shot z.bmp --exit
build/circuit-playground.exe --template LP --drag 600,500,900,560,50 --shot p.bmp --exit
build/circuit-playground.exe --keys "^mosfet|" 24 8 --record DIR 48 3 --exit
build/circuit-playground.exe --help
```

- `--template` accepts a full name, a short name or any unique part of one. No match, or more than one, is an error with exit code 2.
- In `--keys`, `^` opens search, `|` is Enter, `~z` is Ctrl+Z, `#` is Delete and `%` is Escape.
- `--state-out FILE` writes the parts, wires, probes, tool, undo depth and scope settings as JSON.
- `--shot` and `--record` advance by fixed steps instead of the clock, so the same command draws the same picture.
- `tools/make_media.py` uses these options to produce the screenshots in this repository.

## Make a release

1. Set the version in `include/version.h` and write `docs/releases/vX.Y.Z.md`. Push, and wait for CI to pass.
2. Push the tag `vX.Y.Z`. CI runs every suite on it, builds the ZIP with `tools/package_release.py`, and publishes it with those notes.
3. Download the ZIP, extract it to an empty folder and start the app.

To build the ZIP yourself, run `python tools/package_release.py <static build>/circuit-playground.exe`. It refuses a build that needs a DLL, a missing licence and a link that leads nowhere.

## Source layout

| Path | Contents |
|---|---|
| `src/simulation.c`, `src/matrix.c` | Solver and time stepping |
| `src/component.c`, `src/logic.c` | Device models and logic parts |
| `src/netlist.c`, `src/spice.c` | Netlist reader and `.SUBCKT` import |
| `src/circuits.c` | Built-in circuits |
| `src/small_signal.c`, `src/freq_sweep.c`, `src/bode_panel.c` | Frequency response, noise and their window |
| `src/analysis.c` | Monte Carlo |
| `src/ui.c`, `src/input.c`, `src/render.c` | Interface, input and drawing |
| `src/render_svg.c` | SVG export |
| `src/file_io.c`, `src/settings.c` | Saved circuits and preferences |
| `tools/` | Test runners and media scripts |
| `include/` | Headers |
