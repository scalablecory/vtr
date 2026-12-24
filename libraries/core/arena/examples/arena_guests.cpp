// Reads three lines of guests. One of them is broken, and leaves nothing behind.
#include "guest_list.hpp"

#include <cstdio>

using namespace vtr;

int main() {
  alloc::arena_memory memory;
  // guide: rewind
  alloc::arena notes(memory);
  const guest* last = nullptr;
  for (const char* line : {"Anna,Ben", "Chris,Dora,,Emil", "Finn"}) {
    const auto before = notes.mark();
    const guest* longer = read_line(notes, line, last);
    if (longer == nullptr) {
      notes.rewind(before); // Chris and Dora were already in: out again
      std::printf("not understood: %s\n", line);
      continue;
    }
    last = longer;
  }
  for (const guest* g = last; g != nullptr; g = g->before)
    std::printf("%.*s\n", static_cast<int>(g->name.size()), g->name.data());
  // guide: end
}
