# audio-process

Status: experimental (0.1.0).

Names: target `vtr::audio-process`, include `<vtr/audio_process/...>`, namespace
`vtr::audio_process`.

Runs a row of `signal-filter` sections over interleaved float32 sound, for any number of
channels, with a dry/wet strength, an output gain and, if you choose one, an effect stage
of your own behind the filters. It designs no filter and reads no file or device.
[USAGE.md](USAGE.md) shows it in use.

- Blocks of any size: one frame in and one out are enough, there is no lookahead, and the
  result does not depend on the cuts.
- `process` tells the frames consumed and produced and why it stopped: input used up,
  output full, the budget spent, or a failure.
- In place, or from one span to another; a partial overlap is refused.
- `basic_cascade<Stage>`: a stage chosen at compile time, called with a frame of doubles
  after the sections. Without one there is no field and no work for it.
- `serial_stage<Stage, N>`: several stages of one type in a row.
- `basic_cascade<Stage, double>`: double output, for a caller that mixes before its own
  conversion (`audio-transition`).
- A stage with a type `fault_detail` carries its own errors out, by value.

API: `vtr/audio_process/cascade.hpp` (`requirements`, `workspace`, `workspace_view`,
`basic_cascade`, `cascade`, `no_stage`, `basic_progress`, `reason`, `phase`, `error`,
`fault`, `binding_fault`; the stage protocol is in its comments),
`vtr/audio_process/serial.hpp` (`serial_stage`).

Examples: `examples/process_first.cpp` (a guitar through a telephone, as a WAV),
`examples/process_live.cpp` (blocks of two sizes, in stereo), `examples/process_fuzz.cpp`
(a stage of one's own), `examples/process_refused.cpp` (a failure in the middle of a
sound), `examples/process_picture.cpp` (the guide's picture).

Untrusted input: none.
Footprint gate: `audio-process_footprint`.

## Ownership, cancellation, allocation

The caller owns the coefficients, a `section_state` for each section and channel, a double
for each channel (a `workspace<Sections, Channels>` is both, where the counts are known; a
temporary one does not bind), and what a stage borrows; `bind` borrows them until `unbind`, another
`bind` or the end of the cascade. None may overlap another. Sound is not kept beyond the
call. The calls are synchronous: nothing allocates or throws, and there is nothing to
cancel.

### Errors

Every failure is a value. A refused `bind` leaves the old binding as it was. A failed
`process` is sticky: each later call returns the same fault, until `reset` (which clears
the states, and the stage) or a new `bind`. No part of the failed frame is written, though
the states can have moved on; a frame with a sample that is not finite is not consumed,
one whose arithmetic fails is.

## Limits and frames

- Strength from 0 to 1, gain from 0. At strength 0 the sections and the stage do not run.
- The number of sections and channels is bounded by the caller's memory. No coroutine
  frames.
- IEEE rounding to nearest and gradual underflow are assumed.

## Known hazards

- **A louder sound can exceed full scale.** The output is a float and nothing limits it to
  1; leave headroom, or limit it later.
- **`bind` starts from silence.** The states are cleared, so binding in the middle of a
  sound can click; `audio-transition` fades instead.
- **Settings do not move.** Strength, gain and coefficients are read as they were at
  `bind`; changing the borrowed coefficients meanwhile is outside the contract.

## Not supported

Knobs that move while it runs, equal delays between banks, scheduling a graph, resampling,
device and file I/O, automatic loudness.

## Verification

`audio_process_test` (ten cases) covers the static and optional-stage paths, an
independent gain reference, partition invariance, frame-atomic failure, bypass, alias
rejection, caller canaries and the pay-for-use layout assertions;
`contour_dynamics_test` covers the serial-stage composition and its typed faults.
Per-test evidence, the reports and the composition specs that hold this library's
mutations are in `tests/README.md`.

## Benchmarks

`audio_process_bench`: 61.5 ns an operation (2026-12-16, i7-4810MQ, linux-clang, under the
measurement lock at a load of 0.99 to 1.14).
