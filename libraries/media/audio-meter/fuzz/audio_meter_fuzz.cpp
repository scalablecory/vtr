// Any form and any bits for samples, in any pieces: the three meters that hold their memory
// read finite numbers, and the same as three others that get the sound in other pieces.
//
// The input: the rate; the channels, and whether the peak is heard too; and then blocks, each
// with its length, the size of the pieces, and five samples of four bytes that repeat.
#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>
#include <vtr/audio_meter/loudness.hpp>
#include <vtr/audio_meter/meter.hpp>
#include <vtr/audio_meter/true_peak.hpp>

using namespace vtr::audio_meter;

namespace {
std::uint8_t byte(std::span<const std::uint8_t>& left) noexcept {
  if (left.empty())
    return 0;
  const auto value = left.front();
  left = left.subspan(1);
  return value;
}
struct meters {
  loudness<2> loud;
  true_peak<2> peak;
  meter<2> level;
  bool peaks;
  meters(layout<2> like, bool with_peaks)
      : loud(like), peak(like), level(like), peaks(with_peaks) {}
  // How many samples were no numbers, in which the meters agree.
  std::size_t process(std::span<const float> block) noexcept {
    const auto replaced = loud.process(block);
    if (level.process(block) != replaced || (peaks && peak.process(block) != replaced))
      __builtin_trap();
    return replaced;
  }
};
void same(double one, double two) noexcept {
  if (!vtr::fmath::isfinite(one) || one != two)
    __builtin_trap();
}
void same(std::optional<lufs> one, std::optional<lufs> two) noexcept {
  if (one.has_value() != two.has_value())
    __builtin_trap();
  if (one && two)
    same(one->value, two->value);
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  std::span<const std::uint8_t> left(data, size);
  constexpr std::array<double, 7> rates{8000, 11025, 44100, 48000, 48001, 96000, 192000};
  const double rate = rates[byte(left) % rates.size()];
  const unsigned how = byte(left);
  const layout<2> like{rate, how % 2 + 1};
  const bool peaks = (how & 2u) != 0;
  meters one(like, peaks), two(like, peaks);
  // So that no input takes long: enough for each loudness at 8000 samples a second, and little
  // where a filter of hundreds of taps makes every sample dear.
  std::size_t room = peaks || rate > 48000 ? 1024 : 32000;
  while (!left.empty() && room > 0) {
    const std::size_t frames = std::min(room, std::size_t{byte(left)} * 32 + 1),
                      piece = byte(left) + 1u;
    room -= frames;
    std::array<float, 5> bits;
    for (float& sample : bits) {
      std::array<std::uint8_t, 4> four;
      for (auto& each : four)
        each = byte(left);
      sample = std::bit_cast<float>(four);
    }
    std::vector<float> block(frames * like.channels);
    for (std::size_t i = 0; i < block.size(); ++i)
      block[i] = bits[i % bits.size()];
    const auto replaced = one.process(block);
    std::size_t again = 0;
    for (std::span<const float> rest(block); !rest.empty();) {
      const auto part = rest.first(std::min(rest.size(), piece * like.channels));
      rest = rest.subspan(part.size());
      again += two.process(part);
    }
    if (replaced != again)
      __builtin_trap();
  }
  same(one.loud.momentary(), two.loud.momentary());
  same(one.loud.short_term(), two.loud.short_term());
  same(one.loud.integrated(), two.loud.integrated());
  for (unsigned channel = 0; channel < like.channels; ++channel) {
    const auto a = one.level.read(channel), b = two.level.read(channel);
    same(a.rms_db(), b.rms_db());
    same(a.dc, b.dc);
    if (!peaks)
      continue;
    same(one.peak.read(channel).value, two.peak.read(channel).value);
    if (one.peak.read(channel).value < a.peak_db())
      __builtin_trap();
  }
  return 0;
}
