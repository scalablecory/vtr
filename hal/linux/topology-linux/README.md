# topology-linux

Status: experimental (0.1.0).

Names: target `vtr::topology-linux`, include `<vtr/topology/linux.hpp>`, namespace
`vtr::topology::linux_sysfs`: a backend of `topology` (decision 0035).

`vtr/topology/linux.hpp`: `linux_sysfs::discover(machine&)` fills a `topology::machine`
from sysfs (`/sys/devices/system`): the online CPUs, each one's core and package, its
caches (level, type, size, line size, sharing CPUs; identical caches recorded once) and
the NUMA nodes. `discover(machine&)` also records the process's affinity
(`sched_getaffinity`: taskset, a cgroup's cpuset) as `machine::allowed`, so placement
stays inside it. The root is a parameter, so tests run over fake trees. Host-OS specific:
kind `hosted`. `linux_sysfs::pin_this_thread(cpu)` binds the calling thread to a CPU
(placement for a multicore composition, decision 0029); false when the CPU is not allowed.
`linux_sysfs::cpu_time()` gives the CPU time that the process's control groups leave it,
in processors (cgroup versions 1 and 2, the smallest quota up to the root), and
`linux_sysfs::node_of_interface(name)` the NUMA node of a network card (decision 0250).

API: `vtr/topology/linux.hpp`. [USAGE.md](USAGE.md) shows it in use.

Untrusted input: sysfs files, parsed by `topology`'s parsers (`topology_parse_fuzz`)
Footprint gate: `topology-linux_footprint`

## Ownership, cancellation, allocation

Synchronous, run once at start-up: it opens and reads small files with `open`/`read`
into a 4 KiB stack buffer and allocates nothing. Not cancellable (it does not wait on
anything but the file reads).

## Limits and frames

- A file longer than 4095 bytes counts as malformed (no sysfs file used here comes close).
- `cpu_time` holds two such buffers on the stack, 8 KiB. It expects the control groups at
  `/sys/fs/cgroup`, version 1's `cpu` controller in `cpu` below it.
- `node_of_interface` looks at the device and up to seven that it is plugged into.
- Up to 16 cache indexes per CPU; every `node/node<N>` directory (a node id that does not
  fit `cpu::node`, 0xffff and up, is counted in `nodes_ignored`).
- Paths longer than 511 bytes (a very long root) count as missing.
- No coroutines, no frames.

## Known hazards

None known. What could not be read is reported (`discovery_stats`, `fallback`, the ignored
counts), never guessed silently: a CPU without a readable `core_id` gets a core id no
other CPU of its package uses (counted in `cores_unknown`), so it is taken for an SMT
sibling only of the CPUs that the kernel lists on its core; without `physical_package_id`
it is in package 0; a missing online list gives `single_node()` over the caller's count.
`cpu::core` is the kernel's `core_id`, but for a core whose number another core of the
package has too (Linux on Arm counts from 0 in each cluster): it gets an unused one, by
the kernel's `core_cpus_list`, and is counted in `cores_renumbered`. Without that list (or
`thread_siblings_list`) repeated numbers cannot be told from threads of one core.
`cpu_time` and `node_of_interface` answer nothing both for "none" and for "not readable".

## Not supported

- CPU hot-plug after discovery.
- A limit on time that a container cannot see: with its own view of the control groups, a
  limit set above that view is not told to the process.
- The node of a bond, a bridge or a VLAN: ask for the card below it.
- NUMA distances (`node/nodeN/distance`).

## Verification

`tests/topology_linux_limits_test.cpp` (10 cases): `cpu_time` over trees of both cgroup versions, with
limits at each level, none, and malformed ones; `node_of_interface` for a PCI card, a
virtio card, `lo` and names that lead elsewhere. Both only on files in the kernel's shape,
not in a container or on a machine with two nodes.
`tests/linux_test.cpp` (17 cases): a two-node SMT machine (nodes, siblings, cache deduplication), no
node directory, no or a malformed online list (fallback), CPU ids with gaps, missing and
malformed per-CPU files, an overlong file, more CPUs than the model, core numbers that
start again in each cluster (with one thread and with two), the 800 caches of 256 cores,
and this machine against `sysconf`. Mutations: `tests/mutations.json`.

## Benchmarks

2026-12-24, AMD Ryzen 9 5950X (32 hardware threads, not pinned; one node, 128 cache
entries in sysfs), kernel 6.18.58.1-microsoft-standard-WSL2, clang 20.1.2 optimized
(linux-clang), under the measurement lock at a 1-minute load average of 0.94 to 1.10,
fastest of 5 runs: discovering this machine takes 5.24 ms, for about 740 small files. It
runs once at start-up. Reproduce with
`tools/bench/collect.py --preset linux-clang --runs 5 topology_linux_bench`.
