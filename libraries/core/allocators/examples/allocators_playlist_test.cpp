// A test of the playlist: that it gives back what it takes, and what it does when there is
// no more.
#include "playlist.hpp"

#include <vector>
#include <vtr/allocators/std_adapter.hpp>

// guide: counting
// The pool, with a count of the blocks that are out, and an end to them if a test wants one.
struct counting_memory {
  int out = 0, most = 1'000'000;

  void* allocate(std::size_t bytes, std::size_t align) noexcept {
    if (out == most)
      return nullptr;
    void* block = vtr::alloc::default_pool::allocate(bytes, align);
    out += block != nullptr;
    return block;
  }
  void deallocate(void* block, std::size_t bytes, std::size_t align) noexcept {
    --out;
    vtr::alloc::default_pool::deallocate(block, bytes, align);
  }
};
// guide: end

int main() {
  // guide: cases
  counting_memory memory;
  {
    playlist evening(memory);
    for (const char* title : {"Blue in Green", "So What", "Naima"})
      evening.add(title);
    std::printf("three songs: %d blocks out\n", memory.out);
  }
  std::printf("the playlist is gone: %d out\n", memory.out);

  memory.most = 2;
  playlist small(memory);
  for (const char* title : {"Blue in Green", "So What", "Naima"})
    std::printf("%s: %s\n", title, small.add(title) ? "added" : "no memory");
  small.show();
  // guide: end

  // guide: container
  counting_memory another;
  using counted = vtr::alloc::std_allocator<int, vtr::alloc::allocator_ref<counting_memory>>;
  const std::vector<int, counted> stars({5, 4, 5}, counted(another));
  std::printf("a vector of %zu: %d out\n", stars.size(), another.out);
  // guide: end
}
