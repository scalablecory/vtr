# Phase 8: Second architecture and constrained profile (M3)

Goal: flush out architecture and hosted assumptions using emulation only.

Carried from phase 7 (open items, resolved in this wave; moved 2026-12-09 by Claude under
the owner's delegation of decisions for that session)
- [ ] `ntp`: interoperability with ntpd (ntpsec) in the namespace lab, as with chrony
      (`ntp_interop_chrony`). ntpd is not installed on the development machine and
      installing it needs root; chrony covers both directions meanwhile.
- [ ] `ntp`: an RFC 4330 requirement matrix (`research/protocols/compliance/rfc4330.md`),
      written by hand from the code and its tests.
- [ ] Benchmark timings deferred while the machine was shared (2026-12-08 and -09):
      `http_bench` (prepared against dynamic fields, sends per response), `ntp_bench`,
      `sync_bench` (rings), `core_cache_bench`, the `ntp-math` libraries' benchmarks;
      recorded in their READMEs on a quiet machine.
- [ ] Decision 0030's comparisons on a quiet machine, published in
      `research/benchmarks/m2.md` (medians of 5, nginx installed: it needs root), and the
      HTTP head parser profiled against picohttpparser and llhttp (the smoke run had vtr
      1.1 to 2.8 times slower).
- [ ] uring measurements on a quiet machine, adopting what pays: registered buffers,
      zero-copy send over a real NIC (loopback measured 120 times slower), and
      `IORING_OP_MSG_RING` against the eventfd doorbell for cross-core wakeups.

- [ ] AArch64 on the QEMU `virt` machine: boot, device tree, GIC, generic timer, VirtIO.
      Attention to weak memory ordering and page-size variation.
- [ ] `arch-x86`, `arch-arm` and `device-tree` factored out of what phases 3 and 8 wrote.
      The phase 6c platform hardening (own stack with guard, fault stacks, page
      permissions, unmapped null page) is part of the factored contract, so the second
      architecture gets it from the start.
- [ ] NEON versions of the HTTP head scans and the checksum (SSE2 or scalar today), under
      the same differential fuzz targets.
- [ ] Multicore startup on both architectures, with one VirtIO queue pair per core.
- [ ] A constrained profile on an emulated Cortex-M machine: startup, linker script, bounded
      coroutine frames, timers, no heap, no MMU, no networking. QEMU does not model the
      RP2350; the candidate is `mps2-an505`, which has the same Cortex-M33 core and TrustZone-M
      (available in QEMU 8.2, checked 2026-12-06).

Decisions to close: platform abstraction (final); standard-library compatibility for
freestanding profiles.

Exit criteria: M3 reached; the portable libraries are unmodified between architectures.
