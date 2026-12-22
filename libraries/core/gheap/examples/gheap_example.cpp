// One page of the general heap: its owner allocates, another heap frees, and the owner gets
// the blocks back when its own run out. One thread here, to show the order of events.
#include <cstdio>
#include <vtr/gheap/page.hpp>

using namespace vtr;

int main() {
  using page = gheap::block_page<alloc::concurrent, gheap::hardened>;
  constexpr page::id owner{1}, other{2};
  alignas(16) static std::byte blocks[4 * 64];
  // A fixed key, for the example alone: a heap draws it from entropy.
  page descriptor(64, 4, gheap::hardened::page_key(0x5eed));

  void* taken[4];
  for (void*& block : taken)
    block = descriptor.allocate(blocks);
  const bool full = descriptor.allocate(blocks) == nullptr;

  descriptor.deallocate(taken[0], owner, owner);
  descriptor.deallocate(taken[1], owner, other); // waits on the page's remote list
  const bool own_first = descriptor.allocate(blocks) == taken[0];
  const bool then_remote = descriptor.allocate(blocks) == taken[1];
  std::printf("%zu-byte descriptor: full after four: %s; its own free first: %s; then the "
              "other heap's: %s\n",
              sizeof descriptor, full ? "yes" : "no", own_first ? "yes" : "no",
              then_remote ? "yes" : "no");
  return full && own_first && then_remote ? 0 : 1;
}
