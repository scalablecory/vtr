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
//               line_pause() after that.
//   damaged     a character of it was damaged on the wire, or the line was held in a BREAK.
//   lost        the UART had no room for a character, since nobody served it for too long; or the
//               port was started when characters waited in the UART already, whose time nobody
//               knows. That can cost several lines, and is counted once.
//   too_long    it is longer than `room`, or than the port's own memory.
//   unfinished  it stopped in the middle for line_pause(). Its cable was pulled, or this device
//               makes such a pause in each line and needs line_rules::pause. What follows is
//               taken for the rest of it. So a device that sends something behind each line's end
//               (an ETX, a prompt) and then pauses gives one line, and none after it: read it with
//               take(), or ask() it.
//   no_room     the port's memory was full of lines that nobody has read.
// After a dropped line the port begins anew behind the next line end, never in the middle. So a
// fault at the end of a line costs the next one too, however late that comes: a damaged LF behind a
// good CR may as well be the first character of a line.
//
// Such drops are ordinary on a serial cable, and the next line comes soon. A program for which each
// one matters reads the characters itself, with take() of the UART's receiver (receiver.hpp): it
// tells each flaw at its place. It cannot do both with one UART.
//
// WHAT IT CANNOT SEE, so that a wrong line is given that looks right. Nothing on the wire tells of:
//   - a cable that is plugged in while the device sends: the rest of a line looks like a line.
//   - a plug that is loose for less than line_pause(): what was sent meanwhile is missing in the
//     middle of a line. A loop that stands still for longer sees a longer one no better.
//   - a character that was damaged into another good one: a UART without parity has no check.
// With a device that sends all the time, a program believes a number that came in two lines in a
// row: the rest of a line comes once. One that sends once has to send a check sum with it, or lines
// of a fixed length.
//
// The program's loop polls the port when the UART's interrupt came, as a pi::computer or
// exec::on_line does. It allocates nothing, and read_line() has no frame of its own: `Characters`
// bytes are in the object. The UART's own memory is small, so a loop that is busy for longer than
// that lasts loses characters, which is told as `lost`: 16 characters are 1.4 ms at 115,200 baud.
//
// One task reads at a time. The port is not for two contexts, and not for an interrupt handler.
//
// IT SENDS TOO, over a UART whose driver is a serial::sender (sender.hpp):
//
//   co_await port.write(time, label);                                      // a label printer
//   const auto weight = co_await port.ask(time, "S\r\n", room, seconds(2)); // a scale
//
// `time` is the program's exec::executor, or another io::timer_service. The loop goes on meanwhile,
// and reading does. A write ends when its last character has left the pin, not when it lies in the
// UART: a UART whose clock is off takes a short question all the same. Whether a device heard it
// only the device can tell: with an unplugged cable a write ends well.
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
#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/error.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/serial/receiver.hpp>
#include <vtr/serial/sender.hpp>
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
};

// How long an ask() waits for the answer to the question before it at most, also when that one had
// more patience. No scale takes so long, and a program that asks with duration::max() means "until
// it answers", not that nothing may be asked or printed after it.
inline constexpr time::duration longest_owed = time::seconds(10);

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
  // Panics while a task is in read_line(), write() or ask(): it would go on with a port that is
  // gone. Destroy the task first, or stop() the port and let the loop run.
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

  // Sends `text` as it is, all of it (the comment above). Its characters stay as they are, and
  // alive, until the write has ended; a text made in the same `co_await` does. Of several tasks
  // that write each text goes out whole, one after the other. The write is a coroutine with a frame
  // of its own.
  // Throws: `io_failure` (timed_out, write_error::stands_still) when the UART sends nothing for as
  // long as 128 characters take and line_pause() more; `state_conflict` (closed) when the port is
  // not started, or is stopped or started anew meanwhile, which is told at the next look. After
  // both, the device may have a part of the text, or get it later, or all of it: what the UART
  // holds goes out when it can. So a text that is written again may be printed twice, and a device
  // may take the next text for the rest of a cut one: only this call is told.
  template <io::timer_service Time>
  [[nodiscard]] task<void> write(Time& time, std::string_view text)
    requires sender<Uart>;
  // The same, and false once `stop` was requested. Nothing was sent when that was before its turn;
  // else the device may have a part of the text or all of it, as above. True: all of it was sent.
  template <io::timer_service Time>
  [[nodiscard]] task<bool> write(Time& time, std::string_view text, io::cancel_token stop)
    requires sender<Uart>;

  // Sends `question` and gives the next line that comes after it, in `room`, or nothing when none
  // has come `patience` after the question was out. `question` and `room` outlive the call, and
  // `question` stays as it is.
  //
  // Several tasks may ask, and others write: each has its turn, and a question's ends with its
  // answer or its patience. A write() behind it may wait for that long.
  //
  // A question goes out only on a quiet wire that owes nothing: when the question before has its
  // answer or its patience is over (longest_owed at most, once that one waits no more), also when
  // that one's task is gone or the port was started anew, and when nothing has come for
  // line_pause() (or line_rules::pause). What came until then is thrown away: old lines, what a
  // device sends behind a line's end, and the second line of an answer when it comes within that
  // pause.
  //
  // THE PAUSE LIMITS HOW OFTEN A DEVICE CAN BE ASKED: 100 ms lie between an answer and the next
  // question, also when all was well, since the port cannot know that the answer has no second
  // line. A device that takes 20 ms at 9600 baud is asked eight times a second at most, not ten. A
  // program that leaves 100 ms between its questions by itself waits for nothing. The longest wait
  // once its turn has come: longest_owed for the question before, then the pause and longest_owed
  // until the wire is quiet (with a shorter patience that instead, for each), then its patience.
  //
  // A line has no name on it. What the port cannot tell from the answer:
  //  - a line that the device sends by itself, behind the question or while it goes out. A device
  //    that also sends unasked cannot be asked safely: read it with read_line().
  //  - an echo. On two wires (RS-485) many adapters hear what they send, and the question comes
  //    back as the answer. Switch the echo off.
  //  - the second line of an answer, when it comes later than the pause and the next question is
  //    out by then: start the port with a line_rules::pause that is longer than that gap.
  //  - an answer that comes later than its patience, when the next question is out by then: be
  //    patient for longer than the device ever takes. One that is late by less than another
  //    patience costs that one question alone: when a question had no answer, the port waits out
  //    the patience of the next one, also when a line came. Later ones, or two in a row, may cost
  //    each question behind them, until the program lets the device catch up.
  //
  // Throws: `io_failure` (timed_out, ask_error::never_quiet) when the wire was not quiet within the
  // bound, and nothing was asked; else as write(). Panics when another task is in read_line(), and
  // that one does when an ask() waits for its answer: one of the two would get the other's line.
  template <io::timer_service Time>
  [[nodiscard]] task<std::optional<std::string_view>>
  ask(Time& time, std::string_view question, std::span<char> room, time::duration patience)
    requires sender<Uart>;

  // For the loop: takes what has come, and resumes who waits for it. False: nothing was to do. A
  // pause in a line is seen by a call that finds nothing, so by one at next_deadline().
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

  void add(char c) noexcept;
  void end_line() noexcept;
  void drop(std::uint64_t& reason) noexcept;
  void doubt_all(std::uint64_t& reason) noexcept;
  std::uint64_t& reason_of(flaw what) noexcept;
  void store(char c) noexcept;
  std::optional<std::size_t> give(std::span<char> room) noexcept;
  bool resume_waiter() noexcept;

  // A task in write() or ask(). They are in a list in the order in which they came, and the first
  // has its turn: it alone sends, and an ask() is the first until it has its answer.
  struct place {
    place* next = nullptr;
    bool closed = false; // the port was stopped since, or not started
  };
  class turn; // a place that its task holds
  // What ask() wants beside its question, and what a write() has in its place.
  struct answer {
    std::span<char> room;
    time::duration patience;
  };
  struct no_answer {};
  // The body of the three. `Result` is void, bool for a write with a token, or ask()'s.
  template <class Result, class Reply, io::timer_service Time>
  task<Result> exchange(Time& time, std::string_view text, io::cancel_token stop, Reply reply);

  // A line has come behind the last question.
  void answered() noexcept {
    unanswered_ = false;
    if (!doubted_)
      owed_ = {};
  }
  // While settling_: when a silent line shows that no line was cut.
  [[nodiscard]] time::instant settled() const noexcept { return last_ + line_pause(uart_.baud()); }

  time::clock_ref clock_;
  [[no_unique_address]] Uart uart_;
  waiter* waiter_ = nullptr;
  place* first_ = nullptr;
  time::duration pause_{}; // the longest in a line, from start() on
  time::instant last_{};   // of the last look that found a character or a flaw, or start()
  // Whole lines, each with a '\n' behind it, then the one that is coming. These count up and wrap:
  // from head_ to whole_ are lines to give, to line_ are lines whose batch may still turn out bad
  // (a batch is what was taken since the UART last had nothing), and to tail_ is the one coming.
  using count = std::conditional_t<(Characters <= 32'768), std::uint16_t, std::uint32_t>;
  count head_ = 0, whole_ = 0, line_ = 0, tail_ = 0;
  bool listening_ = false;
  bool settling_ = false; // no good character has come since start(), and settled() is not reached
  bool dropping_ = false; // until the next line end
  bool after_cr_ = false; // an LF now belongs to the CR before it
  // The last ask()'s, kept here since its task may be gone, and the port started anew, while its
  // answer is still to come: until when it may. While unsent_, when nobody has seen yet that the
  // question is out, it is that long after instant{}.
  bool unsent_ = false;
  bool unanswered_ = false; // no line has come since that question went out
  // The question before it was unanswered_ when it went out. So a line may be the late answer to
  // that one, and pays nothing: else each question from then on would get the answer before its
  // own.
  bool doubted_ = false;
  time::instant owed_{};
  line_stats stats_{};
  std::array<char, Characters> kept_;
};

} // namespace vtr::serial

#include <vtr/serial/detail/port_impl.hpp>       // IWYU pragma: export
#include <vtr/serial/detail/port_write_impl.hpp> // IWYU pragma: export
