# telemetry

Status: preview (0.4.0).

`vtr/telemetry/counters.hpp`: counters and gauges (`metric` with a `kind`), dumped as
text lines through a caller-supplied sink, so a composition can print stack, DHCP, mDNS
and HTTP metrics to stderr or the serial console. No registry, no global state, no
background work: a composition lists its sources at compile time
(`report(emit, sources...)`, each source a callable that emits its groups), and
`accumulate` adds per-core lists of the same reporter into one. Example:
`examples/telemetry_example.cpp`; the web app's reporters (`examples/web-app/report.hpp`)
are the real user.

## Text format (version 1, stable)

```text
<group>.<name> <value>          a counter: only grows while the program runs
<group>.<name> <value> gauge    a gauge: a level that rises and falls
<group>.<name> <value> peak     a high-water mark: the largest level seen (format 2)
```

Per-core lists combine with `accumulate`: counters and gauges add (saturating), peaks
take the larger value.

Group and name use `[a-z0-9_.]` (other bytes are written as `_`), the value is an unsigned
decimal, and a line is at most `max_line` (128) bytes: a longer name is cut, never the
value or the kind. `tools/soak/summary.py`, the soak test and the web app's `/stats`
readers parse it; a change to it is a new `format_version`.

Untrusted input: none
Footprint gate: `telemetry_footprint`

## Ownership, cancellation, allocation

Counters are plain integers owned by the library that counts them (its `stats()`
struct); telemetry only borrows a span of `{name, value}` pairs for the duration of a
dump. Each line is built in a 128-byte buffer on the stack and handed to the sink;
a name too long for it is cut, the value never. Nothing allocates, blocks or is cancellable, and nothing runs
unless the composition asks for a dump.

## Limits and frames
A dump line is at most 128 bytes (a longer name is cut, never the value). No coroutines,
no frames, no allocation.

## Known hazards
None known. Counters are read without synchronization, which is exact on one core.

## Not supported

- Tracing, histograms and rates (later; the architecture's observability section).
- Atomic or shared counters: each core reports its own and `accumulate` sums the lists
  (decision 0029, proposed, keeps per-core state unshared).
- A registry or discovery of counters at run time: compositions list what they report.

## Verification

- `tests/telemetry_test.cpp`: one line per counter, gauges marked, overlong names (value
  and kind kept), bytes outside the alphabet, composition order, per-core accumulation
  (saturating; mismatched lists refused), empty input.
- `m1_sim_stats` (web app) checks every M1 library's counters through `/stats`.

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
