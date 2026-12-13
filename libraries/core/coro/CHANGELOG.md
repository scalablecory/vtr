# Changelog: coro

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- `frame.hpp` no longer includes `<memory>` (it pulled `<ostream>` and `<format>` into
  every coroutine user, about a second of compile each); a file that used `<memory>`
  through it includes it itself (breaking for such files only).
- Frames from any allocator of the family (decision 0040), its type a template argument:
  `std::allocator_arg, A&` first, or a member coroutine's `coroutine_frame_allocator()`
  (`frame_allocator_owner`). A frame with no allocator comes from `alloc::default_pool`,
  not from the platform's `vtr_frame_allocate` hooks, which are removed (breaking).
- Type-erased frame storage is removed (breaking): `frame_resource`,
  `frame_resource_owner`, `coroutine_frame_resource()` and `use_frames`.
  `fixed_frame_pool` and `frame_pool_set` are allocators of the family; a set's fallback
  is always the default pool. Added `frame_allocator_source`, `frame_allocator_owner`,
  `default_frames`.
- Frames are aligned naturally (their size rounded up to a power of two, 16 to 64
  bytes); `fixed_frame_pool` blocks are aligned naturally for their size (any size
  holding a pointer).
- Known hazards (README): a stateful allocator must outlive its frames; fallback hides
  exhaustion (now into the default pool).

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
