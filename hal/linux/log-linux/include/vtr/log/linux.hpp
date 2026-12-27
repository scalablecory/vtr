// The log console's Linux side (decision 0108 item 23): an output to a file descriptor
// (stderr by default) for `log::console_sink`, and the colour decision: colours when the
// descriptor is a terminal (isatty) and NO_COLOR is unset or empty (no-color.org).
//
//   using console = log::console_sink<log::linux_stderr::fd_out>;
//   console c(log::linux_stderr::fd_out{}, log::linux_stderr::stderr_options(clock.now()));
//
// fd_out::write is `noexcept` and never fails its caller (logging is not the caller's
// failure, decision 0096): it writes the whole piece, retrying a partial write and EINTR;
// any other failure (EPIPE, EBADF, EAGAIN on a non-blocking descriptor) is counted and
// drops the rest of the line: that piece's rest and every later piece up to the one that
// ends with a newline (the console sink's last piece of each line). A line cut that way
// after some of it went out is ended anyway, with SGR 0 on a terminal (so a colour the
// dropped part would have reset does not leak) and a newline, in one write that is
// itself counted when it fails. Each line dropped in whole or in part is counted
// (`dropped_lines`), and the next line that can be written is preceded by a notice of
// how many were lost since the last one ("log: 12 lines dropped: the output was not
// ready", a line of its own, never coloured).
//
// `fd_out(fd)` writes as the descriptor is: a blocking descriptor blocks the caller (the
// drain, and with it the drain's core) while the terminal or pipe is full. A host whose
// drain shares its core with other work uses `fd_out::never_blocking(fd)`, which never
// waits for a reader: on a pipe, FIFO or terminal it writes through an open file
// description of its own with O_NONBLOCK (opened from /proc/self/fd, so the description
// the process shares with its parent keeps its flags), on a socket through send(2) with
// MSG_DONTWAIT; a full one drops the line. A regular file or block device is written as
// it is (its writes wait on the disk, never on a reader). When that reopen fails
// (another user's pipe or terminal, or no /proc), each write to the shared descriptor asks
// first whether there is room, and drops the line when there is none. It can then wait only
// when somebody else takes the room in between, or a terminal has less than the piece needs;
// `blocks()` is true for that.
//
// No write raises SIGPIPE, whatever the program does about it: the reader that has gone is
// EPIPE, a failure like the others. On a socket MSG_NOSIGNAL sees to that. On a pipe or
// FIFO the writing thread holds the signal back during the write and takes away the one
// that its own write raised. One that was waiting already, somebody else's, stays.
//
// A program that wants a log and no parts takes `console_logger` (vtr/log/system.hpp).
#pragma once

#include <cstdint>
#include <string_view>
#include <vtr/log/console.hpp>
#include <vtr/time/time.hpp>

namespace vtr::log::linux_stderr {

// A console output to a file descriptor.
class fd_out {
public:
  // `fd` is the caller's; fd_out never closes it. What it is (a terminal, a pipe, a socket)
  // is read here.
  explicit fd_out(int fd = 2) noexcept;
  // An output to `fd` that never waits for its reader (the header comment). `fd` is the
  // caller's and must outlive the output; a description it opens is its own and closed
  // with it.
  [[nodiscard]] static fd_out never_blocking(int fd = 2) noexcept;
  fd_out(fd_out&& other) noexcept;
  fd_out& operator=(fd_out&& other) noexcept;
  ~fd_out();

  // Writes all of `piece`, or counts a failure and drops the rest of its line (the
  // header comment).
  void write(std::string_view piece) noexcept;
  // The descriptor written: the caller's, or the one never_blocking opened.
  [[nodiscard]] int fd() const noexcept { return fd_; }
  // Writes that failed (each dropped the rest of its line, or was a cut line's end).
  [[nodiscard]] std::uint64_t failures() const noexcept { return failures_; }
  // Lines dropped in whole or in part since construction.
  [[nodiscard]] std::uint64_t dropped_lines() const noexcept { return dropped_; }
  // Whether a write may wait for the reader: false for never_blocking's output on a pipe,
  // FIFO, terminal or socket.
  [[nodiscard]] bool blocks() const noexcept { return blocks_; }

private:
  // How put writes: write(2); the same with SIGPIPE held back; send(2) without SIGPIPE; and
  // that without waiting.
  enum class via : std::uint8_t { write, pipe, send, send_at_once };
  // What writes to `fd` without a signal, and waits as the descriptor does.
  static via way_to(int fd) noexcept;
  fd_out(int fd, bool owned, via how, bool blocks) noexcept;
  // Writes all of `piece`; false (counted) when a write failed.
  bool put(std::string_view piece) noexcept;
  // Before a line: the notice of the lines dropped since the last one, if any; false
  // when it could not be written (the line is then dropped too).
  bool report_drops() noexcept;
  void release() noexcept;

  int fd_;
  bool owned_;            // fd_ is never_blocking's own description: closed with this
  via how_;               // by what fd_ is
  bool blocks_;           // see blocks()
  bool asks_ = false;     // look for room before each write, as fd_ may block
  bool terminal_;         // isatty(fd_) at construction: a cut line ends with SGR 0
  bool dropping_ = false; // a write of this line failed: drop its pieces to its end
  bool started_ = false;  // some of this line went out
  bool in_line_ = false;  // a piece of this line was given (the notice goes before it)
  std::uint64_t failures_ = 0;
  std::uint64_t dropped_ = 0;    // lines dropped in whole or in part; write counts them
  std::uint64_t unreported_ = 0; // of those, not yet in a notice; report_drops clears it
};

// The colour rule alone: colours when `is_terminal` and `no_color` (NO_COLOR's value,
// null when unset) is null or empty.
[[nodiscard]] constexpr bool colors_wanted(bool is_terminal, const char* no_color) noexcept {
  return is_terminal && (no_color == nullptr || no_color[0] == '\0');
}

// Console options for `fd`: colours by colors_wanted(isatty(fd), getenv("NO_COLOR")),
// uptime counted from `uptime_origin` (the process's start, read on the logger's clock).
[[nodiscard]] console_options options_for(int fd, time::instant uptime_origin) noexcept;
[[nodiscard]] inline console_options stderr_options(time::instant uptime_origin) noexcept {
  return options_for(2, uptime_origin);
}

} // namespace vtr::log::linux_stderr
