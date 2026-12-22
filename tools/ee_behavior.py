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
    if knob == "dc":
        # Initial energy constraints belong to the transient solve only.
        # LTspice .op already ignores UIC. Ask both engines for steady bias.
        return re.sub(r"^\.option (?:cold_start|zero_inductors|neutral_plates)\s*$", "", source, flags=re.M)
    if knob in ("temp", "ac", "tran", "noise"):
        return source
    if knob == "code":
        for bit in range(4):
            source = sweep_point(source, f"Vb{bit}", 5 if int(value) & (1 << bit) else 0)
        return source
    # A DC sweep replaces the complete pulse, including its timing fields.
    if knob[0].upper() in "IV":
        drive = rf"^({re.escape(knob)}\s+\S+\s+\S+\s+)PULSE\([^)]+\)$"
        if re.search(drive, source, re.M | re.I):
            updated, count = re.subn(drive, lambda m: m[1] + "DC " + str(value), source, flags=re.M | re.I)
            if count != 1:
                raise ValueError(f"Expected one source {knob}")
            return updated
    pattern = rf"^({re.escape(knob)}\s+\S+\s+\S+\s+(?:DC )?)\S+"
    source, count = re.subn(pattern, lambda m: m[1] + str(value), source, flags=re.M | re.I)
    if count != 1:
        raise ValueError(f"{knob}: expected one sweep target, got {count}")
    return source


def edges(t, y):
    mid = (y.min()+y.max())/2
    i = np.flatnonzero((y[:-1] < mid) & (y[1:] >= mid))
    return t[i] + (mid-y[i])*(t[i+1]-t[i])/(y[i+1]-y[i])


def edge_metric(t, first, second, metric):
    ref, out = edges(t, first), edges(t, second)
    if len(ref) < 2 or not len(out):
        raise ValueError("Insufficient clock transitions")
    if metric == "clocks":
        # Allow a downstream propagation delay and sampling skew.
        return int(np.argmin(abs(ref-out[0]))) + 1
    period = np.median(np.diff(ref))
    ref = ref[(ref > .5*t[-1]) & (ref < t[-1]-period)]
    if not len(ref):
        raise ValueError("No complete periods")
    idx = np.searchsorted(out, ref)
    if metric == "slips":
        # Every reference period on the positive XOR branch must contain
        # one rising VCO edge. Missing or extra edges count as slips.
        return int(np.abs(np.diff(idx)-1).sum() + (idx[-1] == len(out)))
    if np.any(idx >= len(out)):
        raise ValueError("Missing output transition")
    phase = 360*(out[idx]-ref)/period
    return float(np.mean(phase) if metric == "lag" else np.ptp(phase))


def measure(data, spec):
    metric, sep, nets = spec.partition(":")
    if not sep:
        nets, metric = metric, "last"
    nodes = nets.lower().split(",")
    y = data[nodes[0]]
    if metric in ("clocks", "lag", "lagspan", "slips"):
        return edge_metric(data["time"], y, data[nodes[1]], metric)
    if metric.startswith(("watts=", "effpct=")):
        # Use the actual load waveform, including clipping, and both DC rails.
        # I(V) is positive into the positive terminal of the voltage source.
        load = float(metric.split("=")[1])
        t = data["time"]
        energy = np.trapezoid(y*y/load, t)
        if metric.startswith("watts="):
            return float(energy/(t[-1]-t[0]))
        vp, ip, vn, inn = (data[n] for n in nodes[1:])
        supplied = -np.trapezoid(vp*ip + vn*inn, t)
        if not supplied > 0:
            raise ValueError("No net power from the rails")
        return float(100*energy/supplied)
    if metric in ("onmin", "onavg", "offavg"):
        # Time-weight even for LTspice's adaptive grid. Exclude switching edges.
        t, gate = data["time"], data[nodes[1]]
        active = (gate < .1*gate.max() if metric == "offavg" else gate > .9*gate.max()) & (t > .5*t[-1])
        if metric == "onmin":
            return float(y[active].min())
        dt = np.diff(t) * (active[:-1] & active[1:])
        if not dt.sum():
            raise ValueError("Missing PWM phase")
        return float(np.average((y[1:]+y[:-1])/2, weights=dt))
    if metric in ("adcmin", "adcmax", "droop", "sampleerr", "holds"):
        # Observe one microsecond into each hold phase and again near its end.
        # The optional 8-bit readout is a virtual instrument on the held node.
        t, clk = data["time"], data[nodes[1]]
        sample = edges(t, -clk)
        sample = sample[sample + 4e-6 < t[-1]]
        if not len(sample):
            raise ValueError("No complete hold interval")
        if metric == "holds":
            return len(sample)
        held = np.interp(sample+1e-6, t, y)
        if metric == "sampleerr":
            return float(np.max(abs(held - np.interp(sample, t, data[nodes[2]]))))
        if metric == "droop":
            return float(np.max(abs(held - np.interp(sample+4e-6, t, y))))
        codes = np.clip(np.floor(held*256/3.3), 0, 255)
        return int(codes.min() if metric == "adcmin" else codes.max())
    if metric == "selected":
        t, select = data["time"], data[nodes[1]]
        clocks = edges(t, y)
        release = edges(t, select)
        if not len(release):
            raise ValueError("No select release")
        selected = np.interp(clocks, t, select) < (select.min()+select.max())/2
        return int(np.count_nonzero(selected & (clocks < release[0])))
    if metric.startswith("collector="):
        rail, base = (data[n] for n in nodes[1:])
        # The supply feeds only the collector and the bias resistor.
        return float(np.max(abs(-y - (rail-base)/float(metric.split("=")[1]))))
    if metric == "bjtmean":
        # Currents are positive into each transistor, including PNP.
        vc, vb, ve, ic, ib = (data[n] for n in nodes)
        y = (vc-ve)*ic + (vb-ve)*ib
        metric = "mean"
    elif metric.startswith(("qmean=", "junction=")):
        # Emitter-follower power from the two series resistor currents.
        rb, re_ohm, *thermal = map(float, metric.partition("=")[2].split(","))
        vc, vb, ve, drive = (data[n] for n in nodes)
        ib = (drive - vb)/rb
        ic = ve/re_ohm - ib
        y = (vc-ve)*ic + (vb-ve)*ib
        if metric.startswith("junction="):
            ambient, theta = thermal
            y = ambient + theta*y
        metric = "mean"
    elif len(nodes) == 2:
        y = y - data[nodes[1]]
    if not np.isfinite(y).all():
        raise ValueError("Nonfinite " + spec)
    if metric == "last":
        return float(y[-1])
    t = data["time"]
    if metric == "railpct":
        # Time-weighted to account for LTspice's adaptive steps.
        return 100 * float(np.trapezoid((np.abs(y) >= 14.99).astype(float), t) / (t[-1]-t[0]))
    if metric == "envelope":
        start_pp = np.ptp(y[t < .2*t[-1]])
        if start_pp < 1e-12:
            raise ValueError("Envelope ratio needs a nonzero initial swing")
        return float(np.ptp(y[t > .8*t[-1]]) / start_pp)
    if metric == "edgepp":
        return float(np.ptp(y[t < 10e-9]))
    if metric == "cyclepp":
        return float(np.ptp(y[t >= t[-1]-24e-6]))
    if metric == "ripple":
        return float(np.ptp(y[t >= .95*t[-1]]))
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
    if metric in ("rise", "freq", "rc", "rise1090"):
        def crossings(level):
            i = np.flatnonzero((y[:-1] < level) & (y[1:] >= level))
            return t[i] + (level-y[i])*(t[i+1]-t[i])/(y[i+1]-y[i])
        if metric == "rise1090":
            span = np.ptp(y)
            lo, hi = (crossings(y.min() + frac*span) for frac in (.1, .9))
            if not len(lo) or not len(hi) or hi[0] < lo[0]:
                raise ValueError("Missing complete rising edge")
            return float(hi[0] - lo[0])
        if metric == "rc":
            # First complete 30%-70% release after the line has been pulled low.
            lo, hi = crossings(.99), crossings(2.31)
            widths = [hi[hi > a][0]-a for a in lo if np.any(hi > a)]
            return float(min(widths)) if widths else 0.
        settled = y[t > .2*t[-1]] if metric == "freq" else y
        times = crossings((settled.min()+settled.max())/2)
        if metric == "rise":
            return float(times[0]) if len(times) else 0.
        times = times[times > .2*t[-1]]
        return float((len(times)-1)/(times[-1]-times[0])) if len(times) > 1 and np.ptp(y) > 1e-4 else 0.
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
    """Each + starts another analysis of the same original circuit."""
    name, *specs = plan
    folder = args.output / name
    folder.mkdir()
    tests = " ".join(specs).split(" + ")
    row = dict(id=name, analysis=" + ".join(t.split()[0] for t in tests), errors={}, results=[])
    for i, test in enumerate(tests):
        dest = folder
        if len(tests) > 1:
            dest = folder / f"run-{i+1}"
            dest.mkdir()
        mode, *signals = test.split()
        run_experiment(name, mode, signals, args, dest, row, i)
    (folder/"metrics.json").write_text(json.dumps(row, indent=2, allow_nan=False))
    print(name, row["errors"] or "measured", flush=True)
    return row


def run_experiment(name, mode, signals, args, folder, row, experiment):
    src = args.decks / (name + ".cir")
    source = src.read_text(encoding="utf8")
    # A quiet tank without an excitation stays at equilibrium. Optional
    # capacitor precharge is an analysis condition on the disposable copy.
    ac_rser = None
    if signals[0].startswith("rser="):
        ac_rser = float(signals.pop(0).split("=")[1])
        if not experiment or not np.isfinite(ac_rser) or ac_rser <= 0 or "/" not in mode:
            raise ValueError("Source resistance is only for follow-up transient runs")
    if signals[0] == "cold":
        signals.pop(0)
        source = ".option zero_inductors\n.option cold_start\n" + source
    while signals[0].startswith(("without=", "pulse=", "set=", "vaf=", "slew=")):
        # A follow-up comparison requested by the exercise. Always measure
        # the original first, and only change the named test fixture here.
        if not experiment:
            raise ValueError("Measure the original before changing the setup")
        option, ref, *values = signals.pop(0).split("=")
        pattern = rf"^{re.escape(ref)} \S+ \S+ "
        if option == "set" and ref[0].upper() in "RLC" and len(values) == 1:
            source = sweep_point(source, ref, values[0])
            continue
        if option == "vaf" and not values:
            # One shared model parameter for all the bipolar devices.
            source, count = re.subn(r"^Q\S+ \S+ \S+ \S+ EM_\S+$",
                                    lambda m: m[0] + " VAF=" + ref, source, flags=re.M)
            if not count or count != len(re.findall(r"^Q", source, re.M)):
                raise ValueError("Expected only course Ebers-Moll transistors")
            continue
        if option == "slew" and len(values) == 2:
            source, count = re.subn(pattern + r"\S+ REAL_OPAMP$",
                                    lambda m: m[0] + f" ISLEW={values[0]} CCOMP={values[1]}",
                                    source, flags=re.M)
        elif option == "without" and ref.upper().startswith("C") and not values:
            source, count = re.subn(pattern + r"\S+$", "", source, flags=re.M)
        elif option == "pulse" and ref.upper().startswith("V") and len(values) == 1:
            pulse = " ".join(values[0].split(","))
            if len(pulse.split()) != 7:
                raise ValueError("Expected seven pulse parameters")
            source, count = re.subn(f"({pattern})" + r"PULSE\([^)]+\)$",
                                    lambda m: m[1] + f"PULSE({pulse})", source, flags=re.M)
        else:
            raise ValueError("Invalid comparison setup")
        if count != 1:
            raise ValueError(f"Expected one comparison target {ref}")
    if signals[0].startswith("ic="):
        _, ref, volts = signals.pop(0).split("=")
        if not re.search(r"^[VI]", source, re.M | re.I) and re.search(r"^L", source, re.M):
            source = ".option zero_inductors\n" + source
        source, count = re.subn(rf"^{re.escape(ref)} (?:\S+ ){{2}}\S+$",
                                lambda m: m[0] + " IC=" + str(float(volts)), source, flags=re.M)
        if count != 1:
            raise ValueError(f"{name}: expected an uninitialized {ref}")
    duration, steps, frequencies = 0., 16000, None
    noise = None
    knob, _, settings = mode.partition(":")
    points = [None]
    if settings:
        values = list(map(float, settings.split(",")))
        if knob.startswith("noise="):
            if len(signals) != 1:
                raise ValueError("Specify one noise output")
            noise = (signals[0], knob.split("=")[1])
            knob = "noise"
            frequencies = values
        elif knob == "ac":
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
    if steps % 40 or not 2000 <= steps <= 1000000:
        raise ValueError("Trace steps must be a multiple of 40 in 2000..1000000")
    for i, point in enumerate(points):
        setting = sweep_point(source, knob, point)
        path = folder / (name + (f"-{i}" if point is not None else "") + ".cir")
        path.write_text(setting, encoding="utf8")
        ref = folder / f"reference-{i}.cir"
        record = dict(point=point, test=experiment+1)
        for engine in ("toy", "lt"):
            try:
                if engine == "lt":
                    ref.write_text(review.direct_reference(path, nets, duration, steps=steps, ac_rser=ac_rser,
                                   frequencies=frequencies, noise=noise, temperature=point if knob == "temp" else 25),
                                   encoding="ascii")
                    data = review.ltspice(args.ltspice, ref, duration, ac=bool(frequencies and not noise))
                    if noise:
                        data[signals[0].lower()] = data["onoise"]
                elif noise:
                    p = subprocess.run([args.exe, "--netlist-noise", path, signals[0], *map(str, frequencies)],
                                       capture_output=True, check=True, text=True, timeout=60)
                    values = {float(s[1]): float(s[3]) for s in map(str.split, p.stdout.splitlines())
                              if s and s[0] == "NOISE"}
                    data = {signals[0].lower(): values}
                elif frequencies:
                    data = toy_ac(args.exe, path, frequencies)
                elif knob == "temp":
                    p = subprocess.run([args.exe, "--netlist-temp", path, str(point)],
                                       capture_output=True, check=True, text=True, timeout=60)
                    data = {n.lower(): np.array([float(v)]) for n, v in
                            re.findall(r"^\s*(\S+)\s+(\S+) V\s*$", p.stdout, re.M)}
                else:
                    data = review.toy(args.exe, path, duration, steps//40, dense=True, ac_rser=ac_rser)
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
                        if signal.startswith("gain:"):
                            if len(inputs) != 2 or np.any(abs(inputs[1]) < 1e-15):
                                raise ValueError("AC gain needs a driven reference")
                            z = inputs[0] / inputs[1]
                        elif signal.startswith("gamma:"):
                            # Thevenin source resistance equals the reference impedance.
                            z = 2 * inputs[0] / inputs[1] - 1
                        else:
                            z = inputs[0] if len(inputs) == 1 else inputs[0] - inputs[1]
                        if not np.isfinite(z).all():
                            raise ValueError("Nonfinite " + signal)
                        if signal.startswith("phase:"):
                            reading = np.angle(z, deg=True)
                        elif signal.startswith("psrr:"):
                            reading = -20*np.log10(np.abs(z))
                        else:
                            reading = np.abs(z)
                        for f, v in zip(frequencies, reading):
                            key = ("noise:" if noise else "") + signal
                            record[engine][f"{key}@{f:g}"] = float(v)
                else:
                    record[engine] = {s: measure(data, s) for s in signals}
            except Exception as exc:
                key = f"{engine}/{point}" + (f"/run-{experiment+1}" if experiment else "")
                row["errors"][key] = str(exc)[-220:]
        row["results"].append(record)


LABELS = {"C": "Verified", "L": "Partial", "X": "Blocked", "!": "Review"}


def assess(row, rule):
    """Verify the lesson bounds independently in each engine, including sweeps."""
    status, ranges = rule.split()
    errors = row["errors"]
    samples = row["results"]
    if ranges.startswith("reject,"):
        ranges = ranges.split(",", 1)[1]
        # Allow only the specific ideal-source conflict in the baseline.
        # A failed follow-up or missing tool must still fail the review.
        if not (status == "X" and set(errors) == {"lt/None", "toy/None"}
                and "paralleled" in errors["lt/None"] and "STEP FAILED" in errors["toy/None"]):
            return "!"
        samples = [s for s in samples if s["test"] != 1]
        if not samples:
            return "!"
    elif errors:
        return "!"
    expected_errors = len(errors)
    if ranges == "-":
        if status == "C":
            raise ValueError("Verified cases require a numerical target")
        return status
    for engine in ("toy", "lt"):
        values = [v for sample in samples for v in sample[engine].values()]
        for bound in ranges.split(","):
            index, low, high = bound.split(":")
            v = values[int(index)-1]
            if not float(low) <= v <= float(high):
                errors[f"{engine}/{index}"] = f"{v:g} outside [{low}, {high}]"
    return "!" if len(errors) > expected_errors else status


def report(rows, index, criteria, revision, *, examples=False):
    groups, body = {}, []
    previous = None
    for row in rows:
        name = row["id"]
        _, note = criteria[name]
        if examples:
            note = index[name]["notes"][0] + " " + note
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
        last_test = None
        for sample in row["results"]:
            if " + " in row["analysis"] and last_test != sample["test"]:
                last_test = sample["test"]
                readings.append(f"**Test {last_test}**")
            if status == "X" and sample["test"] == 1 and row["errors"]:
                readings.append("Both rejected the ideal sources")
            point = sample["point"]
            if point is not None:
                readings.append(f"**{point:g}**")
            for key, val in sample.get("toy", {}).items():
                other = sample.get("lt", {}).get(key)
                if other is not None:
                    readings.append(f"`{key}` {val:.5g} / {other:.5g}")
        if row["errors"] and status != "X":
            readings.append("See results.json")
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
        "The [companion experiments](EE_EXAMPLES.md) demonstrate alternative wiring, drive or measurements "
        "for these tables. They have their own targets and do not contribute to the counts above.", "",
        "## Reading the measurements", "",
        "Each pair gives **Circuit Toy / LTspice**. Voltages are in V, currents in A, times in s, frequency in Hz "
        "and temperature in °C. A negative supply current indicates delivery. Winding currents follow the listed "
        "terminal order. Two voltage nodes indicate subtraction. AC entries give magnitude, phase in degrees, "
        "PSRR in dB for a 1 V supply perturbation, gain as a voltage ratio, or dimensionless reflection magnitude (gamma). "
        "Noise is output spectral density in V/√Hz. Sweep settings appear in bold in test order.", "",
        "A decimal duration denotes a transient in seconds. A slash gives the integration step count "
        "(default 16,000). The measurements use the full window for mean, rms, pp, low and peak. "
        "The final half supplies avg and amp (half the range). Cycle and cyclepp use the last 24 µs. "
        "Ripple is peak-to-peak in the last 5% and edgepp covers the first 10 ns. "
        "Envelope divides peak-to-peak swing in the last fifth of the capture by that in the first fifth. "
        "Onmin is the minimum current while PWM exceeds 90% of peak in the second half. "
        "Onavg and offavg are time-weighted means in the same half above 90% and below 10% of peak drive. "
        "Qmean uses base and emitter resistances in Ω to compute mean transistor power in W. "
        "Junction adds ambient temperature to this mean power times the assumed total thermal resistance. "
        "Collector is peak current magnitude from the rail after subtracting the bias resistor current. "
        "Railpct measures the percentage of time within 10 mV of either 15 V limit. "
        "Ic and Ib are signed currents into the collector and base. Bjtmean integrates power over the whole "
        "trace using both junction currents and the collector and base voltages relative to the emitter. "
        "Watts uses mean square load voltage divided by resistance. Effpct divides this power by the "
        "net contribution of both DC rails and reports a percentage. "
        "The t prefix selects a time, rise is the first rising midpoint, rc is a 30–70% release on a "
        "3.3 V bus, rise1090 measures a 10–90% transition and freq uses midpoint crossings after the first fifth. "
        "Finite sampling can miss narrow peaks.", "",
        "Adcmin and adcmax use a virtual 8-bit readout with 3.3 V full scale on the hold capacitor. "
        "Codes use the floor of 256 times the held voltage divided by 3.3 V, limited to 0–255. "
        "Holds counts falling edges with 4 µs left to observe. Sampleerr is the largest difference between "
        "the input at each falling midpoint and the held voltage 1 µs later. Droop is the largest absolute "
        "change from 1 to 4 µs after that edge. These checks apply to a 10 µs sample period.", "",
        "Clocks counts to the rising edge nearest the first data transition. Selected counts rising clocks "
        "with chip select low before the first release. Lag and lagspan are the mean and "
        "range of phase in degrees to the next rising edge. Slips counts missing or extra edges in complete "
        "late reference periods. A short test only establishes lock during that window.", "",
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
        "A plus sign separates tests. Values are numbered in display order across all tests of one deck. "
        "A dash leaves interpretation to the reviewer. The exit code flags "
        "new measurement errors and missed bounds. Known partial and blocked examples remain visible even on a clean run.", "",
        "## Model and startup assumptions", "",
        "- LTspice uses separately translated components and [functional block models](../tools/ee_models.lib). "
        "Both engines share the teaching assumptions. Agreement cannot validate physical device parameters. "
        "Nominal temperature is 25 °C. Circuit Toy uses a linearized AC solve at each bias point.",
        "- Some experiments specify initial charge or clock phase in the prose. The multiplexer starts at address zero, "
        "the peak detector resets at 750 µs and the integrators start discharged. The SPI clock starts at "
        "25 ns as instructed, with the table’s 45 ns clock and 95 ns data periods. An eight-bit stage samples on rising "
        "edges while select is low and drives the stored bit through 10 Ω from its own rails. LTspice "
        "uses eight flip-flops with feedback to hold data while deselected. DC bias tests ignore "
        "transient cold-start constraints. The zero-input oscillator tables "
        "are flat at exact equilibrium. The Colpitts tests start with discharged capacitors and zero inductor "
        "current. We preset C1 to 1 and 10 mV in the passive tanks (zero inductor current), C1 to 1 mV in "
        "the phase-shift test and C2 to 1 mV in the Wien test. Ringing can decay even at the predicted frequency.",
        "- The microphone preamp first uses ideal voltage sources. A second run uses the same input file "
        "with `--ac-rser 50` in Circuit Toy and Rser=50 on each LTspice sine source. This assumes matched "
        "50 Ω generators. The first run remains blocked and only the second contributes numerical readings.",
        "- Follow-up comparisons use disposable copies after the baseline. The SPI clock and data, amplifier load, "
        "bias resistor, probe drive and return inductance vary only in the indicated extra tests. The plan "
        "specifies these with `pulse`, `without` and `set`. Model comparisons use `vaf` and `slew`. Cold starts constrain stored energy in Circuit Toy and "
        "use UIC in LTspice. The two solvers can differ at the first instant.",
        "- The flyback table gives a coupling magnitude of 0.98 and lists two unpolarized windings. "
        "The figure explicitly calls for opposite dots. We use signed K = −0.98 in both solvers with the "
        "listed winding current directions. The switch, snubber, duty cycle and load are unchanged. "
        "The test checks timing and energy transfer during startup. It makes no claim of galvanic isolation "
        "because both returns are ground in the table.",
        "- The active-load pair and vintage amplifier use the course’s simplified Ebers–Moll parameters. "
        "The vintage DC test uses 26.85 °C to match the stated thermal voltage. The PMOS example assumes 20 mΩ "
        "at −5 V. For the generic low-resistance motor switches we assumed 10 mΩ at 12 V. These are nominal "
        "channel resistances at low drain voltage, without a manufacturer model.",
        "- The loaded amplifier tests use a 75 Ω output. The PSRR model assumes 90 dB output rejection at noise "
        "gain two, a 10 kHz break and a 100 MHz high-frequency limit. The noise test sums uncorrelated Johnson "
        "noise from resistors. It excludes semiconductor noise and treats explicit AC injections separately.",
        "- The crystal uses the lesson calculator’s 10 MHz series resonance, 20 fF motional capacitance and "
        "5 pF holder capacitance. These imply 12.665 mH. Series loss is assumed to be 40 Ω. The thermal test "
        "uses the calculator’s 1.5 + 0.5 + 3 °C/W heat path, then increases the last term to 10 °C/W. "
        "These are steady-state estimates from each engine’s power waveform, without a transient thermal model.",
        "- The probe uses trapezoidal integration and ideal lead inductance. We disable LTspice’s automatic "
        "inductor damping for this test. The fast runs also tighten its error tolerance. LTspice can shorten "
        "steps adaptively while Circuit Toy uses the specified fixed step.",
        "- The differential pair follow-up sets forward Early voltage to 100 V on all four transistors. "
        "The op-amp comparison assumes a 200 pF compensation capacitor so 100 µA reproduces the default "
        "0.5 V/µs limit. Changing the available charging current sets the slew limit by I/C. Neither test "
        "adds a supply path or measures quiescent current. The first runs use the original models.",
        "- The real amplifier uses 1 MHz gain-bandwidth and 0.5 V/µs slew. The two wideband BJT lessons "
        "explicitly specify external capacitance only. The pump uses 50 mΩ contacts, and normalized 1 V PWM "
        "drives a 1 mΩ switch at 0.5 V. LTspice uses Gear for stiff power stages, 1 pF convergence shunts "
        "on ideal power-switch nets and 1 fF for the floating pump. Narrow switch spikes deserve separate convergence tests.",
        "- Electrical-only startup, dump and surge runs suppress generic thermal failure. The DC check also flags "
        "BJT overload in m05l11-5, m07l01, m07l04 and m23l08. Electrical results do not imply safe dissipation.",
    ]
    if examples:
        header = [
            "# Circuit Toy companion experiments", "", summary, "",
            "**These examples deliberately change the circuit or its stimulus.** Their results are separate "
            "from the [original wiring checks](EE_BEHAVIOR.md). Each entry explains the change. "
            "Paired values give Circuit Toy / LTspice in SI units. Verified applies only to the listed "
            "[experiment targets](../tools/ee_examples.txt). The examples are demonstrations, without hardware ratings.", "",
            "## Reproduce", "",
            "Choose fresh output directories. Use the same dependencies as the original wiring checks.", "",
            "```powershell",
            "node tools/ee_review.js ../EE_Review out/decks",
            "python tools/ee_examples.py out/decks out/examples",
            "python tools/ee_behavior.py out/examples --examples --exe build-static/tools/template_smoke.exe --output out/example-checks --revision " + revision,
            "./build-static/circuit-playground.exe --netlist out/examples/m16l03.cir",
            "```", "",
            "Only the last command opens a window. Change the file name to select a different experiment. "
            "Use the batch runner for the crystal, bead and filter AC tests. Each generated file starts "
            "with a change description. The other 16 files include a paused scope preview.", "",
            "The [measurement key](EE_BEHAVIOR.md#reading-the-measurements) also applies here. The crystal "
            "fixture uses a 10 MHz series resonance, 20 fF motional capacitance, 5 pF holder capacitance "
            "and an assumed 40 Ω motional resistance. The rail-current test uses independent bias sinks. "
            "The 8-bit readout is calculated from the measured hold waveform.",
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
    cli.add_argument("--examples", action="store_true", help="Use only the separate modified example suite")
    args = cli.parse_args()
    args.output = args.output.resolve()
    args.output.mkdir(parents=True)
    plans, criteria = [], {}
    plan_file = Path(__file__).with_name("ee_examples.txt" if args.examples else "ee_behavior.txt")
    for line in plan_file.read_text(encoding="utf8").splitlines():
        spec, rule, description = line.split(" | ")
        plans.append(spec.split())
        criteria[plans[-1][0]] = (rule, description)
    index = {r["id"]: r for r in json.loads((args.decks/"index.json").read_text(encoding="utf8"))}
    if any(bool(r.get("example")) != args.examples for r in index.values()):
        cli.error("The example plan and the original wiring plan cannot be interchanged")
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
    rendered = report(rows, index, criteria, args.revision, examples=args.examples)
    (args.output/"report.md").write_text(rendered, encoding="utf8")
    return int(any(r["status"] == "!" for r in rows))


if __name__ == "__main__":
    raise SystemExit(main())
