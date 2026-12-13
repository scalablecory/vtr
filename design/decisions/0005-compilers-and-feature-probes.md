# 0005: Supported compilers and freestanding feature probes

- Status: accepted
- Date: 2026-12-06
- Phase: 0
- Governs: `cmake/toolchains/cortex-m33-freestanding.cmake`,
  `cmake/toolchains/riscv32-freestanding.cmake`, `cmake/vtr.cmake`,
  `tests/freestanding/probe.cpp`

## Decision
- Hosted: GCC 14 (`/usr/bin/g++-14`) and Clang 20 (`/usr/bin/clang++-20`), both on
  libstdc++ 14. Clang 18 is not supported: it cannot parse libstdc++ 14's `<expected>`.
- Native x86-64: Clang 20 only (`--target=x86_64-linux-gnu -ffreestanding`, see 0006).
- Language: `-std=c++23`, no modules.
- Compilers are pinned by absolute path in `CMakePresets.json`, because unversioned `clang`
  on the development machine is an unrelated llvm-mos toolchain.

## Feature-probe matrix
Checked by `tests/freestanding/probe.cpp`, compiled in the `kvm-x86_64` preset. Verified
2026-12-06 with Clang 20 + libstdc++ 14 headers, freestanding:

| Header / facility | Available freestanding |
|---|---|
| `<cstdint>`, `<cstddef>`, `<limits>`, `<type_traits>`, `<concepts>`, `<utility>` | yes |
| `<coroutine>` | yes |
| `<expected>`, `<optional>`, `<span>`, `<array>`, `<string_view>` | yes |
| `<atomic>`, `<bit>`, `<new>` (placement) | yes |
| `<algorithm>` (non-allocating algorithms) | yes |
| `<cstring>` | declarations only; the platform supplies `memcpy`, `memmove`, `memset`, `memcmp`, `strlen` |
| `<chrono>`, `<format>`, `<vector>`, `<string>` | not used in freestanding-capable code |

## Consequences
Freestanding-capable libraries define their own time types (see 0015) instead of
`<chrono>`.
