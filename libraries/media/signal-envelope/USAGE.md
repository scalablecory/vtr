# signal-envelope: follow how loud it is, smoothly

A sound swings to and fro thousands of times a second. What you want to know changes a few
times a second: is it loud now, did the drum just hit, is anyone there? This library turns
the one into the other with a single number that you keep, and moves a volume knob without
a click by the same means.

![A drum loop, with a fast envelope that follows each hit and a slow one that follows the
loop](examples/envelope_picture.svg)

## A first program

A level meter's needle. It jumps up with the sound and sinks back slowly.

<!-- example: examples/envelope_first.cpp -->
```cpp
// A level meter's needle: it jumps up with the sound and sinks back slowly.
#include <cmath>
#include <cstdio>
#include <vtr/signal_envelope/envelope.hpp>

using namespace vtr::signal_envelope;

int main() {
  const double rate = 8000; // samples a second
  const auto rise = smoothing::prepare(rate, 0.01), fall = smoothing::prepare(rate, 0.15);
  if (!rise || !fall)
    return 1;

  power_state needle; // at rest
  for (int i = 1; i <= 5600; ++i) {
    const bool playing = i > 800 && i <= 2400;
    const double sample = playing ? std::sin(0.4 * i) : 0;
    const double power = sample * sample;

    const auto next = evaluate(power > needle.value ? *rise : *fall, needle, power);
    if (!next)
      return 1;
    needle = *next;
    if (i % 400 == 0) // twenty times a second
      std::printf("%4.2f s |%.*s\n", i / rate, int(40 * std::sqrt(needle.value)),
                  "########################################");
  }
}
```

<!-- output: examples/envelope_first.out -->
```text
0.05 s |
0.10 s |
0.15 s |##################################
0.20 s |####################################
0.25 s |####################################
0.30 s |####################################
0.35 s |###############################
0.40 s |##########################
0.45 s |######################
0.50 s |##################
0.55 s |################
0.60 s |#############
0.65 s |###########
0.70 s |#########
```

`prepare` takes the samples a second, and the time in which the needle goes 63 percent of
the way to where it is pulled; after three such times it is 95 percent there. `evaluate`
pulls it by one sample. Both return a `std::expected`: the value, or an `error`. What goes
in is power, the sample times itself, and what the needle holds is power too, so the bar
is its square root. Link `vtr::signal-envelope`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Find the beats

A beat is a moment that is much louder than the moments before it. So follow the sound
twice, quickly and slowly, and look for the quick one to run ahead. `envelope` is short
for `vtr::signal_envelope`, and `sound` is a drum loop over a quiet hum, 48000 samples a
second.

<!-- example: examples/envelope_beats.cpp#beats -->
```cpp
// A beat: the last few milliseconds are much louder than the last few tenths of a second.
const auto now = envelope::smoothing::prepare(rate, 0.005);
const auto lately = envelope::smoothing::prepare(rate, 0.3);
if (!now || !lately)
  return 1;
envelope::power_state fast, slow;
for (int i = 0; i < std::ssize(sound); ++i) {
  const double power = double(sound[i]) * sound[i];
  const auto f = evaluate(*now, fast, power), s = evaluate(*lately, slow, power);
  if (!f || !s)
    return 1;
  fast = *f;
  slow = *s;
  const bool loud = fast.value > 3 * slow.value + 0.001;        // 0.001: not the hum
  if (loud && (beats.empty() || i / rate > beats.back() + 0.1)) // one beat, not its echoes
    beats.push_back(i / rate);
}
```

Eight beats, loud and soft in turn, and when each was heard, in seconds:

<!-- output: examples/envelope_beats.out -->
```text
0.00 0.48 0.96 1.44 1.92 2.40 2.88 3.36
125 beats a minute
```

It hears these drums. For your music, turn the numbers: the two times, how far ahead (3),
how quiet is nothing (0.001, 30 dB below full scale), and how close two beats may be.

## Turn a knob without a click

A volume that changes from one sample to the next leaves a step in the sound, and a step
is a click. Let it glide: `smooth` pulls any number, up or down, by one sample toward
where it should be.

<!-- example: examples/envelope_knob.cpp#knob -->
```cpp
const auto glide = envelope::smoothing::prepare(48000, 0.005); // 5 ms
if (!glide)
  return 1;
double volume = knob(0);
for (int i = 0; i < std::ssize(tone); ++i) {
  volume = smooth(*glide, volume, knob(i)).value_or(volume);
  soft[i] = float(tone[i] * volume);
  sharp[i] = float(tone[i] * knob(i)); // for comparison
}
```

The largest step between two samples, for a tone that is turned down at its loudest point:

<!-- output: examples/envelope_knob.out -->
```text
the tone itself  0.013
turned at once   0.900
gliding          0.013, and down to 0.100
```

`value_or(volume)` leaves the volume where it is if someone sets the knob to infinity. A
glide comes ever closer and does not quite arrive; to end in silence, set a volume below
0.0001 to 0. Brightness,
a motor's speed or a position on a screen glide the same way, with the calls a second in
place of the samples.

## When it goes wrong

`prepare` refuses a rate or a time that is not a positive number (`invalid_parameter`),
and one so long that a sample would no longer move anything (`unrepresentable`).
`evaluate` and `smooth` refuse a sample that is infinite or not a number, and `evaluate` a
power below 0 (`invalid_input`). They return the new state and leave the old one in your
hands, so a bad sample costs one step: go on with the state you had. `describe(error)`
says in words what was wrong.

Sound that [`audio-sample`](../audio-sample/USAGE.md) decoded holds no such sample: it
refuses them on the way in.
What you will meet is a follower that is too quick: with a time shorter than a wave of the
deepest note, it follows the wave and not its loudness, and the needle trembles.

## Testing your program

There is no clock in it. Time is the samples you have given it, so a test runs through a
minute of sound as fast as it can, and gets the same numbers each time. Test a detector
with a sound that you made, where you know the answer, as `examples/envelope_beats.cpp`
does.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The arithmetic is safe with what a program can give it, and small enough for each sample
(about 9 ns, [measured](README.md#benchmarks) on a 2.8 GHz Haswell processor). What it
lacks is the thing people come for: a follower that you give sound, and ask how loud.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `const auto next = evaluate(power > needle.value ? *rise : *fall, needle, power);`
  breaks 1: a needle that rises and falls at two speeds is the common case, and you pick
  the speed for each sample. Wanted: `needle.follow(sample)`.
- `const double power = sample * sample;` breaks 2: the square on the way in and the root
  on the way out are yours to remember. Wanted: `needle.level_db()`.
- `const auto f = evaluate(*now, fast, power), s = evaluate(*lately, slow, power);` breaks
  1: two results to check for each sample, though only a sample that is infinite or no
  number can fail here. Wanted: one check, of the block.
- "Audio squaring, channel linking, peak hold" breaks 4: they are left to you, and a meter
  wants all three. Wanted: a follower that takes a frame of samples and keeps the last
  peak for a second or two.
- Held by the release check: `tests/test.cpp`.
