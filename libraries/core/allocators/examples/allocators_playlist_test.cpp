// A test of the playlist: that it gives back what it takes.
#include "playlist.hpp"

#include <vector>
#include <vtr/allocators/std_adapter.hpp>
#include <vtr/allocators/testing/counting.hpp>

int main() {
  // guide: cases
  vtr::alloc::testing::counting<> memory;
  {
    playlist evening(memory);
    for (const char* title : {"Blue in Green", "So What", "Naima"})
      evening.add(title);
    std::printf("three songs: %zu blocks out\n", memory.out());
  }
  std::printf("the playlist is gone: %zu out\n", memory.out());
  // guide: end

  // guide: container
  using counting = vtr::alloc::testing::counting<>;
  using counted = vtr::alloc::std_allocator<int, vtr::alloc::allocator_ref<counting>>;
  counting another;
  std::vector<int, counted> stars({5, 4, 5}, counted(another));
  stars.reserve(10); // a larger block, and the old one goes back
  std::printf("the stars: %zu bytes out\n", another.bytes_out());
  // guide: end
}
