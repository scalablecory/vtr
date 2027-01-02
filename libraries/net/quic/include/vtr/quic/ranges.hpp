// A fixed-capacity set of disjoint half-open ranges [lo, hi) of 64-bit values, kept in
// ascending order: received packet numbers, received stream bytes, acknowledged and lost
// stream bytes. It never allocates; each way it can run out of room is the caller's
// choice (decision 0063): refuse (`add`), cover the gap (`add_merge`, a superset) or
// forget the lowest range (`add_drop_lowest`).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace vtr::quic {

struct range {
  std::uint64_t lo = 0, hi = 0; // [lo, hi)
};

template <std::size_t N>
class range_set {
  static_assert(N >= 2);

public:
  [[nodiscard]] std::size_t size() const noexcept { return n_; }
  [[nodiscard]] bool empty() const noexcept { return n_ == 0; }
  [[nodiscard]] bool full() const noexcept { return n_ == N; }
  [[nodiscard]] std::span<const range> ranges() const noexcept { return {r_.data(), n_}; }
  [[nodiscard]] const range& front() const noexcept { return r_[0]; }
  [[nodiscard]] const range& back() const noexcept { return r_[n_ - 1]; }
  void clear() noexcept { n_ = 0; }

  [[nodiscard]] bool contains(std::uint64_t v) const noexcept {
    for (std::size_t i = 0; i < n_; ++i)
      if (v >= r_[i].lo && v < r_[i].hi)
        return true;
    return false;
  }
  // True when all of [lo, hi) is in the set.
  [[nodiscard]] bool covers(std::uint64_t lo, std::uint64_t hi) const noexcept {
    for (std::size_t i = 0; i < n_; ++i)
      if (lo >= r_[i].lo && hi <= r_[i].hi)
        return true;
    return lo >= hi;
  }

  // Adds [lo, hi), merging with overlapping and adjacent ranges. False, with the set
  // unchanged, when that would need one range more than `most`.
  [[nodiscard]] bool add(std::uint64_t lo, std::uint64_t hi, std::size_t most = N) noexcept {
    if (lo >= hi)
      return true;
    // First range that ends at or after lo (could merge), and the first after the merge.
    std::size_t i = 0;
    while (i < n_ && r_[i].hi < lo)
      ++i;
    std::size_t j = i;
    while (j < n_ && r_[j].lo <= hi)
      ++j;
    if (i == j) {
      if (n_ >= most)
        return false;
      for (std::size_t k = n_; k > i; --k)
        r_[k] = r_[k - 1];
      r_[i] = {lo, hi};
      ++n_;
      return true;
    }
    const range merged{lo < r_[i].lo ? lo : r_[i].lo, hi > r_[j - 1].hi ? hi : r_[j - 1].hi};
    r_[i] = merged;
    const std::size_t gone = j - i - 1;
    for (std::size_t k = i + 1; k + gone < n_; ++k)
      r_[k] = r_[k + gone];
    n_ -= gone;
    return true;
  }

  // Adds [lo, hi); when full, joins it with its nearest neighbour across the gap, so the
  // set becomes a superset of what was added.
  void add_merge(std::uint64_t lo, std::uint64_t hi) noexcept {
    if (add(lo, hi))
      return;
    std::size_t i = 0;
    while (i < n_ && r_[i].hi < lo)
      ++i;
    // i: the first range after the new one (the new one is in a gap before i).
    const std::uint64_t gap_after = i < n_ ? r_[i].lo - hi : ~std::uint64_t{0};
    const std::uint64_t gap_before = i > 0 ? lo - r_[i - 1].hi : ~std::uint64_t{0};
    if (gap_before <= gap_after)
      r_[i - 1].hi = hi;
    else
      r_[i].lo = lo;
  }

  // Adds [lo, hi); when full, forgets the lowest range first (the caller treats values
  // below the new lowest as already seen). Returns the lowest value still tracked.
  std::uint64_t add_drop_lowest(std::uint64_t lo, std::uint64_t hi) noexcept {
    if (!add(lo, hi)) {
      if (lo < r_[0].lo)
        return r_[0].lo; // older than everything kept: not added
      for (std::size_t k = 0; k + 1 < n_; ++k)
        r_[k] = r_[k + 1];
      --n_;
      (void)add(lo, hi);
    }
    return n_ ? r_[0].lo : lo;
  }

  // Removes [lo, hi). False, with the set unchanged, when it would split a range and the
  // set is full.
  [[nodiscard]] bool remove(std::uint64_t lo, std::uint64_t hi) noexcept {
    if (lo >= hi)
      return true;
    for (std::size_t i = 0; i < n_; ++i) {
      range& r = r_[i];
      if (r.hi <= lo || r.lo >= hi)
        continue;
      if (r.lo < lo && r.hi > hi) {
        if (n_ == N)
          return false;
        for (std::size_t k = n_; k > i + 1; --k)
          r_[k] = r_[k - 1];
        r_[i + 1] = {hi, r.hi};
        r.hi = lo;
        ++n_;
        return true;
      }
    }
    std::size_t out = 0;
    for (std::size_t i = 0; i < n_; ++i) {
      range r = r_[i];
      if (r.hi <= lo || r.lo >= hi) {
        r_[out++] = r;
        continue;
      }
      if (r.lo < lo)
        r_[out++] = {r.lo, lo};
      else if (r.hi > hi)
        r_[out++] = {hi, r.hi};
    }
    n_ = out;
    return true;
  }

  // Removes everything below `v`.
  void remove_below(std::uint64_t v) noexcept {
    std::size_t out = 0;
    for (std::size_t i = 0; i < n_; ++i) {
      if (r_[i].hi <= v)
        continue;
      r_[out] = r_[i];
      if (r_[out].lo < v)
        r_[out].lo = v;
      ++out;
    }
    n_ = out;
  }

private:
  std::array<range, N> r_{};
  std::size_t n_ = 0;
};

} // namespace vtr::quic
