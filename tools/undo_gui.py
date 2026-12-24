"""Delete something in the running app, press Ctrl+Z, and check the canvas is what it was.

Everything else about undo is checked by driving the circuit functions directly (--undo-test).
This drives the app: a real click with the delete tool, a real Ctrl+Z through the key handler,
and a comparison of what was actually drawn. It is the only check that the wiring between the
tool, the key and the undo stack is connected at all.

    python tools/undo_gui.py build/circuit-playground.exe
"""
import subprocess, sys, os, tempfile

try:
    from PIL import Image, ImageChops
except ImportError:
    print("undo-gui: needs pillow; skipped")
    sys.exit(0)

exe = sys.argv[1] if len(sys.argv) > 1 else "build/circuit-playground.exe"
if os.path.sep not in exe and "/" not in exe:
    exe = os.path.join(".", exe)
exe = os.path.abspath(exe)
if not os.path.exists(exe):
    print("undo-gui: no binary at %s" % exe)
    sys.exit(1)

W, H = 1200, 800
TEMPLATE = "RC Low Pass"
fails = 0


def run(out, *extra):
    # Ask for the real canvas. At 1200 px the old crop included part of the
    # scope and the final "empty space" click actually stepped the time base.
    cmd = [exe, "--template", TEMPLATE, "--tab", "parts", "--size", "%dx%d" % (W, H),
           "--frame", "70", "--shot", out, "--shot-region", "canvas", "--exit",
           "--no-update-check", "--hover", "700,650,60"] + list(extra)
    subprocess.run(cmd, capture_output=True, text=True)
    return Image.open(out).convert("RGB") if os.path.exists(out) else None


def differs(a, b):
    return ImageChops.difference(a, b).getbbox() is not None


with tempfile.TemporaryDirectory() as tmp:
    # Where the app says its buttons and its parts are. Both used to be constants here; both
    # broke the day something above them moved.
    import json
    sp = os.path.join(tmp, "aim.json")
    subprocess.run([exe, "--template", TEMPLATE, "--tab", "parts", "--size", "%dx%d" % (W, H),
                    "--frame", "40", "--shot", os.path.join(tmp, "aim.bmp"),
                    "--state-out", sp, "--exit", "--no-update-check"],
                   capture_output=True, text=True)
    aim = {}
    if os.path.exists(sp):
        with open(sp) as fh:
            aim = json.load(fh)
    btn = (aim.get("buttons") or {}).get("pause")
    if not btn:
        print("[FAIL] undo-gui  the state does not say where the Pause button is")
        sys.exit(1)
    PAUSE = "%d,%d,15" % (btn[0], btn[1])

    plain = run(os.path.join(tmp, "a.bmp"), "--click", PAUSE)
    if plain is None:
        print("[FAIL] undo-gui  the app drew nothing at all")
        sys.exit(1)

    # Pause first: the app refuses to delete while the simulation is running, and a scripted
    # run starts it. Then the Delete tool, then a part the app itself locates: --state-out lists
    # each part's screen position, because a hardcoded "the resistor is at 300,300" broke the day
    # the fit-on-place margin moved every template by 40 px.
    spot = next((p for p in (aim.get("parts") or []) if p.get("type") == 1), None)
    if spot is None:
        print("[FAIL] undo-gui  the state lists no resistor to aim at")
        sys.exit(1)
    DELETE_TOOL, A_PART = "39,184,20", "%d,%d,30" % (spot["x"], spot["y"])
    deleted = run(os.path.join(tmp, "b.bmp"), "--click", PAUSE, "--click", DELETE_TOOL,
                  "--click", A_PART)
    if deleted is None or not differs(plain, deleted):
        print("[FAIL] undo-gui  clicking the delete tool and a part changed nothing on the canvas")
        print("                 (the click misses, or deleting is broken - either way this "
              "test cannot say anything about undo)")
        fails += 1
    else:
        # the same again, and then Ctrl+Z
        undone = run(os.path.join(tmp, "c.bmp"), "--click", PAUSE, "--click", DELETE_TOOL,
                     "--click", A_PART, "--keys", "~z", "45", "1")
        if undone is None:
            print("[FAIL] undo-gui  the app drew nothing after the undo")
            fails += 1
        elif differs(plain, undone):
            print("[FAIL] undo-gui  Ctrl+Z did not put the canvas back to what it was")
            fails += 1
        else:
            print("[ OK ] undo-gui  a part deleted with the tool comes back on Ctrl+Z")

    # A file takes the place of what is on the sheet, whichever kind it is, and Ctrl+Z brings that back.
    def state(*extra):
        out = os.path.join(tmp, "state.json")
        if os.path.exists(out):
            os.remove(out)
        p = subprocess.run([exe, "--template", TEMPLATE, "--size", "%dx%d" % (W, H), "--frame", "60", "--shot",
                            os.path.join(tmp, "state.bmp"), "--state-out", out, "--exit", "--no-update-check"] + list(extra),
                           capture_output=True, text=True)
        if not os.path.exists(out):
            return {}, p.stderr.strip()[:150]
        with open(out) as fh:
            return json.load(fh), p.stderr.strip()[:150]

    def said(ok, what, more=""):
        global fails
        print("[%s] undo-gui  %s%s" % (" OK " if ok else "FAIL", what, "" if ok else ": %s" % (more,)))
        fails += not ok

    deck, saved, models, asked, long = (os.path.join(tmp, n) for n in (
        "divider.cir", "one.json", "models.cir", "asked.cir", "long.cir"))
    divider = "V1 in 0 {top}\nR1 in out 1k\nR2 out 0 1k\n.param top=10\n"
    with open(asked, "w") as fh:
        fh.write("* asks for its signals\n" + divider + ".tran 1m\n.print tran V(OUT) v(in) V(in,out) I(R1) V(nowhere)\n.save v(out)\n.end\n")
    with open(long, "w") as fh:         # two minutes of 1 MHz, which is ten seconds or more of work
        fh.write("* asks for nothing\n" + divider + "V2 b 0 SIN(0 1 1meg)\nR3 b 0 1k\n.tran 120\n.end\n")
    with open(deck, "w") as fh:
        fh.write("* a divider\n" + divider + ".scope 1m in out\n.end\n")
    with open(saved, "w") as fh:
        fh.write('{"version": 2, "components": [{"type": 1, "kind": "resistor", "x": 100, "y": 100, "rotation": 0}],'
                 ' "nodes": [], "wires": [], "probes": []}')
    with open(models, "w") as fh:
        fh.write("* nothing but a model\n.subckt half a b\nR1 a b 1k\n.ends\n")
    before = state()[0]
    for path, parts, probes in ((deck, 4, 2), (saved, 1, 0), (asked, 4, 2), (long, 6, 0)):
        name = os.path.basename(path)
        s, err = state(path)
        said((s.get("components"), s.get("probes")) == (parts, probes), "%s opens in place of the circuit" % name,
             (s.get("components"), s.get("probes"), err))
        s, err = state(path, "--keys", "~z", "45", "1")
        said(s.get("components") == before.get("components") and s.get("wires") == before.get("wires"),
             "Ctrl+Z brings the circuit before %s back" % name, (s.get("components"), before.get("components"), err))
    for path in (models, os.path.join(tmp, "missing.cir"), os.path.join(tmp, "missing.json")):
        s, err = state(path)
        said(s.get("components") == before.get("components") and err != "" and "Unknown option" not in err,
             "%s has no circuit in it and leaves the sheet alone" % os.path.basename(path), (s.get("components"), err))

    # A Verilog-A file adds its modules to the circuit. So does a netlist that names one beside it.
    module, bad, uses = (os.path.join(tmp, n) for n in ("parts.va", "bad.va", "uses.cir"))
    with open(module, "w") as fh:
        fh.write('`include "disciplines.vams"\nmodule leak(p, n); inout p, n; electrical p, n; parameter real R = 1k from (0:inf);\n'
                 'analog I(p, n) <+ V(p, n)/R; endmodule\n'
                 'module pair(a, b, c); inout a, b, c; electrical a, b, c; analog I(a, b) <+ 1m*V(c, b); endmodule\n')
    with open(bad, "w") as fh:
        fh.write("module broken(p, n); electrical p, n; analog I(p, n) <+ ; endmodule\n")
    with open(uses, "w") as fh:
        fh.write('* a module\n.hdl "parts.va"\nV1 in 0 3\nR1 in out 1k\nN1 out 0 leak R=2k\n.scope 1m out\n.end\n')
    s, err = state(module)
    said(s.get("components") == before.get("components") + 2, "a Verilog-A file adds its two modules", (s.get("components"), err))
    s, err = state(module, "--keys", "~z~z", "40", "5")
    said(s.get("components") == before.get("components"), "Ctrl+Z twice takes them away", (s.get("components"), err))
    s, err = state(bad)
    said(s.get("components") == before.get("components") and err != "", "a file with a mistake adds nothing and says so",
         (s.get("components"), err))
    s, err = state(uses)
    said((s.get("components"), s.get("probes")) == (4, 1), "a netlist finds the module beside it", (s.get("components"), err))

print("\nundo-gui: %d failed" % fails)
sys.exit(1 if fails else 0)
