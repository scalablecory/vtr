# mps2-an505

Status: experimental (0.1.0). Decision 0038. How far each function of the board has come:
[its support page](../support/mps2-an505.md).

The constrained profile's platform (phase 8): QEMU's `mps2-an505`, an Arm MPS2+ FPGA image
with the SSE-200 subsystem and a Cortex-M33 in Secure state. There is no firmware, no
heap, no MMU and no networking. QEMU loads the ELF and the core starts at the vector table
in the code SRAM. This directory is the composition root; the machine is `hal/cortex_m`.

- `src/startup.cpp`:
  - the vector table: every external interrupt goes to `vtr_cm_irq`, and the faults go
    to `vtr_cm_fault`;
  - reset: copies .data, clears .bss, calls `cortex_m::setup` with the board (UART0,
    timers 0 and 1, a 20 MHz clock, interrupt lines on interrupts 5 to 12, the
    stack limit), runs the static constructors, then calls `app_main` and
    `finish`.
- `src/runtime.cpp`: the C memory functions and the ARM EABI's `__aeabi_mem*`, panic,
  `std::terminate`, and the system pages the default pool takes coroutine frames from
  (decisions 0040 and 0113 item 6): one region, every byte from the end of .bss to the
  bottom of the main stack, from `link.ld`'s symbols, installed by `startup.cpp` after
  the .bss is cleared.
- `../uefi-common/src/trace.cpp` (shared with every no-OS platform): `print_trace()`,
  linked only into an image that calls it. A panic prints no trace.
- `link.ld`: code and read-only data at 0x10000000 (code SRAM, Secure alias). Data and
  .bss start at 0x38000000 (SSRAM2, Secure alias, 2 MiB); the main stack takes the top
  16 KiB, and the system pages (`__pages_start`, `__pages_end`, `__pages_bytes`) all
  between. .data loads with the code.
- `include/vtr/platform/platform.hpp`: the arch-neutral names this profile has
  (`clock`, `interrupt_lines`, `idle_source`, `print`, `finish`, `default_frames`). It has
  no `entropy`, `memory()`, `mmio` or PCI.

Only the `qemu-cortex-m` preset builds this directory (`tools/check.py test -p
qemu-cortex-m ...`). It needs an `arm-none-eabi` GCC: devkitARM's by default, or the one
at `VTR_ARM_NONE_EABI` (decision 0038).

Example: `demo/constrained_demo.cpp` (`cm_constrained_qemu`). `demo/guides_demo.cpp` boots
the programs of `cortex_m`'s usage guide (`cm_guides_qemu`).

Untrusted input: none (no network, device or file input)
Footprint gate: `cm_constrained_footprint`

## Ownership, interrupts, allocation

- Nothing allocates after reset except coroutine frames, which come from the default pool
  (one CPU: neither the pool nor the system page heap under it has an atomic instruction;
  `runtime.cpp` asserts it) over the system pages, in 16 KiB arena chunks
  (`VTR_ALLOC_CPU_CHUNK_BYTES`). The pages are all the RAM the image does not use for
  .data, .bss and the main stack (2,076,944 bytes for `cm_constrained_demo`;
  `frame_pool_bytes()` gives it), so a larger .bss leaves fewer. When they are used up the
  next frame throws `out_of_space`, which panics if nothing catches it. `default_frames()`
  reports the default pool's counters: blocks allocated, those too large for a bucket
  ("fallbacks"), blocks in use, and the largest bucket carved or large request.
- The main stack is 16 KiB, at the top of RAM: `link.ld` reserves it and
  `main_stack_bytes` names it; the system pages do not take it. Interrupts run on the
  main stack, which has a hardware limit (MSPLIM) at its bottom, so an overflow faults
  before it reaches the pages below: a UsageFault reported from a fault stack of its own.
- `finish` exits QEMU through semihosting: status 33 for success, 35 for failure, as on
  the UEFI platforms.

## Known hazards

- **Addresses are QEMU's model.** They are taken from the AN505 application note and
  QEMU's `mps2-tz` model and checked only under QEMU: the UART at 0x50200000, timers at
  0x50000000 and 0x50001000 (interrupts 3 and 4), the 20 MHz clock, the dual timer on
  interrupt 5, and interrupts 6 to 12 raising nothing by themselves. No phase plans a run
  on a real MPS2+ board.
- **The system pages never grow past the free RAM.** There is nothing behind them (no
  MMU, decision 0113 item 6). The page heap's runs are never split or merged, so pages
  freed at one size serve only that size; the default pool keeps its chunks.

## Not supported

Non-Secure images and TrustZone partitioning, the MPU, the FPU (soft float), Ethernet
(the AN505's LAN9220 is not driven), entropy (the AN505 has no TRNG model in QEMU),
more than one core, and a heap.

## Verification

- `cm_memchr_qemu` checks the actual runtime's C ABI search: first match, bounds,
  unsigned conversion, misses and zero count. Mutations are in `tests/mutations.json`.

`qemu-cortex-m` preset, `qemu-system-arm -machine mps2-an505` under TCG:
- `cm_constrained_qemu`: two tickers sleeping on the timer, ten NVIC-raised lines
  handed to a waiting task, every frame back in its pool, ten device interrupts counted,
  and the elapsed time within bounds; the system pages are the free RAM by the sections'
  symbols, and the page heap hands out all of it but 64 KiB of overhead.
- `cm_held_line_qemu` (`demo/held_line_demo.cpp`): the dual timer holds its line unserved
  for 20 ms: one interrupt, and other tasks run. Then the interrupt that was left pending,
  the timer's next one, two pulses on a shut line that come as one at the next wait,
  and `self_interrupt` on a shut line. Mutations are in `hal/cortex_m`'s spec.
- `cm_setup_twice_qemu` and `cm_setup_lines_qemu` (`demo/setup_demo.cpp`): a second setup,
  and a board with 33 lines, panic.
- `cm_overflow_qemu`: a runaway recursion ends in "stack overflow (main stack limit)" and
  a panic, with exit status 35.
- `cm_frames_qemu`: a chain of awaits, one for every 64 bytes of the system pages, all
  frames alive at once. This ends in the panic of the exception that nothing catches, not
  in corruption.
- `cm_console_stall_qemu` (`../uefi-common/demo/console_stall_demo.cpp`): nobody reads the
  console for 3 s; one write waits for 100 ms and the rest do not, then a line says what
  was lost, and a panic that nobody hears still ends the image.
- The mutations of the region's bounds: `tests/mutations.json`.
- `cm_constrained_footprint`: the image has the Cortex-M backend, the executor and the
  default pool, but no x86-64, AArch64, UEFI or general-purpose heap code, no `malloc`
  and no static constructors.
- `cm_runtime_bench_qemu`: the costs below.
- `cm_gpsdo_second_qemu` (`benchmarks/gpsdo_second.cpp`): a `gpsdo::clock` and an
  `ensemble_clock` of three receivers keep the lock for 1200 s within the 16 KiB stack,
  and a second of each takes at most about a tenth more instructions than it did (163,272
  and 1,843,318), which QEMU counts.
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

`cm_gpsdo_second` prints the instructions of a second of `gpsdo`'s clocks (numbers in
`libraries/time/gpsdo/README.md`) if QEMU counts them. They are the same in each run. The
second command gives those of the whole run by function:

```sh
image=build/qemu-cortex-m/vtr/mps2-an505/cm_gpsdo_second.elf
tools/test-runner/qemu_run.py --arch cortex-m --icount --image $image
tools/perf/insn.py --image $image
```

Image size (`llvm-size-20`, MinSizeRel):

| Image | text | data | bss |
|---|---|---|---|
| `cm_constrained_demo` | 12892 | 300 | 39152 |
| `cm_runtime_bench` | 9820 | 220 | 39664 |

The bss was the 16 KiB main stack, the 20.5 KiB frame pools and the 2 KiB fault stack
(before decision 0040). Neither pools nor a page region are in .bss now (decision 0113
item 6: the system pages are the RAM after it): sizes to be measured again.
