// What happens to a name that somebody still reads when its arena has gone.
#include <cstdio>
#include <string_view>
#include <vtr/arena/arena.hpp>

using namespace vtr;

int main() {
  // guide: late
  alloc::arena_memory memory;
  std::string_view winner;
  {
    alloc::arena first_party(memory);
    winner = first_party.copy("Anna").value_or("");
  } // the name goes back here
  alloc::arena second_party(memory);
  (void)second_party.copy("Otto");
  std::printf("the winner is %.*s\n", static_cast<int>(winner.size()), winner.data());
  // guide: end
}
