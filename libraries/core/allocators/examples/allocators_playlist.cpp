// Two playlists, from the pool and from one block of memory of the program's own.
#include "playlist.hpp"

#include <memory_resource>
#include <vtr/allocators/std_adapter.hpp>

int main() {
  // guide: use
  vtr::alloc::default_pool pool;
  playlist evening(pool);
  evening.add("Blue in Green");
  evening.add("Naima");
  std::puts("from the pool:");
  evening.show();

  std::byte room[1024];
  std::pmr::monotonic_buffer_resource buffer(room, sizeof room);
  vtr::alloc::from_pmr on_the_stack(&buffer);
  playlist encore(on_the_stack);
  encore.add("So What");
  std::puts("on the stack:");
  encore.show();
  // guide: end
}
