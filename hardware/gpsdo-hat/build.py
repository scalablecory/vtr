#!/usr/bin/env python3
"""Build the GPSDO HAT's KiCad project from its Python description.

  hardware/gpsdo-hat/build.py sch            # generate the schematic, run ERC, check nets
  hardware/gpsdo-hat/build.py sch --sheets power,pi
  hardware/gpsdo-hat/build.py pcb            # (re)build the board from the netlist
  hardware/gpsdo-hat/build.py drc            # DRC with schematic parity
  hardware/gpsdo-hat/build.py fab            # Gerbers, drill, position and BOM files
  hardware/gpsdo-hat/build.py all

Outputs: the project files next to this script (committed) and `build/` (reports,
generated fabrication files; not committed). KiCad runs from its Flatpak
(`org.kicad.KiCad`, decision D6 of plan/adhoc/gpsdo-hat.md).
"""

from __future__ import annotations

import argparse
import importlib
import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "gen"))
sys.path.insert(0, HERE)

import project  # noqa: E402
import schematic  # noqa: E402

SHEETS = ["power", "pi", "mcu", "ocxo", "gnss", "measure", "synth"]


def build_design(only: list[str] | None):
    d = schematic.Design("GPSDO HAT")
    d.kicad_symbol("power", "PWR_FLAG")
    for name in SHEETS:
        if only and name not in only:
            continue
        try:
            mod = importlib.import_module(f"design.sheet_{name}")
        except ModuleNotFoundError as e:
            if e.name == f"design.sheet_{name}":
                print(f"sheet {name}: not written yet")
                continue
            raise
        mod.build(d)
    return d


def parse_netlist(path: str) -> dict[str, set[tuple[str, str]]]:
    text = open(path, encoding="utf-8").read()
    nets = {}
    body = text[text.index("(nets"):]
    for m in re.finditer(r'\(net\s+\(code "\d+"\)\s+\(name "([^"]*)"\)(.*?)\n\t\t\)', body, re.S):
        name = m.group(1).rsplit("/", 1)[-1]
        nodes = set(re.findall(r'\(ref "([^"]+)"\)\s+\(pin "([^"]+)"\)', m.group(2)))
        if not name.startswith("unconnected-"):
            nets[name] = nodes
    return nets


def cmd_sch(args) -> int:
    only = args.sheets.split(",") if args.sheets else None
    d = build_design(only)
    errors = d.check()
    for e in errors:
        print("design:", e)
    os.makedirs(f"{HERE}/build", exist_ok=True)
    d.write(HERE)
    project.write_tables(HERE)
    sch = f"{HERE}/{project.PROJECT}.kicad_sch"
    erc = f"{HERE}/build/erc.rpt"
    r = project.kicad("kicad-cli", "sch", "erc", "--severity-error", "--severity-warning",
                      "-o", erc, sch, check=False)
    text = open(erc, encoding="utf-8").read() if os.path.exists(erc) else r.stderr
    m = re.search(r"ERC messages: (\d+)\s+Errors (\d+)\s+Warnings (\d+)", text)
    print("erc:", m.group(0) if m else "no report", f"({erc})")
    net = f"{HERE}/build/{project.PROJECT}.net"
    project.kicad("kicad-cli", "sch", "export", "netlist", "--format", "kicadsexpr", "-o", net, sch)
    got = parse_netlist(net)
    want = {n: set(v) for n, v in d.nets().items()}
    diff = 0
    for n in sorted(set(want) | set(got)):
        if want.get(n, set()) != got.get(n, set()):
            diff += 1
            if diff <= 20:
                print(f"netlist: {n}: design {sorted(want.get(n, []))} schematic {sorted(got.get(n, []))}")
    print(f"netlist: {len(want)} nets, {diff} differ")
    bad = bool(errors) or diff or (m and int(m.group(2)) > 0)
    return 1 if bad else 0


BOM_FIELDS = ("Manufacturer", "MPN", "LCSC", "Datasheet")


def cmd_bom(args) -> int:
    """The bill of materials from the design: every part's ordering fields checked, lines
    grouped by part number, written as JLCPCB's assembly BOM and as a full table."""
    import csv

    d = build_design(args.sheets.split(",") if args.sheets else None)
    lines: dict[tuple, dict] = {}
    missing = []
    for p in d.parts():
        f = {k: str(p.fields.get(k, "")).strip() for k in BOM_FIELDS}
        if p.symbol == "PWR_FLAG" or not p.in_bom:
            continue
        gaps = [k for k in BOM_FIELDS if not f[k]]
        if gaps:
            missing.append(f"{p.ref} ({p.value}): no {', '.join(gaps)}")
        key = (f["MPN"] or p.value, p.footprint, p.dnp)
        line = lines.setdefault(key, {"refs": [], "value": p.value, "footprint": p.footprint,
                                      "dnp": p.dnp, **f})
        line["refs"].append(p.ref)
    os.makedirs(f"{HERE}/build/fab", exist_ok=True)
    with open(f"{HERE}/build/fab/bom-jlcpcb.csv", "w", newline="") as fh:
        w = csv.writer(fh)
        w.writerow(["Comment", "Designator", "Footprint", "LCSC Part #"])
        for line in sorted(lines.values(), key=lambda l: l["refs"][0]):
            if line["dnp"]:
                continue
            lcsc = line["LCSC"] if line["LCSC"] not in ("-", "") else ""
            w.writerow([line["value"], ",".join(sorted(line["refs"])),
                        line["footprint"].split(":")[-1], lcsc])
    with open(f"{HERE}/build/bom.csv", "w", newline="") as fh:
        w = csv.writer(fh)
        w.writerow(["Qty", "References", "Value", "Manufacturer", "MPN", "LCSC", "Footprint",
                    "DNP", "Datasheet"])
        for line in sorted(lines.values(), key=lambda l: l["refs"][0]):
            w.writerow([len(line["refs"]), " ".join(sorted(line["refs"])), line["value"],
                        line["Manufacturer"], line["MPN"], line["LCSC"],
                        line["footprint"].split(":")[-1], "yes" if line["dnp"] else "",
                        line["Datasheet"]])
    n_parts = sum(len(l["refs"]) for l in lines.values())
    not_lcsc = sum(1 for l in lines.values() if l["LCSC"] in ("-", "") and not l["dnp"])
    for m in missing[:30]:
        print("bom:", m)
    print(f"bom: {n_parts} parts, {len(lines)} lines, {not_lcsc} lines not stocked by LCSC, "
          f"{len(missing)} parts missing fields (build/bom.csv, build/fab/bom-jlcpcb.csv)")
    return 1 if missing else 0


FREEROUTING = os.environ.get("FREEROUTING",
                             os.path.expanduser("~/.local/opt/freerouting-2.6.0/freerouting-cli"))


def cmd_pcb(args) -> int:
    """Place (in KiCad's Python), route (Freerouting on the host), import and fill."""
    spec = importlib.import_module("design.placement")
    for lib, name, _x, _y in spec.BOARD_ONLY:
        project.copy_footprint(HERE, lib, name)
    project.write_project(HERE)
    r = project.kicad("python3", f"{HERE}/gen/board.py", HERE, check=False)
    print(r.stdout[-3000:].strip(), r.stderr[-2000:].strip())
    if r.returncode or args.no_route:
        return r.returncode
    dsn, ses = f"{HERE}/build/gpsdo-hat.dsn", f"{HERE}/build/gpsdo-hat.ses"
    log = f"{HERE}/build/freerouting.log"
    with open(log, "w") as f:
        # Freerouting sends usage analytics by default: off, here and in its settings.
        env = dict(os.environ,
                   FREEROUTING__USAGE_AND_DIAGNOSTIC_DATA__DISABLE_ANALYTICS="true",
                   FREEROUTING__PROFILE__ALLOW_TELEMETRY="false",
                   FREEROUTING__GUI__ENABLED="false")
        rr = subprocess.run([FREEROUTING, "-de", dsn, "-do", ses,
                             f"--router.autorouter.max_passes={args.passes}",
                             # Freerouting's fan-out did not converge on this board
                             # (nine passes of 10 to 15 minutes); two are enough to
                             # start the main router from.
                             "--router.fanout.max_passes=2", "-mt", "3",
                             "--usage_and_diagnostic_data.disable_analytics=true",
                             "--profile.allow_telemetry=false", "--gui.enabled=false"],
                            stdout=f, stderr=subprocess.STDOUT, env=env)
    print(f"freerouting: exit {rr.returncode} (log {log})")
    if rr.returncode or not os.path.exists(ses):
        return 1
    r = project.kicad("python3", f"{HERE}/gen/board.py", "--import", HERE, check=False)
    print(r.stdout[-1500:].strip(), r.stderr[-1500:].strip())
    return r.returncode


def cmd_drc(args) -> int:
    rpt = f"{HERE}/build/drc.rpt"
    project.kicad("kicad-cli", "pcb", "drc", "--schematic-parity", "--severity-error",
                  "--severity-warning", "-o", rpt, f"{HERE}/{project.PROJECT}.kicad_pcb", check=False)
    text = open(rpt, encoding="utf-8").read()
    kinds: dict[str, int] = {}
    for line in text.splitlines():
        if line.startswith("** Found"):
            print("drc:", line.strip("* "))
        m = re.match(r"\[(\w+)\]: (.*)", line)
        if m:
            kinds[m.group(0)] = kinds.get(m.group(0), 0) + 1
    for k, n in sorted(kinds.items(), key=lambda kv: -kv[1])[:25]:
        print(f"drc:   {n:4} x {k}")
    ok = all(re.search(rf"Found 0 {w}", text) for w in ("DRC violations", "unconnected pads",
                                                         "Footprint errors"))
    parity = re.search(r"Found (\d+) Footprint errors", text)
    print(f"drc: report {rpt}")
    return 0 if ok and parity else 1


def cmd_render(args) -> int:
    """Pictures for review: the schematic as PDF, the board's top and an isometric view
    as PNG, and per-layer SVGs."""
    out = f"{HERE}/build/render"
    os.makedirs(out, exist_ok=True)
    pcb = f"{HERE}/{project.PROJECT}.kicad_pcb"
    project.kicad("kicad-cli", "sch", "export", "pdf", "-o", f"{out}/schematic.pdf",
                  f"{HERE}/{project.PROJECT}.kicad_sch", check=False)
    # The Flatpak renders in software: basic quality, bounded.
    for name, extra in (("top", []), ("iso", ["--rotate", "-45,0,45", "--perspective"])):
        r = project.kicad("kicad-cli", "pcb", "render", "-o", f"{out}/{name}.png", "-w", "1600",
                          "-h", "1200", "--quality", "basic", *extra, pcb, check=False,
                          timeout=900)
        if r.returncode:
            print(f"render {name}: failed ({r.returncode}) {r.stderr[-300:].strip()}")
    for layer in ("F.Cu", "In1.Cu", "In2.Cu", "In3.Cu", "In4.Cu", "B.Cu"):
        project.kicad("kicad-cli", "pcb", "export", "svg", "--mode-single", "--layers",
                      f"{layer},Edge.Cuts,F.Courtyard", "-o",
                      f"{out}/{layer.replace('.', '_')}.svg", pcb, check=False)
    print("render:", sorted(os.listdir(out)))
    return 0


def cmd_fab(args) -> int:
    out = f"{HERE}/build/fab"
    os.makedirs(out, exist_ok=True)
    pcb = f"{HERE}/{project.PROJECT}.kicad_pcb"
    project.kicad("kicad-cli", "pcb", "export", "gerbers", "-o", out + "/", pcb)
    project.kicad("kicad-cli", "pcb", "export", "drill", "-o", out + "/", pcb)
    project.kicad("kicad-cli", "pcb", "export", "pos", "--format", "csv", "--units", "mm",
                  "--side", "front", "-o", f"{out}/positions.csv", pcb)
    project.kicad("kicad-cli", "sch", "export", "bom", "-o", f"{out}/bom.csv",
                  "--fields", "Reference,Value,Footprint,Manufacturer,MPN,LCSC,${QUANTITY}",
                  "--group-by", "Value,Footprint,MPN", f"{HERE}/{project.PROJECT}.kicad_sch")
    print("fab:", sorted(os.listdir(out)))
    return 0


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("what", choices=["sch", "bom", "pcb", "drc", "render", "fab", "all"])
    ap.add_argument("--sheets", help="comma-separated sheets (sch only)")
    ap.add_argument("--no-route", action="store_true", help="pcb: place only")
    ap.add_argument("--passes", type=int, default=60, help="pcb: Freerouting passes")
    args = ap.parse_args()
    if args.what == "all":
        for f in (cmd_sch, cmd_pcb, cmd_drc, cmd_fab):
            if f(args):
                return 1
        return 0
    return {"sch": cmd_sch, "bom": cmd_bom, "pcb": cmd_pcb, "drc": cmd_drc, "render": cmd_render,
            "fab": cmd_fab}[args.what](args)


if __name__ == "__main__":
    sys.exit(main())
