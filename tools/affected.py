"""Which suites does a change reach?

    python tools/affected.py --map               build build-cover/ and record which lines every suite runs
    python tools/affected.py                     the suites that run the lines changed since then, quickest first
    python tools/affected.py --run build-static  ...and run them on that build

The map is made on Windows from a Visual Studio prompt and takes about as long as one run of the battery. It is good
until the sources have moved a long way from the copy it keeps, because a change is placed on that copy.

Three groups come out, in this order:
  runs it   the suite has run the changed branch, or the branch right before or after it
  near it   the suite has run another branch of the same function
  the rest  only when a change cannot be placed in a function: a table, a macro, a struct. It may reach anything
The checks that read the sources are always run. This finds a mistake early. It does not replace tools/run_audits.sh.
"""
import argparse
import bisect
import concurrent.futures
import contextlib
import io
import json
import os
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
COVER = ROOT / "build-cover"
FOLDERS = ("src", "include", "tools")
RUNS, NEAR, REST = "runs it", "near it", "the rest"


# ---- the units of the battery, as tools/run_audits.sh has them

def units(tree):
    """{name: command}, for the programs in this build."""
    text = (ROOT / "tools/run_audits.sh").read_text(encoding="utf-8")
    end = ".exe" if os.name == "nt" else ""
    app, smoke = str(ROOT / tree / f"circuit-playground{end}"), str(ROOT / tree / f"tools/template_smoke{end}")

    def words(name):
        found = re.search(rf'^{name}="([^"]*)"', text, re.M)
        if not found:
            sys.exit(f"affected: tools/run_audits.sh has no {name}")
        return found.group(1).split()

    out = {}
    for name, program in (("SHARDED", smoke), ("APP_SHARDED", app)):
        for entry in words(name):
            mode, parts = entry.split(":")
            for i in range(int(parts)):
                out[f"{mode}.{i}"] = [program] + ([] if mode == "default" else [f"--{mode}"]) + ["--shard", f"{i}/{parts}"]
    for name, program in (("SMOKE_MODES", smoke), ("APP_MODES", app)):
        for mode in words(name):
            out[mode] = [program, mode]
    for gate in words("PY_GATES"):
        base, _, part = gate.partition(".")
        block = text[text.index(f'py_sel "{base}.' if part else f"py_sel {base} "):]
        line = re.search(r'if (?:"\$PYTHON"|python) (tools/[^\n]*?) > ', block).group(1)
        known = {'"$APP"': app, '"$SMOKE"': smoke, '"$_es/4"': f"{part}/4",
                 '"$out/gallery.json"': str(COVER / f"gallery-{os.getpid()}.json")}
        command = [known.get(word, word) for word in line.split()]
        if any("$" in word for word in command):
            sys.exit(f"affected: cannot read the command of {gate}: {line}")
        out[f"py:{gate}"] = [sys.executable] + command
    out["cli-checks"] = [sys.executable, "tools/spice_run.py", "--check-cli", "--exe", smoke]
    return out


def reads_sources(name, command):
    """A check that reads files and runs no program of ours."""
    return name.startswith("py:") and not any("circuit-playground" in word or "template_smoke" in word for word in command)


def run(name, command, extra=None):
    env = dict(os.environ, SDL_VIDEODRIVER="dummy", PYTHONUTF8="1", CIRCUIT_TOY_NO_UPDATE="1", **(extra or {}))
    start = time.time()
    done = subprocess.run(command, cwd=ROOT, env=env, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                          stderr=subprocess.STDOUT, text=True, encoding="utf-8", errors="replace")
    return name, done.returncode, time.time() - start, done.stdout


def tell(name, code, took, text):
    """One line for a suite, and what it said if it failed: its own words for it, or else its last lines."""
    print(f"[{'FAIL' if code else ' OK '}] {name:22s} {took:6.1f} s", flush=True)
    if code:
        said = [line for line in text.splitlines() if line.strip()]
        print("\n".join([line for line in said if "FAIL" in line or "rror" in line][:12] + said[-4:]), flush=True)


# ---- the map

def sources(root):
    return [p for folder in FOLDERS for p in sorted((root / folder).glob("*.[ch]"))]


def build_cover():
    if not shutil.which("cl"):
        sys.exit("affected: --map needs a Visual Studio prompt, there is no cl here")
    COVER.mkdir(exist_ok=True)
    mark = COVER / "cover_map.obj"
    subprocess.run(["cl", "/nologo", "/c", "/O2", "/MT", f"/Fo{mark}", str(ROOT / "tools/cover_map.c")], check=True)
    if not (COVER / "build.ninja").exists():
        flags = ["/Ob0", "/fsanitize-coverage=edge", "/fsanitize-coverage=trace-pc-guard"]
        subprocess.run(["meson", "setup", str(COVER), "--buildtype=release", "-Ddebug=true", "-Ddefault_library=static",
                        "--wrap-mode=nodownload", f"-Dc_args={flags}",
                        f"-Dc_link_args={[mark.as_posix(), 'dbghelp.lib', '/INCREMENTAL:NO']}"], cwd=ROOT, check=True)
    subprocess.run(["meson", "compile", "-C", str(COVER), "circuit-playground", "template_smoke"], cwd=ROOT, check=True)


def look_up(program, option, places):
    """{place: (file, line)} for the places of one program that are in a source of ours."""
    exe, ask, table = COVER / f"{program}.exe", COVER / "ask.txt", COVER / "table.txt"
    ask.write_text("\n".join(sorted(places, key=int)), encoding="utf-8")
    table.unlink(missing_ok=True)
    run(program, [str(exe), option], {"COVER_ASK": str(ask), "COVER_TABLE": str(table)})
    if not table.exists():
        sys.exit(f"affected: {exe} looked nothing up")
    here, out = str(ROOT).replace("\\", "/").lower() + "/", {}
    for row in table.read_text(encoding="utf-8", errors="replace").splitlines():
        place, name, line = row.split("\t")
        name = os.path.normpath(COVER / name).replace("\\", "/")
        rel = name[len(here):] if name.lower().startswith(here) else ""
        if rel.split("/")[0] in FOLDERS:
            out[place] = (rel, int(line))
    return out


def make_map(jobs):
    build_cover()
    shutil.rmtree(COVER / "source", ignore_errors=True)
    for path in sources(ROOT):
        to = COVER / "source" / path.relative_to(ROOT)
        to.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(path, to)
    ran = COVER / "ran"
    shutil.rmtree(ran, ignore_errors=True)
    ran.mkdir()
    todo = units("build-cover")
    lines, seconds, bad = {}, {}, []
    with concurrent.futures.ThreadPoolExecutor(jobs) as pool:
        waiting = [pool.submit(run, name, command, {"COVER_RAN": str(ran / re.sub(r"\W+", "_", name))}) for name, command in todo.items()]
        for done in concurrent.futures.as_completed(waiting):
            name, code, took, text = done.result()
            seconds[name] = took
            if code:
                bad.append(name)
            tell(name, code, took, text)
    places = {}         # {program: {place: the suites that ran it}}
    for name, command in todo.items():
        files = list(ran.glob(re.sub(r"\W+", "_", name) + ".*"))
        for path in files:
            here = places.setdefault(path.name.split(".")[1], {})
            for place in path.read_text().split():
                here.setdefault(place, set()).add(name)
        if not files and not reads_sources(name, command):
            bad.append(name)
            print(f"[FAIL] {name:22s} ran nothing of ours")
    for program, option in (("circuit-playground", "--help"), ("tools/template_smoke", "--mc-test")):
        here = places.get(Path(program).name, {})
        for place, (file, line) in look_up(program, option, here).items():
            lines.setdefault(file, {}).setdefault(line, set()).update(here[place])
    known = {"seconds": seconds, "lines": {f: {k: sorted(v) for k, v in sorted(rows.items())} for f, rows in lines.items()}}
    (COVER / "map.json").write_text(json.dumps(known), encoding="utf-8")
    print(f"affected: {len(todo)} units, {sum(map(len, lines.values()))} lines that start a branch some suite runs, {len(bad)} units failed")
    return 1 if bad else 0


# ---- placing a change

def without_comments(text):
    """The same lines with every comment blanked."""
    out, i, n = [], 0, len(text)
    while i < n:
        two = text[i:i + 2]
        if two == "/*":
            end = text.find("*/", i + 2)
            end = n if end < 0 else end + 2
            out.append("\n" * text.count("\n", i, end) or " ")
            i = end
        elif two == "//":
            end = text.find("\n", i)
            i = n if end < 0 else end
        elif text[i] in "\"'":
            end = i + 1
            while end < n and text[end] not in (text[i], "\n"):
                end += 2 if text[end] == "\\" else 1
            out.append(text[i:end + 1])
            i = end + 1
        else:
            out.append(text[i])
            i += 1
    return "".join(out).split("\n")


def functions(lines):
    """[(first, last, name)], 1-based. A body opens with a brace at the end of a line that starts at the margin, or on
    a line of its own there, and closes with a brace at the margin."""
    out, start, name, head = [], 0, "", ""
    for k, line in enumerate(lines, 1):
        if start:
            if line.startswith("}"):
                out.append((start, k, name))
                start = 0
            continue
        if not line.strip() or line[0] == "#":
            head = "" if not line.strip() or line[0] == "#" else head
            continue
        if line[0] not in " \t{}":
            head, first = line, k
        elif head:
            head += " " + line.strip()
        if head and line.rstrip().endswith("{"):
            call = re.search(r"(\w+)\s*\([^=]*\)\s*\{$", head.rstrip())
            if call and "=" not in head.split("(")[0]:
                start, name = first, call.group(1)
            elif line.startswith("{"):
                start, name = first, "?"
            head = ""
        elif head.rstrip().endswith((";", "}")):
            head = ""
    return out


def hunks(old_root, new_root, old_name, new_name):
    """[(first old line, how many, the new lines)] of one file."""
    done = subprocess.run(["git", "diff", "--no-index", "-U0", "-w", "--no-color", str(old_root / old_name), str(new_root / new_name)],
                          capture_output=True, text=True, encoding="utf-8", errors="replace")
    if done.returncode not in (0, 1):
        sys.exit("affected: " + done.stderr.strip())
    out = []
    for line in done.stdout.splitlines():
        at = re.match(r"@@ -(\d+)(?:,(\d+))? \+(\d+)(?:,(\d+))? @@", line)
        if at:
            a, b, c, d = (int(v) if v is not None else 1 for v in at.groups())
            out.append((a, b, c, d))
    return out


DECLARES = re.compile(r"^\s*(extern\s+)?[A-Za-z_][\w \t*]*\([^{}]*\)\s*;\s*$")


def harmless(lines):
    """New lines outside any function that do nothing until something calls them: whole functions, declarations, includes."""
    inside = [False] * (len(lines) + 1)
    for first, last, _ in functions(lines):
        for k in range(first, last + 1):
            inside[k] = True
    rest = [line for k, line in enumerate(lines, 1) if not inside[k] and line.strip() and not line.startswith("#include")]
    return not rest or bool(DECLARES.match(" ".join(rest))) or all(DECLARES.match(line) for line in rest)


def reach(known, old_root, new_root):
    """({suite: group}, [what could not be placed], [what was placed], [what no suite runs])"""
    group, loose, placed, unrun = {}, [], [], []

    def add(suites, how):
        for suite in suites:
            if group.get(suite) != RUNS:
                group[suite] = how

    old = {p.relative_to(old_root).as_posix() for p in sources(old_root)}
    new = {p.relative_to(new_root).as_posix() for p in sources(new_root)}
    for name in sorted(old | new):
        if name not in new:
            loose.append(f"{name} is gone")
            continue
        if name not in old:
            continue        # what uses it is a change somewhere else
        was_text, now_text = ((root / name).read_text(encoding="utf-8", errors="replace").replace("\r\n", "\n") for root in (old_root, new_root))
        if was_text == now_text:
            continue
        was, now = without_comments(was_text), without_comments(now_text)
        bodies = functions(was)
        ran = known["lines"].get(name, {})
        starts = sorted(map(int, ran))
        for a, b, c, d in hunks(old_root, new_root, name, name):
            cut = was[a - 1:a - 1 + b] if b else []
            put = now[c - 1:c - 1 + d] if d else []
            if "".join("".join(cut).split()) == "".join("".join(put).split()):
                continue
            # a line put between two belongs with both; a line with nothing on it belongs nowhere
            touched = [k for k in range(a, a + b) if was[k - 1].strip()] if b else [a, a + 1]
            homes = {}
            for k in touched:
                home = next((f for f in bodies if f[0] <= k <= f[1]), None)
                homes.setdefault(home, []).append(k)
            if not b and len(homes) > 1 or (not b and None in homes):
                homes = {None: touched}
            for home, at in homes.items():
                if home is None:
                    if b or not harmless(put):
                        loose.append(f"{name}:{a}")
                    continue
                mine = starts[bisect.bisect_left(starts, home[0]):bisect.bisect_right(starts, home[1])]
                close = set()
                for k in at:
                    i = bisect.bisect_right(mine, k)
                    close.update(mine[max(0, i - 1):i + 1])
                    if i and mine[i - 1] == k and i > 1:
                        close.add(mine[i - 2])
                add([s for k in close for s in ran.get(str(k), [])], RUNS)
                add([s for k in mine for s in ran.get(str(k), [])], NEAR)
                placed.append(f"{name}:{at[0]}")
                if not mine:
                    unrun.append(f"{name}:{at[0]} {home[2]}()")
    return group, loose, placed, unrun


def choose(args):
    path = COVER / "map.json"
    if not path.exists():
        sys.exit("affected: no map yet - run  python tools/affected.py --map")
    known = json.loads(path.read_text(encoding="utf-8"))
    group, loose, placed, unrun = reach(known, COVER / "source", ROOT)
    todo = units(args.run or "build")
    seconds = known["seconds"]
    for name, command in todo.items():
        if reads_sources(name, command) and (loose or placed):
            group[name] = RUNS
        elif name not in seconds:
            group[name] = RUNS              # a suite the map has never seen
        elif loose:
            group.setdefault(name, REST)
    group = {name: how for name, how in group.items() if name in todo}
    print(f"changed: {len(placed)} places in functions" + (f", and {len(loose)} that may reach anything: " + ", ".join(loose[:6]) if loose else ""))
    if unrun:
        print("no suite runs these: " + ", ".join(dict.fromkeys(unrun)))
    order = sorted(group, key=lambda s: ((RUNS, NEAR, REST).index(group[s]), seconds.get(s, 0)))
    total = sum(seconds.values()) or 1
    for how in (RUNS, NEAR, REST):
        some = [s for s in order if group[s] == how]
        if some:
            cost = sum(seconds.get(s, 0) for s in some)
            print(f"{how}: {len(some)} of {len(todo)} suites, {cost:.0f} s of {total:.0f}: " + " ".join(some))
    if not args.run:
        return 0
    print()
    failed = []
    for how in (RUNS, NEAR, REST):
        some = [s for s in order if group[s] == how]
        with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
            for done in concurrent.futures.as_completed([pool.submit(run, s, todo[s]) for s in some]):
                name, code, took, text = done.result()
                tell(name, code, took, text)
                if code:
                    failed.append(name)
        if failed:
            break           # the next group is slower and further away
    print(f"\naffected: {len(failed)} failed" + (": " + " ".join(failed) if failed else ""))
    return 1 if failed else 0


# ---- its own checks

def self_test():
    import tempfile
    old = """#include <stdio.h>
/* a comment
   over two lines { */
#define LIMIT 3
static const int table[] = {
    1, 2,
};

static int first(int a) {
    if (a > 1)
        return 2;
    a = a + 1;
    return a;       // why
}

int second(int a,
           int b) {
    return a + b;
}
"""
    known = {"lines": {"src/x.c": {"9": ["quick"], "11": ["slow"], "12": ["quick"], "13": ["quick"], "16": ["other"]}}}
    cases = [
        ("a comment", "over two lines {", "over 2 lines {", {}, 0),
        ("a comment behind code", "// why", "// because", {}, 0),
        ("a branch", "        return 2;", "        return 3;", {"slow": RUNS, "quick": RUNS}, 0),
        ("the last line of a function", "    return a + b;", "    return a - b;", {"other": RUNS}, 0),
        ("a macro", "LIMIT 3", "LIMIT 4", {}, 1),
        ("a table", "    1, 2,", "    1, 5,", {}, 1),
        ("a new function", "int second(", "static int third(void) {\n    return 1;\n}\n\nint second(", {}, 0),
        ("a new global", "int second(", "int count = 4;\n\nint second(", {}, 1),
        ("a line put in", "    a = a + 1;\n", "    a = a + 1;\n    a *= 2;\n", {"quick": RUNS, "slow": RUNS}, 0),
        ("a line two branches away", "    return a; ", "    return -a; ", {"quick": RUNS, "slow": NEAR}, 0),
    ]
    wrong = 0
    with tempfile.TemporaryDirectory() as folder:
        roots = [Path(folder) / "old", Path(folder) / "new"]
        for root in roots:
            for sub in FOLDERS:
                (root / sub).mkdir(parents=True)
        for what, find, put, want, unplaced in cases:
            if old.count(find) != 1:
                sys.exit(f"affected: the case '{what}' does not fit its text")
            (roots[0] / "src/x.c").write_text(old, encoding="utf-8")
            (roots[1] / "src/x.c").write_text(old.replace(find, put), encoding="utf-8")
            group, loose, _, unrun = reach(known, *roots)
            good = group == want and len(loose) == unplaced and not unrun
            wrong += not good
            print(f"[{' OK ' if good else 'FAIL'}] {what}" + ("" if good else f": {group}, {loose}"))
        group, _, _, unrun = reach({"lines": {}}, *roots)
        good = not group and unrun == ["src/x.c:13 first()"]
        wrong += not good
        print(f"[{' OK ' if good else 'FAIL'}] a function that no suite runs is named")
    # A suite that ran out of time says so in neither of the words that `tell` looks for.
    told = io.StringIO()
    with contextlib.redirect_stdout(told):
        tell("late", 1, 30, "a line\n\nsubprocess.TimeoutExpired: Command 'x' timed out after 30 seconds\n")
        tell("good", 0, 1, "nothing to see")
    good = "timed out after 30 seconds" in told.getvalue() and "nothing to see" not in told.getvalue()
    wrong += not good
    print(f"[{' OK ' if good else 'FAIL'}] a suite that ran out of time is told with the reason")
    # A time limit is there for a program that hangs. One near the time a run takes fails on a busy computer.
    short = [f"{path.name}:{k}" for path in sorted((ROOT / "tools").glob("*.py")) if path != Path(__file__).resolve()
             for k, line in enumerate(path.read_text(encoding="utf-8").splitlines(), 1)
             for limit in re.findall(r"\b(?:timeout|HANGS)\s*=\s*(\d+)", line) if int(limit) < 60]
    wrong += bool(short)
    print(f"[{'FAIL' if short else ' OK '}] every check gives a program a minute or more" + (": not " + " ".join(short) if short else ""))
    names = units("build")
    good = {"demo-test.3", "--osc-test", "--value-sweep", "bounce-test.0", "py:edge-gui.3", "py:cli-smoke"} <= set(names)
    wrong += not good
    print(f"[{' OK ' if good else 'FAIL'}] {len(names)} units read from tools/run_audits.sh")
    print(f"affected: {len(cases) + 4} checks, {wrong} failed")
    return 1 if wrong else 0


def main():
    ask = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ask.add_argument("--map", action="store_true", help="build build-cover/ and record what every suite runs")
    ask.add_argument("--run", metavar="TREE", help="run the suites found, on this build")
    ask.add_argument("--jobs", type=int, default=max(1, (os.cpu_count() or 4) // 2))
    ask.add_argument("--self-test", action="store_true")
    args = ask.parse_args()
    return self_test() if args.self_test else make_map(args.jobs) if args.map else choose(args)


if __name__ == "__main__":
    sys.exit(main())
