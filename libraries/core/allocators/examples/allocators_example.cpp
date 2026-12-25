// A drum machine on a small board: each sound goes to the fast memory while there is room.
#include <cstdio>
#include <vector>
#include <vtr/allocators/first_of.hpp>
#include <vtr/allocators/heap.hpp>
#include <vtr/allocators/std_adapter.hpp>

namespace alloc = vtr::alloc;

std::byte fast_memory[32 * 1024]; // on the board, placed there by the linker
alloc::free_list_heap fast_heap(fast_memory);

using fast_first = alloc::first_of<alloc::global<fast_heap>, alloc::default_pool>;
using sound = std::vector<float, alloc::std_allocator<float, fast_first>>;

int main() {
  const sound kick(4'000), snare(3'000), cymbal(6'000);
  for (const sound* s : {&kick, &snare, &cymbal})
    std::printf("%zu samples: %s\n", s->size(), fast_heap.owns(s->data()) ? "fast" : "ordinary");
}
