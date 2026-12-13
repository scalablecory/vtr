# 0036: Platform abstraction (final) and driver structure

- Status: accepted (decided by Claude under the owner's 2026-12-09 delegation)
- Date: 2026-12-09
- Phase: 8
- Supersedes the "first cut" scope of [0018](0018-platform-abstraction.md), which stays
  the record of x86_64-uefi itself.
- Governs: `cmake/`, `examples/`, `hal/`, `libraries/`, `platforms/`, `tools/`

## Context
Phase 8 brings up a second architecture: AArch64 on QEMU's `virt` machine. Decision 0018
left the split between arch-neutral and arch-specific code to be made once a second
architecture existed, and the phase plan asks for the driver structure (layers, bus and
device concepts, resource ownership) in the same decision, before the board work of
phase 13b depends on it. The M1 application must build for both architectures from one
composition source.

## Alternatives
- **Boot on AArch64**: a direct `-kernel` boot (the Linux image header, a device tree in
  x0) is the smallest path on QEMU, but a second boot protocol to keep; UEFI through AAVMF
  reuses hal/uefi, the PE/ESP pipeline and the memory-map handling, and is what Arm
  servers (the phase-14 cloud hosts) boot with (chosen). The direct boot stays possible:
  the device-tree reader does not care where the tree came from.
- **Machine description on AArch64**: the device tree AAVMF publishes with `acpi=off`
  (chosen for QEMU), or ACPI (MADT, MCFG, SPCR, GTDT), which Arm servers use. ACPI on Arm
  waits for the hosts that need it.
- **Interrupt controller**: GICv2 with the GICv2m MSI frame (QEMU's TCG default; chosen
  first), or GICv3 with an ITS (what KVM on Arm hosts and Graviton provide). GICv3 is an
  open item, not a rejection.
- **Translation on AArch64**: keep the firmware's tables (no null-page fault, no image
  permissions, MMIO only where EDK2 mapped it), or build the image's own (chosen, as on
  x86-64).
- **Platform interface to compositions**: a virtual interface (runtime dispatch, a
  dependency libraries do not need), per-platform `#ifdef`s in compositions, or the same
  set of names in every platform header with each platform's own types behind them
  (chosen: static, no cost, and a composition that compiles on one platform compiles on
  the others or fails to compile).

## Decision
**Layers.**
- **1.** `libraries/platform/`: portable contracts and description readers: `machine` (DMA
  mapper, MMIO mapper, interrupt lines, console concepts), `pci` (configuration access,
  devices, now `ecam_access` beside the x86 port access), `regs` (typed registers over a
  bus), `acpi` and `devicetree` (firmware descriptions, fuzzed).
- **2.** `hal/<arch>` (`x86_64`, `aarch64`): one machine backend per architecture: CPU and MMU
  setup, interrupt controller, timer, console, entropy, power. Pure logic sits in
  headers with no instructions, tested on any host (`page_tables.hpp`, `gicv2.hpp`,
  `pl011.hpp`, `tsc_math.hpp`).
- **3.** `hal/uefi`: the firmware handoff, arch-neutral except the calling convention
  (`VTR_EFIAPI` is `ms_abi` on x86-64 and the AAPCS64 default on AArch64).
- **4.** `platforms/<arch>-<firmware>`: composition roots that put the boot in order and own the
  memory provider and heap; what both share is in `platforms/uefi-common` (the runtime:
  frame allocator, C memory functions, panic handler). One platform per build tree
  (`VTR_PLATFORM`), all with the include path `<vtr/platform/platform.hpp>`.
- **5.** Arch-neutral code moved out of the x86 backend: the console formatter
  (`vtr/core/printf.hpp`), counter scaling (`time::tick_scale`), the linker script
  (`tools/image-builder/uefi.ld`), the image tools (`elf2efi.py` takes AArch64,
  `mkesp.sh` an architecture).

**6. The arch-neutral platform names.** Every platform header defines `clock`, `entropy`,
`interrupt_lines`, `mmio`, `config_access` with `pci_config()`, `identity_dma`,
`idle_source`, `memory()`, `heap_bytes`, `default_frames()`, `print`/`write`,
`print_boot_timing()`, `disable_interrupts()`, `finish()` and the application's
`app_main()`. A composition meant for every platform names only these (the web app's
`uefi.cpp` does). Arch-specific names (`tsc_clock`, `apic_lines`, `gic_lines`) stay for
code that is about that machine.

**Drivers.**
- **7.** A driver is named for its IP block, not its board (`pl011`, `gicv2`), takes its
  registers through a `regs` bus, and is tested against `regs::sim_space`. It lives with
  the architecture backend until a second backend or board needs it; then it moves to
  its own component (`hal/arm/<block>`), with no change to its interface.
- **8.** SoC wiring (addresses, interrupt numbers) comes from the firmware's description in the
  platform (`describe()` in aarch64-uefi), or from constants in a board's composition
  root where there is no description (the Cortex-M board).
- **9.** Buses (SPI, I²C, MDIO, SDIO, PCIe, USB) get a controller concept and a device concept:
  a device binding owns its chip select and configuration, and the controller
  serializes devices. PCIe already has this shape (`config_access` and `pci::device`);
  the others land with their first driver (phase 13b), in `libraries/platform/` beside
  `machine`.
- **10.** Resources (pins, clocks, resets, power domains, interrupt lines, DMA channels) are
  move-only values the composition hands out: a static resource is a type, so a second
  claim does not compile; a resource chosen at run time is claimed from a pool and a
  second claim returns an error. A driver holds leases on its clocks and resets rather
  than assuming them on. First used by the phase-13b board drivers.
- **11.** Errors are per semantic layer (a SPI transfer failed, not a raw status register);
  optional capabilities (timestamping, checksum offload, more queues) are concept
  refinements, so a minimal device carries none of them.

**AArch64 specifics** (hal/aarch64, platforms/aarch64-uefi).
- **12.** Boots at EL1 from AAVMF; refuses EL2 (a hypervisor-mode entry is not handled).
- **13.** Its own identity tables: 4 KiB granule, 48-bit addresses, RAM write-back no-execute,
  text read-execute, rodata read-only, nothing at address 0, device registers mapped
  on demand as device-nGnRE and never over RAM. The MAIR keeps EDK2's first four
  indexes, and the switch happens with the MMU briefly off, so no instruction is fetched
  through half of two configurations.
- **14.** Code runs on SP_EL0 and exceptions on SP_EL1 (16 KiB), so an overflow into the main
  stack's guard page is diagnosed. Exception entry saves the SIMD registers: handlers are
  ordinary code.
- **15.** Interrupts: GICv2, the virtual timer's PPI, device MSIs through the v2m frame (64 lines,
  edge-triggered).
- **16.** Entropy: FEAT_RNG (RNDRRS as the seed, RNDR as the DRBG) behind
  `random::hardware_source`; QEMU runs `-cpu max`. Without FEAT_RNG a composition stops
  at start-up; virtio-rng or EFI_RNG_PROTOCOL as a fallback is an open item.
- **17.** End of run: semihosting exit with the x86 statuses (33, 35), a trap without
  semihosting caught and skipped, then PSCI SYSTEM_OFF. UEFI runtime services are not
  called.
- **18.** Tests run under TCG (the development host is x86-64), with timeouts three times the
  x86 ones.

**The assumptions review C-PF2 asked to check on Arm.**
- **19.** Weak memory ordering: code shared between contexts outside `sync` is the interrupt
  handoff (`exec::interrupt_source`, C++ atomics with release/acquire) and the virtqueue
  (C++ fences around descriptor and index writes). Both use the standard's orderings, which
  compile to `dmb ish` and `ldar`/`stlr`, not to x86's implicit order. The virtqueue's
  fences are inner shareable: correct for virtio under a hypervisor (Linux uses the same
  "weak barriers" there), not for a physical PCIe device, which needs an outer-shareable
  barrier (`dmb oshst`) before the doorbell; the first physical-device driver on Arm
  (phase 13b or 15) adds that to its DMA domain (the typed-address item). TCG on an
  x86-64 host keeps the host's stronger order, so no test here can expose a missing
  barrier: that check is the phase-14 Arm cloud hosts.
- **20.** Double FMA: present on every AArch64 core; `-ffp-contract=off` keeps results equal to
  x86-64's (the `linux-aarch64` preset runs the numeric tests).
- **21.** Cache line: `sync::cache_line` is 64 bytes, right for the Cortex-A and Neoverse cores
  in scope (QEMU, Graviton, Raspberry Pi 4 and 5); a core with 128-byte lines (Apple)
  shares lines between padded fields, which costs speed, not correctness.
- **22.** Page size: the platform uses the 4 KiB granule; the memory providers take the page size
  as a parameter, and no portable library assumes one.

## Consequences
- Recorded hardware assumptions (phase 15 revisits them): DMA is cache coherent and
  identity mapped (true for QEMU's virtio); the image enters at EL1; one core; the
  firmware has set the PL011's baud rate and CNTFRQ_EL0.
- Open items carried into phase 13b (QEMU-testable, before the Arm cloud hosts of
  phase 14): GICv3 and ITS; ACPI on Arm; an entropy fallback without FEAT_RNG; moving
  `pl011` and `gicv2` to `hal/arm/` when a second consumer appears. NEON and multicore
  startup on AArch64 are phase-8 items of their own.
- Pay-for-use: the neutral names are aliases; nothing is added to an image that does not
  use them. The x86 image is unchanged in behaviour (its QEMU tests pass).

## Evidence
On QEMU 8.2 virt (TCG, `-cpu max`, AAVMF 2024.02, GICv2): `a64_boot_smoke_qemu`,
`a64_tick_demo_qemu` (timer interrupts, ten GIC-raised lines reach a waiting task,
entropy), the five fault images (`a64_null_deref_qemu`, `a64_write_text_qemu`,
`a64_exec_data_qemu`, `a64_stack_overflow_qemu`, `a64_undefined_qemu`: each diagnosed and
failed), `freestanding_link_probe_qemu`, and the M1 application: `m1_uefi`,
`m1_uefi_shipped`, `m1_uefi_idle` (DHCP, mDNS, HTTP over virtio-net with MSI-X through
v2m) with `--arch aarch64`. Host tests: `aarch64_drivers_test` (page tables, GICv2,
v2m, PL011), `devicetree_test` (including QEMU's own tree), `pci_test` (ECAM).
