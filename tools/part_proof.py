"""Every part in the palette is held against a number from outside this program, or is on a list that only gets shorter.

A tunnel diode was a plain diode for months, and a photodiode ignored the light. Both looked like parts: they had a
symbol, a panel and a place in the palette, and every suite passed, since none asked whether the part does what its
name says. tools/part_proof.txt names, for every part, the check that does ask: a data sheet's figure or an equation
worked out on paper. This fails when

  - a part is in the palette and not in the list, or the other way round
  - the check it names is not in the suite's source any more, or run_audits.sh does not run that suite
  - more parts than LIMIT have no such check. Fewer fails too, until LIMIT is lowered: it never goes up again

    python tools/part_proof.py
"""
import re
import sys
from pathlib import Path

LIMIT = 0       # parts without a check. Only ever lower this.

ROOT = Path(__file__).resolve().parent.parent
read = lambda name: (ROOT / name).read_text(encoding="utf-8", errors="replace")

palette = set(re.findall(r"\bADD_COMP\((COMP_\w+)", read("src/ui.c")))
suites = set(re.findall(r'^SMOKE_MODES="([^"]*)"', read("tools/run_audits.sh"), re.M)[0].split()) | {"--check-cli"}
checks = "".join(p.read_text(encoding="utf-8", errors="replace") for p in sorted((ROOT / "tools").glob("*.[ch]"))) + read("tools/spice_run.py")

wrong, listed, without = [], {}, []
for number, row in enumerate(read("tools/part_proof.txt").splitlines(), 1):
    if not row.strip() or row.startswith("#"):
        continue
    cells = [c.strip() for c in row.split("|", 2)]
    if len(cells) != 3:
        wrong.append(f"line {number} is not PART | SUITE | CHECK")
        continue
    part, suite, check = cells
    if part in listed:
        wrong.append(f"{part} is listed twice")
    listed[part] = suite
    if suite == "none":
        without.append(part)
        if not check:
            wrong.append(f"{part} has no check, and no reason")
    elif suite != "drawn":
        if suite not in suites:
            wrong.append(f"{part}: run_audits.sh does not run {suite}")
        if len(check) < 6 or check not in checks:
            wrong.append(f'{part}: "{check}" is in no check')
wrong += [f"{part} is in the palette, and tools/part_proof.txt does not say what holds it" for part in sorted(palette - set(listed))]
wrong += [f"{part} is in tools/part_proof.txt and not in the palette" for part in sorted(set(listed) - palette)]
if len(palette) < 100:
    wrong.append(f"only {len(palette)} parts found in src/ui.c")
if len(without) > LIMIT:
    wrong.append(f"{len(without)} parts have no check, and {LIMIT} is the limit: " + ", ".join(without))
elif len(without) < LIMIT:
    wrong.append(f"{len(without)} parts have no check now: lower LIMIT to that")
for line in wrong:
    print("FAIL " + line)
print(f"part-proof: {len(palette)} parts, {len(without)} without a check, {len(wrong)} wrong")
sys.exit(1 if wrong else 0)
