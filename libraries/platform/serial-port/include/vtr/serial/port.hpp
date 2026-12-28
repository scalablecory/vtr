// Lines from a serial port, for a program that reads a scale, a GPS receiver or a person at a
// terminal (decision 0273):
//
//   std::array<char, 82> room;
//   for (;;) {
//     const std::string_view line = co_await port.read_line(room);
//     show(line);
//   }
//
// What is given is a whole line as it was sent, without its end: CR, LF or both. An empty line is
// none. A line of which anything is in doubt is dropped, and read_line() goes on waiting for the
// next one. stats() counts the dropped ones by their reason:
//   cut         it had begun when the port was started, or within `settle` after that: its first
//               part may be missing.
//   damaged     a character of it was damaged on the wire, or the line was held in a BREAK.
//   lost        the UART had no room for a character, since nobody served it for too long. That can
//               cost several lines, and is counted once.
//   too_long    it is longer than `room`, or than the port's own memory.
//   unfinished  it stopped for `patience` in the middle. What follows is taken for the rest of it.
//   no_room     the port's memory was full of lines that nobody has read.
// After a dropped line the port begins anew behind the next line end, never in the middle.
//
// Such drops are ordinary on a serial cable, and the next line comes soon. A program for which each
// one matters reads the characters itself, with take() of the UART's receiver (receiver.hpp): it
// tells each flaw at its place. It cannot do both with one UART.
//
// What it cannot see: a character that was damaged into another good one, since a UART without
// parity has no check for that. A device whose numbers matter sends a check sum.
//
// The program's loop polls the port when the UART's interrupt came, as a pi::computer or
// exec::on_line does. It allocates nothing, and read_line() has no frame of its own: `Characters`
// bytes are in the object. The UART's own memory is small, so a loop that is busy for longer than
// that lasts loses characters, which is told as `lost`: 16 characters are 1.4 ms at 115,200 baud.
//
// One task reads at a time. The port is not for two contexts, and not for an interrupt handler.
#pragma once

#include <array>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vtr/io/cancel.hpp>
#include <vtr/io/error.hpp>
#include <vtr/serial/receiver.hpp>
#include <vtr/time/time.hpp>

namespace vtr::serial {

// A line that begins sooner after start() may have begun before it. The characters of one follow
// each other within 10 ms at 1,200 baud.
inline constexpr time::duration settle = time::milliseconds(20);
// A line that stops for longer in its middle is not waited for.
inline constexpr time::duration patience = time::seconds(10);

// What a port has given, and what it has dropped and why (the comment above).
struct line_stats {
  std::uint64_t lines = 0; // given to read_line()
  std::uint64_t cut = 0, damaged = 0, lost = 0, too_long = 0, unfinished = 0, no_room = 0;

  [[nodiscard]] std::uint64_t dropped() const noexcept {
    return cut + damaged + lost + too_long + unfinished + no_room;
  }
};

// The port (above), on `Uart`'s receiving side. `Characters` are what it keeps of lines that nobody
// has read yet, a power of two.
template <receiver Uart, std::size_t Characters = 256>
class port {
  static_assert(Characters >= 16 && (Characters & (Characters - 1)) == 0, "a power of two");

public:
  // The clock outlives it. The UART's receiver is made here, of what follows.
  template <class... Args>
  explicit port(time::clock_ref clock,
                Args&&... uart) noexcept(std::is_nothrow_constructible_v<Uart, Args...>)
      : clock_(clock), uart_(std::forward<Args>(uart)...) {}
  port(const port&) = delete;
  port& operator=(const port&) = delete;
  ~port();

  // Listens from now on. Nothing if it does. The UART has its baud rate already.
  void start() noexcept;
  // The interrupt is off, and what comes is not read. Lines that are whole stay for read_line(); a
  // task that waits is resumed here with `closed`.
  void stop() noexcept;
  // Whether it was started and has not been stopped.
  [[nodiscard]] bool listening() const noexcept { return listening_; }

  template <bool Stops>
  class next_line;
  // The next line, in `room`, which outlives the call.
  // Throws: `state_conflict` (closed) when the port is not started, or was stopped, and has no line
  // left. Panics when another task waits.
  [[nodiscard]] next_line<false> read_line(std::span<char> room) noexcept;
  // The same, or nothing once `stop` was requested. No line is lost by that.
  [[nodiscard]] next_line<true> read_line(std::span<char> room, io::cancel_token stop) noexcept;

  // For the loop: takes what has come, and resumes who waits for it. False: nothing was to do.
  bool poll() noexcept;
  [[nodiscard]] time::instant next_deadline() const noexcept;

  [[nodiscard]] const line_stats& stats() const noexcept { return stats_; }
  // The receiver, and through it what it has of the UART. take() is this port's while it listens.
  [[nodiscard]] Uart& uart() noexcept { return uart_; }

private:
  // Characters that one poll takes: a UART that never runs empty does not hold the loop.
  static constexpr unsigned most_at_once = 256;

  // A task that waits.
  struct waiter {
    std::coroutine_handle<> task{};
    std::span<char> room{};
    std::optional<std::size_t> size{}; // the line's, once it is in `room`
    bool canceled = false;             // set by the token's callback; the next poll resumes
  };

  void add(char c, time::instant now) noexcept;
  void end_line() noexcept;
  void drop(std::uint64_t& reason) noexcept;
  void doubt_all(std::uint64_t& reason) noexcept;
  std::uint64_t& reason_of(flaw what) noexcept;
  void store(char c) noexcept;
  std::optional<std::size_t> give(std::span<char> room) noexcept;
  bool resume_waiter() noexcept;

  time::clock_ref clock_;
  [[no_unique_address]] Uart uart_;
  waiter* waiter_ = nullptr;
  time::instant settled_{}; // while settling_: when a silent line shows that no line was cut
  time::instant last_{};    // when the last character of the unfinished line came
  // Whole lines, each with a '\n' behind it, then the one that is coming. These count up and wrap:
  // from head_ to whole_ are lines to give, to line_ are lines whose batch may still turn out bad
  // (a batch is what was taken since the UART last had nothing), and to tail_ is the one coming.
  std::uint32_t head_ = 0, whole_ = 0, line_ = 0, tail_ = 0;
  bool listening_ = false;
  bool settling_ = false; // no character has come since start(), and settled_ is not reached
  bool dropping_ = false; // until the next line end
  bool after_cr_ = false; // an LF now belongs to the CR before it
  line_stats stats_{};
  std::array<char, Characters> kept_;
};

} // namespace vtr::serial

#include <vtr/serial/detail/port_impl.hpp> // IWYU pragma: export
