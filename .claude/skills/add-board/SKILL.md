---
name: add-board
description: Adding a board composition to vtr - an application (the M1 web app or another) built as a bootable image for one board on QEMU, in platforms/<board>/, with its registry entries, variant macro, footprint gate, QEMU and network tests, benchmark image and simulated twin. Use when a plan item asks for a new board, a new NIC or device path on an existing board, or a board's twin.
---

# Adding a board composition

A board composition is an application from `examples/<app>/` built for one board on one
platform (`aarch64-kernel`, `x86_64-uefi`, `aarch64-uefi`, `mps2-an505`,
`riscv32-virt`). The pattern to copy is `platforms/rpi-zero-2w/` (the smallest; its
landing commit `c275ffa5` and the twin's `ef31e527` show every file one board touches).
`platforms/rpi-3b/` adds a hub, an SD card and a second NIC build. The rules are in
`.claude/rules/compositions.md`; the component layout and gates in the `new-library`
skill, which applies too.

## 0. Before writing

- The board's decision record (`design/decisions/`, e.g. 0070 for the Pis), or a new one
  saying which platform, which QEMU machine stands in for the board, and what differs
  from the real board (phase 15 runs the real one).
- The drivers it needs exist and pass their gates (phase 13f's work); a board item does
  not write a driver. The platform boots on the QEMU machine
  (`platforms/<platform>/README.md`), and for `aarch64-kernel` the machine's device tree
  is in `platforms/aarch64-kernel/dts/` (`VTR_DTB_<machine>`).
- The toolchain section of the platform: `.claude/rules/toolchain.md` and
  `design/toolchains.md`.

## 1. The files

| File | What |
|---|---|
| `platforms/<board>/CMakeLists.txt` | `project(vtr-<board> VERSION 0.1.0)`; inside `if(VTR_FREESTANDING AND VTR_FREESTANDING_PROFILE STREQUAL "<platform>")`: `vtr_require(<platform>)`, the shipped image and a `_test` image (`VTR_WEB_APP_TEST_SERVICES`), the board macro, the tests of step 2. The `elseif(NOT VTR_FREESTANDING)` branch names where the twin is defined |
| `platforms/<board>/README.md` | the component README (`.claude/rules/readme.md`), with `Untrusted input:` (normally none of its own: name the components that parse) and `Footprint gate:` |
| `platforms/<board>/CHANGELOG.md` | `0.1.0`, experimental |
| `cmake/registry.json` | the board under `components.native`, and in its preset's `freestanding.<profile>.components` |
| `platforms/README.md` | one row |
| `platforms/support/<board>.json` | the board's support manifest, in the same commit as the board: its functions, their components, and what each test exercises (`tools/boards.py`'s docstring has the keys); then `tools/boards.py write`, and link the page it makes from the board's README |
| `examples/<app>/<board or family>.cpp` | the image's entry, sharing one composition class with the twin (`examples/web-app/rpi_app.hpp`); a new board of a family reuses the family's file with its board macro |
| `examples/<app>/README.md` | the build's row: preset, platform, the board macro and what it selects, its tests |
| `examples/<app>/sim/board_<x>.{hpp,cpp}` and `examples/<app>/CMakeLists.txt` | the twin (step 3) |
| `examples/web-app/tests/m1_test.py` | the board's QEMU arguments behind `--board <name>` |

The board macro (`VTR_WEB_APP_BOARD_<BOARD>`) selects code paths only. A value that
differs per board is a template parameter or a config field, never a macro inside a
shared header.

## 2. The image's tests

In `platforms/<board>/CMakeLists.txt`, as `rpi-zero-2w` has them:

- a QEMU smoke test (`vtr_qemu_test`) with the `EXPECT` lines the image prints, including
  the failure path with the device absent (the image says so and stops with a status,
  rather than hang);
- the footprint gate: `footprint.py check` with `--forbid` for every other board's
  drivers and `--require` for its own, labelled `m1;footprint`;
- the network test (`m1_<board>`, labels `netns;m1;qemu`) through `m1_test.py`: DHCP,
  mDNS, HTTP and ping on a tap in a namespace, on the `_test` image and on the shipped one
  (`--shipped`);
- a benchmark image and its QEMU test (`<board>_bench`), whose first numbers go into the
  README (the `measure` skill).

Each test runs under a minute; its `TIMEOUT` gives room for a loaded machine.

## 3. The twin

Every composition has a simulated twin (CLAUDE.md). The board's twin runs the image's
composition class over the simulator, with the driver against its register model:

- `examples/<app>/sim/board_<x>.{hpp,cpp}`: the board's host (its device model and
  bring-up), beside `board_rpi`, `board_gem` and `board_nic`;
- in the board's file under `examples/web-app/cmake/` (as `kernel.cmake` for the GEM),
  included by its `CMakeLists.txt`: a `vtr_test` named `m1_sim_<board>`, then
  `m1_sim_fault_rows` (the link fault matrix) and `m1_sim_board` with the shortages of
  the resources its driver touches (each a `TEST_CASE` "m1-sim exhausted: <what>"), plus
  the board's own scenarios (the Pis' USB bring-up and USB loss);
- a mutation of the device path that the twin kills, recorded in a `tests/mutations.json`
  spec.

## 4. Gates and records

- `tools/check.py test -p <image preset> <test>[,<test>...]` for the image's QEMU,
  footprint and network tests (`tools/check.py list <board>` names them), and
  `tools/check.py test m1_sim_<board>` on linux-gcc for the twin.
- `tools/check.py gate <board> --presets <image preset>,linux-gcc`: give the presets,
  since the default guesses the preset from the directory name and does not recognise
  every board.
- Tick the item in its phase file, with the test names; a path QEMU cannot exercise (a
  device it does not model) is an unticked sub-item naming the model-only evidence.
