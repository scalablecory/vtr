// What a system_network has of the console: Ctrl-C, and lines for the person there. In a file of
// its own, so that a program that asks for neither has no signal handler and no printf.
#include <array>
#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <poll.h>
#include <string_view>
#include <sys/eventfd.h>
#include <unistd.h>
#include <vtr/buffer/lease.hpp>
#include <vtr/io/error.hpp>
#include <vtr/net/system_network.hpp>
#include <vtr/uring/ring.hpp>

namespace vtr::net {

namespace {

// Of the process: signals are. The descriptor is opened once and stays, since a signal handler
// may be writing to it whenever it would be closed.
std::atomic<int> bell = -1;
static_assert(std::atomic<int>::is_always_lock_free); // the handler reads it
std::mutex guard;                                     // of `waiting`, and of who sets the handler
unsigned waiting = 0;                                 // calls of ctrl_c

constexpr std::array ends = {SIGINT, SIGTERM};

void ring() noexcept {
  const std::uint64_t one = 1;
  (void)!::write(bell.load(std::memory_order_relaxed), &one, sizeof one);
}

void pressed(int) noexcept;

// The signals do again what they do by themselves, where they are ours. Also in the handler.
void give_back() noexcept {
  for (const int signal : ends) {
    struct ::sigaction now{};
    if (::sigaction(signal, nullptr, &now) != 0 || now.sa_handler != &pressed)
      continue;
    now.sa_handler = SIG_DFL;
    (void)::sigaction(signal, &now, nullptr);
  }
}

void pressed(int) noexcept {
  const int before = errno;
  give_back(); // the next one ends the program
  ring();
  errno = before;
}

// One call that waits. The first takes the signals, but for one that is ignored (nohup) or that
// the program handles itself; the last gives them back.
class listener {
public:
  // Throws: out_of_space (no_descriptors, no_buffer_space).
  listener() {
    const std::scoped_lock lock(guard);
    if (bell < 0) {
      const int made = ::eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
      if (made < 0)
        io::raise_failure(uring::from_errno(errno));
      bell = made;
    }
    if (waiting++ != 0)
      return;
    std::uint64_t old = 0; // rung as the last one stopped listening
    (void)!::read(bell, &old, sizeof old);
    for (const int signal : ends) {
      struct ::sigaction now{};
      if (::sigaction(signal, nullptr, &now) != 0 || now.sa_handler != SIG_DFL)
        continue;
      now.sa_handler = &pressed;
      now.sa_flags = SA_RESTART;
      (void)::sigaction(signal, &now, nullptr);
    }
  }
  ~listener() {
    const std::scoped_lock lock(guard);
    if (--waiting == 0)
      give_back();
    else if (heard)
      ring(); // for the others, one after the other
  }
  listener(const listener&) = delete;
  listener& operator=(const listener&) = delete;

  bool heard = false;
};

// While it lives, a write to a pipe whose reader has gone is an error and not SIGPIPE, which
// ends the program. For this thread alone: what the program itself has set stays.
class without_sigpipe {
public:
  without_sigpipe() noexcept {
    ::sigset_t pending;
    ::sigemptyset(&pending);
    (void)::sigpending(&pending);
    was_pending_ = ::sigismember(&pending, SIGPIPE) == 1;
    ::sigemptyset(&pipe_);
    ::sigaddset(&pipe_, SIGPIPE);
    (void)::pthread_sigmask(SIG_BLOCK, &pipe_, &before_);
  }
  ~without_sigpipe() {
    const ::timespec no_time{};
    if (!was_pending_) // one that came meanwhile is ours
      while (::sigtimedwait(&pipe_, nullptr, &no_time) < 0 && errno == EINTR) {
      }
    (void)::pthread_sigmask(SIG_SETMASK, &before_, nullptr);
  }
  without_sigpipe(const without_sigpipe&) = delete;
  without_sigpipe& operator=(const without_sigpipe&) = delete;

private:
  ::sigset_t pipe_, before_;
  bool was_pending_;
};

} // namespace

task<bool> system_network::ctrl_c(io::cancel_token stop) {
  listener self;
  std::array<std::byte, sizeof(std::uint64_t)> count{};
  const auto got =
      co_await io::slot_awaiter<uring::read_ops>{ring_, lease::borrow(count), bell.load(), stop};
  if (!got.status && got.status.error() != io::error::canceled)
    io::raise_failure(got.status.error());
  self.heard = got.status.has_value();
  co_return self.heard;
}

void system_network::tell(std::string_view line) noexcept {
  ::pollfd out{.fd = STDOUT_FILENO, .events = POLLOUT, .revents = 0};
  if (::poll(&out, 1, 0) == 0)
    return; // a pipe or a terminal that nobody reads: the loop does not wait for it
  const without_sigpipe quiet;
  std::printf("%.*s\n", static_cast<int>(line.size()), line.data());
  std::fflush(stdout);
}

} // namespace vtr::net
