# 0009: Feature composition

- Status: accepted (revisited each phase)
- Date: 2026-12-06
- Phase: 0
- Governs: `examples/web-app/`, `hal/linux/allocators-hosted/`,
  `hal/windows/allocators-windows/`

## Decision
In order of preference:
1. **Separate libraries or targets** for separable features (for example the native network
   stack versus `uring` sockets; `allocators` versus `allocators-hosted`).
2. **Static composition** with concepts and templates for policies inside a library
   (congestion control, clocks, I/O sources), using `[[no_unique_address]]` for empty
   policies.
3. **`if constexpr` on profile constants** (`__STDC_HOSTED__`) for profile differences
   inside one header, for example the default coroutine frame allocator.
4. **Runtime flags** only for capabilities negotiated at run time (VirtIO features, io_uring
   probes), with the inactive cost documented.

CMake `option()`s that change object layout are not used: a library has one layout per
profile, so ABI cannot diverge between consumers.

## Consequences
More targets, and composition roots that name what they use. Cost budgets are set in phase 7
from measured baselines; until then footprint reports are informational except for the hard
symbol checks.
