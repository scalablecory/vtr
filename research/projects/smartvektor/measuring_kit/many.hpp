// What 72 tones at once say, 36 in the left channel and 36 others in the right. All of them, and
// every overtone and difference of theirs, repeat after one period: so what is alike in two
// periods is made of the tones, and what is not is noise. What lies on the other channel's tones
// came across.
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
inline constexpr std::size_t ranges = 3; // of pitch: bass, middle, treble
inline constexpr std::array<double, ranges + 1> range_ends{30, 300, 3000, 20000};
struct under_many {
  struct one_level {
    double tones_db = 0; // all of this channel's tones together, dB against a full-scale tone
    double gain = 0;     // of them all, dB against the filter
    // dB against those tones; -200 for nothing
    std::array<double, ranges> made{}, noise{};
  };
  one_level loud, soft;
  std::array<double, ranges> silence{}; // the noise without any tone, dB against full scale
  struct crossing {
    double hz;
    complex through; // from the other channel's input; 0 where noise hides it
  };
  std::vector<crossing> crossings;
  struct tone {
    double hz, gain; // dB, of a tone that this channel has alone, against the same in both
  };
  std::vector<tone> alone;

  // The way from the other channel, for all pitches of a spectrum of `size`.
  [[nodiscard]] spectrum from_the_other(std::size_t size) const {
    spectrum out(size);
    for (std::size_t i = 1; i < size / 2; ++i) {
      const double hz = pitch_of(i, size, rate);
      const auto above =
          std::ranges::find_if(crossings, [&](const crossing& c) { return c.hz >= hz; });
      complex now;
      if (above == crossings.begin())
        now = above->through;
      else if (above == crossings.end())
        now = crossings.back().through;
      else {
        const auto& [low, a] = above[-1];
        const auto& [high, b] = *above;
        const double part = std::log(hz / low) / std::log(high / low);
        // Along the shorter turn, and evenly in dB.
        now = a == 0. || b == 0. ? a * (1 - part) + b * part : a * std::pow(b / a, part);
      }
      out[i] = now * rise(hz, 6, 9) * (1 - rise(hz, 19000, 21000));
      out[size - i] = std::conj(out[i]);
    }
    return out;
  }
};

// `heard` and `due` are the whole recording and what the filter alone makes of the signal;
// `silence` is two periods long.
inline under_many many_of(const signal& heard, const signal& due, const stereo& sent,
                          std::size_t side, const piece& loudly, const piece& softly,
                          std::span<const double> silence) {
  static const many_tones what;
  constexpr std::size_t n = many_tones::period;
  under_many out;
  const auto& mine = what.places[side];
  const auto& others = what.places[1 - side];
  std::vector<bool> taken(n / 2); // by a tone, or beside one
  for (const auto& places : what.places)
    for (const std::size_t at : places)
      for (std::size_t i = at - 2; i <= at + 2; ++i)
        taken[i] = true;
  // Under a window, so that what still settles after the last sound stays at its own pitches.
  const auto windowed = [&](std::span<const double> x) {
    signal in(n);
    for (std::size_t i = 0; i < n; ++i)
      in[i] = x[i] * (1 - std::cos(2 * pi * static_cast<double>(i) / static_cast<double>(n))) /
              std::sqrt(1.5); // the power of a noise is as before
    return transformed(in, n);
  };
  // In dB, the powers in each range that repeat (first) and that do not.
  const auto split = [&](std::span<const double> x) {
    const auto a = windowed(x.first(n)), b = windowed(x.subspan(n, n));
    std::array<std::array<double, ranges>, 2> sums{};
    std::array<signal, ranges> noise;
    for (std::size_t i = 1; i < n / 2; ++i) {
      const double hz = pitch_of(i, n, rate);
      if (taken[i] || hz < range_ends[0] || hz >= range_ends[ranges])
        continue;
      const auto r = static_cast<std::size_t>(std::ranges::upper_bound(range_ends, hz) -
                                              range_ends.begin() - 1);
      const double alike = std::norm(a[i] + b[i]) / 4, apart = std::norm(a[i] - b[i]) / 4;
      constexpr double scale = 4. / (double(n) * double(n)); // a full-scale tone is 1
      sums[0][r] += scale * (alike - apart);
      noise[r].push_back(scale * 2 * apart);
    }
    // Noise is everywhere, and a gain that has not settled yet is only beside the tones. So the
    // middle one of all places counts; for noise it is ln 2 of the mean.
    for (std::size_t r = 0; r < ranges; ++r) {
      const auto many = static_cast<double>(noise[r].size());
      sums[1][r] = quantile(std::move(noise[r]), 0.5) / std::numbers::ln2 * many;
    }
    return sums;
  };
  // What is heard at each place without any tone: a hum and its overtones, or a whistle.
  const auto still = transformed(silence.first(n), n),
             later = transformed(silence.subspan(n, n), n);
  const auto in_db = [](double power) { return 10 * std::log10(std::max(power, 1e-20)); };
  const auto at_level = [&](const piece& p) {
    const auto from = static_cast<std::size_t>(std::lround((p.start + many_tones::before) * rate));
    signal rest(2 * n);
    for (std::size_t i = 0; i < 2 * n; ++i)
      rest[i] = heard[from + i] - due[from + i];
    const auto whole = transformed(std::span(heard).subspan(from, n), n),
               should = transformed(std::span(due).subspan(from, n), n);
    double all = 0, both = 0, own = 0;
    for (const std::size_t at : mine) {
      all += 4 * std::norm(whole[at]) / (double(n) * double(n));
      // A tone that something else is less than 30 dB below says nothing of the gain.
      if (std::max(std::norm(still[at]), std::norm(later[at])) > 1e-3 * std::norm(should[at]))
        continue;
      both += (whole[at] * std::conj(should[at])).real(), own += std::norm(should[at]);
    }
    under_many::one_level one{.tones_db = in_db(all),
                              .gain = own > 0 ? db(std::max(1e-9, both / own)) : 0};
    const auto sums = split(rest);
    for (std::size_t r = 0; r < ranges; ++r)
      // Less than a tenth of the noise is not told from it.
      one.made[r] = sums[0][r] > 0.1 * sums[1][r] ? in_db(sums[0][r] / all) : -200,
      one.noise[r] = in_db(sums[1][r] / all);
    return one;
  };
  out.loud = at_level(loudly);
  out.soft = at_level(softly);
  const auto quiet = split(silence);
  for (std::size_t r = 0; r < ranges; ++r)
    out.silence[r] = in_db(quiet[1][r] + std::max(0., quiet[0][r]));

  const auto from =
      static_cast<std::size_t>(std::lround((loudly.start + many_tones::before) * rate));
  const auto spectrum_of = [&](const signal& x) {
    return transformed(std::span(x).subspan(from, n), n);
  };
  const auto y = spectrum_of(heard), d = spectrum_of(due), other = spectrum_of(sent[1 - side]);
  // What the filter alone still rings with from before lies on these places too, and is not from
  // the other channel.
  for (const std::size_t at : others) {
    const complex came = y[at] - d[at];
    double beside = 0;
    for (const std::size_t i : {at - 2, at + 2})
      beside += std::norm(y[i] - d[i]) / 2;
    out.crossings.push_back(
        {pitch_of(at, n, rate), std::norm(came) > 10 * beside ? came / other[at] : complex(0)});
  }
  for (const std::size_t at : mine)
    out.alone.push_back({pitch_of(at, n, rate), db(std::abs(y[at]) / std::abs(d[at]))});
  return out;
}
} // namespace kit
