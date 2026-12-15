// The log console's Linux side (decision 0108 item 23): an output to a file descriptor
// (stderr by default) for `log::console_sink`, and the colour decision: colours when the
// descriptor is a terminal (isatty) and NO_COLOR is unset or empty (no-color.org).
//
//   using console = log::console_sink<log::linux_stderr::fd_out>;
//   console c(log::linux_stderr::fd_out{}, log::linux_stderr::stderr_options(clock.now()));
//
// fd_out::write is `noexcept` and never fails its caller (logging is not the caller's
// failure, decision 0096): it writes the whole line, retrying a partial write and EINTR;
// any other failure (EPIPE, EBADF, EAGAIN on a non-blocking descriptor) drops the rest of
// the line and is counted. A blocking descriptor may block the drain while the terminal
// is slow; the drain, not the logging call site, waits.
#pragma once

#include <cstdint>
#include <string_view>
#include <vtr/log/console.hpp>
#include <vtr/time/time.hpp>

namespace vtr::log::linux_stderr {

// A console output to a file descriptor.
class fd_out {
public:
  // `fd` is the caller's; fd_out never closes it.
  explicit fd_out(int fd = 2) noexcept : fd_(fd) {}
  // Writes all of `s`, or counts a failure and drops the rest.
  void write(std::string_view piece) noexcept;
  [[nodiscard]] int fd() const noexcept { return fd_; }
  // Writes that failed (each dropped what was left of its piece).
  [[nodiscard]] std::uint64_t failures() const noexcept { return failures_; }

private:
  int fd_;
  std::uint64_t failures_ = 0;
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
