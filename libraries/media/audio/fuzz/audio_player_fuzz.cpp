// Any sounds, presses and times, with blocks of any size: what a player gives is finite, and
// the same as from a second one whose blocks are cut otherwise. After `stop` it ends.
//
// The input: the player's channels; three sounds, each with its form, its length and four
// samples of four bytes that repeat; and then presses, each with what it needs.
#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>
#include <vtr/audio/player.hpp>
#include <vtr/audio_sample/sound.hpp>

namespace audio = vtr::audio;

namespace {
std::uint8_t byte(std::span<const std::uint8_t>& left) noexcept {
  if (left.empty())
    return 0;
  const auto value = left.front();
  left = left.subspan(1);
  return value;
}
template <class To>
To bits(std::span<const std::uint8_t>& left) noexcept {
  std::array<std::uint8_t, sizeof(To)> all;
  for (auto& each : all)
    each = byte(left);
  return std::bit_cast<To>(all);
}
constexpr double rate = 1000; // a fade has hundreds of frames, not hundreds of thousands

vtr::audio_sample::sound sound(std::span<const std::uint8_t>& left) {
  vtr::audio_sample::sound made;
  const auto form = byte(left);
  constexpr std::array<double, 4> others{999, 48000, 256000, 1000.0 / 256};
  made.rate = form < 0x80   ? rate
              : form < 0xf0 ? others[form / 4 % others.size()]
                            : bits<double>(left);
  made.channels = form % 4; // none is one of them
  const std::size_t samples = byte(left);
  std::array<float, 4> some;
  for (float& sample : some)
    sample = bits<float>(left);
  // Exactly as long as it is, so that a read beyond it is seen.
  made.samples.resize(samples);
  made.samples.shrink_to_fit();
  for (std::size_t i = 0; i < samples; ++i)
    made.samples[i] = some[i % some.size()];
  return made;
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  std::span<const std::uint8_t> left(data, size);
  const unsigned channels = byte(left) % 3u + 1u;
  const std::array sounds{sound(left), sound(left), sound(left)};
  audio::player one(audio::layout<3>{rate, channels}), two(audio::layout<3>{rate, channels});
  const auto listen = [&](std::size_t frames, std::size_t piece) {
    std::vector<float> a(frames * channels), b(a.size());
    const auto replaced = one.fill(a);
    std::size_t again = 0;
    for (std::span<float> rest(b); !rest.empty();) {
      const auto part = rest.first(std::min(rest.size(), piece * channels));
      rest = rest.subspan(part.size());
      again += two.fill(part);
    }
    if (replaced != again || one.playing() != two.playing() ||
        (!a.empty() && std::memcmp(a.data(), b.data(), a.size() * sizeof(float)) != 0))
      __builtin_trap();
    for (const float sample : a)
      if (!vtr::fmath::isfinite(static_cast<double>(sample)))
        __builtin_trap();
  };
  while (!left.empty()) {
    const auto press = byte(left);
    const auto& what = sounds[press / 8 % sounds.size()];
    const audio::playback how{.again = press / 32 % 2 == 1};
    const auto time = audio::duration(press < 0xe0 ? byte(left) / 250.0 : bits<double>(left));
    switch (press % 8) {
    case 0:
      if (one.play(what, how).has_value() != two.play(what, how).has_value())
        __builtin_trap();
      break;
    case 1:
    case 2:
      if (one.fade_to(what, time, how).has_value() != two.fade_to(what, time, how).has_value())
        __builtin_trap();
      break;
    case 3:
      one.stop(time);
      two.stop(time);
      break;
    default: {
      const std::size_t frames = byte(left);
      listen(frames, byte(left) + 1u);
    }
    }
  }
  one.stop();
  two.stop();
  listen(10, 3);
  if (one.playing())
    __builtin_trap();
  return 0;
}
