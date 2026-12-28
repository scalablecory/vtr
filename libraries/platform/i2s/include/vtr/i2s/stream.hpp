// Sound as a function of frames (decision 0274): the program fills frames, or looks at them,
// and nothing else.
//
//   static std::array<std::byte, i2s::bytes_for(milliseconds(20), form)> memory; // first
//   ... the controller, and port = controller.open(form) ...
//   const auto end = co_await i2s::play(*port, memory, [&](i2s::frames block) {
//     for (i2s::stereo& frame : block)
//       frame = {left(), right()};
//   }, stop);
//
//   const auto end = co_await i2s::record(*port, memory, [&](i2s::heard block) {
//     for (const auto [left, right] : block)
//       ...
//   }, stop);
//
// Samples are in 32-bit full scale, whatever the wire carries: the most significant bits are
// played, and what is heard is moved up to there. Two channels only: a port with another
// number of them gives `unsupported`, and is for port.write and port.read (i2s.hpp).
//
// `memory` is used as two halves. One is played (or filled) by the controller while the
// function has the other, so the function has to be done within the time of one half: 10 ms
// of the 20 above. When it was not, the listener heard silence, or frames were lost, and a
// later block says so: `block.after_gap()`.
//
// **A controller without DMA leaves less time.** Its poll() moves the samples, and cannot run
// while the function does, or anything else that holds the core. The driver says how long it
// can wait (0.98 ms on a Raspberry Pi 3, vtr/bcm2835/pcm.hpp). More `memory` does not help
// there: each call then has more frames to make.
//
// **What it takes**, in two places:
//   `memory`   `bytes_for` says how much. It is declared before the controller, which may
//              still be reading or writing it when the task that waits is gone.
//   frames     five of coroutines, once at the start and from where the program's tasks have
//              theirs: about 600 bytes together on a Cortex-M33, and at most 1.3 KB on a
//              64-bit computer (tests/frames.json). Nothing is taken for a block.
#pragma once

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/i2s/i2s.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/time/time.hpp>

namespace vtr::i2s {

// One frame of two-channel sound, each side in 32-bit full scale.
struct stereo {
  std::int32_t left = 0;
  std::int32_t right = 0;
  friend constexpr bool operator==(const stereo&, const stereo&) = default;
};

// How much memory play() and record() need for `length` of sound in form `config`: two halves
// of whole frames, of one frame at least. `length` is at most some hours.
[[nodiscard]] constexpr std::size_t bytes_for(time::duration length,
                                              const stream_config& config) noexcept {
  const auto ns = static_cast<std::uint64_t>(std::max<std::int64_t>(length.ns, 0));
  const std::uint64_t half = (ns * config.frame_rate + 1'999'999'999u) / 2'000'000'000u;
  return static_cast<std::size_t>(std::max<std::uint64_t>(half, 1) * 2 * frame_bytes(config));
}

namespace detail {
struct no_more_frames {}; // the end of a block

// Frame `at` of `bytes`, whose samples have `bits` bits, in 32-bit full scale.
constexpr stereo load_frame(std::span<const std::byte> bytes, std::uint32_t at,
                            std::uint8_t bits) noexcept {
  const auto full = [&](std::uint32_t index) {
    return static_cast<std::int32_t>(static_cast<std::uint32_t>(load_sample(bytes, index, bits))
                                     << (32 - bits));
  };
  return {full(2 * at), full(2 * at + 1)};
}
} // namespace detail

// A block to be played, which play() gives to its function: `for (i2s::stereo& frame : block)`.
// Every frame is silence until it is given a value, also those behind a `break`. A second loop
// finds what the first one left, in the bits that are played, so `+=` adds a voice. Valid
// while the function runs.
class frames {
public:
  // Holds one frame, and stores it when it goes on or ends. For a range-for.
  class iterator {
  public:
    iterator(std::span<std::byte> room, std::uint32_t count, std::uint8_t bits) noexcept
        : room_(room), count_(count), bits_(bits) {
      load();
    }
    iterator(const iterator&) = delete;
    iterator& operator=(const iterator&) = delete;
    ~iterator() {
      if (at_ != count_)
        store();
    }
    stereo& operator*() noexcept { return frame_; }
    iterator& operator++() noexcept {
      store();
      ++at_;
      load();
      return *this;
    }
    bool operator==(detail::no_more_frames) const noexcept { return at_ == count_; }

  private:
    void load() noexcept {
      if (at_ != count_)
        frame_ = detail::load_frame(room_, at_, bits_);
    }
    void store() noexcept {
      store_sample(room_, 2 * at_, bits_, frame_.left >> (32 - bits_));
      store_sample(room_, 2 * at_ + 1, bits_, frame_.right >> (32 - bits_));
    }
    std::span<std::byte> room_;
    std::uint32_t count_, at_ = 0;
    std::uint8_t bits_;
    stereo frame_{};
  };

  // Of `count` frames in the form of a port that has samples of `bits` bits. For play().
  frames(std::span<std::byte> room, std::uint32_t count, std::uint8_t bits, bool gap) noexcept
      : room_(room), count_(count), bits_(bits), gap_(gap) {}

  [[nodiscard]] iterator begin() const noexcept { return {room_, count_, bits_}; }
  [[nodiscard]] detail::no_more_frames end() const noexcept { return {}; }
  [[nodiscard]] std::uint32_t size() const noexcept { return count_; }
  // Whether the listener heard silence because a call came too late. It is told once, two calls
  // after that one: when the block behind the silence has been played. A second sound on a port
  // that went on tells of the pause before it too, in its third call.
  [[nodiscard]] bool after_gap() const noexcept { return gap_; }

private:
  std::span<std::byte> room_;
  std::uint32_t count_;
  std::uint8_t bits_;
  bool gap_;
};

// A block that was heard, which record() gives to its function:
// `for (const auto [left, right] : block)`. Valid while the function runs.
class heard {
public:
  // For a range-for.
  class iterator {
  public:
    iterator(std::span<const std::byte> bytes, std::uint32_t at, std::uint8_t bits) noexcept
        : bytes_(bytes), at_(at), bits_(bits) {}
    stereo operator*() const noexcept { return detail::load_frame(bytes_, at_, bits_); }
    iterator& operator++() noexcept {
      ++at_;
      return *this;
    }
    bool operator==(const iterator& other) const noexcept { return at_ == other.at_; }

  private:
    std::span<const std::byte> bytes_;
    std::uint32_t at_;
    std::uint8_t bits_;
  };

  // For record(), as in `frames`.
  heard(std::span<const std::byte> bytes, std::uint32_t count, std::uint8_t bits, bool gap) noexcept
      : bytes_(bytes), count_(count), bits_(bits), gap_(gap) {}

  [[nodiscard]] iterator begin() const noexcept { return {bytes_, 0, bits_}; }
  [[nodiscard]] iterator end() const noexcept { return {bytes_, count_, bits_}; }
  [[nodiscard]] std::uint32_t size() const noexcept { return count_; }
  // Whether frames were lost between the block before and this one: the function was late. The
  // first block tells of those since an earlier recording on the same port.
  [[nodiscard]] bool after_gap() const noexcept { return gap_; }

private:
  std::span<const std::byte> bytes_;
  std::uint32_t count_;
  std::uint8_t bits_;
  bool gap_;
};

namespace detail {

// What the two halves share.
struct stream_end {
  bool over = false;          // a half has ended: the other one asks for no further block
  error why = error::stopped; // a failure goes before `canceled`, and that before `stopped`
};

// A half ended with `why`. After a failure the port is stopped, so that the other half ends
// too. A stop and a cancel have reached that one already, or it sees `over`: to stop the port
// for them would end what somebody has begun on it since.
template <class Port>
void half_ended(Port& port, stream_end& out_end, error why) noexcept {
  out_end.over = true;
  if (why == error::stopped)
    return;
  if (out_end.why == error::stopped || out_end.why == error::canceled)
    out_end.why = why;
  if (why != error::canceled)
    port.stop();
}

// Calls the program's function with a block. When it throws, that is a failure of this half.
template <class Port, class Function, class Block>
void show_block(Port& port, stream_end& out_end, Function& function, Block block) {
  struct unless_done {
    Port& port;
    stream_end& end;
    bool done = false;
    ~unless_done() {
      if (done)
        return;
      end.over = true;
      port.stop();
    }
  } call{port, out_end};
  function(std::move(block));
  call.done = true;
}

template <output Port, class Fill>
task<void> play_half(Port& port, std::span<std::byte> memory, Fill& fill, io::cancel_token stop,
                     stream_end& out_end) {
  const std::uint8_t bits = port.config().sample_bits;
  const auto count = static_cast<std::uint32_t>(memory.size() / frame_bytes(port.config()));
  for (bool gap = false; !out_end.over;) {
    if (stop.requested())
      co_return half_ended(port, out_end, error::canceled);
    vtr::lease buffer = vtr::lease::borrow(memory);
    const std::span<std::byte> room = buffer.append(static_cast<std::uint32_t>(memory.size()));
    std::ranges::fill(room, std::byte{});
    show_block(port, out_end, fill, frames(room, count, bits, gap));
    const completion played = co_await port.write(std::move(buffer), stop);
    if (!played.status)
      co_return half_ended(port, out_end, played.status.error());
    gap = played.discontinuity;
  }
}

template <input Port, class Look>
task<void> record_half(Port& port, std::span<std::byte> memory, Look& look, io::cancel_token stop,
                       stream_end& out_end) {
  const std::uint8_t bits = port.config().sample_bits;
  const auto count = static_cast<std::uint32_t>(memory.size() / frame_bytes(port.config()));
  while (!out_end.over) {
    const completion got = co_await port.read(vtr::lease::borrow(memory), count, stop);
    if (!got.status)
      co_return half_ended(port, out_end, got.status.error());
    if (!out_end.over) // the other half may have ended meanwhile
      show_block(port, out_end, look, heard(got.buffer.bytes(), count, bits, got.discontinuity));
  }
}

// The size of a half of `memory`, in bytes, or why the port or the memory will not do.
inline result<std::size_t> half_of(const stream_config& config,
                                   std::span<std::byte> memory) noexcept {
  if (config.channels != 2)
    return std::unexpected(error::unsupported);
  const std::size_t frame = frame_bytes(config);
  const std::size_t half = memory.size() / 2 / frame * frame;
  if (half == 0 || half > UINT32_MAX)
    return std::unexpected(error::invalid_argument);
  return half;
}

} // namespace detail

// Plays what `fill` makes, one block after the other, until something ends it, and returns
// what did: `canceled` by `stop`, `stopped` by port.stop(), or the port's own failure
// (i2s.hpp), after which the port is stopped. `unsupported` for a port that has not two
// channels and `invalid_argument` for a memory under two frames, before anything is played.
// io::within plays for a time, and gives `timed_out`.
// `fill` is called with an i2s::frames, first for the two blocks with which the sound begins.
// After `stop` what is left of the blocks is not played, and the port goes on: one port can
// play and record at once, each from a memory of its own, and any other end stops both.
// `fill` ends the sound with that token. A port.stop() in there still plays the block that it
// is making, for which the port starts again and goes on with silence; in the first call it
// stops nothing, since nothing is played yet.
// `port`, `memory` and what `fill` refers to outlive the task.
// Throws: what `fill` throws, once the port is stopped; out_of_space (no_space) when there is
// no memory for the coroutines, before anything is played.
template <output Port, std::invocable<frames> Fill>
task<error> play(Port& port, std::span<std::byte> memory, Fill fill, io::cancel_token stop = {}) {
  const auto half = detail::half_of(port.config(), memory);
  if (!half)
    co_return half.error();
  detail::stream_end end;
  co_await when_all(detail::play_half(port, memory.first(*half), fill, stop, end),
                    detail::play_half(port, memory.subspan(*half, *half), fill, stop, end));
  co_return end.why;
}

// Gives what is heard to `look`, one block after the other and each once it is full, until
// something ends it, and returns what did, as play() does. `look` is called with an
// i2s::heard. A block that was not full when it ended is not shown. The rest is as in play().
template <input Port, std::invocable<heard> Look>
task<error> record(Port& port, std::span<std::byte> memory, Look look, io::cancel_token stop = {}) {
  const auto half = detail::half_of(port.config(), memory);
  if (!half)
    co_return half.error();
  detail::stream_end end;
  co_await when_all(detail::record_half(port, memory.first(*half), look, stop, end),
                    detail::record_half(port, memory.subspan(*half, *half), look, stop, end));
  co_return end.why;
}

} // namespace vtr::i2s
