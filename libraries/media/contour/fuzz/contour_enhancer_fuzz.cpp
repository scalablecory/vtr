// Any settings and any bits for samples, in any pieces, through the enhancer and a held band:
// what comes out is finite, and the same as from a second chain that gets the same sound in
// other pieces.
//
// The input: the rate and the channels, the two settings, and then steps, each a byte that says
// what to do and what it needs. A number is a byte for its size, or eight for any `double`.
#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>
#include <vtr/audio/band.hpp>
#include <vtr/audio/chain.hpp>
#include <vtr/contour/enhancer.hpp>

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
  vtr::contour::enhancer enhancer() noexcept {
    const double bass = number(1.2) - 0.1, treble = number(1.2) - 0.1;
    return {.bass = bass, .treble = treble};
  }
  audio::held_band band() noexcept {
    const double at = number(24000), narrow = number(20), threshold = -number(120);
    const double ratio = 1 + number(20), knee = number(40), most = number(120);
    const double punch = number(1), attack = number(0.1), release = number(0.1);
    return audio::hold_back(audio::hertz(at), {.q = narrow,
                                               .threshold = audio::decibels(threshold),
                                               .ratio = ratio,
                                               .knee = audio::decibels(knee),
                                               .most = audio::decibels(most),
                                               .punch = punch,
                                               .attack = audio::duration(attack),
                                               .release = audio::duration(release)});
  }
};
struct source {
  audio::form at;
  audio::form form() const noexcept { return at; }
};
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  input in{{data, size}};
  constexpr std::array<double, 6> rates{10000, 11025, 44100, 48000, 96000, 192000};
  const auto which = in.byte();
  const double rate = which < 0xf0 ? rates[which % rates.size()] : in.number(1e7);
  const source like{{rate, in.byte() % 10u}};
  const auto first = in.enhancer();
  const auto second = in.band();
  auto made = audio::chain_for(like, first, second);
  if (!made) {
    if (*describe(made.error()) == 0)
      __builtin_trap();
    return 0;
  }
  auto one = *made, two = *made;
  while (!in.left.empty()) {
    switch (in.byte() % 4) {
    case 0: {
      const auto how = in.enhancer();
      if (one.set(how).has_value() != two.set(how).has_value())
        __builtin_trap();
      break;
    }
    case 1: {
      const auto how = in.band();
      if (one.set(how).has_value() != two.set(how).has_value())
        __builtin_trap();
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
