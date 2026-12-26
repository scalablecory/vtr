// Any settings and any bits for samples, in any pieces, through the knob that moves by itself:
// what comes out is finite, and the same as from a second chain that gets the same sound in
// other pieces. The filter that moves, alone, keeps its knob between the places it may have.
//
// The input: the rate and the channels, a setting, and then steps, each a byte that says what to
// do and what it needs. A number is a byte for its size, or eight for any `double`.
#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>
#include <vtr/audio/chain.hpp>
#include <vtr/contour/moving.hpp>

namespace audio = vtr::audio;
namespace contour = vtr::contour;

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
  double number(double least, double most) noexcept {
    if (const auto size = byte(); size < 0xf0)
      return least + (most - least) * size / 0xef;
    std::uint64_t bits = 0;
    for (int i = 0; i < 8; ++i)
      bits = bits << 8 | byte();
    return std::bit_cast<double>(bits);
  }
  contour::moving moving() noexcept {
    const double bass = number(-0.1, 1.1), treble = number(-0.1, 1.1);
    return {.bass = bass, .treble = treble, .movement = number(-1.1, 1.1)};
  }
};
struct source {
  audio::form at;
  audio::form form() const noexcept { return at; }
};
void must(bool holds) {
  if (!holds)
    __builtin_trap();
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  input in{{data, size}};
  constexpr std::array<double, 6> rates{10000, 11025, 44100, 48000, 96000, 192000};
  const auto which = in.byte();
  const double rate = which < 0xf0 ? rates[which % rates.size()] : in.number(0, 1e6);
  const source like{{rate, in.byte() % 10u}};
  const auto first = in.moving();
  auto made = audio::chain_for(like, first);
  contour::movement_filter<1> alone;
  if (!made) {
    must(*describe(made.error()) != 0);
    return 0;
  }
  must(alone.start(first, rate, 1).has_value());
  auto one = *made, two = *made;
  while (!in.left.empty()) {
    if (in.byte() % 3 == 0) {
      const auto how = in.moving();
      const bool taken = one.set(how).has_value();
      must(taken == two.set(how).has_value() && taken == alone.change(how).has_value());
      const double room = contour::room(how).value;
      must(room >= 0 && room < 21 && contour::room_for_any_movement(how).value >= room);
      continue;
    }
    // Up to 2040 frames, over and over the same few samples: any bits.
    const std::size_t frames = in.byte() * 8u, piece = in.byte() + 1u;
    std::array<float, 5> bits;
    for (float& sample : bits) {
      std::array<std::uint8_t, 4> four;
      for (auto& each : four)
        each = in.byte();
      sample = std::bit_cast<float>(four);
    }
    const std::size_t hold = 1u + in.byte() % 64u; // frames for which a sample stays: low notes
    const std::size_t channels = like.at.channels;
    std::vector<float> a(frames * channels);
    for (std::size_t i = 0; i < a.size(); ++i)
      a[i] = bits[i / channels / hold % bits.size()];
    auto b = a;
    for (std::size_t i = 0; i < a.size(); i += channels) {
      double frame =
          vtr::fmath::isfinite(static_cast<double>(a[i])) ? static_cast<double>(a[i]) : 0;
      alone.process({&frame, 1});
      must(vtr::fmath::isfinite(frame));
      must(alone.place() > 0.1999 && alone.place() < 1.5001);
    }
    alone.settle();
    const auto replaced = one.process(a);
    std::size_t again = 0;
    for (std::span<float> left(b); !left.empty();) {
      const auto part = left.first(std::min(left.size(), piece * channels));
      left = left.subspan(part.size());
      again += two.process(part);
    }
    must(replaced == again);
    must(a.empty() || std::memcmp(a.data(), b.data(), a.size() * sizeof(float)) == 0);
    for (const float sample : a)
      must(vtr::fmath::isfinite(static_cast<double>(sample)));
  }
  return 0;
}
