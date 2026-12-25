# audio-dynamics: hold the boom, keep the bass

One note of the bass shakes the room, and the next is hardly there. Turn the bass down,
and it is gone from the whole song. This library listens to one band of the sound, and
turns that band down only while it is too loud. The rest passes, and so does the first
blow of a drum, if you like.

![A bass line in which two notes boom, the same line with those two held back, and how far
the band was turned down](examples/band_picture.svg)

## A first program

The note that booms, held back in a chain of [`audio`](../audio/USAGE.md), as a sound card
would call it.

<!-- example: examples/band_first.cpp -->
```cpp
// Holds back the one note that a room makes too loud, in stereo.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <vtr/audio/band.hpp>
#include <vtr/audio/chain.hpp>

namespace audio = vtr::audio;
using namespace vtr::audio::literals;

int main() {
  // The D of the bass, 73 Hz: of what is louder than -24 dB, a tenth stays.
  audio::chain room{audio::stereo(48000),
                    audio::hold_back(73_Hz, {.q = 1.5, .threshold = -24_dB, .ratio = 10})};
  std::array<float, 2 * 480> block;
  double loudest = 0;
  for (int n = 0; n < 200; ++n) {
    for (std::size_t i = 0; i < block.size(); ++i)
      block[i] = float(0.6 * std::sin(6.2832 * 73 * double(n * 480 + i / 2) / 48000));
    room.process(block);
    if (n > 100)
      for (const float sample : block)
        loudest = std::max(loudest, std::fabs(double{sample}));
  }
  std::printf("0.60 before, %.2f after\n", loudest);
}
```

<!-- output: examples/band_first.out -->
```text
0.60 before, 0.08 after
```

`q` says how narrow the band is: at 1.5 it is about an octave wide. From the threshold on, `ratio` says how little is left: of each 10 dB more, one. A
`hold_back` is an effect like the others of `audio`: any number of them stand in one chain,
`set` turns them while the sound plays, a broken sample stops nothing, and nothing
allocates or waits. What you do not set is made for a whole mix: 4 to 1, and never more
than 24 dB down. Both loudspeakers are turned down alike, so the stereo picture does not
lean.

Two kinds of trouble have a name, with numbers to begin with. `audio::holding::hiss()`, at
6 kHz, takes the hiss out of an "s"; `audio::holding::bass_notes()` catches single notes of a
bass line. Listen, and change what you like.

Link `vtr::audio`, which brings this library with it. (`examples/band_picture.cpp` draws
the picture.)

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Take the band by itself

A program that has no chain, or that works one frame at a time, takes the band from this
library. Here is the bass line of the picture. `dynamics` is short for
`vtr::audio_dynamics`, and `rate` for the samples a second:

<!-- example: examples/band_notes.cpp#band -->
```cpp
auto settings = dynamics::config::bass_notes(73); // the D
settings.curve.threshold_db = -24;                // from here on, ten decibels become one
const auto plan = dynamics::prepare(rate, settings);
if (!plan)
  return 1;

dynamics::workspace<1> memory; // what it works with, for one channel
dynamics::processor band;
if (!band.bind(*plan, {.channels = 1}, memory))
  return 1;
```

Note by note:

<!-- output: examples/band_notes.out -->
```text
A -24.1 dB, now -24.4 dB
D -12.1 dB, now -19.0 dB
E -24.1 dB, now -25.8 dB
G -24.1 dB, now -24.3 dB
D -12.1 dB, now -19.1 dB
A -24.1 dB, now -25.0 dB
G -24.1 dB, now -24.3 dB
E -24.1 dB, now -24.1 dB
```

The two notes that stood out by 12 dB stand out by 5. The E beside them, close in pitch,
loses 2 dB, the others less than 1.

`bass_notes` fills in a `config` that catches single notes, and `hiss` one for the "s" of a
voice. Each field can be changed after that. `curve` says how much to turn down: above
-24 dB, each 10 dB more come out as 1 more, and it is never more than 18 dB in all.
([`gain-curve`](../gain-curve/USAGE.md) draws such curves.) Four times say how fast the band
notices, first a note (`fast_seconds`) and then how loud it stays (`body_seconds`), how fast
it turns down (`engage_seconds`) and how fast it lets go (`recover_seconds`). A `config`
without a name has slower ones, made for a whole mix, and its `amount` is 0 until you set it:
then nothing changes.

The threshold is a power in the band here: a sine as loud as full scale, in the middle of
the band, is at -3 dB. In a chain the same sine is at 0 dB, and `hold_back` converts.

`workspace<1>` is all that the band works with, for one channel; the band only refers to it
and to the plan, so both must live as long as it does. (For a number of channels that is
known only when the program runs, `requirements` says how large five arrays of your own must
be.) `process` takes one frame, a `double` for each channel, and changes it in place. It
costs 0.28 microseconds in stereo ([measured](README.md#benchmarks) on a 2.8 GHz Haswell
processor).

## Keep the punch of a drum

The blow of a drum is what you want to hear, the boom after it is not. `punch_preserve`
gives back a part of what was taken, from 0 to 1, for as long as the sound rises. It and
`amount` are knobs: turn them while the sound plays, and they glide there in 10
milliseconds. Set both each time: left out, `punch_preserve` is 0.75, and so is the
`punch` of a chain's `hold_back`. `play` runs two seconds of drum through the band and
measures the last blow.

<!-- example: examples/band_punch.cpp#controls -->
```cpp
if (!play("as it is"))
  return 1;
if (!band.set_controls({.amount = 1, .punch_preserve = 0}) || !play("held back"))
  return 1;
if (!band.set_controls({.amount = 1, .punch_preserve = 1}) || !play("with punch"))
  return 1;
```

<!-- output: examples/band_punch.out -->
```text
             the blow   the boom
as it is      -9.2 dB   -23.3 dB
held back    -13.8 dB   -36.7 dB
with punch   -10.6 dB   -30.9 dB
```

Held back alone, the drum loses its blow with its boom. With punch it has most of the blow
again, and the boom is still 7.6 dB down. For that, the band has to notice a blow sooner
than it does by itself: this one has `fast_seconds = 0.01`, `onset_db = 1` and
`onset_width_db = 3`. A blow that comes before the band has let go of the one before it
starts turned down. There is nothing here to make a blow *louder* than it was.

## Turn the music down under a voice

One sound can also control another. `duck` is an effect of [`audio`](../audio/USAGE.md) that
listens to a second sound, which `process` gets beside the first. `mix` is given 10 ms of
both, the music in stereo and the voice from one microphone, and leaves in `block` what the
loudspeakers get:

<!-- example: examples/band_duck.cpp#duck -->
```cpp
audio::chain music{audio::stereo(48000), audio::duck{.by = 12_dB}};
const auto mix = [&](std::array<float, 960>& block, const std::array<float, 480>& voice) {
  music.process(block, voice); // the music, and what it makes room for
  for (std::size_t i = 0; i < block.size(); ++i)
    block[i] += voice[i / 2];
};
```

Someone speaks from second 1 to second 3:

<!-- output: examples/band_duck.out -->
```text
0.25 s  music  -0.0 dB
0.75 s  music  -0.0 dB
1.25 s  music -11.9 dB  voice
1.75 s  music -12.0 dB  voice
2.25 s  music -12.0 dB  voice
2.75 s  music -12.0 dB  voice
3.25 s  music  -6.5 dB
3.75 s  music  -1.9 dB
4.25 s  music  -0.5 dB
4.75 s  music  -0.2 dB
5.25 s  music  -0.0 dB
5.75 s  music  -0.0 dB
```

`by` is how much less music there is once the voice is well above the `threshold`, -40 dB
unless you say another. `attack` and `release` are how fast it goes, 50 and 400 ms. The voice
itself stays as it is. It and the music share the output here: leave room for both.

For anything else that should follow a level, a light or a fan, `controller` in
`<vtr/audio_dynamics/control.hpp>` is the part that decides, without a filter: it takes the
power of what it listens to, once for each frame, and has a `gain_db`.

## When it goes wrong

In a chain, a setting that cannot be is refused with a sentence, as `audio`'s guide shows,
and a broken sample is silence. The band by itself is stricter: `prepare` refuses settings,
`bind` memory that is too short or that overlaps, and `process` a frame. A refused frame is
as it was, and the band stops there: each later frame gets the same answer until `reset`,
which also forgets the sound before it and puts the two knobs back to the settings.
`describe` has the reason in words.

<!-- example: examples/band_refused.cpp#settings -->
```cpp
dynamics::config settings;
settings.amount = 50; // percent? no: 0 to 1
if (const auto plan = dynamics::prepare(48000, settings); !plan)
  std::printf("amount 50: %s\n", describe(plan.error()));
settings.amount = 0.5;
settings.frequency_hz = 5000;
if (const auto plan = dynamics::prepare(8000, settings); !plan)
  std::printf("5 kHz at 8000 samples a second: %s\n", describe(plan.error()));
```

<!-- example: examples/band_refused.cpp#frames -->
```cpp
for (std::array<double, 2> frame : {std::array{0.1, 0.2}, {0.1, NAN}, {0.3, 0.4}})
  if (const auto done = band.process(frame); !done) {
    std::printf("channel %zu: %s\n", done.error().channel, describe(done.error().code));
    band.reset(); // else each later frame is refused too
  }
```

<!-- output: examples/band_refused.out -->
```text
amount 50: a setting is out of its range
5 kHz at 8000 samples a second: no such band at this sample rate
channel 1: a sample is infinite, or not a number
```

This is no protection for a loudspeaker: a peak can pass before the band has turned down.

## Testing your program

Send a steady tone in the middle of the band, long enough for the gain to settle, and work
out what the threshold and the ratio leave of it: the first program's 0.6 is 19.6 dB above
-24 dB, and a tenth of that is left. A tone three octaves away should come out almost as it
went in. With the band by itself, `memory.controls[0].gain_db` says how far it is down.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

What it does to a bass is what an engineer would do by hand, the punch is a fine control,
and in a chain it is one line. By itself it is strict with a broken sample.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `band.reset(); // else each later frame is refused too` breaks 5: with the band by itself
  one bad sample silences the effect for good. Wanted: the frame refused, and the next one
  welcome.
- Held by the release check: `tests/control.cpp`, `tests/test.cpp`.
