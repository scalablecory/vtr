// net-config-testing: how long a test waits for an office in which nothing happens.
#include <vtr/bench/bench.hpp>
#include <vtr/net_config/testing/office.hpp>

using namespace vtr;

BENCHMARK("office: made, an hour with a router, and gone", n) {
  for (std::uint64_t i = 0; i < n; ++i) {
    net::testing::office office;
    office.router6 = net::testing::office::router::prefix;
    office.run_for(time::seconds(3600));
    bench::do_not_optimize(office.card.stats().rx_frames);
  }
}

VTR_BENCH_MAIN
