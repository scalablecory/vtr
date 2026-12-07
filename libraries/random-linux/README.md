# random-linux

Status: experimental (0.1.0).

The Linux implementation of the `random` entropy-source abstraction:
`random::getrandom_source` in `vtr/random/getrandom.hpp`, a wrapper over `getrandom(2)`
with no flags (it blocks only until the kernel's pool is initialized, then never). Kept
out of `random` so that portable library stays free of OS headers.

## Ownership, cancellation, allocation
Stateless; no allocation. `fill()` may block in early boot only.

## Not supported
`GRND_NONBLOCK` and `GRND_RANDOM`; kernels before 3.17.

## Verification
`tests/getrandom_test.cpp` runs the shared entropy contract
(`vtr/random/testing/entropy_contract.hpp`), the same suite as the simulator's seeded
source and the bare-metal RDSEED/RDRAND source.
