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
// of the 20 above. When it was not, the listener heard silence, or frames were lost, and the
// next block says so: `block.after_gap()`.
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
} // namespace detail

// A block to be played, which play() gives to its function: `for (i2s::stereo& frame : block)`.
// Every frame is silence until it is given a value, also those behind a `break`. Valid while
// the function runs.
class frames {
public:
  // Holds one frame, and stores it when it goes on or ends. For a range-for.
  class iterator {
  public:
    iterator(std::span<std::byte> room, std::uint32_t count, std::uint8_t bits) noexcept
        : room_(room), count_(count), bits_(bits) {}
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
      frame_ = {};
      return *this;
    }
    bool operator==(detail::no_more_frames) const noexcept { return at_ == count_; }

  private:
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
  // Whether the listener heard silence since the function was called last: it was late.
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
    stereo operator*() const noexcept { return {sample(2 * at_), sample(2 * at_ + 1)}; }
    iterator& operator++() noexcept {
      ++at_;
      return *this;
    }
    bool operator==(const iterator& other) const noexcept { return at_ == other.at_; }

  private:
    std::int32_t sample(std::uint32_t index) const noexcept {
      return static_cast<std::int32_t>(static_cast<std::uint32_t>(load_sample(bytes_, index, bits_))
                                       << (32 - bits_));
    }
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
  // Whether frames were lost between the block before and this one: the function was late.
  [[nodiscard]] bool after_gap() const noexcept { return gap_; }

private:
  std::span<const std::byte> bytes_;
  std::uint32_t count_;
  std::uint8_t bits_;
  bool gap_;
};

namespace detail {

// What the two halves share: why the stream ended, which is `stopped` until one knows better.
struct stream_end {
  error why = error::stopped;
};

// Stops the port when a half ends, so that the other one ends too: also when the program's
// function threw. A half that was canceled leaves that out, for the other one was as well.
template <class Port>
class stops_port {
public:
  explicit stops_port(Port& port) noexcept : port_(&port) {}
  stops_port(const stops_port&) = delete;
  stops_port& operator=(const stops_port&) = delete;
  ~stops_port() {
    if (port_ != nullptr)
      port_->stop();
  }
  // The half ended with `why`.
  void ended(error why, stream_end& out_end) noexcept {
    if (why != error::stopped && out_end.why == error::stopped)
      out_end.why = why;
    if (why == error::canceled)
      port_ = nullptr;
  }

private:
  Port* port_;
};

template <port Port, class Fill>
task<void> play_half(Port& port, std::span<std::byte> memory, Fill& fill, io::cancel_token stop,
                     stream_end& out_end) {
  stops_port<Port> guard(port);
  const std::uint8_t bits = port.config().sample_bits;
  const auto count = static_cast<std::uint32_t>(memory.size() / frame_bytes(port.config()));
  for (bool gap = false;;) {
    if (stop.requested()) {
      guard.ended(error::canceled, out_end);
      co_return;
    }
    vtr::lease buffer = vtr::lease::borrow(memory);
    const std::span<std::byte> room = buffer.append(static_cast<std::uint32_t>(memory.size()));
    std::ranges::fill(room, std::byte{});
    fill(frames(room, count, bits, gap));
    const completion played = co_await port.write(std::move(buffer), stop);
    if (!played.status) {
      guard.ended(played.status.error(), out_end);
      co_return;
    }
    gap = played.discontinuity;
  }
}

template <port Port, class Look>
task<void> record_half(Port& port, std::span<std::byte> memory, Look& look, io::cancel_token stop,
                       stream_end& out_end) {
  stops_port<Port> guard(port);
  const std::uint8_t bits = port.config().sample_bits;
  const auto count = static_cast<std::uint32_t>(memory.size() / frame_bytes(port.config()));
  for (;;) {
    const completion got = co_await port.read(vtr::lease::borrow(memory), count, stop);
    if (!got.status) {
      guard.ended(got.status.error(), out_end);
      co_return;
    }
    look(heard(got.buffer.bytes(), count, bits, got.discontinuity));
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
// `port`, `memory` and what `fill` refers to outlive the task.
// Throws: what `fill` throws, once the port is stopped; out_of_space (no_space) when there is
// no memory for the coroutines, before anything is played.
template <port Port, std::invocable<frames> Fill>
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
template <port Port, std::invocable<heard> Look>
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
