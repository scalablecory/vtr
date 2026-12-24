# Dependency rules

The machine-checkable form is [tools/check-deps/rules.json](../tools/check-deps/rules.json),
checked by `tools/check-deps/check_deps.py` against the manifest CMake writes for every
library (`<build>/vtr-manifest.json`) and against `#include <vtr/...>` lines in sources.

A component's `tests/`, `examples/`, `fuzz/` and `detail/` headers are its own: no other
component reaches them, by an include directory, a quoted `#include` or
`<vtr/x/detail/...>`. A fake a second component needs moves to the owner's
`include/vtr/<name>/testing/` and becomes a declared dependency. The cases that predate
the check are listed in
[tools/check-deps/foreign-includes.json](../tools/check-deps/foreign-includes.json), to be
removed one by one (phase 13h D5), never added to.

## Kinds

Every library declares one kind in its `vtr_library()` call:

| Kind | Meaning | May depend on |
|---|---|---|
| `portable` | No OS, hardware or hypervisor API. Freestanding-capable unless marked `hosted-only` in its README. Lives in `libraries/<area>/`. | `portable` |
| `hosted` | Uses an operating system API (Linux syscalls). Lives in `hal/`. | `portable`, `hosted` |
| `driver` | Device driver against explicit bus, DMA and interrupt interfaces. Lives in `hal/`. | `portable`, `driver` |
| `machine` | CPU and firmware code (paging, interrupts, boot services). Lives in `hal/`. | `portable`, `machine`, `driver` |
| `platform` | Composition root for a bootable target. Lives in `platforms/`. | anything but `tool` |
| `tool` | Development tooling (test harness, benchmarks). Never a dependency of a library target. | anything |

Outside `hal/`, `platforms/` and `tools/`, the non-test sources of a component (`include/`,
`src/`) may not include OS or hardware headers (`<sys/...>`, `<linux/...>`, `<unistd.h>`,
`<cpuid.h>`, ...) or use inline assembly (decision 0025). Instruction-set intrinsics
(SIMD) are allowed with a scalar fallback that the tests run. `examples/` holds no
components, so the check does not read it; its Linux programs include OS headers.

One portable library links code of the operating system: in a hosted build `allocators`
brings the system's page source, the archive `vtr::system-pages`, so that a program that
takes memory links without naming it (decision 0113 item 5). Its own sources name no
system. `system_pages` in `cmake/registry.json` names the library and the components that
make the archive, and the check refuses any other.

## Named rules

The lists are in `rules.json` (`forbidden_transitive`, `forbidden_kinds_transitive`); it
is the form that is checked, and this section only says what the rules are for.

- The protocol libraries stay transport-free: `http`, `http2`, `quic` and `tls` may not
  depend, directly or transitively, on `executor`, `uring`, `tcp` or `netstack`, nor on
  any `driver`, `platform` or `hosted` component. `http` may not depend on `tls`,
  `http2` or `quic` either, `http2` not on `tls` or `quic`, `quic` not on `udp`, `http`
  or `http2`, and `tls` not on `http`.
- `uring` may not depend on `executor`; `executor` may not depend on `uring`.
- The contract libraries carry no scheduler: `async-io`, `gpio`, `spi`, `i2c`, `i2s` and
  `pwm` may not depend on `executor`.
- `xhci` may not depend on `executor`, `pci` or `dwc2`.
- No cycles.
- A source file may include `<vtr/X/...>` only if `X` is the library itself or one of its
  declared (transitive) dependencies. Tests and examples may also include their tool
  dependencies.
