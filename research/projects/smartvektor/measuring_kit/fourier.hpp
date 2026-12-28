// A Fourier transform and what is made with it: a filter of any response, one tone's strength, a
// band of a sound. It knows nothing of the measuring kit, so that it can become a library.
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

// The turns that a transform of up to `n` places needs, of each half length one after the other.
// Made once for each thread, and longer when a longer one asks.
inline const spectrum& turns_for(std::size_t n) {
  thread_local spectrum turns(1);
  for (std::size_t half = turns.size(); half < n; half *= 2) {
    turns.resize(2 * half);
    for (std::size_t k = 0; k < half; ++k)
      turns[half + k] = std::polar(1., -pi * static_cast<double>(k) / static_cast<double>(half));
  }
  return turns;
}
// In place; the length is a power of two. Forwards unscaled, backwards divided by the length.
inline void transform(spectrum& a, bool back = false) {
  const std::size_t n = a.size();
  const spectrum& turns = turns_for(n);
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
  // Two such steps at once, `half` and then twice that: the memory is gone through half as often.
  const auto join_twice = [&](std::size_t from, std::size_t half) {
    const auto by = [back](const complex& x, const complex& w) {
      const double wi = back ? -w.imag() : w.imag();
      return complex(x.real() * w.real() - x.imag() * wi, x.real() * wi + x.imag() * w.real());
    };
    const complex *one = &turns[half], *two = &turns[2 * half], *three = two + half;
    complex *a0 = &a[from], *a1 = a0 + half, *a2 = a1 + half, *a3 = a2 + half;
    for (std::size_t k = 0; k < half; ++k) {
      const complex x1 = by(a1[k], one[k]), x3 = by(a3[k], one[k]);
      const complex low = a0[k] + x1, high = a0[k] - x1;
      const complex u = by(a2[k] + x3, two[k]), v = by(a2[k] - x3, three[k]);
      a0[k] = low + u, a1[k] = high + v, a2[k] = low - u, a3[k] = high - v;
    }
  };
  // All steps from `half` up to a length of `much`, over the piece at `from`.
  const auto join_all = [&](std::size_t from, std::size_t half, std::size_t much) {
    for (; 4 * half <= much; half *= 4)
      for (std::size_t i = from; i < from + much; i += 4 * half)
        join_twice(i, half);
    if (2 * half <= much)
      for (std::size_t i = from; i < from + much; i += 2 * half)
        join(i, half);
  };
  // What fits a cache is finished before the next piece.
  const std::size_t near = std::min(n, std::size_t(1) << 14);
  for (std::size_t from = 0; from < n; from += near)
    join_all(from, 1, near);
  join_all(0, near, n);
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

// `x` through a filter given as its response at the places of a spectrum. The filter may answer
// for three quarters of the spectrum's length, and for the last quarter before the sound; what it
// says after the end of `x` is dropped. The memory is that of the filter, however long `x` is.
inline signal filtered(std::span<const double> x, spectrum response) {
  const std::size_t length = response.size(), n = 2 * length;
  transform(response, true);
  spectrum kernel(n);
  for (std::size_t i = 0; i < length; ++i)
    kernel[i < length * 3 / 4 ? i : n - length + i] = response[i].real();
  transform(kernel);
  signal out(x.size());
  // Two blocks at once: the second is the imaginary part.
  for (std::size_t from = 0; from < x.size(); from += 2 * length) {
    spectrum a(n);
    for (std::size_t i = 0; i < length; ++i) {
      const std::size_t one = from + i, two = one + length;
      a[i] = {one < x.size() ? x[one] : 0, two < x.size() ? x[two] : 0};
    }
    transform(a);
    for (std::size_t i = 0; i < n; ++i)
      a[i] *= kernel[i];
    transform(a, true);
    const auto start = static_cast<std::ptrdiff_t>(from), whole = static_cast<std::ptrdiff_t>(n);
    for (std::ptrdiff_t i = 0; i < whole; ++i) {
      const std::ptrdiff_t at = start + (i < whole * 3 / 4 ? i : i - whole);
      const auto put = [&](std::ptrdiff_t place, double value) {
        if (place >= 0 && place < static_cast<std::ptrdiff_t>(out.size()))
          out[static_cast<std::size_t>(place)] += value;
      };
      put(at, a[static_cast<std::size_t>(i)].real());
      put(at + static_cast<std::ptrdiff_t>(length), a[static_cast<std::size_t>(i)].imag());
    }
  }
  return out;
}

// Two sounds in one transform: `x` as the real part, and `y` as the imaginary one.
inline spectrum transformed(std::span<const double> x, std::span<const double> y, std::size_t n) {
  spectrum a(n);
  for (std::size_t i = 0; i < std::min(n, std::max(x.size(), y.size())); ++i)
    a[i] = {i < x.size() ? x[i] : 0, i < y.size() ? y[i] : 0};
  transform(a);
  return a;
}
// 1 between two pitches and 0 outside, with soft ends.
inline double band_at(double hz, double from, double to) {
  return rise(hz, from / 1.1, from * 1.1) * (1 - rise(hz, to / 1.1, to * 1.1));
}
// What of a sound lies between two pitches; of two sounds in one spectrum, both.
inline spectrum bands_of(const spectrum& all, double from, double to, double rate) {
  spectrum part(all.size());
  for (std::size_t i = 0; i < all.size(); ++i) {
    const double hz = std::fabs(pitch_of(i, all.size(), rate));
    part[i] = all[i] * band_at(hz, from, to);
  }
  transform(part, true);
  return part;
}
inline signal band_of(const spectrum& all, double from, double to, double rate) {
  const auto part = bands_of(all, from, to, rate);
  signal out(part.size());
  for (std::size_t i = 0; i < out.size(); ++i)
    out[i] = part[i].real();
  return out;
}

// The strength and phase of one pitch in a piece of a sound, under a Hann window; `first` is the
// piece's place in the whole, so that pieces of one tone agree.
inline complex tone_in(std::span<const double> x, double first, double hz, double rate) {
  complex sum = 0;
  double all = 0;
  const double once = 2 * pi / static_cast<double>(x.size()); // around the window
  const complex step = std::polar(1., -2 * pi * hz / rate), window_step = std::polar(1., once);
  complex turn, window;
  for (std::size_t i = 0; i < x.size(); ++i) {
    const double at = static_cast<double>(i);
    if (i % 256 == 0) { // the rounding of 256 steps is far below any recording's noise
      turn = std::polar(1., -2 * pi * std::fmod(hz * (first + at) / rate, 1.));
      window = std::polar(1., once * (at + 0.5));
    }
    const double w = 0.5 - 0.5 * window.real();
    sum += w * x[i] * turn;
    all += w;
    turn = {turn.real() * step.real() - turn.imag() * step.imag(),
            turn.real() * step.imag() + turn.imag() * step.real()};
    window = {window.real() * window_step.real() - window.imag() * window_step.imag(),
              window.real() * window_step.imag() + window.imag() * window_step.real()};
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
