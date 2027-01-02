// A village post office has three envelopes, and no more can be had.
#include "post.hpp"

#include <cstdio>

int main() {
  // guide: village
  static vtr::fixed_buffer_pool<200, 3> envelopes;
  std::deque<vtr::lease> mailbox;

  for (int letter = 1; letter <= 5; ++letter) {
    if (envelopes.available() == 0) {
      std::printf("no envelope left: Anna reads a letter\n");
      mailbox.pop_front();
    }
    write_letter(envelopes, mailbox, "Dear Anna,");
    std::printf("letter %d is in the mailbox\n", letter);
  }
  // guide: end
}
