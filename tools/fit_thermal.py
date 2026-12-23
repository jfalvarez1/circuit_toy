"""Fit one thermal RC to a junction temperature record at constant ambient.

Start at equilibrium. The first sample marks a single change in internal
power, then power must stay constant. End before the next change. Use
the signed change in dissipated watts or an independently known RTH.
"""

import argparse
import csv
import math
from pathlib import Path
from typing import NamedTuple


class ThermalFit(NamedTuple):
    tau: float
    rise: float
    rms: float
    rth: float
    cth: float


def fit(samples, *, step_w=None, rth=None):
    """Fit T(t) = initial + rise * (1 - exp(-t/tau)) to increasing sample times."""
    if (step_w is None) == (rth is None):
        raise ValueError("supply one of the power change or thermal resistance")
    if step_w is not None and (not math.isfinite(step_w) or not step_w):
        raise ValueError("the signed power change must be finite and nonzero")
    if rth is not None and (not math.isfinite(rth) or rth <= 0):
        raise ValueError("thermal resistance must be finite and positive")

    rows = list(samples)
    if len(rows) < 8:
        raise ValueError("need at least eight time and temperature samples")
    times = [t - rows[0][0] for t, _ in rows]
    temps = [temp for _, temp in rows]
    if not all(map(math.isfinite, times + temps)) or any(b <= a for a, b in zip(times, times[1:])):
        raise ValueError("provide finite readings in strictly increasing time order")
    mean = math.fsum(temps) / len(temps)
    centered = [v - mean for v in temps]

    # At each candidate tau, solve for both intercept and rise. A noisy
    # first sample or a final point short of equilibrium need not set either.
    def evaluate(log_tau):
        tau = math.exp(log_tau)
        x = [-math.expm1(-t/tau) for t in times]
        avg = math.fsum(x) / len(x)
        dx = [f - avg for f in x]
        rise = math.fsum(a*b for a, b in zip(dx, centered)) / math.fsum(a*a for a in dx)
        mse = math.fsum((y - rise*a)**2 for y, a in zip(centered, dx)) / len(dx)
        return mse, rise

    # A logarithmic search keeps the same fractional resolution for
    # a fast die and a slow package. Reject under-resolved endpoints.
    lo, hi = math.log(times[1]) - 1, math.log(times[-1]) + 1
    for _ in range(54):
        a, b = (2*lo + hi)/3, (lo + 2*hi)/3
        if evaluate(a)[0] < evaluate(b)[0]:
            hi = b
        else:
            lo = a
    tau = math.exp((lo + hi)/2)
    mse, rise = evaluate((lo + hi)/2)
    rms = math.sqrt(mse)
    if not math.isfinite(rise) or not rise or rms > .03 * abs(rise):
        raise ValueError("no clear single-exponential response within 3% RMS of the temperature change")
    if times[2] > tau or times[-1] < 2*tau:
        raise ValueError("sample more densely near the step and record at least two time constants")
    if step_w is not None:
        rth = rise / step_w
        if rth <= 0:
            raise ValueError("temperature and power change have opposite signs")
    cth = tau / rth
    if not (.01 <= rth <= 1e4 and 1e-9 <= cth <= 1e3):
        raise ValueError("fit is outside the LM741 package model range")
    return ThermalFit(tau, rise, rms, rth, cth)


def read_samples(stream, sensor_v_per_k=None):
    """Read temperatures or the voltage of a calibrated junction at fixed bias."""
    reader = csv.DictReader(stream)
    column = "junction_c" if sensor_v_per_k is None else "sensor_v"
    if not {"time_s", column}.issubset(reader.fieldnames or ()):
        raise ValueError(f"expected columns time_s and {column}")
    if sensor_v_per_k is not None and (not math.isfinite(sensor_v_per_k) or not sensor_v_per_k):
        raise ValueError("sensor slope must be finite and nonzero")
    rows = [(float(r["time_s"]), float(r[column])) for r in reader]
    if sensor_v_per_k is None:
        return rows
    # The fitted intercept absorbs the unknown absolute sensor offset.
    return [(t, (v - rows[0][1]) / sensor_v_per_k) for t, v in rows]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("csv", type=Path, help="CSV with time_s and junction_c or sensor_v columns")
    parser.add_argument("--sensor-v-per-k", type=float,
                        help="signed calibration slope for sensor_v at fixed bias (V/K)")
    group = parser.add_mutually_exclusive_group(required=True)
    group.add_argument("--step-w", type=float, help="signed change in internal power (W)")
    group.add_argument("--rth", type=float, help="known thermal resistance (K/W)")
    args = parser.parse_args()
    try:
        with args.csv.open(encoding="utf-8-sig", newline="") as f:
            samples = read_samples(f, args.sensor_v_per_k)
        result = fit(samples, step_w=args.step_w, rth=args.rth)
    except (ValueError, TypeError, ArithmeticError, OSError, csv.Error) as exc:
        parser.error(str(exc))
    print(f"Time constant {result.tau:.6g} s, fitted change {result.rise:+.6g} K, RMS error {result.rms:.4g} K")
    print(f"RTH={result.rth:.7g} CTH={result.cth:.7g}")


if __name__ == "__main__":
    main()
