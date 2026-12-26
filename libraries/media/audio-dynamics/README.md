# audio-dynamics

Status: experimental (0.1.0).

Names: target `vtr::audio-dynamics`, include `<vtr/audio_dynamics/...>`, namespace
`vtr::audio_dynamics`.

A dynamic band: it measures one band of a sound and turns that band down while it is too
loud, with an onset relief that can keep the blow of a drum. It only ever reduces. It is
no limiter, and it does not tell one instrument from another. [USAGE.md](USAGE.md) shows
it in use.

- `out = in + (gain - 1) band(in)`: the filter's poles do not move, and at gain 1 the
  sample passes unchanged.
- A soft-knee curve on the band's sustained level, with its own times to engage and to
  recover; the relief on a rise has times of its own and never exceeds the cut.
- `amount` and `punch_preserve` move while it runs, in a linear ramp of `control_seconds`.
- Channels share a controller in groups that the caller maps.
- At `amount` 0 the output is exactly the input; `bypass_mode::track` keeps listening
  meanwhile, `freeze` does not.
- `controller` alone turns a mean power into a gain, without any audio filter.
- `workspace<Channels, Groups>`: all the memory of a band, where the counts are known.
- `config::bass_notes` and `config::hiss`: settings to begin with, by what is to be caught.
  Their levels are proposals, to be changed by ear.

As an effect in a chain it is `audio`'s `hold_back`, whose threshold counts a full-scale
sine as 0 dB. Music that makes room for a voice is `audio`'s `duck`.

API: `vtr/audio_dynamics/band.hpp` (all of it: `config`, `prepare`, `prepared`,
`requirements`, `link_layout`, `workspace`, `workspace_view`, `processor`),
`vtr/audio_dynamics/control.hpp` (`controls`, `controller_config`, `control_plan`,
`control_ramp`, `controller`, `group_state`, `error`, `fault`).

Examples: `examples/band_first.cpp` (a booming note of a WAV file held back),
`examples/band_steady.cpp` (a steady tone through a chain, checked by hand),
`examples/band_notes.cpp` (a bass line, by the band itself), `examples/band_punch.cpp` (a
drum, and the knobs while it plays), `examples/band_duck.cpp` (music under a voice),
`examples/band_refused.cpp` (what is refused),
`examples/band_picture.cpp` (the guide's picture).

Untrusted input: none.
Footprint gate: `audio-dynamics_footprint`.

## Files

- `include/vtr/audio_dynamics/band.hpp`: the complete band API (includes the others).
- `include/vtr/audio_dynamics/control.hpp`: `controls`, `controller_config`,
  `control_plan`, `controller`; no audio filter dependency.
- `include/vtr/audio_dynamics/prepare.hpp`: `config`, `prepared`, `prepare` and `valid`.
- `include/vtr/audio_dynamics/workspace.hpp`: `link_layout`, `group_geometry`,
  `workspace_view` and `workspace`: caller-backed layout and storage.
- `include/vtr/audio_dynamics/processor.hpp`: `processor`, the execution over a
  prepared plan and a workspace.

## Ownership, cancellation, allocation

`requirements(channels, groups)` gives the sizes of the five spans of a `workspace_view`; a
`workspace` is that storage where both counts are known, and a temporary one does not bind.
`bind` borrows the plan, the group map and the spans until `unbind`, another `bind` or the
end of the processor, which cannot be copied or moved; none may overlap another, and the
caller must not change them. An empty map is one group of all channels; each group needs a
channel. The calls are synchronous: nothing allocates or throws, and there is nothing to
cancel.

While a composition runs the processor (`contour`), only its queries and `set_controls`
are for others; processing, `reset` and `bind` are the composition's.

### Errors

Every failure is a value; a `fault` names the channel and the group. A refused `bind`
keeps the old binding and a running ramp. A failed `process` is sticky until `reset` or a
new `bind`, and leaves the frame as it was, though the states can have moved on. `reset`
clears the histories and puts both controls back to the plan's.

## Limits and frames

- One interleaved frame of doubles a call, in place; no lookahead. No coroutine frames.
- A frequency above 0 and below half the rate, a Q above 0; controls from 0 to 1; times
  above 0, and the body slower than the fast one; a floor of -600 to 0 dB, a threshold
  within 600 dB of 0, a knee and a range of up to 120 dB, a ratio of at least 1.
- 0 dB is a constant of 1, so a full-scale sine is at -3.01 dB. The floor stops the
  control, not the sound.
- A ramp takes `ceil(rate * control_seconds)` frames, from 1 to 2^32 - 1, and ends exactly
  on its target; asking for the same target again does not restart it.
- `bind` looks at each channel for each group; a frame costs channels plus groups.
- `same_configuration` compares settings, rate, controls at rest and groups, not
  histories. A range of 0 or a ratio of 1 passes the sound and keeps no history.
- IEEE rounding to nearest and gradual underflow are assumed.

## Known hazards

- **A gain that moves distorts.** The estimate ripples with a low note, and the gain with
  it: harmonics and intermodulation, the more the shorter the times.
- **A peak passes first.** The gain follows the sound, so the first instant is not
  reduced, and a blow that comes before the band has recovered is reduced with it.
- **Freezing has a price.** With `bypass_mode::freeze`, turning `amount` up again starts
  from an old history.
- **`reset` can click.** It clears the histories in the middle of a sound.

## Not supported

Boosting an attack, lookahead, changing the plan or the map while running, separating
instruments, antialiasing of the gain (strong folding at extreme settings near half the
sample rate is measured, an open gap), I/O, resampling, automatic loudness.

## Verification

`dynamics_test` covers rates and controls, storage and map failures, center gain,
stereo, onset relief, reset and the sticky faults; `dynamics_control_test` checks the
control path against an independent long-double oracle. The Contour WAV simulation adds a
long-double full-frame reference and allocation-watched cross-component runs. Per-test
evidence, the reports with the measurements, and the composition specs that hold this
library's mutations are in `tests/README.md`; those of its example `band_first` are in
`tests/mutations.json`.

## Benchmarks

`dynamics_bench` (active stereo): 281.6 ns a linked stereo frame (2026-12-16, i7-4810MQ,
linux-clang, under the measurement lock at a load of 0.99 to 1.14).
