// Target of decision 0256: what this library's guide should be able to show. Not built yet.
//
// A drum machine on a small board. Sounds in the board's 32 KiB of fast memory play without
// a hitch, so each goes there while there is room, and to ordinary memory after that.
#include <cstddef>
#include <cstdio>
#include <new>
#include <vector>
#include <vtr/allocators/first_of.hpp>
#include <vtr/allocators/heap.hpp>
#include <vtr/allocators/std_adapter.hpp>
#include <vtr/allocators/testing/counting.hpp>

namespace alloc = vtr::alloc;

alignas(16) std::byte fast_memory[32 * 1024]; // on the board, placed there by the linker
alloc::free_list_heap fast_heap(fast_memory);

using fast_first = alloc::first_of<alloc::global<fast_heap>, alloc::default_pool>;
using sound = std::vector<float, alloc::std_allocator<float, fast_first>>;

void show(const char* name, const sound& s) {
  std::printf("%-6s %5zu samples, %s\n", name, s.size(),
              fast_heap.owns(s.data()) ? "fast" : "ordinary");
}

int main() {
  sound kick(4'000), snare(3'000), cymbal(6'000);
  show("kick", kick);
  show("snare", snare);
  show("cymbal", cymbal);
  kick = sound(); // no longer played
  show("hat", sound(2'000));

  // A test: what is taken, what comes back, and what happens when there is no more.
  alloc::testing::counting<> memory;
  using counted = alloc::std_allocator<int, alloc::allocator_ref<alloc::testing::counting<>>>;
  {
    std::vector<int, counted> stars({5, 4, 5}, counted(memory));
    std::printf("%d block out\n", memory.out());
    memory.allow(1); // block and no more
    try {
      stars.push_back(3);
    } catch (const std::bad_alloc&) {
      std::printf("no memory for a fourth: still %zu\n", stars.size());
    }
  }
  std::printf("%d out\n", memory.out());
}
