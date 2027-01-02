// Tests the guest list, and that a line which turns out to be broken keeps no memory.
#include "guest_list.hpp"

#include <cstdio>
#include <vtr/arena/testing/memory.hpp>

using namespace vtr;

// guide: test
int main() {
  alloc::testing::test_memory memory;
  {
    alloc::arena texts(memory);
    alloc::arena list(memory);
    alloc::arena_vector<std::string_view> guests(list);
    const bool read = read_line(texts, guests, "Anna,Ben");
    std::printf("read: %s, %zu guests, %zu pieces\n", read ? "yes" : "no", guests.size(),
                memory.live);

    const auto before = texts.mark();
    const bool broken = !read_line(texts, guests, "Chris,Dora,,Emil");
    texts.rewind(before);
    std::printf("refused: %s, %zu pieces\n", broken ? "yes" : "no", memory.live);
  }
  std::printf("at the end: %zu pieces\n", memory.live);
}
// guide: end
