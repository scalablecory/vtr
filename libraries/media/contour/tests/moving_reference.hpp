// A second implementation of `contour::moving`, written apart from it: the program whose sound
// was chosen by listening. It moves the knob in every frame, with logarithms of its own, and has
// the bass circuit as a state-variable filter that is moved itself, where the library puts one
// more filter before a circuit at rest. So the two sound alike and share no sample.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <numbers>
#include <vector>

namespace moving_reference {
struct result {
  std::vector<double> sound; // as many channels as came
  std::vector<double> place; // of the bass knob, in each frame
};

// `movement` is above or below 0 as in the library; `rest` is a bass from 0.2 to 0.8.
inline result run(const std::vector<double>& in, std::size_t channels, double rate, double rest,
                  double movement) {
  using std::numbers::pi;
  constexpr double r1 = 20000, r3 = 1600, r4 = 36000, r7 = 100, r10 = 510;
  constexpr double c1 = 1.5e-6, c3 = 330e-9, c5 = 620e-9;
  const auto toward = [&](double ms) { return 1 - std::exp(-1000 / (ms * rate)); };
  struct memory {
    double low1 = 0, low2 = 0, turn_in = 0, turn_out = 0, one = 0, two = 0, in = 0, out = 0;
  };
  std::vector<memory> kept(channels);
  const double rise = r3 * c3 * 2 * rate, fall = (r3 + r4) * c3 * 2 * rate;
  const double middle = 2 * std::tan(pi * 1000 / rate) * rate;
  const double shelf = std::hypot(1, middle * r3 * c3) / std::hypot(1, middle * (r3 + r4) * c3);
  const double ear = std::tan(pi * 120 / rate), ear_gain = 1 / (1 + ear * (ear + std::sqrt(2.0)));
  const double tangent = std::tan(pi * 45 / rate), all_pass = (tangent - 1) / (tangent + 1);
  double fast = 0, before = -80, loudest = 0, since = 1, there = 0, glide = rest, heard = rest;
  result made;
  for (std::size_t at = 0; at < in.size(); at += channels) {
    double size = 0;
    for (std::size_t c = 0; c < channels; ++c) {
      memory& m = kept[c];
      const double left = in[at + c] - m.low2, band = ear_gain * (m.low1 + ear * left);
      const double low = m.low2 + ear * band;
      m.low1 = 2 * band - m.low1;
      m.low2 = 2 * low - m.low2;
      const double turned = all_pass * low + m.turn_in - all_pass * m.turn_out;
      m.turn_in = low;
      m.turn_out = turned;
      size = std::max(size, std::hypot(low, turned));
    }
    fast += toward(size > fast ? 6 : 40) * (size - fast);
    loudest = fast > loudest ? fast : loudest + toward(2500) * (fast - loudest);
    const double now = 20 * std::log10(fast + 1e-4), below = now - 20 * std::log10(loudest + .003);
    since += 1 / rate;
    if (now - before > 2 && below > -14 && since > .15)
      since = 0;
    before += toward(50) * (now - before);
    there += toward(25) * (std::clamp((below + 24) / 10, 0.0, 1.0) - there);
    const double v = std::clamp((since - .03) / .3, 0.0, 1.0);
    const double e = std::clamp((since - .05) / .2, 0.0, 1.0);
    const double far = movement > 0 ? v * v * (3 - 2 * v) : 1 - e * e * (3 - 2 * e);
    glide += toward(5) * (rest + std::fabs(movement) * .7 * there * far - glide);
    heard += toward(5) * (glide - heard);
    made.place.push_back(heard);
    const double rb = r10 + 312.5 * std::pow(32, heard);
    const double first = r7 * c5 + c1 * (rb + r1) + rb * c5;
    const double second = r7 * c5 * c1 * (rb + r1) + rb * c5 * r1 * c1;
    const double g = 1 / (2 * rate * std::sqrt(second)), k = first / std::sqrt(second);
    const double steep = second * middle * middle;
    const double level = std::hypot(1 - steep, first * middle) / steep / shelf;
    for (std::size_t c = 0; c < channels; ++c) {
      memory& m = kept[c];
      const double high = (in[at + c] - (k + g) * m.one - m.two) / (1 + g * (g + k));
      const double band = g * high + m.one, low = g * band + m.two;
      m.one = g * high + band;
      m.two = g * band + low;
      const double out = ((1 + rise) * high + (1 - rise) * m.in - (1 - fall) * m.out) / (1 + fall);
      m.in = high;
      m.out = out;
      made.sound.push_back(level * out);
    }
  }
  return made;
}
} // namespace moving_reference
