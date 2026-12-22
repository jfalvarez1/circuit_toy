"""Every template's SVG export, opened by a real XML parser.

The SVG button is an output path like the scope is: what it writes is what a user hands to a
wiki, a report, or a browser. Nothing checked it. The exporter writes label text into the file,
and the templates' annotations are full of characters XML reserves - "R/X << 1", "-> R_in",
"Q > 10", "V+ & V-" - so if escaping is missing anywhere, the file is not XML and a browser
shows an error instead of a schematic. A structural self-check in C could not prove that; an
actual parser can.

Check that each export parses, has a viewBox and contains drawing primitives.
Use --app to exercise the desktop vector renderer, including the SVG toolbar path.
The default exercises the separate SDL-free smoke tool.

    python tools/svg_audit.py build/tools/template_smoke.exe
    python tools/svg_audit.py --app build/circuit-playground.exe --output out/diagrams
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import subprocess, sys, os, tempfile, re
import xml.etree.ElementTree as ET

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("smoke", nargs="?", default="build/tools/template_smoke.exe")
parser.add_argument("--app")
parser.add_argument("--output", help="Keep drawings in a new directory")
args = parser.parse_args()
exe = args.app or args.smoke
if os.path.sep not in exe and "/" not in exe:
    exe = os.path.join(".", exe)
exe = os.path.abspath(exe)
if not os.path.exists(exe):
    print("svg-audit: no binary at %s" % exe)
    sys.exit(1)

fails = 0
total = 0
with tempfile.TemporaryDirectory() as work:
    tmp = work
    if args.output:
        tmp = os.path.abspath(args.output)
        os.makedirs(tmp)
    if args.app:
        env = dict(os.environ, SDL_VIDEODRIVER="dummy", CIRCUIT_TOY_NO_UPDATE="1")
        catalog = subprocess.run([exe, "--template", "\x01no-such-template\x01"],
                                 capture_output=True, text=True, env=env, timeout=60)
        names = [line[11:].strip() for line in catalog.stderr.splitlines()
                 if line.startswith("  ") and len(line) > 11]
        if not names or len(names) != len(set(names)):
            sys.exit("Invalid template catalog")

        def export(item):
            i, title = item
            filename = "%03d-%s.svg" % (i, re.sub(r"[^a-z0-9]+", "-", title.lower()).strip("-"))
            subprocess.run([exe, "--template", title, "--svg", os.path.join(tmp, filename),
                            "--ss", "1", "--size", "900x600", "--no-update-check"],
                           env=env, check=True, capture_output=True, timeout=120)
            return filename

        with ThreadPoolExecutor(3) as pool:
            files = list(pool.map(export, enumerate(names, 1)))
    else:
        subprocess.run([exe, "--dc", "--svg", tmp], capture_output=True, text=True, timeout=1800)
        files = sorted(os.listdir(tmp))
    if not files:
        print("svg-audit: the exporter wrote nothing at all")
        sys.exit(1)
    for fn in files:
        total += 1
        path = os.path.join(tmp, fn)
        name = fn[3:-4].replace("_", " ")
        try:
            raw = open(path, encoding="utf-8").read()
        except UnicodeDecodeError as e:
            print("[FAIL] svg  %-34s not UTF-8: %s" % (name, e))
            fails += 1
            continue
        if re.search(r"\b(nan|inf)\b", raw, re.IGNORECASE):
            print("[FAIL] svg  %-34s contains a nan/inf coordinate" % name)
            fails += 1
            continue
        try:
            root = ET.fromstring(raw)
        except ET.ParseError as e:
            print("[FAIL] svg  %-34s is not XML: %s" % (name, e))
            fails += 1
            continue
        tag = root.tag.split("}")[-1]
        if tag != "svg" or not root.get("viewBox"):
            print("[FAIL] svg  %-34s root is <%s> with viewBox=%r" % (name, tag, root.get("viewBox")))
            fails += 1
            continue
        if args.app and any(el.tag.split("}")[-1] in ("image", "script", "foreignObject")
                            for el in root.iter()):
            print("[FAIL] svg  %s includes non-vector content" % name)
            fails += 1
        drawn = sum(1 for _ in root.iter())
        if drawn < 4:
            print("[FAIL] svg  %-34s only %d elements - an empty picture" % (name, drawn))
            fails += 1

print("svg-audit: %d templates exported and parsed, %d failed" % (total, fails))
sys.exit(1 if fails else 0)
