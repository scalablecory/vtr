// A pool of buffers that a test empties and fills again: "no memory for half a minute".
//
// A page source that refuses (memory.hpp's faulty_allocator) stops a pool only when it has to
// grow: one whose buffers all came back goes on lending them, and the outage never comes. This
// one lends nothing while it is out.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vtr/buffer/lease.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

namespace vtr::sim {

// For code that takes its pool as a template parameter and calls try_acquire. It is no
// buffer_pool: code that asks for a `buffer_pool&` would go past its refusals.
class buffers {
public:
  // Lends buffers of `buffer_size` bytes, as many as are asked for.
  explicit buffers(std::uint32_t buffer_size) noexcept : pool_(buffer_size) {}

  // Whether it lends nothing now. What is lent already stays lent. Set by the test.
  bool out = false;

  // An empty lease while it is out (counted), as a pool without memory gives.
  [[nodiscard]] lease try_acquire(std::uint32_t headroom = 0) noexcept {
    if (out) {
      ++refused_;
      return {};
    }
    return pool_.try_acquire(headroom);
  }
  // How often it lent nothing because it was out: 0 means that the outage met nobody.
  [[nodiscard]] std::size_t refused() const noexcept { return refused_; }
  // Buffers lent now: 0 when all have come back.
  [[nodiscard]] std::uint32_t in_use() const noexcept { return pool_.in_use(); }

private:
  paged_buffer_pool<> pool_;
  std::size_t refused_ = 0;
};

} // namespace vtr::sim
