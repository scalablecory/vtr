// The buffers of an object's messages, as a base that is made before the part that needs them.
#pragma once

#include <vtr/allocators/allocator.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

namespace vtr::net::detail {

// One buffer holds any message of an Ethernet frame. `Pages`: where they come from, a slab at
// a time and none before the first.
template <alloc::allocator Pages>
class message_buffers {
protected:
  explicit message_buffers(Pages pages) noexcept : pool_(2048, pages) {}
  ~message_buffers() = default;
  [[nodiscard]] buffer_pool& pool() noexcept { return pool_; }

private:
  paged_buffer_pool<Pages> pool_;
};

} // namespace vtr::net::detail
