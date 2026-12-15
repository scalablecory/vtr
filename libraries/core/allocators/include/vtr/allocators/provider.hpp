// Backing-memory providers (decision 0014). A provider hands out large, aligned regions
// (pages or more) to arenas, pools and heaps; it is not a general-purpose allocator.
// Implementations: hosted (mmap, `allocators-hosted`), native (UEFI memory map, in the
// platform), simulated (fault injection, in `simulation`), and span_provider below.
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <vtr/core/panic.hpp>

namespace vtr::alloc {

enum class alloc_error : std::uint8_t {
  out_of_memory,
  bad_alignment, // not a power of two, or larger than the provider supports
  bad_size,      // zero
};

// A backing-memory provider. Errors (decision 0096 item 4): nothing throws. allocate()
// returns alloc_error: out_of_memory is exhaustion, a value (4.4: the caller waits or sheds
// load); bad_size and bad_alignment, the caller's arguments refused, are values too.
// deallocate() has no failure and is noexcept, which this concept requires (item 15:
// memory goes back from destructors and during unwinding); giving back memory the provider
// did not hand out is a contract violation and panics.
template <class P>
concept memory_provider = requires(P& p, std::size_t n, std::size_t a, std::span<std::byte> s) {
  { p.allocate(n, a) } -> std::same_as<std::expected<std::span<std::byte>, alloc_error>>;
  { p.deallocate(s, a) } noexcept -> std::same_as<void>;
  { p.page_size() } -> std::same_as<std::size_t>;
};

inline constexpr bool is_pow2(std::size_t a) noexcept { return a && !(a & (a - 1)); }
inline constexpr std::size_t align_up(std::size_t v, std::size_t a) noexcept {
  return (v + a - 1) & ~(a - 1);
}

// Carves regions from one fixed span, front to back. deallocate() returns memory only when
// it is the most recent allocation (stack discipline); otherwise the memory is retained
// until reset(). Suitable for static storage and the native boot heap.
class span_provider {
public:
  constexpr span_provider() noexcept = default; // empty: every allocation fails
  constexpr explicit span_provider(std::span<std::byte> memory, std::size_t page = 4096) noexcept
      : mem_(memory), page_(page) {}

  std::expected<std::span<std::byte>, alloc_error> allocate(std::size_t n,
                                                            std::size_t align) noexcept {
    if (n == 0)
      return std::unexpected(alloc_error::bad_size);
    if (!is_pow2(align))
      return std::unexpected(alloc_error::bad_alignment);
    auto base = reinterpret_cast<std::uintptr_t>(mem_.data());
    std::size_t start = align_up(base + used_, align) - base;
    if (start > mem_.size() || n > mem_.size() - start)
      return std::unexpected(alloc_error::out_of_memory);
    used_ = start + n;
    return mem_.subspan(start, n);
  }
  void deallocate(std::span<std::byte> s, std::size_t) noexcept {
    VTR_ASSERT(s.data() >= mem_.data() && s.data() + s.size() <= mem_.data() + mem_.size());
    if (s.data() + s.size() == mem_.data() + used_)
      used_ = static_cast<std::size_t>(s.data() - mem_.data());
  }
  [[nodiscard]] std::size_t page_size() const noexcept { return page_; }
  [[nodiscard]] std::size_t used() const noexcept { return used_; }
  [[nodiscard]] std::size_t capacity() const noexcept { return mem_.size(); }
  [[nodiscard]] bool contains(std::span<const std::byte> s) const noexcept {
    return !mem_.empty() && s.data() >= mem_.data() &&
           s.data() + s.size() <= mem_.data() + mem_.size();
  }
  void reset() noexcept { used_ = 0; }

private:
  std::span<std::byte> mem_;
  std::size_t page_ = 4096;
  std::size_t used_ = 0;
};

static_assert(memory_provider<span_provider>);

// Carves regions from up to N separate spans (the free ranges of a physical memory map),
// each as a span_provider: an allocation comes from the first span, in the order they were
// added, that has room for it, so add the largest first. Nothing spans two regions.
template <std::size_t N>
class region_provider {
public:
  // constexpr, so a static one is constant-initialized (the native platform fills its own
  // before static constructors run).
  constexpr explicit region_provider(std::size_t page = 4096) noexcept : page_(page) {}

  // False (the span is not used) when all N slots are taken.
  bool add(std::span<std::byte> memory) noexcept {
    if (count_ == N)
      return false;
    regions_[count_++] = span_provider(memory, page_);
    return true;
  }

  std::expected<std::span<std::byte>, alloc_error> allocate(std::size_t n,
                                                            std::size_t align) noexcept {
    if (n == 0)
      return std::unexpected(alloc_error::bad_size);
    if (!is_pow2(align))
      return std::unexpected(alloc_error::bad_alignment);
    for (std::size_t i = 0; i < count_; ++i)
      if (auto s = regions_[i].allocate(n, align))
        return s;
    return std::unexpected(alloc_error::out_of_memory);
  }
  void deallocate(std::span<std::byte> s, std::size_t align) noexcept {
    for (std::size_t i = 0; i < count_; ++i)
      if (regions_[i].contains(s)) {
        regions_[i].deallocate(s, align);
        return;
      }
    VTR_ASSERT(false && "region_provider: memory not from this provider");
  }
  [[nodiscard]] std::size_t page_size() const noexcept { return page_; }
  [[nodiscard]] std::size_t regions() const noexcept { return count_; }
  [[nodiscard]] std::size_t used() const noexcept {
    std::size_t u = 0;
    for (std::size_t i = 0; i < count_; ++i)
      u += regions_[i].used();
    return u;
  }
  [[nodiscard]] std::size_t capacity() const noexcept {
    std::size_t c = 0;
    for (std::size_t i = 0; i < count_; ++i)
      c += regions_[i].capacity();
    return c;
  }

private:
  span_provider regions_[N]{};
  std::size_t count_ = 0;
  std::size_t page_;
};

} // namespace vtr::alloc
