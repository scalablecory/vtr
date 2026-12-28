// Finds the test signal in a recording and puts the recording on the signal's clock: where it
// begins, how far the two clocks drift apart, and whether sound is missing in between.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <span>
#include <vector>

#include "between.hpp"
#include "fourier.hpp"
#include "score.hpp"

namespace kit {
struct alignment {
  double offset = 0; // the recording's frame at the signal's second 0; negative for a late start
  double pace = 0;   // the recording's frames for a second of the signal
  double drift_ppm = 0;
  std::vector<std::size_t> found; // which marks
  std::vector<double> off;        // how far each is from the straight line, in frames
  struct skip {
    double from, to, frames; // seconds of the signal; frames missing (below 0) or too many
  };
  std::vector<skip> skips;
  [[nodiscard]] bool covers(double from, double to, std::size_t frames) const {
    return offset + pace * from >= 0 && offset + pace * to <= static_cast<double>(frames);
  }
};

// Where a mark is in `x`: the peaks of the matched filter's envelope, to a part of a frame.
struct peak {
  double at, height;
};
inline std::vector<peak> peaks_of(std::span<const double> x, double fs) {
  const std::size_t length = static_cast<std::size_t>(mark_seconds * fs);
  const std::size_t n = power_of_two(x.size() + length);
  signal shape(length);
  for (std::size_t i = 0; i < length; ++i)
    shape[i] = chirp(static_cast<double>(i) / fs, mark_seconds);
  auto a = transformed(x, n);
  {
    const auto b = transformed(shape, n);
    for (std::size_t i = 0; i < n; ++i) // the upper half away: what is left is the envelope
      a[i] *= i == 0 || i >= n / 2 ? complex(0) : 2. * std::conj(b[i]);
  }
  transform(a, true);
  // How alike it is to the mark, 0 to 1, so that a loud sweep is no mark. A sweep passes the
  // mark's pitches slowly and never matches more than a small part of it.
  signal sums(x.size() + 1);
  for (std::size_t i = 0; i < x.size(); ++i)
    sums[i + 1] = sums[i] + x[i] * x[i];
  double own = 0;
  for (const double each : shape)
    own += each * each;
  std::vector<peak> all;
  const std::size_t apart = static_cast<std::size_t>(0.05 * fs);
  for (std::size_t i = 1; i + length < x.size(); ++i) {
    const double here = std::abs(a[i]);
    if (here <= std::abs(a[i - 1]) || here < std::abs(a[i + 1]))
      continue;
    const double energy = sums[i + length] - sums[i];
    if (energy <= 0 || here < 0.6 * std::sqrt(own * energy))
      continue;
    const double before = std::abs(a[i - 1]), after = std::abs(a[i + 1]);
    const double at = static_cast<double>(i) + 0.5 * (before - after) / (before - 2 * here + after);
    if (!all.empty() && at - all.back().at < static_cast<double>(apart)) {
      if (here > all.back().height)
        all.back() = {at, here};
    } else {
      all.push_back({at, here});
    }
  }
  return all;
}

inline alignment align(std::span<const double> x, double fs, const score& what) {
  const auto peaks = peaks_of(x, fs);
  alignment best;
  // Every peak could be every mark; the pair that explains the most others is right.
  for (const auto& one : peaks)
    for (const double mark : what.marks) {
      alignment now;
      std::vector<double> places;
      for (std::size_t k = 0; k < what.marks.size(); ++k) {
        const double due = one.at + (what.marks[k] - mark) * fs;
        const double slack = 0.05 * fs; // a skip, or a clock that is far off
        const peak* nearest = nullptr;
        for (const auto& each : peaks)
          if (std::fabs(each.at - due) < slack &&
              (!nearest || std::fabs(each.at - due) < std::fabs(nearest->at - due)))
            nearest = &each;
        if (nearest) {
          now.found.push_back(k);
          places.push_back(nearest->at);
        }
      }
      if (now.found.size() <= best.found.size())
        continue;
      // The pace from the middle one of the marks' neighbors, so that a skip does not bend it.
      signal paces;
      for (std::size_t i = 1; i < places.size(); ++i)
        paces.push_back((places[i] - places[i - 1]) /
                        (what.marks[now.found[i]] - what.marks[now.found[i - 1]]));
      double pace = paces.empty() ? fs : quantile(paces, 0.5);
      signal offsets;
      const auto offsets_at = [&](double at_pace) {
        offsets.clear();
        for (std::size_t i = 0; i < places.size(); ++i)
          offsets.push_back(places[i] - at_pace * what.marks[now.found[i]]);
      };
      offsets_at(pace);
      now.skips.clear();
      // More than a clock that wanders may do: one frame, and one more for 20 s in between.
      for (std::size_t i = 1; i < offsets.size(); ++i) {
        const double from = what.marks[now.found[i - 1]], to = what.marks[now.found[i]];
        if (std::fabs(offsets[i] - offsets[i - 1]) > 1 + 0.05 * (to - from))
          now.skips.push_back({from, to, offsets[i] - offsets[i - 1]});
      }
      if (now.skips.empty() && places.size() > 2) { // a straight line through all
        double st = 0, sp = 0, stt = 0, stp = 0;
        const double many = static_cast<double>(places.size());
        for (std::size_t i = 0; i < places.size(); ++i) {
          const double t = what.marks[now.found[i]];
          st += t, sp += places[i], stt += t * t, stp += t * places[i];
        }
        pace = (many * stp - st * sp) / (many * stt - st * st);
        offsets_at(pace);
      }
      now.pace = pace;
      now.offset = quantile(offsets, 0.5);
      if (now.skips.empty()) {
        now.offset = 0;
        for (const double each : offsets)
          now.offset += each / static_cast<double>(offsets.size());
      }
      for (const double each : offsets)
        now.off.push_back(each - now.offset);
      now.drift_ppm = (pace / fs - 1) * 1e6;
      best = now;
    }
  return best;
}

// The recording as if it had been made with the signal's own clock at `rate`. Two clocks also
// wander, and with `through_marks` a smooth curve through the marks follows that. But a device
// whose bass moves shifts the marks too, a little: so the caller tries both.
inline signal on_the_signals_clock(std::span<const double> x, const alignment& how,
                                   const score& what, std::size_t frames, bool through_marks) {
  static const between reader;
  signal out(frames);
  if (!through_marks || how.found.size() < 2) {
    for (std::size_t i = 0; i < frames; ++i)
      out[i] = reader.at(x, how.offset + how.pace * static_cast<double>(i) / rate);
    return out;
  }
  const auto mark = [&](std::size_t i) { return what.marks[how.found[i]]; };
  const auto slope = [&](std::size_t i) {
    const std::size_t a = i == 0 ? 0 : i - 1, b = std::min(i + 1, how.found.size() - 1);
    return (how.off[b] - how.off[a]) / (mark(b) - mark(a));
  };
  std::size_t next = 1;
  for (std::size_t i = 0; i < frames; ++i) {
    const double t = static_cast<double>(i) / rate;
    while (next + 1 < how.found.size() && t > mark(next))
      ++next;
    const double apart = mark(next) - mark(next - 1);
    const double u = std::clamp((t - mark(next - 1)) / apart, 0., 1.), v = 1 - u;
    const double off = v * v * (1 + 2 * u) * how.off[next - 1] +
                       u * u * (1 + 2 * v) * how.off[next] +
                       u * v * apart * (v * slope(next - 1) - u * slope(next));
    out[i] = reader.at(x, how.offset + how.pace * t + off);
  }
  return out;
}
} // namespace kit
