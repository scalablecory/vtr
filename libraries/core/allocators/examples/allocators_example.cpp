// A drum machine on a small board. Sounds in the board's 32 KiB of fast memory play without
// a hitch, so each goes there while there is room, and to ordinary memory after that.
#include <cstddef>
#include <cstdio>
#include <vector>
#include <vtr/allocators/heap.hpp>
#include <vtr/allocators/std_adapter.hpp>

// guide: memory
alignas(16) std::byte fast_memory[32 * 1024]; // on the board, placed there by the linker
vtr::alloc::free_list_heap fast_heap(fast_memory);

bool is_fast(const void* p) { return p >= fast_memory && p < fast_memory + sizeof fast_memory; }

struct fast_first {
  static void* allocate(std::size_t bytes, std::size_t align) noexcept {
    if (align <= 16)
      if (void* block = fast_heap.allocate(bytes, 16))
        return block;
    return vtr::alloc::default_pool::allocate(bytes, align);
  }
  static void deallocate(void* block, std::size_t bytes, std::size_t align) noexcept {
    if (is_fast(block))
      fast_heap.deallocate(block);
    else
      vtr::alloc::default_pool::deallocate(block, bytes, align);
  }
};

using sound = std::vector<float, vtr::alloc::std_allocator<float, fast_first>>;
// guide: end

void show(const char* name, const sound& s) {
  std::printf("%-6s %5zu samples, %s\n", name, s.size(), is_fast(s.data()) ? "fast" : "ordinary");
}

int main() {
  // guide: sounds
  sound kick(4'000), snare(3'000), cymbal(6'000);
  show("kick", kick);
  show("snare", snare);
  show("cymbal", cymbal);

  kick = sound(); // no longer played
  const sound hat(2'000);
  show("hat", hat);

  const auto room = fast_heap.stats();
  std::printf("%zu of %zu bytes of fast memory in use\n", room.used, room.capacity);
  // guide: end
}
