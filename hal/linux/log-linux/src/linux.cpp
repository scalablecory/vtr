// fd_out and options_for over write(2), isatty(3) and getenv(3); contracts in
// vtr/log/linux.hpp.
#include <vtr/log/linux.hpp>

#include <cerrno>
#include <cstdlib>
#include <unistd.h>

namespace vtr::log::linux_stderr {

void fd_out::write(std::string_view piece) noexcept {
  while (!piece.empty()) {
    const ssize_t n = ::write(fd_, piece.data(), piece.size());
    if (n > 0) {
      piece.remove_prefix(static_cast<std::size_t>(n));
      continue;
    }
    if (n < 0 && errno == EINTR)
      continue;
    ++failures_; // an error, or a write of nothing: drop the rest rather than spin
    return;
  }
}

console_options options_for(int fd, time::instant uptime_origin) noexcept {
  return {.colors = colors_wanted(::isatty(fd) == 1, std::getenv("NO_COLOR")),
          .uptime_origin = uptime_origin};
}

} // namespace vtr::log::linux_stderr
