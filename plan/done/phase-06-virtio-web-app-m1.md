# Phase 6: VirtIO-net and the web application (M1)

Goal: put phases 2 to 5 together, on QEMU and on Linux, from one application source.

- [x] `virtio`: PCI transport, feature negotiation, virtqueues, virtio-net with a single
      queue pair, device reset and in-flight buffer lifetime. Tested first against a
      simulated device model.
- [x] `platform`: the composition root that wires boot, memory, interrupts, the driver, the
      network stack and the executor around an application.
- [x] `examples/web-app`: DHCPv4, mDNS and the HTTP server as concurrent tasks; the response
      carries the greeting and the uptime. One application source with three composition
      roots: bootable on QEMU, Linux on io_uring sockets, and Linux with the native stack on
      TAP. Network configuration is a capability the composition supplies, so the Linux
      sockets build starts no DHCP client and carries no code for one.
- [x] `telemetry` first cut: counters dumped over serial or stderr, so diagnosing the network
      stack does not need the network stack.
- [x] The M1 acceptance test in CI for all three compositions, plus boot-to-ready timing and
      per-composition footprint reports with the cross-linkage checks from the M1 definition.

Exit criteria: M1 reached.
