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
- Measure through `tools/perf/lock.py run -- CMD`, or run a tool that takes the lock
  itself (`bench/collect.py`, `perf/ab.py`) directly: wrapped in `lock.py run`, it waits
  on its own parent's lock until `--wait` runs out. It waits for the 1-minute load below
  `--max-load` (default 1.0) with no compiler or linker running, and exits 75 after
  `--wait` seconds if the machine does not get quiet. Exit 75 means "try later", not
  "measure anyway". This threshold checks admission, not continuous load. Record
  admission, sampled range and release load separately; retain later high samples as
  observations without treating them as a quiet timing confirmation or a speed claim. When
  workers keep the load over 1 for an hour, take a comparison (before and after in one
  run, same load) at `--max-load 2.0`, say so beside the numbers, and leave absolute
  figures for a README to a quiet-machine rerun. Under WSL2, the Windows side's processes
  are load the lock does not see: look at them before a window, and treat a difference
  under about 3% as not shown. Two windows of one binary have differed by 20 %, so numbers
  are compared within a window only, by the same statistic on both sides (a least of eight
  is no median), and a difference smaller than the spread is written "not told apart". A
  claim about the browser needs a run in the browser. Before asking for a window, say
  through which path the change can move the number. Before asking for one for a capture with a limit of size,
  have a last draft at least 10 % under it.
- Don't build while your own measurement runs, and build everything it needs first.
- **Quiet windows** (the owner, 2026-12-15): the lock checks that the machine is quiet; it
  does not make it quiet, and builds never yield to it. The lead makes the machine quiet
  by pausing the build workers, so a worker never queues on the lock with a long `--wait`
  (a worker the lead has given the machine, a measurement batch with no other worker
  running, skips the request and the window and measures directly under the lock):
  1. **Request.** When the binaries a measurement needs are built, the worker records
     the numbers as an unticked sub-item (the durable intent), commits, and sends the
     lead `MEASURE: <command(s)>, about N minutes, <what it settles>`. It goes on with
     the rest of its work, holding no lock; the sub-item stays open until it is measured.
  2. **Window.** The lead batches requests and opens a window at a lull (a worker just
     reported, or a slot is empty), within about 30 minutes of the first request. It
     sends each other build worker `PAUSE`; each stops its own builds and ctest runs (an
     incremental build loses little), lets a `mutate.py` run, a gate or a QEMU test
     already past half finish, replies `paused`, and ends its turn without starting new
     work. When all have replied and `lock.py status` shows no builds and a load under 1
     (about three minutes for the 1-minute average to fall from 10), the lead sends the
     requester `GO, N minutes`.
  3. **Measure.** The requester runs its commands through `lock.py run --wait 300` (the
     lock now only confirms and records the load), commits the numbers with the load,
     ticks the sub-item, and sends `done`. A window has one requester at a time; the lead
     runs its own captures (screenshots) in the same window.
  4. **Resume.** The lead sends each paused worker `RESUME`.

A window of more than ten minutes has a short trial first, with the same command, on the
busy computer and with a single start: its real time, what must be built, and its page,
which somebody else reads. Faults of the tool show there, not in the window.

A capture for the README or showcase: before asking for the window, take an unlocked draft
and read its frames (the event log's last frame above all) for lines the lab causes, such
as a name the fixture does not answer; fix the lab, not the picture. Ask for the window
while the gates run, not after them. Commit every tool change before the locked take (an
uncommitted one makes `docs/README.md` say "with uncommitted changes"), and read the
locked capture's first and last frames before committing it: a race at boot (a firmware
frame) shows only there.
  The lead also runs queued requests itself whenever no build worker is running (between
  waves), from the requester's worktree, and sends it the numbers.
- Record the machine and the load with every number (the tools print both).

## 2. Micro-benchmarks

A hot-path library's `benchmarks/<name>_bench.cpp` (`.claude/rules/tests.md`,
"Benchmarks"). Before asking for a window (`MEASURE:`), name the question each run answers
and the two builds that differ in nothing else, and run the script once end to end with
one round, and once with a side missing: it has to fail. Build the optimized preset, then:

```sh
tools/check.py build -p linux-clang <name>_bench
tools/bench/collect.py --runs 5 <name>_bench      # under the lock; fastest median per benchmark
tools/bench/collect.py --ab SAVED/<name>_bench <name>_bench   # a saved base copy against the build
tools/bench/collect.py --filter TEXT <name>_bench  # only the benchmarks whose name holds TEXT
```

Rows are keyed by binary and benchmark, so a saved copy (a path) and the build (a name)
stay apart; `--ab A B` alternates their runs and prints both columns and B/A.

It prints a markdown table with the machine and load, for the README's benchmark section.
`--filter TEXT` refuses a TEXT that selects nothing; `--cpu K` is the binary's own option
(`tools/bench/include/vtr/bench/bench.hpp`), which `collect.py` does not take. The
`_bench_smoke` ctest run only proves the benchmark runs; its timings are not numbers.

## 3. Before and after a change

A batch for speed begins with a profile of what a person waits for, limits on the
instructions of every benchmark (`vtr_benchmark(... COUNTS ...)`), and the question which
ordinary inputs take the slowest path; the first change comes after them.

A batch that saves memory measures first what the owner would see: the process's resident
memory (`VmRSS`), after a burst and after a pause. Bytes that callers hold can fall while the
process grows.

A finding that rests on a guess goes in this order: count how often it happens on the path
that matters; bound what it can gain at most (the count times the cost of one); disassemble
what the count names; try a change only when the bound is over the item's threshold. Where
no bound is possible (a compiler's option), try it once: two numbers, then stop. Which rows
decide, and how (the median of all), is written down before the first run.

Nothing of ours stands between two programs that are measured (the owner, 2026-12-30: "i
don't want a proxy"). When they do not reach each other, try the direct way first and
write down why it does not go; then ask.

When an output says that a part of it was left out, read its file before you write a
sentence about the run, in a message too.

Before changing an allocator or pool, trace each of its `*_bench` loops through the new
design on paper (which path each allocate and free takes, which counts cross a threshold):
an alloc/free pair that empties a chunk, or a spare reset on every use, shows there before
it costs a build.

A fast path that rose: read its disassembly's prologue first. A slow-path call sharing
the function makes it save registers on every call; moving that call out of line
(`noinline`) is the usual fix, before any structural change.

Counters added for a search print at most one line a second, and the rate is taken once
with and once without them before anything is read from them. A counter of the host's
devices names, in its output, the device that is meant.

An image on a new host, or with another size of memory, runs `cached_ram_demo` first (on
Hyper-V `hyperv_cached_ram_demo`): seconds, and it says whether its RAM is cached. When the
instructions are the same as elsewhere and the time is many times longer, that is the first
look, before any theory about the network.

A program that stands still or gets no processor: first list what our own starter sets
(priority, processors, job object, limits) and change each alone, a minute each, before
anything watches the system.

Code that grew: before moving a function out of line to save bytes, check with `nm` on the
base image that it is not already a single out-of-line copy. To find what a feature costs,
build the program with the feature disabled and diff the two ELFs
(`footprint.py diff --symbols A B --disasm FUNCTION`) first: it answers in minutes. When a
change must leave a program that does not opt in at +0, price the opting-in program's
duplicated code in the same diff, and report both shapes: one shared out-of-line body, or
copies inlined into each caller.

To make code smaller and keep it fast: name the hot paths by what happens in use (a
message that changes nothing, a stranger's invented one), give each a benchmark, and keep
the old binaries before the first change. After each step run `insn.py --base OLD` beside
the size, and report the counts of every step, not only the first and the last. In the
order of what paid: a look-up by a key that builds no large value to compare, then
`[[gnu::cold]]` on what no hot path reaches, then one function for what templates repeat.
Hold behaviour by a hash of a random model's output, old code against new. The file at
`-Os` and `-Oz` is the floor, which says when to stop. For a parser, a minute of its fuzz
target on the unchanged code comes first: it tells old faults from yours.

A comparison of two binaries begins with the diff of the benchmark's own file. When that
changed, build the older code with the newer benchmark, or do not compare them.

Before a long before/after run, a short one of both sides, whose logs show that they start
in the same state (tree built, caches filled or empty, load).

For a ratio or a before/after of a micro-benchmark, count instructions first: they do not
depend on the machine's load.
`tools/perf/insn.py BENCH [--filter T | --exact NAME] [--by-function K] [--base OTHER]`
gives callgrind instructions per operation (start-up subtracted), per function, and
against another build; `insn.py --image ELF` counts a microcontroller image under QEMU, by
function. Wall time then confirms it under the lock. For a gap against a hand-written
baseline, first give the baseline the same duties, or the gap measures the duties it
skips. Before building stream comparators, fix the handler category, transfer direction,
payload generation, complete-body oracle and copy duties. State producer identity, full
consumer work, the resource whose pressure is tested, pending-operation preconditions and
timer lifetime before writing benchmark loops. Keep fragmented input, output
representation and primitive slop experiments distinct. Observe constructed descriptors so
optimization cannot remove the measured work; modeled reset costs are separate from actual
allocator release. For split parsers, match completion at both endpoint cuts; do not feed
a completed prefix again. Verify compiled fixture size, actual selected cut or moving
mode, comparator identity and iteration counts before counting operations, including
zero/N profiles. Compare pointwise deltas as well as independent maxima and means. Collect
idle work separately when exit handlers would add it to instruction or wall counts; a
large upload/echo does not measure a tiny request's large response throughput. An estimate
for a lookup path names how many lookups and probes per operation it assumes; a per-probe
cost times a chain length is the number. A saving reckoned from some of its costs is called
"at least", with the parts left out named. A hot-path change to how memory is taken or given
runs `insn.py --by-function --base` at its first benchmark build.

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

When numbers of two dates differ by more than their two machines do, build the sources of
both dates on one machine first, and read the `git log` of everything that the case calls,
not only of its own component.

Footprint: `tools/footprint/footprint.py report IMAGE` for section sizes, and `diff A B`
for the symbols one binary has and the other lacks (pay-for-use: an unselected feature
adds none); `diff A B --symbols --disasm REGEX` shows what changed inside a function. Size
does not need the lock.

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

Before it goes in, divide the rows that belong together (two rates, two sizes, two forms of
one call). A ratio that the work does not explain is looked into in the same turn, and a
reason written beside it is a guess until it is counted: twice the samples for 56 times the
time stood in a table with a plausible reason.
