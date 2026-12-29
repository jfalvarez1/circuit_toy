# Editor and scope

[Build a circuit](#build-a-circuit) · [Keyboard and mouse](#keyboard-and-mouse) · [Oscilloscope](#oscilloscope) · [Pop-out scope](#pop-out-scope) · [Bode plots](#bode-plots) · [Measurements](#measurements) · [Monte Carlo](#monte-carlo) · [Current flow](#current-flow) · [Subcircuits](#subcircuits) · [Export a drawing](#export-a-drawing) · [Display settings](#display-settings) · [Files and updates](#files-and-updates)

## Build a circuit

1. Pick a part from the **Parts** tab, or press **Ctrl+K** and type a name such as `mosfet` or `power line`. Click the canvas to place it.
2. Press **W** and click two terminals to join them.
3. Press **P** and click a node to add a scope probe.
4. Select a part to edit its values in **Properties**. Engineering suffixes work: `1k`, `4.7u`, `10n`.
5. Click **Run**.

![Typing a part name in search and placing it](../gifs/auto_spotlight_search.gif)

- **Undo** covers every edit, including deleting a selection, changing a value, clearing the canvas and loading another circuit. One press takes back one action. A restored part reconnects to the nets it was on.
- **Net names instead of wires.** Press **N**, click a pin or a wire, type a name and press Enter. All nets with the same name are connected, wherever they are on the sheet. A small flag shows the name. Click the flag to select the net: **Properties** shows its voltage and how many places it joins, and **Delete** takes the name off. A name has up to 15 letters, digits or `_ + - . # / $`, and capitals make no difference. Ground keeps its own symbol. A circuit from the **Circuits** tab that is placed twice gets its own names, such as `TAP1_2`.
- **Names on probes.** Click a probe and type a name such as `Vout`. The scope uses it everywhere in place of CH2. Clear it to go back to the channel number.
- **Switches** show their state on the drawing: `CLOSED` or `OPEN`, `POS n`, and `ON` or `OFF`. `MAN` means manual control.
- **Equations.** Put LaTeX between dollar signs in a **Text** part, such as `$f = \frac{1}{2\pi\sqrt{LC}}$`, and it is drawn as an equation, in exported drawings too. Fractions, roots, powers, indices and Greek letters work.
- **Search by letters and digits.** `SPI 8` finds the eight-bit shift register, and `2N3904` that transistor.
- **Temperature and light.** The **Tmp** slider runs from −40 to +125 °C and **Lux** from 0 to 100%. Tmp reaches thermistors, semiconductors and every other part that depends on temperature. Lux reaches photoresistors and photodiodes.

## Keyboard and mouse

| Key | Action |
|---|---|
| Ctrl+K, Ctrl+Space | Find a part by type or part number and place it |
| / | Jump to the filter box in the left panel |
| Esc | Cancel, clear the selection and return to the select tool. Also cancels an update that is counting down |
| W, P, N, S | Wire, probe, net name and select tools |
| R, C, L, D | Place a resistor, capacitor, inductor or diode |
| V, Shift+V | Place a DC or AC voltage source |
| G, T | Place a ground or an SPST switch |
| Ctrl+R | Rotate the selected part, or the one you are placing |
| Delete, Backspace | Delete the selection |
| Ctrl+C, Ctrl+X, Ctrl+V, Ctrl+D | Copy, cut, paste, duplicate |
| Ctrl+A | Select everything |
| Ctrl+Z | Undo |
| Ctrl+Y, Ctrl+Shift+Z | Redo |
| Ctrl+S, Ctrl+O, Ctrl+N | Save, open a circuit or a SPICE netlist, new |
| F5, F6 | Run, pause |
| F10 or . | Advance one step |
| Space | Run or pause. With a switch or push button selected, flip it instead |
| +, - | Raise or lower the selected part's value by 10% |
| F, Shift+F | Raise or lower the selected source's frequency |
| I, H | Show current flow, show the heat map |
| F1, F2 | List shortcuts, show or hide value labels |
| F3, F4 | Dim or brighten the window |
| F12 | Save a screenshot |
| Ctrl+B | Switch to black on white |
| Ctrl+G | Turn the selection into a subcircuit |
| Ctrl+0, Ctrl++, Ctrl+- | Reset, zoom in, zoom out |

| Mouse | Action |
|---|---|
| Wheel | Zoom the canvas, or scroll the panel under the pointer |
| Middle-drag | Pan. On a trackpad, use the **Pan** tool and the toolbar's **-**, **+** and **Fit** |
| Double-click a wire | Split it, while the simulation is paused |
| Double-click a block | See what is inside |
| Wheel over the scope | Volts/div. Hold Shift for time/div |
| Left-drag on the scope | Set the trigger level |
| Middle-drag on the scope | Pan the traces |

## Oscilloscope

| Control | What it does |
|---|---|
| **Channels** | Up to 8 probes, each with its own color |
| **V+ / V-** | 1 mV to 500 kV per division. The **ALL** and channel chips choose whether it moves every trace or one |
| **T+ / T-** | Time per division, up to 100 s |
| **Autoset** | Fits the scales to the signals |
| **Stack** | Gives each channel its own band and zero line |
| **AC** | Removes each trace's DC level |
| **Fit** | In stacked view, scales each band to its own signal |
| **Trigger** | Auto, Normal or Single, on a rising, falling or either edge of any channel. A spike between two samples counts when the samples themselves never cross the level |
| **CUR** | Cycles Off, Waveform and Screen cursors |
| **Y-T**, **X-Y** | Switches between voltage over time and one channel against another |
| **FFT** | Spectrum with THD, SNR and the fundamental's frequency. Those three are read from the samples themselves, by a fit of the tone and its harmonics up to the tenth, so they depend neither on the window nor on where between two bins the tone falls, and hold with as few as two periods on screen |

- **Reading a point.** Move over the screen for the time, pointer voltage and signal voltage. With cursors off, click a trace to select its channel. Missing samples show as unavailable.
- **Cursors.** Waveform cursors ride the trigger channel and read t, V, Δt, 1/Δt, ΔV and dV/dt, with peak-to-peak, mean and RMS between them. Screen cursors add two horizontal voltage bars. Drag any bar. A `*` marks the active one.
- **Measurements.** Peak-to-peak, RMS, average, frequency, period and duty cycle. Peak-to-peak, maximum and minimum include what lies between two samples.
- **Math channels.** Add, subtract, multiply, divide, derivative, integral, absolute value, invert, log and square root.
- **Persistence** leaves a fading trail so variations stay visible.
- **Time between samples.** Changing time/div also sets **dt**, at 20 or more samples per division and never coarser than the circuit needs. The **-** and **+** buttons override it until you change time/div again, and **Auto** takes that back. An oscillator with no source is measured as it runs and tightened to about 100 samples per cycle. This is how often the scope gets a value. The solver takes its own steps in between, as described below.
- **Spikes between samples.** The scope keeps the lowest and the highest value of every solver step between two samples, and draws them. A spike far shorter than a sample stands at its true height, also on a long recording, in a paused capture and once the app says **Steady**. One shorter than a hundred-thousandth of a sample can still be missed. RMS, average, frequency, duty cycle, rise and fall times, FFT, X-Y and the cursors read the samples only. For the shape of a spike, or a rise time shorter than **dt**, turn time/div down.
- **Steady.** Once every value of a circuit repeats from cycle to cycle, with nothing left to settle, the app stops solving it and shows the recorded cycle. The status bar then says **Steady**. Parts go on warming up. Changing a value, a switch, a wire or the light solves it again from that moment.

## Accuracy and step size

With nothing selected, **Properties** shows what the solver is asked for in this circuit. Clicking **dt** in the toolbar leads there too. The settings are saved with the circuit, and Ctrl+Z takes a change back.

| Setting | What it does | When to change it |
|---|---|---|
| **Accuracy** | A click goes from Normal to Precise to Fast. It sets the tolerance to 0.001, 0.0001 or 0.01 | Precise for a high-Q filter or a small ripple on a large voltage. Fast for a first look at a slow circuit |
| **Tolerance** | The error one step may leave, relative to the signal, from 1e-7 to 0.01. A smaller number takes more steps | To check a result: make it ten times smaller. If the curve stays where it is, the result does not depend on it |
| **Max step** | No step is longer than this. **Auto** leaves it to the scope and the circuit | When something short is missed, such as a narrow pulse. For more accuracy, lower the tolerance instead |

The solver makes each step as long as the tolerance allows. It takes many short steps at an edge and few where little happens. A circuit at rest gets one step per sample, or none at all once the status bar says **Steady**.

What the settings cost, measured on six circuits with exact solutions:

| Accuracy | Steps against Normal | Error against Normal |
|---|---|---|
| Fast | a third to the same | the same to 9 times more |
| Precise | the same to 3 times more | 2 to 20 times less |

A step shorter than needed only costs time. The line under the settings shows how many steps each sample takes now.

In a circuit of 64 parts or more, up to three processor cores can share the work of a step. Now and then the program times a few steps with one core and a few with all of them, and keeps the quicker way. The results are the same to the last digit.

## Pop-out scope

![The scope in its own window, with knobs for each control](../screenshots/auto/scope_panel.png)

**PopOut** moves the scope into its own window with a front panel. Drag a knob up or down to turn it. The knobs and the docked buttons control the same settings.

| Knob | Range or effect |
|---|---|
| **VOLTS/DIV** | 1 mV to 500 kV in 1-2-5 steps |
| **TIME/DIV** | 1 ns to 100 s in 1-2-5 steps |
| **POSITION** | Moves the selected channel up or down |
| **TRIG LEVEL** | Trigger voltage |
| **INTENSITY** | Screen brightness, the same as **Brt** in the status bar |
| **CHANNEL** | Channel used by POSITION and the trigger |

The **INPUTS** strip has one volts/div knob per channel. Turning one also selects that channel. A channel you have not touched follows the main knob. **KNOBS / SLIDERS** switches the control style, and the app remembers your choice.

![The pop-out scope in X-Y mode](../screenshots/auto/scope_panel_xy.png)

## Bode plots

![The response of a twin-T notch filter, with its dip at 60 Hz](../screenshots/auto/bode_plot.png)

1. Put a sine source at the input and a probe at each point you want to see.
2. Click **Analysis** on the scope, then **Bode**.

The window shows gain in dB and phase in degrees, one curve for each probe. The text above the curves gives the highest gain, where it is 3 dB less, and the value under the pointer. It speaks of one probe, which you pick with the buttons above the curves.

- **Click a plot** to leave a line there and read its values. Click the line to take it away.
- **Click a frequency** below the plot to make it ten times higher. Past the end it starts over. The range goes from 0.1 Hz to 10 GHz.
- **Drag** the title to move the window and an edge to size it.

The button that says **Small signal** picks what is worked out. Each click moves on to the next kind:

| Button | Shows |
|---|---|
| **Small signal** | The response to a signal too small to change how any part behaves. An edit to the circuit redraws it at once |
| **Full signal** | The response to the source as large as it is drawn, measured by running the circuit at each frequency. This one shows clipping and slew limits. It takes longer, so click **Update** after an edit |
| **Noise** | The [noise that the parts make by themselves](DEVICE_MODELS.md#noise), in volts per root hertz, and all of it in the range in volts rms. It needs no source |

Some parts, such as a 555 or a flip-flop, only switch and have no small-signal response. The window says which one it is, and measures the full signal instead.

## Measurements

![The output of a filter with five resistors, and a table with the peak, overshoot and rise time of each](../screenshots/auto/measurements.png)

A netlist can say what to measure and which value to step, with [`.meas` and `.step` lines](NETLISTS.md#measurements-and-steps). The window opens with such a file. Later, click **Analysis** on the scope, then **Meas**.

- **Click a line** of the table to pick the curve of that run.
- **Click the name of a result** to plot it over the value that was stepped. Click it again for the curves.
- **Point at a dash** to see why there is no result.
- **Update** makes the runs again after you changed the circuit.
- **Save table** writes all results to a file with commas, a line for each run. `--meas-out FILE` does it from the command line.

The runs are made on a copy of the circuit, a little in each frame. The simulation on the sheet stays as it is.

## Monte Carlo

Click **MC** on the scope toolbar to vary every component by the tolerance you choose there, for up to 1000 runs. Values follow a Gaussian distribution. The results give the mean, standard deviation, minimum, maximum and the 1% and 99% points.

## Current flow

Click **Flow** on the toolbar or press **I** to show or hide current flow animation on wires and two-terminal parts.

- **Moving dots** follow the current and reverse with slow AC. They speed up with the logarithm of the current.
- **Paired arrows** (`< >`) mark current that reverses too fast to animate. A stronger arrow shows a lasting bias in one direction. Short segments and small symbols leave them out.
- Very brief pulses can fall between frames. Use the scope for frequency and phase.
- Parallel wires and loops share current by a minimum-norm solution, since ideal wires have no resistance to divide it.

## Subcircuits

1. Place a **Pin** marker on each node you want as a pin and name it, for example `VCC` or `OUT`.
2. Select everything that belongs in the block, including the markers.
3. Press **Ctrl+G**. The dialog fills in the pin names.

Each block you place is solved with the rest of the circuit and keeps its own capacitor charge. Blocks can contain sources and other blocks, up to eight levels deep.

## Export a drawing

**SVG** saves the full circuit as a vector drawing. Click **BW** first for black on white. To include the live scope trace, select **Cnv+Sc** and take a screenshot.

```powershell
./build/circuit-playground.exe --template "RC Low Pass" --svg rc.svg
./build/circuit-playground.exe --template "Wien Oscillator" --style schematic --svg wien.svg
```

## Display settings

- `--ui-scale 0.85` leaves more room for the circuit and `--ui-scale 1.25` makes the controls larger.
- The window is drawn at twice its size and scaled down for smooth edges. Use `--ss 1` to save graphics memory.
- Click the **Properties** header to collapse it and give the scope more room.
- Window size, brightness, labels, simulation speed and the sliders are saved in `%APPDATA%\circuit_toy\circuit-playground\settings.json`. Updating the app does not reset them.

## Files and updates

**Save** and **Load** use `.ckt` or JSON files. There is no auto-save.

On Windows the app checks GitHub for a new release when it starts. **If there is one, it installs it after a six-second countdown and restarts.**

- Press **Esc** to cancel for this session. The **Update** button stays on the toolbar.
- A circuit with unsaved changes stops the countdown.

| Option | Environment variable | Effect |
|---|---|---|
| `--no-auto-update` | `CIRCUIT_TOY_NO_AUTO_UPDATE=1` | Checks but does not install |
| `--no-update-check` | `CIRCUIT_TOY_NO_UPDATE=1` | Never checks |
| `--update-check` | | Checks and exits |
| `--update-now` | | Checks, installs and exits |
