// A scanner reads pages faster than the disk writes them. No more than two pages wait in
// memory between the two; then the scanner waits.
#include <cstdio>
#include <vtr/coro/when_all.hpp>
#include <vtr/exec/launch.hpp>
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
    co_await ex.sleep_for(10_ms);
    page next{number};
    if (!co_await out.send(next))
      co_return; // nobody saves any more, and `next` is still ours
    std::printf("%3d ms: page %d scanned\n", ms(ex), number);
  }
  out.close(); // no more pages
}

task<void> save(exec::executor& ex, tray& in) {
  while (const auto next = co_await in.receive()) {
    co_await ex.sleep_for(50_ms);
    std::printf("%3d ms:    page %d saved\n", ms(ex), next->number);
  }
}

task<void> copy(exec::executor& ex) {
  tray between(ex);
  co_await when_all(scan(ex, between, 6), save(ex, between));
}
// guide: end

int main() {
  sim::world world;
  exec::run(world, copy);
}
