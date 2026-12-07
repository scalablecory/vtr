# Dependency rules

The machine-checkable form is [tools/check-deps/rules.json](../tools/check-deps/rules.json),
checked by `tools/check-deps/check_deps.py` against the manifest CMake writes for every
library (`<build>/vtr-manifest.json`) and against `#include <vtr/...>` lines in sources.

## Kinds

Every library declares one kind in its `vtr_library()` call:

| Kind | Meaning | May depend on |
|---|---|---|
| `portable` | No OS, hardware or hypervisor API. Freestanding-capable unless marked `hosted-only` in its README. | `portable` |
| `hosted` | Uses an operating system API (Linux syscalls). | `portable`, `hosted` |
| `driver` | Device driver against explicit bus, DMA and interrupt interfaces. | `portable`, `driver` |
| `platform` | Composition root for a bootable target. | anything |
| `tool` | Development tooling (test harness, benchmarks). Never a dependency of a library target. | anything |

## Named rules

- `http` may not depend, directly or transitively, on `executor`, `uring`, `tcp`, `netstack`
  or any `driver` or `platform`.
- `uring` may not depend on `executor`; `executor` may not depend on `uring`.
- `async-io` may not depend on `executor` (no scheduler in the contracts).
- No cycles.
- A source file may include `<vtr/X/...>` only if `X` is the library itself or one of its
  declared (transitive) dependencies. Tests and examples may also include their tool
  dependencies.
