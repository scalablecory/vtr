// Streaming dynamic Allan variance (DAVAR; Galleani and Tavella 2003, 2009): the
// overlapping Allan variance of only the last window_ samples, updated at every sample,
// so it tracks how stability changes over time (a step in noise level, a temperature
// event). Sampling variance() at the instants of interest gives the DAVAR surface
// sigma_y^2(t, tau).
//
// For the window of samples [n - Nw + 1, n] and factor m (2m < Nw):
//   DAVAR(n, m) = sum over the Nw - 2m second differences inside the window of d^2
//                 / (2 m^2 tau0^2 (Nw - 2m))
// The sum slides by adding the term ending at n and subtracting the one that left. Both
// are exact integers, so the running sum never drifts (a floating-point sliding sum does).
// The window's centre, the DAVAR time coordinate, is n - (Nw - 1) / 2.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include <vtr/stability/ratio.hpp>

namespace vtr::stability {

template <std::size_t K, std::size_t AccBits = 256>
class davar {
public:
  static constexpr unsigned moments = 0;

  constexpr davar(const std::array<std::uint64_t, K>& m, std::uint64_t window,
                  std::uint64_t tau0) noexcept
      : m_(m), window_(window), tau0_(tau0) {}

  // The removed term reaches back to sample n - window.
  [[nodiscard]] constexpr std::uint64_t span() const noexcept { return window_ + 1; }
  [[nodiscard]] constexpr std::uint64_t window() const noexcept { return window_; }

  template <class H>
  void update(const H& h) noexcept {
    if (span() > h.capacity()) {
      short_ = true; // reported by variance() (review NM-9)
      return;
    }
    // The next step reads back to sample next_ - window (or the first sample). If that has
    // left the ring (update was not called for a while), start over from the oldest
    // sample still held.
    const std::uint64_t need = next_ >= first_ + window_ ? next_ - window_ : first_;
    if (next_ < h.count() && !h.holds(need)) {
      sum_ = {};
      overflow_ = {};
      first_ = next_ = h.count() - h.capacity();
    }
    for (; next_ < h.count(); ++next_)
      step(h, next_);
  }

  [[nodiscard]] constexpr std::uint64_t m(std::size_t i) const noexcept { return m_[i]; }
  // The newest sample of the window the values describe.
  [[nodiscard]] constexpr std::uint64_t window_end() const noexcept { return next_ - 1; }

  // DAVAR at factor i for the window ending at the newest sample.
  [[nodiscard]] constexpr result<ratio<AccBits + 64>> variance(std::size_t i) const noexcept {
    const std::uint64_t m = m_[i];
    if (m == 0 || 2 * m >= window_)
      return std::unexpected(error::invalid_m);
    if (short_)
      return std::unexpected(error::history_too_small);
    if (next_ < first_ + window_)
      return std::unexpected(error::too_few_samples);
    if (overflow_[i])
      return std::unexpected(error::overflow);
    return detail::make_ratio(wide::Int<AccBits + 64>(wide::UInt<AccBits + 64>(sum_[i])), 1,
                              {2, m, m, tau0_, tau0_, window_ - 2 * m});
  }
  [[nodiscard]] constexpr result<double> deviation(std::size_t i) const noexcept {
    return variance(i).transform([](const auto& r) { return r.sqrt_to_double(); });
  }

private:
  template <class H>
  static wide::UInt<256> term(const H& h, std::uint64_t e, std::uint64_t m) noexcept {
    return wide::square(wide::Int<128>(h.x(e)) - wide::Int<128>(h.x(e - m)) * wide::Int<128>(2) +
                        wide::Int<128>(h.x(e - 2 * m)));
  }

  template <class H>
  void step(const H& h, std::uint64_t n) noexcept {
    for (std::size_t i = 0; i < K; ++i) {
      const std::uint64_t m = m_[i];
      if (m == 0 || 2 * m >= window_ || overflow_[i] || n < first_ + 2 * m)
        continue;
      const wide::UInt<AccBits> add(term(h, n, m));
      if (add_overflow(sum_[i], add, sum_[i]))
        overflow_[i] = true;
      // The term ending at n - (Nw - 2m) belonged to the window ending at n - 1 only.
      const std::uint64_t gone = n - (window_ - 2 * m);
      if (n >= window_ - 2 * m && gone >= first_ + 2 * m)
        sum_[i] -= wide::UInt<AccBits>(term(h, gone, m)); // exact: it was added before
    }
  }

  std::array<std::uint64_t, K> m_;
  std::uint64_t window_;
  std::uint64_t tau0_;
  std::array<wide::UInt<AccBits>, K> sum_{};
  std::array<bool, K> overflow_{};
  bool short_ = false; // the window's span exceeds the history's capacity
  std::uint64_t next_ = 0;
  std::uint64_t first_ = 0;
};

} // namespace vtr::stability
