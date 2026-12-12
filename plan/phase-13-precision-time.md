# Phase 13: Precision time

Goal: an NTP implementation that serves and disciplines time to the limits of the hardware,
built on the SNTP client and server from phase 7.

Libraries: `ntp` (full), `pps`, `gnss` (NMEA, UBX), `oscillator` (models, disciplining,
statistics). Everything portable runs against simulated oscillators, PPS sources and
receivers with fixed seeds; hardware drivers for PPS capture and timestamping sit behind the
HAL (phase 7) and are verified on real boards in phase 15.

- [x] A full NTP client: several sources at once, converging as well as chrony or better
      (review 2026-12-09, C-NTP1 to C-NTP4; today's `ntp::client` is SNTP with one server
      and one request in flight):
      - associations: many servers (and pools) polled concurrently, each with its own poll
        interval and backoff, several requests outstanding on one socket, replies routed
        by (source, origin timestamp);
      - samples carrying root delay, root dispersion, precision, stratum and reference ID
        (loop detection), with per-source dispersion and jitter;
      - a per-source filter (minimum delay over the recent samples, or a regression over
        the sample window as chrony does), using `robust` for outliers;
      - selection (intersection of correctness intervals, falsetickers rejected),
        clustering and combining weighted by root distance and jitter;
      - discipline: offset and frequency estimated with `estimation` (a Kalman filter on
        the clock model) and steered through `servo` and `timebase`'s NCO by slewing,
        stepping only past a threshold;
      - a simulated twin (`clocksim` oscillators, delay asymmetry, a lying server, a
        stepping server, loss) asserting time error and convergence time against bounds a
        decision record sets, and a comparison with chrony on the same inputs in the
        namespace lab.
      Landed 2026-12-11 (decision 0056, proposed; `ntp::engine`, `ntp::full_client`): the
      twin asserts bounds B1 to B6 on eight seeds (RMS 26 to 36 us from 2 to 12 h; one
      step at 6 s; within 1 ms after 2 to 3 minutes); `robust` and `servo` not used, for
      the reasons in the decision. `ntp_full_interop_chrony`: our client (interleaved)
      against chronyd and two of ours, chronyd -x (interleaved) against our server, and
      the comparison: on the same input chronyd settled its frequency within 1 ppm in 8
      to 12 s, ours in 36 to 58 s on a host at load 40 (the twin, without host
      scheduling delay, 40 s at poll 1). Open:
      - [ ] Kernel receive timestamps (SO_TIMESTAMPNS or the io_uring equivalent) in the
            Linux composition, then the chrony comparison again on a quiet host;
            chronyd timestamps receptions in the kernel, sntp-tool when its coroutine
            runs.
      - [ ] `engine::status` feeding the server's `server_status` (a stratum-2 server
            synchronized by the full client) in sntp-tool.
- [ ] The review of phase 13 (`plan/reviews/2026-12-11-p13-time.md`, 2026-12-11; 15
      findings). Until these are fixed, the full NTP client and the interleaved protocol
      above are partial. Each fix has a test that fails first:
  - P13T-1: decision 0056's B6 (30% loss) holds on 5 of 12 seeds. Seed 12 reaches 2.47
    ms, because the poll grows under loss before the frequency has converged. Liar seed
    3 misses B3. Fix the poll rule, and assert each bound on many seeds (the review's
    seed sweep goes into the tests).
  - P13T-2: frequency convergence of 36 to 58 s against chrony's 8 to 12 s (40 s in
    the twin, without host delay). `full_interop_test.py`'s "chrony plus 20 s" check is
    documented and not asserted. The ctest `ntp_full_interop_chrony` fails on main
    (frequency 26 to 40 ppm against 30) and is being bisected.
  - P13T-3: equal receive and transmit stamps make a basic RFC 5905 client take our
    interleaved replies as interleaved.
  - P13T-4: the discipline is fed samples the clock filter rejected (the popcorn
    suppressor is untested).
  - P13T-6, P13T-7: unit tests for `clock_filter`, `select_sources` and
    `clock_discipline`, and for every rule the review's mutations removed without a
    failure: stepout, panic, hold, loop detection, unsynchronized servers, unreachable
    backoff, and the interleaved resets.
  - P13T-8 to P13T-11:
    - the oscillator statistics past a PPS dropout;
    - decision 0058's bounds, 12 to 28 times looser than measured;
    - `efc_dither` and `oscillator::model` forgetting old data.
  - P13T-12 to P13T-15: decision 0057's stated reason for rejecting SP 1065's MTOT
    table, and the documentation items.
  - Matrices: `rfc5905.md` rows 3, 7, 12 and 14, and `rfc9769.md` rows 1 and 5, are
    `untested`; `rfc9769.md` row 2 is `partial`, until the tests exist.
- [ ] Interleaved mode ("xleave", draft-ietf-ntp-interleaved-modes): transmit timestamps
      taken after the packet left (driver or NIC timestamps) and sent in the next packet,
      client and server.
      - [x] The protocol (RFC 9769 client/server) in `engine` and `responder`/`server`,
            off by default; transmit times taken in software after the send;
            interoperating with chronyd's xleave in both directions (2026-12-11).
      - [ ] Driver or NIC transmit timestamps behind the HAL (with the timestamp-source
            decision below).
- [ ] PPS input: capture of pulse edges with their timestamps (RFC 2783 semantics), pulse
      validation, and association with a coarse time source (GNSS or NTP) to number them.
- [x] Oscillator support: a model per oscillator (frequency offset, drift, temperature where
      measurable) and a disciplining loop against PPS (phase and frequency, for example a
      PLL/FLL hybrid or a Kalman filter; decision record with the chosen loop and its
      measured lock time and jitter). 2026-12-11: `oscillator::model`; the loop is
      `gpsdo::discipline`, decision 0058 (proposed): lock at 1147 s, 0.40 ns rms.
- [x] Statistics against PPS for each oscillator: ADEV, MDEV, TDEV and the time interval
      error over sliding windows, exported through `telemetry`, and selection of the best
      oscillator for the current averaging time at any moment. 2026-12-11:
      `stability/windowed.hpp`, `oscillator::pps_statistics`, `reports`, `selector`.
- [ ] NTPv5 (draft-ietf-ntp-ntpv5), alongside NTPv4, with version negotiation.
- [ ] NTS (RFC 8915), client first, then server: NTS-KE over phase 10's TLS with its
      exporter, and AES-SIV-CMAC cookies and authenticators. The `ntp` README promises
      it ("NTS and MACs"); gap review GAP-1.
- [ ] PTP (IEEE 1588-2019 and the gPTP profile, 802.1AS): an ordinary clock (slave
      first) over UDP and over Ethernet (ethertype 0x88F7), with software timestamps on
      QEMU and in the twin. Hardware timestamps behind the timestamp-source HAL come in
      phase 15. This gives the PTP timestamps that 13b's GEM and 15's RP1 items mention a
      consumer (GAP-2).
- [ ] External test evidence (`plan/rules.md`): chrony (already used) and ntpd as peers in
      both roles, an NTS peer, and a survey of the tests of chrony (with its simulator),
      ntpd and ntpd-rs.
- [ ] GNSS receiver protocols: NMEA 0183 sentences (RMC, GGA, ZDA, GSA) and u-blox UBX
      (NAV-PVT, TIM-TP, TIM-TM2, configuration), parsers fuzzed, as time and PPS-numbering
      sources.
- [ ] Simulated twin: oscillators with configurable noise (white and flicker phase and
      frequency, random walk), PPS with jitter and dropouts, network delay asymmetry; tests
      assert lock, holdover and source selection with fixed seeds.
- [ ] Benchmarks: packet processing and timestamp path latency; footprint gates so a
      composition with SNTP only carries none of the disciplining or statistics code.
      - [x] `ntp_sntp_footprint` (no filter, selection, discipline, estimation, linalg
            or interleaved code in an SNTP composition); `ntp_bench` gains the full
            client's per-reply case and `oscillator_bench` its two cases (2026-12-11).
      - [ ] Their first numbers on a quiet machine (recorded as not yet measured: the
            machine was shared when they landed); the timestamp path latency benchmark.
- [x] Carried from phase 8 (Claude, under the 2026-12-09 delegation): `stability` EDF for
      TOT, MTOT, HTOT and Theo, and bias factors for MTOT and HTOT, each checked against
      simulation (the recalled SP 1065 MTOT constants failed that check by up to 12%);
      `gpsdo` EFC calibration interleaved with a running loop instead of pausing it.
      2026-12-11: decision 0057 (EDF from each estimator's exact quadratic form, within
      1.1 to 5.7% of exact; bias factors within 5e-4; 19 mutations killed); decision
      0055 (`efc_dither` in lock: a gain 17.5% low within 0.9% in 5 estimates, no loss
      of lock). Open: TheoBR has no EDF; Theo1 for PM noise past m = 512; a full
      `gate gpsdo`, `gate servo`, `gate estimation` rerun after the last commits.
- [x] Carried from phase 9 (Claude, under the delegation, 2026-12-10): M3T-1's
      remainder (`plan/reviews/2026-12-09-m3-time.md`). During a temperature swing,
      aging is learned as tempco, because `temperature_feedforward`'s regression has
      no aging term. Add the term, or learn tempco only from swings long enough to
      separate the two. Test it with a twin that has both aging and a swing.
      2026-12-11 (decision 0055): aging is its own regressor; the review scenario now
      learns -9.5e-15/K instead of 1.85e-10/K, and aging with a tempco comes out at
      2.47e-15/s and 4.13e-10/K (truth 2.4e-15, 4e-10).
- [x] Carried from phase 8's `ntp-math` review (Claude, under the 2026-12-09
      delegation; `plan/reviews/2026-12-09-ntp-math.md`):
      - NM-17: the discipline's monitor leaves lock about every 2000 s in a room
        swinging +-2 K (5e-10/K OCXO); temperature-driven frequency wander must be in
        the filter's model (or the feed-forward's prediction in its prediction), not a
        fault.
      - `fmath`: a uniform asymptotic expansion (Temme) for the incomplete gamma at
        large a (now NaN past about 1e10, slow near it), Q computed directly for small a
        (5.4e-13 relative), a cancellation-free prefix for |x/a - 1| > 0.5 (5.2e-13),
        and `log` within 1 ulp (now 1.21; NM-4 to NM-6).
      2026-12-11: NM-17 by a temperature-rate term in the discipline's model
      (`tempco_bound`; no lock exits in 12 h at twice the real tempco, decision 0055);
      fmath: Temme for a >= 100 (finite to 1e300), Q direct for small a (3.9e-16), a
      double-double prefix, `log` 0.511 ulp; 10 mutations killed.

Decisions to close: disciplining loop; oscillator selection policy; timestamp sources
(software, driver, NIC hardware) and their HAL interface.

Exit criteria: a simulated host disciplined to a simulated PPS holds the time error and
ADEV bounds its decision record sets; NTPv4 interleaved and NTPv5 interoperate with chrony
(where it supports them) in the namespace lab.
