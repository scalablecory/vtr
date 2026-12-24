// A mail server reads commands, one to a line. The network cuts them wherever it likes.
#include "line_reader.hpp"

#include <cstdio>

int main() {
  // guide: use
  line_reader mail;
  for (const char* text : {"HELO tea.exa", "mple\nMAIL FROM:<anna@tea.example>\nRC",
                           "PT TO:<ben@tea.example>", "\n"}) {
    vtr::lease arrived = packet(text);
    if (!mail.add(arrived))
      break; // a line of more than eight packets: no mail command is that long
    while (const auto line = mail.next())
      std::printf("%s\n", line->c_str());
    std::printf("  (%d packets held)\n", packets_out);
  }
  // guide: end
}
