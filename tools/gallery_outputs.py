"""Inspect the actual on-screen sweeps after placing the circuit library."""
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import argparse
import json
import os
import subprocess
import tempfile


def inspect(exe, name, frame):
    # At 60 fps, a step delayed by 200 ms has barely begun at frame 12.
    if name.startswith(("Governor Droop", "50BF Breaker Failure")):
        frame = max(frame, 60 if name.startswith("Governor") else 19)
    with tempfile.TemporaryDirectory() as tmp:
        state = Path(tmp) / "state.json"
        subprocess.run([exe, "--template", name, "--size", "1400x900", "--frame", str(frame),
                        "--shot", str(state.with_suffix(".bmp")), "--state-out", state,
                        "--exit", "--no-update-check"], cwd=tmp, capture_output=True,
                       env=dict(os.environ, SDL_VIDEODRIVER="dummy"), check=True, timeout=120)
        data = json.loads(state.read_text())
    scope = data["scope"]
    traces = scope["traces"]
    # CH1 is the input when there is one. A moving input alone must not pass.
    outputs = traces[1:] if len(traces) > 1 else traces
    ok = any(t["visible"] >= 2 and max(abs(t["max"]), abs(t["min"])) > 1e-6 for t in outputs)
    if name == "Op-Amp Error Sources":
        # Nulling one stage is the point of the comparison.
        ok = (len(traces) == 2 and all(t["visible"] >= 2 for t in traces) and
              abs(traces[0]["min"]) > .1 and abs(traces[1]["max"]) < .001)
    if name == "BMI: Full Instrument":
        ok = ok and len(traces) == 2 and 2.8 < traces[1]["min"] < 3.2
    ok = ok and all(t["visible"] >= 2 for t in traces)
    if name.startswith(("Governor Droop", "50BF Breaker Failure", "Active Bandpass",
                        "Parallel RLC", "CT + 50/51 Overcurrent", "AC-DC Supply")):
        ok = ok and len(traces) >= 2 and traces[1]["pixels"] >= 6 and traces[1]["visible"] > 1
    if name == "Input vs Output Capacitance":
        ok = ok and len(traces) == 3 and all(
            t["max"] >= 4.9 and t["min"] < 4.95 and t["visible"] > 1 for t in traces[1:])
    if name.startswith("Tesla Coil"):
        ok = ok and scope["triggered"] and any(
            t["min"] < -30000 and t["max"] > 30000 and t["pixels"] > 50 and
            t["visible"] == t["samples"] for t in traces)
    return dict(name=name, ok=ok, triggered=scope["triggered"], traces=traces,
                tdiv=data["time_div"], vdiv=data["volt_div"])


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("exe", type=Path)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--frame", type=int, default=12)
    parser.add_argument("--jobs", type=int, default=4)
    args = parser.parse_args()
    exe = args.exe.resolve()
    catalog = subprocess.run([exe, "--template", "\x01no-such-template\x01"],
                             capture_output=True, text=True)
    names = [s[11:].strip() for s in catalog.stderr.splitlines() if s.startswith("  ") and len(s) > 11]
    if not names or len(set(names)) != len(names):
        raise SystemExit("Expected a list of distinct template names from the app")
    with ThreadPoolExecutor(args.jobs) as pool:
        rows = list(pool.map(lambda name: inspect(exe, name, args.frame), names))
    args.output.write_text(json.dumps(rows, indent=2, allow_nan=False) + "\n")
    misses = [r["name"] for r in rows if not r["ok"]]
    print(f"{len(rows) - len(misses)} of {len(rows)} have a visible trace. Missing: {misses}")
    raise SystemExit(bool(misses))
