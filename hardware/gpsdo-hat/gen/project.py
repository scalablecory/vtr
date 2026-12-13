"""Project files (library tables, project settings), footprint library copies, and
running kicad-cli from the Flatpak."""

from __future__ import annotations

import glob
import json
import os
import shutil
import subprocess

import symbols as symlib

PROJECT = "gpsdo-hat"


def write_tables(outdir: str):
    with open(f"{outdir}/sym-lib-table", "w") as f:
        f.write('(sym_lib_table\n\t(version 7)\n\t(lib (name "gpsdo-hat")(type "KiCad")'
                '(uri "${KIPRJMOD}/gpsdo-hat.kicad_sym")(options "")(descr "Project symbols"))\n)\n')
    with open(f"{outdir}/fp-lib-table", "w") as f:
        f.write('(fp_lib_table\n\t(version 7)\n\t(lib (name "gpsdo-hat")(type "KiCad")'
                '(uri "${KIPRJMOD}/gpsdo-hat.pretty")(options "")(descr "Project footprints"))\n)\n')
    write_project(outdir)


def _netclass(name, track, clearance, via_d=0.6, via_drill=0.3, priority=0):
    return {"name": name, "track_width": track, "clearance": clearance,
            "via_diameter": via_d, "via_drill": via_drill,
            "diff_pair_gap": 0.2, "diff_pair_via_gap": 0.25, "diff_pair_width": 0.2,
            "microvia_diameter": 0.3, "microvia_drill": 0.1, "bus_width": 12, "wire_width": 6,
            "line_style": 0, "pcb_color": "rgba(0, 0, 0, 0.000)",
            "schematic_color": "rgba(0, 0, 0, 0.000)", "priority": priority}


# JLCPCB multilayer capabilities (the same for 4 and 6 layers) (design/hardware/gpsdo-hat-research/b5-fab.md): 0.09 mm
# trace/space minimum (0.1 used), 0.3 mm drill / 0.6 mm via without surcharge, 0.15 mm
# annular ring, 0.2 mm copper to edge.
RULES = {
    "allow_blind_buried_vias": False, "allow_microvias": False, "max_error": 0.005,
    "min_clearance": 0.1, "min_connection": 0.1, "min_copper_edge_clearance": 0.3,
    "min_groove_width": 0.0, "min_hole_clearance": 0.2, "min_hole_to_hole": 0.5,
    "min_microvia_diameter": 0.2, "min_microvia_drill": 0.1, "min_resolved_spokes": 2,
    "min_silk_clearance": 0.0, "min_text_height": 0.8, "min_text_thickness": 0.12,
    "min_through_hole_diameter": 0.3, "min_track_width": 0.1, "min_via_annular_width": 0.15,
    "min_via_diameter": 0.6, "solder_mask_to_copper_clearance": 0.0,
    "use_height_for_length_calcs": True,
}

NETCLASSES = [
    _netclass("Default", 0.15, 0.13, priority=2147483647),
    # Supplies. Freerouting keeps one width from pad to pad (no neck-down at a pin), so
    # the class must fit the finest pins it reaches: the RP2350's 0.4 mm-pitch QFN and
    # the AS6500's QFN. At 0.4 mm the first routing pass ran over two hours without
    # finishing (2026-12-12). 0.25 mm carries about 1 A at a 10 K rise on 1 oz outer
    # copper (IPC-2152). The paths that carry more (VBUS and the TPS2121 output to the
    # boost, up to 1.8 A at the OCXO's start) need pours on In2/In3 after routing: an
    # open board item in plan/adhoc/gpsdo-hat.md (B6), not yet drawn.
    _netclass("Power", 0.25, 0.15, 0.6, 0.3, priority=1),
    # 50 ohm line on L1 over the In1 ground, 0.0764 mm of 1080 (Dk 3.91) in JLC06161H-1080.
    # A 0.20 mm gap is wide against that height, so the line is close to a microstrip:
    # Hammerstad-Jensen with the 35 um copper gives 0.124 mm. Confirm in JLCPCB's
    # impedance calculator before ordering (plan item B5).
    _netclass("RF50", 0.13, 0.2, priority=0),
]

NETCLASS_PATTERNS = [
    {"netclass": "Power", "pattern": "+*"},
    {"netclass": "Power", "pattern": "VBUS"},
    {"netclass": "RF50", "pattern": "*RF*"},
    {"netclass": "RF50", "pattern": "*_SMA"},
]


def write_project(outdir: str):
    pro = f"{outdir}/{PROJECT}.kicad_pro"
    data = {}
    if os.path.exists(pro):
        with open(pro) as f:
            data = json.load(f)
    data.setdefault("meta", {"filename": f"{PROJECT}.kicad_pro", "version": 3})
    data.setdefault("schematic", {"legacy_lib_dir": "", "legacy_lib_list": []})
    data.setdefault("sheets", [])
    data.setdefault("text_variables", {})
    board = data.setdefault("board", {})
    dsg = board.setdefault("design_settings", {})
    dsg["rules"] = RULES
    dsg.setdefault("defaults", {"board_outline_line_width": 0.1, "copper_line_width": 0.2})
    dsg["track_widths"] = [0.0, 0.15, 0.2, 0.25, 0.34, 0.4, 0.6]
    dsg["via_dimensions"] = [{"diameter": 0.0, "drill": 0.0}, {"diameter": 0.6, "drill": 0.3},
                             {"diameter": 0.8, "drill": 0.4}]
    data["net_settings"] = {"classes": NETCLASSES, "meta": {"version": 4},
                            "netclass_assignments": None, "netclass_patterns": NETCLASS_PATTERNS}
    with open(pro, "w") as f:
        json.dump(data, f, indent=2, sort_keys=True)


def copy_footprint(outdir: str, lib: str, name: str, new_name: str | None = None) -> str:
    """Copy KiCad's `lib:name` footprint into the project library; return its id."""
    new_name = new_name or name
    src = os.path.join(symlib.footprint_dir(), f"{lib}.pretty", f"{name}.kicad_mod")
    if not os.path.exists(src):
        raise FileNotFoundError(f"footprint {lib}:{name} not in KiCad's library")
    dst_dir = f"{outdir}/{PROJECT}.pretty"
    os.makedirs(dst_dir, exist_ok=True)
    with open(src, encoding="utf-8") as f:
        text = f.read()
    if new_name != name:
        text = text.replace(f'(footprint "{name}"', f'(footprint "{new_name}"', 1)
    with open(f"{dst_dir}/{new_name}.kicad_mod", "w", encoding="utf-8") as f:
        f.write(text)
    return f"{PROJECT}:{new_name}"


def find_footprints(pattern: str) -> list[str]:
    """`Lib:Name` of KiCad footprints matching a glob on the name."""
    out = []
    for p in glob.glob(os.path.join(symlib.footprint_dir(), "*.pretty", pattern + ".kicad_mod")):
        out.append(f"{os.path.basename(os.path.dirname(p))[:-len('.pretty')]}:"
                   f"{os.path.basename(p)[:-len('.kicad_mod')]}")
    return sorted(out)


def kicad(*args, cwd=None, check=True, timeout=None) -> subprocess.CompletedProcess:
    """Run a KiCad command-line tool inside the Flatpak. On timeout the process is
    killed and a failed result (code 124) returned."""
    cmd = ["flatpak", "run", "--command=" + args[0], "org.kicad.KiCad", *args[1:]]
    try:
        return subprocess.run(cmd, cwd=cwd, check=check, capture_output=True, text=True,
                              timeout=timeout)
    except subprocess.TimeoutExpired:
        return subprocess.CompletedProcess(cmd, 124, "", f"timed out after {timeout} s")


def has_flatpak() -> bool:
    return shutil.which("flatpak") is not None
