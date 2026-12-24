# contour: more bass and more shine, with two knobs

Small speakers and quiet rooms take the bottom and the top from music. Contour puts them
back, as the enhancers in car stereos and headphone amplifiers do: a warm hill in the
bass, a rise at the very top, and the middle, where the voices are, left as it is. If the
bass gets too much, it can hold itself back.

![What Contour does at each pitch: 6 dB more bass, 10 dB more at the very top, and the
ways the two knobs go](examples/contour_picture.svg)

## A first program

A little band, plain and then through Contour, in a file to play.

<!-- example: examples/contour_first.cpp -->
```cpp
// Writes contour.wav: a drum, a bass and a cymbal, first as they are, then through Contour.
#include <array>
#include <cmath>
#include <cstdio>
#include <random>
#include <span>
#include <vector>
#include <vtr/audio_process/cascade.hpp>
#include <vtr/audio_sample/convert.hpp>
#include <vtr/contour/model.hpp>
#include <vtr/wav/wav.hpp>

namespace audio = vtr::audio_process;

constexpr int rate = 48000; // samples a second

std::vector<float> band() {
  std::vector<float> sound(4 * rate);
  std::minstd_rand random;
  double last = 0;
  for (int i = 0; i < std::ssize(sound); ++i) {
    const double t = double(i) / rate;
    const double beat = std::fmod(t, 0.5), tick = std::fmod(t, 0.25);
    const double noise = double(random() % 2001) / 1000 - 1;
    const double drum = std::exp(-9 * beat) * std::sin(310 * beat - 25 * std::exp(-30 * beat));
    const double bass = std::sin(6.2832 * (t < 2 ? 55 : 65.4) * t);
    const double chord = std::sin(2764 * t) + std::sin(3484 * t) + std::sin(4142 * t);
    sound[i] = float(0.2 * drum + 0.08 * bass + 0.04 * chord +
                     0.08 * std::exp(-40 * tick) * (noise - last));
    last = noise;
  }
  return sound;
}

bool save(const char* name, std::span<const float> sound) {
  const vtr::wav::description format{.channels = 1, .sample_rate = rate};
  const auto header = vtr::wav::header_bytes(format);
  std::vector<std::byte> bytes(header + sound.size() * format.frame_bytes());
  if (!vtr::wav::write_header(format, sound.size(), bytes) ||
      !vtr::audio_sample::encode(format.encoding, sound, std::span(bytes).subspan(header),
                                 vtr::audio_sample::clipping::hard))
    return false;
  std::FILE* file = std::fopen(name, "wb");
  const bool written = file && std::fwrite(bytes.data(), 1, bytes.size(), file) == bytes.size();
  return file && std::fclose(file) == 0 && written;
}

int main() {
  const auto filters = vtr::contour::prepare(rate, {.bass = 0.3, .treble = 0.02});
  if (!filters)
    return 1;
  audio::cascade contour;
  std::array<audio::section_state, 4> states; // four filters, one channel
  std::array<double, 1> scratch;
  if (!contour.bind(*filters, 1, {states, scratch}, 1, 10)) // the filters take 20 dB away
    return 1;

  auto sound = band();
  std::vector<float> better(sound.size());
  if (contour.process(sound, better).why == audio::reason::failed)
    return 1;
  sound.insert(sound.end(), better.begin(), better.end());
  if (!save("contour.wav", sound))
    return 1;
  std::puts("contour.wav: 8 seconds, the last 4 through Contour");
}
```

<!-- output: examples/contour_first.out -->
```text
contour.wav: 8 seconds, the last 4 through Contour
```

Listen to it over headphones. `prepare` works out four filters for the samples a second
and the two knobs, and an [`audio-process`](../audio-process/USAGE.md) cascade runs them;
its guide tells about blocks, stereo and failures. In `bind`, the first 1 is the number of
channels; for stereo it is 2, with eight states and two of `scratch`. The other 1 is how
much of the effect, from 0 to 1, and the 10 is the volume: the filters by themselves make
the middle 20 dB softer, and the bass and the top a little less so, like the circuit that
they copy. What gets louder can go above full scale, so leave it some room, as this band
does.

Link `vtr::contour`, and for the file `vtr::audio-sample` and `vtr::wav`.
(`examples/contour_picture.cpp` draws the picture.)

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Set the two knobs

Each goes from 0 to 1, but not like the knobs on a radio. `bass` has done most of its work
by 0.1, and the rest of the way changes little. `treble` goes *down*: 0 is the most shine,
1 almost none. For knobs that people turn, translate:

<!-- example: examples/contour_knobs.cpp#knobs -->
```cpp
// From 0 to 10: up is more.
vtr::contour::controls from_screen(double bass, double treble) {
  return {.bass = std::pow(bass / 10, 4), .treble = std::pow(1 - treble / 10, 3)};
}
```

For these knobs, how much louder each pitch comes out than 1 kHz, in dB:

<!-- output: examples/contour_knobs.out -->
```text
bass treble   30 Hz  60 Hz 120 Hz 400 Hz  1 kHz  3 kHz  8 kHz 16 kHz
   0      0   -16.5  -11.9   -8.8   -3.1   +0.0   +1.3   +1.5   +1.6
   2      0   -13.5   -8.9   -6.1   -1.7   +0.0   +0.8   +1.0   +1.0
   4      0    -0.6   +2.2   +1.9   +0.2   +0.0   +0.3   +0.5   +0.5
   6      0    +4.2   +4.9   +3.0   +0.2   +0.0   +0.3   +0.5   +0.5
  10      0    +5.2   +5.3   +3.1   +0.3   +0.0   +0.3   +0.5   +0.5
  10      2    +5.3   +5.4   +3.2   +0.3   +0.0   +0.6   +1.1   +1.2
  10      4    +5.4   +5.5   +3.2   +0.4   +0.0   +0.5   +2.0   +2.9
  10      6    +5.4   +5.5   +3.3   +0.4   +0.0   +0.2   +2.0   +5.7
  10     10    +5.4   +5.6   +3.3   +0.4   +0.0   +0.1   +1.1   +5.8
```

A bass of 0 is a cut; between 3 and 4 the bass stays about as it was. The last steps of
the treble lift only the very top, beyond 16 kHz. To move a knob while the music plays,
prepare the new filters and fade to them with
[`audio-transition`](../audio-transition/USAGE.md).

## Hold the bass back when it is loud

Soft music wants more bass, loud music has enough. `<vtr/contour/dynamics.hpp>` puts a
band of [`audio-dynamics`](../audio-dynamics/USAGE.md) behind the filters. Its guide shows
how to make one; here it is a `processor` named `bass`, set to 60 Hz. Give it to a
`dynamic_cascade`:

<!-- example: examples/contour_hold.cpp#bind -->
```cpp
vtr::contour::dynamic_cascade contour;
std::array<audio::section_state, 4> states;
std::array<double, 1> scratch;
if (!contour.bind(*filters, 1, {states, scratch}, 1, 10, {&bass}))
  return 1;
```

What becomes of a deep tone, from soft to as loud as it gets:

<!-- output: examples/contour_hold.out -->
```text
a bass of -40 dB:  +5.5 dB
a bass of -30 dB:  +4.8 dB
a bass of -20 dB:  -0.5 dB
a bass of -10 dB:  -0.5 dB
a bass of   0 dB:  -0.5 dB
```

The band gets the sound from the filters, 20 dB softer than you hear it. So write each
threshold 20 dB lower: the example says -48 and means -28. Its range is 6 dB, about what
the filters add; with more, loud bass would end up softer than it came. All the parts must
live as long as the cascade.

For more bands, `examples/contour_two.cpp` holds two, in stereo, and holds one of them
less while it plays.

## When it goes wrong

`prepare` takes 10000 to 192000 samples a second and knobs from 0 to 1. For anything else
it returns a `vtr::contour::error`; `show` prints what `describe` says of it.

<!-- example: examples/contour_refused.cpp#settings -->
```cpp
show("44100 samples a second", contour::prepare(44100));
show("8000, as on a telephone", contour::prepare(8000));
show("a bass of 11", contour::prepare(48000, {.bass = 11}));
```

<!-- output: examples/contour_refused.out -->
```text
44100 samples a second   fine
8000, as on a telephone  the sample rate is not between 10 kHz and 192 kHz
a bass of 11             a knob is not between 0 and 1
```

A failure while the sound runs is the cascade's, as its guide shows. If that says
`stage_failure`, the band refused: `bass.last_fault()` has the cause.

## Testing your program

The same settings give the same filters. Send three tones through your program, one low,
one in the middle and one high, and compare how loud they come out: that finds knobs that
are swapped or turned the wrong way. Silence must stay silence.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The sound is there, and the bass can hold itself back. The
two knobs are those of a circuit, not of a listener. The circuit's idea is from a patent
and its parts are assumed: this is no copy of a product.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `const auto filters = vtr::contour::prepare(rate, {.bass = 0.3, .treble = 0.02});`
  breaks 2: 0.02 is nearly all the treble there is. Wanted:
  `{.bass_db = 5, .treble_db = 6}`.
- `return {.bass = std::pow(bass / 10, 4), .treble = std::pow(1 - treble / 10, 3)};`
  breaks 5: a function that turns the knobs the right way round. Wanted: knobs that go up
  when turned up, evenly.
- `if (!contour.bind(*filters, 1, {states, scratch}, 1, 10)) // the filters take 20 dB away`
  breaks 1: a volume that belongs to the filters, and that the program must know. Wanted:
  filters that leave the middle as it is.
- `if (!contour.bind(*filters, 1, {states, scratch}, 1, 10, {&bass}))` breaks 1: nine
  objects in three libraries for "not too much bass". Wanted:
  `contour::enhancer<2> sound(rate, {.bass_db = 6, .hold = true});`.
- Held by the release check: `tests/dynamics.cpp`, `tests/test.cpp`.
