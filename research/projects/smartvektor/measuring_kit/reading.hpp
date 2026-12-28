// What a recording of the test signal says about what it went through.
//
// The softest sweep gives the filter: magnitude and phase. The program then computes what that
// filter alone makes of all the rest (tones, jumps, bursts, the song), and everything that depends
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
#include "fourier.hpp"
#include "many.hpp"
#include "score.hpp"
#include "song.hpp"
#include "sweep.hpp"

namespace kit {
struct stair {                     // a steady tone at one level
  double level, gain, distortion;  // dB under full scale; dB against the filter; percent
  std::array<double, 4> harmonics; // the second to the fifth, dB against the tone
  double heard = 0;                // how loud it was recorded, dB under full scale
};
struct reaction {                  // a tone that jumps up by 24 dB, or the soft one beside it
  double hz = 0, moved = 0;        // how far the gain went, dB
  double least_ms = 0;             // a shorter time cannot be told
  double down_ms = 0, back_ms = 0; // until 63 % of the way; 0 when it did not move
  double waits_ms = 0;             // of `back_ms`, until it has begun
  double returned = 0;             // how much of it was undone 3 s later, dB
  double passing = 0;              // the farthest that it goes on the way beyond both ends, dB
};
struct overtone { // of a pitch in a sweep
  double hz, db;  // against the tone
  double percent; // the same, without what noise alone would be; 0 when that is all
};
struct ear {                                                // one channel
  response filter;                                          // from the softest sweep
  std::array<response, 3> at;                               // sweeps at -18, -6 and -30 dB
  response nothing;                                         // what silence alone gives there,
  double nothing_level = 0;                                 // for a sweep of this level
  std::array<std::array<std::vector<overtone>, 2>, 3> over; // of each, 2nd and 3rd
  bool rings_on = false;                                    // the filter is longer than its window
  double noise = 0, hum = 0, hum_hz = 0;                    // dB against full scale
  bool noise_heard = false, dead_silence = false;
  std::array<double, 3> sweeps{};         // how loud each of them was played, dB
  double sweep_level = 0;                 // dB against full scale, of the loud sweep at 1 kHz
  signal marks;                           // the gain at each mark, dB; NaN when it was not heard
  std::vector<std::vector<stair>> stairs; // as `tones`
  std::vector<reaction> jumps;            // loud and soft tone of each jump
  std::optional<under_many> many;
  double burst_first = 0, burst_last = 0; // peak against the filter's, dB
  std::optional<song_reading> song;
};
inline constexpr std::size_t size = 1 << 19; // of a stored response, 0.09 Hz apart

namespace detail {
inline std::span<const double> cut(std::span<const double> x, double from, double seconds) {
  return x.subspan(static_cast<std::size_t>(std::lround(from * rate)),
                   static_cast<std::size_t>(std::lround(seconds * rate)));
}

// The bass may ring for seconds, and the sweep left it early enough to be heard for that long.
// The rest is over soon, and a longer look would only add noise.
inline constexpr double bass_rings = 8, rest_rings = 1.2;
inline response whole_response(const signal& all) {
  auto low = around(all, 0, 0.3, bass_rings, size, rate);
  const auto high = around(all, 0, 0.3, rest_rings, size, rate);
  for (std::size_t i = 0; i < size; ++i) {
    const double part = rise(std::fabs(pitch_of(i, size, rate)), 150, 300);
    low[i] = low[i] * (1 - part) + high[i] * part;
  }
  return {std::move(low), rate};
}
// Whether two sweeps say the same but for noise: within 0.05 dB over a third of an octave, and
// what `noise` times `nothing` adds to the softer one, `b`.
inline bool alike(const response& a, const response& b, const response& nothing, double noise) {
  for (double hz = 25; hz < 16000; hz *= std::exp2(1. / 3)) {
    double sum = 0, power = 0;
    for (int i = -4; i <= 4; ++i) {
      const double at = hz * std::exp2(i / 24.);
      sum += db(a.at(at) / b.at(at)) / 9;
      power += std::pow(noise * nothing.at(at) / b.at(at), 2) / 9;
    }
    if (std::fabs(sum) > 0.05 + 4.3 * std::sqrt(power))
      return false;
  }
  return true;
}
// A silence as long as a sweep and what still belongs to it, out of the recorded one, again and
// again.
inline signal still_of(const signal& got, const piece& quiet) {
  const auto some = cut(got, quiet.start + 0.3, quiet.seconds - 0.4);
  const auto soft = static_cast<std::size_t>(0.05 * rate), much = some.size() - soft;
  signal out(static_cast<std::size_t>(std::lround((up_through_all.seconds + tail) * rate)));
  for (std::size_t from = 0; from < out.size(); from += much)
    for (std::size_t i = 0; i < some.size() && from + i < out.size(); ++i) {
      const auto end = std::min(i, some.size() - 1 - i);
      const double w = end < soft ? static_cast<double>(end) / static_cast<double>(soft) : 1;
      out[from + i] += std::sqrt(w) * some[i];
    }
  return out;
}
// How a response goes on where its window begins to close, in the bass and in the rest.
struct fading {
  double top, late,
      nothing; // its loudest; there; and what is there before it begins, or without it
};
inline std::array<fading, 2> fading_of(const signal& all) {
  const auto places = transformed(all, all.size());
  const auto loud = [&](const signal& x, double from, double to) {
    const auto n = static_cast<std::ptrdiff_t>(x.size());
    double sum = 0;
    const auto a = static_cast<std::ptrdiff_t>(from * rate);
    const auto b = static_cast<std::ptrdiff_t>(to * rate);
    for (std::ptrdiff_t i = a; i < b; ++i)
      sum += std::pow(x[static_cast<std::size_t>((i + n) % n)], 2);
    return std::sqrt(sum / static_cast<double>(b - a));
  };
  // Both bands from one transform: the bass as the real part, the rest as the imaginary one.
  spectrum both(places.size());
  for (std::size_t i = 0; i < both.size(); ++i) {
    const double hz = std::fabs(pitch_of(i, both.size(), rate));
    both[i] = places[i] * complex(band_at(hz, 8, 150), band_at(hz, 300, 20000));
  }
  transform(both, true);
  signal bass(both.size()), rest(both.size());
  for (std::size_t i = 0; i < both.size(); ++i)
    bass[i] = both[i].real(), rest[i] = both[i].imag();
  const auto end_of = [&](const signal& band, double window) {
    double top = 0;
    for (double t = 0; t < 0.5; t += 0.05)
      top = std::max(top, loud(band, t, t + 0.05));
    return fading{top, loud(band, 0.6 * window, 0.7 * window), loud(band, -7.5, -6.5)};
  };
  return {end_of(bass, bass_rings), end_of(rest, rest_rings)};
}
inline response order_of(const signal& all, double order) {
  return {around(all, up_through_all.harmonic_at(order), 0.1, 0.12, size / 4, rate), rate};
}
// What silence alone gives in the place of a sweep of one level. All sweeps are the same but for
// their level, so for another it is `factor` times as much.
struct stillness {
  double level;
  response whole;
  std::vector<response> overtones;
  std::array<fading, 2> ends;
  stillness(const signal& all, double its_level)
      : level(its_level), whole(whole_response(all)), ends(fading_of(all)) {
    for (const double order : {1.6, 2., 2.45, 3., 3.6})
      overtones.push_back(order_of(all, order));
  }
  [[nodiscard]] double factor(double other_level) const { return from_db(level - other_level); }
};
// Whether it rings on longer than its window: heard in the louder sweeps there, above the noise
// and less than 60 dB under its loudest, and in no sweep missing where it had to be heard. What
// one sweep alone has is not the filter's.
inline bool rings_on(std::span<const std::array<fading, 2>> sweeps) {
  for (std::size_t band = 0; band < 2; ++band) {
    const auto& [top, late, nothing] = sweeps[std::min<std::size_t>(1, sweeps.size() - 1)][band];
    if (late < 3 * nothing || late < 1e-3 * top)
      continue;
    if (std::ranges::none_of(sweeps, [&](const auto& other) {
          const double due = 0.5 * late / top * other[band].top;
          return other[band].late < due && 3 * other[band].nothing < due;
        }))
      return true;
  }
  return false;
}
// The second and third harmonic of every pitch. What lies half way between two harmonics' places
// is noise, and so is what silence alone gives.
inline std::array<std::vector<overtone>, 2> overtones_of(const score& what, const signal& all,
                                                         const stillness& still, double level,
                                                         const response& own) {
  std::array<std::vector<overtone>, 2> out;
  const response nothing = order_of(all, 2.45);
  for (std::size_t k = 0; k < 2; ++k) {
    const double order = static_cast<double>(k + 2);
    const response its = order_of(all, order);
    for (double hz = 20; hz * order < 20000; hz *= std::exp2(1. / 12)) {
      double usual = 0;
      for (const auto& each : still.overtones)
        usual += std::pow(still.factor(level) * each.at(hz * order), 2) /
                 static_cast<double>(still.overtones.size());
      // The overtone was divided by how loud the sweep is at its place, not at the tone's.
      const double tone = own.at(hz) * what.shade(hz) / what.shade(hz * order),
                   found = its.at(hz * order) / tone,
                   noise = std::max(nothing.at(hz * order), std::sqrt(usual)) / tone;
      out[k].push_back(
          {hz, db(found), found > 3 * noise ? 100 * std::sqrt(found * found - noise * noise) : 0});
    }
  }
  return out;
}

inline std::vector<stair> stairs_of(const signal& got, const signal& due, const piece& p) {
  std::vector<stair> all;
  for (int i = 0; i < stair_count; ++i) {
    const double from = p.start + i * stair_seconds + 0.24, length = 0.5;
    const auto y = cut(got, from, length), d = cut(due, from, length);
    const complex heard = tone_in(y, 0, p.hz, rate), should = tone_in(d, 0, p.hz, rate);
    const double base = std::abs(heard);
    stair one{p.level + stairs_step * (i + 1 - stair_count),
              db(base / std::abs(should)),
              0,
              {},
              db(base)};
    // What the filter makes of the last step's end is no overtone.
    signal rest(y.begin(), y.end());
    const double gain = base / std::abs(should);
    for (std::size_t n = 0; n < rest.size(); ++n)
      rest[n] -= gain * d[n];
    double sum = 0;
    for (int k = 2; k <= 12 && p.hz * k < 20000; ++k) {
      // An overtone is in both, a mistake of the computed sound only in the rest.
      const double found = std::min(std::norm(tone_in(rest, 0, k * p.hz, rate)),
                                    std::norm(tone_in(y, 0, k * p.hz, rate)));
      // Under a Hann window of 0.5 s, a pitch 5 Hz away is another one.
      double noise = 0;
      for (const double away : {-15., -12., -9., -6., 6., 9., 12., 15.})
        noise += std::norm(tone_in(rest, 0, k * p.hz + away, rate)) / 8;
      // Noise alone passes this once in 20,000 looks, and a take has 264.
      if (found > 20 * noise)
        sum += found - noise;
      if (k <= 5)
        one.harmonics[static_cast<std::size_t>(k - 2)] = db(std::sqrt(found) / base);
    }
    one.distortion = 100 * std::sqrt(sum) / base;
    all.push_back(one);
  }
  return all;
}

// How the gain of one tone goes while the loud one jumps up at 2 s and down at 4 s.
// Beside a loud bass the 1 kHz is read over two whole waves of that bass: a tip that is cut takes
// a part of it away within each wave, and no detector did that.
inline reaction reaction_of(const signal& got, const signal& due, const piece& p, double hz) {
  const double window = hz < 100 ? 0.0667 : p.hz < 100 ? 2 / p.hz : 0.01, hop = 0.001;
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
  reaction out{
      .hz = hz, .moved = during - before, .least_ms = 500 * window, .returned = after - during};
  const auto until = [&](double from, double end, double goes_from, double goes_to, double part) {
    for (std::size_t i = place(from); i < place(end); ++i)
      if ((gains[i] - goes_from) / (goes_to - goes_from) >= part)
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
    out.down_ms = until(2, 3.9, before, during, 0.632);
  if (std::fabs(out.returned) > 0.1) {
    out.back_ms = until(4, 6.8, during, after, 0.632);
    out.waits_ms = until(4 + window / 2, 6.8, during, after, 0.15) + 500 * window;
  }
  return out;
}

inline void silence_of(ear& out, const signal& got, const piece& p) {
  const auto quiet = cut(got, p.start + 0.3, p.seconds - 0.4);
  const std::size_t n = power_of_two(quiet.size());
  spectrum a(n);
  double windows = 0;
  for (std::size_t i = 0; i < quiet.size(); ++i) {
    const double w =
        0.5 - 0.5 * std::cos(2 * pi * static_cast<double>(i) / static_cast<double>(quiet.size()));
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

// Both ends of what the sweep reaches.
inline spectrum audible_part() {
  spectrum out(size);
  for (std::size_t i = 0; i < size; ++i) {
    const double hz = std::fabs(pitch_of(i, size, rate));
    out[i] = rise(hz, 6, 9) * (1 - rise(hz, 20500, 21800));
  }
  return out;
}
} // namespace detail

// What channel `side` of `got` says. `sent` and `got` are on one clock and equally long;
// `has(piece)` says whether a piece was recorded; `wanders` that the two clocks do not run evenly.
template <class Has>
ear listen(const score& what, const stereo& sent, const signal& got, std::size_t side, bool wanders,
           Has&& has) {
  using namespace detail;
  ear out;
  std::size_t sweeps = 0;
  std::vector<std::array<fading, 2>> ends;
  std::optional<stillness> still;
  for (const auto& p : what.pieces) {
    if (p.what == part::quiet && has(p))
      silence_of(out, got, p);
    if (p.what != part::sweep)
      continue;
    out.sweeps[sweeps] = p.level;
    if (has(p)) {
      const double length = up_through_all.seconds + tail;
      const auto of = cut(sent[side], p.start, length);
      if (!still)
        still.emplace(unfolded(of, still_of(got, *what.first(part::quiet)), up_through_all, rate),
                      p.level);
      const auto all = unfolded(of, cut(got, p.start, length), up_through_all, rate);
      out.at[sweeps] = whole_response(all);
      out.over[sweeps] = overtones_of(what, all, *still, p.level, out.at[sweeps]);
      if (sweeps == 1)
        out.sweep_level = p.level + db(out.at[1].at(1000));
      ends.push_back(fading_of(all));
      for (std::size_t band = 0; band < 2; ++band)
        ends.back()[band].nothing =
            std::max(ends.back()[band].nothing, still->factor(p.level) * still->ends[band].late);
    }
    ++sweeps;
  }
  if (out.at[0].empty())
    return out;
  // The softest one: a device that turns loud sounds down has its own curve there. But the louder
  // ones have less noise, so the loudest that has the same curve is taken.
  const std::size_t softest = out.at[2].empty() ? 0 : 2;
  out.filter = out.at[softest];
  for (const std::size_t louder : {0, 1})
    if (louder != softest && !out.at[louder].empty() &&
        alike(out.at[louder], out.at[softest], still->whole, still->factor(out.sweeps[softest])))
      out.filter = out.at[louder];
  out.rings_on = detail::rings_on(ends);
  out.nothing_level = still->level;
  out.nothing = std::move(still->whole);

  // What the filter alone makes of the whole signal, in the pitches that a sweep reaches.
  auto through = audible_part();
  const signal heard = filtered(got, through);
  for (std::size_t i = 0; i < size; ++i)
    through[i] *= out.filter.places()[i];
  signal due = filtered(sent[side], through);

  for (const double at : what.marks) {
    const piece its{part::left, at, mark_seconds + 0.02};
    if (!has(its)) {
      out.marks.push_back(std::nan(""));
      continue;
    }
    const auto y = cut(heard, at, its.seconds), d = cut(due, at, its.seconds);
    double both = 0, own = 0;
    for (std::size_t i = 0; i < y.size(); ++i)
      both += y[i] * d[i], own += d[i] * d[i];
    out.marks.push_back(db(both / own));
  }
  std::vector<const piece*> of_many;
  for (const auto& p : what.pieces) {
    if (!has(p))
      continue;
    if (p.what == part::stairs)
      out.stairs.push_back(stairs_of(heard, due, p));
    if (p.what == part::jump) {
      out.jumps.push_back(reaction_of(heard, due, p, p.hz));
      out.jumps.push_back(reaction_of(heard, due, p, p.other));
    }
    if (p.what == part::many)
      of_many.push_back(&p);
    if (p.what == part::bursts)
      for (const int which : {0, 5}) {
        const auto y = cut(heard, p.start + which * 0.6, 0.35),
                   d = cut(due, p.start + which * 0.6, 0.35);
        double top = 0, should = 0;
        for (std::size_t i = 0; i < y.size(); ++i)
          top = std::max(top, std::fabs(y[i])), should = std::max(should, std::fabs(d[i]));
        (which == 0 ? out.burst_first : out.burst_last) = db(top / should);
      }
  }
  if (of_many.size() == 2) {
    const piece* silence = what.first(part::quiet);
    out.many = many_of(heard, due, sent, side, *of_many[0], *of_many[1],
                       cut(heard, silence->start + 0.5, 2 * many_tones::period / rate));
    // What comes from the other channel belongs to the filter too, where the two differ.
    signal apart(sent[0].size());
    for (std::size_t i = 0; i < apart.size(); ++i)
      apart[i] = sent[1 - side][i] - sent[side][i];
    const auto more = filtered(apart, out.many->from_the_other(size));
    for (std::size_t i = 0; i < due.size(); ++i)
      due[i] += more[i];
  }
  if (const piece* p = what.first(part::song); p && has(*p))
    out.song = song_of(cut(heard, p->start, p->seconds), cut(due, p->start, p->seconds), wanders);
  return out;
}
} // namespace kit
