// The no-OS memory providers against the contracts every memory provider passes
// (<vtr/allocators/testing/provider_contract.hpp>): platform::memory() and the system pages,
// each as the paging_provider a heap in an image takes (alloc::mapped_provider told
// platform::mapped_page_sizes). Then the claim that constant makes, read from the page
// tables the processor walks: every chunk the platform hands out is mapped by an entry of
// the largest size in it, or a larger one, after the contracts have used the memory.
#include "page_tables.hpp"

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

} // namespace

int vtr::platform::app_main() noexcept {
  auto& memory = platform::memory();
  alloc::mapped_provider<platform::memory_provider, sizes> direct(memory);
  alloc::pages_provider pages;
  alloc::mapped_provider<alloc::pages_provider, sizes> system(pages);
  bool ok = passes("platform memory", direct);
  ok = passes("system pages", system) && ok;
  ok = demo::every_chunk_is_huge("paging demo", memory) && ok;
  print(ok ? "paging demo ok\n" : "paging demo FAILED\n");
  return ok ? 0 : 1;
}
