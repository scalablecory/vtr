# Changelog: topology-linux

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- `cpu_time()`, the CPU time that the process's control groups leave it, in processors, and
  `node_of_interface(name)`, the memory node of a network card (decision 0250). The
  example starts no more workers than there is time for.
- A usage guide (`USAGE.md`), and an example that keeps one worker on each core.
- `discover(machine&)` sets `machine::allowed` from the process's affinity, and
  `this_process_affinity()` reads it: placement under `taskset` or a cpuset no longer pins
  outside it.
- NUMA nodes are read from every `node/node<N>` directory: nodes 64 and up were skipped
  without a count. `max_nodes` is gone; `discovery_stats::nodes_ignored` counts ids too
  large for `cpu::node`.
- A CPU without a readable `core_id` gets a core id unused in its package (it used its
  CPU id, which could equal another CPU's core id and pair the two as SMT siblings);
  `discovery_stats::cores_unknown`.
- `linux_sysfs::pin_this_thread(cpu)`.
- Fixed: cores of one package with the same `core_id`, as Linux numbers them on Arm in
  each cluster, were taken for SMT siblings, so `one_per_core` left cores without a
  worker. They are told apart by `core_cpus_list`; `discovery_stats::cores_renumbered`.

## 0.1.0 (2026-12-08, phase 7)

- Experimental: topology discovery from sysfs (CPUs, cores, packages, caches, NUMA nodes) with a single-node fallback.
