# signal-envelope: follow how loud it is, smoothly

A sound swings to and fro thousands of times a second. What you want to know changes a few
times a second: is it loud now, did the drum just hit, is anyone there? This library turns
the one into the other, as a needle does that jumps up and sinks back, and moves a volume
knob without a click by the same means. To even out the loud and the quiet of a recording,
take the compressor of [`audio`](../audio/USAGE.md).

![A drum loop, with a fast envelope that follows each hit and a slow one that follows the
loop](examples/envelope_picture.svg)

## A first program

A level meter for a recording of yours. Its needle jumps up with the sound and sinks back
slowly.

<!-- example: examples/envelope_first.cpp -->
```cpp
// A level meter for a recording: envelope_first drum.wav
// Its needle jumps up with the sound and sinks back slowly.
#include <algorithm>
#include <cstdio>
#include <span>
#include <vtr/signal_envelope/follower.hpp>
#include <vtr/wav/file.hpp>

int main(int argc, char** argv) {
  if (argc != 2) {
    std::puts("usage: envelope_first FILE.wav");
    return 1;
  }
  auto file = vtr::wav::open(argv[1]);
  if (!file) {
    std::printf("%s: %s\n", argv[1], describe(file.error()));
    return 1;
  }

  const unsigned channels = file->channels();
  const auto twentieth = std::max(1u, unsigned(file->rate() / 20)); // of a second, in frames
  vtr::signal_envelope::follower needle(file->rate(),
                                        {.rise_seconds = 0.005, .fall_seconds = 0.15});
  unsigned long long frames = 0;
  const auto end = file->each_block([&](std::span<const float> block) {
    for (; !block.empty(); block = block.subspan(channels)) {
      needle.follow(block.first(channels), channels); // the louder of left and right counts
      if (++frames % twentieth == 0)
        std::printf("%5.2f s |%.*s\n", double(frames) / file->rate(), int(40 * needle.level()),
                    "########################################");
    }
  });
  if (!end) {
    std::printf("only the beginning could be read: %s\n", describe(end.error()));
    return 1;
  }
  if (std::fflush(stdout) != 0) // into a file, on a full disk
    return std::perror("the needle"), 1;
}
```

<!-- output: examples/envelope_first.out -->
```text
$ ./envelope_first drum.wav
 0.05 s |
 0.10 s |
 0.15 s |#################
 0.20 s |############
 0.25 s |#########
 0.30 s |######
 0.35 s |####
 0.40 s |###
 0.45 s |##
 0.50 s |#
 0.55 s |#########
 0.60 s |#######
 0.65 s |#####
 0.70 s |###
 0.75 s |##
 0.80 s |#
```

Two blows of a drum, the second one softer. A time says how long the needle takes for 63
percent of the way; after three such times it is 95 percent there. `level()` is the size
of a sample, 1 for full scale. The needle is a few numbers: a call allocates nothing,
throws nothing and never waits. Link
`vtr::signal-envelope`, and `vtr::wav` for the file.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Watch a sound that comes in blocks

A sound card gives stereo, 480 frames at a time. `follow` takes the block and the number
of channels, and the louder one counts. Three needles: a slow one to look at, and two that
hear a beat when the quick one runs 6 dB ahead of the lazy one.

<!-- example: examples/envelope_needle.cpp#follow -->
```cpp
needle.follow(block, 2); // two channels, the louder one counts
now.follow(block, 2);
lately.follow(block, 2);
const bool hit = now.level_db() > lately.level_db() + 6;
beats += hit && !loud;
loud = hit;
```

<!-- output: examples/envelope_needle.out -->
```text
needle -34.0 dB
needle -33.7 dB
needle -33.7 dB
needle -33.7 dB
8 beats in 4 seconds
```

`level_db()` is 0 for full scale and less for everything below. Silence has no decibels,
so it says -120, or the floor that you give it. With `.hold_seconds = 1` a needle stays at
a peak for a second before it falls, as on a mixing desk.

## Find the beats, and the tempo

The same idea, one sample at a time, says when each beat was. `envelope` is short for
`vtr::signal_envelope`, and `sound` is a drum loop over a quiet hum, 48000 samples a
second.

<!-- example: examples/envelope_beats.cpp#beats -->
```cpp
// A beat: the last few milliseconds are much louder than the last few tenths of a second.
envelope::follower now(rate, {.rise_seconds = 0.005, .fall_seconds = 0.005});
envelope::follower lately(rate, {.rise_seconds = 0.3, .fall_seconds = 0.3});
for (int i = 0; i < std::ssize(sound); ++i) {
  const double fast = now.follow(sound[i]), slow = lately.follow(sound[i]);
  const bool loud = fast > 2 * slow + 0.03;                     // 0.03: not the hum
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

It hears these drums. For your music, turn the numbers: the two times, how far ahead (2),
how quiet is nothing (0.03, 30 dB below full scale), and how close two beats may be.

## Turn a knob without a click

A volume that changes from one sample to the next leaves a step in the sound, and a step
is a click. Let it glide: `smooth`, in `<vtr/signal_envelope/envelope.hpp>`, pulls any
number, up or down, by one sample toward where it should be.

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
0.0001 to 0. Brightness, a motor's speed or a position on a screen glide the same way,
with the calls a second in place of the samples.

## Be quiet before it gets loud

A drum that goes over full scale crackles, and a needle hears it when it is too late.
`ahead`, in `<vtr/signal_envelope/ahead.hpp>`, is told for each sample the most gain that
it may have. What it returns is for the sample `frames()` before, so the sound waits that
long, 1.5 ms here:

<!-- example: examples/envelope_ahead.cpp#ahead -->
```cpp
envelope::ahead<> gain(48000, {.ahead_seconds = 0.0015, .release_seconds = 0.02});
const int late = int(gain.frames()); // the sound waits, until its gain is there
for (int i = 0; i < std::ssize(sound) + late; ++i) {
  const double size = i < std::ssize(sound) ? std::fabs(sound[i]) : 0;
  const double now = gain.follow(size > 1 ? 1 / size : 1); // no more than full scale
  if (i >= late)
    out[i - late] = float((gains[i - late] = now) * sound[i - late]);
}
```

<!-- output: examples/envelope_ahead.out -->
```text
loudest 2.58, and now 1.00
40 ms: gain 1.00
49 ms: gain 0.79
50 ms: gain 0.39
60 ms: gain 0.39
70 ms: gain 0.53
99 ms: gain 0.89
```

The gain goes down in a straight line and is there when the drum arrives. It stays for ten
milliseconds more, and comes back slowly. Where nothing is too loud it is exactly 1. For
music, [`audio`](../audio/USAGE.md#make-it-as-loud-as-the-others) has a `limiter` made of
this, which hears the peaks between the samples too.

## When it goes wrong

A `follower` takes a sample that is infinite or no number for silence, and `replaced()`
counts it. Its constructor throws `vtr::invalid_argument` for a rate that is not above 0,
or a time that is negative or endless. A block that ends inside a frame panics.

`prepare` and `smooth`, the calls below it, return a `std::expected`: `prepare` refuses
the same settings (`invalid_parameter`, or `unrepresentable` for a time so long that a
sample would move nothing), and `smooth` a number that is none (`invalid_input`). They
leave the old number in your hands, so a bad one costs one step. `describe(error)` says in
words what was wrong.

What you will meet is a needle that is too quick: with a time shorter than a wave of the
deepest note, it follows the wave and not its loudness, and trembles.

## Testing your program

There is no clock in it. Time is the samples you have given it, so a test runs through a
minute of sound as fast as it can, and gets the same numbers each time. Test a detector
with a sound that you made, where you know the answer, as `examples/envelope_beats.cpp`
does.

## Where it stands

Grade: **shippable**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

Meters, gates and detectors of a sensor or a sound, on any machine. It follows size, not
loudness as people hear it: that is a filter and a longer look, in
[`audio-meter`](../audio-meter/USAGE.md).

- Held by the release check: `tests/test.cpp`.
