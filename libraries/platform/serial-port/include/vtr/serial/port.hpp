// Lines from a serial port, for a program that reads a scale, a GPS receiver or a person at a
// terminal (decision 0273):
//
//   std::array<char, 82> room;
//   for (;;) {
//     const std::string_view line = co_await port.read_line(room);
//     show(line);
//   }
//
// What is given is a line without its end: CR, LF or both. An empty line is none. A line of which
// the port can tell that something is missing or wrong is dropped, and read_line() goes on waiting
// for the next one. stats() counts the dropped ones by their reason:
//   cut         its first part may be missing: it had begun when the port was started, or within
//               line_pause() after that, or it came after a `silence` (line_rules).
//   damaged     a character of it was damaged on the wire, or the line was held in a BREAK.
//   lost        the UART had no room for a character, since nobody served it for too long; or the
//               port was started when characters waited in the UART already, whose time nobody
//               knows. That can cost several lines, and is counted once.
//   too_long    it is longer than `room`, or than the port's own memory.
//   unfinished  it stopped in the middle for longer than the characters of a line do: its cable was
//               pulled, say. What follows is taken for the rest of it.
//   no_room     the port's memory was full of lines that nobody has read.
// After a dropped line the port begins anew behind the next line end, never in the middle.
//
// Such drops are ordinary on a serial cable, and the next line comes soon. A program for which each
// one matters reads the characters itself, with take() of the UART's receiver (receiver.hpp): it
// tells each flaw at its place. It cannot do both with one UART.
//
// WHAT IT CANNOT SEE, so that a wrong line is given that looks right. Nothing on the wire tells of:
//   - a cable that is plugged in while the device sends: the rest of a line looks like a line. With
//     a device that sends all the time, line_rules::silence is against that.
//   - a plug that is loose for less than line_pause(): what was sent meanwhile is missing in the
//     middle of a line.
//   - a character that was damaged into another good one: a UART without parity has no check.
// Where a number matters, the device sends a check sum with it, or lines of a fixed length, or the
// program believes a number only when it came twice.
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

// The longest time between two characters of one line at `baud`, for a device: four characters of
// eleven bits, and at least a tenth of a second, as some devices think in the middle of a line. A
// line that begins sooner than this after start() may have begun before it. For a rate of 0, which
// is one that nobody knows, it is that of 300 baud.
[[nodiscard]] constexpr time::duration line_pause(std::uint32_t baud) noexcept {
  constexpr time::duration least = time::milliseconds(100);
  const time::duration four = time::nanoseconds(std::int64_t{44} * 1'000'000'000) /
                              static_cast<std::int64_t>(baud == 0 ? 300 : baud);
  return four < least ? least : four;
}

// What a port has to know of the device at the other end. The defaults are for a machine that sends
// a line now and then.
struct line_rules {
  // The longest time between two characters of one line, when that is longer than line_pause(): for
  // a person at a terminal 10 seconds, say. A cable that is pulled in the middle of a line and
  // comes back sooner goes unseen, and so does a start in such a pause.
  time::duration pause{};
  // For a device that sends all the time, a little more than the time between two of its lines.
  // When nothing came for longer, its cable was out or it was off, and the first line after that
  // may be the rest of one: it is dropped as `cut`. 0: such a line is given, as with a scale that
  // sends when somebody presses its button.
  time::duration silence{};
};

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

  // Listens from now on. Nothing if it does. The UART has its baud rate already. What waits in it
  // is thrown away, and with it the line that is on its way (`lost`).
  void start(line_rules rules = {}) noexcept;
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

  // For the loop: takes what has come, and resumes who waits for it. False: nothing was to do. A
  // pause in a line is seen when it is longer than the rules say by the time that this comes late.
  bool poll() noexcept;
  // When poll() has something to do though no character came.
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
  time::duration pause_{}, silence_{}; // the rules, from start() on
  time::instant settled_{}; // while settling_: when a silent line shows that no line was cut
  time::instant last_{};    // when the last character or flaw came, or start()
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
