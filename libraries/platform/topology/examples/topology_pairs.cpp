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
  const topo::cache* cache = m.cache_of(id, 3);
  if (!cache)
    return std::nullopt; // not known
  const topo::cpu_set others = (cache->shared & m.usable()) - m.smt_siblings(id);
  if (others.empty())
    return std::nullopt;
  return others.first();
}
// guide: end
} // namespace

int main() {
  // guide: neighbours
  topo::machine m; // six cores of two threads, whose numbers are neighbours
  for (std::uint16_t id = 0; id < 12; ++id)
    m.add_cpu({.id = id, .core = static_cast<std::uint16_t>(id / 2)});
  for (const auto* cpus : {"0-5", "6-11"})
    m.add_cache({.level = 3, .size = 16 << 20, .shared = *topo::parse_cpu_list(cpus)});
  // guide: end

  // guide: use
  m.allowed = *topo::parse_cpu_list("0-3,5-7");
  for (const unsigned id : {0u, 2u, 6u})
    if (const auto partner = partner_of(m, id))
      std::println("{} hands its data to {}", id, *partner);
    else
      std::println("{} has nobody to share its cache with", id);
  // guide: end
}
