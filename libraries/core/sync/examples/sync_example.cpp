// Six pages to download from a site that wants no more than two requests at a time.
#include <cstdio>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/sync/sync.hpp>

using namespace vtr;

task<void> download(exec::executor& ex, sync::semaphore& site, int page) {
  co_await site.acquire();
  co_await ex.sleep_for(time::milliseconds(100)); // stands in for the network
  std::printf("%d ms: page %d\n", static_cast<int>(ex.now().ns / 1'000'000), page);
  site.release();
}

task<void> download_all(exec::executor& ex) {
  sync::semaphore site(ex, 2);
  exec::task_scope pages(ex);
  for (int page = 1; page <= 6; ++page)
    pages.spawn(download(ex, site, page));
  co_await pages.join();
}

int main() {
  sim::world world; // a simulated clock, so that this program is done at once
  sim::virtual_clock clock(world);
  exec::executor ex{time::clock_ref(clock)};
  exec::run(ex, download_all(ex), world);
}
