// net::run_on_every_core on Hyper-V's interface without a network adapter (ctest
// every_core_hyperv_qemu), as QEMU has it: each processor sleeps on its own synthetic timer, by the
// one clock, each is woken for the end that another asks for, and all take a second program.
#include <cstddef>
#include <string_view>
#include <vtr/hyperv_board/board.hpp>
#include <vtr/net_config/every_core.hpp>
#include <vtr/platform/multicore_board.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/sync/guarded.hpp>

using namespace vtr;

namespace {

using board_type = platform::multicore<hyperv::board>;
static_assert(net::many_core_board<board_type>);

struct seen {
  int sleeps = 0, late = 0, early = 0, stopped = 0;
};

// The last core ends the program, and the others sleep until then.
task<void> sleep_and_end(auto& net, sync::guarded<seen>& all) {
  for (int i = 0; i < 20; ++i) {
    const time::instant until = net.loop().now() + time::milliseconds(5);
    (void)co_await net.loop().sleep_until(until);
    const time::instant now = net.loop().now();
    all.with([&](seen& it) {
      ++it.sleeps;
      it.early += now < until ? 1 : 0;
      it.late += now > until + time::seconds(1) ? 1 : 0;
    });
  }
  if (net.core().index() + 1 == net.core().count()) {
    (void)co_await net.loop().sleep_for(time::milliseconds(50));
    net.core().end_all();
  }
  const auto whole = co_await net.loop().sleep_for(time::seconds(30), net.core().stop());
  if (!whole)
    all.with([](seen& it) { ++it.stopped; });
}

} // namespace

int platform::app_main() noexcept try {
  board_type board([](std::string_view line) {
    write(line.data(), line.size());
    write("\n");
  });
  for (const char* which : {"first", "second"}) {
    sync::guarded<seen> all;
    net::run_on_every_core(
        board, {.hostname = "every-core"},
        [](auto& net, sync::guarded<seen>& it) { return sleep_and_end(net, it); }, all);
    const seen now = all.with([](seen& it) { return it; });
    print("every core: the %s program: %d sleeps, %d early, %d late, %d stopped\n", which,
          now.sleeps, now.early, now.late, now.stopped);
  }
  return 0;
} catch (const failure& failed) {
  print("every core: %s\n", failed.what());
  return 1;
}
