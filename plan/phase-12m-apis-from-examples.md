# Phase 12m: APIs from their examples (M5c)

Added on 2026-12-23 with phase 12l, at the owner's request (quoted in full in
`plan/phase-12l-usage.md`): "for the ones where that isn't the case, we should put them
into a new phase for improving the APIs itself from the perspetive of a shippable highly
concise and understandable example."

Claude's reading: this phase takes each component that 12l graded "informed demo" and
reshapes its API until the example 12l wanted to write is the example it can write. The
example comes first, as a specification, as the collector's source does in 12i. Placement
is milestone M5c, decided by the lead (12l says why).

**Reached when** every component 12l graded "informed demo" has met the rubric of 12l
(regraded shippable, with its guide and examples rewritten to the new API), or has an
open item here that the lead closed with the reason, recorded in its guide's "Where it
stands".

## How each item runs

1. **The target example.** Written in the component's `examples/`, as its author would
   want to write it: 12l's first program and the real-world tasks, with no friction from
   12l's list. It is compiled and run in a test only once the API supports it.
2. **The API change, measured.** Each friction is closed in the library, with the
   project's invariants kept: pay-for-use (`footprint.py diff` on the programs that use
   the component and on one that links it without the changed part), no buffer waits
   (decision 0124), errors by decision 0096, three implementations of an I/O
   abstraction. A change to a public API's shape that other components share (an I/O
   concept, the executor, the error kinds) gets a decision record first.
3. **Callers converted** in the same batch: other components, the platforms, hello-web,
   the collector, the twins. The component's CHANGELOG names each breaking change.
4. **Regraded** by 12l's rubric. The guide and examples are rewritten to the new API, and
   the grade in 12l's index (libraries/USAGE.md) changes.

Work is batched by area, as in 12l. A batch starts once 12l's batch for that area has
graded its components. Batches whose components share an API (the web stack, the network
stack) go together.

## Items

- [ ] One item per component 12l grades "informed demo", added by 12l's batch, holding
      its friction list (each friction the example line that shows it and the rubric
      point it breaks) and the target example's path.
- [ ] `color` ([guide](../libraries/media/color/USAGE.md)): hex in and hex out, and a
      blend that names its space once. Target example: examples/color_target.cpp (new):
      the tints of a brand color with the contrast of each, in five lines from `"#c2185b"`
      to hex, with no pixel format and no hue set by hand.
      - `encode<b8g8r8x8>(flat)` breaks 2: wanted `to_hex(flat)`, and a hex literal or
        parser on the way in.
      - `white[2] = std::numeric_limits<float>::quiet_NaN();` breaks 5: wanted no line.
      - `mix(convert<oklch>(blue), convert<oklch>(yellow), t)` breaks 1: wanted
        `mix<oklch>(blue, yellow, t)`.
      - `(std::max(ya, yb) + 0.05) / (std::min(ya, yb) + 0.05)` breaks 4: wanted
        `contrast(a, b)`.
      - `shade[0] -= 0.005f; // lightness` breaks 2: wanted a name for each coordinate.
  - [ ] Defect: greys and white converted to Oklch come out with a chroma of 1e-8 to 4e-8
        and hue 89.88, not hue 0 as the README had it, so `mix` turns a tint of
        `color<srgb>{0.9f, 0.1f, 0.2f}` peach (`#f4a971` halfway to white) instead of pink
        (`#fd9e99` with the hue missing). A test of greys in every polar space would show
        it. CSS Color 4 treats a chroma this small as a missing hue.
- [ ] `wav` ([guide](../libraries/media/wav/USAGE.md)): a sound and a file, instead of a
      header and bytes. Target example: examples/wav_target.cpp (new): the chime written
      in one call, and the meter's file read with one loop over blocks of samples, both
      over a file the caller opened, or memory.
      - `vtr::audio_sample::encode(format.encoding, sound, std::span(bytes).subspan(header))`
        breaks 1: wanted `wav::write(file, format, sound)`.
      - `const auto used = reader.feed(std::span(bytes).first(got));` breaks 1: wanted
        `wav::reader reader(source);`.
      - `const auto block = bytes.size() / sample_bytes * sample_bytes;` breaks 1: wanted
        `for (auto block : reader.samples())`.
      - `return "a damaged WAV file";` breaks 2: wanted `describe(used.error())`.
      - `wav::write_header(format, frames, header)` breaks 4: wanted a writer whose
        `finish()` puts the length in.
      - Held by the release check: `tests/test.cpp`.
- [ ] `ti` ([guide](../hal/ti/USAGE.md)): the register models where a user can include
      them, and a DAC that takes volts.
      Target example: examples/ti_target.cpp (new): the thermometer and the voltage, with
      the bench from public headers.
      - `#include "../tests/tmp117_model.hpp"` breaks 5: wanted
        `#include <vtr/ti/testing/tmp117_model.hpp>`. Recommended: move both models to
        include/vtr/ti/testing/ as they are. It is the tree's rule for a model that a
        second component uses (`.claude/rules/drivers.md`), and the GPSDO HAT's twin does
        (`platforms/rp2350-gpsdo-hat/CMakeLists.txt`, held in
        `tools/check-deps/foreign-includes.json`). `sciosense` and `skyworks` are the same
        case, and `bcm2835` and `rp2350` include their `tests/` from an example too.
      - `std::round(volts / reference * 65536)` breaks 4: wanted `dac.write_volts(3.3)`.
      - `{.chip_select = 0, .mode = dac8830::spi_mode_required, .max_hz = dac8830::max_hz}`
        breaks 1: wanted `dac8830::dac dac(controller, 0);`.
      - `return "nothing at this address: check the wiring and the address pin";` breaks
        2: wanted `describe(reading.error())`, which is `serial-bus`'s to give.
