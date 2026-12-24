# filter-design

Status: experimental (0.1.0).

Names: target `vtr::filter-design`, include `<vtr/filter_design/...>`, namespace
`vtr::filter_design`.

Works out the coefficients of second-order filter sections, from a frequency and a gain or
from an analog transfer function. It processes no samples: `signal-filter` and
`audio-process` run what it designs. [USAGE.md](USAGE.md) shows it in use.

- `peaking`: the RBJ and W3C peaking equalizer, by frequency, Q and decibels.
- `normalized_bandpass`: a band-pass with its centre at 1, prewarped; `1 + (g - 1) B` is a
  bell whose magnitude lies between `g` and 1 for a `g` from 0 to 1 that stays as it is.
- `bilinear`: an analog fraction of first or second order, ascending coefficients, at a
  rate that the caller chooses. It does not prewarp.
- `factor_cubic`: a stable third-order denominator split into a first-order and a
  second-order part.
- A section that is returned has passed `signal-filter`'s `validate`.

API: `vtr/filter_design/design.hpp` (`section`, `peaking`, `bilinear`, `factor_cubic`,
`cubic_factors`, `error`), `vtr/filter_design/bands.hpp` (`normalized_bandpass`).

Examples: `examples/design_first.cpp` (an equalizer for a voice),
`examples/design_cut.cpp` (low-pass, high-pass, notch and band-pass),
`examples/design_circuit.cpp` (a crossover from its parts), `examples/design_refused.cpp`
(what is refused), `examples/design_picture.cpp` (the guide's picture).

Untrusted input: none.
Footprint gate: `filter-design_footprint`.

## Ownership, cancellation, allocation

Synchronous pure functions that return values and keep no reference. Nothing allocates or
throws, and there is nothing to cancel.

### Errors

Every failure is a value: `invalid_parameter` for an argument outside its domain or not
finite, `unrepresentable` when the section overflows, loses its stability to rounding, or
a cubic cannot be split accurately.

## Limits and frames

- A frequency is above 0 and below half the rate, a Q above 0, a gain within 120 dB either
  way.
- `factor_cubic` searches for at most 128 steps. It is for preparing, not for each sample.
  An ill-conditioned cubic can be refused.
- No coroutine frames. IEEE rounding to nearest and gradual underflow are assumed.

## Known hazards

- **`bilinear` bends frequencies.** Without prewarping, a corner lands below the analog
  one, the more so near half the rate.
- **A boost needs headroom.** An equalizer that raises a band can take a sound above full
  scale.
- **A band that moves is another matter.** What holds for a section at rest (its
  stability, the band-pass's bounds) is not promised while its coefficients change, and
  the bell is no peak limiter.

## Not supported

Ready-made low-pass, high-pass, notch and shelf functions, a section's frequency response,
resampling, running a filter, changing one while it runs.

## Verification

`filter_design_test` covers the normalized bands and the transforms against independent
long-double transfer and center-gain checks, and polynomial reconstruction. Per-test
evidence and the composition specs that hold this library's mutations are in
`tests/README.md`.

## Benchmarks

`filter_design_bench`, with no numbers recorded yet: its first baseline needs a quiet
machine.
