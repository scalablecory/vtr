// Prints this machine's topology as discovered from sysfs.
#include <cstdio>
#include <vtr/topology/linux.hpp>

int main() {
  using namespace vtr::topology;
  machine m;
  const auto st = linux_sysfs::discover(m);
  std::printf("%u cpus, %u nodes, %u caches%s (%u files read, %u missing, %u malformed)\n",
              m.cpu_count, m.node_count, m.cache_count, m.fallback ? " (fallback)" : "",
              st.files_read, st.files_missing, st.files_malformed);
  for (unsigned n = 0; n < m.node_count; ++n)
    std::printf("node %u: %u cpus, %u physical cores\n", n, m.node_cpus(n).count(),
                m.one_per_core(n).count());
  for (unsigned i = 0; i < m.cache_count; ++i) {
    const cache& c = m.caches[i];
    std::printf("L%u %s %llu KiB, line %u, shared by %u\n", c.level,
                c.type == cache_type::data          ? "data"
                : c.type == cache_type::instruction ? "instruction"
                                                    : "unified",
                static_cast<unsigned long long>(c.size >> 10), c.line, c.shared.count());
  }
  return m.cpu_count > 0 ? 0 : 1;
}
