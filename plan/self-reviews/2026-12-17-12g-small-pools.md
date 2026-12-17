# Self-review: 12g pools follow-up (small pools, page-heap gauge, code size, slab cost)

## Header

- Date: 2026-12-17.
- Task: the open sub-items of (d) and (f) under phase 12g's "Pools draw pages on demand":
  small pools keep too much; a gauge of the page heap and a measured per-pool table; the
  paged pool's code size; the +4.3% slab cost.
- Branch: worktree-agent-afc8b945bd59dd5c4. Merge commit on main: acc404d0.
- The lead's merge notes: merged with no fixes reported; the push follows main's checks.

## Process

- I built the slab-sizing change and the code shrink before any image numbers existed.
  That order was right: the shrink depended on the record form (fixed-size records drop
  `default_pool`'s run-time bucket code). The gauge and the report came after, and
  depended on neither.
- I should have run the composition twins (`m1_sim*`) right after the first slab-size
  commit, not at the end. The Pi twins' `/stats` keys hard-code `pool.rx.count 32` (one
  64 KiB slab of 2 KiB buffers). They failed three hours after the cause, and I found it
  only because the brief listed `m1_sim*`. A grep for `count 32` or `buffers_per_slab`
  across `examples/*/sim/` before the first commit would have caught it. The agent file
  already says this ("before changing what a library outputs ... grep the compositions'
  tests"); I read it as being about error text, not pool counts.
- I wrote the mutation entries for `slab_count` before checking them against the
  constructor's `static_assert`. Three came back INVALID after a 26-minute run. Running
  `--spec F --check --compile` on the new entries first would have shown it in seconds.

## Inefficiency

- **Whole-tree builds.** `tools/check.py test --component-set netstack -p linux-gcc` and
  then `-p linux-clang` each built the whole preset: 1,771 steps, 678 s and 1,000 s. The
  netstack tests needed about 20 targets. I ran it in the background and saw the cost only
  in the log. `--plan` would have shown it, but nothing prompted me to use it.
- **The pools mutation run.** `--since main` selected 27 entries (about 26 min). Three of
  them were the INVALID compile-time mutants above, which cost a second run of those
  three.
- **The image diff.** Proving the report image adds nothing to hello_web took two
  `footprint.py diff --base HEAD~1` runs, about 85 s each. That was cheap and correct.
- **The report's output.** The memory lines do not appear in `check.py test`'s
  output: they are in `build/<preset>/Testing/Temporary/LastTest.log`. Finding that cost
  one extra command per arch.
- **The base worktree.** Earlier in the session I kept a scratch worktree of main
  (`basetree`) for `insn.py --base`, and had to remember to remove it at the end.

## Rework

- **Pi twin stats keys** (commit 5c22fdcd). Cause: a library output (a pool's count)
  changed, and I did not grep the twins' expected `/stats` keys. The rule exists, but its
  wording ("an error's pointer, a line, a body") did not make me think of a metric value.
- **Three INVALID mutants.** Cause: `static_assert(slab_count(1) == page/alignment)` was
  stricter than the invariant it guards (the record's state bytes need `<=`), so any
  `slab_count` mutant that changed the 64-byte stride failed to compile. Fixed by
  asserting the real bound. One mutant ("64 KiB slabs at every stride") cannot be built
  with fixed-size records at all and was replaced.
- **An INVALID hello-web mutant.** `print_memory_report();` → `(void)0;` left a function
  unused under `-Werror`. Fixed with `if (false) print_memory_report();`; tests.md already
  says this.
- **The shrink itself** went through four tries, each measured: `#pragma GCC unroll 1`
  (GCC warned it was ignored, and `-Werror` failed it); `unlink` made noinline (smaller
  release, slower acquire and release: 69.8 against 65.5); a one-division range check (no
  better); variable-size records (inlined `default_pool`'s run-time bucket code). Each
  was found by `footprint.py diff --symbols` or `insn.py`, so I kept the loop.
- None from the lead after the merge.

## The work product

- **A test-only image for the report.** It keeps the shipped image at +0 and was simple.
  But it adds a second UEFI image of hello.cpp, a build of about 60 s per arch whenever
  the host changes. If hello-web ever gets a test-services split like web-app's, the
  report should move there and `hello_web_report` should go.
- **The report's registry** is a fixed array of 32 entries in a header. That is fine for
  a test image, but a static array sits uneasily with the pools direction even when only a
  test build has it. A list through each pool's object would need a field in every pool,
  which pay-for-use forbids. I would keep it.
- **The gauge** walks the free stacks, which could take long on a heap with many free
  runs. The walk is bounded by the pages taken, and it is called only on request. Fine.
- **The slab-size choice** (four buffers, at least a page) trades churn cost for idle
  cost: 186.6 against 132.4 instructions per buffer in a churn loop. A pool with a large
  posted ring (rx: 260 buffers, now 65 slabs) has 65 records and 65 slabs where 9 would
  do. A slab size that grows with the pool (one page, then doubling up to 64 KiB) would
  keep small pools small and large ones cheap. It is worth measuring before code size work
  continues, because `release` and `take_slab` are where the remaining bytes are.
- **The members are still 1,355 bytes on x86 against 600.** The next shrink is
  `release`'s range check and spare decision (467 bytes). I did not find more without a
  speed cost.

## Scripts and tools

- **Reading a QEMU test's printed lines.** I ran `grep "hello_qemu: memory"
  build/<preset>/Testing/Temporary/LastTest.log` once per arch. Proposal: `check.py test
  --show-output PATTERN` prints the matching lines of the test's output, so a measurement
  test's numbers reach the agent without opening ctest's log.
- **Which composition tests assert a library's numbers.** I needed this before changing
  slab sizes. Proposal: `tools/outputs.py grep VALUE --in sims` searches the expected
  strings in `examples/*/sim/` and `examples/*/tests/` for a literal (`count 32`) and
  names the test.
- **`check.py test --component-set`** gives no warning that it will build the whole
  preset. Proposal: when the first build of the selected tests would exceed N steps,
  print the count and require `--yes`. `--like` already gives a target list; the set
  option should too.
- **`mutate.py --since main`** could compile every selected mutant before running any
  oracle, and stop on INVALID ones unless `--keep-going` is given. It does compile first,
  but it then runs the valid ones, which took the 26 minutes.

## Instructions

- vtr-worker.md: "Before changing what a library outputs (an error's pointer, a line, a
  body), grep the compositions' tests". A pool's counts are output too, through `/stats`.
  The list should name metrics (counts, gauges, peaks).
- tests.md, "Writing the mutant": nothing says that a `static_assert` stricter than its
  invariant turns mutants INVALID. A line could say: "a `static_assert` on a value you
  mutate asserts the invariant's bound (`<=`), not the value, or its mutants do not
  build".
- The brief listed `m1_sim*` without a preset; I ran linux-gcc only. Clear enough.
- The brief's "Leave footprint tests to the gate" alongside "footprint at the first image
  build" was clear once I saw they meant `footprint.py diff`, not the `*_footprint` ctests.

## Recommendations

- rule (vtr-worker.md): add metrics (pool counts, gauges) to "what a library outputs",
  and name `examples/*/sim/board_*.hpp`'s `stats_keys`.
- rule (tests.md): a `static_assert` over a mutated value asserts its bound, not
  equality.
- script (check.py): `test --show-output PATTERN` for tests that print measurements.
- script (check.py): warn before a `--component-set` run builds the whole preset.
- script (mutate.py): stop before the oracles when compile finds INVALID mutants, unless
  `--keep-going` is given.
- code (pools): measure a slab size that grows with the pool (a page, then doubling to
  64 KiB) against the four-buffer form, for churn cost and record count, before more code
  size work.
- code (hello-web): if a test-services split comes to hello-web's UEFI image, move the
  memory report there and remove `hello_web_report`.
