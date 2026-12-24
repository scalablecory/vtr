// What the readers of Linux's lists make of good and bad ones, and of a machine too large.
#include <print>
#include <vtr/topology/topology.hpp>

namespace topo = vtr::topology;

int main() {
  // guide: lists
  for (const auto* text : {"0-3,8", "", "0-511", "3-1", "0-3,", "0,x"}) {
    unsigned ignored = 0;
    if (const auto cpus = topo::parse_cpu_list(text, &ignored))
      std::println("'{}': {} processors, {} ignored", text, cpus->count(), ignored);
    else
      std::println("'{}': not a list", text);
  }
  // guide: end

  // guide: guess
  topo::machine m;
  topo::single_node(m, 300); // all that is known is a number
  std::println("{} processors on {} node, {} ignored, a guess: {}", m.cpu_count, m.node_count,
               m.cpus_ignored, m.fallback);
  // guide: end
}
