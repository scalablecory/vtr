// A small parser: text without the codes that color it on a terminal, such as ESC [ 3 1 m
// for red. A code has parameters of any length and ends with a byte from '@' to '~'.
#pragma once

#include <span>
#include <vtr/parse/kernel.hpp>

// guide: kernel
struct escape { // where text ends
  static constexpr bool vector = false;
  static constexpr bool test(unsigned char byte) { return byte == 0x1b; }
};
struct last_of_code { // where a code ends
  static constexpr bool vector = false;
  static constexpr bool test(unsigned char byte) { return byte >= '@' && byte <= '~'; }
};

class uncolor {
public:
  template <class It, class End, class Sink>
  vtr::parse::status run(It& pos, End end, Sink& sink) {
    using namespace vtr::parse;
    while (!yield_now(pos)) {
      if (in_code_) {
        pos = find<last_of_code>(pos, end);
        if (pos == end)
          return status::need_more;
        ++pos;
        in_code_ = false;
      }
      const It text = pos;
      pos = find<escape>(pos, end);
      if (distance(text, pos) != 0)
        sink(span_of(text, pos));
      if (!available(pos, end, 2)) // is it ESC and '['? One byte alone does not tell.
        return status::need_more;
      in_code_ = peek(pos, 1) == '[';
      ++pos; // another ESC than a code's is dropped
      if (in_code_)
        ++pos;
    }
    return status::yielded;
  }

private:
  bool in_code_ = false; // the code's end is still to come
};
// guide: end
