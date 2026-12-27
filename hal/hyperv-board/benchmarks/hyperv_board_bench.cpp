// What the board's own turn costs: the drivers' loop, the bus and the started adapter are asked for
// news, and there is none. An image does it after each interrupt and before each sleep. The host is
// the simulated one, which stands still; the processor's interrupts and hypercalls are not in it.
// What a frame costs is hyperv_netvsc_bench's.
#include <vtr/bench/bench.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/hyperv_board/testing/board.hpp>
#include <vtr/net/run.hpp>
#include <vtr/net_config/machine.hpp>
#include <vtr/net_config/testing/office.hpp>

namespace hv = vtr::hyperv;

BENCHMARK("board: a turn with an adapter and no news", n) {
  static vtr::net::testing::office office;
  static hv::testing::board board(office);
  static vtr::net::machine net(board, {.hostname = "pc"});
  vtr::net::run(net, [](auto& on) -> vtr::task<void> {
    while (!on.has_cable())
      (void)co_await on.loop().sleep_for(vtr::time::milliseconds(10));
  });
  VTR_ASSERT(board.card().link_up());
  bool any = false;
  for (std::uint64_t i = 0; i < n; ++i)
    any |= board.poll();
  vtr::bench::do_not_optimize(any);
}

VTR_BENCH_MAIN
