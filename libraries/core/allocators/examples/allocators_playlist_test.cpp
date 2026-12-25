// A test of the playlist: that it gives back what it takes, and what it does when there is
// no more.
#include "playlist.hpp"

#include <new>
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

  memory.allow(2);
  playlist small(memory);
  for (const char* title : {"Blue in Green", "So What", "Naima"})
    std::printf("%s: %s\n", title, small.add(title) ? "added" : "no memory");
  small.show();
  // guide: end

  // guide: container
  using counting = vtr::alloc::testing::counting<>;
  using counted = vtr::alloc::std_allocator<int, vtr::alloc::allocator_ref<counting>>;
  counting another;
  std::vector<int, counted> stars({5, 4, 5}, counted(another));
  another.allow(1);
  try {
    stars.push_back(3); // needs a larger block beside the old one
  } catch (const std::bad_alloc&) {
    std::printf("no memory for a fourth: still %zu stars\n", stars.size());
  }
  // guide: end
}
