# Changelog: topology

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased (phase 8)

- `machine::allowed`, the CPUs this process may run on (empty: every CPU), and `usable()`.
  `one_per_core` picks the lowest allowed CPU of each core that has one: placement no
  longer takes CPUs outside a `taskset` or cpuset (the M2 server comparison had its
  executors pinned onto the load generator's CPUs). `cpu_set::operator&`.

## 0.1.0 (2026-12-08, phase 7)

- Experimental: the machine model (CPUs, cores, packages, nodes, shared caches), placement queries, `single_node()` fallback, and the sysfs text parsers with a fuzz target.
