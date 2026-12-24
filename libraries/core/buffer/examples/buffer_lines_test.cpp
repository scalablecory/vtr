// Tests a reader of lines: the text cut in two at each place, and more packets than it holds.
#include "line_reader.hpp"

#include <cstdio>

int main() {
  // guide: cuts
  const std::string_view text = "HELO tea.example\nQUIT\n";
  int right = 0;
  for (std::size_t cut = 0; cut <= text.size(); ++cut) {
    line_reader mail;
    mail.add(packet(text.substr(0, cut)));
    mail.add(packet(text.substr(cut)));
    right += mail.next() == "HELO tea.example" && mail.next() == "QUIT" && !mail.next();
  }
  std::printf("%d of %zu cuts read right, %d packets left over\n", right, text.size() + 1,
              packets_out);
  // guide: end

  // guide: full
  line_reader mail;
  int taken = 0;
  vtr::lease next = packet("no end in sight ");
  while (mail.add(std::move(next))) {
    ++taken;
    next = packet("no end in sight ");
  }
  std::printf("took %d packets, and the next is still here: %u bytes\n", taken, next.size());
  // guide: end
}
