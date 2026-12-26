// The paced console (a sending sink): the console sink's lines (vtr/log/console.hpp) sent to
// a UART that must not hold the drain's core while it transmits. At 115,200 baud a byte
// takes about 87 us, so a written line would hold the core about 9 ms; this sink writes
// what the transmit FIFO takes now and, while the FIFO is full, suspends for the time it
// takes to empty (`Port::fifo_drain`), so the executor runs everything else meanwhile.
//
// The port (`paced_port`) is the image's serial console: `write_some(s)` writes the first
// bytes of `s` the FIFO takes now and returns how many; `line_unfinished()` is true while a
// line write_some began has not ended with "\n" (the console's synchronous writes, a
// start-up print or a panic, end such a line first with a newline, so their text starts on
// a line of its own); `fifo_drain` is how long a full FIFO takes to empty.
//
// Lines end in "\r\n" (a UART's terminal wants both). A line is rendered `console_chunk`
// bytes at a time, into a window of the sink's own, as many times as it has chunks: no line
// is too long, and nothing allocates.
//
// A synchronous write that ends a line during its send (the port says the line is no
// longer unfinished: a host's print, such as a certificate printed when an address changes,
// while the line waits for the FIFO) leaves the part sent as a fragment above its own text;
// the line then goes out again from its start, after it, at most `line_restarts` times (a
// line whose only part left was its end is not sent again: the write ended it).
//
// A line is cut short, its rest dropped and counted (`cut_lines`), when the port takes no
// byte for `stall_drains` drain times in a row (a UART that never drains: absent, gated,
// or flow-controlled by a stopped reader), when synchronous writes end it more than
// `line_restarts` times, or when `stop` ends the send. Before the next line
// that goes out, the sink writes the notice "log: N console lines cut short" (preceded by
// a newline when the cut line is still open); a line whose notice cannot go out is cut too.
//
// Frames: one per send (the drain awaits it), which holds no buffer; the sink holds a
// window of `console_chunk` bytes.
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/log/console.hpp>
#include <vtr/log/record.hpp>
#include <vtr/time/time.hpp>

namespace vtr::log {

// Drain times in a row without a byte taken after which a line is cut: a UART that sends
// at its rate takes a byte every drain time, so four is a stuck one, not a slow one.
inline constexpr unsigned stall_drains = 4;

// Times a line that synchronous writes ended is sent again from its start before it is cut
// (the header comment): a host's prints for one event (an address, then the certificate
// reissued for it) end a line once or twice; prints that keep coming are cut, not chased.
inline constexpr unsigned line_restarts = 2;

// A transmitter a paced console can write without waiting (the header comment).
template <class P>
concept paced_port = requires(P& p, std::string_view s) {
  { p.write_some(s) } noexcept -> std::same_as<std::size_t>;
  { p.line_unfinished() } noexcept -> std::same_as<bool>;
  { P::fifo_drain } -> std::convertible_to<time::duration>;
};

namespace detail {

// The bytes of a rendered line from offset `from`, at most `console_chunk` of them, with
// each "\n" as "\r\n"; and how long the whole line is.
class line_window {
public:
  void reset(std::size_t from) noexcept {
    from_ = from;
    held_ = 0;
    total_ = 0;
  }
  // Out of line: inlined, its loop would be copied into every flush of the console's line.
  [[gnu::noinline]] void write(std::string_view piece) noexcept {
    for (const char c : piece) {
      if (c == '\n')
        put('\r');
      put(c);
    }
  }
  [[nodiscard]] std::string_view held() const noexcept { return {buf_, held_}; }
  // True when the line ends inside the window.
  [[nodiscard]] bool last() const noexcept { return total_ <= from_ + console_chunk; }

private:
  void put(char c) noexcept {
    if (total_ >= from_ && held_ < console_chunk)
      buf_[held_++] = c;
    ++total_;
  }
  std::size_t from_ = 0;  // the line's first byte the window holds
  std::size_t held_ = 0;  // bytes in buf_
  std::size_t total_ = 0; // the line's bytes rendered so far
  char buf_[console_chunk];
};

// The console sink's output: the paced console's window, re-pointed when the sink moves.
struct window_ref {
  line_window* window;
  void write(std::string_view piece) noexcept { window->write(piece); }
};

// The outputs a paced console renders through: its window directly, or a text_target.
template <class O>
concept paced_output = std::same_as<O, window_ref> || std::same_as<O, text_target>;

} // namespace detail

// A sending sink that prints each record as the console sink does, on `Port`, paced by
// `Sched`'s timers (the header comment). With `Marks`, it can print an approximate UTC.
// `Out` is the console sink's output: by default the window itself; with `text_target`,
// the console sink is `console_sink<text_target, Marks>`, one instantiation shared with
// any other sink of the program that formats through a text_target (a call through a
// pointer per `console_chunk` bytes instead of a direct one).
template <paced_port Port, io::timer_service Sched, bool Marks = false,
          detail::paced_output Out = detail::window_ref>
class paced_console {
public:
  // `sched` must outlive the sink; the sends run on its core.
  paced_console(Port port, Sched& sched, console_options opts) noexcept
      : port_(static_cast<Port&&>(port)), sched_(&sched), console_(window_out(), opts) {}
  // Moved only while no send runs (a sink is built, then placed in its logger).
  paced_console(paced_console&& other) noexcept
      : port_(static_cast<Port&&>(other.port_)), sched_(other.sched_), console_(other.console_),
        cut_(other.cut_), unreported_(other.unreported_) {
    console_.out() = window_out();
  }
  paced_console& operator=(paced_console&&) = delete;

  // As console_sink's.
  void set_utc_offset(time::duration utc_minus_monotonic, time::instant since) noexcept {
    console_.set_utc_offset(utc_minus_monotonic, since);
  }
  void set_approximate_utc_offset(time::duration utc_minus_monotonic, time::instant since) noexcept
    requires Marks
  {
    console_.set_approximate_utc_offset(utc_minus_monotonic, since);
  }
  void clear_utc_offset(time::instant since) noexcept { console_.clear_utc_offset(since); }

  // Sends `rec`'s line (after the notice of cut lines, if any), suspending while the port's
  // FIFO is full. Never throws: a line that cannot go out is cut and counted.
  vtr::task<void> send(const record& rec, io::cancel_token stop);
  // As console_sink's: whether send has a line for `rec` (a queue asks it, queued.hpp).
  [[nodiscard]] bool prints(const record& rec) const noexcept { return console_.prints(rec); }

  // Lines cut short since construction (the header comment).
  [[nodiscard]] std::uint64_t cut_lines() const noexcept { return cut_; }
  [[nodiscard]] Port& port() noexcept { return port_; }

private:
  // Renders the next part to send into window_: the notice while `notice`, else the line's
  // bytes from `from`.
  void render(const record& rec, bool notice, std::size_t from) noexcept;
  // The console sink's output over this sink's window_.
  Out window_out() noexcept {
    if constexpr (std::same_as<Out, text_target>)
      return text_target(window_);
    else
      return Out{&window_};
  }

  Port port_;
  Sched* sched_;
  detail::line_window window_;       // the part being sent; render fills it
  console_sink<Out, Marks> console_; // renders into window_
  std::uint64_t cut_ = 0;            // lines cut short since construction; send counts them
  std::uint64_t unreported_ = 0;     // of those, not yet in a notice; a notice sent clears it
};

template <paced_port Port, io::timer_service Sched, bool Marks, detail::paced_output Out>
void paced_console<Port, Sched, Marks, Out>::render(const record& rec, bool notice,
                                                    std::size_t from) noexcept {
  window_.reset(from);
  if (!notice) {
    console_.write(rec);
    return;
  }
  if (port_.line_unfinished())
    window_.write("\n");
  window_.write("log: ");
  write_unsigned(window_, unreported_);
  window_.write(unreported_ == 1 ? " console line cut short\n" : " console lines cut short\n");
}

template <paced_port Port, io::timer_service Sched, bool Marks, detail::paced_output Out>
vtr::task<void> paced_console<Port, Sched, Marks, Out>::send(const record& rec,
                                                             io::cancel_token stop) {
  bool notice = unreported_ != 0;
  std::size_t from = 0;
  unsigned idle = 0;
  unsigned restarts = 0;
  bool open = false; // part of this line went out, and not its end
  for (;;) {
    render(rec, notice, from);
    const std::string_view part = window_.held();
    std::size_t at = 0;
    bool cut = false;
    bool ended = false; // a synchronous write ended the line before its end went out
    while (at < part.size()) {
      if (open && !port_.line_unfinished()) {
        ended = true;
        break;
      }
      const std::size_t took = port_.write_some(part.substr(at));
      at += took;
      if (took != 0) {
        open = part[at - 1] != '\n';
        idle = 0;
      }
      if (at == part.size())
        break;
      if (took == 0 && ++idle == stall_drains) {
        cut = true;
        break;
      }
      co_await io::pause_until(*sched_, sched_->now() + Port::fifo_drain, stop);
      if (stop.requested()) {
        cut = true;
        break;
      }
    }
    if (ended) { // the line again from its start, unless only its end was left
      open = false;
      // A message's own control characters are escaped (vtr/log/text.hpp): CR and LF are
      // the line's end.
      const bool only_end_left =
          part.substr(at).find_first_not_of("\r\n") == std::string_view::npos;
      if (!only_end_left && restarts == line_restarts)
        cut = true;
      else if (!only_end_left) {
        ++restarts;
        from = 0;
        continue;
      }
    }
    if (cut) {
      ++cut_;
      ++unreported_;
      co_return;
    }
    if (!window_.last()) {
      from += console_chunk;
      continue;
    }
    if (!notice)
      co_return;
    notice = false; // the notice went out: the line next
    unreported_ = 0;
    from = 0;
  }
}

} // namespace vtr::log
