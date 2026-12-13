# 0020: virtio-net driver and M1 composition

- Status: accepted (first cut)
- Date: 2026-12-06
- Phase: 6
- Governs: `examples/web-app/`, `hal/virtio/`

## Context
M1 needs a packet device on QEMU and one application source built three ways. Decision
0011 makes `packet_device` a concept with Linux (TAP), no-OS and simulated implementations.
Decision 0009 prefers static composition. The driver must keep buffers alive while the
device may DMA into them (architecture rules on ownership).

## Alternatives
- Transport: legacy virtio-pci (port I/O) or modern (MMIO through vendor capabilities).
  Legacy is simpler but deprecated; QEMU offers modern by default.
- Buffer layout: header in the frame's headroom (one descriptor) or a separate header
  descriptor (two). Headroom couples the driver to how pools hand out leases.
- Receive: copy each frame into the caller's lease, or swap leases (zero-copy).
- Interrupt use: a waiter per interrupt line, or interrupts only wake the core and the
  driver is polled as an event source.
- App composition: runtime configuration flags, or an environment type whose capabilities
  are checked at compile time (`if constexpr (requires { env.configure_network(...) })`).

## Decision
- Modern virtio-pci only, behind a `virtio::transport` concept so the driver is tested
  against a simulated device model on the host; VERSION_1 is required, MAC accepted, no
  offloads.
- Two-descriptor chains (12-byte header from the driver's DMA area + frame).
- Receive swaps: the completed buffer is returned and the caller's empty lease takes its
  place in the ring; a too-small caller lease gets a copy.
- Receive interrupts via MSI-X only wake the core; the run loop polls the driver. Transmit
  interrupts are suppressed and completions reclaimed on the next transmit or poll.
- Every posted lease stays owned by the driver until the used ring returns it or
  `shutdown()` resets the device first. Used ids are validated (hostile-device test).
- The web app (`examples/web-app/app.hpp`) takes an environment type; network configuration
  is a capability only native compositions provide.

## Consequences
- No legacy-only hypervisors; fine for QEMU and the planned cloud targets (modern devices).
- One receive at a time per device (the stack runs one receive loop).
- The rx pool must hold the ring's buffers plus those in the stack's hands.
- Footprint: the Linux sockets build has no DHCP, native stack, driver or platform symbols,
  and the image has no io_uring code (`m1_footprint_*` tests).
- Revisit for multiqueue (phase 7) and offloads.

## Evidence
- `virtio_test`: initialization and negotiation failures, packet contract, ring
  wraparound with out-of-order completion, hostile used ids, backpressure, shutdown.
- `m1_uefi`: the bootable image takes a dnsmasq lease, resolves over mDNS and serves HTTP
  under QEMU/KVM, 2026-12-06 (firmware 5.5 s, DHCP bound at about 9.5 s after power-on).
