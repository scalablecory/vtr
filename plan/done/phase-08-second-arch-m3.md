# Phase 8: Second architecture and constrained profile (M3)

Goal: flush out architecture and hosted assumptions using emulation only.

Carried from phase 7 (open items, resolved in this wave; moved 2026-12-09 by Claude under
the owner's delegation of decisions for that session)
- [x] (`ntp_interop_ntpsec`: ntpsec fetched without root, `tools/interop/fetch-ntpsec.sh`;
      ntpd selects our server, our client reads ntpd, ntpdig reads our server) `ntp`: interoperability with ntpd (ntpsec) in the namespace lab, as with chrony
      (`ntp_interop_chrony`). ntpd is not installed on the development machine and
      installing it needs root; chrony covers both directions meanwhile.
- [x] (24 rows; it found `run()` not backing off on silence, fixed; DNS rows to phase 9's
      `dns` item) `ntp`: an RFC 4330 requirement matrix (`research/protocols/compliance/rfc4330.md`),
      written by hand from the code and its tests.
- [x] (2026-12-09, under the machine lock at load 1.0 to 1.2; also `regs`, `devicetree`,
      `color`) Benchmark timings deferred while the machine was shared (2026-12-08 and -09):
      `http_bench` (prepared against dynamic fields, sends per response), `ntp_bench`,
      `sync_bench` (rings), `core_cache_bench`, the `ntp-math` libraries' benchmarks;
      recorded in their READMEs on a quiet machine.
- [x] (2026-12-09, under the machine lock: parser, server at 1/2/4/8 executors × 1/8/64/256
      connections, TAP against kernel sockets; nginx rows skipped, as it needs root to
      install: the epoll floor is the kernel reference, by decision in
      `decisions-and-risks.md`) Decision 0030's comparisons on a quiet machine, published in
      `research/benchmarks/m2.md` (medians of 5, nginx installed: it needs root), and the
      HTTP head parser profiled against picohttpparser and llhttp (the smoke run had vtr
      1.1 to 2.8 times slower). Profiling done 2026-12-09 (http README: 4 to 19% faster,
      ahead of llhttp on the minimal GET, 1.1 times its time on the others).
- [x] From the M2 server tables (`research/benchmarks/m2.md`): `multicore-http` collapses
      at 256 connections on 4 executors (47k req/s against epoll's 296k) and 8 (15k against
      104k); on 1 executor the p99 at 256 connections is 215 ms against a p50 of 308 µs.
      Find where the work scales with connections per core (acceptor distribution, timer
      heaps, ready queues, completion batching), fix it, and rerun those rows.
      (b9fcce7 and the rerun: the harness counted 503s, the pool was smaller than the
      connections offered, and placement ignored affinity and SMT siblings; vtr now
      matches epoll within 2% on 1 to 4 executors. The tail at 8 connections on 4
      executors and the oversubscribed loss go to phase 9.)
- [x] (55b22f2 and the measurements in `hal/linux/uring/README.md`: the gather write is
      adopted, 11.3 against 20.1 µs per 16 KiB borrowed chunk; MSG_RING measured at about
      0.5 µs per wakeup better than the eventfd doorbell and not adopted. Moved to phase
      14 by Claude under the 2026-12-09 delegation: zero copy over a real NIC and
      registered buffers, which need a NIC this machine lacks) uring measurements on a quiet machine, adopting what pays: registered buffers,
      zero-copy send over a real NIC (loopback measured 120 times slower), and
      `IORING_OP_MSG_RING` against the eventfd doorbell for cross-core wakeups. With it,
      a gather write on the stream contract (an optional capability with uring, netstack
      and simulated implementations and a contract test), so `http`'s chunked
      `write_borrowed` goes in one send instead of three (moved from the http item).

From the phase 7 adversarial review (2026-12-09; repros in the review reports, findings
not fixed in phase 7):
- [x] (`op_table::complete_retained`; the shutdown flag set at submission; mutations of
      both killed) `uring`: a zero-copy send cannot be canceled while the peer does not read (the slot
      waits for the notification): complete the caller at the first completion and keep
      the lease in the ring until the notification. A failed `flush_and_shutdown_write`
      shuts the stream even when nothing was submitted (netstack's leaves it writable).
- [x] (statuses above 599 read as 500 per RFC 9110 15; the proxy adds Via; matrix rows
      34 to 52, its three gaps moved to phase 9 and the chunked one-send to the uring
      item, both by decision in `decisions-and-risks.md`) `http`: the reverse proxy forwards a HEAD response's Content-Length and the end-to-end
      response fields (only Content-Type today), with the server's declared-length
      accounting for HEAD; the server refuses a status outside 100 to 599 and the client
      a response status likewise; an RFC 9112 matrix scope for the client and the
      intermediary (6.3 recipient rows, 1xx); chunked `write_borrowed` in one send instead
      of three; the head formatted once instead of twice.
- [x] (unmapping and the transport's checks in 5faec83; `map_mmio`'s refusals with the
      x86-64 item) `virtio` unmaps each DMA mapping after its transfer (an IOMMU or bounce mapper leaks
      one per transfer); `map_mmio` returns nullptr as the `mmio_mapper` concept says, and
      `pci_transport` checks it; a zero-length MMIO map is refused.
- [x] (`map_firmware`, shown by `mmio_qemu`; the per-core ISR counters and sink move to
      the multicore-startup item, by decision in `decisions-and-risks.md`) x86-64 and UEFI: runtime-services and reserved ranges above both RAM and 4 GiB are
      mapped (ResetSystem, the RSDP); unusable (type 8) and persistent memory are not
      counted as RAM; `calibrate_tsc` checks `Stall`'s status; a kvmclock shift of 64 or
      more is refused; `msi_for_line` takes x2APIC ids above 255; the formatter's `%h`,
      `%hh` and `%j`; the ISR counters and interrupt sink made per-core for multicore
      bring-up; `cpu_entropy` caches its CPUID probe.
- [x] `topology-linux`: NUMA node ids of 64 and up are counted when skipped (or read from
      `node/online`); a missing `core_id` no longer collides with another CPU's.
- [x] `telemetry`: a high-water-mark kind, so `accumulate` does not sum marks.
- [x] (19bfd83: the model's TSO mode proves the fences, and a threaded lost-wakeup test;
      both run on linux-aarch64 under qemu-user, which keeps the host's x86 ordering, so
      Arm hardware is phase 14's check; padding measured 2026-12-09: mpsc cells 15% under
      two contending producers, opt-in `cell_layout::padded`; core-cache's caches 3.6
      times, padded; the example's counters no difference, not padded) `sync`: a threaded test of `wake_flag`'s lost-wakeup protocol (its fences are
      untested), run on AArch64 too; cache-line padding of mpsc cells, core-cache's caches
      and the multicore example's per-core counters, measured.
- [x] `ntp`: a server clock stepping backwards silences its known clients (the rate
      table's times); RATE backoff applies one round late; a canceled receive counts as a
      timeout; replies to a broadcast or multicast source are refused; the fuzz target's
      static state is reset per input; `interop_test.py` reports a skip as skipped, not
      passed (ctest SKIP_RETURN_CODE).
- [x] `tcp`: `push_now_` cleared when the end of the data is reached by a probe or an ACK
      past a rewound `snd_nxt_`; a FIN that cannot ride is not sent alone outside the
      window.

Carried from the merged ad-hoc branches (`plan/adhoc/ntp-math.md`, `plan/adhoc/color.md`;
their open items, moved here 2026-12-09 by the review under the owner's standing
direction that open items go into the next phase):
- [x] (`plan/reviews/2026-12-09-ntp-math.md`: 16 findings, NM-1 to NM-16, below; no
      defects in `wide`, `linalg`, `timebase`, `estimation`, `clocksim`) Adversarial
      review (fresh session, report in `plan/reviews/`) of the `ntp-math`
      libraries, none of which had one before the merge: `wide`, `stability`, `fmath`
      (its first functions; the `color` additions were reviewed), `linalg`, `timebase`,
      `robust`, `estimation`, `servo`, `clocksim`, `gpsdo`. Each stays `partial` until
      then.
- [x] (Fixed with tests proven by mutation: NM-1 to NM-4, NM-7 to NM-14, NM-16. NM-5
      and NM-6 by stating the measured accuracy, Claude under the 2026-12-09
      delegation; a Temme expansion and a double-double `log` go to phase 13 with
      NM-17) Fix the `ntp-math` review's findings, each with the test that failed first (the
      report's repros):
      - NM-1 (high) `gpsdo::temperature_feedforward` learns a temperature coefficient
        from a constant temperature and steers holdover off by hundreds of µs.
      - NM-2 `robust::hampel::outlier` overflows on an extreme candidate.
      - NM-3 the PPS misnumbered-edge check expires after about 1e4 s.
      - NM-4 `fmath` incomplete gamma silently wrong for large a (`chi2_*` for large nu).
      - NM-5 incomplete gamma below its accuracy claim; NM-6 `log` 1.21 ulp; NM-7
        `log1p(inf)`.
      - NM-8 servo on NaN and out-of-range requests; NM-9 `history_too_small` never
        reported; NM-10 the TOTVAR flicker factor not resolved by its test; NM-11
        calibration's spurious c2; NM-12 the ensemble's reacquire; NM-13 white-PM EDF
        refused with terms.
      - NM-14 to NM-16: README claims that disagree with the code.
      - NM-17 (found fixing NM-1): in a room swinging +-2 K over six hours (an OCXO
        of 5e-10/K) the plain discipline leaves lock for holdover about every 2000 s:
        the monitor reads the temperature-driven frequency swing as a fault.
- [x] (`edf_greenhall` for AVAR, MVAR/TVAR and HVAR, every power-law noise, exact for
      point-sampled phase and checked against simulation and closed forms;
      `totvar_bias`, checked against simulation; `deviation_report`, the telemetry
      export. partial, carried to phase 13: EDF for TOT, MTOT, HTOT and Theo; bias
      factors for MTOT and HTOT (SP 1065's MTOT constants as recalled disagree with
      simulation by up to 12%, so none is shipped); flicker FM misread on short records
      stays documented) `stability`: EDF for the estimators other than overlapping AVAR;
      flicker FM misread on short records (documented); no bias corrections; no
      telemetry export.
- [x] (`temperature_feedforward`, learned in lock and steered in every mode: in the twin
      a +-2 K room's two-hour holdover error falls from 5.35 us to 31 ns;
      `efc_calibration` learns the gain within 1% from two code holds. partial, carried
      to phase 13: the calibration runs with the loop paused, not interleaved with it)
      `gpsdo`: temperature feed-forward and EFC gain learning (in `servo`) wired into the
      loop, with twin tests.
- [x] (8404848, with the deferred timings above) Benchmark numbers for the `ntp-math` libraries, `fmath` and `color` (programs exist
      and run as smoke tests), taken under the measurement lock below.
- [x] Decisions 0031 and 0032 are `proposed`: for the owner to accept or change (their
      status is repeated in ten READMEs; see the decision-status item below). Accepted
      by the owner, 2026-12-09; the records, their index, `libraries/README.md` and the
      ten READMEs updated (the changelogs keep what was true at release).

From the 2026-12-09 review (`plan/reviews/2026-12-09-s4-s6.md`; ids are its findings):
- [x] (`linux-fma` preset and CI stage; `two_prod` fused, kernels not, by decision in
      `decisions-and-risks.md`; long double references; `tests/worst_args.py`; the
      AArch64 run is in its own item) Floating point on FMA targets (C-FMA1 to C-FMA3): a CI build at
      `-march=x86-64-v3` running `fmath_test`, `linalg_test`, `color_test` and the `time`
      area's tests (`-ffp-contract=off` is now project-wide, so results must equal the
      baseline's); then `__builtin_fma` in `fmath::detail::two_prod` and the polynomial
      kernels where the target has it, accuracy re-measured against `long double` and
      mpmath, constant evaluation and run time agreeing; the remaining glibc-double
      references in `fmath_test` replaced; the worst-argument search kept as a test tool.
      AArch64 (below) runs the same tests.
- [x] (b9fcce7: `cmake/registry.json`, `tools/registry.py`; check-release reads only the
      backticked names of a Footprint gate line; `bump.py` with a self-test in `ci.sh
      release`) One registry of areas and components (C-G4): areas and component kinds read by
      `cmake/vtr.cmake`, `tools/check.py`, `check_deps.py` and `footprint.py` from one
      file, footprint namespaces derived from the headers; `check-release` reading
      structured fields instead of README prose; `tools/release/bump.py` for version,
      README status and CHANGELOG across components (C-G11).
- [x] A machine lock for measurements (C-G7): `tools/perf/lock.py`, taken by
      `tools/perf/ab.py` and the benchmark runner, refusing to measure while another
      session builds or the load is above a threshold, and recording the load with every
      result. Benchmark `--quick` (smoke) work separate from the measured sizes (C-G6).
- [x] The `netns` CI stage either runs the namespace tests or is renamed `boot-netns`
      (C-G5). Renamed: the namespace tests already run in `build-test` (label `netns`).
- [x] Splits for navigability (C-O3, C-O4, C-NTP5): `netstack/src/stack.cpp` along its
      eleven sections; `http/server.hpp`'s `connection` into head, body and response
      parts; `ntp.hpp` into packet, client and server headers; `tcp_test`, `ipv4_test`,
      `http_test`, `mdns_test`, `dhcp_test` and `examples/web-app/sim.cpp` per group;
      section banners under 100 columns; `tests/README.md` matching the tree (C-O5).
      Sources split into seven files, three detail headers and three headers; the test
      files indexed and bannered by group instead of split (decided, decisions-and-risks:
      matrices cite the binaries); `tests/README.md` rewritten to the tree.
- [x] Component names (C-O1, C-O2): a decision record on the seven components whose
      target, include directory and namespace differ (`async-io`, `executor`,
      `simulation`, `netstack`, the three `hal/linux` ones) and on `core/time` beside the
      `time` area: rename, or keep with `tools/check.py list` as the index. Decision
      0035: kept; each README names its three; new components match.
- [x] Decision status in one place (C-O7): the decision record and its index; READMEs,
      CHANGELOGs and the plan cite the decision without repeating its status. The rule
      is in `plan/rules.md`; the one README repeating a (stale) status fixed; every
      record's status agrees with the index (checked 2026-12-09).
- [x] Simulated twins (C-I1) for `sntp-tool`, `reverse-proxy`, `hosted-http-client` and
      `multicore-http`, and cross-component tests in the simulator (C-I2): the HTTP
      client against the server over the native stack with loss and reordering; the
      reverse proxy over the native stack (smuggling and splitting regressions end to
      end); NTP client and server over the native stack with delay asymmetry and a server
      stepping backwards. Done: `sntp_sim`, `hosted_http_client_sim`, `reverse_proxy_sim`,
      `multicore_http_sim` (label `sim`), each running the tool's own composition from a
      shared header. The NTP twin found a hazard: clients sharing a seed share nonces, so
      each query now takes its own key, and the ntp README records it. The multicore twin
      cannot reach the lost-wakeup race between `prepare_sleep` and the second drain (one
      thread); the hosted self test and TSan cover it.
- [x] `m1_sim_exhausted` under ASan takes 695 s of its 900 s timeout (L5.16): split it per
      resource or shorten its runs. Split: `m1_sim_exhausted_<resource>`, eleven tests of
      300 s timeout each.
- [x] A reference-tool environment for tests' reference generators (L5.2): mpmath and
      allantools pinned in `tools/reference/requirements.txt` with a setup script, and a
      decision record for them as development tools. Decision 0034: mpmath pinned;
      allantools not, as no generator imports it (0031's reference is exact).

Driver foundations, before the AArch64 drivers are written. They come from the Raspberry
Pi inventory (phase 13b) and serve every later driver:
- [x] (decision 0036; `pl011` and `gicv2` follow it over `regs`; the bus concepts and
      resource values land with their first drivers in phase 13b) Driver structure, part
      of this phase's platform-abstraction decision:
      - concept libraries for semantic contracts beside `libraries/platform/machine`;
        drivers named for the IP block in `hal/` (a PL011 does not know its board); SoC
        wiring in `hal/`; boards as composition roots in `platforms/`; protocols above a
        controller (SD, USB, NVMe) as portable libraries;
      - controller and device as separate concepts for SPI, I²C, MDIO, SDIO, PCIe and USB:
        a device binding owns its chip select and configuration, and the controller
        serializes devices;
      - resources (pins, clocks, resets, power, interrupt lines, DMA channels) as move-only
        values handed out by the composition: a second claim fails to compile when the
        resource is static, and returns an error when it is chosen at run time; a driver
        holds leases on its clocks and resets rather than assuming them;
      - errors per semantic layer, never raw controller bits;
      - optional capabilities (a timestamping MAC, checksum offload, multiqueue) as concept
        refinements, so a minimal device carries none of them.
- [x] (`libraries/platform/regs`, 0.1.0; `regs_asm_check` on GCC 14 and Clang 20;
      partial: GIC and PL011 adoption lands with their drivers; benchmark numbers
      recorded 2026-12-09) Typed register library (portable): registers and fields with access policies
      (read-only, write-only, read-write, write-one-to-clear, write-one-to-set,
      read-to-clear, self-clearing; `modify()` on a write-one-to-clear register does not
      compile). Backends: native MMIO, simulated (side effects, FIFOs, interrupts, a fault
      on an invalid access) and traced. An assembly-level test shows that a statically
      selected register write compiles to the direct volatile store, plus only the
      barriers the device needs. The GIC and PL011 drivers below use it; the x86-64 and
      virtio drivers may adopt it.
- [x] (decision 0039: `phys_addr`, `bus_addr`, `dma_addr` and `address_window` in
      `core`; `machine::dma_domain` and `linear_dma_domain`; `pci::host_bridge` from the
      devicetree's `ranges`; virtio maps with a direction, parks refused receive buffers
      and unmaps its rings; AArch64 cache maintenance, `a64_dma_qemu`. Virtual addresses
      and MMIO stay pointers, as the decision gives. partial: unverified on non-coherent
      hardware (TCG models no caches; phase 15); `dma-ranges` is not read from the
      devicetree (QEMU `virt` has none; the window type is ready); virtio still needs a
      coherent domain for its rings; no IOMMU domain yet) Typed addresses: physical,
      virtual, DMA (as the device sees it), PCIe bus and MMIO,
      with no implicit conversion between them. `machine::dma_mapper` becomes a
      per-device DMA domain:
      - a mapping owns the translation (`dma-ranges`, PCIe windows);
      - it owns the cache maintenance a non-coherent device needs;
      - it owns how long the device address stays valid.

- [x] (`hal/aarch64` and `platforms/aarch64-uefi` 0.1.0, `devicetree` 0.1.0, decision
      0036; the M1 application and its interop tests pass on `virt` under TCG, preset
      `qemu-aarch64`; the C-PF2 assumptions are checked in the decision; partial: weak
      ordering cannot be exercised on an x86-64 host, so the Arm cloud hosts of phase 14
      run it; GICv3, ACPI on Arm and an entropy fallback moved to phase 13b)
      AArch64 on the QEMU `virt` machine: boot, device tree, GIC, generic timer, VirtIO.
      Attention to weak memory ordering and page-size variation. Recorded assumptions to
      check there (review 2026-12-09, C-PF2): double FMA always present (the floating-point
      tests above), cache-line size, page size, and strong ordering assumed by code outside
      `sync`.
- [x] (as `hal/x86_64`, `hal/aarch64`, `libraries/platform/devicetree` and
      `platforms/uefi-common`, with the shared console formatter, tick scaling and image
      tools; both platforms have the guarded stack, fault stacks, page permissions and the
      unmapped null page, each proved by a fault image)
      `arch-x86`, `arch-arm` and `device-tree` factored out of what phases 3 and 8 wrote.
      The phase 6c platform hardening (own stack with guard, fault stacks, page
      permissions, unmapped null page) is part of the factored contract, so the second
      architecture gets it from the start.
- [x] (the scans are selected on AArch64, the checksum compiled but not selected until an
      Arm core measures it; the tests, the fuzz replays and mutations run under the
      `linux-aarch64` preset; partial: no AArch64 libFuzzer runtime here, so live fuzzing
      of the NEON code and its numbers wait for the phase-14 Arm hosts)
      NEON versions of the HTTP head scans and the checksum (SSE2 or scalar today), under
      the same differential fuzz targets.
- [x] Multicore startup on both architectures, with one VirtIO queue pair per core.
      Decision 0037: INIT-SIPI-SIPI (x86-64) and PSCI CPU_ON (AArch64), per-core state
      blocks, stacks, interrupts and frame pools; `smp_qemu`, `a64_smp_qemu`, the overflow
      tests and `mq_echo_uefi` (four cores, four pairs, both architectures). Partial:
      adversarial review not run (the phase's final review covers it). Found on the way:
      `m1_uefi_idle` on qemu-aarch64 took 67 s alone and timed out once under a parallel
      build (TCG margin; carried to the phase's final checks).
- [x] (decision 0038: `platforms/mps2-an505` and `hal/cortex_m`, the `qemu-cortex-m` preset
      on devkitARM's GCC 16; `cm_constrained_qemu`, `cm_overflow_qemu`, `cm_frames_qemu`,
      `cm_constrained_footprint`, the link probe of every portable library on 32-bit Arm;
      found on the way, a `size_t` and `uint32_t` mix in `tcp.cpp` and a null frame fallback
      that recursed. Partial: adversarial review not run, as for the phase's other items
      the final review covers it) A constrained profile on an emulated Cortex-M machine: startup, linker script, bounded
      coroutine frames, timers, no heap, no MMU, no networking. QEMU does not model the
      RP2350; the candidate is `mps2-an505`, which has the same Cortex-M33 core and TrustZone-M
      (available in QEMU 8.2, checked 2026-12-06).

Final review (2026-12-09, three fresh sessions: `plan/reviews/2026-12-09-m3-net.md`,
`-m3-arch.md`, `-m3-time.md`). Fixed with a test proven by mutation: M3N-1 to M3N-6,
M3N-8, M3N-13, part of M3N-9; M3A-1, M3A-2; M3T-1 (the latch; the aging remainder
carried), M3T-2, M3T-3, M3T-12; documentation: M3N-9, M3N-10, M3A-6, M3T-16. The time
review corrected the NM item above: NM-12's fix is `untested` (both mutations survive)
and NM-3 and NM-4 are `partial` (M3T-6 to M3T-8). Everything else is carried to phase 9
with the report ids.

Fixed: M3N-1 to 6, 8, 13; M3A-1, M3A-2; M3T-2, 3, 12, 16 (the line `tools/indexes.py`
counts for the review index).

Decisions to close: platform abstraction (final; decision 0036); standard-library
compatibility for freestanding profiles (decision 0038).

Exit criteria: M3 reached; the portable libraries are unmodified between architectures.
