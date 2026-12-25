// Chooses the processors for a server's workers: one to a core, in groups that share a cache.
#include <print>
#include <vtr/topology/topology.hpp>

namespace topo = vtr::topology;

void place_workers(const topo::machine& pc) {
  for (const topo::cpu_group group : pc.groups(pc.one_per_core(), 3)) {
    if (group.cache)
      std::print("  {} MiB of cache for the workers on", group.cache->size >> 20);
    else
      std::print("  no level 3 cache is known for the workers on");
    for (const unsigned id : group.cpus)
      std::print(" {}", id);
    std::println("");
  }
}

int main() {
  // A desktop with 16 cores of two threads, where each half of the cores has its own cache.
  topo::machine pc = topo::machine::uniform({.packages = 1, .cores = 16, .threads = 2});
  for (const auto* cpus : {"0-7,16-23", "8-15,24-31"})
    pc.add_cache({.level = 3, .size = 32 << 20, .shared = *topo::parse_cpu_list(cpus)});
  std::println("the whole machine:");
  place_workers(pc);

  pc.allowed = *topo::parse_cpu_list("6-9,20-23");
  std::println("in a container that has processors 6-9 and 20-23:");
  place_workers(pc);

  std::println("a small board, of which only the number is known:");
  place_workers(topo::machine::uniform({.cores = 4}));
}
