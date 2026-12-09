# Changelog: topology-linux

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased (phase 7)

- `linux_sysfs::pin_this_thread(cpu)`.

## 0.1.0 (2026-12-08, phase 7)

- Experimental: topology discovery from sysfs (CPUs, cores, packages, caches, NUMA nodes) with a single-node fallback.
