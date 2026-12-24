# audio-meter: is this sound any good?

A recording plays, and something is off: too quiet, distorted, a channel that is dead.
Four numbers say what, before anyone listens: the highest peak, the average level, an
offset that should not be there, and how many samples went over the top. This library
takes them as the sound goes by, one frame at a time.

![A waveform as an audio editor draws it: the peaks light, the RMS level
dark](examples/meter_picture.svg)

## A first program

Two channels, each with a fault.

<!-- example: examples/meter_first.cpp -->
```cpp
// Is this recording any good? Measures both channels of one that is not.
#include <array>
#include <cmath>
#include <cstdio>
#include <span>
#include <vector>
#include <vtr/audio_meter/meter.hpp>

// Two seconds of stereo: the left microphone was too close, the right one's cable is bad.
std::vector<float> recording() {
  std::vector<float> sound; // left, right, left, right
  for (int i = 0; i < 96000; ++i) {
    const double voice = std::sin(0.03 * i) * std::sin(0.0002 * i);
    sound.push_back(float(1.4 * voice));
    sound.push_back(float(0.05 * voice + 0.12));
  }
  return sound;
}

int main() {
  const auto sound = recording();
  std::array<vtr::audio_meter::channel_state, 2> channels;
  vtr::audio_meter::processor meter;
  if (!meter.bind(channels.size(), channels))
    return 1;
  for (std::size_t i = 0; i < sound.size(); i += 2)
    if (!meter.process(std::span(sound).subspan(i, 2)))
      return 1;

  for (const int channel : {0, 1}) {
    const auto r = meter.read(channel);
    if (!r)
      return 1;
    std::printf("%-5s  peak %5.1f dB  RMS %5.1f dB  offset %+.2f  above full scale %4.1f %%\n",
                channel ? "right" : "left", 20 * std::log10(r->sample_peak),
                20 * std::log10(r->rms), r->dc, 100.0 * double(r->over_unity) / double(r->count));
  }
}
```

<!-- output: examples/meter_first.out -->
```text
left   peak   2.9 dB  RMS  -3.2 dB  offset +0.00  above full scale 19.3 %
right  peak -15.4 dB  RMS -18.2 dB  offset +0.12  above full scale  0.0 %
```

The left one is too loud: a fifth of it is above full scale, which a file of 16 bits has
no room for. The right one is quiet, and rides 0.12 above the middle, as a bad cable makes
it.

A decibel here is measured from full scale, a sample of 1. RMS is the average level: the
root of the mean of the squares, which `rms` holds as a `double`, as `sample_peak` and
`dc` (the offset) are. `count` is the samples so far and `over_unity` those beyond 1 or
-1; at 1 is still fine. `read` returns a `std::expected`, and refuses a channel that is
not there. The array holds what the meter keeps, one entry for each channel, and `bind`
tells the meter to use it: keep it alive as long as the meter. Nothing is allocated, and a
stereo frame takes about 46 ns ([measured](README.md#benchmarks) on a 2.8 GHz Haswell
processor). Link `vtr::audio-meter`.

(`examples/meter_picture.cpp` draws the picture: a reading for each column.)

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Show a level that moves

A meter on a screen shows the last moment, not the whole evening. So read it twenty times
a second, and let it start again; `reset` clears the numbers and nothing else. For the
evening as well, feed a second meter. `audio` is short for `vtr::audio_meter`.

<!-- example: examples/meter_bars.cpp#loop -->
```cpp
for (int i = 0; i < std::ssize(sound); ++i) {
  if (!meter.process(std::span(sound).subspan(i, 1)))
    return 1;
  if ((i + 1) % (rate / 20) == 0) {
    if (const auto r = meter.read(0))
      std::printf("%.2f s %s\n", double(i + 1) / rate, bar(*r).c_str());
    meter.reset(); // the next bar starts from nothing
  }
}
```

The bar is a string:

<!-- example: examples/meter_bars.cpp#bar -->
```cpp
// -48 to 0 dB in 48 characters: `=` up to the RMS level, `|` at the peak.
std::string bar(const audio::reading& r) {
  const auto place = [](double level) {
    return std::clamp(int(48 + 20 * std::log10(level + 1e-9)), 0, 48);
  };
  std::string text(place(r.rms), '=');
  text.resize(place(r.sample_peak), ' ');
  return text + '|';
}
```

A drum, struck once and dying away:

<!-- output: examples/meter_bars.out -->
```text
0.05 s =========================================     |
0.10 s ===================================     |
0.15 s =============================     |
0.20 s =======================     |
0.25 s =================     |
0.30 s ===========     |
0.35 s =====     |
0.40 s     |
0.45 s |
0.50 s |
```

## Make recordings equally loud

Measure, work out a factor, multiply. A recording that is quiet but for one click cannot
be made as loud as the others without cutting the click off, so the factor stops there.

<!-- example: examples/meter_match.cpp#match -->
```cpp
// What a mono recording measures from its first sample to its last.
std::optional<audio::reading> measure(std::span<const float> sound) {
  audio::channel_state state;
  audio::processor meter;
  if (!meter.bind(1, std::span(&state, 1)))
    return std::nullopt;
  for (std::size_t i = 0; i < sound.size(); ++i)
    if (!meter.process(sound.subspan(i, 1)))
      return std::nullopt; // a sample that is infinite or not a number
  return *meter.read(0);
}

// The factor that brings a recording to an RMS level, or as near as a peak of 0.9 allows.
double factor(const audio::reading& r, double level) {
  if (r.sample_peak == 0)
    return 1; // silence stays silence
  return std::min(level / r.rms, 0.9 / r.sample_peak);
}
```

Three recordings, brought to -20 dB:

<!-- output: examples/meter_match.out -->
```text
the loud one   RMS  -4.9 dB, now -20.0 dB; peak now -17.0 dB
the quiet one  RMS -29.0 dB, now -20.0 dB; peak now -17.0 dB
with a click   RMS -29.0 dB, now -23.8 dB; peak now  -0.9 dB
```

RMS is not quite what an ear hears: it counts a deep bass as much as a voice. Broadcasters
and streaming services measure LUFS, which this library does not. A peak of 0.9 leaves
some room, since a player's output can swing higher between two samples than either. To
even out loud and quiet within one recording, go on to
[`gain-curve`](../gain-curve/USAGE.md).

## When it goes wrong

A frame, one sample for each channel, is taken whole or not at all. `process` says why,
and in which channel; the readings are as they were, and the next frame is welcome.

<!-- example: examples/meter_refused.cpp#refused -->
```cpp
const std::array<std::array<float, 2>, 3> frames{
    {{0.5f, 0.25f}, {0.5f, std::nanf("")}, {-0.5f, -0.25f}}};
int number = 0;
for (const auto& frame : frames) {
  ++number;
  const auto taken = meter.process(frame);
  if (!taken && taken.error().code == audio::error::nonfinite_input)
    std::printf("frame %d left out: no number in channel %zu\n", number, taken.error().channel);
  else if (!taken)
    return 1; // the meter is not set up for these frames
}
```

<!-- output: examples/meter_refused.out -->
```text
frame 2 left out: no number in channel 1
measured: 2 frames, peak 0.50
```

`malformed_frame` means that the frame has more or fewer samples than there are channels,
and `unbound` that no `bind` has succeeded. Before the first sample, and in silence, the
peak and the RMS are 0, and the logarithm of 0 is minus infinity: add a little, as `bar`
does.

## Testing your program

Give it sounds whose numbers you know. A second of a low sine of height 1 has a peak of 0
dB and an RMS level of -3.0 dB, a square wave has both at 0 dB, and silence is 0 in all of
them. The result does not depend on how the sound was cut into pieces, because the meter
sees one frame at a time.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The numbers can be trusted: the sums keep what rounding would lose over a long recording,
and tests compare them with a more precise calculation. The way to them has more steps
than it should, and loudness as broadcasters mean it is not there.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `for (std::size_t i = 0; i < sound.size(); i += 2)` breaks 1: sound comes in blocks, and
  the meter takes a frame. Wanted: `meter.process(sound)`.
- `std::array<vtr::audio_meter::channel_state, 2> channels;` breaks 1: an array that only
  the meter looks at, and a `bind` to go with it. Wanted: `meter<2> meter;`, with the
  array kept for channels counted at run time.
- `20 * std::log10(r->rms), r->dc, 100.0 * double(r->over_unity) / double(r->count));`
  breaks 2: whoever reads a level wants decibels, and writes this line, which prints
  `-inf` for a silent channel. Wanted: `r->rms_db()`, with a floor.
- "Loudness weighting, BS.1770 conformance, true-peak interpolation" breaks 4: matching
  songs, the task above, is done in LUFS by those who do it for a living.
- Held by the release check: `tests/test.cpp`.
