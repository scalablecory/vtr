// Bounded pool of fixed-size buffers carved from caller-provided memory.
//
// try_acquire() hands out an exclusive lease; destroying the lease returns the buffer.
// Every buffer has a state byte so double releases and foreign pointers are caught
// (checked ownership transitions). Accounting separates live (leased), cached (free in the
// pool) and reserved (total) bytes. Single-core: no synchronization.
//
// Ownership: the caller's memory must outlive the pool, and every lease must be released
// before the pool is destroyed (the destructor asserts no live bytes). A release of a buffer
// that is not leased panics.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/panic.hpp>

namespace vtr {

// A buffer_pool's accounting, in bytes of usable buffer (buffer_size each, not the stride).
struct pool_stats {
  std::size_t reserved_bytes = 0;   // every buffer: buffer_size * count
  std::size_t live_bytes = 0;       // buffers leased now
  std::size_t cached_bytes = 0;     // buffers free in the pool now
  std::size_t high_water_live = 0;  // the largest live_bytes seen
  std::size_t acquire_failures = 0; // try_acquire calls that found the pool empty
};

// Hands out fixed-size buffers as leases (`vtr/buffer/lease.hpp`) from memory the caller
// provides; see the top of this file for ownership.
class buffer_pool {
public:
  // Every buffer starts on this boundary (bytes); buffer sizes are rounded up to it.
  static constexpr std::size_t alignment = 64;

  // Bytes of memory needed for `count` buffers of `buffer_size` bytes (buffer_size is
  // rounded up to the alignment), including the state array.
  static constexpr std::size_t memory_required(std::uint32_t buffer_size,
                                               std::uint32_t count) noexcept {
    return round(buffer_size) * count + count + alignment;
  }

  // Carves `count` buffers of `buffer_size` bytes out of `memory`, which must hold at least
  // memory_required(buffer_size, count) bytes (asserted) and outlive the pool.
  buffer_pool(std::span<std::byte> memory, std::uint32_t buffer_size, std::uint32_t count) noexcept
      : stride_(static_cast<std::uint32_t>(round(buffer_size))), size_(buffer_size), count_(count) {
    VTR_ASSERT(memory.size() >= memory_required(buffer_size, count));
    auto base = reinterpret_cast<std::uintptr_t>(memory.data());
    auto aligned = (base + alignment - 1) & ~std::uintptr_t{alignment - 1};
    buffers_ = memory.data() + (aligned - base);
    state_ = reinterpret_cast<std::uint8_t*>(buffers_ + std::size_t{stride_} * count);
    for (std::uint32_t i = count; i-- > 0;) {
      state_[i] = free_state;
      push(buffer(i));
    }
    stats_.reserved_bytes = stats_.cached_bytes = std::size_t{size_} * count;
  }
  buffer_pool(const buffer_pool&) = delete;
  buffer_pool& operator=(const buffer_pool&) = delete;
  ~buffer_pool() { VTR_ASSERT(stats_.live_bytes == 0); }

  // A lease on one free buffer with its active region empty and placed `headroom` bytes
  // into it; destroying the lease returns the buffer. An empty lease when exhausted (counted
  // in acquire_failures); the caller suspends before retrying.
  [[nodiscard]] lease try_acquire(std::uint32_t headroom = 0) noexcept {
    if (!free_) {
      ++stats_.acquire_failures;
      return {};
    }
    std::byte* b = pop();
    std::uint32_t i = index_of(b);
    VTR_ASSERT(state_[i] == free_state);
    state_[i] = leased_state;
    stats_.live_bytes += size_;
    stats_.cached_bytes -= size_;
    if (stats_.live_bytes > stats_.high_water_live)
      stats_.high_water_live = stats_.live_bytes;
    lease l(b, size_, &release_thunk, this);
    l.clear(headroom);
    return l;
  }

  [[nodiscard]] std::uint32_t buffer_size() const noexcept { return size_; }
  [[nodiscard]] std::uint32_t count() const noexcept { return count_; }
  [[nodiscard]] std::uint32_t available() const noexcept {
    return static_cast<std::uint32_t>(stats_.cached_bytes / size_);
  }
  [[nodiscard]] const pool_stats& stats() const noexcept { return stats_; }
  // Whether `p` points into the pool's buffer area (any byte of any buffer, leased or free).
  [[nodiscard]] bool owns(const std::byte* p) const noexcept {
    return p >= buffers_ && p < buffers_ + std::size_t{stride_} * count_;
  }

private:
  static constexpr std::uint8_t free_state = 0xf0;
  static constexpr std::uint8_t leased_state = 0x1e;
  static constexpr std::size_t round(std::size_t n) noexcept {
    return (n + alignment - 1) / alignment * alignment;
  }
  struct node {
    node* next;
  };
  std::byte* buffer(std::uint32_t i) const noexcept { return buffers_ + std::size_t{stride_} * i; }
  std::uint32_t index_of(const std::byte* p) const noexcept {
    VTR_ASSERT(owns(p));
    auto off = static_cast<std::size_t>(p - buffers_);
    VTR_ASSERT(off % stride_ == 0);
    return static_cast<std::uint32_t>(off / stride_);
  }
  void push(std::byte* b) noexcept {
    auto* n = reinterpret_cast<node*>(b);
    n->next = free_;
    free_ = n;
  }
  std::byte* pop() noexcept {
    node* n = free_;
    free_ = n->next;
    return reinterpret_cast<std::byte*>(n);
  }
  static void release_thunk(void* ctx, std::byte* storage) noexcept {
    auto* self = static_cast<buffer_pool*>(ctx);
    std::uint32_t i = self->index_of(storage);
    if (self->state_[i] != leased_state)
      vtr::panic("buffer_pool: release of a buffer that is not leased");
    self->state_[i] = free_state;
    self->stats_.live_bytes -= self->size_;
    self->stats_.cached_bytes += self->size_;
    self->push(storage);
  }

  std::byte* buffers_ = nullptr; // the first buffer, aligned; set by the constructor
  // One byte per buffer after the buffers: free_state or leased_state, changed by
  // try_acquire and release_thunk.
  std::uint8_t* state_ = nullptr;
  node* free_ = nullptr; // the free list, threaded through the free buffers themselves
  std::uint32_t stride_; // bytes from one buffer to the next: size_ rounded to alignment
  std::uint32_t size_;   // usable bytes per buffer
  std::uint32_t count_;
  pool_stats stats_{}; // updated on every acquire and release
};

// A buffer pool with inline storage: Count buffers of Size bytes inside the object.
template <std::uint32_t Size, std::uint32_t Count>
class fixed_buffer_pool : public buffer_pool {
public:
  fixed_buffer_pool() noexcept : buffer_pool(std::span<std::byte>(memory_), Size, Count) {}

private:
  alignas(64) std::byte memory_[buffer_pool::memory_required(Size, Count)];
};

} // namespace vtr
