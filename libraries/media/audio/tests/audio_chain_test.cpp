// What a chain promises for every sound: the same samples in any pieces, finite ones, and
// nothing that an audio thread cannot have.
#include "signals.hpp"
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <new>
#include <utility>
#include <vector>
#include <vtr/audio/band.hpp>
#include <vtr/audio/chain.hpp>
#include <vtr/audio/player.hpp>
#include <vtr/audio_sample/sound.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

// Every allocation of this program goes through here, and is counted.
namespace {
std::atomic<unsigned> allocations = 0;
}
[[gnu::noinline]] void* operator new(std::size_t size) {
  ++allocations;
  if (void* made = std::malloc(size == 0 ? 1 : size))
    return made;
  throw std::bad_alloc();
}
[[gnu::noinline]] void operator delete(void* memory) noexcept { std::free(memory); }
[[gnu::noinline]] void operator delete(void* memory, std::size_t) noexcept { std::free(memory); }

namespace audio = vtr::audio;
using namespace vtr::audio::literals;
using signals::tone;

namespace {
constexpr float infinity = std::numeric_limits<float>::infinity();
constexpr float not_a_number = std::numeric_limits<float>::quiet_NaN();
constexpr float most = std::numeric_limits<float>::max();

// One of everything, for two channels.
auto everything() {
  return audio::chain{audio::stereo(48000),
                      audio::high_pass<4>(80_Hz),
                      audio::peak(1_kHz, 6_dB),
                      audio::compressor{.threshold = -20_dB, .attack = audio::duration(0.001)},
                      [](double x) noexcept { return x / (1 + (x < 0 ? -x : x)); },
                      audio::gain(-1_dB)};
}

std::vector<float> noise(std::size_t samples) {
  std::vector<float> made(samples);
  std::uint32_t state = 1;
  for (float& sample : made) {
    state = state * 1664525u + 1013904223u;
    sample = static_cast<float>(static_cast<std::int32_t>(state)) * 0x1p-31F;
  }
  return made;
}

// An effect of a program's, which writes down what it is called with.
struct watcher {
  struct seen {
    double rate = 0;
    unsigned channels = 0, calls = 0;
    std::size_t least = 1000, most = 0, uneven = 0;
  }* log;
  void start(double rate, unsigned channels) noexcept {
    log->rate = rate;
    log->channels = channels;
  }
  void process(std::span<double> frames) noexcept {
    ++log->calls;
    log->least = std::min(log->least, frames.size());
    log->most = std::max(log->most, frames.size());
    log->uneven += frames.size() % 2;
  }
};
struct spoiler { // gives what no effect should, in its first block
  bool done = false;
  void process(std::span<double> frames) noexcept {
    if (std::exchange(done, true))
      return;
    frames[0] = std::numeric_limits<double>::infinity();
    frames[1] = -1e200;
  }
};
struct may_throw {
  double operator()(double x) const { return x; }
};

template <class Source, class... Effects>
concept makes_chain =
    requires(Source source, Effects... effects) { audio::chain{source, effects...}; };
} // namespace

TEST_CASE("audio: a sound comes out with the same bits whatever pieces it goes in") {
  const auto sound = noise(2 * 5000);
  const auto run = [&](auto pieces) {
    auto chain = everything();
    auto made = sound;
    for (std::span<float> left(made); !left.empty();) {
      const auto piece = left.first(std::min(left.size(), 2 * pieces(left.size())));
      left = left.subspan(piece.size());
      CHECK_EQ(chain.process(piece), 0u);
      // Settings change at fixed frames: these are not those of the pieces.
      const auto done = (made.size() - left.size()) / 2;
      if (done == 1000)
        CHECK(chain.set(audio::peak(2_kHz, -6_dB)));
      if (done == 2000) {
        CHECK(chain.set(audio::gain(2_dB)));
        CHECK(chain.set(audio::compressor{.threshold = -30_dB, .makeup = 3_dB}));
        chain.set_strength(0.25);
      }
    }
    return made;
  };
  // Every way passes frames 1000 and 2000.
  const auto whole = run([](std::size_t) { return std::size_t{1000}; });
  CHECK(whole != sound);
  CHECK(run([](std::size_t) { return std::size_t{1}; }) == whole);
  CHECK(run([](std::size_t) { return std::size_t{8}; }) == whole);
  CHECK(run([](std::size_t left) {
          return left % 2000 == 0 ? std::size_t{65} : std::size_t{85};
        }).size() == whole.size()); // 65 + 11 * 85 = 1000
  CHECK(run([](std::size_t left) {
          return left % 2000 == 0 ? std::size_t{65} : std::size_t{85};
        }) == whole);
}

TEST_CASE("audio: a sample that is no number is silence, and is counted") {
  auto chain = everything(), silent = everything();
  auto sound = noise(2 * 100), wanted = sound;
  sound[10] = not_a_number;
  sound[21] = infinity;
  sound[30] = -infinity;
  wanted[10] = wanted[21] = wanted[30] = 0;
  CHECK_EQ(chain.process(sound), 3u);
  CHECK_EQ(silent.process(wanted), 0u);
  CHECK(sound == wanted);
  // Mixed with the sound as it came, which holds the same sample, it still counts once.
  chain.set_strength(0.5);
  sound = {not_a_number, 0.5F};
  CHECK_EQ(chain.process(sound), 1u);
  CHECK(std::isfinite(sound[0]));
}

TEST_CASE("audio: what grows beyond a float is the largest one, and is counted") {
  audio::chain loud{audio::mono(48000), audio::gain(20_dB)};
  std::vector<float> sound{most, -most, 1};
  CHECK_EQ(loud.process(sound), 2u);
  CHECK(sound[0] == most);
  CHECK(sound[1] == -most);
  CHECK(sound[2] == 10);
  // It may pass there between two effects.
  audio::chain back{audio::mono(48000), audio::gain(100_dB), audio::gain(-100_dB)};
  sound = {most / 2, 1};
  CHECK_EQ(back.process(sound), 0u);
  CHECK(std::fabs(sound[0] / (most / 2) - 1) < 1e-6F);
}

TEST_CASE("audio: 32 effects that each make a sample the largest possible stay finite") {
  const auto loudest = audio::peak(1_kHz, 120_dB, 1000);
  auto chain = [&]<std::size_t... I>(std::index_sequence<I...>) {
    return audio::chain{audio::mono(48000), ((void)I, loudest)...};
  }(std::make_index_sequence<32>());
  for (int n = 0; n < 200; ++n) {
    auto block = tone(48000, 1000, 3e38, 480, 1, static_cast<std::size_t>(n) * 480);
    chain.process(block);
    for (const float sample : block)
      REQUIRE(std::isfinite(sample));
  }
  std::vector<float> after(48000 * 2);
  chain.process(after);
  for (const float sample : after)
    REQUIRE(std::isfinite(sample));
}

TEST_CASE("audio: an empty block does nothing, and half a frame panics") {
  auto chain = everything();
  CHECK_EQ(chain.process({}), 0u);
  std::vector<float> block(3);
  CHECK(vtr::testing::panics([&] { chain.process(block); }));
  CHECK(!vtr::testing::panics([&] { chain.process(std::span(block).first(2)); }));
}

TEST_CASE("audio: the program's own effect gets whole frames, 64 at most, and the form once") {
  watcher::seen log;
  audio::chain chain{audio::stereo(44100), watcher{&log}};
  CHECK_EQ(log.rate, 44100.0);
  CHECK_EQ(log.channels, 2u);
  std::vector<float> sound(2 * 1000, 0.5F);
  chain.process(sound);
  CHECK_EQ(log.least, 2u * (1000 % 64));
  CHECK_EQ(log.most, 2u * 64);
  CHECK_EQ(log.uneven, 0u);
  CHECK_EQ(log.calls, 16u);
  CHECK(sound == std::vector<float>(2 * 1000, 0.5F));
}

TEST_CASE("audio: what the program's own effect gives is made finite, and is counted") {
  audio::chain chain{audio::mono(48000), spoiler{}, audio::high_pass(80_Hz)};
  std::vector<float> sound(64, 0.5F);
  CHECK(chain.process(sound) >= 2);
  for (const float sample : sound)
    REQUIRE(std::isfinite(sample));
  // The high-pass behind it has kept nothing that lasts.
  std::vector<float> after(48000);
  CHECK_EQ(chain.process(after), 0u);
  CHECK(after.back() == 0);
}

TEST_CASE("audio: a strength of 0 is the sound as it came, and 1 the effects alone") {
  const auto sound = noise(2 * 4000);
  auto off = everything(), on = everything(), half = everything();
  off.set_strength(-3); // the nearer end
  half.set_strength(0.5);
  half.set_strength(std::numeric_limits<double>::quiet_NaN()); // changes nothing
  auto dry = sound, wet = sound, both = sound;
  off.process(dry);
  on.process(wet);
  half.process(both);
  // It glides there in 20 ms, 960 frames.
  CHECK(dry[0] != sound[0]);
  CHECK(dry[2 * 958] != sound[2 * 958]);
  for (std::size_t i = 2 * 960; i < sound.size(); ++i) {
    REQUIRE(dry[i] == sound[i]);
    REQUIRE(std::fabs(both[i] - (sound[i] + wet[i]) / 2) < 1e-6F);
  }
  // Back to 1 and above: the effects have run on, and are what they would have been.
  off.set_strength(7);
  dry = wet = sound;
  off.process(dry);
  on.process(wet);
  for (std::size_t i = 2 * 960; i < sound.size(); ++i)
    REQUIRE(dry[i] == wet[i]);
  // Nothing at all is left of an effect, however loud it is.
  audio::chain loud{audio::mono(48000), audio::gain(120_dB), audio::gain(120_dB)};
  loud.set_strength(0);
  std::vector<float> steady(1000, 0.25F);
  loud.process(steady);
  CHECK(steady[958] > 1);
  CHECK(steady[960] == 0.25F);
}

TEST_CASE("audio: a chain is made only of a form that the program wrote") {
  CHECK(makes_chain<audio::layout<2>, audio::gain>);
  CHECK(!makes_chain<vtr::audio_sample::sound, audio::gain>);
  CHECK(!makes_chain<audio::form, audio::gain>);
  // A number is no gain: 0.5 could be half as loud, or half a decibel.
  CHECK(!std::is_constructible_v<audio::gain, double>);
  CHECK(!std::is_constructible_v<audio::gain, vtr::audio_sample::hertz>);
}

TEST_CASE("audio: the constructor throws for a pitch that the rate cannot have") {
  const auto make = [](double rate, audio::hertz at) -> int {
    try {
      const audio::chain chain{audio::mono(rate), audio::low_pass(at)};
      return chain.form().rate == rate ? 0 : 1;
    } catch (const vtr::invalid_argument& why) {
      return why.is(audio::error::pitch) ? 2 : why.is(audio::error::rate) ? 3 : 4;
    }
  };
  int (*volatile call)(double, audio::hertz) = make;
  CHECK_EQ(call(8000, audio::hertz(3999)), 0);
  CHECK_EQ(call(8000, 4_kHz), 2);
  CHECK_EQ(call(0.5, audio::hertz(0.1)), 3);
  CHECK_EQ(call(1, audio::hertz(0.1)), 0);
  CHECK_EQ(call(1e7, audio::hertz(0.1)), 0);
  CHECK_EQ(call(1.1e7, 4_kHz), 3);
}

TEST_CASE("audio: a chain for a file has room for 8 channels, whatever the file has") {
  vtr::audio_sample::sound sound;
  for (unsigned channels = 1; channels <= 9; ++channels) {
    sound.channels = channels;
    sound.samples.assign(std::size_t{channels} * 4, 1);
    const auto done = audio::apply(sound, audio::gain(-20_dB));
    CHECK_EQ(done.has_value(), channels <= 8);
    CHECK(std::fabs(sound.samples.back() - (channels <= 8 ? 0.1F : 1.F)) < 1e-6F);
  }
}

TEST_CASE("audio: a refusal leaves the whole sound as it was") {
  vtr::audio_sample::sound sound(audio::stereo(8000), 0.01);
  sound.samples.assign(sound.samples.size(), 0.5F);
  const auto before = sound.samples;
  const auto high = audio::apply(sound, audio::gain(6_dB), audio::low_pass(5_kHz));
  REQUIRE(!high);
  CHECK(high.error().why == audio::error::pitch);
  sound.samples.pop_back();
  const auto odd = audio::apply(sound, audio::gain(6_dB));
  REQUIRE(!odd);
  CHECK(odd.error().why == audio::error::partial_frame);
  sound.samples.push_back(0.5F);
  CHECK(sound.samples == before);
  sound.samples[3] = not_a_number;
  const auto done = audio::apply(sound, audio::gain(6_dB));
  REQUIRE(done);
  CHECK_EQ(done->replaced, 1u);
  CHECK(sound.samples[3] == 0);
  sound.samples.clear();
  CHECK(audio::apply(sound, audio::gain(6_dB)));
}

TEST_CASE("audio: nothing on the audio thread allocates, and none of it can throw") {
  auto chain = everything();
  auto sound = noise(2 * 4800);
  static_assert(noexcept(chain.process(std::span<float>())));
  static_assert(noexcept(chain.set(audio::gain(1_dB))));
  static_assert(noexcept(chain.set_strength(1)));
  const unsigned before = allocations;
  chain.process(sound);
  const bool good = chain.set(audio::peak(2_kHz, 3_dB)) && chain.set(audio::gain(0_dB)) &&
                    chain.set(audio::high_pass<4>(100_Hz)) &&
                    chain.set(audio::compressor{.ratio = 8});
  chain.set_strength(0.5);
  chain.process(sound);
  const bool refused = !chain.set(audio::peak(30_kHz, 3_dB));
  CHECK_EQ(unsigned{allocations}, before);
  CHECK(good && refused);
  // An effect of the program's that may throw is refused, by a sentence, when it is built.
  CHECK(!std::is_nothrow_invocable_v<may_throw&, double>);
}

TEST_CASE("audio: a player and a held band do not allocate on the audio thread either") {
  audio::chain chain{audio::stereo(48000), audio::hold_back(100_Hz)};
  audio::player player(audio::stereo(48000));
  vtr::audio_sample::sound sound(audio::stereo(48000), 0.1);
  auto block = noise(2 * 4800);
  const unsigned before = allocations;
  bool good = player.play(sound, {.again = true}).has_value();
  player.fill(block);
  good = good && player.fade_to(sound, audio::duration(0.1)) && player.playing();
  player.fill(block);
  player.stop();
  player.fill(block);
  chain.process(block);
  good = good && chain.set(audio::hold_back(80_Hz, {.ratio = 8}));
  chain.process(block);
  CHECK_EQ(unsigned{allocations}, before);
  CHECK(good);
}

TEST_CASE("audio: a sound that dies away ends in nothing, not in numbers that are slow") {
  // The last effect sees what a `float` cannot show.
  double least = 1, last = 1;
  const auto watch = [&least, &last](double x) noexcept {
    last = std::fabs(x);
    least = last > 0 ? std::min(least, last) : least;
    return x;
  };
  audio::chain chain{audio::mono(48000), audio::low_pass(1_kHz), audio::peak(100_Hz, 6_dB), watch};
  std::vector<float> sound(48000);
  sound[0] = 1;
  chain.process(std::span(sound).first(65)); // blocks need not end where a state is settled
  chain.process(std::span(sound).subspan(65));
  CHECK(std::fabs(sound[100]) > 0);
  // The slowest pole, 1/e in about 100 samples, is at 1e-60 after some 14000 of them.
  CHECK(last == 0);
  CHECK(least > 1e-70);
  CHECK(least < 1e-55); // it did go that far down
}
