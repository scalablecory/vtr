# audio-effect

Status: experimental (0.1.0). Decision 0254.

Names: target `vtr::audio-effect`, include `<vtr/audio_effect/...>`, namespace
`vtr::audio_effect`.

An audio effect with knobs, as a program or a system uses one: a struct whose fields are the
knobs and whose `effects()` gives the parts of an `audio::chain`. One thread plays it, and
another turns the knobs meanwhile. This half knows no operating system;
[`audio-effect-windows`](../../../hal/windows/audio-effect-windows/README.md) makes a DLL
for Windows' audio engine of the same struct. [USAGE.md](USAGE.md) shows it in use.

- `running<Effect>` plays and is turned. The audio thread waits for nothing and allocates
  nothing; the newest setting wins, and it never sees half of one.
- Every effect has a strength from 0 to 1 and an on and off beside its own knobs. Off keeps
  the strength.
- A knob stands between its stops, whatever number it is given, and a number that is none
  leaves it alone. One that chooses among names (`choice`, over an enumeration) stays when
  the number is none of its places.
- `room()` tells any thread how far the sound is turned down for an effect that leaves room
  by itself (`audio::with_room`), and what the last hour needed. The program keeps that
  number and gives it to the next `running`. An effect without such a part has none of it.
- A sound that the effect cannot take passes through unchanged, and `refused()` says why.
- Silence that goes in brings out the tail, and is reported as silence once that is over.
- A sample beyond 64 (`running::loudest`, 36 dB over full scale), and one that is no number,
  goes into the chain as silence: a single one of 1e30 would ring in a filter for seconds.
  Every other sample goes in bit for bit.
- A knob that would turn without being heard, two knobs of one name and a UUID that is none
  do not compile, each with a sentence that says so.

API: `vtr/audio_effect/effect.hpp` (all of it, and `VTR_AUDIO_EFFECT`),
`vtr/audio_effect/knobs.hpp` (`about`, `knob`, `knobs`, `choice`, `positions`),
`vtr/audio_effect/running.hpp` (`running`, `room_now`), `vtr/audio_effect/wave_format.hpp`
(`wave_format`, `read_wave_format`, `float32_format`). For a library that brings effects into
a system: `vtr/audio_effect/host.hpp` (`host::table`, `host::the_effect`).

Examples: `examples/audio_effect_first.cpp` (a recording made warmer),
`examples/audio_effect_turn.cpp` (one thread plays, another turns),
`examples/audio_effect_by_name.cpp` (knobs by their names).

Untrusted input: `audio_effect_fuzz` (the bytes of a WAVEFORMATEX, stored settings of any
value, and samples of any value)
Footprint gate: `audio-effect_footprint`

## Files

- `include/vtr/audio_effect/knobs.hpp`: what an effect says of itself.
- `include/vtr/audio_effect/running.hpp`: an effect at work.
- `include/vtr/audio_effect/wave_format.hpp`: how Windows describes a sound, as bytes.
- `include/vtr/audio_effect/effect.hpp`: `knobs.hpp` and `running.hpp`, and the macro that
  makes an effect the one of its DLL.
- `include/vtr/audio_effect/detail/newest.hpp`: the three slots between the two threads.
- `include/vtr/audio_effect/host.hpp`: an effect as a library for one system sees it.
- `include/vtr/audio_effect/detail/id.hpp`: the UUID.

## Ownership, cancellation, allocation

A `running` holds the chain with room for 8 channels and three copies of the settings, and
is neither copied nor moved. It must not go while a thread is in `process` or `turn`.
`process` belongs to one thread, and `turn` to another one; several that turn take turns by
a lock of their own. When a knob moves, `turn` makes a chain on the heap to ask whether the
new setting is possible, and drops it. Strength, on and off alone need none. Nothing else
allocates.

### Errors

- The constructor throws what `effects()` throws. A sound that the effect cannot take is a
  value, `refused()`.
- `turn` returns why the chain cannot have a setting. It throws `std::bad_alloc` and what
  `effects()` throws. In each case nothing has changed.
- `process` is `noexcept`. `read_wave_format` returns nothing for bytes that describe no
  sound.

## Limits and frames

Up to 8 channels, and the rates that the effect's parts take (`audio`'s README). A structure
of a format may name 16383 channels. No coroutines.

## Known hazards

- **What is stored counts the knobs.** The settings of an effect that is in use are known
  by the knob's place in the list. So a new knob goes to the end, and none is taken away.
  If the knobs become others, or mean something else, `retired_knobs` says how many there
  were in all versions before: old settings are then ignored.
- **A refused effect stays refused.** A `running` that began with a sound or a setting that
  the chain cannot have passes everything on, also after its knobs have been turned back.
  Make a new one.
- **Nothing limits the output.** An effect that makes a loud sound louder gives samples
  beyond 1. End the chain with `audio::limiter` where nobody else does it.

## Not supported

- More than 8 channels, another rate at the output than at the input.
- Knobs that are neither a number, a switch nor a choice among names, such as a text.
- An effect of one's own with numbers inside beside knobs, unless it is a description
  (`vtr/audio/chain.hpp`, `described`).

## Verification

- `audio_effect_knobs_test` (6 cases): the list, the places, the stops, a choice, the UUID,
  and the table through which a system's half reaches the effect.
- `audio_effect_running_test` (15 cases): bit-equal to the chain at every block size;
  strength, off and on; the delay; silence and tails; samples that are no sound; refusals;
  effects that throw; the room of now, and what one sound needed for the next.
- `audio_effect_threads_test` (4 cases): the slots, an effect with two threads, and its room
  read by another thread, under ThreadSanitizer too.
- `audio_effect_wave_format_test` (5 cases): both structures, and those that are wrong.
- `audio_effect_refused_0` to `_8`: what must not compile, by its sentence.
- `audio_effect_fuzz`: 72,716 runs in 60 s without a finding (2026-12-26).
- Mutations: `tests/mutations.json`.

## Benchmarks

`audio_effect_bench`, a high-pass and a gain on 10 ms of stereo at 48 kHz: 2026-12-25, AMD
Ryzen 9 5950X under WSL2, linux-gcc (GCC 14, optimized), not pinned, under the measurement
lock at a 1-minute load of 0.98, `tools/bench/collect.py --runs 5`:

| 10 ms of sound | µs |
|---|---|
| the chain alone | 8.59 |
| an effect | 8.83 |
| an effect, silence | 9.47 |
| a turn of a knob, and the block after it | 10.42 |

So the effect adds 0.23 µs to its chain, and both take less than a thousandth of the time
that the sound lasts.
