// A radio keeps the last minutes of sound in a large region. When it pauses, Linux gets the
// memory back, and the addresses stay.
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <unistd.h>
#include <vtr/allocators_hosted/mmap_provider.hpp>

// How much of the process is in memory now, in bytes.
long resident() {
  std::ifstream file("/proc/self/statm");
  long all = 0, pages = 0;
  file >> all >> pages;
  return pages * ::sysconf(_SC_PAGESIZE);
}

int main() {
  constexpr std::size_t bytes = 64 << 20;
  vtr::alloc::mmap_provider from_linux;
  const std::size_t page = std::max(from_linux.page_size(),
                                    from_linux.page_sizes().largest_up_to(2 << 20)); // the largest
  const auto sound = from_linux.allocate_huge(bytes, page, page);
  if (!sound) {
    std::puts("Linux has no room for us");
    return 1;
  }
  const long before = resident();
  std::memset(sound->memory.data(), 1, bytes);
  std::printf("playing: %ld MiB in memory\n", (resident() - before) >> 20);

  if (!from_linux.decommit(sound->memory))
    std::puts("Linux does not take it back");
  std::printf("paused:  %ld MiB in memory\n", (resident() - before) / (1 << 20));
  std::printf("and the first byte is %d\n", static_cast<int>(sound->memory[0]));

  from_linux.deallocate(sound->memory, page);
  std::printf("%zu bytes are still ours\n", from_linux.mapped_bytes());
}
