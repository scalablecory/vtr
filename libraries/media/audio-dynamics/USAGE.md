# audio-dynamics: hold the boom, keep the bass

One note of the bass shakes the room, and the next is hardly there. Turn the bass down,
and it is gone from the whole song. This library listens to one band of the sound, and
turns that band down only while it is too loud. The rest passes, and so does the first
blow of a drum, if you like.

![A bass line in which two notes boom, the same line with those two held back, and how far
the band was turned down](examples/band_picture.svg)

## A first program

That bass line, note by note.

<!-- example: examples/band_first.cpp -->
```cpp
// A bass line in a room that booms: each D comes out four times too loud. Holds those notes
// back, and leaves the others nearly alone.
#include <array>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <span>
#include <vtr/audio_dynamics/band.hpp>

namespace dynamics = vtr::audio_dynamics;

int main() {
  const int rate = 48000; // samples a second

  dynamics::config settings;
  settings.frequency_hz = 73; // the D
  settings.q = 1.5;
  settings.amount = 1; // all of what the next line asks for
  settings.curve = {.threshold_db = -24, .ratio = 10, .range_db = 18};
  settings.fast_seconds = 0.01; // notice a note, and let go of it, sooner than usual
  settings.body_seconds = 0.03;
  settings.engage_seconds = 0.005;
  settings.recover_seconds = 0.05;
  const auto plan = dynamics::prepare(rate, settings);
  if (!plan)
    return 1;

  // What it works with, for one channel.
  std::array<vtr::signal_filter::section_state, 1> filter;
  std::array<dynamics::group_state, 1> control;
  std::array<dynamics::group_geometry, 1> link;
  std::array<double, 1> bands, energy;
  dynamics::processor band;
  if (!band.bind(*plan, {.channels = 1}, {filter, control, link, bands, energy}))
    return 1;

  const struct {
    const char* name;
    double hz, loudness;
  } notes[]{{"A", 55, 0.15},  {"D", 73.4, 0.6}, {"E", 82.4, 0.15}, {"G", 98, 0.15},
            {"D", 73.4, 0.6}, {"A", 55, 0.15},  {"G", 98, 0.15},   {"E", 41.2, 0.15}};
  for (const auto& note : notes) {
    double before = 0, after = 0;
    for (int i = 0; i < rate / 2; ++i) {
      const double turn = 2 * std::numbers::pi * note.hz * i / rate;
      const double pluck = note.loudness * (std::sin(turn) + 0.3 * std::sin(2 * turn));
      double sample = pluck * std::exp(-3.0 * i / rate);
      before += sample * sample;
      if (!band.process(std::span(&sample, 1)))
        return 1;
      after += sample * sample;
    }
    std::printf("%s %5.1f dB, now %5.1f dB\n", note.name, 10 * std::log10(before / (rate / 2)),
                10 * std::log10(after / (rate / 2)));
  }
}
```

<!-- output: examples/band_first.out -->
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

`curve` says how much to turn down: above -24 dB, each 10 dB more come out as 1 more, and
it is never more than 18 dB in all. ([`gain-curve`](../gain-curve/USAGE.md) draws such
curves.) The four times are how fast it notices, first a note and then how loud it stays,
how fast it turns down and how fast it lets go. Without them you get slower ones, made for
a whole mix. `amount` is 0 unless you set it, and then nothing changes.

The threshold is a power in the band: a sine as loud as full scale, in the middle of the
band, is at -3 dB.

`bind` takes the plan, the number of channels and five arrays to work in: an entry for
each channel in `filter` and `bands`, one in `control`, `link` and `energy`. With one
there, all the channels are turned down together, so a stereo picture does not lean. It
only refers to all of these, so they must live as long as the band. `process` takes one
frame, a `double` for each channel, and changes it in place. It costs 0.28 microseconds in
stereo ([measured](README.md#benchmarks) on a 2.8 GHz Haswell processor).

Link `vtr::audio-dynamics`. (`examples/band_picture.cpp` draws the picture.)

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Keep the punch of a drum

The blow of a drum is what you want to hear, the boom after it is not. `punch_preserve`
gives back a part of what was taken, from 0 to 1, for as long as the sound rises. It and
`amount` are knobs: turn them while the sound plays, and they glide there in 10
milliseconds. Set both each time: left out, `punch_preserve` is 0.75, in the first program
too. `play` runs two seconds of drum through the band and measures the last blow.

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

One sound can also control another. `controller` is the part that decides, without the
filter: give it the power of what it should listen to, once for each frame, and use its
`gain_db` on whatever you like. That is 0 or less, and `amount` is already in it: half the
amount is half the dB.

<!-- example: examples/band_duck.cpp#duck -->
```cpp
// Listens to the voice. The music goes down by up to 12 dB in a moment, and comes back slowly.
dynamics::controller_config settings;
settings.curve = {.threshold_db = -40, .ratio = 10, .range_db = 12};
settings.engage_seconds = 0.05;
settings.recover_seconds = 0.4;
const auto plan = dynamics::control_plan::prepare(rate, settings);
if (!plan)
  return 1;

dynamics::group_state state; // what it remembers
const auto duck = [&](double music, double voice) {
  const auto next = dynamics::controller::evaluate(*plan, state, voice * voice,
                                                   {.amount = 1, .punch_preserve = 0});
  if (next)
    state = *next;
  else
    voice = 0; // it was no number: leave it out, and the music as low as it was
  return music * std::pow(10, state.gain_db / 20) + voice;
};
```

Someone speaks from second 1 to second 3:

<!-- output: examples/band_duck.out -->
```text
0.25 s  music   0.0 dB
0.75 s  music   0.0 dB
1.25 s  music -11.9 dB  voice
1.75 s  music -12.0 dB  voice
2.25 s  music -12.0 dB  voice
2.75 s  music -12.0 dB  voice
3.25 s  music -12.0 dB
3.75 s  music  -6.2 dB
4.25 s  music  -1.8 dB
4.75 s  music  -0.5 dB
5.25 s  music  -0.1 dB
5.75 s  music  -0.0 dB
```

It includes `<vtr/audio_dynamics/control.hpp>` alone, and `dynamics` is short for
`vtr::audio_dynamics`. The voice and the music share the output here: leave room for both.

## When it goes wrong

`prepare` refuses settings, `bind` arrays that are too short or that overlap, and
`process` a frame. A refused frame is as it was, and the band stops there: each later
frame gets the same answer until `reset`, which also forgets the sound before it and puts
the two knobs back to the settings.

<!-- example: examples/band_refused.cpp#why -->
```cpp
const char* why(dynamics::error e) {
  switch (e) {
  case dynamics::error::invalid_parameter:
    return "a setting is out of its range";
  case dynamics::error::design:
    return "no such band at this sample rate";
  case dynamics::error::nonfinite_input:
    return "a sample is infinite, or not a number";
  default:
    return "the program uses the band wrongly";
  }
}
```

<!-- example: examples/band_refused.cpp#settings -->
```cpp
dynamics::config settings;
settings.amount = 50; // percent? no: 0 to 1
if (const auto plan = dynamics::prepare(48000, settings); !plan)
  std::printf("amount 50: %s\n", why(plan.error()));
settings.amount = 0.5;
settings.frequency_hz = 5000;
if (const auto plan = dynamics::prepare(8000, settings); !plan)
  std::printf("5 kHz at 8000 samples a second: %s\n", why(plan.error()));
```

<!-- example: examples/band_refused.cpp#frames -->
```cpp
for (std::array<double, 2> frame : {std::array{0.1, 0.2}, {0.1, NAN}, {0.3, 0.4}})
  if (const auto done = band.process(frame); !done) {
    std::printf("channel %zu: %s\n", done.error().channel, why(done.error().code));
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

With `amount` at 0 the sound comes out exactly as it went in: test that first, then a
steady tone in the middle of the band, long enough for the gain to settle. `control` is
the array that you bound, so a test can read `control[0].gain_db` and see what the
band is doing.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

What it does to a bass is what an engineer would do by hand, and the punch is a fine
control. It takes a third of the program to set it up.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `std::array<dynamics::group_geometry, 1> link;` breaks 1: five arrays of four types,
  none of which the program reads. Wanted: `dynamics::workspace<1> memory;`.
- `settings.amount = 1; // all of what the next line asks for` breaks 2: the default is a
  band that does nothing, and a program without this line looks broken. Wanted: a default
  of 1.
- `settings.body_seconds = 0.03;` breaks 3: four times to know before a fast bass is
  caught, and two more settings before a drum keeps its punch. Wanted:
  `dynamics::config::bass()`, and settings that are named for what they catch.
- `if (!band.process(std::span(&sample, 1)))` breaks 1: sound comes as blocks of `float`,
  and the band takes a frame of `double`. Wanted: `band.process(block)`.
- `band.reset(); // else each later frame is refused too` breaks 5: one bad sample
  silences the effect for good. Wanted: the frame refused, and the next one welcome, as in
  `audio-meter`.
- Held by the release check: `tests/control.cpp`, `tests/test.cpp`.
