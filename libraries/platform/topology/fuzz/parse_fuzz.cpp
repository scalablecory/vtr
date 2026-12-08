// The sysfs text parsers on arbitrary input: no crash, and every accepted CPU list keeps
// its ids below max_cpus and its count consistent with membership.
#include <cstdint>
#include <cstdlib>
#include <string_view>
#include <vtr/topology/topology.hpp>

using namespace vtr::topology;

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  const std::string_view s(reinterpret_cast<const char*>(data), size);
  unsigned ignored = 0;
  if (const auto set = parse_cpu_list(s, &ignored)) {
    unsigned members = 0;
    for (unsigned id = 0; id < max_cpus; ++id)
      members += set->contains(id) ? 1 : 0;
    if (members != set->count() || set->contains(max_cpus))
      std::abort();
    if (!set->empty() && !set->contains(set->first()))
      std::abort();
  }
  if (const auto v = parse_size(s); v && *v > (999999999ull << 30))
    std::abort();
  if (const auto v = parse_uint(s); v && *v > 999999999u)
    std::abort();
  (void)parse_cache_type(s);
  return 0;
}
