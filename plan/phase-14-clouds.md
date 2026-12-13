# Phase 14: Hyper-V and clouds

Independent items, done as access allows. None blocks anything else.

- [ ] Hyper-V: hypercalls, SynIC, `vmbus`, NetVSC, StorVSC as needed.
- [ ] AWS: ENA, NVMe, image format, metadata and network configuration.
- [ ] Azure: VMBus, MANA, image format, metadata and network configuration.
- [ ] More than one interface, following phase 12c's decision record. Cloud instances
      commonly have two NICs, and a Pi has Ethernet and Wi-Fi (gap review GAP-13).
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
