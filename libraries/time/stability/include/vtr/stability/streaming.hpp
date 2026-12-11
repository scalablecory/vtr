// Streaming, fully overlapping stability estimators with exact integer accumulation:
// ADEV, HDEV, MDEV, TDEV, PDEV and TIE rms, at K averaging factors m (tau = m tau0).
//
// Feed samples to a stability::history, then call update(h) on each estimator after every
// push. Each update adds the one new term that ends at the newest sample, for every m, so
// after N samples the sums equal the batch estimator's over all N (for example
// N - 2m terms of ADEV). An estimator keeps per m only a count and an exact sum of squared
// integer differences; all history lives in the shared ring.
//
// Results are exact ratios: variance(i) is num / den with
//   AVAR  = sum (x[n] - 2x[n-m] + x[n-2m])^2                    / (2 m^2 tau0^2 count)
//   HVAR  = sum (x[n] - 3x[n-m] + 3x[n-2m] - x[n-3m])^2         / (6 m^2 tau0^2 count)
//   MVAR  = sum (W[j+2m] - 2W[j+m] + W[j])^2                    / (2 m^4 tau0^2 count)
//   TVAR  = the MVAR sum                                         / (6 m^2 count)
//   PVAR  = sum (2C_j)^2 * 18                                    / (m^6 tau0^2 count)
//   TIE^2 = sum (x[n] - x[n-m])^2                                / count
// with W[j] = sum_{k<m} x[j+k] and 2C_j = sum_{k<m} (m-1-2k)(x[j+k] - x[j+m+k]) (Vernotte
// et al. 2016, as in allantools; m = 1 PDEV is ADEV). AVAR, HVAR, MVAR and PVAR are
// dimensionless (tau0 is in the phase unit); TVAR and TIE^2 are in phase units squared.
// NIST SP 1065 (Riley 2008) has the definitions.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

#include <vtr/stability/history.hpp>
#include <vtr/stability/ratio.hpp>

namespace vtr::stability {

// {1, 2, 4, ..., 2^(K-1)}: the usual octave-spaced averaging factors.
template <std::size_t K>
constexpr std::array<std::uint64_t, K> octaves() noexcept {
  std::array<std::uint64_t, K> m{};
  for (std::size_t i = 0; i < K; ++i)
    m[i] = std::uint64_t{1} << i;
  return m;
}

namespace kernels {

// Each kernel: the history moments it needs, the entries it reads back from the newest
// sample (span), the smallest m, the term ending at sample n, and the normalization.
struct adev {
  static constexpr unsigned moments = 0;
  static constexpr std::uint64_t span(std::uint64_t m) noexcept { return 2 * m + 1; }
  static constexpr std::uint64_t min_m = 1;
  template <class H>
  static std::optional<wide::Int<128>> term(const H& h, std::uint64_t n, std::uint64_t m) noexcept {
    if (n < 2 * m)
      return std::nullopt;
    return wide::Int<128>(h.x(n)) - wide::Int<128>(h.x(n - m)) * wide::Int<128>(2) +
           wide::Int<128>(h.x(n - 2 * m));
  }
  template <std::size_t W>
  static result<ratio<W>> normalize(const wide::Int<W>& s, std::uint64_t m, std::uint64_t tau0,
                                    std::uint64_t count) noexcept {
    return detail::make_ratio(s, 1, {2, m, m, tau0, tau0, count});
  }
};

struct hdev {
  static constexpr unsigned moments = 0;
  static constexpr std::uint64_t span(std::uint64_t m) noexcept { return 3 * m + 1; }
  static constexpr std::uint64_t min_m = 1;
  template <class H>
  static std::optional<wide::Int<128>> term(const H& h, std::uint64_t n, std::uint64_t m) noexcept {
    if (n < 3 * m)
      return std::nullopt;
    const wide::Int<128> three(3);
    return wide::Int<128>(h.x(n)) - three * wide::Int<128>(h.x(n - m)) +
           three * wide::Int<128>(h.x(n - 2 * m)) - wide::Int<128>(h.x(n - 3 * m));
  }
  template <std::size_t W>
  static result<ratio<W>> normalize(const wide::Int<W>& s, std::uint64_t m, std::uint64_t tau0,
                                    std::uint64_t count) noexcept {
    return detail::make_ratio(s, 1, {6, m, m, tau0, tau0, count});
  }
};

struct tie_rms {
  static constexpr unsigned moments = 0;
  static constexpr std::uint64_t span(std::uint64_t m) noexcept { return m + 1; }
  static constexpr std::uint64_t min_m = 1;
  template <class H>
  static std::optional<wide::Int<128>> term(const H& h, std::uint64_t n, std::uint64_t m) noexcept {
    if (n < m)
      return std::nullopt;
    return wide::Int<128>(h.x(n)) - wide::Int<128>(h.x(n - m));
  }
  template <std::size_t W>
  static result<ratio<W>> normalize(const wide::Int<W>& s, std::uint64_t, std::uint64_t,
                                    std::uint64_t count) noexcept {
    return detail::make_ratio(s, 1, {count});
  }
};

// The MVAR term; TDEV reads the same sums with another normalization.
struct mdev {
  static constexpr unsigned moments = 1;
  static constexpr std::uint64_t span(std::uint64_t m) noexcept { return 3 * m + 1; }
  static constexpr std::uint64_t min_m = 1;
  template <class H>
  static std::optional<typename H::wide_t> term(const H& h, std::uint64_t n,
                                                std::uint64_t m) noexcept {
    if (n + 1 < 3 * m)
      return std::nullopt;
    const std::uint64_t j = n + 1 - 3 * m;
    using T = typename H::wide_t;
    return h.sum(j + 2 * m, m) - h.sum(j + m, m) * T(2) + h.sum(j, m);
  }
  template <std::size_t W>
  static result<ratio<W>> normalize(const wide::Int<W>& s, std::uint64_t m, std::uint64_t tau0,
                                    std::uint64_t count) noexcept {
    return detail::make_ratio(s, 1, {2, m, m, m, m, tau0, tau0, count});
  }
};

struct tdev : mdev {
  template <std::size_t W>
  static result<ratio<W>> normalize(const wide::Int<W>& s, std::uint64_t m, std::uint64_t,
                                    std::uint64_t count) noexcept {
    return detail::make_ratio(s, 1, {6, m, m, count});
  }
};

struct pdev {
  static constexpr unsigned moments = 2;
  static constexpr std::uint64_t span(std::uint64_t m) noexcept { return 2 * m + 1; }
  static constexpr std::uint64_t min_m = 1;
  template <class H>
  static std::optional<typename H::wide_t> term(const H& h, std::uint64_t n,
                                                std::uint64_t m) noexcept {
    using T = typename H::wide_t;
    if (m == 1) { // PVAR(tau0) is AVAR(tau0)
      if (n < 2)
        return std::nullopt;
      return T(h.x(n)) - T(h.x(n - 1)) * T(2) + T(h.x(n - 2));
    }
    if (n + 1 < 2 * m)
      return std::nullopt;
    const std::uint64_t j = n + 1 - 2 * m;
    // 2C = (m-1)(W[j] - W[j+m]) - 2(M1[j] - M1[j+m]), M1 the first moment of a window.
    return T(m - 1) * (h.sum(j, m) - h.sum(j + m, m)) -
           T(2) * (h.moment1(j, m) - h.moment1(j + m, m));
  }
  template <std::size_t W>
  static result<ratio<W>> normalize(const wide::Int<W>& s, std::uint64_t m, std::uint64_t tau0,
                                    std::uint64_t count) noexcept {
    if (m == 1)
      return adev::normalize(s, m, tau0, count);
    return detail::make_ratio(s, 18, {m, m, m, m, m, m, tau0, tau0, count});
  }
};

} // namespace kernels

// K averaging factors, sums of AccBits (overflow is detected and reported per factor).
template <class Kernel, std::size_t K, std::size_t AccBits = 256>
class estimator {
public:
  static constexpr unsigned moments = Kernel::moments;
  static constexpr std::size_t factors = K;

  // m: the averaging factors; tau0: the sample interval in phase units (1 for results in
  // units of tau0, as for TVAR and TIE, which do not use it).
  constexpr estimator(const std::array<std::uint64_t, K>& m, std::uint64_t tau0) noexcept
      : m_(m), tau0_(tau0) {}

  // The ring capacity this estimator needs (the history's must be at least this).
  [[nodiscard]] constexpr std::uint64_t span() const noexcept {
    std::uint64_t s = 0;
    for (const auto m : m_)
      s = s > Kernel::span(m) ? s : Kernel::span(m);
    return s;
  }

  // Adds the terms ending at each sample pushed since the last call, so calling it after
  // every push, or once after several, gives the same sums (a term whose samples have
  // left the history is lost). Every m outside the domain, or wider than the history, is
  // skipped (variance() reports why).
  template <class H>
  void update(const H& h) noexcept {
    static_assert(H::moments >= Kernel::moments, "stability: history has too few moments");
    for (; next_ < h.count(); ++next_)
      step(h, next_);
  }

  [[nodiscard]] constexpr std::uint64_t m(std::size_t i) const noexcept { return m_[i]; }
  [[nodiscard]] constexpr std::uint64_t terms(std::size_t i) const noexcept { return count_[i]; }

  // The exact variance at factor i (see the header for the formulas).
  [[nodiscard]] constexpr result<ratio<AccBits + 64>> variance(std::size_t i) const noexcept {
    constexpr std::size_t W = AccBits + 64;
    if (m_[i] < Kernel::min_m)
      return std::unexpected(error::invalid_m);
    if (overflow_[i])
      return std::unexpected(error::overflow);
    if (count_[i] == 0)
      return std::unexpected(short_[i] ? error::history_too_small : error::too_few_samples);
    return Kernel::normalize(wide::Int<W>(wide::UInt<W>(sum_[i])), m_[i], tau0_, count_[i]);
  }
  // The deviation (square root of the variance), rounded to double.
  [[nodiscard]] constexpr result<double> deviation(std::size_t i) const noexcept {
    return variance(i).transform([](const auto& r) { return r.sqrt_to_double(); });
  }

  // Forgets the sums; the next update starts from the history's newest sample.
  template <class H>
  void reset(const H& h) noexcept {
    sum_ = {};
    count_ = {};
    overflow_ = {};
    next_ = h.count();
  }

private:
  template <class H>
  void step(const H& h, std::uint64_t n) noexcept {
    for (std::size_t i = 0; i < K; ++i) {
      const std::uint64_t m = m_[i];
      const std::uint64_t span = Kernel::span(m);
      if (span > h.capacity())
        short_[i] = true; // reported by variance() (review NM-9)
      if (m < Kernel::min_m || span > h.capacity() || overflow_[i])
        continue;
      if (n + 1 >= span && !h.holds(n + 1 - span))
        continue; // the term's oldest sample has left the ring
      const auto t = Kernel::term(h, n, m);
      if (!t)
        continue;
      const auto sq = wide::square(*t);
      wide::UInt<AccBits> add;
      if constexpr (decltype(sq)::bits > AccBits) {
        if (sq.bit_width() > AccBits) {
          overflow_[i] = true;
          continue;
        }
      }
      add = wide::UInt<AccBits>(sq);
      if (add_overflow(sum_[i], add, sum_[i]))
        overflow_[i] = true;
      ++count_[i];
    }
  }

  std::array<std::uint64_t, K> m_;
  std::uint64_t tau0_;
  std::array<wide::UInt<AccBits>, K> sum_{};
  std::array<std::uint64_t, K> count_{};
  std::array<bool, K> overflow_{};
  std::array<bool, K> short_{}; // the factor's span exceeds the history's capacity
  std::uint64_t next_ = 0;
};

template <std::size_t K, std::size_t A = 256>
using adev = estimator<kernels::adev, K, A>;
template <std::size_t K, std::size_t A = 256>
using hdev = estimator<kernels::hdev, K, A>;
template <std::size_t K, std::size_t A = 256>
using mdev = estimator<kernels::mdev, K, A>;
template <std::size_t K, std::size_t A = 256>
using tdev = estimator<kernels::tdev, K, A>;
template <std::size_t K, std::size_t A = 256>
using pdev = estimator<kernels::pdev, K, A>;
template <std::size_t K, std::size_t A = 256>
using tie_rms = estimator<kernels::tie_rms, K, A>;

} // namespace vtr::stability
