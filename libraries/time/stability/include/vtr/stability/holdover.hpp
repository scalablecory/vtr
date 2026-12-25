// Holdover simulation: "if the reference (GNSS, PPS, an NTP server) had been lost at time
// T, how far would this clock have drifted by T + h?"
//
// The model is what a disciplined oscillator does when its reference disappears: it keeps
// the phase, frequency (and, with Order 2, frequency drift) it had estimated, by a
// least-squares fit of the phase over a training window of the last W samples, and
// free-runs on that estimate. The phase record x (the clock against the reference, as
// measured while the reference was still there) says what really happened next, so the
// prediction error at horizon h is
//
//   e_T(h) = x[T + h] - p_T(T + h),   p_T the fitted polynomial over x[T - W + 1 .. T].
//
// holdover<K, Order> simulates a loss at every sample T and keeps, for each of K
// horizons, the exact mean, mean square and maximum magnitude of e_T(h) over all T: an
// empirical holdover budget ("after 1 h, 1.2 us rms, 3.4 us worst case") that includes
// the oscillator's real noise, wander, drift and estimation error, and needs no noise
// model. holdover_errors() gives the whole trajectory e_T(1..H) for one T.
//
// Exactness: least-squares coefficients over k = 0 .. W-1 are fractions with a
// denominator that depends on W alone, so every prediction is computed exactly scaled by
//   D1 = W (W^2 - 1)                      (Order 1: phase and frequency; W >= 2)
//   D2 = 60 W (W^2 - 1) (W^2 - 4)         (Order 2: and drift; W >= 3)
// using orthogonal (discrete Legendre) polynomials, so errors are exact ratios over D.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include <vtr/stability/history.hpp>
#include <vtr/stability/ratio.hpp>

namespace vtr::stability {

namespace detail {

// Projections of a window x[0 .. W) onto the orthogonal polynomials, scaled to integers:
//   A0 = sum x_k,  A1 = sum (2k - W + 1) x_k,
//   A2 = sum (3 (2k - W + 1)^2 - (W^2 - 1)) x_k
// from the window sum S0 and moments S1 = sum k x_k, S2 = sum k^2 x_k.
struct projections {
  wide::Int<256> a0, a1, a2;
};

inline constexpr projections project(const wide::Int<256>& s0, const wide::Int<256>& s1,
                                     const wide::Int<256>& s2, std::uint64_t w) noexcept {
  using T = wide::Int<256>;
  const T wm1(w - 1);
  const T w2m1 = T(w) * T(w) - T(1);
  projections p;
  p.a0 = s0;
  p.a1 = T(2) * s1 - wm1 * s0;
  // sum (2k - (W-1))^2 x = 4 S2 - 4 (W-1) S1 + (W-1)^2 S0
  p.a2 = T(3) * (T(4) * s2 - T(4) * wm1 * s1 + wm1 * wm1 * s0) - w2m1 * s0;
  return p;
}

template <unsigned Order>
constexpr wide::Int<256> denominator(std::uint64_t w) noexcept {
  using T = wide::Int<256>;
  const T w2m1 = T(w) * T(w) - T(1);
  if constexpr (Order == 1)
    return T(w) * w2m1;
  else
    return T(60) * T(w) * w2m1 * (T(w) * T(w) - T(4));
}

// D times the fitted polynomial at local index W - 1 + h (h samples after the window).
template <unsigned Order>
constexpr wide::Int<256> predict_scaled(const projections& p, std::uint64_t w,
                                        std::uint64_t h) noexcept {
  using T = wide::Int<256>;
  const T w2m1 = T(w) * T(w) - T(1);
  const T p1 = T(w - 1) + T(2) * T(h); // 2k* - W + 1 at k* = W - 1 + h
  if constexpr (Order == 1) {
    // pred = A0 / W + 3 A1 p1 / (W (W^2 - 1))
    return w2m1 * p.a0 + T(3) * p.a1 * p1;
  } else {
    const T w2m4 = T(w) * T(w) - T(4);
    const T p2 = T(3) * p1 * p1 - w2m1;
    // pred = A0 / W + 3 A1 p1 / (W (W^2-1)) + 5 A2 p2 / (4 W (W^2-1) (W^2-4))
    return T(60) * w2m1 * w2m4 * p.a0 + T(180) * w2m4 * p.a1 * p1 + T(75) * p.a2 * p2;
  }
}

} // namespace detail

template <std::size_t K, unsigned Order = 1, std::size_t Acc = 512>
class holdover {
  static_assert(Order == 1 || Order == 2, "stability::holdover: Order 1 or 2");

public:
  static constexpr unsigned moments = Order + 1;

  // window: the training samples W (>= Order + 1); horizons: h >= 1 each, in samples.
  constexpr holdover(std::uint64_t window, const std::array<std::uint64_t, K>& horizons) noexcept
      : w_(window), h_(horizons), d_(detail::denominator<Order>(window)) {}

  // History entries needed: the window, the longest horizon and one entry before.
  [[nodiscard]] constexpr std::uint64_t span() const noexcept {
    std::uint64_t s = 0;
    for (const auto h : h_)
      s = s > h ? s : h;
    return w_ + s + 1;
  }

  // Tries the losses whose horizons end at each sample pushed since the last call.
  template <class H>
  void update(const H& hist) noexcept {
    update(hist, [](std::size_t) { return true; });
  }
  // The same after every push, for a record with holes: the loss that horizon i of the newest
  // sample would test is tried only if usable(i).
  template <class H, class Usable>
  void update(const H& hist, Usable usable) noexcept {
    static_assert(H::moments >= moments, "stability::holdover: history needs Order + 1 moments");
    for (; next_ < hist.count(); ++next_)
      step(hist, next_, usable);
  }

  // Forgets the trials; the next update starts from the history's newest sample.
  template <class H>
  void reset(const H& hist) noexcept {
    sum_ = {};
    sumsq_ = {};
    max_ = {};
    count_ = {};
    overflow_ = {};
    short_ = {};
    next_ = hist.count();
  }

  // The prediction, from the newest W samples, of the phase h samples ahead (what a
  // holdover starting now would assume), as an exact ratio.
  template <class H>
  [[nodiscard]] constexpr result<ratio<256>> predict(const H& hist,
                                                     std::uint64_t h) const noexcept {
    if (w_ < Order + 1)
      return std::unexpected(error::invalid_m);
    if (hist.count() < w_)
      return std::unexpected(error::too_few_samples);
    const std::uint64_t a = hist.count() - w_;
    if (a > 0 && !hist.holds(a - 1))
      return std::unexpected(error::history_too_small);
    const auto pr = window_projections(hist, a);
    return ratio<256>{detail::predict_scaled<Order>(pr, w_, h), d_.magnitude()};
  }

  [[nodiscard]] constexpr std::uint64_t horizon(std::size_t i) const noexcept { return h_[i]; }
  [[nodiscard]] constexpr std::uint64_t trials(std::size_t i) const noexcept { return count_[i]; }

  // Mean error (bias), phase units: sum e D / (count D).
  [[nodiscard]] constexpr result<ratio<Acc>> mean(std::size_t i) const noexcept {
    if (auto e = check(i); !e)
      return std::unexpected(e.error());
    ratio<Acc> r{sum_[i], wide::UInt<Acc>(d_.magnitude())};
    if (mul_overflow(r.den, wide::UInt<Acc>(count_[i]), r.den))
      return std::unexpected(error::overflow);
    return r;
  }
  // Mean square error, phase units squared (its sqrt_to_double() is the rms error).
  [[nodiscard]] constexpr result<ratio<Acc>> mean_square(std::size_t i) const noexcept {
    if (auto e = check(i); !e)
      return std::unexpected(e.error());
    const wide::UInt<Acc> d(d_.magnitude());
    ratio<Acc> r{wide::Int<Acc>(sumsq_[i]), d};
    if (mul_overflow(r.den, d, r.den) || mul_overflow(r.den, wide::UInt<Acc>(count_[i]), r.den))
      return std::unexpected(error::overflow);
    return r;
  }
  // The largest |e| seen, phase units.
  [[nodiscard]] constexpr result<ratio<256>> worst(std::size_t i) const noexcept {
    if (auto e = check(i); !e)
      return std::unexpected(e.error());
    return ratio<256>{wide::Int<256>(max_[i]), d_.magnitude()};
  }

private:
  [[nodiscard]] constexpr result<void> check(std::size_t i) const noexcept {
    if (w_ < Order + 1 || h_[i] == 0)
      return std::unexpected(error::invalid_m);
    if (overflow_[i])
      return std::unexpected(error::overflow);
    if (short_[i])
      return std::unexpected(error::history_too_small);
    if (count_[i] == 0)
      return std::unexpected(error::too_few_samples);
    return {};
  }

  template <class H>
  static detail::projections window_projections_at(const H& hist, std::uint64_t a,
                                                   std::uint64_t w) noexcept {
    using T = wide::Int<256>;
    const T s0(hist.sum(a, w));
    const T s1(hist.moment1(a, w));
    T s2;
    if constexpr (Order == 2)
      s2 = T(hist.moment2(a, w));
    return detail::project(s0, s1, s2, w);
  }
  template <class H>
  [[nodiscard]] constexpr detail::projections window_projections(const H& hist,
                                                                 std::uint64_t a) const noexcept {
    return window_projections_at(hist, a, w_);
  }

  template <class H, class Usable>
  void step(const H& hist, std::uint64_t n, Usable& usable) noexcept {
    if (w_ < Order + 1)
      return;
    for (std::size_t i = 0; i < K; ++i) {
      const std::uint64_t h = h_[i];
      if (w_ + h + 1 > hist.capacity())
        short_[i] = true;
      if (h == 0 || overflow_[i] || n + 1 < w_ + h || !usable(i))
        continue;
      const std::uint64_t a = n + 1 - w_ - h; // the window is [a, a + W), T = a + W - 1
      if (a > 0 ? !hist.holds(a - 1) : !hist.holds(0))
        continue; // the training window has left the ring
      const auto pr = window_projections(hist, a);
      const wide::Int<256> e =
          wide::Int<256>(hist.x(n)) * d_ - detail::predict_scaled<Order>(pr, w_, h);
      const wide::Int<Acc> ea(e);
      const auto sq = wide::square(e);
      if (sq.bit_width() > Acc || add_overflow(sum_[i], ea, sum_[i]) ||
          add_overflow(sumsq_[i], wide::UInt<Acc>(sq), sumsq_[i])) {
        overflow_[i] = true;
        continue;
      }
      if (e.magnitude() > max_[i])
        max_[i] = e.magnitude();
      ++count_[i];
    }
  }

  std::uint64_t w_;
  std::array<std::uint64_t, K> h_;
  wide::Int<256> d_;
  std::array<wide::Int<Acc>, K> sum_{};
  std::array<wide::UInt<Acc>, K> sumsq_{};
  std::array<wide::UInt<256>, K> max_{};
  std::array<std::uint64_t, K> count_{};
  std::array<bool, K> overflow_{};
  std::array<bool, K> short_{}; // the window and the horizon do not fit in the history
  std::uint64_t next_ = 0;
};

// The holdover error trajectory for one loss time: out[j] = e_T(j + 1), the error j + 1
// samples after T, for the fit over x[T - W + 1 .. T]. Writes min(out.size(),
// x.size() - 1 - T) values and returns how many.
template <unsigned Order = 1>
constexpr result<std::size_t> holdover_errors(std::span<const std::int64_t> x, std::uint64_t t,
                                              std::uint64_t window,
                                              std::span<ratio<256>> out) noexcept {
  static_assert(Order == 1 || Order == 2, "stability::holdover_errors: Order 1 or 2");
  using T = wide::Int<256>;
  if (window < Order + 1)
    return std::unexpected(error::invalid_m);
  if (t >= x.size() || t + 1 < window)
    return std::unexpected(error::too_few_samples);
  const std::uint64_t a = t + 1 - window;
  T s0, s1, s2;
  for (std::uint64_t k = 0; k < window; ++k) {
    const T v(x[a + k]);
    s0 += v;
    s1 += T(k) * v;
    s2 += T(k) * T(k) * v;
  }
  const auto pr = detail::project(s0, s1, s2, window);
  const T d = detail::denominator<Order>(window);
  std::size_t n = 0;
  for (; n < out.size() && t + 1 + n < x.size(); ++n) {
    const std::uint64_t h = n + 1;
    out[n] =
        ratio<256>{T(x[t + h]) * d - detail::predict_scaled<Order>(pr, window, h), d.magnitude()};
  }
  return n;
}

} // namespace vtr::stability
