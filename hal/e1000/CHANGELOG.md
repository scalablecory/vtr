# Changelog: e1000

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0

- 13b review fixes (P13B-13): the ring memory's static mapping is the span later
  unmapped, and is ended when its address is refused; a second receive while one waits
  fails with `no_buffer_space` instead of replacing the first.
- First version (phase 13b, decision 0060): the Intel 82574L (QEMU `e1000e`, legacy
  descriptors) and 82576 (QEMU `igb`, advanced descriptors) as one driver with a chip
  each: one receive and one transmit ring, MSI-X for receive and link changes, the PCI
  probe; the x86-64 UEFI web application on each (`m1_uefi_e1000e`, `m1_uefi_igb`).
