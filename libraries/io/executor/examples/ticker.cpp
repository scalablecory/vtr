// Three tasks ticking at different rates on one executor, driven by a real clock. The
// blocking source here is a tiny sleeper; with I/O it would be the io_uring ring.
#include <chrono>
#include <cstdio>
#include <thread>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/scope.hpp>

namespace {
struct real_clock {
  vtr::time::instant now() const noexcept {
    const auto since_start = std::chrono::steady_clock::now().time_since_epoch();
    return vtr::time::instant{std::chrono::nanoseconds(since_start).count()};
  }
};
struct sleeper {
  bool poll() noexcept { return false; }
  void wait(vtr::time::instant deadline) noexcept {
    const auto left = deadline - real_clock{}.now();
    std::this_thread::sleep_for(std::chrono::nanoseconds(left.ns));
  }
};

vtr::task<void> tick(vtr::exec::executor& ex, const char* name, vtr::time::duration every, int n) {
  for (int i = 0; i < n; ++i) {
    co_await ex.sleep_for(every);
    std::printf("%s %d\n", name, i);
  }
}

vtr::task<void> app(vtr::exec::executor& ex) {
  vtr::exec::task_scope s(ex);
  s.spawn(tick(ex, "fast", vtr::time::milliseconds(50), 6));
  s.spawn(tick(ex, "slow", vtr::time::milliseconds(120), 2));
  co_await s.join();
}
} // namespace

int main() {
  real_clock c;
  sleeper sl;
  vtr::exec::executor ex{vtr::time::clock_ref(c)};
  vtr::exec::run(ex, app(ex), sl);
  std::printf("live tasks %zu, timers fired %llu\n",
              static_cast<std::size_t>(ex.stats().live_tasks),
              static_cast<unsigned long long>(ex.stats().timers_fired));
}
