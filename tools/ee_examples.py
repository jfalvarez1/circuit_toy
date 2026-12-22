"""Make optional, labelled Circuit Toy experiments from the unmodified course export.

The original decks and EE Review files stay read-only. Each substitution consumes
one full expected line. A changed lesson needs a new review before export.
"""
import argparse
import json
from pathlib import Path


def example(note, scope, changes, *extra):
    return note, scope, changes, extra


colpitts = example(
    "Common-base comparison. Move the divider tap to the emitter and bypass the base.",
    "10u collector emitter",
    {"C1 collector base 100p": "C1 collector emitter 100p",
     "C2 base 0 100p": "C2 emitter 0 100p", "CE emitter 0 10n": "CE base 0 10n"})

filter_series = {"L1 in out 10u": "L1 in winding 10u", "Rl in out 20m": "Rl winding out 20m"}

EXAMPLES = {
    "m05l11-4": example(
        "Give the mirror a 10 kOhm output load to ground to set its DC level under sine drive.",
        "5m inp out", {}, "Rtest out 0 10k"),
    "m05l11-5": example(
        "Add 9.53 kOhm Q5 emitter degeneration, 1 nF compensation and a 1 kOhm crossover path. "
        "Ground the feedback divider and drive with 1 mV at 1 kHz.",
        "2m inp out",
        {"Q5 s3in s2out vee 2N3904": "Q5 s3in s2out emit5 2N3904",
         "RI inp inm 10k": "RI 0 inm 10k",
         "VINP inp 0 DC 0 AC 1m": "VINP inp 0 SIN(0 1m 1k) AC 1m"},
        "RE5 emit5 vee 9.53k", "Cdom s2out 0 1n", "Rassist s3in out 1k"),
    "m07l02": example(
        "Compare a light 1 kOhm load with the original 8 ohms using the same small-signal BJTs.",
        "5m in out", {"RLOAD out 0 8": "RLOAD out 0 1k"}),
    "m09l01": colpitts,
    "m09l01-3": colpitts,
    "m09l01-5": example(
        "Lighten the RC ladder load with 100 kOhm input and set the inverting gain to 35. Seed C1 at 1 mV.",
        "10m out in",
        {"RIN in inv 1k": "RIN in inv 100k", "RF inv out 29k": "RF inv out 3.5MEG",
         "C1 n1 0 10n": "C1 n1 0 10n IC=1m"}),
    "m09l03": example(
        "Characterize the crystal in isolation with a 1 V AC source and a 1 kOhm sense resistor. "
        "The original inverter, shunt and loads are disconnected for this impedance test.",
        None, {"M1 out in vdd PMOS W=10u L=1u LAMBDA=0.04 VTO=0.7 KP=110u": None,
               "M2 out in 0 NMOS W=10u L=1u LAMBDA=0.04 VTO=0.7 KP=110u": None,
               "RF out in 1m": "Rtest out 0 1k",
               "C1 in 0 18p": None, "C2 out 0 18p": None, "VDD vdd 0 DC 3.3": "Vtest in 0 AC 1"}),
    "m11l02": example(
        "Compare assumed 10 and 100 uA stage bias with 100 kHz and 1 MHz gain-bandwidth, "
        "and 0.05 and 0.5 V/us slew. The supply sinks model quiescent power only.",
        "100u out1 out2",
        {"XU1 in fb1 out1 REAL_OPAMP": "XU1 in fb1 out1 REAL_OPAMP 100k 0.05",
         "XU2 in fb2 out2 REAL_OPAMP": "XU2 in fb2 out2 REAL_OPAMP 1MEG 0.5"},
        "Iq1 vcc 0 DC 10u", "Iq2 vcc 0 DC 100u"),
    "m12l12": example(
        "Connect 48 V to the open end of LLOAD and use a power NMOS with 100 pF output capacitance.",
        "3u gate drain source",
        {"VDD drain 0 DC 48": "VDD vdd 0 DC 48",
         "M1 drain gate source NMOS W=10u L=1u LAMBDA=0.04 VTO=0.7 KP=110u":
             "M1 drain gate source NMOS_10M"}),
    "m13l01-3": example(
        "Supply the capacitor and load with the 3.3 V regulator from the first table, driven from 5 V.",
        "200u vout", {".option cold_start": None},
        "VIN vin 0 DC 5", "XLDO vin vout 0 LDO_REGULATOR"),
    "m14l02": example(
        "Join the undriven in_filt net to in. Retain the parallel loss and series resistance.",
        None, {"L_FB in_filt out_filt 1u": "L_FB in out_filt 1u",
               "R_LOSS in_filt fb_out 120": "R_LOSS in fb_out 120"}),
    "m14l06": example(
        "Reverse the secondary dots, return the RCD clamp to the input rail and use 20% duty for the 150 V bus.",
        "45u sw out",
        {"L2 sec_a 0 50u": "L2 0 sec_a 50u", "Csnub snub_cap 0 10n": "Csnub snub_cap in 10n",
         "Vpwm pwm 0 PULSE(0 10 0 1n 1n 2.25u 4.5u)": "Vpwm pwm 0 PULSE(0 10 0 1n 1n 898n 4.5u)",
         "Rsnub snub_cap sw 10k": "Rsnub snub_cap in 10k"}),
    "m14l07-ac": example("Put winding resistance in series with L1 for the AC test.", None, filter_series),
    "m14l07-tran": example("Put winding resistance in series with L1 for the pulse test.",
                           "100u in out", filter_series),
    "m16l03": example(
        "Stack each differential source on its common-mode source and add matched 5 kOhm feedback "
        "to both input amplifiers. Retain the 100 ohm gain resistor between the inverting inputs.",
        "5m inP out",
        {"VINP inP 0 SIN(0 1m 1k) AC 1m": "VINP inP cmP SIN(0 1m 1k) AC 1m",
         "VINN inN 0 SIN(0 -1m 1k) AC 1m": "VINN inN cmN SIN(0 -1m 1k) AC 1m",
         "VCM inP 0 SIN(0 100m 60) AC 100m": "VCM cmP 0 SIN(0 100m 60) AC 100m",
         "VCM2 inN 0 SIN(0 100m 60) AC 100m": "VCM2 cmN 0 SIN(0 100m 60) AC 100m",
         "XU1 inP 0 bufP OPAMP": "XU1 inP nP bufP OPAMP",
         "XU2 inN 0 bufN OPAMP": "XU2 inN nN bufN OPAMP",
         "RGAIN bufP bufN 100": "RGAIN nP nN 100"},
        "Rfp bufP nP 5k", "Rfn bufN nN 5k"),
    "m16l04": example(
        "Put the PMOS source at +12 V and drive the gates relative to their rails with non-overlapping pulses. "
        "Fixed duty tests the carrier and filter only.",
        "11u sw filt",
        {"M1 vdd gate_h sw POWER_PMOS": "M1 sw gate_h vdd PMOS_20M",
         "M2 sw gate_l vss POWER_NMOS": "M2 sw gate_l vss NMOS_10M",
         "VGATE_H gate_h 0 PULSE(-12 12 0 1n 1n 550n 1.1u)": "VGATE_H gate_h 0 PULSE(12 0 10n 2n 2n 526n 1.1u)",
         "VGATE_L gate_l 0 PULSE(12 -12 0 1n 1n 550n 1.1u)": "VGATE_L gate_l 0 PULSE(-12 0 560n 2n 2n 526n 1.1u)"}),
    "m17l02": example(
        "Buffer the held voltage with unity feedback. Read the hold node with a virtual 8-bit, 3.3 V instrument.",
        "1m in hold out", {"XU1 hold 0 out OPAMP_5V": "XU1 hold out out OPAMP_5V"}),
    "m17l04": example(
        "First-order demonstration. Use a feedback capacitor, a clocked one-bit quantizer at 1 MHz "
        "and a bipolar 1 V feedback DAC.",
        "100u int bit",
        {"XU1 sum fb int OPAMP": "XU1 0 sum int OPAMP", "RINT sum int 10k": "RINT sum int 10MEG",
         "CINT int 0 1n": "CINT int sum 1n IC=0", "XU2 int 0 comp OPAMP": "XU2 0 int comp OPAMP_5V",
         "EDAC fb 0 comp 0 0.5": "EDAC fb 0 mid bit 0.4"},
        "Vmid mid 0 DC 2.5", "Vclock clk 0 PULSE(0 5 500n 1n 1n 498n 1u)",
        "Xsample comp clk bit unused SHIFT2 5"),
    "m20l08": example(
        "Use the timing in the prose. Start the clock at 25 ns with a 50 ns period and alternate data every 50 ns.",
        "2u mosi miso",
        {"VCLK clk 0 PULSE(0 3.3 0 45p 45p 22.5n 45n)": "VCLK clk 0 PULSE(0 3.3 25n 45p 45p 24.955n 50n)",
         "VMOSI mosi 0 PULSE(0 3.3 0 95p 95p 47.5n 95n)": "VMOSI mosi 0 PULSE(0 3.3 0 95p 95p 49.905n 100n)"})
}


def render(name, source):
    note, scope, changes, extra = EXAMPLES[name]
    lines = source.splitlines()
    for old in [*changes, ".end"]:
        if lines.count(old) != 1:
            raise ValueError(f"{name}: expected exactly one {old!r}")
    result = ["* MODIFIED EXAMPLE " + name, "* " + note]
    for line in lines:
        if line.startswith(("*", ".scope ")) or line == ".end":
            continue
        replacement = changes.get(line, line)
        if replacement:
            result.append(replacement)
    result.extend(extra)
    if scope:
        result.append(".scope " + scope)
    return "\n".join([*result, ".end", ""])


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("decks", type=Path)
    cli.add_argument("output", type=Path)
    args = cli.parse_args()
    index = {r["id"]: r for r in json.loads((args.decks/"index.json").read_text(encoding="utf8"))}
    decks, manifest = {}, []
    for name, (note, *_) in EXAMPLES.items():
        row = index[name]
        if row["notes"] or row["gaps"] or row.get("example"):
            cli.error(f"{name}: use the original direct export")
        file = name + ".cir"
        decks[file] = render(name, (args.decks/file).read_text(encoding="utf8"))
        manifest.append(dict(row, example=True, notes=[note]))
    args.output.mkdir(parents=True)
    for file, body in decks.items():
        (args.output/file).write_text(body, encoding="utf8")
    (args.output/"index.json").write_text(json.dumps(manifest, indent=2), encoding="utf8")


if __name__ == "__main__":
    main()
