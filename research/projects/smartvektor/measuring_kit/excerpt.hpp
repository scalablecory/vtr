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

// The peak of what the song has between two pitches, in the louder channel; dB under full scale.
inline double peak_between(const stereo& song, double from, double to) {
  double most = 0;
  for (const auto& side : song)
    for (const double x : band_of(transformed(side, power_of_two(side.size())), from, to, rate))
      most = std::max(most, std::fabs(x));
  return db(most);
}
inline double bass_peak_of(const stereo& song) { return peak_between(song, 15, 150); }

// How much softer the sweeps are from 2 to 5 kHz than at other pitches, dB, and by how much the
// loudest is still louder there than the song. An ear hears these pitches best. The measuring needs
// 6 dB more than the song has, for the overtones to stand out of the noise, and with a song that
// has hardly any treble no less than 12 dB below the loudest sweep.
struct treble {
  double softer = 0, over_song = 0;
};
inline treble treble_beside(const stereo& song, double by_db) {
  const double own = peak_between(song, 2000, 5000), loudest = loud + by_db;
  const double softer = std::floor(2 * std::clamp(own + 6 - loudest, -12., 0.)) / 2;
  return {softer, std::max(0., loudest + softer - own)};
}
// The same song from its loudest `seconds` on, and then from its beginning: for playing it again
// and again. Whoever sets the volume by what comes first is not surprised later.
inline stereo loudest_first(const stereo& song, double seconds) {
  const auto from = loudest_part(song, static_cast<std::size_t>(seconds * rate));
  stereo out = song;
  for (auto& side : out)
    std::ranges::rotate(side, side.begin() + static_cast<std::ptrdiff_t>(from));
  return out;
}
// By how much the test must be softer than usual, so that its loudest tone is no louder than the
// loudest bass of the song by which the unit is set. In half decibels, and never above 0.
inline double test_beside(const stereo& song) {
  constexpr double its_loudest = loud; // of the tones, the sweeps and the blows
  return std::min(0., std::floor(2 * (bass_peak_of(song) - its_loudest)) / 2);
}
} // namespace kit
