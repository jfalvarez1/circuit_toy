"""Every property type has to be wired at both ends.

Editing a property takes three sites: a row in src/ui.c that draws it and registers its type, a
handler in src/input.c that validates and applies a typed value, and a current-value lookup in
src/app.c so the edit box opens on what is there. Miss one and the failure is silent in a
particular way - the part looks configurable and is not, or is configurable and looks inert.

Both halves of that were real. PROP_GAIN sat in the enum with nothing on either end, so the gain
of a VCVS - the entire point of the part - could not be set by any means. PROP_TRANS_R_PRIMARY had
a working handler and no row, so the plumbing was there and the tap was missing. Neither is
visible to --prop-test, which only checks that rows which DO exist can be applied.

    python tools/prop_wiring.py
"""
import os, re, sys

root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

def read(rel):
    with open(os.path.join(root, rel), encoding="utf-8", errors="replace") as f:
        src = f.read()
    # Comments are not code. A note saying "no PROP_X handler here, and why" would otherwise be
    # counted as a handler - which is exactly what happened when three inert rows were removed
    # and the comments explaining their absence kept them looking wired.
    src = re.sub(r"/\*.*?\*/", " ", src, flags=re.S)
    src = re.sub(r"//[^\n]*", " ", src)
    return src

enum_src = read("include/input.h")
ui_src = read("src/ui.c")
# app.c applies some properties itself - the probe's name, and every toggle through the
# PROP_IDEAL chain - so it is an apply site too. Looking only at input.c reported the probe
# name as an inert row when it has worked all along.
apply_src = read("src/input.c") + read("src/app.c")

# the PropertyType enum body
m = re.search(r"typedef enum\s*\{(.*?)\}\s*PropertyType", enum_src, re.S)
if not m:
    print("prop-wiring: could not find the PropertyType enum")
    sys.exit(1)
names = re.findall(r"^\s*(PROP_[A-Z0-9_]+)", m.group(1), re.M)
names = [n for n in names if n not in ("PROP_NONE", "PROP_TYPE_COUNT")]

# Cases fall through in groups: "case PROP_VALUE: case PROP_AMPLITUDE:" share one body, which
# makes PROP_AMPLITUDE a synonym rather than a dead handler. The first draft of this tool did not
# know that and called it unreachable - and the attempt to act on that report deleted the shared
# body and broke every value row in the program. A group counts as drawn if any member is drawn.
synonym = {}
for group in re.findall(r"((?:^[ \t]*case PROP_[A-Z0-9_]+:[ \t]*\n){2,})", apply_src, re.M):
    members = re.findall(r"case (PROP_[A-Z0-9_]+):", group)
    for member in members:
        synonym[member] = members

dead, unreachable, inert = [], [], []
for n in names:
    # A row may register a literal type or pass one to the shared sweep helper, so "mentioned in
    # ui.c at all" is the test - narrower matching produced false positives on the sweep rows.
    drawn = any(re.search(r"\b%s\b" % alias, ui_src) for alias in synonym.get(n, [n]))
    applied = re.search(r"\b%s\b" % n, apply_src) is not None
    if not drawn and not applied:
        dead.append(n)
    elif applied and not drawn:
        unreachable.append(n)
    elif drawn and not applied:
        inert.append(n)

# Two different things, and only one of them is a fault.
#
# A name with nothing at either end is a property somebody meant to add and did not - a
# placeholder. PROP_WIPER_POS is the potentiometer's wiper, PROP_IDSS and PROP_VP are the JFET's:
# they map onto the parts that still have no panel, which is a tracked roadmap item and not a
# wiring bug. Those are counted, not failed.
#
# A name wired at one end only IS a bug, and a quiet one: a handler with no row is a part that
# looks unconfigurable while the plumbing sits there (PROP_TRANS_R_PRIMARY was exactly this), and
# a row with no handler is worse - it looks configurable, accepts a value, and drops it.
for n in unreachable:
    print("[FAIL] prop-wiring  %-28s has a handler but no row draws it - unreachable" % n)

# A third way to be wired at one end only: the panel writes a setting and nothing reads it. The row draws, the
# handler takes the value, the number on the panel changes, and the circuit is what it was. A lamp's rated
# voltage, an AC current source's own resistance, a Schottky's forward voltage, a diode's breakdown voltage and
# four Model switches were all this, and neither check above could see it.
#
# So: every props.<part>.<setting> that input.c or app.c assigns has to be read somewhere in the code that
# solves a circuit, or at least in the code that draws one. Read through a macro counts (va_part.c reads
# props.va as VA(part)). A setting only the drawing reads is a display setting, and is counted, not failed.
MODEL = ["src/component.c", "src/simulation.c", "src/circuit.c", "src/logic.c", "src/blocks.c", "src/bsim3.c",
         "src/analysis.c", "src/small_signal.c", "src/va_part.c", "src/veriloga.c", "src/transfer.c", "src/formula.c"]
DRAWN = ["src/render.c", "src/render_svg.c", "src/label.c"]
# What is written and never read, and why that is right. Each needs its reason.
KEPT = {
    "fuse.blow_time": "a record of when the fuse blew, which Reset clears",
}
model_src = [read(f) for f in MODEL]
drawn_src = [read(f) for f in DRAWN]
written = sorted(set(re.findall(r"props\.([a-z_0-9]+)\.([a-z_0-9]+)[^=\n;]*?(?<![=!<>+\-*/|&])=(?!=)", apply_src)))


def is_read(sources, part, field):
    for src in sources:
        for m in re.finditer(r"props\.%s\.%s\b" % (part, field), src):
            if not re.match(r"(\[[^\]]*\]|\.[a-z_0-9]+)*\s*=(?!=)", src[m.end():m.end() + 40]):
                return True
        for macro in re.findall(r"#define\s+(\w+)\(\w+\)\s+\(\(\w+\)->props\.%s\)" % part, src):
            if re.search(r"\b%s\([^()]*\)\.%s\b(?!\s*=(?!=))" % (macro, field), src):
                return True
    return False


unread, shown_only = [], []
for part, field in written:
    if is_read(model_src, part, field):
        continue
    if is_read(drawn_src, part, field):
        shown_only.append("%s.%s" % (part, field))
    elif "%s.%s" % (part, field) not in KEPT:
        unread.append("%s.%s" % (part, field))
for name in unread:
    print("[FAIL] prop-wiring  props.%-22s is set from the panel and nothing that solves or draws reads it" % name)
stale = [k for k in KEPT if tuple(k.split(".")) not in written or is_read(model_src + drawn_src, *k.split("."))]
for name in stale:
    print("[FAIL] prop-wiring  props.%-22s is listed as written and never read, and is not" % name)
for n in inert:
    print("[FAIL] prop-wiring  %-28s is drawn but nothing applies it - an inert row" % n)

# And what the panel only tells. A transistor's panel said "VAR=100.0V T=300K" when its model used another reverse
# Early voltage and the temperature of the room. So every value of a part that ui.c shows has to be one that the
# code that solves or draws a circuit reads, or one that it works out.
TOLD = {
    # part.setting: why the panel may show it although no model has it
}


def is_worked_out(sources, part, field):
    return any(re.search(r"props\.%s\.%s(\[[^\]]*\])*\s*=(?!=)" % (part, field), src) for src in sources)


told = sorted(set(re.findall(r"props\.([a-z_0-9]+)\.([a-z_0-9]+)", ui_src)))
untrue = ["%s.%s" % (part, field) for part, field in told
          if not is_read(model_src + drawn_src, part, field) and not is_worked_out(model_src, part, field)]
for name in untrue:
    if name not in TOLD and name not in KEPT:
        print("[FAIL] prop-wiring  props.%-22s is shown in the panel, and no model has anything to do with it" % name)
idle = [k for k in TOLD if k not in untrue]
for name in idle:
    print("[FAIL] prop-wiring  props.%-22s is listed as only told, and is not" % name)

untrue = [k for k in untrue if k not in TOLD and k not in KEPT]
bad = len(unreachable) + len(inert) + len(unread) + len(stale) + len(untrue) + len(idle)
print("prop-wiring: %d property types - %d wired at one end only, %d not built yet "
      "(the parts still without panels; see docs/ROADMAP.md)"
      % (len(names), len(unreachable) + len(inert), len(dead)))
print("prop-wiring: %d settings the panel writes - %d read by nothing, %d read only to draw"
      % (len(written), len(unread) + len(stale), len(shown_only)))
print("prop-wiring: %d values the panel shows - %d that no model has" % (len(told), len(untrue) + len(idle)))
sys.exit(1 if bad else 0)
