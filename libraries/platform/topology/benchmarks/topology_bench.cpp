#include <vtr/bench/bench.hpp>
#include <vtr/topology/topology.hpp>

using namespace vtr;

BENCHMARK("topology: parse a 64-cpu list with gaps", n) {
  unsigned acc = 0;
  for (std::uint64_t i = 0; i < n; ++i) {
    const auto s = topology::parse_cpu_list("0-15,32-47,64-79,96-111\n");
    acc += s ? s->count() : 0;
  }
  bench::do_not_optimize(acc);
}

BENCHMARK("topology: one cpu per core over 128 cpus (placement query)", n) {
  topology::machine m;
  for (std::uint16_t id = 0; id < 128; ++id)
    m.cpus[m.cpu_count++] = {id, static_cast<std::uint16_t>(id % 64), 0, 0};
  unsigned acc = 0;
  for (std::uint64_t i = 0; i < n; ++i)
    acc += m.one_per_core(0).count();
  bench::do_not_optimize(acc);
}

VTR_BENCH_MAIN
