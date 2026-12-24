// Tests the guest list, and what it does when each of its allocations in turn is refused.
#include "guest_list.hpp"

#include <cstdio>
#include <vtr/arena/testing/memory.hpp>

using namespace vtr;

// guide: test
// Whether "Anna,Ben" is read when the allocation with this number fails. 0: none fails.
bool reads(alloc::testing::test_memory& memory, std::size_t fails) {
  memory.takes = 0;
  memory.fail_at = fails;
  alloc::arena notes(memory);
  const guest* last = read_line(notes, "Anna,Ben", nullptr);
  return last != nullptr && last->name == "Ben" && last->before->name == "Anna";
}

int main() {
  alloc::testing::test_memory memory;
  const bool right = reads(memory, 0);
  const std::size_t allocations = memory.takes;

  int refused = 0;
  for (std::size_t fails = 1; fails <= allocations; ++fails)
    refused += reads(memory, fails) ? 0 : 1;
  std::printf("read: %s; without memory, %d of %d said so; blocks left over: %d\n",
              right ? "yes" : "no", refused, static_cast<int>(allocations),
              static_cast<int>(memory.live));
}
// guide: end
