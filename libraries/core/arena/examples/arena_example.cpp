// A cafe's server: what it works out for one order goes into an arena, and the arena takes
// its pages from the pool that the server's packets come from.
#include <algorithm>
#include <cstdio>
#include <string_view>
#include <vtr/arena/arena_from.hpp>
#include <vtr/arena/arena_vector.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

using namespace vtr;

// Answers an order such as "tea,cake,juice".
void answer(buffer_pool& buffers, std::string_view order) {
  auto notes = alloc::arena_from(buffers, alloc::then_heap);
  alloc::arena_vector<std::string_view> dishes(notes);
  for (;;) {
    const std::size_t end = order.find(',');
    dishes.push_back(order.substr(0, end));
    if (end == order.npos)
      break;
    order.remove_prefix(end + 1);
  }
  std::ranges::sort(dishes);

  std::printf("%d:", static_cast<int>(dishes.size()));
  for (const std::string_view dish : dishes)
    std::printf(" %.*s", static_cast<int>(dish.size()), dish.data());
  std::printf(" (buffers in use: %d)\n", static_cast<int>(buffers.in_use()));
} // the list goes, and its buffer is back in the pool

int main() {
  paged_buffer_pool<> buffers(2048); // the server's: a buffer holds a packet, or notes
  for (const char* order : {"tea,cake,juice", "coffee,apple pie"})
    answer(buffers, order);
  std::printf("buffers in use: %d\n", static_cast<int>(buffers.in_use()));
}
