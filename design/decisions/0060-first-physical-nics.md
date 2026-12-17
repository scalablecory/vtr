# 0060: The first physical NICs: the Intel 82574L and 82576 as one driver with a chip each

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-17)
- Date: 2026-12-11
- Phase: 13b
- Governs: `examples/web-app/`, `hal/e1000/`, `platforms/web-host/`

## Context
Phase 13b stands devices up on QEMU before hardware (the owner's direction, 2026-12-09).
The first NICs that are real silicon families are the two Intel gigabit controllers QEMU's
q35 models: the 82574L (`-device e1000e`) and the 82576 (`-device igb`), both on the
development machine's QEMU 8.2. They close the open decision "first physical NICs" in
`plan/decisions-and-risks.md`; phase 15 verifies them on a real Intel NIC. Constraints:
decision 0025 (drivers in `hal/`, over explicit bus and DMA interfaces), decision 0039
(DMA domains), the three-implementation rule for `io::packet_device` (it already has
Linux TAP, virtio and simulated implementations; these add drivers that pass the same
contract), strict pay-for-use (an image that does not select a driver holds none of its
code), and "untrusted input is fuzzed" (descriptor write-backs are device-written).

Read for this record: Intel's 82574 GbE Controller Family Datasheet and 82576 GbE
Controller Datasheet (register layouts, descriptor formats, MSI-X), and QEMU 8.2's
`hw/net/e1000e_core.c` and `hw/net/igb_core.c` as the reference for what the emulated
devices actually do (no code taken): the 82574L in MSI-X mode masks a cause on EIAC
unless CTRL_EXT.IAME; QEMU's igb models only advanced descriptors, and its software reset
takes the link down until the PHY auto-negotiates again.

## Alternatives
1. **Two separate drivers** (`hal/e1000e`, `hal/igb`). Each self-contained; the ring
   discipline, ownership, awaiter, statistics and failure handling written twice, and
   reviewed and fixed twice.
2. **One driver with a chip type** (`hal/e1000`: `nic_device<Bus, Dma, Chip>`, chips
   `e1000e_chip` and `igb_chip`). The family's common registers and the ring logic once;
   each chip a page of register offsets, its descriptor encoders and parsers, and its
   interrupt wiring. An image instantiates one chip; the other's code does not exist
   there.
3. **One driver selecting the chip at run time** (probe the PCI ID, branch). One image
   for both NICs, but every image carries both chips' code and a branch per descriptor:
   against pay-for-use.

How the web application picks its NIC:
- a. one image per NIC, chosen at compile time (`VTR_WEB_APP_NIC_E1000E`,
  `VTR_WEB_APP_NIC_IGB`, virtio-net by default);
- b. one image probing for any supported NIC: every driver in every image.

Interrupts: MSI-X (both chips have it, as virtio does on this platform), MSI, INTx, or
polling. Polling would add a periodic timer to an idle image (`m1_uefi_idle` counts its
wakeups); INTx needs the IOAPIC, which the platform does not drive; MSI-X reuses the
platform's interrupt lines and the PCI library's table helper.

## Decision
Alternative 2, as `hal/e1000` (component `e1000`, kind driver, header-only), and (a): the
x86-64 web application builds `web_app_uefi_e1000e` and `web_app_uefi_igb` (and their
`_test` twins) from the same `uefi.cpp`, each holding one chip; footprint gates
(`m1_footprint_uefi_e1000e`, `m1_footprint_uefi_igb`) forbid the other chip and
virtio-net, and `m1_footprint_uefi` forbids `vtr::e1000::`.

Scope of the first version: one receive and one transmit queue; legacy descriptors on the
82574L, advanced one-buffer descriptors on the 82576; 2048-byte receive buffers, frames up
to 1514 bytes; multicast promiscuous (no filter programming); MSI-X with one vector for
receive and one for link changes; transmit completions reclaimed by polling; no offloads.
Device write-backs are checked (only posted descriptors read, lengths bounded by the
buffer, frames without EOP dropped with their continuations, receive errors dropped) and
fuzzed (`e1000_writeback_fuzz`).

## Consequences
- The run loop sees the NIC as an `io::packet_device` and `io::event_source`, as with
  virtio-net; DHCP and mDNS get link changes through `link_changed()` the same way.
- A composition that wants both NICs (a probing image) would need a sum type over two
  drivers; nothing needs it now.
- Offloads (checksum, TSO), multiqueue and RSS, multicast filtering and interrupt
  throttling are not in this version; the 82576's multiqueue is the obvious next step for
  phase 7-style multicore on real NICs.
- Revisit when phase 15 runs these on a real NIC: the settle delays after reset and the
  82576's EEPROM auto-read completion, which QEMU does not model, are not waited for
  (a README hazard).

## Evidence
- `qemu-system-x86_64 -device help` (QEMU 8.2.2, 2026-12-11): `e1000e` "Intel 82574L
  GbE Controller" and `igb` "Intel 82576 Gigabit Ethernet Controller".
- `hal/e1000` tests against register models of both chips, and `m1_uefi_e1000e` and
  `m1_uefi_igb` on QEMU q35 under KVM (2026-12-11).
