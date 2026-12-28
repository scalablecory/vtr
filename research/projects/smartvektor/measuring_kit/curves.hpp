// The curve of a device alone: a take with it against one without. And the setting of Contour
// whose curve is nearest.
#pragma once
#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>
#include <vtr/contour/model.hpp>
#include <vtr/filter_design/response.hpp>

#include "fourier.hpp"
#include "reading.hpp"
#include "sweep.hpp"

namespace kit {
struct curve {
  std::vector<double> hz, gain, phase; // dB against 1 kHz; degrees, the delay taken out
  std::vector<double> excess;          // degrees beyond what the magnitude implies
  double at_1k = 0;                    // dB, louder or softer than the cable
  bool inverted = false;
};
inline std::vector<double> grid() {
  std::vector<double> out;
  for (int i = -132; i <= 104; ++i) // 24 to the octave around 1 kHz: 22 Hz to 20 kHz
    out.push_back(1000 * std::exp2(i / 24.));
  return out;
}
inline curve compare(const response& run, const response& card) {
  curve out;
  // The phase that a filter of this magnitude has if it delays nothing needlessly, from the
  // logarithm of the magnitude over all pitches; below 6.5 Hz and above 20 kHz it is continued.
  const std::size_t half = size / 2;
  const double cell = run.cell();
  const auto ratio = [&](double hz) { return run.at(hz) / card.at(hz); };
  signal logs(half + 1);
  constexpr double lowest = 6.5;
  const double low = std::log(ratio(lowest)),
               slope = (std::log(ratio(9)) - low) / std::log(9 / lowest),
               high = std::log(ratio(19500));
  for (std::size_t i = 0; i <= half; ++i) {
    const double hz = static_cast<double>(i) * cell;
    logs[i] = hz < lowest  ? low + slope * std::log(std::max(hz, cell) / lowest)
              : hz > 19500 ? high
                           : std::log(ratio(hz));
  }
  const auto least = least_phase(logs, size);
  // What is left is a delay, which two separate recordings leave open, and perhaps a half turn.
  spectrum left(half);
  for (std::size_t i = 1; i < half; ++i) {
    const complex h = run.places()[i] / card.places()[i];
    left[i] = h / std::abs(h) * std::polar(1., -least[i]);
  }
  const auto agrees = [&](double seconds) {
    complex sum = 0;
    for (double hz = 1000; hz < 10000; hz *= 1.01) {
      const auto i = static_cast<std::size_t>(std::lround(hz / cell));
      sum += left[i] * std::polar(1., 2 * pi * static_cast<double>(i) * cell * seconds);
    }
    return sum;
  };
  double delay = 0, best = 0;
  for (double t = -3e-3; t <= 3e-3; t += 1e-5)
    if (const double now = std::abs(agrees(t)); now > best)
      best = now, delay = t;
  for (double step = 5e-6; step > 1e-10; step /= 2)
    for (const double t : {delay - step, delay + step})
      if (const double now = std::abs(agrees(t)); now > best)
        best = now, delay = t;
  out.inverted = agrees(delay).real() < 0;
  const double middle = ratio(1000);
  out.at_1k = db(middle);
  for (const double hz : grid()) {
    const auto i = static_cast<std::size_t>(std::lround(hz / cell));
    complex turned = 0;
    const auto wide = static_cast<std::size_t>(hz * 0.01 / cell);
    for (std::size_t k = i - wide; k <= i + wide; ++k)
      turned += left[k] * std::polar(1., 2 * pi * static_cast<double>(k) * cell * delay);
    const double more = std::arg(out.inverted ? -turned : turned) * 180 / pi;
    out.hz.push_back(hz);
    out.gain.push_back(db(ratio(hz) / middle));
    out.excess.push_back(more);
    out.phase.push_back(std::remainder(least[i] * 180 / pi + more + (out.inverted ? 180 : 0), 360));
  }
  return out;
}

// Contour at the knobs whose curve is nearest, 20 Hz to 18 kHz, both against 1 kHz.
struct nearest {
  double bass = 0, treble = 0, typical = 1e9, worst = 0, worst_hz = 0;
  std::vector<double> gain;
};
inline nearest contour_like(const curve& what) {
  nearest best;
  const auto look = [&](double bass, double treble) {
    const auto filters = vtr::contour::prepare(192000, {bass, treble});
    if (!filters)
      return;
    const auto at = [&](double hz) {
      return vtr::filter_design::response_db(*filters, 192000, hz);
    };
    nearest now{.bass = bass, .treble = treble, .typical = 0, .gain = {}};
    const double middle = at(1000);
    for (std::size_t i = 0; i < what.hz.size(); ++i) {
      now.gain.push_back(at(what.hz[i]) - middle);
      const double off = what.gain[i] - now.gain.back();
      if (what.hz[i] > 18000)
        continue;
      now.typical += off * off;
      if (std::fabs(off) > std::fabs(now.worst))
        now.worst = off, now.worst_hz = what.hz[i];
    }
    now.typical = std::sqrt(now.typical / static_cast<double>(what.hz.size()));
    if (now.typical < best.typical)
      best = now;
  };
  for (int b = 0; b <= 20; ++b)
    for (int t = 0; t <= 20; ++t)
      look(b / 20., t / 20.);
  for (double step = 0.025; step > 0.001; step /= 2)
    for (int turn = 0; turn < 3; ++turn)
      for (const auto& [b, t] : {std::pair{step, 0.}, {-step, 0.}, {0., step}, {0., -step}})
        look(std::clamp(best.bass + b, 0., 1.), std::clamp(best.treble + t, 0., 1.));
  return best;
}
} // namespace kit
