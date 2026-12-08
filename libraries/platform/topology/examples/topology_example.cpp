// A machine described directly (as a native provider or a test would), and the placement
// queries a multicore composition asks: one CPU per physical core of node 0.
#include <cstdio>
#include <vtr/topology/topology.hpp>

int main() {
  using namespace vtr::topology;
  machine m;
  for (std::uint16_t id = 0; id < 4; ++id) // two cores, two threads each
    m.cpus[m.cpu_count++] = {id, static_cast<std::uint16_t>(id % 2), 0, 0};
  const cpu_set pick = m.one_per_core(0);
  std::printf("%u cpus, %u cores; first %u\n", m.cpu_count, pick.count(), pick.first());
  return pick.count() == 2 ? 0 : 1;
}
