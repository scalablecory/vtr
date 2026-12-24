# Phase 12n: Board support pages (M5c)

Added on 2026-12-23 at the owner's request: "Add a phase: board support docs. for every
supported 'board' like a pi3b it should list all the components it uses in a table, along
with a simple indication of support level from 'tested', 'emulated', 'unfinished',
'unstarted', etc. this would be essentially like a progress tracker for maturity on the
platform."

Claude's reading:
- "every supported board" is every board the plan targets: the ones with a platform
  directory (`platforms/rpi-3b`, `platforms/rpi-zero-2w`, `platforms/rp2350-gpsdo-hat`,
  the QEMU boards `platforms/mps2-an505`, `platforms/riscv32-virt`, the x86_64 and aarch64
  UEFI images, `platforms/hyperv-x86_64`) and the planned ones with no code yet (the
  boards of phases 15b to 15h: ESP32, Raspberry Pi 4B and 5, ZCU102), which show as
  unstarted so the tracker shows what is left.
- "all the components it uses" is both what the board's hardware needs (its CPU, timer,
  interrupt controller, UART, GPIO, network, storage, USB, each a row naming the vtr
  component that drives it) and the portable stack the board's image links (executor,
  netstack, TLS, ...).
- As a progress tracker the page is generated from evidence and checked when stale,
  never kept by hand; the levels are defined by that evidence (below).
- Placed in M5c beside 12l, and run by the Windows PC after 12l's batch 0, whose
  generated-status pattern it shares (decided by the lead; the alternative was the Linux
  lead now, beside M5's build worker). The Linux lead runs what needs QEMU boards or
  hardware the PC lacks, as for 12l.

**Reached when** every board above has its generated page, the index lists them all, and
`ci.sh deps` fails when a page is stale.

## The levels

Claude's reading of "'tested', 'emulated', 'unfinished', 'unstarted', etc.", ordered from
most to least mature; a row takes the highest level its evidence shows:
- **tested:** run on the physical board and passed, from a recorded run (below). A run
  older than the last change to the component shows as "tested at REV, changed since".
- **emulated:** a ctest case boots this board's image in an emulator of the board (QEMU
  `raspi3b`, `mps2-an505`, `virt`) and exercises the component. A test counts for a row
  only when the manifest names it there (the test's `exercises` list, checked to be a
  registered test of that board's preset); linking the component into a booted image is
  not evidence, so a board's network stack is not emulated because its image boots.
- **modeled:** tested only against a register model or the simulator; no emulated board
  runs it on this board.
- **unfinished:** code exists for this board, with open plan items or a `partial:` tick.
- **unstarted:** in the board's plan, no code.
- **not needed:** listed in the board's manifest as deliberately unused, with the reason.

## Items

- [ ] Batch 1, the machinery and the pages:
  - [ ] A manifest per board, platforms/support/BOARD.json (new): the board, its phase,
        and one row per function (CPU, timer, interrupt controller, console, GPIO,
        network, storage, USB, clocks, the stack the image links), each naming the
        component and, for a planned one, the plan item. The portable rows come from the
        image's CMake link graph, not typed in; `tools/check.py list` resolves each name.
  - [ ] Recorded hardware runs, platforms/support/hardware-runs.json (new): per board and
        test, the revision, date and result, written by the tool that runs a board's
        hardware test (`boards.py record`, from the run's log) so a hand edit is never
        needed; the only input that is not computed from the tree.
  - [ ] tools/boards.py (new; `write`, `check`): computes each row's level from the
        manifest, the registered tests (`ctest -N` names, the QEMU tests per image), the
        plan's open items and the hardware runs, and writes platforms/support/BOARD.md
        (new): a table of function, component, level and the evidence (test or plan item)
        per row, a one-line summary (rows per level), and platforms/support/README.md
        (new), an index with one line per board and its summary. `check` fails when a page
        is stale; `ci.sh deps` runs it, as for `PLAN.md`'s generated section. Tested in
        `tools/tests/`, with mutations, like any tool (`.claude/rules/tools.md`).
  - [ ] Each board's README (`platforms/<board>/README.md`) and the root README link its
        page; `.claude/skills/add-board/SKILL.md` says a new board adds its manifest in
        the same commit, and the hardware phases (15 to 15h) say a bring-up records its
        runs.
  - [ ] The first pages, every board above, checked by a second reader against the tree
        (a sample of rows per board, every "tested" and "emulated" row included).
