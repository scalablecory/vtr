# Self-review: phase 13f, BCM2837 buses and the legacy DMA engine

- Date: 2026-12-13
- Task: phase 13f items "BCM SPI, AUX SPI, BSC I²C, PCM and I²S, PWM and GPCLK" and "BCM
  DMA engine (the legacy channels)". Also the I²C half of "QEMU 11 in CI".
- Branch: `worktree-agent-a30ca0a6ee7f02b88`. Merged into main by the lead. After the
  merge: f4e537c9 (13f gaps as unticked sub-items) and this review.
- Lead's merge notes:
  - The merge was clean, and 0094 kept its number.
  - The record lacked the `- Governs:` line that main's new C14 check requires. The lead
    added it with `tools/decisions.py governs --write`.
  - The plan convention had changed from `partial:` text to unticked sub-items, so I
    converted my entries.

Landed:
- `bsc.hpp`, `spi0.hpp`, `aux_spi.hpp`, `dma.hpp`, `pins.hpp` and `op_queue.hpp`, about
  1,900 lines of driver.
- Four register models and four tests, about 2,400 lines.
- `kernel_bus_raspi3b_qemu` and decision 0094.

Not started: PCM/I²S, PWM and GPCLK.

## Process

- **I compiled too late.** I wrote all four drivers and all four models before compiling
  anything. The context was compacted in the middle of that, and nothing had been built
  when it happened.
  - The first compile, `tools/check.py test bcm2835_bsc_test`, configured and built the
    whole linux-gcc tree: 2,670 steps, 898 s at load 22. It then stopped on `-Wshadow`
    in a model constructor.
  - Better: write `bsc.hpp`, its model and the contract case first. Then build one
    target in a tree that is already configured, and only then write SPI and DMA the
    same way.
  - DMA and AUX SPI happened to pass on their first build. The two BSC bugs were found by
    the contract suite: one-byte segments chaining against a stale DLEN of 0, and DONE
    counted as success while a byte was still in the FIFO. Those bugs would have shaped
    the SPI and DMA drivers if I had found them earlier.
- **I should have read QEMU's model source before the manual's sequence.**
  `hw/i2c/bcm2835_i2c.c` and `hw/dma/bcm2835_dma.c` are about 300 lines each. They
  settled the QEMU behaviour within minutes: the transfer finishing at DLEN 0, RXD always
  set, no LITE bit and the synchronous DMA. I read them only after the drivers were
  written.
- **I ran mutations late, and they found real defects.** Four pieces of code were
  redundant, and two tests did not test what their names said: the "12-bit" case ran
  only 24 bits, and the "contract" filter did not cover the idle time. Mutating each
  behaviour right after its test, one component at a time, would have caught these while
  the code was fresh.

## Inefficiency

- **Full-tree builds.**
  - 898 s for the first linux-gcc build, and 255 s plus 70 s for linux-clang.
  - Each was a fresh configure in a new worktree. Nothing told me that the first `test`
    in a fresh worktree builds everything.
- **Idle waits.** I waited on the full build with nothing to do. I could have read QEMU's
  sources then.
- **Mutation reruns.** Round 1 ran 27 mutants for 14 kills, 5 survivors and 8 invalid
  ones.
  - The invalid mutants cost a full rebuild each and gave no result. Six of them came
    from `-Werror` on a variable the mutation left unused; I had to add `(void)x;` and
    run round 2.
  - One mutant's text did not exist: I quoted code from memory, not from the file.
- **Gate rerun.** The first `gate` failed because `bcm2835_bench.cpp` lacked
  `#include <vtr/coro/task.hpp>`. I had never built the bench target; I built only test
  targets. Building `vtr/bcm2835/all` once would have caught it.
- **Renumbering.** Moving the decision record from 0093 to 0094 took a rename and 13
  Edit calls in 7 files.

## Rework

- **Wrong expected values in `static_assert`s.** The `bsc_divider` (32768) and
  `spi0_divider` (65536) expectations came from mental arithmetic. 250 MHz / 7630 gives
  32766, not 32768. The model's cdiv check then passed trivially, because its default of
  0 was the value under test. I added a CLK write counter and a "value past 16 bits"
  violation.
- **BSC chaining.** The cause was a wrong assumption: that DLEN 0 means "this segment's
  bytes are loaded". After chaining, DLEN still showed the previous segment's 0. I added
  the TXE condition and a test with one-byte segments.
- **The STOP-phase race.** I found it while fixing the chaining bug. The fix is a guard
  for DONE and TA both set. Testing it meant changing the model: DONE no longer clears
  on ST.
- **Equivalent DMA mutants.** I assumed `invalidate` drops dirty lines. The platform
  issues DC CIVAC, which cleans as well, and the cache model copies that. So mapping
  `from_device` instead of `to_device` was an equivalent mutant. I replaced it with
  mapping through `map_static`, which does no maintenance.
- **Redundant code removed after mutation.**
  - A DLEN check at DONE: the FIFO checks already covered it.
  - A recursive `step()`: `poll()` steps again anyway.
  - SPI0's 16-byte in-flight cap: the manual says RXF stops the clock.
  - The DMA's own `second.reset()`: `op_table::release` already resets the payload.
- **AUX SPI's 4-entry cap survives on purpose.** It is defensive, and in a model where a
  register access takes no virtual time it cannot fail. This is a limit of
  zero-time-access models.
- **Lead's fixes.**
  - The `Governs:` line. Cause: the check (C14) was added to main after my base, and I
    did not merge main before reporting. I merged only after the lead's heads-up, and
    the merge did not run `ci.sh compliance`.
  - The `partial:` convention. Cause: the convention changed mid-session.

## The work product

- **Too much duplicated queue code.**
  - `bsc.hpp`, `spi0.hpp` and `aux_spi.hpp` each carry their own copies of `poll()`,
    `complete()`, the queue and cancel handling, and the device move and unbind
    boilerplate, about 120 lines each.
  - `op_queue` took only the FIFO. A CRTP `polled_bus<Derived>` holding `poll`,
    `next_due`, the stats and the device skeleton would cut about 250 lines.
  - Worth doing before the RP1 DesignWare I²C and SPI drivers, which would duplicate it
    again.
- **`dma.hpp` is 526 lines in one class.** The CB chain builder could be a free function
  `build_chain(span<dma_cb>, ti, from, to, n, per, cb_bus)`, testable alone. Not urgent.
- **Models.**
  - The BSC model is the best of the four: an event-driven bus with phases and stretch.
    The SPI models are simpler, at one word per N periods.
  - No model can express a register access taking time. That is why two defensive lines
    are untestable.
  - A `model::latency` hook, which advances virtual time per access, would make the
    "receive FIFO overrun" class of hazards testable.
- **Tests.** The contract runs plus targeted cases are a good structure. The mutation
  record now lives in the README, beside the tests it checks.
- **Decision record.** Sections 2 and 3 on the BSC repeated START are the real content.
  The DMA section is mostly a description of the code. It could be cut to the two
  decisions that matter: caller-owned control blocks mapped per transfer, and the
  destination kept in the awaiter.
- **Missing from the work.**
  - PCM/I²S, PWM and GPCLK.
  - Interrupt wake-up.
  - Benchmark numbers: the load was 12 to 15.

## Scripts and tools

- **`tools/decisions.py renumber OLD NEW`.** Renames the record and rewrites `decision
  OLD`, `OLD-slug` and index rows across the tree in one diff. It would have replaced 13
  Edit calls; workers hit this every time two agents race for a number.
- **`tools/mutate.py --spec` and unused variables.**
  - Problem: a mutant that leaves a variable unused under `-Werror` is reported as
    `INVALID` with no reason.
  - Proposal: print the first compiler error line, or offer a `--warn-ok` mode that adds
    `-Wno-error` for the mutated build.
  - It would have saved round 2 (12 rebuilds).
  - Also useful: a `--check` that only verifies each `from` occurs exactly once, before
    any build. It would have caught the quote I wrote from memory.
- **`tools/check.py build <component>/all`.** Builds every target of a component,
  including bench and example, on the dev preset. It would have caught the missing bench
  include before `gate`. `ci.sh inner` builds only tests.
- **First build in a fresh worktree.** `check.py` could print "configuring a fresh tree:
  the first build compiles everything (about 15 min at load 20)". Then a worker would
  plan reading during it, rather than polling.
- **A QEMU device bus list.** Something like `qemu_run.py --machine raspi3b --qtree-grep
  i2c`, to find which `i2c-bus.N` is BSC1. I piped `info qtree` through a monitor by hand
  and still had to infer the order; the boot test confirmed it.

## Instructions

- **CLAUDE.md, "Done means gated".** It says to run `tools/check.py gate <name>`. It does
  not say that `gate` formats the files first, which rewrote files while my mutation run
  could have been using them. "Re-read after a tool rewrites files" covers the editing
  hazard, but not the conflict between two concurrent jobs.
- **The worker prompt: "Every behaviour you add or fix has a named test that fails
  without it."** It gives no guidance for defensive code that a zero-time model cannot
  reach. I documented the survivor. A rule-level statement would help: "a defensive line
  a model cannot reach is recorded as such in Verification".
- **The worker prompt: "take its number from `ls design/decisions` when you commit".**
  The listing in my worktree showed 0092 last, while 0093 was already claimed by an
  unmerged branch. The rule cannot see numbers that other branches have reserved.
- **"Merge main ... before reporting".** This came as a mid-task message, not in the
  original prompt. My first report went out without running main's newer checks
  (`compliance`).

## Recommendations

- **script:** `tools/decisions.py renumber OLD NEW`.
- **script:** `mutate.py` prints the compile error for INVALID mutants, and adds a
  `--check` that validates the spec's `from` strings before building.
- **script:** `check.py build <component>/all`, or make `ci.sh inner` build a
  component's bench and example targets too.
- **agent:** "Compile and run the first driver with its model before writing the
  second" in the vtr-worker file's quality section.
- **agent:** Before reporting, merge main and run `tools/ci.sh compliance` (or `status
  outer` for the touched component), so checks added to main after the base are run.
- **code:** A shared `polled_bus` base for the bcm2835 bus drivers before RP1's I²C and
  SPI drivers land.
- **code:** A latency hook in the register models, so FIFO-overrun defences become
  testable.
- **rule:** A Verification entry kind for defensive lines that the models cannot reach.
