// The no-OS memory providers against the contracts every memory provider passes
// (<vtr/allocators/testing/provider_contract.hpp>): platform::memory() and the system pages,
// each as the paging_provider a heap in an image takes (alloc::mapped_provider told
// platform::mapped_page_sizes). Then the claim that constant makes, read from the page
// tables the processor walks: every chunk the platform hands out is mapped by an entry of
// the largest size in it, or a larger one, after the contracts have used the memory.
#include <vtr/allocators/pages.hpp>
#include <vtr/allocators/paging.hpp>
#include <vtr/allocators/testing/provider_contract.hpp>
#include <vtr/platform/platform.hpp>

using namespace vtr;

namespace {

constexpr alloc::page_size_set sizes = platform::mapped_page_sizes;

template <class P>
bool passes(const char* name, P& provider) noexcept {
  const char* failure = alloc::testing::provider_contract(provider).failure;
  if (!failure)
    failure = alloc::testing::paging_contract(provider, alloc::huge_page_2m).failure;
  platform::print("paging demo: %s: %s\n", name, failure ? failure : "both contracts pass");
  return !failure;
}

// The physical address of the running core's top-level table.
std::uint64_t table_root() noexcept {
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
bool is_leaf(std::uint64_t entry) noexcept {
#if defined(__x86_64__)
  return (entry & (1u << 7)) != 0;
#else
  return (entry & 2) == 0;
#endif
}

// The size of the page mapping `at`, or 0 when it is not mapped. Both architectures walk
// four levels of 512 entries, the valid bit bit 0, tables identity mapped.
std::size_t mapping_size(const std::byte* at) noexcept {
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
// by less than the largest page size claimed; then gives them back.
bool every_chunk_is_huge(platform::memory_provider& memory) noexcept {
  const std::size_t chunk = memory.chunk_size();
  std::byte* taken = nullptr;
  std::size_t chunks = 0, broken = 0, gib_mapped = 0;
  while (auto one = memory.allocate(chunk, chunk)) {
    const std::size_t mapped = mapping_size(one->data());
    broken += mapped < sizes.largest() ? 1 : 0;
    gib_mapped += mapped >= alloc::huge_page_1g ? 1 : 0;
    std::memcpy(one->data(), &taken, sizeof taken);
    taken = one->data();
    ++chunks;
  }
  while (taken) {
    std::byte* const one = taken;
    std::memcpy(&taken, one, sizeof taken);
    memory.deallocate({one, chunk}, chunk);
  }
  platform::print("paging demo: %zu chunks of %zu KiB, %zu in smaller pages, %zu in 1 GiB ones\n",
                  chunks, chunk >> 10, broken, gib_mapped);
  return chunks > 0 && broken == 0;
}

} // namespace

int vtr::platform::app_main() noexcept {
  auto& memory = platform::memory();
  alloc::mapped_provider<platform::memory_provider, sizes> direct(memory);
  alloc::pages_provider pages;
  alloc::mapped_provider<alloc::pages_provider, sizes> system(pages);
  bool ok = passes("platform memory", direct);
  ok = passes("system pages", system) && ok;
  ok = every_chunk_is_huge(memory) && ok;
  print(ok ? "paging demo ok\n" : "paging demo FAILED\n");
  return ok ? 0 : 1;
}
