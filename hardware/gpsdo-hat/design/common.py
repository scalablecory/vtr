"""Helpers shared by the sheets: passives, and adding a symbol or footprint once."""

from __future__ import annotations

import os

import project
import schematic as sch

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
NC = sch.NC

_done_fp: dict[tuple, str] = {}


def footprint(lib: str, name: str, new_name: str | None = None) -> str:
    """Copy KiCad's footprint into the project library once; return `gpsdo-hat:<name>`."""
    key = (lib, name, new_name)
    if key not in _done_fp:
        _done_fp[key] = project.copy_footprint(HERE, lib, name, new_name)
    return _done_fp[key]


def own_footprint(name: str) -> str:
    """A footprint drawn for this project (committed in gpsdo-hat.pretty)."""
    path = os.path.join(HERE, "gpsdo-hat.pretty", name + ".kicad_mod")
    if not os.path.exists(path):
        raise FileNotFoundError(f"project footprint {name} missing ({path})")
    return f"gpsdo-hat:{name}"


def kicad_symbol(d: sch.Design, lib: str, name: str, new_name: str | None = None) -> str:
    n = new_name or name
    try:
        d.symbol(n)
        return n
    except KeyError:
        return d.kicad_symbol(lib, name, new_name)


_SIZES = {
    "0402": ("Resistor_SMD", "R_0402_1005Metric", "Capacitor_SMD", "C_0402_1005Metric"),
    "0603": ("Resistor_SMD", "R_0603_1608Metric", "Capacitor_SMD", "C_0603_1608Metric"),
    "0805": ("Resistor_SMD", "R_0805_2012Metric", "Capacitor_SMD", "C_0805_2012Metric"),
    "1206": ("Resistor_SMD", "R_1206_3216Metric", "Capacitor_SMD", "C_1206_3216Metric"),
}


def R(s: sch.Sheet, value: str, a, b, *, size="0402", tol="1%", **fields) -> sch.Part:
    """A resistor between nets `a` and `b`. `value` as written on the BOM (10k, 49.9)."""
    kicad_symbol(s.design, "Device", "R")
    fp = footprint(_SIZES[size][0], _SIZES[size][1])
    p = s.part("R", "R", fp, value, Tolerance=tol, Size=size, **fields)
    p["1"], p["2"] = a, b
    return p


def C(s: sch.Sheet, value: str, a, b, *, size="0402", dielectric="X7R", voltage="16V", **fields) -> sch.Part:
    """A capacitor between nets `a` and `b`."""
    kicad_symbol(s.design, "Device", "C")
    fp = footprint(_SIZES[size][2], _SIZES[size][3])
    p = s.part("C", "C", fp, value, Dielectric=dielectric, Voltage=voltage, Size=size, **fields)
    p["1"], p["2"] = a, b
    return p


def RN4(s: sch.Sheet, value: str, pairs, *, tol: str, **fields) -> sch.Part:
    """A 4-resistor 0402x4 convex array (YAGEO YC124, UNI-ROYAL 4D02): `pairs` holds four
    (a, b) nets, element i between pads i and 9 - i (KiCad's R_Pack04 and
    R_Array_Convex_4x0402 number them the same way)."""
    if len(pairs) != 4:
        raise ValueError("a 4-way array takes four (a, b) pairs")
    kicad_symbol(s.design, "Device", "R_Pack04")
    fp = footprint("Resistor_SMD", "R_Array_Convex_4x0402")
    p = s.part("RN", "R_Pack04", fp, value, Tolerance=tol, Size="0402x4", **fields)
    for i, (a, b) in enumerate(pairs, start=1):
        p[str(i)], p[str(9 - i)] = a, b
    return p


def decouple(s: sch.Sheet, rail: str, values=("100n",), gnd="GND", **kw):
    for v in values:
        C(s, v, rail, gnd, **kw)


def L(s: sch.Sheet, value: str, a, b, *, footprint_id: str, **fields) -> sch.Part:
    kicad_symbol(s.design, "Device", "L")
    p = s.part("L", "L", footprint_id, value, **fields)
    p["1"], p["2"] = a, b
    return p


def FB(s: sch.Sheet, value: str, a, b, *, size="0603", **fields) -> sch.Part:
    kicad_symbol(s.design, "Device", "FerriteBead_Small")
    metric = {"0402": "1005", "0603": "1608", "0805": "2012"}[size]
    fp = footprint("Inductor_SMD", f"L_{size}_{metric}Metric")
    p = s.part("FB", "FerriteBead_Small", fp, value, **fields)
    p["1"], p["2"] = a, b
    return p


def TP(s: sch.Sheet, net: str) -> sch.Part:
    kicad_symbol(s.design, "Connector", "TestPoint")
    p = s.part("TP", "TestPoint", footprint("TestPoint", "TestPoint_Pad_D1.0mm"), net,
               in_bom=False)
    p["1"] = net
    return p
