// Per-core allocation caches with batched remote return (decision 0029, heap topology).
//
// core_heaps<Cores> takes one region (from a NUMA node's memory provider) and splits it
// into `Cores` equal spans, one per core. Each core's cache serves size classes of 16 B to
// 4 KiB (powers of two) from its own span: allocation and a free of its own memory touch
// only its free lists (no atomics, no locks). A block's owner is the span it lies in.
//
// A free of memory another core owns goes into a per-destination batch of `Batch`
// pointers; a full batch (or flush(), at the loop's idle point) goes to the owner through
// its remote-return mpsc_ring, and the owner frees the pointers locally in collect() (also
// at its idle point). A batch the owner's ring has no room for stays with the sender and
// goes at the next flush: delayed, never lost or freed in place.
//
// Teardown order: stop every producer of frees, flush every cache, collect on every core
// until nothing comes, then drop the heaps (an executor that has stopped must never be
// the destination of a free).
//
// Each block has a 16-byte header (its class, and a tag that catches a double free or a
// foreign pointer, which panic). Requests over 4 KiB, or past the span, fail (nullptr,
// counted): large and long-lived memory comes from the node heap at setup.
#pragma once

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/core/panic.hpp>
#include <vtr/sync/rings.hpp>

namespace vtr::core_cache {

inline constexpr std::size_t header = 16;
inline constexpr std::size_t min_class_bytes = 16, max_class_bytes = 4096;
inline constexpr std::size_t classes = 9; // 16, 32, ..., 4096 (payload sizes)

constexpr std::size_t class_of(std::size_t n) noexcept {
  std::size_t c = 0;
  for (std::size_t sz = min_class_bytes; sz < n; sz <<= 1)
    ++c;
  return c;
}
constexpr std::size_t class_bytes(std::size_t c) noexcept { return min_class_bytes << c; }

struct cache_stats {
  std::uint64_t allocations = 0, local_frees = 0, remote_frees = 0, batches_sent = 0,
                batches_deferred = 0, collected = 0, refused = 0;
  std::uint64_t live_bytes = 0; // payload bytes allocated from this core's span and not freed
};

template <std::size_t Cores, std::size_t Batch = 32, std::size_t Ring = 16,
          class A = sync::std_atomics>
class core_heaps {
  static_assert(Cores >= 1 && Batch >= 1);

  struct batch {
    std::array<void*, Batch> ptrs{};
    std::size_t n = 0;
  };
  struct block_header {
    std::uint32_t tag;
    std::uint16_t cls;
    std::uint16_t owner;
    std::uint64_t pad;
  };
  static_assert(sizeof(block_header) == header);
  static constexpr std::uint32_t live_tag = 0xC0DEB10C, free_tag = 0xF4EEB10C;

public:
  class cache {
  public:
    // A block of at least `n` bytes aligned to `align` (at most 16), or nullptr.
    void* allocate(std::size_t n, std::size_t align = 16) noexcept {
      if (n == 0)
        n = 1;
      if (n > max_class_bytes || align > 16) {
        ++stats_.refused;
        return nullptr;
      }
      const std::size_t c = class_of(n);
      std::byte* b = free_[c];
      if (b) {
        free_[c] = *reinterpret_cast<std::byte**>(b + header);
      } else {
        const std::size_t need = header + class_bytes(c);
        if (end_ - next_ < static_cast<std::ptrdiff_t>(need)) {
          ++stats_.refused;
          return nullptr;
        }
        b = next_;
        next_ += need;
      }
      auto* h = reinterpret_cast<block_header*>(b);
      *h = {live_tag, static_cast<std::uint16_t>(c), index_, 0};
      ++stats_.allocations;
      stats_.live_bytes += class_bytes(c);
      return b + header;
    }

    // Any core's block. Its own goes back to its free list; another core's into the batch
    // for that core, sent when full.
    void deallocate(void* p) noexcept {
      if (!p)
        return;
      const std::size_t owner = set_->owner_of(p);
      if (owner == index_) {
        free_local(p);
        ++stats_.local_frees;
        return;
      }
      ++stats_.remote_frees;
      batch& b = outgoing_[owner];
      b.ptrs[b.n++] = p;
      if (b.n == Batch)
        (void)send(owner);
    }

    // Sends every non-empty batch to its owner: at the loop's idle point and at teardown.
    // False when some batch could not go (its owner's ring full; it is kept).
    bool flush() noexcept {
      bool all = true;
      for (std::size_t i = 0; i < Cores; ++i)
        if (i != index_ && outgoing_[i].n)
          all &= send(i);
      return all;
    }

    // Frees what other cores returned to this one: at the loop's idle point. Returns the
    // number of blocks freed.
    std::size_t collect() noexcept {
      std::size_t freed = 0;
      set_->returns_[index_].drain([&](batch&& b) noexcept {
        for (std::size_t i = 0; i < b.n; ++i)
          free_local(b.ptrs[i]);
        freed += b.n;
      });
      stats_.collected += freed;
      return freed;
    }

    [[nodiscard]] const cache_stats& stats() const noexcept { return stats_; }
    [[nodiscard]] std::size_t index() const noexcept { return index_; }

  private:
    friend class core_heaps;
    void free_local(void* p) noexcept {
      auto* b = static_cast<std::byte*>(p) - header;
      auto* h = reinterpret_cast<block_header*>(b);
      VTR_ASSERT(h->tag == live_tag && h->owner == index_ &&
                 h->cls < classes); // double free, or not ours
      h->tag = free_tag;
      stats_.live_bytes -= class_bytes(h->cls);
      *reinterpret_cast<std::byte**>(b + header) = free_[h->cls];
      free_[h->cls] = b;
    }
    bool send(std::size_t owner) noexcept {
      batch& b = outgoing_[owner];
      if (!set_->returns_[owner].try_push(b)) {
        ++stats_.batches_deferred;
        return false;
      }
      ++stats_.batches_sent;
      b.n = 0;
      return true;
    }

    core_heaps* set_ = nullptr;
    std::uint16_t index_ = 0;
    std::byte* next_ = nullptr;
    std::byte* end_ = nullptr;
    std::array<std::byte*, classes> free_{};
    std::array<batch, Cores> outgoing_{};
    cache_stats stats_{};
  };

  // `region` is split into Cores equal spans (16-byte aligned).
  explicit core_heaps(std::span<std::byte> region) noexcept {
    auto addr = reinterpret_cast<std::uintptr_t>(region.data());
    const std::uintptr_t aligned = (addr + 15) & ~std::uintptr_t{15};
    const std::size_t usable = region.size() - (aligned - addr);
    span_ = (usable / Cores) & ~std::size_t{15};
    base_ = reinterpret_cast<std::byte*>(aligned);
    for (std::size_t i = 0; i < Cores; ++i) {
      caches_[i].set_ = this;
      caches_[i].index_ = static_cast<std::uint16_t>(i);
      caches_[i].next_ = base_ + i * span_;
      caches_[i].end_ = base_ + (i + 1) * span_;
    }
  }
  core_heaps(const core_heaps&) = delete;

  // Core `i`'s cache: used only on that core.
  cache& on(std::size_t i) noexcept { return caches_[i]; }

  // The core whose span holds `p`; panics for memory outside every span.
  [[nodiscard]] std::size_t owner_of(const void* p) const noexcept {
    const auto* b = static_cast<const std::byte*>(p);
    VTR_ASSERT(b >= base_ && b < base_ + Cores * span_);
    return static_cast<std::size_t>(b - base_) / span_;
  }
  [[nodiscard]] std::size_t span_bytes() const noexcept { return span_; }

private:
  std::byte* base_ = nullptr;
  std::size_t span_ = 0;
  std::array<cache, Cores> caches_{};
  std::array<sync::mpsc_ring<batch, Ring, A>, Cores> returns_{};
};

} // namespace vtr::core_cache
