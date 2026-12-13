# hardware

Board projects: what a manufacturer needs to make a board. One directory per board.
Each holds a KiCad project generated from a Python description by the board's
`build.py`. Change the Python and regenerate; never edit the KiCad files by hand, or
the next build loses the change.

The documents that explain a board (purpose, part choices, error budget) are hardware
profiles in `design/hardware/`. Generated fabrication outputs (Gerbers, drill,
positions, BOM) are not committed; `build.py fab` makes them.

| Board | Profile | Status |
|---|---|---|
| [gpsdo-hat](gpsdo-hat/README.md) | `design/hardware/gpsdo-hat.md` | In design ([phase 13e](../plan/phase-13e-gpsdo-hat.md)) |
