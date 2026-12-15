// fd_out and options_for over write(2), send(2), open(2), isatty(3) and getenv(3);
// contracts in vtr/log/linux.hpp.
#include <vtr/log/linux.hpp>

#include <cerrno>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

namespace vtr::log::linux_stderr {

fd_out::fd_out(int fd) noexcept : fd_out(fd, false, via::write, true) {}

fd_out::fd_out(int fd, bool owned, via how, bool blocks) noexcept
    : fd_(fd), owned_(owned), how_(how), blocks_(blocks), terminal_(::isatty(fd) == 1) {}

fd_out fd_out::never_blocking(int fd) noexcept {
  struct ::stat st{};
  if (::fstat(fd, &st) != 0)
    return fd_out(fd); // not open: each write fails and is counted
  if (S_ISREG(st.st_mode) || S_ISBLK(st.st_mode))
    return fd_out(fd, false, via::write, false);
  if (S_ISSOCK(st.st_mode))
    return fd_out(fd, false, via::send, false);
  // A pipe, FIFO or terminal: a description of its own, so O_NONBLOCK leaves the shared
  // one (the parent's, a shell's) as it was.
  char path[32];
  std::snprintf(path, sizeof path, "/proc/self/fd/%d", fd);
  const int own = ::open(path, O_WRONLY | O_NONBLOCK | O_CLOEXEC | O_NOCTTY);
  if (own < 0)
    return fd_out(fd);
  return fd_out(own, true, via::write, false);
}

fd_out::fd_out(fd_out&& other) noexcept
    : fd_(other.fd_), owned_(other.owned_), how_(other.how_), blocks_(other.blocks_),
      terminal_(other.terminal_), dropping_(other.dropping_), started_(other.started_),
      in_line_(other.in_line_), failures_(other.failures_), dropped_(other.dropped_),
      unreported_(other.unreported_) {
  other.owned_ = false;
}

fd_out& fd_out::operator=(fd_out&& other) noexcept {
  if (this != &other) {
    release();
    fd_ = other.fd_;
    owned_ = other.owned_;
    how_ = other.how_;
    blocks_ = other.blocks_;
    terminal_ = other.terminal_;
    dropping_ = other.dropping_;
    started_ = other.started_;
    in_line_ = other.in_line_;
    failures_ = other.failures_;
    dropped_ = other.dropped_;
    unreported_ = other.unreported_;
    other.owned_ = false;
  }
  return *this;
}

fd_out::~fd_out() { release(); }

void fd_out::release() noexcept {
  if (owned_)
    ::close(fd_);
  owned_ = false;
}

bool fd_out::put(std::string_view piece) noexcept {
  while (!piece.empty()) {
    const ssize_t n = how_ == via::send
                          ? ::send(fd_, piece.data(), piece.size(), MSG_DONTWAIT | MSG_NOSIGNAL)
                          : ::write(fd_, piece.data(), piece.size());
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

bool fd_out::report_drops() noexcept {
  if (unreported_ == 0)
    return true;
  char text[96] = "log: "; // 5 + at most 20 digits + the tail's 41
  char* at = text + 5;
  at = std::to_chars(at, text + 25, unreported_).ptr;
  const std::string_view tail = unreported_ == 1 ? " line dropped: the output was not ready\n"
                                                 : " lines dropped: the output was not ready\n";
  for (const char c : tail)
    *at++ = c;
  const bool sent = put(std::string_view(text, static_cast<std::size_t>(at - text)));
  started_ = false; // the notice is a line of its own
  if (sent)
    unreported_ = 0;
  return sent;
}

void fd_out::write(std::string_view piece) noexcept {
  const bool ends_line = !piece.empty() && piece.back() == '\n';
  if (!in_line_) {
    in_line_ = true;
    if (!report_drops())
      dropping_ = true;
  }
  if (!dropping_ && !put(piece))
    dropping_ = true;
  if (!ends_line)
    return;
  // The line ends here. When part of it was dropped after some of it went out, it is
  // ended anyway: a colour reset (on a terminal) and the newline the dropped part held.
  if (dropping_) {
    ++dropped_;
    ++unreported_;
    if (started_)
      (void)put(terminal_ ? std::string_view("\x1b[0m\n") : std::string_view("\n"));
  }
  dropping_ = false;
  started_ = false;
  in_line_ = false;
}

console_options options_for(int fd, time::instant uptime_origin) noexcept {
  return {.colors = colors_wanted(::isatty(fd) == 1, std::getenv("NO_COLOR")),
          .uptime_origin = uptime_origin};
}

} // namespace vtr::log::linux_stderr
