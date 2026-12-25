// A piece larger than the pool's buffers comes from the heap, and goes back there.
#include <cstdio>
#include <vtr/arena/arena_from.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

using namespace vtr;

// guide: large
// The default heap, but it tells what it does.
struct loud_heap {
  static void* allocate(std::size_t bytes, std::size_t align) noexcept {
    std::printf("the heap gives %zu bytes\n", bytes);
    return alloc::default_pool::allocate(bytes, align);
  }
  static void deallocate(void* block, std::size_t bytes, std::size_t align) noexcept {
    std::printf("the heap has %zu bytes back\n", bytes);
    alloc::default_pool::deallocate(block, bytes, align);
  }
};

int main() {
  paged_buffer_pool<> buffers(2048);
  {
    auto notes = alloc::arena_from(buffers, loud_heap{});
    for (const std::size_t bytes : {1000, 100'000, 500}) {
      if (notes.allocate(bytes) == nullptr)
        return 1; // the computer has no more memory
      std::printf("%zu bytes taken, buffers in use: %u\n", bytes, buffers.in_use());
    }
  } // everything goes back, each block to where it came from
  std::printf("buffers in use: %u\n", buffers.in_use());
}
// guide: end
