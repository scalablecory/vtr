// Two things that another thread does in a program whose port belongs to one: work that would
// block it, and Ctrl+C, for which Windows starts a thread.
#include <csignal>
#include <cstdio>
#include <exception>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <vtr/exec/event_loop.hpp>
#include <vtr/iocp/doorbell.hpp>

namespace io = vtr::io;
namespace iocp = vtr::iocp;

namespace {

// guide: elsewhere
// Runs `work` on a thread of its own, while the port's thread goes on.
template <class Work>
vtr::task<void> elsewhere(iocp::port& port, Work work) {
  std::exception_ptr failed;
  iocp::doorbell done = iocp::doorbell::open(port);
  {
    const std::jthread other([&] {
      try {
        work();
      } catch (...) {
        failed = std::current_exception();
      }
      done.ring();
    });
    co_await done.wait();
  } // joins the thread, so that nobody rings when the doorbell goes
  if (failed)
    std::rethrow_exception(failed);
}
// guide: end

// guide: ctrl_c
// Ends the wait of `pressed()` at Ctrl+C. One at a time in a program.
class ctrl_c {
public:
  explicit ctrl_c(iocp::port& port) : bell_(iocp::doorbell::open(port)) {
    const std::lock_guard hold(lock);
    current = &bell_;
    std::signal(SIGINT, &on_signal);
  }
  ctrl_c(const ctrl_c&) = delete;
  ctrl_c& operator=(const ctrl_c&) = delete;
  ~ctrl_c() {
    std::signal(SIGINT, SIG_DFL);
    const std::lock_guard hold(lock);
    current = nullptr;
  }
  auto pressed(io::cancel_token stop = {}) { return bell_.wait(stop); }

private:
  // On Windows a thread like any other, so it may lock.
  static void on_signal(int) {
    const std::lock_guard hold(lock);
    if (current != nullptr)
      current->ring();
  }
  static inline std::mutex lock;
  static inline iocp::doorbell* current = nullptr;
  iocp::doorbell bell_;
};
// guide: end

void cook() { std::this_thread::sleep_for(std::chrono::milliseconds(100)); }
void burn() { throw std::runtime_error("the soup is burnt"); }

// What the port's thread does all the time.
vtr::task<void> tick(vtr::exec::executor& loop, int& ticks, io::cancel_token stop) {
  while (!stop.requested()) {
    (void)co_await loop.sleep_for(vtr::time::milliseconds(5), stop);
    ++ticks;
  }
}
vtr::task<void> dinner(iocp::port& port, const int& ticks) {
  const int before = ticks;
  co_await elsewhere(port, cook);
  std::printf("the soup is ready, and the port's thread %s\n",
              ticks > before + 3 ? "went on meanwhile" : "stood still");
  try {
    co_await elsewhere(port, burn);
  } catch (const std::runtime_error& e) {
    std::printf("%s\n", e.what());
  }
}
vtr::task<void> until_ctrl_c(iocp::port& port, io::cancel_source& stop) {
  ctrl_c keys(port);
  // What Windows does at Ctrl+C: it calls the program's handler on a new thread.
  const std::jthread windows([] { std::raise(SIGINT); });
  co_await keys.pressed();
  std::puts("Ctrl+C: goodbye");
  stop.request_cancel();
}
vtr::task<void> evening(iocp::port& port, io::cancel_source& stop, const int& ticks) {
  co_await dinner(port, ticks);
  co_await until_ctrl_c(port, stop);
}

} // namespace

int main() {
  iocp::port port;
  iocp::monotonic_clock clock;
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  io::cancel_source stop;
  int ticks = 0;
  loop.spawn(tick(loop, ticks, stop.token()));
  vtr::exec::run(loop, evening(port, stop, ticks), port);
  vtr::exec::drain(loop, port);
}
