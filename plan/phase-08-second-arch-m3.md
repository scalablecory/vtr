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

From the phase 7 adversarial review (2026-12-09; repros in the review reports, findings
not fixed in phase 7):
- [ ] `uring`: a zero-copy send cannot be canceled while the peer does not read (the slot
      waits for the notification): complete the caller at the first completion and keep
      the lease in the ring until the notification. A failed `flush_and_shutdown_write`
      shuts the stream even when nothing was submitted (netstack's leaves it writable).
- [ ] `http`: the reverse proxy forwards a HEAD response's Content-Length and the end-to-end
      response fields (only Content-Type today), with the server's declared-length
      accounting for HEAD; the server refuses a status outside 100 to 599 and the client
      a response status likewise; an RFC 9112 matrix scope for the client and the
      intermediary (6.3 recipient rows, 1xx); chunked `write_borrowed` in one send instead
      of three; the head formatted once instead of twice.
- [ ] `virtio` unmaps each DMA mapping after its transfer (an IOMMU or bounce mapper leaks
      one per transfer); `map_mmio` returns nullptr as the `mmio_mapper` concept says, and
      `pci_transport` checks it; a zero-length MMIO map is refused.
- [ ] x86-64 and UEFI: runtime-services and reserved ranges above both RAM and 4 GiB are
      mapped (ResetSystem, the RSDP); unusable (type 8) and persistent memory are not
      counted as RAM; `calibrate_tsc` checks `Stall`'s status; a kvmclock shift of 64 or
      more is refused; `msi_for_line` takes x2APIC ids above 255; the formatter's `%h`,
      `%hh` and `%j`; the ISR counters and interrupt sink made per-core for multicore
      bring-up; `cpu_entropy` caches its CPUID probe.
- [ ] `topology-linux`: NUMA node ids of 64 and up are counted when skipped (or read from
      `node/online`); a missing `core_id` no longer collides with another CPU's.
- [ ] `telemetry`: a high-water-mark kind, so `accumulate` does not sum marks.
- [ ] `sync`: a threaded test of `wake_flag`'s lost-wakeup protocol (its fences are
      untested), run on AArch64 too; cache-line padding of mpsc cells, core-cache's caches
      and the multicore example's per-core counters, measured.
- [ ] `ntp`: a server clock stepping backwards silences its known clients (the rate
      table's times); RATE backoff applies one round late; a canceled receive counts as a
      timeout; replies to a broadcast or multicast source are refused; the fuzz target's
      static state is reset per input; `interop_test.py` reports a skip as skipped, not
      passed (ctest SKIP_RETURN_CODE).
- [ ] `tcp`: `push_now_` cleared when the end of the data is reached by a probe or an ACK
      past a rewound `snd_nxt_`; a FIN that cannot ride is not sent alone outside the
      window.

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
