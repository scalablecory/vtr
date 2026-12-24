// The machine's topology: logical CPUs with their core, package and NUMA node, and the
// caches they share. Filled by a provider (topology-linux from sysfs; a native one from
// ACPI later; tests build one directly) or by single_node() when nothing better is known.
// No allocation: a machine is a fixed-size value the caller places.
#pragma once

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

namespace vtr::topology {

// CPU ids are below max_cpus; providers skip (and count) any other.
inline constexpr std::size_t max_cpus = 256;
// Distinct caches kept; providers skip (and count) any beyond. Room for the most that
// max_cpus CPUs have: two caches of level 1 and one of level 2 for each, where every CPU
// is a core, and a level 3 for each four of them. They make a machine about 41 KiB.
inline constexpr std::size_t max_caches = 3 * max_cpus + max_cpus / 4;

// A set of CPU ids.
class cpu_set {
public:
  constexpr bool add(unsigned id) noexcept {
    if (id >= max_cpus)
      return false;
    w_[id / 64] |= std::uint64_t{1} << (id % 64);
    return true;
  }
  [[nodiscard]] constexpr bool contains(unsigned id) const noexcept {
    return id < max_cpus && (w_[id / 64] >> (id % 64) & 1);
  }
  [[nodiscard]] constexpr unsigned count() const noexcept {
    unsigned n = 0;
    for (auto w : w_)
      n += static_cast<unsigned>(std::popcount(w));
    return n;
  }
  [[nodiscard]] constexpr bool empty() const noexcept { return count() == 0; }
  // The lowest id, or max_cpus if empty.
  [[nodiscard]] constexpr unsigned first() const noexcept {
    for (std::size_t i = 0; i < w_.size(); ++i)
      if (w_[i])
        return static_cast<unsigned>(i * 64 + std::countr_zero(w_[i]));
    return max_cpus;
  }
  constexpr bool operator==(const cpu_set&) const = default;
  [[nodiscard]] constexpr cpu_set operator&(const cpu_set& o) const noexcept {
    cpu_set s;
    for (std::size_t i = 0; i < w_.size(); ++i)
      s.w_[i] = w_[i] & o.w_[i];
    return s;
  }

private:
  std::array<std::uint64_t, max_cpus / 64> w_{};
};

enum class cache_type : std::uint8_t { data, instruction, unified };

struct cache {
  std::uint8_t level = 0;
  cache_type type = cache_type::unified;
  std::uint16_t line = 0; // coherency line size in bytes, 0 if unknown
  std::uint64_t size = 0; // bytes, 0 if unknown
  cpu_set shared;         // the CPUs sharing this cache
};

struct cpu {
  std::uint16_t id = 0;
  std::uint16_t core = 0;    // physical core id within its package
  std::uint16_t package = 0; // socket
  std::uint16_t node = 0;    // NUMA node
};

struct machine {
  std::array<cpu, max_cpus> cpus{};
  std::uint16_t cpu_count = 0;
  std::array<cache, max_caches> caches{};
  std::uint16_t cache_count = 0;
  std::uint16_t node_count = 1;
  // What the provider could not record: CPUs with ids >= max_cpus, caches beyond
  // max_caches. Nonzero means the machine is larger than this model.
  std::uint16_t cpus_ignored = 0, caches_ignored = 0;
  // True when this is single_node()'s guess, not a discovered topology.
  bool fallback = false;
  // The CPUs this process may run on (its affinity: taskset, a cgroup's cpuset, a
  // container's limit), when the provider knows it; empty means every CPU. Placement picks
  // from these: pinning outside them fails or, where it succeeds, takes CPUs the process
  // was given no claim to (another workload's, a benchmark's load generator).
  cpu_set allowed{};

  // The CPUs placement may use: `allowed` within the machine, or every CPU.
  [[nodiscard]] cpu_set usable() const noexcept {
    return allowed.empty() ? all() : all() & allowed;
  }

  [[nodiscard]] const cpu* find(unsigned id) const noexcept {
    for (std::size_t i = 0; i < cpu_count; ++i)
      if (cpus[i].id == id)
        return &cpus[i];
    return nullptr;
  }
  [[nodiscard]] cpu_set all() const noexcept {
    cpu_set s;
    for (std::size_t i = 0; i < cpu_count; ++i)
      s.add(cpus[i].id);
    return s;
  }
  // The CPUs of one NUMA node.
  [[nodiscard]] cpu_set node_cpus(unsigned node) const noexcept {
    cpu_set s;
    for (std::size_t i = 0; i < cpu_count; ++i)
      if (cpus[i].node == node)
        s.add(cpus[i].id);
    return s;
  }
  // The logical CPUs on the same physical core as `id` (itself included; empty if unknown).
  [[nodiscard]] cpu_set smt_siblings(unsigned id) const noexcept {
    cpu_set s;
    const cpu* c = find(id);
    if (!c)
      return s;
    for (std::size_t i = 0; i < cpu_count; ++i)
      if (cpus[i].package == c->package && cpus[i].core == c->core)
        s.add(cpus[i].id);
    return s;
  }
  // One usable CPU (the lowest usable id) per physical core of `node` that has one.
  [[nodiscard]] cpu_set one_per_core(unsigned node) const noexcept {
    const cpu_set ok = usable();
    cpu_set s;
    for (std::size_t i = 0; i < cpu_count; ++i)
      if (cpus[i].node == node && (smt_siblings(cpus[i].id) & ok).first() == cpus[i].id)
        s.add(cpus[i].id);
    return s;
  }
  // Records a cache unless an identical one (level, type, sharing set) is already there.
  bool add_cache(const cache& c) noexcept {
    for (std::size_t i = 0; i < cache_count; ++i)
      if (caches[i].level == c.level && caches[i].type == c.type && caches[i].shared == c.shared)
        return true;
    if (cache_count == max_caches) {
      ++caches_ignored;
      return false;
    }
    caches[cache_count++] = c;
    return true;
  }
  // The largest cache of `level` that `id` uses (data or unified), or nullptr.
  [[nodiscard]] const cache* cache_of(unsigned id, unsigned level) const noexcept {
    const cache* best = nullptr;
    for (std::size_t i = 0; i < cache_count; ++i) {
      const cache& c = caches[i];
      if (c.level == level && c.type != cache_type::instruction && c.shared.contains(id) &&
          (!best || c.size > best->size))
        best = &c;
    }
    return best;
  }
};

// The guess when nothing is known: `cpus` CPUs (ids 0 to cpus-1, at least one), each its
// own core, one package, one node, no caches. `fallback` is set.
inline void single_node(machine& m, unsigned cpus) noexcept {
  m = machine{};
  if (cpus == 0)
    cpus = 1;
  if (cpus > max_cpus) {
    m.cpus_ignored = static_cast<std::uint16_t>(cpus - max_cpus);
    cpus = max_cpus;
  }
  for (unsigned i = 0; i < cpus; ++i)
    m.cpus[i] = {static_cast<std::uint16_t>(i), static_cast<std::uint16_t>(i), 0, 0};
  m.cpu_count = static_cast<std::uint16_t>(cpus);
  m.fallback = true;
}

// --- parsers of the Linux sysfs text formats (also usable for other sources) -------------

namespace detail {
constexpr std::string_view trim(std::string_view s) noexcept {
  while (!s.empty() && (s.back() == '\n' || s.back() == ' ' || s.back() == '\t'))
    s.remove_suffix(1);
  while (!s.empty() && (s.front() == ' ' || s.front() == '\t'))
    s.remove_prefix(1);
  return s;
}
// Digits only, at most 9 of them (values below 10^9).
constexpr std::optional<std::uint32_t> digits(std::string_view s) noexcept {
  if (s.empty() || s.size() > 9)
    return std::nullopt;
  std::uint32_t v = 0;
  for (char c : s) {
    if (c < '0' || c > '9')
      return std::nullopt;
    v = v * 10 + static_cast<std::uint32_t>(c - '0');
  }
  return v;
}
} // namespace detail

// A decimal number below 10^9, with surrounding blanks and a trailing newline allowed.
constexpr std::optional<std::uint32_t> parse_uint(std::string_view s) noexcept {
  return detail::digits(detail::trim(s));
}

// A CPU list ("0-3,8,10-11", empty for none). Ids at or above max_cpus are counted in
// `*ignored` (if given) and left out. nullopt if malformed (a range whose end is below its
// start included).
constexpr std::optional<cpu_set> parse_cpu_list(std::string_view s,
                                                unsigned* ignored = nullptr) noexcept {
  cpu_set set;
  s = detail::trim(s);
  unsigned skipped = 0;
  while (!s.empty()) {
    const auto comma = s.find(',');
    std::string_view item = s.substr(0, comma);
    s = comma == std::string_view::npos ? std::string_view{} : s.substr(comma + 1);
    if (comma != std::string_view::npos && s.empty())
      return std::nullopt; // trailing comma
    const auto dash = item.find('-');
    const auto lo = detail::digits(item.substr(0, dash));
    const auto hi = dash == std::string_view::npos ? lo : detail::digits(item.substr(dash + 1));
    if (!lo || !hi || *hi < *lo)
      return std::nullopt;
    for (std::uint32_t id = *lo; id <= *hi; ++id) {
      if (id >= max_cpus) {
        // Count without walking a huge range one by one (saturating).
        const unsigned n = *hi - id + 1;
        skipped = skipped > ~0u - n ? ~0u : skipped + n;
        break;
      }
      set.add(id);
    }
  }
  if (ignored)
    *ignored = skipped;
  return set;
}

// A cache size: a decimal byte count with an optional K, M or G suffix (powers of 1024),
// as in "32K" or "6144K". nullopt if malformed.
constexpr std::optional<std::uint64_t> parse_size(std::string_view s) noexcept {
  s = detail::trim(s);
  std::uint64_t scale = 1;
  if (!s.empty()) {
    switch (s.back()) {
    case 'K':
      scale = 1024;
      break;
    case 'M':
      scale = 1024 * 1024;
      break;
    case 'G':
      scale = 1024ull * 1024 * 1024;
      break;
    default:
      break;
    }
    if (scale != 1)
      s.remove_suffix(1);
  }
  const auto v = detail::digits(s);
  if (!v)
    return std::nullopt;
  return std::uint64_t{*v} * scale; // below 10^9 * 2^30: no overflow
}

// "Data", "Instruction" or "Unified".
constexpr std::optional<cache_type> parse_cache_type(std::string_view s) noexcept {
  s = detail::trim(s);
  if (s == "Data")
    return cache_type::data;
  if (s == "Instruction")
    return cache_type::instruction;
  if (s == "Unified")
    return cache_type::unified;
  return std::nullopt;
}

} // namespace vtr::topology
