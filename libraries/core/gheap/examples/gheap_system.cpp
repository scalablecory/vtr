// A heap made of memory and entropy of the program's own choice, as a program without an
// operating system makes one.
#include <cstdio>
#include <vtr/allocators/pages.hpp>
#include <vtr/allocators/paging.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/gheap/system_heap.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/random/getrandom.hpp>

// guide: system
struct board_system {
  // Where the memory comes from: vtr's page heap, whose memory is mapped in pages of 4 KiB
  // and 2 MiB.
  using provider = vtr::alloc::mapped_provider<vtr::alloc::pages_provider,
                                               vtr::alloc::page_size_set{4096, 2 << 20}>;
  static provider& memory() noexcept {
    static constinit vtr::alloc::pages_provider pages;
    static constinit provider mapped(pages);
    return mapped;
  }

  // The checks and the threading of this build: a heap for each thread, or for each CPU.
  using policy = vtr::gheap::heap_policy<>;

  // What the checks are keyed with. On a board, `source` is its random number generator.
  static policy::hardening::seed keys() noexcept {
    vtr::random::getrandom_source source;
    policy::hardening::seed drawn(0, 0);
    if (!vtr::random::make_key(source, drawn))
      vtr::panic("no entropy for the heap");
    return drawn;
  }
};
using heap = vtr::gheap::system_heap<board_system>;
// guide: end

int main() {
  void* const table = heap::allocate(300'000);
  void* const name = heap::allocate(12);
  if (table == nullptr || name == nullptr)
    return 1;
  std::printf("two blocks out, %zu KiB from the pages\n", heap::stats().store.held >> 10);
  heap::deallocate(table);
  heap::deallocate(name);
  heap::give_back();
  std::printf("both back, %zu KiB from the pages\n", heap::stats().store.held >> 10);
}
