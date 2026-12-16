---
name: measure
description: Taking vtr performance and endurance numbers that can be believed - micro-benchmarks, before/after comparisons of the web-app compositions, binary footprint, soaks and other long jobs - on a shared machine, under the measurement lock, with the load recorded. Use before recording a benchmark number in a README, claiming a speed-up or regression, comparing footprints, or running a soak or any job longer than a few minutes.
---

# Measuring

A number is only as good as the machine it was taken on. Other sessions share this one
(8 cores, up to two build-heavy agents), so every measurement goes through the lock,
which waits for a quiet machine and refuses rather than measure a busy one.

## 1. The machine

- `tools/perf/lock.py status`: who holds the lock, the load, and the builds running (a
  dead holder's note reads as free); `status --watch N` prints a line every N seconds
  until the lock is free; `wait PID` blocks until a queued measurement you started (run
  in the background) exits, one line every `--every` seconds, instead of repeated calls.
- Measure through `tools/perf/lock.py run -- CMD` (or a tool that takes the lock itself:
  `bench/collect.py`, `perf/ab.py`). It waits for the 1-minute load below `--max-load`
  (default 1.0) with no compiler or linker running, and exits 75 after `--wait` seconds
  if the machine does not get quiet. Exit 75 means "try later", not "measure anyway".
  When workers keep the load over 1 for an hour, take a comparison (before and after in
  one run, same load) at `--max-load 2.0`, say so beside the numbers, and leave absolute
  figures for a README to a quiet-machine rerun.
- Don't build while your own measurement runs, and build everything it needs first.
  Take a README's numbers before the build-heavy part of your work (gates, sweeps), not
  after it: your own builds keep the lock from being granted. Queue the benchmark's run
  as soon as its binary builds, in the background with a long `--wait`, so it takes the
  first quiet window rather than the last (2026-12-15: two workers' runs never got the
  lock at load 5 to 13). When `lock.py status` shows other workers' builds holding the
  load up, don't hold your turn open for the lock: stop the queued run, leave the numbers
  as an unticked sub-item, and make no speed claim until they are taken (2026-12-15: a
  90-minute wait at load 11 kept a finished worker open).
- Record the machine and the load with every number (the tools print both).

## 2. Micro-benchmarks

A hot-path library's `benchmarks/<name>_bench.cpp` (`.claude/rules/tests.md`,
"Benchmarks"). Build the optimized preset, then:

```sh
tools/check.py build -p linux-clang <name>_bench
tools/bench/collect.py --runs 5 <name>_bench      # under the lock; fastest median per benchmark
tools/bench/collect.py --ab SAVED/<name>_bench <name>_bench   # a saved base copy against the build
```

Rows are keyed by binary and benchmark, so a saved copy (a path) and the build (a name)
stay apart; `--ab A B` alternates their runs and prints both columns and B/A.

It prints a markdown table with the machine and load, for the README's benchmark
section. `--filter TEXT` and `--cpu K` pass through to the binary
(`tools/bench/include/vtr/bench/bench.hpp`). The `_bench_smoke` ctest run only proves the
benchmark runs; its timings are not numbers.

## 3. Before and after a change

End to end, over the web-app compositions:

```sh
tools/perf/ab.py run base            # in the background: about ten minutes
# make the change and commit it
tools/perf/ab.py run change
tools/perf/ab.py diff base change    # one table; --threshold marks large changes
```

A change under about 5% between single runs is noise: repeat a run before believing it.
Put the diff table in the commit message or the README. For a micro-benchmark, run
`collect.py` at both commits and compare the tables.

Footprint: `tools/footprint/footprint.py report IMAGE` for section sizes, and `diff A B`
for the symbols one binary has and the other lacks (pay-for-use: an unselected feature
adds none). Size does not need the lock.

## 4. Soaks and long jobs

- A job longer than a few minutes runs with `run_in_background`; act on its completion
  notice. A job the harness does not report on (a lab, a QEMU image, a run started
  elsewhere) is waited on with `tools/wait.py --file LOG --until REGEX` (or `--pid`,
  `--match`, `--exists`), never `sleep; cat`. One call waits at most 100 s; on exit 3 it
  prints the command that resumes the wait.
- The web-app soak: `examples/web-app/tests/soak_test.py <image> [--hours H]`, results in
  `build/soak/<timestamp>/`; `tools/soak/summary.py [DIR]` reduces it to a screenful
  (gauges first and last with leak marks, counters that grew, failures). The 24-hour soak
  is deferred by the owner; the simulator's `m1_sim_week` is the long-run evidence
  (`examples/web-app/README.md`, "Soak").
- A test over a minute is a defect (CLAUDE.md, the tiers): make a long scenario a soak or
  a `long`-labelled test, not a ctest default.

## 5. Recording

A number goes into the component's README with the date, the machine, the load, the
preset and the command that produced it. A claim without them is not recorded.
