// Tests a reader of lines: packets of every size, empty ones, and a line without an end.
#include "line_reader.hpp"

#include <algorithm>
#include <cstdio>

// guide: cuts
// Whether two commands come out whole when they arrive in packets of this many bytes.
bool reads_packets_of(std::size_t bytes) {
  const std::string_view text = "HELO tea.example\nQUIT\n";
  line_reader mail;
  std::string lines;
  for (std::size_t from = 0; from < text.size(); from += bytes) {
    vtr::lease arrived = packet(text.substr(from, bytes));
    vtr::lease nothing = packet(""); // these come too
    if (!mail.add(arrived) || !mail.add(nothing))
      return false;
    while (const auto line = mail.next())
      lines += *line + "|";
  }
  return lines == "HELO tea.example|QUIT|";
}
// guide: end

int main() {
  // guide: run
  int right = 0;
  for (std::size_t bytes = 1; bytes <= 22; ++bytes) // one letter at a time, up to all at once
    right += reads_packets_of(bytes);
  std::printf("%d of 22 right, %d packets left over\n", right, packets_out);

  line_reader mail;
  vtr::lease next = packet("no end in sight ");
  int taken = 0;
  int most = 0;
  while (mail.add(next)) {
    ++taken;
    most = std::max(most, packets_out);
    next = packet("no end in sight ");
  }
  std::printf("took %d packets, held %d at most, and the next is still mine: %u bytes\n", taken,
              most, next.size());
  // guide: end
}
