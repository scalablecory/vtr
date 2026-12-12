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
    pro = f"{outdir}/{PROJECT}.kicad_pro"
    if not os.path.exists(pro):
        with open(pro, "w") as f:
            json.dump({"meta": {"filename": f"{PROJECT}.kicad_pro", "version": 3},
                       "schematic": {"legacy_lib_dir": "", "legacy_lib_list": []},
                       "sheets": [], "text_variables": {}}, f, indent=2)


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


def kicad(*args, cwd=None, check=True) -> subprocess.CompletedProcess:
    """Run a KiCad command-line tool inside the Flatpak."""
    cmd = ["flatpak", "run", "--command=" + args[0], "org.kicad.KiCad", *args[1:]]
    return subprocess.run(cmd, cwd=cwd, check=check, capture_output=True, text=True)


def has_flatpak() -> bool:
    return shutil.which("flatpak") is not None
