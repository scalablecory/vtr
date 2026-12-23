// The memory an image shares with the Hyper-V host, from the image's page heap: the `Memory`
// of hyperv_adapter.hpp and of the other devices' owners. A simulated twin has its own, which
// reports what is released while the host has it.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vtr/allocators/pages.hpp>
#include <vtr/buffer/lease.hpp>
#include <vtr/web_host/hyperv_adapter.hpp>

namespace vtr::web_host::hyperv_guest {

// Pages shared with the host while a device has them; back in the heap with the lease.
struct shared_pages {
  // Empty when the heap has none.
  vtr::lease take(std::size_t pages) noexcept {
    const std::size_t bytes = pages * page_bytes;
    void* const start = alloc::pages::allocate(bytes);
    if (start == nullptr)
      return {};
    return vtr::lease(
        static_cast<std::byte*>(start), static_cast<std::uint32_t>(bytes),
        [](void* size, std::byte* storage) noexcept {
          alloc::pages::deallocate(storage, reinterpret_cast<std::size_t>(size));
        },
        reinterpret_cast<void*>(bytes));
  }
};

// The line of the local APIC that the VMBus interrupts on; a NIC on PCI has 0 and 1.
inline constexpr unsigned vmbus_line = 9;

} // namespace vtr::web_host::hyperv_guest
