// A scanner reads pages faster than the disk writes them. No more than two pages wait in
// memory between the two; then the scanner waits.
#include <cstdio>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/sync/sync.hpp>

using namespace vtr;

int ms(const exec::executor& ex) { return static_cast<int>(ex.now().ns / 1'000'000); }

// guide: tasks
struct page {
  int number;
};
using tray = sync::channel<page, 2>;

task<void> scan(exec::executor& ex, tray& out, int pages) {
  for (int number = 1; number <= pages; ++number) {
    co_await ex.sleep_for(time::milliseconds(10));
    co_await out.send(page{number});
    std::printf("%3d ms: page %d scanned\n", ms(ex), number);
  }
  out.close(); // no more pages
}

task<void> save(exec::executor& ex, tray& in) {
  while (const auto next = co_await in.receive()) {
    co_await ex.sleep_for(time::milliseconds(50));
    std::printf("%3d ms:    page %d saved\n", ms(ex), next->number);
  }
}

task<void> copy(exec::executor& ex) {
  tray between(ex);
  exec::task_scope both(ex);
  both.spawn(scan(ex, between, 6));
  both.spawn(save(ex, between));
  co_await both.join();
}
// guide: end

int main() {
  sim::world world;
  sim::virtual_clock clock(world);
  exec::executor ex{time::clock_ref(clock)};
  exec::run(ex, copy(ex), world);
}
