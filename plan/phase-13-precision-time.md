# Phase 13: Precision time

Goal: an NTP implementation that serves and disciplines time to the limits of the hardware,
built on the SNTP client and server from phase 7.

Libraries: `ntp` (full), `pps`, `gnss` (NMEA, UBX), `oscillator` (models, disciplining,
statistics). Everything portable runs against simulated oscillators, PPS sources and
receivers with fixed seeds; hardware drivers for PPS capture and timestamping sit behind the
HAL (phase 7) and are verified on real boards in phase 15.

- [ ] A full NTP client: several sources at once, converging as well as chrony or better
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
- [ ] Interleaved mode ("xleave", draft-ietf-ntp-interleaved-modes): transmit timestamps
      taken after the packet left (driver or NIC timestamps) and sent in the next packet,
      client and server.
- [ ] PPS input: capture of pulse edges with their timestamps (RFC 2783 semantics), pulse
      validation, and association with a coarse time source (GNSS or NTP) to number them.
- [ ] Oscillator support: a model per oscillator (frequency offset, drift, temperature where
      measurable) and a disciplining loop against PPS (phase and frequency, for example a
      PLL/FLL hybrid or a Kalman filter; decision record with the chosen loop and its
      measured lock time and jitter).
- [ ] Statistics against PPS for each oscillator: ADEV, MDEV, TDEV and the time interval
      error over sliding windows, exported through `telemetry`, and selection of the best
      oscillator for the current averaging time at any moment.
- [ ] NTPv5 (draft-ietf-ntp-ntpv5), alongside NTPv4, with version negotiation.
- [ ] GNSS receiver protocols: NMEA 0183 sentences (RMC, GGA, ZDA, GSA) and u-blox UBX
      (NAV-PVT, TIM-TP, TIM-TM2, configuration), parsers fuzzed, as time and PPS-numbering
      sources.
- [ ] Simulated twin: oscillators with configurable noise (white and flicker phase and
      frequency, random walk), PPS with jitter and dropouts, network delay asymmetry; tests
      assert lock, holdover and source selection with fixed seeds.
- [ ] Benchmarks: packet processing and timestamp path latency; footprint gates so a
      composition with SNTP only carries none of the disciplining or statistics code.
- [ ] Carried from phase 8 (Claude, under the 2026-12-09 delegation): `stability` EDF for
      TOT, MTOT, HTOT and Theo, and bias factors for MTOT and HTOT, each checked against
      simulation (the recalled SP 1065 MTOT constants failed that check by up to 12%);
      `gpsdo` EFC calibration interleaved with a running loop instead of pausing it.
- [ ] Carried from phase 9 (Claude, under the delegation, 2026-12-10): M3T-1's
      remainder (`plan/reviews/2026-12-09-m3-time.md`). During a temperature swing,
      aging is learned as tempco, because `temperature_feedforward`'s regression has
      no aging term. Add the term, or learn tempco only from swings long enough to
      separate the two. Test it with a twin that has both aging and a swing.
- [ ] Carried from phase 8's `ntp-math` review (Claude, under the 2026-12-09
      delegation; `plan/reviews/2026-12-09-ntp-math.md`):
      - NM-17: the discipline's monitor leaves lock about every 2000 s in a room
        swinging +-2 K (5e-10/K OCXO); temperature-driven frequency wander must be in
        the filter's model (or the feed-forward's prediction in its prediction), not a
        fault.
      - `fmath`: a uniform asymptotic expansion (Temme) for the incomplete gamma at
        large a (now NaN past about 1e10, slow near it), Q computed directly for small a
        (5.4e-13 relative), a cancellation-free prefix for |x/a - 1| > 0.5 (5.2e-13),
        and `log` within 1 ulp (now 1.21; NM-4 to NM-6).

Decisions to close: disciplining loop; oscillator selection policy; timestamp sources
(software, driver, NIC hardware) and their HAL interface.

Exit criteria: a simulated host disciplined to a simulated PPS holds the time error and
ADEV bounds its decision record sets; NTPv4 interleaved and NTPv5 interoperate with chrony
(where it supports them) in the namespace lab.
