# mps2-an505

Status: experimental (0.1.0). Decision 0038.

The constrained profile's platform (phase 8): QEMU's `mps2-an505`, an Arm MPS2+ FPGA image
with the SSE-200 subsystem and a Cortex-M33 in Secure state. There is no firmware, no
heap, no MMU and no networking. QEMU loads the ELF and the core starts at the vector table
in the code SRAM. This directory is the composition root; the machine is `hal/cortex_m`.

- `src/startup.cpp`:
  - the vector table: every external interrupt goes to `vtr_cm_irq`, and the faults go
    to `vtr_cm_fault`;
  - reset: copies .data, clears .bss, calls `cortex_m::setup` with the board (UART0,
    timers 0 and 1, a 20 MHz clock, interrupt lines on expansion interrupts 80 to 87,
    the stack limit), runs the static constructors, then calls `app_main` and
    `finish`.
- `src/runtime.cpp`: the C memory functions and the ARM EABI's `__aeabi_mem*`, panic,
  `std::terminate`, and the 64 KiB page region the default pool takes coroutine frames
  from (decision 0040; installed by `startup.cpp` after the .bss is cleared).
- `link.ld`: code and read-only data at 0x10000000 (code SRAM, Secure alias). Data, .bss
  and a 16 KiB main stack are at 0x38000000 (SSRAM2, Secure alias); .data loads with the
  code.
- `include/vtr/platform/platform.hpp`: the arch-neutral names this profile has
  (`clock`, `interrupt_lines`, `idle_source`, `print`, `finish`, `default_frames`). It has
  no `entropy`, `memory()`, `mmio` or PCI.

Only the `qemu-cortex-m` preset builds this directory (`tools/check.py test -p
qemu-cortex-m ...`). It needs an `arm-none-eabi` GCC: devkitARM's by default, or the one
at `VTR_ARM_NONE_EABI` (decision 0038).

Example: `demo/constrained_demo.cpp` (`cm_constrained_qemu`).

Untrusted input: none (no network, device or file input)
Footprint gate: `cm_constrained_footprint`

## Ownership, interrupts, allocation

- Nothing allocates after reset except coroutine frames, which come from the default
  pool (one CPU: neither the pool nor the system page heap under it has an atomic
  instruction; `runtime.cpp` asserts it) over the page region, in 16 KiB arena chunks
  (`VTR_ALLOC_CPU_CHUNK_BYTES`). When the region is used up the next frame panics with
  "coroutine frame allocation failed". `default_frames()` reports the default pool's
  counters: blocks allocated, those too large for a bucket ("fallbacks"), blocks in use,
  and the largest bucket carved or large request, so a composition can size the region.
- Interrupts run on the main stack, which has a hardware limit (MSPLIM). An overflow is
  a UsageFault reported from a fault stack of its own.
- `finish` exits QEMU through semihosting: status 33 for success, 35 for failure, as on
  the UEFI platforms.

## Known hazards

- **Addresses are QEMU's model.** They are taken from the AN505 application note and QEMU's
  `mps2-tz` model and checked only under QEMU: the UART at 0x50200000, timers at
  0x50000000 and 0x50001000 (interrupts 3 and 4), the 20 MHz clock, and interrupts 80
  to 87 being free. A real MPS2+ board is phase 15.
- **The page region is sized for the demo.** A larger composition must check
  `default_frames()` and resize the region in `src/runtime.cpp`; it is not configurable
  per image yet. Frames freed go back to the pool's free lists by size class, never to
  the region, so the peak of each class counts.

## Not supported

Non-Secure images and TrustZone partitioning, the MPU, the FPU (soft float), Ethernet
(the AN505's LAN9220 is not driven), entropy (the AN505 has no TRNG model in QEMU),
more than one core, and a heap.

## Verification

`qemu-cortex-m` preset, `qemu-system-arm -machine mps2-an505` under TCG:
- `cm_constrained_qemu`: two tickers sleeping on the timer, ten NVIC-raised lines
  handed to a waiting task, every frame back in its pool, ten device interrupts counted,
  and the elapsed time within bounds.
- `cm_overflow_qemu`: a runaway recursion ends in "stack overflow (main stack limit)" and a
  panic, with exit status 35.
- `cm_frames_qemu`: a chain of 4096 awaits, all frames alive at once, needing more than
  the 64 KiB region. This ends in the frame-allocation panic, not in corruption.
- `cm_constrained_footprint`: the image has the Cortex-M backend, the executor and the
  default pool, but no x86-64, AArch64, UEFI or general-purpose heap code, no `malloc`
  and no static constructors.
- `cm_runtime_bench_qemu`: the costs below.
- The freestanding link probe links every compiled portable library and driver against
  this runtime (decision 0038).

## Benchmarks

`cm_runtime_bench` (in the guest, by the platform clock; TCG on the development host, so
these are emulator costs, comparable between runs only):

2026-12-09, Intel Core i7-4810MQ host, QEMU TCG, load average 0.1, three runs:

| Operation | ns per operation (emulated) |
|---|---|
| clock read (two MMIO timer reads, wrap check) | 1220 to 1234 |
| task switch (yield) | 418 to 496 |
| frame allocate and free (an awaited leaf task) | 1584 to 1729 |
| memcpy 256 B (bytewise) | 1584 to 1599 |

The clock read is dominated by TCG's MMIO exits. On silicon it is two APB reads.

Image size (`llvm-size-20`, MinSizeRel):

| Image | text | data | bss |
|---|---|---|---|
| `cm_constrained_demo` | 12892 | 300 | 39152 |
| `cm_runtime_bench` | 9820 | 220 | 39664 |

The bss was the 16 KiB main stack, the 20.5 KiB frame pools and the 2 KiB fault stack
(before decision 0040; the page region replaces the pools: sizes to be measured again).
