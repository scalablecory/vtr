# audio

Status: experimental (0.1.0). Decision 0247 items 1 to 5, 12, 13, 16, 17 and 19.

Names: target `vtr::audio`, include `<vtr/audio/...>`, namespace `vtr::audio`.

Effects for a sound that plays or for a whole recording: filters, a gain, a compressor and
a held band by name, one after the other in a chain that can be changed while it runs; a
player that fades from one sound to the next; and how loud a sound is. It is built on
`filter-design`, `signal-filter`, `audio-dynamics`, `audio-meter` and `audio-sample`, whose
names for sounds and units it has too. It moves no samples to a loudspeaker, and files are
`wav`'s. [USAGE.md](USAGE.md) shows it in use.

- Effects are descriptions: `low_pass`, `high_pass`, `band_pass`, `notch`, `peak`,
  `low_shelf`, `high_shelf`, `gain`, `compressor`, `hold_back`; or a function or object of
  the program's; or one of another library, as `contour`'s `enhancer`.
- `duck` turns a sound down while another one is heard, which `process` is given beside it.
- `player`: sounds in memory once or over and over, with fades of equal power, and up to
  four heard at once.
- `loudness_of` and `true_peak_of`: one number for a whole sound.
- The same sound gives the same samples in blocks of any size.
- What comes out is finite whatever comes in, and what was replaced is counted.
- Settings change without a click: gains and thresholds glide in 20 ms, a new filter runs
  unheard until it has settled and is then faded to.
- A form that comes from a file gives a value where an effect cannot be, with a sentence.

API:

- `vtr/audio/effects.hpp`: the effects.
- `vtr/audio/band.hpp`: `hold_back`, `holding`, `held_band`.
- `vtr/audio/chain.hpp`: `chain`, `chain_for`, `apply`, which includes the effects; and
  `described`, what another library's effect provides.
- `vtr/audio/player.hpp`: `player`, `playback`.
- `vtr/audio/loudness.hpp`: `loudness_of`, `true_peak_of`, and the meters of `audio-meter`.
- `vtr/audio/sections.hpp`: `changing_sections`, for an effect that is made of filters.
- `vtr/audio/error.hpp`: `error`, `refusal`, and their text, `describe`.

Examples: `examples/audio_voice.cpp` (a talk made better), `examples/audio_concert.cpp` (a
file of any length), `examples/audio_telephone.cpp` (a sound card's callback, and an effect
of the program's), `examples/audio_presets.cpp` (settings changed while it plays),
`examples/audio_tremolo.cpp` (an effect that is an object), `examples/audio_fade.cpp` (from
one sound to the next), `examples/audio_picture.cpp` (the guide's picture).

Untrusted input: samples, and the form of a file; fuzzed by `audio_chain_fuzz` and `audio_player_fuzz`.
Footprint gate: `audio_footprint`.

## Files

- `include/vtr/audio/effects.hpp`: the effects as descriptions, without a state.
- `include/vtr/audio/chain.hpp`: `chain` and what makes one, and the program's own effects.
- `include/vtr/audio/band.hpp`: one band held back where it is loud, and what runs for it.
- `include/vtr/audio/player.hpp`: `player`, its voices and their fades.
- `include/vtr/audio/loudness.hpp`: the loudness and the true peak of a whole sound.
- `include/vtr/audio/sections.hpp`: a row of filters that is changed without a click.
- `include/vtr/audio/error.hpp`: why an effect cannot be, and where it stands.
- `include/vtr/audio/detail/running.hpp`: what runs for the effects of `effects.hpp`.
- `include/vtr/audio/detail/words.hpp`: the sentence of a `refusal`.

## Ownership, cancellation, allocation

A chain holds everything it needs, the program's own effects included, and `sizeof` tells
how much: 568 bytes for a high-pass, a compressor and a gain in stereo on a 64-bit machine.
It keeps no view of a block, starts nothing and leaves nothing in flight, so there is
nothing to cancel. It belongs to one thread at a time.

A player copies no sound: each one stays where it is, unchanged, until it is no longer heard
(`playing()` is false, or the player is gone). A temporary sound does not compile.

| | on the audio thread | allocates | throws | work |
|---|---|---|---|---|
| `process` | yes | no | no | a fixed amount for each frame; twice a filter's while it changes |
| `set`, `set_strength` | yes | no | no | the design of one filter |
| `chain`'s constructor | before | no | `invalid_argument` | a design for each filter |
| `chain_for` | before | no | no, a value | the same |
| `apply` | no | no | no, a value | the whole sound |
| `player`'s `fill` | yes | no | no | a fixed amount for each frame and sound heard, four at most |
| `play`, `fade_to`, `stop` | yes | no | no | a fixed amount |
| `player`'s constructor | before | no | `invalid_argument` | a fixed amount |
| `loudness_of`, `true_peak_of` | no | no | no, a value | the whole sound; 26 KB of stack for the loudness |

No call takes a lock. The constructor, `chain_for` and `apply` also throw what moving or
copying the program's own effects throws.

### Errors

- The constructor takes only a form that the program wrote, so what is wrong is the
  program's: it throws `invalid_argument` with an `error`.
- `chain_for` and `apply` return a `refusal`, whose text names the effect, its pitch and the
  rate. `apply` has then changed nothing.
- `set` returns an `error`, and the old setting goes on. So do `play` and `fade_to`, and
  what was heard goes on: `other_rate`, `other_channels`, `partial_frame`.
- `loudness_of` returns an `audio_meter::error`: too short or too quiet, a rate that the
  standard's filters cannot have, or channels that are not named.
- `process` and `fill` have no error: a sample that is no number becomes silence, one beyond `float` the
  largest there is, and it returns how many. A block that ends inside a frame panics.
- An effect of the program's that is not `noexcept` does not compile.

## Limits and frames

- A rate from 1 to 10,000,000; as many channels as the chain has room for, 8 with
  `chain_for`; at most 32 effects. `process` takes at most 64 frames at a time on the
  stack, 8 bytes for each sample.
- A filter's pitch is below half of the rate, its q above 0 and at most 1000, its gain
  within 120 dB. A compressor's ratio is at least 1, its times at most a minute.
- A changed filter is heard after seven of its time constants, 10 s at most, and a fade of
  20 ms: 36 ms for a high-pass at 100 Hz. A wish that comes meanwhile waits, and the last
  one wins. It then differs from a filter that always ran by less than a thousandth of the
  sound's peak.
- A compressor looks at the peak of the last 12.5 to 25 ms, so its release begins that much
  later. Its level is 0 dB for a sine that touches full scale, where `audio-dynamics` counts
  the same sine as -3 dB.
- `hold_back` counts its threshold as the compressor does, and converts. It never turns
  anything up. The levels of `holding::bass_notes()` and `hiss()` are proposals.
- `duck` listens as a compressor does. It is down by all of `.by` once the other sound is
  1.1 times that above the threshold, from 7.5 dB on.
- A player plays its own rate and number of channels only; a mono sound goes to every
  loudspeaker. A fade takes from 10 ms to an hour. A fifth sound waits, and the last wish
  wins. A sound that does not begin under -40 dB comes in 10 ms.
- No delay is added. A state below 1e-60 is set to 0, at every 64th frame of the sound.
- No coroutine frames.

## Known hazards

- **Your own effects run on the audio thread.** The library checks that they are `noexcept`
  and makes finite what they return. It cannot see a lock, an allocation or a long loop.
- **A chain that is louder than full scale.** Nothing is cut at 1, since floats can hold
  more. The step to 16 bits cuts it.
- **A chain is a type.** Each combination of effects compiles its own code; a table of
  presets is a table of settings and not of chains.
- **A compressor with a time of 0 follows the wave.** With no attack or no release, the gain
  moves within a wave of the bass, and that is heard as distortion.
- **A fade between two like sounds gets louder.** Equal power is for sounds that have nothing
  to do with each other. Two that are the same wave are 3 dB louder half way.

## Not supported

- A limiter that turns down only the peaks. `true_peak_of` says how far a whole sound can be
  turned up.
- Echo, reverberation and a change of the sample rate or of the pitch.
- Effects that are chosen at run time: a chain's effects are its type.
- Playing and recording.

## Verification

- `audio_effects_test`: every filter on tones, each way it falls off, the compressor's
  curve and times, and the edges of each setting.
- `audio_chain_test`: the same bits in pieces of any size, samples that are no numbers,
  refusals, and that nothing on the audio thread allocates.
- `audio_change_test`: a changed filter against one that always ran, wishes that wait, and
  steps against the sound's own.
- `audio_band_test`: how far a tone goes down, against the settings' own arithmetic.
- `audio_duck_test`: how far and how fast the music goes down, for which other sounds.
- `audio_player_test`: every place of a fade, presses during one, and what is refused.
- `audio_loudness_test`: a sound turned to a loudness has it.
- `audio_chain_fuzz`, `audio_player_fuzz`: any form, settings, presses and bits; what comes
  out is finite, and the same when the sound came in other pieces.

The mutation spec is `tests/mutations.json`; `tests/README.md` has the evidence per test.

## Benchmarks

`benchmarks/audio_bench.cpp` (`audio_bench`): a voice's chain and a change of filter, on
music, silence, a tail that dies away and samples that are no numbers. No numbers recorded
yet: the first baseline needs a quiet machine.
