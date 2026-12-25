// Sounds for the tests of this component, and what is measured of them.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <numbers>
#include <span>
#include <vector>

namespace signals {
inline constexpr double turn = 2 * std::numbers::pi;

// A tone, the same in every channel; frame 0 is at `from`.
inline std::vector<float> tone(double rate, double hz, double size, std::size_t frames,
                               unsigned channels = 1, std::size_t from = 0) {
  std::vector<float> made(frames * channels);
  for (std::size_t i = 0; i < made.size(); ++i)
    made[i] = static_cast<float>(
        size * std::sin(turn * hz * static_cast<double>(from + i / channels) / rate));
  return made;
}

// How loud the pitch `hz` is in `sound`, 0 dB being a sine that touches 1. Best over whole
// periods.
inline double level_db(std::span<const float> sound, double rate, double hz) {
  double along = 0, across = 0;
  for (std::size_t i = 0; i < sound.size(); ++i) {
    const double at = turn * hz * static_cast<double>(i) / rate;
    along += static_cast<double>(sound[i]) * std::sin(at);
    across += static_cast<double>(sound[i]) * std::cos(at);
  }
  return 20 * std::log10(2 * std::hypot(along, across) / static_cast<double>(sound.size()));
}

// The largest sample, and the largest step from one sample to the next.
inline double peak(std::span<const float> sound) {
  double most = 0;
  for (const float sample : sound)
    most = std::max(most, std::fabs(static_cast<double>(sample)));
  return most;
}
inline double step(std::span<const float> sound) {
  double most = 0;
  for (std::size_t i = 1; i < sound.size(); ++i)
    most = std::max(most, std::fabs(static_cast<double>(sound[i]) - sound[i - 1]));
  return most;
}
} // namespace signals
