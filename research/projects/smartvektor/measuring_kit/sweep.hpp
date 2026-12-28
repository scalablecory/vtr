// A tone that rises through all pitches, and what the recording of one says: the response of what
// it went through, and the overtones that were added, by their order (Farina's method). It knows
// nothing of the measuring kit's score, so that it can become a library with fourier.hpp.
//
// The sweep spends as long on each octave as on the next. Divided out of the recording, it leaves
// the response at time 0. The k-th harmonic of a pitch was heard when the sweep had not yet come
// to that pitch, always by the same time, so it stands before 0, at `harmonic_at(k)`.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <span>
#include <vector>

#include "fourier.hpp"

namespace kit {
struct sweep {
  double from = 4, to = 22000, seconds = 10;                                  // Hz, Hz, s
  [[nodiscard]] double fold() const { return seconds / std::log(to / from); } // s for a factor e
  [[nodiscard]] double at(double t) const {
    if (t < 0 || t >= seconds)
      return 0;
    const double ends = std::min({1., t / 0.05, (seconds - t) / 0.005});
    return std::sin(2 * pi * from * fold() * std::expm1(t / fold())) *
           (0.5 - 0.5 * std::cos(pi * ends));
  }
  [[nodiscard]] double harmonic_at(double k) const { return -fold() * std::log(k); }
};

// The impulse response between what was sent and what came, both from the sweep's beginning and
// on one clock. What comes before 0 is at the end of the result.
inline signal unfolded(std::span<const double> sent, std::span<const double> got, const sweep& what,
                       double rate) {
  const std::size_t n = power_of_two(sent.size() + static_cast<std::size_t>(what.seconds * rate));
  auto x = transformed(sent, n);
  const auto y = transformed(got, n);
  double most = 0;
  for (const auto& each : x)
    most = std::max(most, std::norm(each));
  for (std::size_t i = 0; i < n; ++i) {
    const double hz = std::fabs(pitch_of(i, n, rate));
    x[i] = y[i] * std::conj(x[i]) / (std::norm(x[i]) + 1e-12 * most) *
           rise(hz, what.from, 1.25 * what.from) * (1 - rise(hz, 0.991 * what.to, 1.018 * what.to));
  }
  transform(x, true);
  signal out(n);
  for (std::size_t i = 0; i < n; ++i)
    out[i] = x[i].real();
  return out;
}

// The part of a response from `before` to `after` seconds around `at`, with soft ends, as a
// spectrum of `size` places.
inline spectrum around(const signal& response, double at, double before, double after,
                       std::size_t size, double rate) {
  spectrum out(size);
  const auto n = static_cast<std::ptrdiff_t>(response.size());
  const auto middle = static_cast<std::ptrdiff_t>(std::llround(at * rate));
  const auto room = static_cast<std::ptrdiff_t>(size);
  for (auto i = -static_cast<std::ptrdiff_t>(before * rate);
       i < static_cast<std::ptrdiff_t>(after * rate); ++i) {
    const double t = static_cast<double>(i) / rate;
    const double w = t < 0 ? 1 - rise(1 - t / before, 1.7, 2) : 1 - rise(1 + t / after, 1.7, 2);
    out[static_cast<std::size_t>((i + room) % room)] =
        w * response[static_cast<std::size_t>(((i + middle) % n + n) % n)];
  }
  transform(out);
  return out;
}

// A response by its pitches, with the power averaged over 1/24 octave.
class response {
public:
  response() = default;
  response(spectrum places, double rate)
      : places_(std::move(places)), sums_(places_.size() / 2 + 2),
        cell_(rate / static_cast<double>(places_.size())) {
    for (std::size_t i = 0; i + 1 < sums_.size(); ++i)
      sums_[i + 1] = sums_[i] + std::norm(places_[i]);
  }
  [[nodiscard]] bool empty() const { return places_.empty(); }
  [[nodiscard]] double cell() const { return cell_; } // Hz from one place to the next
  [[nodiscard]] const spectrum& places() const { return places_; }
  [[nodiscard]] double at(double hz) const { // the magnitude
    const auto place = [&](double at) {
      return std::min(static_cast<std::size_t>(std::lround(at / cell_)), sums_.size() - 2);
    };
    const std::size_t from = place(hz * 0.9857), to = place(hz * 1.0145);
    return std::sqrt((sums_[to + 1] - sums_[from]) / static_cast<double>(to - from + 1));
  }
  // Magnitude and phase at one pitch, between two places.
  [[nodiscard]] complex exactly(double hz) const {
    const double at = hz / cell_;
    const auto place = static_cast<std::size_t>(at);
    const double part = at - static_cast<double>(place);
    return places_[place] * (1 - part) + places_[place + 1] * part;
  }

private:
  spectrum places_;
  signal sums_;
  double cell_ = 1;
};

// The turn of each pitch, in radians, in the filter of this magnitude that delays nothing
// needlessly; `logs` are natural logarithms of the magnitude at the places 0 to half of `size`.
inline signal least_phase(std::span<const double> logs, std::size_t size) {
  const std::size_t half = size / 2;
  spectrum folded(size);
  for (std::size_t i = 0; i < size; ++i)
    folded[i] = logs[i <= half ? i : size - i];
  transform(folded, true);
  for (std::size_t i = 1; i < half; ++i)
    folded[i] *= 2, folded[size - i] = 0;
  transform(folded);
  signal out(half);
  for (std::size_t i = 0; i < half; ++i)
    out[i] = folded[i].imag();
  return out;
}
} // namespace kit
