#include <vtr/bench/bench.hpp>
#include <vtr/topology/linux.hpp>

using namespace vtr;

// Start-up cost: one discovery of this machine from sysfs.
BENCHMARK("topology-linux: discover this machine", n) {
  topology::machine m;
  unsigned acc = 0;
  for (std::uint64_t i = 0; i < n; ++i) {
    topology::linux_sysfs::discover(m);
    acc += m.cpu_count;
  }
  bench::do_not_optimize(acc);
}

VTR_BENCH_MAIN
