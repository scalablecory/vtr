// A song against what the measured filter alone makes of it: how much is left over, and how much
// of that a gain explains that stands still, or moves.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <span>
#include <vector>

#include "between.hpp"
#include "fourier.hpp"
#include "score.hpp"

namespace kit {
struct song_band {
  const char* name;
  double from, to;   // Hz
  double slope = 0;  // dB of gain for each dB that all of the song is louder
  double low = 0;    // and `high`: where nine tenths of the time the gain is, dB
  double high = 0;   //
  double steady = 0; // the one gain that fits best, dB
  signal gains;      // over time, every 50 ms, dB; NaN where the song is too soft to say
};
struct song_reading {
  std::array<song_band, 3> bands{{{"bass", 20, 150, 0, 0, 0, 0, {}},
                                  {"middle", 150, 2000, 0, 0, 0, 0, {}},
                                  {"treble", 2000, 20000, 0, 0, 0, 0, {}}}};
  song_band at_1k{"1 kHz", 891, 1122, 0, 0, 0, 0, {}}; // a third of an octave
  double level = 0; // of the song as heard, dB against a full-scale tone
  // What is left over, dB against the song: by the filter alone; when each band has a gain that
  // stands still; when that gain may move.
  double left_over = 0, left_after_gain = 0, left_after_moving = 0;
};
inline constexpr double breath = 0.1; // the window in which a gain is one number, s

// No mark sounds in the song, and a hundredth of a frame is heard as a difference in the treble.
// So each second of it says itself how far it is behind the computed one.
inline signal in_step(std::span<const double> whole, std::span<const double> computed) {
  static const between reader;
  // Without the highest pitches, whose slope two neighbors do not give. And far above the bass: a
  // bass that moves turns what is at 900 Hz by a third of a frame, and what is at 3 kHz by a
  // tenth of that.
  const std::size_t n = power_of_two(whole.size());
  signal y(n), d(n);
  const auto both = bands_of(transformed(whole, computed, n), 2500, 7000, rate);
  for (std::size_t i = 0; i < n; ++i)
    y[i] = both[i].real(), d[i] = both[i].imag();
  signal now = y, shift(whole.size());
  const auto window = static_cast<std::size_t>(rate), hop = window / 2;
  for (int again = 0; again < 3; ++again) {
    signal late;
    double most = 0; // of the windows so far; a soft one says what the one before it said
    for (std::size_t at = 0; at + window <= whole.size(); at += hop) {
      double with = 0, own = 0, slopes = 0, along = 0;
      for (std::size_t i = std::max<std::size_t>(at, 1); i + 1 < at + window; ++i) {
        const double slope = (d[i + 1] - d[i - 1]) / 2;
        with += now[i] * d[i], own += d[i] * d[i];
        along += now[i] * slope, slopes += slope * slope;
      }
      const bool sure = own > 0 && with > 0 && slopes > 0 && own >= 1e-3 * most;
      most = std::max(most, own);
      late.push_back(sure ? -along / slopes * own / with : late.empty() ? 0 : late.back());
    }
    if (late.empty())
      break;
    for (std::size_t i = 0; i < shift.size(); ++i) {
      const double place = std::clamp(static_cast<double>(i) / static_cast<double>(hop) - 1, 0.,
                                      static_cast<double>(late.size() - 1));
      const auto cell = static_cast<std::size_t>(place);
      const double part = place - static_cast<double>(cell);
      shift[i] += std::clamp(
          late[cell] * (1 - part) + late[std::min(cell + 1, late.size() - 1)] * part, -2., 2.);
    }
    for (std::size_t i = 0; i < shift.size(); ++i)
      now[i] = reader.at(y, static_cast<double>(i) + shift[i]);
  }
  signal out(whole.size());
  for (std::size_t i = 0; i < out.size(); ++i)
    out[i] = reader.at(whole, static_cast<double>(i) + shift[i]);
  return out;
}

inline song_reading song_of(std::span<const double> as_it_is, std::span<const double> d,
                            bool wanders) {
  song_reading out;
  const auto y = wanders ? in_step(as_it_is, d) : signal(as_it_is.begin(), as_it_is.end());
  const std::size_t n = power_of_two(y.size());
  const auto two = transformed(y, d, n); // what is heard and what is computed
  const auto window = static_cast<std::size_t>(breath * rate), hop = window / 2;
  signal rest_steady(n), rest_moving(n);
  signal whole; // how loud all of the song is in each window
  for (std::size_t at = 0; at + window <= y.size(); at += hop)
    whole.push_back(10 * std::log10(power_in(d.subspan(at, window)) + 1e-20));
  const auto look = [&](song_band& band, bool is_a_part) {
    const auto part_of_two = bands_of(two, band.from, band.to, rate);
    signal yb(n), db_(n);
    for (std::size_t i = 0; i < n; ++i)
      yb[i] = part_of_two[i].real(), db_[i] = part_of_two[i].imag();
    signal levels, gains;
    for (std::size_t at = 0; at + window <= y.size(); at += hop) {
      double both = 0, own = 0;
      for (std::size_t i = 0; i < window; ++i) {
        const double w =
            std::sin(pi * (static_cast<double>(i) + 0.5) / static_cast<double>(window));
        both += w * w * yb[at + i] * db_[at + i];
        own += w * w * db_[at + i] * db_[at + i];
      }
      levels.push_back(own);
      gains.push_back(own > 0 ? both / own : 1);
    }
    double both = 0, own = 0;
    for (std::size_t i = 0; i < y.size(); ++i)
      both += yb[i] * db_[i], own += db_[i] * db_[i];
    const double steady = own > 0 ? both / own : 1;
    band.steady = db(steady);
    const double floor = *std::max_element(levels.begin(), levels.end()) * 1e-3;
    signal said, loudness;
    for (std::size_t i = 0; i < levels.size(); ++i) {
      if (levels[i] < floor)
        gains[i] = steady;
      band.gains.push_back(levels[i] < floor ? std::nan("") : db(gains[i]));
      if (levels[i] >= floor) {
        said.push_back(db(gains[i]));
        loudness.push_back(whole[i]);
      }
    }
    band.low = quantile(said, 0.05);
    band.high = quantile(said, 0.95);
    double ml = 0, mg = 0, ll = 0, lg = 0;
    const double many = static_cast<double>(said.size());
    for (std::size_t i = 0; i < said.size(); ++i)
      ml += loudness[i] / many, mg += said[i] / many;
    for (std::size_t i = 0; i < said.size(); ++i)
      ll += (loudness[i] - ml) * (loudness[i] - ml), lg += (loudness[i] - ml) * (said[i] - mg);
    band.slope = ll > 0 ? lg / ll : 0;
    if (!is_a_part)
      return;
    // What is left when each band's gain may move once in 50 ms.
    for (std::size_t i = 0; i < y.size(); ++i) {
      const double place = std::clamp(static_cast<double>(i) / static_cast<double>(hop) - 1, 0.,
                                      static_cast<double>(gains.size() - 1));
      const auto cell = static_cast<std::size_t>(place);
      const double part = place - static_cast<double>(cell);
      const double g =
          gains[cell] * (1 - part) + gains[std::min(cell + 1, gains.size() - 1)] * part;
      rest_steady[i] += yb[i] - steady * db_[i];
      rest_moving[i] += yb[i] - g * db_[i];
    }
  };
  for (auto& band : out.bands)
    look(band, true);
  look(out.at_1k, false);
  double all = 0, rest = 0, after_steady = 0, after_moving = 0;
  for (std::size_t i = 0; i < y.size(); ++i) {
    all += d[i] * d[i];
    rest += (y[i] - d[i]) * (y[i] - d[i]);
    after_steady += rest_steady[i] * rest_steady[i];
    after_moving += rest_moving[i] * rest_moving[i];
  }
  const auto against = [&](double sum) { return 10 * std::log10(std::max(sum / all, 1e-20)); };
  out.level = 10 * std::log10(2 * all / static_cast<double>(y.size()) + 1e-20);
  out.left_over = against(rest);
  out.left_after_gain = against(after_steady);
  out.left_after_moving = against(after_moving);
  return out;
}
} // namespace kit
