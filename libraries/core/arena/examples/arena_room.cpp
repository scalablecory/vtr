// An arena that starts on the stack, and takes from the memory only when that is full.
#include <array>
#include <cstddef>
#include <cstdio>
#include <vtr/arena/arena.hpp>

using namespace vtr;

int main() {
  // guide: room
  alloc::arena_memory memory;
  alignas(16) std::array<std::byte, 1024> table; // on the stack
  alloc::arena desk(table, &memory);

  for (int letter = 1; letter <= 3; ++letter) {
    if (desk.allocate(400) == nullptr)
      return 1; // the computer has no more memory
    std::printf("%d bytes used of %d\n", static_cast<int>(desk.used()),
                static_cast<int>(desk.held()));
  }
  // guide: end
}
