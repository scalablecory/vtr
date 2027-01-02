// Backing-memory providers (decision 0014). A provider hands out large, aligned regions
// (pages or more) to arenas, pools and heaps; it is not a general-purpose allocator.
// Implementations: hosted (mmap, `allocators-hosted`), native (UEFI memory map, in the
// platform: region_provider below), simulated (fault injection, in `simulation`), and
// span_provider below. A provider used for growth takes back any chunk it gave, in any
// order (decision 0113 item 2).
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

// A backing-memory provider. Errors (decision 0096 item 4): nothing throws. allocate() returns
// alloc_error: out_of_memory goes to the source of memory above, which ends the program
// (vtr/core/out_of_memory.hpp, decision 0295) unless it has another provider to ask; bad_size and
// bad_alignment, the caller's arguments refused, are values too. deallocate() has no failure and is
// noexcept, which this concept requires (item 15: memory goes back from destructors and during
// unwinding); giving back memory the provider did not hand out is a contract violation and panics.
template <class P>
concept memory_provider = requires(P& p, std::size_t n, std::size_t a, std::span<std::byte> s) {
  { p.allocate(n, a) } -> std::same_as<std::expected<std::span<std::byte>, alloc_error>>;
  { p.deallocate(s, a) } noexcept -> std::same_as<void>;
  { p.page_size() } -> std::same_as<std::size_t>;
};

// Whether P answers out_of_memory where it has none: false for one whose `static constexpr
// bool answers_when_out` is, which lies over a source that ends the program itself.
template <memory_provider P>
inline constexpr bool answers_when_out = [] {
  if constexpr (requires { P::answers_when_out; })
    return P::answers_when_out;
  else
    return true;
}();

inline constexpr bool is_pow2(std::size_t a) noexcept { return a && !(a & (a - 1)); }
inline constexpr std::size_t align_up(std::size_t v, std::size_t a) noexcept {
  return (v + a - 1) & ~(a - 1);
}

// A chunk provider over one fixed span (decision 0113 item 2): a bump from the front plus a
// free list threaded through the freed chunks themselves (each holds the next one's
// address in its first bytes; there is no table). It takes back any allocation, in any
// order. Every allocation occupies whole chunks, each aligned to the chunk size: a request
// of up to one chunk, aligned to at most a chunk, takes the most recently freed chunk
// first; a larger or more aligned one comes from the bump, and the chunks an alignment
// skips go to the free list. deallocate() takes back the chunks the allocation occupied:
// one that ends at the bump lowers it, and then every chunk at the head of the free list
// that sits just below the bump; any other goes chunk by chunk onto the free list.
// Hazard: a run of several chunks goes back as single chunks, and the free list never
// joins them again, so a later run takes a fresh bump; many runs freed and asked for
// again can exhaust a span whose free chunks are scattered. A caller may also return a
// run piece by piece, each piece a whole number of chunks.
// Not thread-safe: the caller serializes (one core, or a lock around the calls).
class span_provider {
public:
  constexpr span_provider() noexcept = default; // empty: every allocation fails
  // `memory` must outlive the provider. Its ends are trimmed inward to chunk boundaries.
  // `chunk` is a power of two.
  explicit span_provider(std::span<std::byte> memory, std::size_t page = 4096,
                         std::size_t chunk = 4096) noexcept
      : page_(page), chunk_(chunk) {
    VTR_ASSERT(is_pow2(chunk));
    const auto base = reinterpret_cast<std::uintptr_t>(memory.data());
    const std::size_t skip = align_up(base, chunk) - base;
    if (skip < memory.size())
      mem_ = memory.subspan(skip, (memory.size() - skip) & ~(chunk - 1));
  }

  // bad_size for 0, bad_alignment for an alignment that is not a power of two,
  // out_of_memory when neither the free list nor the bump can serve it.
  std::expected<std::span<std::byte>, alloc_error> allocate(std::size_t n,
                                                            std::size_t align) noexcept {
    if (n == 0)
      return std::unexpected(alloc_error::bad_size);
    if (!is_pow2(align))
      return std::unexpected(alloc_error::bad_alignment);
    if (n <= chunk_ && align <= chunk_ && free_)
      return std::span<std::byte>(pop(), n);
    if (n > mem_.size())
      return std::unexpected(alloc_error::out_of_memory);
    const std::size_t step = align > chunk_ ? align : chunk_;
    const auto at = reinterpret_cast<std::uintptr_t>(mem_.data()) + used_;
    if (at > UINTPTR_MAX - (step - 1))
      return std::unexpected(alloc_error::out_of_memory);
    const std::size_t start = used_ + (align_up(at, step) - at);
    const std::size_t len = align_up(n, chunk_);
    if (start > mem_.size() || len > mem_.size() - start)
      return std::unexpected(alloc_error::out_of_memory);
    for (std::size_t skipped = used_; skipped < start; skipped += chunk_)
      push(mem_.data() + skipped);
    used_ = start + len;
    return mem_.subspan(start, n);
  }
  // `s` is an allocation of this provider, or a piece of one that starts on a chunk
  // boundary; anything else, or a piece past the bump, panics. A double free is not
  // detected.
  void deallocate(std::span<std::byte> s, std::size_t) noexcept {
    VTR_ASSERT(contains(s));
    const auto offset = static_cast<std::size_t>(s.data() - mem_.data());
    const std::size_t len = align_up(s.size(), chunk_);
    VTR_ASSERT(offset % chunk_ == 0 && offset < used_ && len <= used_ - offset);
    if (offset + len == used_) {
      used_ = offset;
      while (free_ && used_ && free_ == mem_.data() + used_ - chunk_) {
        pop();
        used_ -= chunk_;
      }
      return;
    }
    for (std::size_t piece = 0; piece < len; piece += chunk_)
      push(s.data() + piece);
  }
  [[nodiscard]] std::size_t page_size() const noexcept { return page_; }
  [[nodiscard]] std::size_t chunk_size() const noexcept { return chunk_; }
  // Bytes handed out and not given back, in whole chunks. Walks the free list (no count is
  // kept, so a region costs no more state than its bump and the list's head).
  [[nodiscard]] std::size_t used() const noexcept {
    std::size_t in_use = used_;
    for (std::byte* chunk = free_; chunk; chunk = next_of(chunk))
      in_use -= chunk_;
    return in_use;
  }
  [[nodiscard]] std::size_t capacity() const noexcept { return mem_.size(); }
  [[nodiscard]] bool contains(std::span<const std::byte> s) const noexcept {
    return !mem_.empty() && s.data() >= mem_.data() &&
           s.data() + s.size() <= mem_.data() + mem_.size();
  }
  // Forgets every allocation: the whole span is free again.
  void reset() noexcept {
    used_ = 0;
    free_ = nullptr;
  }

private:
  static std::byte* next_of(const std::byte* chunk) noexcept {
    std::byte* next;
    __builtin_memcpy(&next, chunk, sizeof next);
    return next;
  }
  void push(std::byte* chunk) noexcept {
    __builtin_memcpy(chunk, &free_, sizeof free_);
    free_ = chunk;
  }
  std::byte* pop() noexcept {
    std::byte* chunk = free_;
    free_ = next_of(chunk);
    return chunk;
  }

  std::span<std::byte> mem_; // trimmed to chunk boundaries at construction
  std::size_t page_ = 4096;
  std::size_t chunk_ = 4096;  // allocation granularity and free-list unit
  std::size_t used_ = 0;      // the bump: offset of the first chunk never handed out
  std::byte* free_ = nullptr; // most recently freed chunk below the bump, or null
};

static_assert(memory_provider<span_provider>);

// A chunk provider over up to N separate spans (the free ranges of a physical memory map),
// each a span_provider with its own bump and free list: an allocation comes from the first
// span, in the order they were added, that can serve it, so add the largest first. Nothing
// spans two regions; a chunk goes back to the region it came from. The no-OS platforms'
// `memory_provider`.
template <std::size_t N>
class region_provider {
public:
  // constexpr, so a static one is constant-initialized (the native platform fills its own
  // before static constructors run). `chunk` is a power of two (span_provider).
  constexpr explicit region_provider(std::size_t page = 4096, std::size_t chunk = 4096) noexcept
      : page_(page), chunk_(chunk) {}

  // False (the span is not used) when all N slots are taken.
  bool add(std::span<std::byte> memory) noexcept {
    if (count_ == N)
      return false;
    regions_[count_++] = span_provider(memory, page_, chunk_);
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
  [[nodiscard]] std::size_t chunk_size() const noexcept { return chunk_; }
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
  std::size_t chunk_;
};

} // namespace vtr::alloc
