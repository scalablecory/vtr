// What the VMBus demos share: memory for rings, and the Dynamic Memory handshake
// (vtr/hyperv/testing/dynamic_memory.hpp) with its answers printed.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vtr/allocators/pages.hpp>
#include <vtr/buffer/lease.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/hyperv/testing/dynamic_memory.hpp>
#include <vtr/hyperv/vmbus_channel.hpp>
#include <vtr/platform/platform.hpp>

namespace demo {
using namespace vtr;
using hyperv::testing::dynamic_memory_class;

// Whole pages from the image's page heap.
inline lease page_lease(std::size_t bytes) {
  void* const start = alloc::pages::allocate(bytes);
  if (start == nullptr)
    return {};
  return lease(
      static_cast<std::byte*>(start), static_cast<std::uint32_t>(bytes),
      [](void* size, std::byte* storage) noexcept {
        alloc::pages::deallocate(storage, reinterpret_cast<std::size_t>(size));
      },
      reinterpret_cast<void*>(bytes));
}

// The handshake on an open channel. True if the host answered each part as it should.
inline task<bool> dm_handshake(exec::executor& ex, hyperv::vmbus_channel& channel) {
  const auto got = co_await hyperv::testing::dm_handshake(ex, channel);
  const auto word = [](const auto& each) { return each ? static_cast<long long>(*each) : -1ll; };
  platform::print("vmbus: dynamic memory 9.9 -> %lld, 2.0 -> %lld, capabilities -> %lld\n",
                  word(got.refused), word(got.accepted), word(got.capable));
  co_return got.good();
}

} // namespace demo
