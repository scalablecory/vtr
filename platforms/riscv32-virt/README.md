# riscv32-virt

Status: experimental (0.1.0). Decision 0041. How far each function of the board has come:
[its support page](../support/riscv32-virt.md).

The RV32 constrained profile's platform: QEMU's riscv32 `virt` board with no firmware
(`-bios none`). Its one hart has the ISA of the RP2350's Hazard3 cores (RV32IMAC, Zicsr,
Zifencei, Zba, Zbb, Zbs, Zbkb, Zcb, Zcmp, PMP; no floating point). The images are
compiled for that ISA, so they use its instructions (`cm.push`, `sh2add` and so on).
There is no heap, no MMU and no networking. QEMU loads the ELF, and the hart starts at
0x80000000 in machine mode. This directory is the composition root; the machine is
`hal/riscv`. It stands in for the chip until phase 15: the board differences are listed
in `hal/riscv/README.md`.

**The `sifive_u` image.** `rv_spi_nor_demo` runs on QEMU's `sifive_u` instead, whose first
SPI controller has a serial NOR flash part. It is the only image for that board, and
compiles this directory's sources itself in place of linking the library. The board has
what that test needs and no more: hart 1 runs (hart 0 is a management core with an ISA of
its own, and parks), the timer is hart 1's, and output goes through semihosting, because
the board's UART has no driver here. `qemu_run.py`'s `--machine sifive_u` and
`--flash-check 32` run it (`tools/test-runner/README.md`).

Only the `qemu-riscv32` preset builds the images
(`tools/check.py test -p qemu-riscv32 ...`); a hosted preset builds the twin
`rv_spi_nor_sim`. The images need a `riscv-none-elf` GCC with libstdc++ headers: the xPack
build (GCC 15.2) under `~/.local/opt/xpack` by default, or the one at `VTR_RISCV_NONE_ELF`
(decision 0041).

Example: `demo/constrained_demo.cpp` (`rv_constrained_qemu`). `demo/guides_demo.cpp` boots
the program of `riscv`'s usage guide (`rv_guides_qemu`).

Untrusted input: none (no network, device or file input is parsed)
Footprint gate: `rv_constrained_footprint`

## Files

- `src/startup.cpp`:
  - `_start`: masks interrupts, installs the trap stack (`mscratch`) and the trap
    vector (`mtvec`), sets the main stack and jumps to C++;
  - reset: copies .data, clears .bss, installs the system pages, then calls
    `riscv::setup` with the board. The board is the NS16550 UART at 0x10000000 and the
    CLINT at 0x02000000 (`mtime`, hart 0's `mtimecmp` and `msip`, 10 MHz), with eight
    software interrupt lines and the stack guard. It then runs the static constructors,
    calls `app_main`, then `finish`.
- `src/board_virt.hpp`, `src/board_sifive_u.hpp`: the addresses, the clock and the hart
  that runs, for `startup.cpp`. `VTR_RV_BOARD_SIFIVE_U` selects the second (see "The
  `sifive_u` image" above).
- `src/semihosting_console.cpp`: a console through semihosting, for that board.
- `src/runtime.cpp`: the C memory functions, panic, `std::terminate`, and the system
  pages the default pool takes coroutine frames from (decisions 0040 and 0113 item 6):
  one region, every byte from the end of .bss to the stack's guard, from `link.ld`'s
  symbols.
- `../uefi-common/src/trace.cpp` (shared with every no-OS platform): `print_trace()`,
  linked only into an image that calls it. A panic prints no trace.
- `link.ld`: code and read-only data at 0x80000000 (in place of the RP2350's flash).
  Data and .bss start at 0x80400000; a 512-byte guard and the 16 KiB main stack take the
  top of RAM, and the system pages (`__pages_start`, `__pages_end`, `__pages_bytes`) all
  between. .data loads with the code. RAM is limited to 512 KiB so that an image that
  links here fits the RP2350's 520 KiB of SRAM.
- `include/vtr/platform/platform.hpp`: the arch-neutral names this profile has (`clock`,
  `interrupt_lines`, `idle_source`, `print`, `finish`, `default_frames`). It has no
  `entropy`, `memory()`, `mmio` or PCI.
- `demo/flash_check.hpp`, `demo/spi_nor_demo.cpp`, `sim/sim_spi_nor.cpp`: the flash demo's
  checks, its image and its twin. The other files in `demo/` are the images of the tests
  below.

## Ownership, interrupts, allocation

- Nothing allocates after reset except coroutine frames, which come from the default
  pool over the system pages in 16 KiB arena chunks, as on `mps2-an505` (one CPU: no
  atomic instruction in the pool or the page heap; `runtime.cpp` asserts it). The pages
  are all the RAM the image does not use for .data, .bss, the guard and the main stack
  (503,808 bytes for `rv_constrained_demo`; `frame_pool_bytes()` gives it). When they are
  used up the next frame throws `out_of_space`, which panics if nothing catches it;
  `default_frames()` reports the pool's counters.
- The main stack is 16 KiB, at the top of RAM: `link.ld` reserves it and
  `main_stack_bytes` names it; the system pages stop at its guard. Traps run on the 2 KiB
  trap stack (`hal/riscv`), not the main stack. A main-stack overflow faults in the PMP
  guard, before it reaches the pages below, and is reported from the trap stack.
- `finish` exits QEMU through semihosting: status 33 for success, 35 for failure, as on
  the other platforms.

## Known hazards

- **Addresses are QEMU's model.** The UART at 0x10000000 with a 3.6864 MHz clock, the
  CLINT at 0x02000000 and its 10 MHz timebase come from QEMU's `hw/riscv/virt.c` and
  are checked only under QEMU. The image does not read the device tree QEMU passes in
  `a1`. The RP2350's addresses differ (`hal/riscv/README.md`, "RP2350 differences").
- **QEMU's CPU is a superset of Hazard3.** It has extensions Hazard3 lacks. The images
  are compiled for Hazard3's ISA, but QEMU would run a hand-written instruction that the
  chip would trap.
- **The system pages never grow past the free RAM**, as on `mps2-an505`.

## Not supported

Device interrupts other than through `route_device_lines` (the goldfish RTC is the one
device a test drives; the UART's receive interrupt is not used), the FPU (Hazard3 has
none: soft float), user mode, networking (virt's virtio-mmio devices are not driven),
entropy (Hazard3 has no Zkr; the RP2350's TRNG is not modelled), the second hart, a heap,
and booting on the RP2350 itself (phase 15).

## Verification

- `rv_memchr_qemu` checks the actual runtime's C ABI search: first match, bounds,
  unsigned conversion, misses and zero count. Mutations are in `tests/mutations.json`.

- `rv_constrained_qemu`: two tickers sleep on the timer, a task receives ten lines
  raised through the software interrupt, and an idle wait with a line already pending
  returns at once. The loop must sleep on the timer: at least 7 timer interrupts, and
  7 to 64 idle waits (17 on QEMU). Every frame goes back to the pool. The system pages
  are the free RAM by the sections' symbols, and the page heap hands out all of it but
  64 KiB of overhead.
- `rv_plic_qemu`: the goldfish RTC's alarm (PLIC source 11, routed with
  `route_device_lines` to line 8) wakes a task three times, 30 ms after each arming; the
  source stays claimed while the device asserts and the driver has not waited again, and
  its next wait completes it; one device interrupt each, none spurious, a handful of idle
  waits.
- `rv_overflow_qemu` (unbounded recursion faults in the guard, reported as a stack
  overflow) and `rv_frames_qemu` (an await for every 64 bytes of the system pages
  exhausts them): exit status 35. The mutations of the region's bounds:
  `tests/mutations.json`.
- `rv_console_stall_qemu` (`../uefi-common/demo/console_stall_demo.cpp`): nobody reads the
  console for 3 s; one write waits for 100 ms and the rest do not, then a line says what
  was lost, and a panic that nobody hears still ends the image.
- `rv_spi_nor_sifive_u_qemu`: `hal/sifive` and `spi-nor` open the 32 MiB part of QEMU's
  `sifive_u`, and in two sectors, one past 16 MiB, find old data, erase, program 600 bytes
  and read back (`demo/flash_check.hpp`). The runner then compares the flash's whole file
  with what the demo was to leave. QEMU's part is never busy and keeps its write enable
  latch, so the driver's check of the latch is off in this image.
- `rv_spi_nor_sim`: 2 cases, its twin. The same checks over the register model and the
  model of a part, once a part that behaves as a real one, with the check on.
- `rv_constrained_footprint`: the image holds `vtr::riscv`, the platform, the executor
  and the allocators. It holds no other machine, no firmware, no heap allocator and no
  static constructors.
- `freestanding_link_probe_qemu`: every portable library and driver linked against this
  runtime.

## Benchmarks

`rv_runtime_bench` (in the guest, by the platform clock). It runs under TCG on the
development host, so these are emulator costs, comparable only between runs on one host.
2026-12-10, Intel Core i7-4810MQ host, QEMU 8.2 TCG, load average 2.4, three runs:

| Operation | ns per operation (emulated) |
|---|---|
| clock read (`mtime`, two words checked) | 2778 to 2900 |
| task switch (yield) | 321 to 343 |
| frame allocate and free | 918 to 953 |
| memcpy 256 B | 1243 to 1296 |

A clock read costs more than on `mps2-an505` because QEMU computes `mtime` from its
virtual clock on every read. Image size (`rv_constrained_demo`, MinSizeRel): 17,368
bytes of text, 300 of data and 100,984 of .bss (then the 64 KiB page region and the
stacks; the region is now the RAM after .bss, decision 0113 item 6: to be measured again).
The Cortex-M demo has 14,802 bytes of text.
