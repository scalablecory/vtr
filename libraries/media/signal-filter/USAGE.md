# signal-filter: take the hum out of a recording or a sensor

A microphone or a sensor picks up what you want and what you do not: mains hum, jitter, a
slow drift. A filter takes the one from the other. This library runs it, a sample at a
time, for anything that comes as a row of numbers: a voice, a heartbeat, a scale, a
motor's current. What the filter does is said by
[`filter-design`](../filter-design/USAGE.md), or by five numbers from a tool or a data
sheet. If sound is all you have, take [`audio`](../audio/USAGE.md), which has channels,
blocks and more than filters.

![A heartbeat buried in mains hum, and the same heartbeat after one
section](examples/filter_picture.svg)

## A first program

A recording of yours, made beside a bad cable, and the same without the hum. The file may
be as long as it likes: it goes through in blocks.

<!-- example: examples/filter_hum.cpp -->
```cpp
// Takes the hum of the mains out of a recording: filter_hum talk.wav clean.wav 50
#include <array>
#include <cstdio>
#include <cstdlib>
#include <span>
#include <vector>
#include <vtr/filter_design/named.hpp>
#include <vtr/signal_filter/chain.hpp>
#include <vtr/wav/file.hpp>

namespace filter = vtr::signal_filter;

int main(int argc, char** argv) {
  if (argc != 4) {
    std::puts("usage: filter_hum FROM.wav TO.wav 50 (or 60, in America)");
    return 1;
  }
  char* rest = nullptr;
  const double mains = std::strtod(argv[3], &rest);
  if (*rest != '\0') { // "50Hz"
    std::printf("%s: not a number\n", argv[3]);
    return 1;
  }
  auto talk = vtr::wav::open(argv[1]);
  if (!talk) {
    std::printf("%s: %s\n", argv[1], describe(talk.error()));
    return 1;
  }

  // A hum is the pitch of the mains and its multiples: 50, 100, 150 and 200 Hz.
  std::array<filter::section_coefficients, 4> notches;
  for (int i = 0; i < 4; ++i) {
    const double pitch = mains * (i + 1);
    const auto notch = vtr::filter_design::notch(talk->rate(), {.hz = pitch, .q = pitch / 5});
    if (!notch) {
      std::printf("%g Hz: %s\n", pitch, describe(notch.error()));
      return 1;
    }
    notches[i] = *notch;
  }
  std::vector channels(talk->channels(), filter::chain(notches)); // each remembers its own past

  const auto saved = vtr::wav::save(argv[2], *talk, {.format = talk->info().encoding},
                                    [&](std::span<float> block) { // left, right, left, right
                                      for (std::size_t i = 0; i < block.size(); ++i) {
                                        auto& clean = channels[i % channels.size()];
                                        block[i] = static_cast<float>(clean(block[i]));
                                      }
                                    });
  if (!saved) {
    std::printf("%s: %s\n", argv[2], describe(saved.error()));
    return 1;
  }
  std::printf("%s: %.1f seconds without the hum\n", argv[2], double(saved->frames) / talk->rate());
  if (saved->clipped > 0)
    std::printf("%.0f samples were too loud for the file, and are cut\n", double(saved->clipped));
  if (saved->cut_off) {
    std::printf("%s ends too early: this is only its beginning\n", argv[1]);
    return 1;
  }
}
```

Our `talk.wav` is a voice of three pitches with a hum of four, made by a formula. The
table is measured in the two files by a script, `examples/filter_hum.py`:

<!-- output: examples/filter_hum.out -->
```text
$ ./filter_hum talk.wav clean.wav 50
clean.wav: 3.0 seconds without the hum
           talk.wav   clean.wav
   50 Hz  -26.0 dB   below -70  hum
  100 Hz  -30.5 dB   below -70  hum
  150 Hz  -26.0 dB   below -70  hum
  200 Hz  -40.0 dB   below -70  hum
  230 Hz  -20.0 dB    -20.0 dB  voice
  460 Hz  -22.5 dB    -22.5 dB  voice
 1840 Hz  -32.0 dB    -32.0 dB  voice
$ ./filter_hum talk.wav ./talk.wav 50
./talk.wav: this is the file that is being read: write to another one, and rename it then
$ ./filter_hum talk.wav clean.wav fifty
fifty: not a number
$ ./filter_hum tlak.wav clean.wav 50
tlak.wav: there is no such file
$ ./filter_hum half.wav clean.wav 50
clean.wav: 1.5 seconds without the hum
half.wav ends too early: this is only its beginning
```

The hum is gone and the voice is as loud as it was. A `notch` takes one pitch away, and
`q` says how sharply: with `pitch / 5`, what is softer by 3 dB or more is a band of 5 Hz.
A hum with more overtones than four wants more of them. What you lose is what the voice
had at just those pitches, and in the first fifth of a second some of the hum can still be
heard. In a recording that is as loud as a file can hold, a wave without its hum can stand
higher than before: the program then says how many samples it cut.

A `chain` runs its filters one after the other, and remembers a little of what went
through. So each channel has one of its own, and it belongs to one number of samples a
second. A call takes a sample and gives a sample, allocates nothing and throws nothing.
Link `vtr::signal-filter`, `vtr::filter-design` for the `notch`, and `vtr::wav` for the
files.

(`examples/filter_picture.cpp` draws the picture.)

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Run a filter that a tool has designed

One section takes away gently. For a steeper filter, a tool gives several, and a sample
goes through them in turn. The five numbers of each are `b0`, `b1`, `b2`, `a1` and `a2`.
SciPy prints them in this order, with an `a0` of 1 in the middle that you leave out.
`filter` is short for `vtr::signal_filter`.

<!-- example: examples/filter_steep.cpp#low_pass -->
```cpp
// Keeps what is below 1 kHz, at 8000 samples a second. The rows of SciPy's
// butter(4, 1000, fs=8000, output='sos') without their fourth number, which is 1.
constexpr std::array<filter::section_coefficients, 2> low_pass{{
    {0.0102095, 0.0204190, 0.0102095, -0.855398, 0.209715},
    {1, 2, 1, -1.113030, 0.574062},
}};
static_assert(filter::validate(low_pass[0]) && filter::validate(low_pass[1]));
```

They are constants, so the compiler checks them. The chain takes them all:

<!-- example: examples/filter_steep.cpp#run -->
```cpp
filter::chain<2> one_channel(low_pass);
double power = 0;
for (int i = 0; i < 8000; ++i) {
  const double heard = one_channel(std::sin(2 * std::numbers::pi * hz * i / 8000));
```

How much of a tone comes out, at six pitches:

<!-- output: examples/filter_steep.out -->
```text
 125 Hz  100 % ##############################
 250 Hz  100 % ##############################
 500 Hz  100 % ##############################
1000 Hz   71 % #####################
2000 Hz    3 % #
3000 Hz    0 %
```

## Change the filter while it runs

A device that measures a heartbeat has gone on a journey, and the mains hum at 60 Hz now.

<!-- example: examples/filter_heart.cpp#change -->
```cpp
vtr::signal_filter::chain<1> clean{*europe};
double worst = 0;
for (int i = 0; i < 4000; ++i) {
  const double t = i / rate, hum = i < 2000 ? 50 : 60;
  if (i == 2000 && !clean.change({*america}))
    return 1;
  const double heart = std::exp(-200 * std::pow(std::fmod(t, 0.8) - 0.2, 2));
  const double shown = clean(heart + 0.5 * std::sin(6.283185307179586 * hum * t));
  if (i % 2000 > 500) // after the filter has settled
    worst = std::max(worst, std::fabs(shown - heart));
}
```

<!-- output: examples/filter_heart.out -->
```text
off by 0.01 at most
```

`change` works out what the new filter would remember, had it been given the last samples,
and goes on from there. Where the two do the same to a signal, as here for all but the
hum, there is no step. What the new one takes away it has to learn first: for a moment the
60 Hz come through, longer for a narrower notch. When the two are very different, as a
dark sound and a bright one are, the change can be heard; `audio` fades from one to the
other for that.

If you keep the numbers and the state yourself, the parts are there as functions:
`evaluate` for one sample, `advance` which checks all that it is given, and
`project_state`, which `change` is made of. The largest step in a tone that rises by 0.013
a sample, when a dark filter is changed for a bright one:

<!-- output: examples/filter_switch.out -->
```text
the state as it was    0.280
a state of zero        0.897
the state projected    0.061
```

`project_state` also starts a filter that has already settled, without a swing at the
beginning: for a sensor that stands at `level`, give a low-pass the history
`{level, level, level, level}`, and a high-pass `{level, level, 0, 0}`.

## When it goes wrong

A sample that is infinite or no number is taken for silence, and `replaced()` counts it; the
next one goes through as if nothing had been. So a loose wire does not stop the filter,
and you can see that there is one.

A filter that would grow louder without end is refused: the chain's constructor throws
`vtr::invalid_argument`, and `change` returns the error and goes on with the old filter.
`validate` asks beforehand, and `advance` returns the reason for each sample. `describe`
has it in words:

<!-- example: examples/filter_refused.cpp#refused -->
```cpp
const auto show = [](const char* what, const auto& result) {
  std::printf("%s: %s\n", what, result ? "fine" : describe(result.error()));
};
show("the notch", filter::validate({0.940809, -1.522261, 0.940809, -1.522261, 0.881619}));
show("with other signs", filter::validate({0.940809, -1.522261, 0.940809, 1.522261, -0.881619}));
filter::section_state state;
show("a sample of 1/0", filter::advance({}, state, INFINITY));
show("the sample after it", filter::advance({}, state, 0.5));
```

<!-- output: examples/filter_refused.out -->
```text
the notch: fine
with other signs: the filter would grow louder without end; are the signs of a1 and a2 right?
a sample of 1/0: the sample is infinite, or not a number
the sample after it: fine
```

Some tools write `a1` and `a2` with the other sign. Not each such filter is refused, so
compare a few outputs with the tool's.

## Testing your program

A filter is arithmetic: the same samples give the same output. Two tests find most
mistakes: a constant 1, which a low-pass brings back to 1 and the notch above too, and a
tone at the pitch you meant to take out.

To know what a filter does to the signal itself, make one whose true shape you have. This
is the heartbeat of the picture, at the 500 samples a second of a sensor:

<!-- example: examples/filter_sensor.cpp -->
```cpp
// Takes the mains hum out of a heartbeat.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <vtr/filter_design/named.hpp>
#include <vtr/signal_filter/chain.hpp>

// A heart at 75 beats a minute, in millivolts, as an electrode on the skin finds it.
double heart(double t) {
  const auto wave = [t = std::fmod(t, 0.8)](double height, double at, double width) {
    return height * std::exp(-std::pow((t - at) / width, 2));
  };
  return wave(0.12, 0.15, 0.03) + wave(1, 0.32, 0.012) - wave(0.2, 0.35, 0.012) +
         wave(0.25, 0.55, 0.05);
}

int main() {
  // Takes out 50 Hz, at 500 samples a second.
  const auto notch = vtr::filter_design::notch(500, {.hz = 50, .q = 5});
  if (!notch)
    return 1;
  vtr::signal_filter::chain clean(*notch);

  double before = 0, after = 0; // how far the signal is from the heart, at worst
  for (int i = 0; i < 2000; ++i) {
    const double t = i / 500.0, hum = 0.5 * std::sin(2 * std::numbers::pi * 50 * t);
    const double shown = clean(heart(t) + hum);
    if (t > 0.5) { // the filter has settled
      before = std::max(before, std::fabs(hum));
      after = std::max(after, std::fabs(shown - heart(t)));
    }
  }
  std::printf("off by up to %.2f mV before, %.2f mV after\n", before, after);
}
```

<!-- output: examples/filter_sensor.out -->
```text
off by up to 0.48 mV before, 0.08 mV after
```

The hum is gone. The 0.08 mV are the price: the filter bends the beat a little too, right
after its tip.

## Where it stands

Grade: **shippable**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The arithmetic is tested against an independent reference, and it asks nothing of the
machine it runs on: a board without an operating system will do. Filters without feedback
(FIR), which some designs want, are not in it.

- Held by the release check: `tests/section_test.cpp`.
