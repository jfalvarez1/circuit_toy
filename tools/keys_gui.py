"""Do the keyboard shortcuts do what they say?

The app is driven for real - a template placed, keys pressed through the event loop - and then
asked what it is: how many parts, which tool, how deep the undo stack. Nothing here reads pixels,
because a count is a fact and a picture is an argument.

Shortcuts that open a native file dialog (Ctrl+S, Ctrl+O) are not driven: the dialog is modal
and a scripted run would sit in it until it was killed.

    python tools/keys_gui.py build/circuit-playground.exe
"""
import subprocess, sys, os, json, tempfile

exe = sys.argv[1] if len(sys.argv) > 1 else "build/circuit-playground.exe"
if os.path.sep not in exe and "/" not in exe:
    exe = os.path.join(".", exe)
exe = os.path.abspath(exe)
if not os.path.exists(exe):
    print("keys-gui: no binary at %s" % exe)
    sys.exit(1)

TEMPLATE = "RC Low Pass"
# The Pause button, asked for rather than remembered - the same lesson as A_PART below, learned
# a second time. "300,25" meant Pause until the button strip started 40 px further left, at which
# point it meant Step: the simulation was never paused, and every check that needs a paused app
# was testing something other than what it said.
PAUSE = None                 # filled in from --state-out before anything else runs
W, H = 1200, 800
COMP_RESISTOR = 2            # ComponentType ordinals, stable since the enum is append-only
COMP_GROUND = 1
TOOL_NET = 4                 # ToolType ordinal
COMP_SPST_SWITCH = 59
SWITCHED = "Power Factor Correction"     # a circuit with a switch in it
# A_PART is not a constant any more. It was "the resistor is at 300,300", and that held only
# until anything about template placement moved - widening the fit margin by 40 px shifted every
# circuit and five of these checks failed at once, all saying "selected 0". The app now reports
# each part's screen position in --state-out, so the run asks rather than remembers.
A_PART = None


def state(tmp, name, keys=None, clicks=(), frame=80, template=TEMPLATE):
    """Run the app, do things to it, and read back what it says it is."""
    out = os.path.join(tmp, name + ".json")
    cmd = [exe, "--template", template, "--tab", "parts", "--size", "%dx%d" % (W, H),
           "--frame", str(frame), "--shot", os.path.join(tmp, name + ".bmp"),
           "--state-out", out, "--exit", "--no-update-check"]
    for c in clicks:
        cmd += ["--click", c]
    if keys:
        cmd += ["--keys", keys, "45", "3"]
    subprocess.run(cmd, capture_output=True, text=True)
    if not os.path.exists(out):
        return None
    with open(out) as f:
        return json.load(f)


fails = 0
with tempfile.TemporaryDirectory() as tmp:
    probe = state(tmp, "probe")          # no clicks: this run only asks where the buttons are
    if probe is None:
        print("[FAIL] keys-gui  the app wrote no state at all")
        sys.exit(1)
    _pb = (probe.get("buttons") or {}).get("pause")
    _fb = (probe.get("buttons") or {}).get("flow")
    if not _pb or not _fb:
        print("[FAIL] keys-gui  the state does not say where the Pause/Flow buttons are")
        sys.exit(1)
    PAUSE = "%d,%d,15" % (_pb[0], _pb[1])
    FLOW1 = "%d,%d,30" % (_fb[0], _fb[1])
    FLOW2 = "%d,%d,50" % (_fb[0], _fb[1])

    base = state(tmp, "base", clicks=[PAUSE])
    if base is None:
        print("[FAIL] keys-gui  the app wrote no state at all")
        sys.exit(1)
    parts = base.get("parts") or []
    spot = next((p for p in parts if p.get("type") == COMP_RESISTOR), None)
    if spot is None:
        print("[FAIL] keys-gui  the state lists no resistor to aim at")
        sys.exit(1)
    A_PART = "%d,%d,25" % (spot["x"], spot["y"])

    # (label, keys, clicks, what it should have done)
    checks = [
        ("Ctrl+A selects everything", "~a", [PAUSE],
         lambda s: s["selected_count"] >= base["components"] - 1),
        ("Ctrl+D duplicates the selected part", "~d", [PAUSE, A_PART],
         lambda s: s["components"] == base["components"] + 1),
        ("Ctrl+Z takes the duplicate back", "~d~z", [PAUSE, A_PART],
         lambda s: s["components"] == base["components"]),
        ("Ctrl+Y puts it back again", "~d~z~y", [PAUSE, A_PART],
         lambda s: s["components"] == base["components"] + 1),
        ("Ctrl+R rotates the selected part", "~r", [PAUSE, A_PART],
         lambda s: s["selected_rotation"] not in (-1, 0)),
        ("Ctrl+Z takes a rotation back", "~r~z", [PAUSE, A_PART],
         lambda s: s["selected_rotation"] in (-1, 0)),
        ("Ctrl+C then Ctrl+V adds a part", "~c~v", [PAUSE, A_PART],
         lambda s: s["components"] == base["components"] + 1),
        ("Ctrl+X takes the selected part away", "~x", [PAUSE, A_PART],
         lambda s: s["components"] == base["components"] - 1),
        ("Ctrl+Z brings a cut part back", "~x~z", [PAUSE, A_PART],
         lambda s: s["components"] == base["components"]),
        ("an edit leaves something to undo", "~d", [PAUSE, A_PART],
         lambda s: s["undo_depth"] > 0),
        ("Ctrl+A then Delete empties the canvas", "~a#", [PAUSE],
         lambda s: all(s[k] == 0 for k in ("components", "wires", "nodes", "probes", "selected_count"))),
        ("...and one Ctrl+Z brings all of it back", "~a#~z", [PAUSE],
         lambda s: all(s[k] == base[k] for k in ("components", "wires", "nodes", "probes"))),
        ("Ctrl+Y clears the entire selection again", "~a#~z~y", [PAUSE],
         lambda s: all(s[k] == 0 for k in ("components", "wires", "nodes", "probes"))),
        ("Space pauses a running circuit", " ", [],
         lambda s: s["sim_running"] == 0),
        ("Space runs a paused circuit", " ", [PAUSE],
         lambda s: s["sim_running"] == 1),
        ("Space runs with a part selected", " ", [PAUSE, A_PART],
         lambda s: s["sim_running"] == 1 and s["selected_type"] == COMP_RESISTOR),
        ("Space in the search box is only a space", "^rc low", [PAUSE],
         lambda s: s["sim_running"] == 0),
        ("I toggles current flow animation off", "i", [PAUSE],
         lambda s: s["show_current"] == 0 and s["flow_toggled"] == 0),
        ("Flow button click toggles flow off", None, [PAUSE, FLOW1],
         lambda s: s["show_current"] == 0 and s["flow_toggled"] == 0),
        ("Flow button second click toggles flow back on", None, [PAUSE, FLOW1, FLOW2],
         lambda s: s["show_current"] == 1 and s["flow_toggled"] == 1),
    ]
    # The Net tool: its button, a pin, a name, Enter. "|" is Enter.
    layout = subprocess.run([exe, "--size", "%dx%d" % (W, H), "--dump-layout", "--no-update-check"],
                            capture_output=True, text=True).stdout
    row = next((r.split() for r in layout.splitlines() if r.startswith("palette Net ")), None)
    source = next((p for p in base["parts"] if p["type"] not in (COMP_RESISTOR, COMP_GROUND) and p.get("pin")), None)
    if row is None or source is None:
        print("[FAIL] keys-gui  no Net button or no pin to aim at")
        sys.exit(1)
    NET = "%d,%d,20" % (int(row[2]) + int(row[4]) // 2, int(row[3]) + int(row[5]) // 2)
    PIN = "%d,%d,28" % tuple(source["pin"])
    checks += [
        ("N picks the Net tool", "n", [PAUSE], lambda s: s["tool"] == TOOL_NET),
        ("a click on a pin, a name and Enter name its net", "VCC|", [PAUSE, NET, PIN],
         lambda s: s["net_names"] == ["VCC"] and s["undo_depth"] == base["undo_depth"] + 1),
        ("Ctrl+Z takes the name off", "VCC|~z", [PAUSE, NET, PIN], lambda s: s["net_names"] == []),
        ("a name for the ground is refused", "GND|", [PAUSE, NET, PIN], lambda s: s["net_names"] == []),
        ("N in a net's name is only a letter", "n1|", [PAUSE, NET, PIN], lambda s: s["net_names"] == ["n1"]),
    ]

    # With a switch in hand Space is still the switch. The template is a different one, so its
    # switch is looked up the same way as the resistor above.
    parts = (state(tmp, "switched", clicks=[PAUSE], template=SWITCHED) or {}).get("parts") or []
    at = next((i for i, p in enumerate(parts) if p.get("type") == COMP_SPST_SWITCH), None)
    if at is None:
        print("[FAIL] keys-gui  %s lists no switch to aim at" % SWITCHED)
        sys.exit(1)
    A_SWITCH = "%d,%d,25" % (parts[at]["x"], parts[at]["y"])
    # The click that selects it works it too, so compare with the click alone.
    clicked = (state(tmp, "clicked", clicks=[PAUSE, A_SWITCH], template=SWITCHED) or {}).get("parts") or parts
    checks.append(("Space works a selected switch instead", " ", [PAUSE, A_SWITCH],
                   lambda s: s["sim_running"] == 0 and s["selected_type"] == COMP_SPST_SWITCH
                   and s["parts"][at]["closed"] != clicked[at]["closed"], SWITCHED))

    for label, keys, clicks, ok, *where in checks:
        s = state(tmp, label.split()[0].replace("+", "") + str(len(label)), keys=keys, clicks=clicks,
                  template=where[0] if where else TEMPLATE)
        if s is None:
            print("[FAIL] keys-gui  %-40s no state written" % label)
            fails += 1
        elif not ok(s):
            print("[FAIL] keys-gui  %-40s parts %d->%d, selected %d rot %d, undo %d"
                  % (label, base["components"], s["components"], s["selected_count"],
                     s["selected_rotation"], s["undo_depth"]))
            fails += 1
        else:
            print("[ OK ] keys-gui  %s" % label)

print("\nkeys-gui: %d shortcuts checked, %d that do not do what they say" % (len(checks), fails))
sys.exit(1 if fails else 0)
