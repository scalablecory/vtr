// Streaming Groslambert codeviance (GCODEV; Lantz, Calosso, Rubiola, Giordano, Groslambert
// and Vernotte 2019): the Allan covariance of two phase series that measure the same
// source against two independent references, sampled together. Noise private to either
// reference averages out of the cross term, so it estimates the source alone:
//
//   GCOVAR(tau) = sum dA_n dB_n / (2 m^2 tau0^2 count),  d = x[n] - 2x[n-m] + x[n-2m]
//
// It can be negative (a small source drowned in reference noise); the deviation is then
// -sqrt(|GCOVAR|), the allantools convention. Exact; overflow is reported per factor.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include <vtr/stability/ratio.hpp>

namespace vtr::stability {

template <std::size_t K, std::size_t AccBits = 256>
class gcodev {
public:
  static constexpr unsigned moments = 0;

  constexpr gcodev(const std::array<std::uint64_t, K>& m, std::uint64_t tau0) noexcept
      : m_(m), tau0_(tau0) {}

  [[nodiscard]] constexpr std::uint64_t span() const noexcept {
    std::uint64_t s = 0;
    for (const auto m : m_)
      s = s > 2 * m + 1 ? s : 2 * m + 1;
    return s;
  }

  // a and b hold the two series; samples are paired by index, so the terms advance only
  // as far as the shorter one.
  template <class HA, class HB>
  void update(const HA& a, const HB& b) noexcept {
    const std::uint64_t end = a.count() < b.count() ? a.count() : b.count();
    for (; next_ < end; ++next_) {
      const std::uint64_t n = next_;
      for (std::size_t i = 0; i < K; ++i) {
        const std::uint64_t m = m_[i];
        if (2 * m + 1 > a.capacity() || 2 * m + 1 > b.capacity())
          short_[i] = true; // reported by covariance() (review NM-9)
        if (m == 0 || n < 2 * m || overflow_[i] || !a.holds(n - 2 * m) || !b.holds(n - 2 * m))
          continue;
        const wide::Int<256> p =
            wide::mul_full(second_difference(a, n, m), second_difference(b, n, m));
        wide::Int<AccBits> add(p);
        if constexpr (AccBits < 256)
          if (wide::Int<256>(add) != p) {
            overflow_[i] = true;
            continue;
          }
        if (add_overflow(sum_[i], add, sum_[i]))
          overflow_[i] = true;
        ++count_[i];
      }
    }
  }

  [[nodiscard]] constexpr std::uint64_t m(std::size_t i) const noexcept { return m_[i]; }
  [[nodiscard]] constexpr std::uint64_t terms(std::size_t i) const noexcept { return count_[i]; }

  // The exact codeviance (signed).
  [[nodiscard]] constexpr result<ratio<AccBits + 64>> covariance(std::size_t i) const noexcept {
    if (m_[i] == 0)
      return std::unexpected(error::invalid_m);
    if (overflow_[i])
      return std::unexpected(error::overflow);
    if (count_[i] == 0)
      return std::unexpected(short_[i] ? error::history_too_small : error::too_few_samples);
    const std::uint64_t m = m_[i];
    return detail::make_ratio(wide::Int<AccBits + 64>(sum_[i]), 1,
                              {2, m, m, tau0_, tau0_, count_[i]});
  }
  // sign(GCOVAR) sqrt(|GCOVAR|), rounded to double.
  [[nodiscard]] constexpr result<double> deviation(std::size_t i) const noexcept {
    return covariance(i).transform([](const auto& r) { return r.sqrt_to_double(); });
  }

private:
  template <class H>
  static wide::Int<128> second_difference(const H& h, std::uint64_t n, std::uint64_t m) noexcept {
    return wide::Int<128>(h.x(n)) - wide::Int<128>(h.x(n - m)) * wide::Int<128>(2) +
           wide::Int<128>(h.x(n - 2 * m));
  }

  std::array<std::uint64_t, K> m_;
  std::uint64_t tau0_;
  std::array<wide::Int<AccBits>, K> sum_{};
  std::array<std::uint64_t, K> count_{};
  std::array<bool, K> overflow_{};
  std::array<bool, K> short_{}; // the factor's span exceeds a history's capacity
  std::uint64_t next_ = 0;
};

} // namespace vtr::stability
