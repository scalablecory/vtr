// Finds a partner for a thread that hands data to another: a different core, the same cache.
#include <cstdint>
#include <optional>
#include <print>
#include <vtr/topology/topology.hpp>

namespace topo = vtr::topology;

namespace {
// guide: partner
// One processor on another core than `id` that shares its level 3 cache and is ours to use.
std::optional<unsigned> partner_of(const topo::machine& m, unsigned id) {
  const topo::cpu* self = m.find(id);
  const topo::cache* cache = m.cache_of(id, 3);
  if (!self || !cache)
    return std::nullopt; // no such processor, or its cache is not known
  const topo::cpu_set others = m.one_per_core(self->node) & cache->shared;
  for (unsigned other = 0; other < topo::max_cpus; ++other)
    if (others.contains(other) && !m.smt_siblings(id).contains(other))
      return other;
  return std::nullopt;
}
// guide: end
} // namespace

int main() {
  topo::machine m; // six cores of two threads, neighbours; a cache for each three cores
  for (std::uint16_t id = 0; id < 12; ++id)
    m.cpus[m.cpu_count++] = {.id = id, .core = static_cast<std::uint16_t>(id / 2)};
  for (const auto* cpus : {"0-5", "6-11"})
    m.add_cache({.level = 3, .size = 16 << 20, .shared = *topo::parse_cpu_list(cpus)});

  // guide: use
  m.allowed = *topo::parse_cpu_list("0-3,5-7");
  for (const unsigned id : {0u, 2u, 6u})
    if (const auto partner = partner_of(m, id))
      std::println("{} hands its data to {}", id, *partner);
    else
      std::println("{} has nobody to share its cache with", id);
  // guide: end
}
