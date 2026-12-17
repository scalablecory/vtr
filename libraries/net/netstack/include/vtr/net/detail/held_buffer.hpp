// A pooled buffer held as a lease's parts (lease::detach): the storage, and the release
// function and context that return it. 24 bytes where a lease is 40: a connection slot
// holds two (its receive and send buffers, decision 0113 item 8), and 32 slots with their
// IPv6 addresses fit one 64 KiB chunk (stack_tables.cpp asserts it).
#pragma once

#include <cstddef>
#include <vtr/buffer/lease.hpp>

namespace vtr::net::detail {

// One buffer taken from a lease; returned by reset() or the destructor.
struct held_buffer {
  std::byte* storage = nullptr;
  release_fn release = nullptr; // null: borrowed, nothing to return
  void* ctx = nullptr;

  held_buffer() noexcept = default;
  held_buffer(const held_buffer&) = delete;
  held_buffer& operator=(const held_buffer&) = delete;
  ~held_buffer() { reset(); }

  // Takes `leased`'s buffer (an empty lease leaves this empty).
  void take(lease&& leased) noexcept {
    reset();
    const lease::raw parts = leased.detach();
    storage = parts.storage;
    release = parts.release;
    ctx = parts.ctx;
  }
  // Returns the buffer to its pool.
  void reset() noexcept {
    if (storage != nullptr && release != nullptr)
      release(ctx, storage);
    storage = nullptr;
    release = nullptr;
    ctx = nullptr;
  }
};

} // namespace vtr::net::detail
