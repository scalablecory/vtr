// What a program pays once when it starts and ends: this system's network, made and gone.
#include <cstdint>
#include <vtr/bench/bench.hpp>
#include <vtr/net/system_network.hpp>

BENCHMARK("net-windows: a system_network made and gone (once per process)", n) {
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::net::system_network net;
    vtr::bench::do_not_optimize(net);
  }
}

VTR_BENCH_MAIN
