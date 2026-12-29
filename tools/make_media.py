"""Generate the pictures of the README and docs from a separate, scripted app instance.

Runs the app with its automation flags (--template, --shot, --record) so nothing touches the
user's own window, then converts the BMP frames with Pillow.

    python tools/make_media.py [--exe APP] [--style synthwave|schematic]              # everything
    python tools/make_media.py [--exe APP] [--style synthwave|schematic] shots [NAME...]
    python tools/make_media.py [--exe APP] [--style synthwave|schematic] gifs [NAME...]

A page shows a picture at half its width or less, where a whole window can't be read. So a picture of a circuit is the
circuit with the scope under it, and all of them have one size, which is what keeps the columns of a table even.
tools/doc_wiring.py checks that.

Outputs: screenshot.png, screenshots/auto/<name>.png and gifs/auto_<name>.gif. The other GIFs were recorded by hand and
are left alone.
"""
import os, subprocess, sys, shutil, glob
from concurrent.futures import ThreadPoolExecutor
from PIL import Image

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
EXE = os.path.join(ROOT, "build", "circuit-playground.exe")
SHOT_DIR = os.path.join(ROOT, "screenshots", "auto")
GIF_DIR = os.path.join(ROOT, "gifs")
SIZE = ["--size", "1920x1080", "--ui-scale", "1.5"]         # sharp on a screen with small pixels too
GIF_SIZE = ["--size", "1280x720", "--ui-scale", "1"]
TITLE = ("Wien", 200, ["--size", "2560x1440", "--ui-scale", "2"])   # screenshot.png, the whole window
JOBS = 4

# name, template (short name), frame to capture, left tab
SHOTS = [
    ("rc_lowpass_sweep", "LP", 220, "circuits"),
    ("wien_oscillator", "Wien", 140, "circuits"),
    ("buck_converter", "Buck", 260, "circuits"),
    ("line_345kv", "345kV", 120, "circuits"),
    ("grid_chain", "Grid", 120, "circuits"),
    ("ferranti", "Ferr", 120, "circuits"),
    ("line_model_ladder", "Ladder", 120, "circuits"),
    ("tesla_coil", "Tesla", 300, "circuits"),
    ("relaxation_osc", "RelOsc", 140, "circuits"),
    ("voltage_doubler", "Dblr", 200, "circuits"),
    ("parts_palette", None, 30, "parts"),
    ("relay_overcurrent", "50/51", 130, "circuits"),
    ("relay_differential", "87L", 200, "circuits"),
    ("relay_distance", "21Z1", 200, "circuits"),
    ("breaker_failure", "50BF", 300, "circuits"),
    ("sil_loading", "SIL", 120, "circuits"),
    ("series_compensation", "SerC", 120, "circuits"),
    ("line_765kv", "765kV", 120, "circuits"),
    ("three_phase_balanced", "3phY", 120, "circuits"),
    ("six_pulse_rectifier", "6Pulse", 120, "circuits"),
    ("triangle_square_gen", "TriSq", 160, "circuits"),
    ("function_generator", "FuncGn", 160, "circuits"),
    ("colpitts", "Colpit", 200, "circuits"),
    ("ring_oscillator", "Ring", 160, "circuits"),
    ("hartley", "Hartly", 200, "circuits"),
    ("rlc_ringing", "RLCst", 140, "circuits"),
    ("damping_ladder", "Damp", 140, "circuits"),
    ("thevenin", "Thev", 60, "circuits"),
    ("opamp_saturation", "Sat", 140, "circuits"),
    ("power_plant", "Plant", 200, "circuits"),
    ("substation", "Substn", 200, "circuits"),
    ("single_tuned_amp", "Tuned", 200, "circuits"),
    # ideal vs real models and the named parts
    ("ne555", "555", 260, "circuits"),
    ("named_parts", "Parts", 160, "circuits"),
    ("cap_dcbias", "Cbias", 260, "circuits"),
    ("id_mosfet", "IdMOS", 160, "circuits"),
    ("id_cap", "IdCap", 220, "circuits"),
    ("id_opamp", "IdOA", 220, "circuits"),
    ("id_ind", "IdInd", 260, "circuits"),
    ("id_diode", "IdDio", 220, "circuits"),
    ("sr_latch", "SRlat", 160, "circuits"),
    ("common_base", "CB", 140, "circuits"),
    ("i2c_bus", "I2C", 200, "circuits"),
    ("rs485", "RS485", 200, "circuits"),
    ("high_side", "HiSw", 200, "circuits"),
    ("gpio_input", "Btn", 200, "circuits"),
    ("two_stage_fit", "2Stg", 200, "circuits"),
    ("spi", "SPI", 200, "circuits"),
    ("open_drain", "OD", 200, "circuits"),
    ("i2c_level", "I2Clv", 200, "circuits"),
    ("low_side", "LoSw", 200, "circuits"),
    ("tx_ladder", "TXLad", 200, "circuits"),
    ("res_service", "Split", 200, "circuits"),
    ("ac_start", "ACstart", 260, "circuits"),
    ("wind_collector", "Wind", 200, "circuits"),
    ("pfc", "PFC", 200, "circuits"),
    ("tx_69kv", "69kV", 200, "circuits"),
    ("branch_drop", "Branch", 200, "circuits"),
    ("solar_backfeed", "Solar", 200, "circuits"),
    ("com_480y", "480Y", 200, "circuits"),
    ("com_208y", "208Y", 200, "circuits"),
    ("ats", "ATS", 200, "circuits"),
    ("plant_13k8", "13k8", 200, "circuits"),
    ("governor", "Gov", 300, "circuits"),
    ("n1_contingency", "N-1", 200, "circuits"),
    ("bold_line", "BOLD", 200, "circuits"),
    ("kron", "Kron", 200, "circuits"),
    ("pids_loop", "PIDS", 260, "circuits"),
    ("ibr_ride", "IBR", 200, "circuits"),
    ("facility_rating", "FacRt", 200, "circuits"),
    ("rx_ratio", "R/X", 200, "circuits"),
    ("temp_derate", "Derate", 200, "circuits"),
    ("bms", "BMS", 200, "circuits"),
    # single white (schematic / print) look showcase for the README gallery
    ("relay_overcurrent_schematic", "50/51", 130, "circuits", "schematic"),
]
# name, template, first frame, frames, every
# Full resolution, full 256-colour palette; low frame rate (5 fps) keeps the files small.
GIFS = [
    ("rc_lowpass_sweep", "LP", 60, 18, 6),
    ("tesla_coil", "Tesla", 120, 15, 4),
    ("grid_chain", "Grid", 60, 12, 6),
    ("relaxation_osc", "RelOsc", 60, 12, 4),
    ("relay_differential", "87L", 60, 20, 6),
    ("breaker_failure", "50BF", 60, 20, 8),
    ("function_generator", "FuncGn", 60, 15, 4),
    ("three_phase_balanced", "3phY", 60, 12, 6),
    # Spotlight search (Ctrl+K / Ctrl+Space): type "mosfet", Enter picks NMOS, click places it on canvas
    ("spotlight_search", None, 20, 22, 4, ("^mosfet|", 24, 8), ["640,360,88"]),
    ("i2c_bus", "I2C", 60, 15, 6),
    ("rs485", "RS485", 60, 15, 6),
    ("ac_start", "ACstart", 40, 20, 5),
    ("ats", "ATS", 30, 18, 4),
    ("governor", "Gov", 30, 20, 6),
]
GIF_FRAME_MS = 200


# name, template, frame - captured from the popped-out scope window (the bench front panel)
POPOUT_SHOTS = [
    ("scope_panel", "IdOA", 200),
    ("scope_panel_xy", "Lissa", 220),
]

# name, template, clicks - the canvas with the Bode window open
BODE_SHOTS = [
    ("bode_plot", "Notch", ["1158,717,20", "1050,743,30", "450,300,100"]),
    ("bode_loop", "Loop", ["1158,717,20", "1050,743,30", "287,112,80", "706,250,100"]),
]
BODE_SIZE = ["--size", "1400x860", "--ui-scale", "1"]

# name, netlist, clicks - the window with the runs of a .step
STUDY_SHOTS = [("measurements", "examples/measurements/damping.cir", ["269,423,60", "450,240,100"])]
STUDY_SIZE = ["--size", "1400x560", "--ui-scale", "1"]


failed = []
STYLE_OVERRIDE = None


def style_args(default="synthwave"):
    style = STYLE_OVERRIDE or default
    return ["--style", style] if style != "synthwave" else []


def run(args, timeout=600, size=SIZE):
    r = subprocess.run([EXE, *size, "--exit", "--no-update-check", *args], cwd=ROOT, stdin=subprocess.DEVNULL,
                       capture_output=True, text=True, timeout=timeout)
    if r.returncode:
        print("  ! exit", r.returncode, r.stderr[-300:])


def keep(bmp, png):
    """The picture as a small PNG. A run that left none is a failure and not an old picture that stays."""
    if not os.path.exists(bmp):
        failed.append(os.path.relpath(png, ROOT))
        print("  ! no picture for", failed[-1])
        return
    Image.open(bmp).convert("RGB").quantize(colors=256, method=Image.Quantize.MEDIANCUT, dither=Image.Dither.NONE).save(png, optimize=True)
    os.remove(bmp)
    print("shot", os.path.relpath(png, ROOT), os.path.getsize(png) // 1024, "KB", flush=True)


def title():
    bmp = os.path.join(SHOT_DIR, "_title.bmp")
    run(["--tab", "parts", "--template", TITLE[0], "--frame", str(TITLE[1]), "--shot", bmp] + style_args(), size=TITLE[2])
    keep(bmp, os.path.join(ROOT, "screenshot.png"))


def shot(spec):
    name, tpl, frame, tab = spec[:4]
    style = spec[4] if len(spec) > 4 else "synthwave"
    bmp = os.path.join(SHOT_DIR, name + ".bmp")
    run(["--tab", tab, "--frame", str(frame), "--shot", bmp]
        + (["--template", tpl, "--shot-region", "canvas+scope"] if tpl else [])
        + style_args(style))
    keep(bmp, os.path.join(SHOT_DIR, name + ".png"))


def popout(spec):
    """The pop-out scope window: its own front panel, captured from the second renderer."""
    name, tpl, frame = spec
    bmp = os.path.join(SHOT_DIR, name + ".bmp")
    run(["--tab", "circuits", "--template", tpl, "--popout", "--frame", str(frame), "--shot", bmp] + style_args(), size=GIF_SIZE)
    keep(os.path.join(SHOT_DIR, name + "_scope.bmp"), os.path.join(SHOT_DIR, name + ".png"))
    if os.path.exists(bmp):
        os.remove(bmp)          # the main window is not what this shot is about


def bode(spec):
    name, tpl, clicks = spec
    bmp = os.path.join(SHOT_DIR, name + ".bmp")
    run(["--template", tpl, "--frame", "160", "--shot", bmp, "--shot-region", "canvas"] + [a for c in clicks for a in ("--click", c)] + style_args(),
        size=BODE_SIZE)
    keep(bmp, os.path.join(SHOT_DIR, name + ".png"))


def study(spec):
    name, deck, clicks = spec
    bmp = os.path.join(SHOT_DIR, name + ".bmp")
    run(["--netlist", os.path.join(ROOT, deck), "--frame", "160", "--shot", bmp, "--shot-region", "canvas"] + [a for c in clicks for a in ("--click", c)] + style_args(),
        size=STUDY_SIZE)
    keep(bmp, os.path.join(SHOT_DIR, name + ".png"))


def gif(spec):
    name, tpl, first, frames, every = spec[:5]
    keys = spec[5] if len(spec) > 5 else None
    clicks = spec[6] if len(spec) > 6 else None
    tmp = os.path.join(SHOT_DIR, "_rec_" + name)
    shutil.rmtree(tmp, ignore_errors=True)
    os.makedirs(tmp)
    args = ["--tab", "circuits" if tpl else "parts", "--frame", str(first), "--record", tmp, str(frames), str(every)] + style_args()
    if tpl: args += ["--template", tpl, "--shot-region", "canvas+scope"]
    if keys: args += ["--keys", keys[0], str(keys[1]), str(keys[2])]
    if clicks:
        for c in clicks:
            args += ["--click", c]
    run(args, size=GIF_SIZE)
    out = os.path.join(GIF_DIR, "auto_" + name + ".gif")
    files = sorted(glob.glob(os.path.join(tmp, "frame_*.bmp")))
    if len(files) < frames:
        failed.append(os.path.relpath(out, ROOT))
        print("  ! only %d of %d frames for %s" % (len(files), frames, failed[-1]))
    else:
        imgs = [Image.open(f).convert("RGB").quantize(colors=256, method=Image.Quantize.MEDIANCUT, dither=Image.Dither.NONE) for f in files]
        imgs[0].save(out, save_all=True, append_images=imgs[1:], duration=GIF_FRAME_MS, loop=0, optimize=True)
        print("gif ", os.path.relpath(out, ROOT), os.path.getsize(out) // 1024, "KB", flush=True)
    shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    args = sys.argv[1:]
    while len(args) >= 2 and args[0] in ("--exe", "--style"):
        flag, val = args[0], args[1]
        del args[:2]
        if flag == "--exe":
            EXE = os.path.abspath(val)
        elif flag == "--style":
            if val not in ("synthwave", "schematic"):
                sys.exit("--style takes synthwave or schematic, not " + val)
            STYLE_OVERRIDE = val
    what, only = args[0] if args else "all", args[1:]
    if what not in ("all", "shots", "gifs"):
        sys.exit("shots, gifs or nothing for both, not " + what)
    if not os.path.exists(EXE):
        sys.exit("build the app first: meson compile -C build")
    os.makedirs(SHOT_DIR, exist_ok=True)
    os.makedirs(GIF_DIR, exist_ok=True)
    todo = []
    if what in ("all", "shots"):
        todo += [("title", title, ())] + [(s[0], shot, (s,)) for s in SHOTS] + [(s[0], popout, (s,)) for s in POPOUT_SHOTS] + [(s[0], bode, (s,)) for s in BODE_SHOTS] + [(s[0], study, (s,)) for s in STUDY_SHOTS]
    if what in ("all", "gifs"):
        todo += [(s[0], gif, (s,)) for s in GIFS]
    unknown = set(only) - {t[0] for t in todo}
    if unknown:
        sys.exit("no such picture: " + ", ".join(sorted(unknown)))
    with ThreadPoolExecutor(JOBS) as pool:
        for done in [pool.submit(f, *a) for n, f, a in todo if not only or n in only]:
            done.result()
    if failed:
        sys.exit("%d not made: %s" % (len(failed), ", ".join(failed)))
