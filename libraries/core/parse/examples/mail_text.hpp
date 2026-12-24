// A small parser: the text of a mail, as SMTP sends it after DATA (RFC 5321 4.1.1.4, 4.5.2).
// Each line ends with CR LF. A line with nothing but a dot ends the mail, so the sender puts
// a second dot before each line that begins with one.
#pragma once

#include <span>
#include <string_view>
#include <vtr/parse/kernel.hpp>

// guide: kernel
struct line_end { // where text ends
  static constexpr bool vector = false;
  static constexpr bool test(unsigned char byte) { return byte == '\r' || byte == '\n'; }
};

class mail_text {
public:
  template <class It, class End, class Sink>
  vtr::parse::status run(It& pos, End end, Sink& sink) {
    using namespace vtr::parse;
    while (!yield_now(pos)) {
      if (at_line_start_) {
        if (pos == end)
          return status::need_more;
        if (*pos == '.') {
          if (!available(pos, end, 3)) // the end of the mail, or only of a dot?
            return status::need_more;
          const bool last = peek(pos, 1) == '\r' && peek(pos, 2) == '\n';
          ++pos; // this dot is not part of the text
          if (last) {
            ++pos, ++pos;
            return status::done;
          }
        }
        at_line_start_ = false;
        continue;
      }
      const It text = pos;
      pos = find<line_end>(pos, end);
      if (distance(text, pos) != 0)
        sink(span_of(text, pos));
      if (!available(pos, end, 2))
        return status::need_more;
      if (peek(pos, 0) != '\r' || peek(pos, 1) != '\n')
        return status::failed; // a CR or an LF alone
      ++pos, ++pos;
      sink(std::string_view("\n"));
      at_line_start_ = true;
    }
    return status::yielded;
  }

private:
  bool at_line_start_ = true;
};
// guide: end
