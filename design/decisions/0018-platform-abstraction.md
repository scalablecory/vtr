# 0018: Platform abstraction (first cut, x86-64 UEFI)

- Status: accepted (first cut, one architecture). The coroutine frame hooks below are
  retired by 0040: frames come from the default pool over the system pages,
  which the runtime installs; there is no `vtr_frame_allocate`.
- Date: 2026-12-06
- Phase: 3
- Governs: `hal/e1000/`, `hal/uefi/`, `hal/virtio/`, `hal/x86_64/`,
  `platforms/aarch64-uefi/`, `platforms/x86_64-uefi/`

## Context
Phase 3 brings the executor up on the M1 target (decision 0007): x86-64, UEFI, QEMU/KVM
q35. Libraries must not depend on platforms; the platform is a composition root.

## Alternatives
- A virtual "platform" interface consumed by libraries: runtime dispatch and a dependency
  from libraries onto a platform abstraction they do not need.
- Keep UEFI boot services running: simpler, but the firmware owns interrupts and timers.
- A concrete platform library that exposes concept-shaped pieces (clock, blocking source,
  config access, DMA mapper, memory provider) for the composition root to wire up (chosen).

## Decision
- `platforms/x86_64-uefi` builds `vtr::x86_64-uefi`, a static library providing
  `efi_main`. It calibrates the TSC (CPUID 0x15, else firmware `Stall()`), finds the ACPI
  RSDP, takes and validates the memory map, exits boot services, then loads its own GDT,
  IDT and identity page tables (1 GiB pages; `map_mmio` ranges uncached, and from 3 to
  4 GiB everything that the memory map does not name RAM), switches the local APIC to
  x2APIC with the TSC-deadline timer, masks the PICs, runs static initializers and calls
  the application's `platform::app_main()`.
- Pieces exposed to compositions: `tsc_clock` (a `time::clock`), `idle_source` (the
  run loop's blocking source: arms TSC deadline, `cli; check pending; sti; hlt`),
  `set_interrupt_sink` + `msi_for_line` (MSI vectors 48–111 map to
  `exec::interrupt_source` lines), `self_interrupt`, `map_mmio`, `identity_dma`,
  `port_config_access` for `pci`, `memory()` (a `span_provider` over the largest
  conventional region after a 16 MiB frame heap), serial `print`/`format`, `finish()`.
- Interrupt entry: 256 assembly stubs saving general registers only; the dispatcher TU is
  built with `-mgeneral-regs-only` and includes no standard headers (clang rejects
  libstdc++ under that flag). Exceptions print vector, error code, RIP, RSP and CR2 and end
  the run with failure.
- Runtime support: `memcpy`/`memmove`/`memset`/`memcmp`/`bcmp`/`strlen`, `__cxa_atexit`
  (no-op), `__cxa_pure_virtual`, panic handler, coroutine frame hooks backed by
  `alloc::free_list_heap`; `operator delete` panics.
- End of run: `finish(status)` writes isa-debug-exit (0x10 success, 0x11 failure; ignored
  when absent) and powers off through UEFI `ResetSystem`.

## Consequences
- Recorded hardware assumptions: invariant TSC (KVM `-cpu host` does not advertise it;
  only a warning), x2APIC and TSC-deadline required, 1 GiB pages required, DMA cache
  coherent and identity-mapped, firmware stack reused (no IST/TSS yet, so a stack overflow
  double-faults without a clean report).
- 128-bit division is avoided (no compiler-rt); the clock uses precomputed multipliers.
- Revisit for phase 8 (second architecture): split the arch-neutral parts (console,
  formatting, runtime support, boot timing) out of this directory.

## Evidence
`tick_demo_qemu`: tasks print timer ticks, ten self-IPIs reach a waiting task through the
interrupt sink, VM exits with success. `fault_demo_qemu`: `ud2` is reported as
`vtr exception 6 #UD` and the run fails as expected. Kernel 7.0 / QEMU q35 / OVMF 4M.
