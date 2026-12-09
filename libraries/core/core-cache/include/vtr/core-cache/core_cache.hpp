// Per-core allocation caches with batched remote return (decision 0029, heap topology).
//
// core_heaps<Cores> takes one region (from a NUMA node's memory provider) and splits it
// into `Cores` equal spans, one per core. Each core's cache serves size classes of 16 B to
// 4 KiB (powers of two) from its own span: allocation and a free of its own memory touch
// only its free lists (no atomics, no locks). A block's owner is the span it lies in.
//
// A free of memory another core owns goes into a per-destination batch, a list threaded
// through the freed blocks' own payloads (so a batch needs no storage and cannot
// overflow); at `Batch` blocks (or flush(), at the loop's idle point) it goes to the owner
// through its remote-return mpsc_ring, and the owner frees the blocks locally in collect()
// (also at its idle point). A batch the owner's ring has no room for stays with the sender,
// growing with later frees, and goes at the next send: delayed, never lost or freed in
// place.
//
// Teardown order: stop every producer of frees, then on every core flush and collect,
// round after round, until every flush returns true and a round collects nothing (one
// flush then one collect is not enough: a flush refused by a full ring has to be repeated
// after the owner collects); then drop the heaps (an executor that has stopped must never
// be the destination of a free).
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

  // The blocks linked through the first word of their payloads (written by the sender
  // before the ring's release, read by the owner after its acquire).
  struct batch {
    std::byte* head = nullptr;
    std::size_t n = 0;
  };
  struct block_header {
    std::uint32_t tag;
    std::uint16_t cls;
    std::uint16_t owner;
    std::uint64_t pad;
  };
  static_assert(sizeof(block_header) == header);
  static constexpr std::uint32_t live_tag = 0xC0DEB10C, free_tag = 0xF4EEB10C,
                                 transit_tag = 0x7A4EB10C;

public:
  // A line of its own (at most 63 bytes of padding a core): the caches sit in one array,
  // and each is written by its core on every allocation. Unpadded, two threads each on its
  // own cache took 43.6 ns a pair against 11.5 alone (core-cache README, 2026-12-09).
  class alignas(sync::cache_line) cache {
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
      // In transit from here: a second free of it panics now, not as a cycle in the list.
      auto* h = reinterpret_cast<block_header*>(static_cast<std::byte*>(p) - header);
      VTR_ASSERT(h->tag == live_tag && h->owner == owner); // double free, or not a block
      h->tag = transit_tag;
      batch& b = outgoing_[owner];
      auto* block = static_cast<std::byte*>(p);
      *reinterpret_cast<std::byte**>(block) = b.head;
      b.head = block;
      if (++b.n >= Batch)
        (void)send(owner); // refused (the ring full): the batch keeps growing until sent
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
        for (std::byte* p = b.head; p;) {
          std::byte* next = *reinterpret_cast<std::byte**>(p);
          free_local(p);
          p = next;
        }
        freed += b.n;
      });
      stats_.collected += freed;
      return freed;
    }

    [[nodiscard]] const cache_stats& stats() const noexcept { return stats_; }
    [[nodiscard]] std::size_t index() const noexcept { return index_; }

  private:
    friend class core_heaps;
    // A block freed here (tag live) or returned by another core (tag in transit).
    void free_local(void* p) noexcept {
      auto* b = static_cast<std::byte*>(p) - header;
      auto* h = reinterpret_cast<block_header*>(b);
      VTR_ASSERT((h->tag == live_tag || h->tag == transit_tag) && h->owner == index_ &&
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
      b = {};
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
