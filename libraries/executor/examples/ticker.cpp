// Three tasks ticking at different rates on one executor, driven by a real clock. The
// blocking source here is a tiny sleeper; with I/O it would be the io_uring ring.
#include <cstdio>
#include <ctime>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/scope.hpp>

namespace {
struct real_clock {
  vtr::time::instant now() const noexcept {
    ::timespec ts;
    ::clock_gettime(CLOCK_MONOTONIC, &ts);
    return vtr::time::instant{ts.tv_sec * 1'000'000'000LL + ts.tv_nsec};
  }
};
struct sleeper {
  bool poll() noexcept { return false; }
  void wait(vtr::time::instant deadline) noexcept {
    auto d = deadline - real_clock{}.now();
    if (d.ns > 0) {
      ::timespec ts{static_cast<time_t>(d.ns / 1'000'000'000),
                    static_cast<long>(d.ns % 1'000'000'000)};
      ::nanosleep(&ts, nullptr);
    }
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
  vtr::exec::fixed_executor<16> ex{vtr::time::clock_ref(c)};
  vtr::exec::run(ex, app(ex), sl);
  std::printf("live tasks %zu, timers fired %llu\n",
              static_cast<std::size_t>(ex.stats().live_tasks),
              static_cast<unsigned long long>(ex.stats().timers_fired));
}
