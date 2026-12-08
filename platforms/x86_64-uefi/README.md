# x86_64-uefi

Status: preview (0.3.0). Decision 0018.

The no-OS platform for the M1 target: x86-64 under UEFI (QEMU/KVM q35 with OVMF). It takes
the firmware handoff, exits boot services and runs one core with its own GDT, IDT, identity
page tables, x2APIC and TSC-deadline timer, then calls `vtr::platform::app_main()`. The TSC
frequency comes from CPUID leaf 0x15, else from KVM's pvclock parameters (MSR
`0x4b564d01`, read once and released), else from timing firmware `Stall()`. The boot line
gives each stage: on QEMU/KVM the platform takes about 11 ms.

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

Example: `demo/tick_demo.cpp` (timers and an interrupt handoff on the executor, booted by
`tick_demo_qemu`); the M1 web app (`examples/web-app/uefi.cpp`) is the full composition.

Untrusted input: none (the firmware handoff is trusted; the tables and configuration space it leads to are parsed by `acpi` and `pci`, which are fuzzed)
Footprint gate: `m1_footprint_uefi`

## Ownership, interrupts, allocation

The platform owns the machine after `ExitBootServices`: the GDT, IDT and identity page
tables, the x2APIC and its timer, and the serial port. The firmware memory map is read
into a pool buffer sized from the firmware's own answer plus 32 descriptors of room
(`exit_boot.hpp`). It is replaced by a larger one only before ExitBootServices first
fails: after a failure UEFI allows only GetMemoryMap and ExitBootServices (2.10 7.4), so a
map that outgrows the room then is a panic. `map_mmio` maps a range uncached: a GiB page
of its own where nothing is mapped, or uncached 4 KiB pages inside memory already mapped
write-back (the low GiBs, where OVMF's 32-bit PCI window starts), so MMIO does not rely
on the firmware's MTRRs. Every conventional region above 1 MiB, up to `memory_regions_max` (32,
the largest kept), goes to `platform::memory()`, a `region_provider` that compositions
carve pools and DMA memory from, largest region first; nothing spans two regions. Its
first allocation is the free-list heap, `heap_bytes` long: 16 MiB unless the composition
defines `vtr::platform::heap_bytes` itself (the web app takes 2 MiB). Coroutine frames that no library resource takes (`vtr_frame_allocate`) come
from fixed blocks in four size classes (256 B to 16 KiB, 232 blocks, in `.bss`), O(1);
only a frame that fits no free block goes to the first-fit heap, counted
(`default_frames()`, `platform_frames` in the web app's `/stats`). Exhaustion of both
panics. DMA is identity
mapped and assumed cache-coherent (true for x86-64 with virtio under QEMU; recorded for
the hardware phases). Interrupt handlers do no work beyond acknowledging and marking an
`interrupt_source`; the idle source wakes the executor, which runs the handoff in task
context. Exceptions print the vector and registers and exit QEMU with a status.

Once the CPU tables are loaded the image leaves the firmware's stack for its own:
`main_stack_bytes` (256 KiB) in `.bss`, with an unmapped 4 KiB guard page below it (the
1 GiB page holding it is split down to 4 KiB pages). An overflow faults on the guard, and
pushing that fault's frame faults again; the double fault runs on its own stack (IST 1, in
a TSS), and the report says `vtr: stack overflow`. NMI and machine check also have their
own 16 KiB stacks (IST 2 and 3); those stacks have no guard pages.

Page permissions: the identity map is 1 GiB pages, read-write and no-execute (EFER.NXE),
except the image's text (read-execute) and rodata (read-only, CR0.WP set so the kernel
is held to it), which are mapped in 4 KiB pages, and the firmware's runtime-services code
(executable, for ResetSystem). The null page and the stack guard are not mapped. A page
fault is reported with its kind: `null pointer dereference`, `write to a read-only page`,
`execution of a no-execute page` or `stack overflow`.

## Not supported

More than one core (phase 7), real hardware (phases 14 and 15; QEMU/KVM q35 with OVMF
only), legacy BIOS boot, Secure Boot, an IOMMU, xAPIC (x2APIC is required), a TSC that is
not invariant (a warning is printed and time may drift), power management, a framebuffer
console.

## Verification

- QEMU tests (`kvm-x86_64` preset): `boot_smoke_qemu`, `tick_demo_qemu` (timers, the
  interrupt handoff, boot timing), `entropy_contract_qemu` (RDSEED/RDRAND through the
  entropy contract), `fault_demo_qemu` (exception reporting and exit status),
  `stack_overflow_qemu` (unbounded recursion ends in a diagnosed #DF and a failure exit,
  not a triple fault), `null_deref_qemu`, `write_text_qemu` and `exec_data_qemu` (each
  forbidden access ends in a diagnosed #PF), `memory_qemu` (every region is used, the
  composition's heap size is honoured, the map came through a pool buffer), `mmio_qemu`
  (an MMIO range in a write-back GiB gets uncached pages, its neighbours stay cached).
- Host test `exit_boot_test`: the ExitBootServices retry calls no pool service after a
  failure, a map that outgrows its room then fails loudly, and the attempts are bounded.
- Host test `tsc_math_test`: tick and nanosecond conversions and deadline ticks over a
  day of uptime at several frequencies.
- The M1 acceptance test (`m1_uefi`) and the 24-hour soak run the web app on it.

## Benchmarks

2026-12-07, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads, not pinned), clang 20
optimized (linux-clang), fastest of 5 runs at a 1-minute load average of 4.2 to 6.6 (the
machine is shared). Reproduce with `tools/bench/collect.py tsc_math_bench`.

| Benchmark | ns/op |
|---|---|
| TSC ticks to nanoseconds | 0.7 |
| deadline to TSC tick | 3.7 |

The runtime's memory functions, timed in the guest (`runtime_bench` image, run by
`runtime_bench_qemu`; the same machine under KVM, 2026-12-08, fastest of 5 rounds), against
the versions they replaced: rep movsb at every size, `std; rep movsb` backward, and a
bytewise memcmp. ns per call:

| Size | memcpy | was | memmove backward | was | memcmp (equal) | was |
|---|---|---|---|---|---|---|
| 8 B | 3.5 | 12.8 | 4.6 | 63.2 | 2.8 | 5.7 |
| 64 B | 5.3 | 12.8 | 6.4 | 83.3 | 3.9 | 7.3 |
| 256 B | 9.6 | 16.8 | 11.8 | 150.8 | 7.1 | 35.7 |
| 1500 B | 32.8 | 33.3 | 54.4 | 598.8 | 55.3 | 267.2 |
| 64 KiB | 2937 | 2940 | 2555 | 24008 | 338 | 2111 |

rep movsb has a fixed start-up cost (about 13 ns), so copies under 512 bytes go a word at a
time; backward rep movsb is microcoded and an order of magnitude slower than a word loop.
