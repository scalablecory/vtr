# 0025: Compile-time hardware abstraction layer

- Status: accepted (by the owner, 2026-12-08)
- Date: 2026-12-08
- Phase: 7
- Governs: `cmake/`, `examples/`, `hal/`, `libraries/`, `platforms/`, `tools/`

## Context
Phase 7 asks for a `hal/` behind which every hardware-, hypervisor- or host-OS-specific
implementation sits (uring and the Linux entropy source, the x86-64 UEFI platform, the
drivers, and later the Raspberry Pi, RP2350, ESP32 and Hyper-V backends), selected
statically, with `tools/check-deps` enforcing that only `hal/` and composition roots name
hardware APIs. Decision 0024 grouped the libraries and left `libraries/hosted/` for this
record to absorb; decision 0018 asked that the arch-neutral parts of the UEFI platform be
split out before phase 8.

What exists on 2026-12-08:
- The interfaces are already concepts in portable libraries: streams, datagrams and packet
  devices (`async-io`), clocks and timers (`time`), entropy (`random`), memory providers
  (`allocators`), PCI configuration access (`pci`), the virtio transport (`virtio`), and
  the executor's interrupt and idle sources (`executor`). A backend is chosen by naming
  its type in a composition; nothing is dispatched at run time.
- Machine services the platform hands out without a concept: `map_mmio`, `identity_dma`
  (the driver takes `Dma&` as a template parameter with no named requirements),
  `msi_for_line`, `set_interrupt_sink`, console output and `finish`.
- Outside `libraries/hosted/`, `platforms/` and examples, no non-test source includes an
  OS or hardware header or uses inline assembly. Two portable libraries use x86 SIMD
  intrinsics behind `#if` with a scalar fallback (`http` scanning, `ip` checksum).

## Alternatives
- A. Directory only: move `libraries/hosted/` and `drivers/` under `hal/`, keep everything
  else. Cheap, but leaves the unnamed machine services and the platform's mix of
  arch-neutral and x86 code as they are, so a second backend would copy them.
- B. Interfaces and backends: name the missing machine-service concepts in a portable
  header-only library, and put every implementation under `hal/<backend>/`, with
  `platforms/` reduced to composition roots. Costs one more move of directories and the
  docs, and the concept work; adds nothing to any binary (concepts only).
- C. A runtime HAL (a table of function pointers or virtual interfaces per backend).
  Rejected: an unselected backend would still be linked and called through, against
  pay-for-use; and the existing concept-based selection already works.

## Decision
B.

- Interfaces: a header-only portable library `libraries/platform/machine` defines the
  concepts still missing: `dma_mapper` (lease to device address, with the coherency it
  assumes stated as a trait), `mmio_mapper`, `interrupt_lines` (line to vector, sink
  registration) and `console`. The existing concepts stay where they are; the README of
  `machine` lists every HAL concept and where it lives, so a new backend has one checklist.
- Backends under `hal/`:
  - `hal/linux/`: `uring`, `random-linux`, `allocators-hosted` (from `libraries/hosted/`).
  - `hal/virtio/`: the virtio driver (from `drivers/virtio`); later drivers go beside it.
  - `hal/x86_64/`: CPU, paging, APIC, interrupt entry, TSC clock, RDSEED/RDRAND entropy.
  - `hal/uefi/`: boot (memory map, ExitBootServices, ACPI RSDP), firmware console and
    reset.
  - Later: `hal/aarch64/`, `hal/rpi/`, `hal/rp2350/`, `hal/esp32/`, `hal/hyperv/`.
- `platforms/x86_64-uefi` becomes the composition root only: it links `hal/x86_64` and
  `hal/uefi`, provides `efi_main` and the runtime support (`memcpy`, frame hooks, panic),
  and is what applications link. Its public header keeps today's names, so compositions do
  not change.
- Kinds: `hosted` and `driver` stay, and a `machine` kind is added for CPU and firmware
  code. All three may live only under `hal/`; `portable` libraries may not live there.
- Enforcement in `tools/check-deps`: outside `hal/`, `platforms/` and `examples/`, a
  non-test source may not include an OS or hardware header (`<sys/...>`, `<linux/...>`,
  `<unistd.h>`, `<cpuid.h>`, ...) or use inline assembly. CPU instruction-set intrinsics
  (SIMD) are allowed in portable code when guarded by `#if` with a scalar fallback that
  the tests also run: they are ISA, not hardware APIs. Tests are exempt (fork-based death
  tests use `<sys/wait.h>`). Amended 2026-12-09 (phase 7 review: a deny-list of headers
  missed quoted includes, `<sched.h>`, `<x86intrin.h>` and every spelling of `asm` but
  two): portable code includes by an allow-list (`vtr/` headers, the C++ standard
  library, the SIMD headers), and `asm`, `__asm`, `__asm__` and `__builtin_ia32_`/`_arm_`
  builtins are refused in any form; `check_deps.py --self-test` holds the spellings.
- Unchanged: `uring` stays usable without the executor, `http` without the native stack
  (the named rules in `rules.json` keep their component names).

## Consequences
- Easier: phase 8 adds `hal/aarch64` beside `hal/x86_64` and reuses `hal/uefi`; a new
  board is a new `hal/` backend and a composition root; the check-deps rule makes a stray
  syscall or port write in portable code a build failure.
- Harder: a second directory move in phase 7 (docs, skills and plans change again; links
  in old commit messages go stale); `virtio` gains a `dma_mapper` constraint that test
  doubles must meet.
- Pay-for-use: none. Concepts and directories add no code; selection stays static.
- Revisit if a backend needs run-time selection (for example one image for two boards):
  it would be one composition holding both backends and choosing at boot, still without
  a registry.

## Evidence
- `git grep` for OS and hardware headers and for inline assembly over `libraries/` and
  `drivers/` (2026-12-08): only tests, `libraries/hosted/` and the SIMD paths in `http`
  and `ip`.
- Decision 0018's consequence "revisit for phase 8: split the arch-neutral parts out".
