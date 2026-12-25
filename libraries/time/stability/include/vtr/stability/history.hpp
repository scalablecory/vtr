// The recent past of one phase (time error) series, for the streaming estimators.
//
// A ring of the last capacity() samples x_j (absolute index j = 0, 1, ...), each in the
// caller's phase unit (picoseconds, 2^-32 s, ...), uniformly spaced by tau0. With
// Moments >= 1 each entry also carries running sums C_k(j) = sum_{i<=j} i^k x_i for
// k < Moments, kept modulo 2^PW. A window sum is a difference of two running sums, so it
// costs O(1) for any window length, and the modular wrap of the running sums cancels: the
// result is exact whenever the true window value fits in a signed PW-bit integer (with
// int64 samples and PW = 128: windows up to 2^62 samples for the sum, 2^31 for the first
// moment, 2^20 for the second).
//
// Moments: 0 for ADEV, HDEV, TIE, MTIE, GCODEV and DAVAR; 1 for MDEV and TDEV; 2 for PDEV
// and linear holdover simulation; 3 for quadratic holdover simulation.
//
// The caller owns the storage: a power-of-two count of entries, kept alive as long as the
// history. Pushing is O(Moments) wide additions and allocation-free.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include <vtr/core/panic.hpp>
#include <vtr/wide/wide.hpp>

namespace vtr::stability {

template <unsigned Moments = 0, std::size_t PW = 128>
class history {
  static_assert(Moments <= 3, "stability::history: moments 0 to 3");

  // One type for each sum: two empty members of one type may not share an address, and
  // would make an entry of 8 bytes one of 16.
  template <unsigned K>
  struct none {};
  template <unsigned K>
  using sum_t = std::conditional_t<(Moments > K), wide::UInt<PW>, none<K>>;

public:
  static constexpr unsigned moments = Moments;
  static constexpr std::size_t prefix_bits = PW;
  using wide_t = wide::Int<PW>;

  struct entry {
    std::int64_t x = 0;
    [[no_unique_address]] sum_t<0> c0{}; // sum of x_i, i <= j
    [[no_unique_address]] sum_t<1> c1{}; // sum of i x_i
    [[no_unique_address]] sum_t<2> c2{}; // sum of i^2 x_i
  };

  // storage.size() must be a power of two, at least 2.
  explicit history(std::span<entry> storage) noexcept : ring_(storage), mask_(storage.size() - 1) {
    VTR_ASSERT(storage.size() >= 2 && (storage.size() & mask_) == 0);
  }

  void push(std::int64_t x) noexcept {
    entry e;
    e.x = x;
    if constexpr (Moments >= 1) {
      const wide::UInt<PW> xv = wide::Int<PW>(x).u;
      e.c0 = last_.c0 + xv;
      if constexpr (Moments >= 2) {
        const wide::UInt<PW> j(count_);
        const wide::UInt<PW> jx = j * xv;
        e.c1 = last_.c1 + jx;
        if constexpr (Moments >= 3)
          e.c2 = last_.c2 + j * jx;
      }
      last_ = e;
    }
    ring_[static_cast<std::size_t>(count_ & mask_)] = e;
    ++count_;
  }

  // Forgets every sample (the storage is kept).
  void clear() noexcept {
    count_ = 0;
    last_ = {};
  }

  [[nodiscard]] std::uint64_t count() const noexcept { return count_; }
  [[nodiscard]] std::size_t capacity() const noexcept { return ring_.size(); }
  // True when sample j is still stored.
  [[nodiscard]] bool holds(std::uint64_t j) const noexcept {
    return j < count_ && count_ - j <= ring_.size();
  }

  // Sample j; holds(j) is a precondition.
  [[nodiscard]] std::int64_t x(std::uint64_t j) const noexcept { return at(j).x; }

  // sum_{k<len} x_{a+k}. Reads entries a-1 .. a+len-1 (a-1 only when a > 0).
  [[nodiscard]] wide_t sum(std::uint64_t a, std::uint64_t len) const noexcept
    requires(Moments >= 1)
  {
    return wide_t(at(a + len - 1).c0 - before(a).c0);
  }
  // sum_{k<len} k x_{a+k}, the first moment about the window start.
  [[nodiscard]] wide_t moment1(std::uint64_t a, std::uint64_t len) const noexcept
    requires(Moments >= 2)
  {
    const entry& hi = at(a + len - 1);
    const entry& lo = before(a);
    return wide_t((hi.c1 - lo.c1) - wide::UInt<PW>(a) * (hi.c0 - lo.c0));
  }
  // sum_{k<len} k^2 x_{a+k}.
  [[nodiscard]] wide_t moment2(std::uint64_t a, std::uint64_t len) const noexcept
    requires(Moments >= 3)
  {
    const entry& hi = at(a + len - 1);
    const entry& lo = before(a);
    const wide::UInt<PW> av(a);
    const wide::UInt<PW> d0 = hi.c0 - lo.c0;
    const wide::UInt<PW> d1 = hi.c1 - lo.c1;
    const wide::UInt<PW> d2 = hi.c2 - lo.c2;
    // sum (i - a)^2 x_i = D2 - 2a D1 + a^2 D0, all modulo 2^PW.
    return wide_t(d2 - (av * d1 << 1) + av * av * d0);
  }

private:
  [[nodiscard]] const entry& at(std::uint64_t j) const noexcept {
    return ring_[static_cast<std::size_t>(j & mask_)];
  }
  [[nodiscard]] const entry& before(std::uint64_t a) const noexcept {
    static constexpr entry zero{};
    return a == 0 ? zero : at(a - 1);
  }

  std::span<entry> ring_;
  std::uint64_t mask_;
  std::uint64_t count_ = 0;
  [[no_unique_address]] std::conditional_t<(Moments >= 1), entry, none<0>> last_{};
};

} // namespace vtr::stability
