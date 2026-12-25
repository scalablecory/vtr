// What a line_reader has to answer, read letter by letter from a text that was never cut: the
// reference of the unit test and of the fuzz target.
#pragma once

#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/buffer/line_reader.hpp>

namespace vtr::testing {

struct one_line {
  std::string text;
  bool bare_line_feed = false;
  bool operator==(const one_line&) const = default;
};
struct lines_read {
  std::vector<one_line> lines;
  std::string unfinished;
  bool too_long = false;
  bool operator==(const lines_read&) const = default;
};

inline lines_read reference_lines(std::string_view text, std::size_t limit) {
  lines_read read;
  for (const char letter : text) {
    if (letter != '\n') {
      if (read.unfinished.size() == limit) {
        read.unfinished.clear();
        read.too_long = true;
        return read;
      }
      read.unfinished += letter;
      continue;
    }
    const bool with_return = read.unfinished.ends_with('\r');
    if (with_return)
      read.unfinished.pop_back();
    read.lines.push_back({.text = read.unfinished, .bare_line_feed = !with_return});
    read.unfinished.clear();
  }
  return read;
}

// Gives `packet` to `reader` in memory that goes when it has been read, as a buffer's does.
inline void feed(line_reader& reader, std::string_view packet, lines_read& into) {
  const std::vector<char> gone_soon(packet.begin(), packet.end());
  auto rest = std::as_bytes(std::span(gone_soon));
  while (const auto line = reader.next(rest))
    into.lines.push_back({.text = std::string(*line), .bare_line_feed = reader.bare_line_feed()});
}

// What the reader says at the end of the input.
inline void finish(const line_reader& reader, lines_read& into) {
  into.too_long = reader.too_long();
  into.unfinished = reader.unfinished();
}

} // namespace vtr::testing
