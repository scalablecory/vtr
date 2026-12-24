// A kernel that looks four bytes ahead, for parse_cuts_test and parse_seam_fuzz: it takes
// "!abc" out of a text and keeps everything else, a '!' without the rest of the code
// included. A '!' that does not begin a code moves it by one byte, so the seam iterator can
// stand in front of the seam still when a decision is made: a lookahead of two never does
// that. without_codes() is the same rule over a whole text, for the comparison.
#pragma once

#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vtr/parse/seam.hpp>

namespace vtr::parse::testing {

struct bang_byte {
  static constexpr bool vector = false;
  static constexpr bool test(unsigned char byte) noexcept { return byte == '!'; }
};

struct code_kernel {
  std::size_t seam_runs = 0; // runs over the seam iterator

  template <class It, class End, class Sink>
  status run(It& pos, End end, Sink& sink) {
    if constexpr (!std::is_same_v<It, const char*>)
      ++seam_runs;
    while (!yield_now(pos)) {
      const It text = pos;
      pos = find<bang_byte>(pos, end);
      if (distance(text, pos) != 0)
        sink(span_of(text, pos));
      if (!available(pos, end, 4))
        return status::need_more;
      const bool code = peek(pos, 1) == 'a' && peek(pos, 2) == 'b' && peek(pos, 3) == 'c';
      const It mark = pos;
      ++pos;
      if (code) {
        ++pos;
        ++pos;
        ++pos;
      } else {
        sink(span_of(mark, pos));
      }
    }
    return status::yielded;
  }
};

// What code_kernel keeps of `text`, and what it leaves undecided at the end.
struct kept {
  std::string text;
  std::size_t undecided = 0;
  bool operator==(const kept&) const = default;
};

// The rule without a kernel.
inline kept without_codes(std::string_view text) {
  kept out;
  while (!text.empty()) {
    if (text[0] == '!' && text.size() < 4)
      break;
    if (text.starts_with("!abc")) {
      text.remove_prefix(4);
    } else {
      out.text += text[0];
      text.remove_prefix(1);
    }
  }
  out.undecided = text.size();
  return out;
}

// code_kernel over `buffers`.
inline kept run_codes(std::span<const std::span<const char>> buffers) {
  kept out;
  auto append = [&](std::span<const char> piece) { out.text.append(piece.data(), piece.size()); };
  code_kernel kernel;
  position at;
  if (run_segments(kernel, buffers, append, at) != status::need_more)
    return {"not need_more", 0};
  for (std::size_t i = at.buffer; i < buffers.size(); ++i)
    out.undecided += buffers[i].size();
  out.undecided -= at.offset;
  return out;
}

} // namespace vtr::parse::testing
