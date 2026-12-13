# aarch64

Status: experimental (0.1.0). Decision 0036 (platform abstraction, AArch64).

The AArch64 machine backend: what the no-OS image needs from the CPU once UEFI or a boot
loader has handed the machine over, on QEMU's `virt` machine (GICv2 with the v2m MSI
frame, PL011, the generic timer) and the kernel-image boards (raspi3b, raspi4b,
xlnx-zcu102). `platforms/aarch64-uefi` and `platforms/aarch64-kernel` are the
composition roots that call it. The GICv2 and PL011 drivers are `hal/arm`'s (decision
0059). The
counterpart of `hal/x86_64`; arch-neutral pieces both use are in `core` (`printf.hpp`),
`time` (`tick_scale`), `pci` (`ecam_access`) and `devicetree`.

- `include/vtr/aarch64/aarch64.hpp`: `setup(machine_description, image_layout)` (own
  identity page tables, vectors, GIC, timer), `map_ram`, `run_on_main_stack`; the
  generic-timer clock (`counter_clock`, `init_counter`); the interrupt sink, v2m MSI
  messages (`msi_for_line`), `gic_lines`, `self_interrupt`, the idle source; `map_mmio`,
  `device_mmio`, `identity_dma`; FEAT_RNG entropy (`arm_rng`, `cpu_entropy`); the PL011
  console (`print`, `format`, `serial_console`); `system_off` (PSCI) and
  `semihosting_exit`.
- `include/vtr/aarch64/cpu.hpp`: instruction wrappers (system registers, barriers, `wfi`,
  interrupt masking, the virtual counter and timer, `RNDR`/`RNDRRS`);
  `crypto_features()` (`crypto_features.hpp`: the AES and PMULL instructions from
  ID_AA64ISAR0_EL1, for `crypto::cpu_features`; Linux emulates EL0 reads of the ID
  registers, so Linux processes on AArch64 use it too).
- Pure logic, compiled and tested on any host (no AArch64 instruction):
  `page_tables.hpp` (identity map: 4 KiB granule, four levels, blocks split on demand,
  MAIR layout compatible with EDK2's).

The freestanding build (`qemu-aarch64` preset) compiles all of it with `src/`
(vectors, exception dispatch, translation switch, console). A hosted build compiles only
the headers, for `aarch64_drivers_test`, the benchmark and the example
(`examples/page_tables_example.cpp`: builds an image's map and prints its translations).

Untrusted input: none (CPU and device registers; the device tree is validated by `devicetree`)
Footprint gate: `a64_footprint`

## Files

- `include/vtr/aarch64/aarch64.hpp`: the machine interface: `machine_description`, the
  interrupt counters, the console, `counter_clock`, `arm_rng`, `image_layout`,
  `map_ram`, `setup` and `this_core`.
- `include/vtr/aarch64/cpu.hpp`: the instructions and system registers the machine code
  uses (barriers, interrupt masking, the counter and timer, RNDR); free of library
  headers so the interrupt entry can include it.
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
- `src/smp.cpp`: `start_cores`, by PSCI CPU_ON or a spin-table release, each core brought
  from EL2 to EL1.
- `src/console.cpp`: the PL011 console.
- `src/cache.cpp`: data cache clean and invalidate by address (non-coherent DMA, cores
  started with caches off).

## Ownership, interrupts, allocation

After `setup` this owns the translation tables, the vectors, the GIC, the virtual timer
and the UART. Translation tables come from a fixed pool of 64 in `.bss`; RAM regions are
mapped write-back and no-execute up to `max_mapped_ram` (512 GiB), the image's text
read-execute and rodata read-only, nothing at address 0. `map_mmio` maps device-nGnRE
pages on demand and returns nullptr for an empty, wrapping or out-of-range request, a
range overlapping RAM, or an exhausted pool. The switch from the firmware's tables happens
with the MMU briefly off, so no instruction is fetched under a half-written
configuration. DMA is identity mapped; `identity_dma` assumes cache-coherent devices (true
for QEMU's virtio; recorded for phase 15), and `noncoherent_dma` does the cache
maintenance a non-coherent device needs (decision 0039: DC CVAC before a device reads,
DC CIVAC around its writes, DSB SY; `a64_dma_qemu` runs it, but TCG models no caches, so
it is `partial: unverified on non-coherent hardware`). Interrupt handlers acknowledge, mask the timer or mark an
`interrupt_source` line, and return; the executor does the work in task context. Nothing
allocates.

Code runs on SP_EL0: `main_stack_bytes` (256 KiB) in `.bss` with an unmapped guard page
below it. Exceptions run on SP_EL1 (16 KiB), so an overflow into the guard is reported as
`vtr: stack overflow (main stack, 256 KiB)`. Exception entry saves the general, SIMD and
floating-point registers and gives the handler the default FPCR, so handlers are ordinary
code (no `-mgeneral-regs-only`; `a64_simd_qemu`). A
synchronous exception prints its kind (null pointer dereference, write to a read-only
page, execution of a no-execute page, stack overflow, undefined instruction), the
syndrome and the registers, then panics.

## Known hazards

- The boot core's exception stack has no guard page: a handler that overflows it
  corrupts `.bss` before it faults. The first exception taken on SP_EL1 (always fatal)
  restarts that stack at its top, so a handler that exhausted its stack (a started core's
  stack has a guard below it) still reaches the report (`a64_handler_stack_qemu`) instead
  of faulting again forever.
- `identity_dma` and `noncoherent_dma` translate only addresses below `stack_window`: a
  buffer on a started core's stack is refused as unaddressable (`a64_dma_qemu`).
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

## Several cores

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

Wired interrupts (a board's peripherals on GIC SPIs): `bind_spi(id, line, edge)` routes
SPI `id` to the calling core and enables it, and the handler raises `line`; a level SPI
is masked when it fires and `rearm_spi(line)` unmasks it once the driver has serviced
the device. Up to `max_wired` (32) SPIs.

## Not supported

More than eight cores, a core stopping (PSCI CPU_OFF), running at EL2 (a core entered there drops to EL1), GICv3 and the ITS, ACPI on Arm, non-coherent DMA for virtio's rings (uncached memory), an IOMMU
(SMMU), big-endian, a 16 or 64 KiB granule, power management beyond SYSTEM_OFF.

## Verification

- `aarch64_crypto_features_test`: the ID register field mapping on any host; on
  `linux-aarch64` (qemu-user) the register read against `getauxval(AT_HWCAP)`, selecting
  the ARMv8 AES path.
- Host tests: `aarch64_drivers_test` (page-table mapping, block splitting, permissions and
  lookup, the window map). The GIC and PL011 drivers' tests are `hal/arm`'s `arm_test`.
- Booted through `platforms/aarch64-kernel` (`qemu-aarch64-kernel`): all four cores on
  raspi3b and raspi4b (spin table, entered at EL2), virt (PSCI by HVC) and xlnx-zcu102
  (PSCI by SMC): `kernel_smp_*_qemu`, `kernel_doorbell_*_qemu` (SGI 0 on the GIC
  machines, the BCM2836 mailbox on raspi3b) and `kernel_coherence_*_qemu` (an atomic
  counter, a spinlock-protected counter and 300 barrier rounds over shared and per-core
  lines on all four cores, no mismatch). With EL2 (`virtualization=on`), PSCI starting
  the cores at EL2: `kernel_smp_virt_el2_qemu`, `kernel_smp_zcu102_el2_qemu`.
- Booted through `platforms/aarch64-uefi` (`qemu-aarch64` preset, TCG): `a64_boot_smoke_qemu`,
  `a64_tick_demo_qemu` (timer interrupts, GIC-raised lines handed to a task, entropy), the
  five fault images (`a64_null_deref_qemu`, `a64_write_text_qemu`, `a64_exec_data_qemu`,
  `a64_stack_overflow_qemu`, `a64_undefined_qemu`), and the M1 tests `m1_uefi`,
  `m1_uefi_shipped`, `m1_uefi_idle`, `interop_uefi` (virtio-net MSI-X through v2m).
- Several cores (TCG, one host thread per vCPU): `a64_smp_qemu`, `a64_smp_overflow_qemu`
  (core 1's guard page in the window), `mq_echo_uefi`; `aarch64_drivers_test` covers
  `map_window` (guards, refused overlap, an unaligned window) and the GIC's per-CPU
  interface and routing. Mutations killed: SPIs not routed to their core, no guard page
  in the window, an unaligned window mapped by whole blocks.
- Known flakes, under TCG on a loaded host (not the image): `a64_dma_qemu` timed out
  once at 175 s (passed in 25 reruns), and `a64_stack_overflow_qemu` hung once in the
  firmware before the image printed anything (passed alone). A rerun that passes is
  the expected outcome. If a hang shows image output first, it is a bug.

## Benchmarks

2026-12-09, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads), clang 20 optimized
(linux-clang), pinned to CPU 2, median of 5 runs, load average about 1.3, three runs
(`aarch64_bench`; host arithmetic, no AArch64 instruction):

| Benchmark | ns/op |
|---|---|
| identity map of 4 GiB RAM with the image split into pages | 4302 to 4366 |
| lookup through four levels | 2.05 to 2.21 |
