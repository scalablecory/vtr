// The plan of a server for its workers: one to a core, in groups that share a cache.
#pragma once
#include <print>
#include <vtr/topology/topology.hpp>

namespace topo = vtr::topology;

inline void place_workers(const topo::machine& pc) {
  for (const topo::cpu_group group : pc.groups(pc.one_per_core(), 3)) {
    if (group.cache)
      std::print("  {} MiB of cache for the workers on", double(group.cache->size) / 1048576);
    else
      std::print("  no level 3 cache is known for the workers on");
    for (const unsigned id : group.cpus)
      std::print(" {}", id);
    std::println("");
  }
}
