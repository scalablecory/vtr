# x86_64-uefi

Status: preview (0.3.0). Decision 0018.

The no-OS platform for the M1 target: x86-64 under UEFI (QEMU/KVM q35 with OVMF). Since
decision 0025 it is the composition root only: the CPU is `hal/x86_64` (GDT, IDT, identity
page tables, x2APIC, TSC-deadline timer, COM1, RDSEED/RDRAND, MMIO), the firmware
`hal/uefi` (ExitBootServices, the memory map, the RSDP, reset). It takes the firmware
handoff, calibrates the TSC (through `x86_64::calibrate_tsc`, with firmware `Stall()` as
the fallback), exits boot services, sets up the CPU and memory, then calls
`vtr::platform::app_main()`. The boot line gives each stage: on QEMU/KVM the platform
takes about 11 ms.

- `include/vtr/platform/platform.hpp`: the machine services under their platform names
  (clock, idle source, interrupt sink and MSI messages, MMIO mapping, identity DMA, PCI
  port config access, serial console, from `hal/x86_64`), the memory provider and heap
  size, boot information and timing, `finish()`.
- `src/entry.cpp`: `efi_main`, the boot order, the memory provider and heap, `finish()`.
- `src/runtime.cpp`: `memcpy` and the other C functions, coroutine frame pools,
  `vtr_panic_handler`, `std::terminate`.
- `demo/tick_demo.cpp`: timer ticks plus a self-IPI interrupt handoff (`tick_demo_qemu`).
- `demo/fault_demo.cpp`: exception reporting (`fault_demo_qemu`).
- `smoke/boot_smoke.cpp`: the phase 0 do-nothing image.

Images are built with `vtr_uefi_image()` and run with `vtr_qemu_test()`
(`cmake/vtr-native.cmake`, `tools/test-runner/qemu_run.py`). Only the `kvm-x86_64` preset
builds this directory; the host tests of its parts are in `hal/x86_64` and `hal/uefi`.

Example: `demo/tick_demo.cpp` (timers and an interrupt handoff on the executor, booted by
`tick_demo_qemu`); the M1 web app (`examples/web-app/uefi.cpp`) is the full composition.

Untrusted input: none (the firmware handoff is trusted; the tables and configuration space it leads to are parsed by `acpi` and `pci`, which are fuzzed)
Footprint gate: `m1_footprint_uefi`

## Ownership, interrupts, allocation

The platform owns the machine after `ExitBootServices`, through `hal/x86_64` (the CPU
tables, the x2APIC and its timer, the serial port, `map_mmio`; its README has the details)
and `hal/uefi` (the memory map, read into a pool buffer with 32 descriptors of room and
never replaced after a failed ExitBootServices; a failure or a malformed map is a panic).
Every conventional region above 1 MiB, up to `memory_regions_max` (32,
the largest kept), goes to `platform::memory()`, a `region_provider` that compositions
carve pools and DMA memory from, largest region first; nothing spans two regions. Its
first allocation is the free-list heap, `heap_bytes` long: 16 MiB unless the composition
defines `vtr::platform::heap_bytes` itself (the web app takes 2 MiB). Coroutine frames that no library resource takes (`vtr_frame_allocate`) come
from fixed blocks in four size classes (256 B to 16 KiB, 232 blocks, in `.bss`), O(1);
only a frame that fits no free block goes to the first-fit heap, counted
(`default_frames()`, `platform_frames` in the web app's `/stats`). Exhaustion of both
panics. DMA is identity
mapped and assumed cache-coherent (true for x86-64 with virtio under QEMU; recorded for
the hardware phases). Exceptions print the vector and registers, then panic: the runtime's
`vtr_panic_handler` prints the message and `finish(1)` exits QEMU with status 35.

Once the CPU tables are loaded the image leaves the firmware's stack for its own
(`main_stack_bytes`, 256 KiB, with a guard page; `hal/x86_64`). The page permissions come
from the image's sections (`linker.ld`: `__text_start`, `__rodata_start`, `__data_start`,
passed to `x86_64::setup_cpu`), and the firmware's runtime-services code stays executable
for ResetSystem.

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
- Host tests of its parts: `exit_boot_test`, `memory_map_test` and `memory_map_fuzz`
  (`hal/uefi`), `tsc_math_test` and `x86_64_entropy_test` (`hal/x86_64`).
- The M1 acceptance test (`m1_uefi`) and the 24-hour soak run the web app on it.

## Benchmarks

The clock arithmetic's numbers are in `hal/x86_64`'s README. The runtime's memory functions, timed in the guest (`runtime_bench` image, run by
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
