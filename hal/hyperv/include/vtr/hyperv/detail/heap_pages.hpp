// Pages of the page heap as the guest layer shares them with the host, and as the bus keeps its
// records in them.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vtr/allocators/pages.hpp>
#include <vtr/buffer/lease.hpp>
#include <vtr/hyperv/vmbus_message.hpp>
#include <vtr/io/growing_op_table.hpp>

namespace vtr::hyperv::detail {

// `count` pages, which go back with the lease; an empty lease when the heap has none.
inline lease heap_pages(std::size_t count) noexcept {
  if (count == 0 || count > UINT32_MAX / shared_page_bytes)
    return {};
  const std::size_t bytes = count * shared_page_bytes;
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

// vmbus's `more`: the host never sees this memory.
inline io::op_page_source record_pages() noexcept {
  return {.ctx = nullptr,
          .take = [](void*, std::size_t bytes) noexcept { return alloc::pages::allocate(bytes); },
          .give = [](void*, void* memory,
                     std::size_t bytes) noexcept { alloc::pages::deallocate(memory, bytes); }};
}

} // namespace vtr::hyperv::detail
