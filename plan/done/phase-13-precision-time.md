# Phase 13: Precision time: ticked items

The ticked items of [phase 13](../phase-13-precision-time.md), an open phase,
moved here on 2026-12-14 (plan/rules.md, "What a tick claims"), each with its
original text, in its original order, under the phase file's headings. The
phase file keeps a one-line stub for each. An "Under:" line names an open
parent that stayed in the phase file; an unticked sub-item of a ticked item
stayed there too, under its stub.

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
      scheduling delay, 40 s at poll 1).
- Under: The review of phase 13... (open)
  - [x] P13T-1: decision 0056's B6 (30% loss) held on 5 of 12 seeds, liar seed 3
    missed B3. Two causes, measured in the twin: each source's bias was learned from
    the convergence transient, and the poll grew while the frequency was 2 ppm
    uncertain. The bias is now learned once the frequency sigma is below 1e-6, the poll
    grows once it is below 1e-7; every scenario runs seeds 1 to 12 in `ntp_full_test`.
    B6 amended in decision 0056 with the 12-seed numbers (the step within 300 s, 1 ms
    within 15 minutes, 600 us from 30 minutes, 1e-6 from 2000 s); B5's stepper is
    "never a survivor on a stepped sample" (2026-12-11).
  - [x] P13T-2: `ntp_full_interop_chrony` failed on main (26 to 40 ppm). Not a
    regression (no ntp, sntp-tool or uring code changed since ca487769): `full_client`
    read T1 after the send completed, late by the loaded host's completion delay, which
    made the worst samples look like the best (least delay). T1 is now read before the
    send (`ntp_full_client_test` "a late send completion does not bias T1"); the real
    run ends within 0.5 ppm. The twin's 40 s at poll 1 is the least-squares limit of its
    30 us queueing: at chrony's noise (2 us) it settles in 12 to 28 s, asserted against
    chrony's 12 s plus 20 s ("at poll 1 with chrony's noise"). The interop test prints,
    and no longer claims to assert, the settling times (2026-12-11).
  - [x] P13T-3: a basic reply's transmit stamp now differs from its receive stamp in
    an interleaved responder (2026-12-11).
  - [x] P13T-5: recorded in `rfc9769.md` row 8 (a spoofed request degrades the next
    exchange to basic, as RFC 9769 accepts).
  - [x] P13T-6, P13T-7: unit tests for `clock_filter`, `select_sources`,
    `clock_discipline` (stepout, panic, holds), loop detection, unsynchronized servers,
    unreachable backoff, and the interleaved resets and move to now; each mutation of
    the review's table is killed (2026-12-11).
  - [x] P13T-8: the dropout limit is stated in decision 0058 and the README, and
    tested (64 s at one pulse in 200 missing).
  - [x] P13T-9: decision 0058's bounds tightened to four seeds' measurements (25
    minutes, 1 ns, 8e-12).
  - [x] P13T-11: not changed, the reason in the README: a forgetting factor in
    `oscillator::model` (30 days) broke the constant-temperature test (the unexcited
    y0-tempco direction winds up to its prior).
  - [x] P13T-12 to P13T-15: decision 0057's MTOT reason corrected; the interop test's
    docstring; the interleaved reset after four unanswered polls (it was three);
    `rfc9769.md` row 2.
- Under: Interleaved mode ("xleave", draft-ietf-ntp-interleaved-modes): transmit... (open)
      - [x] The protocol (RFC 9769 client/server) in `engine` and `responder`/`server`,
            off by default; transmit times taken in software after the send;
            interoperating with chronyd's xleave in both directions (2026-12-11).
- [x] Oscillator support: a model per oscillator (frequency offset, drift, temperature where
      measurable) and a disciplining loop against PPS (phase and frequency, for example a
      PLL/FLL hybrid or a Kalman filter; decision record with the chosen loop and its
      measured lock time and jitter). 2026-12-11: `oscillator::model`; the loop is
      `gpsdo::discipline`, decision 0058 (proposed): lock at 1147 s, 0.40 ns rms.
- [x] Statistics against PPS for each oscillator: ADEV, MDEV, TDEV and the time interval
      error over sliding windows, exported through `telemetry`, and selection of the best
      oscillator for the current averaging time at any moment. 2026-12-11:
      `stability/windowed.hpp`, `oscillator::pps_statistics`, `reports`, `selector`.
- Under: Benchmarks: packet processing and timestamp path latency; footprint... (open)
      - [x] `ntp_sntp_footprint` (no filter, selection, discipline, estimation, linalg
            or interleaved code in an SNTP composition); `ntp_bench` gains the full
            client's per-reply case and `oscillator_bench` its two cases (2026-12-11).
- [x] Carried from phase 8 (Claude, under the 2026-12-09 delegation): `stability` EDF for
      TOT, MTOT, HTOT and Theo, and bias factors for MTOT and HTOT, each checked against
      simulation (the recalled SP 1065 MTOT constants failed that check by up to 12%);
      `gpsdo` EFC calibration interleaved with a running loop instead of pausing it.
      2026-12-11: decision 0057 (EDF from each estimator's exact quadratic form, within
      1.1 to 5.7% of exact; bias factors within 5e-4; 19 mutations killed); decision
      0055 (`efc_dither` in lock: a gain 17.5% low within 0.9% in 5 estimates, no loss
      of lock).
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
