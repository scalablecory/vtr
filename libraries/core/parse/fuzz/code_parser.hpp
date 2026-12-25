// The format of code_kernel.hpp ("!abc" taken out of a text) as a parser with a `step`, for
// parse_step_test and parse_seam_fuzz. At the end of the input a '!' without the rest of a
// code is kept as any other byte, so this parser is never cut off.
#pragma once

#include "code_kernel.hpp"
#include <cstddef>
#include <span>
#include <vtr/parse/step.hpp>

namespace vtr::parse::testing {

class code_parser {
public:
  static constexpr std::size_t lookahead = 4;

  decision step(cursor& text, auto& keep) {
    if (const auto part = text.until(any_of<'!'>); !part.empty()) {
      keep(part);
      return decision::next;
    }
    if (!text.has(4) && !text.ended())
      return decision::need_more;
    if (text.has(4) && text[1] == 'a' && text[2] == 'b' && text[3] == 'c')
      text.skip(4);
    else
      keep(text.up_to(1));
    return decision::next;
  }
  bool finish(auto&) { return true; }
};

// code_parser over `buffers`, whose text goes on: what it keeps, and leaves undecided.
inline kept parse_codes(std::span<const std::span<const char>> buffers) {
  kept out;
  auto append = [&](std::span<const char> part) { out.text.append(part.data(), part.size()); };
  position at;
  if (run(code_parser{}, buffers, append, at) != status::need_more)
    return {"not need_more", 0};
  for (std::size_t i = at.buffer; i < buffers.size(); ++i)
    out.undecided += buffers[i].size();
  out.undecided -= at.offset;
  return out;
}

} // namespace vtr::parse::testing
