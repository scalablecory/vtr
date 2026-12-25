# Target programs of decision 0247 (audio and signals)

Written before the libraries, so none of them builds yet. This file is removed before the
branch is handed over; each program is then its component's example. They were checked as
C++ against declarations without bodies (GCC 14 and Clang 20), so the calls fit together.

## Part one

### A recording made better: libraries/media/audio/examples/audio_voice.cpp

```cpp
// Makes a recording of a voice better: no rumble, even, and a little louder.
#include <chrono>
#include <cstdio>
#include <vtr/audio/chain.hpp>
#include <vtr/wav/file.hpp>

namespace audio = vtr::audio;
namespace wav = vtr::wav;
using namespace vtr::audio::literals;
using namespace std::chrono_literals;

int main() {
  auto talk = wav::load("talk.wav");
  if (!talk) {
    std::printf("talk.wav: %s\n", describe(talk.error()));
    return 1;
  }

  const auto better = audio::apply(
      *talk, audio::high_pass(80_Hz),
      audio::compressor{.threshold = -24_dB, .ratio = 4, .attack = 5ms}, audio::gain(6_dB));
  if (!better) { // a filter that this recording's sample rate cannot have, for example
    std::printf("talk.wav: %s\n", describe(better.error()));
    return 1;
  }

  const auto saved = wav::save("better.wav", *talk);
  if (!saved) {
    std::printf("better.wav: %s\n", describe(saved.error()));
    return 1;
  }
  std::printf("better.wav: %.1f seconds\n", talk->seconds());
}
```

### A recording of any length: libraries/media/audio/examples/audio_concert.cpp

```cpp
// The same for a concert that is longer than the memory is large. Writes 16 bits, for a
// player that knows nothing else.
#include <cstdio>
#include <span>
#include <vtr/audio/chain.hpp>
#include <vtr/wav/file.hpp>

namespace audio = vtr::audio;
namespace wav = vtr::wav;
using namespace vtr::audio::literals;

int main() {
  auto concert = wav::open("concert.wav");
  if (!concert) {
    std::printf("concert.wav: %s\n", describe(concert.error()));
    return 1;
  }

  auto clean = audio::chain_for(*concert, audio::high_pass<4>(30_Hz), audio::notch(50_Hz, 10),
                                audio::high_shelf(8_kHz, 2_dB));
  if (!clean) { // "the high shelf at 8000 Hz needs more than 16000 samples a second, ..."
    std::printf("concert.wav: %s\n", describe(clean.error()));
    return 1;
  }
  const auto saved = wav::save("clean.wav", *concert, {.format = wav::pcm16},
                               [&](std::span<float> block) { clean->process(block); });
  if (!saved) {
    std::printf("clean.wav: %s\n", describe(saved.error()));
    return 1;
  }
  if (saved->cut_off)
    std::puts("concert.wav ends too early: clean.wav has what was there");
  if (saved->clipped > 0)
    std::printf("%llu samples were too loud and are cut\n", (unsigned long long)saved->clipped);
}
```

### An effect in an audio callback: libraries/media/audio/examples/audio_telephone.cpp

```cpp
// A voice on an old telephone, and a knob between the voice and the telephone. `play` is
// what a sound card calls for each block: it does not allocate, lock or throw.
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <span>
#include <vtr/audio/chain.hpp>

namespace audio = vtr::audio;
using namespace vtr::audio::literals;

std::atomic<float> knob = 1; // another thread turns it, from 0 to 1

audio::chain telephone{audio::stereo(48000), audio::high_pass(300_Hz), audio::low_pass(3.4_kHz),
                       [](double x) noexcept { return x / (1 + std::fabs(x)); }, // the carbon
                       audio::gain(6_dB)};

void play(std::span<float> block) noexcept {
  telephone.set_strength(knob); // glides there
  telephone.process(block);
}

int main() {
  std::array<float, 2 * 480> block;
  for (int n = 0; n < 100; ++n) {
    if (n == 50)
      knob = 0.5F;
    for (std::size_t i = 0; i < block.size(); ++i)
      block[i] = float(0.5 * std::sin(0.02 * double(n * 480 + i / 2)));
    play(block);
  }
  std::printf("left %.2f, right %.2f\n", double(block[958]), double(block[959]));
}
```

### Five sounds of a radio: libraries/media/audio/examples/audio_presets.cpp

```cpp
// A radio with five sounds. A press counts at any time, the last one wins, and none clicks.
#include <array>
#include <cmath>
#include <cstdio>
#include <vtr/audio/chain.hpp>

namespace audio = vtr::audio;
using namespace vtr::audio::literals;

int main() {
  const struct {
    const char* name;
    audio::filter<> sound;
  } presets[]{{"flat", audio::peak(1_kHz, 0_dB)},
              {"warm", audio::low_shelf(200_Hz, 6_dB)},
              {"voice", audio::peak(2.5_kHz, 8_dB)},
              {"soft", audio::high_shelf(6_kHz, -12_dB)},
              {"radio", audio::band_pass(1_kHz, 0.5)}};

  audio::chain radio{audio::mono(48000), presets[0].sound};
  std::array<float, 48> block; // a thousandth of a second
  for (int n = 0; n < 1000; ++n) {
    if (n % 7 == 0) { // someone cannot decide
      const auto& next = presets[n / 7 % 5];
      if (const auto done = radio.set(next.sound); !done)
        std::printf("%s: %s\n", next.name, describe(done.error()));
    }
    for (std::size_t i = 0; i < block.size(); ++i)
      block[i] = float(0.3 * std::sin(0.03 * double(n * 48 + i)));
    radio.process(block);
  }
}
```

### An effect of one's own: libraries/media/audio/examples/audio_tremolo.cpp

```cpp
// An effect that the library does not have: a guitar amplifier's tremolo, which turns the
// volume up and down four times a second.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <span>
#include <vtr/audio/chain.hpp>

namespace audio = vtr::audio;
using namespace vtr::audio::literals;

class tremolo {
public:
  // Once, when the chain is made.
  void start(double rate, unsigned channels) noexcept {
    step_ = 2 * 3.14159265358979 * 4 / rate;
    channels_ = channels;
  }
  // For each piece: whole frames, left and right side by side.
  void process(std::span<double> frames) noexcept {
    for (; !frames.empty(); frames = frames.subspan(channels_)) {
      const double volume = 0.7 + 0.3 * std::sin(turn_);
      for (double& sample : frames.first(channels_))
        sample *= volume;
      turn_ = std::fmod(turn_ + step_, 2 * 3.14159265358979);
    }
  }

private:
  double step_ = 0, turn_ = 0;
  unsigned channels_ = 1;
};

int main() {
  audio::chain amplifier{audio::stereo(48000), audio::high_pass(60_Hz), tremolo{},
                         audio::gain(-3_dB)};
  std::array<float, 2 * 4800> block; // a tenth of a second
  for (int n = 0; n < 5; ++n) {
    for (std::size_t i = 0; i < block.size(); ++i)
      block[i] = float(0.5 * std::sin(0.0288 * double(n * 4800 + i / 2)));
    amplifier.process(block);
    std::printf("%.2f\n", double(*std::max_element(block.begin(), block.end())));
  }
}
```

### A sound made and written: libraries/media/wav/examples/wav_chime.cpp

```cpp
// Writes chime.wav: three bell notes, ready to play.
#include <cmath>
#include <cstdio>
#include <numbers>
#include <vtr/wav/file.hpp>

namespace wav = vtr::wav;

int main() {
  wav::sound chime(wav::mono(48000), 2); // two seconds of silence
  std::size_t start = 0;
  for (const double pitch : {523.25, 659.25, 783.99}) { // C, E, G
    for (std::size_t i = start; i < chime.samples.size(); ++i) {
      const double t = double(i - start) / chime.rate;
      chime.samples[i] +=
          float(0.3 * std::sin(2 * std::numbers::pi * pitch * t) * std::exp(-4 * t));
    }
    start += 9600; // the next note, 0.2 seconds later
  }

  if (const auto saved = wav::save("chime.wav", chime); !saved) {
    std::printf("chime.wav: %s\n", describe(saved.error()));
    return 1;
  }
  std::puts("chime.wav: 2 seconds");
}
```

### A look into any file: libraries/media/wav/examples/wav_meter.cpp

```cpp
// Tells what a WAV file holds, how long it plays and how loud it gets. A file that is cut
// off is read to where it ends, and the program says so.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <span>
#include <vtr/wav/file.hpp>

namespace wav = vtr::wav;

int main(int argc, char** argv) {
  if (argc != 2) {
    std::puts("usage: wav_meter FILE");
    return 1;
  }
  auto file = wav::open(argv[1]);
  if (!file) {
    std::printf("cannot read it: %s\n", describe(file.error()));
    return 1;
  }
  std::printf("%u channel(s), %.0f Hz, %s\n", file->channels(), file->rate(),
              name(file->info().encoding));

  float peak = 0;
  const auto end = file->each_block([&](std::span<const float> block) {
    for (const float sample : block)
      peak = std::max(peak, std::fabs(sample));
  });
  std::printf("%.2f seconds, peak %.1f dB\n", double(file->frames_read()) / file->rate(),
              20 * std::log10(double{peak}));
  if (!end)
    std::printf("then it stops: %s\n", describe(end.error()));
}
```

### Sound from a pipe, to 8 bits: libraries/media/audio-sample/examples/sample_pipe.cpp

```cpp
// Takes 24-bit sound from a pipe and writes 8 bits with dither: a quiet passage hisses a
// little and stays music. The pipe gives pieces of any size.
#include <array>
#include <cstdio>
#include <span>
#include <vtr/audio_sample/decoder.hpp>
#include <vtr/audio_sample/dither.hpp>

namespace samples = vtr::audio_sample;

int main() {
  samples::decoder in(samples::format::pcm_s24); // keeps the part of a sample
  samples::dither noise;
  std::array<std::byte, 1000> piece; // 333 samples and a third
  std::array<float, 334> sound;
  std::array<std::byte, 334> small;
  while (const auto got = std::fread(piece.data(), 1, piece.size(), stdin)) {
    const auto block = in.feed(std::span(piece).first(got), sound);
    if (!block) {
      std::fprintf(stderr, "%s\n", describe(block.error()));
      return 1;
    }
    const auto done = encode(samples::format::pcm_u8, *block, small, noise);
    if (!done || std::fwrite(small.data(), 1, done->bytes, stdout) != done->bytes)
      return 1;
  }
  if (in.pending() > 0) {
    std::fputs("the sound ended inside a sample\n", stderr);
    return 1;
  }
}
```

### An equalizer and its curve: libraries/media/filter-design/examples/design_equalizer.cpp

```cpp
// An equalizer of three filters that people ask for by name, and its curve.
#include <array>
#include <cstdio>
#include <vtr/filter_design/named.hpp>
#include <vtr/filter_design/response.hpp>

namespace design = vtr::filter_design;

int main() {
  const double rate = 48000;
  const auto rumble = design::high_pass(rate, {.hz = 40});
  const auto warmth = design::low_shelf(rate, {.hz = 200, .db = 4});
  const auto boom = design::peaking(rate, {.hz = 100, .q = 2, .db = -6});
  if (!rumble || !warmth || !boom) {
    std::puts("a filter that this sample rate cannot have");
    return 1;
  }
  const std::array equalizer{*rumble, *warmth, *boom};
  for (const double hz : {20, 40, 100, 200, 1000, 10000})
    std::printf("%6.0f Hz %6.1f dB\n", hz, design::response_db(equalizer, rate, hz));
}
```

### A heartbeat without the mains: libraries/media/signal-filter/examples/filter_heart.cpp

```cpp
// A heartbeat, 500 samples a second, through the hum of the mains: 50 Hz, then 60 Hz after
// a journey. The filter is changed while it runs.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <vtr/filter_design/named.hpp>
#include <vtr/signal_filter/chain.hpp>

namespace design = vtr::filter_design;

int main() {
  const double rate = 500;
  const auto europe = design::notch(rate, {.hz = 50, .q = 5});
  const auto america = design::notch(rate, {.hz = 60, .q = 5});
  if (!europe || !america)
    return 1;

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
  std::printf("off by %.2f at most\n", worst);
}
```

### A voice evened out: libraries/media/gain-curve/examples/curve_voice.cpp

```cpp
// Evens out a recording of someone who whispers, talks and shouts: one gain for each tenth
// of a second. Silence needs no line of its own.
#include <cmath>
#include <cstdio>
#include <vector>
#include <vtr/gain_curve/compression.hpp>

namespace curve = vtr::gain_curve;

double level_db(const std::vector<float>& block) {
  double sum = 0;
  for (const float sample : block)
    sum += double(sample) * sample;
  return 10 * std::log10(sum / double(block.size())); // minus infinity for silence
}

int main() {
  const auto voice = curve::prepared_compression::prepare(
      {.threshold_db = -40, .ratio = 3, .knee_db = 10, .range_db = 40, .makeup_db = 18});
  if (!voice) {
    std::printf("%s\n", describe(voice.error()));
    return 1;
  }
  const struct {
    const char* name;
    double loudness;
  } parts[]{{"a pause", 0}, {"a whisper", 0.005}, {"talking", 0.06}, {"a shout", 0.9}};
  for (const auto& part : parts) {
    std::vector<float> block(4800);
    for (std::size_t i = 0; i < block.size(); ++i)
      block[i] = float(part.loudness * std::sin(0.03 * double(i)));
    const double before = level_db(block);
    const double factor = voice->gain(before);
    for (float& sample : block)
      sample *= float(factor);
    std::printf("%-10s %5.0f dB %5.0f dB\n", part.name, before, level_db(block));
  }
}
```

### A needle and the beats: libraries/media/signal-envelope/examples/envelope_needle.cpp

```cpp
// The needle of a tape recorder, and the beats of a drum, over blocks of stereo.
#include <array>
#include <cmath>
#include <cstdio>
#include <span>
#include <vtr/signal_envelope/follower.hpp>

namespace envelope = vtr::signal_envelope;

int main() {
  const double rate = 48000;
  envelope::follower needle(rate, {.rise_seconds = 0.3, .fall_seconds = 0.3});
  envelope::follower now(rate, {.rise_seconds = 0.002, .fall_seconds = 0.05});
  envelope::follower lately(rate, {.rise_seconds = 0.2, .fall_seconds = 0.4});

  int beats = 0;
  bool loud = false;
  std::array<float, 2 * 480> block;
  for (int n = 0; n < 400; ++n) {
    for (std::size_t i = 0; i < block.size(); ++i) {
      const double t = std::fmod(double(n * 480 + i / 2) / rate, 0.5); // two a second
      block[i] = float(0.7 * std::exp(-20 * t) * std::sin(400 * t));
    }
    needle.follow(block, 2); // two channels, the louder one counts
    now.follow(block, 2);
    lately.follow(block, 2);
    const bool hit = now.level_db() > lately.level_db() + 6;
    beats += hit && !loud;
    loud = hit;
    if (n % 100 == 99)
      std::printf("needle %5.1f dB\n", needle.level_db());
  }
  std::printf("%d beats in 4 seconds\n", beats);
}
```

## Part two

### Two songs, one loudness: libraries/media/audio-meter/examples/meter_match.cpp

```cpp
// Brings two songs to -16 LUFS, so that nobody reaches for the volume between them, unless
// that would push a peak over -1 dB.
#include <algorithm>
#include <cstdio>
#include <vtr/audio/chain.hpp>
#include <vtr/audio/loudness.hpp>
#include <vtr/wav/file.hpp>

namespace audio = vtr::audio;
using namespace vtr::audio::literals;

int main() {
  const struct {
    const char *from, *to;
  } songs[]{{"first.wav", "first-even.wav"}, {"second.wav", "second-even.wav"}};
  for (const auto& [from, to] : songs) {
    auto song = vtr::wav::load(from);
    if (!song) {
      std::printf("%s: %s\n", from, describe(song.error()));
      return 1;
    }
    const auto loudness = audio::loudness_of(*song);
    if (!loudness) {
      std::printf("%s: too quiet or too short to have a loudness\n", from);
      continue;
    }
    const audio::decibels peak = audio::true_peak_of(*song);
    const audio::decibels change = std::min(-16_LUFS - *loudness, -1_dB - peak);
    if (const auto done = audio::apply(*song, audio::gain(change)); !done) {
      std::printf("%s: %s\n", from, describe(done.error()));
      return 1;
    }
    std::printf("%s: %.1f LUFS, peak %.1f dB, changed by %.1f dB\n", from, loudness->value,
                peak.value, change.value);
    if (const auto saved = vtr::wav::save(to, *song); !saved) {
      std::printf("%s: %s\n", to, describe(saved.error()));
      return 1;
    }
  }
}
```

### A live meter: libraries/media/audio-meter/examples/meter_live.cpp

```cpp
// The numbers that a studio watches, one call for each block.
#include <array>
#include <cmath>
#include <cstdio>
#include <vtr/audio_meter/loudness.hpp>
#include <vtr/audio_meter/meter.hpp>

namespace meters = vtr::audio_meter;

int main() {
  const auto form = meters::stereo(48000);
  meters::loudness loudness(form);
  meters::true_peak peak(form);
  meters::meter level(form);

  std::array<float, 2 * 480> block;
  for (int n = 0; n < 500; ++n) {
    for (std::size_t i = 0; i < block.size(); ++i)
      block[i] = float(0.1 * std::sin(0.13 * double(n * 480 + i / 2)));
    loudness.process(block);
    peak.process(block);
    level.process(block);
  }
  if (const auto now = loudness.momentary(), whole = loudness.integrated(); now && whole)
    std::printf("now %.1f LUFS, all of it %.1f LUFS\n", now->value, whole->value);
  std::printf("peak %.1f dB, left %.1f dB on average\n", peak.read().value, level.read(0).rms_db());
}
```

### Rain, then birds: libraries/media/audio/examples/audio_fade.cpp

```cpp
// Plays rain over and over, fades to birds in two seconds, and to silence at the end.
#include <array>
#include <chrono>
#include <cstdio>
#include <vtr/audio/player.hpp>
#include <vtr/wav/file.hpp>

namespace audio = vtr::audio;
using namespace std::chrono_literals;

int main() {
  const auto rain = vtr::wav::load("rain.wav"), birds = vtr::wav::load("birds.wav");
  if (!rain || !birds) {
    std::printf("%s\n", describe(rain ? birds.error() : rain.error()));
    return 1;
  }

  audio::player garden(audio::stereo(48000));
  if (const auto on = garden.play(*rain, {.again = true}); !on) {
    std::printf("rain.wav: %s\n", describe(on.error())); // another sample rate, for example
    return 1;
  }

  std::array<float, 2 * 480> block; // what the sound card asks for, a hundredth of a second
  for (int n = 0; garden.playing(); ++n) {
    if (n == 500 && !garden.fade_to(*birds, 2s))
      return 1;
    if (n == 1500)
      garden.stop(3s);
    garden.fill(block);
  }
}
```

### A bass line in a room that booms: libraries/media/audio-dynamics/examples/band_first.cpp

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

### More bass, more air: libraries/media/contour/examples/contour_first.cpp

```cpp
// The band made better: 5 dB of bass, 4 of treble, and the bass held back where it is loud.
#include <cstdio>
#include <vtr/audio/chain.hpp>
#include <vtr/contour/enhancer.hpp>
#include <vtr/wav/file.hpp>

int main() {
  auto band = vtr::wav::load("band.wav");
  if (!band) {
    std::printf("band.wav: %s\n", describe(band.error()));
    return 1;
  }
  const auto better =
      vtr::audio::apply(*band, vtr::contour::enhancer{.bass_db = 5, .treble_db = 4, .hold = true});
  if (!better) {
    std::printf("band.wav: %s\n", describe(better.error()));
    return 1;
  }
  if (const auto saved = vtr::wav::save("better.wav", *band); !saved) {
    std::printf("better.wav: %s\n", describe(saved.error()));
    return 1;
  }
}
```
