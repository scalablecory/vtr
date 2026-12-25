// A chat server reads lines from people it does not know. The network cuts them wherever it
// likes, and somebody sends a line that never ends.
#include <cstdio>
#include <initializer_list>
#include <span>
#include <string_view>
#include <vtr/buffer/line_reader.hpp>

// guide: client
struct client {
  vtr::static_storage<64> room; // nobody may send a longer line
  vtr::line_reader lines{room.borrow()};

  // Whether to go on listening.
  bool hear(std::string_view packet) {
    auto rest = std::as_bytes(std::span(packet));
    while (const auto said = lines.next(rest))
      std::printf("\"%.*s\"\n", static_cast<int>(said->size()), said->data());
    return !lines.too_long();
  }
};
// guide: end

int main() {
  // guide: use
  client anna;
  for (const auto packet : {"hello\r\nis lun", "ch at", " 12?\r", "\nbye\r\n"})
    anna.hear(packet);

  client somebody;
  for (const auto packet : {"hi\r\n", "I have so much to tell you, and I will not press Enter",
                            ", ever, ever", ", and"})
    if (!somebody.hear(packet)) {
      std::puts("too long: hung up");
      break;
    }
  // guide: end
}
