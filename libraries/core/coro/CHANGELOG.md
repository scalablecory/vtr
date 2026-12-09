# Changelog: coro

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.4.0 (2026-12-09, milestone M2)

- Preview: meets the [M2 definition](../../../plan/milestones.md#m2-definition); the M1c definition still holds. Moved to `libraries/core/` (decision 0024).
- Known hazards (README): frame sizes depend on the compiler; fallback hides exhaustion.

## 0.3.0 (2026-12-08, milestone M1c)

- Preview: meets the [M1c definition](../../../plan/milestones.md#m1c-definition) (M1, hardened).

- `frame_resource_owner` and `use_frames`: member coroutines of a class naming a resource, or free coroutines taking `use_frames` first, allocate their frames from it with no allocator argument.
- `frame_pool_set<Pools...>`: size classes of `fixed_frame_pool`s with a counted fallback; `fixed_frame_pool::owns`, `block_count`.
- Fix: a `when_all` that was never awaited leaked its children's frames and the tasks they held; it now frees them. Destroying the awaiter while its children still run asserts (they would resume a freed parent). The awaiter is no longer copyable.

## 0.2.0 (2026-12-07, milestone M1b)

- Preview: meets the M1b release criteria ([milestones](../../../plan/milestones.md#m1b-definition)): standalone build, tests on GCC, Clang and ASan, example, benchmark, README, footprint gate.

## 0.1.0 (2026-12-06, milestone M1)

- First version, on the M1 path.
