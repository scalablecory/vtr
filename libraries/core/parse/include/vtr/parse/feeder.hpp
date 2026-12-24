// A kernel (kernel.hpp) fed one piece at a time, for a read buffer that is used again: the
// few bytes that the kernel could not decide are copied, and stand before the next piece.
//
//   parse::feeder<my_kernel, 3> feeder; // it asks for at most 3 bytes: available(pos, end, 3)
//   ... each time bytes have come, as `piece`:
//   parse::status s;
//   while ((s = feeder.feed(piece, sink)) == parse::status::done)
//     ...; // one message has ended; the next one may be in `piece` already
//   if (s == parse::status::failed)
//     ...; // refused: hang up
//
// It holds fewer than `Lookahead` bytes, whatever a peer sends, and allocates nothing. The
// loop is the caller's, so that a message is answered before the next one is read.
#pragma once

#include <cstddef>
#include <cstring>
#include <span>
#include <vtr/core/panic.hpp>
#include <vtr/parse/kernel.hpp>
#include <vtr/parse/seam.hpp>

namespace vtr::parse {

// `Lookahead`: the largest count that the kernel gives to available(). A kernel that leaves
// that many bytes undecided is broken (kernel.hpp), and panics.
template <class Kernel, std::size_t Lookahead>
class feeder {
  static_assert(Lookahead > 0);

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
    const std::span<const char> buffers[] = {{kept_, count_}, piece};
    position at;
    const status s = run_segments(kernel_, buffers, sink, at);
    if (s == status::failed)
      return s;
    failed_ = false;
    if (at.buffer == 0) { // the message ended, or the kernel waits, before `piece`
      count_ -= at.offset;
      std::memmove(kept_, kept_ + at.offset, count_);
    } else {
      count_ = 0;
      piece = piece.subspan(at.buffer == 1 ? at.offset : piece.size());
    }
    if (s == status::need_more) {
      VTR_ASSERT(piece.size() < Lookahead - count_);
      if (!piece.empty())
        std::memcpy(kept_ + count_, piece.data(), piece.size());
      count_ += piece.size();
      piece = {};
    }
    return s;
  }

  // The kernel, for what it knows: why it refused, or whether it stands inside a message.
  [[nodiscard]] const Kernel& kernel() const noexcept { return kernel_; }
  // Bytes kept that the kernel could not decide. When the input ends, they were cut off.
  [[nodiscard]] std::size_t undecided() const noexcept { return count_; }

private:
  Kernel kernel_;
  char kept_[Lookahead];
  std::size_t count_ = 0; // of kept_, always fewer than Lookahead
  bool failed_ = false;
};

} // namespace vtr::parse
