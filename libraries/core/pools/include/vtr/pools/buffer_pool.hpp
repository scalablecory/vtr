// Pool of fixed-size buffers: carved from caller-provided memory, or grown by slabs
// (paged_buffer_pool.hpp, decision 0113 item 7).
//
// try_acquire() hands out an exclusive lease; destroying the lease returns the buffer.
// Every buffer has a state byte so double releases and foreign pointers are caught
// (checked ownership transitions). Accounting separates live (leased), cached (free in the
// pool) and reserved (total) bytes. Single-core: no synchronization.
//
// Growth: a pool constructed by a derived class has two function pointers, one called by
// try_acquire when the free list is empty (it refills the list) and one the leases call
// to give a buffer back. A pool over caller memory has neither and never grows.
//
// No buffer left: the program ends, with the pool and the bytes in its last line (decision
// 0295). Who works with a fixed number asks available() first, or bounds the work so that
// there are enough. Only a pool that grows from an allocator with a limit (alloc::limited)
// says no: its try_acquire gives an empty lease once the limit is reached.
//
// Ownership: the caller's memory must outlive the pool, and every lease must be released
// before the pool is destroyed (the destructor asserts no live bytes). A release of a buffer
// that is not leased panics.
//
// What a buffer holds when it is lent is not defined: its last user's bytes, and the free
// list's words, which are addresses. Write what you send. With VTR_DEBUG_FILL (a Debug build,
// CMakeLists.txt) a buffer that comes back is overwritten with returned_byte, so that
// a late or an early read shows; without it no code does this. It changes no layout.
#pragma once

#include <cstddef>
#include <cstdint>
#ifdef VTR_DEBUG_FILL
#include <cstring>
#endif
#include <span>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/out_of_memory.hpp>
#include <vtr/core/panic.hpp>

namespace vtr {

// What memory that went back to a pool, or to one of vtr::arena's arenas, holds in a Debug
// build.
inline constexpr unsigned char returned_byte = 0xdd;
// Overwrites `bytes` bytes at `first` with it under VTR_DEBUG_FILL; else nothing.
inline void fill_returned([[maybe_unused]] void* first,
                          [[maybe_unused]] std::size_t bytes) noexcept {
#ifdef VTR_DEBUG_FILL
  std::memset(first, returned_byte, bytes);
#endif
}

// A buffer_pool's accounting, in bytes of usable buffer (buffer_size each, not the stride).
struct pool_stats {
  std::size_t reserved_bytes = 0;   // every buffer: buffer_size * count
  std::size_t live_bytes = 0;       // buffers leased now
  std::size_t cached_bytes = 0;     // buffers free in the pool now
  std::size_t high_water_live = 0;  // the largest live_bytes seen
  std::size_t acquire_failures = 0; // try_acquire calls that the allocator's limit refused
};

// Hands out fixed-size buffers as leases (`vtr/buffer/lease.hpp`) from memory the caller
// provides; see the top of this file for ownership.
class buffer_pool {
public:
  // Every buffer starts on this boundary (bytes); buffer sizes are rounded up to it.
  static constexpr std::size_t alignment = 64;
  // A lease goes back without a lock: a program on every core gives no pool to all
  // (vtr/net/every_core.hpp).
  using for_one_core = void;

  // Bytes of memory needed for `count` buffers of `buffer_size` bytes (buffer_size is
  // rounded up to the alignment), including the state array.
  static constexpr std::size_t memory_required(std::uint32_t buffer_size,
                                               std::uint32_t count) noexcept {
    return round(buffer_size) * count + count + alignment;
  }

  // Carves `count` buffers of `buffer_size` bytes (above 0) out of `memory`, which must hold at
  // least memory_required(buffer_size, count) bytes (both asserted) and outlive the pool. Out of
  // line: one copy serves every pool, not one in each static initializer.
  [[gnu::noinline]] buffer_pool(std::span<std::byte> memory, std::uint32_t buffer_size,
                                std::uint32_t count) noexcept
      : stride_(static_cast<std::uint32_t>(round(buffer_size))), size_(buffer_size), count_(count),
        release_(&release_thunk) {
    VTR_ASSERT(buffer_size > 0 && memory.size() >= memory_required(buffer_size, count));
    auto base = reinterpret_cast<std::uintptr_t>(memory.data());
    auto aligned = (base + alignment - 1) & ~std::uintptr_t{alignment - 1};
    buffers_ = memory.data() + (aligned - base);
    state_ = reinterpret_cast<std::uint8_t*>(buffers_ + std::size_t{stride_} * count);
    for (std::uint32_t i = count; i-- > 0;) {
      state_[i] = free_state;
      push(buffer(i), &state_[i], this);
    }
    stats_.reserved_bytes = stats_.cached_bytes = std::size_t{size_} * count;
  }
  buffer_pool(const buffer_pool&) = delete;
  buffer_pool& operator=(const buffer_pool&) = delete;
  ~buffer_pool() { VTR_ASSERT(stats_.live_bytes == 0); }

  // A lease on one free buffer with its active region empty and placed `headroom` bytes
  // into it; destroying the lease returns the buffer. Without a buffer the program ends. An
  // empty lease only from a pool over an allocator with a limit, once that is reached
  // (counted in acquire_failures); the caller suspends before retrying.
  [[nodiscard]] lease try_acquire(std::uint32_t headroom = 0) noexcept {
    if (free_ == nullptr && !refill()) [[unlikely]]
      return {};
    node* n = free_;
    free_ = n->next;
    std::uint8_t* state = n->state;
    VTR_ASSERT(*state == free_state);
    *state = leased_state;
    stats_.live_bytes += size_;
    stats_.cached_bytes -= size_;
    if (stats_.live_bytes > stats_.high_water_live)
      stats_.high_water_live = stats_.live_bytes;
    lease lent(reinterpret_cast<std::byte*>(n), size_, release_, n->ctx);
    fill_returned(n, sizeof(node)); // a stride holds a node, however small size_ is
    lent.clear(headroom);
    return lent;
  }

  [[nodiscard]] std::uint32_t buffer_size() const noexcept { return size_; }
  // Buffers the pool holds now, leased or free (a growing pool's changes as it grows and
  // gives slabs back).
  [[nodiscard]] std::uint32_t count() const noexcept { return count_; }
  [[nodiscard]] std::uint32_t available() const noexcept {
    return static_cast<std::uint32_t>(stats_.cached_bytes / size_);
  }
  // Whether a buffer is free or the pool grows: false where try_acquire would end the program
  // because all buffers of a fixed pool are lent.
  [[nodiscard]] bool can_lend() const noexcept { return free_ != nullptr || grow_ != nullptr; }
  // Buffers lent now: 0 when all have come back.
  [[nodiscard]] std::uint32_t in_use() const noexcept {
    return static_cast<std::uint32_t>(stats_.live_bytes / size_);
  }
  [[nodiscard]] const pool_stats& stats() const noexcept { return stats_; }
  // Whether `p` points into the buffer area of a pool over caller memory (any byte of any
  // buffer, leased or free). False for a growing pool, whose buffers are in slabs
  // (paged_buffer_pool::owns).
  [[nodiscard]] bool owns(const std::byte* p) const noexcept {
    return buffers_ != nullptr && p >= buffers_ && p < buffers_ + std::size_t{stride_} * count_;
  }

protected:
  static constexpr std::uint8_t free_state = 0xf0;
  static constexpr std::uint8_t leased_state = 0x1e;
  // Called by try_acquire with the free list empty: true when it put buffers on it, false
  // (the list still empty) when its allocator's limit is reached.
  using grow_fn = bool (*)(buffer_pool& pool) noexcept;

  // A free buffer's first bytes: the next free buffer, the buffer's state byte, and the
  // context its lease passes to the release function. Every buffer is at least `alignment`
  // bytes, so a node fits.
  struct node {
    node* next;
    std::uint8_t* state;
    void* ctx;
  };
  static_assert(sizeof(node) <= alignment);

  // An empty growing pool, for a derived class: `grow` fills the free list on demand, and
  // the leases call `release` with the context each node names. Constant: a pool with static
  // storage needs no initializer code.
  constexpr buffer_pool(std::uint32_t buffer_size, grow_fn grow, release_fn release) noexcept
      : stride_(static_cast<std::uint32_t>(round(buffer_size))), size_(buffer_size), count_(0),
        release_(release), grow_(grow) {
    VTR_ASSERT(buffer_size > 0);
  }

  static constexpr std::size_t round(std::size_t n) noexcept {
    return (n + alignment - 1) / alignment * alignment;
  }
  // Puts the free buffer `b`, whose state byte is `state`, on the free list.
  void push(std::byte* b, std::uint8_t* state, void* ctx) noexcept {
    auto* n = reinterpret_cast<node*>(b);
    n->next = free_;
    n->state = state;
    n->ctx = ctx;
    free_ = n;
  }

  // The free list, threaded through the free buffers themselves. A growing pool's is its
  // current slab's (paged_buffer_pool.hpp).
  node* free_ = nullptr;
  std::uint32_t stride_; // bytes from one buffer to the next: size_ rounded to alignment
  std::uint32_t size_;   // usable bytes per buffer
  std::uint32_t count_;  // buffers held; a growing pool changes it as it grows and shrinks
  pool_stats stats_{};   // updated on every acquire and release

private:
  // The slow path of try_acquire: grows, or counts what a limit refused.
  [[gnu::noinline]] bool refill() noexcept {
    if (grow_ == nullptr)
      out_of_memory("buffer pool", size_);
    if (grow_(*this))
      return true;
    ++stats_.acquire_failures;
    return false;
  }
  std::byte* buffer(std::uint32_t i) const noexcept { return buffers_ + std::size_t{stride_} * i; }
  std::uint32_t index_of(const std::byte* p) const noexcept {
    VTR_ASSERT(owns(p));
    auto off = static_cast<std::size_t>(p - buffers_);
    VTR_ASSERT(off % stride_ == 0);
    return static_cast<std::uint32_t>(off / stride_);
  }
  static void release_thunk(void* ctx, std::byte* storage) noexcept {
    auto* self = static_cast<buffer_pool*>(ctx);
    std::uint32_t i = self->index_of(storage);
    if (self->state_[i] != leased_state)
      vtr::panic("buffer_pool: release of a buffer that is not leased");
    self->state_[i] = free_state;
    self->stats_.live_bytes -= self->size_;
    self->stats_.cached_bytes += self->size_;
    fill_returned(storage, self->size_);
    self->push(storage, &self->state_[i], self);
  }

  release_fn release_;           // what the leases call: release_thunk, or the derived pool's
  grow_fn grow_ = nullptr;       // null: a pool over caller memory, which never grows
  std::byte* buffers_ = nullptr; // the first buffer, aligned; null in a growing pool
  // One byte per buffer after the buffers: free_state or leased_state, changed by
  // try_acquire and release_thunk.
  std::uint8_t* state_ = nullptr;
};

// A buffer pool with inline storage: Count buffers of Size bytes inside the object.
template <std::uint32_t Size, std::uint32_t Count>
class fixed_buffer_pool : public buffer_pool {
  static_assert(Size > 0, "a buffer has at least one byte");

public:
  fixed_buffer_pool() noexcept : buffer_pool(std::span<std::byte>(memory_), Size, Count) {}

private:
  alignas(64) std::byte memory_[buffer_pool::memory_required(Size, Count)];
};

} // namespace vtr
