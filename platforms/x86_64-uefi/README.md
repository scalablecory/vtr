# x86_64-uefi

Status: experimental (0.1.0). Decision 0018.

The no-OS platform for the M1 target: x86-64 under UEFI (QEMU/KVM q35 with OVMF). It takes
the firmware handoff, exits boot services and runs one core with its own GDT, IDT, identity
page tables, x2APIC and TSC-deadline timer, then calls `vtr::platform::app_main()`.

- `include/vtr/platform/platform.hpp`: clock, idle source, interrupt sink and MSI messages,
  MMIO mapping, identity DMA, PCI port config access, memory provider, serial console,
  boot timing, `finish()`.
- `include/vtr/platform/cpu.hpp`, `uefi.hpp`: instruction wrappers and UEFI definitions.
- `include/vtr/platform/tsc_math.hpp`: tick and nanosecond conversions, and the tick a
  timer deadline is armed for (host test `tsc_math_test`). The idle source checks, with
  interrupts off, whether the one-shot timer already fired by comparing the TSC with the
  value it programmed. A soak run found the earlier version idling 100 s past a 20 ms
  timer: the tick multiplier was 1e-6 short, so deadlines fired early by an amount growing
  with uptime, and an early fire just before `cli` was mistaken for "not yet".
- `demo/tick_demo.cpp`: timer ticks plus a self-IPI interrupt handoff (`tick_demo_qemu`).
- `demo/fault_demo.cpp`: exception reporting (`fault_demo_qemu`).
- `smoke/boot_smoke.cpp`: the phase 0 do-nothing image.

Images are built with `vtr_uefi_image()` and run with `vtr_qemu_test()`
(`cmake/vtr-native.cmake`, `tools/test-runner/qemu_run.py`). Only the `kvm-x86_64` preset
builds this directory; hosted presets build only its host tests.
