// simulation: deterministic virtual time. The world is the executor's event source and its
// clock; when every task is waiting, time jumps to the next deadline, so a day of timers
// runs in milliseconds, and the same seed replays the same run (the simulated twin of every
// composition is built on this, with simulated links and devices).
#include <cstdio>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/sim/world.hpp>

using namespace vtr;

namespace {
// A periodic job with jitter from the world's seeded generator, like a DHCP renewal.
task<void> renewer(exec::executor& ex, sim::world& w, int& renewals) {
  for (int i = 0; i < 48; ++i) {
    co_await ex.sleep_for(time::seconds(30 * 60) +
                          time::seconds(static_cast<std::int64_t>(w.random().below(60))));
    ++renewals;
  }
}

std::uint64_t run(std::uint64_t seed, int& renewals) {
  sim::world w(seed);
  sim::virtual_clock clock(w);
  exec::fixed_executor<8> ex{time::clock_ref(clock)};
  int events = 0;
  w.after(time::seconds(12 * 3600), [&events] { ++events; }); // an external event, like a link flap
  exec::run(ex, renewer(ex, w, renewals), w);
  return static_cast<std::uint64_t>(w.now().ns) + static_cast<std::uint64_t>(events);
}
} // namespace

int main() {
  int a = 0, b = 0;
  const std::uint64_t first = run(7, a), again = run(7, b);
  std::printf("%d renewals over %.2f virtual hours; the same seed again: %s\n", a,
              static_cast<double>(first) / 3.6e12,
              first == again && a == b ? "identical" : "differs");
  return first == again ? 0 : 1;
}
