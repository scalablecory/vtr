// neighbors: what one look at a name costs. Each waiter takes one whenever something changes, and
// a program's page may take one for each visitor.
#include <vtr/bench/bench.hpp>
#include <vtr/neighbors/machine_name.hpp>
#include <vtr/net/run.hpp>
#include <vtr/net/testing/made_up_network.hpp>

using namespace vtr;

namespace {
// A computer on two links that has its name: `n` looks at it.
task<void> look(net::testing::made_up_network& net, std::uint64_t n) {
  net::machine_name name(net, {.hostname = "coffee"});
  io::cancel_source stop;
  net.loop().spawn(name.run(stop.token()));
  const auto named = co_await name.wait_for_name();
  VTR_ASSERT(named.has_value());
  for (std::uint64_t i = 0; i < n; ++i) {
    bench::clobber();
    bench::do_not_optimize(name.now());
  }
  stop.request_cancel();
}
} // namespace

BENCHMARK("machine_name: now(), on two links", n) {
  net::testing::made_up_network net;
  net.join(net::testing::made_up_link::wireless);
  net::run(net, [&](auto& on) { return look(on, n); });
}

VTR_BENCH_MAIN
