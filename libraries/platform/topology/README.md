# topology

Status: experimental (0.1.0).

Names: target `vtr::topology`, include `<vtr/topology/...>`, namespace `vtr::topology`.

A description of a machine in one value, and the questions that a program asks before it
places its threads. Portable, header-only and without allocation. It discovers nothing
and pins nothing itself: a provider fills the value (`topology-linux` from sysfs; a test
or a kernel directly). [USAGE.md](USAGE.md) shows it in use.

- Logical CPUs with their physical core, package and NUMA node; caches with the CPUs that
  share them.
- One CPU per physical core, a CPU's SMT siblings, the CPUs of a node, the cache of a
  level that a CPU uses, and any CPUs in groups that share such a cache.
- The CPUs that the process may run on: `one_per_core` stays inside them.
- A machine of equal parts from three numbers, and a guess for when only a number of CPUs
  is known, marked as one.
- Parsers of Linux's sysfs texts: CPU lists, cache sizes and types.

API: `vtr/topology/topology.hpp`.

- `machine`: `cpus`, `caches`, `node_count`, `allowed` (empty: every CPU), `fallback`,
  `cpus_ignored`, `caches_ignored`; `find`, `all`, `usable`, `node_cpus`, `smt_siblings`,
  `one_per_core()`, `one_per_core(node)`, `cache_of(id, level)`, `groups(workers, level)`
  (each a `cpu_group`: `cpus`, `cache`), `add_cpu`, `add_cache`; `machine::uniform` with
  `packages`, `cores` and `threads` (`uniform_shape`).
- `cpu_set`: `add`, `contains`, `count`, `first`, `empty`, `&`, `|`, `-`; a range of ids.
- `single_node(m, cpus)`; `parse_cpu_list`, `parse_size`, `parse_uint`,
  `parse_cache_type`.

Examples: `examples/topology_here.cpp` (one worker to a core, grouped by cache, on this
machine; Linux), `examples/topology_workers.cpp` (the same on machines that are written
down, and in a container), `examples/topology_nodes.cpp` (a core for one thread on each
node), `examples/topology_pairs.cpp` (a partner that shares the cache),
`examples/topology_lists.cpp` (lists refused, a machine too large).

Untrusted input: CPU lists, sizes and type names read from files (`topology_parse_fuzz`).
Footprint gate: `topology_footprint`.

## Ownership, cancellation, allocation

A `machine` is a fixed-size value (about 41 KiB, nearly all of it the table of caches)
that the caller places, not on a small stack; nothing allocates, blocks or runs in the
background. Queries scan the CPU list (at most 256 entries). A `cpu_group` points at a
cache of the machine that it came from, which outlives it.

## Limits and frames

- CPU ids below `max_cpus` (256), and nodes below 65535; `add_cpu` and the providers count
  others in `cpus_ignored`. A program that fills `cpus` itself stops there.
- `max_caches` (832) distinct caches, enough for 256 cores with three of their own and a
  level 3 for each four; others are counted in `caches_ignored`.
- Parsed numbers are below 10^9 (nine digits); a cache size may carry K, M or G.
- No coroutines, no frames.

## Known hazards

- An empty `allowed` means every CPU. A list that was parsed from an empty text, or an
  intersection with nothing in it, allows the whole machine when it is assigned.
- `node_cpus` and `smt_siblings` answer for the whole machine, allowed or not: `&` them
  with `usable()`.
- A machine larger than the model is described in part, with the rest in the ignored
  counts; whether to place threads on such a part is the composition's choice.
- `package` and `core` together name a core. A program that fills `cpus` from a source
  whose core numbers start again within a package (Linux on Arm does, in each cluster)
  has to number them anew, as `topology-linux` does, or cores pass for threads of one.

## Not supported

- Native discovery (ACPI MADT and SRAT): with the multicore bring-up on the UEFI platform.
- NUMA distances; memory per node. (A limit on CPU time and the node of a network card are
  Linux's to tell: `topology-linux`.)
- CPU hot-plug after discovery.

## Verification

- `tests/topology_plans_test.cpp` (11 cases): sets gone through, joined and taken from
  each other; groups by cache, with two caches for one worker, none, and a worker that the
  machine lacks; `uniform` and `add_cpu` within the model and past it.
- `tests/topology_test.cpp` (13 cases): CPU list, size and type parsing (malformed input refused,
  ids past the model counted), `single_node`, SMT siblings, node CPUs, one CPU per core,
  cache deduplication and overflow, `cache_of`.
- `fuzz/parse_fuzz.cpp` (`topology_parse_fuzz`): accepted CPU lists are consistent and
  bounded; sizes and numbers stay in range.
- `topology-linux` tests the providers' use of it over fake sysfs trees.
- The mutation spec is `tests/mutations.json`.

## Benchmarks

2026-12-08, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads), clang 20 optimized
(linux-clang), pinned to CPU 2, median of 5 runs, load average about 4 to 5.
Reproduce with `topology_bench`.

| Benchmark | ns/op |
|---|---|
| parse a 64-CPU list with gaps | 169 |
| one CPU per core over 128 CPUs (placement query) | 20669 |

The placement queries scan the CPU list per CPU (quadratic): meant for start-up, not for
a hot path.
