# random-windows

Status: experimental (0.1.0). Windows only.

Names: target `vtr::random-windows`, include `<vtr/random/bcrypt.hpp>`, namespace
`vtr::random`: a backend of `random` (decision 0035).

The Windows implementation of the `random` entropy-source abstraction, the counterpart of
`hal/linux/random-linux`: `random::bcrypt_source`, over `BCryptGenRandom` with the system's
generator. Kept out of `random` so that portable library stays free of OS headers.

API: `vtr/random/bcrypt.hpp` (`bcrypt_source`), and `vtr/random/system.hpp`, where it is
`random::system_source`: the name that is the same with `random-linux`, for a program that
names `random-system` in CMake. [USAGE.md](USAGE.md) shows it in use.

Untrusted input: none
Footprint gate: none (a Windows program has no symbol table to check; decision 0210 item 8)

## Files

- `include/vtr/random/bcrypt.hpp`: `bcrypt_source`.
- `include/vtr/random/system.hpp`: `system_source`, its name on every system.
- `src/bcrypt.cpp`: the call.

## Ownership, cancellation, allocation

Stateless; allocates nothing of its own. `fill()` may be called from any thread. The first
call in a process took 336 us in a probe, when Windows loads the generator.

### Errors

Nothing throws. `fill()` is false when Windows refuses the call; the buffer then holds
nothing to use. There is no second source behind it.

## Limits and frames

None. A request over 1 GiB is made in parts, since Windows counts its bytes in 32 bits. No
coroutines, no frames.

## Known hazards

- **A failure is only a `false`.** A caller of `fill` that ignores it goes on with a buffer
  that is not random. `random::generator::from(source)` and `make_key(source)` throw
  instead.

## Not supported

Other generators than the system's. Windows before Vista SP2.

## Verification

`random_windows_test` (5 cases), on Windows (decision 0210 item 5), in the `windows-clang`
preset: the shared entropy contract (`vtr/random/testing/entropy_contract.hpp`), under both
names, an empty request, a refused one, and how a request over 4 GiB is divided.
`random_windows_dropped_*`: a dropped `fill` draws a warning. Mutations:
`tests/mutations.json`.

- **Not tested**: a request over 1 GiB made for real; only its division is.

## Benchmarks

`bcrypt_bench`: keying a generator takes 51 ns (50-51), median of 5 runs and range.
2026-12-23 on a Ryzen 9 5950X with Windows 11 build 26300 and the "High performance" power
plan; WSL's load was at most 0.58, Windows' CPU use before each run at most 4.8%.
