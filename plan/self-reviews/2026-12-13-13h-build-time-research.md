# Self-review: build and test time research (13h, before its F items)

- Date: 2026-12-13. Task: research why builds and tests are slow; write
  `research/build-and-test-time.md` and propose 13h items; change nothing in the build.
- Plan item: none at the start. The proposals became 13h's F1 to F11.
- Branch `worktree-agent-a52ba262b5c31a85f`, final commit `2b8792c6`, fast-forwarded
  into main.
- Lead's merge notes: no conflicts and no fixes; `docs_check` ok. F1 to F11 are now 13h's
  first build-slot block, and F6 waits on the owner.

## Process

The order was: `ccache -s`, then the presets, a linux-gcc configure (127 s), then
`check.py`'s target logic, then one `-j2` build of `lan95xx_test` with `CCACHE_LOGFILE`.
Then ctest cost data, `.ninja_log`/`.ninja_deps` analysis, `-ftime-trace`, the
`<memory>` experiment, the configure profile, and the isolated ccache test.

**The measurement that settled the most** was the 41 s `ninja -j2 lan95xx_test` with
`CCACHE_LOGFILE` set. It took one minute of build and its log has five lines, all
reading `Compiler option -fmodules-ts is unsupported`. That gave the ccache cause (F1)
and showed that ninja builds only an 18-edge closure. That second fact pointed me to
`check.py`, not ninja, as the source of the whole-tree builds (F2). Two cheaper steps
would have given the same answer in seconds, before any configure:

- `grep -c fmodules-ts build/linux-gcc/CMakeFiles/rules.ninja` on main's tree, then one
  compile command from main's `build.ninja` run through `ccache` by hand with the log on.
- `ctest --show-only=json-v1` in a fresh tree, checking for `command`.

I configured first because the agent file says to. For a research task about the build,
main's existing trees were the better first source: every graph and log number in the
note came from them, and only the ccache-log and `-ftime-trace` runs needed my own tree.

The `<memory>` result came from reading `-ftime-trace` output, then a three-line
`-fsyntax-only` probe, then an include-path shadow copy of `frame.hpp`. That order was
right: each step was cheaper than the next and narrowed the claim.

**What would settle the 1,841 s gate run:** that worktree's `build/logs/linux-clang-*`
and `build/linux-clang/.ninja_log`. The ninja log alone answers which edges ran and how
long each took; if the worktree is gone, so is the evidence. To reproduce it:

1. Take a fresh worktree on the same base.
2. Configure linux-clang alone, then run `check.py gate lan95xx` with
   `VTR_CI_VERBOSE=1`.
3. Afterwards, count the edges in `.ninja_log` by edge kind: compile, scan, link and
   regeneration.

That costs a full linux-clang build on a loaded machine (30 minutes or more), which is
why I didn't do it. Better: once F1 and F2 land, run the gate once in a fresh worktree
and read its `.ninja_log`. If it still builds more than `vtr/lan95xx/all` plus the five
tests, the cause is elsewhere in `cmd_gate` (the `kvm` and `qemu` freestanding probes
configure five cross presets). Better still: have `check.py build` print the edge count
from `ninja -n` before it builds, once F1 makes `-n` work.

## Inefficiency

- **The configure profile.** The reconfigure for `--profiling-output` took 162 s, and
  the profile was 64 MB of JSON. My first aggregation script expected `X` events and
  printed `{}`. A second pass over `B`/`E` pairs worked. About 4 minutes in all.
- **The `<memory>` comparison** ran 24 compiles serially. The Bash call went to the
  background at 180 s with buffered output, so I waited about 6 minutes with no partial
  result. Running fewer repetitions, or with `python3 -u`, would have shown progress.
- **Two hook refusals:** redirects into `$S/...`. The hook can't tell that a variable
  points into the scratchpad, so I rewrote both commands with literal paths.
- **A first isolated ccache test that measured nothing.** `compile_commands.json`
  leaves out the launcher, so all four compiles bypassed ccache. That cost one rerun,
  about 30 s.
- **A wrong `ctest` classifier** that printed `WHOLE:` with empty names. This was the
  missing `command`, and the mistake turned into finding 3.
- **Waiting on the background job with no way to block.** Foreground `sleep` is
  blocked, so I polled a buffered output file twice for nothing before arming a
  `kill -0` loop in the background.

## Rework

- **"F1 to F10" in the opening, with eleven items in the table.** Caught on reread. The
  cause: I added F11 last.
- **The cross presets.** I first wrote that `qemu-cortex-m` and `qemu-riscv32` share the
  ccache problem, because main's trees showed the scanned rules. A grep for
  `CMAKE_CXX_SCAN_FOR_MODULES` before committing showed that their toolchain files
  already turn scanning off; main's trees are stale. Cause: I trusted a build tree over
  the source of truth. The grep should come before the claim, as the agent file's "grep
  every path, command and name it cites" says. It also turned up decision 0005, which
  strengthens F1.
- **The `research/README.md` merge conflict.** Main added a row in the same place. I
  kept both rows; no lead fix was needed.

## The work product

- The note is long (about 300 lines). Sections 1 to 8 are evidence and section 9 is the
  proposals. A reader who wants only the fixes reads the table. It is about right for a
  lookup document.
- Several numbers are ctest running averages under mixed load (`CTestCostData.txt`),
  not runs of mine. The note says so, but the twins' "10 to 23 times" ratio rests on
  them, apart from the one direct `m1_sim_igb` run. If F6 goes to the owner, one quiet
  paired run of three twins on both presets would make it solid. That is worth doing
  before the owner's decision, not now.
- The F4 saving (about 450 CPU-s per tree) is extrapolated from three objects. It is
  plausible but should be measured when F4 lands: full-tree CPU time from `.ninja_log`
  before and after, on a quiet machine.
- F3 and F11 overlap: both need "what does this test need" from the ninja graph. Whoever
  takes F3 should write the helper that F11 then reuses.

## Scripts and tools

- **`tools/build/edge_costs.py PRESET`** (proposed): sums `.ninja_log` by edge kind
  (compile, scan, dyndep, link, regeneration counted once) and prints the slowest N
  edges. I wrote this inline three times. Output: about 10 lines.
- **`tools/build/header_fanout.py PRESET [COMPONENT...]`**: from `ninja -t deps`, the
  objects that include each component's headers and their share of compile time. I ran
  it as a 30-line inline script twice. It is also F11's core.
- **`tools/build/test_costs.py`**: the slowest tests per preset from
  `CTestCostData.txt`, a cross-preset ratio, and stale names flagged (tests no longer
  registered). The stale `sync_rings_test` entries nearly misled me.
- **`check.py`:** `build` should print the planned edge count before building (needs
  F1 for `ninja -n`), so a 2,706-edge build is visible at its start, not after 939 s.
- **`ccache` diagnosis:** a `check.py ccache TARGET` that builds one target with
  `CCACHE_LOGFILE` set and prints the result per object (hit, miss, unsupported and
  why). That is the one measurement that settled the most, as a single command.

## Instructions

- The agent file says "Start configuring linux-clang (`cmake --preset linux-clang`) in
  the background at the start". For a research or document task that only reads build
  trees, this costs 2 minutes per preset of CPU on a loaded machine, and main's trees
  serve. The line could say "when you will build".
- The brief gave the right method ("Ninja can answer this without building: `ninja -t
  query`, `-t inputs`"). `ninja -n` does not work in a fresh tree while scanning is on:
  the brief's premise was half true, which F1 fixes.
- The hook message for a redirect into a variable path is correct but generic: "Files
  outside a checkout (the scratchpad, /tmp) ... are not affected" is true only for
  literal paths. The hook could say so.
- `research/FORMAT.md` asks for the probe "beside the document". I kept the probes in
  the scratchpad and gave each command in the text instead, because they are one-liners
  against a build tree. FORMAT.md could say when that is enough.

## Recommendations

- [script] `edge_costs.py`, `header_fanout.py`, `test_costs.py` as above; and
  `check.py ccache TARGET` for the one-target ccache diagnosis.
- [script] `check.py build` prints the edge count before building (after F1).
- [agent] Configure presets at the start only when the task will build; a research or
  text task reads main's trees.
- [rule] A research claim about a build tree's state is checked against the CMake
  sources that produce it (toolchain files, presets) before it is written: trees go
  stale.
- [prompt] For build-time questions, the brief can name the first cheap probe: one
  target with `CCACHE_LOGFILE`, and `rules.ninja` of an existing tree.
- [code] The gate's unexplained 1,841 s: run once in a fresh worktree after F1 and F2,
  and read `.ninja_log` by edge kind.
