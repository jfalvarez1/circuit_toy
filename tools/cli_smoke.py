#!/usr/bin/env python3
"""Every command-line option the app accepts, exercised once - and a guard that keeps it that way.

The suites (--*-test, --*-audit, --*-check, --*-sweep) are guarded already: run_audits.sh refuses
to start if one of them is in no list. The OPTIONS were not guarded by anything. Fourteen of them
were passed by no tool, no gate and no workflow: --xy, --import-spice, --inspect, --scroll, --ss,
--ui-scale, --line-weight, --shot-region, --prop-gap and the rest. They parse argv, they allocate,
they open files, and nothing had ever run them - one of them, --prop-gap, turned out to be a whole
diagnostic suite that nothing executed because its name did not end in "-test".

So this walks main.c for every flag it accepts and requires each to appear in the table below.
Add a flag to the app and this fails until it is exercised, which is the same bargain the suites
already have.

  python tools/cli_smoke.py [--exe build/circuit-playground.exe]

Exit status is the number of failures.
"""
import argparse
import json
import os
import re
import struct
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor

from spice_run import self_test as spice_classifier_test, cli_test as netlist_cli_test

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
APP = os.path.join(ROOT, "build", "circuit-playground.exe")
TMP = None


def app(args, timeout=120, env_extra=None):
    env = dict(os.environ, CIRCUIT_TOY_NO_UPDATE="1")
    if env_extra:
        env.update(env_extra)
    try:
        return subprocess.run([APP] + args, capture_output=True, text=True,
                              timeout=timeout, env=env)
    except subprocess.TimeoutExpired:
        return None


def shot(args, name, timeout=120):
    """Run with a screenshot and return its path, or None."""
    out = os.path.join(TMP, name)
    p = app(args + ["--shot", out, "--exit", "--no-update-check"], timeout=timeout)
    return out if (p is not None and os.path.exists(out)) else None


def bmp_size(path):
    with open(path, "rb") as f:
        d = f.read(32)
    if d[:2] != b"BM":
        return None
    w, h = struct.unpack_from("<ii", d, 18)
    return abs(w), abs(h)


def bmp_pixels(path):
    """(w, h, rows of RGB tuples) from the app's SDL_SaveBMP output (bottom-up BGR/BGRA)."""
    with open(path, "rb") as f:
        data = f.read()
    off = struct.unpack_from("<I", data, 10)[0]
    w, h = struct.unpack_from("<ii", data, 18)
    bpp = struct.unpack_from("<H", data, 28)[0]
    step = bpp // 8
    flip = h > 0
    h = abs(h)
    stride = ((w * step + 3) // 4) * 4
    rows = []
    for y in range(h):
        src = (h - 1 - y) if flip else y
        base = off + src * stride
        row = []
        for x in range(w):
            i = base + x * step
            row.append((data[i + 2], data[i + 1], data[i]))
        rows.append(row)
    return w, h, rows


def write(name, text):
    p = os.path.join(TMP, name)
    with open(p, "w", encoding="utf-8") as f:
        f.write(text)
    return p


# --------------------------------------------------------------------------------------------
# One entry per option. Each returns None when it is satisfied, or a string saying what was wrong.
# --------------------------------------------------------------------------------------------

def c_version():
    p = app(["--version"], timeout=60)
    if not p:
        return "timed out"
    got = (p.stdout or "").strip()
    want = ""
    vh = open(os.path.join(ROOT, "include", "version.h"), encoding="utf-8").read()
    m = re.search(r'APP_VERSION\s+"([^"]+)"', vh)
    if m:
        want = m.group(1)
    if got != want:
        return "printed %r, version.h says %r" % (got, want)
    return None


def c_help():
    p = app(["--help"], timeout=60)
    if not p or p.returncode != 0:
        return "exit %s" % (p.returncode if p else "timeout")
    if "Options:" not in (p.stdout or ""):
        return "no option list printed"
    # the help is the only place a user learns these exist, so it has to mention the ones a
    # person would look for rather than only the ones that were easy to document
    for must in ("--template", "--shot", "--style", "--shot-region", "--size"):
        if must not in p.stdout:
            return "help does not mention %s" % must
    return None


def c_crashlog():
    p = app(["--crashlog"], timeout=60)
    return None if (p and p.returncode == 0) else "exit %s" % (p.returncode if p else "timeout")


def c_size():
    out = shot(["--size", "1024x600", "--ui-scale", "1", "--frame", "5"], "size.bmp")
    if not out:
        return "no screenshot"
    got = bmp_size(out)
    if got != (1024, 600):
        return "asked for 1024x600, got %s" % (got,)
    return None


def c_ui_scale():
    p = app(["--size", "1400x900", "--ui-scale", "2", "--dump-layout", "--no-update-check"])
    if not p:
        return "timed out"
    m = re.search(r"ui_scale\s+([\d.]+)", p.stdout or "")
    if not m:
        return "no ui_scale reported"
    if abs(float(m.group(1)) - 2.0) > 0.001:
        return "asked for 2, reported %s" % m.group(1)

    # state_of reports logical button centres. SDL receives window coordinates.
    for scale in (0.8, 1.25):
        args = ["--template", "RC Low Pass", "--ui-scale", str(scale)]
        before = state_of(args, "running-%s.json" % scale)
        if not before or not before.get("sim_running"):
            return "simulation did not start at scale %s" % scale
        x, y = before["buttons"]["pause"]
        click = "%d,%d,6" % (round(x * scale), round(y * scale))
        after = state_of(args + ["--click", click], "paused-%s.json" % scale)
        if not after or after.get("sim_running") != 0:
            return "Pause missed at scale %s" % scale
    return None


def c_ss():
    """Supersampling changes how the frame is drawn, not how big it is."""
    a = shot(["--size", "800x600", "--ui-scale", "1", "--ss", "1", "--frame", "5"], "ss1.bmp")
    b = shot(["--size", "800x600", "--ui-scale", "1", "--ss", "3", "--frame", "5"], "ss3.bmp")
    if not a or not b:
        return "no screenshot"
    if bmp_size(a) != bmp_size(b):
        return "--ss changed the window size: %s vs %s" % (bmp_size(a), bmp_size(b))
    return None


def c_line_weight():
    """A different stroke weight has to draw a different picture."""
    a = shot(["--template", "RC Low Pass", "--ui-scale", "1", "--size", "900x700",
              "--line-weight", "0.6", "--frame", "20"], "lw_thin.bmp")
    b = shot(["--template", "RC Low Pass", "--ui-scale", "1", "--size", "900x700",
              "--line-weight", "3.5", "--frame", "20"], "lw_fat.bmp")
    if not a or not b:
        return "no screenshot"
    if open(a, "rb").read() == open(b, "rb").read():
        return "0.6 and 3.5 drew identical frames"
    return None


def c_style():
    """Schematic has to be monochrome inside the canvas; synthwave has to not be."""
    def spread(path):
        # Include the borders. A one-pixel strip of the purple resize handle
        # is easy to miss when sampling only the middle of the export.
        _, _, rows = bmp_pixels(path)
        return max(max(rgb) - min(rgb) for row in rows for rgb in row)

    a = shot(["--template", "RC Low Pass", "--ui-scale", "1.2", "--size", "900x700",
              "--style", "schematic", "--shot-region", "canvas", "--frame", "20"], "st_bw.bmp")
    b = shot(["--template", "RC Low Pass", "--ui-scale", "1", "--size", "900x700",
              "--style", "synthwave", "--shot-region", "canvas", "--frame", "20"], "st_sw.bmp")
    if not a or not b:
        return "no screenshot"
    bw, sw = spread(a), spread(b)
    if bw > 12:
        return "schematic canvas is not monochrome (channel spread %d)" % bw
    if sw < 40:
        return "synthwave canvas has no colour in it (channel spread %d)" % sw
    return None


def c_shot_region():
    w = shot(["--template", "RC Low Pass", "--ui-scale", "1", "--size", "1200x800",
              "--shot-region", "window", "--frame", "20"], "rg_win.bmp")
    c = shot(["--template", "RC Low Pass", "--ui-scale", "1", "--size", "1200x800",
              "--shot-region", "canvas", "--frame", "20"], "rg_can.bmp")
    s = shot(["--template", "RC Low Pass", "--ui-scale", "1", "--size", "1200x800",
              "--shot-region", "canvas+scope", "--frame", "20"], "rg_cs.bmp")
    if not (w and c and s):
        return "no screenshot"
    ww, wh = bmp_size(w)
    cw, ch = bmp_size(c)
    sw, sh = bmp_size(s)
    if not (cw < ww and ch < wh):
        return "canvas %dx%d is not smaller than the window %dx%d" % (cw, ch, ww, wh)
    if sh <= ch:
        return "canvas+scope (%d tall) is no taller than canvas alone (%d)" % (sh, ch)
    return None


def c_frame_shot_exit():
    out = shot(["--template", "RC Low Pass", "--frame", "12", "--ui-scale", "1",
                "--size", "800x600"], "fr.bmp")
    return None if out else "no screenshot at frame 12"


def c_state_out():
    sj = os.path.join(TMP, "state.json")
    p = app(["--template", "RC Low Pass", "--size", "800x600", "--frame", "10",
             "--state-out", sj, "--exit", "--no-update-check"])
    if not p or not os.path.exists(sj):
        return "no state written"
    try:
        d = json.load(open(sj, encoding="utf-8"))
    except Exception as e:
        return "state is not JSON: %s" % e
    n = d.get("components")
    if isinstance(n, list):
        n = len(n)
    if not n:
        return "state lists no components"
    return None


def state_of(args, name, frame=10):
    """The app's own JSON summary after running with these arguments.

    `frame` is when the snapshot is taken, and anything scripted has to happen BEFORE it - a
    click at frame 20 read back from a state written at frame 10 reports the world as it was
    before the click, which looks exactly like a click that did nothing."""
    sj = os.path.join(TMP, name)
    app(args + ["--size", "800x600", "--frame", str(frame), "--state-out", sj,
                "--exit", "--no-update-check"])
    if not os.path.exists(sj):
        return None
    try:
        return json.load(open(sj, encoding="utf-8"))
    except Exception:
        return None


def c_template():
    """Differential, so it needs no knowledge of which enum value a resistor is: an empty canvas
    against the same canvas with a template on it."""
    empty = state_of([], "tpl_empty.json")
    full = state_of(["--template", "RC Low Pass"], "tpl_rc.json")
    if empty is None or full is None:
        return "no state written"
    if empty.get("components"):
        return "the canvas was not empty to begin with (%s parts)" % empty.get("components")
    if not full.get("components", 0) > 3:
        return "RC Low Pass placed %s parts" % full.get("components")
    if not full.get("wires", 0) > 0:
        return "RC Low Pass placed no wires"
    # This used to lose both ends of the clock under the side panels at the zoom floor.
    clock = state_of(["--template", "Digital Clock"], "tpl_clock.json")
    if not clock or not clock.get("parts"):
        return "no Digital Clock parts to check"
    for p in clock["parts"]:
        if not (184 < p["x"] < 800 - 420 and 50 < p["y"] < 600 - 24):
            return "Digital Clock part outside the 800x600 canvas: %s" % p
    return None


def c_tab():
    a = app(["--size", "1200x800", "--tab", "parts", "--dump-layout", "--no-update-check"])
    b = app(["--size", "1200x800", "--tab", "circuits", "--dump-layout", "--no-update-check"])
    if not a or not b:
        return "timed out"
    pa = [l for l in (a.stdout or "").splitlines() if l.startswith("palette")]
    pb = [l for l in (b.stdout or "").splitlines() if l.startswith("palette")]
    if not pa:
        return "the parts tab lists no palette items"
    if pa == pb:
        return "parts and circuits tabs show the same palette"
    return None


def c_scroll():
    """With its groups folded the list is longer than a 420 px window, and shorter than an 800 px one."""
    a, b, c, d = [app(["--size", "1200x" + high, "--tab", "parts", "--scroll", by,
                       "--dump-layout", "--no-update-check"])
                  for high, by in (("420", "0"), ("420", "120"), ("800", "0"), ("800", "120"))]
    if not a or not b or not c or not d:
        return "timed out"

    def first_y(p):
        for l in (p.stdout or "").splitlines():
            m = re.match(r"palette\s+\S+\s+-?\d+\s+(-?\d+)", l)
            if m:
                return int(m.group(1))
        return None

    ya, yb = first_y(a), first_y(b)
    if ya is None or yb is None:
        return "no palette items to compare"
    if ya - yb != 120:
        return "--scroll 120 moved the palette by %d" % (ya - yb)
    if first_y(c) is None or first_y(c) != first_y(d):
        return "a palette that fits its window was scrolled off its end"
    return None


def c_record():
    d = os.path.join(TMP, "rec")
    os.makedirs(d, exist_ok=True)
    app(["--template", "RC Low Pass", "--size", "700x520", "--ui-scale", "1", "--frame", "10",
         "--record", d, "4", "2", "--exit", "--no-update-check"], timeout=180)
    n = len([f for f in os.listdir(d) if f.startswith("frame_")])
    if n != 4:
        return "asked for 4 frames, got %d" % n
    return None


def c_keys():
    """Typed input reaches the app: '^' opens Spotlight, which draws over the canvas."""
    a = shot(["--template", "RC Low Pass", "--ui-scale", "1", "--size", "900x700",
              "--frame", "40"], "k_plain.bmp")
    b = shot(["--template", "RC Low Pass", "--ui-scale", "1", "--size", "900x700",
              "--keys", "^", "20", "1", "--frame", "40"], "k_spot.bmp")
    if not a or not b:
        return "no screenshot"
    if open(a, "rb").read() == open(b, "rb").read():
        return "typing did not change anything on screen"
    return None


def c_click_drag():
    """A click selects the part under it; a rubber band selects everything inside it.

    This used to diff two screenshots, which is the weak form of the question and was flaky for a
    good reason: a rubber band over empty canvas leaves nothing behind by the frame the shot is
    taken, so the check was really asking "did anything at all differ" and got a different answer
    depending on where the band happened to land. What a drag is FOR is selection, and the app
    reports how many parts are selected."""
    common = ["--template", "RC Low Pass", "--ui-scale", "1", "--size", "900x700"]
    base = state_of(common, "cd_base.json", frame=60)
    if base is None:
        return "no state written"
    parts = base.get("parts") or []
    if not parts:
        return "the template placed nothing to click on"

    # --click, on a control whose effect is unambiguous: the app says where its buttons are.
    pause = (base.get("buttons") or {}).get("pause")
    if not pause:
        return "the state does not say where the Pause button is"
    px, py = pause[0], pause[1]          # the state gives a centre point, not a rectangle
    clicked = state_of(common + ["--click", "%d,%d,20" % (px, py)], "cd_click.json", frame=60)
    if clicked is None:
        return "no state written for the click"
    if clicked.get("sim_running") == base.get("sim_running"):
        return "clicking Pause left the simulation %s" % (
            "running" if base.get("sim_running") else "stopped")

    # --drag: a rubber band selects everything inside it.
    #
    # Banded around the parts that are actually ON the canvas. The bounding box of all of them
    # starts left of the palette edge, so a band drawn from there begins its drag on the palette
    # and never rubber-bands anything - which reads as "drag does not work" and is really "the
    # test started the drag in the wrong place".
    CANVAS_L, CANVAS_T = 210, 80
    inside = [p for p in parts if p["x"] >= CANVAS_L + 10 and p["y"] >= CANVAS_T + 10]
    if len(inside) < 2:
        return "only %d parts are clear of the panels; nothing to band" % len(inside)
    xs = [p["x"] for p in inside]
    ys = [p["y"] for p in inside]
    dragged = state_of(common + ["--drag", "%d,%d,%d,%d,20" % (
        max(min(xs) - 30, CANVAS_L), max(min(ys) - 30, CANVAS_T),
        max(xs) + 30, max(ys) + 30)], "cd_drag.json", frame=60)
    if dragged is None:
        return "no state written for the drag"
    if dragged.get("selected_count", 0) < 2:
        return "a rubber band around %d parts selected %s of them" % (
            len(inside), dragged.get("selected_count"))
    return None


def c_scope_hover():
    """Move/click on an actual rendered 10 V / 5 V divider; no guessed plot coordinates.
    Numeric oracles come from the divider, and the click must not move the trigger.
    """
    common = ["--template", "Voltage Divider", "--size", "1400x900", "--ui-scale", "1"]

    def run(name, extra=()):
        sj = os.path.join(TMP, name + ".json")
        bmp = os.path.join(TMP, name + ".bmp")
        proc = app(common + list(extra) + ["--frame", "80", "--state-out", sj,
                   "--shot", bmp, "--exit", "--no-update-check"], env_extra={"SDL_VIDEODRIVER": "dummy"})
        if proc is None or proc.returncode or not os.path.exists(sj) or not os.path.exists(bmp):
            raise RuntimeError("scope interaction produced no successful state/screenshot")
        return json.load(open(sj, encoding="utf-8")), bmp

    try:
        base, _ = run("scope_base")
        stack = base["scope"]["stack_button"]
        stacked = ["--click", "%d,%d,20" % tuple(stack)]
        base, base_bmp = run("scope_stacked", stacked)
        x, y, w, h = base["scope"]["rect"]
        # Pick the actual cyan output trace in the lower band, away from labels/handles.
        px = x + w // 3
        _, _, pixels = bmp_pixels(base_bmp)
        ys = [row for row in range(y + h // 2 + 16, y + h - 16)
              if pixels[row][px][0] < 90 and pixels[row][px][1] > 180 and pixels[row][px][2] > 180]
        if not ys:
            return "no visible output trace in the stacked divider"
        py = ys[len(ys) // 2]
        hover, hover_bmp = run("scope_hover", stacked + ["--hover", "%d,%d,50" % (px, py)])
        m = hover["scope"]["pointer"]
        if not m or not m["near_trace"] or m["channel"] != 1 or not m["has_sample"]:
            return "hover does not identify the actual cyan output trace"
        if abs(m["signal_volts"] - 5.0) > 0.001 or abs(m["pointer_volts"] - 5.0) > m["volt_div"] * 0.1:
            return "divider hover does not report 5 V in the fitted/AC frame"
        if abs(m["time_div"] - hover["time_div"]) > 1e-12:
            return "pointer's time/div disagrees with the scope setting"
        if hover["trigger_level"] != base["trigger_level"] or not hover["scope"]["scale_all"]:
            return "hover changes the trigger or selects an input"
        # Gray dashed crosshair pixels must actually reach the glass, not only JSON.
        _, _, hpixels = bmp_pixels(hover_bmp)
        crosshair = sum(1 for row in range(y + 10, y + h - 10)
                        if all(abs(hpixels[row][px][i] - c) <= 3 for i, c in enumerate((144,160,144))))
        if crosshair < 12:
            return "live mouse crosshair is not drawn"
        clicked, _ = run("scope_click", stacked + ["--click", "%d,%d,50" % (px, py)])
        if clicked["scope"]["selected"] != 1 or clicked["scope"]["scale_all"]:
            return "clicking the output trace does not select its vertical controls"
        if clicked["trigger_level"] != base["trigger_level"]:
            return "trace click changes trigger level"
        cursor = base["scope"]["cursor_button"]
        cur, _ = run("scope_cursor", stacked + ["--click", "%d,%d,35" % tuple(cursor),
                         "--click", "%d,%d,50" % (px, py)])
        if cur["scope"]["cursor_mode"] != 1 or abs(cur["scope"]["cursor_a"] - (px - x) / w) > 1e-6:
            return "A/B cursor cannot be placed at the pointer"
        if cur["trigger_level"] != base["trigger_level"]:
            return "cursor positioning also changes trigger level"
        away, _ = run("scope_leave", stacked + ["--hover", "%d,%d,40" % (px, py), "--hover", "300,200,60"])
        if away["scope"]["pointer"] is not None:
            return "scope hover persists after the pointer leaves"
        # Popup pixels are independent of the main window's UI scale.
        pop_flags = ["--popout", "--ui-scale", "1.5"]
        popup, _ = run("scope_popup_base", pop_flags)
        st = popup["scope"]["stack_button"]
        pop_stack = pop_flags + ["--click", "%d,%d,20" % tuple(st)]
        popup, _ = run("scope_popup_stacked", pop_stack)
        x, y, w, h = popup["scope"]["rect"]
        px = x + w // 3
        _, _, pixels = bmp_pixels(os.path.join(TMP, "scope_popup_stacked_scope.bmp"))
        ys = [row for row in range(y + h // 2 + 16, y + h - 16)
              if pixels[row][px][0] < 90 and pixels[row][px][1] > 180 and pixels[row][px][2] > 180]
        if not ys:
            return "no output trace drawn in the popup lower band"
        py = ys[len(ys) // 2]
        popup, _ = run("scope_popup_hover", pop_stack + ["--hover", "%d,%d,50" % (px, py)])
        m = popup["scope"]["pointer"]
        if not m or m["channel"] != 1 or not m["near_trace"] or abs(m["signal_volts"] - 5) > 0.001:
            return "scaled main window misplaces the popup mouse or its channel readout"
        popup, _ = run("scope_popup_click", pop_stack + ["--click", "%d,%d,50" % (px, py)])
        if popup["scope"]["selected"] != 1 or popup["scope"]["scale_all"] or popup["trigger_level"] != 0:
            return "popup trace click does not select the input while preserving the trigger"

    except (KeyError, TypeError, ValueError, RuntimeError, OSError) as exc:
        return str(exc)
    return None


def c_svg():
    import xml.etree.ElementTree as xml
    # Net names need XML escaping. A real three-terminal amp should
    # retain its model and pins, with no image or screen capture involved.
    path = write("vector.cir", "V1 A&B 0 SIN(0 1 1k)\nXU1 A&B out out REAL_OPAMP\n"
                 "R1 out 0 10k\n.scope 1m out\n.end\n")
    out = os.path.join(TMP, "amp.svg")
    p = app(["--netlist", path, "--svg", out, "--no-update-check"])
    if not p or p.returncode or not os.path.isfile(out):
        return "no SVG export"
    drawing = xml.parse(out).getroot()
    w, h = map(float, drawing.attrib["viewBox"].split()[2:])
    tags = [n.tag.rsplit("}", 1)[-1] for n in drawing.iter()]
    labels = list(drawing.itertext())
    if min(w,h) <= 0 or tags.count("path") < 10 or "circle" not in tags or "image" in tags:
        return "incomplete vector geometry"
    if "REAL" not in labels or "IDEAL" in labels or "A&B" not in labels or "10k" not in labels:
        return "lost or incorrect vector labels"
    return None


def c_netlist():
    f = write("n.txt", "R1 in out 1k\nV1 in 0 5\nR2 out 0 2k\n")
    got = state_of(["--netlist", f], "n.json")
    if got is None:
        return "no state written"
    if not got.get("components", 0) >= 3:
        return "a written-down circuit of three parts placed %s" % got.get("components")
    if got.get("probes") or got.get("sim_running"):
        return "a plain parts list started a capture"
    # An external scope selection replaces the saved one. Two matched
    # generators average their voltages. The separate DC rail stays ideal.
    mic = write("mix.cir", "V1 mix 0 SIN(0 1 1k)\nV2 mix 0 SIN(0 0 1k)\n"
                "V3 rail 0 5\nR1 rail 0 50\n.scope 1m rail\n.end\n")
    mixed = state_of(["--netlist", mic, "--scope", "2m steps=4000 mix rail",
                      "--ac-rser", "50"], "mix.json", frame=3)
    traces = (mixed or {}).get("scope", {}).get("traces", [])
    if (len(traces) != 2 or abs(traces[0]["max"]-.5) > .001 or
            abs(traces[0]["min"]+.5) > .001 or abs(traces[1]["min"]-5) > .001):
        return "wrong scope override or AC series resistance " + str(traces)
    bridge = write("bridge.cir", "VDD rail 0 5\nM1 rail hi sw PMOS\nM2 sw lo 0 NMOS\n"
                   "Vh hi 0 PULSE(0 5 20n 1n 1n 49n 100n)\n"
                   "Vl lo 0 PULSE(5 0 20n 1n 1n 49n 100n)\n"
                   "R1 sw 0 1k\n.scope 200n steps=2000 sw\n.end\n")
    got = state_of(["--netlist", bridge], "bridge.json", frame=3)
    scope = (got or {}).get("scope", {})
    if not 950 <= scope.get("bridge_overlap_steps", 0) <= 1050:
        return "missed simultaneous channel conduction " + str(scope)
    # The complete pulse fits between samples 20 and 21. The capacitor
    # retains about 0.10 V at sample 21 with edge-aware integration.
    for fixed in (False, True):
        rc = write("narrow.cir", "V1 in 0 PULSE(0 1 20.1n 20p 20p 200p 100n)\n"
                   "R1 in out 1k\nC1 out 0 1p\n.scope 2u steps=2000 out\n"
                   + (".option fixed_step\n" if fixed else "") + ".end\n")
        got = state_of(["--netlist", rc], "narrow.json", frame=3)
        scope = (got or {}).get("scope", {})
        if (scope.get("solver_samples") != 2000 or scope.get("adaptive") != (not fixed)
                or (scope.get("integration_steps", 0) > 2000) != (not fixed)
                or not scope.get("traces")
                or abs(scope["traces"][0]["sample_max"] - (0 if fixed else .101)) > .008):
            return "incorrect sub-sample pulse capture " + str(scope)
        # The peak lies between the two samples, and the trace is drawn up to it.
        for name in ("step_max", "max"):
            if abs(scope["traces"][0].get(name, -1) - (0 if fixed else .196)) > .012:
                return f"lost between-sample peak in {name} " + str(scope)
    # A stiff switch and a smoothing capacitor put very different
    # conductances in the same matrix. Check the accepted steps too.
    stiff = write("stiff.cir", "Vs vin 0 12\nVg gate 0 PULSE(0 12 0 1n 1n 50n 100n)\n"
                  "M1 sw gate 0 NMOS W=10m L=1u LAMBDA=.04\nR1 vin sw 10\n"
                  "L1 sw out 22u\nC1 out 0 1u\nR2 out 0 8\n"
                  ".scope 200n steps=20000 sw out\n.end\n")
    got = state_of(["--netlist", stiff], "stiff.json", frame=3)
    scope = (got or {}).get("scope", {})
    if (scope.get("unconverged_steps") != 0 or scope.get("solver_samples") != 20000 or
            len(scope.get("traces", [])) != 2 or scope["traces"][0]["max"] < 4):
        return "unsettled or missing switching trace " + str(scope)
    # Both short pulses fall between the old fixed-stride display samples.
    pulses = write("pulses.cir", "Vp pos 0 PULSE(0 5 20.031u 1n 1n 2n 200u)\n"
                   "Vn neg 0 PULSE(0 -3 71.012u 1n 1n 2n 200u)\n"
                   "R1 pos 0 1k\nR2 neg 0 1k\n.scope 100u steps=100000 pos neg\n.end\n")
    got = state_of(["--netlist", pulses], "pulses.json", frame=3)
    scope = (got or {}).get("scope", {})
    traces = scope.get("traces", [])
    if (scope.get("solver_samples") != 100000 or not scope.get("edge_undersampled") or
            len(traces) != 2 or traces[0]["samples"] != traces[1]["samples"] or
            not all(t["visible"] > 1 for t in traces) or
            abs(traces[0]["max"]-5) > .001 or abs(traces[1]["min"]+3) > .001):
        return "lost a narrow switching peak " + str(scope)
    edge = write("edge.cir", "V1 a 0 PULSE(0 3 0 5n 5n 500n 1u)\nR1 a 0 1k\n.end\n")
    for steps, spec, coarse in [(40000, "20u a", False), (2000, "20u steps=2000 a", True),
                                (99000, "55u a", False)]:
        got = state_of(["--netlist", edge, "--scope", spec], f"edge{steps}.json", frame=3)
        scope = (got or {}).get("scope", {})
        if scope.get("solver_samples") != steps or scope.get("edge_undersampled") != coarse:
            return "incorrect pulse resolution " + str(scope)
    # The subthreshold step couples through the model overlap capacitance.
    # Excluding gate charge should remove that pulse, but leave a placed cap active.
    mos = ("Vg g 0 PULSE(0 .5 1n 1n 1n 50n 100n)\nR1 d 0 100\n"
           "M1 d g 0 NMOS W=1 L=1u LAMBDA=.04 VTO=.7 KP=110u\n")
    for i, (opts, capacitor) in enumerate([([], ""), (["--external-mos-caps"], ""),
                                           (["--external-mos-caps"], "C1 g d 100p\n")]):
        deck = write("gate.cir", mos + capacitor + ".scope 20n steps=1000 d\n.end\n")
        got = state_of(["--netlist", deck, *opts], f"gate{i}.json", frame=3)
        trace = (got or {}).get("scope", {}).get("traces", [])
        if not trace or not (abs(trace[0]["max"]) < 1e-6 if i == 1 else .45 < trace[0]["max"] < .5):
            return f"unexpected gate feedthrough in case {i}: {trace}"
    # Exercise the actual paused trace, including the labelled probe and
    # initial charge. At one time constant a 1 V initial condition has
    # decayed to e^-1 volts.
    f = write("preview.cir", "R1 rail 0 1k\nC1 rail 0 1u IC=1\n.scope 1m rail\n.end\n")
    shot_file = os.path.join(TMP, "preview.bmp")
    got = state_of(["--netlist", f, "--shot", shot_file], "preview.json", frame=3)
    if not got or got.get("sim_running") or got.get("probes") != 1:
        return "missing paused netlist preview"
    traces = got.get("scope", {}).get("traces", [])
    if len(traces) != 1 or traces[0]["visible"] < 10:
        return "missing preview trace"
    if not (.36 < traces[0]["min"] < .38 and .99 < traces[0]["max"] <= 1.001):
        return "unexpected 1 ms RC discharge " + str(traces[0])
    # A crossing at 10% of a one-screen experiment used to crop the ramp
    # at 6.25 V when AUTO positioned that edge at the middle of the screen.
    f = write("ramp.cir", "V1 a 0 PWL(0 -1 0.1m 0 1m 9)\n.scope 1m steps=50000 A\n.end\n")
    got = state_of(["--netlist", f, "--shot", shot_file], "ramp.json", frame=3)
    traces = (got or {}).get("scope", {}).get("traces", [])
    if len(traces) != 1 or not (-1.01 < traces[0]["min"] < -.95 and 8.95 < traces[0]["max"] <= 9.01):
        return "paused preview cropped the ramp " + str(traces)
    return None


def c_no_ac_preview():
    # A bare AC magnitude gets a preview tone unless this option holds the source at its bias.
    # An explicit waveform has to play either way.
    deck = write("sweep.cir", "V1 out 0 DC 2 AC 1\nR1 out 0 1k\nV2 sine 0 SIN(0 3 1k)\n"
                 "R2 sine 0 1k\n.end\n")
    for name, opts, low, high in (("tone", [], 1, 3), ("bias", ["--no-ac-preview"], 2, 2)):
        got = state_of(["--netlist", deck, "--scope", "20m steps=4000 out sine", *opts],
                       "ac_%s.json" % name, frame=3)
        traces = (got or {}).get("scope", {}).get("traces", [])
        if len(traces) != 2:
            return "%s: no paused capture %s" % (name, traces)
        for trace, want in zip(traces, ((low, high), (-3, 3))):
            if abs(trace["min"] - want[0]) > .01 or abs(trace["max"] - want[1]) > .01:
                return "%s: expected %s V, got %s" % (name, want, trace)
    p = app(["--no-ac-preview", "--exit", "--no-update-check"], timeout=60)
    if not p or p.returncode != 2 or "require --netlist" not in p.stderr:
        return "accepted without a netlist to apply it to"
    return None


def c_xy():
    f = write("xy.txt", "\n".join("%f %f" % (i / 50.0, (i % 20) / 10.0) for i in range(60)))
    out = shot(["--template", "X-Y", "--xy", f, "--size", "900x700", "--ui-scale", "1",
                "--frame", "30"], "xy.bmp")
    return None if out else "no screenshot with a coordinate file loaded"


def c_sketch():
    f = write("s.ino", "void setup(){pinMode(13,OUTPUT);}\nvoid loop(){digitalWrite(13,HIGH);delay(100);digitalWrite(13,LOW);delay(100);}\n")
    out = shot(["--template", "Blink", "--sketch", f, "--size", "900x700", "--ui-scale", "1",
                "--frame", "30"], "sk.bmp")
    return None if out else "no screenshot with a sketch loaded"


def c_import_spice():
    f = write("m.cir", ".SUBCKT SMOKE 1 2\nR1 1 2 1k\n.ENDS\n")
    p = app(["--import-spice", f, "--size", "800x600", "--frame", "10",
             "--exit", "--no-update-check"])
    if not p:
        return "timed out"
    if p.returncode != 0:
        return "exit %d: %s" % (p.returncode, (p.stderr or "").strip()[:100])
    return None


def c_convert():
    f = write("conv.cir", "* smoke\nV1 in 0 1\nR1 in out 1k\nD1 out 0 DX\n.model DX D(IS=1e-14)\n.end\n")
    out = os.path.join(TMP, "conv-out.cir")
    p = app(["--convert", f, "--to", "ltspice", "-o", out])
    if not p:
        return "timed out"
    if p.returncode != 0:
        return "exit %d: %s" % (p.returncode, (p.stderr or "").strip()[:100])
    text = open(out, encoding="utf-8").read() if os.path.exists(out) else ""
    if "D1 out 0 DX" not in text or ".model DX D(" not in text:
        return "the converted file does not hold the diode and its card"
    p = app(["--convert", f, "-o", f])
    if not p or p.returncode == 0 or "smoke" not in open(f, encoding="utf-8").read():
        return "converted a file onto itself"
    return None


def c_meas_out():
    f = write("meas.cir", "* rc\n.param r=1k\nV1 in 0 PULSE(0 5 0 1u 1u 1 2)\nR1 in out {r}\nC1 out 0 1u\n.step param r list 1k 2k\n"
                          ".tran 10m\n.meas tran half when V(out)=2.5 rise=1\n.end\n")
    out = os.path.join(TMP, "meas.csv")
    p = app(["--netlist", f, "--meas-out", out, "--size", "800x600", "--frame", "10", "--exit", "--no-update-check"])
    if not p:
        return "timed out"
    lines = open(out, encoding="utf-8").read().split() if os.path.exists(out) else []
    if p.returncode != 0 or lines[:1] != ["r,half"] or len(lines) != 3:
        return "exit %d and %s" % (p.returncode, lines)
    if any(abs(float(s.split(",")[1]) / (float(s.split(",")[0]) * 1e-6 * 0.693147 + 5e-7) - 1) > 1e-4 for s in lines[1:]):
        return "not r c ln 2: %s" % lines
    f = write("none.cir", "* none\nV1 in 0 1\nR1 in 0 1k\n.end\n")
    p = app(["--netlist", f, "--meas-out", out + "x", "--size", "800x600", "--frame", "10", "--exit", "--no-update-check"])
    if not p or p.returncode != 1 or "no .meas" not in (p.stderr or "") or os.path.exists(out + "x"):
        return "nothing to measure, and it does not say so"
    return None


def c_inspect():
    p = app(["--inspect", "\x01nothing\x01", "--size", "800x600", "--frame", "5",
             "--exit", "--no-update-check"])
    if not p:
        return "timed out"
    if p.returncode != 0:
        return "asking for a block that does not exist should not be fatal (exit %d)" % p.returncode
    return None


def c_popout():
    out = os.path.join(TMP, "po.bmp")
    app(["--template", "RC Low Pass", "--popout", "--size", "900x700", "--ui-scale", "1",
         "--frame", "30", "--shot", out, "--exit", "--no-update-check"], timeout=180)
    scope = out[:-4] + "_scope.bmp"
    if not os.path.exists(scope):
        return "--popout wrote no _scope image beside the shot"
    return None


def c_dump_layout():
    p = app(["--size", "1400x900", "--dump-layout", "--no-update-check"])
    if not p:
        return "timed out"
    n = len([l for l in (p.stdout or "").splitlines() if l.startswith("button ")])
    if n < 16:
        return "only %d toolbar buttons reported" % n
    return None


def c_shard():
    """The shards must PARTITION the work: together exactly the whole, separately none of it twice.

    That is the only property sharding has to have, and the one whose failure is invisible - a
    shard that skips a template drops coverage without anything reporting less than success.
    Checked on --bounce-test, the only suite in this binary that shards, narrowed with BOUNCE_ONLY
    so it costs seconds rather than minutes.
    """
    env = {"BOUNCE_ONLY": "RC"}

    def judged(args):
        p = app(args + ["--bounce-test"], timeout=600, env_extra=env)
        if not p:
            return None
        m = re.search(r"bounce-test:\s+(\d+)\s+templates judged", p.stdout or "")
        return int(m.group(1)) if m else None

    whole = judged([])
    a = judged(["--shard", "0/2"])
    b = judged(["--shard", "1/2"])
    if whole is None or a is None or b is None:
        return "could not read the counts back"
    if whole == 0:
        return "the filter matched no templates, so this proves nothing"
    if a + b != whole:
        return "shards 0/2 and 1/2 judged %d + %d, but the whole is %d" % (a, b, whole)
    if a == 0 or b == 0:
        return "one shard of two got everything (%d and %d)" % (a, b)

    # and it has to refuse nonsense rather than silently running a wrong subset
    bad = app(["--shard", "9/4", "--bounce-test"], timeout=120, env_extra=env)
    if not bad:
        return "--shard 9/4 did not terminate"
    if bad.returncode == 0:
        return "--shard 9/4 was accepted"
    return None


def c_no_update_check():
    p = app(["--size", "800x600", "--frame", "5", "--exit", "--no-update-check"])
    return None if (p and p.returncode == 0) else "exit %s" % (p.returncode if p else "timeout")


def c_no_auto_update():
    p = app(["--size", "800x600", "--frame", "5", "--exit", "--no-update-check",
             "--no-auto-update"])
    return None if (p and p.returncode == 0) else "exit %s" % (p.returncode if p else "timeout")


def c_update_check():
    """Accepted and terminating. CIRCUIT_TOY_NO_UPDATE keeps it off the network."""
    p = app(["--update-check"], timeout=90)
    if not p:
        return "did not terminate"
    return None


def c_update_now():
    p = app(["--update-check", "--update-now"], timeout=90)
    if not p:
        return "did not terminate"
    return None


def c_steady_shot():
    """Steady-state cycle cache locks cleanly, wakes on live switch clicks, and Step advances 1*dt."""
    shot_p = os.path.join(TMP, "steady_pp.bmp")
    pp_args = ["--template", "Power Plant", "--size", "1280x720", "--ui-scale", "1",
               "--steady-shot", "--shot", shot_p]
    locked = state_of(pp_args, "steady_pp.json", frame=45)
    if not locked or not locked.get("scope", {}).get("steady_locked"):
        return "Power Plant did not enter steady-state replay under --steady-shot"
    if not locked["scope"].get("sim_steady"):
        return "sim_steady badge flag was false while running in steady state"
    sw = next((p for p in locked.get("parts", []) if p.get("type") == 59), None)
    if not sw:
        return "no Power Plant breaker found in state"
    steps0 = locked["scope"]["integration_steps"]
    woken = state_of(pp_args + ["--click", "%d,%d,42" % (sw["x"], sw["y"])],
                     "steady_pp_wake.json", frame=45)
    if not woken:
        return "no state after clicking breaker while steady"
    sw1 = next((p for p in woken.get("parts", []) if p.get("type") == 59), None)
    if not sw1 or sw1.get("closed") != 0:
        return "clicking breaker while steady did not open it"
    if woken["scope"].get("steady_locked") or woken["scope"]["integration_steps"] <= steps0:
        return "clicking breaker while steady did not wake live solver"
    # Clicking Pause then Step while locked must advance by exactly 1*dt, never a full cycle jump.
    pause_btn = locked["buttons"]["pause"]
    step_btn = locked["buttons"]["step"]
    paused = state_of(pp_args + ["--click", "%d,%d,42" % (pause_btn[0], pause_btn[1])],
                      "steady_pp_pause.json", frame=45)
    stepped = state_of(pp_args + ["--click", "%d,%d,42" % (pause_btn[0], pause_btn[1]),
                                  "--click", "%d,%d,44" % (step_btn[0], step_btn[1])],
                       "steady_pp_step.json", frame=46)
    if not paused or not stepped:
        return "no state for pause+step while steady"
    dt = paused["scope"]["time_step"]
    delta_t = stepped["scope"]["sim_time"] - paused["scope"]["sim_time"]
    if abs(delta_t - dt) > 1e-6 * dt + 1e-12:
        return "Step while steady jumped %.6g s (expected 1*dt = %.6g s)" % (delta_t, dt)
    if stepped["scope"].get("steady_locked"):
        return "Step while steady did not wake cache"
    return None


def c_prop_gap():
    """It is a suite, not an option - it just does not look like one. Nothing ran it for that
    reason alone. At minimum it has to run and report on every creatable type."""
    p = app(["--prop-gap"], timeout=300)
    if not p:
        return "timed out"
    m = re.search(r"prop-gap:\s+(\d+)\s+creatable types", p.stdout or "")
    if not m:
        return "printed no summary"
    if int(m.group(1)) < 100:
        return "only %s types examined" % m.group(1)
    # It reports a ratchet now, so its exit code means something. Reading only the summary line
    # would repeat the mistake the ratchet exists to fix.
    if p.returncode != 0:
        tail = [l for l in (p.stdout or "").splitlines() if "FAIL" in l]
        return tail[0].strip() if tail else "exit %d" % p.returncode
    return None


def c_settings():
    """Accuracy and the longest step, set the way a user does: a click, typing, Ctrl+Z's record, and dt: in the toolbar.

    What they do to the solver is for --accuracy-test. Here the rows have to be where the app says and reach the circuit."""
    common = ["--template", "RC Low Pass", "--ui-scale", "1", "--no-update-check", "--exit", "--size", "1280x800"]

    def run(name, *extra):
        sj = os.path.join(TMP, name + ".json")
        app(common + list(extra) + ["--frame", "70", "--state-out", sj])
        return json.load(open(sj, encoding="utf-8"))

    base = run("set_base")
    rows = base["settings"]
    if sorted(rows) != ["accuracy", "max_step", "tolerance"]:
        return "with nothing selected the panel lists %s" % sorted(rows)
    if (base["tolerance"], base["longest_step"]) != (0.001, 0):
        return "a built-in circuit starts at tolerance %g and longest step %g" % (base["tolerance"], base["longest_step"])
    at = {k: ["--click", "%d,%d,20" % tuple(v)] for k, v in rows.items()}
    part = ["--click", "%d,%d,20" % (base["parts"][0]["x"], base["parts"][0]["y"])]
    step = base["scope"]["time_step"] / 8
    with ThreadPoolExecutor(4) as pool:
        jobs = {
            "click": pool.submit(run, "set_click", *at["accuracy"]),
            "typed": pool.submit(run, "set_typed", *at["tolerance"], "--keys", "5|", "30", "3"),
            "step": pool.submit(run, "set_step", *at["max_step"], "--keys", "%.0fn|" % (step * 1e9), "30", "2"),
            "bad": pool.submit(run, "set_bad", *at["max_step"], "--keys", "x|", "30", "2"),
            "part": pool.submit(run, "set_part", *part),
            "dt": pool.submit(run, "set_dt", *part, "--click", "%d,%d,40" % tuple(base["buttons"]["dt"])),
        }
        got = {k: j.result() for k, j in jobs.items()}
    if got["click"]["tolerance"] != 0.0001 or got["click"]["undo_depth"] != base["undo_depth"] + 1 or not got["click"]["modified"]:
        return "a click on Accuracy: tolerance %g, undo %d" % (got["click"]["tolerance"], got["click"]["undo_depth"])
    if got["typed"]["tolerance"] != 0.0015:
        return "0.001 with a 5 typed behind it gives a tolerance of %g" % got["typed"]["tolerance"]
    if abs(got["step"]["longest_step"] - step) > 1e-6 * step or got["step"]["scope"]["time_step"] > 1.000001 * step:
        return "a longest step of %g typed: %g in the circuit, %g between samples" % (
            step, got["step"]["longest_step"], got["step"]["scope"]["time_step"])
    if got["bad"]["longest_step"] != 0 or got["bad"]["undo_depth"] != base["undo_depth"]:
        return "'x' typed as the longest step was taken"
    if got["part"]["selected_id"] < 0 or got["part"]["settings"]:
        return "a selected part does not take the place of the settings"
    if got["dt"]["selected_id"] >= 0 or sorted(got["dt"]["settings"]) != sorted(rows):
        return "a click on dt: does not lead to the settings"
    return None


CASES = [
    ("--version", c_version), ("--help", c_help), ("--crashlog", c_crashlog),
    ("--size", c_size), ("--ui-scale", c_ui_scale), ("--ss", c_ss),
    ("--line-weight", c_line_weight), ("--style", c_style), ("--shot-region", c_shot_region),
    ("--shot", c_frame_shot_exit), ("--frame", c_frame_shot_exit), ("--exit", c_frame_shot_exit),
    ("--state-out", c_state_out), ("--template", c_template), ("--tab", c_tab),
    ("--scroll", c_scroll), ("--record", c_record), ("--keys", c_keys),
    ("--click", c_click_drag), ("--click", c_settings), ("--drag", c_click_drag), ("--hover", c_scope_hover), ("--netlist", c_netlist),
    ("--scope", c_netlist), ("--ac-rser", c_netlist), ("--svg", c_svg),
    ("--external-mos-caps", c_netlist), ("--no-ac-preview", c_no_ac_preview),
    ("--xy", c_xy), ("--sketch", c_sketch), ("--import-spice", c_import_spice),
    ("--convert", c_convert), ("--meas-out", c_meas_out),
    ("--inspect", c_inspect), ("--popout", c_popout), ("--dump-layout", c_dump_layout),
    ("--shard", c_shard), ("--no-update-check", c_no_update_check),
    ("--no-auto-update", c_no_auto_update), ("--update-check", c_update_check),
    ("--update-now", c_update_now), ("--steady-shot", c_steady_shot),
    ("--prop-gap", c_prop_gap),
]

SUITE = re.compile(r"-(test|audit|check|sweep)$")


def declared_flags():
    src = open(os.path.join(ROOT, "src", "main.c"), encoding="utf-8", errors="replace").read()
    return sorted(set(re.findall(r'strcmp\(argv\[i\],\s*"(--[a-z0-9-]+)"', src)))


def main():
    global APP, TMP
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", default=None)
    ap.add_argument("--only", default=None)
    a = ap.parse_args()
    if a.exe:
        APP = os.path.abspath(a.exe)
    if not os.path.exists(APP):
        print("cli-smoke: no binary at %s" % APP)
        return 2

    fails = 0

    fails += spice_classifier_test()
    if not a.only:
        smoke = os.path.join(os.path.dirname(APP), "tools", "template_smoke" + os.path.splitext(APP)[1])
        fails += netlist_cli_test(smoke)

    # The guard: every option the app accepts has to be exercised by something here. Suites are
    # excluded because run_audits.sh already refuses to run with one of them unlisted - except
    # --update-check, which is an option that happens to end in "-check".
    covered = {f for f, _ in CASES}
    missing = [f for f in declared_flags()
               if f not in covered and (not SUITE.search(f) or f == "--update-check")]
    if missing:
        print("cli-smoke: FAIL these options are accepted by the app and exercised by nothing:")
        for f in missing:
            print("           %s" % f)
        print("cli-smoke: add a case for each to tools/cli_smoke.py.")
        fails += len(missing)

    exercised = 0
    with tempfile.TemporaryDirectory(prefix="cli_smoke_") as tmp:
        TMP = tmp
        seen = set()
        for flag, fn in CASES:
            if a.only and a.only not in flag:
                continue
            exercised += 1
            key = fn.__name__
            if key in seen:
                print("%-18s  ok   (with %s)" % (flag, key))
                continue
            seen.add(key)
            try:
                why = fn()
            except Exception as e:
                why = "raised %s: %s" % (type(e).__name__, e)
            if why:
                print("%-18s FAIL  %s" % (flag, why))
                fails += 1
            else:
                print("%-18s  ok" % flag)

    print("\ncli-smoke: %d options exercised, %d failures" % (exercised, fails))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
