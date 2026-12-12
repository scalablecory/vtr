# Changelog: cadence

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.2.0

- The GEM Ethernet MAC (phase 13b, decision 0066): `gem_device<Bus, Dma>`, an
  `io::packet_device` with 64-bit descriptors, checked write-backs, the receive restart
  after a full ring, parked priority queues, `acknowledge()` for its interrupt and
  `set_link()`; `gem_mdio<Bus>`, its MDIO port, for the `phy` library's drivers. Tested
  against a register model of QEMU's GEM and on QEMU xlnx-zcu102; fuzzed
  (`cadence_gem_fuzz`).

## 0.1.0

- 13b review fix: `receive(f)`, the receive interrupt's handler, clears the status before
  draining, so a character arriving after the drain is not stranded (P13B-6).
- First version (phase 13b): the Cadence UART, polled, with the baud search; the
  console of `platforms/aarch64-kernel` on QEMU xlnx-zcu102. The receive interrupt
  (`enable_receive_interrupt`, `ack`, `disable_interrupts`).
