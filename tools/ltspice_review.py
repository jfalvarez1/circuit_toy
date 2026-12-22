"""Spot-check the extended EE Review experiments against LTspice batch mode.

Requires numpy. Keep all generated decks and logs in a fresh, local directory.
"""
import argparse
import json
import os
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import re
import subprocess
import tempfile
import numpy as np

# output, duration (0 means operating point), quantity, absolute tolerance
# in V (or seconds/Hz for timing), relative tolerance. These are engineering
# spot checks of a particular observation, not waveform equivalence tests.
CASES = {
    "m02l04": ("out", .02, "span", .1, .02),
    "m05l11-5": ("out", .001, "span", 1e-5, .03),
    "m06l09": ("nout2", 0, "dc", .001, .001),
    "m08l01": ("vco", 4e-6, "frequency", 0, .05),
    "m08l03": ("output", .004, "last", .01, .02),
    "m08l06": ("out_buf", 4e-5, "span", .03, .01),
    "m08l07": ("out", .002, "max", .04, .03),
    "m08l08": ("cap", 16e-6, "frequency", 0, .05),
    "m09l04": ("out", .01, "frequency", 0, .05),
    "m12l14": ("out", .002, "span", 2e-5, .01),
    "m12l15": ("adc_in", .2, "span", .01, .02),
    "m13l01": ("vout", .0001, "span", .002, .02),
    "m13l01-2": ("vout", 0, "dc", .001, .001),
    "m13l01-3": ("vout", .0002, "span", .002, .02),
    "m13l04": ("vout", 30e-6, "last", .002, .03),
    "m14l06": ("out", 45e-6, "last", .002, .03),
    "m14l09": ("out", 0, "dc", .001, .001),
    "m14l10": ("v3", .04, "rise", 2e-5, .01),
    "m14l12-2": ("rail", .1, "last", .005, .05),
    "m15l03": ("cs", 0, "dc", .01, .01),
    "m15l04": ("bat_term", 100, "last", .001, .0001),
    "m17l02": ("out", .001, "span", .02, .03),
    "m17l17": ("vcm", 2e-6, "last", .002, .001),
    "m18l04": ("hp_in", .004, "span", .02, .02),
    "m20l02": ("receiver_in", 60e-9, "max", .05, .03),
    "m20l05": ("rxout", 8.68e-6, "span", .05, .02),
    "m20l06": ("rxd2", 3e-6, "span", .05, .02),
    "m20l08": ("miso", 2e-6, "rise", 6e-9, 0),
    "m20l09": ("dp_rx,dn_rx", 10e-9, "span", .02, .05),
    "m22l04": ("N4", 30e-6, "last", 1, .05),
    "m22l05": ("N3,N2", .0005, "span", .01, .04),
    "m23l06": ("out", 2, "span", .002, .01),
}


def toy(exe, path, duration, points=400, *, dense=False, ac_rser=None):
    cmd = [exe, "--netlist-solve", path] if not duration else [
        exe, "--netlist-trace-dense" if dense else "--netlist-trace", path, str(duration), str(points)]
    if ac_rser is not None:
        if not duration:
            raise ValueError("AC source resistance requires a transient trace")
        cmd.extend(["--ac-rser", str(ac_rser)])
    result = subprocess.run(cmd, capture_output=True, text=True, errors="replace", timeout=90)
    text = result.stdout + result.stderr
    if result.returncode or re.search("skipped |flattened |KCL VIOLATED|FLOATING|IMPLAUSIBLE|NOT A SOLUTION|STEP FAILED", text):
        # Preserve the reason for rejecting an impossible operating point.
        reason = next((line for line in text.splitlines() if "IMPLAUSIBLE" in line), "")
        raise ValueError(reason or (text[:250] + text[-150:]))
    if not duration:
        data = {n.lower(): np.array([float(v)]) for n, v in
                re.findall(r"^\s*(\S+)\s+(\S+) V\s*$", text, re.M)}
        data.update({f"i({n.lower()})": np.array([float(v)]) for n, v in
                     re.findall(r"^\s*(\S+)\s+(\S+) A through it", text, re.M)})
        return data
    table = text.split("time (s)")[1].split("\n\n")[0].splitlines()
    data = np.array([list(map(float, line.split())) for line in table[1:] if line.strip()])
    dt = float(re.search(r"dt = (\S+) s", text).group(1))
    data[:, 0] -= dt  # source is sampled at the beginning of the step
    if not .99 * duration < data[-1, 0] <= duration:
        raise ValueError("Wrong simulation duration")
    return dict(zip(["time"] + table[0].lower().split(), data.T))


def translate(line):
    ref, *pins = line.split()
    kind = ref[0].upper()
    if kind == "V" and pins[2].startswith("TRI("):
        a, b, offset, amplitude, frequency = pins
        low = float(offset[4:]) - float(amplitude)
        period = 1 / float(frequency.rstrip(")"))
        return [f"{ref} {a} {b} PULSE({low} {low+2*float(amplitude)} 0 {period/2} {period/2} 0 {period})"]
    if kind == "X" and pins[2] == "CRYSTAL":
        a, b, _, *params = pins
        rs, ls, cs, cp = params or ("200", "100m", "25.33p", "33p")
        return [f"R{ref} {a} {ref}_r {rs}", f"L{ref} {ref}_r {ref}_l {ls} Rser=0 Rpar=1T",
                f"C{ref} {ref}_l {b} {cs}", f"C{ref}p {a} {b} {cp}"]
    if kind == "T":
        # LTspice derives both initial port levels from the DC operating point.
        a, b, z, td, *init = pins
        if init and (len(init) != 1 or not init[0].startswith("IC=")):
            raise ValueError(line)
        return [f"{ref} {a} 0 {b} 0 Z0={z} TD={td}"]
    if kind == "M":
        d, g, s, model, w, length, lam, vto, kp = pins
        if model == "PMOS":
            vto = "VTO=-" + vto.split("=")[1].lstrip("-")
        return [f"{ref} {d} {g} {s} {s} mod{ref} {w} {length}",
                f".model mod{ref} {model}(level=1 {vto} {lam} {kp})"]
    if kind == "C" and "IC=" in line:
        a, b, value, ic = pins
        if b != "0":
            return [line]  # non-grounded capacitor initial voltage requires UIC
        return [f"{ref} {a} 0 {value}", f".ic V({a})={ic.split('=')[1]}"]
    if kind == "L":
        return [line + " Rser=0"]
    if kind == "D" and "ZENER" in line:
        a, b, _, bv, rz = pins
        # Each matched back-to-back pair has exactly one reverse branch.
        # LTspice applies RS both ways. Split the one series RZ across the pair.
        return [f"{ref} {a} {b} mod{ref}", f".model mod{ref} D({bv} IBV=1m RS={float(rz[3:])/2})"]
    if kind != "X":
        return [line]
    *p, model = pins
    if model == "OPAMP_5V":
        a, b, out = p
        return [f"B{ref} {out} 0 V=limit(1e5*V({a},{b}),0,5)"]
    if (len(pins) == 6 and pins[3] == "REAL_OPAMP" and
            pins[4].startswith("ISLEW=") and pins[5].startswith("CCOMP=")):
        a, b, out, _, current, cap = pins
        # LTspice evaluates the I/C expression, including engineering suffixes.
        return [f"X{ref} {a} {b} {out} ee_real params: sr={{{current[6:]}/{cap[6:]}/1e6}}"]
    if len(pins) == 6 and pins[3] == "REAL_OPAMP":
        a, b, out, _, bw, slew = pins
        return [f"X{ref} {a} {b} {out} ee_real params: bw={bw} sr={slew}"]
    if model == "REAL_OPAMP":
        # 100 dB, 1 MHz, 0.5 V/us, bipolar output headroom of 1.5 V.
        a, b, out = p
        return [f"X{ref} {a} {b} {out} ee_real"]
    if model == "PUMP_SWITCH":
        a, b, ctl = p
        return [f"S{ref} {a} {b} {ctl} 0 pump"]
    if model == "OPAMP":
        a, b, out = p
        return [f"B{ref} {out} 0 V=limit(1e5*V({a},{b}),-15,15)"]
    if model == "SPDT_SWITCH":
        a, b, c, ctrl = p
        return [f"S{ref}a {c} {a} {ctrl} 0 sp", f"S{ref}b {c} {b} 0 {ctrl} sn"]
    if model == "LOGIC_POWER_SWITCH":
        a, b, ctl, _ = pins
        return [f"S{ref} {a} {b} {ctl} 0 lowlogic", ".model lowlogic SW(Ron=1m Roff=1G Vt=0.5)"]
    if model in ("PWM_DRIVEN_SWITCH", "IDEAL_SWITCH", "ANALOG_SWITCH"):
        a, b, ctl, *rest = p
        sw = "analog" if model == "ANALOG_SWITCH" else "power"
        return [f"S{ref} {a} {b} {ctl} 0 {sw}"]
    if model == "OPEN_DRAIN_DRIVER":
        ctl, out, gnd = p
        return [f"S{ref} {out} {gnd} {ctl} 0 sink"]
    if model == "NOT_GATE":
        return [f"B{ref} {p[1]} 0 V=if(V({p[0]})>2.5,0,5)"]
    if model == "XOR_GATE":
        a, b, out = p
        return [f"B{ref} {out} 0 V=if((V({a})>2.5)^(V({b})>2.5),5,0)"]
    if model == "SR_LATCH":
        s, r, q = p
        return [f"A{ref} {s} {r} 0 0 0 0 {q} 0 SRFLOP Vhigh=5 Ref=2.5 Td=1n"]
    if p[-1] == "SHIFT2":
        d, clk, q, q2, _ = p
        return [f"A{ref}{v} {u} 0 {clk} 0 0 0 {v} 0 DFLOP Vhigh={model} Ref=1.65 Td=0.1n"
                for u, v in [(d, q), (q, q2)]]
    if "VCO" in p:
        inp, out, ground, _, base = p
        return [f"B{ref} {out} {ground} V=if(sin(2*pi*idt({base}+{model}*V({inp})))<0,5,0)"]
    raise ValueError("No LTspice model for " + line)


MODELS = """
.subckt ee_real p n out params: bw=1MEG sr=0.5
Bdrive 0 x I=limit(2*pi*bw*1n*(V(p,n)+15.811u*(V(p)+V(n))),-sr*1m,sr*1m)
Rdom x 0 {1e5/(2*pi*bw*1n)}
Cdom x 0 1n
Bclamp x 0 I=V(x)-limit(V(x),-13.5,13.5)
Ebuf y 0 x 0 1
Rout y out 75
.ends
.model EM_NPN NPN(IS=10f BF=100 BR=1)
.model EM_PNP PNP(IS=10f BF=100 BR=1)
.model EM_2N3904 NPN(IS=6.734f BF=416.4 BR=0.7371)
.model EM_2N3906 PNP(IS=1.41f BF=180.7 BR=4.977)
.model pump SW(Ron=50m Roff=1G Vt=2.5)
.model diode D(IS=1e-14)
.model 2N3904 NPN(IS=6.7f BF=200 VAF=74 RB=20 TF=301.2p TR=239.5n CJE=4.493p CJC=3.638p)
.model 2N3906 PNP(IS=14f BF=180 VAF=100 RB=20 TF=179.3p TR=33.42n CJE=8.063p CJC=9.728p)
.model sp SW(Ron=1u Roff=1T Vt=2.5)
.model sn SW(Ron=1u Roff=1T Vt=-2.5)
.model power SW(Ron=1m Roff=1G Vt=2.5)
.model analog SW(Ron=100 Roff=1G Vt=2.5)
.model sink SW(Ron=10 Roff=1G Vt=2.5)
.options plotwinsize=0 numdgt=15 reltol=1e-5
"""


# One case per table that was still flagged before direct model support.
DIRECT = {k: v for k, v in CASES.items() if k not in ("m06l09", "m13l01-2")}
DIRECT.update({
    "m05l11-5": ("out", .001, "last", .02, 0),  # negative rail overload, also check DC supply current
    "m22l04": ("N4", 200e-6, "max", 1, .001),
    "m12l14": ("out", 1/30, "span", 2e-5, .01),
    "m17l02": ("hold", .001, "span", .02, .03),
    "m22l05": ("N3,N2", 1/30, "span", .01, .04),
})


def direct_reference(path, nodes, duration, *, steps=None, frequencies=None, temperature=None, noise=None, ac_rser=None):
    """Use the same device lines as the app, with independent LTspice subcircuits."""
    lines = path.read_text(encoding="utf8").splitlines()
    library = Path(__file__).with_name("ee_models.lib").read_text(encoding="ascii")
    blocks = set(re.findall(r"^\.subckt (\S+)", library, re.M))
    body = ["* " + path.stem]
    if temperature is not None:
        nominal = temperature if any(" EM_" in s for s in lines) else 25
        body.extend([f".temp {temperature}", f".options tnom={nominal}"])
        if any(s.endswith((" ANALOG_SWITCH", " PUMP_SWITCH")) for s in lines) and ".option cold_start" in lines:
            body.append(".options solver=alt")
            if any(s.endswith(" PUMP_SWITCH") for s in lines):
                body.append(".options cshunt=1f")
    for line in lines:
        if not line or line.startswith(("*", ".")):
            continue
        ref, *p = line.split()
        kind = ref[0].upper()
        if kind == "X" and p[-1] in blocks:
            body.append(line)
        elif kind == "C" and ".option zero_inductors" in lines:
            body.append(line)
        elif kind == "X" and p[-2] == "XOR_GATE":
            a, b, out, _, high = p
            mid = float(high) / 2
            body.append(f"B{ref} {out} 0 V=if((V({a})>{mid})^(V({b})>{mid}),{high},0)")
        elif kind == "M" and len(p) == 4:
            d, g, s, model = p
            params = {"POWER_NMOS": "NMOS W=10m L=1u LAMBDA=0.04 VTO=0.7 KP=110u",
                      "NMOS_10M": "NMOS W=80m L=1u LAMBDA=0.04 VTO=0.7 KP=110u",
                      "PMOS_20M": "PMOS W=106m L=1u LAMBDA=0.04 VTO=0.7 KP=110u",
                      "POWER_PMOS": "PMOS W=1 L=1u LAMBDA=0.04 VTO=0.7 KP=110u",
                      "IRLZ44N": "NMOS W=1u L=1u LAMBDA=0.005 VTO=1.5 KP=13"}
            body.extend(translate(f"{ref} {d} {g} {s} {params[model]}"))
            if model in ("POWER_NMOS", "NMOS_10M"):
                body.append(f"C{ref}oss {d} {s} 100p")
        elif kind == "D" and "ZENER" in line and sum(" ZENER " in s for s in lines) == 1:
            a, b, _, bv, rz = p
            body.extend([f"{ref} {a} {b} mod{ref}", f".model mod{ref} D({bv} IBV=1m RS={rz[3:]})"])
        elif kind == "V" and ac_rser is not None and p[2].upper().startswith("SIN("):
            body.append(f"{line} Rser={ac_rser}")
        elif kind == "V" and not frequencies and p[-2] == "AC" and len(p) in (4, 6):
            offset = p[3] if len(p) == 6 else "0"
            series = "" if ac_rser is None else f" Rser={ac_rser}"
            body.append(f"{ref} {p[0]} {p[1]} SIN({offset} {p[-1]} 60) AC {p[-1]}{series}")
        elif kind == "Q" and len(p) == 5 and p[4].startswith("VAF="):
            c, b, e, model, vaf = p
            definition = re.search(rf"^\.model {re.escape(model)} (.+)\)$", MODELS, re.M)
            if not definition:
                raise ValueError(f"Unknown BJT model {model}")
            params = re.sub(r" VAF=\S+", "", definition[1])
            body.extend([f"{ref} {c} {b} {e} early{ref}", f".model early{ref} {params} {vaf})"])
        elif ref.upper() == "K":
            body.append("Kpair " + " ".join(p))
        else:
            body.extend(translate(line))
    devices = MODELS
    if ".option external_bjt_caps" in lines:
        devices = re.sub(r" TF=[^)]*", "", devices)
    body.extend([devices, library, ".model NPN NPN(IS=10f BF=100 VAF=100)",
                 ".model PNP PNP(IS=10f BF=100 VAF=100)", ".model Q2N2222 NPN(IS=14f BF=200 BR=3)",
                 ".model 1N4148 D(IS=2.52n N=1.752 BV=100)", ".model SCHOTTKY D(IS=31.7u N=1.37)"])
    save = ".save " + " ".join(n if n.lower().startswith(("i(", "ic(", "ib(")) else f"V({n})" for n in nodes)
    if path.stem == "m05l11-5":
        save += " I(VEE)"
    if path.stem == "m22l04":
        save += " V(IN) V(N2) I(Rdamp)"
    if temperature is not None and any(re.search(r" (IDEAL_SWITCH|POWER_NMOS|NMOS_10M|LOGIC_POWER_SWITCH)$", s) for s in lines):
        body.append(".options method=gear reltol=0.0005")
        # Avoid LTspice taking sub-attosecond steps at the instant an
        # ideal switch opens into an inductor without a switch capacitance.
        if any(re.search(r" (IDEAL_SWITCH|LOGIC_POWER_SWITCH)$", s) for s in lines):
            body.append(".options cshunt=1p")
    if ".option trapezoidal" in lines:
        # An ideal inductor with Rser=0 can still get automatic parallel
        # damping in LTspice. Match the lossless lead in the high-Q test.
        body.append(".options method=trap dampinductors=0")
        # Resolve the fast ringing for peak measurements. The long settling
        # test uses the ordinary tolerance and a microsecond input ramp.
        if duration <= 1e-6:
            body.append(".options trtol=1 reltol=1e-8")
    if not noise:
        body.append(save)
    uic = any(s in lines for s in (".option cold_start", ".option neutral_plates", ".option zero_inductors"))
    uic |= any(s.startswith("C") and " IC=" in s and s.split()[2] != "0" for s in lines)
    if noise:
        output, src = noise
        body.append(f".noise V({output}) {src} dec 100 {min(frequencies)} {max(frequencies)}")
    elif frequencies:
        body.append(f".ac dec 200 {min(frequencies)} {max(frequencies)}")
    elif duration:
        steps = steps or (20000 if path.stem == "m22l04" else 16000)
        body.append(f".tran 0 {duration} 0 {duration / steps}" + (" uic" if uic else ""))
    else:
        body.append(".op")
    return "\n".join(body + [".end", ""])


def reference(path, nodes, duration):
    lines = path.read_text(encoding="utf8").splitlines()
    body = ["* " + path.stem] + [s for s in lines if s.startswith("* LAB:")]
    if any(s.startswith("Xk ") for s in lines):
        info = next(s for s in lines if s.startswith("* LAB: Coupled"))
        k, l1, l2 = re.search(r"K=(\S+), primary (\S+), secondary (\S+)\.", info).groups()
        _, _, q, _, t, _, _ = next(s for s in lines if s.startswith("Xk ")).split()
        for key, end, value in [("L1", q, l1), ("L2", t, l2)]:
            start = next(s for s in lines if s.startswith(key + " ")).split()[1]
            body.append(f"{key} {start} {end} {value} Rser=0")
        body.append(f"K1 L1 L2 {k}")
        lines = [s for s in lines if not s.startswith(("L1 ", "L2 ", "Lmag ", "Xk "))]
    for line in lines:
        if line and not line.startswith(("*", ".")):
            body.extend(translate(line))
    body.append(MODELS)
    body.append(".save " + " ".join(f"V({n})" for n in nodes))
    body.append(f".tran 0 {duration} 0 {duration / 16000}" if duration else ".op")
    return "\n".join(body + [".end", ""])


def ltspice(lt, path, duration, *, ac=False):
    result = subprocess.run([lt, "-b", "-ascii", path], cwd=path.parent, capture_output=True,
                            creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0), timeout=180)
    log = path.with_suffix(".log").read_text(errors="replace")
    raw = path.with_suffix(".raw")
    if result.returncode or not raw.exists() or "simulation failed" in log.lower():
        raise ValueError(log[-650:])
    b = raw.read_bytes()
    # Some Windows versions write the unit Hz½ as a single ANSI byte.
    encoding = "utf-16-le" if b"\0" in b[:30] else "utf-8-sig"
    try:
        text = b.decode(encoding)
    except UnicodeDecodeError:
        text = b.decode("cp1252")
    text = text.replace("\r\n", "\n")
    header, values = text.split("Values:\n")
    keys = [line.split()[1].lower() for line in header.split("Variables:\n")[1].splitlines() if line.strip()]
    if ac:
        data = np.array([complex(*map(float, s.split()[-1].strip("()").split(",")))
                         for s in values.splitlines() if s.strip()]).reshape(-1, len(keys))
    else:
        data = np.array([float(s.split()[-1]) for s in values.splitlines() if s.strip()]).reshape(-1, len(keys))
    if duration and data[-1, 0] < .999 * duration:
        raise ValueError("Incomplete LTspice run: " + log[-300:])
    return {k[2:-1] if k.startswith("v(") else k: col for k, col in zip(keys, data.T)}


def observe(data, nodes, metric, duration):
    y = data[nodes[0]]
    if len(nodes) == 2:
        y = y - data[nodes[1]]
    if metric == "dc":
        return float(y[-1])
    t = data["time"]
    if metric == "frequency":
        y, t = y[t > duration * .2], t[t > duration * .2]
    if metric in ("frequency", "rise"):
        mid = (y.min() + y.max()) / 2
        edges = t[1:][(y[:-1] < mid) & (y[1:] >= mid)]
        if metric == "rise" and len(edges) and np.ptp(y) > 2:
            return float(edges[0])
        if len(edges) < 2:
            raise ValueError(f"Missing edges, extrema {y.min():.5g} to {y.max():.5g}")
        return float((len(edges) - 1) / (edges[-1] - edges[0]))
    return float({"last": y[-1], "max": y.max(), "span": np.ptp(y)}[metric])


def check_preview(app, src):
    directive, = [s for s in src.read_text(encoding="utf8").splitlines() if s.startswith(".scope ")]
    nets = directive.split()[2:]
    if nets and nets[0].lower().startswith("steps="):
        nets.pop(0)
    with tempfile.TemporaryDirectory() as tmp:
        state = Path(tmp) / "preview.json"
        env = dict(os.environ, SDL_VIDEODRIVER="dummy")
        subprocess.run([app.resolve(), "--netlist", src.resolve(), "--size", "1600x960",
                        "--frame", "3", "--state-out", state, "--shot", state.with_suffix(".bmp"),
                        "--exit", "--no-update-check"], cwd=tmp, env=env, capture_output=True,
                       check=True, timeout=90)
        data = json.loads(state.read_text())
    traces = data["scope"]["traces"]
    if len(nets) != len(traces) or data["sim_running"] or any(t["visible"] < 2 for t in traces):
        raise ValueError("Incomplete scope preview for " + " ".join(nets))
    return dict(zip(nets, traces))


def compare(name, args):
    signal, duration, metric, absolute, relative = (DIRECT if args.direct else CASES)[name]
    bias_check = args.direct and name == "m05l11-5"
    surge_check = args.direct and name == "m22l04"
    nodes = signal.lower().split(",")
    src = args.decks / (name + ".cir")
    deck = args.output / (name + ".cir")
    row = dict(id=name, signal=signal, seconds=duration, metric=metric, ok=False)
    surge_traces = {}
    for engine in ("toy", "lt"):
        try:
            if engine == "lt":
                generate = direct_reference if args.direct else reference
                deck.write_text(generate(src, nodes, duration), encoding="ascii")
                data = ltspice(args.ltspice, deck, duration)
            else:
                data = toy(args.exe, src, duration, 500 if surge_check else 400)
            if bias_check:
                dc = data if engine == "lt" else toy(args.exe, src, 0)
                row[engine + "_supply_amps"] = float(dc["i(vee)"][0])
            if surge_check:
                current = data["i(rdamp)"] if engine == "lt" else (data["n3"] - data["n4"]) / .5
                row[engine + "_damping_amps_30us"] = float(np.interp(30e-6, data["time"], current))
                row[engine + "_n2_peak"] = float(data["n2"].max())
                surge_traces[engine] = dict(data, damping_amps=current)
            row[engine] = observe(data, nodes, metric, duration)
        except Exception as exc:
            row[engine + "_error"] = str(exc)
    if "lt" in row and "toy" in row:
        row["delta"] = abs(row["toy"] - row["lt"])
        row["limit"] = absolute + relative * abs(row["lt"])
        row["ok"] = row["delta"] <= row["limit"] and abs(row["lt"]) > 1e-9
        if bias_check:
            row["ok"] &= (-.35 < row["lt_supply_amps"] < -.32 and -14.4 < row["lt"] < -14.2
                          and abs(row["toy_supply_amps"] - row["lt_supply_amps"]) < .005)
        if surge_check:
            # Compare the plateau, falling edge and recovery at the same times.
            # A peak alone misses a source that falls one rise time too early.
            trace, ref = surge_traces["toy"], surge_traces["lt"]
            row["ok"] &= (len(trace["time"]) == 500 and abs(row["toy_n2_peak"] - row["lt_n2_peak"]) < 1)
            for key, limit in (("in", .01), ("n2", 1), ("n4", 1), ("damping_amps", .5)):
                target = np.interp(trace["time"], ref["time"], ref[key])
                error = float(np.max(np.abs(trace[key] - target)))
                row[key + "_max_error"] = error
                row["ok"] &= error < limit
    if args.app:
        try:
            row["preview"] = check_preview(args.app, src)
        except Exception as exc:
            row["preview_error"] = str(exc)
            row["ok"] = False
    print(name, metric, *(f"{row[k]:.6g}" if k in row else row[k+"_error"][-110:] for k in ("toy", "lt")),
          "OK" if row["ok"] else "CHECK", flush=True)
    return row


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("decks", type=Path, help="Output from ee_review.js")
    parser.add_argument("--direct", action="store_true", help="Use direct export instead of --labs")
    parser.add_argument("--exe", type=Path, required=True)
    parser.add_argument("--app", type=Path, help="Also render and check each .scope preview")
    parser.add_argument("--ltspice", type=Path, default=Path(os.environ.get("LOCALAPPDATA", "")) /
                        "Programs/ADI/LTspice/LTspice.exe")
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--jobs", type=int, default=3)
    parser.add_argument("--only", nargs="+", choices=CASES)
    args = parser.parse_args()
    cases = DIRECT if args.direct else CASES
    if args.only and set(args.only) - cases.keys():
        parser.error("Case unavailable for the selected mode")
    args.output = args.output.resolve()
    args.output.mkdir(parents=True, exist_ok=False)
    with ThreadPoolExecutor(args.jobs) as pool:
        rows = list(pool.map(lambda name: compare(name, args), args.only or cases))
    (args.output / "comparison.json").write_text(json.dumps(rows, indent=2, allow_nan=False) + "\n")
    print(sum(r["ok"] for r in rows), "of", len(rows), "within tolerance")
    raise SystemExit(any(not r["ok"] for r in rows))
