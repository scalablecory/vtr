# topology

Status: experimental (0.1.0).

`vtr/topology/topology.hpp`: a description of the machine (logical CPUs with their
physical core, package and NUMA node; the caches and which CPUs share them) and the
placement queries a multicore composition asks: the CPUs of a node, a CPU's SMT siblings,
one CPU per physical core, the cache of a level a CPU uses. Providers fill it:
`topology-linux` from sysfs, a native one from ACPI MADT and SRAT later, tests directly.
`single_node()` is the fallback when nothing is known. It also holds the parsers of the
Linux sysfs text formats (CPU lists, cache sizes and types), which are portable and fuzzed.

Untrusted input: CPU lists, sizes and type names read from files (`topology_parse_fuzz`)
Footprint gate: `topology_footprint`

## Ownership, cancellation, allocation

A `machine` is a fixed-size value (about 6 KiB) that the caller places; nothing allocates,
blocks or runs in the background. Queries scan the CPU list (at most 256 entries).

## Limits and frames

- CPU ids below `max_cpus` (256); a provider counts others in `cpus_ignored`.
- `max_caches` (64) distinct caches; others are counted in `caches_ignored`.
- Parsed numbers are below 10^9 (nine digits); a cache size may carry K, M or G.
- No coroutines, no frames.

## Known hazards

None known. A machine larger than the model is reported through the ignored counts
rather than truncated silently; placement over a partial machine is the composition's
choice.

## Not supported

- Native discovery (ACPI MADT and SRAT): with the multicore bring-up on the UEFI platform.
- Device locality (which node a NIC or its queues are attached to).
- NUMA distances; memory per node.
- CPU hot-plug after discovery.

## Verification

- `tests/topology_test.cpp`: CPU list, size and type parsing (malformed input refused,
  ids past the model counted), `single_node`, SMT siblings, node CPUs, one CPU per core,
  cache deduplication and overflow, `cache_of`.
- `fuzz/parse_fuzz.cpp` (`topology_parse_fuzz`): accepted CPU lists are consistent and
  bounded; sizes and numbers stay in range.
- `topology-linux` tests the providers' use of it over fake sysfs trees.
