// A parser fed one piece at a time, for a read buffer that is used again: the few bytes that
// the parser could not decide are copied, and stand before the next piece.
//
//   parse::feeder<my_parser> feeder; // a parser as in step.hpp
//   ... each time bytes have come, as `piece`:
//   parse::status s;
//   while ((s = feeder.feed(piece, sink)) == parse::status::done)
//     ...; // one message has ended; the next one may be in `piece` already
//   if (s == parse::status::failed)
//     ...; // refused: hang up
//   ... and once, when no more will come:
//   if (feeder.finish(sink) != parse::status::done)
//     ...; // it ended in the middle of a message
//
// It holds fewer bytes than the parser's `lookahead`, whatever a peer sends, and allocates
// nothing. The loop is the caller's, so that a message is answered before the next one is
// read. Nobody can see here that finish() is never called: a message without its end, or a
// last one that only the end completes, is then lost without a word.
//
// A kernel (kernel.hpp) is fed the same way. The number of bytes that it asks for at most
// stands beside it, `parse::feeder<my_kernel, 3>`, and there is no finish(): when the input
// ends, undecided() and the kernel's own members say whether a message was cut off.
#pragma once

#include <cstddef>
#include <cstring>
#include <span>
#include <vtr/parse/kernel.hpp>
#include <vtr/parse/position.hpp>
#include <vtr/parse/seam.hpp>
#include <vtr/parse/step.hpp>

namespace vtr::parse {

namespace detail {
// The bytes that wait for more, fewer than Lookahead.
template <std::size_t Lookahead>
struct waiting {
  static_assert(Lookahead > 0);
  char chars[Lookahead] = {}; // zeroed, so that a static feeder needs no code at the start
  std::size_t count = 0;      // of chars, in use

  // The parser has read these and then `piece`, up to `at`: drops what it read of both.
  void drop(position at, std::span<const char>& piece) noexcept {
    if (at.buffer == 0) { // the message ended, or the parser waits, before `piece`
      count -= at.offset;
      std::memmove(chars, chars + at.offset, count);
    } else {
      count = 0;
      piece = piece.subspan(at.buffer == 1 ? at.offset : piece.size());
    }
  }
  // Keeps all of `piece`, which is then empty.
  void keep(std::span<const char>& piece) noexcept {
    if (piece.size() >= Lookahead - count)
      broken("parse: a kernel left its whole lookahead undecided");
    if (!piece.empty())
      std::memcpy(chars + count, piece.data(), piece.size());
    count += piece.size();
    piece = {};
  }
};
} // namespace detail

// For a kernel. `Lookahead`: the largest count that the kernel gives to available(). A kernel
// that leaves that many bytes undecided is broken (kernel.hpp), and panics.
template <class Kernel, std::size_t Lookahead = Kernel::lookahead>
class feeder {
public:
  // Runs the kernel over what was kept and then `piece`, up to the end of a message (`done`;
  // `piece` is then what comes after it, and the next call goes on there, also when it is
  // empty), a refusal (`failed`, from then on at every call: nothing is read any more) or the
  // end of `piece` (`need_more`). Never yielded.
  //
  // What the sink gets is valid until the sink returns; copy what you keep. What the sink or
  // the kernel throws passes through, and the feeder has then failed too.
  template <class Sink>
  status feed(std::span<const char>& piece, Sink&& sink) {
    if (failed_)
      return status::failed;
    failed_ = true; // unless run_segments returns, and with another answer
    const std::span<const char> buffers[] = {{kept_.chars, kept_.count}, piece};
    position at;
    const status s = run_segments(kernel_, buffers, sink, at);
    if (s == status::failed)
      return s;
    failed_ = false;
    kept_.drop(at, piece);
    if (s == status::need_more)
      kept_.keep(piece);
    return s;
  }

  // The kernel, for what it knows: why it refused, or whether it stands inside a message.
  [[nodiscard]] const Kernel& kernel() const noexcept { return kernel_; }
  // Bytes kept that the kernel could not decide. When the input ends, they were cut off.
  [[nodiscard]] std::size_t undecided() const noexcept { return kept_.count; }

private:
  Kernel kernel_;
  detail::waiting<Lookahead> kept_;
  bool failed_ = false;
};

// For a parser with a `step` (step.hpp), which says itself how far it looks.
template <class Parser, std::size_t Lookahead>
  requires requires { Parser::lookahead; }
class feeder<Parser, Lookahead> {
  static_assert(Lookahead == Parser::lookahead, "parse: write feeder<parser>, without a number");

public:
  // Runs the parser over what was kept and then `piece`, up to the end of a message (`done`;
  // `piece` is then what comes after it, and the next call goes on there, also when it is
  // empty), a refusal (`failed`, from then on at every call: nothing is read any more) or the
  // end of `piece` (`need_more`).
  //
  // What the sink gets is valid until the sink returns; copy what you keep. What the sink or
  // the parser throws passes through, and the feeder has then failed too.
  template <class Sink>
  [[nodiscard]] status feed(std::span<const char>& piece, Sink&& sink) {
    const std::span<const char> pieces[] = {{kept_.chars, kept_.count}, piece};
    return go_on(pieces, piece, sink, input::goes_on);
  }

  // No more bytes will come. `done`: the text ended where it may, also when nothing was fed
  // since the last message. `need_more`: it ended in the middle of something; `failed`: the
  // parser refuses it. After those two every call says `failed`. Give it the same sink as
  // feed(): the parser may hand out the last message here.
  //
  // A parser that looks at the bytes behind a message can find several messages in the bytes
  // kept: each call then ends one, and undecided() is not 0 before the last.
  template <class Sink>
  [[nodiscard]] status finish(Sink&& sink) {
    if (!failed_ && !inside_ && kept_.count == 0)
      return status::done;
    const std::span<const char> pieces[] = {{kept_.chars, kept_.count}};
    std::span<const char> none;
    const status s = go_on(pieces, none, sink, input::ends);
    failed_ = s != status::done;
    return s;
  }

  // The parser, for what it knows: why it refused, for instance.
  [[nodiscard]] const Parser& parser() const noexcept { return parser_; }
  // Bytes kept that the parser could not decide.
  [[nodiscard]] std::size_t undecided() const noexcept { return kept_.count; }

private:
  template <class Sink>
  status go_on(std::span<const std::span<const char>> pieces, std::span<const char>& piece,
               Sink& sink, input rest) {
    if (failed_)
      return status::failed;
    failed_ = true; // unless run returns, and with another answer
    position at;
    const status s = detail::stepper::run(parser_, pieces, sink, at, rest);
    if (s == status::failed)
      return s;
    failed_ = false;
    const std::size_t before = kept_.count + piece.size();
    kept_.drop(at, piece);
    if (kept_.count + piece.size() != before)
      inside_ = true;
    if (s == status::need_more) {
      kept_.keep(piece);
    } else {
      if (!inside_)
        detail::broken("parse: done with a message of no bytes, which would go on for ever");
      inside_ = false;
    }
    return s;
  }

  Parser parser_;
  detail::waiting<Lookahead> kept_;
  bool failed_ = false;
  bool inside_ = false; // bytes were read since the last message ended
};

} // namespace vtr::parse
