# random-linux

Status: preview (0.4.0).

Names: target `vtr::random-linux`, include `<vtr/random/getrandom.hpp>`, namespace
`vtr::random`: a backend of `random` (decision 0035).

The Linux implementation of the `random` entropy-source abstraction:
`random::getrandom_source` in `vtr/random/getrandom.hpp`, a wrapper over `getrandom(2)`
with no flags (it blocks only until the kernel's pool is initialized, then never). Kept
out of `random` so that portable library stays free of OS headers.

API: `vtr/random/getrandom.hpp` (`getrandom_source`). [USAGE.md](USAGE.md) shows it in
use.

Untrusted input: none
Footprint gate: `random-linux_footprint`

## Ownership, cancellation, allocation

Stateless; no allocation. `fill()` may block in early boot only.

## Limits and frames

None: `getrandom` until the request is filled (retried on interruption and short reads).
No coroutines, no frames, no allocation.

## Known hazards

- **Early boot may block.** `getrandom` without `GRND_NONBLOCK` waits until the kernel's
  pool is initialized; a process started that early stalls there rather than run with a
  weak seed.

## Not supported

`GRND_NONBLOCK` and `GRND_RANDOM`; kernels before 3.17.

## Verification

`tests/getrandom_test.cpp` runs the shared entropy contract
(`vtr/random/testing/entropy_contract.hpp`), the same suite as the simulator's seeded
source and the bare-metal RDSEED/RDRAND source.

## Benchmarks

2026-12-07, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads, not pinned), clang 20
optimized (linux-clang), fastest of 5 runs at a 1-minute load average of 4.2 to 6.6 (the
machine is shared). Reproduce with `tools/bench/collect.py getrandom_bench`.

| Benchmark | ns/op |
|---|---|
| getrandom 16 B (one key) | 797 |

Replaced 2026-12-08 by what callers pay for (pinned to CPU 2, median of 5 runs, load
about 2; `getrandom_bench --cpu 2`): a composition pays this once, at start.

| Benchmark | ns/op |
|---|---|
| key a generator from getrandom (once per process) | 734 |
