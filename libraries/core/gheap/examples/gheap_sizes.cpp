// What a block takes: the bytes asked for and the bytes of the block that the heap gives.
#include <cstddef>
#include <cstdio>
#include <vtr/gheap/linux.hpp>

using heap = vtr::gheap::general_heap;

int main() {
  // guide: sizes
  std::puts("  asked for   the block   aligned to 16 only");
  for (const std::size_t bytes : {20, 100, 260, 1000, 5000, 40'000, 300'000, 3'000'000}) {
    void* const block = heap::allocate(bytes); // aligned for its size, to 64 bytes at most
    void* const plain = heap::allocate(bytes, 16);
    if (block == nullptr || plain == nullptr)
      return 1;
    std::printf("%11zu %11zu %11zu\n", bytes, heap::usable_size(block), heap::usable_size(plain));
    heap::deallocate(block);
    heap::deallocate(plain);
  }
  // guide: end
}
