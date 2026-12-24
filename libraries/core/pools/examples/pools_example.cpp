// A post office lends an envelope for each letter, and gets it back when the letter is read.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <string_view>
#include <utility>
#include <vtr/pools/paged_buffer_pool.hpp>

int main() {
  vtr::paged_buffer_pool<> envelopes(200); // each holds up to 200 bytes
  std::deque<vtr::lease> mailbox;

  for (const std::string_view text : {"Dear Anna,", "Dear Ben,", "Dear Chris,"}) {
    vtr::lease letter = envelopes.try_acquire();
    if (!letter)
      return 1; // the computer has no more memory
    const auto length = static_cast<std::uint32_t>(text.size());
    std::memcpy(letter.append(length).data(), text.data(), length);
    mailbox.push_back(std::move(letter));
  }

  while (!mailbox.empty()) {
    const auto text = mailbox.front().bytes();
    std::printf("%d in use: %.*s\n", static_cast<int>(envelopes.count() - envelopes.available()),
                static_cast<int>(text.size()), reinterpret_cast<const char*>(text.data()));
    mailbox.pop_front(); // the envelope goes back
  }
}
