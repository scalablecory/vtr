// Shares out a server with two sockets: on each, a core of its own for the thread that must
// answer fast, and the rest for the work.
#include <cstdint>
#include <print>
#include <vtr/topology/topology.hpp>

namespace topo = vtr::topology;

namespace {
void print(const char* name, const topo::cpu_set& cpus) {
  std::print("  {}", name);
  for (unsigned id = 0; id < topo::max_cpus; ++id)
    if (cpus.contains(id))
      std::print(" {}", id);
  std::println("");
}

// guide: server
// Two sockets with their own memory, four cores in each, two threads in each core.
topo::machine server() {
  topo::machine m;
  m.node_count = 2;
  for (std::uint16_t id = 0; id < 16; ++id) {
    const std::uint16_t socket = id / 4 % 2, core = id % 4;
    m.cpus[m.cpu_count++] = {.id = id, .core = core, .package = socket, .node = socket};
  }
  return m;
}
// guide: end

// guide: share
void share_out(const topo::machine& m) {
  for (unsigned node = 0; node < m.node_count; ++node) {
    const topo::cpu_set cores = m.one_per_core(node);
    if (cores.empty())
      continue; // nothing on this node is ours
    const unsigned fast = cores.first();
    const topo::cpu_set its_core = m.smt_siblings(fast);

    const topo::cpu_set ours = m.node_cpus(node) & m.usable();
    topo::cpu_set work;
    for (unsigned id = 0; id < topo::max_cpus; ++id)
      if (ours.contains(id) && !its_core.contains(id))
        work.add(id);

    std::println("node {}: {} answers fast", node, fast);
    if ((its_core & m.usable()).count() == its_core.count())
      print("nothing else of ours on its core:", its_core);
    else
      print("others may run on its core:", its_core);
    print("work on:", work); // none, if the node has only that core
  }
}
// guide: end
} // namespace

int main() { share_out(server()); }
