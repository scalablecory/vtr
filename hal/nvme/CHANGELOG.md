# Changelog: nvme

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- New (decision 0051): `nvme::device`, an `io::block_device` and `io::event_source` for
  one namespace of an NVMe controller over one polled I/O queue pair (Read, Write with
  FUA, Flush, PRP lists), generic over `nvme::registers` and a DMA domain;
  `nvme::pci_registers` (BAR0 of a PCI NVMe function); the identify parsers and the
  completion decoder, fuzzed by `nvme_fuzz`. Passes the block contract against the
  simulated controller (`nvme_test`) and on QEMU's emulated controller
  (`storage_demo_uefi`).
- Known hazards (README): a lost completion is not timed out; polled only.
