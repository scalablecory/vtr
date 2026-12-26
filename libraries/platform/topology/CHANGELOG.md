# Changelog: topology

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- The usage guide begins with the machine that the program runs on
  (`examples/topology_here.cpp`, with `topology-linux`); the machines that are written
  down are under "Testing your program".
- `cpu_set` can be gone through (`for (unsigned id : set)`), and has `|`, `-`, `&=`, `|=`
  and `-=` (decision 0250).
- `machine::groups(workers, level)`: the workers in groups that share a cache, each worker
  in one, and those of which no cache is known by memory node. `one_per_core()` for the
  whole machine.
- `machine::uniform({.packages, .cores, .threads})`, and `add_cpu`, which counts what does
  not fit and refuses an id that is there.
- Fixed: `single_node` of more than 65791 processors counted too few of them as ignored.
- `USAGE.md`, the usage guide, with four examples in the place of the old one. The README
  has the common sections and names the hazards "an empty `allowed` means every CPU",
  "`node_cpus` and `smt_siblings` answer for the whole machine" and "a machine larger than
  the model is described in part".
- `max_caches` is 832, from 64, which three caches to a core filled after some 21 cores,
  so that `cache_of(id, 3)` knew nothing for the rest. A `machine` grows from about 5 KiB
  to about 41 KiB. New hazard: "`package` and `core` together name a core".
- `machine::allowed`, the CPUs this process may run on (empty: every CPU), and `usable()`.
  `one_per_core` picks the lowest allowed CPU of each core that has one: placement no
  longer takes CPUs outside a `taskset` or cpuset (the M2 server comparison had its
  executors pinned onto the load generator's CPUs). `cpu_set::operator&`.

## 0.1.0 (2026-12-08, phase 7)

- Experimental: the machine model (CPUs, cores, packages, nodes, shared caches), placement queries, `single_node()` fallback, and the sysfs text parsers with a fuzz target.
