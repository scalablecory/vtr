// An envelope that comes back is not empty: what is in it depends on the build.
#include "post.hpp"

#include <algorithm>
#include <cstdio>

int main() {
  // guide: used
  static vtr::fixed_buffer_pool<200, 1> envelopes;
  std::deque<vtr::lease> mailbox;
  write_letter(envelopes, mailbox, "I love you, but do not tell anybody.");
  mailbox.clear(); // read, and the envelope is back

  vtr::lease next = envelopes.try_acquire();
  const auto room = next.append(36); // room for 36 bytes, and nothing written yet
  const bool empty = std::ranges::all_of(room, [](std::byte b) { return b == std::byte{0}; });
  std::printf("the envelope is empty: %s\n", empty ? "yes" : "no");
  // guide: end
}
