// Six pages to download from a site that wants no more than two requests at a time.
#include <cstdio>
#include <vtr/exec/launch.hpp>
#include <vtr/exec/with_scope.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/sync/sync.hpp>

using namespace vtr;

task<void> download(exec::executor& ex, sync::semaphore& site, int page) {
  const auto turn = co_await site.take(); // waits until fewer than two are at it
  co_await ex.sleep_for(100_ms);          // stands in for the network
  std::printf("%d ms: page %d\n", static_cast<int>(ex.now().ns / 1'000'000), page);
} // `turn` ends, and the next page has it

task<void> download_all(exec::executor& ex) {
  sync::semaphore site(ex, 2);
  co_await exec::with_scope([&](exec::open_scope& pages) {
    for (int page = 1; page <= 6; ++page)
      pages.start(download(ex, site, page));
  });
}

int main() {
  sim::world world; // a simulated clock, so that this program is done at once
  exec::run(world, download_all);
}
