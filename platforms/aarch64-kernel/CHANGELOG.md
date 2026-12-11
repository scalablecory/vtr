# Changelog: aarch64-kernel

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- First version (decision 0050): an arm64 Image entered as the Raspberry Pi firmware
  enters `kernel8.img`, on QEMU raspi3b, raspi4b, virt and xlnx-zcu102; the board
  validation image; the BCM2835 drivers (`hal/bcm2835`) and the Cadence UART
  (`hal/cadence`) composed from the device tree.
