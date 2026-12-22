// What the page tables the processor walks say about the memory a platform hands out, for the
// demos that claim it stays mapped by large entries (paging_demo.cpp, gheap_demo.cpp).
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vtr/allocators/paging.hpp>
#include <vtr/platform/platform.hpp>

namespace demo {

// The physical address of the running core's top-level table.
inline std::uint64_t table_root() noexcept {
  std::uint64_t root = 0;
#if defined(__x86_64__)
  asm volatile("mov %%cr3, %0" : "=r"(root));
#elif defined(__aarch64__)
  asm volatile("mrs %0, ttbr0_el1" : "=r"(root));
#else
#error "no page-table walk for this architecture"
#endif
  return root & 0x0000fffffffff000ull;
}

// Whether a level 1 or 2 entry maps memory itself instead of naming a table: x86's page-size
// bit set, AArch64's table bit clear.
inline bool is_leaf(std::uint64_t entry) noexcept {
#if defined(__x86_64__)
  return (entry & (1u << 7)) != 0;
#else
  return (entry & 2) == 0;
#endif
}

// The size of the page mapping `at`, or 0 when it is not mapped. Both architectures walk
// four levels of 512 entries, the valid bit bit 0, tables identity mapped.
inline std::size_t mapping_size(const std::byte* at) noexcept {
  const auto address = reinterpret_cast<std::uint64_t>(at);
  std::uint64_t table = table_root();
  for (unsigned level = 0; level < 4; ++level) {
    const unsigned shift = 39 - 9 * level;
    const std::uint64_t entry =
        reinterpret_cast<const std::uint64_t*>(table)[(address >> shift) & 511];
    if (!(entry & 1))
      return 0;
    if (level == 3 || (level > 0 && is_leaf(entry)))
      return std::size_t{1} << shift;
    table = entry & 0x0000fffffffff000ull;
  }
  return 0;
}

// Takes every chunk memory() has left, a list threaded through them, and counts those mapped
// by less than the largest page size claimed; then gives them back. `name` starts its line.
inline bool every_chunk_is_huge(const char* name, vtr::platform::memory_provider& memory) noexcept {
  const std::size_t chunk = memory.chunk_size();
  std::byte* taken = nullptr;
  std::size_t chunks = 0, broken = 0, gib_mapped = 0;
  while (auto one = memory.allocate(chunk, chunk)) {
    const std::size_t mapped = mapping_size(one->data());
    broken += mapped < vtr::platform::mapped_page_sizes.largest() ? 1 : 0;
    gib_mapped += mapped >= vtr::alloc::huge_page_1g ? 1 : 0;
    std::memcpy(one->data(), &taken, sizeof taken);
    taken = one->data();
    ++chunks;
  }
  while (taken) {
    std::byte* const one = taken;
    std::memcpy(&taken, one, sizeof taken);
    memory.deallocate({one, chunk}, chunk);
  }
  vtr::platform::print("%s: %zu chunks of %zu KiB, %zu in smaller pages, %zu in 1 GiB ones\n", name,
                       chunks, chunk >> 10, broken, gib_mapped);
  return chunks > 0 && broken == 0;
}

} // namespace demo
