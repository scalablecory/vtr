// The part of the person's song that is played, and how loud the test may be beside it.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <numbers>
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

// The peak of what the song has between two pitches, in the louder channel; dB under full scale.
inline double peak_between(const stereo& song, double from, double to) {
  double most = 0;
  for (const auto& side : song)
    for (const double x : band_of(transformed(side, power_of_two(side.size())), from, to, rate))
      most = std::max(most, std::fabs(x));
  return db(most);
}
inline double bass_peak_of(const stereo& song) { return peak_between(song, 15, 150); }

// How much softer the sweeps are from 2 to 5 kHz than at other pitches, dB. An ear hears these
// pitches best, and somebody may have forgotten the headphones. The measuring needs 6 dB more than
// the song has, for the overtones to stand out of the noise, and with a song that has hardly any
// treble no less than 12 dB below the loudest sweep.
inline double treble_beside(const stereo& song, double by_db) {
  const double own = peak_between(song, 2000, 5000);
  return std::floor(2 * std::clamp(own + 6 - (loud + by_db), -12., 0.)) / 2;
}
// By how much the loudest tones of the test are louder than what the song has at their pitch, dB:
// below 200 Hz, from there to 2 kHz, and above. The largest of the octaves in each; 0 when none is.
// The loud sweep goes through all octaves, softer in two, where the marks can be the loudest.
inline std::array<double, 3> test_over_song(const stereo& song, const score& what) {
  std::array<double, 3> out{};
  const auto both = transformed(song[0], song[1], power_of_two(song[0].size()));
  for (double hz = 35; hz < 20000; hz *= 2) { // octaves around 35, 70 ... 1120 ... 17920 Hz
    double own = 0;
    for (const auto& x : bands_of(both, hz / std::numbers::sqrt2, hz * std::numbers::sqrt2, rate))
      own = std::max({own, std::fabs(x.real()), std::fabs(x.imag())});
    double its = from_db(marks_db - loud);
    // The edges are as much the neighbor's, which is softened less.
    for (double at = 1.1 * hz / std::numbers::sqrt2; at < hz * std::numbers::sqrt2 / 1.1;
         at *= 1.02)
      its = std::max(its, what.shade(at));
    double& most = out[hz < 200 ? 0 : hz < 2000 ? 1 : 2];
    most = std::max(most, loud + db(its) + what.by_db - std::max(db(own), -90.));
  }
  return out;
}
// By how much the test must be softer than usual, so that its loudest tone is no louder than the
// loudest bass of the song by which the unit is set. In half decibels, and never above 0.
inline double test_beside(const stereo& song) {
  constexpr double its_loudest = loud; // of the tones, the sweeps and the blows
  return std::min(0., std::floor(2 * (bass_peak_of(song) - its_loudest)) / 2);
}
} // namespace kit
