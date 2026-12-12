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


def cmd_pcb(args) -> int:
    r = project.kicad("python3", f"{HERE}/gen/board.py", HERE, check=False)
    print(r.stdout[-3000:], r.stderr[-3000:])
    return r.returncode


def cmd_drc(args) -> int:
    rpt = f"{HERE}/build/drc.rpt"
    project.kicad("kicad-cli", "pcb", "drc", "--schematic-parity", "--severity-error",
                  "--severity-warning", "-o", rpt, f"{HERE}/{project.PROJECT}.kicad_pcb", check=False)
    text = open(rpt, encoding="utf-8").read()
    for line in text.splitlines():
        if line.startswith(" **"):
            print("drc:", line.strip())
    return 0 if re.search(r"Found 0 DRC violations", text) else 1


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
    ap.add_argument("what", choices=["sch", "pcb", "drc", "fab", "all"])
    ap.add_argument("--sheets", help="comma-separated sheets (sch only)")
    args = ap.parse_args()
    if args.what == "all":
        for f in (cmd_sch, cmd_pcb, cmd_drc, cmd_fab):
            if f(args):
                return 1
        return 0
    return {"sch": cmd_sch, "pcb": cmd_pcb, "drc": cmd_drc, "fab": cmd_fab}[args.what](args)


if __name__ == "__main__":
    sys.exit(main())
