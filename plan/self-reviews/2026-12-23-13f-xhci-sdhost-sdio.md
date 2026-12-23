# Self-review: xHCI's tables, SDHOST and SDIO (13f)

## Header
- Date: 2026-12-23. Plan items: 13f's xHCI table sizes, SDHOST, and the SDIO bus and
  function protocol (decision 0219).
- Branch `pi`, reviewed off main at e5c23825e and pushed by the coordinator; the Linux
  lead merges it into main.
- Merge notes: no conflicts, origin/main had not moved, nothing for the worker to fix. The
  coordinator ran `m1_rpi_3b` after SDIO: it passes in 13.0 s.

## Process
- The SDIO record before the code was worth it. The review of the record changed the
  central rule (a card that does not answer once is not lost), and that change touched
  only text.
- SDIO's drafts were written outside the tree while the first closing run held it, and
  compiled there with linux-clang's flags alone. GCC then refused the test fixture, and
  the example, the fuzz target and the benchmark had never been compiled. Drafts should be
  compiled by both compilers, all files of them.
- The footprint diff ran right after the controller's option first built. It found 4 bytes
  in a memory card's image, from one initialized local, while the cause was obvious.

## Inefficiency
- The first closing run was stopped at 20 minutes. Each gate compared with the local
  `main`, which on this machine is far behind `origin/main`, so each linted 565 files and
  372 translation units (about 90 s) and ran the dependency checks again (84 to 96 s). The
  second run, `tools/check.py gate sdio,sdhci,sd --base origin/main`, linted 44 units in
  11 s and ran both steps once: 398 s for everything. The options were in `gate --help`,
  which I had not read; I searched the tool's source instead.
- `tools/bench/collect.py` waited 5 minutes for a load under 1.0, which this machine does
  not reach while other sessions run. The limit was written for a machine with fewer
  hardware threads than its 32. `--max-load 4` ran at once.

## Rework
- `sdio_fault_test`'s case for a transfer's time limit asserted something that was true
  either way. Its mutant did not build in the first run, so the gap showed only when the
  mutant was corrected. An invalid mutant is an unproven test, not a formality.
- An entry was marked as an expected survivor where one more `CHECK_EQ` on a counter kills
  it.
- The register model became a template under a new name; the lint's ratchet lists its
  one-letter member by class name, so the old name came back with a default argument. That
  needed `<>` in six files.
- A scratch directory for seeds still held another target's corpus, and 13 of its files
  were committed with SDIO's. I saw it in the commit's file list and amended.

- A later review found that a hub unplugged while a device behind it was being enumerated
  crashed the driver (SXP-01). My change to the tables let it through: it moved the device
  records from a fixed array to pages that are given back, and a stored parent index,
  harmless before, then led to a null pointer. I checked the holders of an index inside
  the records and not the one outside them (`pending_`). Every hub test unplugged it at
  rest; none did so in the middle of an enumeration. When records get a shorter life,
  list every holder of their index, and test the removal in each state of each holder.

## The work product
- `sdio_slot`, a marker around the register bus, leaves a memory card's host with the same
  type and symbols. Another controller that takes SDIO needs its own way to be asked.
- `hal/sdhci` mirrors two constants of `sdio`'s, held equal by a `static_assert` in its
  test, so that the driver does not depend on the bus. Worth keeping.
- Hostile status bits are fuzzed for a memory card's host only. It is an open sub-item.

## Scripts and tools
- `tools/check.py gate` could say when its base is behind `origin/main`: one line, with
  the number of files it selects and the `--base` that would select fewer.
- `tools/bench/collect.py`'s default `--max-load` could follow the hardware threads.

## Instructions
- The worker file says "After each library's first commit, and before the first gate:
  `tools/ci.sh deps` once (every gate runs it)". It does not mention that `gate` takes
  several components and a base, which is what keeps a batch inside 20 minutes.

## Recommendations
- agent: the closing run is one `gate A,B,C --base origin/main`, not a gate for each.
- script: `check.py gate` warns when its base is behind `origin/main`.
- script: `collect.py --max-load` scaled by hardware threads.
- rule (drivers): a record whose storage is given back has its index's holders listed, and
  a test removes it in each state a holder can be in.
- rule (tests): an `[INVALID]` mutant is corrected and run before its test counts.
- agent: scratch directories whose contents go into the tree are made new each time.
