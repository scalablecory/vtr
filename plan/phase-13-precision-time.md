# Phase 13: Precision time: the network time protocols

*Milestone numbers below are the ones before 2026-12-28:
[old and new](done/README.md#the-milestones-old-numbers).*

Goal: an NTP implementation that serves and disciplines time to the limits of the hardware,
built on the SNTP client and server from phase 7.

Libraries: `ntp` (full), `pps`, `gnss` (NMEA, UBX), `oscillator` (models, disciplining,
statistics). Everything portable runs against simulated oscillators, PPS sources and
receivers with fixed seeds; hardware drivers for PPS capture and timestamping sit behind the
HAL (phase 7) and are verified on real boards in phase 15.

Since 2026-12-17, when the phases were aligned with the milestones, this phase holds the
network time protocols (the full client's gaps, interleaved mode, NTPv5, NTS, PTP), which
are M18's. The items the GPSDO HAT needs (PPS input, the GNSS receiver protocols, the
disciplining twin, the stability statistics' open items) moved to 13e (M17), and the
precision time on real boards with them. The stability statistics hello-web's dashboard
shows (M5) have landed.

- [x] A full NTP client: several sources at once, converging as well as chrony or better... (done: plan/done/phase-13-precision-time.md)
      - [ ] Kernel receive timestamps (SO_TIMESTAMPNS or the io_uring equivalent) in the
            Linux composition, then the chrony comparison again on a quiet host;
            chronyd timestamps receptions in the kernel, sntp-tool when its coroutine
            runs. Since 2026-12-13 the comparison is labelled `quiet` and left out of the
            test tiers (on linux-gcc at load 14 to 17 ours ended 2.1 ppm off, chronyd
            settled in 8 s; under ASan it is not built): run `ctest -L quiet` alone.
      - [ ] `engine::status` feeding the server's `server_status` (a stratum-2 server
            synchronized by the full client) in sntp-tool.
- [ ] The review of phase 13 (`plan/reviews/2026-12-11-p13-time.md`, 2026-12-11; 15
      findings). Until these are fixed, the full NTP client and the interleaved protocol
      above are partial. Each fix has a test that fails first:
  - [x] P13T-1: decision 0056's B6... (done: plan/done/phase-13-precision-time.md)
  - [x] P13T-2: `ntp_full_interop_chrony`... (done: plan/done/phase-13-precision-time.md)
  - [x] P13T-3: a basic reply's transmit... (done: plan/done/phase-13-precision-time.md)
  - [x] P13T-4: only samples the clock filter took reach the discipline (2026-12-11).
  - [x] P13T-5: recorded in `rfc9769.md`... (done: plan/done/phase-13-precision-time.md)
  - [x] P13T-6, P13T-7: unit tests for... (done: plan/done/phase-13-precision-time.md)
  - [x] P13T-8: the dropout limit is... (done: plan/done/phase-13-precision-time.md)
  - [x] P13T-9: decision 0058's bounds... (done: plan/done/phase-13-precision-time.md)
  - [x] P13T-10: `efc_dither` forgets (`dither_config::memory`, 16 estimates).
  - [x] P13T-11: not changed, the reason... (done: plan/done/phase-13-precision-time.md)
  - [x] P13T-12 to P13T-15: decision... (done: plan/done/phase-13-precision-time.md)
  - Matrices: `rfc5905.md` rows 3, 6, 7, 9, 12, 13 and 14 and `rfc9769.md` rows 1, 2, 5
    and 8 cite the new tests.
- [ ] Interleaved mode ("xleave", draft-ietf-ntp-interleaved-modes): transmit timestamps
      taken after the packet left (driver or NIC timestamps) and sent in the next packet,
      client and server.
      - [x] The protocol (RFC 9769 client/server)... (done: plan/done/phase-13-precision-time.md)
      - [ ] Driver or NIC transmit timestamps behind the HAL (with the timestamp-source
            decision below).
- [x] Oscillator support: a model per... (done: plan/done/phase-13-precision-time.md)
- [x] Statistics against PPS for each... (done: plan/done/phase-13-precision-time.md)
- [ ] NTPv5 (draft-ietf-ntp-ntpv5), alongside NTPv4, with version negotiation.
- [ ] NTS (RFC 8915), client first, then server: NTS-KE over phase 10's TLS with its
      exporter, and AES-SIV-CMAC cookies and authenticators. The `ntp` README promises
      it ("NTS and MACs"); gap review GAP-1.
  - [ ] AEAD_AES_SIV_CMAC_256 (RFC 5297) in `crypto`, with the constant-time check and
        the RFC's vectors (moved from phase 10 on 2026-12-13; the TLS exporter is done
        there).
  - [ ] `ntp::ask` and later `ntp::time_keeper` with it, over `tls-connect`: today they
        believe whoever answers (`ntp-keeper`'s README, "Nothing proves who answered").
- [x] The full client under load: a sample taken late no longer hides the server's rate
      (carried from phase 9's outer CI through phase 10; moved here on 2026-12-13, the
      owner). History: `ntp_full_interop_chrony` failed once in phase 9's outer CI
      (linux-asan, load about 18, 2026-12-12). Our clock ended at +25.8 ppm against
      chronyd's −30 ppm target, with a 0.25 s offset. Rerun alone, it passed (178 s).
      2026-12-13: not the wrong sign (ours is the server's rate, +30; chronyd reports the
      clock's own error, −30), but a real miss, now reproduced. With both clients tracking
      the server at the same time (the test does so now; chronyd sends from 127.0.0.2,
      since the server's per-address limit kissed two clients on 127.0.0.1), runs of 35 s
      under ASan at load 8 to 12 ended ours at 15.2 and 36.3 ppm while chronyd, on the
      same input, ended within 0.3 ppm; once at 39.7 ppm for 25 s. On linux-gcc at load
      10, once 24.3 ppm. In the 15.2 ppm run ours fell 420 us behind the server and kept
      falling while it slewed: its offsets did not show the error, so its samples
      (user-space T1/T4) or their selection are biased, not only noisy. At 50 s, on
      linux-gcc ours settled within 1 ppm in 20 to 40 s and passed every run. Log of the
      first failure (local, not committed):
      `build/ci-logs/chrony-asan-fail-2026-12-12.log`.
  - [x] The cause (2026-12-23, `sntp_tool sync`'s new log of every sample, on the PC's
        Ryzen 9 5950X, machine load 2 to 8): one clock reading taken milliseconds late
        kept the source's jitter at milliseconds for eight samples, and half of it was
        counted against each good sample between, so the frequency stayed at its first
        estimate. A late sample is off by half its lateness, all one way, which its delay
        shows; the selection is not at fault. Ten runs of 35 s beside four busy loops, all
        on two hardware threads (one core, or two), ended 0.01 to 1.5 ppm off, which the
        comparison allows (2). With the tool at nice 19, on one core, two of three missed:
        27.39 and 26.81 ppm.
  - [x] The repair: a sample's variance is its own lateness's and its source's noise
        without the late samples (decision 0056's second amendment of the day). Both
        failing runs, replayed, end at 30.01 ppm; three new ones at nice 19 ended at
        29.63, 29.84 and 29.71 (the third replayed with the old variance: 28.35, and 13
        ppm off on the way). `ntp_late_test`, seven mutants.
  - [ ] What remains is noise: with half the readings late the frequency is still 4 ppm
        off (RMS; a mean lateness of 1 ms) or 12 ppm (4 ms) at 35 s, from 5.4 and 18.3 (a
        model of such a host, 2,000 seeds). Only stamps that are not late remove it: the
        item on kernel receive timestamps above. The runs 15 to 40 ppm off of 2026-12-13
        have no log of samples, and no run here was that far off at its end; in the model
        the old variance gives such errors with half the readings 4 ms late.
- [ ] The full client's clock after an early loss (the tools worker's QEMU labs,
      2026-12-23): any one request of the first burst lost left the clock unset until the
      next poll, at 70 s.
  - [x] Lost requests of the burst are made up for while there is no system peer: at most
        4 more, 2 s apart, 8 in all (RFC 5905's BCOUNT). Any one loss, one source or one
        at each of four, IPv4 or IPv6 with duplicate address detection: 70 s to 8 s. A
        source first heard after its burst starts another: network up at 60 s, 262 s to
        84 s. In an hour a silent server draws 21 requests (17 before), one answering
        RATE 6 (7), DENY 1 (1), one losing half 61 to 63 (60), one answering exactly one
        in eight 335 (60). `ntp_burst_test`, `tests/mutations.json`, `rfc5905.md` row 15,
        decision 0056's amendment.
  - [x] A burst with one to three answers is completed by one at the next poll, for what
        it lacks: network up at 11 s, 142 s to 80 s. No server draws more than 8 requests
        in 64 s; before this, the answer to a burst's last request started another at
        once, up to 15 (network up at 13 s was set at 20 s so, and is now at 82 s).
  - [x] hello_web on kvm-x86_64 is 1,440 bytes of .text smaller than before the repair
        (912 larger with its first part). `engine::interval` had been inlined twice and
        its loop for a power of two unrolled at every use; `exp2_seconds` now sets the
        exponent. `full_client::handle`: 310 bytes before the repair, 807, now 579.
  - [x] After a RATE kiss the request already due waits for the longer poll (RFC 5905
        7.4: "the client MUST immediately reduce its polling interval"); hello-web's twin
        expects one request fewer. `ntp_burst_test`, its mutant; `rfc5905.md` row 5 met
        (the PC's `ntp-rate-kiss.patch`, applied by the Linux lead, 2026-12-23).
  - [ ] A network up 8 to 14 s after polling starts still waits for the poll at 78 s
        (README, "Known hazards"): the burst has sent the 8 requests RFC 5905 allows in a
        poll interval by then. Only the host can win this, by adding the servers once it
        has an address (below).
  - [ ] `ntp::pool` waits `min_retry` (64 s, decision 0108) after a failed first lookup:
        two lost DNS packets (2 s and 4 s waits) cost 70 s without a clock (from the
        code, not run). A shorter wait while the pool has no source at all would do; the
        64 s is also in hello-web's tests.
  - [ ] The host adds the servers or the pool before it has a usable address. Starting
        them from the host's address hooks (the lease; for IPv6 `native_ipv6.hpp`'s
        `look()`, which sees an address when it becomes usable) would lose no request.
  - [ ] `stack::ipv6_source_for` (`libraries/net/netstack/src/stack_ipv6.cpp`) gives the
        link-local source for an on-link global destination while the global address is
        tentative, and the server refuses it (read in the code; seen by the tools worker
        in QEMU). No source, so a failed send, would be the answer.
  - [ ] Router solicitation stops after three (RFC 4861, 4 s apart): with all three lost
        the host has no IPv6 router until an unsolicited advertisement, up to 30 minutes
        (MaxRtrAdvInterval's maximum). RFC 7559 has the host go on with a backoff to one
        an hour. In netstack.
- [ ] PTP (IEEE 1588-2019 and the gPTP profile, 802.1AS): an ordinary clock (slave
      first) over UDP and over Ethernet (ethertype 0x88F7), with software timestamps on
      QEMU and in the twin. Hardware timestamps behind the timestamp-source HAL are written
      against register models in 13k (item 6) and verified in phase 15. This gives the
      PTP timestamps of 13b's GEM and RP1's GEM a consumer (GAP-2).
- [ ] External test evidence (`plan/rules.md`): chrony (already used) and ntpd as peers in
      both roles, an NTS peer, and a survey of the tests of chrony (with its simulator),
      ntpd and ntpd-rs.
  - [ ] Claude's reading (`research/protocols/test-suites.md`, sections 2 and 6): no
        conformance suite exists for NTP, NTS or PTP. ntpd-rs and chrony as the NTS
        peers; linuxptp's ptp4l as the PTP peer in both roles; systemd-timesyncd, already
        installed beside ntpsec, as a third client of the server.
- [ ] Benchmarks: packet processing and timestamp path latency; footprint gates so a
      composition with SNTP only carries none of the disciplining or statistics code.
      - [x] `ntp_sntp_footprint`... (done: plan/done/phase-13-precision-time.md)
      - [x] Their first numbers on a quiet machine: `ntp_bench`'s three cases (the full
            client 5.0 µs a reply) under the lock at load 0.77 to 1.08 (2026-12-16), in
            the README.
      - [ ] The timestamp path latency benchmark: not written.
      - [x] The server's answer took 616.7 ns on 2026-12-16 where 2026-12-09 gave 516.5:
            our code, not the machine. In instructions, 3,432 at 8404848ab and 4,119 at
            f468e1bb9: interleaved mode (44a4a5d55) converted the transmit time a second
            time in `finish`. Now once, and `timebase`'s divisions by a power of two are
            shifts: 2,714. That also takes `counter_map::apply` from 521 to 99, and the
            division out of every reading of a steered clock (`rate_map::apply`). No time
            was measured.
- [x] Carried from phase 8 (Claude, under the 2026-12-09 delegation): `stability` EDF for... (done: plan/done/phase-13-precision-time.md)
- [x] Carried from phase 9 (Claude, under the delegation, 2026-12-10)... (done: plan/done/phase-13-precision-time.md)
- [x] Carried from phase 8's `ntp-math`... (done: plan/done/phase-13-precision-time.md)
- [x] `sqrt` takes the target's instruction at run time (WR-C7, S; from the
      whole-repository review, placed by the lead 2026-12-23), in
      `libraries/core/fmath/include/vtr/fmath/sqrt.hpp`; the 128-bit integer root stays
      for constant evaluation, software doubles (Cortex-M33, RV32IMAC) and GCC off x86.
      `__builtin_sqrt` is a call to libm under `-ffreestanding`, and with Clang
      unoptimized, so it is `__builtin_elementwise_sqrt` or `_mm_sqrt_sd`. The same bits,
      zeros, infinities, NaNs and negatives included (`fmath_sqrt_test`, on x86-64 with
      both compilers, FMA and AArch64). 1,486 instructions to 14.5; NTP's full client
      24,052 to 8,384 a reply; hello_web 1,016 bytes smaller on kvm-x86_64, 860 on
      qemu-aarch64. No time was measured.

Decisions to close: disciplining loop; oscillator selection policy; timestamp sources
(software, driver, NIC hardware) and their HAL interface.

Exit criteria: a simulated host disciplined to a simulated PPS holds the time error and
ADEV bounds its decision record sets; NTPv4 interleaved and NTPv5 interoperate with chrony
(where it supports them) in the namespace lab.
