"""The design as Python, and its schematic.

A `Design` has sheets; a sheet has parts; a part connects each of its pins to a net
name or marks it not connected. Nets are global by name. The schematic places every
symbol unit on a grid and puts a label on every pin's connection point, so
connectivity is exactly the table (no wires to draw or misdraw). A net used on more
than one sheet gets global labels, otherwise local ones.
"""

from __future__ import annotations

import json
import uuid as uuidlib
from dataclasses import dataclass, field

import symbols as symlib
from sexpr import S, Sym, dumps

NS = uuidlib.UUID("6d1f4a7e-0b9c-4b8e-9a51-2f7c3d0e8a11")
PROJECT = "gpsdo-hat"
NC = object()  # marks a pin not connected


def uid(*parts) -> str:
    return str(uuidlib.uuid5(NS, "/".join(str(p) for p in parts)))


@dataclass
class Part:
    sheet: "Sheet"
    ref: str
    symbol: str  # name in the project library
    footprint: str  # "gpsdo-hat:<name>"
    value: str
    fields: dict = field(default_factory=dict)
    conns: dict = field(default_factory=dict)  # pin number -> net name or NC
    dnp: bool = False
    in_bom: bool = True  # False for copper-only parts (test pads, jumpers): nothing to buy

    def pin_table(self):
        return symlib.pin_infos(self.sheet.design.symbol(self.symbol))

    def _number(self, key) -> list[str]:
        key = str(key)
        pins = self.pin_table()
        nums = [p.number for p in pins if p.number == key]
        if nums:
            return nums
        nums = [p.number for p in pins if p.name == key]
        if not nums:
            raise KeyError(f"{self.ref} ({self.symbol}) has no pin {key!r}")
        return nums

    def __setitem__(self, key, net):
        for n in self._number(key):
            if n in self.conns and self.conns[n] is not net and self.conns[n] != net:
                raise ValueError(f"{self.ref} pin {n} already on {self.conns[n]}, not {net}")
            self.conns[n] = net

    def connect(self, **pins):
        for k, v in pins.items():
            self[k.lstrip("_")] = v
        return self


@dataclass
class Sheet:
    design: "Design"
    name: str
    title: str
    index: int
    parts: list[Part] = field(default_factory=list)
    counters: dict = field(default_factory=dict)
    flags: list[str] = field(default_factory=list)

    def part(self, prefix, symbol, footprint, value, *, ref=None, dnp=False, in_bom=True,
             **fields) -> Part:
        if ref is None:
            n = self.counters.get(prefix, 0) + 1
            self.counters[prefix] = n
            ref = f"{prefix}{self.index}{n:02d}"
        self.design.symbol(symbol)  # must exist
        p = Part(self, ref, symbol, footprint, value, dict(fields), {}, dnp, in_bom)
        self.parts.append(p)
        self.design.check_ref(ref)
        return p

    def pwr_flag(self, net):
        """Declare `net` driven (a supply that arrives on a connector)."""
        self.flags.append(net)


class Design:
    def __init__(self, title: str):
        self.title = title
        self.sheets: list[Sheet] = []
        self._symbols: dict[str, list] = {}
        self._refs: set[str] = set()

    # Symbols
    def add_symbol(self, sym):
        self._symbols[sym[1]] = sym
        return sym[1]

    def kicad_symbol(self, lib, name, new_name=None, **props):
        sym = symlib.copy_symbol(lib, name, new_name)
        for k, v in props.items():
            symlib.set_property(sym, k, v)
        return self.add_symbol(sym)

    def drawn_symbol(self, spec: symlib.SymbolSpec):
        return self.add_symbol(symlib.draw_symbol(spec))

    def symbol(self, name):
        if name not in self._symbols:
            raise KeyError(f"symbol {name} not added to the design")
        return self._symbols[name]

    def check_ref(self, ref):
        if ref in self._refs:
            raise ValueError(f"duplicate reference {ref}")
        self._refs.add(ref)

    def sheet(self, name, title) -> Sheet:
        s = Sheet(self, name, title, len(self.sheets) + 1)
        self.sheets.append(s)
        return s

    def parts(self):
        return [p for s in self.sheets for p in s.parts]

    # Checks
    def check(self) -> list[str]:
        """Every pin accounted for; every net has at least two pins (or a flag)."""
        errors = []
        count: dict[str, int] = {}
        for p in self.parts():
            for pin in p.pin_table():
                if pin.number not in p.conns:
                    errors.append(f"{p.ref} ({p.symbol}) pin {pin.number} {pin.name} unassigned")
            for n, net in p.conns.items():
                if net is not NC:
                    count[net] = count.get(net, 0) + 1
        flagged = {n for s in self.sheets for n in s.flags}
        for net, c in sorted(count.items()):
            if c < 2 and net not in flagged and not net.startswith("TP_"):
                errors.append(f"net {net} has a single pin")
        return errors

    def nets(self):
        out: dict[str, list[tuple[str, str]]] = {}
        for p in self.parts():
            for n, net in p.conns.items():
                if net is not NC:
                    out.setdefault(net, []).append((p.ref, n))
        return out

    # Output
    def root_uuid(self):
        return uid("root")

    def sheet_uuid(self, s: Sheet):
        return uid("sheet", s.name)

    def symbol_uuid(self, p: Part, unit: int):
        return uid("sym", p.ref, unit)

    def write(self, outdir: str):
        nets_by_sheet: dict[str, set[str]] = {}
        for s in self.sheets:
            for p in s.parts:
                for net in p.conns.values():
                    if net is not NC:
                        nets_by_sheet.setdefault(net, set()).add(s.name)
            for f in s.flags:
                nets_by_sheet.setdefault(f, set()).add(s.name)
        global_nets = {n for n, ss in nets_by_sheet.items() if len(ss) > 1}
        used = sorted({p.symbol for p in self.parts()} | {"PWR_FLAG"})
        symlib.write_library(f"{outdir}/{PROJECT}.kicad_sym", [self._symbols[n] for n in used])
        for s in self.sheets:
            self._write_sheet(outdir, s, global_nets)
        self._write_root(outdir)
        self._write_netlist_json(outdir, global_nets)

    def _lib_symbols(self, names):
        out = S("lib_symbols")
        for n in sorted(names):
            sym = [x for x in self._symbols[n]]
            sym = list(sym)
            sym[1] = f"{symlib.LIB}:{n}"
            out.append(sym)
        return out

    def _write_sheet(self, outdir, s: Sheet, global_nets):
        names = {p.symbol for p in s.parts} | ({"PWR_FLAG"} if s.flags else set())
        body = S("kicad_sch", S("version", Sym("20260306")), S("generator", "eeschema"),
                 S("generator_version", "10.0"), S("uuid", uid("file", s.name)),
                 S("paper", "A1"), S("title_block", S("title", f"{self.title}: {s.title}")),
                 self._lib_symbols(names))
        path = f"/{self.root_uuid()}/{self.sheet_uuid(s)}"
        x0, y0, xmax = 25.4, 30.48, 800.0
        x, y, row_h = x0, y0, 0.0
        font = S("effects", S("font", S("size", 1.27, 1.27)))
        for p in s.parts:
            sym = self.symbol(p.symbol)
            pins = symlib.pin_infos(sym)
            for unit in range(1, symlib.unit_count(sym) + 1):
                upins = [q for q in pins if q.unit in (0, unit)]
                if not upins:
                    continue
                label_room = max([len(str(p.conns.get(q.number, ""))) for q in upins] + [4]) * 1.1 + 6
                minx = min(q.x for q in upins) - label_room
                maxx = max(q.x for q in upins) + label_room
                maxy = max(q.y for q in upins) + 6
                miny = min(q.y for q in upins) - 6
                w, h = maxx - minx, maxy - miny
                if x + w > xmax:
                    x, y, row_h = x0, y + row_h + 7.62, 0.0
                ax = round((x - minx) / 2.54) * 2.54
                ay = round((y + maxy) / 2.54) * 2.54
                x += w + 5.08
                row_h = max(row_h, h)
                inst = S("symbol", S("lib_id", f"{symlib.LIB}:{p.symbol}"), S("at", ax, ay, 0),
                         S("unit", unit), S("exclude_from_sim", Sym("no")),
                         S("in_bom", Sym("yes" if p.in_bom else "no")), S("on_board", Sym("yes")),
                         S("dnp", Sym("yes" if p.dnp else "no")),
                         S("uuid", self.symbol_uuid(p, unit)))
                props = {"Reference": p.ref, "Value": p.value, "Footprint": p.footprint}
                props.update(p.fields)
                for k, v in props.items():
                    pr = S("property", k, v, S("at", ax, ay - (maxy - 4) if k == "Reference" else ay + 2, 0))
                    if k not in ("Reference", "Value"):
                        pr.append(S("hide", Sym("yes")))
                    pr.append(font)
                    inst.append(pr)
                for q in upins:
                    inst.append(S("pin", q.number, S("uuid", uid("pin", p.ref, unit, q.number))))
                inst.append(S("instances", S("project", PROJECT,
                                             S("path", path, S("reference", p.ref), S("unit", unit)))))
                body.append(inst)
                done = set()
                for q in upins:
                    if q.unit == 0 and unit != 1:
                        continue
                    key = (q.number, round(q.x, 2), round(q.y, 2))
                    if key in done:
                        continue
                    done.add(key)
                    px, py = round(ax + q.x, 2), round(ay - q.y, 2)
                    net = p.conns.get(q.number)
                    if net is NC or net is None:
                        body.append(S("no_connect", S("at", px, py), S("uuid", uid("nc", p.ref, q.number, unit))))
                        continue
                    angle = (q.angle + 180) % 360
                    kind = "global_label" if net in global_nets else "label"
                    lab = S(kind, net)
                    if kind == "global_label":
                        lab.append(S("shape", Sym("passive")))
                    lab += [S("at", px, py, angle),
                            S("effects", S("font", S("size", 1.0, 1.0)),
                              S("justify", Sym("right" if angle == 180 else "left"))),
                            S("uuid", uid("lab", p.ref, q.number, unit))]
                    body.append(lab)
        # Power flags, in a row at the bottom.
        y = round((y + row_h + 15) / 2.54) * 2.54
        for i, net in enumerate(s.flags):
            fx, fy = x0 + i * 30.48, y
            ref = f"#FLG{s.index}{i + 1:02d}"
            inst = S("symbol", S("lib_id", f"{symlib.LIB}:PWR_FLAG"), S("at", fx, fy, 0), S("unit", 1),
                     S("exclude_from_sim", Sym("no")), S("in_bom", Sym("yes")), S("on_board", Sym("yes")),
                     S("dnp", Sym("no")), S("uuid", uid("flag", s.name, net)),
                     S("property", "Reference", ref, S("at", fx, fy + 2, 0), S("hide", Sym("yes")), font),
                     S("property", "Value", "PWR_FLAG", S("at", fx, fy - 4, 0), font),
                     S("property", "Footprint", "", S("at", fx, fy, 0), S("hide", Sym("yes")), font),
                     S("pin", "1", S("uuid", uid("flagpin", s.name, net))),
                     S("instances", S("project", PROJECT, S("path", path, S("reference", ref), S("unit", 1)))))
            body.append(inst)
            kind = "global_label" if net in global_nets else "label"
            lab = S(kind, net)
            if kind == "global_label":
                lab.append(S("shape", Sym("passive")))
            lab += [S("at", fx, fy, 270), S("effects", S("font", S("size", 1.0, 1.0)), S("justify", Sym("right"))),
                    S("uuid", uid("flaglab", s.name, net))]
            body.append(lab)
        body.append(S("embedded_fonts", Sym("no")))
        with open(f"{outdir}/{s.name}.kicad_sch", "w", encoding="utf-8") as f:
            f.write(dumps(body) + "\n")

    def _write_root(self, outdir):
        body = S("kicad_sch", S("version", Sym("20260306")), S("generator", "eeschema"),
                 S("generator_version", "10.0"), S("uuid", self.root_uuid()), S("paper", "A3"),
                 S("title_block", S("title", self.title)), S("lib_symbols"))
        font = S("effects", S("font", S("size", 1.524, 1.524)), S("justify", Sym("left"), Sym("bottom")))
        for i, s in enumerate(self.sheets):
            sx, sy = 25.4 + (i % 4) * 88.9, 30.48 + (i // 4) * 50.8
            body.append(S("sheet", S("at", sx, sy), S("size", 76.2, 38.1),
                          S("exclude_from_sim", Sym("no")), S("in_bom", Sym("yes")),
                          S("on_board", Sym("yes")), S("dnp", Sym("no")),
                          S("stroke", S("width", 0), S("type", Sym("solid"))),
                          S("fill", S("color", 0, 0, 0, 0)), S("uuid", self.sheet_uuid(s)),
                          S("property", "Sheetname", s.title, S("at", sx, sy - 0.8, 0), font),
                          S("property", "Sheetfile", f"{s.name}.kicad_sch", S("at", sx, sy + 39.0, 0),
                            S("effects", S("font", S("size", 1.524, 1.524)), S("justify", Sym("left"), Sym("top")))),
                          S("instances", S("project", PROJECT, S("path", f"/{self.root_uuid()}",
                                                                 S("page", str(i + 2)))))))
        body.append(S("sheet_instances", S("path", "/", S("page", "1"))))
        body.append(S("embedded_fonts", Sym("no")))
        with open(f"{outdir}/{PROJECT}.kicad_sch", "w", encoding="utf-8") as f:
            f.write(dumps(body) + "\n")

    def _write_netlist_json(self, outdir, global_nets):
        """The board's input. Pad nets carry the name KiCad gives the schematic net (a
        local label on sheet S is `/S/NAME`), so DRC's schematic parity matches."""
        parts = []
        for s in self.sheets:
            def kicad_name(net, s=s):
                if net is NC:
                    return None
                return net if net in global_nets else f"/{s.name}/{net}"

            for p in s.parts:
                parts.append({
                    "ref": p.ref, "value": p.value, "footprint": p.footprint, "dnp": p.dnp,
                    "in_bom": p.in_bom,
                    "path": f"/{self.sheet_uuid(s)}/{self.symbol_uuid(p, 1)}",
                    "sheet": s.name, "sheetfile": f"{s.name}.kicad_sch",
                    "fields": p.fields,
                    "pads": {n: kicad_name(net) for n, net in p.conns.items()},
                })
        with open(f"{outdir}/build/netlist.json", "w", encoding="utf-8") as f:
            json.dump({"parts": parts}, f, indent=1, sort_keys=True)
