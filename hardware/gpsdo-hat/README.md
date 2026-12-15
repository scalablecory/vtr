# gpsdo-hat: the KiCad project

The GPSDO HAT for the Raspberry Pi 3B, 4B and 5. What the board is and why each part
was chosen: `design/hardware/gpsdo-hat.md` (the hardware profile) and decision 0086.
The work items: `plan/adhoc/gpsdo-hat.md` (B1 to B8).

The board is described in Python and generated. The KiCad files here are outputs,
committed so the board can be opened and reviewed without running anything.
- `design/sheet_<name>.py` holds one schematic sheet each: its parts and how each pin
  connects.
- `design/interfaces.md` lists the nets that cross between sheets.
- `gen/` holds the generator.
  - `schematic.py`: the design model and the schematic writer.
  - `symbols.py`: symbols copied from KiCad's libraries or drawn from a pin table.
  - `board.py`: the board, built with KiCad's `pcbnew` module.
- `gpsdo-hat.kicad_sym` and `gpsdo-hat.pretty/` are the project's own libraries. Every
  symbol and footprint the board uses is in them: copies of KiCad's, and the ones drawn
  for this project. So the project opens without KiCad's global library tables. The
  copies come from the KiCad symbol and footprint libraries (the KiCad library
  contributors), licensed under CC-BY-SA 4.0 with KiCad's design exception; the license
  is `LICENSE-kicad-libraries.md`, and the copied entries keep their library names and
  generator fields.

## KiCad
KiCad 10 from Flathub, installed for the user (decision D6):
```sh
flatpak remote-add --user --if-not-exists flathub https://dl.flathub.org/repo/flathub.flatpakrepo
flatpak install --user flathub org.kicad.KiCad
```
Flatpak checks the signatures of what it installs. The generator finds KiCad's symbol
and footprint libraries in the Flatpak runtime, or in `KICAD_SYMBOL_DIR` and
`KICAD_FOOTPRINT_DIR`. The KiCad library files copied here are CC-BY-SA 4.0 with the
KiCad libraries' exception for designs that use them.

## Build and check
```sh
hardware/gpsdo-hat/build.py sch          # schematic, ERC, and the netlist checked against the design
hardware/gpsdo-hat/build.py sch --sheets power,pi
hardware/gpsdo-hat/build.py pcb          # board from the netlist (placement, routing)
hardware/gpsdo-hat/build.py drc          # DRC with schematic parity
hardware/gpsdo-hat/build.py fab          # Gerbers, drill, positions, BOM into build/fab
```
`sch` passes when:
- every pin of every part is assigned to a net or marked not connected;
- no net has a single pin;
- ERC reports no errors;
- the netlist KiCad exports equals the design's, net by net.

Reports go to `build/`, which is not committed. To open the project:
`flatpak run org.kicad.KiCad hardware/gpsdo-hat/gpsdo-hat.kicad_pro`.

## Writing a sheet
`design/sheet_<name>.py` defines `build(d)`:
```python
from design.common import C, R, footprint, kicad_symbol, NC
import symbols as symlib

def build(d):
    s = d.sheet("power", "Power")
    sym = kicad_symbol(d, "Regulator_Linear", "TLV75733PDBV")     # KiCad's symbol, or:
    sym = d.drawn_symbol(symlib.SymbolSpec("TPS2121", pins=[...], datasheet=...))
    u = s.part("U", sym, footprint("Package_TO_SOT_SMD", "SOT-23-5"), "TLV75733P",
               Manufacturer="Texas Instruments", MPN="TLV75733PDBVR", LCSC="C485517",
               Datasheet="https://www.ti.com/lit/ds/symlink/tlv757p.pdf")
    u["IN"] = "+5V_SYS"          # by pin name or number
    u["NC"] = NC                 # explicitly not connected
    C(s, "1u", "+5V_SYS", "GND", size="0402")
```
Rules:
- **Pin tables come from datasheets.** A drawn symbol's pin table cites the datasheet
  (URL, revision, table) in a comment. Its numbers match the footprint's pad numbers.
- **Every pin is assigned.** The design check fails on an unassigned pin.
- **Parts carry their sourcing fields:** Manufacturer, MPN, and LCSC (the LCSC number,
  or `-` when JLCPCB cannot place it), plus a Datasheet URL.
- **Footprints are KiCad's where KiCad has the package.** A footprint drawn here
  (`gpsdo-hat.pretty/<name>.kicad_mod`) names its source drawing in its description.
- **Net names.** Nets between sheets follow `design/interfaces.md`. A sheet's own nets
  are local labels; the generator decides which is which.
