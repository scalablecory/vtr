// Internal: characters on their way to a serial port whose far end may stop taking them (a
// virtual machine's console on a pipe that nobody reads). A live UART only makes the writer
// wait; one that takes nothing for `serial_stall_ticks` has stalled. From then on text is
// dropped and counted, at one look at the port for each text, until a look finds room.
//
// Over a `Port`, so that the host tests it on a model (tests/x86_64_serial_line_test.cpp):
//   bool room() noexcept;            whether the port takes a character now
//   void send(std::uint8_t) noexcept;
//   std::uint64_t ticks() noexcept;  the time stamp counter's
//   void pause() noexcept;           between two looks
#pragma once

#include <cstdint>

namespace vtr::x86_64::detail {

// The longest wait for room: 100 ms at 3 GHz, 50 to 300 ms from 6 GHz to 1. In ticks because
// the console is used before the counter's frequency is known. A UART at 115,200 baud
// empties its 16-byte FIFO in 1.4 ms.
inline constexpr std::uint64_t serial_stall_ticks = 300'000'000;

template <class Port>
class serial_line {
public:
  constexpr explicit serial_line(Port port = {}) noexcept : port_(port) {}

  // One character of a text, '\n' as "\r\n".
  void put(char c) noexcept {
    if (stalled_ || (c == '\n' && !send('\r')) || !send(c))
      ++lost_;
  }

  // Before each text. After a stall, one look at the port: if it has room again, the number
  // of characters lost, for the caller to say; else 0.
  [[nodiscard]] std::uint64_t begin() noexcept {
    if (!stalled_) [[likely]]
      return 0;
    return resumed();
  }
  // The caller could not say all of it: the characters are still to be told of.
  void not_told(std::uint64_t lost) noexcept {
    if (stalled_)
      lost_ = lost;
  }

  // For a text that matters more than the wait, a panic's: a stalled port is waited for once
  // more, in full. The next begin() then finds whether that helped.
  void try_again() noexcept {
    if (stalled_)
      (void)wait_for_room();
  }

private:
  bool send(char c) noexcept {
    if (!port_.room() && !wait_for_room()) {
      stalled_ = true;
      return false;
    }
    port_.send(static_cast<std::uint8_t>(c));
    return true;
  }
  [[gnu::noinline]] bool wait_for_room() noexcept {
    const std::uint64_t from = port_.ticks();
    do {
      port_.pause();
      if (port_.room())
        return true;
    } while (port_.ticks() - from < serial_stall_ticks);
    return false;
  }
  std::uint64_t resumed() noexcept {
    if (!port_.room())
      return 0;
    stalled_ = false;
    const std::uint64_t lost = lost_;
    lost_ = 0;
    return lost;
  }

  [[no_unique_address]] Port port_;
  bool stalled_ = false;   // nothing was taken for serial_stall_ticks; put() drops
  std::uint64_t lost_ = 0; // characters dropped since then
};

} // namespace vtr::x86_64::detail
