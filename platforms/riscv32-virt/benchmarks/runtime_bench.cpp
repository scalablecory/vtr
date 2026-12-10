// Costs on the constrained profile, timed in the guest by the platform clock:
// - a clock read (mtime's two words, read and checked, and the conversion);
// - a task switch through the executor (yield);
// - a coroutine frame from the default pool and back;
// - memcpy of 256 bytes.
// Under TCG these are emulator costs, not a Hazard3's. They are comparable between
// runs on one host and catch a regression of an order of magnitude.
#include <vtr/exec/event_loop.hpp>
#include <vtr/platform/platform.hpp>

#include <cstring>

namespace {
using namespace vtr;

volatile std::uint64_t sink = 0;

void report(const char* what, time::duration d, unsigned n) {
  const auto ps = static_cast<unsigned long long>(d.ns) * 1000 / n;
  platform::print("%-28s %8llu.%01llu ns\n", what, ps / 1000, (ps % 1000) / 100);
}

task<void> yielder(exec::executor& ex, unsigned n) {
  for (unsigned i = 0; i < n; ++i)
    co_await ex.yield();
}
task<int> leaf(int v) { co_return v + 1; }
task<void> framer(unsigned n) {
  int s = 0;
  for (unsigned i = 0; i < n; ++i)
    s += co_await leaf(static_cast<int>(i));
  sink = static_cast<std::uint64_t>(s);
}
} // namespace

int vtr::platform::app_main() noexcept {
  platform::clock clock;
  constexpr unsigned n = 20'000;
  auto t0 = clock.now();
  for (unsigned i = 0; i < n; ++i)
    sink = sink + static_cast<std::uint64_t>(clock.now().ns);
  report("clock read", clock.now() - t0, n);

  exec::fixed_executor<4> ex{time::clock_ref(clock)};
  platform::idle_source idle;
  t0 = clock.now();
  exec::run(ex, yielder(ex, n), idle);
  report("task switch (yield)", clock.now() - t0, n);

  t0 = clock.now();
  exec::run(ex, framer(n), idle);
  report("frame allocate and free", clock.now() - t0, n);

  alignas(4) static char a[256], b[256];
  t0 = clock.now();
  for (unsigned i = 0; i < n; ++i) {
    a[i % 256] = static_cast<char>(i);
    std::memcpy(b, a, sizeof a);
  }
  sink = sink + static_cast<unsigned char>(b[7]);
  report("memcpy 256 B", clock.now() - t0, n);

  const auto f = platform::default_frames();
  const bool ok = f.in_use == 0 && f.allocations >= n;
  platform::print(ok ? "runtime bench ok\n" : "runtime bench FAILED\n");
  return ok ? 0 : 1;
}
