// A small kernel (kernel.hpp) for this library's tests, example and benchmark: lines ended
// by CR LF, lookahead 2, a CR not followed by LF is content. It counts its runs over each
// kind of iterator and the bytes the seam iterator decided, so a test can see that the slow
// iterator ran only across seams.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <type_traits>
#include <vtr/parse/kernel.hpp>

namespace vtr::parse::testing {

// The byte class the line kernel scans for: CR.
struct cr_byte {
  static constexpr bool vector = false;
  static constexpr bool test(unsigned char byte) noexcept { return byte == '\r'; }
};

// Lines ended by CR LF, handed to a sink with `piece(span)` and `line_end()`; done after
// `limit` lines.
struct line_kernel {
  std::size_t limit = SIZE_MAX;
  std::size_t lines = 0;                                       // lines ended so far
  std::size_t pointer_runs = 0, seam_runs = 0, seam_bytes = 0; // runs per iterator kind

  template <class It, class End, class Sink>
  status run(It& pos, End end, Sink& sink) {
    constexpr bool seam = !std::is_same_v<It, const char*>;
    ++(seam ? seam_runs : pointer_runs);
    const It base = pos;
    const auto leave = [&](status s) {
      if (seam)
        seam_bytes += distance(base, pos);
      return s;
    };
    for (;;) {
      if (yield_now(pos))
        return leave(status::yielded);
      const It start = pos;
      pos = find<cr_byte>(pos, end);
      if (distance(start, pos) != 0)
        sink.piece(span_of(start, pos));
      if (pos == end || !available(pos, end, 2))
        return leave(status::need_more);
      if (peek(pos, 1) == '\n') {
        ++pos;
        ++pos;
        sink.line_end();
        if (++lines == limit)
          return leave(status::done);
      } else {
        const It cr = pos;
        ++pos;
        sink.piece(span_of(cr, pos));
      }
    }
  }
};

// A sink for line_kernel that counts what it is handed and keeps nothing.
struct line_counter {
  std::size_t bytes = 0, pieces = 0, lines = 0;
  void piece(std::span<const char> part) noexcept {
    bytes += part.size();
    ++pieces;
  }
  void line_end() noexcept { ++lines; }
};

} // namespace vtr::parse::testing
