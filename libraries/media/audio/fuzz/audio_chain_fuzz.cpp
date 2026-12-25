// Any form, any settings and any bits for samples, in any pieces: what comes out is finite,
// and the same as from a second chain that gets the same sound in other pieces.
//
// The input: the rate and the channels, the four settings, and then steps, each a byte that
// says what to do and what it needs. A setting is a byte for its size, or eight for any
// `double`.
#include <array>
#include <bit>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>
#include <vtr/audio/chain.hpp>

namespace audio = vtr::audio;

namespace {
struct input {
  std::span<const std::uint8_t> left;
  std::uint8_t byte() noexcept {
    if (left.empty())
      return 0;
    const auto value = left.front();
    left = left.subspan(1);
    return value;
  }
  double number(double most) noexcept {
    if (const auto size = byte(); size < 0xf0)
      return most * size / 0xf0;
    std::uint64_t bits = 0;
    for (int i = 0; i < 8; ++i)
      bits = bits << 8 | byte();
    return std::bit_cast<double>(bits);
  }
  audio::filter<> filter() noexcept {
    return {.kind = static_cast<audio::shape>(byte() % 8), // one of them does not exist
            .at = audio::hertz(number(30000)),
            .q = number(20),
            .by = audio::decibels(number(240) - 120)};
  }
  audio::filter<2> steep() noexcept {
    return byte() % 2 ? audio::low_pass<4>(audio::hertz(number(30000)))
                      : audio::high_pass<4>(audio::hertz(number(1000)));
  }
  audio::gain gain() noexcept { return audio::gain(audio::decibels(number(240) - 120)); }
  audio::compressor compressor() noexcept {
    return {.threshold = audio::decibels(-number(120)),
            .ratio = 1 + number(20),
            .knee = audio::decibels(number(40)),
            .makeup = audio::decibels(number(60)),
            .attack = audio::duration(number(0.1)),
            .release = audio::duration(number(0.1))};
  }
};
struct source {
  audio::form at;
  audio::form form() const noexcept { return at; }
};
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  input in{{data, size}};
  constexpr std::array<double, 6> rates{8000, 11025, 44100, 48000, 96000, 192000};
  const auto which = in.byte();
  const double rate = which < 0xf0 ? rates[which % rates.size()] : in.number(1e7);
  const source like{{rate, in.byte() % 10u}};
  const auto first = in.filter();
  const auto second = in.steep();
  const auto third = in.compressor();
  const auto fourth = in.gain();
  auto made = audio::chain_for(like, first, second, third, fourth);
  if (!made) {
    if (*describe(made.error()) == 0)
      __builtin_trap();
    return 0;
  }
  auto one = *made, two = *made;
  // The same for a chain that listens to another sound: here to the one it was given itself,
  // from its other end, in one channel or in all.
  auto beside = audio::chain_for(like, audio::duck{});
  if (!beside)
    __builtin_trap();
  auto third_one = *beside, fourth_one = *beside;
  while (!in.left.empty()) {
    switch (in.byte() % 8) {
    case 0: {
      const auto how = in.filter();
      if (one.set(how).has_value() != two.set(how).has_value())
        __builtin_trap();
      break;
    }
    case 1: {
      const auto how = in.steep();
      (void)one.set(how);
      (void)two.set(how);
      break;
    }
    case 2: {
      const auto how = in.compressor();
      (void)one.set(how);
      (void)two.set(how);
      const audio::duck less{.by = how.makeup,
                             .threshold = how.threshold,
                             .attack = how.attack,
                             .release = how.release};
      if (third_one.set(less).has_value() != fourth_one.set(less).has_value())
        __builtin_trap();
      break;
    }
    case 3: {
      const auto how = in.gain();
      (void)one.set(how);
      (void)two.set(how);
      break;
    }
    case 4: {
      const double strength = in.number(1);
      one.set_strength(strength);
      two.set_strength(strength);
      break;
    }
    default: {
      // Up to 255 frames, over and over the same few samples: any bits.
      const std::size_t frames = in.byte(), piece = in.byte() % 100u + 1u;
      std::array<float, 5> bits;
      for (float& sample : bits) {
        std::array<std::uint8_t, 4> four;
        for (auto& each : four)
          each = in.byte();
        sample = std::bit_cast<float>(four);
      }
      std::vector<float> a(frames * like.at.channels);
      for (std::size_t i = 0; i < a.size(); ++i)
        a[i] = bits[i % bits.size()];
      auto b = a;
      auto whole = a, pieces = a;
      std::vector<float> voice(a.rbegin(), a.rend());
      const std::size_t others = piece % 2 ? like.at.channels : 1;
      voice.resize(frames * others);
      std::size_t missing = third_one.process(whole, voice);
      for (std::size_t at = 0; at < frames; at += piece) {
        const std::size_t count = std::min(piece, frames - at);
        missing -= fourth_one.process(
            std::span(pieces).subspan(at * like.at.channels, count * like.at.channels),
            std::span(voice).subspan(at * others, count * others));
      }
      if (missing != 0 ||
          (!a.empty() && std::memcmp(whole.data(), pieces.data(), a.size() * sizeof(float)) != 0))
        __builtin_trap();
      for (const float sample : whole)
        if (!vtr::fmath::isfinite(static_cast<double>(sample)))
          __builtin_trap();
      const auto replaced = one.process(a);
      std::size_t again = 0;
      for (std::span<float> left(b); !left.empty();) {
        const auto part = left.first(std::min(left.size(), piece * like.at.channels));
        left = left.subspan(part.size());
        again += two.process(part);
      }
      if (replaced != again ||
          (!a.empty() && std::memcmp(a.data(), b.data(), a.size() * sizeof(float)) != 0))
        __builtin_trap();
      for (const float sample : a)
        if (!vtr::fmath::isfinite(static_cast<double>(sample)))
          __builtin_trap();
    }
    }
  }
  return 0;
}
