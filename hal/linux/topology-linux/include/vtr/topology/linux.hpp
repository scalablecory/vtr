// Topology discovery on Linux from sysfs (Documentation/ABI/stable/sysfs-devices-system-cpu,
// sysfs-devices-node). Reads, under `root` (normally /sys/devices/system):
//   cpu/online                                   the online CPUs
//   cpu/cpuN/topology/{core_id,physical_package_id}
//   cpu/cpuN/topology/core_cpus_list             the CPUs of its core (thread_siblings_list
//                                                before Linux 5.10; absent: not needed)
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
// NUMA nodes are the node<N> directories under node/, every one of them (ids may have
// gaps and may be large); a node id above 0xfffe does not fit `cpu::node` and is counted.

struct discovery_stats {
  unsigned files_read = 0;
  unsigned files_missing = 0;   // expected files that could not be opened or read
  unsigned files_malformed = 0; // files whose content did not parse
  unsigned nodes_ignored = 0;   // node directories whose id does not fit cpu::node
  // CPUs without a readable core_id: each was given a core id unused in its package,
  // so it is an SMT sibling only of the CPUs that the kernel lists on its core.
  unsigned cores_unknown = 0;
  // CPUs whose core_id is also that of another core of their package, by the kernel's
  // lists of each core's CPUs: Linux on Arm counts from 0 again in each cluster. Each such
  // core was given an id unused in its package.
  unsigned cores_renumbered = 0;
};

// Fills `m`. `fallback_cpus` is used only when cpu/online cannot be read.
discovery_stats discover(machine& m, unsigned fallback_cpus,
                         std::string_view root = default_root) noexcept;

// discover() with the online CPU count from sysconf as the fallback, and `allowed` set to
// this process's affinity (taskset, a cgroup's cpuset), so placement stays inside it.
discovery_stats discover(machine& m) noexcept;

// The CPUs the calling thread may run on (sched_getaffinity), or an empty set if it cannot
// be read (machine::allowed then means every CPU).
cpu_set this_process_affinity() noexcept;

// The time that this process may use, in processors: 1.5 for `docker run --cpus 1.5`, however
// many processors it may run on. It is the smallest quota on the way from the process's own
// control group up to the root, so a limit of an outer group counts. Nothing if there is no
// limit, or none that can be read. The answer is of now; an administrator can change it.
//
// `own` names the process's groups (cgroups(7)), and `root` is where the tree is mounted. Both
// versions are read: `cpu.max` of version 2, and in version 1 `cpu.cfs_quota_us` below
// `root`/cpu. In a container that sees its own part of the tree only, the limits outside it
// are not seen.
std::optional<double> cpu_time(std::string_view own = "/proc/self/cgroup",
                               std::string_view root = "/sys/fs/cgroup") noexcept;

// The memory node that a network interface ("eth0") is attached to, whose processors reach
// the card's buffers fastest. Nothing if there is no such interface, if it is not a device
// (a bridge, a VLAN, `lo`), or if the kernel does not know, as on most machines with one node.
std::optional<unsigned> node_of_interface(std::string_view name,
                                          std::string_view root = "/sys/class/net") noexcept;

// Placement (decision 0029): binds the calling thread to logical CPU `cpu`
// (sched_setaffinity). False when the CPU does not exist or is not allowed here (a
// cgroup's cpuset): the thread then runs where the kernel puts it.
bool pin_this_thread(unsigned cpu) noexcept;

} // namespace vtr::topology::linux_sysfs
