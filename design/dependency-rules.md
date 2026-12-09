# Dependency rules

The machine-checkable form is [tools/check-deps/rules.json](../tools/check-deps/rules.json),
checked by `tools/check-deps/check_deps.py` against the manifest CMake writes for every
library (`<build>/vtr-manifest.json`) and against `#include <vtr/...>` lines in sources.

## Kinds

Every library declares one kind in its `vtr_library()` call:

| Kind | Meaning | May depend on |
|---|---|---|
| `portable` | No OS, hardware or hypervisor API. Freestanding-capable unless marked `hosted-only` in its README. Lives in `libraries/<area>/`. | `portable` |
| `hosted` | Uses an operating system API (Linux syscalls). Lives in `hal/`. | `portable`, `hosted` |
| `driver` | Device driver against explicit bus, DMA and interrupt interfaces. Lives in `hal/`. | `portable`, `driver` |
| `machine` | CPU and firmware code (paging, interrupts, boot services). Lives in `hal/`. | `portable`, `machine` |
| `platform` | Composition root for a bootable target. Lives in `platforms/`. | anything |
| `tool` | Development tooling (test harness, benchmarks). Never a dependency of a library target. | anything |

Outside `hal/`, `platforms/` and `tools/`, the non-test sources of a component (`include/`,
`src/`) may not include OS or hardware headers (`<sys/...>`, `<linux/...>`, `<unistd.h>`,
`<cpuid.h>`, ...) or use inline assembly (decision 0025). Instruction-set intrinsics
(SIMD) are allowed with a scalar fallback that the tests run.

## Named rules

- `http` may not depend, directly or transitively, on `executor`, `uring`, `tcp`, `netstack`
  or any `driver` or `platform`.
- `uring` may not depend on `executor`; `executor` may not depend on `uring`.
- `async-io` may not depend on `executor` (no scheduler in the contracts).
- No cycles.
- A source file may include `<vtr/X/...>` only if `X` is the library itself or one of its
  declared (transitive) dependencies. Tests and examples may also include their tool
  dependencies.
