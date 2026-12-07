# Pay-for-use acceptance criteria

How the principle in [principles.md](principles.md) is measured. A library or feature is not
accepted until each applicable check below exists and passes in CI.

## What is measured

| Check | Tool | Gate |
|---|---|---|
| Absent features link no code | `tools/footprint/footprint.py check`: symbol patterns that must not appear in a binary | Hard failure |
| Section sizes per profile | `tools/footprint/footprint.py report`: `.text`, `.rodata`, `.data`, `.bss` | Reported; budgets after baselines (phase 7) |
| Hot-type layout | `static_assert(sizeof(T) == N)` and `alignof` in each library's tests | Hard failure; changing a size is a reviewed change |
| No global initializers | `footprint.py check --no-init-array` on freestanding images: `.init_array` must be empty unless a decision record allows an entry | Hard failure |
| Allocation counts | Tests count allocations through the provider or a counting operator new for representative operations | Hard failure where a test asserts zero |
| Inactive-feature cost | For a feature with runtime activation, a test or benchmark compares the inactive configuration with a build that omits it | Reported; regressions investigated |
| Atomics in single-core profile | `footprint.py check` forbids `lock`-prefixed instructions outside the allowlisted interrupt handoff functions | Hard failure for the bootable image |

## Rules for authors

- An optional feature is a separate CMake target, a template parameter or an `if constexpr`
  branch. A runtime flag is acceptable only when the feature is negotiated at run time, and
  its inactive state is documented.
- A disabled feature must not add fields to hot types. Use separate types, sidecar state or
  `[[no_unique_address]]` empty policies.
- No namespace-scope object may have a dynamic initializer in a freestanding-capable library.
  Use `constinit`.
- Diagnostics are counters in plain structs owned by the component; dumping them is the
  `telemetry` library's job and absent when it is not linked.
