// Reads three lines of guests. One of them is broken, and leaves nothing behind.
#include "guest_list.hpp"

#include <cstdio>

using namespace vtr;

int main() {
  alloc::arena_memory memory;
  // guide: rewind
  alloc::arena notes(memory);
  const guest* list = nullptr;
  for (const char* line : {"Anna,Ben", "Chris,Dora,,Emil", "Finn"}) {
    const auto before = notes.mark();
    if (!read_line(notes, line, list)) {
      notes.rewind(before); // Chris and Dora were already in the arena: out again
      std::printf("not understood: %s\n", line);
    }
  }
  for (const guest* g = list; g != nullptr; g = g->before)
    std::printf("%.*s\n", static_cast<int>(g->name.size()), g->name.data());
  // guide: end
}
