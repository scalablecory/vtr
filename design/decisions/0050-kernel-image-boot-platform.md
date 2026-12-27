# 0050: The AArch64 kernel-image platform

- Status: auto-accepted (decided under the owner's delegation for phase 13b, 2026-12-11)
- Date: 2026-12-11
- Phase: 13b
- Governs: `cmake/toolchains/aarch64-kernel.cmake`, `cmake/vtr-native.cmake`,
  `examples/web-app/`, `hal/aarch64/`, `hal/bcm2835/`, `hal/cadence/`,
  `platforms/aarch64-kernel/`, `tools/image-builder/kernel_names.py`, `tools/test-runner/`,
  `tools/test-runner/qemu_run.py`

## Context
The Raspberry Pi 3 and 4 have no UEFI: their firmware loads `kernel8.img` and enters it
the way a bootloader enters a Linux arm64 kernel (the Image header, the tree address in
x0, EL2, MMU and caches off). QEMU's raspi3b, raspi4b, virt and xlnx-zcu102 do the same
with `-kernel`. Decision 0036's `aarch64-uefi` platform needs AAVMF, which only virt
has. The machine layer (`hal/aarch64`: tables, exception vectors, the GICv2, the
generic timer, PSCI) is already firmware-neutral.

## Alternatives
- **U-Boot's UEFI on the Pi**: third-party firmware in the boot path, and QEMU's raspi
  machines would need it too.
- **A second entry in `aarch64-uefi`**: one platform with two image formats and two
  memory maps behind runtime checks; the UEFI services would be linked into every image.
- **A new composition root, `platforms/aarch64-kernel`**, on the same `hal/aarch64`.

## Decision
- `platforms/aarch64-kernel`: an arm64 Image header (text offset 0x80000, 4 KiB pages,
  anywhere in memory), a static PIE linked at 0 that applies its own `R_AARCH64_RELATIVE`
  relocations, drops from EL2 to EL1 (parks secondaries and EL3 entries), clears bss and
  runs on a 16 KiB boot stack until the tables are up.
- Everything about the machine comes from the device tree in x0 (`board.hpp`:
  `describe(tree)`): memory, console (PL011, BCM2835 mini UART, Cadence UART), the
  interrupt controller (GICv2, or the BCM2836 local controller with the BCM2835 one),
  PSCI, the VideoCore mailbox and its DMA offset, the RNG, the PM block, the system
  timer, SD and USB controllers. Free memory is the tree's memory less the image, the
  tree, its `/memreserve/` entries, the placed regions of `/reserved-memory` and the low
  64 KiB (the spin tables). (Until the 13b review's P13B-3 fix, the reservations were
  read nowhere; `board::each_free` implements this statement.)
- Its own freestanding profile (`VTR_FREESTANDING_PROFILE aarch64-kernel`, preset
  `qemu-aarch64-kernel`) with the compiler flags of `qemu-aarch64` plus
  `-mstrict-align`, so the image never links UEFI code. The entry, the relocation and
  the tree's parse run with the MMU off, where memory is Device memory and any unaligned
  access faults (QEMU 11 enforces this; 8.2 did not); the shared runtime's word loops
  check alignment on such a profile. Turning the MMU on in the entry, before any C++,
  would lift both costs: revisit if they show in a measurement. The arch-neutral platform names are the same as on
  `aarch64-uefi`.
- Board drivers are header-only templates in `hal/bcm2835` and `hal/cadence`
  (decision 0025), tested against `regs::sim_space` register models on the host.
- On the BCM2836 path the platform installs its own IRQ handler in
  `machine_description::irq`; a device line is masked when it fires and unmasked by
  `rearm_irq` after its driver acknowledges the device (level-triggered lines). Since
  decision 0237 the driver's next wait on the line does that.
- The entropy source is FEAT_RNG when the CPU has it, else the BCM2835 RNG through
  `random::hardware_source` (the A53 and A72 have no FEAT_RNG).
- `finish` exits by semihosting, then PSCI SYSTEM_OFF, then the PM block's halt
  partition; `reset` uses the PM watchdog, then PSCI SYSTEM_RESET.

## Consequences
- One image runs on four machines; the validation image is the same binary on each.
- Single core: secondaries stay in the firmware's spin loop (raspi) or are never started
  (PSCI). Spin-table SMP is a phase 13b item still open.
- No PCI on the Pi boards (QEMU does not model the BCM2711's PCIe); virt's ECAM is read by
  the validation image only.
- Revisit if a board needs a bootloader other than its firmware's (U-Boot, TF-A at EL3).

## Evidence
- QEMU 11.1.4 `hw/arm/boot.c`, `hw/arm/raspi.c`; Linux `Documentation/arch/arm64/booting.rst`.
- The QEMU boot tests on the `qemu-aarch64-kernel` preset (`kernel_*_qemu`).
