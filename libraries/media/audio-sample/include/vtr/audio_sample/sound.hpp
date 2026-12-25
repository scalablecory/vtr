// A whole sound in memory, on the general heap (decision 0247 item 7). For one that is
// longer than the memory, and for a program without a heap, use blocks.
#pragma once
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>
#include <vtr/audio_sample/layout.hpp>

namespace vtr::audio_sample {
// The samples of all channels, side by side; full scale is from -1 to 1, and more is
// allowed. The fields are the program's to change.
struct sound {
  std::vector<float> samples;
  double rate = 48000;
  unsigned channels = 1;
  // How many samples were no numbers when this was read, and are silence here.
  std::uint64_t replaced = 0;

  // An empty sound, mono.
  sound() = default;
  // Silence of `seconds`, rounded to whole frames; none for a time that is not positive.
  // Throws: `std::bad_alloc`, and `std::length_error` for more than a vector can hold.
  template <unsigned Room>
  sound(layout<Room> like, double seconds) : rate(like.rate), channels(like.channels) {
    const double frames = std::floor(seconds * like.rate + 0.5);
    if (frames > 0)
      samples.resize(static_cast<std::size_t>(frames) * like.channels);
  }

  [[nodiscard]] audio_sample::form form() const noexcept { return {rate, channels}; }
  // Whole frames, one sample of each channel in every one.
  [[nodiscard]] std::size_t frames() const noexcept {
    return channels == 0 ? 0 : samples.size() / channels;
  }
  [[nodiscard]] double seconds() const noexcept {
    return rate > 0 ? static_cast<double>(frames()) / rate : 0;
  }
};
} // namespace vtr::audio_sample
