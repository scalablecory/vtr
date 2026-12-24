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
- **host-tested:** a library that the image links and that has its own tests, which run on
  the development machine; no test shows it on this board, its emulator or its twin.
  (Claude's reading, 2026-12-23, after the first pages: "modeled" was the wrong word for a
  library that has no model. The owner's list ends in "etc.".)
- **unfinished:** code exists for this board, and no test shows it working; the manifest
  says what code (`here`).
- **unstarted:** no code for this board. A driver that exists and that nothing of the
  board uses yet (`driver`) is named in the row and does not make it "unfinished".
- **not needed:** listed in the board's manifest as deliberately unused, with the reason.

Except for "tested", a level comes from the tests that the build files register, not from
a passing run; the index says so, and that some of them skip on some machines.

## Items

- [ ] Batch 1, the machinery and the pages:
  - [x] A manifest per board (`platforms/support/rpi-3b.json` and eleven more): the board,
        its phase, and one row per function (CPU, timer, interrupt controller, console,
        GPIO, network, storage, USB, clocks, the stack the image links), each naming the
        component and, for a planned one, the plan item. The portable rows come from the
        image's CMake link graph, not typed in; the names are those of the CMake files'
        own component list, and an unknown one is an error.
  - [x] Recorded hardware runs, `platforms/support/hardware-runs.json`: per board and
        test, the revision, date and result, written by `boards.py record` from the run's
        log, so a hand edit is never needed; the only input that is not computed from the
        tree. The log of each test's last passed run and of every failed one is kept
        beside it (`platforms/support/runs/`), without addresses, ids or the machine's
        names, and the page quotes the lines that make it a pass. `record` refuses a log
        without the manifest's `board_mark`, the line that no emulator prints.
    - [x] The first runs: six on a real Hyper-V, 2026-12-23, all passed (the timer, four
          cores, the screen, the disks, the reset, and hello-web asked over the network).
    - [x] The web application itself (`web_app_hyperv`), 5,500 requests, and hello-web again
          from the same commit (2026-12-23). hello-web's first run there failed at the name,
          which 13g has as an open item; the second passed.
    - [ ] Hyper-V: no recorded run changes an adapter or removes a disk under load.
    - [ ] The other boards. The Pi 3B's tests are those of 13k's check sheet; every other
          board needs its `hardware_tests` and its `board_mark` written with its bring-up
          image. `record` refuses a board whose mark has no `ok`, the line by which the
          program that runs the test says that the run ended well: the Pi 3B's has none
          yet.
  - [x] `tools/boards.py` (`write`, `check`): computes each row's level from the manifest,
        the registered tests and what their images link (read from the CMake files, so no
        build tree is needed), the plan's open items and the hardware runs, and writes a
        page per board (`platforms/support/rpi-3b.md`): a table of function, component,
        level and the evidence (test or plan item) per row, a one-line summary (rows per
        level), and `platforms/support/README.md`, an index with one line per board and
        its counts. A manifest that names a test which does not boot the board's emulator,
        or does not link the component, is refused. `check` fails when a page is stale;
        `ci.sh deps` runs it, as for `PLAN.md`'s generated section. Tested in
        `tools/tests/test_boards.py`, with mutations.
    - [ ] That a named test really exercises its component, beyond linking it, only a
          reader can tell.
  - [x] Each board's README (`platforms/<board>/README.md`) and the root README link its
        page; `.claude/skills/add-board/SKILL.md` says a new board adds its manifest in
        the same commit, and the hardware phases (15 to 15h) say a bring-up records its
        runs.
  - [x] The first pages, every board above, checked by a second reader against the tree
        (2026-12-23). The reader read every "emulated" row of the twelve pages and a
        sample of the others, but not the tests behind the "modeled" rows. The author
        sampled those, up to three a board where there are any: their case names and
        models, not every line; each drives the driver against a register model or a
        simulated host. The reader's nine findings held, but for one part: `stability` has
        a test, on the boards' simulated twin, so it is "modeled" and not "host-tested".
        All are applied.
    - [x] The "tested" rows of the Hyper-V page, by a second reader against the kept logs
          (2026-12-23): 12 of 13 functions and 25 of 26 libraries hold. `linklocal` did
          not (the step asks an IPv6 address, the library is IPv4's): it is "emulated"
          now. The screen's row rested on the image reading its own memory: the picture
          that Hyper-V took is kept beside the log. `record` could call a failed run
          passed; it now needs the runner's word, no [FAIL] line and the program's exit
          status 0. The failed run and its log are on the page. All seven kept logs, made
          again from the raw ones, meet the stricter expectations, without a new boot.
          Exit statuses were not noted when these runs were made: those recorded are what
          each program returns for what its log says.
    - [ ] `record` believes what it is given (the docstring and the index say so): nothing
          in an image's log says which revision it was built from.
