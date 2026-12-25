# aarch64

Status: experimental (0.1.0). Decision 0036 (platform abstraction, AArch64).

Names: target `vtr::aarch64`, include `<vtr/aarch64/...>`, namespace `vtr::aarch64`.

The AArch64 machine backend: what the no-OS image needs from the CPU once UEFI or a boot
loader has handed the machine over, on QEMU's `virt` machine (GICv2 with the v2m MSI
frame, PL011, the generic timer) and the kernel-image boards (raspi3b, raspi4b,
xlnx-zcu102). `platforms/aarch64-uefi` and `platforms/aarch64-kernel` are the
composition roots that call it. The GICv2 and PL011 drivers are `hal/arm`'s (decision
0059). The counterpart of `hal/x86_64`; arch-neutral pieces both use are in `core`
(`printf.hpp`), `time` (`tick_scale`), `pci` (`ecam_access`) and `devicetree`.
[USAGE.md](USAGE.md) shows it in use.

- Its own identity page tables, vectors, GIC and timer, set up after the firmware.
- The generic-timer clock, the interrupt sink, v2m MSI messages and the idle source.
- Device and DMA mappings, FEAT_RNG entropy, the PL011 console, PSCI power-off and
  semihosting exit.
- The AES and PMULL feature probe, usable from Linux processes on AArch64 too (Linux
  emulates EL0 reads of the ID registers).
- An identity map (4 KiB granule, four levels, blocks split on demand) that is pure
  logic, tested on any host.

API: `vtr/aarch64/aarch64.hpp` (`setup`, `counter_clock`, `map_mmio`, `print`),
`vtr/aarch64/cpu.hpp` (instruction wrappers), `vtr/aarch64/crypto_features.hpp`
(`crypto_features`), `vtr/aarch64/page_tables.hpp` (`identity_map`).

The freestanding build (`qemu-aarch64` and `qemu-aarch64-kernel` presets) compiles all of
it with `src/` (vectors, exception dispatch, translation switch, console). A hosted build
compiles only the headers, for the tests, the benchmark and the example
(`examples/aarch64_greenhouse.cpp`, which `platforms/aarch64-kernel` boots).

Untrusted input: none (CPU and device registers; `devicetree` checks the tree).
Footprint gate: `a64_footprint`.

## Files

- `include/vtr/aarch64/aarch64.hpp`: the machine interface: `machine_description`, the
  interrupt counters, the console, `counter_clock`, `arm_rng`, `image_layout`,
  `map_ram`, `setup` and `this_core`.
- `include/vtr/aarch64/cpu.hpp`: the instructions and system registers the machine code
  uses (barriers, interrupt masking, the counter and timer, RNDR); free of library
  headers so the interrupt entry can include it.
- `include/vtr/aarch64/interrupt_hook.hpp`: `VTR_AARCH64_INTERRUPT_HOOK(kind, fn)`, an
  image's own `noexcept` code run on one exception vector (`irq_vector`: every IRQ)
  before the HAL's handling, for device tests and latency measurement. The vectors call
  `vtr_a64_route`, a weak alias of the handler that the macro replaces, so an image
  without a hook is unchanged.
- `include/vtr/aarch64/page_tables.hpp`: `identity_map` and the stage 1 descriptor
  arithmetic (4 KiB granule, four levels), tested on the host.
- `include/vtr/aarch64/crypto_features.hpp`: `crypto_features`, the crypto library's
  `cpu_features` from ID_AA64ISAR0_EL1.
- `src/core_setup.hpp`: the per-core block the boot core and the started cores share
  (GIC, MSI frame, page tables, console and doorbell ownership).
- `src/machine.cpp`: setup: page tables, stacks, exceptions, the GIC and its MSI frames,
  the generic timer, interrupt routing and PSCI power off and reset.
- `src/vectors.cpp`: the exception vectors, with main-stack overflow diagnosed on the
  exception stack.
- `src/interrupted_frames.cpp`: the entry's unwind table, through which a backtrace goes
  on into the interrupted code; linked only by an image that asks (decision 0257 item 13).
- `src/smp.cpp`: `start_cores`, by PSCI CPU_ON or a spin-table release, each core brought
  from EL2 to EL1.
- `src/console.cpp`: the console, on a PL011 or a board's UART (`board_console`), over
  `machine::serial_line`.
- `src/cache.cpp`: data cache clean and invalidate by address (non-coherent DMA, cores
  started with caches off).
- `src/unwind_registers.cpp`: `vtr_unwind_capture` and `vtr_unwind_restore`, the
  register save and restore of the `unwind` library (decision 0096 item 2).

## Ownership, interrupts, allocation

After `setup` this owns the translation tables, the vectors, the GIC, the virtual timer
and the UART. Translation tables come from a fixed pool of 64 in `.bss`; RAM regions are
mapped write-back and no-execute up to `max_mapped_ram` (512 GiB), the image's text
read-execute and rodata read-only, nothing at address 0. `map_mmio` maps device-nGnRE
pages on demand and returns nullptr for an empty, wrapping or out-of-range request, a
range overlapping RAM, or an exhausted pool. `map_write_combining` (a framebuffer) maps
Normal Non-cacheable pages (MAIR index 1) with the same refusals, and keeps pages already
mapped that way; it then cleans and invalidates the range (`clean_invalidate_dcache`, DC
CIVAC), so no line the firmware wrote through its write-back mapping is evicted later over
the new stores. The assumption that this suffices (DC CIVAC by the Non-cacheable alias
reaches every line of the physical address, as the Arm ARM's maintenance by VA says) is
unverified on hardware until phase 15: TCG models no caches, so no QEMU test can see the
difference. `page_non_cacheable` reports a page's type. The switch from the firmware's
tables happens with the MMU briefly off, so no instruction is fetched under a half-written
configuration. DMA is identity mapped; `identity_dma` assumes cache-coherent devices (true
for QEMU's virtio; recorded for phase 15), and `noncoherent_dma` does the cache
maintenance a non-coherent device needs (decision 0039: DC CVAC before a device reads, DC
CIVAC around its writes, DSB SY; `a64_dma_qemu` runs it, but TCG models no caches, so it
is `partial: unverified on non-coherent hardware`). Interrupt handlers acknowledge, mask
the timer or mark an `interrupt_source` line, and return; the executor does the work in
task context. An image's interrupt hook (`interrupt_hook.hpp`) runs before that, on the
exception stack. Nothing allocates.

Code runs on SP_EL0: `main_stack_bytes` (256 KiB) in `.bss` with an unmapped guard page
below it. Exceptions run on SP_EL1 (16 KiB), so an overflow into the guard is reported as
`vtr: stack overflow (main stack, 256 KiB)`. Exception entry saves the general, SIMD and
floating-point registers and gives the handler the default FPCR, so handlers are ordinary
code (no `-mgeneral-regs-only`; `a64_simd_qemu`). A
synchronous exception prints its kind (null pointer dereference, write to a read-only
page, execution of a no-execute page, stack overflow, undefined instruction), the
syndrome and the registers, then panics.

### Several cores

`start_cores(specs, count, entry, arg)` turns the cores named by MPIDR on at a small
entry routine (MMU off): with PSCI CPU_ON, or, for a spec with a `release` address (the
tree's `spin-table` method), by writing the entry there, cleaning it to the point of
coherency and waking the spinning core with SEV. A core entered at EL2 (PSCI starts
cores at the highest non-secure EL, EL2 where the CPU has it; a spin table releases
them where the firmware left them) drops to EL1 as the boot core does, on both paths;
one entered at EL3 parks. The routine loads the boot core's MAIR, TCR,
TTBR0, VBAR and SCTLR, then runs `entry(index, arg)` with interrupts enabled. Each core's
stacks are mapped a second time in a window above the identity map
(`aarch64::stack_window`, 1 MiB a core, an unmapped page below each stack), so no live
block mapping is split (which would need break-before-make). Each core brings up its GIC
CPU interface and timer, and routes its share of the v2m frame's SPIs to itself; GICv2
reaches eight CPU interfaces, so at most seven cores are started. The core's own state is
a block at TPIDR_EL1, set on the boot core too. A machine without a GIC (the BCM2836)
brings up its per-core controller through `machine_description::core_init`.

`interrupt_core(core, line)` is the cross-core doorbell (decision 0059): it ORs the
line's bit into the target's doorbell word, then raises SGI 0 at it (or calls
`machine_description::wake`, the BCM2836 mailbox); the target's handler moves the word
into its interrupt sink (`a64_smp_doorbell_qemu`, `kernel_doorbell_*_qemu`). One SGI
carries every line, so any line below 64 can be raised and the other 15 SGIs stay free.

Wired interrupts (a board's peripherals on GIC SPIs): `bind_spi(id, line)` routes the
edge-triggered SPI `id` to the calling core and enables it, and the handler raises `line`.
`bind_level_spi(source, id, line)` does so for a level SPI, which is masked when it fires;
the next wait on `source`, an `aarch64::interrupt_source`, unmasks it (decision 0237), or
`rearm_spi(line)` in a program that does not wait. Up to `max_wired` (32) SPIs.

## Known hazards

- The boot core's exception stack has no guard page: a handler that overflows it
  corrupts `.bss` before it faults. The first exception taken on SP_EL1 (always fatal)
  restarts that stack at its top, so a handler that exhausted its stack (a started core's
  stack has a guard below it) still reaches the report (`a64_handler_stack_qemu`) instead
  of faulting again forever.
- `identity_dma` and `noncoherent_dma` translate only addresses below `stack_window`: a
  buffer on a started core's stack is refused as unaddressable (`a64_dma_qemu`).
- A console that takes nothing loses text. `print` and `write` wait once for a UART held
  by flow control or without its clock, 100 ms, and then drop text at one look at it each,
  until it takes some again; a line then says how many characters were lost. A panic waits
  once more. The bounds are `libraries/platform/machine`'s. Under QEMU the PL011 and the
  mini UART hold the CPU themselves while nobody reads: the image cannot help it.
- An SPI outside the core's share is ended and counted (`interrupt_counts::foreign`).
- Without FEAT_RNG `cpu_entropy` fails and a composition stops at start-up (no fallback
  to virtio-rng or EFI_RNG_PROTOCOL yet; decision 0036's open items).
- Several cores (decision 0037): `map_mmio` and the memory provider are not
  synchronized, so call them from the boot core. A core PSCI turned on that never
  reports in cannot be stopped: `start_cores` panics after 2 s. Weak memory ordering is
  untested: TCG on an x86 host is stronger than Arm hardware (phase 14's Arm hosts).
- Entered with the data cache off (a kernel-image boot), `setup` invalidates the image's
  lines to the point of coherency (DC IVAC over text to the end of bss, then the
  instruction cache) before turning the caches on, so no line a previous stage left is
  hit for what was written around the cache (relocations, bss, the page tables). QEMU
  has no cache model: only a board shows it (phase 15, P13B-7).

## Not supported

More than eight cores, a core stopping (PSCI CPU_OFF), running at EL2 (a core entered
there drops to EL1), GICv3 and the ITS, ACPI on Arm, non-coherent DMA for virtio's rings
(uncached memory), an IOMMU (SMMU), big-endian, a 16 or 64 KiB granule, power management
beyond SYSTEM_OFF, naming the callers of a fault inside a handler (the trace names the
function that failed and says that it ends there).

## Verification

- Host: `aarch64_drivers_test` (page tables, blocks, permissions, the window map with
  its guards) and `aarch64_crypto_features_test` (the ID register mapping, and on
  `linux-aarch64` the register read against `getauxval`). The GIC and PL011 are tested
  in `hal/arm`'s `arm_test` (the console's `write_some` there as `put_some`). A stalled
  serial reader is shown on the Cadence UART (`kernel_console_stall_zcu102_qemu`), not on
  the PL011: QEMU's blocks the CPU's thread in the write.
- Booted on `qemu-aarch64-kernel` (raspi3b, raspi4b, virt, xlnx-zcu102): SMP start on
  all four cores, also at EL2, the doorbells and cache coherence (`kernel_smp_*_qemu`,
  `kernel_doorbell_*_qemu`, `kernel_coherence_*_qemu`).
  The guide's example ends in its null pointer's report there (`kernel_guides_virt_qemu`).
- Booted on `qemu-aarch64` (UEFI, TCG): boot, timer and lines, the fault images, several
  cores with core 1's guard page, and the M1 tests (`a64_*_qemu`, `m1_uefi*`,
  `interop_uefi`, `mq_echo_uefi`).
- On both presets, the interrupt hook on the IRQ vector, a backtrace from it into the
  interrupted code and its registers, and a throw from it into std::terminate:
  `interrupt_hook_qemu` and `interrupt_hook_throw_qemu`
  (`tests/freestanding/interrupt_hook.cpp`).
- Per-test evidence and the known TCG flakes are in `tests/README.md`; the mutation
  specs are in `tests/mutations.json`.

## Benchmarks

2026-12-09, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads), clang 20 optimized
(linux-clang), pinned to CPU 2, median of 5 runs, load average about 1.3, three runs
(`aarch64_bench`; host arithmetic, no AArch64 instruction):

| Benchmark | ns/op |
|---|---|
| identity map of 4 GiB RAM with the image split into pages | 4302 to 4366 |
| lookup through four levels | 2.05 to 2.21 |
