# audio-meter

Status: experimental (0.1.0).

Names: target `vtr::audio-meter`, include `<vtr/audio_meter/...>`, namespace
`vtr::audio_meter`.

Measures float32 sound as it goes by: for each channel the sample peak, the mean (the
offset), the RMS level, and how many samples there were and how many above full scale. It
changes nothing in the sound, and it does not measure loudness as broadcasters define it.
[USAGE.md](USAGE.md) shows it in use.

- One interleaved frame a call, taken by all channels or by none; an error is not sticky.
- A reading at any time, of everything since `bind` or the last `reset`.
- Compensated binary64 sums, so that hours of sound add up; no finite sample overflows.

API: `vtr/audio_meter/meter.hpp` (`requirements`, `channel_state`, `processor`, `reading`,
`valid`, `error`, `fault`).

Examples: `examples/meter_first.cpp` (a bad recording measured),
`examples/meter_bars.cpp` (a level meter in the terminal), `examples/meter_match.cpp`
(recordings made equally loud), `examples/meter_refused.cpp` (a frame that is refused),
`examples/meter_picture.cpp` (the guide's picture).

Untrusted input: none.
Footprint gate: `audio-meter_footprint`.

## Ownership, cancellation, allocation

The caller owns one `channel_state` for each channel; a bound processor borrows them until
`unbind`, a new `bind` or its destruction, and only it may change them meanwhile. No sound
is kept. The calls are synchronous: nothing allocates or throws, and there is nothing to
cancel.

### Errors

Every failure is a value: an `error`, and from `process` a `fault` that names the channel
too. A refused frame leaves every channel as it was, and a refused `bind` the old binding.

## Limits and frames

- Counts are 64 bits wide; the frame after 2^64 - 1 is refused. No coroutine frames.
- The states are checked before each frame.
- The error of the RMS level, relative, and of the offset, relative to the peak, are
  tested to 2e-12 against long double.

## Known hazards

- **A peak between samples is missed.** The sound that a converter makes of the samples
  can go higher than any of them.
- **RMS is not loudness.** It weighs all pitches alike; two sounds of one level need not
  sound equally loud.
- **A forged state can pass.** The check finds states that no sound could give, not ones
  that another program wrote with care.

## Not supported

Loudness weighting, BS.1770 conformance, true-peak interpolation, limiting,
automatic gain, integer samples (`audio-sample` decodes them), blocks of several frames in
one call.

## Verification

`audio_meter_test` checks against long-double references across float32 extremes,
cancellation, stereo counts, bad-channel rejection, corrupted state, aliasing, counter
exhaustion, reset and a failed rebind. Per-test evidence, the gates, and the composition
spec that holds this library's mutations are in `tests/README.md`.

## Benchmarks

`audio_meter_bench`: 46.2 ns a stereo float32 frame (2026-12-16, i7-4810MQ, linux-clang,
under the measurement lock at a load of 0.99 to 1.14).
