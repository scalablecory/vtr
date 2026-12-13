# Self-review: phase 13h A5, correctness questions

- **Date:** 2026-12-13.
- **Task:** phase 13h A5 (`plan/phase-13h-workability.md`, "Correctness questions"). The DMA-barrier idiom, fat's bounds check, and the code findings A2's workers record.
- **Branch:** `worktree-agent-ab6f0e26e3b6fdeeb`. Final commit `355060de`, fast-forwarded into main.
- **Merge notes:**
  - The lead fixed `.claude/rules/drivers.md`, which still stated the old barrier policy.
  - The lead set `tools/indexes.py`'s execute bit.
  - `deps` needed a reconfigure.
  - The lan95xx transmit-deadline row goes to its own worker.
- **Cost:** about 593 tool calls in about 2 hours.

## Process

The task began as four questions. It ended as:

- a new component (`hal/barrier`) and decision 0095;
- six driver changes, each with a register-model check;
- the fat fix with its fuzz invariant;
- seven A2 fixes, in buffer, executor, dhcp, tcp, netstack, gpsdo and regs;
- mutation specs for 14 components.

The A2 rows appeared on main while I worked. I found them only when I merged main after the barrier commit.

**What would have split it better.** Three branches, in this order:

1. **fat alone.** It is small, has a test and a fuzz seed, and merges in an hour.
2. **The barrier decision and component, then the drivers.** This needs one full-tree build and the QEMU runs, and is the only part that touches M5's drivers.
3. **The A2 rows.** Each is one small library change with one test. They are independent of each other and of the barriers, and suit a third worker or a batch of two-row workers.

Carrying all three let the barrier commit sit uncommitted. Six drivers' changes stayed in the working tree through the gate and the QEMU runs, and I committed them only after the AArch64 kernel tests came back.

**Things I would do in a different order.**

- **Read main's A5 section on a schedule, not only at the start.** The prompt said "at the start and again before reporting". The rows were there well before I reported, and earlier knowledge would have let me ask the lead to split them off.
- **Settle the test seam before editing drivers.** I wrote the barrier header, then edited six drivers, then built the trace and `doorbell_check` and added model checks. Doing the seam first would have found GEM's `check_tx` restart (a start with no `dma_wmb`) before the first full test run instead of after it.
- **Read the current conventions before writing documentation.** main's README checks (the `Names:` line, the fixed headings, `tests/<component>_*.cpp` names) and the `tests/mutations.json` rule landed while I worked. I wrote the barrier README in the old shape, with a mutation table in it, and rewrote it twice.

**Testing.** I built early: barrier_test, then each driver's test, then the gate. The first `check.py test` rebuilt the whole linux-gcc tree, because the worktree's build directory was new: 1337 s, plus 101.7 s to configure, at load 11 to 24. Nothing I could have done would have avoided that first build. I could have started it in the background while I read the Arm ARM and Linux sources, instead of after writing code.

## Inefficiency

- **Full-tree builds.**
  - linux-gcc took 1337 s on first use.
  - The gate's linux-clang build took 879 s.
  - The merges cost two more large rebuilds: 340 s and 261 s.
  - The two merges each pulled about 180 to 280 changed files, so a rebuild after each was unavoidable. One merge at the end, instead of two, would have saved one of them.
- **The kvm-x86_64 test ran while I merged main.** I merged main while `storage_demo_uefi,m1_uefi,m1_uefi_e1000e` was building, so the result's provenance is unclear. The tests passed, and the drivers under test were unchanged by the merge. It was still a risk I took to save a few minutes.
- **Waiting on mutation reruns.** Rerunning all 14 specs with `--spec` serially took about 25 minutes, most of it rebuilding the drivers' tests once per mutation. I could not edit the mutated files meanwhile. Batching by test binary would have helped. So would `-p linux-clang` on a warm tree.
- **Polling helpers.** I wrote `until grep ...; do sleep` loops twice to wait on background output files. The harness already notifies me on completion, so those loops cost calls and gained nothing.
- **Searching for names.** These cost a dozen calls each: `datagram_case_names`, `failing_datagram_socket`'s counters, `buffer_pool`'s constructor, and the netstack IPv6 fixture shape. Reading the nearest test file first would have been faster, and was what worked in the end.
- **Shell-edit hook.** Early on the hook blocked a heredoc write, and I had to redo it with Write into the scratchpad plus `cp`. That cost little, but it happened twice before I changed habit.

## Rework

| What was redone | Cause |
| --- | --- |
| `nvme/CMakeLists.txt`: `target_compile_definitions` came before `vtr_test` | Wrong assumption that the order did not matter: the target did not exist yet. |
| RISC-V expectation in `asm_check.py` | I expected `fence iorw,iorw`; objdump prints `fence`. A tool output assumption. |
| GEM's `check_tx` restart lacked a `dma_wmb` | The new model check found a real gap. This is the seam working, but it surfaced late because the seam came after the driver edits. |
| A meaningless `CHECK` on `injected_failures` in the fat test | I did not read what the fault device counts before asserting on it. |
| Barrier gate's release check failed: no `Footprint gate:` line | I did not read `check_release.py`'s docstring before writing the README. |
| The A5 commit in `plan/phase-13h-workability.md` conflicted on `design/decisions/README.md` | Main rewrote the 0094 row in its index style; `indexes.py` then regenerated mine. Hand-written index rows drift; the generator exists. |
| 0095's Governs line listed header files; compliance wanted the directories and `regs` | I did not run `ci.sh compliance` until the end. It takes 14 s and would have caught this at the first commit. Its error also flagged `mmio_bus` as a name that does not exist. |
| Barrier README rewritten for main's headings and `Names:` line; `asm_probe.cpp` renamed; fat README seed path | Conventions landed on main during the work. Fixed after `check_release --only` named each. |
| gpsdo spec had a duplicate mutation with the wrong filter, which survived | My generator script took the scratch spec and my later per-filter mutation both. I should have deduplicated by `from`. |
| `discipline.hpp` reformatted after mutation specs were written | I checked that the `from` strings were still unique afterwards, and they were. A format before writing specs would have avoided the risk. |
| The lead's `drivers.md` fix | My decision changed a stated rule, and I reported it rather than editing `.claude/`. That was right by the agent rules, but I could have named the exact replacement text. |

## The work product

- **`hal/barrier`.** Its shape is right: one header, three functions, and a test seam that costs nothing outside test targets.
  - **ODR hazard.** The `VTR_BARRIER_TRACE` seam is a compile definition per test target. Mixing TUs with and without it in one program breaks the one-definition rule. I documented that rather than preventing it. An inline namespace keyed on the macro, as tcp does for its features, would turn a mix into a link error. Worth doing when a second test target links two drivers.
- **The register-model checks.** Each model has a member `doorbell_check ordering_` and records a violation string. Six copies of about four lines; a shared helper in `barrier/testing/` would not save much.
  - The checks see only stores. A missing `dma_rmb` stays untested, and that is the main hole the plan records.
- **dhcp.**
  - **Allocation-time check.** `max_request_size` is computed from the option list by hand, and the "longest message" test guards it. A constructor check of the pool's buffer size would refuse a bad composition at start rather than per send. `buffer_pool` has no public buffer-size accessor, so I left it.
  - **Sans-I/O shape.** `build()` is still a free function inside a coroutine client, not the sans-I/O shape `protocols.md` asks for. Out of scope here.
- **gpsdo.** Converting durations to update counts at construction is simple and keeps the tau = 1 behaviour exact. The 1e-9 margin in `updates_in` is a heuristic. An exact form would compare `n * tau >= seconds` with a tolerance relative to tau. Not worth changing without a tau that breaks it.
- **tcp size table.** It tests only LP64 and SKIPs elsewhere. On a 32-bit target the case reports a skip, not a pass, which is honest but means no check there.
- **fat_test at 80 s.** My two tests are not the cause. "past the volume" runs three cases in 0.9 s on linux-gcc at load 21. The file's existing mkfs-image and long-chain cases dominate. The test is still a defect by the rule. Splitting `fat_test` by topic, as tcp's are, would let each binary stay under a minute and let `check.py test` run only the affected part. That is a job for the next fat change, not this branch.
- **File sizes.** These are past the size rule and I added to them:
  - `fat.hpp`: 1787 lines.
  - `fat_test.cpp`: 1733 lines.
  - `xhci.hpp`: 1727 lines.
  - `sim_xhci.hpp`: 1565 lines.

## Scripts and tools

- **A per-component spec generator.** I wrote `mkmut.py` in the scratchpad. It took my scratch mutation lists, split them into per-component `tests/mutations.json`, and checked that each `from` is unique. A `tools/mutate.py --record SPEC` mode would replace it. It would append a mutation that was just killed to the right component's `tests/mutations.json`, with `why`, and refuse a duplicate `from`. That would have saved the generator, the duplicate, and the README rewrites.
- **`mutate.py --spec` over many files.** I looped over 14 specs in shell. Two features would help:
  - A `--spec A.json B.json ...` form that groups mutations by test binary.
  - A one-line summary per spec.
- **`check.py build` with a comma list fails.** It takes targets separated by spaces, unlike `check.py test`. It printed ninja's "unknown target" error. Either accept commas, or say so in the error.
- **`check.py test` with a filter and several tests fails** ("FILTER applies to one test binary"). Running one filter across the six tcp variants needed a shell loop of six `check.py test` calls. A `--each` mode would apply a filter to every listed binary.
- **`ci.sh deps` names `tools/indexes.py`, which was not executable.** The lead fixed this.
- **A "conventions changed since my base" report.** Main changed `.claude/rules/*.md`, `check_release`'s README checks and the mutation rule during my work, and I learned each from a failure. A `tools/check.py rules-since BASE` command would help. It would list the rule files and check scripts changed between my branch's base and main, with their headlines.

## Instructions

- **The A5 prompt.** "Check it on main at the start and again before reporting" is too late for a section that grows during the work. "Check after each commit" would have caught the A2 rows at the first commit, and I could have asked to split them off.
- **The worker file.** "If an item proves much bigger than expected, finish the rest fully, and leave the remainder as open gaps" did not fit here. The items did not prove bigger; new items were added under my row. The file could say what to do when the plan section a worker owns gains rows: finish them, or report and ask.
- **`.claude/rules/drivers.md`.** It said "Barriers are the bus's policy: hal/ supplies the instructions a device needs". That contradicted the code before I started: every ring driver issued its own fences. A rule that states a policy no driver follows should have been a finding at A2. It was one (Area 06), but the rule file was not updated with it.
- **`CLAUDE.md` on rules files.** "Instructions can be wrong ... fix the instruction in the same commit". This conflicts with the agent rule that no agent message can authorize changing configuration. For a worker, `.claude/` files are off limits. The instruction could say a worker reports the fix and the lead applies it.
- **`tests.md` timing.** The rule says a test past a minute is a defect. `fat_test` was over it under load before my change (42 s quiet, 80 s at load 20). The rule does not say at what load the minute is measured.

## Recommendations

- **prompt:** a plan section that other workers add rows to is checked after each commit, and its new rows are split off to the lead rather than absorbed.
- **agent:** state what to do when a worker's plan section gains rows during the work.
- **script:** a `tools/mutate.py --record` mode that appends a killed mutation to its component's `tests/mutations.json` and refuses duplicates.
- **script:** `tools/check.py build` accepts commas; `check.py test --each FILTER` runs a filter across several binaries.
- **script:** `tools/check.py rules-since BASE` lists the rules and checks changed on main since the branch's base.
- **rule:** `tests.md` names the load at which "under a minute" is measured, or a quiet-machine number recorded in the component's tests README.
- **code:** split `fat_test` by topic, as tcp's tests are, so each binary stays under a minute.
- **code:** `VTR_BARRIER_TRACE` in an inline namespace, so a mixed build is a link error.
- **CLAUDE.md:** a worker reports an instruction fix in `.claude/` to the lead rather than editing it.
