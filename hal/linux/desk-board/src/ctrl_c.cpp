#include <vtr/desk/ctrl_c.hpp>

#include <array>
#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <sys/eventfd.h>
#include <thread>
#include <unistd.h>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/desk/detail/own_room.hpp>
#include <vtr/desk/error.hpp>
#include <vtr/io/slot_awaiter.hpp>

namespace vtr::desk {

namespace {

constexpr std::array signals{SIGINT, SIGTERM};
constexpr int nobody = 0;

// The eventfds to ring, each with 1 added. The handler reads them, on whichever thread Linux
// chooses, and `ringing` says on how many.
std::array<std::atomic<int>, 16> bells{};
std::atomic<int> ringing = 0;
static_assert(std::atomic<int>::is_always_lock_free);

std::mutex changing; // guards the two below, and the changes of `bells`
int count = 0;       // of the ctrl_c objects
std::array<struct ::sigaction, signals.size()> before{}; // what the process did with each

void ring_all(int) noexcept {
  const int kept = errno;
  const std::uint64_t once = 1;
  ++ringing;
  for (const int signal : signals) { // the next of either ends the process
    struct ::sigaction now{};
    ::sigaction(signal, nullptr, &now);
    if (now.sa_handler == &ring_all)
      std::signal(signal, SIG_DFL);
  }
  for (const std::atomic<int>& bell : bells)
    if (const int to = bell.load(); to != nobody)
      (void)!::write(to - 1, &once, sizeof once);
  --ringing;
  errno = kept;
}

void take_signals() noexcept {
  struct ::sigaction ours{};
  ours.sa_handler = &ring_all;
  ours.sa_flags = SA_RESTART;
  for (std::size_t i = 0; i < signals.size(); ++i) {
    ::sigaction(signals[i], nullptr, &before[i]);
    if (before[i].sa_handler != SIG_IGN)
      ::sigaction(signals[i], &ours, nullptr);
  }
}

// A handler that the program has set meanwhile stays.
void give_signals_back() noexcept {
  for (std::size_t i = 0; i < signals.size(); ++i) {
    struct ::sigaction now{};
    ::sigaction(signals[i], nullptr, &now);
    if (now.sa_handler == &ring_all || now.sa_handler == SIG_DFL) // the latter after a press
      ::sigaction(signals[i], &before[i], nullptr);
  }
}

} // namespace

ctrl_c::ctrl_c(uring::ring& ring) : ring_(&ring), bell_(::eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK)) {
  if (bell_ < 0)
    vtr::raise<vtr::io_failure>(error::no_room);
  try {
    waits_ = wait_for_it();
    waits_.handle().resume(); // to its wait in the ring
    if (waits_.handle().done())
      vtr::raise<vtr::io_failure>(error::no_room); // where there was none for it
    const std::scoped_lock guard(changing);
    std::size_t place = 0;
    while (place < bells.size() && bells[place].load() != nobody)
      ++place;
    if (place == bells.size())
      vtr::raise<vtr::io_failure>(error::no_room);
    bells[place].store(bell_ + 1);
    if (count++ == 0)
      take_signals();
  } catch (...) {
    waits_ = {};
    ring.close_fd(bell_);
    throw;
  }
}

ctrl_c::~ctrl_c() {
  {
    const std::scoped_lock guard(changing);
    if (--count == 0)
      give_signals_back();
    for (std::atomic<int>& bell : bells)
      if (bell.load() == bell_ + 1)
        bell.store(nobody);
    while (ringing.load() != 0) // on another thread, which may have seen this one's just before
      std::this_thread::yield();
    if (count == 0) // and may have set SIG_DFL over what was given back
      give_signals_back();
  }
  waits_ = {}; // cancels its read, whose buffer goes with it
  ring_->close_fd(bell_);
}

task<void> ctrl_c::wait_for_it() {
  const auto rung = co_await io::slot_awaiter<uring::read_ops>(
      *ring_, detail::own_room(sizeof(std::uint64_t)), bell_, io::cancel_token{});
  if (rung.status)
    pressed_.request_cancel();
}

} // namespace vtr::desk
