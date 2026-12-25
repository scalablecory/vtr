// Shares out a server with two sockets: on each, a core of its own for the thread that must
// answer fast, and the rest for the work.
#include <print>
#include <vtr/topology/topology.hpp>

namespace topo = vtr::topology;

namespace {
void print(const char* name, const topo::cpu_set& cpus) {
  std::print("  {}", name);
  for (const unsigned id : cpus)
    std::print(" {}", id);
  std::println("");
}

// guide: share
void share_out(const topo::machine& m) {
  for (unsigned node = 0; node < m.node_count; ++node) {
    const topo::cpu_set ours = m.node_cpus(node) & m.usable();
    if (ours.empty())
      continue; // nothing on this node is ours
    const unsigned fast = ours.first();
    const topo::cpu_set its_core = m.smt_siblings(fast);

    std::println("node {}: {} answers fast", node, fast);
    if ((its_core - ours).empty())
      print("nothing else of ours on its core:", its_core);
    else
      print("others may run on its core:", its_core);
    print("work on:", ours - its_core); // none, if the node has only that core
  }
}
// guide: end
} // namespace

int main() {
  // guide: server
  // Two sockets with their own memory, four cores in each, two threads in each core.
  share_out(topo::machine::uniform({.packages = 2, .cores = 4, .threads = 2}));
  // guide: end
}
