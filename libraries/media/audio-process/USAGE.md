# audio-process: put a sound through an effect

An equalizer, a telephone voice, a fuzz box: a row of filters, perhaps a trick of your own
behind them, a knob for how much of it, a knob for the volume. This library is the box
that they go into. It takes any number of filters and channels, in blocks of any size,
and does the same to a file as to a live sound.

![A guitar, wide from bass to treble, and beside it the same tune through a telephone: a
narrow band](examples/process_picture.svg)

## A first program

A guitar, and the same guitar over the telephone, in a file to play.

<!-- example: examples/process_first.cpp -->
```cpp
// Writes telephone.wav: a guitar plays a tune, and plays it again through a telephone.
#include <algorithm>
#include <array>
#include <cstdio>
#include <random>
#include <span>
#include <vector>
#include <vtr/audio_process/cascade.hpp>
#include <vtr/audio_sample/convert.hpp>
#include <vtr/filter_design/bands.hpp>
#include <vtr/wav/wav.hpp>

namespace audio = vtr::audio_process;

constexpr int rate = 48000; // samples a second

// Eight plucked strings: each is a burst of noise that runs in a loop and grows softer.
std::vector<float> guitar() {
  std::vector<float> sound(2 * rate);
  std::minstd_rand random;
  int start = 0;
  for (const int loop : {436, 291, 218, 173, 218, 291, 245, 218}) { // 110 Hz to 277 Hz
    std::vector<float> string(loop);
    for (float& point : string)
      point = float(random() % 2001) / 4000 - 0.25f;
    for (int i = start, at = 0; i < std::ssize(sound); ++i, at = (at + 1) % loop) {
      sound[i] += string[at];
      string[at] = 0.498f * (string[at] + string[(at + 1) % loop]);
    }
    start += rate / 4;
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
  // A telephone passes the middle of what we hear. Twice the same filter cuts more steeply.
  const auto band = vtr::filter_design::normalized_bandpass(rate, 1200, 0.8);
  if (!band)
    return 1;
  const std::array telephone{*band, *band};

  audio::cascade effect;
  std::array<audio::section_state, 2> states;                // one for each filter and channel
  std::array<double, 1> scratch;                             // one for each channel
  if (!effect.bind(telephone, 1, {states, scratch}, 1, 2.5)) // all of it, 2.5 times as loud
    return 1;

  auto tune = guitar();
  std::vector<float> called(tune.size());
  if (effect.process(tune, called).why == audio::reason::failed)
    return 1;
  tune.insert(tune.end(), called.begin(), called.end());
  if (!save("telephone.wav", tune))
    return 1;
  std::puts("telephone.wav: 4 seconds, the last 2 through the telephone");
}
```

<!-- output: examples/process_first.out -->
```text
telephone.wav: 4 seconds, the last 2 through the telephone
```

Play it: everyone knows that sound. `bind` takes the filters, the number of channels
and the memory to work in, and then two numbers with a default of 1: how much of the
effect, from 0 to 1, and the volume. The filters come from
[`filter-design`](../filter-design/USAGE.md). `cascade` only refers to them and to the two
arrays, so all three must live as long as it does. `process` reads one span and writes
another, or the same one. It returns what it did and `why` it stopped. With the
peaks of `filter-design` instead, the same box is an equalizer.

Link `vtr::audio-process`, and for the filters and the file `vtr::filter-design`,
`vtr::audio-sample` and `vtr::wav`. (`examples/process_picture.cpp` draws the picture.)

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Process a sound that never ends

A microphone gives blocks of one size, and the sound card takes another. `process` does as
much as fits, and says how much that was, in frames: one sample for each channel. The
filters remember what came before, so a cut between blocks is not heard. Here the sound is
stereo, `effect` has two filters, and `audio` is short for `vtr::audio_process`.

<!-- example: examples/process_live.cpp#loop -->
```cpp
std::array<float, 480 * channels> packet; // the sound card takes 480 frames at a time
std::size_t filled = 0;                   // samples of it
for (int block = 0; block < 100; ++block) {
  std::array<float, 1000 * channels> arrived; // the microphone gives 1000
  for (std::size_t i = 0; i < arrived.size(); ++i)
    arrived[i] = float(0.5 * std::sin(0.05 * double(block * 1000 + i / channels)));

  for (std::span<const float> input = arrived; !input.empty();) {
    const auto done = effect.process(input, std::span(packet).subspan(filled));
    if (done.why == audio::reason::failed)
      return 1;
    input = input.subspan(done.consumed * channels);
    filled += done.produced * channels;
    if (filled == packet.size()) {
      send(packet);
      filled = 0;
    }
  }
}
```

<!-- output: examples/process_live.out -->
```text
208 packets sent, 160 frames wait for the next
```

A stereo effect binds a `section_state` for each filter *and* channel, here four, and a
`double` for each channel. Nothing allocates, throws or waits, so this may run where the
sound card calls. A third argument to `process` limits the frames of one call, for a
program with other things to do meanwhile.

The knobs are set at `bind`, and a new `bind` starts from silence, which can click. To
change an effect while it plays, go on to
[`audio-transition`](../audio-transition/USAGE.md).

## Build an effect of your own

A filter can only make what is there louder or softer. A fuzz box makes something new. An
effect stage is a class with four functions:

<!-- example: examples/process_fuzz.cpp#fuzz -->
```cpp
// Presses each sample against a soft ceiling. `drive` is how hard.
struct fuzz {
  double drive = 1;

  std::expected<void, audio::fault> process(std::span<double> frame) noexcept {
    for (double& sample : frame)
      sample = std::tanh(drive * sample);
    return {};
  }
  bool valid(std::size_t) const noexcept { return drive > 0; } // for any number of channels
  void reset() noexcept {}                                     // it remembers nothing
  bool aliases(const void*, std::size_t) const noexcept { return false; } // and borrows nothing
};
```

It is called once for each frame, in order, after the filters: a `double` for each
channel, to be changed in place. How much of the effect and the volume come after it; with
none of the effect, it is not called at all.
Return an error, such as `audio::error::stage_failure`, and the whole effect stops. A
stage that keeps an echo or an envelope clears it in `reset`, and tells in `aliases`
whether the bytes in question are memory that it uses. It goes in at `bind`:

<!-- example: examples/process_fuzz.cpp#bind -->
```cpp
audio::basic_cascade<fuzz> box;
const double mix = 0.85, volume = 0.5; // 15 % of the guitar stays as it was
if (!box.bind({&*middle, 1}, 1, {states, scratch}, mix, volume, fuzz{.drive = 8}))
  return 1;
```

<!-- output: examples/process_fuzz.out -->
```text
fuzz.wav: 3 seconds, three chords
a pure tone of 110 Hz comes out as
  110 Hz  100 %
  220 Hz    0 %
  330 Hz   17 %
  440 Hz    0 %
  550 Hz    4 %
  770 Hz    1 %
```

Those overtones are the sound of the thing: `tanh` adds the odd ones. A stage is chosen
when you compile, by the type of the cascade. A finished one, which holds
the bass in check, comes with [`contour`](../contour/USAGE.md).

## When it goes wrong

A failure stops the effect and stays: each later `process` returns the same one, until
`reset`, which also forgets the sound so far. The frames before it are done, and
`produced` says how many; this sound is mono, where a frame is a sample. For more
channels, multiply by their number.

<!-- example: examples/process_refused.cpp#why -->
```cpp
const char* why(audio::error e) {
  switch (e) {
  case audio::error::nonfinite_input:
    return "a sample is infinite, or not a number";
  case audio::error::malformed_view:
    return "a block does not hold whole frames";
  case audio::error::arithmetic_overflow:
  case audio::error::output_overflow:
    return "the sound has grown out of all bounds";
  default:
    return "the program uses the effect wrongly";
  }
}
```

<!-- example: examples/process_refused.cpp#block -->
```cpp
std::array<float, 6> block{0.1f, 0.2f, 0.3f, NAN, 0.5f, 0.6f};
std::span<float> left = block;
while (!left.empty()) {
  const auto done = effect.process(left, left);
  left = left.subspan(done.produced);
  if (done.why == audio::reason::failed) {
    std::printf("after %zu samples: %s\n", done.produced, why(done.detail.code));
    left[0] = 0; // silence for the bad one
    left = left.subspan(1);
    effect.reset(); // forgets the failure, and the sound before it
  }
}
```

<!-- output: examples/process_refused.out -->
```text
after 3 samples: a sample is infinite, or not a number
0.05 0.10 0.15 0.00 0.25 0.30
```

Each turn takes at least one sample off `left`, so the loop ends whatever is in the block.
`detail.channel` says which channel. A filter that is unstable, a short array, or two
spans that overlap by a part are refused too: the first two by `bind`, which returns a
`std::expected` with the `audio::error` and leaves the cascade as it was.

## Testing your program

With filters alone the result does not depend on how the sound is cut into blocks. A stage
of your own can break that, so run it once in one block and once in many, and compare. For
a filter, send a tone and compare its height; for a stage, call its `process` with a frame
of your own. Silence in is silence out, unless your stage makes sound.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

It does what a box for effects should, for one channel or many, live or from a file. What
it asks for in return shows on the outside: arrays, counts, and the order of six
arguments.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `if (!effect.bind(telephone, 1, {states, scratch}, 1, 2.5)) // all of it, 2.5 times as loud`
  breaks 2: two bare numbers that the reader needs a comment for. Wanted:
  `bind(telephone, {.channels = 1, .strength = 1, .gain = 2.5}, memory)`.
- `std::array<audio::section_state, sections.size() * channels> states;` breaks 1: the
  library knows this product, and the program works it out. Wanted:
  `audio::workspace<sections.size(), channels> memory;`.
- `bool aliases(const void*, std::size_t) const noexcept { return false; } // and borrows nothing`
  breaks 1: most effects borrow nothing, and must say so. Wanted: a stage that is only
  `process`, or only a function.
- `const double mix = 0.85, volume = 0.5; // 15 % of the guitar stays as it was` breaks 4:
  the two knobs that are turned most are fixed at `bind`. Wanted:
  `box.set_strength(0.5)`, which glides there, as
  [`audio-dynamics`](../audio-dynamics/USAGE.md) does with its own.
- Held by the release check: `tests/test.cpp`.
