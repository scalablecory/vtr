// A program on every core: its threads, the doors that one of them keeps, the bells that wake the
// others, and how many cores this process may use.
#include <vtr/net/system_cores.hpp>

#include <array>
#include <atomic>
#include <cerrno>
#include <cinttypes>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <fcntl.h>
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <system_error>
#include <thread>
#include <unistd.h>
#include <vtr/buffer/lease.hpp>
#include <vtr/io/slot_awaiter.hpp>
#include <vtr/topology/linux.hpp>
#include <vtr/uring/ring.hpp>

namespace vtr::net {

namespace detail {

counted_bell::counted_bell() : fd_(::eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK)) {
  if (fd_ < 0)
    io::raise_failure(uring::from_errno(errno));
}
counted_bell::~counted_bell() { ::close(fd_); }
void counted_bell::ring() noexcept {
  const std::uint64_t one = 1;
  // EAGAIN only when the count is full, and then it has been rung.
  while (::write(fd_, &one, sizeof one) < 0 && errno == EINTR) {
  }
}

void linux_cores::drop(passed one) noexcept { ::close(one.fd); }

linux_cores::door::door(const io::ipv6_endpoint& at) : fd_(listening_socket(opens_ipv6(), at)) {
  const int flags = ::fcntl(fd_, F_GETFL);
  if (flags < 0 || ::fcntl(fd_, F_SETFL, flags | O_NONBLOCK) < 0) {
    const io::error why = uring::from_errno(errno);
    close();
    io::raise_failure(why);
  }
}
void linux_cores::door::close() noexcept {
  if (const int mine = std::exchange(fd_, -1); mine >= 0)
    ::close(mine);
}
std::expected<linux_cores::passed, io::error> linux_cores::door::accept() noexcept {
  for (;;) {
    // As for uring's streams: closed in a program that this one starts, and blocking.
    const int made = ::accept4(fd_, nullptr, nullptr, SOCK_CLOEXEC);
    if (made >= 0)
      return passed{made};
    if (errno == EAGAIN || errno == EWOULDBLOCK)
      return std::unexpected(would_wait);
    if (errno != EINTR)
      return std::unexpected(uring::from_errno(errno));
  }
}
io::ipv6_endpoint linux_cores::door::local_endpoint() const noexcept { return bound_to(fd_); }

task<void> linux_cores::bell::wait(system_network& net, io::cancel_token stop) {
  std::array<std::byte, sizeof(std::uint64_t)> count{};
  const auto got =
      co_await io::slot_awaiter<uring::read_ops>{net.ring(), lease::borrow(count), fd_, stop};
  // No room in the ring: the core looks for itself each millisecond until there is some.
  if (!got.status && got.status.error() != io::error::canceled)
    (void)co_await net.loop().sleep_for(time::milliseconds(1), stop);
}

linux_cores::sleep::sleep() = default;
linux_cores::sleep::~sleep() = default;
void linux_cores::sleep::wait(std::span<door* const> doors,
                              std::optional<time::duration> most) noexcept {
  watched_.assign(1, {.fd = fd_, .events = POLLIN, .revents = 0});
  for (const door* one : doors)
    watched_.push_back({.fd = one->fd_, .events = POLLIN, .revents = 0});
  ::timespec span{};
  if (most) {
    span.tv_sec = static_cast<std::time_t>(most->ns / 1'000'000'000);
    span.tv_nsec = static_cast<long>(most->ns % 1'000'000'000);
  }
  // A failure is as a wake: the keeper looks round and waits again.
  if (::ppoll(watched_.data(), watched_.size(), most ? &span : nullptr, nullptr) > 0 &&
      watched_[0].revents != 0) {
    std::uint64_t rung = 0;
    (void)!::read(fd_, &rung, sizeof rung);
  }
}

void linux_cores::tell_still_runs(std::size_t core) noexcept {
  std::fprintf(stderr,
               "net::run_on_every_core: core %zu still runs, 5 s after the stop: its program waits "
               "for something that does not listen to net.core().stop() or net.ctrl_c()\n",
               core);
}
void linux_cores::tell_dropped(std::uint64_t count, const io::ipv6_endpoint& at) noexcept {
  std::fprintf(stderr,
               "net::run_on_every_core: %" PRIu64 " connection%s to port %u closed unanswered: the "
               "program stopped listening as they came\n",
               count, count == 1 ? "" : "s", unsigned{at.port()});
}

void run_threads(doors<linux_cores>& all, void (*body)(void* with, std::size_t core) noexcept,
                 void* with) {
  const auto one = [&all, body, with](std::size_t core) noexcept {
    body(with, core);
    all.finished(core);
  };
  // No program begins before every core has its thread: one might wait for what another prepares.
  enum class gate : std::uint32_t { shut, open, never };
  std::atomic<gate> begins{gate::shut};
  std::vector<std::thread> threads;
  std::thread keeper;
  try {
    threads.reserve(all.cores() - 1);
    keeper = std::thread([&all] { all.keep(); });
    for (std::size_t core = 1; core < all.cores(); ++core)
      threads.emplace_back([&one, &begins, core]() noexcept {
        begins.wait(gate::shut, std::memory_order_acquire);
        if (begins.load(std::memory_order_acquire) == gate::open)
          one(core);
      });
  } catch (const std::system_error&) { // EAGAIN: a limit on threads, or no memory for its stack
    try {
      raise<out_of_space>(errc::no_space);
    } catch (...) {
      all.failed(std::current_exception());
    }
  } catch (...) {
    all.failed(std::current_exception());
  }
  const bool all_there = threads.size() + 1 == all.cores();
  begins.store(all_there ? gate::open : gate::never, std::memory_order_release);
  begins.notify_all();
  if (all_there) {
    one(0);
  } else {
    for (std::size_t core = 0; core < all.cores(); ++core)
      all.finished(core); // none begins
  }
  for (std::thread& each : threads)
    each.join();
  if (keeper.joinable()) {
    all.quit();
    keeper.join();
  }
}

} // namespace detail

std::size_t usable_cores() noexcept {
  const std::size_t may = topology::linux_sysfs::this_process_affinity().count();
  std::size_t count = may != 0 ? may : std::thread::hardware_concurrency();
  if (const auto time = topology::linux_sysfs::cpu_time())
    count = std::min(count, static_cast<std::size_t>(std::ceil(std::max(*time, 1.0))));
  return std::max<std::size_t>(count, 1);
}

} // namespace vtr::net
