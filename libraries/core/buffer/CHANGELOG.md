# Changelog: buffer

Versions follow [decision
0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and
unlicensed (decision 0001).

## Unreleased

- A usage guide (`USAGE.md`) and five examples whose output is tested; the old
  `buffer_example` only exercised what `buffer_test` covers.
- Known hazards, now in the README; the code is as it was:
  "A small slice keeps its whole block." and "A full chain destroys what it refuses."
  "A moved-from chain keeps its size." and "An empty lease stays in a chain."
  "ThreadSanitizer reports `shared_slice`." and "A chain limits pieces, not bytes."
- Passes its tests on Windows (decision 0210); the library is unchanged.
- Breaking: `device_address` and the `dma_mapper` concept are gone; a device's view of
  a lease is `machine::dma_domain` (decision 0039).
- `share()`'s comment states the bound it asserts (headroom of `sizeof(shared_control)`)
  and what `share_headroom`'s rounding is for (the payload's alignment); a test covers
  both sides of the bound (phase 13h A5).

## 0.4.0 (2026-12-09, milestone M2)

- Preview: meets the [M2 definition](../../../plan/milestones.md#m2-definition); the M1c
  definition still holds. Moved to `libraries/core/` (decision 0024).
- Known hazards (README): borrowed spans outlive nothing.

## 0.3.0 (2026-12-08, milestone M1c)

- Preview: meets the [M1c definition](../../../plan/milestones.md#m1c-definition) (M1,
  hardened). No interface changes; phase 6c added tests and documented limits and hazards.

## 0.2.0 (2026-12-07, milestone M1b)

- Preview: meets the M1b release criteria
  ([milestones](../../../plan/milestones.md#m1b-definition)): standalone build, tests on
  GCC, Clang and ASan, example, benchmark, README, footprint gate.

## 0.1.0 (2026-12-06, milestone M1)

- First version, on the M1 path.
