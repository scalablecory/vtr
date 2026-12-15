# Adversarial review: `throw-trace-linux` (2026-12-15)

Index: ids `TTL-`. Subject: Phase 13j: `hal/linux/throw-trace-linux`, throw-trace's capture on Linux by interposition.

Scope: `hal/linux/throw-trace-linux` (13j's T4, decision 0107 item 7): `next_definition`,
`__real___cxa_throw` and `__real___cxa_allocate_exception`, the capture's link options
(`vtr_throw_trace_linux_capture`), and what the interposition does to the capture it
feeds (`libraries/core/throw-trace`'s `src/capture.cpp`, read as the other end). Reviewer:
a fresh session that did not write the code. Findings are reported, not fixed. The tree
is main at `2dcc87a7`. Run on linux-clang only (another review's builds shared the
machine), plus scratch probes; no gate.

## What was read

In full: `include/vtr/throw_trace/linux.hpp`, `src/interpose.cpp`, `CMakeLists.txt`,
`README.md`, `tests/throw_trace_linux_test.cpp`, `tests/mutations.json`;
`libraries/core/throw-trace/include/vtr/throw_trace/trace.hpp` and `src/capture.cpp`.

In part: `cmake/vtr-app.cmake` (`TRACES`), the test case names of `throw_trace_test`,
13j's T4 item.

Not read: `benchmarks/interpose_bench.cpp`, `examples/interpose_example.cpp`, the rest of
`libraries/core/throw-trace` (its tests' bodies, `cxxabi`'s image-side wrap).

Tests run: the existing `throw_trace_linux_test` passes as the mutation baseline
(linux-clang). Probes: `ttl_threads.cpp` (below) plain and under clang-20's TSan; a
two-entry mutation probe; `nm` of a clang-20 ASan binary for the interceptor's name.

## Confirmed bugs

### TTL-1: on Linux every thread's throw goes through one unsynchronized four-slot ring (medium)

The interposition binds every `__cxa_throw` and `__cxa_allocate_exception` in the process,
from any thread and from libstdc++.so itself, to throw-trace's capture. The capture
(`capture.cpp:113-124,129-140`) keeps one ring of `slots` (4) records for the whole
process, sized by `trace.hpp:42-45` for "four exceptions per core" in an image, and
writes it without a lock: two throws that claim slots `n` and `n + 4` write the same
`record` at once (`s.held = record{object}`, non-atomic), and every allocation scans and
clears `s.held.object` while other threads write it. The seqlock's odd/even protocol
assumes one writer per slot; with two, a `find` can see an even sequence while both write.

Repro, `ttl_threads.cpp` (below): N threads each throw and catch a `std::runtime_error`
in a loop and call `find` in the catch, built with the capture's link options against
`capture.cpp` and `interpose.cpp`.

- One thread, 20,000 throws: 20,000 records found, none missed.
- Eight threads, 20,000 throws each: 69,078 found, 90,922 not found (56.8%), 2,066 torn
  reads counted.
- Four threads, 200 each, under clang-20 TSan: 21 data-race reports, the first a read in
  `__wrap___cxa_allocate_exception` (`capture.cpp:133`) against a write in
  `__wrap___cxa_throw` (`capture.cpp:119`); 19.5% of catches found no record.

A data race is undefined behaviour, so the misses are the visible part; a `find` that
copies a record two writers interleaved returns frames from two stacks. The README
("Every throw reaches the capture") and `trace.hpp`'s header ("no heap, no lock") state no
thread limit, and nothing in this tree runs a multi-threaded program with the capture
(the Linux web host is one thread), so no test sees it. The same ring is shared by the
cores of a multicore image (13j T5's per-core state is where a per-core ring would
live). Fix options: a ring per thread (`thread_local` on hosted builds, per core in an
image through T5), or a documented single-thread restriction with a test.

## Incomplete mechanisms and hazards

### TTL-2: the documented abort when no runtime definition exists is untested (low)

`interpose.cpp:46-52,61-63` and the README's "Errors" promise that a program with no
other definition (a statically linked C++ runtime) writes `throw-trace: no C++ runtime
definition of ...` and aborts at its first throw. No test runs that path: the probe
mutant that drops the message's first `write` survives `throw_trace_linux_test`, and one
that skips `no_runtime` cannot build (it leaves the function unused). A death test needs
a child process (the test re-runs itself with a flag, or a helper executable linked with
`-static-libstdc++` expected to exit with SIGABRT and the line on stderr).

## What was checked and held

- `next_definition`: from the executable, `RTLD_NEXT` answers libstdc++.so's definitions;
  `RTLD_DEFAULT` answers the executable's own first, which `self` excludes, so neither
  lookup can return the capture (no recursion); the test's four lookup cases cover each.
- The sanitizer path: clang-20's ASan runtime defines `__interceptor___cxa_throw` (weak,
  beside `___interceptor___cxa_throw` and the trampoline; `nm` of a probe binary), so the
  weak reference in `interpose.cpp:21-22` resolves and ASan's interceptor stays in the
  path; GCC's libasan.so is found as the next definition. The surviving mutation in
  `tests/mutations.json` (the interceptor's branch) says why no test observes it; the
  reason holds.
- `resolved`: two racing first calls store the same pointer; the acquire/release pair
  publishes it; a throw during static initialization resolves then.
- The link options: `--defsym` plus `--export-dynamic-symbol` make the executable's
  `__cxa_throw` the capture's and bind libstdc++.so's PLT calls to it (the test's
  `vector::at` and `bad_alloc` cases, and `dlsym(RTLD_DEFAULT)` in the first case).

## Close-out questions

1. Unwritten contracts: that the capture's `find` and wraps are single-threaded (one
   writer per slot) is nowhere stated, and the Linux interposition is what makes them
   reachable from several threads (TTL-1).
2. Contracts without cases: `linux.hpp:20-23` "the first throw writes a line to standard
   error and aborts" (TTL-2); `trace.hpp:8` "no heap, no lock" under concurrent throws
   (TTL-1).
3. Callers that repeat an old belief: the README's first bullet ("Every throw reaches the
   capture") and `trace.hpp:42-45` (four records "cover every exception alive on one
   core") both read as unconditional; on Linux they hold for one thread only (TTL-1).
4. Rows that cite a dispatcher: none; no compliance matrix names the component.
5. Comments checked and found wrong:

| path:line | says | code does |
|---|---|---|
| `libraries/core/throw-trace/include/vtr/throw_trace/trace.hpp:42-45` | four records "cover every exception alive on one core" | on Linux the ring is the process's, shared by every thread (TTL-1) |

Checked and correct: `linux.hpp`'s header (interposition, the sanitizer paragraph, lookup
and failure), `next_definition`'s comment, `interpose.cpp`'s comments, `CMakeLists.txt`'s
comments, the README's "Errors", "Known hazards" and "Not supported".

## Repros

Kept in the review session's scratch directory (`review12g/` under the session
scratchpad).

- TTL-1, `ttl_threads.cpp`: `#include`s `libraries/core/throw-trace/src/capture.cpp` and
  `hal/linux/throw-trace-linux/src/interpose.cpp`; `worker(rounds)` loops
  `try { thrower(i); } catch (const std::exception& e) { find(e) ? ++found : ++none; }`
  with `thrower` a `noinline` function throwing `std::runtime_error`; `main(threads,
  rounds)` runs the workers on `std::thread`s and prints the counts and
  `throw_trace::counters()`. Built with `tools/probe.py ttl_threads.cpp --cxx clang
  --no-run --flags="[-fsanitize=thread] -Wl,--defsym=__cxa_throw=__wrap___cxa_throw
  -Wl,--defsym=__cxa_allocate_exception=__wrap___cxa_allocate_exception
  -Wl,--export-dynamic-symbol=__cxa_throw
  -Wl,--export-dynamic-symbol=__cxa_allocate_exception"`, run as `ttl_threads 8 20000`
  and (TSan) `ttl_threads 4 200`.
- TTL-2, the mutation (`"preset": "linux-clang"`, test `throw_trace_linux_test`):
  `(void)!write(STDERR_FILENO, prefix, sizeof prefix - 1);` to `(void)prefix;` survives.

## For the owner

- Phase 13j, T4: the review sub-item ("The new component's adversarial review") is
  ticked; TTL-1 and TTL-2 are placed as unticked sub-items under T4. TTL-1's fix touches
  `libraries/core/throw-trace` (the ring) as much as this component, and meets T5's
  per-core state for multicore images. Neither blocks the hello-web demo: its Linux host
  is single-threaded.
