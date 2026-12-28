// What a recording of the test signal says about what it went through.
//
// The first sweep gives the filter: magnitude and phase. The program then computes what that
// filter alone makes of all the rest (tones, jumps, bursts, music), and everything that depends
// on the level shows as a difference from it: a gain that moves, harmonics, clipping. What rings
// in the filter is in the computed sound too, so it is not taken for a gain that reacts.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "align.hpp"
#include "numbers.hpp"
#include "score.hpp"

namespace kit {
struct stair {                     // a steady tone at one level
  double level, gain, distortion;  // dB under full scale; dB against the filter; percent
  std::array<double, 4> harmonics; // the second to the fifth, dB against the tone
  double heard = 0;                // how loud it was recorded, dB under full scale
};
struct reaction {                  // a tone that jumps up by 24 dB, or the soft one beside it
  double hz = 0, moved = 0;        // how far the gain went, dB
  double down_ms = 0, back_ms = 0; // until 63 % of the way; 0 when it did not move
  double returned = 0;             // how much of it was undone 3 s later, dB
  double passing = 0;              // the farthest that it goes on the way beyond both ends, dB
};
struct music_band {
  const char* name;
  double from, to;
  double slope = 0;          // dB of gain for each dB that all of the music is louder
  double low = 0, high = 0;  // where nine tenths of the time the gain is, dB
  std::vector<double> gains; // over time, NaN where the music is too soft to say
};
struct ear {                                              // one channel
  spectrum filter;                                        // of `size`, from the sweep at -18 dB
  std::array<std::optional<spectrum>, 3> at;              // sweeps at -18, -6 and -30 dB
  std::array<std::vector<std::array<double, 2>>, 2> over; // hz, dB: 2nd and 3rd at -6 dB
  double noise = 0, hum = 0, hum_hz = 0;                  // dB against full scale
  bool noise_heard = false, dead_silence = false;
  double sweep_level = 0;                 // dB against full scale, of the loud sweep at 1 kHz
  std::vector<std::vector<stair>> stairs; // as `tones`
  std::vector<reaction> jumps;            // loud and soft tone of each jump
  double two_far = 0, two_near = 0;       // intermodulation, percent; 0 when not recorded
  double burst_first = 0, burst_last = 0; // peak against the filter's, dB
  std::array<music_band, 3> bands{{{"bass", 20, 150, 0, 0, 0, {}},
                                   {"middle", 150, 2000, 0, 0, 0, {}},
                                   {"treble", 2000, 20000, 0, 0, 0, {}}}};
  bool music = false;
  double left_over = 0, left_after_gain = 0; // dB against the music
};
inline constexpr std::size_t size = 1 << 17; // of a stored response, 0.37 Hz apart

namespace detail {
inline std::span<const double> cut(const signal& x, double from, double seconds) {
  return std::span(x).subspan(static_cast<std::size_t>(std::lround(from * rate)),
                              static_cast<std::size_t>(std::lround(seconds * rate)));
}
// The impulse response of the whole path; harmonics stand before 0, each at its own distance.
inline signal unfolded(const signal& sent, const signal& got, const piece& p) {
  const std::size_t n = power_of_two(static_cast<std::size_t>(2 * (sweep_seconds + tail) * rate));
  auto x = transformed(cut(sent, p.start, sweep_seconds + tail), n);
  const auto y = transformed(cut(got, p.start, sweep_seconds + tail), n);
  double most = 0;
  for (const auto& each : x)
    most = std::max(most, std::norm(each));
  for (std::size_t i = 0; i < n; ++i) {
    const double hz = std::fabs(pitch_of(i, n, rate));
    x[i] = y[i] * std::conj(x[i]) / (std::norm(x[i]) + 1e-12 * most) * rise(hz, 4, 5) *
           (1 - rise(hz, 21800, 22400));
  }
  transform(x, true);
  signal out(n);
  for (std::size_t i = 0; i < n; ++i)
    out[i] = x[i].real();
  return out;
}
// The part of it from `before` to `after` seconds around `at`, with soft ends, as a spectrum.
inline spectrum around(const signal& response, double at, double before, double after) {
  spectrum out(size);
  const auto n = static_cast<std::ptrdiff_t>(response.size());
  const double whole = std::round(at * rate); // the rest turns the phase below
  for (auto i = -static_cast<std::ptrdiff_t>(before * rate);
       i < static_cast<std::ptrdiff_t>(after * rate); ++i) {
    const double t = static_cast<double>(i) / rate;
    const double w = t < 0 ? 1 - rise(1 - t / before, 1.7, 2) : 1 - rise(1 + t / after, 1.7, 2);
    const auto from = ((i + static_cast<std::ptrdiff_t>(whole)) % n + n) % n;
    out[static_cast<std::size_t>((i + static_cast<std::ptrdiff_t>(size)) %
                                 static_cast<std::ptrdiff_t>(size))] =
        w * response[static_cast<std::size_t>(from)];
  }
  transform(out);
  return out;
}
inline double value_at(const spectrum& h, double hz) { // the magnitude, averaged over 1/24 octave
  const double cell = rate / static_cast<double>(h.size());
  const auto from = static_cast<std::size_t>(std::lround(hz * 0.9857 / cell));
  const auto to = static_cast<std::size_t>(std::lround(hz * 1.0145 / cell));
  double sum = 0;
  for (std::size_t i = from; i <= to; ++i)
    sum += std::norm(h[i]);
  return std::sqrt(sum / static_cast<double>(to - from + 1));
}

inline void stairs_of(ear& out, const signal& got, const signal& due, const piece& p) {
  std::vector<stair> all;
  for (int i = 0; i < stairs; ++i) {
    const double from = p.start + i * stair_seconds + 0.24, length = 0.5;
    const auto y = cut(got, from, length), d = cut(due, from, length);
    const double base = std::abs(tone_in(y, 0, p.hz, rate));
    stair one{stairs_first + stairs_step * i,
              db(base / std::abs(tone_in(d, 0, p.hz, rate))),
              0,
              {},
              db(base)};
    double sum = 0;
    for (int k = 2; k <= 9; ++k) {
      if (p.hz * k > 20000)
        break;
      const double h = std::abs(tone_in(y, 0, k * p.hz, rate)) / base;
      sum += h * h;
      if (k <= 5)
        one.harmonics[static_cast<std::size_t>(k - 2)] = db(h);
    }
    one.distortion = 100 * std::sqrt(sum);
    all.push_back(one);
  }
  out.stairs.push_back(all);
}

// How the gain of one tone goes while the loud one jumps up at 2 s and down at 4 s.
inline reaction reaction_of(const signal& got, const signal& due, const piece& p, double hz) {
  const double window = hz < 100 ? 0.0667 : 0.01, hop = 0.001;
  std::vector<double> gains;
  for (double t = 0; t + window < p.seconds; t += hop)
    gains.push_back(
        db(std::abs(tone_in(cut(got, p.start + t, window), 0, hz, rate)) /
           std::max(1e-9, std::abs(tone_in(cut(due, p.start + t, window), 0, hz, rate)))));
  const auto place = [&](double t) { // whose window has its middle at t
    return static_cast<std::size_t>(std::lround((t - window / 2) / hop));
  };
  const auto mean = [&](double from, double to) {
    double sum = 0;
    for (std::size_t i = place(from); i < place(to); ++i)
      sum += gains[i];
    return sum / static_cast<double>(place(to) - place(from));
  };
  const double before = mean(1.4, 1.9), during = mean(3.4, 3.9), after = mean(6.3, 6.8);
  reaction out{.hz = hz, .moved = during - before, .returned = after - during};
  const auto until = [&](double from, double end, double goes_from, double goes_to) {
    for (std::size_t i = place(from); i < place(end); ++i)
      if ((gains[i] - goes_from) / (goes_to - goes_from) >= 0.632)
        return static_cast<double>(i - place(from)) * hop * 1000;
    return (end - from) * 1000;
  };
  for (std::size_t i = place(2 + window); i < place(3.9); ++i) {
    const double beyond =
        gains[i] - std::clamp(gains[i], std::min(before, during), std::max(before, during));
    if (std::fabs(beyond) > std::fabs(out.passing))
      out.passing = beyond;
  }
  if (std::fabs(out.moved) > 0.1)
    out.down_ms = until(2, 3.9, before, during);
  if (std::fabs(out.returned) > 0.1)
    out.back_ms = until(4, 6.8, during, after);
  return out;
}

inline signal band_of(const spectrum& all, double from, double to) {
  spectrum part(all.size());
  for (std::size_t i = 0; i < all.size(); ++i) {
    const double hz = std::fabs(pitch_of(i, all.size(), rate));
    part[i] = all[i] * rise(hz, from / 1.1, from * 1.1) * (1 - rise(hz, to / 1.1, to * 1.1));
  }
  transform(part, true);
  signal out(part.size());
  for (std::size_t i = 0; i < out.size(); ++i)
    out[i] = part[i].real();
  return out;
}
inline constexpr double breath = 0.1; // the window in which a gain is one number

// No mark sounds in 20 s of music, and a hundredth of a frame is heard as a difference in the
// treble. So each second of it says itself how far it is behind the computed one.
inline signal in_step(std::span<const double> whole, std::span<const double> computed) {
  static const between reader;
  // Without the highest pitches, whose slope two neighbors do not give.
  const std::size_t n = power_of_two(whole.size());
  const auto y = band_of(transformed(whole, n), 800, 6000);
  const auto d = band_of(transformed(computed, n), 800, 6000);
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

inline void music_of(ear& out, const signal& got, const signal& due, const piece& p, bool wanders) {
  const auto d = cut(due, p.start, p.seconds), as_it_is = cut(got, p.start, p.seconds);
  const auto y = wanders ? in_step(as_it_is, d) : signal(as_it_is.begin(), as_it_is.end());
  const std::size_t n = power_of_two(y.size());
  const auto ys = transformed(y, n), ds = transformed(d, n);
  const auto window = static_cast<std::size_t>(breath * rate), hop = window / 2;
  signal rest_after(n);
  double all = 0, rest = 0, after = 0;
  signal whole; // how loud all of the music is in each window
  for (std::size_t at = 0; at + window <= y.size(); at += hop)
    whole.push_back(10 * std::log10(power_in(d.subspan(at, window)) + 1e-20));
  for (auto& band : out.bands) {
    const auto yb = band_of(ys, band.from, band.to), db_ = band_of(ds, band.from, band.to);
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
    const double floor = *std::max_element(levels.begin(), levels.end()) * 1e-3;
    signal said, loudness;
    for (std::size_t i = 0; i < levels.size(); ++i) {
      if (levels[i] < floor)
        gains[i] = 1;
      band.gains.push_back(levels[i] < floor ? std::nan("") : db(gains[i]));
      if (levels[i] >= floor) {
        said.push_back(db(gains[i]));
        loudness.push_back(whole[i]);
      }
    }
    band.low = quantile(said, 0.05);
    band.high = quantile(said, 0.95);
    double ml = 0, mg = 0, ll = 0, lg = 0;
    for (std::size_t i = 0; i < said.size(); ++i)
      ml += loudness[i] / static_cast<double>(said.size()),
          mg += said[i] / static_cast<double>(said.size());
    for (std::size_t i = 0; i < said.size(); ++i)
      ll += (loudness[i] - ml) * (loudness[i] - ml), lg += (loudness[i] - ml) * (said[i] - mg);
    band.slope = ll > 0 ? lg / ll : 0;
    // What is left when each band's gain may move once in 50 ms.
    for (std::size_t i = 0; i < y.size(); ++i) {
      const double place = std::clamp(static_cast<double>(i) / static_cast<double>(hop) - 1, 0.,
                                      static_cast<double>(gains.size() - 1));
      const auto cell = static_cast<std::size_t>(place);
      const double part = place - static_cast<double>(cell);
      const double g =
          gains[cell] * (1 - part) + gains[std::min(cell + 1, gains.size() - 1)] * part;
      rest_after[i] += yb[i] - g * db_[i];
    }
  }
  for (std::size_t i = 0; i < y.size(); ++i) {
    all += d[i] * d[i];
    rest += (y[i] - d[i]) * (y[i] - d[i]);
    after += rest_after[i] * rest_after[i];
  }
  out.left_over = 10 * std::log10(rest / all);
  out.left_after_gain = 10 * std::log10(after / all);
  out.music = true;
}
} // namespace detail
using detail::value_at;

// `sent` and `got` on one clock, whole; `has(piece)` says whether a piece was recorded.
template <class Has>
ear listen(const score& what, const signal& sent, const signal& got, bool curves_alone,
           bool wanders, Has&& has) {
  using namespace detail;
  ear out;
  std::size_t sweeps = 0;
  const double fold = sweep_seconds / std::log(sweep_to / sweep_from);
  for (const auto& p : what.pieces) {
    if (p.what == part::quiet && has(p)) {
      const auto quiet = cut(got, p.start + 0.3, p.seconds - 0.4);
      const std::size_t n = power_of_two(quiet.size());
      spectrum a(n);
      double windows = 0;
      for (std::size_t i = 0; i < quiet.size(); ++i) {
        const double w = 0.5 - 0.5 * std::cos(2 * pi * static_cast<double>(i) /
                                              static_cast<double>(quiet.size()));
        a[i] = w * quiet[i];
        windows += w * w;
      }
      transform(a);
      double sum = 0;
      for (std::size_t i = 1; i < n / 2; ++i)
        if (const double hz = pitch_of(i, n, rate); hz >= 20 && hz <= 20000)
          sum += 2 * std::norm(a[i]) / (windows * static_cast<double>(n));
      out.noise = db(std::sqrt(2 * sum)); // against a full-scale tone
      out.dead_silence = power_in(quiet) == 0;
      out.noise_heard = true;
      out.hum = -300;
      for (const double hz : {50., 60., 100., 120., 150., 180.})
        if (const double h = db(std::abs(tone_in(quiet, 0, hz, rate))); h > out.hum)
          out.hum = h, out.hum_hz = hz;
    }
    if (p.what != part::sweep)
      continue;
    if (has(p)) {
      const auto response = unfolded(sent, got, p);
      out.at[sweeps] = around(response, 0, 0.3, 1.2);
      if (sweeps == 1) {
        out.sweep_level = p.level + db(value_at(*out.at[1], 1000));
        for (std::size_t k = 2; k <= 3; ++k) {
          const auto h = around(response, -fold * std::log(static_cast<double>(k)), 0.1, 0.12);
          for (double hz = 20; hz * static_cast<double>(k) < 20000; hz *= std::exp2(1. / 12))
            out.over[k - 2].push_back(
                {hz, db(value_at(h, hz * static_cast<double>(k)) / value_at(*out.at[1], hz))});
        }
      }
    }
    ++sweeps;
  }
  if (!out.at[0])
    return out;
  // The soft one: a device that turns loud sounds down has its own curve there.
  out.filter = *out.at[out.at[2] ? 2 : 0];
  if (curves_alone || !has(what.pieces[6]))
    return out;
  // What the filter alone makes of the whole signal, in the pitches that a sweep reaches.
  const std::size_t n = power_of_two(got.size() + size);
  signal kernel(n);
  {
    spectrum h = out.filter;
    transform(h, true);
    for (std::size_t i = 0; i < size; ++i)
      kernel[i < size * 3 / 4 ? i : n - size + i] = h[i].real();
  }
  auto x = transformed(sent, n);
  {
    const auto h = transformed(kernel, n);
    for (std::size_t i = 0; i < n; ++i)
      x[i] *= h[i] * audible(std::fabs(pitch_of(i, n, rate)));
  }
  transform(x, true);
  signal due(got.size());
  for (std::size_t i = 0; i < due.size(); ++i)
    due[i] = x[i].real();
  x = transformed(got, n);
  for (std::size_t i = 0; i < n; ++i)
    x[i] *= audible(std::fabs(pitch_of(i, n, rate)));
  transform(x, true);
  signal heard(got.size());
  for (std::size_t i = 0; i < heard.size(); ++i)
    heard[i] = x[i].real();

  for (const auto& p : what.pieces) {
    if (!has(p))
      continue;
    if (p.what == part::stairs)
      stairs_of(out, heard, due, p);
    if (p.what == part::jump) {
      out.jumps.push_back(reaction_of(heard, due, p, p.hz));
      out.jumps.push_back(reaction_of(heard, due, p, p.other));
    }
    if (p.what == part::two) {
      const auto y = cut(heard, p.start + 0.4, 2);
      const bool far = p.other > 1000;
      const double base = std::abs(tone_in(y, 0, p.other, rate));
      double sum = 0;
      for (const double k : {1., 2., 3.}) // beside the high tone; or the low ones' differences
        for (const double side : {-1., 1.}) {
          const double hz = far ? p.other + side * k * p.hz
                                : (side < 0 ? k * (p.other - p.hz) : p.hz + k * p.other);
          sum += std::norm(tone_in(y, 0, hz, rate));
        }
      (far ? out.two_far : out.two_near) = 100 * std::sqrt(sum) / base;
    }
    if (p.what == part::bursts)
      for (const int which : {0, 5}) {
        const auto y = cut(heard, p.start + which * 0.6, 0.35),
                   d = cut(due, p.start + which * 0.6, 0.35);
        double top = 0, should = 0;
        for (std::size_t i = 0; i < y.size(); ++i)
          top = std::max(top, std::fabs(y[i])), should = std::max(should, std::fabs(d[i]));
        (which == 0 ? out.burst_first : out.burst_last) = db(top / should);
      }
    if (p.what == part::music)
      music_of(out, heard, due, p, wanders);
  }
  return out;
}
} // namespace kit
