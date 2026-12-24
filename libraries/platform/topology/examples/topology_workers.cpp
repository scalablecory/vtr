// Chooses the processors for a server's workers: one to a core, in groups that share a cache.
#include <cstdint>
#include <print>
#include <vtr/topology/topology.hpp>

namespace topo = vtr::topology;

// A desktop with 16 cores of two threads each, where each half of the cores has its own cache.
topo::machine desktop() {
  topo::machine pc;
  for (std::uint16_t id = 0; id < 32; ++id)
    pc.cpus[pc.cpu_count++] = {.id = id, .core = static_cast<std::uint16_t>(id % 16)};
  for (const auto* cpus : {"0-7,16-23", "8-15,24-31"})
    pc.add_cache({.level = 3, .size = 32 << 20, .shared = *topo::parse_cpu_list(cpus)});
  return pc;
}

void print_group(const topo::cpu_set& group) {
  for (unsigned id = 0; id < topo::max_cpus; ++id)
    if (group.contains(id))
      std::print(" {}", id);
  std::println("");
}

void place_workers(const topo::machine& pc) {
  for (unsigned node = 0; node < pc.node_count; ++node) {
    const topo::cpu_set workers = pc.one_per_core(node);
    for (const topo::cache& cache : pc.caches)
      if (cache.level == 3 && !(workers & cache.shared).empty()) {
        std::print("  {} MiB of cache for the workers on", cache.size >> 20);
        print_group(workers & cache.shared);
      }

    topo::cpu_set others; // of which no such cache is known
    for (unsigned id = 0; id < topo::max_cpus; ++id)
      if (workers.contains(id) && !pc.cache_of(id, 3))
        others.add(id);
    if (!others.empty()) {
      std::print("  no level 3 cache for the workers on");
      print_group(others);
    }
  }
}

int main() {
  topo::machine pc = desktop();
  std::println("the whole machine:");
  place_workers(pc);

  pc.allowed = *topo::parse_cpu_list("6-9,20-23");
  std::println("in a container that has processors 6-9 and 20-23:");
  place_workers(pc);

  topo::machine board;
  topo::single_node(board, 4); // all that is known is the number
  std::println("a small board:");
  place_workers(board);
}
