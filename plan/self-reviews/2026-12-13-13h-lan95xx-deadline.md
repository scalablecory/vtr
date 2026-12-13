# Self-review: the lan95xx transmit deadline (13h A5)

- Date: 2026-12-13
- Task: phase 13h A5, "The missing ECM transmit deadline in `lan95xx`"
  (`plan/phase-13h-workability.md`, Correctness questions)
- Branch: `worktree-agent-af3d133b55da502a7`, last work commit `73b7d1fa`
- Merge: a fast-forward into main. The lead's notes: source_lint, size and decisions
  passed; `governs --write` added `hal/lan95xx` to 0070's Governs line (and touched
  0095). Gap 1 was decided: the device is assumed to misframe, so a timeout after any
  bytes moved stops the device for detach and start, and one with nothing moved only
  frees the slot. That is now a sub-item for a later worker.

## Process

The order worked: I read the plan row, `cdc_ecm.hpp`'s deadline and `recovery_test.cpp`'s
P13BU-12 case, then the lan95xx header and test fixture, and wrote the code and the tests
in one pass. The tests passed on the second run (see Rework). What I would change:

- **I would run `source_lint.py` on the touched header before writing code.** The size
  ratchet failed only after the first merge of main, when the code was already done and
  the header had grown 40 lines. Knowing that `lan95xx.hpp` was at 1003 lines against an
  entry of 1003 would have put the split first, as a pure move in its own commit, and
  the deadline second. As it was, the split landed after the feature and needed a second
  mutation run.
- **I would build the asan test before the gate.** The gate's asan step found a
  pre-existing stack-use-after-scope only after 40 minutes of clang builds. Running
  `check.py test -p linux-asan lan95xx_test` (16 s once configured) early would have found
  it before the long gate, though the configure was the expensive part.
- **I should have decided gap 1 or asked about it.** I recorded the partial-frame hazard
  as an open sub-item and kept ECM's shape. The lead decided it in one line after the
  merge. A question while I still had the code open would have closed it in this branch:
  it is a few lines in `sent()`, telling "nothing moved" from "some moved", plus one test.

## Inefficiency

- **Full-tree builds: about 50 minutes of 75 spent waiting.**
  - The first `check.py test lan95xx_test` in a fresh worktree configured linux-gcc and
    built 2706 targets (939 s at load 20). The test needs about 60 of them.
  - `check.py gate lan95xx` then built the whole linux-clang tree (1841 s at load 40),
    though the gate runs only lan95xx's 5 tests on that preset.
  - `check.py test -p qemu-aarch64-kernel rpi_3b_lan_footprint,m1_rpi_3b` built the whole
    preset (274 s), because the script tests carry no `build-target:` labels.
  - What a one-driver worker could have built less of: the lan95xx targets
    (`lan95xx_test`, `_rx_fuzz`, `_bench`, `_example`) and `m1_sim_rpi_3b_lan` on gcc,
    clang and asan, plus the two image targets on qemu-aarch64-kernel. That is a few
    hundred objects, not 2706. ccache did not help, because a fresh worktree's `base_dir`
    hashing seems to miss across worktrees under this load.
- **Polling with `wait.py --cap 590`.** I wrapped a background job in a second
  background `wait.py`, which timed out four times while the gate ran. Each turn cost
  context and nothing else. Waiting once for the harness's notice of the gate itself was
  enough.
- **The equivalent mutant.** The `s.deadline.reset()` mutant ran twice (once per spec
  run). I predicted that it would survive before running it.

## Rework

- **Wrong assumption in two test checks.** I expected `pool.available() == pool.count()`
  after the sends drained. The device keeps the scratch lease that `start()` gets, so
  the check is `count() - 1`. The cost was one rebuild. An existing test (line 866)
  already said so, and I had not read it.
- **The header split.** The new size ratchet arrived on main mid-task, and the lead's
  note about it named the history check but not size. The split cost a new
  `function.hpp` and `registers.hpp`, renames for the short-name findings in the moved
  code, two pruned ratchets, and a second mutation run.
- **Merge conflicts with the D20 worker.** `README.md` (Verification moved to
  `tests/README.md`) and `tests/mutations.json` (both branches created it). This was
  expected, and the brief warned of it. Two of main's specs then pointed at code I had
  moved, which I found by checking that each `from` text occurs exactly once in its
  file.
- **A pre-existing ASan failure** in the recovery test: the counters were declared
  after the fixture. It was a one-line fix, made because the gate required it.

## The work product

- **The deadline's shape is ECM's, line for line** (`reserve`, `launch`, the timeout
  branch, `torn`). That suits D9. The only difference is that lan95xx's `stop()` holds
  the slot-cancel loop, where ECM's is in `detach()`. lan95xx funnels detach and a loss
  through `stop()`, and ECM does not. D9 will have to pick one.
- **Pay-for-use and `std::optional<deadline>` per slot.** It is not an unselected
  feature: every send needs the deadline, so the rule's "a `std::optional` is not free"
  is about something else. The optional is there for lifetime: arm in `reserve()`,
  disarm in `sent()`, with no armed timer while the slot is idle. Its cost is real but
  bounded:
  - per slot, a `cancel_source` and an `exec::executor::deadline` (a timer node plus
    two pointers, a bool and the optional's flag);
  - roughly 1 to 1.5 KB for 16 slots.
  - I did not measure `sizeof(device)` before and after. ECM's shape settled the design,
    not the cost.
  - A cheaper shape is one deadline for the oldest send only (a FIFO head timer),
    re-armed on each completion. That is one timer per device instead of 16. It is worth
    considering in D9, where the two copies become one.
- **The split headers** fall on real seams: descriptor matching against the register
  map against the device. `lan95xx.hpp` (about 870 lines) is still mostly template
  bodies past the 400-line advice. The `detail/` split (D7's kind of work) is not done.
- **Tests:** the three cases are focused, and `max_spins` on `fixture::run` is a small
  generalisation. The "controller ignores the cancel" case cannot run on `sim_host`,
  because it always honors a cancel. A `sim_host` switch to delay canceled completions
  would let every USB function driver test it without the DWC2 model.

## Scripts and tools

- **`check.py test` and `gate` build too much in a fresh worktree.** A mode that builds
  only the ctest test's dependency closure on every preset the gate uses would have
  saved about 45 minutes. For script tests, `build-target:` labels on `m1_rpi_3b` and
  `rpi_3b_lan_footprint` would do it: `platforms/rpi-3b/CMakeLists.txt` lacks them.
- **Checking that a mutation spec still applies after a move.** I wrote an inline Python
  loop to check that each spec's `from` occurs exactly once in its file. Proposal:
  `tools/mutate.py --spec F --check`, which prints only the specs whose text is missing
  or ambiguous, in seconds and without building. It would have caught the two stale
  specs without a 27-mutation run.
- **`wait.py --cap`** returns a "still waiting" line that invites another call. For a job
  the harness already reports on, the tool's help could say not to wrap it at all.
- **`source_lint.py --all`** was the right pre-flight. A `--files` mode limited to the
  component's directory would be quicker to read.

## Instructions

- **The brief, on the size ratchet.** It said "`check.py gate lan95xx`" and named the
  D20 worker, but not that `lan95xx.hpp` sat exactly at its size and header-bodies
  entries. The lead's mid-task note named `source_lint` and the history check
  ("a test named 'review P13BU-12' would fail"), not size. A brief for any item that
  adds code to a header listed in `tools/size/exceptions.json` or the header-bodies
  ratchet should say so ("this header is at its size entry: split first, as a move").
  A one-line `size_check.py --headroom <component>` output in the brief would do it.
- **vtr-worker.md:** "Build linux-clang as well as linux-gcc" does not warn that the
  first build in a fresh worktree builds the preset's whole tree. Nothing says how to
  avoid that.
- **The brief, on the cancel-mid-frame question.** It said "Decide by reading both
  drivers" and "keep the two deadline paths shaped alike". That pushed me to mirror ECM
  even where lan95xx's framing differs (ECM resynchronizes at a short packet; lan95xx
  probably does not). The brief could have flagged that the two protocols frame
  differently.

## Recommendations

- [script] `mutate.py --spec F --check`: report specs whose `from` text is missing or
  not unique, without building.
- [script] `check.py test` / `gate`: build only the test's dependency closure per preset
  in a fresh worktree; add `build-target:` labels to the rpi-3b script tests.
- [prompt] For an item touching a header at its size or header-bodies entry, say so in
  the brief and order the split first.
- [agent] vtr-worker.md: before writing code, run `source_lint.py` on the files you will
  touch, and `check.py test -p linux-asan` on the component's tests once.
- [code] `sim_host`: a switch that delays the completion of canceled transfers, so that
  function drivers can test "the slot is kept until the controller lets go".
- [code] D9: consider one head-of-queue deadline per device instead of one per slot, and
  measure `sizeof(device)` before and after.
