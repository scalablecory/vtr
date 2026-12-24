// A console's characters on their way to a serial port whose far end may stop taking them (a
// virtual machine's console on a pipe that nobody reads, a UART held by flow control or
// without its clock). A live port only makes the writer wait. One text (a write, a print)
// waits for room for at most the port's stall_ticks() in all, plus a 64th of that for each
// character sent: at 100 ms, a line of 6,400 baud or more keeps up and loses nothing. A port
// that is slower than that has stalled. From then on text is dropped and counted, at one look
// at the port for each text, until a look finds room.
//
// `Port`, a type the HAL supplies:
//   bool room() noexcept;                  whether the port takes a character now
//   void send(std::uint8_t) noexcept;      called only after room() said yes
//   std::uint64_t ticks() noexcept;        a clock that counts up, also with interrupts masked,
//                                          in steps much shorter than a character takes
//   std::uint64_t stall_ticks() noexcept;  the bound, in those ticks; 100 ms is usual, and
//                                          at least 64 of them: a character earns a 64th
//   void pause() noexcept;                 between two looks
//
// Not for two contexts at once: the HAL serializes its cores. Text printed by an interrupt
// or a fault within another text shares that text's wait or starts it again: no wait is
// without a bound.
#pragma once

#include <cstdint>

namespace vtr::machine {

// One serial port's text output (the comment above): begin(), then put() for each character.
template <class Port>
class serial_line {
public:
  constexpr explicit serial_line(Port port = {}) noexcept : port_(port) {}

  // Before each text. After a stall, one look at the port: if it has room again, the number
  // of characters lost, for the caller to say; else 0.
  [[nodiscard]] std::uint64_t begin() noexcept {
    waited_ = 0;
    if (!stalled_) [[likely]]
      return 0;
    return resumed();
  }

  // One character of a text, '\n' as "\r\n".
  void put(char byte) noexcept {
    if (stalled_ || (byte == '\n' && !send('\r')) || !send(byte))
      ++lost_;
  }

  // The caller could not say all of it: the characters are still to be told of.
  void not_told(std::uint64_t lost) noexcept {
    if (stalled_)
      lost_ = lost;
  }

  // For a text that matters more than the wait, a panic's: a stalled port is waited for once
  // more, in full. The next begin() then finds whether that helped.
  void try_again() noexcept {
    waited_ = 0;
    if (stalled_)
      (void)wait_for_room();
  }

private:
  // Out of line: a formatter inlines put at each place that prints a character.
  [[gnu::noinline]] bool send(char c) noexcept {
    if (!port_.room() && !wait_for_room()) {
      stalled_ = true;
      return false;
    }
    port_.send(static_cast<std::uint8_t>(c));
    if (waited_ != 0) {
      const std::uint64_t earned = port_.stall_ticks() / 64;
      waited_ = waited_ > earned ? waited_ - earned : 0;
    }
    return true;
  }
  [[gnu::noinline]] bool wait_for_room() noexcept {
    const std::uint64_t left = port_.stall_ticks() - waited_; // waited_ is below the bound
    const std::uint64_t from = port_.ticks();
    std::uint64_t took;
    do {
      port_.pause();
      const bool room = port_.room();
      took = port_.ticks() - from;
      if (room) {
        // At the bound the next wait still gets one look.
        waited_ += took < left ? took : left;
        return true;
      }
    } while (took < left);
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
  bool stalled_ = false;     // the last wait ended without room; put() drops
  std::uint64_t lost_ = 0;   // characters dropped since then
  std::uint64_t waited_ = 0; // this text's waits, less what its characters earned back
};

} // namespace vtr::machine
