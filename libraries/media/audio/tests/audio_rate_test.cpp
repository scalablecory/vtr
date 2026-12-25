// A chain that changes the sample rate: which effect runs at which rate, how many frames it
// takes and gives, and a whole sound that is made into another.
#include "signals.hpp"
#include <algorithm>
#include <cstdint>
#include <limits>
#include <new>
#include <string_view>
#include <vector>
#include <vtr/audio/limiter.hpp>
#include <vtr/audio/rate.hpp>
#include <vtr/audio_sample/sound.hpp>
#include <vtr/testing/testing.hpp>

namespace audio = vtr::audio;
using namespace vtr::audio::literals;
using audio::to_rate;
using signals::tone;
using vtr::audio_sample::sound;

namespace {
sound recording(double rate, std::vector<float> samples, unsigned channels = 1) {
  sound made;
  made.rate = rate;
  made.channels = channels;
  made.samples = std::move(samples);
  return made;
}
std::vector<float> noise(std::size_t samples, float size = 0.9F) {
  std::vector<float> made(samples);
  std::uint32_t state = 1;
  for (float& sample : made) {
    state = state * 1664525u + 1013904223u;
    sample = size * static_cast<float>(static_cast<std::int32_t>(state)) * 0x1p-31F;
  }
  return made;
}
// All that a chain gives for a sound that comes and goes in blocks of these sizes.
template <class Chain>
std::vector<float> convert(Chain& chain, std::span<const float> in, std::size_t piece,
                           std::size_t room) {
  const std::size_t channels = chain.form().channels;
  std::vector<float> all, block(room * channels);
  const auto keep = [&](std::size_t frames) {
    all.insert(all.end(), block.begin(),
               block.begin() + static_cast<std::ptrdiff_t>(frames * channels));
  };
  while (!in.empty()) {
    const auto step = chain.process(in.first(std::min(in.size(), piece * channels)), block);
    in = in.subspan(step.taken * channels);
    keep(step.given);
  }
  while (const std::size_t frames = chain.end(block))
    keep(frames);
  return all;
}
// The program's own effect: it writes down the rate it was started with.
struct listener {
  double* rate;
  void start(double at, unsigned) noexcept { *rate = at; }
  void process(std::span<double>) noexcept {}
};
// Memory that is never there.
template <class T>
struct nothing_left {
  using value_type = T;
  nothing_left() = default;
  template <class U>
  nothing_left(const nothing_left<U>&) {}
  T* allocate(std::size_t count) {
    if (count > 100)
      throw std::bad_alloc();
    return std::allocator<T>().allocate(count);
  }
  void deallocate(T* memory, std::size_t count) { std::allocator<T>().deallocate(memory, count); }
  friend bool operator==(const nothing_left&, const nothing_left&) { return true; }
};
struct tight_sound {
  std::vector<float, nothing_left<float>> samples;
  double rate = 48000;
  unsigned channels = 1;
  audio::form form() const noexcept { return {rate, channels}; }
};
} // namespace

TEST_CASE("to_rate: a sound keeps its pitch, its level and its time at the new rate") {
  for (const double from : {8000., 44100., 48000., 96000.})
    for (const double to : {16000., 44100., 48000., 192000.}) {
      const auto half = static_cast<std::size_t>(from / 2);
      auto song = recording(from, tone(from, 1000, 0.5, half, 2), 2);
      const auto done = audio::apply(song, to_rate(audio::hertz(to)));
      REQUIRE(done);
      CHECK_EQ(done->replaced, std::uint64_t{0});
      CHECK_EQ(song.rate, to);
      CHECK_EQ(song.frames(), static_cast<std::size_t>(to / 2));
      const auto right = tone(to, 1000, 0.5, song.frames(), 2);
      double off = 0;
      // Not where the tone begins and ends with a click.
      for (std::size_t i = song.samples.size() / 10; i < song.samples.size() * 9 / 10; ++i)
        off = std::max(off, std::fabs(static_cast<double>(song.samples[i] - right[i])));
      CHECK(off < 1e-6);
    }
}
TEST_CASE("to_rate: what is before it runs at the old rate, and what is behind it at the new") {
  double before = 0, after = 0;
  auto song = recording(44100, tone(44100, 1000, 0.5, 44100));
  REQUIRE(audio::apply(song, listener{&before}, to_rate(8_kHz), listener{&after},
                       audio::notch(1_kHz, 2)));
  CHECK_EQ(before, 44100.0);
  CHECK_EQ(after, 8000.0);
  CHECK(signals::level_db(std::span<const float>(song.samples).subspan(4000, 3200), 8000, 1000) <
        -100);
}
TEST_CASE(
    "to_rate: the same bits in blocks of any size, with effects that are late on both sides") {
  const auto in = noise(2 * 3000, 3);
  const auto made = [] {
    return audio::chain{audio::stereo(44100), audio::high_pass(100_Hz),
                        audio::limiter{},     to_rate(48_kHz),
                        audio::gain(6_dB),    audio::limiter{.ceiling = -3_dB}};
  };
  auto one = made();
  const auto whole = convert(one, in, 3000, 4000);
  CHECK_EQ(whole.size(), std::size_t{2 * 3266}); // 3000 * 48000 / 44100, and the one at the end
  for (const std::size_t piece : {1u, 63u, 64u, 65u, 441u})
    for (const std::size_t room : {1u, 64u, 480u}) {
      auto other = made();
      CHECK(convert(other, in, piece, room) == whole);
      // After its end the chain takes another sound; only the filters remember this one.
      CHECK_EQ(convert(other, in, piece, room).size(), whole.size());
    }
  auto song = recording(44100, in, 2);
  REQUIRE(audio::apply(song, audio::high_pass(100_Hz), audio::limiter{}, to_rate(48_kHz),
                       audio::gain(6_dB), audio::limiter{.ceiling = -3_dB}));
  CHECK(song.samples == whole);
}
TEST_CASE("to_rate: nothing is shifted, whatever waits before it and behind it") {
  std::vector<float> click(4410);
  click[2205] = 0.5F; // at 0.05 s
  audio::chain late{audio::mono(44100), audio::limiter{}, to_rate(48_kHz), audio::limiter{}};
  const auto made = convert(late, click, 100, 480);
  REQUIRE(made.size() == 4800);
  CHECK_EQ(std::ranges::max_element(made) - made.begin(), 2400);
  CHECK(std::fabs(late.window_seconds() - (112 / 44100. + 82 / 44100. + 88 / 48000.)) < 1e-9);
}
TEST_CASE("to_rate: needed says exactly how many frames the next block takes") {
  const auto in = noise(6000);
  for (const double to : {11025., 44100., 48000.})
    for (const std::size_t room : {1u, 100u, 480u}) {
      audio::chain exact{audio::mono(44100), audio::limiter{}, to_rate(audio::hertz(to)),
                         audio::limiter{}};
      std::vector<float> block(room);
      for (std::span<const float> left(in);;) {
        const auto need = static_cast<std::size_t>(exact.needed(room));
        if (need > left.size())
          break;
        if (need > 0) {
          auto starved = exact;
          CHECK(starved.process(left.first(need - 1), block).given < room);
        }
        const auto step = exact.process(left, block);
        CHECK_EQ(step.taken, need);
        CHECK_EQ(step.given, room);
        left = left.subspan(need);
      }
      CHECK_EQ(exact.needed(0), std::uint64_t{0});
    }
}
TEST_CASE("to_rate: a callback may call process and end each time, wherever the sound ends") {
  for (std::size_t frames = 0; frames < 700; frames += 1 + frames % 13) {
    const auto in = noise(frames);
    audio::chain one{audio::mono(44100), to_rate(48_kHz), audio::limiter{}}, other = one;
    const auto whole = convert(one, in, 1000, 1000);
    CHECK_EQ(whole.size(), static_cast<std::size_t>(one.length(frames)));
    std::span<const float> left(in);
    std::vector<float> all, block(96);
    for (int n = 0; n < 10; ++n) {
      const auto step = other.process(left, block);
      left = left.subspan(step.taken);
      const auto given = step.given + other.end(std::span(block).subspan(step.given));
      all.insert(all.end(), block.begin(), block.begin() + static_cast<std::ptrdiff_t>(given));
    }
    CHECK(all == whole);
  }
}
TEST_CASE("to_rate: a sound that begins before the last one has ended has nothing of it") {
  const auto in = noise(3000, 0.3F); // so that the limiter has nothing to come back from
  const auto check = [&](const auto& made) {
    auto fresh = made, used = made;
    std::vector<float> block(1000);
    REQUIRE(used.process(noise(1500, 0.3F), block).given == 1000);
    CHECK_EQ(used.end(std::span(block).first(10)), std::size_t{10});
    CHECK(convert(used, in, 100, 100) == convert(fresh, in, 100, 100));
    CHECK_EQ(used.needed(480), made.needed(480)); // after its end it is as if it were new
  };
  check(audio::chain{audio::mono(44100), to_rate(48_kHz), audio::limiter{}});
  // Here the ten frames are from before the change of the rate has been told of the end.
  check(audio::chain{audio::mono(44100), audio::limiter{}, to_rate(48_kHz), audio::limiter{}});
}
TEST_CASE("to_rate: the same rate changes no bit, and an empty sound stays empty") {
  const auto in = noise(2000);
  auto song = recording(48000, in, 2);
  REQUIRE(audio::apply(song, to_rate(48_kHz)));
  CHECK(song.samples == in);
  auto empty = recording(44100, {});
  REQUIRE(audio::apply(empty, to_rate(48_kHz), audio::limiter{}));
  CHECK(empty.samples.empty());
  CHECK_EQ(empty.rate, 48000.0);
  auto one = recording(8000, {1});
  REQUIRE(audio::apply(one, to_rate(48_kHz)));
  CHECK_EQ(one.samples.size(), std::size_t{6}); // the frames within its eighth of a millisecond
}
TEST_CASE("to_rate: a sample that is no number is silence, and counted wherever it comes from") {
  auto in = noise(1000);
  in[10] = std::numeric_limits<float>::quiet_NaN();
  audio::chain counts{audio::mono(44100), to_rate(48_kHz),
                      [](double x) noexcept { return x > 0.85 ? 1e300 : x; }};
  const auto made = convert(counts, in, 100, 100);
  const auto cut =
      static_cast<std::uint64_t>(std::ranges::count(made, std::numeric_limits<float>::max()));
  CHECK(cut > 0);
  CHECK_EQ(counts.replaced(), cut + 1);
}
TEST_CASE("to_rate: the effects on both sides are changed by name or by place") {
  audio::chain box{audio::mono(44100), audio::gain(0_dB), to_rate(48_kHz), audio::gain(0_dB),
                   audio::limiter{}};
  CHECK(box.set<0>(audio::gain(-6_dB)));
  CHECK(box.set<2>(audio::gain(-20_dB)));
  CHECK(box.set(audio::limiter{.ceiling = -2_dB}));
  CHECK(box.set(audio::limiter{.ceiling = audio::decibels(500)}) ==
        std::unexpected(audio::error::setting));
  const std::vector<float> steady(8000, 0.5F);
  const auto made = convert(box, steady, 500, 500);
  CHECK(std::fabs(static_cast<double>(made[6000]) - 0.5 * std::pow(10, -26 / 20.)) < 1e-6);
  CHECK((box.form() == audio::form{44100, 1}));
  CHECK((box.form_after() == audio::form{48000, 1}));
}
TEST_CASE("to_rate: what cannot be is refused in a sentence, and the sound is as it was") {
  const auto in = noise(1000);
  auto song = recording(8000, in);
  // Each names the rate that its effect would have run at.
  auto first = audio::apply(song, audio::gain(0_dB), to_rate(audio::hertz(5e6)));
  REQUIRE(!first);
  CHECK(first.error().why == audio::error::rate);
  CHECK_EQ(first.error().place, 1u);
  CHECK_EQ(std::string_view(describe(first.error())),
           "a sound with 8000 samples a second cannot be made into one with 5000000");
  auto second = audio::apply(song, to_rate(16_kHz), audio::gain(0_dB), audio::low_pass(9_kHz));
  REQUIRE(!second);
  CHECK(second.error().why == audio::error::pitch);
  CHECK_EQ(second.error().place, 2u);
  CHECK_EQ(
      std::string_view(describe(second.error())),
      "the low-pass at 9000 Hz needs more than 18000 samples a second, and this sound has 16000");
  auto third = audio::apply(song, audio::low_pass(9_kHz), to_rate(48_kHz));
  REQUIRE(!third);
  CHECK_EQ(third.error().place, 0u);
  CHECK(!audio::apply(song, to_rate(audio::hertz(-1))));
  CHECK(song.samples == in);
  CHECK_EQ(song.rate, 8000.0);
  try {
    const audio::chain never{audio::mono(8000), to_rate(audio::hertz(5e6))};
    CHECK(false);
  } catch (const vtr::invalid_argument& no) {
    CHECK(no.is(audio::error::rate));
  }
}
TEST_CASE("to_rate: no memory for the new samples is a refusal, before anything has changed") {
  tight_sound song;
  song.samples.assign(90, 0.25F);
  const auto done = audio::apply(song, to_rate(96_kHz));
  REQUIRE(!done);
  CHECK(done.error().why == audio::error::memory);
  CHECK_EQ(std::string_view(describe(done.error())),
           "there is not enough memory for this sound at its new sample rate");
  CHECK(to_errc(done.error().why) == vtr::errc::no_buffer_space);
  CHECK_EQ(song.samples.size(), std::size_t{90});
  CHECK_EQ(song.rate, 48000.0);
  CHECK(audio::apply(song, to_rate(24_kHz)));
  CHECK_EQ(song.samples.size(), std::size_t{45});
}
TEST_CASE("to_rate: what the audio thread calls is noexcept") {
  audio::chain any{audio::mono(44100), audio::gain(0_dB), to_rate(48_kHz), audio::limiter{}};
  CHECK(noexcept(any.process(std::span<const float>(), std::span<float>())));
  CHECK(noexcept(any.end(std::span<float>())));
  CHECK(noexcept(any.needed(1)));
  CHECK(noexcept(any.set<0>(audio::gain(1_dB))));
}
