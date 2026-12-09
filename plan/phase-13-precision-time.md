# Phase 13: Precision time

Goal: an NTP implementation that serves and disciplines time to the limits of the hardware,
built on the SNTP client and server from phase 7.

Libraries: `ntp` (full), `pps`, `gnss` (NMEA, UBX), `oscillator` (models, disciplining,
statistics). Everything portable runs against simulated oscillators, PPS sources and
receivers with fixed seeds; hardware drivers for PPS capture and timestamping sit behind the
HAL (phase 7) and are verified on real boards in phase 15.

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
      oscillator for the current averaging time at any moment. The estimators exist in
      `stability` (phase 7, decision 0031); this item is their use against PPS, the
      telemetry export and the selection.
- [ ] NTPv5 (draft-ietf-ntp-ntpv5), alongside NTPv4, with version negotiation.
- [ ] GNSS receiver protocols: NMEA 0183 sentences (RMC, GGA, ZDA, GSA) and u-blox UBX
      (NAV-PVT, TIM-TP, TIM-TM2, configuration), parsers fuzzed, as time and PPS-numbering
      sources.
- [ ] Simulated twin: oscillators with configurable noise (white and flicker phase and
      frequency, random walk), PPS with jitter and dropouts, network delay asymmetry; tests
      assert lock, holdover and source selection with fixed seeds.
- [ ] Benchmarks: packet processing and timestamp path latency; footprint gates so a
      composition with SNTP only carries none of the disciplining or statistics code.

Decisions to close: disciplining loop; oscillator selection policy; timestamp sources
(software, driver, NIC hardware) and their HAL interface.

Exit criteria: a simulated host disciplined to a simulated PPS holds the time error and
ADEV bounds its decision record sets; NTPv4 interleaved and NTPv5 interoperate with chrony
(where it supports them) in the namespace lab.
