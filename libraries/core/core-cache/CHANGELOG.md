# Changelog: core-cache

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased, phase 7)

- Experimental: per-core size-class caches over one region, remote frees batched back to
  their owner through `sync::mpsc_ring` (decision 0029).
