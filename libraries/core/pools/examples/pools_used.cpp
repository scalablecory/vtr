// An envelope that comes back still holds the last letter.
#include "post.hpp"

#include <cstdio>

int main() {
  // guide: used
  static vtr::fixed_buffer_pool<200, 1> envelopes;
  std::deque<vtr::lease> mailbox;
  write_letter(envelopes, mailbox, "I love you, but do not tell anybody.");
  mailbox.clear(); // read, and the envelope is back

  vtr::lease next = envelopes.try_acquire();
  const auto text = next.append(36); // room for 36 bytes, and nothing written yet
  std::printf("the end of it: %.*s\n", 12, reinterpret_cast<const char*>(text.data() + 24));
  // guide: end
}
