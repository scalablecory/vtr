# random-linux

Status: preview (0.4.0).

Names: target `vtr::random-linux`, include `<vtr/random/getrandom.hpp>`, namespace
`vtr::random`: a backend of `random` (decision 0035).

The Linux implementation of the `random` entropy-source abstraction:
`random::getrandom_source` in `vtr/random/getrandom.hpp`, a wrapper over `getrandom(2)`
with no flags (it blocks only until the kernel's pool is initialized, then never). Kept
out of `random` so that portable library stays free of OS headers.

API: `vtr/random/getrandom.hpp` (`getrandom_source`), and `vtr/random/system.hpp`, where it
is `random::system_source`: the name that is the same with `random-windows`, for a program
that names `random-system` in CMake. [USAGE.md](USAGE.md) shows it in use.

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

`tests/random_linux_test.cpp` runs the shared entropy contract
(`vtr/random/testing/entropy_contract.hpp`), the same suite as the simulator's seeded
source and the bare-metal RDSEED/RDRAND source, also under the name `system_source`.
`random_linux_dropped_*`
(`tests/random_linux_dropped.cpp`): a `fill` whose answer is dropped draws a warning; its
mutation is in `tests/mutations.json`.

## Benchmarks

2026-12-24, AMD Ryzen 9 5950X (32 hardware threads, not pinned), kernel
6.18.58.1-microsoft-standard-WSL2, clang 20.1.2 optimized (linux-clang), under the
measurement lock, fastest of 5 runs at a 1-minute load average of 0.94 to 1.10. Reproduce
with `tools/bench/collect.py --preset linux-clang --runs 5 getrandom_bench`.

| Benchmark | ns/op |
|---|---|
| key a generator from getrandom (once per process) | 288.4 |

For comparison, one call of glibc 2.39's arc4random_uniform took 300 ns (median of 5 runs
of a loop of 1,000,000 calls, the same day and machine; the loop is not in the tree).
