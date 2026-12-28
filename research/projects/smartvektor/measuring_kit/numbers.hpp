// The arithmetic of the measuring kit's prototype (plan/adhoc/scratch-measuring-kit.md): a
// Fourier transform, a sound read at any clock, and small helpers. Hosted, for research; what of
// it becomes a library is in that plan.
#pragma once
#include <algorithm>
#include <cmath>
#include <complex>
#include <cstddef>
#include <numbers>
#include <span>
#include <utility>
#include <vector>

namespace kit {
using complex = std::complex<double>;
using signal = std::vector<double>;
using spectrum = std::vector<complex>;
inline constexpr double pi = std::numbers::pi;

inline double db(double ratio) { return 20 * std::log10(std::max(std::fabs(ratio), 1e-15)); }
inline double from_db(double decibels) { return std::pow(10, decibels / 20); }

inline std::size_t power_of_two(std::size_t least) {
  std::size_t n = 1;
  while (n < least)
    n *= 2;
  return n;
}

// In place; the length is a power of two. Forwards unscaled, backwards divided by the length.
inline void transform(spectrum& a, bool back = false) {
  const std::size_t n = a.size();
  static spectrum turns(1); // of each half length, one after the other
  for (std::size_t half = turns.size(); half < n; half *= 2) {
    turns.resize(2 * half);
    for (std::size_t k = 0; k < half; ++k)
      turns[half + k] = std::polar(1., -pi * static_cast<double>(k) / static_cast<double>(half));
  }
  for (std::size_t i = 1, j = 0; i < n; ++i) {
    std::size_t bit = n >> 1;
    for (; j & bit; bit >>= 1)
      j ^= bit;
    j ^= bit;
    if (i < j)
      std::swap(a[i], a[j]);
  }
  const auto join = [&](std::size_t from, std::size_t half) {
    const complex *w = &turns[half], *top = w + half;
    for (complex *low = &a[from], *high = low + half; w != top; ++w, ++low, ++high) {
      const double wi = back ? -w->imag() : w->imag();
      const complex turned(high->real() * w->real() - high->imag() * wi,
                           high->real() * wi + high->imag() * w->real());
      *high = *low - turned;
      *low += turned;
    }
  };
  constexpr std::size_t near = 1 << 14; // what fits a cache is finished before the next piece
  for (std::size_t from = 0; from < n; from += near)
    for (std::size_t half = 1; half < std::min(near, n); half *= 2)
      for (std::size_t i = from; i < std::min(from + near, n); i += 2 * half)
        join(i, half);
  for (std::size_t half = near; half < n; half *= 2)
    for (std::size_t i = 0; i < n; i += 2 * half)
      join(i, half);
  if (back)
    for (auto& each : a)
      each /= static_cast<double>(n);
}
inline spectrum transformed(std::span<const double> x, std::size_t n) {
  spectrum a(n);
  std::copy_n(x.begin(), std::min(n, x.size()), a.begin());
  transform(a);
  return a;
}
// The pitch of a place in a spectrum of `n`, negative in its upper half.
inline double pitch_of(std::size_t i, std::size_t n, double rate) {
  const double place = static_cast<double>(i), all = static_cast<double>(n);
  return (i <= n / 2 ? place : place - all) * rate / all;
}

// 0 below `from`, 1 above `to`, smooth between in the logarithm.
inline double rise(double hz, double from, double to) {
  if (hz <= from)
    return 0;
  if (hz >= to)
    return 1;
  return 0.5 - 0.5 * std::cos(pi * std::log(hz / from) / std::log(to / from));
}
// Both ends of what the sweep reaches.
inline double audible(double hz) { return rise(hz, 6, 9) * (1 - rise(hz, 20500, 21800)); }

// A sound at places between its samples: a sinc under a Kaiser window, 32 samples to each side.
class between {
public:
  static constexpr int reach = 32, fine = 2048;
  between() : table_(reach * fine + 2) {
    const auto bessel = [](double x) {
      double sum = 1, term = 1;
      for (int k = 1; k < 60; ++k)
        sum += term *= (x / (2 * k)) * (x / (2 * k));
      return sum;
    };
    for (std::size_t i = 0; i < table_.size(); ++i) {
      const double x = static_cast<double>(i) / fine, u = std::min(1., x / reach);
      table_[i] = (i == 0 ? 1 : std::sin(pi * x) / (pi * x)) * bessel(12 * std::sqrt(1 - u * u)) /
                  bessel(12);
    }
  }
  [[nodiscard]] double at(std::span<const double> x, double place) const {
    const auto base = static_cast<std::ptrdiff_t>(std::floor(place));
    double sum = 0;
    for (std::ptrdiff_t i = base - reach + 1; i <= base + reach; ++i) {
      if (i < 0 || i >= static_cast<std::ptrdiff_t>(x.size()))
        continue;
      const double far = std::fabs(place - static_cast<double>(i)) * fine;
      const auto cell = static_cast<std::size_t>(far);
      const double part = far - static_cast<double>(cell);
      sum += x[static_cast<std::size_t>(i)] *
             (table_[cell] + part * (table_[std::min(cell + 1, table_.size() - 1)] - table_[cell]));
    }
    return sum;
  }

private:
  signal table_;
};

// The strength and phase of one pitch in a piece of a sound, under a Hann window; `first` is the
// piece's place in the whole, so that pieces of one tone agree.
inline complex tone_in(std::span<const double> x, double first, double hz, double rate) {
  complex sum = 0;
  double all = 0;
  for (std::size_t i = 0; i < x.size(); ++i) {
    const double at = static_cast<double>(i);
    const double w = 0.5 - 0.5 * std::cos(2 * pi * (at + 0.5) / static_cast<double>(x.size()));
    sum += w * x[i] * std::polar(1., -2 * pi * std::fmod(hz * (first + at) / rate, 1.));
    all += w;
  }
  return 2. * sum / all;
}
inline double power_in(std::span<const double> x) {
  double sum = 0;
  for (const double each : x)
    sum += each * each;
  return x.empty() ? 0 : sum / static_cast<double>(x.size());
}
// The value below which `part` of them lie.
inline double quantile(signal values, double part) {
  if (values.empty())
    return 0;
  const auto at = static_cast<std::ptrdiff_t>(part * static_cast<double>(values.size() - 1));
  std::nth_element(values.begin(), values.begin() + at, values.end());
  return values[static_cast<std::size_t>(at)];
}
} // namespace kit
