"""Schematic symbols: copied from KiCad's libraries (flattened, pins made visible) or
drawn from a pin table, and written to the project's own library.

Every symbol the schematic uses lives in the project library `gpsdo-hat.kicad_sym`, so
the schematic's embedded cache always matches its library and the project opens
without KiCad's global tables.
"""

from __future__ import annotations

import copy
import functools
import glob
import os
from dataclasses import dataclass, field

from sexpr import S, Sym, dumps, find, find_all, head, parse

LIB = "gpsdo-hat"
GRID = 2.54


def _flatpak_dir(kind: str, sub: str) -> str:
    pattern = os.path.expanduser(
        f"~/.local/share/flatpak/runtime/org.kicad.KiCad.Library.{kind}/x86_64/stable/*/files/{sub}"
    )
    hits = sorted(glob.glob(pattern))
    if not hits:
        raise FileNotFoundError(f"KiCad {kind} library not found ({pattern})")
    return hits[-1]


def symbol_dir() -> str:
    return os.environ.get("KICAD_SYMBOL_DIR") or _flatpak_dir("Symbols", "symbols")


def footprint_dir() -> str:
    return os.environ.get("KICAD_FOOTPRINT_DIR") or _flatpak_dir("Footprints", "footprints")


@functools.lru_cache(maxsize=None)
def _library(lib: str):
    with open(os.path.join(symbol_dir(), lib + ".kicad_sym"), encoding="utf-8") as f:
        return parse(f.read())


def _lib_symbol(lib: str, name: str):
    for s in find_all(_library(lib), "symbol"):
        if s[1] == name:
            return s
    raise KeyError(f"{lib}:{name} not in KiCad's library")


def _rename_units(sym, old: str, new: str):
    for u in find_all(sym, "symbol"):
        if isinstance(u[1], str) and u[1].startswith(old + "_"):
            u[1] = new + u[1][len(old):]


def _unhide_pins(e):
    if isinstance(e, list):
        if head(e) == "pin":
            for x in list(e):
                if head(x) == "hide":
                    e.remove(x)
            e[:] = [x for x in e if not (isinstance(x, Sym) and x == "hide")]
        for x in e:
            _unhide_pins(x)


def copy_symbol(lib: str, name: str, new_name: str | None = None):
    """KiCad's `lib:name`, flattened (no `extends`), hidden pins made visible."""
    new_name = new_name or name
    sym = copy.deepcopy(_lib_symbol(lib, name))
    ext = find(sym, "extends")
    if ext is not None:
        base = copy_symbol(lib, ext[1], new_name)
        # Derived symbols override properties; the body and pins come from the base.
        props = {p[1]: p for p in find_all(sym, "property")}
        out = []
        for x in base:
            if head(x) == "property" and x[1] in props:
                out.append(props.pop(x[1]))
            else:
                out.append(x)
        # Remaining derived-only properties go before the unit bodies.
        idx = next(i for i, x in enumerate(out) if head(x) == "symbol")
        out[idx:idx] = list(props.values())
        sym = out
    else:
        _rename_units(sym, name, new_name)
    sym[1] = new_name
    _unhide_pins(sym)
    return sym


# Pin electrical types, KiCad's names.
IN, OUT, BIDI, TRI, PAS, PIN, POUT, OC, OE, NC = (
    "input", "output", "bidirectional", "tri_state", "passive",
    "power_in", "power_out", "open_collector", "open_emitter", "no_connect",
)


@dataclass
class Pin:
    number: str
    name: str
    etype: str = PAS
    side: str = "L"  # L, R, T, B: the side of the body the pin leaves from


@dataclass
class SymbolSpec:
    """A symbol drawn from a pin table: a rectangle with pins on its four sides."""

    name: str
    pins: list[Pin]
    reference: str = "U"
    description: str = ""
    datasheet: str = ""
    footprint: str = ""
    fields: dict = field(default_factory=dict)


def _prop(name, value, x=0.0, y=0.0, hide=False):
    p = S("property", name, value, S("at", x, y, 0))
    if hide:
        p.append(S("hide", Sym("yes")))
    p.append(S("effects", S("font", S("size", 1.27, 1.27))))
    return p


def draw_symbol(spec: SymbolSpec):
    sides = {s: [p for p in spec.pins if p.side == s] for s in "LRTB"}
    rows = max(len(sides["L"]), len(sides["R"]), 1)
    cols = max(len(sides["T"]), len(sides["B"]), 1)
    longest = max([len(p.name) for p in spec.pins] + [4])
    half_w = max(5.08, round((cols + 1) * GRID / 2 / GRID) * GRID,
                 round((longest * 1.27 * 0.9 + 2.54) / GRID) * GRID)
    half_h = max(5.08, round((rows + 1) * GRID / 2 / GRID) * GRID)
    plen = 2.54
    body = S("symbol", f"{spec.name}_0_1",
             S("rectangle", S("start", -half_w, half_h), S("end", half_w, -half_h),
               S("stroke", S("width", 0.254), S("type", Sym("default"))),
               S("fill", S("type", Sym("background")))))
    pins = S("symbol", f"{spec.name}_1_1")

    def place(plist, side):
        n = len(plist)
        for i, p in enumerate(plist):
            off = (i - (n - 1) / 2) * GRID
            off = round(off / GRID) * GRID if n % 2 else round((off - GRID / 2) / GRID) * GRID + GRID / 2
            off = round(off / 1.27) * 1.27
            if side == "L":
                x, y, a = -half_w - plen, -off, 0
            elif side == "R":
                x, y, a = half_w + plen, -off, 180
            elif side == "T":
                x, y, a = off, half_h + plen, 270
            else:
                x, y, a = off, -half_h - plen, 90
            pins.append(S("pin", Sym(p.etype), Sym("line"), S("at", round(x, 2), round(y, 2), a),
                          S("length", plen),
                          S("name", p.name, S("effects", S("font", S("size", 1.0, 1.0)))),
                          S("number", p.number, S("effects", S("font", S("size", 1.0, 1.0))))))

    for s in "LRTB":
        place(sides[s], s)
    sym = S("symbol", spec.name,
            S("pin_names", S("offset", 0.508)),
            S("exclude_from_sim", Sym("no")), S("in_bom", Sym("yes")), S("on_board", Sym("yes")),
            _prop("Reference", spec.reference, 0, half_h + 1.27),
            _prop("Value", spec.name, 0, -half_h - 1.27),
            _prop("Footprint", spec.footprint, 0, 0, hide=True),
            _prop("Datasheet", spec.datasheet, 0, 0, hide=True),
            _prop("Description", spec.description, 0, 0, hide=True))
    for k, v in spec.fields.items():
        sym.append(_prop(k, v, 0, 0, hide=True))
    sym.append(body)
    sym.append(pins)
    return sym


@dataclass
class PinInfo:
    number: str
    name: str
    etype: str
    x: float  # connection point, symbol coordinates (y up)
    y: float
    angle: int
    unit: int


def pin_infos(sym) -> list[PinInfo]:
    """Every pin with its unit (0: common to all units)."""
    name = sym[1]
    out = []
    for u in find_all(sym, "symbol"):
        tail = u[1][len(name) + 1:]
        unit, _style = (int(t) for t in tail.split("_"))
        for p in find_all(u, "pin"):
            at = find(p, "at")
            out.append(PinInfo(str(find(p, "number")[1]), str(find(p, "name")[1]), str(p[1]),
                               float(at[1]), float(at[2]), int(float(at[3])) if len(at) > 3 else 0,
                               unit))
    return out


def unit_count(sym) -> int:
    return max([p.unit for p in pin_infos(sym)] + [1])


def set_property(sym, name, value):
    for p in find_all(sym, "property"):
        if p[1] == name:
            p[2] = value
            return
    idx = next(i for i, x in enumerate(sym) if head(x) == "symbol")
    sym.insert(idx, _prop(name, value, hide=True))


def write_library(path: str, symbols: list):
    lib = S("kicad_symbol_lib", S("version", Sym("20251024")), S("generator", "gpsdo_hat_gen"),
            S("generator_version", "10.0"))
    lib.extend(symbols)
    with open(path, "w", encoding="utf-8") as f:
        f.write(dumps(lib) + "\n")
