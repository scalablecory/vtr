# Phase 14: Clouds (M7)

The cloud providers, which need the owner's accounts. Independent items, done as access
allows; none blocks anything else. This phase is M7 (the owner, 2026-12-13): it starts
after M5b and does not wait for M6. Hyper-V moved to phase 15 (M6). The
multiple-interface item moved to phase 12c (M5b), because 13c's Thread item needs it
and it runs on QEMU with two NICs.

- [ ] AWS: ENA, NVMe, image format, metadata and network configuration.
- [ ] Azure: VMBus, MANA, image format, metadata and network configuration.
- [ ] Verify the multiple-interface support (phase 12c) on an instance with two NICs.
- [ ] `uring` busy polling (`IORING_REGISTER_NAPI`) and receive hints, measured on a real
      NIC (GAP-27 item 9).
- [ ] From phase 8 (Claude, under the 2026-12-09 delegation): `uring` zero-copy sends
      (`set_zero_copy`) and registered buffers measured over a cloud host's real NIC
      (loopback says nothing about either), adopted where they pay.
- [ ] From phase 9 (Claude, under the delegation, 2026-12-11): profile `multicore-http`
      with `perf` on a host that allows it: the 3 µs per request above epoll at low
      concurrency (4 executors, 8 connections) and the 18 to 20% lost when 8 executors
      share the threads with wrk (`research/benchmarks/m2.md`, "Phase 9 follow-up");
      fix what is in vtr and rerun.
