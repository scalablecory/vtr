// What happens to a name that somebody still reads when its arena has gone.
#include <cstdio>
#include <string_view>
#include <vtr/arena/arena_from.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

using namespace vtr;

int main() {
  // guide: late
  paged_buffer_pool<> buffers(2048);
  std::string_view winner;
  {
    auto first_party = alloc::arena_from(buffers, alloc::then_heap);
    if (const auto name = first_party.copy("Anna"))
      winner = *name;
  } // the name goes back here, and the next party gets the same buffer
  auto second_party = alloc::arena_from(buffers, alloc::then_heap);
  if (!second_party.copy("Otto"))
    return 1;
  std::printf("the winner is %.*s\n", static_cast<int>(winner.size()), winner.data());
  // guide: end
}
