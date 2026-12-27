# audio

Status: experimental (0.1.0). Decision 0247 items 1 to 5, 12, 13, 16, 17, 19, 23 to 25
and 27; decision 0264 items 1 to 6.

Names: target `vtr::audio`, include `<vtr/audio/...>`, namespace `vtr::audio`.

Effects for a sound that plays or for a whole recording: filters, a gain, a compressor, a
limiter, a held band and another sample rate by name, one after the other in a chain that
can be changed while it runs; a player that fades from one sound to the next; and how loud
a sound is. It is built on `filter-design`, `signal-filter`, `signal-envelope`,
`signal-resample`, `audio-dynamics`, `audio-meter` and `audio-sample`, whose names for
sounds and units it has too. It moves no samples to a loudspeaker, and files are `wav`'s.
[USAGE.md](USAGE.md) shows it in use.

- Effects are descriptions: `low_pass`, `high_pass`, `band_pass`, `notch`, `peak`,
  `low_shelf`, `high_shelf`, `gain`, `compressor`, `hold_back`; or a function or object of
  the program's; or one of another library, as `contour`'s `enhancer`.
- `duck` turns a sound down while another one is heard, which `process` is given beside
  it.
- `limiter`: nothing over a ceiling, by the samples and between them, for 1.8 ms of delay.
- `with_room`: the sound is turned down in front of an effect that makes it louder, for
  the worst that can come or for what the music really needs, in one of four ways or one
  of the program's own (decision 0264).
- `to_rate`: another sample rate, for a whole sound or for one that plays.
- `player`: sounds in memory of any sample rate, once or over and over, with fades of
  equal power, and up to four heard at once.
- `loudness_of` and `true_peak_of`: one number for a whole sound.
- The same sound gives the same samples in blocks of any size.
- What comes out is finite whatever comes in, and what was replaced is counted.
- Settings change without a click: gains and thresholds glide in 20 ms, a new filter runs
  unheard until it has settled and is then faded to.
- A form that comes from a file gives a value where an effect cannot be, with a sentence.

API:

- `vtr/audio/effects.hpp`: the effects.
- `vtr/audio/band.hpp`: `hold_back`, `holding`, `held_band`; and `config_of`, the same
  band for a cascade of `audio-dynamics`.
- `vtr/audio/chain.hpp`: `chain`, `chain_for`, `apply`, which includes the effects; and
  `described`, what another library's effect provides. A chain's `turned<held_band>()`
  says how far the band is down now, for a display.
- `vtr/audio/limiter.hpp`: `limiter`.
- `vtr/audio/room.hpp`: `with_room`; its ways `full`, `remembers`, `sinks`, `gives_way`
  and `chosen`, and the concept for one of your own; `room` and `with_less` of a filter,
  which an effect of another library has beside it; `needed_by` for a whole sound; and
  `room_left`, the room of now for a display.
- `vtr/audio/rate.hpp`: `to_rate`, and the chain that has one.
- `vtr/audio/player.hpp`: `player`, `playback`, `any_rate`, `same_rate`.
- `vtr/audio/loudness.hpp`: `loudness_of`, `true_peak_of`, and the meters of
  `audio-meter`.
- `vtr/audio/sections.hpp`: `changing_sections`, for an effect that is made of filters.
- `vtr/audio/error.hpp`: `error`, `refusal`, and their text, `describe`.

Examples: `examples/audio_voice.cpp` (a talk made better), `examples/audio_concert.cpp` (a
file of any length), `examples/audio_telephone.cpp` (a sound card's callback, and an
effect of the program's), `examples/audio_presets.cpp` (settings changed while it plays),
`examples/audio_tremolo.cpp` (an effect that is an object), `examples/audio_fade.cpp`
(from one sound to the next), `examples/audio_doorbell.cpp` (a player on a small chip),
`examples/audio_master.cpp` (a recording as loud as the others),
`examples/audio_evening.cpp` (more bass, and how much room it needs),
`examples/audio_call.cpp` (a live sound at another rate), `examples/audio_picture.cpp`
(the guide's picture).

Untrusted input: samples, and the form of a file; fuzzed by `audio_chain_fuzz`, `audio_rate_fuzz`, `audio_player_fuzz` and `audio_room_fuzz`.
Footprint gate: `audio_footprint`.

## Files

- `include/vtr/audio/effects.hpp`: the effects as descriptions, without a state.
- `include/vtr/audio/chain.hpp`: `chain` and what makes one, the program's own effects, and
  what runs for an effect (`running`).
- `include/vtr/audio/band.hpp`: one band held back where it is loud, and what runs for it.
- `include/vtr/audio/limiter.hpp`: the limiter, and what runs for it.
- `include/vtr/audio/room.hpp`: the room in front of an effect, and the ways to leave it.
- `include/vtr/audio/detail/running_room.hpp`: what runs for it.
- `include/vtr/audio/rate.hpp`: the change of the rate, and the chain around it.
- `include/vtr/audio/player.hpp`: `player`, its voices and their fades.
- `include/vtr/audio/loudness.hpp`: the loudness and the true peak of a whole sound.
- `include/vtr/audio/sections.hpp`: a row of filters that is changed without a click.
- `include/vtr/audio/error.hpp`: why an effect cannot be, and where it stands.
- `include/vtr/audio/detail/running.hpp`: what runs for the effects of `effects.hpp`.
- `include/vtr/audio/detail/words.hpp`: the sentence of a `refusal`.

## Ownership, cancellation, allocation

A chain holds everything it needs, the program's own effects included, and `sizeof` tells
how much: 568 bytes for a high-pass, a compressor and a gain in stereo on a 64-bit
machine. A `limiter` in stereo needs 10 KB with the sound that waits, a `to_rate` 4 KB. A
program with a `to_rate` or a player for any rate links a table of 60 KB,
`resampler_filter_table`. A chain keeps no view of a block, starts nothing and leaves
nothing in flight, so there is nothing to cancel. It belongs to one thread at a time.

A player copies no sound: each one stays where it is, unchanged, until it is no longer
heard (`playing()` is false, or the player is gone). A temporary sound does not compile. A
`player<2>` is 15 KB, most of it for sounds of another rate; a `player<2, same_rate>` is
440 bytes.

| | on the audio thread | allocates | throws | work |
|---|---|---|---|---|
| `process` | yes | no | no | a fixed amount for each frame; twice a filter's while it changes |
| `process(in, out)`, `end`, `needed` with a `to_rate` | yes | no | no | a fixed amount for each frame in and out |
| `set`, `set_strength` | yes | no | no | the design of one filter |
| `chain`'s constructor | before | no | `invalid_argument` | a design for each filter |
| `chain_for` | before | no | no, a value | the same |
| `apply` | no | only with a `to_rate`, the new samples | no, a value | the whole sound |
| `player`'s `fill` | yes | no | no | a fixed amount for each frame and sound heard, four at most; of a sound with a higher rate, as many of its frames as that is higher |
| `play`, `fade_to`, `stop` | yes | no | no | a fixed amount |
| `player`'s constructor | before | no | `invalid_argument` | a fixed amount |
| `loudness_of`, `true_peak_of` | no | no | no, a value | the whole sound; 26 KB of stack for the loudness |
| `needed_by` | no | no | no, a value | the whole sound |

No call takes a lock. The constructor, `chain_for` and `apply` also throw what moving or
copying the program's own effects throws.

### Errors

- The constructor takes only a form that the program wrote, so what is wrong is the
  program's: it throws `invalid_argument` with an `error`.
- `chain_for` and `apply` return a `refusal`, whose text names the effect, its pitch and
  the rate. `apply` has then changed nothing, `memory` included: not enough for the new
  samples.
- `set` returns an `error`, and the old setting goes on. So do `play` and `fade_to`, and
  what was heard goes on: `other_rate`, `other_channels`, `partial_frame`.
- `loudness_of` returns an `audio_meter::error`: too short or too quiet, a rate that the
  standard's filters cannot have, or channels that are not named.
- `process` and `fill` have no error: a sample that is no number becomes silence, one
  beyond `float` the largest there is, and it returns how many. A block that ends inside a
  frame panics.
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
- A compressor looks at the peak of the last 12.5 to 25 ms, so its release begins that
  much later. Its level is 0 dB for a sine that touches full scale, where `audio-dynamics`
  counts the same sine as -3 dB.
- `hold_back` counts its threshold as the compressor does, and converts. It never turns
  anything up. The levels of `holding::bass_notes()` and `hiss()` are proposals.
- `duck` listens as a compressor does. It is down by all of `.by` once the other sound is
  1.1 times that above the threshold, from 7.5 dB on.
- A `limiter` runs at 10,000 to 192,000 samples a second. By `true_peak` nothing is more
  than 0.01 dB above its ceiling, 0.03 dB at 10,000. A reader with 400 samples in place of
  32 found 0.06 dB for sounds that end at 20 kHz, and 1.3 dB for noise up to half of the
  rate. A new ceiling holds after 22 ms.
- `with_room` makes room at 1 dB a second, and starts anew after two seconds below -60 dB.
  The hour that `remembers` knows is six times ten minutes of sound. What is needed is
  heard in the samples, not between them. At a turn of a knob all of the sound is down by
  1.6 dB more for half a second. `gives_way` tells its effect of a weaker setting up to 25
  times a second. `room` of a filter is 120 dB at most.
- `to_rate`: from 1 to 4,000,000 samples a second, and at most 256 times or a 256th of the
  old rate. `signal-resample`'s README has what it does to a sound. Between the effects
  before it and those after it the samples are `float`.
- A player plays its own number of channels only; a mono sound goes to every loudspeaker.
  The rates are those of `to_rate`, or with `same_rate` its own alone. A fade takes from
  10 ms to an hour. A fifth sound waits, and the last wish wins. A sound that does not
  begin under -40 dB comes in 10 ms.
- Only a `limiter` adds a delay: 16 frames and 1.5 ms, 88 frames at 48,000. `delay()` says
  it, `apply` takes it out again, and `set_strength` mixes with a sound that is as late. A
  chain with a `to_rate` reads ahead by `window_seconds()` and shifts nothing. A state
  below 1e-60 is set to 0, at every 64th frame of the sound.
- No coroutine frames.

## Known hazards

- **Your own effects run on the audio thread.** The library checks that they are
  `noexcept` and makes finite what they return. It cannot see a lock, an allocation or a
  long loop.
- **A chain that is louder than full scale.** Nothing is cut at 1, since floats can hold
  more. The step to 16 bits cuts it.
- **A chain is a type.** Each combination of effects compiles its own code; a table of
  presets is a table of settings and not of chains.
- **A compressor with a time of 0 follows the wave.** With no attack or no release, the
  gain moves within a wave of the bass, and that is heard as distortion.
- **A limiter holds only what comes before it.** An effect behind it, or a strength below
  1, can go over the ceiling again.
- **A way that learns is late.** It knows a loud beat after it was there. A loud song
  after an hour of quiet ones goes over full scale by some decibels for as many seconds,
  and the limiter is at work that long. `full{}` has room for every steady tone up to full
  scale; one that begins at once, or a sound made for the purpose, can be a little over.
- **The default player links 60 KB.** `player<2, same_rate>` does not.
- **A fade between two like sounds gets louder.** Equal power is for sounds that have
  nothing to do with each other. Two that are the same wave are 3 dB louder half way.

## Not supported

- Echo, reverberation and a change of the pitch.
- `duck` and `to_rate` in one chain, and a strength for a chain with a `to_rate`: neither
  compiles.
- Effects that are chosen at run time: a chain's effects are its type.
- Playing and recording.

## Verification

- `audio_effects_test`: every filter on tones, each way it falls off, the compressor's
  curve and times, and the edges of each setting.
- `audio_chain_test`: the same bits in pieces of any size, samples that are no numbers,
  refusals, and that nothing on the audio thread allocates.
- `audio_change_test`: a changed filter against one that always ran, wishes that wait, and
  steps against the sound's own.
- `audio_band_test`: how far a tone goes down, against the settings' own arithmetic, and
  what `turned` says of it.
- `audio_duck_test`: how far and how fast the music goes down, for which other sounds.
- `audio_player_test`: every place of a fade, presses during one, and what is refused.
- `audio_limiter_test`: nothing over the ceiling at five rates, and nothing else changed.
- `audio_rate_test`, `audio_player_rate_test`: another rate in a chain and in a player.
- `audio_room_test`: what each way leaves and when that changes, on tones that need a
  known room; that none gets louder while something plays; and `full` bit for bit a gain.
- `audio_refused_0` to `audio_refused_15`: what must not compile, and the sentence for it.
- `audio_loudness_test`: a sound turned to a loudness has it.
- `audio_chain_fuzz`, `audio_rate_fuzz`, `audio_player_fuzz`: any form, settings, presses
  and bits; what comes out is finite, and the same when the sound came in other pieces.
- `audio_room_fuzz`: any turns and ways; no sample gets more gain than the one before it
  but after a turn or a pause.

The mutation spec is `tests/mutations.json`; `tests/README.md` has the evidence per test.

## Benchmarks

`benchmarks/audio_bench.cpp` (`audio_bench`): a voice's chain and a change of filter, on
music, silence, a tail that dies away and samples that are no numbers; a limiter; a
player. For 10 ms of stereo at 48,000: the time on an AMD Ryzen 9 5950X under WSL2
(2026-12-25, linux-clang, `tools/bench/collect.py --runs 5`, under the measurement lock,
1-minute load 0.94 to 0.99), and the instructions (`tools/perf/insn.py`, linux-clang,
x86-64, 2026-12-24):

| 10 ms of stereo | µs | instructions |
|---|---|---|
| a high-pass | 3.4 | |
| a high-pass, a peak, a compressor and a gain | 7.9 | 115,816 |
| the same four on silence | 7.8 | |
| the same four on a sound that dies away | 8.0 | |
| the same four on samples that are no numbers | 8.1 | |
| the same four while a filter is changed | 17.8 | |
| a gain and a limiter that has work | 52.3 | 756,909 |
| a player, one sound of its own rate | 3.2 | 73,173 |
| a player, one sound at 44,100 | 71.3 | 1,048,880 |

The dearest of them, a sound at another rate, takes 0.7% of the 10 ms.
