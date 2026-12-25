// Tests the guest list, and what it does when memory runs out at each of its allocations.
#include "guest_list.hpp"

#include <cstdio>
#include <vtr/arena/testing/memory.hpp>

using namespace vtr;

// guide: test
// Whether "Anna,Ben" is read when the memory has this many blocks and no more.
bool reads(alloc::testing::test_memory& memory, std::size_t blocks) {
  memory.max_live = blocks;
  alloc::arena notes(memory);
  alloc::arena_vector<std::string_view> guests(notes);
  return read_line(notes, guests, "Anna,Ben") && guests.size() == 2 && guests[0] == "Anna" &&
         guests[1] == "Ben";
}

int main() {
  alloc::testing::test_memory memory;
  int needed = 0;
  while (needed < 100 && !reads(memory, static_cast<std::size_t>(needed)))
    ++needed; // it said that there is no memory, and nothing else happened
  std::printf("read with %d blocks, refused with fewer; blocks left over: %d\n", needed,
              static_cast<int>(memory.live));
}
// guide: end
