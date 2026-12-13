# 0038: Standard-library use in freestanding profiles, and the constrained profile

- Status: accepted (decided by Claude under the owner's 2026-12-09 delegation). The
  constrained profile's fixed frame pools are replaced by 0040 (accepted
  2026-12-10): a 64 KiB page region under the default pool.
- Date: 2026-12-09
- Phase: 8
- Governs: `cmake/toolchains/cortex-m33-freestanding.cmake`, `hal/cortex_m/`,
  `hal/riscv/`, `hal/rp2350/`, `libraries/core/time/`, `libraries/io/executor/`,
  `libraries/net/tcp/`, `platforms/mps2-an505/`, `tools/check.py`, `tools/ci.sh`,
  `tools/ci/setup-github.sh`

## Context
Decisions 0005 and 0006 settled the standard headers for one native target, x86-64 under
Clang 20 with the host's libstdc++ 14. Phase 8 adds two: AArch64 (the same approach,
decision 0036) and a constrained profile on a 32-bit Cortex-M33 (QEMU `mps2-an505`), and
asks for a decision on standard-library compatibility across freestanding profiles.

The Cortex-M33 differs from the 64-bit targets in what the headers assume:
- There is no `unsigned __int128`, which `time::tick_scale` used for its products.
- 64-bit atomic read-modify-write is not lock-free (no LDREXD/STREXD on ARMv8-M
  Mainline). `std::atomic<std::uint64_t>::fetch_or` becomes a libatomic call, and
  `exec::interrupt_source` used one in interrupt context.
- Clang cannot target it with the host's libstdc++ (the Linux headers assume a hosted
  32-bit Arm ABI), and this machine has no Arm build of libc++. The only C++ toolchain
  for `arm-none-eabi` installed is devkitARM's GCC 16.1, which brings its own libstdc++
  headers (freestanding mode) and libgcc. Its multilibs have no ARMv8-M one.

## Alternatives
1. One toolchain for all native targets (Clang), with a project-built libc++ for
   `thumbv8m.main-none-eabi`: a large build to maintain, for one profile.
2. GCC `arm-none-eabi` for the constrained profile, its own freestanding libstdc++
   headers, libgcc from the closest multilib (Thumb ARMv6-M, whose code runs unchanged
   on ARMv8-M Mainline); Clang 20 stays the compiler of the 64-bit native targets.
3. A project-supplied minimal set of standard headers for every freestanding profile.
   That reimplements the standard library permanently (rejected in 0006 for the same
   reason).

## Decision
Option 2, with one rule for every freestanding profile:

- **Allowed standard headers.** Freestanding-capable code (portable and driver kinds) may
  include only the headers in the matrix below. `tests/freestanding/probe.cpp`
  includes all of them, and the freestanding link probe links every compiled portable
  library and driver against the platform runtime. Both build in each freestanding
  preset (`kvm-x86_64`, `qemu-aarch64`, `qemu-cortex-m`), so a header or runtime symbol
  that one profile lacks fails that profile's build.
- **No assumption of 64-bit word size.** Portable code does not use `__int128` without a
  `__SIZEOF_INT128__` fallback, and its atomics are lock-free on every profile.
  `exec::interrupt_source` keeps its pending lines in the widest word whose atomics are
  always lock-free: 64 lines on the 64-bit targets, 32 on Cortex-M. The platform does
  not supply `__atomic_*_8` helpers, so a 64-bit atomic in a Cortex-M build fails to
  link instead of silently taking a lock.
- **The platform supplies the runtime:** `memcpy`, `memmove`, `memset`, `memcmp`, `strlen`,
  the ARM EABI `__aeabi_mem*` names, `std::terminate`, `__cxa_pure_virtual`,
  `vtr_panic_handler` and the coroutine frame hooks. No libc, no libstdc++ library code
  (headers only), no libsupc++.
- **The constrained profile has no heap.** Coroutine frames come from fixed pools in
  the platform, with no fallback. A frame that does not fit panics with a message, which
  `cm_frames_qemu` checks. The main stack has a hardware limit (MSPLIM), and
  `cm_overflow_qemu` checks that an overflow faults and is reported.
- **Toolchain:** `cmake/toolchains/cortex-m33-freestanding.cmake` uses the
  `arm-none-eabi` GCC found at `VTR_ARM_NONE_EABI`, which defaults to devkitARM's install
  path. devkitARM is a third-party dev tool here: only its compiler, its headers and
  libgcc's integer and soft-float helpers are used. libgcc's helpers are runtime support
  the compiler emits calls to, not project runtime code.

## Feature-probe matrix (supersedes 0005's)
Verified 2026-12-09.

| Header / facility | x86-64 (Clang 20, libstdc++ 14) | AArch64 (Clang 20, libstdc++ 14) | Cortex-M33 (GCC 16.1, libstdc++ 16 freestanding) |
|---|---|---|---|
| `<cstdint>`, `<cstddef>`, `<limits>`, `<type_traits>`, `<concepts>`, `<utility>` | yes | yes | yes |
| `<coroutine>` | yes | yes | yes |
| `<expected>`, `<optional>`, `<span>`, `<array>`, `<string_view>` | yes | yes | yes |
| `<atomic>`, `<bit>`, `<new>` (placement) | yes | yes | yes; 64-bit atomics are not lock-free and are not linked |
| `<algorithm>` (non-allocating) | yes | yes | yes |
| `<cstring>` | declarations; the platform defines the functions | the same | the same, plus `__aeabi_mem*` |
| `unsigned __int128` | yes | yes | no: `tick_scale` uses its 32-bit-half product |
| `<chrono>`, `<format>`, `<vector>`, `<string>` | not used in freestanding-capable code | the same | the same |

## Consequences
- The constrained profile is a third native toolchain to keep working. `ci.sh all` builds
  and tests the `qemu-cortex-m` preset, and fails on a machine without the toolchain
  rather than passing silently. clang-tidy checks the Cortex-M sources against the cross
  compile database, given GCC's header search list (`check.py`'s
  `gcc_cross_tidy_args`).
- Found while bringing the profile up:
  - `uint32_t` is `unsigned long` on arm-none-eabi: `tcp.cpp` mixed it with `size_t` in
    `std::min`.
  - A `frame_pool_set` with a null fallback recurses through the platform's
    `vtr_frame_allocate` when it is exhausted. The platform gives an explicit empty
    fallback, and `cm_frames_qemu` fails without it.
- Composing the networking libraries for Cortex-M is not attempted. The profile has no
  networking by scope, and their 64-bit counters and buffer sizes have not been checked
  on 32 bits.
- When an Arm build of libc++ or a Clang-compatible ARMv8-M libstdc++ is available, the
  constrained profile can move to Clang. The matrix above is the test.
