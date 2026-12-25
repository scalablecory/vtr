// Reads three lines of guests. One of them is broken, and leaves nothing behind.
#include "guest_list.hpp"

#include <cstdio>
#include <vtr/arena/arena_from.hpp>
#include <vtr/gheap/linux.hpp>

using namespace vtr;

int main() {
  // guide: rewind
  gheap::general_heap heap;
  auto pages = alloc::pages_from(heap); // for as many arenas as you like
  alloc::arena texts(pages);
  alloc::arena list(pages); // of its own, so that no rewind of the texts takes it along
  alloc::arena_vector<std::string_view> guests(list);

  for (const char* line : {"Anna,Ben", "Chris,Dora,,Emil", "Finn"}) {
    const auto before = texts.mark();
    const std::size_t had = guests.size();
    if (!read_line(texts, guests, line)) {
      texts.rewind(before); // Chris and Dora were already in: out again
      guests.truncate(had);
      std::printf("not understood: %s\n", line);
    }
  }
  for (const std::string_view guest : guests)
    std::printf("%.*s\n", static_cast<int>(guest.size()), guest.data());
  // guide: end
}
