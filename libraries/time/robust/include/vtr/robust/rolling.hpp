// Robust statistics over a sliding window of int64 samples, exact.
//
//   rolling_window   the last W samples, kept both in arrival order and sorted (O(W)
//                    per push by binary search and a shift; W is small: tens to a few
//                    hundred), with min, max, median and MAD at any time
//   hampel           flags a new sample as an outlier when it lies more than k scaled
//                    MADs from the window's median (Hampel 1974; the scale 1.4826 makes
//                    the MAD estimate a normal standard deviation)
//
// Medians of an even count are half-integers and MADs quarter-integers, so they are
// returned scaled (median_x2, mad_x4) and stay exact. Samples must satisfy
// |x| < 2^61 so that every scaled difference fits 64 bits.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include <vtr/core/panic.hpp>
#include <vtr/wide/wide.hpp>

namespace vtr::robust {

class rolling_window {
public:
  // ring and sorted: W entries each; scratch: W entries for mad_x4.
  rolling_window(std::span<std::int64_t> ring, std::span<std::int64_t> sorted,
                 std::span<std::uint64_t> scratch) noexcept
      : ring_(ring), sorted_(sorted), scratch_(scratch) {
    VTR_ASSERT(!ring.empty() && ring.size() == sorted.size() && scratch.size() >= ring.size());
  }

  // Adds x, dropping the oldest sample when full.
  void push(std::int64_t x) noexcept {
    VTR_ASSERT(x < (std::int64_t{1} << 61) && x > -(std::int64_t{1} << 61));
    if (n_ == ring_.size()) {
      erase_sorted(ring_[head_]);
      ring_[head_] = x;
      head_ = head_ + 1 == ring_.size() ? 0 : head_ + 1;
    } else {
      ring_[(head_ + n_) % ring_.size()] = x;
      ++n_;
    }
    insert_sorted(x);
  }
  void clear() noexcept { n_ = m_ = head_ = 0; }

  [[nodiscard]] std::size_t size() const noexcept { return n_; }
  [[nodiscard]] std::size_t capacity() const noexcept { return ring_.size(); }
  [[nodiscard]] bool full() const noexcept { return n_ == ring_.size(); }
  [[nodiscard]] std::int64_t min() const noexcept { return sorted_[0]; }
  [[nodiscard]] std::int64_t max() const noexcept { return sorted_[n_ - 1]; }
  // The k-th smallest (0-based).
  [[nodiscard]] std::int64_t order(std::size_t k) const noexcept { return sorted_[k]; }
  // Twice the median (exact); size() > 0.
  [[nodiscard]] std::int64_t median_x2() const noexcept {
    return n_ % 2 ? 2 * sorted_[n_ / 2] : sorted_[n_ / 2 - 1] + sorted_[n_ / 2];
  }
  // Four times the median absolute deviation (exact); size() > 0.
  [[nodiscard]] std::uint64_t mad_x4() const noexcept {
    const std::int64_t m2 = median_x2();
    for (std::size_t i = 0; i < n_; ++i) {
      const std::int64_t d = 2 * sorted_[i] - m2; // 2 (x - median)
      scratch_[i] = static_cast<std::uint64_t>(d < 0 ? -d : d);
    }
    if (n_ % 2)
      return 2 * select(n_ / 2);
    const std::uint64_t hi = select(n_ / 2);
    // The largest of the lower half (select left it partitioned below index n/2).
    std::uint64_t lo = scratch_[0];
    for (std::size_t i = 1; i < n_ / 2; ++i)
      lo = scratch_[i] > lo ? scratch_[i] : lo;
    return lo + hi;
  }

private:
  std::size_t lower_bound(std::int64_t x) const noexcept {
    std::size_t lo = 0, hi = m_;
    while (lo < hi) {
      const std::size_t mid = (lo + hi) / 2;
      if (sorted_[mid] < x)
        lo = mid + 1;
      else
        hi = mid;
    }
    return lo;
  }
  // Inserts into sorted_[0, m_), growing m_.
  void insert_sorted(std::int64_t x) noexcept {
    std::size_t lo = 0, hi = m_;
    while (lo < hi) {
      const std::size_t mid = (lo + hi) / 2;
      if (sorted_[mid] < x)
        lo = mid + 1;
      else
        hi = mid;
    }
    for (std::size_t i = m_; i > lo; --i)
      sorted_[i] = sorted_[i - 1];
    sorted_[lo] = x;
    ++m_;
  }
  // Removes one copy of x (present by construction) from sorted_[0, m_), shrinking m_.
  void erase_sorted(std::int64_t x) noexcept {
    const std::size_t i = lower_bound(x);
    for (std::size_t k = i; k + 1 < m_; ++k)
      sorted_[k] = sorted_[k + 1];
    --m_;
  }
  // The k-th smallest of scratch_[0, n_), partitioning in place (quickselect with a
  // median-of-three pivot; O(n) expected, O(n^2) worst case on adversarial input, which
  // a window of W samples bounds at W^2).
  std::uint64_t select(std::size_t k) const noexcept {
    std::size_t lo = 0, hi = n_ - 1;
    while (lo < hi) {
      const std::size_t mid = lo + (hi - lo) / 2;
      std::uint64_t a = scratch_[lo], b = scratch_[mid], c = scratch_[hi];
      const std::uint64_t pivot =
          a < b ? (b < c ? b : (a < c ? c : a)) : (a < c ? a : (b < c ? c : b));
      std::size_t i = lo, j = hi;
      while (i <= j) {
        while (scratch_[i] < pivot)
          ++i;
        while (scratch_[j] > pivot)
          --j;
        if (i <= j) {
          const std::uint64_t t = scratch_[i];
          scratch_[i] = scratch_[j];
          scratch_[j] = t;
          ++i;
          if (j == 0)
            break;
          --j;
        }
      }
      if (k <= j)
        hi = j;
      else if (k >= i)
        lo = i;
      else
        return scratch_[k];
    }
    return scratch_[k];
  }

  std::span<std::int64_t> ring_;
  std::span<std::int64_t> sorted_;
  std::span<std::uint64_t> scratch_;
  std::size_t n_ = 0;    // samples in the ring
  std::size_t m_ = 0;    // samples in sorted_ (equal to n_ between pushes)
  std::size_t head_ = 0; // the oldest sample once full
};

// Hampel identifier: outlier when |x - median| > threshold * MAD, threshold = k * 1.4826
// given as an exact ratio (default 3 sigma: 44478 / 10000). With a MAD of zero (a
// constant window) min_mad_x4 is used instead, so a constant input does not flag every
// small change; set it to the measurement's resolution.
class hampel {
public:
  constexpr hampel(std::uint64_t threshold_num = 44478, std::uint64_t threshold_den = 10000,
                   std::uint64_t min_mad_x4 = 4) noexcept
      : num_(threshold_num), den_(threshold_den), min_mad_x4_(min_mad_x4) {}

  // True when x is an outlier relative to the window (which does not include x).
  [[nodiscard]] bool outlier(const rolling_window& w, std::int64_t x) const noexcept {
    if (w.size() < 3)
      return false;
    // 2 (x - median), exactly: x is not bounded like the window's samples, so the
    // difference can exceed int64 (review NM-2: it used to wrap and call INT64_MIN + 1002
    // an inlier).
    using S = wide::Int<192>;
    using U = wide::UInt<192>;
    const U ad = (S(x) * S(2) - S(w.median_x2())).magnitude();
    std::uint64_t mad4 = w.mad_x4();
    mad4 = mad4 < min_mad_x4_ ? min_mad_x4_ : mad4;
    // |x - med| > t MAD  <=>  2 |2(x - med)| den > num mad_x4
    return ad * U(2u) * U(den_) > U(num_) * U(mad4);
  }

private:
  std::uint64_t num_, den_, min_mad_x4_;
};

} // namespace vtr::robust
