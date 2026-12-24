# Self-review: the Windows clock and batched stream sends (WR-H6)

- Date: 2026-12-23. Plan item: phase 13g, "From the whole-repository review", WR-H6; also
  `x509` and the network stack on Windows.
- Branch: `windows`, reviewed at a5a2e86a5 plus the commit that adds this file and the
  numbers. Not merged yet: the lead read the clock and the stream code and called them
  sound.

## Process

Writing the three benchmarks before any library change paid: the programs from before the
change were kept, and the comparison alternated two sets of programs with nothing to
rebuild. The mutants that forget a commit were written straight after the cases, and two of
twelve survived. Both named a real hole: a second close of a socket already closed, and a
commit with nothing to commit.

What I would do differently: read the oldest close test before changing when sends start.
It assumed that a response is written before a reader on the same loop has read it all.

I also looked at the numbers of a noisy machine first and nearly wrote "15% faster" as the
effect of batching. The benchmark has both ends on one loop, so a send that starts later
can find the receive posted. A peer on a thread of its own should have been a case of the
benchmark from the start.

## Inefficiency

- The gates of iocp and rio ran on the default Linux presets, where neither exists: 8
  minutes, of which the lint and `deps` steps were of use once. `gate` took them one after
  the other, with `deps` (125 s) twice; `gate iocp,rio` runs it once.
- The dry run of the measurement ended at 2,150 connections in TIME_WAIT, over the limit of
  2,000. The 64-connection case leaves most of them. The script then had to wait, so nine
  minutes of quiet machine held about two and a half of measuring.

## Rework

- Two builds failed on the way to the stack's tests: `windows.h` in a public test header
  broke names in the file that included it, and a private field was unused on Windows. The
  first version of `reserved_addresses` should have had its body in `src/`, as the harness's
  child calls do.
- One mutant of the receive loop was called a survivor because the filter chose another
  case. The case's name was not read first.
- `windows-crypto.patch` had to be made anew, because the registry's Windows list grew.
- The hand-back was asked for while the measurement was still waiting for its window, so
  this batch has two reports.

## The work product

The commit logic now exists twice, in `stream.cpp` and in `datagram.cpp`, each with its own
flag. They differ in what a refusal does, so a shared function would save little.

A pass still runs the listed sockets before it collects completions, so a send made by a
coroutine that a completion resumed is committed a pass later. The port does not sleep in
between. Collecting first might save that pass; not tried.

## Scripts and tools

- `/tmp/.../run.sh`: rounds of two sets of programs in turn, with the load and TIME_WAIT
  noted, and a few lines of Python for medians, ranges and overlap. Proposed:
  `tools/perf/compare.py --before DIR --after DIR --rounds N -- PROGRAM ARGS`, whose output
  is the table with "not shown" where the difference is under 3% or the ranges overlap.
- A benchmark run inside `lock.py run` through WSL prints "machine lock: not held": the
  variable `VTR_PERF_LOCK` does not cross to a Windows program without `WSLENV`.

## Instructions

- `check.py gate` help: "default linux-gcc,linux-clang,linux-asan". For a component of the
  registry's Windows list alone it could choose `windows-clang` itself.
- The hand-back hook and "send `MEASURE:` and end your turn" contradict each other.

## Recommendations

- tool: `check.py gate NAME` picks `windows-clang` for a Windows-only component.
- tool: `tools/perf/compare.py`, as above.
- tool: `lock.py` adds `VTR_PERF_LOCK` to `WSLENV`.
- rule (`tests.md`, "Benchmarks"): a loopback benchmark of a stream says whether both ends
  share a loop, and has a case where they do not.
- agent: a worker waiting for a quiet window hands back with what is left, and is resumed.
