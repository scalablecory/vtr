// fd_out and options_for over write(2), isatty(3) and getenv(3); contracts in
// vtr/log/linux.hpp.
#include <vtr/log/linux.hpp>

#include <cerrno>
#include <cstdlib>
#include <unistd.h>

namespace vtr::log::linux_stderr {

fd_out::fd_out(int fd) noexcept : fd_(fd), terminal_(::isatty(fd) == 1) {}

bool fd_out::put(std::string_view piece) noexcept {
  while (!piece.empty()) {
    const ssize_t n = ::write(fd_, piece.data(), piece.size());
    if (n > 0) {
      piece.remove_prefix(static_cast<std::size_t>(n));
      started_ = true;
      continue;
    }
    if (n < 0 && errno == EINTR)
      continue;
    ++failures_; // an error, or a write of nothing: drop the rest rather than spin
    return false;
  }
  return true;
}

void fd_out::write(std::string_view piece) noexcept {
  const bool ends_line = !piece.empty() && piece.back() == '\n';
  if (!dropping_ && !put(piece))
    dropping_ = true;
  if (!ends_line)
    return;
  // The line ends here. When part of it was dropped after some of it went out, it is
  // ended anyway: a colour reset (on a terminal) and the newline the dropped part held.
  if (dropping_ && started_)
    (void)put(terminal_ ? std::string_view("\x1b[0m\n") : std::string_view("\n"));
  dropping_ = false;
  started_ = false;
}

console_options options_for(int fd, time::instant uptime_origin) noexcept {
  return {.colors = colors_wanted(::isatty(fd) == 1, std::getenv("NO_COLOR")),
          .uptime_origin = uptime_origin};
}

} // namespace vtr::log::linux_stderr
