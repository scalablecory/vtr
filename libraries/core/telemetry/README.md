# telemetry

Status: preview (0.4.0).

Names: target `vtr::telemetry`, include `<vtr/telemetry/...>`, namespace `vtr::telemetry`.

A program's counters and gauges as text lines, for a console, a web page or a script. The
numbers are the program's own integers, read when it asks for a dump; there is no
registry, no global state and no background work. It is header-only and freestanding.
[USAGE.md](USAGE.md) shows it in use.

- Counters, gauges (below zero too) and peaks (`metric` with a `kind`), a line each, into
  a string (`text`) or through a sink the caller gives (`dump`, `text_emitter`).
- Sources listed at compile time: `report(emit, sources...)`, each source an object with a
  `report(emit)` or a callable that emits its groups.
- `histogram`: how many measured values lie up to each of a few steps, as counters.
- `accumulate` adds the lists, or the histograms, of several cores or threads into one.

API: `vtr/telemetry/counters.hpp` and `vtr/telemetry/histogram.hpp`; their comments are
the reference.

Examples: `examples/telemetry_example.cpp` (three numbers),
`examples/telemetry_cinema.cpp` (a page from several parts),
`examples/telemetry_doors.cpp` (two threads), `examples/telemetry_live.cpp` (read while a
thread counts), `examples/telemetry_names.cpp` (names a line cannot hold) and
`examples/telemetry_cinema_test.cpp` (a test of what is reported). The web app's reporters
are `examples/web-app/report.hpp`.

Untrusted input: none.
Footprint gate: `telemetry_footprint`.

## Ownership, cancellation, allocation

Counters are plain integers owned by the library that counts them (its `stats()`
struct); telemetry only borrows a span of `{name, value}` pairs for the duration of a
dump. Each line is built in a 128-byte buffer on the stack and handed to the sink.
Nothing allocates, blocks or is cancellable, and nothing runs unless the composition asks
for a dump. A histogram is plain integers in the program's own object.

### Errors

Nothing throws by itself. `text(page)` appends to the caller's string and passes on what
that throws (`std::bad_alloc`); it goes through `report` to the caller, and the page keeps
the lines that were appended before. `accumulate` returns false, changing nothing, when
the two lists differ in a name, a kind or their order. A histogram whose steps do not rise
panics when it is made.

## Limits and frames

A dump line is at most 128 bytes (a longer name is cut, never the value). No coroutines,
no frames.

### Text format (version 3, stable)

```text
<group>.<name> <value>          a counter: only grows while the program runs
<group>.<name> <value> gauge    a gauge: a level that rises and falls
<group>.<name> -<value> gauge   a gauge below zero (format 3)
<group>.<name> <value> peak     a high-water mark: the largest level seen (format 2)
```

A histogram is the counters `<group>.up_to_<step>` (each with the smaller ones),
`<group>.count` and `<group>.sum`, which are no new kind of line.

Per-core lists combine with `accumulate`: counters and gauges add (saturating, and across
zero), peaks take the larger value.

Group and name use `[a-z0-9_.]` (other bytes are written as `_`), the value is a decimal
of at most 20 digits, and a line is at most `max_line` (128) bytes: a longer name is cut
(99 bytes with the group), never the value or the kind. `tools/soak/summary.py`, the soak
test and the web app's `/stats` readers parse it; a change to it is a new
`format_version`.

## Known hazards

- **A metric copies its value when it is built, and not its name.** A list dumped twice
  prints the same numbers twice, and a name has to live until the last dump.
- **A gauge below zero keeps its distance from zero in `value`.** An emitter of your own
  that reads `value` looks at `kind` too (`gauge_below_zero`).
- **Reading what another thread counts is a data race** in the caller's program when the
  counters are plain integers. On one core it is exact.

## Not supported

- Tracing and rates (later; the architecture's observability section).
- Labels, as Prometheus has them: a group's name says which one it is.
- Atomic or shared counters: each core reports its own and `accumulate` sums the lists
  (decision 0029 keeps per-core state unshared).
- A registry or discovery of counters at run time: compositions list what they report.

## Verification

- `tests/telemetry_test.cpp`: one line per counter, gauges marked, overlong names (value
  and kind kept), bytes outside the alphabet, composition order, per-core accumulation
  (saturating, across zero; mismatched lists refused), empty input, numbers named on the
  spot, a page whose memory is refused, and a histogram at and beside each step and at the
  ends of 64 bits.
- `telemetry_refused_*` (`tests/telemetry_refused.cpp`): a signed variable, a fraction and
  a constant below zero do not compile as a counter or in a histogram, nor a fraction as a
  gauge, a source that cannot be asked gets a clear text, and a dropped `accumulate` draws
  a warning.
- Mutations: `tests/mutations.json`.
- `m1_sim_stats` (web app) checks every M1 library's counters through `/stats`.
- The examples' output, compared line for line.

## Benchmarks

2026-12-07, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads, not pinned), clang 20
optimized (linux-clang), fastest of 5 runs at a 1-minute load average of 4.2 to 6.6 (the
machine is shared). Reproduce with `tools/bench/collect.py telemetry_bench`.

| Benchmark | ns/op |
|---|---|
| dump 16 counters | 265 |

Replaced 2026-12-08 by what callers pay for (pinned to CPU 2, median of 5 runs, load
about 2; `telemetry_bench --cpu 2`):

| Benchmark | ns/op |
|---|---|
| format a /stats page (12 groups, 144 counters) | 2596 |
