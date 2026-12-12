# Changelog: aarch64-kernel

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- GEM review fixes (`plan/reviews/2026-12-12-p13b-gem-phy.md`): `board::find_gem` (the
  first enabled GEM, its `phy-handle` and `pclk`) for the GEM demo and the web app
  (P13BG-3); `board::rng_seed` refuses one byte repeated and `board::wipe_seed` is
  tested (P13BG-11); `zcu102.dts` says QEMU fills the rng-seed placeholder and gives the
  GEMs a pclk (P13BG-2, 8).
- 13b review fixes: `/memreserve/` and `/reserved-memory` kept out of the memory provider
  (`board::each_free`, P13B-3); spin-table release addresses checked and cpu nodes
  listed twice started once (`board::startable_cores`, P13B-11); a DSB orders the
  doorbell's mailbox clear (P13B-5); `bind_irq` marks a line only once it is enabled.
- Phase 13b (decision 0059): every core (`cores`, `start_cores`, `interrupt_core`) by
  the tree's enable-method, spin table on the Pis and PSCI on virt and xlnx-zcu102; the
  inter-core doorbell (SGI 0, the BCM2836 mailbox on raspi3b); `bind_irq` and
  `rearm_irq` for GIC SPIs (raspi4b, virt, xlnx-zcu102). Demos: the coherent-memory test
  on four cores, the PL011 console as an interrupt-driven byte stream.

- First version (decision 0050): an arm64 Image entered as the Raspberry Pi firmware
  enters `kernel8.img`, on QEMU raspi3b, raspi4b, virt and xlnx-zcu102; the board
  validation image; the BCM2835 drivers (`hal/bcm2835`) and the Cadence UART
  (`hal/cadence`) composed from the device tree.
