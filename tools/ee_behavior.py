"""Exercise EE Review's original table exports using two independent simulators.

Each line of ee_behavior.txt gives the deck, analysis, and observations.
Use SI units. Sweep values are explicit analysis settings on temporary copies.
See docs/EE_BEHAVIOR.md for the lesson interpretation and model limits.
"""
import argparse
import json
import os
import re
import subprocess
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import numpy as np
import ltspice_review as review


def sweep_point(source, knob, value):
    """Apply only the named independent variable. Leave the input file intact."""
    if knob in ("temp", "dc", "ac", "tran"):
        return source
    if knob == "code":
        for bit in range(4):
            source = sweep_point(source, f"Vb{bit}", 5 if int(value) & (1 << bit) else 0)
        return source
    pattern = rf"^({re.escape(knob)}\s+\S+\s+\S+\s+(?:DC )?)\S+"
    source, count = re.subn(pattern, lambda m: m[1] + str(value), source, flags=re.M | re.I)
    if count != 1:
        raise ValueError(f"{knob}: expected one sweep target, got {count}")
    return source


def measure(data, spec):
    metric, sep, nets = spec.partition(":")
    if not sep:
        nets, metric = metric, "last"
    nodes = nets.lower().split(",")
    y = data[nodes[0]]
    if len(nodes) == 2:
        y = y - data[nodes[1]]
    if not np.isfinite(y).all():
        raise ValueError("Nonfinite " + spec)
    if metric == "last":
        return float(y[-1])
    t = data["time"]
    if metric.startswith("t"):
        return float(np.interp(float(metric[1:]), t, y))
    if metric in ("mean", "rms", "avg", "cycle", "amp"):
        start = {"mean": 0, "rms": 0, "cycle": t[-1]-24e-6}.get(metric, t[-1]/2)
        mask = t >= start
        if metric == "cycle" and start > t[0]:
            y, t = np.r_[np.interp(start, t, y), y[t > start]], np.r_[start, t[t > start]]
        else:
            y, t = y[mask], t[mask]
        if metric == "amp":
            return float(np.ptp(y)/2)
        if metric == "rms":
            y = y*y
        mean = np.trapezoid(y, t) / (t[-1]-t[0])
        return float(np.sqrt(mean) if metric == "rms" else mean)
    if metric in ("pp", "low", "peak"):
        return float({"pp": np.ptp(y), "low": y.min(), "peak": y.max()}[metric])
    if metric in ("rise", "freq", "rc"):
        def crossings(level):
            i = np.flatnonzero((y[:-1] < level) & (y[1:] >= level))
            return t[i] + (level-y[i])*(t[i+1]-t[i])/(y[i+1]-y[i])
        if metric == "rc":
            # First complete 30%-70% release after the line has been pulled low.
            lo, hi = crossings(.99), crossings(2.31)
            widths = [hi[hi > a][0]-a for a in lo if np.any(hi > a)]
            return float(min(widths)) if widths else 0.
        settled = y[t > .2*t[-1]] if metric == "freq" else y
        edges = crossings((settled.min()+settled.max())/2)
        if metric == "rise":
            return float(edges[0]) if len(edges) else 0.
        edges = edges[edges > .2*t[-1]]
        return float((len(edges)-1)/(edges[-1]-edges[0])) if len(edges) > 1 and np.ptp(y) > 1e-4 else 0.
    raise ValueError(spec)


def toy_ac(exe, src, frequencies):
    p = subprocess.run([exe, "--netlist-ac", src, *map(str, frequencies)],
                       check=True, text=True, capture_output=True, timeout=60)
    result = {}
    for line in p.stdout.splitlines():
        if line.startswith("AC "):
            _, f, name, re_part, im_part = line.split()
            result.setdefault(name.lower(), {})[float(f)] = complex(float(re_part), float(im_part))
    return result


def run_case(plan, args):
    name, mode, *signals = plan
    src = args.decks / (name + ".cir")
    source = src.read_text(encoding="utf8")
    # A quiet tank without an excitation stays at equilibrium. Optional
    # capacitor precharge is an analysis condition on the disposable copy.
    if signals[0].startswith("ic="):
        _, ref, volts = signals.pop(0).split("=")
        if not re.search(r"^[VI]", source, re.M | re.I) and re.search(r"^L", source, re.M):
            source = ".option zero_inductors\n" + source
        source, count = re.subn(rf"^{re.escape(ref)} (?:\S+ ){{2}}\S+$",
                                lambda m: m[0] + " IC=" + str(float(volts)), source, flags=re.M)
        if count != 1:
            raise ValueError(f"{name}: expected an uninitialized {ref}")
    folder = args.output / name
    folder.mkdir()
    duration, steps, frequencies = 0., 16000, None
    knob, _, settings = mode.partition(":")
    points = [None]
    if settings:
        values = list(map(float, settings.split(",")))
        if knob == "ac":
            frequencies = values
        else:
            points = values
    elif mode != "dc":
        knob = "tran"
        duration = float(mode.split("/")[0])
        if "/" in mode:
            steps = int(mode.split("/")[1])
    if knob == "code":
        duration = 1e-6
    nets = sorted(set(n.lower() for s in signals for n in s.split(":")[-1].split(",")))
    row = dict(id=name, analysis=mode, errors={}, results=[])
    for i, point in enumerate(points):
        setting = sweep_point(source, knob, point)
        path = folder / (name + (f"-{i}" if point is not None else "") + ".cir")
        path.write_text(setting, encoding="utf8")
        ref = folder / f"reference-{i}.cir"
        record = dict(point=point)
        for engine in ("toy", "lt"):
            try:
                if engine == "lt":
                    ref.write_text(review.direct_reference(path, nets, duration, steps=steps,
                                   frequencies=frequencies, temperature=point if knob == "temp" else 25),
                                   encoding="ascii")
                    data = review.ltspice(args.ltspice, ref, duration, ac=bool(frequencies))
                elif frequencies:
                    data = toy_ac(args.exe, path, frequencies)
                elif knob == "temp":
                    p = subprocess.run([args.exe, "--netlist-temp", path, str(point)],
                                       capture_output=True, check=True, text=True, timeout=60)
                    data = {n.lower(): np.array([float(v)]) for n, v in
                            re.findall(r"^\s*(\S+)\s+(\S+) V\s*$", p.stdout, re.M)}
                else:
                    data = review.toy(args.exe, path, duration, steps//40, dense=True)
                if frequencies:
                    record[engine] = {}
                    for signal in signals:
                        inputs = []
                        for n in signal.lower().split(":")[-1].split(","):
                            if engine == "lt":
                                x = np.interp(frequencies, data["frequency"].real, data[n])
                            else:
                                x = np.array([data[n][f] for f in frequencies])
                            inputs.append(x)
                        if signal.startswith("gamma:"):
                            # Thevenin source resistance equals the reference impedance.
                            z = 2 * inputs[0] / inputs[1] - 1
                        else:
                            z = inputs[0] if len(inputs) == 1 else inputs[0] - inputs[1]
                        if not np.isfinite(z).all():
                            raise ValueError("Nonfinite " + signal)
                        for f, v in zip(frequencies, z):
                            record[engine][f"{signal}@{f:g}"] = float(abs(v))
                else:
                    record[engine] = {s: measure(data, s) for s in signals}
            except Exception as exc:
                row["errors"][f"{engine}/{point}"] = str(exc)[-220:]
        row["results"].append(record)
    (folder/"metrics.json").write_text(json.dumps(row, indent=2, allow_nan=False))
    print(name, row["errors"] or "measured", flush=True)
    return row


LABELS = {"C": "Verified", "L": "Partial", "X": "Blocked", "!": "Review"}


def assess(row, rule):
    """Verify the lesson bounds independently in each engine, including sweeps."""
    status, ranges = rule.split()
    errors = row["errors"]
    if errors:
        # A timeout, parse error or missing executable must never count as
        # evidence of a source conflict, even on a known invalid circuit.
        if (status == "X" and "paralleled" in errors.get("lt/None", "")
                and "STEP FAILED" in errors.get("toy/None", "")):
            return status
        return "!"
    if ranges == "-":
        if status == "C":
            raise ValueError("Verified cases require a numerical target")
        return status
    for engine in ("toy", "lt"):
        values = [v for sample in row["results"] for v in sample[engine].values()]
        for bound in ranges.split(","):
            index, low, high = bound.split(":")
            v = values[int(index)-1]
            if not float(low) <= v <= float(high):
                errors[f"{engine}/{index}"] = f"{v:g} outside [{low}, {high}]"
    return "!" if errors else status


def report(rows, index, criteria, revision):
    groups, body = {}, []
    previous = None
    for row in rows:
        name = row["id"]
        _, note = criteria[name]
        status = row["status"]
        source = index[name]["source"]
        table = index[name]["tableId"]
        # Report the less successful variant when one table has two experiments.
        if table not in groups or "CLX!".index(status) > "CLX!".index(groups[table]):
            groups[table] = status
        if name[:3] != previous:
            previous = name[:3]
            body.extend(["", "## Module " + previous[1:], "",
                         "| Experiment | Result | Test and interpretation | Measurements |",
                         "| --- | --- | --- | --- |"])
        readings = []
        for sample in row["results"]:
            point = sample["point"]
            if point is not None:
                readings.append(f"**{point:g}**")
            for key, val in sample.get("toy", {}).items():
                other = sample.get("lt", {}).get(key)
                if other is not None:
                    readings.append(f"`{key}` {val:.5g} / {other:.5g}")
        if row["errors"]:
            readings.append("Both rejected" if status == "X" else "See results.json")
        link = f"https://github.com/jfalvarez1/EE_Review/blob/{revision}/{source}"
        body.append(f"| [{name}]({link})<br>`{row['analysis']}` | {LABELS[status]} | {note} | "
                    + "<br>".join(readings) + " |")

    counts = ", ".join(f"{list(groups.values()).count(k)} {v.lower()}"
                       for k, v in LABELS.items() if k in groups.values())
    both = sum(all("toy" in s and "lt" in s for s in r["results"]) for r in rows)
    readings = sum(len(s.get("toy", {}).keys() & s.get("lt", {}).keys())
                   for r in rows for s in r["results"])
    summary = (f"{len(groups)} tables, {counts}. Both engines returned measurements for {both} of "
               f"{len(rows)} experiments, with {readings} paired observations.")
    exceptions = []
    for status in ("!", "X", "L"):
        links = [f"[{key}](#module-{key[1:3]})" for key, result in groups.items() if result == status]
        if links:
            exceptions.append(f"- **{LABELS[status]}** " + ", ".join(links))
    header = [
        "# EE Review circuit behavior", "", summary, "",
        f"Course revision [`{revision[:10]}`](https://github.com/jfalvarez1/EE_Review/tree/{revision}). "
        "Each link opens the lesson. Two tables have separate AC and transient drives. "
        "The table count uses the weaker result across variants.", "",
        "Verified means both engines met the listed lesson objective within the numerical bands in "
        "[the plan](../tools/ee_behavior.txt). Partial means an observation is useful but a model, "
        "stimulus or quantitative discrepancy limits the conclusion. Blocked means the circuit failed "
        "to demonstrate the intended behavior. Review means an unexpected error or a missed bound. "
        "This checks representative exercises, without certifying every variation, device rating or hardware design.", "",
        "## Tables needing attention", "", *exceptions, "",
        "## Reading the measurements", "",
        "Each pair gives **Circuit Toy / LTspice**. Values are volts except source currents in amperes, "
        "times in seconds, frequency in hertz, reflection magnitude (gamma) and the thermal analogue in °C. "
        "Comma-separated nodes indicate subtraction. AC entries are magnitudes at the indicated frequency. "
        "Sweep settings appear in bold in test order. A negative supply current means the source delivers current.", "",
        "A decimal duration denotes a transient in seconds. A slash gives the integration step count "
        "(default 16,000). The measurements use the full window for mean, rms, pp, low and peak. "
        "The final half supplies avg and amp (half the range). Cycle uses the last 24 µs. "
        "The t prefix selects a time, rise is the first rising midpoint, rc is a 30–70% release on a "
        "3.3 V bus, and freq uses midpoint crossings after the first fifth. Finite sampling can miss narrow peaks.", "",
        "## Reproduce", "",
        "From a Circuit Toy checkout with a built template_smoke runner, Node, Python, NumPy 2 and LTspice "
        "installed, choose two unused output directories.", "",
        "```powershell",
        "node tools/ee_review.js ../EE_Review out/decks",
        "python tools/ee_behavior.py out/decks --exe build-static/tools/template_smoke.exe --output out/measurements --revision " + revision,
        "```", "",
        "Use `--ltspice PATH` to override the executable or `--only m05l09 m24l01` to repeat selected tests. "
        "The runner creates circuit copies, LTspice inputs, raw results, metrics, results.json and report.md "
        "under the output directory. Course files are read only. The plan gives a deck, analysis, probes, result class "
        "(C verified, L partial, X blocked) and inclusive bounds as one-based measurement index, low, high. "
        "Values are numbered in display order. A dash leaves interpretation to the reviewer. The exit code flags "
        "new measurement errors and missed bounds. Known partial and blocked examples remain visible even on a clean run.", "",
        "## Model and startup assumptions", "",
        "- LTspice uses separately translated components and [functional block models](../tools/ee_models.lib). "
        "Both engines share the teaching assumptions. Agreement cannot validate physical device parameters. "
        "Nominal temperature is 25 °C. Circuit Toy uses a linearized AC solve at each bias point.",
        "- Some experiments specify initial charge or clock phase in the prose. The multiplexer starts at address zero, "
        "the peak detector resets at 750 µs and the integrators start discharged. The zero-input oscillator tables "
        "are flat at exact equilibrium. To measure their response we preset C2 to 2 V in the Colpitts tests, "
        "C1 to 1 and 10 mV in the passive tanks (zero inductor current), C1 to 1 mV in the phase-shift test "
        "and C2 to 1 mV in the Wien test. These are startup experiments, not evidence of spontaneous oscillation.",
        "- The real amplifier uses 1 MHz gain-bandwidth and 0.5 V/µs slew. The two wideband BJT lessons "
        "explicitly specify external capacitance only. The pump uses 50 mΩ contacts, and normalized 1 V PWM "
        "drives a 1 mΩ switch at 0.5 V. LTspice uses Gear for stiff power stages, 1 pF convergence shunts "
        "on ideal power-switch nets and 1 fF for the floating pump. Narrow switch spikes deserve separate convergence tests.",
        "- Electrical-only startup, dump and surge runs suppress generic thermal failure. The DC check also flags "
        "BJT overload in m05l11-5, m07l01, m07l04 and m23l08. Electrical results do not imply safe dissipation.",
    ]
    print(summary)
    return "\n".join(header + body) + "\n"


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("decks", type=Path)
    cli.add_argument("--exe", type=Path, required=True)
    cli.add_argument("--ltspice", type=Path, default=Path(os.environ.get("LOCALAPPDATA", "")) /
                     "Programs/ADI/LTspice/LTspice.exe")
    cli.add_argument("--revision", default="main", help="EE Review revision for lesson links")
    cli.add_argument("--output", type=Path, required=True)
    cli.add_argument("--jobs", type=int, default=3)
    cli.add_argument("--only", nargs="+")
    args = cli.parse_args()
    args.output = args.output.resolve()
    args.output.mkdir(parents=True)
    plans, criteria = [], {}
    for line in Path(__file__).with_suffix(".txt").read_text(encoding="utf8").splitlines():
        spec, rule, description = line.split(" | ")
        plans.append(spec.split())
        criteria[plans[-1][0]] = (rule, description)
    index = {r["id"]: r for r in json.loads((args.decks/"index.json").read_text(encoding="utf8"))}
    ids = set(index)
    if {p[0] for p in plans} != ids or len(plans) != len(ids):
        cli.error("Mismatch between course export and measurement plan")
    if args.only:
        if set(args.only)-ids:
            cli.error("Unknown deck")
        plans = [p for p in plans if p[0] in args.only]
    with ThreadPoolExecutor(args.jobs) as pool:
        rows = list(pool.map(lambda plan: run_case(plan, args), plans))
    for row in rows:
        row["status"] = assess(row, criteria[row["id"]][0])
        if row["status"] == "!":
            print("Review", row["id"], row["errors"])
    (args.output/"results.json").write_text(json.dumps(rows, indent=2, allow_nan=False))
    (args.output/"report.md").write_text(report(rows, index, criteria, args.revision), encoding="utf8")
    return int(any(r["status"] == "!" for r in rows))


if __name__ == "__main__":
    raise SystemExit(main())
