// net-config: what one look at an address costs. Each waiter takes one whenever something may
// have changed.
#include <vtr/bench/bench.hpp>
#include <vtr/net_config/any_address.hpp>
#include <vtr/net_config/any_address6.hpp>
#include <vtr/net_config/testing/office.hpp>

using namespace vtr;

namespace {
constexpr random::key secret{1, 2};

// A machine that has its address: `n` looks at it.
template <class Address>
void look(net::testing::office& office, Address& address, std::uint64_t n) {
  io::cancel_source stop;
  office.loop.spawn(address.run(stop.token()));
  office.run_for(time::seconds(30));
  for (std::uint64_t i = 0; i < n; ++i) {
    bench::clobber();
    bench::do_not_optimize(address.now());
  }
  stop.request_cancel();
  (void)office.run_to_the_end();
}
} // namespace

BENCHMARK("any_address: now()", n) {
  net::testing::office office;
  net::any_address address(office.machine, office.card, office.loop, {.seed = secret});
  look(office, address, n);
}

BENCHMARK("any_address6: now(), of three addresses on the stack", n) {
  net::testing::office office;
  office.router6 = net::testing::office::router::both;
  office.router_name_servers = 1;
  net::any_address6 address(office.machine, office.loop, {.seed = secret});
  look(office, address, n);
}

VTR_BENCH_MAIN
