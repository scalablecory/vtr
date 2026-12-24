// Tests the letters: what is written, what is refused, and that every envelope comes back.
#include "post.hpp"

#include <cstdio>
#include <string>

// guide: test
int main() {
  static vtr::fixed_buffer_pool<10, 1> envelopes;
  std::deque<vtr::lease> mailbox;

  const bool too_long = write_letter(envelopes, mailbox, "Dear Anna, "); // 11 bytes
  const bool first = write_letter(envelopes, mailbox, "Dear Anna,");
  const bool second = write_letter(envelopes, mailbox, "Dear Ben,");
  const auto bytes = mailbox.front().bytes();
  const std::string text(reinterpret_cast<const char*>(bytes.data()), bytes.size());

  std::printf("too long: %s, first: %s, second: %s\n", too_long ? "taken" : "refused",
              first ? "taken" : "refused", second ? "taken" : "refused");
  mailbox.clear();
  std::printf("the text is right: %s, all envelopes are back: %s\n",
              text == "Dear Anna," ? "yes" : "no",
              envelopes.available() == envelopes.count() ? "yes" : "no");
}
// guide: end
