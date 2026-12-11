// Sliding-window stability: the streaming estimators of streaming.hpp (any kernel: ADEV,
// HDEV, MDEV, TDEV, PDEV, TIE rms) over the terms of the newest `window` samples only, so
// the estimate follows a clock whose stability changes (warm-up, a fault, a new
// environment) instead of averaging its whole life.
//
// Each update adds the term ending at the new sample, as the cumulative estimator does,
// and subtracts the term that ended `window` samples earlier, recomputed from the shared
// history: the sums are exact integers, so the subtraction is exact and the result equals
// the batch estimator over the terms that end in the window (no drift, however long it
// runs). The history must hold `window + span(m)` samples for factor m; a factor wider
// than that is skipped and reported as history_too_small, as in streaming.hpp.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include <vtr/stability/streaming.hpp>

namespace vtr::stability {

template <class Kernel, std::size_t K, std::size_t AccBits = 256>
class windowed_estimator {
public:
  static constexpr unsigned moments = Kernel::moments;
  static constexpr std::size_t factors = K;

  // m: the averaging factors; tau0 as for estimator; window: the samples whose terms
  // count (at least 1).
  constexpr windowed_estimator(const std::array<std::uint64_t, K>& m, std::uint64_t tau0,
                               std::uint64_t window) noexcept
      : m_(m), tau0_(tau0), window_(window < 1 ? 1 : window) {}

  // The ring capacity this estimator needs.
  [[nodiscard]] constexpr std::uint64_t span() const noexcept {
    std::uint64_t s = 0;
    for (const auto m : m_)
      s = s > Kernel::span(m) ? s : Kernel::span(m);
    return s + window_;
  }

  template <class H>
  void update(const H& h) noexcept {
    static_assert(H::moments >= Kernel::moments, "stability: history has too few moments");
    if (!started_) {
      started_ = true;
      first_ = next_;
    }
    for (; next_ < h.count(); ++next_)
      step(h, next_);
  }

  [[nodiscard]] constexpr std::uint64_t m(std::size_t i) const noexcept { return m_[i]; }
  [[nodiscard]] constexpr std::uint64_t terms(std::size_t i) const noexcept { return count_[i]; }
  [[nodiscard]] constexpr std::uint64_t window() const noexcept { return window_; }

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
  [[nodiscard]] constexpr result<double> deviation(std::size_t i) const noexcept {
    return variance(i).transform([](const auto& r) { return r.sqrt_to_double(); });
  }

  // Forgets the sums; the window starts again at the history's newest sample.
  template <class H>
  void reset(const H& h) noexcept {
    sum_ = {};
    count_ = {};
    overflow_ = {};
    next_ = h.count();
    first_ = next_;
    started_ = true;
  }

private:
  // The squared term ending at n, if it exists and its samples are held.
  template <class H>
  static std::optional<wide::UInt<AccBits>> square_term(const H& h, std::uint64_t n, std::uint64_t m,
                                                        bool& too_wide) noexcept {
    const std::uint64_t span = Kernel::span(m);
    if (n + 1 >= span && !h.holds(n + 1 - span))
      return std::nullopt;
    const auto t = Kernel::term(h, n, m);
    if (!t)
      return std::nullopt;
    const auto sq = wide::square(*t);
    if constexpr (decltype(sq)::bits > AccBits) {
      if (sq.bit_width() > AccBits) {
        too_wide = true;
        return std::nullopt;
      }
    }
    return wide::UInt<AccBits>(sq);
  }

  template <class H>
  void step(const H& h, std::uint64_t n) noexcept {
    for (std::size_t i = 0; i < K; ++i) {
      const std::uint64_t m = m_[i];
      if (Kernel::span(m) + window_ > h.capacity())
        short_[i] = true;
      if (m < Kernel::min_m || short_[i] || overflow_[i])
        continue;
      bool too_wide = false;
      if (const auto add = square_term(h, n, m, too_wide)) {
        if (add_overflow(sum_[i], *add, sum_[i])) {
          overflow_[i] = true;
          continue;
        }
        ++count_[i];
      } else if (too_wide) {
        overflow_[i] = true;
        continue;
      }
      // The term that leaves: it ended `window` samples ago and was added then (it was
      // after the start and existed). The history still holds it (capacity checked).
      if (n >= first_ + window_) {
        const std::uint64_t old = n - window_;
        bool unused = false;
        if (const auto sub = square_term(h, old, m, unused)) {
          sum_[i] = sum_[i] - *sub;
          --count_[i];
        }
      }
    }
  }

  std::array<std::uint64_t, K> m_;
  std::uint64_t tau0_;
  std::uint64_t window_;
  std::array<wide::UInt<AccBits>, K> sum_{};
  std::array<std::uint64_t, K> count_{};
  std::array<bool, K> overflow_{};
  std::array<bool, K> short_{};
  std::uint64_t next_ = 0, first_ = 0;
  bool started_ = false;
};

template <std::size_t K, std::size_t A = 256>
using windowed_adev = windowed_estimator<kernels::adev, K, A>;
template <std::size_t K, std::size_t A = 256>
using windowed_mdev = windowed_estimator<kernels::mdev, K, A>;
template <std::size_t K, std::size_t A = 256>
using windowed_tdev = windowed_estimator<kernels::tdev, K, A>;
template <std::size_t K, std::size_t A = 256>
using windowed_tie_rms = windowed_estimator<kernels::tie_rms, K, A>;

} // namespace vtr::stability
