// The part of the person's song that is played, and how loud the test may be beside it.
#pragma once
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <span>
#include <vector>

#include "fourier.hpp"
#include "score.hpp"

namespace kit {
// Where the loudest `much` frames of a song begin, to a second.
inline std::size_t loudest_part(const stereo& whole, std::size_t much) {
  const auto second = static_cast<std::size_t>(rate);
  std::vector<double> power;
  for (std::size_t i = 0; i + second <= whole[0].size(); i += second)
    power.push_back(power_in(std::span(whole[0]).subspan(i, second)) +
                    power_in(std::span(whole[1]).subspan(i, second)));
  const std::size_t window = much / second;
  double best = -1;
  std::size_t at = 0;
  for (std::size_t i = 0; i + window <= power.size(); ++i) {
    double sum = 0;
    for (std::size_t k = 0; k < window; ++k)
      sum += power[i + k];
    if (sum > best)
      best = sum, at = i;
  }
  return at * second;
}

struct excerpt {
  stereo sound;
  std::size_t limited = 0; // samples that were beyond full scale, or no number
  double loudest = 0;      // the farthest of them; 1 is full scale
};
// `much` frames from `from`, without a click at the cuts, and no sample beyond full scale.
inline excerpt cut_from(const stereo& whole, std::size_t from, std::size_t much) {
  excerpt out;
  much = std::min(whole[0].size() - from, much);
  for (std::size_t side = 0; side < 2; ++side) {
    const auto part = std::span(whole[side]).subspan(from, much);
    out.sound[side].assign(part.begin(), part.end());
    for (std::size_t i = 0; i < much; ++i) {
      double& x = out.sound[side][i];
      if (!std::isfinite(x))
        x = 0, ++out.limited;
      if (std::fabs(x) > 1) {
        out.loudest = std::max(out.loudest, std::fabs(x)), ++out.limited;
        x = std::clamp(x, -1., 1.);
      }
      x *= std::min({1., static_cast<double>(i) / 480, static_cast<double>(much - i) / 480});
    }
  }
  return out;
}

// The peak of the song's bass, below 150 Hz, in the louder channel; dB under full scale.
inline double bass_peak_of(const stereo& song) {
  double most = 0;
  for (const auto& side : song)
    for (const double x : band_of(transformed(side, power_of_two(side.size())), 15, 150, rate))
      most = std::max(most, std::fabs(x));
  return db(most);
}
// By how much the test must be softer than usual, so that its loudest tone is no louder than the
// loudest bass of the song by which the unit is set. In half decibels, and never above 0.
inline double test_beside(const stereo& song) {
  constexpr double its_loudest = loud; // of the tones, the sweeps and the blows
  return std::min(0., std::floor(2 * (bass_peak_of(song) - its_loudest)) / 2);
}
} // namespace kit
