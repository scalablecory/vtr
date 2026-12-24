// A village post office has three envelopes, and no more can be had.
#include "post.hpp"

#include <cstdio>

int main() {
  // guide: village
  static vtr::fixed_buffer_pool<200, 3> envelopes;
  std::deque<vtr::lease> mailbox;

  for (int letter = 1; letter <= 4; ++letter)
    std::printf("letter %d: %s\n", letter,
                write_letter(envelopes, mailbox, "Dear Anna,") ? "in the mailbox" : "no envelope");

  mailbox.pop_front(); // Anna reads one
  std::printf("again: %s\n",
              write_letter(envelopes, mailbox, "Dear Anna,") ? "in the mailbox" : "no envelope");
  std::printf("refused so far: %d\n", static_cast<int>(envelopes.stats().acquire_failures));
  // guide: end
}
