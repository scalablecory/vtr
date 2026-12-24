# Changelog: core-cache

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased, phase 7)

- A usage guide (`USAGE.md`) and its two examples; the README's teardown order says that
  every core flushes before any collects.
- Each core's cache has a cache line of its own (two threads on their own caches went
  from 43.6 to 12.1 ns a pair; README).
- Experimental: per-core size-class caches over one region, remote frees batched back to
  their owner through `sync::mpsc_ring` (decision 0029).
- Phase 7 review fixes (2026-12-09): a remote free past a full batch deferred by a full
  ring wrote past the batch's array (batches are now lists through the freed blocks); a
  remote double free panics at once; the teardown order is rounds of flush and collect.
