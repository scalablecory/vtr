// Topology discovery on Linux from sysfs (Documentation/ABI/stable/sysfs-devices-system-cpu,
// sysfs-devices-node). Reads, under `root` (normally /sys/devices/system):
//   cpu/online                                   the online CPUs
//   cpu/cpuN/topology/{core_id,physical_package_id}
//   cpu/cpuN/cache/indexM/{level,type,size,coherency_line_size,shared_cpu_list}
//   node/nodeK/cpulist                           NUMA nodes (absent: one node)
// Files that are missing or malformed leave the default for what they describe (core =
// CPU id, package 0, node 0, the cache skipped). If the online list itself cannot be read,
// the result is single_node() over the CPU count the caller supplies (fallback set).
#pragma once

#include <vtr/topology/topology.hpp>

namespace vtr::topology::linux_sysfs {

inline constexpr std::string_view default_root = "/sys/devices/system";
// Cache index directories tried per CPU (index0, index1, ...): stops at the first missing.
inline constexpr unsigned max_cache_indexes = 16;
// NUMA node directories tried (node0 to node{max_nodes-1}; ids may have gaps).
inline constexpr unsigned max_nodes = 64;

struct discovery_stats {
  unsigned files_read = 0;
  unsigned files_missing = 0;   // expected files that could not be opened or read
  unsigned files_malformed = 0; // files whose content did not parse
};

// Fills `m`. `fallback_cpus` is used only when cpu/online cannot be read.
discovery_stats discover(machine& m, unsigned fallback_cpus,
                         std::string_view root = default_root) noexcept;

// discover() with the online CPU count from sysconf as the fallback.
discovery_stats discover(machine& m) noexcept;

// Placement (decision 0029): binds the calling thread to logical CPU `cpu`
// (sched_setaffinity). False when the CPU does not exist or is not allowed here (a
// cgroup's cpuset): the thread then runs where the kernel puts it.
bool pin_this_thread(unsigned cpu) noexcept;

} // namespace vtr::topology::linux_sysfs
