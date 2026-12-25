# filter-design

Status: experimental (0.1.0). Decision 0247 item 8.

Names: target `vtr::filter-design`, include `<vtr/filter_design/...>`, namespace
`vtr::filter_design`.

Works out the coefficients of second-order filter sections, from a pitch and a gain or from
an analog transfer function, and says what sections do to a pitch. It processes no samples:
`signal-filter`, `audio-process` and `audio` run what it designs. [USAGE.md](USAGE.md)
shows it in use.

- `low_pass`, `high_pass`, `band_pass`, `notch`, `low_shelf`, `high_shelf` and `peaking`,
  with named fields: the W3C Audio EQ Cookbook's, exact at the pitch that is named.
- `butterworth_low_pass<Order>` and `butterworth_high_pass<Order>`: steeper ones, as
  `Order / 2` sections.
- `response_db`: how much louder a steady tone comes out of sections in a row.
- `bilinear`: an analog fraction of first or second order, ascending coefficients. It does
  not prewarp, unless it is told a pitch to `keep`.
- `normalized_bandpass`: a band-pass with its centre at 1, prewarped; `1 + (g - 1) B` is a
  bell whose magnitude lies between `g` and 1 for a `g` from 0 to 1 that stays as it is.
- `factor_cubic`: a stable third-order denominator split into a first-order and a
  second-order part.
- A section that is returned has passed `signal-filter`'s `validate`.

API: `vtr/filter_design/named.hpp` (the filters by name, `cut`, `boost`, `keep`),
`vtr/filter_design/response.hpp` (`response_db`), `vtr/filter_design/design.hpp`
(`section`, `peaking`, `bilinear`, `factor_cubic`, `cubic_factors`, `error`),
`vtr/filter_design/bands.hpp` (`normalized_bandpass`).

Examples: `examples/design_first.cpp` (an equalizer for a voice),
`examples/design_cut.cpp` (six filters by name), `examples/design_equalizer.cpp` (an
equalizer and its curve), `examples/design_circuit.cpp` (a crossover from its parts),
`examples/design_refused.cpp` (what is refused), `examples/design_picture.cpp` (the
guide's picture).

Untrusted input: none.
Footprint gate: `filter-design_footprint`.

## Files

- `include/vtr/filter_design/named.hpp`: the filters by name, and `bilinear` with a pitch
  to keep.
- `include/vtr/filter_design/response.hpp`: what sections do to a pitch.
- `include/vtr/filter_design/design.hpp`: `section`, `peaking`, `bilinear`,
  `factor_cubic`, and the errors.
- `include/vtr/filter_design/bands.hpp`: the normalized band-pass.

## Ownership, cancellation, allocation

Synchronous pure functions that return values and keep no reference. Nothing allocates or
throws, and there is nothing to cancel.

### Errors

Every failure is a value: `invalid_parameter` for an argument outside its domain or not
finite, `unrepresentable` when the section overflows, loses its stability to rounding, or
a cubic cannot be split accurately. `response_db` gives minus infinity for a tone that is
taken away whole, and NaN for a rate that is not above 0.

## Limits and frames

- A frequency is above 0 and below half the rate, a Q above 0, a gain within 120 dB either
  way. An order is even, from 2 to 16.
- `factor_cubic` searches for at most 128 steps. It is for preparing, not for each sample.
  An ill-conditioned cubic can be refused.
- No coroutine frames. IEEE rounding to nearest and gradual underflow are assumed.

## Known hazards

- **`bilinear` bends frequencies.** Without a pitch to `keep`, a corner lands below the
  analog one, the more so near half the rate.
- **Near half the rate, curves are narrower.** The named pitch is exact; the shape around
  it is squeezed, as there is nothing above half the rate.
- **A boost needs headroom.** An equalizer that raises a band can take a sound above full
  scale.
- **A band that moves is another matter.** What holds for a section at rest (its
  stability, the band-pass's bounds) is not promised while its coefficients change, and
  the bell is no peak limiter.

## Not supported

Chebyshev, elliptic and linear-phase filters, odd orders, resampling, running a filter,
changing one while it runs.

## Verification

- `filter_design_test`: the normalized bands and the transforms against independent
  long-double transfer and center-gain checks, and polynomial reconstruction.
- `filter_design_named_test`: every named filter against its analog formula in long double,
  at rates from 8 to 192 kHz; the Butterworth orders; the pitch that `bilinear` keeps;
  `response_db` against the sections and against a tone that was run through them.

The mutation spec is `tests/mutations.json`, with some entries in the specs of
`examples/contour-wav/`; `tests/README.md` has the evidence per test.

## Benchmarks

`filter_design_bench`, with no numbers recorded yet: its first baseline needs a quiet
machine.
