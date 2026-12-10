// Streaming MTIE (maximum time interval error, ITU-T G.810): for each averaging factor m,
// the largest peak-to-peak phase excursion max(x) - min(x) over any window of m + 1
// consecutive samples seen so far. Exact, in phase units.
//
// Each m keeps a monotonic max deque and min deque of sample indices (O(1) amortized per
// sample, Lemire's streaming extremum), so after N samples the value equals the batch
// MTIE over all N - m windows. Index storage is the caller's: storage_for(m) entries.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include <vtr/core/panic.hpp>
#include <vtr/stability/ratio.hpp>

namespace vtr::stability {

template <std::size_t K>
class mtie {
  // A fixed-capacity ring of indices inside the shared storage.
  struct deque {
    std::uint64_t* base = nullptr;
    std::uint64_t cap = 0;
    std::uint64_t head = 0;
    std::uint64_t size = 0;
    [[nodiscard]] std::uint64_t front() const noexcept { return base[head]; }
    [[nodiscard]] std::uint64_t back() const noexcept { return base[(head + size - 1) % cap]; }
    void pop_front() noexcept {
      head = head + 1 == cap ? 0 : head + 1;
      --size;
    }
    void pop_back() noexcept { --size; }
    void push_back(std::uint64_t v) noexcept {
      base[(head + size) % cap] = v;
      ++size;
    }
  };

public:
  static constexpr unsigned moments = 0;

  // Index entries the factors need: two deques of m + 1 each.
  static constexpr std::size_t storage_for(const std::array<std::uint64_t, K>& m) noexcept {
    std::size_t n = 0;
    for (const auto v : m)
      n += 2 * static_cast<std::size_t>(v + 1);
    return n;
  }

  // Every m >= 1; storage.size() >= storage_for(m).
  mtie(const std::array<std::uint64_t, K>& m, std::span<std::uint64_t> storage) noexcept : m_(m) {
    VTR_ASSERT(storage.size() >= storage_for(m));
    std::uint64_t* p = storage.data();
    for (std::size_t i = 0; i < K; ++i) {
      VTR_ASSERT(m[i] >= 1);
      max_[i].base = p;
      max_[i].cap = m[i] + 1;
      p += m[i] + 1;
      min_[i].base = p;
      min_[i].cap = m[i] + 1;
      p += m[i] + 1;
    }
  }

  // The history capacity needed: the widest window.
  [[nodiscard]] constexpr std::uint64_t span() const noexcept {
    std::uint64_t s = 0;
    for (const auto m : m_)
      s = s > m + 1 ? s : m + 1;
    return s;
  }

  // Takes in every sample pushed since the last call (still held by the history).
  template <class H>
  void update(const H& h) noexcept {
    // The deques hold indices back to next_ - 1 - m. If those have left the ring (update
    // was not called for a while), restart the windows from the oldest sample held.
    const std::uint64_t back = span();
    const std::uint64_t need = next_ >= first_ + back ? next_ - back : first_;
    if (next_ < h.count() && !h.holds(need)) {
      first_ = next_ = h.count() - h.capacity();
      for (std::size_t i = 0; i < K; ++i)
        max_[i].size = min_[i].size = 0;
    }
    for (; next_ < h.count(); ++next_)
      step(h, next_);
  }

  [[nodiscard]] constexpr std::uint64_t m(std::size_t i) const noexcept { return m_[i]; }
  [[nodiscard]] constexpr std::uint64_t windows(std::size_t i) const noexcept { return count_[i]; }

  // MTIE at factor i, in phase units.
  [[nodiscard]] constexpr result<std::uint64_t> value(std::size_t i) const noexcept {
    if (count_[i] == 0)
      return std::unexpected(short_[i] ? error::history_too_small : error::too_few_samples);
    return best_[i];
  }

private:
  template <class H>
  void step(const H& h, std::uint64_t n) noexcept {
    const std::int64_t x = h.x(n);
    for (std::size_t i = 0; i < K; ++i) {
      const std::uint64_t m = m_[i];
      if (m + 1 > h.capacity()) {
        short_[i] = true; // reported by value() (review NM-9)
        continue;
      }
      deque& hi = max_[i];
      deque& lo = min_[i];
      // Drop indices before the window [n - m, n] first, so a deque never holds more
      // than its m + 1 entries.
      while (hi.size && hi.front() + m < n)
        hi.pop_front();
      while (lo.size && lo.front() + m < n)
        lo.pop_front();
      while (hi.size && h.x(hi.back()) <= x)
        hi.pop_back();
      hi.push_back(n);
      while (lo.size && h.x(lo.back()) >= x)
        lo.pop_back();
      lo.push_back(n);
      if (n < first_ + m)
        continue; // the first full window ends at first_ + m
      // max >= min, so the unsigned difference is exact even across the whole int64 range.
      const std::uint64_t pp =
          static_cast<std::uint64_t>(h.x(hi.front())) - static_cast<std::uint64_t>(h.x(lo.front()));
      if (count_[i] == 0 || pp > best_[i])
        best_[i] = pp;
      ++count_[i];
    }
  }

  std::array<std::uint64_t, K> m_;
  std::array<deque, K> max_{};
  std::array<deque, K> min_{};
  std::array<std::uint64_t, K> best_{};
  std::array<std::uint64_t, K> count_{};
  std::array<bool, K> short_{}; // the factor's window exceeds the history's capacity
  std::uint64_t next_ = 0;
  std::uint64_t first_ = 0;
};

} // namespace vtr::stability
