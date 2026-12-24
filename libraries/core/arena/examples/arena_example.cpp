// Name badges for two parties. All that one party needed goes back in one go.
#include <cstdio>
#include <string_view>
#include <vtr/arena/arena.hpp>

using namespace vtr;

struct badge {
  std::string_view name;
  int table;
};

void print_badges(alloc::arena& party, int guests) {
  const auto badges = party.make_array<badge>(static_cast<std::size_t>(guests));
  if (badges.data() == nullptr)
    return; // the computer has no more memory
  for (int i = 0; i < guests; ++i) {
    char text[20]; // used again for each guest, so the arena keeps a copy
    const int length = std::snprintf(text, sizeof text, "guest %d", i + 1);
    const auto name = party.copy({text, static_cast<std::size_t>(length)});
    if (!name)
      return; // here too
    badges[static_cast<std::size_t>(i)] = {*name, 1 + i % 2};
  }
  for (const badge& b : badges)
    std::printf("[%.*s, table %d] ", static_cast<int>(b.name.size()), b.name.data(), b.table);
  std::printf("%d bytes\n", static_cast<int>(party.used()));
}

int main() {
  alloc::arena_memory memory; // one for the program
  for (const int guests : {3, 2}) {
    alloc::arena party(memory);
    print_badges(party, guests);
  } // badges and names go back here
}
