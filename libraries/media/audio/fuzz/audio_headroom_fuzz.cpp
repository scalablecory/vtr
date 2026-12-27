// Any settings, sounds and pauses through `headroom`: the level of a sample is never above that
// of the one before it, but for a pause of two seconds before it or a setting just changed; it
// is never below -24 dB nor above 0; and a second chain that gets the sound in other pieces
// gives the same bits.
//
// The input: the rate, then steps. A step is a byte: below 32 a new setting, two bytes, each of
// which is a tenth of a decibel (255 is no number); else a sound of four bytes, any `float`, for
// as many eighths of a second as the byte says above 32.
#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <cstring>
#include <limits>
#include <span>
#include <vector>
#include <vtr/audio/headroom.hpp>

namespace audio = vtr::audio;

namespace {
void must(bool holds) noexcept {
  if (!holds)
    __builtin_trap();
}
audio::decibels tenths(std::uint8_t byte) noexcept {
  return audio::decibels(byte == 255 ? std::numeric_limits<double>::quiet_NaN() : byte / 10.0);
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  std::span<const std::uint8_t> left{data, size};
  const auto byte = [&]() -> std::uint8_t {
    if (left.empty())
      return 0;
    const auto value = left.front();
    left = left.subspan(1);
    return value;
  };
  constexpr std::array<double, 4> rates{1, 100, 500, 2000};
  const double rate = rates[byte() % 4u];
  audio::chain one{audio::mono(rate), audio::headroom{}}, two = one;
  double level = audio::decibels(-3).factor(); // of the last sample, as a factor
  double quiet = 0;                            // frames without a sample over -60 dB
  double changes = 0;                          // frames until a new setting is reached
  std::size_t frames = 0;                      // in all, so that no input takes long
  while (!left.empty() && frames < 60000) {
    const auto what = byte();
    if (what < 32) {
      const audio::decibels begins = tenths(byte()), a_second = tenths(byte());
      const audio::headroom how{begins, a_second};
      const bool good = begins.value <= 24 && a_second.value <= 120;
      must(one.set(how).has_value() == good && two.set(how).has_value() == good);
      if (good)
        changes = 0.2 * rate + 1;
      continue;
    }
    std::array<std::uint8_t, 4> four;
    for (auto& each : four)
      each = byte();
    const auto sample = std::bit_cast<float>(four);
    std::vector<float> a(static_cast<std::size_t>((what - 32) * rate / 8), sample), b = a;
    frames += a.size();
    one.process(a);
    for (std::span<float> rest(b); !rest.empty();) {
      const auto part = rest.first(std::min<std::size_t>(rest.size(), 1 + what * 3u % 97));
      two.process(part);
      rest = rest.subspan(part.size());
    }
    must(a.empty() || std::memcmp(a.data(), b.data(), a.size() * sizeof(float)) == 0);
    const double came = static_cast<double>(sample);
    const bool finite = vtr::fmath::isfinite(came); // what is no number is silence
    const double large = finite ? vtr::fmath::fabs(came) : 0;
    for (const float out : a) {
      if (large > 1e-30) { // its level can be read
        const double now = static_cast<double>(out) / came;
        must(now <= 1 && now >= audio::decibels(-24).factor() * (1 - 1e-6));
        must(changes > 0 || quiet >= 2 * rate || now <= level * (1 + 1e-6));
        level = now;
      } else if (changes > 0) {
        level = 1; // where the new setting goes is not seen
      }
      changes = std::max(0.0, changes - 1);
      quiet = large > 1e-3 ? 0 : quiet + 1;
    }
  }
  return 0;
}
