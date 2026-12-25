// A parser that decides one thing at a time, for a text that comes in pieces:
//
//   class greeting { // "hi" and "ho", as often as they come
//   public:
//     static constexpr std::size_t lookahead = 2; // the most bytes that one decision looks at
//
//     decision step(vtr::parse::cursor& text, auto& print) {
//       if (!text.has(2))
//         return decision::need_more;
//       if (text[0] != 'h' || (text[1] != 'i' && text[1] != 'o'))
//         return decision::failed;
//       print(text[1]);
//       text.skip(2);
//       return decision::next;
//     }
//     bool finish(auto&) { return true; } // the text may end between two of them
//   };
//
//   const auto s = vtr::parse::run(greeting{}, "hihohi", print);
//
// `step` is called while there is a byte. It looks at the bytes, takes some of them once
// (`skip`, `until` or `up_to`), and returns. What it must remember from one call to the next
// is in members. Where a decision needs bytes of two pieces, run() puts at most `lookahead`
// of them side by side for the call, so `step` never sees the cut. A part that `until` or
// `up_to` gives always lies in one of the caller's pieces: where a piece ends, the part ends,
// and the next call gives the rest.
//
// A parser's mistakes, which no input can cause in a parser without them, are panics that
// name the rule: the comments of cursor and decision say which. One mistake is not found
// here: a `step` that returns need_more is called again for the same bytes, so it must not
// have counted or handed out anything. testing/check_parser.hpp finds that.
//
// kernel.hpp has the other way to write a parser: one `run` over an iterator, which does its
// own bookkeeping.
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vtr/core/panic.hpp>
#include <vtr/parse/kernel.hpp>
#include <vtr/parse/kinds.hpp>
#include <vtr/parse/position.hpp>

namespace vtr::parse {

// What a parser's `step` says.
enum class decision : std::uint8_t {
  next,      // decided; go on. After 64 of these in a row that take nothing: a panic
  need_more, // `has` said no, and nothing was taken (else a panic): call again with more bytes
  done,      // the message ends here, behind the bytes just taken
  failed,    // the text is wrong; the parser says why in a member
};

// Whether bytes may come after the last piece that run() was given.
enum class input : std::uint8_t { goes_on, ends };

namespace detail {
struct stepper;
// A parser broke a rule. One place for all of them, so that a check costs a call and a text.
[[noreturn, gnu::cold, gnu::noinline]] inline void broken(const char* rule) noexcept {
  panic(rule);
}
} // namespace detail

// The next bytes of the text, as one call of `step` sees them. There is always at least one.
class cursor {
public:
  cursor(const cursor&) = delete;
  cursor& operator=(const cursor&) = delete;

  // Whether there are `count` bytes to look at. If not, return need_more, unless ended().
  // Panics for a count over the parser's `lookahead`.
  [[nodiscard]] bool has(std::size_t count) noexcept {
    if (taken_ != 0)
      detail::broken("parse: a step looks at nothing after it took bytes");
    if (count > lookahead_)
      detail::broken("parse: has(n) with n over the parser's lookahead");
    if (count > static_cast<std::size_t>(end_ - at_)) {
      short_ = true;
      return false;
    }
    if (count > seen_)
      seen_ = count;
    return true;
  }

  // Byte `index`. [0] is always there; panics for one that `has` was not asked for.
  [[nodiscard]] char operator[](std::size_t index) const noexcept {
    if (taken_ != 0)
      detail::broken("parse: a step looks at nothing after it took bytes");
    if (index >= seen_)
      detail::broken("parse: text[i] before has(i + 1) said yes");
    return at_[index];
  }

  // Whether the input ends behind these bytes. Ask it once `has` said no: what is not here
  // will not come, so decide with less, or return need_more, and the text was cut off. It is
  // false until a decision has asked for bytes that are not there.
  [[nodiscard]] bool ended() const noexcept { return ended_; }

  // Takes `count` bytes, all of them looked at before. Panics for others.
  void skip(std::size_t count) noexcept {
    if (taken_ != 0)
      detail::broken("parse: a step takes bytes once");
    if (count > seen_)
      detail::broken("parse: skip(n) before has(n) said yes");
    taken_ = count;
  }

  // Takes the bytes before the next one of `kind` (kinds.hpp), as many as this piece has of
  // them: a part, valid as long as the caller's piece. Empty when the first byte is one, and
  // then nothing is taken.
  template <class Kind>
  [[nodiscard]] std::span<const char> until(Kind) noexcept {
    if (taken_ != 0)
      detail::broken("parse: a step takes bytes once");
    taken_ = static_cast<std::size_t>(find<Kind>(at_, piece_end_) - at_);
    return {source_, taken_};
  }

  // Takes `most` bytes, or fewer when the piece ends before: a part as from until(), and at
  // least one byte (for most > 0). For a body whose length came first, count down what is
  // still missing.
  [[nodiscard]] std::span<const char> up_to(std::uint64_t most) noexcept {
    if (taken_ != 0)
      detail::broken("parse: a step takes bytes once");
    const auto here = static_cast<std::size_t>(piece_end_ - at_);
    taken_ = most < here ? static_cast<std::size_t>(most) : here;
    return {source_, taken_};
  }

private:
  friend struct detail::stepper;
  cursor(const char* at, const char* end, const char* piece_end, const char* source,
         std::size_t lookahead, bool ended) noexcept
      : at_(at), end_(end), piece_end_(piece_end), source_(source), lookahead_(lookahead),
        ended_(ended) {}

  const char* at_;        // the next byte, in the caller's piece or among the bytes put together
  const char* end_;       // of the bytes that can be looked at
  const char* piece_end_; // of those that lie in one piece of the caller's
  const char* source_;    // at_, in the caller's piece
  std::size_t lookahead_; // the parser's
  std::size_t seen_ = 1;  // bytes that may be looked at and skipped
  std::size_t taken_ = 0;
  bool short_ = false; // has() said no
  bool ended_;
};

namespace detail {

// What runs every parser; run() and the feeder are its callers.
struct stepper {
  // Runs from `at` until the parser is done or fails, or no piece has a byte left that it can
  // decide. If the input ends, the parser then hears it: `step` with ended() for the bytes
  // that waited for more, and `finish` when there is none.
  template <class Parser, class Sink>
  static status run(Parser& parser, std::span<const std::span<const char>> pieces, Sink& sink,
                    position& at, input rest) {
    constexpr std::size_t lookahead = Parser::lookahead;
    static_assert(lookahead > 0, "parse: a parser looks at one byte at least: lookahead = 1");
    static_assert(
        requires(cursor& text) {
          { parser.step(text, sink) } -> std::same_as<decision>;
        }, "parse: a parser has a function `decision step(vtr::parse::cursor& text, auto& sink)`");
    static_assert(
        requires {
          { parser.finish(sink) } -> std::same_as<bool>;
        }, "parse: may the input end here? A parser says so in `bool finish(auto& sink)`");
    unsigned idle = 0;
    bool last = false; // the input ends, and a decision waits for bytes behind it
    for (;;) {
      while (at.buffer < pieces.size() && at.offset == pieces[at.buffer].size())
        at = {at.buffer + 1, 0};
      if (at.buffer >= pieces.size())
        return rest == input::goes_on || !parser.finish(sink) ? status::need_more : status::done;

      const std::span<const char> piece = pieces[at.buffer];
      const char* p = piece.data() + at.offset;
      const char* const end = piece.data() + piece.size();
      const bool ended = last && !bytes_after(pieces, at.buffer);
      decision d = decision::next;
      do {
        cursor text(p, end, end, p, lookahead, ended);
        d = step(parser, text, sink, idle);
        p += text.taken_;
      } while (d == decision::next && p != end);
      at.offset = static_cast<std::size_t>(p - piece.data());
      if (d == decision::need_more)
        d = across(parser, pieces, sink, at, last, idle);
      if (d == decision::done)
        return status::done;
      if (d == decision::failed)
        return status::failed;
      if (d == decision::need_more) {
        if (rest == input::goes_on || last)
          return status::need_more;
        last = true;
      }
    }
  }

private:
  // One call of `step`, and the rules on its answer. `idle`: calls in a row that took nothing.
  template <class Parser, class Sink>
  static decision step(Parser& parser, cursor& text, Sink& sink, unsigned& idle) {
    const decision d = parser.step(text, sink);
    if (text.taken_ != 0)
      idle = 0;
    else if (++idle == 64)
      broken("parse: 64 decisions in a row took no byte");
    if (d == decision::need_more && (!text.short_ || text.taken_ != 0))
      broken("parse: need_more, but has(n) did not say no, or bytes were taken");
    return d;
  }

  static bool bytes_after(std::span<const std::span<const char>> pieces,
                          std::size_t index) noexcept {
    while (++index < pieces.size())
      if (!pieces[index].empty())
        return true;
    return false;
  }

  // Copies the bytes from `at` on side by side to `out`, `most` of them if there are so many.
  // Returns how many.
  [[gnu::cold, gnu::noinline]] static std::size_t
  join(std::span<const std::span<const char>> pieces, position at, char* out,
       std::size_t most) noexcept {
    std::size_t have = 0;
    for (; at.buffer < pieces.size(); at = {at.buffer + 1, 0})
      for (; at.offset < pieces[at.buffer].size() && have < most; ++at.offset)
        out[have++] = pieces[at.buffer][at.offset];
    return have;
  }

  // One decision that wants more bytes than its piece has: puts the next ones, `lookahead`
  // at most, side by side. Never inlined, so that the way through a piece stays small.
  template <class Parser, class Sink>
  [[gnu::cold, gnu::noinline]] static decision
  across(Parser& parser, std::span<const std::span<const char>> pieces, Sink& sink, position& at,
         bool last, unsigned& idle) {
    constexpr std::size_t lookahead = Parser::lookahead;
    char joined[lookahead];
    const std::span<const char> piece = pieces[at.buffer].subspan(at.offset); // it has too few
    const std::size_t have = join(pieces, at, joined, lookahead);
    if (have == piece.size())
      return decision::need_more;
    decision d = decision::next;
    std::size_t taken = 0;
    do {
      cursor text(joined, joined + have, joined + piece.size(), piece.data(), lookahead, last);
      d = step(parser, text, sink, idle);
      taken = text.taken_;
    } while (d == decision::next && taken == 0);
    while (taken > pieces[at.buffer].size() - at.offset) {
      taken -= pieces[at.buffer].size() - at.offset;
      at = {at.buffer + 1, 0};
    }
    at.offset += taken;
    return d;
  }
};

} // namespace detail

// Runs `parser` over a whole text, in one piece or in several, until it is done or fails.
// `done`: the text was right, up to the end of its first message; what comes after that is
// not read (the form with `at` says where that is). `need_more`: the text ended in the middle
// of something. `sink` is what the parser hands its results to, whatever that is. What the
// parser or the sink throws passes through.
template <class Parser, class Sink>
[[nodiscard]] status run(Parser&& parser, std::span<const std::span<const char>> pieces,
                         Sink&& sink) {
  position at;
  return detail::stepper::run(parser, pieces, sink, at, input::ends);
}
template <class Parser, class Sink>
[[nodiscard]] status run(Parser&& parser, std::string_view text, Sink&& sink) {
  const std::span<const char> pieces[] = {text};
  position at;
  return detail::stepper::run(parser, pieces, sink, at, input::ends);
}

// The same from `at` on ({} at first), and `at` is then where it stopped: behind a message
// that is done, or at the first byte that waits for more. More pieces may be added to the
// list, and the next call goes on there. The text ends with the last piece only if `rest`
// says so.
template <class Parser, class Sink>
[[nodiscard]] status run(Parser&& parser, std::span<const std::span<const char>> pieces,
                         Sink&& sink, position& at, input rest = input::goes_on) {
  return detail::stepper::run(parser, pieces, sink, at, rest);
}

} // namespace vtr::parse
