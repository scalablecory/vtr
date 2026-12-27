// Any sound, any turns of the knob and any changes of the way: no way to leave room comes up while
// something plays, `full` leaves all the room there is to leave, all that comes out is finite, and
// it is the same for the same sound in other pieces.
//
// The input: the way, the knob, what was kept, and then steps of a byte that says what to do and
// what it needs. The rate is low, so that few samples make a pause.
#include "room_check.hpp"
#include <array>
#include <bit>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <vector>

namespace audio = vtr::audio;

namespace {
constexpr double rate = 1000;
struct input {
  std::span<const std::uint8_t> left;
  std::uint8_t byte() noexcept {
    if (left.empty())
      return 0;
    const auto value = left.front();
    left = left.subspan(1);
    return value;
  }
  audio::chosen way() noexcept {
    audio::chosen how{.which = static_cast<audio::way>(byte() % 5)}; // one of them does not exist
    if (const auto kept = byte(); kept != 0)
      how.needed = audio::decibels(kept / 8.0 - 1);
    return how;
  }
  room_check::flat knob() noexcept { return {audio::decibels(byte() / 12.0)}; }
};
auto with(room_check::flat how, audio::chosen way) {
  return with_room(how, way, audio::limited_behind{});
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  input in{{data, size}};
  auto way = in.way();
  auto knob = in.knob();
  audio::chain whole{audio::mono(rate), with(knob, way)};
  auto pieces = whole;
  room_check::watcher watch(rate);
  std::size_t frames_left = 200000;
  std::uint32_t noise = 1;
  const auto must = [](bool holds) {
    if (!holds)
      __builtin_trap();
  };
  while (!in.left.empty() && frames_left > 0) {
    switch (in.byte() % 8) {
    case 0:
      knob = in.knob();
      must(whole.set(with(knob, way)).has_value() && pieces.set(with(knob, way)).has_value());
      watch.turned();
      break;
    case 1:
      way = in.way();
      must(whole.set(with(knob, way)).has_value() && pieces.set(with(knob, way)).has_value());
      watch.turned();
      break;
    case 2: { // the same again is no turn: nothing may move
      must(whole.set(with(knob, way)).has_value() && pieces.set(with(knob, way)).has_value());
      break;
    }
    default: {
      // Some frames of noise of one size, from nothing to twice full scale.
      const std::size_t frames = std::min<std::size_t>(frames_left, in.byte() * 16U + 1U);
      const std::size_t piece = in.byte() % 100U + 1U;
      const auto loud = in.byte();
      const double most = loud < 40 ? 0 : std::pow(10, (loud - 235) / 60.0);
      frames_left -= frames;
      std::vector<float> sound(frames);
      for (float& sample : sound) {
        noise = noise * 1664525U + 1013904223U;
        sample = static_cast<float>(most * std::bit_cast<std::int32_t>(noise) * 0x1p-31);
      }
      auto a = sound, b = sound;
      whole.process(a);
      for (std::span<float> left(b); !left.empty();) {
        const auto part = left.first(std::min(left.size(), piece));
        left = left.subspan(part.size());
        pieces.process(part);
      }
      must(std::memcmp(a.data(), b.data(), a.size() * sizeof(float)) == 0);
      for (const float sample : a)
        must(vtr::fmath::isfinite(static_cast<double>(sample)));
      must(watch.holds(sound, a));
      const auto now = whole.running<0>().now();
      must(now.left.value >= 0 && now.left.value + now.less.value <= knob.by.value + 1e-9);
      if (way.which == audio::way::full)
        must(now.left == knob.by && now.less.value == 0);
      if (now.needed)
        must(now.needed->value >= 0 && now.needed->value <= knob.by.value);
    }
    }
  }
  return 0;
}
