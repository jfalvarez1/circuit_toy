#!/usr/bin/env python3
"""Run an external index.json SPICE corpus through template_smoke --netlist-solve.

Records every diagnostic and exit code. --self-test checks the classifier without
requiring the external course; cli_smoke.py includes those checks in the battery.
"""
import argparse
import cmath
from collections import Counter
import json
import math
import os
from pathlib import Path
import re
import subprocess
import tempfile

# The input drives Q2 and Q5 through their base resistances alone, so both
# exceed their package rating for as long as the supplies are on.
TWO_STAGE = (
    "VCC vcc 0 DC 15\nVEE 0 vee DC 15\nVINP inp 0 AC 1m\n"
    "Q1 c1 inm e12 2N3904\nQ2 s2out inp e12 2N3904\n"
    "Q3 c1 c1 vcc 2N3906\nQ4 s2out c1 vcc 2N3906\nITAIL1 e12 vee DC 100u\n"
    "Q5 s3in s2out vee 2N3904\nR5 vcc s3in 10k\nCC s2out s3in 30p\n"
    "Q6 vcc s3in out 2N3904\nQ7 vee s3in out 2N3906\n"
    "RLOAD out 0 10k\nRF inm out 10k\nRI inp inm 10k\n")


def classify(output, returncode):
    skipped = re.search(r"skipped (\d+) lines?\b", output)
    match = re.search(r"residual \(A\*x - b[^\n]*?: (\S+) A", output)
    try:
        residual = float(match[1]) if match else None
    except ValueError:
        residual = None
    if "NO OPERATING POINT" in output or "placed nothing" in output:
        status = "refused"
    elif "CONVERGED BUT NOT FINITE" in output:
        status = "nonfinite"
    elif "IMPLAUSIBLE" in output:
        status = "implausible"
    elif "NOT A SOLUTION" in output or (residual is not None and
                                       (not math.isfinite(residual) or residual > 1e-6)):
        status = "not_solution"
    elif "KCL VIOLATED" in output:
        status = "kcl_violation"
    elif returncode != 0 or residual is None:
        status = "error"
    else:
        status = "solution"
    return dict(status=status, skipped=int(skipped[1]) if skipped else 0,
                residual=residual if residual is not None and math.isfinite(residual) else None,
                returncode=returncode)


def dc_flags(row, gaps):
    """Reasons to keep this run out of the complete DC results."""
    flags = []
    if row["status"] != "solution":
        flags.append(row["status"])
    if row["skipped"]:
        flags.append("skipped")
    if gaps:
        flags.append("export_gap")
    if "flattened " in row["output"]:
        flags.append("flattened")
    if "FLOATING" in row["output"]:
        flags.append("floating")
    if row["status"] == "solution" and "Newton: met its step tolerance" not in row["output"]:
        flags.append("newton_unconfirmed")
    return flags


def self_test():
    residual = "  residual (A*x - b at the solver's own final iterate): 2e-12 A\n"
    cases = [
        (residual, 0, "solution", 0),
        ("placed 3 parts; skipped 1 line\n" + residual, 0, "solution", 1),
        ("placed 3 parts; skipped 12 lines\n" + residual, 0, "solution", 12),
        (residual + "NOT A SOLUTION\n", 0, "not_solution", 0),
        (residual.replace("2e-12", "0.001"), 0, "not_solution", 0),
        (residual.replace("2e-12", "nan"), 0, "not_solution", 0),
        (residual + "IMPLAUSIBLE - source carries 2.7e5 A", 1, "implausible", 0),
        (residual + "KCL VIOLATED at out", 1, "kcl_violation", 0),
        (residual + "CONVERGED BUT NOT FINITE", 1, "nonfinite", 0),
        ("NO OPERATING POINT", 1, "refused", 0),
        ("placed nothing (cannot open file)", 1, "refused", 0),
        (residual, 1, "error", 0),
        ("", 0, "error", 0),
    ]
    failures = 0
    for output, code, status, skipped in cases:
        got = classify(output, code)
        if (got["status"], got["skipped"]) != (status, skipped):
            print(f"FAIL spice classifier: expected {status}/{skipped}, got {got}")
            failures += 1
    good = "Newton: met its step tolerance"
    warnings = [(good, [], []), (good + " FLOATING", [], ["floating"]),
                (good + " flattened 1 source", [], ["flattened"]),
                ("Newton: ran out of iterations", [], ["newton_unconfirmed"]),
                (good, ["omitted clamp"], ["export_gap"])]
    for output, gaps, expected in warnings:
        row = dict(classify(residual, 0), output=output)
        if dc_flags(row, gaps) != expected:
            print(f"FAIL DC review flags for {output!r}, {gaps}")
            failures += 1
    print(f"spice classifier: {len(cases) + len(warnings)} checks, {failures} failures")
    return failures


# A run in the checks below that takes this long (s) hangs. The slowest one needs 12 s on an idle computer, 18 s in
# the build that tools/affected.py records with, and several times that beside ten others: it is not there to be quick.
HANGS = 300


def analysis_tests(exe, path):
    """Self-contained numerical checks using the Circuit Toy CLI."""
    failures, checks = 0, 0

    def run(source, analysis, *args):
        path.write_text(source, encoding="utf8")
        p = subprocess.run([str(Path(exe).resolve()), "--netlist-" + analysis, str(path), *args],
                           cwd=path.parent, capture_output=True, text=True, timeout=HANGS)
        if p.returncode:
            print(p.stdout[-250:], p.stderr[-250:])
            return ""
        return p.stdout

    def check(name, ok):
        nonlocal failures, checks
        checks += 1
        if not ok:
            failures += 1
            print("FAIL analysis", name)

    def volts(output, name):
        v = re.search(r"^\s+" + name + r"\s+(\S+) V", output, re.M)
        return float(v[1]) if v else math.nan

    def ac(output):
        v = re.search(r"^AC \S+ out (\S+) (\S+)", output, re.M)
        return complex(float(v[1]), float(v[2])) if v else complex(math.nan)

    corner = str(1/(2*math.pi*1e-3))
    rc = run("V1 in 0 AC 1\nR1 in out 1k\nC1 out 0 1u\n", "ac", corner)
    check("RC complex response", abs(ac(rc) - complex(.5, -.5)) < 1e-5)
    pulse = "V1 in 0 PULSE(0 5 0 1n 1n 1m 2m) AC 2\nR1 in out 1k\nC1 out 0 1u\n"
    check("pulse AC magnitude", abs(ac(run(pulse, "ac", corner)) - complex(1, -1)) < 1e-5)
    sensor = ("Vs inp 0 DC 25m SIN(25m 25m 10) AC 1\n"
              "E1 mid 0 inp 0 10\nE2 out 0 mid 0 8.192\n")
    check("sensor DC bias", abs(volts(run(sensor, "solve"), "out") - 2.048) < 1e-5)
    check("independent sine AC drive", abs(ac(run(sensor, "ac", "10")) - 81.92) < 1e-5)
    for suffix, magnitude in (("", .025), (" AC 0", 0), (" AC 2m", 2)):
        current = "I1 0 out DC 2m SIN(2m 25u 10)" + suffix + "\nR1 out 0 1k\n"
        check("sine current drive" + suffix, abs(ac(run(current, "ac", "10")) - magnitude) < 1e-6)
    quiet = "V1 out 0 SIN(0 3 1k) AC 0\nR1 out 0 1k\n"
    check("explicit zero AC drive", abs(ac(run(quiet, "ac", "10"))) < 1e-9)
    crystal = ("V1 in 0 AC 1\nX1 in out CRYSTAL 40 12.665147955m 20f 5p\nR1 out 0 1k\n")
    # A reverse-biased varactor tunes the pole of an RC low-pass.
    for bias, cap in [(0, 50e-12), (2.25, 25e-12), (6, 50e-12/3)]:
        tank = (f"V1 in 0 DC {bias} AC 1\nR1 in out 1k\nD1 0 out VARACTOR\n")
        f = 1/(2*math.pi*1000*cap)
        check(f"varactor corner at {bias} V", abs(ac(run(tank, "ac", str(f))) - complex(.5, -.5)) < 1e-5)
    # At series resonance the motional arm reduces to 40 ohms. Cp is in parallel.
    admittance = 1/40 + 2j*math.pi*1e7*5e-12
    observed = ac(run(crystal, "ac", "1e7"))
    check("crystal series resonance", abs(observed - 1000/(1000+1/admittance)) < 1e-6)
    amplifier = ("V1 in 0 AC 1\nX1 in out out REAL_OPAMP 100k 0.05\n")
    check("configurable gain bandwidth", .70 < abs(ac(run(amplifier, "ac", "100000"))) < .72)
    check("sink without DC return", "no DC return" in
          run("C1 out 0 10u\nI1 out 0 PULSE(0 100m 0 1n 1n 1m 2m)\n", "solve"))
    disconnected = "V1 in 0 AC 1\nC1 in 0 1u\nL1 filt out 1u\nR2 filt out 120\nR1 out 0 10\n"
    check("disconnected filter", "no signal source" in run(disconnected, "solve"))
    check("drive after passives", "no signal source" not in
          run("L1 IN out 1u\nR1 out 0 10\nV1 in 0 AC 1\n", "solve"))
    density = run(pulse, "noise", "out", corner)
    # At its RC corner a resistor contributes half the open-circuit noise power.
    n = re.search(r"^NOISE \S+ out (\S+)", density, re.M)
    check("filtered Johnson noise", n and math.isclose(float(n[1]),
          math.sqrt(2*1.380649e-23*298.15*1000), rel_tol=1e-5))
    # Passive one-port equilibrium noise must follow Re(Z) even when
    # series and parallel losses contribute at different frequencies.
    for hz in (1e3, 1e6):
        w = 2*math.pi*hz
        zc = 1/(1/200 + 1/(.05+1j*(w*2e-9-1/(w*1e-6))))
        for part, z in [("C1 out 0 1u ESR=.05 ESL=2n RPAR=200", zc),
                        ("C1 out 0 1u RLOSS=5 FLOSS=10k", 1/(1j*w*1e-6)+5/(1+1j*hz/1e4)),
                        ("L1 out 0 10u DCR=.43 RCORE=20", .43+1/(.05+1/(1j*w*10e-6))),
                        ("L1 out 0 10u DCR=.43 ISAT=1.5", .43+1j*w*10e-6)]:
            noise = run(part + "\n", "noise", "out", str(hz))
            n = re.search(r"^NOISE \S+ out (\S+)", noise, re.M)
            check(f"loss noise {part[:2]} at {hz}", n and math.isclose(float(n[1]),
                  math.sqrt(4*1.380649e-23*298.15*z.real), rel_tol=1e-6))
    follower = ("V1 in 0 AC 1\nX1 in fb out REAL_OPAMP\nR1 out fb 9k\n"
                "R2 fb 0 1k\nC1 out 0 100p\n")
    check("capacitive load beyond the amplifier pole",
          .002 < abs(ac(run(follower, "ac", "1e8"))) < .0022)
    high_side = "V1 in 0 DC 12\nV2 g 0 DC 7\nM1 out g in PMOS_20M\nR1 out 0 5.98\n"
    check("power PMOS load", 11.955 < volts(run(high_side, "solve"), "out") < 11.965)
    # Near pinch-off the high-potential terminal sees almost only the
    # overlap capacitance (0.1 pF here), even with the channel reversed.
    for pins in ("d g 0", "0 g d"):
        fet = ("Vg g 0 DC 1.7 AC 1\nVd d 0 DC .9999\n"
               f"M1 {pins} NMOS W=1m L=1u VTO=.7 KP=110u LAMBDA=.04\n")
        current = re.search(r"^AC \S+ i\(Vd\) \S+ (\S+)", run(fet, "ac", "1e6"), re.M)
        check("pinch-off capacitance " + pins, current and
              .099e-12 < float(current[1])/(2*math.pi*1e6) < .102e-12)
    # Recover input, output and reverse transfer capacitances from
    # the quadrature currents with the other port AC grounded.
    def fet_caps(model, polarity, bias=25):
        def currents(gate, drain):
            deck = (f"Vg g 0 DC 0 AC {gate}\nVd d 0 DC {polarity * bias} AC {drain}\n"
                    f"M1 d g 0 {model}\n")
            raw = run(deck, "ac", "1e6")
            return {k: float(i) * 1e12 / (2 * math.pi * 1e6) for k, i in
                    re.findall(r"^AC \S+ i\(V([gd])\) \S+ (\S+)", raw, re.M)}
        g, d = currents(1, 0), currents(0, 1)
        return (-g.get("g", math.nan), -d.get("d", math.nan),
                g.get("d", math.nan), d.get("g", math.nan))

    for model, sign, ci, co, cr in [
            ("2N7000", 1, 20, 11, 4), ("2N7002", 1, 20, 11, 4), ("BS250", -1, 15, 10, 3),
            ("IRF540N", 1, 1960, 250, 40), ("IRLZ44N", 1, 1700, 400, 150),
            ("IRF9540N", -1, 1300, 400, 240), ("NMOS CGS=12p CGD=2p CDS=5p", 1, 14, 7, 2),
            ("IRF540N CDS=0 CGS=0 CGD=0", 1, 0, 0, 0)]:
        check(f"terminal capacitance {model}", all(abs(a - b) < .001 for a, b in
              zip(fet_caps(model, sign), (ci, co, cr, cr))))

    # Sample the low-bias end of Fig. 5, then check the fitted channel
    # at the data sheet's drain current, including the sign of Vds.
    for part, sign, coss, crss, conditions in [
            ("IRF540N", 1, 1750, 780, [(10, 16, 44)]),
            ("IRLZ44N", 1, 1600, 730, [(4, 21, 35), (5, 25, 25), (10, 25, 22)]),
            ("IRF9540N", -1, 2200, 1550, [(10, 11, 117)])]:
        _, co, cr, rev = fet_caps(part, sign, 1)
        check(f"{part} low-bias capacitances", abs(co-coss) < .1 and abs(cr-crss) < .1 and abs(rev-cr) < .01)
        _, co, cr, _ = fet_caps(part + " CGS=10p CGD=2p CDS=5p", sign, 1)
        check(f"{part} replace fitted curves", abs(co-7) < .001 and abs(cr-2) < .001)
        for gate, amps, limit in conditions:
            dc = (f"I1 0 d {sign*amps}\nVg g 0 {sign*gate}\nM1 d g 0 {part}\n")
            result = run(dc, "solve")
            milliohm = sign * 1000 * volts(result, "d") / amps
            check(f"{part} at {gate} V and {amps} A", "NOT A SOLUTION" not in result and
                  .75 * limit < milliohm <= limit)
        hot = sign * 1000 * volts(run(dc, "temp", "125"), "d") / amps
        check(f"{part} hot resistance", 1.4 * milliohm < hot < 2.4 * milliohm)

    for temp in ("-40", "25", "125"):
        for sign, typ in [(1, "NMOS"), (-1, "PMOS")]:
            deck = (f"Vg g 0 {sign * 1.2}\nVs rail 0 {sign * 12}\nR1 rail d 1k\n"
                    f"M1 d g 0 {typ} W=10u L=1u VTO=.7 KP=110u LAMBDA=0\n")
            mobility = (298.15 / (float(temp) + 273.15)) ** 1.5
            overdrive = .5 + .002 * (float(temp) - 25)
            vd = 12 - 1e3 * .5 * 110e-6 * 10 * mobility * overdrive**2
            check(f"{typ} saturation at {temp} C", abs(volts(run(deck, "temp", temp), "d") - sign*vd) < 1e-4)
    check("open inductor diagnostic", "open end of L1 at free" in
          run("V1 in 0 DC 5\nR1 in n 10\nL1 n free 10u\n", "solve"))
    stage = "V1 vdd 0 DC 3.3\nV2 in 0 DC .1\nX1 in out out REAL_OPAMP\n"
    check("unused op-amp rail", "unused rail vdd" in run(stage, "solve"))
    check("connected op-amp rail", "unused rail" not in run(stage + "R1 VDD 0 1k\n", "solve"))
    check("choke shunt diagnostic", "ohm) across L1" in
          run("V1 in 0 DC 5\nL1 in out 10u\nR1 out IN 20m\nR2 out 0 5\n", "solve"))
    check("parallel source diagnostic", "parallel voltage sources" in
          run("V1 in 0 DC 0\nV2 0 IN AC 1\nR1 in 0 1k\n", "solve"))
    bridge = ("V1 0 vdd DC -5\nV2 0 vss DC 5\nV3 gate 0 DC 5\n"
              "M2 sw gate VSS NMOS\nR1 sw 0 1k\n")
    check("reversed high-side PMOS", "drain on upper rail" in
          run(bridge + "M1 VDD gate SW PMOS\n", "solve"))
    check("expanded PMOS diagnostic retains name", "PMOS Mtop: drain on upper rail" in
          run(bridge + "Mtop VDD gate SW POWER_PMOS\n", "solve"))
    check("conventional high-side PMOS", "drain on upper rail" not in
          run(bridge + "M1 SW gate vdd PMOS\n", "solve"))
    check("single reverse protection PMOS", "drain on upper rail" not in
          run("V1 in 0 DC 5\nM1 in 0 out PMOS\nR1 out 0 1k\n", "solve"))
    rl = run("I1 0 out AC 1m\nR1 out 0 1k\nL1 out 0 1\n", "ac", corner)
    check("AC current and parallel RL", abs(ac(rl) - complex(.5, .5)) < 1e-5)
    # The reverse-biased collector junction has less than its zero-bias Cjc.
    # Exercise the high-frequency response of a biased common-emitter stage.
    # The nodal equations at 1.372 mA give 0.250 V, or 0.155 V at zero-bias Cjc.
    ce = ("V1 rail 0 DC 12\nV2 in 0 AC 10m\nR1 rail b 47k\nR2 b 0 10k\n"
          "R3 rail c 4.7k\nR4 e 0 1k\nC1 e 0 100u\nC2 in b 1u\nC3 c out 1u\n"
          "R5 out 0 10k\nQ1 c b e 2N3904\n")
    check("junction capacitance at reverse bias", abs(abs(ac(run(ce, "ac", "1e8"))) - .25) < .003)
    bias = ("V1 vcc 0 DC 12\nI1 0 base DC 10u\nR1 vcc col 4.7k\n"
            "Q1 col base 0 2N3904\n")
    cold, room, hot = [volts(run(bias, "temp", t), "base") for t in ("-40", "25", "125")]
    check("BJT base temperature slope", .77 < cold < .8 and .66 < room < .70 and .49 < hot < .52)
    check("BJT limiter completes", bool(run("V1 b 0 DC .8\nV2 c 0 DC 5\nQ1 c b 0 2N3904\n", "solve")))
    reverse = ("V1 in 0 DC 12\nM1 in g out PMOS W=10m L=1u LAMBDA=.04 VTO=.7 KP=110u\n"
               "R1 g 0 10k\nD1 g out ZENER BV=5.1 RZ=7\nR2 out 0 12\n")
    check("reverse channel", 11.78 < volts(run(reverse, "solve"), "out") < 11.83)
    check("reverse blocking", abs(volts(run(reverse.replace("DC 12", "DC -12"), "solve"), "out")) < .01)
    sw = "V1 in 0 DC 12\nV2 en 0 DC 1\nX1 in out en LOGIC_POWER_SWITCH\nR1 out 0 5\n"
    check("normalized PWM", 11.99 < volts(run(sw, "solve"), "out") <= 12)
    amp = ("X1 in fb out REAL_OPAMP\nV1 in 0 DC -5\nR1 fb 0 10k\n"
           "R2 out fb 90k\nR3 out 0 10k\n")
    dc = run(amp, "solve")
    limit = 13.5 / (1 + 75 * (1/10000 + 1/100000))
    check("rail-limited feedback", abs(volts(dc, "fb") + limit/10) < .0001 and
          abs(volts(dc, "out") + limit) < .0001)
    for sign in (1, -1):
        loaded = f"V1 in 0 {sign}\nX1 in 0 out REAL_OPAMP ROUT=100\nR1 out 0 900\n"
        check(f"loaded op amp rail {sign}", abs(volts(run(loaded, "solve"), "out") - sign*12.15) < .0001)

    def trace(source, duration, count, signal, *options):
        output = run(source, "trace-dense", duration, count, *options)
        if "time (s)" not in output:
            return [math.nan]
        lines = output.split("time (s)")[1].split("\n\n")[0].splitlines()
        col = lines[0].split().index(signal) + 1
        return [float(s.split()[col]) for s in lines[1:] if s.strip()]

    # A voltage step in one fixed time interval exposes freezing C at
    # the previous bias. After settling the integrated source current
    # must equal the full change of charge, including a zero crossing.
    for mode, q in [("", 4*math.log(3)),
                    (" BIAS=SMOOTH", .8 + 3.6*math.sqrt(.8)*math.atan(2/math.sqrt(.8)))]:
        for loss in ("", " ESR=50m ESL=10n", " RLOSS=2 FLOSS=10k ESR=.1 ESL=10n"):
            # With losses the current fades over steps of mixed weight, so give
            # every step the same one and the sum is exact again.
            rule = ".option trapezoidal\n" if loss else ""
            cap = (rule + ".option fixed_step\nVs out 0 PWL(0 -4 100u -4 101u 4 1m 4)\n"
                   f"C1 out 0 1u VHALF=2{mode}{loss}\n")
            amps = trace(cap, ".002", "50", "i(Vs)")
            check("ceramic charge" + mode + loss,
                  len(amps) == 2000 and abs(-sum(amps) - q) < 1e-5)
        # The DC-bias parameter refers to the differential value at bias.
        biased = ("V1 rail 0 DC 2 AC 1\nR1 rail out 1k\n"
                  f"C1 out 0 2u VHALF=2{mode}\n")
        check("half capacitance" + mode, abs(ac(run(biased, "ac", corner)) - (.5-.5j)) < 1e-6)
    for hz in (1e5, 2e6, 10e6):
        w = 2*math.pi*hz
        z = .004 + 1j*(w*.7e-9 - 1/(w*8.2e-6))
        filt = "V1 in 0 AC 1\nC1 in out 8.2u ESR=4m ESL=.7n RPAR=200\nR1 out 0 1\n"
        y = 1/z + .005
        check(f"series resonance {hz}", abs(ac(run(filt, "ac", str(hz))) - y/(1+y)) < 1e-7)
    for bias, relative in [(0, 1), (1.5, .7), (-1.5, .7), (3, .4)]:
        coil = f"I1 0 out DC {bias} AC 1\nL1 out 0 10u DCR=430m ISAT=1.5\n"
        expected = .43 + 1j*2*math.pi*relative
        check(f"incremental L at {bias} A", abs(ac(run(coil, "ac", "100000")) - expected) < 1e-6)
    for amps, relative in [(0, 1), (5.8, .9), (9.5, .8), (13.4, .7)]:
        coil = f"I1 0 out DC {amps} AC 1\nL1 out 0 XAL1080-103\n"
        z = ac(run(coil, "ac", "100000"))
        check(f"XAL1080 biased winding {amps}", abs(z.real-.0107) < 1e-6
              and abs(z.imag/(2*math.pi)-relative) < .01)
    soft = "V1 in 0 DC 5.8 AC 1\nR1 in out 1k\nC1 out 0 X5R_soft\n"
    # The 100 Mohm leakage resistor draws DC through the 1 kohm feed.
    bias = 5.8/(1+1000/1e8)
    incremental = 8.2e-6 * (.1+.9/(1+(bias/5.8)**2/.8))
    for hz in (1/(2*math.pi*.0041), 1e3, 1e5, 1e6):
        w = 2*math.pi*hz
        z = .0026 + 1j*(w*.7e-9-1/(w*incremental))
        z += sum(r/(1+1j*hz/pole) for r, pole in ((.282, 960), (.04, 4300), (.009, 43000)))
        expected = 1/(1+1000*(1e-8+1/z))
        check(f"biased X5R dispersion {hz}", abs(ac(run(soft, "ac", str(hz))) - expected) < 1e-7)
    for amps in (-1.5, 0, 1.5):
        coil = f"I1 0 out DC {amps} AC 1\nL1 out 0 10u DCR=.43 RCORE=4 ISAT=1.5\n"
        xl = 2*math.pi*(.7 if amps else 1)
        expected = .43 + 1/(.25+1/(1j*xl))
        check(f"biased core {amps}", abs(ac(run(coil, "ac", "100000"))-expected) < 1e-6)
    # The branch behind the DCR sees (2 + .43) || 4 ohms when the
    # source is shorted. Check its decay and the two resistive losses.
    pulse = "Vin in 0 PULSE(0 1 1u 10n 10n 25u 40u)\nRin in out 2\n"
    winding = pulse + "L1 out 0 10u DCR=.43 RCORE=4\n"
    y = trace(winding, "20e-6", "100", "out")
    loss = trace(winding, "20e-6", "100", "heat(L1)")
    vm = 4/6.43 * math.exp(-3.995e-6/(10e-6*(1/2.43+1/4)))
    current = (1-vm)/2.43
    check("magnetic decay and heat", len(y) == len(loss) == 4000 and
          abs(y[999] - (vm+.43*current)) < 1e-4 and
          abs(loss[999] - (vm*vm/4+.43*current*current)) < 1e-4)
    cap = pulse + "C1 out 0 1u ESR=.1 RLOSS=3 FLOSS=53051.6477\n"
    network = pulse + "R2 out x .1\nR3 x y 3\nC2 x y 1u\nC3 y 0 1u\n"
    y = trace(cap, "20e-6", "100", "out")
    expanded = trace(network, "20e-6", "100", "out")
    check("dielectric transient", len(y) == len(expanded) == 4000 and
          max(abs(a-b) for a, b in zip(y, expanded)) < .001)
    loss = trace(pulse+"C1 out 0 1u ESR=0\n", "20e-6", "100", "heat(C1)")
    check("charging energy is reversible", len(loss) == 4000 and max(map(abs, loss)) == 0)
    coil = (".option fixed_step\nI1 0 out PULSE(-2 2 100u 1u 1u 4m 10m)\n"
            "L1 out 0 10u ISAT=1\n")
    volts_l = trace(coil, ".002", "50", "out")
    flux = 10*(.4 + 1.8*math.sqrt(2)*math.atan(math.sqrt(2)))
    check("winding flux on reversal", len(volts_l) == 2000 and abs(sum(volts_l)-flux) < .001)

    # Independently check loop area, heat and Faraday's law over one
    # closed cycle. Include every accepted interval, also after retries.
    cycle = "I1 0 out PULSE(-2 2 1u 10u 10u 1u 22u)\n"
    winding = "L1 out 0 100u DCR=.1 ISAT=1 ICOERC=.2"
    for loss in ("", " RCORE=100"):
        log = run(cycle+winding+loss+"\n", "trace-steps", "23e-6", "125")
        check("loop convergence"+loss, "0 accuracy-limited steps" in log and
              "iteration limit" not in log and "time (s)" in log)
        if "time (s)" not in log:
            continue
        lines = log.split("time (s)")[1].split("\n\n")[0].splitlines()
        fields = ["t"] + lines[0].split()
        cols = [fields.index(key) for key in ("t", "im(L1)", "flux(L1)", "hyst(L1)",
                                               "out", "i(L1)", "heat(L1)")]
        samples = [[float(s.split()[k]) for k in cols] for s in lines[1:] if s.strip()]
        area = joules = faraday = error = 0
        for prev, sample in zip(samples, samples[1:]):
            t, im, flux_now, watts, v, amps, heat = sample
            dt, df = t-prev[0], flux_now-prev[2]
            vm = v-.1*amps
            area += .5*(prev[1]+im)*df
            joules += watts*dt
            faraday = max(faraday, abs(df-vm*dt))
            other = .1*amps**2 + (vm**2/100 if loss else 0)
            error = max(error, abs(heat-other-watts))
        check("winding energy"+loss, faraday < 1e-11 and error < 1e-6 and
              all(row[3] >= 0 for row in samples) and joules > 0)
        if not loss:
            check("closed loop loss", abs(area/joules-1) < 1e-4)
            # The adaptive grid need not contain either zero-current point.
            remanence = [a[2] - a[1]*(b[2]-a[2])/(b[1]-a[1])
                         for a, b in zip(samples, samples[1:]) if a[1]*b[1] < 0]
            check("remanence and symmetry", len(remanence) == 2 and
                  remanence[0] < -1e-5 and abs(sum(remanence)) < 1e-10)
    # Two nested reversals. Each return to a prior extremum must
    # restore the linkage at that extremum, even with a smaller loop inside.
    nested = ("I1 0 out PULSE(-2 2 1u 4u 4u 20u 40u)\n"
              "I2 0 out PULSE(0 -1.5 6u 2u 2u 6u 40u)\n"
              "I3 0 out PULSE(0 .8 9u 1u 1u 1u 40u)\nL1 out 0 Loop_100uH\n")
    f = trace(nested, "20e-6", "100", "flux(L1)")
    check("nested return points", len(f) == 4000 and f[1999] > f[1699]+1e-5 and
          abs(f[1699]-f[2599]) < 1e-11 and abs(f[1099]-f[3399]) < 1e-11)
    ac_loop = "I1 0 out AC 1\n"+winding+"\n"
    check("reversible AC slope", abs(ac(run(ac_loop, "ac", "10000")) -
                                    (.1+2j*math.pi*.28)) < 1e-6)

    # Isolate stored diode charge by overriding the three terminal
    # capacitances. A 0.2 V/ns ramp through 2 ohms gives ~100 A/us.
    for part, sign, amps, vf, target in [
            ("IRF540N", 1, 16, .9043, 505), ("IRLZ44N", 1, 25, .9768, 210),
            ("IRF9540N", -1, 11, .9077, 830)]:
        low = -2*amps - vf
        edge = 100 + (42-low)*5
        body = (f"Vs rail 0 PWL(0 {sign*low} 100n {sign*low} {edge}n {sign*42})\n"
                f"R1 rail d 2\nVg g 0 0\nM1 d g 0 {part} CGS=0 CGD=0 CDS=0\n")
        i = trace(body, "750e-9", "250", "i(Vs)")
        nc = sum(max(-sign * x, 0) for x in i) * .075
        check(f"{part} reverse recovery", len(i) == 10000 and abs(sign*i[0]-amps) < .01 and
              abs(nc-target) < .02*target)

    # The internal voltage and current clamps must agree. A light load
    # must leave current limiting, even after an open-loop Newton step.
    for part, base, high2, high10, current10 in [
            ("LM741", 0, 13.74161, 13.91955, .025425), ("LM741_DS", 0, 13, 14, .025),
            ("TL072", 0, 12, 13.5, .040),
            ("MCP6001", 2.75, 5.4006, 5.4795, .023)]:
        for sign in (1, -1):
            for load, expected in [(2000, high2), (10000, high10), (10, base+10*current10)]:
                circuit = (f"Vp p 0 {1.5+sign*.5}\nVm m 0 {1.5-sign*.5}\nVref ref 0 {base}\n"
                           f"X1 p m out {part}\nR1 out ref {load}\n")
                solved = run(circuit, "solve")
                check(f"{part} loaded swing {sign} {load}", "NOT A SOLUTION" not in solved and
                      abs(volts(solved, "out") - (base + sign*(expected-base))) < .001)
    # A voltage source senses actual current at a grounded output. Reverse
    # the drive under load and check the entire transition for overshoot.
    for load, expected_ma in [(0, 25.445), (10, 25.425), (100, 25.233), (200, 24.972)]:
        amp = ("V1 in 0 PULSE(.5 -.5 2u 20n 20n 150u 300u)\nX1 in 0 out LM741\n"
               + (f"Vs out n 0\nR1 n 0 {load}\n" if load else "Vs out 0 0\n"))
        current = trace(amp, "100e-6", "125", "i(Vs)")
        check(f"LM741 current reversal at {load} ohm", len(current) == 5000 and
              abs(1000*current[0]-expected_ma) < .005 and
              abs(1000*current[-1]+expected_ma) < .005 and
              current[2250] > 0 > current[2260] and
              all(b <= a + 1e-8 for a,b in zip(current, current[1:])))
    for sign in (1, -1):
        amp = f"V1 in 0 {sign*.5}\nX1 in 0 out LM741\nVs out 0 {-sign*5}\n"
        current = trace(amp, "1e-6", "10", "i(Vs)")
        check(f"LM741 externally forced current limit {sign}",
              abs(sign*current[-1]-.0255) < 1e-7)

    # Compare the small-signal stamp to the numerical derivative of
    # the voltage drop, including the region above the nominal 25 mA.
    def lm741_drop(i, knee=142.8e-6):
        compression = 245*math.log1p(148e-12/245*math.sinh(abs(i)/.000981))
        return 25*i + .0257*math.asinh(i/knee) + math.copysign(compression, i)

    # Reconstruct the internal drive independently from the current at
    # a short. Compare points on both sides of zero with the closed-form
    # response of the dominant pole to a constant charging current.
    for sign, model, nominal in [(1, "LM741", 27), (-1, "LM741", 27),
                                 (1, "LM741 TNOM=25", 25), (-1, "LM741 TNOM=25", 25)]:
        amp = (f"V1 in 0 PULSE({sign*.5} {-sign*.5} 2u 20n 20n 150u 300u)\n"
               f"X1 in 0 out {model}\nVs out 0 0\n")
        # Dense traces report interval-averaged currents. Use accepted
        # step endpoints for this instantaneous branch constitutive law.
        log = run(amp, "trace-steps", "100e-6", "50")
        points = []
        if "time (s)" in log:
            lines = log.split("time (s)")[1].split("\n\n")[0].splitlines()
            col = lines[0].split().index("i(Vs)") + 1
            points = [(float(row[0]), sign*float(row[col])) for row in
                      (s.split() for s in lines[1:]) if row]
        tau = 2e5/(2*math.pi*1e6)
        temp = nominal + 273.15
        ratio = (300.15/temp)**3 * math.exp(1.11/8.617333262e-5*(1/temp - 1/300.15))
        rail = 15 - .9693 - .0257*math.log(ratio)
        swing = .325193e6*tau
        zero = 2e-6 + 10e-9 + 19e-9 + tau*math.log1p(rail/swing)
        check(f"{model} shorted output trajectory {sign}",
              sum(abs(t-zero) < 150e-9 for t,i in points) > 8 and
              all(abs(lm741_drop(i, 142.8e-6*ratio) -
                      swing*math.expm1((zero-t)/tau)) < .0005
                  for t,i in points if abs(t-zero) < 1.7e-6))

    # The DC solve is cold. Each device retains its own signed trims.
    for temp in (-20, 0, 25, 50, 70, 100):
        delta = min(max(temp, 0), 70) - 25
        follower = ("R1 p 0 10k\nX1 p out out LM741 VOS=-1m5 TCVOS=10u IBIAS=100n\n"
                    "R2 out 0 10k\nX2 0 ref ref LM741 VOS=1m TCVOS=-4u\n")
        dc = run(follower, "temp", str(temp))
        offset = -.0015 + delta*10e-6
        bias = 100e-9 * math.exp(-.005*delta)
        rin = 2e6 * math.exp(.0095*delta)
        check(f"LM741 input drift at {temp} C",
              abs(volts(dc, "p") + 1e4*(bias-offset/rin)) < 1e-6 and
              abs(volts(dc, "out") - volts(dc, "p") - offset) < 1.1e-6 and
              abs(volts(dc, "ref") - (.001 - delta*4e-6)) < 1e-6)

    # Grounded short, both polarities. Compare with a separate first-order
    # estimate that includes the negative power slope of the hot device.
    for sign, count in [(1, 50), (-1, 100), (1, 200)]:
        short = f"V1 in 0 {sign*.5}\nX1 in 0 out LM741 TREC=0\nVs out 0 0\n"
        current = trace(short, "60", str(count), "i(Vs)")
        junction = trace(short, "60", str(count), "tj(X1)")
        power = trace(short, "60", str(count), "heat(X1)")
        cooling = 1/100 + .051*.002 + 15*.0254448*.00345
        rise = .432672/cooling * (1 - math.exp(-60*cooling/.1))
        # The first reading averages one sample, in which the die already warms a little.
        warming = .0254448*.00345*.432672/.1*60/(count*40)
        check(f"LM741 sustained short {sign} at {count*40} steps",
              -1e-7 < .0254448 - sign*current[0] < warming + 1e-7 and
              abs(sign*current[-1] - .0254448*(1-.00345*rise)) < 1e-5 and
              abs(junction[-1] - (25 + rise)) < .03 and
              abs(power[-1] - (.051*(1-.002*rise) + 15*abs(current[-1]))) < 1e-5)

    for sign, ceiling in [(1, .031), (-1, .019)]:
        # An externally forced pin reaches the ceiling. The thermal
        # calculation includes the power received from that source.
        forced = (f"Vin in 0 {sign*.5}\nVs out 0 {-sign*5}\n"
                  "X1 in 0 out LM741 ISOURCE=31m ISINK=19m TCISC=-2m IQ=2m RTH=150 CTH=.05\n")
        args = ("--temp", "50")
        amps = trace(forced, "1", "50", "i(Vs)", *args)
        watts = trace(forced, "1", "50", "heat(X1)", *args)
        temp = trace(forced, "1", "50", "tj(X1)", *args)
        p0 = (30*.002 + 20*ceiling)*.95
        check(f"LM741 device limits and package {sign}",
              abs(amps[0]*sign - ceiling*.95) < 1e-7 and abs(watts[0]-p0) < 1e-6 and
              abs(temp[0] - 50 - p0*150*(-math.expm1(-.0005/7.5))) < 1e-6)

    unloaded = ("V1 in 0 PWL(0 .5 60 .5 60.01 -.001 120 -.001)\n"
                "X1 in 0 out LM741\nVs out 0 0\n")
    cooling = trace(unloaded, "120", "100", "tj(X1)")
    check("LM741 cools to quiescent dissipation", 62 < max(cooling) < 63 and 30 < cooling[-1] < 30.3)
    loaded = "V1 in 0 7.5\nX1 in out out LM741\nR1 out 0 450\n"
    watts = trace(loaded, "1e-6", "50", "heat(X1)")
    check("LM741 excludes external load dissipation", abs(watts[0] - (.051 + 7.5**2/450)) < 5e-6)
    for card in [".option electrical_only\n" + loaded, loaded.replace("LM741", "LM741_DS")]:
        log = run(card, "trace-dense", "1e-6", "50")
        check("no LM741 thermal state", "time (s)" in log and "tj(X1)" not in log and "heat(X1)" not in log)

    # A hot amplifier still sees ambient in electrical-only mode.
    # A second part on the same rail can have a different limit slope.
    for ambient, expected in [(0, .027636), (70, .021500), (100, .021500)]:
        circuit = (".option electrical_only\nV1 in 0 .5\n"
                   "X1 in 0 out LM741\nVs out 0 0\n"
                   "X2 in 0 pin LM741 TCISC=0\nVt pin 0 0\n")
        args = ("--temp", str(ambient))
        normal = trace(circuit, "60", "50", "i(Vs)", *args)
        trimmed = trace(circuit, "60", "50", "i(Vt)", *args)
        check(f"LM741 independent temperature slopes at {ambient} C",
              abs(normal[0] - expected) < 2e-6 and abs(normal[-1] - normal[0]) < 1e-8 and
              abs(trimmed[-1] - .025445) < 4e-6)

    # Resolve a fast reversal with adaptive retries. Only accepted
    # intervals may advance the package, even when reading back currents.
    reversal = (".option adaptive\nV1 in 0 PULSE(.5 -.5 2u 20n 20n 150u 300u)\n"
                "X1 in 0 out LM741 RTH=100 CTH=1u\nVs out 0 0\n")
    log = run(reversal, "trace-steps", "100e-6", "50")
    last, rise, worst = 0, 0, 0
    if "time (s)" in log:
        lines = log.split("time (s)")[1].split("\n\n")[0].splitlines()
        heat, tj = [lines[0].split().index(col)+1 for col in ("heat(X1)", "tj(X1)")]
        for row in (s.split() for s in lines[1:] if s.strip()):
            t = float(row[0])
            rise += (100*float(row[heat])-rise)*-math.expm1(-(t-last)/1e-4)
            worst = max(worst, abs(25 + rise - float(row[tj])))
            last = t
    check("LM741 accepted thermal steps", abs(last-1e-4) < 1e-12 and rise > 15 and worst < 1e-6)

    for model, slope in [("LM741 VS=10", .5), ("LM741 VS=10 SR=.6", .6)]:
        amp = ("V1 in 0 PULSE(-3 3 5u 10n 10n 25u 60u)\n"
               f"X1 in out out {model}\nR1 out 0 1meg\n")
        y = trace(amp, "50e-6", "100", "out")
        check(f"{model} follower slew", len(y) == 4000 and
              abs((y[960]-y[560])/5-slope) < .001 and abs((y[2560]-y[2960])/5-slope) < .001)

    for bias in (0, .008, -.008, .020, -.020, .0252, -.0252):
        amp = ("V1 in 0 DC 0 AC 1\nX1 in out out LM741\nR1 out 0 2k\n"
               f"I1 out 0 DC {bias}\n")
        # Near a short, the output resistance exceeds 10 kOhm. Current
        # through the 2 MOhm differential input is then significant.
        pin = .001 - lm741_drop(bias)/2e5
        current = bias + pin/2000 + pin/2e6 + 80e-9
        r = (lm741_drop(current+1e-7) - lm741_drop(current-1e-7))/2e-7
        gain = 2e5 / (1 + 2e5j)
        cm = .5 * 10**(-95/20)
        expected = (gain*(1+cm) + r/2e6)/(1 + r/2000 + r/2e6 + gain*(1-cm))
        check(f"LM741 incremental output at {bias} A",
              abs(ac(run(amp, "ac", "1e6")) - expected) < .00002)
    for drive, pull, load, expected in [(1, 0, 2000, 3.50843), (-1, .5, 10000, .2),
                                         (-1, 5, 2000, .708675), (-1, 5, 10, 4.8)]:
        deck = (f"Vp p 0 {1+drive}\nVm m 0 1\nVref ref 0 {pull}\n"
                f"X1 p m out LM358\nR1 out ref {load}\n")
        solved = run(deck, "solve")
        check(f"LM358 swing {drive} {load}", "NOT A SOLUTION" not in solved and
              abs(volts(solved, "out") - expected) < .001)
    follower = "Vin src 0 1\nR1 src p 100k\nX1 p out out LM358\nR2 out 0 10k\n"
    check("LM358 bias flows out", abs(volts(run(follower, "solve"), "p")-1.002) < 1e-5)
    for supply, ma in [(1.8, 6), (3.65, 14.5), (5.5, 23)]:
        for sign in (-1, 1):
            stage = (f"Vp p 0 {.9+.5*sign}\nVm m 0 {.9-.5*sign}\nVref ref 0 {supply/2}\n"
                     f"X1 p m out MCP6001 VS={supply}\nR1 out ref 10\n")
            check(f"MCP6001 drive at {supply} V, {sign}", abs(volts(run(stage, "solve"), "out")
                  - supply/2 - sign*ma*.01) < 1e-5)
    for temp, pa in [(25, 1), (85, 19), (125, 1100)]:
        cmos = "Vin src 0 2\nR1 src p 10meg\nX1 p out out MCP6001\nR2 out 0 10k\n"
        expected = 2 - pa*1e-5
        check(f"MCP6001 input at {temp} C",
              abs(volts(run(cmos, "temp", str(temp)), "p") - expected) < 1e-6)
    # The inverting input is connected to the output. Its differential
    # capacitance feeds the edge through before the pole slews.
    feed = ("Vin in 0 PWL(0 .2 10n .2 11n 1.2 40n 1.2)\n"
            "X1 in out out MCP6001\nR1 out 0 10k\nC1 out 0 100p\n")
    vals = trace(feed, "40e-9", "50", "out")
    check("MCP6001 feedthrough and settling", len(vals) == 2000 and
          .023 < vals[549]-vals[499] < .029 and vals[1100] < vals[549])

    for wave in ["PULSE(0 1 20.1n 20p 20p 200p 100n)", "PWL(0 0 20.1n 0 20.12n 1 20.32n 1 20.34n 0)"]:
        rc = f"V1 in 0 {wave}\nR1 in out 1k\nC1 out 0 1p\n"
        samples = trace(rc, "2e-6", "50", "out")
        check("integrate between samples " + wave[:3], len(samples) == 2000 and
              abs(samples[19]) < 1e-9 and .093 < samples[20] < .109)
        fixed = trace(rc + ".option fixed_step\n", "2e-6", "50", "out")
        check("fixed sampling " + wave[:3], len(fixed) == 2000 and max(fixed) < 1e-9)

    # Reverse-biased junction at 3 V gives 4 pF/sqrt(1+3).
    reverse = "V1 in 0 DC 3 AC 1\nR1 in out 1k\nD1 0 out DIODE CJO=4p VJ=1 M=.5\n"
    response = ac(run(reverse, "ac", str(1/(2*math.pi*2e-9))))
    check("biased junction pole", abs(response - complex(.5, -.5)) < 1e-4)
    for tt, low, high in [(20, .60, .62), (0, -1.01, -.97)]:
        diode = ("V1 in 0 PULSE(1 -1 40n .5n .5n 60n 150n)\nR1 in out 100\n"
                 f"D1 out 0 1N4148 TT={tt}n\n")
        recovery = trace(diode, "100e-9", "125", "out")
        check(f"diode stored charge {tt}", len(recovery) == 5000 and low < recovery[2099] < high
              and recovery[2499] < -.99)
    for kind, sign in [("EM_NPN", 1), ("EM_PNP", -1)]:
        for pins, r, voltage in [("c b 0", 20, 4), ("0 b c", 1000, 4.5)]:
            # The selected drive makes Qb=2 in either direction.
            bias = (f"V1 v 0 {5*sign}\nR1 v c {r}\nI1 0 b {sign}m\n"
                    f"Q1 {pins} {kind} IKF=50m IKR=.5m\n")
            check(f"{kind} gain roll-off {pins}", abs(volts(run(bias, "solve"), "c")-sign*voltage) < .0001)
        amp = (f"V1 in 0 PULSE(0 {sign} 1u 1n 1n 50u 100u)\n"
               "X1 in 0 out REAL_OPAMP ROUT=100\nR1 out 0 900\n")
        y = trace(amp, "40e-6", "200", "out")
        check(f"loaded slew and clipping {sign}", len(y) == 8000 and
              abs(y[999] - sign*1.8) < .003 and abs(y[-1] - sign*12.15) < .0001)

    for kind, sign in [("NMOS", 1), ("PMOS", -1)]:
        bias = (f"Vd d 0 PWL(0 0 4n 0 12n {sign*8} 16n {sign*8} 24n 0)\nCq q 0 1u\n"
                f"M1 d q 0 {kind} CGS=800p CGD=40p CGD0=400p VGD=2\n")
        # 1 uF from the gate to ground reads the charge that came through. From 0 to
        # 8 V that is 8*(40+360/5) pC, and all of it must go back.
        q = trace(bias, "40e-9", "50", "q")
        check(f"{kind} nonlinear Miller charge", len(q) == 2000 and
              math.isclose(q[749] * 1.0008e-6, sign*896e-12, rel_tol=2e-4) and abs(q[-1]) < 1e-8)

    # Start at either rail. At 5 us, one microsecond of 0.5 V/us
    # slewing remains after the 2 us overload hold. Include output load.
    for sign in (-1, 1):
        amp = (f"V1 p 0 PULSE({sign} {-sign} 2u 1n 1n 30u 50u)\n"
               "X1 p 0 out REAL_OPAMP TREC=2u ROUT=100\nR1 out 0 900\n")
        y = trace(amp, "10e-6", "100", "out")
        check(f"loaded overload release {sign}", len(y) == 4000 and
              abs(y[1199] - sign*12.15) < .001 and abs(y[1999] - sign*11.7) < .002)
    for opt, delta in [("", 0), (" TREC=0", .3)]:
        amp = ("V1 p 0 PULSE(2 0 2u 1n 1n 30u 50u)\nV2 m 0 1\n"
               f"X1 p m out LM358{opt}\nR1 out 0 10k\n")
        y = trace(amp, "10e-6", "100", "out")
        check("LM358 storage"+opt, len(y) == 4000 and
              abs(y[1199] - (3.64-delta)/1.0075) < .002 and
              abs(y[1999] - (3.34-2*delta)/1.0075) < .002)
    # Measure delay separately from slew. Interpolate the low-rail
    # characteristic at 6 V between its 4 V and 8 V points.
    for vplus, delay in [(4, 12.5), (6, 17.75), (16, 46)]:
        amp = (f"V1 p 0 {vplus}\nV2 m 0 PULSE({vplus+.2} {vplus-.2} 1u 2n 2n 80u 100u)\n"
               "X1 p m out LM358 VS=30\nR1 out 0 10k\n")
        y = trace(amp, "50e-6", "125", "out")
        start = round((1+delay)*100)
        check(f"LM358 low release at {vplus} V", len(y) == 5000 and
              y[start-10] < .006 and abs(y[start+99]-.305/1.0075) < .004)
    for model, drive, delay in [("TL072", .1, .3), ("TL072", 1, 1.08),
                                ("OPA197", .05, .2), ("OPA197", .5, .28),
                                ("OPA197 TREC=0", .5, 0), ("LM741", .5, .019),
                                ("LM741_DS", .5, .037)]:
        amp = (f"V1 p 0 PULSE({drive} -.6 1u 1n 1n 8u 10u)\n"
               f"X1 p 0 out {model}\nR1 out 0 10k\n")
        y = trace(amp, "3e-6", "75", "out")
        start = round((1+delay)*1000)
        check(f"{model} high release at {drive} V", len(y) == 3000 and
              abs(y[start-12]-y[99]) < 1e-4 and y[start+19] < y[99]-.005)
    # A settled overload, then release toward mid-supply. Measure the
    # delay to first motion independently of the next microsecond's slope.
    for model, mid, high_us, low_us, falling, rising in [
            ("LM741", 0, .019, .019, .325193, .325193),
            ("LM741_DS", 0, .037, .037, .3255, .3255),
            ("MCP6001 VS=5", 2.5, 27.28, 23.7, .72, .61),
            ("MCP6001 VS=3.3", 1.65, 27.35, 27.57, .69, .55),
            ("MCP6001 VS=5 TREC=0", 2.5, 0, 0, .6, .6)]:
        for sign, delay, slope in [(1, high_us, falling), (-1, low_us, rising)]:
            amp = (f"V1 p 0 PULSE({mid+sign*.5} {mid-sign*.5} 1u 1n 1n 38u 50u)\n"
                   f"V2 m 0 DC {mid}\nX1 p m out {model}\nR1 out m 100k\n")
            y = trace(amp, "40e-6", "100", "out")
            start = round((1+delay)*100)
            check(f"{model} release from rail {sign}", len(y) == 4000 and
                  abs(y[start-5]-y[50]) < .001 and
                  abs(sign*(y[start+10]-y[start+110])-slope) < .015 and
                  sign*(y[50]-y[start+10]) > .01)
    # Inverting feedback changes output current during the input edge.
    # Measure from the pre-edge pin voltage, including the initial kick.
    for sign in (1, -1):
        for drive, count in [(1.55, 50), (1.55, 100), (2.3, 50)]:
            amp = (f"V1 in 0 PULSE({-sign*drive} {sign*.5} 1u 20n 20n 6u 10u)\n"
                   "R1 in m 1k\nR2 out m 10k\nX1 0 m out LM741\n")
            y = trace(amp, "5e-6", str(count), "out")
            edge = count * 8
            delta = [sign*(y[edge-2]-v) for v in y[edge:]] if len(y) == count*40 else []
            half = next(((i+1)/edge for i,d in enumerate(delta) if d >= .5), 0)
            check(f"LM741 feedback release {sign} {drive} {count}", 1.59 < half < 1.64 and
                  -.014 < min(delta) < -.005 and .319 < delta[3*edge-1]-delta[2*edge-1] < .33)
        # Include feedback current in the load. Measure both the first
        # 0.5 V of recovery and the full ramp to zero from the same edge.
        for drive, load, initial, half in [(1.55, 2000, 13.703, 1.615),
                                           (2.30, 2000, 13.701, 1.625),
                                           (1.55, 1000, 13.521, 1.633),
                                           (1.55, 750, 13.383, 1.689)]:
            amp = (f"V1 in 0 PULSE({-sign*drive} {sign*.5} 5u 20n 20n 100u 200u)\n"
                   "R1 in m 1k\nR2 out m 10k\nX1 0 m out LM741\n"
                   f"R3 out 0 {load}\n")
            y = trace(amp, "55e-6", "275", "out")
            start = sign*y[998] if len(y) == 11000 else math.nan
            for level, target in [(start-.5, half), (0, 43.18)]:
                elapsed = next(((i+1)*.005 for i,v in enumerate(y[1000:])
                                if sign*v <= level), math.nan)
                check(f"LM741 loaded release {sign} {drive} {load} to {level} V",
                      abs(start-initial) < .005 and abs(elapsed-target) < .012)
        # A steady outward command must still settle to the DC swing
        # after a load step, even with the storage delay disabled.
        for part in ("LM741", "LM741 TREC=0", "LM741_DS", "LM741_DS TREC=0"):
            amp = (f"V1 p 0 {sign*.5}\nX1 p 0 out {part}\nR1 out 0 10k\n"
                   f"I1 out 0 PULSE(0 {sign*.005} 1u 1n 1n 5u 10u)\n")
            y = trace(amp, "4e-6", "50", "out")
            before, after = ((14, 14-.005*10000/52) if part.startswith("LM741_DS")
                             else (13.91955, 13.75591))
            check(f"{part} clipped load step {sign}", len(y) == 2000 and
                  abs(sign*y[498]-before) < .001 and 13.65 < sign*y[502] < 13.85 and
                  abs(sign*y[-1]-after) < .001)
    for sign, delay in [(-1, 2), (1, 0)]:
        amp = (f"V1 p 0 PULSE({sign} {-sign} 1u 1n 1n 8u 10u)\n"
               "X1 p 0 out REAL_OPAMP TRECLO=2u ROUT=0 TRECHI=0\nR1 out 0 10k\n")
        y = trace(amp, "4e-6", "50", "out")
        check(f"asymmetric rail {sign}", len(y) == 2000 and
              abs(sign*y[-1]-(13.5-.5*(3-delay))) < .002)

    # DC bias starts at ambient. Equilibrium satisfies rise = Rth * P.
    # During the off interval the initial temperature excess decays
    # exponentially even though the transistor conducts no current.
    for kind, sign in (("NMOS", 1), ("PMOS", -1)):
        hot = (f"Vd d 0 PULSE({sign} 0 100u 10n 10n 200u 400u)\nVg g 0 {4*sign}\n"
               f"M1 d g 0 {kind} W=1u L=1u KP=.25 VTO=1 LAMBDA=0 RTH=100 CTH=100n\n")
        tj = trace(hot, "150e-6", "150", "tj(M1)")
        amps = trace(hot, "150e-6", "150", "i(Vd)")
        check(f"{kind} feedback", len(tj) == len(amps) == 6000 and
              abs(amps[0] + sign*.625) < 1e-5 and
              abs(tj[3998]-25+100*sign*amps[3998]) < .01 and 75 < tj[3998] < 78 and
              abs(tj[4399]-25-(tj[3998]-25)/math.e) < .04)
        cold = trace(".option electrical_only\n"+hot, "150e-6", "150", "i(Vd)")
        check(f"{kind} fixed ambient", len(cold) == 6000 and abs(cold[3998]+sign*.625) < 1e-5)
    gate = ("Vg g 0 PULSE(0 5 2u 100n 100n 3u 8u)\nVd d 0 0\n"
            "M1 d g 0 NMOS CGS=50n CGD=2n RTH=50 CTH=10n\n")
    temp = trace(gate, "10e-6", "100", "tj(M1)")
    check("gate charge alone produces no heat", len(temp) == 4000 and max(temp) == min(temp) == 25)
    for part, sign, current in [("IRF540N", 1, 3), ("IRLZ44N", 1, 4), ("IRF9540N", -1, 2)]:
        bias = f"Vg g 0 {10*sign}\nI1 0 d {current*sign}\nM1 d g 0 {part}\n"
        drain = trace(bias, "18", "60", "d")
        tj = trace(bias, "18", "60", "tj(M1)")
        check(f"{part} self-heating", len(drain) == len(tj) == 2400 and
              sign*drain[-1] > 1.05*sign*drain[0] > 0 and
              abs(tj[-1]-25-62*current*sign*drain[-1]) < .5)

    # Check the complete step response by convolving the sampled changes
    # in dissipated power with the sum of four analytic thermal responses.
    thermal = (".option fixed_step\nVd d 0 PULSE(1 0 25u 10n 10n 100u 200u)\nVg g 0 4\n"
               "M1 d g 0 NMOS W=1u L=1u KP=.25 VTO=1 LAMBDA=0 CGS=0 CGD=0 CDS=0 "
               "RTH=2 CTH=50n CTH2=100n RTH2=10 RTH3=20 CTH3=500n RTH4=40 CTH4=1u\n")
    temp = trace(thermal, "100e-6", "125", "tj(M1)")
    watts = trace(thermal, "100e-6", "125", "heat(M1)")
    for count in (5, 50, 500, 1250, 1350, 2500, 5000):
        steps = [(2, .1), (10, 1), (20, 10), (40, 40)]
        expected = sum((p-(watts[j-1] if j else 0)) * r *
                       -math.expm1(-(count-j)*.02/tau)
                       for j, p in enumerate(watts[:count]) for r, tau in steps)
        check(f"four thermal modes at {count} steps", len(temp) == len(watts) == 5000 and
              abs(temp[count-1]-25-expected) < 1e-5)

    # A current-limited follower must leave regulation under heavy
    # load and return to unity gain at a lighter operating point.
    limits = "REAL_OPAMP ISOURCE=10m ROUT=75 ISINK=6m"
    for sign, clipping in [(1, 5), (-1, -3)]:
        for value, expected in [(sign, sign), (sign*8, clipping)]:
            deck = f"Vin in 0 {value}\nX1 in out out {limits}\nR1 out 0 500\n"
            check(f"limited feedback {value}", abs(volts(run(deck, "solve"), "out")-expected) < .0002)
        loaded = (f"Vin in 0 PULSE(0 {sign} 1u 1n 1n 33u 100u)\nX1 in 0 out {limits}\n"
                  "R1 out 0 500\nC1 out 0 10n\n")
        vals = trace(loaded, "80e-6", "500", "out")
        check(f"capacitive output limit {sign}", len(vals) == 20000 and
              abs(vals[4999] - (4.797 if sign > 0 else -2.919)) < .01 and
              abs(vals[-1]-clipping) < .002)
        # Check the sign and magnitude of current through a near short.
        overload = f"V1 in 0 {sign}\nX1 in 0 out {limits}\nR1 out 0 10\n"
        check(f"output current polarity {sign}", abs(volts(run(overload, "solve"), "out")-clipping/50) < .0001)
    released = ("Vin in 0 PWL(0 0 1u 0 2u 8 22u 8 23u 1 60u 1)\n"
                f"X1 in out out {limits}\nR1 out 0 500\n")
    vals = trace(released, "60e-6", "200", "out")
    check("recovery after current limit", len(vals) == 8000 and abs(max(vals)-5) < .002 and abs(vals[-1]-1) < .002)
    for kind, sign in [("NMOS", 1), ("PMOS", -1)]:
        model = f"{kind} CGS=0 CGD=0 CDS=30p CDS0=180p VDS=2"
        _, co, _, _ = fet_caps(model, sign)
        check(f"{kind} output charge AC slope", abs(co - (30+150/13.5**2)) < .001)
        drain = (f"Vd d 0 PWL(0 0 4n 0 12n {sign*8} 16n {sign*8} 24n 0)\n"
                 f"M1 d q q {model}\nCq q 0 1u\n")
        q = trace(drain, "40e-9", "50", "q")
        check(f"{kind} output charge", len(q) == 2000 and
              math.isclose(q[749] * 1e-6, sign*480e-12, rel_tol=2e-4) and abs(q[-1]) < 1e-8)
    # The low-resistance switch aliases have no specified gate area.
    for kind, sign in [("POWER_NMOS", 1), ("POWER_PMOS", -1)]:
        cap = fet_caps(kind, sign)
        check(f"{kind} explicit gate model", abs(cap[0]) < .001 and abs(cap[2]) < .001)
    rc = "V1 in 0 PULSE(0 1 20.1n 20p 20p 200p 100n)\nR1 in out 1k\nC1 out 0 1p\n"
    source = run(rc, "trace-steps", "2e-6", "50")
    entries = source.split("time (s)")[-1].split("\n\n")[0].splitlines()[1:]
    times = [float(r.split()[0]) for r in entries if r.strip()]
    check("accepted step timestamps", len(times) > 2000 and abs(times[-1]-2e-6) < 1e-18 and
          all(b > a for a, b in zip(times, times[1:])) and any(20.12e-9 < t < 20.32e-9 for t in times))
    discharged = (".option zero_junctions\nV1 rail 0 5\nR1 rail out 1k\n"
                  "D1 0 out DIODE CJO=10p M=0\n")
    y = trace(discharged, "2e-6", "50", "out")
    check("unbiased PN junction", len(y) == 2000 and .43 < y[0] < .50 and abs(y[-1]-5) < .001)

    # With a 0.2 V/ns ramp, a 10 pF gate and 2 pF reverse transfer
    # draw 2 mA at G and return 0.4 mA at D before the channel turns on.
    for model, sign in [("NMOS", 1), ("PMOS", -1)]:
        ramp = (f"Vd d 0 {sign * 5}\nVg g 0 PWL(0 0 1n 0 3n {sign * .4})\n"
                f"M1 d g 0 {model} CGS=8p CGD=2p CDS=5p\n")
        for signal, amps in [("ig(M1)", .002), ("id(M1)", -.0004)]:
            current = trace(ramp, "40e-9", "50", signal)
            check(f"{model} {signal}", len(current) == 2000 and abs(current[99] - sign*amps) < 1e-9)
        current = trace(ramp, "40e-9", "50", "ig(M1)", "--external-mos-caps")
        check(f"{model} external gate", len(current) == 2000 and abs(current[99]) < 1e-12)
        drain = (f"Vd d 0 PWL(0 {sign*5} 1n {sign*5} 3n {sign*5.4})\nVg g 0 0\n"
                 f"M1 d g 0 {model} CGS=8p CGD=2p CDS=5p\n")
        current = trace(drain, "40e-9", "50", "id(M1)", "--external-mos-caps")
        check(f"{model} external gate preserves CDS", len(current) == 2000 and
              abs(current[99] - sign*.001) < 1e-9)

    half = ("Vdd p 0 5\nMhi out high p PMOS\nMlo out low 0 NMOS\nR1 out 0 10k\n")
    for label, drives, wanted in [
            ("overlap", "Vh high 0 PULSE(0 5 10n 1n 1n 20n 50n)\n"
                        "Vl low 0 PULSE(5 0 10n 1n 1n 20n 50n)\n", True),
            ("dead time", "Vh high 0 PULSE(0 5 10n 1n 1n 25n 50n)\n"
                          "Vl low 0 PULSE(0 5 15n 1n 1n 15n 50n)\n", False),
            ("biased", "Vh high 0 2.5\nVl low 0 2.5\n", False)]:
        result = run(half + drives, "trace", "100e-9", "50")
        check("half bridge " + label, "time (s)" in result and
              ("Mhi and Mlo both on" in result) == wanted)

    early = run("V1 rail 0 DC 10\nI1 0 b 10u\nR1 rail c 1k\nQ1 c b 0 EM_NPN VAF=100\n", "solve")
    check("forward Early effect", 8.90 < volts(early, "c") < 8.93)
    slew = trace("Vin in 0 PULSE(0 .1 1u 1n 1n 50u 100u)\n"
                 "XU1 in out out REAL_OPAMP ISLEW=10u CCOMP=200p\n", "1e-4", "200", "out")
    check("current-limited slew", len(slew) == 8000 and .048 < slew[159] < .052 and
          .099 < slew[399] < .101)
    # The peak of a falling step is its most negative excursion. A
    # pulse returning to its starting level has no step overshoot.
    for label, points, result in [
            ("rising", "0 0 1u 6 2u 5", "20.0 % (peak"),
            ("falling", "0 5 1u -1 2u 0", "20.0 % (min"),
            ("return", "0 0 1u 5 2u 1u", "no step"),
            ("ramp", "0 0 10u 5", "unsettled")]:
        text = run(f"V1 out 0 PWL({points})\nR1 out 0 1k\n", "trace", "10e-6", "50")
        check(f"step summary {label}", any(line.strip().startswith("out ") and result in line
                                           for line in text.splitlines()))

    # A complete reverse-bias excursion must recover the charge stored
    # on the way up. 1 uF in the other lead reads it. Then 100 pF on the way in
    # leaves a node with only charge on it, which ten cycles must not shift.
    for name, part, c0, vj, m, swing in [
            ("varactor", "D1 q p VARACTOR", 50e-12, .75, .5, 6),
            ("custom", "D1 q p VARACTOR CJO=27p M=.33 VJ=1", 27e-12, 1, .33, 9),
            ("NPN", "Q1 p q q 2N3904", 3.61e-12, .75, .283, 5),
            ("PNP", "Q1 p q q 2N3906", 9.3e-12, .75, .538, -5)]:
        read = trace(f"V1 p 0 PULSE(0 {swing} 10n 10n 10n 50n 200n)\n{part}\nCq q 0 1u\n", "100e-9", "50", "q")
        q = c0*vj*((1+abs(swing)/vj)**(1-m)-1)/(1-m)
        check(f"{name} stored charge", len(read) == 2000 and
              math.isclose(read[999]*1e-6, math.copysign(q, swing), rel_tol=2e-4))
        check(f"{name} charge returned", len(read) == 2000 and abs(read[-1]*1e-6) < .0001*q)
        node = trace(f"V1 a 0 PULSE(0 {swing} 10n 10n 10n 30n 100n)\nC1 a p 100p\n"
                     f"{part.replace('q', '0')}\n", "1e-6", "50", "p")
        check(f"{name} keeps a floating node's charge", len(node) == 2000 and
              all(abs(node[k]) < 1e-5 and abs(node[k-100] - node[79]) < 1e-5 for k in range(379, 2000, 200)))

    # With the body tied to the source, both full accumulation and
    # strong inversion at zero Vds charge the full oxide area. I = C*dV/dt.
    for bias, overlap in [(2, 0), (-1, 300e-12), (2, 300e-12)]:
        gate = (f"Vg g 0 PULSE({bias} {bias+.1} 2n 10n 10n 20n 50n)\n"
                f"M1 0 g 0 NMOS W=1m L=1u TOX=20n CGSO={overlap/3} CGDO={2*overlap/3}\n")
        current = trace(gate, "40e-9", "50", "i(Vg)")
        cgate = 1e-3 * (overlap + 3.9*8.854e-12*1e-6/20e-9)
        check(f"gate displacement {bias}V overlap={overlap:g}", len(current) == 2000 and
              math.isclose(current[399], -cgate*1e7, rel_tol=.001))

    # At zero drain bias the depletion dip in Cgate spans phi and has
    # area Cox*W*L*phi/4. A single step can cross the entire dip.
    for sign, model in [(1, "NMOS"), (-1, "PMOS")]:
        charge = 3.9*8.854e-12*1e-3*1e-6/10e-9 * (3 - .65/4)
        for edge in ("10p", "10n"):
            gate = (f"Vg g 0 PULSE({-sign} {2*sign} 2n {edge} {edge} 20n 100n)\n"
                    f"M1 q g q {model} W=1m L=1u VTO=.7 CGSO=0 CGDO=0\nCq q 0 1u\n")
            q = trace(gate, "40e-9", "50", "q")
            check(f"{model} threshold sweep {edge}", len(q) == 2000 and
                  math.isclose(q[899]*1e-6, sign*charge, rel_tol=2e-4))

    # A unity follower below the slew limit has 10-90% rise time ln(9)/(2*pi*GBW).
    follower = ("V1 in 0 PULSE(0 10m 1u 1n 1n 50u 100u)\n"
                "X1 in out out REAL_OPAMP 1MEG 0.5\n")
    y = trace(follower, "40e-6", "50", "out")
    def crossing(level):
        return next((20e-9*(i+(level-a)/(b-a)) for i,(a,b) in enumerate(zip(y,y[1:]))
                     if a < level <= b), math.nan)
    check("resolved op amp pole", math.isclose(crossing(.009)-crossing(.001),
                                               math.log(9)/(2*math.pi*1e6), rel_tol=.012))

    sweep = trace(sensor, ".5", "500", "out")
    check("sensor transient range", abs(min(sweep)) < .001 and abs(max(sweep)-4.096) < .001)
    drive = "V1 a 0 SIN(0 1 1k)\nR1 a 0 50\n"
    loaded = trace(drive, "1e-3", "100", "a", "--ac-rser", "50")
    check("matched AC source resistance", abs(max(loaded)-.5) < .001 and abs(min(loaded)+.5) < .001)
    for line, bias in [("V1 out 0 AC 1", 0), ("V1 out 0 DC 2 AC 1", 2), ("V1 out 0 AC 1 0", 0),
                       ("I1 0 out AC 1m", 0), ("I1 0 out DC 2m AC 1m", 2)]:
        deck = line + "\nR1 out 0 1k\n"
        preview = trace(deck, ".02", "50", "out")
        fixed = trace(deck, ".02", "50", "out", "--no-ac-preview")
        check(f"sweep only {line}", max(preview)-min(preview) > 1.98 and
              len(fixed) == 2000 and max(abs(v-bias) for v in fixed) < 1e-6)
    actual = trace(sensor, ".5", "500", "out", "--no-ac-preview")
    check("explicit transient with sweep magnitude", actual == sweep)

    pulse = "V1 out 0 PULSE(0 5 1n 1n 1n 5n 10n)\nR1 out 0 1k\n"
    check("unresolved pulse edges", "Peaks may be missed" in run(pulse, "trace", "2e-6", "50"))
    check("resolved pulse edges", "Peaks may be missed" not in run(pulse, "trace", "2e-7", "50"))

    # Selecting with CLK already high must not advance the register.
    # The first selected rise is 3 us, the eighth is 17 us.
    for supply in (3.3, 5):
        register = (f"VCC rail 0 DC {supply}\nVclk clk 0 PULSE(0 {supply} 1u 1n 1n 1u 2u)\n"
                    f"Vcs cs 0 PULSE({supply} 0 1.5u 1n 1n 20u 40u)\n"
                    "X1 rail q clk cs rail 0 SHIFT_REGISTER\n")
        q = trace(register, "2e-5", "200", "q")
        check(f"selected shifts at {supply} V", len(q) == 8000 and max(q[:6700]) < .001 and
              all(abs(v-supply) < .001 for v in q[6900:]))
    cascade = ("VCC rail 0 DC 5\nVclk clk 0 PULSE(0 5 1u 1n 1n 1u 2u)\n"
               "Vd data 0 PULSE(0 5 0 1n 1n 2u 100u)\n"
               "X2 mid q clk 0 rail 0 SHIFT_REGISTER\nX1 data mid clk 0 rail 0 SHIFT_REGISTER\n")
    q = trace(cascade, "4e-5", "200", "q")
    check("reversed stage order and one-bit input", len(q) == 8000 and
          max(q[:6100]) < .001 and min(q[6250:6550]) > 4.99 and max(q[6700:]) < .001)

    drawn = trace("V1 in 0 DC 5\nR1 in 0 1k\n", "1e-4", "100", "i(V1)")
    check("source current convention", math.isclose(drawn[-1], -.005, rel_tol=1e-5))
    load = trace("V1 in 0 DC 5\nR1 in 0 1k\n", "1e-4", "100", "i(R1)")
    check("resistor current convention", math.isclose(load[-1], .005, rel_tol=1e-5))
    for model, sign in (("NPN", 1), ("PNP", -1)):
        stage = (f"V1 rail 0 DC {sign*5}\nR1 rail c 1k\n"
                 f"I1 0 b DC {sign*10}u\nQ1 c b 0 {model}\n.option electrical_only\n")
        ic = trace(stage, "1e-4", "100", "ic(Q1)")
        ib = trace(stage, "1e-4", "100", "ib(Q1)")
        check(model + " signed base current", math.isclose(ib[-1], sign*1e-5, abs_tol=1e-9))
        ir = trace(stage, "1e-4", "100", "i(R1)")
        check(model + " signed collector current", .0005 < sign*ic[-1] < .002 and
              math.isclose(ic[-1], ir[-1], abs_tol=1e-8))
    # Return to idle before the last sample. A final-value test misses the overload.
    hot = ("V1 rail 0 DC 15\nV2 b1 0 PULSE(0 3 0 1u 1u 400u 1m)\n"
           "R1 b1 b 1k\nR2 rail c 15\nQ1 c b 0 NPN\n")
    report = run(hot, "trace", ".001", "100")
    check("unrated BJT power", "BJT DISSIPATION" in report and "W mean rating unknown (peak" in report
          and "OVERLOAD" not in report)
    rated = hot.replace("NPN", "NPN PMAX=625m")
    report = run(rated, "trace", ".001", "100")
    check("average BJT overload", "W mean > 0.625 W" in report and "mean base" not in report)
    # Both transistor polarities can draw nearly all their power from
    # the base. The mean must include the pulse even after it ends. The base
    # carries 717 and 600 mA for 0.4 ms of each 1 ms, plus the two edges.
    for part, sign, mean in [("2N3904", 1, 287.6), ("2N3906", -1, 240.6)]:
        stress = (f"V1 b 0 PULSE(0 {sign*7.5} 0 1u 1u 400u 1m)\n"
                  f"Q1 0 b 0 {part}\n")
        report = run(stress, "trace", ".001", "100")
        base = re.search(r"mean base ([\d.]+) mA", report)
        check(f"{part} pulsed base overload", "BJT OVERLOAD" in report and
              base is not None and abs(float(base[1]) - mean) < .01*mean)
    check("power package", "BJT " not in run(rated.replace("625m", "10"), "trace", ".001", "100"))
    stage = "V1 rail 0 DC 10\nI1 0 b 500u\nQ1 rail b 0 NPN PMAX=625m\n"
    check("BJT nominal rating", "BJT OVERLOAD" not in run(stage, "solve"))
    check("BJT ambient derating", " > 0.325 W" in run(stage, "temp", "85"))
    # A large generic load must neither inherit a small-signal package
    # nor displace a smaller part that is actually over its own rating.
    mixed = stage + "I2 0 b2 5m\nQ2 rail b2 0 NPN\n"
    dc = run(mixed, "temp", "85")
    check("separate unrated and rated stages",
          "BJT OVERLOAD  Q1 " in dc and "BJT DISSIPATION  Q2 " in dc and
          all("Q2" not in line for line in dc.splitlines() if "OVERLOAD" in line))
    check("unrated below bench rating", "BJT DISSIPATION  Q1 " in
          run(stage.replace(" PMAX=625m", ""), "solve"))
    # A common base and collector have a combined current at the node.
    # Do not attribute it to the base spreading resistance.
    tied = run("V1 rail 0 1\nQ1 rail rail 0 NPN PMAX=1m\n", "solve")
    check("diode-connected BJT power", "BJT OVERLOAD" in tied and "base " not in tied)

    # A small change in junction slope moves both rails of this bias
    # multiplier. Check its DC offset, emitter drop and the trim range.
    output_pair = ("Vcc vcc 0 35\nVee vee 0 -35\nIbias vcc d1 10m\n"
                   "Q3 d1 bias d2 EM_NPN\nR1 d1 bias 1k\nR2 bias d2 1k\n"
                   "Vdrive d2 0 DC -755m SIN(-755m 4 1k)\n"
                   "Q4 vcc d1 e4 EM_NPN\nQ5 vee d2 e5 EM_PNP\n"
                   "RE1 e4 out 330m\nRE2 e5 out 330m\nRload out 0 8\n")
    idle = run(output_pair, "solve")
    check("fixed-slope bias multiplier",
          abs(volts(idle, "out") - .000566) < 2e-6 and
          abs(volts(idle, "e4") - volts(idle, "out") - .01084) < 10e-6)
    trim = run(output_pair.replace("bias 1k", "bias 1.1k"), "solve")
    check("bias multiplier trim", abs(volts(trim, "e4") - volts(trim, "out") - .02590) < 30e-6)
    fault = run(output_pair.replace("bias 1k", "bias 470"), "solve")
    check("bias multiplier low spread", abs(volts(fault, "d1") - volts(fault, "d2") - 1.0901) < .0002)
    report = run(output_pair, "trace-steps", ".001", "100")
    check("output pair time-weighted watts", "BJT OVERLOAD" not in report and
          "Q4 4.76 W mean rating unknown (peak 14.3 W)" in report and
          "Q5 4.83 W mean rating unknown (peak 14.6 W)" in report)
    for part, rail, base, emitter in [("Q4", "vcc", "d1", "e4"), ("Q5", "vee", "d2", "e5")]:
        lines = report.split("time (s)")[-1].split("\n\n")[0].splitlines()
        names = [rail, base, emitter, f"ic({part})", f"ib({part})", f"p({part})"]
        errors = []
        if lines and all(key in lines[0].split() for key in names):
            cols = [lines[0].split().index(key)+1 for key in names]
            for row in (s.split() for s in lines[1:] if s.strip()):
                vc, vb, ve, ic, ib, watts = [float(row[col]) for col in cols]
                errors.append(abs(watts - ((vc-ve)*ic + (vb-ve)*ib)))
        check(f"signed terminal watts {part}", len(errors) >= 4000 and max(errors) < 1e-7)

    def columns(source, duration, count, part="Q1"):
        output = run(source, "trace-steps", duration, count)
        lines = output.split("time (s)")[-1].split("\n\n")[0].splitlines()
        if "time (s)" not in output or f"heat({part})" not in lines[0].split():
            return output, None
        rows = [[float(x) for x in s.split()] for s in lines[1:] if s.strip()]
        table = dict(zip(["time"] + lines[0].split(), map(list, zip(*rows))))
        table["dt"] = [b-a for a, b in zip([0] + table["time"], table["time"])]
        return output, table

    def joules(table, name):
        return sum(w*dt for w, dt in zip(table[name], table["dt"]))

    for part, sign, rb, rc, leak in (("2N3904", 1, 9.2, .92, 2.6e-10), ("2N3906", -1, 11, 1.1, 2.2e-10)):
        # An edge on the collector of a transistor held off only moves
        # junction charge. All the heat is that current in the base and
        # collector resistances, plus collector leakage at up to 23 V, and a
        # complete cycle returns everything the junctions stored.
        edge = (f"V1 c 0 PULSE({sign} {sign*21} 1n 1n 1n 4n 40n)\n"
                f"V2 b 0 {-sign*2}\nQ1 c b 0 {part}\n")
        _, y = columns(edge, "20e-9", "50")
        check(f"{part} displacement power is not heat", y is not None and
              max(y["p(Q1)"]) > .4 and min(y["p(Q1)"]) < -.4 and
              max(y["heat(Q1)"]) < .2*max(y["p(Q1)"]) and
              all(-1e-10 < h - rb*ib*ib - rc*ic*ic < 24*leak
                  for h, ib, ic in zip(y["heat(Q1)"], y["ib(Q1)"], y["ic(Q1)"])))
        stored = sum(max(0, w)*dt for w, dt in zip(y["p(Q1)"], y["dt"])) if y else 0
        check(f"{part} reactive cycle energy", stored > 2e-10 and
              abs(joules(y, "p(Q1)") - joules(y, "heat(Q1)")) < .03*stored)
        # A 10 ns conduction pulse is real heat. The collector current is
        # the emitter drive less the base current, so watts follow from it.
        # R1 defines the emitter voltage before the pulse.
        pulse = (f"V1 c 0 {sign*10}\nI1 e 0 PULSE(0 {sign*.1} 1n 1n 1n 10n 100n)\n"
                 f"R1 e 0 10k\nQ1 c 0 e {part} PMAX=1m\n")
        for count in ("50", "100"):
            text, y = columns(pulse, "40e-9", count)
            peak = re.search(r"\(peak (\S+) W\)", text)
            check(f"{part} short conduction pulse {count}", y is not None and peak is not None and
                  1.07 < max(y["heat(Q1)"]) < 1.10 and
                  abs(float(peak[1]) - max(y["heat(Q1)"])) < .006 and
                  abs(joules(y, "p(Q1)") - joules(y, "heat(Q1)")) < .01*joules(y, "heat(Q1)"))

    # A blocking diode in a switching stage is charged and discharged every
    # cycle, which costs the source current but heats the part only by its
    # leakage. Terminal watts here peak near half a watt.
    for part, leak in (("1N4148", 2.52e-9), ("SCHOTTKY", 3.17e-5)):
        _, y = columns(f"V1 k 0 PULSE(0 20 1n 1n 1n 48n 100n)\nD1 0 k {part}\n",
                       "1e-6", "100", "D1")
        check(f"{part} junction charging is not heat", y is not None and
              max(abs(i) for i in y["i(V1)"]) > .01 and
              abs(max(y["heat(D1)"]) / (20*leak) - 1) < .01)
        # Deep reverse current is IS whatever the voltage.
        for bias in (2, 20, 80):
            _, y = columns(f"V1 k 0 DC {bias}\nD1 0 k {part}\n", "1e-6", "20", "D1")
            check(f"{part} leakage at {bias} V", y is not None and
                  abs(abs(y["i(V1)"][-1]) / leak - 1) < .05)
    # Reverse recovery hands stored charge back to the circuit, so terminal
    # power goes negative. A full cycle ends where it began and the two
    # energies have to agree.
    _, y = columns("V1 a 0 PULSE(5 -10 100n 1n 1n 200n 2u)\nR1 a k 500\nD1 k 0 1N4148\n",
                   "1.5e-6", "200", "D1")
    if y:
        y["p(D1)"] = [v*i for v, i in zip(y["k"], y["i(R1)"])]
    check("diode recovery energy", y is not None and min(y["p(D1)"]) < -.01 and
          min(y["heat(D1)"]) >= 0 and
          abs(joules(y, "p(D1)") / joules(y, "heat(D1)") - 1) < .02)
    # At DC nothing is stored: V = n VT ln(I/IS + 1), and heat is V times I.
    _, y = columns("I1 0 k DC 10m\nD1 k 0 1N4148\n", "1e-6", "20", "D1")
    check("diode conduction heat", y is not None and
          abs(y["heat(D1)"][-1] - .01*1.752*8.617333e-5*298.15*math.log(.01/2.52e-9 + 1)) < 1e-6)

    # A part with no series resistance is charged by an ideal rail within the
    # first step, so terminal watts there double when the step halves. None
    # of it is heat.
    empty = "V1 c 0 DC 15\nV2 b 0 DC 0\nQ1 c b 0 BC547B\n.option cold_start\n"
    _, y = columns(empty, "1e-6", "50")
    fixed = [columns(empty + ".option fixed_step\n", span, "50")[1] for span in ("20e-9", "40e-9")]
    check("cold-start impulse is not heat", y is not None and all(fixed) and
          y["p(Q1)"][0] > 1000 and max(y["heat(Q1)"]) < 1e-6 and
          1.8 < fixed[0]["p(Q1)"][0] / fixed[1]["p(Q1)"][0] < 2.2)
    # Where the model has resistance, the charging current does heat it. With
    # every junction and CC still at 0 V, each transistor is its RB and RC
    # meeting at the emitter. That network puts 16.73 A in Q5's collector and
    # 283.1 W in its resistances, an upper bound at any step size. It lasts
    # picoseconds, so the reported mean is still the sustained base overload.
    text, y = columns(TWO_STAGE + ".option cold_start\n", ".001", "50")
    peak = re.search(r"Q5 4\.92 W mean > 0\.625 W \(peak (\S+) W\)", text)
    check("cold-start charging current", y is not None and peak is not None and
          .93 < y["ic(Q5)"][0] / 16.73 < 1 and 240 < max(y["heat(Q5)"]) < 283.2 and
          abs(float(peak[1]) - max(y["heat(Q5)"])) < .6 and
          "Q2 5.34 W mean > 0.625 W" in text)
    check("cold-start sustained overload", y is not None and all(
        abs(y[f"heat({q})"][-1] - watts) < .002 and abs(y[f"p({q})"][-1] - y[f"heat({q})"][-1]) < 1e-6
        for q, watts in (("Q2", 5.3424), ("Q5", 4.9246))))

    # Typical curves in the public data sheets, read at 25 C and both
    # temperature extremes: h_FE and V_BE(on) at V_CE = 5 V (1 V for the
    # PNP), then V_BE(sat) and V_CE(sat) with a tenth of I_C in the base.
    curves = [("2N3904", 1, 5, {-40: [(1, 144, .791), (10, 139, .838), (100, 108, .895)],
                                25: [(1, 230, .668), (10, 223, .727), (100, 159, .797)],
                                125: [(1, 378, .471), (10, 351, .551)]},
               [(10, .761, .047), (50, .844, .088), (100, .891, .135)]),
              ("2N3906", -1, 1, {-40: [(1, 81.6, .795), (10, 90.5, .845)],
                                 25: [(1, 126, .662), (10, 138, .727)],
                                 125: [(1, 203, .464), (10, 211, .550)]},
               [(10, .770, .051), (50, .858, .093), (100, .906, .150)])]
    for part, sign, vce, active, saturated in curves:
        for celsius, points in active.items():
            deck = "".join(f"V{k} c{k} 0 DC {sign*vce}\nI{k} 0 b{k} DC {sign*ma*1e-3/gain}\nQ{k} c{k} b{k} 0 {part}\n"
                           for k, (ma, gain, _) in enumerate(points, 1))
            text = run(deck, "temp", str(celsius))
            for k, (ma, gain, vbe) in enumerate(points, 1):
                amps = re.search(rf"^\s+V{k}\s+(\S+) A through it", text, re.M)
                check(f"{part} gain at {ma} mA, {celsius} C", amps is not None and
                      abs(abs(float(amps[1])) / (ma*1e-3) - 1) < .1)
                check(f"{part} V_BE at {ma} mA, {celsius} C", abs(sign*volts(text, f"b{k}") - vbe) < .01)
        deck = "".join(f"I{k} 0 c{k} DC {sign*ma*1e-3}\nIB{k} 0 b{k} DC {sign*ma*1e-4}\nQ{k} c{k} b{k} 0 {part}\n"
                       for k, (ma, _, _) in enumerate(saturated, 1))
        text = run(deck, "solve")
        for k, (ma, vbe, vce_sat) in enumerate(saturated, 1):
            check(f"{part} saturation at {ma} mA", abs(sign*volts(text, f"b{k}") - vbe) < .02 and
                  abs(sign*volts(text, f"c{k}") - vce_sat) < .008)
    # The data sheet's storage time circuit at 10 mA: typically 160 and
    # 110 ns from the input edge to a tenth of the collector swing.
    for part, sign, typical in (("2N3904", 1, 160), ("2N3906", -1, 110)):
        clamp = "D1 0 x 1N4148\nD2 x b 1N4148\n" if sign > 0 else "D1 x 0 1N4148\nD2 b x 1N4148\n"
        _, y = columns(f"V1 in 0 PULSE({sign*10.9} {-sign*9.1} 5n 1n 1n 5u 10u)\nV2 vcc 0 {sign*3}\n"
                       f"R1 in b 10k\nR2 vcc c 275\nQ1 c b 0 {part}\nC1 c 0 4p\n{clamp}", "4e-7", "50")
        out = [sign*v for v in y["c"]] if y else []
        off = next((t for t, v in zip(y["time"], out) if v > out[0] + .1*(3 - out[0])), 0) if y else 0
        check(f"{part} storage time", abs((off - 5.1e-9) / (typical*1e-9) - 1) < .1)
    check("light BJT load", "BJT OVERLOAD" not in
          run(hot.replace("b1 b 1k", "b1 b 1MEG"), "trace", ".001", "100"))
    tank = ".option zero_inductors\nL1 out 0 10u\nC1 out 0 100p IC=.001\n"
    y = trace(tank, "2e-6", "500", "out")
    check("precharged LC energy", .00095 < max(y) <= .00101 and -.00101 <= min(y) < -.00095)
    # After 100 periods the lossless peak should still be 1 mV. With a
    # parallel resistance the envelope decays as exp(-t/(2*R*C)).
    lossless = trace(tank, "2e-5", "500", "out")
    check("lossless LC late swing", .000998 < max(lossless[-200:]) < .001002)
    lossy = trace(tank + "R1 out 0 50k\n", "1e-5", "500", "out")
    peak = max(range(max(0, len(lossy)-400), len(lossy)), key=lambda i: abs(lossy[i]))
    t_peak = (peak+1) * 1e-5 / 20000
    check("parallel RLC decay", len(lossy) == 20000 and
          math.isclose(abs(lossy[peak]), .001*math.exp(-t_peak/(2*50e3*100e-12)), rel_tol=.002))
    # With a resistive secondary the sign of K reverses both secondary
    # quantities, while the primary sees the same reflected impedance.
    pair = ("K1 l1 L2 {k}\nV1 in 0 SIN(0 1 1k)\nR1 in a 10\n"
            "L1 a 0 1m\nL2 b 0 2m\nR2 b 0 100\n")
    for signal, sign in (("b", -1), ("i(L2)", -1), ("i(L1)", 1)):
        plus, minus = (trace(pair.format(k=k), ".002", "100", signal) for k in (.8, -.8))
        check("signed mutual inductance " + signal,
              len(plus) == len(minus) and max(plus) > .001 and
              all(math.isclose(p*sign, m, abs_tol=1e-7) for p, m in zip(plus, minus)))
    relay = ("V1 rail 0 DC 12\nV2 in 0 PULSE(0 5 0 1n 1n 250u 500u)\n"
             "R1 in b 330\nQ1 c b 0 2N3904\nL1 rail a 100m\nR2 a c 100\nD1 c rail 1N4148\n")
    y = trace(relay, ".003", "400", "c")
    check("BJT flyback", 0 <= min(y) < .15 and 12.5 < max(y) < 13)

    def sweep(source, duration, count, mode="trace-dense"):
        output = run(source, mode, str(duration), str(count))
        if "time (s)" not in output or "skipped" in output:
            return None
        lines = output.split("time (s)")[1].split("\n\n")[0].splitlines()
        rows = [[float(x) for x in s.split()] for s in lines[1:] if s.strip()]
        return dict(zip(["time"] + lines[0].split(), map(list, zip(*rows))))

    def between(table, name, start, stop):
        return [v for t, v in zip(table["time"], table[name]) if start < t <= stop]

    # The Darlingtons at 10 mA and 5 V, as the curves of the MPSA14 and the MMBTA64 have them at 25 C, and the
    # rating of each package.
    for part, sign, gain, vbe, watts in (("NPN_DARLINGTON", 1, 101e3, 1.23, None), ("MPSA14", 1, 101e3, 1.23, .625),
                                         ("PNP_DARLINGTON", -1, 34e3, 1.26, None), ("MMBTA64", -1, 34e3, 1.26, .225)):
        pair = f"V1 c 0 DC {5*sign}\nI1 0 b DC {{amps}}\nQ1 c b 0 {part}{{more}}\n"
        text = run(pair.format(amps=sign*10e-3/gain, more=""), "temp", "25")
        amps = re.search(r"^\s+V1\s+(\S+) A through it", text, re.M)
        check(f"{part} at 10 mA", amps is not None and abs(abs(float(amps[1]))/10e-3 - 1) < .05 and
              abs(sign*volts(text, "b") - vbe) < .02)
        hot = run(pair.format(amps=sign*200e-3/gain, more=""), "temp", "25")
        check(f"{part} power rating", (f"> {watts} W" in hot) if watts else "rating unknown" in hot and "OVERLOAD" not in hot)
        check(f"{part} with a heatsink", "OVERLOAD" not in run(pair.format(amps=sign*200e-3/gain, more=" PMAX=5"), "temp", "25"))
    # The gain of the pair is BF as long as nothing else takes from it: no Early effect and far below IKF.
    text = run("V1 c 0 DC 5\nI1 0 b DC 10n\nQ1 c b 0 NPN_DARLINGTON BF=5k VAF=1MEG\n", "solve")
    amps = re.search(r"^\s+V1\s+(\S+) A through it", text, re.M)
    check("Darlington BF is the gain of the pair", amps is not None and abs(abs(float(amps[1]))/50e-6 - 1) < .01)
    # Each value that such a line takes moves a voltage while the pair switches, saturates and is run backwards. Some
    # only do beside another, and three only away from the temperature the values are for.
    beside = {"XTF": "ITF=.05", "VTF": "XTF=5 ITF=.05", "ITF": "XTF=5", "NE": "ISE=1e-12", "NC": "ISC=1e-10",
              "NK": "IKF=.05 IKR=1m", "EG": "TNOM=60", "XTI": "TNOM=60", "XTB": "TNOM=60"}
    values = ("IS=5e-14 BF=30k NF=1.1 BR=9 NR=1.1 VAF=20 VAR=5 IKF=.05 IKR=1m ISE=1e-12 NE=1.8 ISC=1e-10 NC=1.7 CJE=90p "
              "VJE=.6 MJE=.45 CJC=30p VJC=.6 MJC=.45 TF=3n XTF=5 VTF=3 ITF=.05 TR=100n EG=1.15 XTI=4 XTB=.5 TNOM=60 NK=.8")
    for part, on, off in (("NPN_DARLINGTON", "", "-"), ("PNP_DARLINGTON", "-", "")):
        circuit = (f"V1 s 0 PULSE({on}10 {off}4 20u 1u 1u 15u 100u)\nR1 s c 100\nV2 g 0 PULSE(0 {on}4 2u 20n 20n 6u 12u)\n"
                   f"R2 g b 10k\nQ1 c b 0 {part} {{}}\n")
        base, dead = {}, []
        for one in values.split():
            near = beside.get(one.split("=")[0], "")
            if near not in base:
                base[near] = sweep(circuit.format(near), 4e-5, 20)
            y, was = sweep(circuit.format(f"{near} {one}"), 4e-5, 20), base[near]
            if not y or not was or max(abs(p - q) for net in "cb" for p, q in zip(y[net], was[net])) < 1e-3:
                dead.append(one)
        check(f"{part} settings that do nothing: {' '.join(dead) or 'none'}", not dead)
    # What follows the name of a transistor counts in a file with a .param, too, and what does not is said.
    for option, low, high in ((" IKF=5m", .01, .03), (" IKF={roll}", .01, .03), ("", .09, .11)):
        text = run(f".param roll=5m\nV1 c 0 DC 5\nI1 0 b DC 1m\nQ1 c b 0 EM_NPN{option}\n", "solve")
        amps = re.search(r"^\s+V1\s+(\S+) A through it", text, re.M)
        check(f"transistor setting in a SPICE file:{option}", amps is not None and low < abs(float(amps[1])) < high)
    for size, says in (("2", 2), ("AREA=2", 2), ("AREA 2", 2), ("AREA=2 M=3", 6), ("AREA=0", 0), ("M=-2", -2)):
        check(f"transistor size is not left out in silence: {size}", f"the size {says} of Q1" in
              run(f".param x=1\nV1 c 0 DC 5\nI1 0 b DC 1m\nQ1 c b 0 EM_NPN {size}\n", "solve"))
    check("no more is what a transistor starts with", "OFF of Q1" in
          run(".param x=1\nV1 c 0 DC 5\nI1 0 b DC 1m\nQ1 c b 0 EM_NPN OFF\n", "solve"))
    # What stands before an = is a name, though the file has a parameter or a model that is called so.
    card = "* t\n.param {}\n.model QM NPN(IS=1f BF=100)\nV1 c 0 DC 5\nI1 0 b DC 10u\nQ1 c b 0 QM{}\n.end\n"
    check("a parameter with the name of a setting is no size", abs(volts(run(card.format("DTEMP=50", " DTEMP=0"), "solve"), "b") -
          volts(run(card.format("x=1", ""), "solve"), "b")) < 1e-9)
    for name in ("BF", "VAF"):
        text = run(f"* t\n.param x=1\n.model {name} NPN(IS=1f)\nV1 c 0 DC 5\nI1 0 b DC 1u\nQ1 c b 0 NPN_DARLINGTON {name}=50k\n.end\n", "solve")
        check(f"a model with the name of the setting {name}", volts(text, "b") > 1)
    # The body or the substrate can have a net of its own before the name of the part. The part stays what it is called.
    for param in ("", ".param unused=1\n"):
        for what, line, same_as, says in (
                ("PMOS with its body on the source", "M1 out 0 vdd vdd PMOS W=10u L=1u", "M1 out 0 vdd PMOS W=10u L=1u", None),
                ("PMOS with a body net", "M1 out 0 vdd 0 PMOS W=10u L=1u", "M1 out 0 vdd PMOS W=10u L=1u", "body"),
                ("PMOS_20M with its body on the source", "M1 out 0 vdd vdd PMOS_20M", "M1 out 0 vdd PMOS_20M", None),
                ("IRF9540N with its body on the source", "M1 out 0 vdd vdd IRF9540N", "M1 out 0 vdd IRF9540N", None),
                ("PNP with a substrate net", "Q1 out b vdd 0 2N3906\nR2 b 0 100k", "Q1 out b vdd 2N3906\nR2 b 0 100k", None),
                ("MOSFET of an unknown name", "M1 out vdd 0 NOSUCH", "M1 out vdd 0 NMOS", "NOSUCH"),
                ("JFET of an unknown name", "J1 vdd 0 out NOSUCH", "", "J1, a JFET with no model")):
            one, two = (run(f"* t\n{param}V1 vdd 0 DC 5\nR1 out 0 1k\n{x}\n", "solve") for x in (line, same_as))
            check(f"{what}{', in a SPICE file' if param else ''}",
                  abs(volts(one, "out") - volts(two, "out")) < 1e-6 and (says or "placed") in one)

    # A setting of 0 is one, and not a setting that is not there. IS goes as T to the power XTI and as exp(-EG/kT).
    vt, warm = 8.617333262e-5*348.15, 348.15/300.15
    for xti, eg in ((3, 1.11), (0, 1.11), (-2, 1.11), (3, 0), (2, .69)):
        grown = 1e-14*math.exp(xti*math.log(warm) + (warm - 1)*eg/vt)
        want = vt*math.log(1e-3/grown + 1)
        for what, line in (("diode", f"D1 b 0 DIODE IS=1e-14 XTI={xti} EG={eg} TNOM=27\n"),
                           ("diode card", f".temp 75\n.model DM D(IS=1e-14 XTI={xti} EG={eg} TNOM=27)\nD1 b 0 DM\n"),
                           ("transistor", f"Q1 b b 0 GP_NPN IS=1e-14 BF=1e6 XTI={xti} EG={eg} TNOM=27\n"),
                           ("transistor card", f".temp 75\n.model QM NPN(IS=1e-14 BF=1e6 XTI={xti} EG={eg} TNOM=27)\nQ1 b b 0 QM\n")):
            check(f"{what} with XTI={xti} and EG={eg} at 75 C",
                  abs(volts(run(f"* t\nI1 0 b DC 1m\n{line}", "temp", "75"), "b") - want) < 2e-5)
    hot = [volts(run(f"V1 c 0 DC 5\nI1 0 b DC 100n\nQ1 c b 0 NPN_DARLINGTON XTI={xti}\n", "temp", "75"), "b") for xti in (3, 0, -2)]
    for k, less in ((1, 3), (2, 5)):          # each of the two transistors by VT times the exponent times ln(T/T0)
        check(f"Darlington with XTI lower by {less}", abs((hot[k] - hot[0])/(2*vt*less*math.log(348.15/298.15)) - 1) < .03)
    # MJE=0 is a junction whose capacitance is the same at every voltage: V/R into C, for 0.1 V in 1 us at 1 uA.
    # A ramp of 0.1 V in 1 us pushes 1 uA through 10 pF, which is 0.1 V across 100 kohm.
    # The base inside a Darlington floats and amplifies that current, so there 0 has to do what 1e-6 does.
    def ramped(part, mjc):
        y = sweep(f"V1 s 0 PWL(0 0 40u 4)\nR1 s c 100k\nQ1 c 0 0 {part} CJC=10p {mjc} CJE=0 TF=0 TR=0\n", 4e-5, 100)
        return [a - b for t, a, b in zip(y["time"], y["s"], y["c"]) if t > 1e-5] if y else []
    drop = ramped("GP_NPN", "MJC=0")
    check("GP_NPN MJC=0", drop and max(abs(d - .1) for d in drop) < .002)
    none, little, usual = (ramped("NPN_DARLINGTON", s) for s in ("MJC=0", "MJC=1e-6", "MJC=.33"))
    check("NPN_DARLINGTON MJC=0", none and len(none) == len(little) == len(usual) and
          100*max(abs(a - b) for a, b in zip(none, little)) < max(abs(a - b) for a, b in zip(none, usual)))

    # A unijunction transistor lets a capacitor charge to ETA of its supply and a diode drop, and empties it. From
    # 0.6 V of a valley that is RC ln(1/(1 - ETA)) to a few percent, whatever the step.
    def falls(table, name, level):
        t, v = table["time"], table[name]
        return [t[k-1] + (t[k] - t[k-1])*(v[k-1] - level)/(v[k-1] - v[k]) for k in range(1, len(v)) if v[k-1] >= level > v[k]]
    for more, eta in (("", .655), (" ETA=.5", .5), (" ETA=.75 RBB=5k", .75)):
        periods = []
        for count in (50, 100, 250):
            y = sweep(f"V1 b2 0 DC 10\nR1 b2 e 100k\nC1 e 0 10n IC=0\nX1 b2 e 0 UJT{more}\n", 6e-3, count)
            at = falls(y, "e", 3.5) if y else []
            periods.append((at[-1] - at[1])/(len(at) - 2) if len(at) > 2 else math.nan)
        check(f"UJT oscillator{more}", all(abs(p/(1e-3*math.log(1/(1 - eta))) - 1) < .04 for p in periods) and
              max(periods)/min(periods) - 1 < .003)
    for rbb in (7e3, 5e3, 12e3):
        text = run(f"V1 b2 0 DC 10\nX1 b2 0 0 UJT{'' if rbb == 7e3 else f' RBB={rbb}'}\n", "temp", "25")
        amps = re.search(r"^\s+V1\s+(\S+) A through it", text, re.M)
        check(f"UJT with {rbb/1e3:g}k between its bases", amps is not None and abs(abs(float(amps[1]))*rbb/10 - 1) < .01)

    # An OTA puts out its bias current times tanh(V/2VT), up to 0.8 V below VCC and 0.6 V above VEE.
    thermal = 8.617333e-5*298.15
    for bias in (100e-6, 500e-6, 1e-3):
        text = run(f"V1 p 0 DC 10m\nI1 0 bias DC {bias}\nX1 p 0 out bias OTA\nR1 out 0 100\n", "temp", "25")
        check(f"OTA at {bias*1e6:g} uA", abs(volts(text, "out")/(100*bias*math.tanh(.01/2/thermal)) - 1) < .01)
    for more, high, low in (("", 14.2, -14.4), (" VCC=5 VEE=-3", 4.2, -2.4), (" VCC=40 VEE=20", 39.2, 20.6)):
        for drive, edge in ((.5, high), (-.5, low)):
            rest = 30 if low > 0 else 0
            text = run(f"V1 p m DC {drive}\nV2 m 0 DC {rest}\nI1 0 bias DC 500u\nX1 p m out bias OTA{more}\nR1 out m 1MEG\n", "temp", "25")
            check(f"OTA swing{more} at {drive} V", abs(volts(text, "out") - edge) < .1)

    # A PLL follows its input within its range, and stays at the end of the range for one outside. Whatever the step.
    # Its filter gets there with a time constant of (FMAX - FMIN)/(2 (2 pi FN)^2).
    def rate(more, hz, count, span=.12):
        y = sweep(f"V1 in 0 PULSE(0 5 0 1u 1u {.5/hz} {1/hz})\nX1 in out out lock PLL{more}\n", span, count)
        at = [t for t in falls(y, "out", 1.6) if t > span/2] if y else []
        return ((len(at) - 1)/(at[-1] - at[0]) if len(at) > 2 else math.nan), max(y["out"]) if y else math.nan
    for more, hz, follows, high in (("", 1e3, 1e3, 5), ("", 4e3, 4e3, 5), (" FMIN=2k FMAX=40k VDD=3.3 FN=500", 1e3, 2e3, 3.3),
                                    (" FMAX=2k", 4e3, 2e3, 5), (" FMIN=20k FMAX=40k FN=500 ZETA=1", 25e3, 25e3, 5)):
        for count in (100, 200, 400) if hz == 1e3 else (250,):
            got, top = rate(more, hz, count)
            check(f"PLL{more} at {hz:g} Hz, {count}", abs(got/follows - 1) < .005 and abs(top - high) < .01)
    # Its lock output is high while it follows and not while it cannot.
    for hz, locked in ((1e3, True), (4e3, False)):
        y = sweep(f"V1 in 0 PULSE(0 5 0 1u 1u {.5/hz} {1/hz})\nX1 in out out lock PLL FMAX=2k\n", .12, 250)
        late = [v for t, v in zip(y["time"], y["lock"]) if t > .1] if y else [math.nan]
        check(f"PLL lock at {hz:g} Hz", (sum(v > 2.5 for v in late) > .9*len(late)) == locked)

    # A real op-amp's settings, each where it is the only thing that matters
    def follower(more, source="V1 p 0 DC 0", rest=""):
        return volts(run(f"{source}\nX1 p out out REAL_OPAMP{more}\n{rest}R9 out 0 1MEG\n", "solve"), "out")
    for sign in (1, -1):
        check(f"REAL_OPAMP VOS={5*sign}m", abs(follower(f" VOS={5*sign}m") - 5e-3*sign) < 1e-6)
    for sign in (1, -1):                              # into the inputs, so that a resistor to ground drops below it
        check(f"REAL_OPAMP IBIAS={100*sign}n", abs(follower(f" IBIAS={100*sign}n", "R1 p 0 1MEG") + .1*sign) < 1e-3)
    check("REAL_OPAMP GAIN", abs(follower(" GAIN=1k CMRR=300", "V1 p 0 DC 1") - 1000/1001) < 1e-5)
    check("REAL_OPAMP CMRR", abs(abs(follower(" CMRR=60 GAIN=1G", "V1 p 0 DC 5") - 5) - 5e-3) < 1e-4)
    check("REAL_OPAMP ROUT", abs(follower(" ROUT=1k GAIN=1", "V1 p 0 DC 4", "R2 out 0 1k\n") - 4/3) < 1e-2)
    for drive, edge in ((1, 10.5), (-1, -3.5)):       # 1.5 V inside each supply
        text = run(f"V1 p 0 DC {drive}\nX1 p 0 out REAL_OPAMP VCC=12 VEE=-5\nR1 out 0 1MEG\n", "solve")
        check(f"REAL_OPAMP swing to {edge} V", abs(volts(text, "out") - edge) < .01)
    text = run("V1 s 0 DC 1\nR1 s p 1MEG\nX1 p 0 out REAL_OPAMP RIN=1MEG IBIAS=0\nR2 out 0 1MEG\n", "solve")
    check("REAL_OPAMP RIN", abs(volts(text, "p") - .5) < 1e-3)
    unity = ("V1 in 0 AC 1\nX1 in out out REAL_OPAMP GBW=2MEG\n")
    check("REAL_OPAMP GBW", abs(abs(ac(run(unity, "ac", "2e6"))) - 1/math.sqrt(2)) < .01)

    # A stage of gain G settles with a time constant of G/(2 pi GBW), whatever the step. The coarsest here is
    # 2.5 time constants of a follower.
    for gain in (1, 2, 10):
        tau = gain / (2*math.pi*10e6)
        rest = "R2 o fb 1m\n" if gain == 1 else f"R1 fb 0 1k\nR2 o fb {gain-1}k\n"
        for stop in (5e-6, 20e-6, 80e-6):
            y = sweep(f"V1 in 0 PULSE(0 {.04/gain} 200n 1p 1p 200u 400u)\n"
                      f"X1 in fb o REAL_OPAMP VOS=0 IBIAS=0 CMRR=300 GBW=10MEG SR=100 ROUT=0\n{rest}", stop, 50, "trace-steps")
            gap = max(abs(v/.04 - (1 - math.exp(-max(0, t-200e-9)/tau))) for t, v in zip(y["time"], y["o"])) if y else math.nan
            check(f"op-amp of gain {gain} settles as its bandwidth says, {stop*1e6:g} us run", gap < .006)
    for count in (50, 100, 250):
        for name in ("SR=3", "CCOMP=10p ISLEW=30u"):
            y = sweep(f"V1 in 0 PULSE(-5 5 1u 1n 1n 50u 100u)\nX1 in out out REAL_OPAMP {name}\nR1 out 0 10k\n", 6e-6, count)
            slope = [(t, v) for t, v in zip(y["time"], y["out"]) if 2e-6 < t <= 3.5e-6] if y else [(0, 0), (1, 0)]
            check(f"REAL_OPAMP {name}, {count}", abs((slope[-1][1] - slope[0][1])/(slope[-1][0] - slope[0][0])/3e6 - 1) < .02)

    # A gate pulse from 100 us to 200 us through R2. The gate drops VGT at
    # IGT, so 200 ohms gives about 21 mA and 600 ohms about 7 mA.
    def latch(load, gate, model="SCR", rail=10):
        return (f"V1 rail 0 DC {rail}\nR1 rail a {load}\n"
                f"Vg gs 0 PWL(0 0 100u 0 101u 5 200u 5 201u 0)\nR2 gs g {gate}\nX1 a g 0 {model}\n")

    y = sweep(latch(100, 200), 400e-6, 50)
    check("SCR blocks until triggered", y is not None and min(between(y, "a", 0, 100e-6)) > 9.99)
    check("SCR latches", y is not None and max(between(y, "a", 105e-6, 400e-6)) < .01)
    y = sweep(latch(100, 600), 400e-6, 50)
    check("SCR ignores a weak gate", y is not None and min(y["a"]) > 9.99)
    y = sweep(latch("2k", 200), 400e-6, 50)
    check("SCR drops out below holding current", y is not None and
          max(between(y, "a", 105e-6, 199e-6)) < .01 and y["a"][-1] > 9.9)
    y = sweep(latch(100, 200, rail=-10), 400e-6, 50)
    check("SCR blocks reverse voltage", y is not None and max(y["a"]) < -9.99)
    # VF is the drop at 1 A. It changes by VF/27 for each factor of e.
    y = sweep(latch(100, 200, "SCR VF=1.2"), 400e-6, 50)
    check("SCR forward drop", y is not None and
          abs(y["a"][-1] - 1.2 - 1.2/27*math.log((10 - y["a"][-1])/100)) < 1e-3)
    for amps, on in (("10m", True), ("9m", False)):
        text = run(f"V1 rail 0 DC 10\nR1 rail a 100\nI1 0 g DC {amps}\nX1 a g 0 SCR IGT=10m VGT=.7\n", "solve")
        check(f"SCR gate rating at {amps}", abs(volts(text, "g") - .7) < .004 and
              (volts(text, "a") < .01 if on else volts(text, "a") > 9.99))
    # An SCR fed from its own anode has no gate drive left once it is on.
    text = run("V1 rail 0 DC 10\nR1 rail a 100\nR2 a g 220\nX1 a g 0 SCR\n", "solve")
    check("SCR anode-fired operating point", volts(text, "a") < .01)

    hz, peak, alpha = 60, 100, math.pi/3
    fire = alpha / (2*math.pi*hz)
    y = sweep(f"V1 in 0 SIN(0 {peak} {hz})\nR1 in a 50\n"
              f"Vg gs 0 PULSE(0 5 {fire} 1u 1u 100u {1/hz})\nR2 gs g 200\nX1 a g 0 SCR\n", 2/hz, 100)
    mean = sum(between(y, "i(R1)", 1/hz, 2/hz))/2000*50 if y else math.nan
    check("SCR half-wave phase control", abs(mean / (peak/(2*math.pi)*(1 + math.cos(alpha))) - 1) < .003)
    rms = peak * math.sqrt((math.pi - alpha + math.sin(2*alpha)/2) / (2*math.pi))
    for level in (5, -5):
        y = sweep(f"V1 in 0 SIN(0 {peak} {hz})\nR1 in a 50\n"
                  f"Vg gs 0 PULSE(0 {level} {fire} 1u 1u 100u {.5/hz})\nR2 gs g 100\nX1 a g 0 TRIAC\n", 2/hz, 100)
        load = [50*i for i in between(y, "i(R1)", 1/hz, 2/hz)] if y else [math.nan]
        check(f"TRIAC phase control with {level} V gate",
              abs(math.sqrt(sum(v*v for v in load)/len(load)) / rms - 1) < .003 and
              abs(sum(load)/len(load)) < .1)
    # The usual dimmer. Until the DIAC breaks over, the capacitor charges
    # through R2 and the load from a sine, which has a closed form. The
    # other end of the DIAC rests at the gate, a few tenths above zero.
    y = sweep("V1 in 0 SIN(0 170 60)\nR1 in a 100\nR2 a c 22k\nC1 c 0 100n\n"
              "X1 c g DIAC VBO=30\nX2 a g 0 TRIAC\n", 3/hz, 400)
    k = next((k for k, i in enumerate(y["i(R1)"]) if i > .2), 0) if y else 0
    fired = y["time"][k] if k else math.nan
    w, tau = 2*math.pi*hz, 22.1e3*100e-9
    low, high = 0, 1/(4*hz)
    for _ in range(60):
        t = (low + high) / 2
        v = 170/(1 + (w*tau)**2)*(math.sin(w*t) - w*tau*math.cos(w*t) + w*tau*math.exp(-t/tau))
        low, high = (t, high) if k > 9 and v < 30 + y["g"][k-9] else (low, t)
    check("DIAC breakover fires a TRIAC", abs(fired - low) < 1.5e-5)
    halves = [between(y, "i(R1)", k*.5/hz, (k + 1)*.5/hz) for k in range(6)] if y else []
    check("DIAC and TRIAC dimmer fires every half cycle", bool(halves) and
          all(max(s*i for i in half) > 1 for half, s in zip(halves, (1, -1)*3)))
    check("DIAC empties the timing capacitor", y is not None and
          max(abs(v) for v in between(y, "c", fired + 1e-4, .5/hz)) < 2)
    # One trigger must give one half cycle even when the current passes
    # straight over the holding band between two steps.
    y = sweep(".option fixed_step\nV1 in 0 SIN(0 100 60)\nR1 in a 10\n"
              "Vg gs 0 PWL(0 0 4m 0 4.1m 5 5m 5 5.1m 0)\nR2 gs g 100\nX1 a g 0 TRIAC\n", 20/hz, 50)
    check("TRIAC commutates on a coarse step", y is not None and
          max(between(y, "i(R1)", 0, 8e-3)) > 9 and
          max(abs(i) for i in between(y, "i(R1)", 9e-3, 1)) < 1e-6)
    # R = wL. Current outlasts the supply half cycle until
    # sin(b - phi) = sin(a - phi) exp((a - b)/tan(phi)).
    phi, low, high = math.pi/4, math.pi, 2*math.pi
    for _ in range(60):
        mid = (low + high) / 2
        if math.sin(mid - phi) > math.sin(alpha - phi)*math.exp((alpha - mid)/math.tan(phi)):
            low = mid
        else:
            high = mid
    y = sweep(f"V1 in 0 SIN(0 {peak} {hz})\nR1 in m 10\nL1 m a {10/(2*math.pi*hz)}\n"
              f"Vg gs 0 PULSE(0 5 {fire} 1u 1u 100u 1)\nR2 gs g 200\nX1 a g 0 SCR\n", 1/hz, 100)
    end = max([t for t, i in zip(y["time"], y["i(L1)"]) if i > .02] or [0]) if y else math.nan
    check("SCR inductive extinction angle", abs(end*2*math.pi*hz - low) < .01)
    check("SCR inductive turn-off voltage", y is not None and max(abs(v) for v in y["a"]) < 1.2*peak)

    # A charged capacitor held up only by leakage. The matrix carries its
    # 1.7e7 S beside 1e-9 S, and nothing moves, whatever the step.
    y = sweep(".option fixed_step\nV1 v 0 DC 5\nR1 v p 1G\nR2 p 0 3G\nR3 v n 3G\nR4 n 0 1G\nC1 p n 100u\n", 4e-9, 10)
    check("floating capacitor keeps its level", y is not None and
          max(abs(v - y[k][0]) for k in "pn" for v in y[k]) < 1e-6 and
          abs(y["p"][-1] - 3.75) < .01 and abs(y["n"][-1] - 1.25) < .01)
    # A doubler. Both switch pairs are open between phases, and each cycle
    # shares C1 at twice the input with C2. Leakage gives C2 a small start.
    y = sweep("V1 in 0 DC 5\nVa pa 0 PULSE(0 5 0 1n 1n 400n 1u)\nVb pb 0 PULSE(0 5 500n 1n 1n 400n 1u)\n"
              "XS1 in p pa PUMP_SWITCH\nXS2 n 0 pa PUMP_SWITCH\nXS3 in n pb PUMP_SWITCH\nXS4 p out pb PUMP_SWITCH\n"
              "C1 p n 100n\nC2 out 0 1u\nR1 out 0 10meg\n", 8e-6, 50)
    ends = [between(y, "out", k*1e-6 + .95e-6, k*1e-6 + 1e-6)[-1] for k in range(8)] if y else [0]
    check("charge pump output each cycle", y is not None and
          all(abs(v - 10 + (10 - y["out"][0]) * 1.1**-(k + 1)) < .002 for k, v in enumerate(ends)))

    # A tank with a Q of 1000 loses 14.5 % of its swing in 50 cycles.
    # Anything more is the integration method's own damping.
    tank = 2*math.pi*math.sqrt(1e-3*1e-9)
    y = sweep(".option fixed_step\nV1 in 0 PULSE(0 1 0 1n 1n 1 2)\nR1 in a 1\nL1 a b 1m\nC1 b 0 1n\n", 50*tank, 125)
    swing = max(between(y, "b", 49*tank, 50*tank)) - 1 if y else 0
    check("high-Q tank keeps its swing", abs(swing / math.exp(-math.pi*49.5/1000) - 1) < .01)
    # A ramp through 1 kohm into 1 uH: the coil's voltage is a flat 1 V, then
    # 0.9 V or -1 V from the corner on. It settles in 1 ns, a tenth of a step.
    for name, slope in (("small", .9), ("full", -1)):
        y = sweep(f".option fixed_step\nV1 s 0 PWL(0 0 1u 1k 2u {1000 + 1000*slope})\nR1 s a 1k\nL1 a 0 1u\n", 1.9e-6, 5)
        check(f"coil voltage does not ring after a {name} corner", y is not None and
              all(abs(v - (1 if t < 1.0001e-6 else slope)) < .02
                  for t, v in zip(y["time"], y["a"]) if t > 2e-8 and abs(t - 1e-6) > 1.2e-8))
    # A 119 MHz ring drawn with eight points a cycle looks like a string of
    # jumps. Damping it as one took 8 % off a peak that is 3.7917 V exactly.
    y = sweep(".option fixed_step\nV1 s 0 PWL(0 0 1n 3.3)\nR1 s tip 50\nC1 tip c 12p\n"
              "L1 c 0 150n DCR=1\n", 2e-6, 50)          # 1 ns a step
    check("coarsely drawn ring keeps its peak", y is not None and abs(max(y["tip"]) - 3.7917) < .05)
    # Joining a full capacitor to an empty equal one moves the charge in a
    # picosecond. Seen from either one alone the step looks slow enough.
    y = sweep(".option fixed_step\nC1 a 0 1n IC=1\nC2 b 0 1n IC=0\nR1 a b 1m\nR2 a 0 1meg\n", 2e-7, 1)
    check("joined capacitors settle at once", y is not None and
          all(abs(v - .5) < .001 for n in "ab" for v in y[n][2:]))
    # A ramp launched in the very first step reaches the far end as a ramp.
    line = "V1 s 0 PWL(0 0 {rise} 1)\nR1 s a 50\nT1 a b 50 {delay}\nR2 b 0 {load}\n"
    y = sweep(".option fixed_step\n" + line.format(rise="1n", delay="5.5n", load=50), 2e-6, 50)
    check("cable delays the first ramp", y is not None and
          all(abs(v - .5 * min(1, max(0, (t - 5.5e-9) / 1e-9))) < 1e-6 for t, v in zip(y["time"], y["b"])))
    # 10,000 steps inside one delay used to push the launch out of the record.
    y = sweep(".option fixed_step\n" + line.format(rise="1n", delay="500n", load="1g"), 1e-6, 500)
    check("cable keeps a long record", y is not None and y["time"][-1] > .99e-6 and
          all(abs(v - (t > 5.01e-7)) < 1e-3 for t, v in zip(y["time"], y["b"]) if abs(t - 5.005e-7) > 1e-9))
    # Oscillators that time themselves by crossing a level. The step here is 1/20 of a cycle or so,
    # and finding each crossing only to within a step used to make them up to 10 % slow or fast.
    def period(source, node, level, duration, count):
        y = sweep(source, duration, count)
        if y is None:
            return 0
        t, v = y["time"], y[node]
        up = [a + (level - p) / (q - p) * (b - a) for a, b, p, q in zip(t, t[1:], v, v[1:]) if p < level <= q]
        return (up[-1] - up[1]) / (len(up) - 2) if len(up) > 5 else 0
    # Charge from 1/3 V towards 1 V through 1k, dump at 2/3 V into 1 ohm.
    r, g = 1000, 1 / 1000 + 1 / 1
    low = 1 / 1000 / g
    want = r * 1e-6 * math.log(2) + 1e-6 / g * math.log((2/3 - low) / (1/3 - low))
    got = period("V1 v 0 DC 1\nR1 v c 1k\nC1 c 0 1u IC=0\n"
                 "X1 c 0 c ANALOG_SWITCH VON=0.6666666667 VOFF=0.3333333333 RON=1 ROFF=1t\n", "c", .5, .07, 50)
    check("switch oscillator keeps time", abs(got / want - 1) < 2e-4)
    got = period("V1 v 0 DC 5\nR1 v d 1k\nR2 d c 10k\nC1 c 0 1u IC=0\nX1 v 0 c c o TIMER_555\n"
                 "X2 d 0 q ANALOG_SWITCH VON=2.5 RON=1m ROFF=1t\nX3 o q NOT_GATE\n", "c", 2.5, .2, 50)
    want = 1e-6 * math.log(2) * (11e3 + 10e3)
    check("555 oscillator keeps time", abs(got / want - 1) < 2e-3)
    got = period("X1 c o SCHMITT_INVERTER\nR1 o c 10k\nC1 c 0 100n IC=0\n", "c", 2.5, .04, 50)
    check("Schmitt inverter oscillates", 0 < got < 2e-3)
    # Three inverters in a ring: each edge goes round twice a cycle, so six delays.
    got = period("".join(f"X{k} {a} {b} NOT_GATE TPD=10n\n" for k, a, b in ((1, "a", "b"), (2, "b", "c"), (3, "c", "a"))) +
                 "R1 a 0 1meg\nR2 b 0 1meg\nR3 c 0 1meg\n", "a", 2.5, 2e-6, 50)
    check("ring of gates keeps time", abs(got / 60e-9 - 1) < 1e-4)
    def crossings(pulse):
        y = sweep(f"V1 a 0 PWL(0 0 100n 0 101n 5 {100 + pulse}n 5 {101 + pulse}n 0)\nX1 a b NOT_GATE TPD=20n\n"
                  "R1 b 0 1meg\n", 4e-7, 50)
        if y is None:
            return None
        t, v = y["time"], y["b"]
        return [.5 * (a + b) for a, b, p, q in zip(t, t[1:], v, v[1:]) if (p < 2.5) != (q < 2.5)]
    got = crossings(50)
    check("gate delays a pulse whole", got is not None and len(got) == 2 and
          abs(got[0] - 120.5e-9) < 1e-9 and abs(got[1] - 170.5e-9) < 1e-9)
    check("gate swallows a pulse shorter than its delay", crossings(10) == [])
    # Clocked parts. An RC on the output turns a late edge into a wrong voltage at every later sample.
    def times(deck, edges, r_out=100, span=8e-6, tol=2e-4):
        y = sweep(deck + "Rf q f 1k\nCf f 0 1n\n", span, 50)
        if y is None:
            return False
        tau, edges, worst = (1000 + r_out) * 1e-9, edges + [(math.inf, 0)], 0
        at, volts, drive, k = 0, 0, 0, 0
        for t, v in zip(y["time"], y["f"]):
            while edges[k][0] <= t:
                volts = drive + (volts - drive) * math.exp((at - edges[k][0]) / tau)
                (at, drive), k = edges[k], k + 1
            worst = max(worst, abs(v - drive - (volts - drive) * math.exp((at - t) / tau)))
        return y["time"][-1] > .99 * span and worst < tol
    clock = "Vc ck 0 PULSE(0 5 1u 10n 10n 490n 1u)\nVh h 0 DC 5\nVl l 0 DC 0\n"
    halves = [((k + 1.005) * 1e-6, 5 * (k % 2 == 0)) for k in range(7)]
    check("D flip-flop halves a clock", times(clock + "X1 qn ck q qn D_FLIPFLOP\n", halves))
    check("T flip-flop halves a clock", times(clock + "X1 ck q qn T_FLIPFLOP\n", halves))
    check("JK flip-flop toggles, then sets", times(
        clock + "Vk k 0 PWL(0 5 4.5u 5 4.51u 0)\nX1 h ck k q qn JK_FLIPFLOP\n", halves[:5]))
    data = clock + "Vd d 0 PWL(0 0 1.5u 0 1.51u 5 2.5u 5 2.51u 0)\n"
    check("a late clock still shifts one bit at a time", times(
        data + "X1 d ck a an D_FLIPFLOP\nX2 ck x NOT_GATE\nX3 x late NOT_GATE\nX4 a late q qn D_FLIPFLOP\n",
        [(3.005e-6, 5), (4.005e-6, 0)]))
    check("SR latch answers at the crossing", times(
        "Vs s 0 PWL(0 0 1u 0 2u 4 3u 0)\nVr r 0 PWL(0 0 4u 0 5u 3 6u 0)\nX1 s r q SR_LATCH\n",
        [(1.625e-6, 5), (4e-6 + 2.5/3 * 1e-6, 0)]))
    count = clock + "Vr r 0 PWL(0 0 6.2u 0 6.21u 5 6.3u 5 6.31u 0)\nX1 ck r "
    check("counter counts", times(count + "q b c d cy COUNTER MOD=3\n",
                                  [(1.005e-6, 5), (2.005e-6, 0), (4.005e-6, 5), (5.005e-6, 0), (7.005e-6, 5)]))
    check("counter carries", times(count + "a b c d q COUNTER MOD=3\n",
                                   [(3.005e-6, 5), (4.005e-6, 0), (6.005e-6, 5), (6.205e-6, 0)]))
    check("one-shot ignores a second trigger", times(
        clock + "X1 ck q qn ONE_SHOT WIDTH=1.7u\n",
        [((k + 1.005) * 1e-6 + 1.7e-6 * down, 5 * (not down)) for k in (0, 2, 4, 6) for down in (0, 1)][:7]))
    # 1 MHz rising to 1.5 MHz: the phase after t is 1e6 t + 1e6 t^2 / 32e-6 turns, and it flips each half.
    check("VCO keeps its phase", times(
        "Vv v 0 PWL(0 0 8u 0.5)\nX1 v q 0 VCO 1MEG 1MEG\n",
        [((math.sqrt(1 + .0625 * k) - 1) * 16e-6, 5 * (k % 2)) for k in range(1, 20)], r_out=1))
    y = sweep("Vh h 0 DC 5\nVl l 0 DC 0\nVx x 0 DC 3.1\nX1 h l l ma MUX\nX2 h l h mb MUX\n"
              "X3 h h da db DEMUX\nX4 h h sa ca HALF_ADDER\nX5 h h h sb cb FULL_ADDER\nX6 h l h sc cc FULL_ADDER\n"
              "X7 h ta h TRISTATE\nX8 h tb l TRISTATE\nR8 tb 0 1k\nX9 x h a0 a1 ADC\nX10 l h dac h DAC\n"
              "X11 h l l h s0 s1 s2 s3 s4 s5 s6 BCD_DECODER\nX12 h l z zn D_FLIPFLOP VDD=3.3\n"
              "X13 h l l h p0 p1 p2 p3 p4 p5 p6 BCD_DECODER HIGH=1\nX14 l h l h x0 x1 x2 x3 x4 x5 x6 BCD_DECODER HEX=1\n"
              "X15 l h l h y0 y1 y2 y3 y4 y5 y6 BCD_DECODER\n", 1e-6, 50)
    want = {"ma": 5, "mb": 0, "da": 0, "db": 5, "sa": 0, "ca": 5, "sb": 5, "cb": 5, "sc": 0, "cc": 5, "ta": 5, "tb": 0,
            "a0": 0, "a1": 5, "dac": 2.5, "s3": 0, "s4": 5, "z": 0, "zn": 3.3,
            "p3": 5, "p4": 0, "x0": 0, "x3": 5, "y0": 5, "y3": 0}      # 9, and 10 as an A and as the 74LS247 draws it
    check("selectors, adders and converters", y is not None and
          all(abs(v - want[node]) < 1e-6 for node in want for v in y[node]))
    # Charge stored inside a device, against the same circuit worked out here. w = 2 pi 100k.
    def follows(deck, node, slope, start, tol):
        y = sweep(deck, 2e-5, 50)
        if y is None:
            return False
        w, at, v, worst = 2e5 * math.pi, 0, start, 0
        for t, got in zip(y["time"], y[node]):
            h = (t - at) / 20
            for _ in range(20):
                a = slope(math.sin(w * at), v)
                b = slope(math.sin(w * (at + h/2)), v + h/2 * a)
                c = slope(math.sin(w * (at + h/2)), v + h/2 * b)
                v += h/6 * (a + 2*b + 2*c + slope(math.sin(w * (at + h)), v + h * c))
                at += h
            worst = max(worst, abs(got - v))
        return worst < tol
    check("gate charge follows a sine", follows(
        "Vs in 0 SIN(0 5 100k)\nR1 in g 1k\nM1 0 g 0 NMOS CGS=1n CGD=1f VTO=100\n", "g",
        lambda s, v: (5 * s - v) * 1e6, 0, 1e-3))
    check("junction charge follows a sine", follows(
        "Vs in 0 SIN(6 5 100k)\nR1 in k 1k\nD1 0 k DIODE IS=1e-18 CJO=1n VJ=0.75 M=0.5 TT=0\n", "k",
        lambda s, v: (6 + 5 * s - v) * 1e6 * math.sqrt(1 + v / .75), 6, 2e-3))
    # The carriers in a forward junction are worth TT times its current, and keep it on until reverse
    # current has carried them away. Integrating q' = i - q/TT by hand gives 0.567 us here.
    y = sweep("I1 0 a DC 5m\nVs s 0 PULSE(0 -10 1u 1n 1n 20u 40u)\nR1 s a 1k\n"
              "D1 a 0 DIODE IS=1e-14 N=1 CJO=1p TT=1u\n", 4e-6, 200)
    if y is not None:
        off = next((t for t, v in zip(y["time"], y["a"]) if t > 1e-6 and v < 0), 0) - 1e-6
    check("stored carriers hold a diode on", y is not None and abs(off - .5673e-6) < 1e-9)
    # Nobody asked for adaptive steps here. A carrier faster than the samples still comes out right, and
    # one far too fast for them gives way instead of stopping the run.
    y = sweep("V1 in 0 SIN(0 1 3.3MEG)\nR1 in a 1k\nC1 a 0 48.2288p\n", 1e-3, 5)
    check("a signal between the samples is followed", y is not None and
          max(y["a"]) > .69 and max(abs(v - math.sqrt(.5)*math.sin(6.6e6*math.pi*t - math.pi/4))
                                   for t, v in zip(y["time"], y["a"]) if t > 2e-6) < 1e-3)
    # Two samples a cycle: the source is at zero every time anyone looks.
    y = sweep("V1 in 0 SIN(0 1 1MEG)\nR1 in a 1k\nC1 a 0 1n\n", 1e-3, 25)
    w = 2*math.pi
    check("a signal in step with the samples is followed", y is not None and
          max(abs(v - (math.sin(w*t*1e6) - w*math.cos(w*t*1e6))/(1 + w*w))
              for t, v in zip(y["time"], y["a"]) if t > 2e-5) < 1e-3)
    log = run("V1 in 0 SIN(0 1 20G)\nR1 in a 1k\nC1 a 0 .05p\n", "trace-dense", "5e-5", "1")
    check("a signal too fast to follow is reported",
          "FAILED" not in log and re.search(r"[1-9]\d* accuracy-limited", log) is not None)
    # Error control is on by default and reports itself. A fixed step does not have it.
    rc = "V1 in 0 SIN(0 1 1k)\nR1 in a 1k\nC1 a 0 100n\n"
    check("error control is the default", "Adaptive:" in run(rc, "trace-dense", "2e-3", "5") and
          "Adaptive:" not in run(".option fixed_step\n" + rc, "trace-dense", "2e-3", "5"))
    # The charge under a gate starts to flow quickly when the channel forms. Steps damped for that lose
    # accuracy, and have to be short enough to make up for it. This used to be 27 mV off.
    fet = "KP=1m LAMBDA=0.01 W=2m L=2u TOX=20n CGSO=100p CGDO=200p"
    gate = (f"Vdd vdd 0 5\nVin in 0 PULSE(0 5 1u 250n 250n 4u 12u)\nMP out in vdd PMOS VTH=-1 {fet}\n"
            f"MN out in 0 NMOS VTH=1 {fet}\nCL out 0 100p\n")
    rough, fine = (sweep(gate, 8e-6, n, "trace-steps") for n in (10, 1000))
    worst = 1
    if rough is not None and fine is not None:
        k, worst = 0, 0
        for t, v in zip(rough["time"], rough["out"]):
            while k + 2 < len(fine["time"]) and fine["time"][k+1] < t:
                k += 1
            a, b = fine["time"][k:k+2]
            p, q = fine["out"][k:k+2]
            worst = max(worst, abs(v - p - (q - p)*(t - a)/(b - a)))
    check("a transistor turning on is followed closely", worst < 6e-3)
    # A comparator with feedback to its + input meets its balance point exactly. It has to flip there. It starts
    # balanced, and may fall to either side, so the second period is the one to look at.
    y = sweep(".option adaptive\nV1 in 0 SIN(2.5 1.5 1k)\nX1 p in out OPAMP_5V\nR1 out p 40k\nR2 p r 10k\n"
              "V2 r 0 DC 2.5\nC1 out 0 1p\n", 2e-3, 100, "trace-steps")
    if y is not None:
        flips = [t - 1e-3 for t, a, b in zip(y["time"][1:], y["out"], y["out"][1:])
                 if t > 1e-3 and (a - 2.5)*(b - 2.5) < 0]
        # It needs 50 uV, 5 V over a gain of 100,000, to hold the upper rail.
        level = [math.asin((.5 - 5e-5)/1.5)/(2e3*math.pi), .5e-3 + math.asin(.5/1.5)/(2e3*math.pi)]
    check("a comparator flips at its threshold", y is not None and len(flips) == 2 and
          all(abs(a - b) < 1e-9 for a, b in zip(flips, level)))
    # The same with ripple on the input and fine samples, from the upper rail. A flip straight after much longer
    # steps must not pass for a slow change.
    y = sweep("V1 in 0 SIN(2.5 1.5 1k)\nV2 n 0 SIN(0 100m 50k)\nE1 x in n 0 1\nX1 p x out OPAMP_5V\n"
              "R1 out p 40k\nR2 p r 10k\nV2B r 0 DC 2.5\n.ic V(p)=3\n", 6e-4, 96, "trace-steps")
    found = []
    if y is not None:
        found = [(a, b) for a, b, c, d in zip(y["time"], y["time"][1:], y["out"], y["out"][1:]) if (c - 2.5)*(d - 2.5) < 0]

    def ripple(t):
        return 1.5*math.sin(2e3*math.pi*t) + .1*math.sin(1e5*math.pi*t)
    # Up to 3 V less the 50 uV that hold the upper rail, down to 2 V.
    want = []
    for level, t, sign in ((.5 - 5e-5, 4.2e-5, 1), (-.5, 5.4e-4, -1)):
        while sign*ripple(t) < sign*level:
            t += 1e-9
        want.append(t)
    check("a flip after long steps is still found", len(found) == 2 and all(
        b - a < 1e-11 and abs(b - t) < 2e-9 for (a, b), t in zip(found, want)))
    # No feedback, so the output is the input times 100,000 between the rails and nothing else.
    y = sweep("V1 a 0 SIN(0 200u 1k)\nR1 a 0 1k\nX1 a 0 out OPAMP\nR2 out 0 10k\n", 1e-3, 50, "trace-steps")
    check("an op-amp leaves its rail where it should", y is not None and
          max(abs(v - min(15, max(-15, 1e5*a))) for a, v in zip(y["a"], y["out"])) < 1e-4)
    # One input of an instrumentation amplifier is far out of range. Its two output rails and the one
    # amplifier still in control have to be found together: 15 V through 10k and 1k into a virtual ground.
    amp = ("V1 a 0 SIN(0 .1 1k)\nV2 b 0 1000\nX1 a m1 o1 OPAMP\nX2 b m2 o2 OPAMP\nRG m1 m2 1k\n"
           "R1 o1 m1 10k\nR2 o2 m2 10k\nR3 o1 p 10k\nR4 o2 q 10k\nX3 q p out OPAMP\nRF p out 10k\nR5 q 0 10k\n")
    y = sweep(amp, 1e-3, 5)
    check("amplifiers on their rails settle together", y is not None and max(
        max(abs(v - (11*a - (150 + 100*a)/11)), abs(q - 15), abs(r - 15)) for a, v, q, r in
        zip(y["a"], y["o1"], y["o2"], y["out"])) < 2e-3)
    y = sweep("V1 v 0 DC 1\nR1 v c 1k\nC1 c 0 1u IC=0\n", 4e-3, 50)
    check("a charged start has no lag", y is not None and
          max(abs(v - (1 - math.exp(-t / 1e-3))) for t, v in zip(y["time"], y["c"])) < 1e-6)
    # Second order: half the step, a quarter of the error.
    def lag(groups):
        y = sweep(".option fixed_step\nV1 in 0 SIN(0 1 1k)\nR1 in a 1k\nC1 a 0 100n\n", 2e-3, groups)
        w = 2*math.pi*1e3*1e-4
        return max(abs(v - (math.sin(2e3*math.pi*t) - w*math.cos(2e3*math.pi*t) + w*math.exp(-t/1e-4))/(1 + w*w))
                   for t, v in zip(y["time"], y["a"])) if y else math.nan
    check("half the step gives a quarter of the error", lag(80) / lag(160) > 3.5)

    def amps(output, name):
        v = re.search(r"^\s+" + re.escape(name) + r"\s+(\S+) A through it", output, re.M)
        return float(v[1]) if v else math.nan

    def volts_of(output, name):
        return volts(output, name) if "met its step tolerance" in output else math.nan

    def near(output, name, value, part=1e-5):
        return "met its step tolerance" in output and abs(volts(output, name) - value) <= part*abs(value)

    # A block with a parameter that the call replaces, an expression, and a pin that is called GND. 4 (3 - 1)
    # above the 1 V on that pin, then 50 and 50 ohms.
    block = ("* block\n.param rl=2k\n.subckt gain in out GND params: k=2 ro={100/2}\nE1 x GND VALUE={k*V(in,GND)}\n"
             "R1 x out {ro}\n.ends gain\nV1 a 0 3\nV2 g 0 1\nX1 a b g gain params: k=4\nRL b 0 {rl-50*39}\n.end\n")
    check("a SPICE block with parameters", near(run(block, "solve"), "b", 4.5))
    commas = ("* commas\n.param rl=2k, half=.5\n.subckt gain in out PARAMS:k=2, ro=75\nE1 x 0 VALUE={k*V(in)}\n"
              "R1 x out {ro}\n.ends\nV1 a 0 3\nX1 a b gain PARAMS:k=4, ro={100*half}\nRL b 0 {rl-39*50}\n.end\n")
    check("parameters with commas between them", near(run(commas, "solve"), "b", 6))
    # Longer than a part can hold, with brackets to take out and without.
    terms = [(k, k/64) for k in range(1, 41)]
    long = "+".join(f"{k}*max(V(a)-{x},0)*V(b,0)" for k, x in terms)
    flat = "-".join(f"{k}*V(a)*V(b,0)" for k, _ in terms)
    many = "abs(" + "+".join(f"V(a,n{k})" for k in range(30)) + ")"
    for name, text, want in (("in brackets", long, 2*sum(k*max(.5 - x, 0) for k, x in terms)),
                             ("without brackets", flat, 1 - sum(k for k, _ in terms[1:])),
                             ("inside a condition", f"if({flat}<-817,{long},7)", 2*sum(k*max(.5 - x, 0) for k, x in terms)),
                             ("with 31 voltages in it", many, 30*.25)):
        text = (f"* long\nV1 a 0 .5\nV2 b 0 2\nE1 o 0 VALUE={{{text}}}\nR1 o 0 1k\nV3 c 0 .25\n" +
                "".join(f"R1{k} c n{k} 1k\n" for k in range(30)) + ".end\n")
        check("a formula too long for one part, " + name, near(run(text, "solve"), "o", want))
    poly = "* poly\nV1 a 0 1\nV2 b 0 2\nE1 o 0 POLY(2) a 0 b 0 1 2 3 4 5 6\nR1 o 0 1k\n.end\n"
    check("a POLY source of two voltages", near(run(poly, "solve"), "o", 47))
    # 1.5 A through V1: 1.5 + 0.1 * 1.5^4 + 0.01 * 1.5^10
    tenth = "* tenth\nV1 a 0 0\nI1 0 a 1.5\nH1 o 0 POLY(1) V1 0 1 0 0 1e-1 0 0 0 0 0 1e-2\nR1 o 0 1k\n.end\n"
    check("a POLY source to the tenth power", near(run(tenth, "solve"), "o", 1.5 + .1*1.5**4 + .01*1.5**10))
    # What makers' files lean on: an = that only separates, a VT and a GMIN that nobody defines, and a
    # name cut in two by the end of a line inside a formula.
    equals = "* equals\n.param RQ=2\nVS s 0 6\nRQ = s m {RQ}\nRM m 0 1\n.end\n"
    check("an = after the name of a part only separates", near(run(equals, "solve"), "m", 2))
    kt = 8.617333262e-5*300.15
    emission = .3/(kt*math.log(1 + 5e-3/1e-12))
    thermal = run("* vt\n.param isp=1e-12\n.param np={0.3/(VT*LOG(1+5m/isp))}\n.model dz D(IS={isp} N={np})\n"
                  "I1 0 a 1m\nD1 a 0 dz\nE5 b 0 VALUE={VT*1000}\nR5 b 0 1\nV3 c 0 {GMIN*1e12}\nR3 c 0 1\n.end\n", "solve")
    check("VT is the thermal voltage and GMIN 1 pS where a file does not say",
          near(thermal, "a", emission*kt*math.log(1 + 1e9), 2e-6) and near(thermal, "b", 1000*kt) and near(thermal, "c", 1))
    own = run("* own\n.param VT=.7\nV1 a 0 {VT}\nR1 a 0 1k\nE2 b 0 VALUE={2*VT}\nR2 b 0 1k\n.end\n", "solve")
    check("a VT of the file's own counts before that", near(own, "a", .7) and near(own, "b", 1.4))
    split = "* split\nV1 n1 0 2\nE1 n2 0 VALUE = { V(n1,0) * 3 + V(n\n+ 1,0) }\nR2 n2 0 1\n.end\n"
    check("a name cut in two by the end of a line in a formula", near(run(split, "solve"), "n2", 8))
    apart = "* apart\nV1 a 0 2\nR1 a b\n+ 1k\nR2 b 0 1k\n.end\n"
    check("the end of a line outside a formula still separates", near(run(apart, "solve"), "b", 1))
    # A gain has to be a number, and is worked out once at the nominal temperature: 2 (1 + 0.01 (T - 25)) is 2.04
    # at 27 C and 2.3 at 40 C whatever the file runs at. In a formula TEMP is the 77 C of the run: 3.04.
    gain = ("* gain\n.temp 77\n.PARAM k = {2*(1+0.01*(TEMP-25))}\nV1 a 0 1\nE1 b 0 VALUE={V(a)*k}\nR1 b 0 1\n"
            "E2 c 0 a 0 {k}\nR2 c 0 1\n.end\n")
    cold, warm = run(gain, "solve"), run(gain.replace(".temp 77", ".options tnom=40\n.temp 77"), "solve")
    check("TEMP in a value that has to be a number is the nominal temperature",
          near(cold, "c", 2.04) and near(warm, "c", 2.3) and near(cold, "b", 3.04) and near(warm, "b", 3.04))
    # The same for VT in a model card: an emission of 0.3 / (VT ln(1 + 5 mA / 1 pA)) is 0.4978 with VT at the nominal
    # 40 C. A formula has the VT of the 77 C the file runs at, 30.1736 mV.
    card = ("* card\n.options tnom=40\n.temp 77\n.param isp=1e-12\n.param np={0.3/(VT*LOG(1+5m/isp))}\n"
            ".model dv D(IS={isp} N={np} XTI=0)\nI1 0 n 1m\nD1 n 0 dv\nR1 n 0 1k\nE4 f 0 VALUE={VT*1000}\nR4 f 0 1\n.end\n")
    hot, base = 350.15, 313.15
    slope = .3/(8.617333262e-5*base*math.log(1 + 5e-3/1e-12))*8.617333262e-5*hot
    sat = 1e-12*math.exp((hot/base - 1)*1.11/slope)
    drop = .2
    for _ in range(100):
        drop -= (sat*(math.exp(drop/slope) - 1) + drop/1e3 - 1e-3)/(sat*math.exp(drop/slope)/slope + 1e-3)
    check("VT in a model card is the one at the nominal temperature",
          near(run(card, "solve"), "n", drop, 1e-4) and near(run(card, "solve"), "f", 8.617333262e-2*hot))
    points = " ".join(f"({x},{x*x})" for x in range(60))
    table = f"* table\nV1 a 0 10.5\nE1 o 0 TABLE {{V(a)}} = {points}\nR1 o 0 1k\n.end\n"
    check("a long TABLE is followed to its end", near(run(table, "solve"), "o", 110.5) and
          near(run(table.replace("10.5", "57.5"), "solve"), "o", 57*58 + .5))
    for name, wave in (("pulse", "PULSE(0 1 1u 1n 1n 1u 5u)"), ("ramp", "PWL(0 0 1m 1)"), ("swell", "EXP(0 1 1u 1u 2u 1u)")):
        for deck in (f"I1 0 out DC 0 AC 2 0 {wave}\nR1 out 0 1k\n", f"V1 in 0 DC 0 AC 2000 {wave}\nR1 in out 1k\nR2 out 0 1T\n"):
            drive = run("* ac\n.param x=1\n" + deck + ".end\n", "ac", "10")
            check(f"an AC size beside a {name}", drive and abs(abs(ac(drive)) - 2000) < .01)
    back = lambda x: x + math.asinh(3*x) + math.acosh(1 + x*x) + math.atanh(x/4)
    curves = f"* curves\nV1 a 0 {back(.7)}\nB1 o 0 V=V(a)-asinh(3*V(o))-acosh(1+V(o)^2)-atanh(V(o)/4)\nR1 o 0 1k\n.end\n"
    check("the inverse hyperbolic functions", near(run(curves, "solve"), "o", .7, 1e-7))
    missing = run("* gone\nV1 a 0 1\nE1 o 0 VALUE={V(nowhere)}\nR1 o 0 1k\nR2 a 0 1k\n.end\n", "solve")
    check("a formula that names an unknown net is refused", "met its step tolerance" not in missing)
    # The B form, with time in it.
    y = sweep("V1 a 0 DC 2\nB1 o 0 V=V(a)*sin(6283.185307*time)+max(V(a),1)\nR1 o 0 1k\n", 1e-3, 40)
    check("a formula of time", y is not None and max(
        abs(v - (2*math.sin(6283.185307*t) + 2)) for t, v in zip(y["time"], y["o"])) < 1e-5)

    # Model cards at the 27 C they are taken at and an imported deck runs at, where Vt is 25.8649 mV.
    vt = 8.617333262e-5*300.15
    diode = run("* d\n.model DM D(IS=1e-14 N=1 RS=10)\nI1 0 a 1m\nD1 a 0 DM\n.end\n", "solve")
    check("a diode card", near(diode, "a", .01 + vt*math.log(1 + 1e11), 2e-6))
    # Held at 77 C while the circuit stays at 27, and a transistor held at 27 while the circuit is at 77
    hot = 350.15/300.15
    warm = run("* d\n.model DM D(IS=1e-14 N=1 T_ABS=77)\nI1 0 a 1m\nD1 a 0 DM\n.end\n", "solve")
    check("a diode at a temperature of its own", near(
        warm, "a", vt*hot*math.log(1 + 1e11/(hot**3*math.exp((hot - 1)*1.11/(vt*hot)))), 1e-5))
    cool = run("* m\n.temp 77\n.model MM NMOS(LEVEL=1 VTO=1 KP=1e-4 T_ABS=27)\nVD d 0 5\nVG g 0 3\n"
               "M1 d g 0 0 MM W=10u L=1u\n.end\n", "solve")
    check("a MOSFET at a temperature of its own", abs(abs(amps(cool, "VD")) - 2e-3) < 2e-8)
    # The doping sets how far a body below the source raises the threshold.
    doped = run("* m\n.model MM NMOS(LEVEL=1 VTO=1 KP=1e-4 TOX=20n NSUB=1e16)\nVD d 0 5\nVG g 0 3\nVB b 0 -2\n"
                "M1 d g 0 b MM W=10u L=1u\n.end\n", "solve")
    phi = 2*vt*math.log(1e16/1.45e10)
    gamma = math.sqrt(2*11.7*8.854214871e-12*1.6021918e-19*1e22)/(3.9*8.854214871e-12/20e-9)
    shift = gamma*(math.sqrt(phi + 2) - math.sqrt(phi))
    check("a body effect from the doping", abs(abs(amps(doped, "VD")) - .5e-3*(2 - shift)**2) < 1e-5*1.5e-3)

    # A BSIM3 card says the same whichever program numbered it, and as a part of its own.
    values = "TOX=9n NCH=2e17 VTH0=.6 U0=450 VSAT=9e4 K1=.6 RDSW=600 CGSO=2e-10 CGDO=2e-10 JS=0 IS=0 CJ=0 CJSW=0"
    line = "VD d 0 {}\nVG g 0 {}\nVB b 0 -1\nM1 d g 0 b {} W=10u L=.5u\n.end\n"
    def drain(model, card, vd, vg):
        return amps(run(f"* b\n{card}" + line.format(vd, vg, model), "solve"), "VD")
    for vd, vg in ((3, 2.5), (.1, 2.5), (3, .5)):
        currents = [drain("MM", f".model MM NMOS(LEVEL={level} VERSION=3.2 {values})\n", vd, vg) for level in (7, 8, 49, 53)]
        own = run("* own\n.temp 27\nVD d 0 {}\nVG g 0 {}\nVB b 0 -1\nM1 d g 0 b BSIM3N W 10u L .5u TNOM 27 {}\n.end\n".format(
            vd, vg, values.split(" JS=")[0].replace("=", " ")), "solve")
        check(f"a BSIM3 card at {vd} V and {vg} V", all(1e-13 < abs(i) < .1 and abs(i/currents[0] - 1) < 1e-5
                                                       for i in currents + [amps(own, "VD")]))
    bins = drain("MM", f".model MM NMOS(LEVEL=7 {values} LVTH0=.02 WVTH0=-.1 PVTH0=.004)\n", 3, 1.5)
    moved = drain("MM", f".model MM NMOS(LEVEL=7 {values.replace('VTH0=.6', 'VTH0=.6308')})\n", 3, 1.5)
    check("a BSIM3 card for a range of sizes", abs(bins/moved - 1) < 1e-6)
    # A BSIM4 card says the same under each of its numbers, and as a part of its own inside a deck.
    four = [amps(run(f"* b\n.model MM NMOS(LEVEL={level} TOXE=2n)\n" + line.format(3, 2, "MM"), "solve"), "VD")
            for level in (14, 54, 8)]
    four.append(amps(run("* own\n.temp 27\nVD d 0 3\nVG g 0 2\nVB b 0 -1\nN1 d g 0 b VA bsim4 W 10u L .5u TOXE 2n\n.end\n",
                         "solve"), "VD"))
    check("a BSIM4 card", all(1e-4 < abs(i) < .1 and abs(i/four[0] - 1) < 1e-9 for i in four))
    path.write_text("* b\n.model MM NMOS(LEVEL=54 TOXE=2n TRNQSMOD=1)\n" + line.format(3, 2, "MM"), encoding="utf8")
    lags = subprocess.run([str(Path(exe).resolve()), "--netlist-solve", str(path)], cwd=path.parent, capture_output=True,
                          text=True, timeout=HANGS)
    check("a BSIM4 card that asks for what is not built is turned down by name",
          lags.returncode != 0 and "TRNQSMOD" in lags.stdout + lags.stderr)
    said = []
    for more in ("", " MOBMOD=9", " DVT1=0"):
        path.write_text(f"* b\n.model MM NMOS(LEVEL=54 TOXE=2n{more})\n" + line.format(3, 2, "MM"), encoding="utf8")
        said.append(subprocess.run([str(Path(exe).resolve()), "--netlist-solve", str(path)], cwd=path.parent, capture_output=True,
                                   text=True, timeout=HANGS).stdout)
    check("a BSIM4 card with something to know about it says so",
          "NOTE" not in said[0] and "M1: MOBMOD=9 is not built here" in said[1] and "M1: DVT1=0 gives" in said[2])
    npn = run("* q\n.model QM NPN(IS=1e-15 BF=100 VAF=50)\nI1 0 b 10u\nVC c 0 5\nQ1 c b 0 QM\n.end\n", "solve")
    vbe = vt*math.log(1 + 1e12)
    check("a transistor card", near(npn, "b", vbe, 2e-6) and
          abs(abs(amps(npn, "VC")) - 1e-3*(1 + (5 - vbe)/50)) < 2e-8)
    level3 = run("* m\n.model MM NMOS(LEVEL=3 VTO=1 KP=1e-4 THETA=0.1)\nVD d 0 5\nVG g 0 3\nM1 d g 0 0 MM W=10u L=1u\n"
                 ".end\n", "solve")
    check("a level 3 card with mobility loss", abs(abs(amps(level3, "VD")) - .5e-3*4/1.2) < 2e-8)
    # LEVEL 3 in full: the charge factor 1 + GAMMA/(4 sqrt(PHI)), and carriers that near their top speed.
    def level_three(vds, vov, k, theta, gamma, phi, vmax, uo, length):
        fall = 1 + gamma/(4*math.sqrt(phi))
        vc = vmax*length/(uo*1e-4)*(1 + theta*vov)
        x = min(vds, vov/fall + vc - math.hypot(vov/fall, vc))
        return k/(1 + theta*vov)*(vov - fall*x/2)*x/(1 + x/vc)
    for vds in (.3, 1, 5):
        deck = (f"* m\n.model MM NMOS(LEVEL=3 VTO=1 KP=1e-4 THETA=.1 VMAX=5e4 UO=500 GAMMA=.8 PHI=.7)\nVD d 0 {vds}\n"
                "VG g 0 3\nM1 d g 0 0 MM W=10u L=2u\n.end\n")
        want = level_three(vds, 2, 5e-4, .1, .8, .7, 5e4, 500, 2e-6)
        check(f"a level 3 card with a velocity limit at {vds} V", abs(abs(amps(run(deck, "solve"), "VD")) - want) < 1e-5*want)
    # The rest of LEVEL 3, from the memorandum UCB/ERL M80/7: the body effect of a short or narrow channel, the current
    # below the threshold, and a channel that gets shorter past saturation.
    def whole(vg, vd, vb, w, ld, vto=.8, kp=60e-6, gamma=.5, phi=.65, tox=25e-9, uo=550, vmax=0, theta=0, eta=0, kappa=.2,
              delta=0, xj=0, nsub=0, nfs=0):
        q, eps, l, heat = 1.6021918e-19, 8.854214871e-12, 1.6e-6 - 2*ld, 8.617087e-5*300.15
        cox, alpha = 3.9*eps/tox, 2*11.7*eps/(q*nsub*1e6) if nsub else 0
        root = math.sqrt(phi - vb) if vb <= 0 else math.sqrt(phi)/(1 + vb/2/phi)
        narrow = delta*math.pi/2*11.7*eps/(cox*w)
        if xj and nsub:
            wp = math.sqrt(alpha)*root/xj
            gamma *= 1 - xj/l*((.0631353 + .8013292*wp - .01110777*wp**2 + ld/xj)*math.sqrt(1 - (wp/(1 + wp))**2) - ld/xj)
        fb = 1 + gamma/4/root + narrow
        vth = vto - .5*math.sqrt(phi) - eta*8.15e-22/(cox*l**3)*vd + gamma*root + narrow*root**2
        n = 1 + q*nfs*1e4/cox + (gamma*root + narrow*root**2)/2/root**2
        von = vth + n*heat if nfs else vth
        if not nfs and vg <= vth:
            return 0
        over = max(vg, von) - vth
        fg = 1/(1 + theta*over)
        vc = l*vmax/(uo*1e-4*fg) if vmax else math.inf
        sat = over/fb + vc - math.hypot(over/fb, vc) if vmax else over/fb
        x = min(vd, sat)
        i = kp*w/l*fg*(over - fb*x/2)*x/(1 + x/vc)
        if vd > sat and alpha:
            field = alpha*kappa*i/l/2/(i*(1 - 1/(1 + x/vc))/vc) if vmax else 0
            cut = math.sqrt(field**2 + kappa*alpha*(vd - sat)) - field
            i /= 1 - (cut if cut <= l/2 else l - l*l/4/cut)/l
        return i*math.exp((vg - von)/n/heat) if vg < von else i
    shape = "VTO={} KP=60u GAMMA=.5 PHI=.65 TOX=25n UO=550 IS=1e-30 TNOM=27"
    for what, more, size in (
            ("a body of its own", dict(theta=.05), {}),
            ("shortens past saturation", dict(nsub=2e16, kappa=.3), {}),
            ("shortens with a velocity limit", dict(nsub=2e15, kappa=1.5, vmax=1.2e5, theta=.08), {}),
            ("a short and narrow channel", dict(nsub=2e16, xj=.4e-6, delta=1.5, kappa=0), dict(ld=.1e-6)),
            ("current below the threshold", dict(nfs=3e11, eta=.05), {})):
        card = " ".join(f"{k.upper()}={v}" for k, v in {**more, **size}.items())
        for kind, sign in (("NMOS", 1), ("PMOS", -1)):
            bias = [(.7, .5, 0), (1.1, 3, 0), (1.5, .4, -2), (3, 5, -2), (4, 1, .3)]
            deck = "* l3\n" + "".join(f"VD{k} d{k} 0 {sign*d}\nVG{k} g{k} 0 {sign*g}\nVB{k} b{k} 0 {sign*b}\nH{k} o{k} 0 VD{k} -1e6\n"
                                      f"M{k} d{k} g{k} 0 b{k} MX W=6u L=1.6u\n" for k, (g, d, b) in enumerate(bias))
            out = run(deck + f".model MX {kind}(LEVEL=3 {shape.format(sign*.8)} {card})\n.end\n", "solve")
            far = [abs(sign*(volts_of(out, f"o{k}") or 0)*1e-6 - i) - 1e-5*i for k, i in enumerate(
                whole(g, d, b, 6e-6, size.get("ld", 0), **more) for g, d, b in bias)]
            check(f"LEVEL 3, {kind}, {what}", "Left out" not in out and max(far) < 2e-11)
    spare = run("* b\nI1 0 a 1m\nD1 a 0 Dbreak\nR1 a b 1k\nR2 b 0 Rbreak 1k\n.end\n", "solve")
    drop = volts(spare, "a")
    check("break-out parts need no card", abs(drop - (.1*(1e-3 - drop/2e3) + vt*math.log(1 + (1e-3 - drop/2e3)/1e-14))) < 5e-6)
    spread = run("* b\n.model RT RES(R=2 DEV/GAUSS 0.1/0.1% TC1=0)\nV1 a 0 3\nR1 a b RT 1k\nR2 b 0 1k\n.end\n", "solve")
    check("a tolerance leaves the value alone", near(spread, "b", 1) and "Left out" not in spread)
    fet = ("* j\n.model JN NJF(VTO=-2 BETA=1m)\n.model JP PJF(VTO=-2 BETA=1m)\n.model JE NJF(VTO=.3 BETA=1m)\n"
           "V1 a 0 5\nV2 b 0 -5\nV3 c 0 5\nVG g 0 .4\nVP h 0 1\nJ1 a 0 0 JN\nJ2 b h 0 JP\nJ3 c g 0 JE\n.end\n")
    fet = run(fet, "solve")
    check("JFET cards, both channels and one that is off at rest", all(
        abs(abs(amps(fet, name)) - want) < 2e-8 for name, want in (("V1", 4e-3), ("V2", 1e-3), ("V3", 1e-5))))
    store = run("* s\n.model DS D(IS=0 CJO=1p)\nI1 0 a 5u\nR1 a 0 1MEG\nD1 a 0 DS\n.end\n", "solve")
    check("a junction without a saturation current only stores", near(store, "a", 5, 1e-4))

    y = sweep("* ic\n.ic V(n)=2\nC1 n 0 1u\nR1 n 0 1k\n.end\n", 2e-3, 50)
    check("a net starts where .ic puts it", y is not None and
          max(abs(v - 2*math.exp(-t/1e-3)) for t, v in zip(y["time"], y["n"])) < 1e-5)

    # While a net is held at its start, the hold delivers what the parts there draw.
    held = run("* ic\n.ic V(n)=2\nC1 n 0 1u\nR1 n 0 1k\n.end\n", "solve")
    check("the current that holds a start is counted", near(held, "n", 2) and "KCL" not in held)
    # An ideal source does not let go of its net. The start gives way, and the source delivers only its load.
    for start in ("", "C1 m n 1n\n"):
        over = run(f"* ic\n.ic V(n)=0\nV1 n 0 5\nR1 n m 1k\nR2 m 0 1k\n{start}.end\n", "solve")
        check("a start that a source contradicts", near(over, "m", 2.5) and abs(abs(amps(over, "V1")) - 2.5e-3) < 1e-9)
    # A model may move any current inside itself. A part on the sheet may not.
    inside = ".subckt big a\nE1 x 0 VALUE={V(a)}\nR1 x 0 1u\nG1 a 0 VALUE={V(x)*1m}\n.ends\nV1 s 0 1\nR2 s a 1k\n"
    inside_ok = run("* in\n" + inside + "X1 a big\n.end\n", "solve")
    check("a large current inside a model", near(inside_ok, "a", .5) and
          sweep("* in\n" + inside + "X1 a big\n.end\n", 1e-6, 2) is not None)
    check("a large current on the sheet is refused", not run("* out\nV1 a 0 1\nR1 a 0 1u\n.end\n", "solve"))

    # At rest a cable is a wire, and it has been one for ever when time begins.
    cable = "V1 a 0 DC 3\nR1 a b 50\nT1 b c 75 10n\nR2 c 0 100\n"
    y = sweep(cable, 2e-7, 5)
    check("a cable at rest", near(run(cable, "solve"), "c", 2) and y is not None and
          max(abs(v - 2) for name in "bc" for v in y[name]) < 1e-5)
    # 75 ohm from 50: 3/5 of the step goes in, 8/7 of that shows at the 100 ohm end after the delay.
    y = sweep("V1 a 0 PULSE(1 2 20n 1p 1p 1u 2u)\nR1 a b 50\nT1 b c 75 10n\nR2 c 0 100\n", 4.5e-8, 20)
    check("a cable passes a step on after its delay", y is not None and all(
        abs(v - (2/3 if t < 3e-8 else 2/3 + .6*8/7)) < 1e-5
        for t, v in zip(y["time"], y["c"]) if abs(t - 3e-8) > 1e-10))

    ladder = "V1 n0 0 DC 10\n" + "".join(f"R{k} n{k} {f'n{k+1}' if k < 1499 else '0'} 1k\n" for k in range(1500))
    ladder = run(ladder, "solve")
    check("1500 parts in a row", near(ladder, "n750", 5) and near(ladder, "n1125", 2.5))
    # A body above the source lowers the threshold. The square root goes on as a straight line in LEVEL 1, down to 0,
    # and as sqrt(PHI)/(1 + V/(2 PHI)) in LEVEL 3, which also divides by 1 + GAMMA/(4 root).
    raised = ("* f\nVs s 0 {}\nVg g 0 3\nVb b 0 {}\nR1 s d 10\nM1 d g 0 b MX W=10m L=100u\n"
              ".model MX NMOS(LEVEL={} VTO=1 KP=1e-4 GAMMA=.6 PHI=.7 IS=1e-30)\n.end\n")
    for up in (-.5, .4, .9, 1.7):
        root = math.sqrt(.7 - up) if up < 0 else max(0, math.sqrt(.7) - up/2/math.sqrt(.7))
        check(f"LEVEL 1 with its body {up} V above its source", near(run(raised.format(6, up, 1), "solve"), "d",
              6 - .05*(2 - .6*(root - math.sqrt(.7)))**2))
    for up in (.4, .9):                 # 10 mV across it, where the divisor hardly matters
        root = math.sqrt(.7)/(1 + up/1.4)
        slope = 1 + .1*(2 - .6*(root - math.sqrt(.7)))
        check(f"LEVEL 3 with its body {up} V above its source", near(run(raised.format(.01, up, 3), "solve"), "d",
              .01/slope + .05*(1 + .15/root)*(.01/slope)**2/slope, 2e-4))
    # The same transistor with its body on its source, and its drain below both: the body is above the end that works
    # as the source.
    out = run("* f\nVs s 0 -.4\nVg g 0 .7\nR1 s d 100\nM1 d g 0 0 MX W=10m L=100u\n"
              ".model MX NMOS(LEVEL=1 VTO=1 KP=1e-4 GAMMA=.6 PHI=.7 IS=1e-30)\n.end\n", "solve")
    v = -volts_of(out, "d")
    over = .7 + v - 1 + .6*v/2/math.sqrt(.7)
    check("current that flows backwards has the body effect too", v > 0 and
          abs((.4 - v)/100 - 1e-2*(over*v - v*v/2 if v < over else over*over/2)) < 1e-9)
    # The gate of a transistor that is off faces its body. Here that is a net of its own, which moves by the share
    # of a capacitive divider. Once there is a channel the body no longer sees the gate.
    oxide = 3.9*8.854187817e-12/20e-9*1e-3*50e-6
    body = (f"* f\nVg g 0 PULSE(-5 -3 .1u 10n 10n 1 2)\nM1 0 g 0 b MN W=1m L=50u\nCb b 0 {2*oxide:.9g}\n"
            "Rb b n 1G\nVn n 0 -3\n.model MN NMOS(LEVEL=1 VTO=1 TOX=20n)\n.end\n")
    y = sweep(body, 5e-7, 5)
    check("the gate charges a body with a net of its own", y is not None and abs(y["b"][0] + 3) < 1e-4 and
          abs(y["b"][-1] + 3 - 2/3) < 1e-3)
    y = sweep(body.replace("-5 -3 ", "5 7 "), 5e-7, 5)
    check("and a channel screens it", y is not None and max(abs(v + 3) for v in y["b"]) < 1e-4)
    # In between the depletion layer is in series with the oxide. The charge from flat band up is
    # G^2/2 (sqrt(1 + 4 U/G^2) - 1) for a card with GAMMA=G, at U above flat band. The gate gets it through 1 kohm.
    def bulk(u):
        return u if u < 0 else .18*(math.sqrt(1 + 4*u/.36) - 1)
    depleted = ("* f\nVg s 0 PULSE(-6 {} .1u 100n 10n 1 2)\nRg s g 1k\nM1 0 g 0 b MN W=1m L=50u\nCb b 0 1u\n"
                "Rb b n 1G\nVn n 0 -3\n.model MN NMOS(LEVEL=1 VTO=1 TOX=20n GAMMA=.6 PHI=.7{})\n.end\n")
    flat = 1 - .7 - .6*math.sqrt(.7)
    for top, inverted in ((-2, 0), (.5, 0), (3, 3 - 1 - .6*(math.sqrt(3.7) - math.sqrt(.7)))):
        y = sweep(depleted.format(top, ""), 1e-6, 25)
        on = bulk((top - inverted) + 3 - flat) + inverted
        moved = y and sum((b - a)*(i + j)/2 for a, b, i, j in zip(y["time"], y["time"][1:], y["i(Rg)"], y["i(Rg)"][1:]))
        check(f"the gate charge up to {top} V", y is not None and
              abs(moved/(oxide*(on - bulk(-6 + 3 - flat))) - 1) < 2e-3)
    # 40 uA pulls a floating body down while the gate rises. What the body holds under a channel is G sqrt(PHI + V) of
    # the oxide, and at the start G^2/2 (sqrt(1 + 4U/G^2) - 1). The rest of the charge is on 20 pF.
    slide = ("* f\nVg g 0 PWL(0 0 3u 3)\nM1 0 g 0 b MN W=1m L=50u\nCb b 0 20p\nRb b 0 1G\nI1 b 0 PWL(0 0 10n 40u)\n"
             ".model MN NMOS(LEVEL=1 VTO=1 TOX=20n GAMMA=2 PHI=.7 IS=1e-30)\n.end\n")
    y = sweep(slide, 3e-6, 30)
    flat2 = 2*(math.sqrt(1 - .3 + 2*math.sqrt(.7)) - 1)
    check("a floating body gives its charge to the channel", y is not None and all(
        abs(20e-12*v - oxide*(2*math.sqrt(.7 - v) - flat2) + 40e-6*(t - 5e-9)) < 2e-14
        for t, g, v in zip(y["time"], y["g"], y["b"]) if g > 1.2) and
        "iteration limit" not in run(slide, "trace-dense", "3e-6", "30"))
    # Twelve cycles of a ring in every sample are followed to the end, with nothing said about adaptive steps.
    ring = "* r\nV1 a 0 PULSE(0 1 0 1n 1n 1 2)\nR1 a b .1\nL1 b c 10u\nC1 c 0 2.533n\n.end\n"
    said = run(ring, "trace-steps", "24e-3", "2")
    y = sweep(ring, 24e-3, 2, "trace-steps")
    swing = max((abs(v - 1) for t, v in zip(y["time"], y["c"]) if 1e-4 < t < 1.02e-4), default=0) if y else 0
    check("a ring far faster than the samples", abs(swing/math.exp(-.1/2e-5*1.01e-4) - 1) < .02 and
          " 0 accuracy-limited" in said)
    # A source given by its transfer function. A 10 ns ramp to 1 V goes in, and what comes out is known exactly.
    def ramped(step, t, rise=1e-8):
        """The response to the ramp, from the integral of the step response"""
        return (step(t) - (step(t - rise) if t > rise else 0))/rise if t > 0 else 0

    def laplace(ratio, form="E1 o 0 LAPLACE {{V(a)}} = {{{}}}", rest="Ro o 0 1k"):
        return f"* t\nV1 a 0 PWL(0 0 1u 0 1.01u 1)\n{form.format(ratio)}\n{rest}\n.param tau=1u w=3meg q=5\n.end\n"

    def fits(name, deck, step, tol=1e-3, span=1e-5):
        y = sweep(deck, span, 50)
        check(name, y is not None and len(y["o"]) > 100 and
              max(abs(v - ramped(step, t - 1e-6)) for t, v in zip(y["time"], y["o"])) < tol)

    def lowpass(t):
        return t - 1e-6*(1 - math.exp(-t/1e-6))

    fast, sharp = 3e6, 5
    pole = complex(-fast/(2*sharp), fast*math.sqrt(1 - 1/(4*sharp*sharp)))

    def resonance(t):
        return t - (complex(1, pole.real/pole.imag)*(cmath.exp(pole*t) - 1)/pole).real

    low = "1/(1+s*{tau})"
    fits("LAPLACE: a low-pass filter", laplace(low), lowpass)
    fits("LAPLACE without the = sign", laplace(low, "E1 o 0 LAPLACE {{V(a)}} {{{}}}"), lowpass)
    fits("Laplace= after four nets", laplace("1/(1+s*{tau})", "E1 o 0 a 0 Laplace={} window=1m nfft=1024"), lowpass)
    fits("Laplace= beside V=", laplace("1/(1+s*{tau})", "B1 o 0 V=V(a) Laplace={}"), lowpass)
    fits("LAPLACE as a current", laplace(low, "G1 0 o LAPLACE {{V(a)}} = {{{}}}", "Ro o 0 1"), lowpass)
    fits("LAPLACE: a resonance", laplace("{w}^2/(s*s + s*{w/q} + {w}**2)"), resonance, 3e-3)
    fits("LAPLACE: a delay", laplace("exp(-s*2u)/(1+s*{tau})"), lambda t: lowpass(t - 2e-6) if t > 2e-6 else 0)
    fits("LAPLACE: an average over 2 us", laplace("(1-exp(-(s+10m)*2u))/((s+10m)*2u)"),
         lambda t: (t*t - (t - 2e-6)**2*(t > 2e-6))/4e-6)
    fits("LAPLACE: an integrator with a zero", laplace("(1+s*{tau})/(s*4u)"), lambda t: (t*t/2 + 1e-6*t)/4e-6)
    fits("LAPLACE: a constant", laplace("3k/1500"), lambda t: 2*t)
    y = sweep(laplace("1+s*50n"), 1e-5, 50)
    check("LAPLACE: a derivative", y is not None and max(y["o"]) > 5.5 and
          max(abs(v - 1) for t, v in zip(y["time"], y["o"]) if t > 1.0101e-6) < 1e-2)
    still = laplace("{w}^2/(s*s + s*{w/q} + {w}**2)", "E1 out 0 LAPLACE {{V(a)}} = {{{}}}", "Ro out 0 1k")
    y = run(still.replace("PWL(0 0 1u 0 1.01u 1)", "DC 2 AC 1"), "ac", f"{fast/(2*math.pi):.9g}")
    check("LAPLACE in a frequency response", abs(ac(y) - complex(0, -sharp)) < 1e-3)
    y = run(still.replace("PWL(0 0 1u 0 1.01u 1)", "DC 2"), "solve")
    check("LAPLACE at rest", abs(volts(y, "out") - 2) < 1e-8)
    for ratio, reason in (("1/(1+sqrt(s))", "not a ratio"), ("s*s", "second derivative"), ("exp(s*1u)", "future"),
                          ("(1-exp(-s*1u))/s", "0/0 for a constant"), ("1/(1+s", "bracket")):
        check(f"LAPLACE {ratio} is refused with a reason", reason in run(laplace(ratio), "solve"))
    y = sweep("* d\nV1 a 0 SIN(0 1 100k)\nE1 o 0 VALUE={DDT(V(a))*1u + 0*V(a)}\nE2 p 0 VALUE={ 1e6*SDT(V(a)) + {k} }\n"
              "E3 q 0 VALUE={sdt(ddt(V(a)))}\nRo o p 1k\nRq q 0 1k\n.param k=3\n.end\n", 3e-5, 50)
    turn = 2*math.pi*1e5
    check("ddt() in a formula", y is not None and
          max(abs(v - turn*1e-6*math.cos(turn*t)) for t, v in zip(y["time"], y["o"]) if t > 1e-7) < 3e-3)
    check("sdt() in a formula", y is not None and
          max(abs(v - 3 - 1e6/turn*(1 - math.cos(turn*t))) for t, v in zip(y["time"], y["p"])) < 3e-3)
    check("sdt() of ddt()", y is not None and
          max(abs(v - math.sin(turn*t)) for t, v in zip(y["time"], y["q"])) < 3e-3)
    # A waveform with a part that goes round. 1 us at zero, then a triangle of 2 us for ever, or three times.
    def triangle(t, turns=1e9):
        t = t/1e-6 - 1
        return max(0, 1 - abs(t % 2 - 1)) if 0 < t < 2*turns else 0

    for name, wave, turns in (("for ever", "PWL TIME_SCALE_FACTOR={u} (0,0) (1,0) REPEAT FOREVER (0,0) (+1,1) (+1,0) ENDREPEAT", 1e9),
                              ("for ever in one bracket", "PWL(0 0 1u 0 REPEAT FOREVER 0 0 1u 1 2u 0 ENDREPEAT)", 1e9),
                              ("three times", "PWL VALUE_SCALE_FACTOR=.5 0 0 1u 0 REPEAT FOR 3 (0,0) (1u,2) (2u,0) ENDREPEAT", 3)):
        y = sweep(f"* p\nV1 a 0 {wave}\nI1 0 b {wave}\nR1 b 0 1\nR2 a 0 1\n.param u=1e-6\n.end\n", 12e-6, 20)
        for net, kind in (("a", "voltage"), ("b", "current")):
            check(f"a {kind} that repeats {name}", y is not None and len(y[net]) > 100 and
                  max(abs(v - triangle(t, turns)) for t, v in zip(y["time"], y[net])) < 1e-6)
    # A switch that acts 3 us late, with sharp levels and with a soft step between them
    for name, card in (("a sharp", "SW(VT=.5 VH=.1 RON=1 ROFF=1g TD=3u)"), ("a soft", "VSWITCH(VON=.9 VOFF=.1 RON=1 ROFF=1g TD=3u)")):
        y = sweep(f"* s\nV1 a 0 1\nR1 a b 1k\nS1 b 0 c 0 SM\nVc c 0 PULSE(0 1 1u 1n 1n 2u 1)\n.model SM {card}\n.end\n", 10e-6, 50)
        def shut(t):
            return 4e-6 < t < 6e-6
        check(f"{name} switch with a delay", y is not None and all(abs(v - (1/1001 if shut(t) else 1)) < 2e-5
              for t, v in zip(y["time"], y["b"]) if not (3.99e-6 < t < 4.01e-6 or 5.99e-6 < t < 6.02e-6)))
    # When the first attempt at an operating point runs to its limit of 150 or more, the slower ways have to find it.
    def attempt(source):
        path.write_text(source, encoding="utf8")
        p = subprocess.run([str(Path(exe).resolve()), "--netlist-solve", str(path)], cwd=path.parent, timeout=HANGS,
                           capture_output=True, text=True, env={**os.environ, "NEWTON_TRACE": "1"})
        return p.stdout, len(re.findall(r"^  newton", p.stderr, re.M))

    # And a ratio of two voltages that are both still zero when the solver starts must not throw it off.
    log, tries = attempt("* z\nV1 s 0 5\nR1 s in 1\nR2 g 0 1\nS1 in g in g SX\n.model SX VSWITCH VON=4.6 VOFF=3.6 RON=10 "
                         "ROFF=60e6\nE1 h g TABLE {V(in,g)} = (2.5,.25) (5,.5)\nE2 t g VALUE {V(in,g)}\n"
                         "E3 q g VALUE {V(h,g)/(V(t,g)+V(h,g))}\n.end\n")
    check("a ratio of zero to zero at the start", "met its step tolerance" in log and 0 < tries < 100 and
          abs(volts(log, "q") - volts(log, "g") - 1/11) < 2e-6)
    # A junction that is asked for volts too much comes down in one step to where it could be, not by kT/q a round.
    for name, deck, net, least, most, limit in (
            ("the body diode of a MOSFET", "VG g 0 -5\nV1 s 0 -5\nR1 s d 1\nM1 d g 0 IRF540N", "d", -1.2, -.6, 25),
            ("a fired SCR", "VCC vcc 0 12\nRL vcc a 100\nVG vg 0 5\nRG vg g 220\nX1 a g 0 SCR VGT=0.7 IGT=10m IH=10m VF=1.2",
             "a", .9, 1.3, 35),
            ("an OTA that follows", "VP vp 0 15\nVIN in 0 1\nRB vp bias 27k\nX1 in out out bias OTA VCC=15 VEE=-15\nRL out 0 10k",
             "out", .9, 1.1, 60)):
        log, tries = attempt(f"* j\n{deck}\n.end\n")
        check(f"{name}, {tries} rounds", "met its step tolerance" in log and 0 < tries <= limit and least < volts(log, net) < most)
    # A formula that throws digits away moves in steps of 1.5e-8, and Newton goes to and fro across the edge of one.
    log, tries = attempt("* r\nV1 in 0 5\nR1 in x 100\nB1 x 0 I=(1e8+V(x)*V(x))-1e8\n.end\n")
    check("an answer that rattles in its last digits is one", "met its step tolerance" in log and 0 < tries < 40 and
          abs(volts(log, "x") - (math.sqrt(1e-4 + .2) - .01)/2) < 1e-6)
    # Large circuits keep their elimination order from one solve to the next. Here every other switch of a ladder closes
    # as the ones between them open, so what was a good pivot is 1e12 times too small a moment later.
    many = 80

    def ladder(first):
        on, off = (1e3, 1e-9) if first else (1e-9, 1e3)     # of the odd and of the even switches
        g = [1e-3] + [on if k % 2 else off for k in range(1, many)]
        diag = [g[k] + (g[k+1] if k + 1 < many else 0) + 1e-4 for k in range(many)]
        ratio, level, v = [0.]*many, [0.]*many, [0.]*many
        for k in range(many):                               # node k hangs on node k-1 through g[k]
            left = diag[k] - (g[k]*ratio[k-1] if k else 0)
            ratio[k] = g[k+1]/left if k + 1 < many else 0
            level[k] = (g[k]*(level[k-1] if k else 5))/left
        for k in reversed(range(many)):
            v[k] = level[k] + (ratio[k]*v[k+1] if k + 1 < many else 0)
        return v

    y = sweep("* l\nV1 in 0 5\nR0 in n0 1k\nVc c 0 PULSE(0 1 1u 1n 1n 1u 2u)\nVd d 0 PULSE(1 0 1u 1n 1n 1u 2u)\n" +
              "".join(f"Rg{k} n{k} 0 10k\n" for k in range(many)) +
              "".join(f"S{k} n{k-1} n{k} {'c' if k % 2 else 'd'} 0 SM\n" for k in range(1, many)) +
              ".model SM SW(VT=.5 VH=0 RON=1m ROFF=1g)\n.end\n", 8e-6, 5)
    worst = 0 if y else 1
    for k in (0, 1, 2, 3, 20, 31):
        want = [ladder(False)[k], ladder(True)[k]]
        for t, v in zip(y["time"], y[f"n{k}"]) if y else []:
            turn = t/1e-6 % 2
            if .01 < turn % 1 < .99:
                worst = max(worst, abs(v - want[turn > 1]))
    check("a ladder of switches that take turns", worst < 1e-8)    # 1 pS from every node to ground makes 4e-9
    # From 1 GOhm to 1 fOhm at once. A formula 1e15 times as steep as its input must not make Newton run away.
    y = sweep("* w\nV1 x 0 5\nVr r 0 PWL(0 0 1u 1)\nE1 on 0 VALUE {IF(V(r) > .33, 1, 0)}\nS1 x y on 0 SW\nR1 y 0 10k\n"
              ".model SW VSWITCH(Roff=1G Ron=1f Voff=0 Von=1)\n.end\n", 1e-6, 10)
    check("a switch over 24 decades", y is not None and
          all(abs(v - (5 if t > .33e-6 else 5e4/(1e9 + 1e4))) < 1e-9
              for t, v in zip(y["time"], y["y"]) if not .329e-6 < t < .331e-6))
    # The solver's own leak from every node must not load the circuit, at rest or later.
    giga = "V1 a 0 DC 10\nR1 a b 1G\nR2 b 0 1G\n"
    y = sweep(giga, 1e-3, 5)
    check("two gigohms halve the voltage", near(run(giga, "solve"), "b", 5) and y is not None and
          max(abs(v - 5) for v in y["b"]) < 1e-6)
    y = sweep(giga.replace("DC 10", "PULSE(0 10 .1m 1u 1u 1 2)"), 1e-3, 5)
    check("and do so when the supply starts at zero", y is not None and
          all(abs(v - a/2) < 1e-6 for v, a in zip(y["b"], y["a"])) and max(y["a"]) == 10)
    # The leakier of two reverse-biased diodes in a row leaves nearly all of the voltage to the other.
    pair = ("* f\nV1 a 0 10\nD1 0 b DA\nD2 b a DB\n.model DA D(IS=8e-14)\n.model DB D(IS=1e-12)\n.end\n")
    out = run(pair, "solve")
    check("the leakier of two diodes in a row blocks almost nothing",
          near(out, "b", 10 + .0258649*math.log(1 - .08), 1e-6) and "FLOATING" not in out)
    check("two equal ones share it", near(run(pair.replace("b a DB", "b a DA"), "solve"), "b", 5))
    out = run(pair.replace("a 0 10", "a 0 600").replace("D2 b", "D3 c a DB\nD2 b").replace("D2 b a DB", "D2 b c DA"), "solve")
    check("the two better ones of three share 600 V", near(out, "c", 600, 1e-4) and near(out, "b", 300, 1e-4))
    out = run("V1 a 0 10\nD1 b a DIODE IS=1e-14\nC1 b 0 1u\n", "solve")
    check("a capacitor behind a blocking diode starts empty", near(out, "b", .01) and "FLOATING" in out)
    out = run("V1 a 0 10\nI1 0 b DC 1n\nD1 0 b DIODE IS=1e-14\nD2 b a DIODE IS=1e-14\n", "solve")
    check("a current with nowhere to go still has an answer", "met its step tolerance" in out)
    # A gate net 30 V above the middle of two equal diodes must not load it, however slowly n settles elsewhere.
    middle = ("* f\nV1 top 0 1.2\nV2 low 0 .75\nD1 top mid DD\nD2 mid low DD\nE1 gate mid one 0 30\nV3 one 0 1\n"
              "M1 0 gate 0 0 MN\nV4 c 0 2.127\nV5 b 0 1.191\nD3 c n DD\nQ1 n b top QN\n"
              ".model DD D\n.model QN NPN\n.model MN NMOS(VTO=50)\n.end\n")
    out = run(middle, "solve")
    check("a gate net high above two diodes does not load them", near(out, "mid", .975, 1e-6))
    # Two latched amplifiers that drive each other through dividers. Newton alone goes round in circles here.
    check("amplifiers that swing to their rails have an operating point",
          "met its step tolerance" in run(amp, "solve"))
    models = (".model QN NPN(IS=1e-15 BF=200 VAF=80 BR=2 RB=50 RC=2 IKF=.1)\n"
              ".model QP PNP(IS=1e-15 BF=120 VAF=50 BR=2 RB=50 RC=2 IKF=.08)\n"
              ".model MN NMOS(VTO=1 KP=2m LAMBDA=.02)\n.model MP PMOS(VTO=-1 KP=1m LAMBDA=.02)\n.end\n")
    # Neither Newton nor ties to ground get there. Resistors across the junctions, let go little by little, do.
    tangle = ("* t\nVp vp 0 10\nQ0 n4 n0 n2 QN\nM3 n3 0 vp vp MP W=1 L=1\nM4 n1 n4 n3 n3 MN W=1 L=1\nQ6 n4 n1 n1 QN\n"
              "Q7 n1 n4 n2 QN\nR0 n0 n3 999\nR1 n0 0 10meg\nR2 n1 0 100k\nR3 n2 0 90k\nR4 n2 0 9meg\nR5 n3 0 40meg\n"
              "R6 n4 vp 200k\nR7 n4 0 20meg\n")
    out = run(tangle + models, "solve")
    check("five transistors tied in a knot settle", "met its step tolerance" in out and
          near(out, "n1", 9.38443, 1e-4) and near(out, "n4", 9.20036, 1e-4))
    # Gain 3 around a loop with no delay in it. Only a capacitor that is not there would make it run away.
    out = run(tangle + "V1 in 0 1\nE1 a 0 b 0 3\nR8 a b 1k\nR9 b in 1k\n" + models, "solve")
    check("a loop that takes no time has an answer", "met its step tolerance" in out and near(out, "b", -1, 1e-6))
    # 15 V straight across a body diode: absurd currents, but the nets are all given.
    out, _ = attempt("* t\nV1 vp 0 10\nV2 vm 0 -5\nQ0 vp n1 n0 QN\nM6 vm n3 vp vp MN W=1 L=1\nR0 n0 0 100k\nR1 n1 0 6meg\n"
                     "R3 n3 0 2meg\n" + models)
    check("a diode straight across a supply settles, with a warning",
          "met its step tolerance" in out and "IMPLAUSIBLE" in out)
    # The usual way to open a feedback loop for a gain plot: closed at DC, open at any frequency.
    out = run("V1 p 0 5\nR1 p a 1g\nC1 a 0 1g\nR2 p b 1k\nL1 b c 1g\nR3 c 0 10m\n", "solve")
    check("a gigafarad is open and a gigahenry is a wire", near(out, "a", 5, 1e-3) and near(out, "c", 5/100001, 1e-2))
    # A stable answer that looks unstable if the nodes inside a transistor are held as if they were currents.
    out = run("* t\nV1 vm 0 -3\nV2 vp 0 5\nQ0 n0 n1 vm QN\nQ2 vp n3 n1 QP\nQ3 n3 n3 n0 QN\nR0 n0 n1 1k\nR1 n0 0 40k\n"
              "I1 0 n1 20u\nR2 n1 0 200k\nR3 n3 0 100k\n" + models, "solve")
    check("a stable answer is not taken for a balance", "met its step tolerance" in out and
          near(out, "n0", -2.72543, 1e-4) and near(out, "n1", 4.45584, 1e-4))
    # The even answer of the latch QL1/QL2 is like a pencil on its tip. It has to come to rest on one side.
    out = run("* t\nVp vp 0 5\nVm vm 0 -10\nQ1 n2 n1 n3 QP\nQ2 n0 n3 n1 QP\nQ3 n0 0 n1 QN\nR0 n0 vp 3k\nR1 n0 0 30meg\n"
              "R2 n1 0 40meg\nR3 n2 vp 200\nR4 n2 0 70meg\nR5 n3 vm 10k\nI3 0 n3 80u\nR6 n3 0 8meg\nRL1 vp la 5k\n"
              "RL2 vp lb 5k\nRB1 la bb 7k\nRB2 lb ba 7k\nQL1 la ba vm QN\nQL2 lb bb vm QN\nRY lb n1 10k\n" + models, "solve")
    low, high = near(out, "lb", -9.958, 2e-3), near(out, "la", -.905, 2e-3)
    check("a latch comes to rest on one side", "met its step tolerance" in out and low and high)
    # Newton walks straight to the even answer of a plain flip-flop. With 100 times the base resistance it is stable.
    flip = "* f\nV1 p 0 5\nR1 p a 1k\nR2 p b 1k\nR3 a d 10k\nR4 b c 10k\nQ1 a c 0 QN\nQ2 b d 0 QN\n" + models
    out = run(flip, "solve")
    check("a flip-flop starts on one side", abs(volts(out, "a") - volts(out, "b")) > 4)
    out = run(flip.replace("10k", "1meg"), "solve")
    check("two transistors without the gain for it stay even", abs(volts(out, "a") - volts(out, "b")) < 1e-6 and
          volts(out, "a") > 1)

    # Models in Verilog-A come from a file of their own. The square law: K/2 (VGS - VT)^2, or -1 times it for a P channel.
    model = path.with_name("square.va")
    model.write_text('''`include "disciplines.vams"
module square(d, g, s);
  inout d, g, s; electrical d, g, s;
  parameter real K = 1m from (0:inf); parameter real VT = 1; parameter integer P = 1 from [-1:1] exclude 0;
  parameter real W = 1; real over;
  analog begin
    over = P*V(g, s) - VT;
    if (over < 0) over = 0;
    I(d, s) <+ P*W*K/2*over*over + 1n*V(d, s);
  end
endmodule
''', encoding="utf8")
    head = ('* va\n.hdl "square.va"\n.model sn square(K=2m VT=.5)\n.model sp square(K=1m P=-1)\n'
            "V1 p 0 5\nVG g 0 1.5\n")
    out = run(head + "N1 a g 0 sn\nR1 p a 1k\nN2 b g p sp W=.5\nR2 b 0 100\nM3 c g 0 sn W=2\nR3 p c 1k\nX4 e g 0 square K=4m\n"
              "R4 p e 1k\n.subckt in a b params: u=1\nM1 a b 0 sn W={u}\n.ends\nX5 f g in u=3\nR5 p f 1k\n.end\n", "solve")
    for name, want in (("a", 4), ("b", .15625), ("c", 3), ("e", 4.5), ("f", 2)):
        check(f"a Verilog-A model at {name}", near(out, name, want, 3e-5))
    check("nothing of the Verilog-A models is left out", "met its step tolerance" in out and "Left out" not in out)
    out = run(head + "N1 a g 0 sn W=2 SPEED=3\nR1 p a 1k\nN2 a 0 elsewhere\n.end\n", "solve")
    check("what a Verilog-A model does not know is named", "SPEED of N1" in out and "N2" in out.split("Left out")[-1] and
          near(out, "a", 3, 3e-5))
    out = run('* va\n.hdl "missing.va"\nV1 a 0 1\nR1 a 0 1k\n.end\n', "solve")
    check("a Verilog-A file that is not there is named", "missing.va" in out.split("Left out")[-1])
    out = run("* va\n.control\npre_osdi square.osdi\nrun\n.endc\nV1 a 0 1\nR1 a 0 1k\n.end\n", "solve")
    check("a compiled model is named", "square.osdi" in out.split("Left out")[-1])
    # The same corner as an ordinary RC, a stage with a gate that holds charge, and an integral, which AC cannot do.
    model.write_text('''`include "disciplines.vams"
module vcap(a, b); inout a, b; electrical a, b; parameter real C = 1u; analog I(a, b) <+ ddt(C*V(a, b)); endmodule
module inside(a, b); inout a, b; electrical a, b, m; parameter real C = 1u; parameter real R = 1k;
  analog begin I(a, m) <+ V(a, m)/R; I(m, b) <+ ddt(C*V(m, b)); end endmodule
module gate(d, g, s); inout d, g, s; electrical d, g, s; parameter real K = 2m; parameter real VT = 1; parameter real CG = 10p;
  analog begin if (V(g, s) > VT) I(d, s) <+ K/2*pow(V(g, s) - VT, 2); else I(d, s) <+ 0; I(g, s) <+ ddt(CG*V(g, s)); end endmodule
module sum(a, b); inout a, b; electrical a, b; analog I(a, b) <+ 1m*idt(V(a, b), 0); endmodule
''', encoding="utf8")
    top = '* va\n.hdl "square.va"\n'
    out = run(top + "V1 in 0 AC 1\nR1 in out 1k\nN1 out 0 vcap\n.end\n", "ac", corner)
    check("a Verilog-A capacitor in AC", abs(ac(out) - complex(.5, -.5)) < 1e-5)
    out = run(top + "V1 in 0 AC 1\nR1 in out 1k\nN1 out 0 inside\n.end\n", "ac", corner)
    check("a node inside a Verilog-A model in AC", abs(ac(out) - (1 - 1j)/(2 - 1j)) < 1e-5)
    out = run(top + "V1 in 0 DC 2 AC 1\nR1 in g 1k\nVD p 0 5\nR2 p out 1k\nN1 out g 0 gate\n.end\n", "ac",
              str(1/(2*math.pi*1e-8)))
    check("a Verilog-A transistor in AC", abs(ac(out) + 2*(.5 - .5j)) < 1e-4)
    out = subprocess.run([str(Path(exe).resolve()), "--netlist-ac", str(path), corner], cwd=path.parent, capture_output=True,
                         text=True, timeout=HANGS) if path.write_text(top + "V1 in 0 AC 1\nR1 in out 1k\nN1 out 0 sum\n.end\n",
                                                                   encoding="utf8") else None
    check("an integral in AC is refused", out is not None and "Unsupported AC model" in out.stdout + out.stderr)
    # A node that only the model sees sets the step, too: 1 kohm and 1 nF inside, driven by a step of 1 V in 1 ns.
    y = sweep(top + "V1 a 0 PULSE(0 1 1u 1n 1n 1 2)\nR1 a out 1k\nN1 out 0 inside C=1n\n.end\n", 1e-5, 25, "trace-steps")
    check("a node inside a Verilog-A model over time", y is not None and max(
        abs(v - (1 - .5*math.exp(-(t - 1.0005e-6)/2e-6))) for t, v in zip(y["time"], y["out"]) if t > 1.01e-6) < 2e-4)
    # A card of any length, nets named like modules, and names of any length
    many = [f"a_rather_long_name_{k}" for k in range(300)]
    called = "a_module_with_a_name_that_goes_on_for_much_longer_than_most_of_them"
    model.write_text("module big(a, b); inout a, b; electrical a, b; parameter real r = 1k;\n" +
                     "".join(f"parameter real {n} = 0;\n" for n in many) + "analog I(a, b) <+ V(a, b)/r + " + many[-1] + ";\nendmodule\n"
                     f"module {called}(a, b); inout a, b; electrical a, b; analog I(a, b) <+ V(a, b)/1k; endmodule\n", encoding="utf8")
    out = run(top + "V1 in 0 1\nR1 in out 1k\nN1 out 0 card\n.model card big(r=3k\n" + "".join(f"+ {n}=0.000\n" for n in many) + "+)\n.end\n", "solve")
    check("a Verilog-A card with 301 parameters", abs(volts(out, "out") - .75) < 1e-6)
    out = run(top + "V1 big 0 1\nX1 0 big div\n.subckt div a b\nR1 a m 1k\nR2 m b 1k\nR3 m 0 1k\n.ends\nX2 big mid card\nR4 mid 0 1k\n"
              ".model card big(r=1k)\n.end\n", "solve")
    check("a net with the name of a module", abs(volts(out, "mid") - .5) < 1e-6 and "I(X1" not in out and abs(volts(out, "X1.m") - 1/3) < 1e-6)
    out = run(top + f"V1 in 0 1\nR1 in out 1k\nN1 out 0 {called}\n.end\n", "solve")
    check("a module with a long name", abs(volts(out, "out") - .5) < 1e-6)
    model.unlink()
    out = run("* l\nV1 a 0 1\nR2 out 0 1k\nB1 out 0 V=0*ddt(V(a))\n" + "+ +1.00000000000000000000000000000000000*V(a)\n"*150 + ".end\n", "solve")
    check("a long formula with a ddt()", abs(volts(out, "out") - 150) < 1e-6)
    ring = "* k\nV1 c 0 5\nI1 0 b 10u\nQ1 c1 b 0 QX\nR1 c c1 1k\n.model QX NPN(IS=1e-14 BF=100)\n.model QX AKO:QX NPN(BF=50)\n.end\n"
    other = ring.replace("QX NPN(IS", "QY NPN(IS").replace("AKO:QX", "AKO:QY")
    check("a card that starts from one of the same name", abs(volts(run(ring, "solve"), "c1") - 4.5) < 1e-3 and
          abs(volts(run(ring, "solve"), "c1") - volts(run(other, "solve"), "c1")) < 1e-9)
    around = other.replace("QY NPN(IS", "QY AKO:QX NPN(IS")
    check("two cards that start from each other", abs(volts(run(around, "solve"), "c1") - 4.5) < 1e-3)

    # Each capacitor's current comes to nearly nothing between the edges of a ring oscillator. That it is gone from one
    # step to the next must not count as a jump and shorten the steps.
    ring = ("* ring\n.model n nmos level=8 VTH0=.6 TOX=10n U0=430\n.model p pmos level=8 VTH0=-.55 TOX=10n U0=100\nVDD v 0 2.5\n" +
            "".join(f"MN{k} n{(k+1)%5} n{k} 0 0 n W=5u L=.5u\nMP{k} n{(k+1)%5} n{k} v v p W=15u L=.5u\nC{k} n{k} 0 50f\n"
                    for k in range(5)) + ".ic V(n0)=0\n.end\n")
    out = run(ring, "trace-steps", "1e-8", "12")
    taken = re.search(r"Adaptive: (\d+) accepted steps", out)
    check("a ring oscillator in few steps", taken is not None and int(taken[1]) < 2300)

    # The files in examples/hard-cases each say what the right answer is.
    def hard(name, span, groups=25):
        file = Path(__file__).resolve().parent.parent / "examples" / "hard-cases" / (name + ".cir")
        y = sweep(file.read_text(encoding="utf8"), span, groups)
        return y or {n: [math.nan] for n in ("time", "a", "b", "out", "n", "mid")}
    y = hard("even-latch", 1e-6)
    check("example: the latch is on one side", sorted((y["a"][-1] > 4, y["b"][-1] > 4)) == [False, True] and
          min(y["a"][-1], y["b"][-1]) < .1)
    y = hard("lossless-tank", 1.98692e-2, 200)
    last = [v for s, v in zip(y["time"], y["out"]) if s > 1.96e-2]
    check("example: the lossless tank swings as far as ever", bool(last) and abs(max(last) - 2) < 1e-3 and abs(min(last)) < 1e-3)
    check("example: leakage sets the voltage between two diodes", abs(hard("blocking-diodes", 1e-3)["mid"][-1] - 9.998) < 5e-4)
    y = hard("trapped-charge", 1e-3)
    check("example: trapped charge stays", abs(min(y["n"])) < 1e-6 and max(y["n"]) > 3 and
          abs(min(v for s, v in zip(y["time"], y["n"]) if s > .985e-3)) < 1e-6)
    y = hard("filter-with-delay", 2e-4)
    top = max(y["out"])
    check("example: a transfer function with a delay", abs(top - 1.5266) < 5e-4 and
          abs(y["time"][y["out"].index(top)] - 37.1e-6) < 3e-7 and
          all(v == 0 for s, v in zip(y["time"], y["out"]) if s < 5e-6))

    # The capacitance of a junction grows with temperature as its built-in potential falls.
    def warm(cj, vj, m, celsius, nominal=27):
        hot, cold, k = celsius + 273.15, nominal + 273.15, 8.617333262e-5
        gap = [1.16 - 7.02e-4*x*x/(x + 1108) for x in (hot, cold)]
        now = vj*hot/cold - 3*k*hot*math.log(hot/cold) - gap[1]*hot/cold + gap[0]
        return cj*(1 + m*(4e-4*(hot - cold) + 1 - now/vj)), now

    def shunt(part, card, bias, hertz=1e6):
        """What the capacitance is, from the current that 1 V of AC sends through 1 ohm into it"""
        got = ac(run(f"* c\n.temp 127\nV1 in 0 DC {bias} AC 1\nR1 in out 1\n{part}\nR2 q 0 1\n{card}\n.end\n", "ac", str(hertz)))
        return ((1 - got)/got).imag/(2*math.pi*hertz)
    c, vj = warm(1e-9, .8, .4, 127)
    c *= (1 + 3/vj)**-.4
    check("a warm diode's capacitance", abs(shunt("D1 0 out DD", ".model DD D(IS=1e-20 CJO=1n VJ=.8 M=.4)", 3)/c - 1) < 1e-4)
    check("a warm transistor's capacitances", all(abs(shunt(line, f".model QQ NPN(IS=1e-20 {name}=1n V{name[1:]}=.8 M{name[1:]}=.4)", 3)/c - 1)
          < 1e-4 for name, line in (("CJE", "Q1 q 0 out QQ"), ("CJC", "Q1 out 0 q QQ"))))
    cold = shunt("D1 0 out DD", ".model DD D(IS=1e-20 CJO=1n VJ=.8 M=.4 TNOM=127)", 3)
    check("a card made at this temperature stays as it is", abs(cold/(1e-9*(1 + 3/.8)**-.4) - 1) < 1e-4)

    # Two names for one thing, and a card's own temperature under PSpice's name for it
    def bias(card, line, celsius=27):
        return volts(run(f"* n\n.temp {celsius}\nV1 in 0 5\nR1 in out 1k\n{line}\n{card}\n.end\n", "solve"), "out")
    check("VT0 is VTO", abs(bias(".model MM NMOS(VT0=2 KP=1m)", "M1 out in 0 0 MM L=1u W=1u") -
                            bias(".model MM NMOS(VTO=2 KP=1m)", "M1 out in 0 0 MM L=1u W=1u")) < 1e-9 and
          abs(bias(".model JJ NJF(VT0=-3 BETA=1m)", "J1 out 0 0 JJ") - bias(".model JJ NJF(VTO=-3 BETA=1m)", "J1 out 0 0 JJ")) < 1e-9)
    # The threshold of a MOSFET follows the band gap. 1 MV/K of slope in VTO would be -2 mV, and silicon has less with a body.
    def silicon(vto, gamma, phi, celsius, nominal=27):
        hot, cold, k = celsius + 273.15, nominal + 273.15, 8.617333262e-5
        gap = [1.16 - 7.02e-4*x*x/(x + 1108) for x in (hot, cold)]
        now = phi*hot/cold - 3*k*hot*math.log(hot/cold) - gap[1]*hot/cold + gap[0]
        return vto + gamma*(math.sqrt(now) - math.sqrt(phi)) + (now - phi)/2 + (gap[1] - gap[0])/2, now
    for gamma, phi, back in ((0, .6, 0), (.5, .7, 0), (.5, .7, 2)):
        v = volts(run(f"* m\n.temp 127\nVDD vdd 0 8\nVG g 0 2.5\nR1 vdd out 5k\nVB x 0 {-back}\nM1 out g 0 x X L=2u W=20u\n"
                      f".model X NMOS(VTO=.8 KP=60u GAMMA={gamma} PHI={phi})\n.end\n", "solve"), "out")
        vto, now = silicon(.8, gamma, phi, 127)
        vto += gamma*(math.sqrt(now + back) - math.sqrt(now))
        check(f"a warm MOSFET's threshold, gamma {gamma}, body {back}",
              abs(v - (8 - 5e3*3e-4*(300.15/400.15)**1.5*(2.5 - vto)**2)) < 1e-5)
    own, usual, none = (bias(f".model DD D(IS=1e-14{x})", "D1 out 0 DD", 75) for x in (" T_MEASURED=75", " TNOM=75", ""))
    check("T_MEASURED is TNOM", abs(own - usual) < 1e-9 and abs(own - none) > .05)

    # The speed that carriers top out at stays, and it takes less field to get there with a cold, mobile channel.
    for celsius in (-40, 125):
        warmth = ((celsius + 273.15)/300.15)**-1.5
        vto, _ = silicon(.7, 0, .6, celsius)
        for vg, vd in ((3, 5), (3, .5)):
            got = abs(amps(run(f"* v\n.temp {celsius}\nVD d 0 {vd}\nVG g 0 {vg}\nM1 d g 0 0 MM W=10u L=1u\n"
                               ".model MM NMOS(LEVEL=3 VTO=.7 KP=100u UO=600 VMAX=1e5 THETA=.1 GAMMA=0 PHI=.6)\n.end\n", "solve"), "VD"))
            want = level_three(vd, vg - vto, 1e-3*warmth, .1, 0, .6, 1e5, 600*warmth, 1e-6)
            check(f"a LEVEL=3 channel at {celsius} C and {vd} V", abs(got/want - 1) < 1e-4)
    # The short form of a LEVEL=3 card and the whole of it are one transistor, whichever its channel, gamma and temperature.
    for kind, sign in (("NMOS", 1), ("PMOS", -1)):
        for gamma in (0, 0.4):
            for celsius in (-40, 125):
                short, full = (volts(run(f"* s\n.temp {celsius}\nVD p 0 {5*sign}\nVG g 0 {2*sign}\nR1 p out 1k\nM1 out g 0 0 MM W=10u L=1u\n"
                                         f".model MM {kind}(LEVEL=3 VTO={.7*sign} KP=100u UO=600 TOX=20n THETA=.1 GAMMA={gamma} PHI=.6 {more})\n.end\n",
                                         "solve"), "out") for more in ("", "NSUB=1e15 KAPPA=1e-12 DELTA=0 XJ=0"))
                check(f"a LEVEL=3 {kind} card in short and in full at {celsius} C (gamma={gamma})", abs(short - full) < 1e-4)
    # A silicon junction drops less as it warms, about 2 mV for each kelvin.
    def junction(line, amps, celsius, i_s, n, ohms=0):
        t, k = celsius + 273.15, 8.617333262e-5
        r = t/298.15
        i_s *= math.exp((3*math.log(r) + (r - 1)*1.11/(k*t))/n)
        got = volts(run(f"* j\n.temp {celsius}\nI1 0 out DC {amps}\nD1 out 0 {line}\n.end\n", "solve"), "out")
        return got, n*k*t*math.log(amps/i_s + 1) + ohms*amps
    for line, driven, i_s, n in (("1N4148", .01, 2.52e-9, 1.752), ("DIODE", .01, 1e-14, 1), ("DIODE IS=1e-18 N=1", 4, 1e-18, 1)):
        for celsius in (-40, 25, 125):
            got, want = junction(line, driven, celsius, i_s, n)
            check(f"{line} at {celsius} C drops {want:.4f} V, not {got:.4f}", abs(got - want) < 1e-3)
    cold, warm_ = (junction("VARACTOR", .001, celsius, 1e-14, 1)[0] for celsius in (0, 50))
    check("a varactor drops less as it warms", 1e-3 < (cold - warm_)/50 < 3e-3)
    # Varactor C(V, T) follows CJO/sqrt(1 + VR/VJ) at 25 C and rises with VJ(T)/CJO(T) at 125 C.
    for temp, want_pf in ((25, 100.0 / math.sqrt(1.0 + 2.0 / 0.75)), (125, 53.67)):
        h = ac(run(f"* vc\n.temp {temp}\nV1 in 0 DC 2 AC 1\nR1 in out 1k\nD1 0 out VARACTOR CJO=100p VJ=0.75 M=0.5\n.end\n", "ac", "1e6"))
        c_pf = ((1.0 / h - 1.0) / (1e3 * 2 * math.pi * 1e6)).imag * 1e12
        check(f"varactor C(2V, {temp}C) = {c_pf:.3f} pF (expect {want_pf:.3f} pF)", abs(c_pf - want_pf) < 0.1)
    # The temperature a command gives goes before the file's.
    text = "* t\nI1 0 out DC 10m\nD1 out 0 DD\n.model DD D(IS=1e-14)\n{}.end\n"
    want = {t: volts(run(text.format(f".temp {t}\n"), "solve"), "out") for t in (-40, 125)}
    for t, other in ((-40, ""), (125, ""), (125, ".temp 50\n")):
        check(f"--netlist-temp {t}" + (" and a .temp" if other else ""),
              abs(volts(run(text.format(other), "temp", str(t)), "out") - want[t]) < 1e-6 and abs(want[t] - want[85 - t]) > .1)
    # There is no LEVEL=2 channel here, and a card for one says so.
    y = run("* l\nVD p 0 3\nVG g 0 3\nR1 p out 100\nM1 out g 0 0 MM W=10u L=1u\n.model MM NMOS(LEVEL=2 VTO=.7 KP=100u VMAX=1e5)\n.end\n", "solve")
    check("a LEVEL=2 card is said to be LEVEL=1", re.search(r"LEVEL=2.*LEVEL=1", y) is not None)

    # A PNP is an NPN with every sign turned, and so is its gain. RB falls as the current crowds.
    gains = []
    for kind, sign in (("NPN", 1), ("PNP", -1)):
        for base in ("RBM=10 IRB=50u", "RBM=10 IKF=5m"):
            deck = (f"* g\nVC p 0 {5*sign}\nVB in 0 DC {{}} AC 1\nR1 p out 500\nQ1 out in 0 QQ\n"
                    f".model QQ {kind}(IS=1e-14 BF=100 VAF=100 RB=300 {base})\n.end\n")
            gain = ac(run(deck.format(.74*sign), "ac", "1")).real
            up, down = (volts(run(deck.format(.74*sign + x), "solve"), "out") for x in (1e-3, -1e-3))
            gains.append(gain)
            check(f"the gain of a {kind} with {base}", abs(gain/((up - down)/2e-3) - 1) < 3e-3)
    check("a PNP has the gain of its NPN", abs(gains[0] - gains[2]) < 1e-6*abs(gains[0]) and abs(gains[1] - gains[3]) < 1e-6*abs(gains[1]))
    # An output that sits on its rail passes no signal.
    for kind in ("OPAMP", "REAL_OPAMP", "LM741"):
        for v in (3, -3):
            y = ac(run(f"V1 in 0 DC {v} AC 1\nX1 in fb out {kind}\nR1 out fb 9k\nR2 fb 0 1k\n", "ac", "10"))
            check(f"a clipped {kind} at {v} V in has no gain", abs(y) < 1e-3)
    # A switch that turns a diode off takes hundreds of amperes out of it for a moment. When they stop, nothing is left
    # to lift the net above the supply that the switch connects it to.
    buck = ("* b\nV1 in 0 12\nVp ctl 0 PULSE(0 5 0 10n 10n 4.99u 10u)\nX1 in sw ctl ANALOG_SWITCH VON=2.5 VOFF=2.5 RON=.05 ROFF=1G\n"
            "D1 0 sw 1N4148\nL1 sw out 100u\nC1 out 0 100u IC=5.5\nR1 out 0 6\n.end\n")
    for steps in (50, 200, 1000):
        y = sweep(buck, 1e-4, steps, "trace-steps")
        check(f"a net between a supply and a diode, {steps} steps: {max(y['sw']) if y else 0:.6g} V",
              y is not None and 11.9 < max(y["sw"]) < 12.25)
    # A capacitor rings with its own inductance for as long as its resistance lets it.
    ring = "* r\nV1 in 0 PULSE(0 1 10u 1n 1n 1 2)\nR1 in mid 0.1\nC1 mid 0 1u ESR=0 ESL=1m{}\n.end\n"
    for extra, steps in (("", 50), ("", 200), (" VHALF=1MEG", 50)):
        y = sweep(ring.format(extra), 4e-3, steps, "trace-dense")
        away, pace = 50, math.sqrt(1e9 - 2500)
        worst = max(abs(1 - v - .1*math.exp(-away*(t - 10e-6))*math.sin(pace*(t - 10e-6))/(pace*1e-3))
                    for t, v in zip(y["time"], y["mid"]) if t > 12e-6) if y else 9
        check(f"a capacitor that rings with its own inductance, {steps} steps{extra}: {worst:.2g} V", worst < .1*3.2e-3)
    # What happens behind a part's own resistance shows at no net when a source holds both. The steps follow it all the same.
    for part, sign in (("L1 in 0 100u DCR=10", 1), ("C1 in 0 1u ESR=10", 0), ("C1 in 0 1u ESR=10 VHALF=1MEG", 0)):
        for steps in (50, 200):
            y = sweep(f"* h\nV1 in 0 PULSE(0 10 100u 0 0 5m 10m)\n{part}\n.end\n", .1, steps, "trace-steps")
            worst = max(abs(-i - abs(sign - math.exp(-(t - 1e-4)/1e-5))) for t, i in zip(y["time"], y["i(V1)"])
                        if 1.001e-4 < t < 4e-4) if y else 9
            check(f"{part} between sources, {steps} steps: {worst:.2g} A", worst < 5e-3)
    for steps in (5, 20):
        y = sweep("* x\nV1 in 0 PULSE(0 1 1u 1n 1n 100u 200u)\nX1 in 0 CRYSTAL 40 12.665147955m 20f 5p\n.end\n", 2e-5, steps, "trace-steps")
        ups = [t0 - a*(t1 - t0)/(b - a) for t0, t1, a, b in zip(y["time"], y["time"][1:], y["i(V1)"], y["i(V1)"][1:])
               if a < 0 <= b and t0 > 2e-6] if y else []
        hertz = (len(ups) - 1)/(ups[-1] - ups[0]) if len(ups) > 9 else 0
        check(f"a 10 MHz crystal on a source, {steps} steps: {hertz:.6g} Hz", abs(hertz - 1e7) < 1e5)
    # Of two diodes that block in a row the one that leaks less decides, however little that is. Equal ones share.
    for supply, one, two in (
        (10, 8e-14, 1e-12), (10, 1e-14, 1e-13), (10, 1e-16, 1e-15), (10, 1e-17, 1e-16),
        (10, 1e-14, 1e-14), (10, 1e-17, 1e-17),
        (50, 1e-17, 1e-16), (10, 1e-18, 1e-17),
    ):
        y = run(f"* d\nV1 in 0 {supply}\nD1 0 mid DA\nD2 mid in DB\n.model DA D(IS={one})\n.model DB D(IS={two})\n.end\n", "solve")
        mid = volts(y, "mid")
        want = supply / 2 if one == two else supply + .025852*math.log1p(-one/two)
        iv = amps(y, "V1")
        check(f"diodes of {one} and {two} A at {supply} V: {mid} for {want:.5f} (I={iv:.3e})",
              abs(mid - want) < 1e-3 and (one == two or abs(iv + one) < max(1e-18, 0.05 * one)))
    # An op-amp that feeds itself does not start out balanced on its tip but on a rail: the one it would run to from
    # rest. With more feedback the other way round it does stay in between, and so does what only a capacitor delays.
    schmitt = "* s\nV1 in 0 DC {}\nR1 vp 0 {}\nR2 vp out {}\nX1 vp in out {}\n.end\n"
    for part, rail in (("REAL_OPAMP", 13.449564), ("LM741", 13.95446), ("TL072", 13.71429), ("OPAMP", 15)):
        for bias, side in ((1, -1), (-1, 1), (.01, -1)):
            for r in ("10k", "1MEG"):
                out = volts(run(schmitt.format(bias, r, r, part), "solve"), "out")
                check(f"{part} balanced at {bias} V over {r}: {out}", out*side > 11.9 and (not rail or r != "10k" or abs(out - side*rail) < .01))
    for r in ("10", "10k"):
        out = volts(run(schmitt.format(0, r, r, "REAL_OPAMP"), "solve"), "out")
        check(f"a Schmitt trigger between even inputs over {r}: {out}", abs(abs(out) - (2.842105 if r == "10" else 13.449564)) < 1e-4)
    y = run("* l\nR1 a m1 10k\nR2 m1 b 22k\nX1 0 m1 b REAL_OPAMP\nR3 b m2 10k\nR4 m2 a 22k\nX2 0 m2 a REAL_OPAMP\n.end\n", "solve")
    check(f"two op-amps that hold each other: {volts(y, 'a')}, {volts(y, 'b')}",
          volts(y, "a")*volts(y, "b") < -150)
    negative = "* n\nV1 src 0 DC 5\nRS src vp {}\nR1 vm 0 10k\nR2 out vm 10k\nR3 out vp 10k\nX1 vp vm out REAL_OPAMP\n.end\n"
    check("a negative resistance held by a lower one", abs(volts(run(negative.format("1k"), "solve"), "out") - 11.1113) < 1e-3)
    check("a negative resistance not held", volts(run(negative.format("20k"), "solve"), "out") > 13)
    y = run("* o\nR1 vp 0 10k\nR2 vp out 10k\nRF out vm 10k\nC1 vm 0 10n\nX1 vp vm out REAL_OPAMP\n.end\n", "solve")
    check("an oscillator starts from its balance", abs(volts(y, "out")) < .01)
    # A Schmitt trigger switches where its divider says, however long the steps, and an oscillator made of one runs.
    for part, swing in (("LM741", 13.95), ("REAL_OPAMP", 13.45), ("TL072", 13.71)):
        for steps in (50, 170, 500, 1250, 1600):
            y = run(f"* s\nVin in 0 SIN(0 10 100)\nX1 vp in out {part}\nR1 out vp 10k\nR2 vp 0 10k\n.end\n", "trace-dense", "0.02", str(steps))
            rows, last, wrong = y.split("time (s)")[1].split("\n\n")[0].splitlines() if "time (s)" in y else [""], 0, 0
            at = [rows[0].split().index(s) + 1 if s in rows[0].split() else 0 for s in ("in", "out")]
            for row in rows[1:]:
                drive, out = (float(row.split()[k]) for k in at)
                if abs(drive) > 7.6: last = math.copysign(1, drive)     # it has switched by here
                if last and drive*last > -6: wrong += abs(out + last*swing) > .1 and abs(drive) > 7.6 or out*last > 0
            check(f"a Schmitt trigger of an {part}, {steps} steps", len(rows) > 1000 and not wrong)
        periods = []
        for steps in (100, 400, 1600):
            y = run(f"* o\nX1 vp vm out {part}\nR1 out vp 10k\nR2 vp 0 10k\nR3 out vm 10k\nC1 vm 0 100n IC=1\n.end\n", "trace-dense", "0.02", str(steps))
            rows = y.split("time (s)")[1].split("\n\n")[0].splitlines() if "time (s)" in y else [""]
            at = rows[0].split().index("out") + 1 if "out" in rows[0].split() else 0
            rows = [[float(x) for x in r.split()] for r in rows[1:]]
            ups = [b[0] for a, b in zip(rows, rows[1:]) if a[at] < 0 <= b[at]]
            periods.append((ups[-1] - ups[0])/(len(ups) - 1) if len(ups) > 4 else 0)
        check(f"an oscillator of an {part}: {periods}", all(2.19e-3 < p < 2.36e-3 for p in periods) and max(periods) < 1.01*min(periods))
    # A unijunction above its peak has fired, below it has not, and in between it is where it was: never lost.
    for drive, ohms, least, most in ((10, "1k", 1.6, 1.9), (10, "300", 1.6, 2.6), (12, "3k", 1.6, 1.9), (6, "1k", 5.99, 6.01), (3, "1k", 2.99, 3.01)):
        y = run(f"VBB b2 0 12\nVE src 0 {drive}\nRE src e {ohms}\nX1 b2 e 0 UJT ETA=0.655 RBB=7k\n", "solve")
        check(f"a unijunction driven with {drive} V through {ohms}", "ran out" not in y and least < volts(y, "e") < most)
    # What a 555 gives at its output it takes from its supply, and what flows into it leaves by its ground pin.
    for name, pins, load, pin in (("high", "0 0", "0", "V1"), ("low", "vcc vcc", "vcc", "V2")):
        y = run(f"V1 vcc 0 9\nV2 foot 0 0\nX1 vcc foot {pins} out TIMER_555\nR1 out {load} 1k\n", "solve")
        out = volts(y, "out")
        flows = abs(out)/1e3 if name == "high" else (9 - out)/1e3
        check(f"a 555 that is {name} is fed by its supply", flows > 5e-3 and abs(abs(amps(y, pin)) - flows) < 1e-5)
    y = run("V1 a 0 9\nV2 b 0 4\nX1 a b b b out TIMER_555\nR1 out b 1k\n", "solve")
    check("a 555 on a raised ground pin", abs(volts(y, "out") - 4 - 4.7*1e3/1.1e3) < 1e-3 and abs(abs(amps(y, "V1")) - 4.7/1.1e3) < 1e-5)
    y = run("V1 in 0 5\nR1 in a 1meg\nX1 a 0 CRYSTAL 40 12m 20f 5p\n", "solve")
    check("a crystal passes nothing at rest", abs(volts(y, "a") - 5) < 1e-3)
    # Two equal capacitors share a volt at any frequency.
    for hertz in ("1", "0.01", "1e-3", "1e-6"):
        y = ac(run("V1 in 0 AC 1\nC1 in out 1n\nC2 out 0 1n\n", "ac", hertz))
        check(f"a capacitor divider at {hertz} Hz", abs(y - .5) < 1e-6)
    for farads, hertz in (("10f", "0.005"), ("10f", "1e-6"), ("1a", "1e-3")):
        y = ac(run(f"V1 in 0 AC 1\nC1 in out {farads}\nC2 out 0 {farads}\n", "ac", hertz))
        check(f"a divider of two times {farads}F at {hertz} Hz", abs(y - .5) < 1e-6)

    # A formula can ask for the current of any part, and nothing else changes.
    y = run("* i\nV1 in 0 6\nR1 in a 1k\nR2 a 0 1k\nD1 0 b DD\nR3 b c 1k\nV2 c 0 -3\n.model DD D(IS=1e-14)\n"
            "E1 out 0 VALUE={I(R2)*1k+I(R1)*10k}\nE2 d 0 VALUE={I(D1)*1k}\nG1 0 e VALUE={I(E1)}\nR4 e 0 1k\nR5 out 0 1k\n.end\n", "solve")
    check("the current of a resistor in a formula", abs(volts(y, "out") - 33) < 1e-6 and abs(volts(y, "e") + 33) < 1e-6)
    check("the current of a diode in a formula", abs(volts(y, "d") - (volts(y, "b") + 3)) < 1e-6 and volts(y, "d") > 2)

    # Three windings that share some of their field: 1 V on the first, loads on the others.
    size, load, w = (10e-6, 40e-6, 20e-6), (0, 30, 50), 2*math.pi*1e5
    z = [[1j*w*math.sqrt(a*b)*(1 if i == j else .8) + (load[i] if i == j else 0) for j, b in enumerate(size)] + [1.0 if i == 0 else 0.0]
         for i, a in enumerate(size)]
    for i in range(3):                              # Gauss and Jordan, for the three currents
        z[i] = [x/z[i][i] for x in z[i]]
        for j in range(3):
            if j != i:
                z[j] = [x - z[j][i]*y for x, y in zip(z[j], z[i])]
    coils = "V1 a 0 AC 1\nL1 a 0 10u\nL2 {} 0 40u\nL3 {} 0 20u\nR2 {} 0 30\nR3 {} 0 50\n{}\n.end\n"
    pairs = "K1 L1 L2 .8\nK2 L1 L3 .8\nK3 L2 L3 .8"
    for name, how in (("one K line", "K1 L1 L2 L3 .8"), ("three K lines", pairs)):
        second = ac(run("* k\n" + coils.format("out", "g", "out", "g", how), "ac", "1e5"))
        third = ac(run("* k\n" + coils.format("g", "out", "g", "out", how), "ac", "1e5"))
        check("three loosely coupled coils, " + name, abs(second + z[1][3]*30) < 1e-6 and abs(third + z[2][3]*50) < 1e-6)
    y = sweep("* l\nL1 b 0 1m IC=10m\nR1 b 0 5\n.tran 1u 1m uic\n.end\n", 1e-3, 50)
    check("a coil starts with its current", y is not None and
          all(abs(v + .05*math.exp(-5000*s)) < 1e-5 for s, v in zip(y["time"], y["b"]) if s > 2e-6))
    y = sweep("* r\nV1 out 0 PWL(0 0 2u 4 3u 0) r=1u\nR1 out 0 1k\n.end\n", 1e-5, 50)
    check("a PWL that repeats from a time", y is not None and all(
        abs(v - (2e6*s if s < 1e-6 else (lambda u: 2 + 2e6*u if u < 1e-6 else 12 - 4e6*(u + 1e-6))((s - 1e-6) % 2e-6))) < 1e-2
        or abs((s + 1e-9) % 2e-6 - 1e-6) < 1.2e-8 for s, v in zip(y["time"], y["out"])))

    # A circuit of PNP transistors is the mirror image of the same one with NPN, and so is every step of Newton.
    def steps(kind, way):
        path.write_text(f"* m\n.model q {kind}(IS=1e-15 BF=200 VAF=80 RB=50 RC=2 IKF=.1)\nVp p 0 {5*way}\nVi i 0 {.3*way}\nR1 p a 10k\n"
                        f"R2 p b 10k\nR3 p e 4.7k\nQ1 a i t q\nQ2 b o t q\nQ3 t e 0 q\nQ4 e e 0 q\nQ5 p b o q\nR4 o 0 2k\n.end\n")
        p = subprocess.run([str(Path(exe).resolve()), "--netlist-solve", str(path)], cwd=path.parent, capture_output=True, text=True,
                           timeout=HANGS, env=dict(os.environ, NEWTON_TRACE="1"))
        return [abs(float(x)) for x in re.findall(r"max step\s+(\S+)", p.stderr)], volts(p.stdout, "o")
    (one, up), (two, down) = steps("NPN", 1), steps("PNP", -1)
    check(f"PNP and NPN take the same way to the operating point, {len(one)} and {len(two)} steps", abs(up + down) < 1e-9 and
          len(one) == len(two) and all(abs(a - b) <= 1e-5*a + 1e-12 for a, b in zip(one[:-2], two)))

    # The first point at or above x ends the line, and the one before it in the list begins it.
    def walk(points, x):
        for k, (at, value) in enumerate(points):
            if x <= at:
                back = points[k - 1] if k else (at - 1, value)
                return back[1] + (value - back[1])*(x - back[0])/(at - back[0])
        return points[-1][1]
    wrong = []
    for points in ([(0, 0), (4, 4), (2, 1), (6, 9)], [(0, 0), (4, 4), (2, 1), (3, 7), (6, 9), (5, 2)], [(12, 1), (44, 5), (15, 2), (20, 3)],
                   [(0, 0), (1, 1), (1, 5), (1, 6), (2, 7)], [(12, 3), (44, 3), (15, 3), (20, 3)], [(0, 1), (1, 1 + 1e-13), (1, 2)]):
        for x in (-1, .5, 1, 1.5, 3.9, 4, 4.01, 5, 6, 6.01, 13, 30, 44, 50):
            got = volts(run(f"* t\nV1 a 0 {x}\nE1 b 0 TABLE {{V(a)}} = {' '.join(f'({p}, {q!r})' for p, q in points)}\nR1 b 0 1k\n.end\n",
                            "solve"), "b")
            if not abs(got - walk(points, x)) <= 1e-6: wrong.append((points, x, got, walk(points, x)))
    check(f"tables whose points do not rise {wrong[:2]}", not wrong)

    # Any of these files written for any of the programs has to read back as the same circuit.
    def convert(source, *options):
        old, new = path.with_name("old.cir"), path.with_name("new.cir")
        old.write_text(source, encoding="utf8")
        new.unlink(missing_ok=True)
        p = subprocess.run([str(Path(exe).resolve()), "--convert", str(old), "-o", str(new), *options], cwd=path.parent,
                           capture_output=True, text=True, timeout=HANGS)
        return p.returncode, new.read_text(encoding="utf8") if new.exists() else "", p.stderr

    def alike(one, two, names):
        return all(abs(volts(one, n) - volts(two, n)) < 1e-6*max(1, abs(volts(one, n))) for n in names)
    whole = """* a bit of everything
.param rl=1k vt={2*0.6}
.func gain(x) {x*2}
.temp 50
V1 in 0 DC 1.5 AC 1 90 SIN(1.5 1 1k 0 0 30)
VCC vcc 0 12
R1 in b {rl} TC=1m,2u
R3 vcc c 1k
Q1 c b 0 QX 2
.model QX NPN(IS=1e-15 BF=120 VA=80 IK=.1 RB=10 CJE=2p TF=.3n T_MEASURED=25)
E1 e1 0 in 0 3
E2 e2 0 VALUE={limit(V(in)*gain(V(b)),0,vt)+I(R3)*1k}
G1 0 g1 VALUE={if(V(in)>1 & time<1,1m,-1m)*table(V(c),-1,-1,20,1)}
RG1 g1 0 1k
F1 0 f1 V1 2
RF1 f1 0 100
E3 b2 0 VALUE={atan2(-V(in),-2)+sqrt(V(in))+pwrs(-V(in),1.5)+V(in)**3}
S1 vcc s1 in 0 SWM
RS1 s1 0 1k
.model SWM VSWITCH(RON=1 ROFF=1meg VON=2 VOFF=1)
D1 0 d1 DZ
RD1 vcc d1 1k
.model DZ D(IS=1e-14 RS=2 BV=5.1 IBV=1m CJO=50p)
X1 in out AMP G=5
RO out 0 1k
.subckt AMP i o G=2
R1 i m 10k
C1 m 0 1n
E1 o 0 VALUE={G*V(m)}
.ends
L1 in l1 1m
L2 l2 0 4m
K1 L1 L2 .9
RL1 l1 0 1k
RL2 l2 0 1k
.tran 1u 2m
.end
"""
    nets = ("b", "c", "e1", "e2", "g1", "f1", "b2", "s1", "d1", "out")
    first, texts = run(whole, "solve"), {}
    for target in ("ngspice", "ltspice", "pspice"):
        code, texts[target], said = convert(whole, "--to", target)
        check("convert for " + target, code == 0 and not said and "\n.end" in texts[target] and
              all(len(s) <= 100 for s in texts[target].splitlines()))
        check("read back what was written for " + target, alike(first, run(texts[target], "solve"), nets))
    check("each in its own words", "V1 in 0 DC 1.5 AC 1 90 SINE(" in texts["ltspice"] and "VAF=80 IKF=0.1" in texts["ngspice"] and
          "TNOM=25" in texts["ngspice"] and "TNOM=25" in texts["ltspice"] and "T_MEASURED=25" in texts["pspice"] and
          "VSWITCH(" in texts["pspice"] and "VSWITCH(" not in texts["ltspice"] and " M=2" in texts["ngspice"] and
          "VALUE={" in texts["pspice"] and "VALUE={" not in texts["ngspice"] and ".probe" in texts["pspice"])
    with tempfile.TemporaryDirectory() as folder:
        old = Path(folder) / "old.cir"
        old.write_text("* s\nR1 a 0 1k\nV1 a 0 1\n.end\n")
        spelled = f"{folder}/./old.cir"
        ran = subprocess.run([str(Path(exe).resolve()), "--convert", str(old), "-o", spelled], capture_output=True, text=True, timeout=HANGS)
        check("the new file does not replace the old one", ran.returncode == 1 and "would replace" in ran.stderr and
              old.read_text() == "* s\nR1 a 0 1k\nV1 a 0 1\n.end\n")
    code, new, said = convert("* n\nR1 a 0 1k\n(\nV1 a 0 1\n.end\n")
    check("a line that names no part", code == 3 and "R1 a 0 1000" in new and "V1 a 0" in new and "names no part" in said)
    late = "* s\nV1 a 0 PULSE(0 1 1u 1n 1n 1 2)\nE1 b 0 LAPLACE {V(a)} = {%s}\nR1 b 0 1k\n.end\n"
    y = sweep(late % ("-"*5000 + "s^2*0 + -2^2 + --7/(1 + s*1u)"), 1e-5, 50)
    check("5000 signs in a transfer function", y is not None and abs(y["b"][-1] - 3) < 2e-3)
    code, new, said = convert(late % ("2^"*5000 + "1"))
    check("5000 powers in a transfer function", code == 3 and "too many powers" in said)
    code, new, said = convert(".subckt a x y\n"*5000 + "R1 x y 1k\n")
    check("5000 .subckt lines without an end", code == 1 and not new)
    looks = {to: convert("* o\nV1 in 0 SIN(0 1 1k)\nR1 in a.b 1k\nR2 a.b 0 1k\n.print tran V(a.b) V(in)\n.tran 1u 1m\n.end\n", "--to", to)[1]
             for to in ("ngspice", "ltspice", "pspice")}
    check("the nets that a file asks to see", ".print tran v(a_b) v(in)\n" in looks["ngspice"] and ".pr" not in looks["ltspice"] and
          ".probe V([a_b]) V([in])\n" in looks["pspice"])
    plain = "* p\nV1 in 0 SIN(0 1 1000)\nR1 in out 50u\nC1 out 0 4.7n\nD1 out 0 DD\n.model DD D(IS=1e-14 N=1.05)\n.tran 1e-6 0.001\n.end\n"
    once = convert(plain)[1]
    check("a plain file stays plain", "R1 in out 5e-05\n" in once and "C1 out 0 4.7e-09\n" in once and "D1 out 0 DD\n" in once and
          ".tran 1e-06 0.001\n" in once and convert(once)[1] == once)
    held = "* h\n%s\nV1 a 0 SIN(0 1 1k)\nR1 a b 1k\nC1 b 0 1u\n.tran 1u 1m\n.end\n"
    tight = {to: convert(held % ".option reltol=1e-5", "--to", to) for to in texts}
    check(f"a step tolerance goes into the new file {[(c, s) for c, n, s in tight.values()]}",
          all(code == 0 and not said and "\n.options reltol=1e-05\n" in new for code, new, said in tight.values()))
    check("and reads back from it", len(tight) == 3 and
          all("\n.options reltol=1e-05\n" in convert(new)[1] for code, new, said in tight.values()))
    code, new, said = convert(held % ".options plotwinsize=0 reltol=1e-5 abstol=1e-13")
    check("beside the solver options that are left out", code == 3 and "\n.options reltol=1e-05\n" in new and "solver options" in said)
    code, new, said = convert(held % ".options reltol=0")
    check("a tolerance of nothing is none", code == 3 and "reltol" not in new and "solver options" in said)
    code, new, said = convert(held % ".option zero_inductors\n.option fixed_step")
    check(f"a setting of this program alone is named {code} {said!r}", code == 3 and "\n.option" not in new and
          "zero_inductors, which only this program has" in said and "fixed_step, which only this program has" in said)
    parts = """* two
.subckt HALF a b PARAMS: R=1k
R1 a b {R}
R2 b 0 {R}
.ends
.subckt THREE a b
X1 a b HALF R=2k
R3 b 0 2k
.ends
"""
    code, library, said = convert(parts, "--to", "ltspice")
    used = "* u\n" + library + "V1 in 0 3\nX1 in out THREE\n.end\n"
    check("a library stays a library", code == 0 and ".subckt THREE" in library and ".ends" in library and "\n.end\n" not in library and
          abs(volts(run(used, "solve"), "out") - 1) < 1e-6)
    code, given, said = convert("* g\n.param R=1k\nV1 in 0 3\nR1 in out {R}\nR2 out 0 1k\n.end\n", "R=2k")
    check("a parameter given to the converter", code == 0 and "R1 in out 2000" in given)
    lost = convert("* l\nV1 a 0 1\nR1 a 0 1k\nD1 a 0 NOWHERE\n.end\n")
    kept = convert("* l\nV1 a 0 1\nR1 a 0 1k\nD1 a 0 NOWHERE\n.end\n", "--allow-loss")
    check("what cannot be converted is named", lost[0] == 3 and "NOWHERE" in lost[2] and kept[0] == 0 and "D1" in kept[1] and "R1 a 0 1000" in kept[1])
    code, new, said = convert(parts + "$\n-----\n(\nConnections:\n")
    check("marks beside the subcircuits of a library", code == 0 and not said.count("Left out") and ".subckt THREE" in new)
    # A line with two ends of its own, and one of SPICE's with four nets of which two are called as numbers are
    code, new, said = convert("* t\n.param a=1\nR1 a 0 50\nR2 b 0 50\nT1 a b 50 5n IC=2\n.end\n")
    check("a line's starting voltage is named when it is left out", code == 3 and "T1 a 0 b 0 Z0=50 TD=5e-09" in new and "IC of T1" in said)
    code, new, said = convert("* t\n.param a=1\nV1 1 0 5\nT1 1 0 2 0 IC=1,0,0,0 Z0=50 TD=5n\nR1 2 0 50\n.end\n")
    check("a line whose IC comes first", "T1 1 0 2 0 Z0=50 TD=5e-09" in new and "IC of T1" in said)
    code, new, said = convert("* t\n.param a=1\nV1 1 0 5\nR1 1 0 50\nX1 1 0 2 REAL_OPAMP 100k 0.05 ROUT=5\n.end\n")
    check("a part of this program is named by its name", "subcircuit REAL_OPAMP," in said and "X1 1 0 2 REAL_OPAMP" in new)
    def imported(source, use="V1 a 0 1\nR1 a 0 1k\n"):
        file = path.with_name("import.lib")
        file.write_text(source, encoding="utf8")
        path.write_text(use, encoding="utf8")
        p = subprocess.run([str(Path(exe).resolve()), "--import-spice", str(file), "--netlist-solve", str(path)], cwd=path.parent,
                           capture_output=True, text=True, timeout=HANGS)
        file.unlink()
        return p.stdout + p.stderr
    one, two = imported(parts + "$\n---\n"), imported(parts + "A1 in out weird\nV1 in 0 1\n")
    check("import says what it does not take", "in My Circuits" in one and "beside" not in one and "2 lines beside the blocks" in two)
    # What the file or the user calls by the name of a part of this program is the file's or the user's.
    for name in ("REAL_OPAMP", "LM741", "UJT", "SCR", "XOR_GATE", "ANALOG_SWITCH"):
        half = f".subckt {name} p m o\nR1 p o 1k\nR2 o 0 1k\nR3 m 0 1k\n.ends\n"
        use = f"V1 p 0 10\nX1 p 0 o {name}\n"
        for what, text in (("user's own", imported(half, use)), ("user's own beside a .param", imported(half, "* t\n.param x=1\n" + use)),
                           ("file's own", run("* t\n" + half + use + ".end\n", "solve"))):
            check(f"the {what} {name}", abs(volts(text, "o") - 5) < 1e-6)
    check("a block with other pins leaves the part alone",
          abs(volts(imported(".subckt REAL_OPAMP p m o vcc vee\nR1 p o 1k\nR2 o 0 1k\n.ends\n", "V1 p 0 1\nX1 p o o REAL_OPAMP\n"), "o") - 1) < 1e-3)
    code, new, said = convert(parts + "A1 in out weird\nZ1 in out 0 mesfet\n")
    check("lines beside the subcircuits of a library", code == 3 and "A1" in said and "Z1" in said and ".subckt THREE" in new)
    swept = "* w\n.param rval=1k V2=7\nV1 in 0 DC 5 SIN(0 1 1k 0 0 0 5)\nV2 b 0 2\nR1 in b {rval}\n%s\n.end\n"
    code, new, said = convert(swept % ".dc PARAM rval 1k 10k 1k")
    check("a parameter cannot be swept in the new file", code == 3 and "rval" in said and "\n.dc" not in new)
    code, new, said = convert(swept % ".dc V2 0 {rval/200} 0.1")
    check("a source can", "\n.dc V2 0 5 0.1\n" in new and ".dc" not in said)
    code, new, said = convert(swept % ".dc TEMP -40 125 5")
    check("and the temperature", "\n.dc TEMP -40 125 5\n" in new and ".dc" not in said)
    code, new, said = convert(swept % ".dc V1 0 5 0.1")
    check("a source that became a formula cannot", code == 3 and "\n.dc" not in new and ".dc V1" in said and "DC value of V1" in said)
    code, new, said = convert(swept % ".op", "--to", "ltspice")
    check("LTspice counts the cycles of a sine itself", code == 0 and "V1 in 0 DC 5 SINE(0 1 1000 0 0 0 5)" in new)
    check("nothing to convert", convert("* nothing\n.end\n")[0] == 1 and convert("* n\n.end\n", "--to", "nospice")[0] == 1)

    # A follower whose input overshoots in an early round of the solver has to come back from its limit in that same
    # step. It may not leave a spike of its own on the output.
    follower = (".option %s\nV1 in 0 PULSE(0 -2 1m 0 0 5m 10m)\nR1 in m1 1k\nR2 m1 o1 1MEG\nX1 0 m1 o1 OPAMP\n"
                "R3 o1 p2 90k\nR4 p2 0 10k\nX2 p2 o2 o2 TL072\nR5 o2 0 10k\n")
    for mode in ("fixed_step", "adaptive"):
        y = trace(follower % mode, "2e-3", "200", "o2")
        check(f"follower has no spike above its input, {mode} ({max(y):.4f} V)", 1.49 < y[-1] < 1.52 and max(y) < 1.6)
    # A file that reads the temperature is a SPICE file, and those run at 27 C unless they say otherwise.
    for what, text, want in (("temp in a formula", "B1 o 0 V=temp\nR1 o 0 1k\n", 27),
                             ("VT in a formula", "B1 o 0 V=1000*vt\nR1 o 0 1k\n", 8.617333262e-2 * 300.15),
                             ("temp beside a warm resistor", "I1 0 x 1m\nR1 x 0 1k TC1=0.01\nB1 o 0 V=temp\nR2 o 0 1k\n", 27)):
        for ending in ("", ".tran 1m\n"):
            ran = run(text + ending, "solve")
            check(f"{what} is at 27 C{' with .tran' if ending else ''}", abs(volts(ran, "o") - want) < 1e-4 * want)
    # Plain decks without .tran must agree with SPICE translation across options, modifiers, waveforms and errors.
    vd_opt = volts(run(".option temp=100\nV1 in 0 5\nR1 in d 1k\nD1 d 0 1N4148\n", "solve"), "d")
    vd_opts = volts(run(".options temp=100\nV1 in 0 5\nR1 in d 1k\nD1 d 0 1N4148\n", "solve"), "d")
    check(f".option temp=100 matches .options ({vd_opt} vs {vd_opts})", abs(vd_opt - vd_opts) < 1e-5 and vd_opt < 0.55)
    tr_opt = run(".option fixed_step reltol=1e-5\nV1 in 0 PULSE(0 5 100u 1u 1u 400u 1m)\nR1 in out 1k\nC1 out 0 100n\n", "trace", "1e-3", "5")
    check("multi-option .option fixed_step reltol honors fixed_step", "Adaptive:" not in tr_opt and "out" in tr_opt)
    check("negative resistor without .tran", abs(volts(run("V1 in 0 10\nR1 in y 2k\nR2 y 0 -1k\n", "solve"), "y") + 10.0) < 1e-4)
    check("resistor M=2 without .tran", abs(volts(run("V1 in 0 10\nR1 in out 1k M=2\nR2 out 0 1k\n", "solve"), "out") - 20.0 / 3.0) < 1e-4)
    check("voltage source RSER without .tran", abs(volts(run("V1 in 0 10 RSER=1k\nR1 in 0 1k\n", "solve"), "in") - 5.0) < 1e-4)
    r_tc_cold = volts(run("V1 in 0 10\nR1 in out 1k TC1=1e-3\nR2 out 0 1k\n", "temp", "-40"), "out")
    r_tc_hot = volts(run("V1 in 0 10\nR1 in out 1k TC1=1e-3\nR2 out 0 1k\n", "temp", "125"), "out")
    check(f"resistor TC1 moves with temperature ({r_tc_cold} vs {r_tc_hot})", r_tc_cold - r_tc_hot > 0.35)
    pwl_y = sweep("V1 in 0 PWL(0 0 200u 0 +100u 5 1m 5)\nR1 in 0 1k\n", 1e-3, 100, "trace-dense")
    pwl_mid = min(((abs(t - 250e-6), v) for t, v in zip(pwl_y["time"], pwl_y["in"])), default=(1, 9))[1] if pwl_y else 9
    check(f"PWL relative +time ramps smoothly ({pwl_mid:.3f} V at 250 us)", abs(pwl_mid - 2.5) < 0.25)
    p6_y = sweep("V1 in 0 PULSE(0 5 100u 1u 1u 200u)\nR1 in 0 1k\n", 5e-3, 200, "trace-dense")
    p6_late = max((v for t, v in zip(p6_y["time"], p6_y["in"]) if t > 1e-3), default=9) if p6_y else 9
    check(f"6-arg PULSE stays single-shot ({p6_late:.3f} V after 1 ms)", abs(p6_late) < 1e-3)
    lap_v = ac(run("V1 in 0 AC 1\nE1 out 0 in 0 LAPLACE=1/(1+s*1m)\nR1 out 0 1k\n", "ac", "1591.55"))
    check(f"4-node E LAPLACE without braces ({lap_v})", abs(lap_v - 1 / (1 + 1j * 2 * math.pi * 1.59155)) < 1e-3)
    tab_v = volts(run("V1 in 0 1.5\nE1 y 0 in 0 TABLE=(0,0 1,2 2,10)\nR1 y 0 1k\n", "solve"), "y")
    check(f"4-node E TABLE without .tran ({tab_v})", abs(tab_v - 6.0) < 1e-4)
    bad_e = run("V1 in 0 5\nE1 out 0 in 0 lots\nR1 out 0 1k\n", "solve")
    bad_r = run("V1 in 0 10\nR1 in out 1k+1k\nR2 out 0 1k\n", "solve")
    check("invalid E gain is refused", "skipped 1 line" in bad_e or "Left out" in bad_e)
    check("unbraced R arithmetic is refused or evaluated", "skipped 1 line" in bad_r or abs(volts(bad_r, "out") - 10.0 / 3.0) < 1e-4)
    vd_no = volts(run("V1 in 0 5\nR1 in d 1k\nD1 d 0 1N4148\n", "solve"), "d")
    vd_tr = volts(run("V1 in 0 5\nR1 in d 1k\nD1 d 0 1N4148\n.tran 1m\n", "solve"), "d")
    check(f"adding .tran does not shift plain diode temp ({vd_no} vs {vd_tr})", abs(vd_no - vd_tr) < 1e-6)

    # Capacitor IC= and sdt() integrators must not stamp a 1000 S DC hold into small-signal AC.
    for ic in ("0", "5"):
        h = ac(run(f"V1 in 0 AC 1\nR1 in out 1k\nC1 out 0 1u IC={ic}\n", "ac", "159.155"))
        check(f"AC of RC with C IC={ic} ({h})", abs(h - (0.5 - 0.5j)) < 1e-3)
    hs = ac(run("* s\nV1 in 0 AC 1\nB1 out 0 V=sdt(V(in))*1k\nR1 out 0 1k\n.end\n", "ac", "159.155"))
    check(f"AC of sdt() integrator ({hs})", abs(hs - (0.0 - 1.0j)) < 1e-3)

    # Series regulators are unilateral (cannot pump power from OUT to IN) and current-limited.
    bf = volts(run("V_in src 0 2\nR_s src in 1\nX1 in out 0 LDO_REGULATOR\nV_out out 0 5\n", "solve"), "in")
    check(f"back-fed LDO stays passive (V(in)={bf:.4f} V)", bf <= 5.0 and abs(bf - 2.0) < 1e-3)
    bf_open = volts(run("R_b in 0 10k\nX1 in out 0 LDO_REGULATOR\nV_out out 0 5\n", "solve"), "in")
    check(f"back-fed LDO with 10k on IN does not boost (V(in)={bf_open:.4f} V)", -1e-3 <= bf_open <= 5.0)
    sc_v = volts(run("V_a in 0 5\nX1 in out 0 LDO_REGULATOR\nR_a out 0 0.01\n", "solve"), "out")
    sc_i = sc_v / 0.01
    check(f"LDO short-circuit current is limited ({sc_i:.3f} A)", 0.5 < sc_i < 3.0)

    # An unpowered (VCC=0) or reverse-powered (VCC=-5) TIMER_555 must not invent a 5 V supply.
    for tag, deck in (
        ("VCC=0", "X1 0 0 cap cap out TIMER_555\nR1 out cap 10k\nC1 cap 0 10n\nRL out 0 1k\n"),
        ("VCC=-5", "VCC vcc 0 -5\nX1 vcc 0 cap cap out TIMER_555\nR1 out cap 10k\nC1 cap 0 10n\nRL out 0 1k\n"),
    ):
        peaks = []
        for nsteps in ("50", "200", "1000"):
            y = run(deck, "trace-dense", "1e-3", nsteps)
            rows = y.split("time (s)")[1].split("\n\n")[0].splitlines() if "time (s)" in y else [""]
            at = rows[0].split().index("out") + 1 if "out" in rows[0].split() else 0
            vals = [abs(float(r.split()[at])) for r in rows[1:] if r.strip()]
            peaks.append(max(vals) if vals else 999.0)
        check(f"unpowered TIMER_555 ({tag}) stays off across 3 step sizes ({peaks})", max(peaks) < 1e-3)

    # P-channel VDMOS VTOTC must shift |Vto| with the same temperature polarity as N-channel.
    for temp, expect_i in ((27, 1.0), (127, 2.0 * (300.15 / 400.15) ** 1.5 * 2.0)):
        in_i = abs(amps(run(f"* n\n.temp {temp}\nVD d 0 10\nVG g 0 3\nM1 d g 0 MN\n"
                            ".model MN VDMOS(Vto=2 Kp=2 Vtotc=-0.01 Tnom=27)\n.end\n", "solve"), "VD"))
        ip_i = abs(amps(run(f"* p\n.temp {temp}\nVS s 0 10\nVG g 0 7\nVD d 0 0\nM1 d g s MP\n"
                            ".model MP VDMOS(pchan Vto=-2 Kp=2 Vtotc=0.01 Tnom=27)\n.end\n", "solve"), "VD"))
        check(f"NMOS VDMOS at {temp}C ({in_i:.6f} A)", abs(in_i - expect_i) < 1e-4)
        check(f"PMOS VDMOS at {temp}C ({ip_i:.6f} A)", abs(ip_i - expect_i) < 1e-4)

    # Net names >= 16 characters sharing a 15-char prefix must not collide in plain netlists.
    y_div = run("V1 input_node_main 0 10\nR1 input_node_main amplifier_stage_1 1k\n"
                "R2 amplifier_stage_1 0 1k\nR3 amplifier_stage_2 0 1k\n", "solve")
    check("long net names stay distinct in divider",
          abs(amps(y_div, "R1") - 5e-3) < 1e-6 and abs(amps(y_div, "R3")) < 1e-6)
    y_rails = run("V1 power_supply_rail_1 0 10\nR1 power_supply_rail_1 0 1k\n"
                  "V2 power_supply_rail_2 0 5\nR2 power_supply_rail_2 0 1k\n", "solve")
    check("long net names stay distinct on separate voltage rails",
          "NO OPERATING POINT" not in y_rails and
          abs(amps(y_rails, "R1") - 10e-3) < 1e-6 and abs(amps(y_rails, "R2") - 5e-3) < 1e-6)

    # A CMOS bus with all transistors cut off (Gds = 0, no body diode) must be reported FLOATING.
    y_bus = run("* bus\nV1 vdd 0 5\nM1 bus vdd vdd PMOS\nM2 bus 0 0 NMOS\n.end\n", "solve")
    check("all-OFF CMOS bus is reported FLOATING", "FLOATING" in y_bus and "bus" in y_bus)

    # DIODE IS=0 must not produce log(+INF) -> 0*INF = NaN.
    y_is0 = run("V1 in 0 25\nR1 in out 1k\nD1 out 0 DIODE IS=0\n", "solve")
    check("DIODE IS=0 solves cleanly to 25 V without NaN",
          "NOT A SOLUTION" not in y_is0 and abs(volts(y_is0, "out") - 25.0) < 1e-6)

    # Damped-step sign reversal in a 100 V buck switch must not let sw overshoot > 100.05 V.
    buck100 = ("* b\nV1 in 0 100\nVp ctl 0 PULSE(0 5 0 10n 10n 4.99u 10u)\n"
               "X1 in sw ctl ANALOG_SWITCH VON=2.5 VOFF=2.5 RON=0.05 ROFF=1G\n"
               "D1 0 sw 1N4148\nL1 sw out 100u\nC1 out 0 100u IC=45\nR1 out 0 6\n.end\n")
    sw_peaks = [max(sweep(buck100, 1e-4, n, "trace-steps")["sw"]) for n in (50, 200, 1000)]
    check(f"100 V buck switch node stays <= 100.05 V across 3 step sizes ({sw_peaks})", max(sw_peaks) <= 100.05)

    # Crystal motional Cs must be seeded from its DC operating point so pure DC does not ring.
    xtal_dc = "* xdc\nV1 in 0 5\nR1 in a 1k\nX1 a 0 CRYSTAL 40 12.665147955m 20f 5p\n.end\n"
    xtal_out = run(xtal_dc, "trace-steps", "2e-5", "20")
    xtal_tr = sweep(xtal_dc, 2e-5, 20, "trace-steps")
    m_steps = re.search(r"Adaptive:\s+(\d+)\s+accepted steps", xtal_out)
    n_acc = int(m_steps.group(1)) if m_steps else 999999
    xtal_err = max(abs(v - 5.0) for v in xtal_tr["a"]) if xtal_tr else 999.0
    check(f"DC-biased crystal holds 5.0 V quietly (err={xtal_err:.2e} V, {n_acc} steps)",
          xtal_err < 1e-6 and n_acc < 3000)

    # Native NJF/PJF have gate PN junctions, temperature drift, depletion caps, and AC support.
    y_jf = run("VDD vdd 0 10\nVG_p vgp 0 5\nRG1 vgp g1 1k\nRD1 vdd d1 50\nJ1 d1 g1 0 NJF IDSS=10m VP=-2 LAMBDA=0.01\n"
               "VG_n vgn 0 5\nRG3 vgn g3 1k\nRD3 d3 0 50\nJ3 d3 g3 vdd PJF IDSS=10m VP=2 LAMBDA=0.01\n", "solve")
    check("native NJF forward gate clamps via PN diode",
          0.55 < volts(y_jf, "g1") < 0.85 and amps(y_jf, "RG1") > 4e-3)
    check("native PJF forward gate clamps via PN diode",
          9.15 < volts(y_jf, "g3") < 9.45 and amps(y_jf, "RG3") < -4e-3)
    j_lo = volts(run("VDD vdd 0 10\nRD1 vdd d1 500\nJ1 d1 0 0 NJF IDSS=10m VP=-2 LAMBDA=0.01\n", "temp", "-40"), "d1")
    j_hi = volts(run("VDD vdd 0 10\nRD1 vdd d1 500\nJ1 d1 0 0 NJF IDSS=10m VP=-2 LAMBDA=0.01\n", "temp", "125"), "d1")
    check(f"native NJF shifts over temperature (-40C {j_lo:.3f} V vs 125C {j_hi:.3f} V)", abs(j_hi - j_lo) > 0.5)
    # InterFET AN-107: no drift with the gate 0.63 V from pinch-off, and 0.7 %/C less channel against 2.2 mV/C at the gate.
    for kind, sign in (("NJF", 1), ("PJF", -1)):
        still, full = ([abs(amps(run(f"VD d 0 {10*sign}\nVG g 0 {-gate*sign}\nJ1 d g 0 {kind} IDSS=10m VP={-2*sign} LAMBDA=0\n",
                                     "temp", str(c)), "VD")) for c in (-40, 0, 25, 70, 125)] for gate in (2 - 0.63, 0))
        check(f"{kind} drain current holds from -40 to 125 C 0.63 V from pinch-off ({min(still):.4e} to {max(still):.4e} A)",
              abs(still[2]/(10e-3*(0.63/2)**2) - 1) < 1e-3 and max(still)/min(still) < 1.01)
        check(f"{kind} loses 0.7 %/C of its channel and gains 2.2 mV/C of pinch-off",
              all(abs(i/(10e-3*(298.15/(c + 273.15))**2.087*((2 + 2.2e-3*(c - 25))/2)**2) - 1) < 2e-3
                  for c, i in zip((-40, 0, 25, 70, 125), full)))
    h_lo = abs(ac(run("VDD vdd 0 12\nVin in 0 AC 1\nRgate in g 1k\nJ1 out g 0 NJF\nRd vdd out 500\n", "ac", "1e4")))
    h_hi = abs(ac(run("VDD vdd 0 12\nVin in 0 AC 1\nRgate in g 1k\nJ1 out g 0 NJF\nRd vdd out 500\n", "ac", "1e8")))
    check(f"native NJF rolls off at 100 MHz ({h_lo:.3f} -> {h_hi:.3f})", h_lo > 4.0 and h_hi < 0.5 * h_lo)

    # Forward-biased ZENER and VARACTOR at -40 C must scale the forward clamp with log(1e-14/Is).
    y_zf = run("I1 0 a1 100m\nD1 a1 0 ZENER BV=5.1 RZ=7\nI2 0 a2 1\nD2 a2 0 ZENER BV=5.1 RZ=7\n"
               "I3 0 a3 100m\nD3 a3 0 1N4733A\nI4 0 a4 100m\nD4 a4 0 VARACTOR\nI5 0 a5 100m\nD5 a5 0 DIODE\n", "temp", "-40")
    v_ref = volts(y_zf, "a5")
    check("ZENER/1N4733A/VARACTOR forward drop at -40 C matches Shockley",
          abs(volts(y_zf, "a1") - v_ref) < 1e-3 and abs(volts(y_zf, "a3") - 0.7657) < 1e-3 and
          abs(volts(y_zf, "a4") - v_ref) < 1e-3 and abs(volts(y_zf, "a2") - 0.9045) < 5e-3)

    # Slow 60 Hz rectifier 1N4001 has much larger reverse-recovery spike at 5 MHz than fast 1N4148.
    d5m = sweep("Vin in 0 SIN(0 5 5Meg)\nD1 in o4001 1N4001\nR1 o4001 0 1k\n"
                "D2 in o4148 1N4148\nR2 o4148 0 1k\n", 1e-6, 200, "trace-dense")
    m4001, m4148 = min(d5m["o4001"]), min(d5m["o4148"])
    check(f"1N4001 reverse recovery at 5 MHz is worse than 1N4148 ({m4001:.3f} V vs {m4148:.3f} V)", m4001 < m4148)
    # Its data sheet: 15 pF typical at 4 V and 1 MHz, and 2 us from 0.5 A forward to where 1 A of reverse is down to 0.25 A.
    for volt, farad in ((4, 15e-12), (1, 28.3e-12*(1 + 1/0.7)**-0.333), (20, 28.3e-12*(1 + 20/0.7)**-0.333)):
        h = ac(run(f"VB b 0 {volt}\nV1 k b DC 0 AC 1\nD1 out k 1N4001\nR1 out 0 100\n", "ac", "1e6"))
        check(f"1N4001 junction capacitance at {volt} V ({h.imag/(2e8*math.pi)*1e12:.2f} pF)", abs(h.imag/(2e8*math.pi)/farad - 1) < .02)
    trr = sweep("V1 in 0 PULSE(5.9 -9.2 5u 1n 1n 100u)\nR1 in a 10\nD1 a 0 1N4001\n", 10e-6, 2000)
    amp = [(t, (vi - va)/10) for t, vi, va in zip(trr["time"], trr["in"], trr["a"])] if trr else []
    back = [t for t, i in amp if t > 5.05e-6 and i > -0.25]
    check(f"1N4001 recovers in 2 us ({(back[0] - 5e-6)*1e6 if back else math.nan:.2f} us)",
          bool(back) and abs(back[0] - 7e-6) < 0.15e-6 and abs(amp[900][1] - 0.5) < 0.02)

    # G15: .lib file section selects only the named .lib SEC .. .endl section without clobbering tokens.
    (path.parent / "sections.lib").write_text(
        ".lib FAST\n.model DF D(IS=1e-12)\n.endl FAST\n.lib SLOW\n.model DF D(IS=1e-15)\n.endl SLOW\n",
        encoding="utf8")
    y_fast = run("* lib\n.lib sections.lib FAST\nI1 0 a DC 1m\nD1 a 0 DF\n.end\n", "solve")
    y_slow = run("* lib\n.lib sections.lib SLOW\nI1 0 a DC 1m\nD1 a 0 DF\n.end\n", "solve")
    check("SPICE .lib section selects FAST cleanly",
          "Left out" not in y_fast and abs(volts(y_fast, "a") - 0.53599) < 1e-3)
    check("SPICE .lib section selects SLOW cleanly",
          "Left out" not in y_slow and abs(volts(y_slow, "a") - 0.71467) < 1e-3)

    # Coupled inductors refuse non-PSD matrices and duplicate pairs, and K=1 honors M= and L=.
    y_nonpsd = run("* nonpsd\nV1 in 0 PWL(0 0 1u 1 1m 1)\nR1 in p 10\nL1 p 0 1m\nL2 s1 0 1m\nL3 s2 0 1m\n"
                   "K12 L1 L2 0.9\nK23 L2 L3 0.9\nK13 L1 L3 -0.9\nR2 s1 0 10\nR3 s2 0 10\n.tran 1m\n", "trace", "1e-3", "5")
    check("non-PSD coupling matrix is refused and stays passive",
          "non-physical coupling matrix" in y_nonpsd and "88892" not in y_nonpsd and "200008" not in y_nonpsd)
    y_kdup = run("* dup\nV1 in 0 1\nR1 in p 1\nL1 p 0 10m\nL2 s 0 10m\nK1 L1 L2 0.5\nK2 L1 L2 0.5\nR2 s 0 100k\n.tran 1m\n", "solve")
    check("duplicate K pair is refused", "duplicate coupling pair" in y_kdup)
    h_k1m2 = abs(ac(run("* k1m2\nV1 p 0 AC 1\nL1 p 0 10m M=2\nL2 out 0 10m\nK1 L1 L2 1\nR2 out 0 100k\n.tran 1m\n", "ac", "1000")))
    check(f"K=1 honors M=2 ({h_k1m2:.6f} vs sqrt(2))", abs(h_k1m2 - math.sqrt(2)) < 1e-4)
    h_k1leq = abs(ac(run("* k1leq\nV1 p 0 AC 1\nL1 p 0 L=10m\nL2 out 0 L=40m\nK1 L1 L2 1\nR2 out 0 100k\n.tran 1m\n", "ac", "1000")))
    check(f"K=1 honors L= ({h_k1leq:.6f} vs 2.0)", abs(h_k1leq - 2.0) < 1e-4)

    # Differential .ic V(1,2)=5 refuses without corrupting V(1) or creating net '='; .ic I(L1)=1 b=5 keeps b=5.
    y_icdiff = run("* icdiff\nR1 1 2 1k\nR2 2 0 1k\nC1 1 2 1u\n.ic V(1,2)=5\n.tran 1m\n", "solve")
    check("differential .ic V(1,2)=5 is refused without phantom '=' net",
          "differential start" in y_icdiff and "  = " not in y_icdiff and abs(volts(y_icdiff, "1")) < 1e-6)
    y_iciv = run("* iciv\nL1 a 0 1m\nC1 b 0 1u\nR1 b 0 1k\n.ic I(L1)=1 b=5\n.tran 1m\n", "solve")
    check(".ic I(L1)=1 b=5 still sets V(b)=5 V without phantom '=' net",
          "the start of L1" in y_iciv and "  = " not in y_iciv and abs(volts(y_iciv, "b") - 5.0) < 1e-6)

    # G18: --netlist-noise must match AC conductance down to 1 uOhm (Johnson-Nyquist theorem).
    y_n10u = run("R1 out1 0 10u\nR2 out2 0 1m\n", "noise", "out1", "1000")
    m_n10u = re.search(r"^NOISE\s+\S+\s+out1\s+(\S+)", y_n10u, re.M)
    en_want = math.sqrt(4 * 1.380649e-23 * 298.15 * 1e-5)
    check(f"10 uOhm resistor Johnson noise matches sqrt(4kTR) ({m_n10u.group(1) if m_n10u else 'none'})",
          m_n10u is not None and abs(float(m_n10u.group(1)) / en_want - 1.0) < 1e-4)

    # G19: .param s=... must not shadow the Laplace frequency variable s in LAPLACE expressions.
    h_laps = ac(run("* laps\n.param s=10\nV1 in 0 AC 1\nE1 out 0 LAPLACE {V(in)} = {1/(1+s*1m)}\nR1 out 0 1k\n", "ac", "159.155"))
    check(f".param s=10 does not clobber LAPLACE s ({h_laps})", abs(h_laps - complex(0.5, -0.5)) < 1e-4)

    # Unbraced R = expr, behavioral R M=, and SPICE3 value-first model cards on R and C.
    v_runb = volts(run("* runb\nV1 in 0 10\nVc ctrl 0 10\nR1 in out R = 1k + 100*V(ctrl)\nR2 out 0 1k\n.tran 1m\n", "solve"), "out")
    check(f"unbraced behavioral R = expr ({v_runb:.6f} V)", abs(v_runb - 10.0 / 3.0) < 1e-5)
    v_rm2 = volts(run("* rm2\nV1 in 0 10\nVc ctrl 0 10\nR1 in y R={1k + 100*V(ctrl)} M=2\nR2 y 0 1k\n.tran 1m\n", "solve"), "y")
    check(f"behavioral R with M=2 ({v_rm2:.6f} V)", abs(v_rm2 - 5.0) < 1e-5)
    v_rmod = volts(run("* rmod\n.model RMOD RES(R=3)\nV1 in 0 10\nR1 in y 1k RMOD\nR2 y 0 1k\n", "solve"), "y")
    check(f"a value before the model name stands, whatever the card's R is ({v_rmod:.6f} V)", abs(v_rmod - 5) < 1e-5)
    v_rwarm = volts(run("* rwarm\n.model RMOD RES(R=3 TC1=0.01 TNOM=27)\n.temp 127\nV1 in 0 10\nR1 in y 1k RMOD\nR2 y 0 1k\n", "solve"), "y")
    check(f"and the card's temperature counts ({v_rwarm:.6f} V)", abs(v_rwarm - 10/3) < 1e-5)
    h_cmod = ac(run("* cmod\n.model CMOD CAP(TC1=0.01 TNOM=27)\n.temp 127\nV1 in 0 AC 1\nR1 in out 1k\nC1 out 0 1u CMOD\n", "ac", "159.155"))
    check(f"value-first capacitor model card ({h_cmod})", abs(h_cmod - complex(0.2, -0.4)) < 1e-4)

    # Instance modifiers (L IC+M=, D RON+M=, F M=, TEMP= on R/D/Q/M, switch ON, DC+SIN).
    tr_lm = sweep("* lm\nL1 a 0 1m IC=2 M=2\nR1 a 0 1\n.tran 1m uic\n", 1e-3, 5)
    check(f"two coils with IC=2 M=2 start at 2 A together ({tr_lm['a'][-1]:.6f} V)",
          tr_lm is not None and abs(tr_lm["a"][-1] - (-2.0 * math.exp(-2.0))) < 1e-4)
    v_dron = volts(run("* dron\n.model DSW D(RON=100 ROFF=1MEG VFWD=0.7)\nV1 in 0 5.7\nR1 in d 100\nD1 d 0 DSW M=2\n", "solve"), "d")
    check(f"piecewise diode RON honors M=2 ({v_dron:.6f} V)", abs(v_dron - (0.7 + 5.0 / 3.0)) < 1e-3)
    v_darea = volts(run("* darea\n.model DSW D(RON=100 ROFF=1MEG VFWD=0.7)\nV1 in 0 5.7\nR1 in d 100\nD1 d 0 DSW 2\n", "solve"), "d")
    check(f"and not its area ({v_darea:.6f} V)", abs(v_darea - 3.2) < 1e-3)
    y_mef = run("* mef\nV1 in 0 1\nR1 in 0 1k\nF1 0 nf V1 1 M=2\nRf nf 0 1k\nE1 ne 0 in 0 1 M=2\nRe ne 0 1k\n.tran 1m\n", "solve")
    check("CCCS F honors M=2 and E M=2 is reported",
          abs(volts(y_mef, "nf") + 2.0) < 1e-5 and "M=2 of E1" in y_mef)
    v_rtemp = volts(run("* rtemp\nV1 in 0 10\nR1 in out 1k TC1=0.01 TEMP=100\nR2 out 0 1k\n.tran 1m\n", "solve"), "out")
    check(f"resistor instance TEMP=100 ({v_rtemp:.6f} V)", abs(v_rtemp - 10.0 / 2.73) < 1e-4)
    v_d27 = volts(run("* d27\n.model DM D(IS=1e-14 N=1)\nI1 0 d 1m\nD1 d 0 DM\n.end\n", "solve"), "d")
    v_d100 = volts(run("* d100\n.model DM D(IS=1e-14 N=1)\nI1 0 d 1m\nD1 d 0 DM TEMP=100\n.end\n", "solve"), "d")
    check(f"diode instance TEMP=100 lowers Vf ({v_d27:.4f} -> {v_d100:.4f} V)", v_d27 - v_d100 > 0.12)
    i_m100 = abs(amps(run("* m100\n.model M1 NMOS(VTO=1 KP=200u)\nV1 d 0 5\nV2 g 0 2\nM1 d g 0 0 M1 W=10u L=1u TEMP=100\n", "solve"), "V1"))
    check(f"MOSFET instance TEMP=100 reduces Id ({i_m100:.6f} A)", 0.75e-3 < i_m100 < 0.90e-3)
    y_q100 = run("* q100\n.model Q1 NPN(IS=1e-14 BF=100)\nV1 c 0 5\nV2 b 0 0.7\nQ1 c b 0 Q1 TEMP=100\n", "solve")
    check("BJT instance TEMP=100 is reported", "TEMP=100 of Q1" in y_q100)
    y_swon = run("* swon\nVdd vdd 0 10\nR1 vdd y 1k\nVc ctl 0 2.5\nS1 y 0 ctl 0 SWMOD ON\n"
                 ".model SWMOD SW(VT=2.5 VH=0.5 RON=1 ROFF=1MEG)\n.tran 1m\n", "solve")
    check("switch ON initial condition is reported", "ON state of S1" in y_swon)
    y_dcsin = run("V1 in 0 DC 5 SIN(0 1 1k)\nR1 in 0 1k\n.tran 1m\n", "solve")
    check("conflicting DC on SIN source is reported", "DC value of V1" in y_dcsin)

    # Top-level .param redefinition (and .include override) uses last-wins like .subckt,
    # and temperature-dependent params passed into .subckt stay live at .temp.
    (path.parent / "inc_over.lib").write_text(".param rload=1k\n.subckt LDIV a b\nR1 a b {rload}\n.ends\n", encoding="utf8")
    v_over = volts(run("* over\n.include inc_over.lib\n.param rload=3k\nV1 in 0 10\nX1 in y LDIV\nR2 y 0 1k\n", "solve"), "y")
    v_dtop = volts(run("* dtop\n.param rval=1k\n.param rval=3k\nV1 in 0 10\nR1 in y {rval}\nR2 y 0 1k\n", "solve"), "y")
    v_dsub = volts(run("* dsub\n.subckt S a b\n.param rval=1k\n.param rval=3k\nR1 a b {rval}\n.ends\nV1 in 0 10\nX1 in y S\nR2 y 0 1k\n", "solve"), "y")
    check(f"top-level and .include .param overrides match .subckt ({v_over:.4f}, {v_dtop:.4f}, {v_dsub:.4f})",
          abs(v_over - 2.5) < 1e-5 and abs(v_dtop - 2.5) < 1e-5 and abs(v_dsub - 2.5) < 1e-5)
    y_warm = run("* warm\n.temp 100\n.param tval={temp}\nB_top top 0 V=tval\nR_top top 0 1k\n"
                 "X1 sub 0 SUB p={tval}\nR_sub sub 0 1k\n.subckt SUB y g PARAMS: p=0\nB_sub y g V=p\n.ends\n", "solve")
    check(f"warm param passed into .subckt follows .temp 100 ({volts(y_warm, 'sub'):.3f} V)",
          abs(volts(y_warm, "top") - 100.0) < 1e-4 and abs(volts(y_warm, "sub") - 100.0) < 1e-4)

    # Fatal spice_deck_read failure (e.g. recursive .func) must abort instead of falling back to raw SPICE text.
    path.write_text("* rec\n.func f(x) = f(x) + 1\n.model DFAST D(IS=1e-9 N=1)\nV1 in 0 5\n"
                    "R1 in d 1k\nD1 d 0 DFAST\nR2 in y {f(1)}\nR3 y 0 1k\n", encoding="utf8")
    p_rec = subprocess.run([str(Path(exe).resolve()), "--netlist-solve", str(path)],
                           cwd=path.parent, capture_output=True, text=True, timeout=HANGS)
    rec_out = p_rec.stdout + p_rec.stderr
    check("fatal recursive .func aborts import and reports real cause",
          p_rec.returncode != 0 and "function that calls itself" in rec_out and "generic part used" not in rec_out)

    # Ground aliases {0, gnd, gnd!, ground} must agree in both plain decks and SPICE .subckt decks.
    y_gp = run("V1 a 0 10\nR1 a b 1k\nR2 b gnd! 1k\nR3 a c 1k\nR4 c ground 1k\nR5 a d 1k\nR6 d GND 1k\n", "solve")
    check("plain deck treats gnd!, ground, and GND as ground",
          abs(volts(y_gp, "b") - 5.0) < 1e-5 and abs(volts(y_gp, "c") - 5.0) < 1e-5 and abs(volts(y_gp, "d") - 5.0) < 1e-5)
    # In a SPICE file with a net 0, a net called ground is one of its own, at the top and inside a block.
    y_gs = run("* subgnd\nV1 a 0 9\nR0 a c 1k\nR3 c ground 1k\nR4 ground 0 1k\nX1 a b SUBGND\n.subckt SUBGND in mid\nR1 in mid 1k\n"
               "R2 mid ground 1k\nR5 ground 0 1k\n.ends\n.tran 1m\n", "solve")
    check(f"a net called ground beside net 0 ({volts(y_gs, 'c'):.4f}, {volts(y_gs, 'b'):.4f} V)",
          abs(volts(y_gs, "c") - 6) < 1e-5 and abs(volts(y_gs, "b") - 6) < 1e-5)
    y_go = run("* noground\nV1 a ground 10\nR1 a b 1k\nR2 b ground 1k\n.tran 1m\n", "solve")
    check("and it is the ground of a file with no net 0", abs(volts(y_go, "b") - 5) < 1e-5)
    return checks, failures


def cli_test(exe):
    """Check the real CLI, including diagnostics printed after a small residual."""
    cases = [
        ("mixed-case nets", "V1 Rail 0 DC 10\nR1 rail mid 1k\nR2 MID 0 1k\n", True),
        ("AC current offset", "I1 0 n SIN(3m 100m 60)\nR1 n 0 100\n", True),
        ("two isolated drivers", "V1 a 0 DC 1 AC 0.2\nV2 b 0 DC 2\n"
         "Xd1 a out1 a 0 LINE_DRIVER\nXd2 b out2 b 0 LINE_DRIVER\n"
         "R1 out1 0 25\nR2 out2 0 25\n", True),
        ("neutral DAC", ".option neutral_plates\nV1 ref 0 DC 3\n"
         "C1 ref top 2p\nC2 top 0 1p\nXcmp top ref out OPAMP\n", True),
        ("explicit zero charge", "C1 n 0 10u IC=0\nI1 n 0 DC 1m\n", True),
        ("zero charge with ESR", "C1 n 0 10u ESR=5m IC=0 VHALF=2\nI1 n 0 DC 1m\n", True),
        ("invalid saturation", "L1 n 0 1m ISAT=-1\n", False),
        ("invalid core", "L1 n 0 1m RCORE=0\n", False),
        ("missing hysteresis knee", "L1 n 0 1m ICOERC=.1\n", False),
        ("negative play width", "L1 n 0 1m ICOERC=-.1 ISAT=1\n", False),
        ("gap in poles", "M1 d g 0 NMOS RTH=5 CTH=1 RTH3=3 CTH3=4\n", False),
        ("partial second pole", "M1 d g 0 NMOS RTH=5 CTH=1 CTH2=4\n", False),
        ("unsupported pole", "M1 d g 0 NMOS RTH5=2 CTH5=3\n", False),
        ("repeated first pole", "M1 d g 0 NMOS RTH=1 RTH1=1 CTH=2\n", False),
        ("excess amplifier supply", "X1 p m out LM358 VS=31\n", False),
        ("LM741 low rails", "X1 p m out LM741 VS=9\n", False),
        ("LM741 high rails", "X1 p m out LM741 VS=23\n", False),
        ("LM741 nominal out of range", "X1 p m out LM741 TNOM=19\n", False),
        ("duplicate nominal", "X1 p m out LM741 TNOM=25 TNOM=27\n", False),
        ("zero slew", "X1 p m out LM741 SR=0\n", False),
        ("duplicate signed trim", "X1 p m out LM741 VOS=0 VOS=-1m\n", False),
        ("invalid offset drift", "X1 p m out LM741 TCVOS=nan\n", False),
        ("invalid limit slope", "X1 p m out LM741 TCISC=-.1\n", False),
        ("invalid current ceiling", "X1 p m out LM741 ISOURCE=25\n", False),
        ("negative nominal bias", "X1 p m out LM741 IBIAS=-1n\n", False),
        ("no quiescent current", "X1 p m out LM741 IQ=0\n", False),
        ("zero package resistance", "X1 p m out LM741 RTH=0\n", False),
        ("negative heat capacity", "X1 p m out LM741 CTH=-1\n", False),
        ("thermal trim on swing fit", "X1 p m out LM741_DS RTH=100\n", False),
        ("unsupported nominal", "X1 p m out LM358 TNOM=25\n", False),
        ("one recovery rail", "X1 p m out LM358 TRECHI=3u\n", False),
        ("mixed recovery", "X1 p m out TL072 TRECHI=0 TRECLO=3u TREC=1u\n", False),
        ("incomplete loss", "C1 n 0 1u RLOSS=1\n", False),
        ("invalid pole", "C1 n 0 1u RLOSS=1 FLOSS=-1\n", False),
        ("duplicate pole", "C1 n 0 1u RLOSS=1 FLOSS=10k FLOSS=20k\n", False),
        ("missing heat capacity", "M1 d g 0 NMOS RTH=80\n", False),
        ("zero thermal resistance", "M1 d g 0 IRF540N RTH=0 CTH=.1\n", False),
        ("duplicate heat capacity", "M1 d g 0 PMOS RTH=2 CTH=1 CTH=2\n", False),
        ("negative recovery", "X1 in out out REAL_OPAMP TREC=-5u\n", False),
        ("duplicate recovery", "X1 in out out REAL_OPAMP TREC=1u TREC=2u\n", False),
        ("invalid half bias", "C1 n 0 1u VHALF=nan\n", False),
        ("incomplete bias curve", "C1 n 0 1u BIAS=SMOOTH\n", False),
        ("conflicting ESR", "C1 n 0 1u RSER=1 ESR=2\n", False),
        ("coupled forward reference", "K1 l1 L2 0.9\nV1 input 0 DC 1\nR1 input a 100\n"
         "L1 a 0 1m\nL2 b 0 2m\nR2 b 0 20\n", True),
        ("reused winding", "K1 L1 L2 0.6\nK2 L2 L3 0.7\n"
         "L1 a 0 1m\nL2 b 0 2m\nL3 c 0 1m\n", True),
        ("missing winding", "K1 L1 L2 0.8\nK2 L2 L4 0.7\n"
         "L1 a 0 1m\nL2 b 0 2m\nL3 c 0 1m\n", False),
        ("bad model arity", "X1 a b 0 LINE_DRIVER\n", False),
        ("SCR without a cathode", "X1 a g SCR\n", False),
        ("negative holding current", "X1 a g 0 SCR IH=-1m\n", False),
        ("zero gate current", "X1 a g 0 SCR IGT=0\n", False),
        ("duplicate gate voltage", "X1 a g 0 TRIAC VGT=1 VGT=2\n", False),
        ("unknown thyristor option", "X1 a g 0 TRIAC VDRM=400\n", False),
        ("UJT without a base", "X1 e 0 UJT\n", False),
        ("UJT ratio above one", "X1 e 0 0 UJT ETA=1.2\n", False),
        ("OTA with its supplies crossed", "X1 p 0 0 0 OTA VCC=-20\n", False),
        ("delay line with too much on it", "T1 a b 50 5n FOO=1\n", False),
        ("delay line of no impedance", "T1 a b inf 5n\n", False),
        ("resistor of no value", "R1 a 0 nan\n", False),
        ("PLL that runs backwards", "X1 p o o l PLL FMIN=20k\n", False),
        ("Darlington with a base resistor", "Q1 c 0 0 NPN_DARLINGTON RB=10\n", False),
        ("DIAC with a gate rating", "X1 a 0 DIAC VGT=1\n", False),
        ("invalid crystal capacitance", "X1 in 0 CRYSTAL 40 10m 0 5p\n", False),
        ("incomplete crystal", "X1 in 0 CRYSTAL 40 10m\n", False),
        ("invalid amplifier bandwidth", "X1 in out out REAL_OPAMP -1 0.5\n", False),
        ("invalid compensation", "X1 in out out REAL_OPAMP ISLEW=10u CCOMP=0\n", False),
        ("invalid charging current", "X1 in out out REAL_OPAMP ISLEW=-1u CCOMP=200p\n", False),
        ("invalid Early voltage", "Q1 c b 0 EM_2N3904 VAF=-10\n", False),
        ("invalid MCP6001 supply", "X1 in 0 out MCP6001 VS=6\n", False),
        ("unsupported supply selection", "X1 in 0 out TL072 VS=5\n", False),
        ("negative sink", "X1 in 0 out REAL_OPAMP ISINK=-1m\n", False),
        ("zero source limit", "X1 in 0 out REAL_OPAMP ISOURCE=0\n", False),
        ("ambiguous source limit", "X1 in 0 out REAL_OPAMP ISOURCE=5m ISOURCE=4m\n", False),
        ("zero limited output resistance", "X1 in 0 out REAL_OPAMP ISINK=1m ROUT=0\n", False),
        ("bad output charge range", "M1 d 0 0 NMOS CDS=10p CDS0=1p VDS=1\n", False),
        ("missing output voltage scale", "M1 d 0 0 NMOS CDS0=1p\n", False),
        ("invalid gain roll-off", "Q1 c b 0 EM_NPN IKF=0\n", False),
        ("zero BJT rating", "Q1 c b 0 NPN PMAX=0\n", False),
        ("duplicate BJT rating", "Q1 c b 0 NPN PMAX=1 PMAX=2\n", False),
        ("missing Miller scale", "M1 d g 0 IRF540N CGD0=300p\n", False),
        ("negative Miller range", "M1 d g 0 NMOS CGS=8p CGD=2p CGD0=1p VGD=2\n", False),
        ("Miller without lumped gate", "M1 d g 0 NMOS CGD0=100p VGD=1\n", False),
        ("negative transit time", "D1 d 0 DIODE TT=-1n\n", False),
        ("invalid diode grading", "D1 d 0 1N4148 M=1\n", False),
        ("invalid diode emission", "D1 d 0 DIODE N=0\n", False),
        ("invalid diode bias", "D1 d 0 DIODE VJ=0\n", False),
        ("partial gate pair", "M1 d g 0 NMOS CGS=1p\n", False),
        ("conflicting gate models", "M1 d g 0 NMOS CGS=1p CGD=0 TOX=2n\n", False),
        ("negative CDS", "M1 d g 0 PMOS CDS=-2p\n", False),
        ("negative lambda", "M1 d g 0 NMOS LAMBDA=-.2\n", False),
        ("invalid grading", "D1 0 p VARACTOR M=1\n", False),
        ("invalid potential", "D1 0 p VARACTOR VJ=0\n", False),
        ("invalid capacitance", "D1 0 p VARACTOR CJO=-10p\n", False),
        ("zero gate oxide thickness", "M1 0 g 0 PMOS TOX=0\n", False),
        ("negative overlap", "M1 0 g 0 NMOS CGDO=-1p\n", False),
        ("missing ground", "R1 a b 1k\n", False),
        ("overdriven diode", "V1 n 0 DC 2\nD1 n 0 1N4148\n", False),
        ("clamped BJT", "V1 b 0 DC 1.2\nV2 c 0 DC 0.1\nQ1 c b 0 NPN\n", False),
        ("finite base resistance", "V1 b 0 DC 1.2\nV2 c 0 DC 0.1\nQ1 c b 0 2N3904\n", True),
        ("grounded clamp", "V1 a 0 DC 0\nD1 mid a ZENER BV=40 RZ=1.76\n"
         "D2 mid 0 ZENER BV=40 RZ=1.76\n", True),
        ("isolated clamp", "V1 ref 0 DC 1\nD1 mid a ZENER BV=40 RZ=1.76\n"
         "D2 mid b ZENER BV=40 RZ=1.76\n", True),
        ("KCL across current scales",
         "Vbulk bulk 0 DC 100MEG\nRbulk bulk 0 1MEG\n"
         "V1 b 0 DC 1.2\nV2 c 0 DC 0.1\nQ1 c b 0 NPN\n", False),
        ("grounded-input two-stage opamp", TWO_STAGE, True),
    ]
    failures = 0
    with tempfile.TemporaryDirectory(prefix="spice_cli_") as scratch:
        path = Path(scratch) / "input.cir"
        for name, netlist, accepted in cases:
            path.write_text(netlist, encoding="utf-8")
            result = subprocess.run([str(Path(exe).resolve()), "--netlist-solve", str(path)],
                                    cwd=scratch, capture_output=True, text=True,
                                    errors="replace", timeout=HANGS)
            output = result.stdout + result.stderr
            row = classify(output, result.returncode)
            ok = ((row["status"] == "solution") == accepted and
                  (result.returncode == 0) == accepted)
            if accepted:
                ok = ok and not row["skipped"]
            expected = {"two isolated drivers": {"out1": .5, "out2": 1.0},
                        "neutral DAC": {"top": 2}, "explicit zero charge": {"n": 0},
                        "zero charge with ESR": {"n": 0}}
            if accepted and name in expected:
                for net, value in expected[name].items():
                    v = re.search(r"^\s+" + net + r"\s+(\S+) V", output, re.M)
                    ok = ok and v is not None and abs(float(v[1]) - value) < .0001
            if name in ("two isolated drivers", "coupled forward reference"):
                ok = ok and not row["skipped"] and "functional model" in output
            if name == "finite base resistance":
                ib = re.search(r"^\s+Q1\s+(\S+) A through it", output, re.M)
                ok = ok and ib is not None and abs(float(ib[1]) - .04068) < 5e-5 and "OVERLOAD" not in output
            if name in ("grounded clamp", "isolated clamp"):
                ok = ok and ("FLOATING" in output) == (name == "isolated clamp")
            if name == "grounded-input two-stage opamp":
                rail = re.search(r"^\s+VEE\s+(\S+) A through it", output, re.M)
                out = re.search(r"^\s+out\s+(\S+) V", output, re.M)
                ok = (ok and not dc_flags(dict(row, output=output), []) and "BJT OVERLOAD" in output
                      and output.count(" > 0.625 W") == 2
                      and "(base 685 mA)" in output and "(base 684 mA)" in output
                      and output.count("4.31 W in Rb") == 2
                      and rail is not None and -.70 < float(rail[1]) < -.68
                      and out is not None and abs(float(out[1]) + 14.287) < .001)
                trace = subprocess.run([str(Path(exe).resolve()), "--netlist-trace", str(path),
                                        ".001", "40", "--no-ac-preview"],
                                       cwd=scratch, capture_output=True, timeout=HANGS)
                mean = next((line for line in trace.stdout.splitlines()
                             if b"BJT OVERLOAD" in line and b"W mean" in line), b"")
                ok = (ok and trace.returncode == 0 and b"(mean base 685 mA)" in mean
                      and b"(mean base 684 mA)" in mean and mean.count(b"4.31 W in Rb") == 2)
            if name == "AC current offset":
                current = re.search(r"^\s+I1\s+(\S+) A through it", output, re.M)
                ok = ok and current is not None and abs(float(current[1]) - .003) < 1e-9
            if name == "mixed-case nets":
                voltage = re.search(r"^\s+mid\s+(\S+) V", output, re.M)
                ok = ok and voltage is not None and abs(float(voltage[1]) - 5) < 1e-6
            if not ok:
                print(f"FAIL netlist CLI {name}: {row['status']}, exit {result.returncode}\n{output}")
                failures += 1
        extra, errors = analysis_tests(exe, path)
        failures += errors
    print(f"netlist CLI: {len(cases)+extra} checks, {failures} failures")
    return failures


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("corpus", nargs="?", type=Path, help="directory containing index.json")
    parser.add_argument("--exe", type=Path, default=Path("build/tools/template_smoke.exe"))
    parser.add_argument("--output", type=Path, help="write a JSON report including raw diagnostics")
    parser.add_argument("--timeout", type=float, default=30)
    parser.add_argument("--self-test", action="store_true")
    parser.add_argument("--check-cli", action="store_true", help="test actual solver diagnostics")
    args = parser.parse_args()
    if args.self_test:
        return 1 if self_test() else 0
    if args.check_cli:
        return 1 if cli_test(args.exe) else 0
    if args.corpus is None:
        parser.error("provide a corpus directory or --self-test")
    exe = args.exe.resolve()
    if not exe.is_file():
        parser.error(f"solver executable does not exist: {exe}")
    entries = json.loads((args.corpus / "index.json").read_text(encoding="utf-8"))
    if not entries:
        parser.error("corpus index is empty")
    rows = []
    # Some CLI modes write diagnostics relative to cwd; keep them out of the source tree.
    with tempfile.TemporaryDirectory(prefix="spice_corpus_") as scratch:
        for entry in entries:
            path = (args.corpus / entry["file"]).resolve()
            try:
                result = subprocess.run([str(exe), "--netlist-solve", str(path)],
                                        cwd=scratch, capture_output=True, text=True,
                                        errors="replace", timeout=args.timeout)
                output = result.stdout + result.stderr
                row = classify(output, result.returncode)
            except subprocess.TimeoutExpired:
                output = f"timed out after {args.timeout} seconds"
                row = dict(status="timeout", skipped=0, residual=None, returncode=None)
            row.update(id=entry["id"], file=entry["file"], output=output,
                       table=entry.get("tableId", entry["id"]))
            row["flags"] = dc_flags(row, entry.get("gaps", []))
            rows.append(row)
    counts = dict(sorted(Counter(row["status"] for row in rows).items()))
    clean = sum(row["status"] == "solution" and row["skipped"] == 0 for row in rows)
    print(f"{len(rows)} circuits: {counts}; {clean} solutions with nothing skipped")
    tables = {row["table"] for row in rows}
    incomplete = {row["table"] for row in rows if row["flags"]}
    complete = len(tables - incomplete)
    print(f"{complete}/{len(tables)} tables passed DC initialization for every variant")
    unrated = sum("BJT DISSIPATION" in row["output"] for row in rows)
    if unrated:
        print(f"{unrated} circuits have unrated BJT power readings. Use --output for per-device values.")
    for row in rows:
        for line in row["output"].splitlines():
            if "BJT OVERLOAD" in line:
                print(f"  {row['id']}: {line.strip()}")
        if row["status"] != "solution":
            print(f"  {row['id']}: {row['status']} (exit {row['returncode']})")
    if args.output:
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_text(json.dumps(dict(counts=counts, clean=clean, tables=len(tables),
                                              complete_dc_tables=complete, results=rows),
                                          indent=2, allow_nan=False) + "\n", encoding="utf-8")
    # A diagnostic corpus can contain deliberately unsolvable circuits. Still make any
    # rejected result visible to automation instead of silently declaring the run green.
    return 1 if any(row["status"] != "solution" for row in rows) else 0


if __name__ == "__main__":
    raise SystemExit(main())
