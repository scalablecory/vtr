// The text of a mail as SMTP carries it (RFC 5321 4.1.1.4 and 4.5.2): lines that end with CR
// LF, then a line of one dot. A dot that begins any other line is sent twice. The parser
// hands out the text without the doubled dots, a '\n' for each line end.
#pragma once

#include <cstddef>
#include <string_view>
#include <vtr/parse/step.hpp>

// guide: parser
using vtr::parse::any_of;
using vtr::parse::decision;

class mail_text {
public:
  static constexpr std::size_t lookahead = 3; // the most bytes that one decision looks at

  decision step(vtr::parse::cursor& text, auto& print) {
    if (at_line_start_ && text[0] == '.') {
      if (!text.has(2) || (text[1] == '\r' && !text.has(3)))
        return decision::need_more; // the end of the mail, or a line with a dot in front?
      const bool last = text[1] == '\r' && text[2] == '\n';
      text.skip(last ? 3 : 1);
      at_line_start_ = last;
      return last ? decision::done : decision::next;
    }
    at_line_start_ = false;
    if (const auto words = text.until(any_of<'\r', '\n'>); !words.empty()) {
      print(words);
      return decision::next;
    }
    if (text[0] == '\n')
      return decision::failed; // an LF alone
    if (!text.has(2))
      return decision::need_more;
    if (text[1] != '\n')
      return decision::failed; // a CR alone
    text.skip(2);
    print(std::string_view("\n"));
    at_line_start_ = true;
    return decision::next;
  }

  // The input ended here, inside a mail. May it?
  bool finish(auto&) { return false; } // no: only the dot ends a mail

private:
  bool at_line_start_ = true;
};
// guide: end
