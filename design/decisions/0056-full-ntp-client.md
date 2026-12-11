# 0056: The full NTP client: filter, selection, discipline and its convergence bounds

- Status: proposed
- Date: 2026-12-11
- Phase: 13

## Context
Phase 13 asks for an NTP client that uses several sources at once and converges "as well
as chrony or better" (review 2026-12-09, C-NTP1 to C-NTP4). Phase 7's `ntp::client` is
SNTP: one server, one request in flight, no clock. RFC 5905 defines the reference
algorithms (clock filter, intersection, cluster, combine, the hybrid PLL/FLL discipline);
chrony replaces the filter and the loop with regressions over each source's samples and
is the usual benchmark of convergence. The phase also asks for the discipline to use the
`estimation` Kalman filter and to steer through the NCO model of `timebase`, and for a
simulated twin whose bounds a decision record sets.

## Alternatives
1. **RFC 5905's algorithms throughout**, hybrid PLL/FLL included. Interoperable by
   construction and well understood, but the PLL/FLL converges slowly (its time constant
   is tied to the poll interval; ntpd takes tens of minutes to hours to settle a
   frequency error of tens of ppm) and needs a frequency file to start well.
2. **chrony's design**: per-source weighted regressions with a runs test choosing the
   window, the combined frequency and offset steering the clock directly. Fast and
   accurate; more state per source (up to 64 samples) and a less standard selection.
3. **RFC 5905's filter, selection, clustering and combining, with a Kalman discipline**
   (chosen). The selection algorithms are the standard ones (falsetickers are judged
   as every NTP implementation judges them), and the discipline is a two-state Kalman
   filter of the local clock (time and frequency error) with the oscillator's noise as
   process noise and the system jitter as measurement noise, steered by state feedback
   through the frequency correction alone. The Kalman filter estimates the frequency
   from the first few updates as a regression would (it is the recursive form of the
   same least squares with a random-walk prior), so it starts as quickly as chrony's
   regression without a frequency file; the steering keeps the clock monotonic.

Pay-for-use: the full client is separate headers (`filter.hpp`, `select.hpp`,
`discipline.hpp`, `engine.hpp`, `full_client.hpp`); an SNTP-only composition includes
`client.hpp` and carries none of it (`ntp_footprint`). The library gains header-only
dependencies on `fmath`, `linalg` and `estimation`.

## Decision
Alternative 3, with these departures from RFC 5905's reference code, each in the header
that makes it:
- Every stored filter offset is moved with the clock: by each step, and by the
  discipline's frequency estimate over the time since the last event, so offsets taken
  at different times are compared at one time (RFC 5905 instead clears the filters on a
  step and never reuses an older sample).
- The discipline is updated by every new sample of a surviving source, not only by a
  newer clock-filter output of the system peer (RFC 5905's rule gave 34 updates in
  12 h in the twin, and a time error of 10 ms while the poll grew). The Kalman filter
  does the combining: each sample's variance is e^2 / 12 + jitter^2 / 4, e being how far
  its delay exceeds its filter's least (its offset error is within e / 2: the queueing
  went one way or the other), and at least (delay / 2)^2 while its filter holds fewer
  than four samples (RFC 4330's bound on any exchange). Each sample is taken less its
  source's bias, the slow average (1/n, then 1/32) of the source's filter choice minus
  the combined offset: the sources' path asymmetries differ by up to a millisecond, and
  without it every change of source fed that spread to the clock as noise (rms 130 us
  with 30% loss instead of 47 us). The combine's own bias stays, as in every NTP client.
  The spike gate of the clock filter widens by three frequency standard deviations times
  the interval, so a clock whose frequency is not yet known is not taken for a spike.
- The poll grows by RFC 5905's rule (A.5.5.6: PGATE 4, LIMIT 30) only while the clock
  model predicts the time error over the longer poll to an eighth of the system peer's
  jitter (the covariance propagated through the oscillator's noise), and shrinks at
  once when it predicts it over the current poll worse than a quarter: the oscillator's
  noise, not the residual alone, sets how long the clock may go unmeasured. With the
  default (crystal) noise model the twin's poll stays at 64 s; a quieter oscillator's
  noise model lets it grow.
- A request in flight across a step has its transmit time moved by the step (its reply
  would otherwise measure half the step: the burst's other sources stepped the clock
  0.75 s back and forth in `ntp_full_client_test`). After a step the time error's
  variance includes the frequency's uncertainty over the age of the samples the step
  was made from (in the twin at poll 1, without it the next sample read as 90 ppm of
  frequency for a 30 ppm clock).
- The phase asked for `robust` for outliers and `servo` for the steering. Neither is
  used: the outliers of NTP samples are delay outliers, which the least-delay choice,
  the delay-based sample variance and the Kalman filter's 5-sigma gate already treat
  (a median of offsets would mix asymmetric queueing in); and the steering is the
  discipline's own state feedback on the Kalman estimate (frequency correction =
  estimated frequency error plus time error over the time constant), which is the
  controller `servo`'s PI loop would approximate.
- Steps: at once while `initial_steps` (3) updates remain after start (chrony's
  `makestep 0.128 3`; ntpd's `-g` for the first), afterwards only after the offset has
  persisted for the stepout (900 s); beyond the panic threshold (1000 s) after start an
  offset is refused, never applied.
- Below the step threshold an innovation beyond 5 standard deviations is held; three in
  a row re-open the phase variance and are taken.
- The poll exponent is between `min_poll` 6 and `max_poll` 10 by default; the start is
  a burst of 4 requests 2 s apart (iburst).

Convergence bounds the simulated twin (`libraries/net/ntp/tests/twin.hpp`,
`ntp_full_test`) asserts, with fixed seeds. The typical scenario: four servers, one-way
delays 2 to 20 ms with per-path asymmetries up to 0.5 ms, exponential queueing of mean
0.2 ms each way, 2% loss each way; a local oscillator 40 ppm fast with white FM of
1e-9 at 1 s and random-walk FM (q2 = 1e-17 /s); the clock 0.5 s off at the start.
The time error is the true one (the twin knows true time), not the measured offset.
- **B1** one step, within the first 10 s, and no other;
- **B2** |time error| below 1 ms from 5 minutes on, and below 400 us (the largest
  asymmetry / 2 plus 150 us) from 30 minutes on;
- **B3** the frequency error averaged over 900 s below 1e-6 from 25 minutes on and below
  5e-7 from an hour on (the oscillator's own random walk is 1e-7 over 900 s: a
  tighter instantaneous bound is not physical);
- **B4** from 2 h to 12 h, the time error's RMS about its mean below 50 us, and the mean
  (the asymmetry the paths leave, which no client can see) within the largest path
  asymmetry / 2;
- **B5** a server 20 ms off among the four is never a survivor from 10 minutes on, and
  B1 to B4 hold, the time error below 1 ms from 15 minutes on (the first selection,
  with every interval wide, takes the liar in and the step carries its share); a server
  that steps by 1 s at 4 h is never a survivor from 30 s later, is a falseticker, the
  clock does not step, and B1 to B4 hold;
- **B6** with 30% loss each way (half the exchanges fail) B2 to B4 hold with the step
  within 150 s, the 1 ms within 10 minutes, and an RMS below 100 us.

Measured (seeds 1 to 8; the twin, so deterministic): the step at 6 s (134 s for one
loss seed); within 1 ms after 112 to 192 s (576 s for one liar seed, 528 s for one loss
seed); the largest |time error| after 30 minutes 193 to 330 us; the 900-s frequency
below 1e-6 after 1024 to 1456 s and below 5e-7 after 1072 to 2816 s; RMS 26 to 36 us
(liar 30, loss 47 and 68 us) about a mean of -72 to -146 us. Before the bias
correction and the poll rule, the same twin measured an RMS of 2.3 ms and 12 h to
settle within 1 ms.

## Consequences
- The discipline's noise model (`discipline_config::noise`) must cover the oscillator:
  too small a q2 and a temperature swing reads as spikes (the 5-sigma gate), too large
  and the time error is noisier. The defaults suit an uncompensated crystal; a TCXO or
  OCXO should get its own (from `estimation::fit_noise` on measured stabilities).
- The delay asymmetry of the paths is not observable from the protocol and remains as a
  bias, as in every NTP implementation.
- Revisit if the twin or the chrony comparison in the namespace lab shows chrony's
  regression filter ahead.

## Evidence
`ntp_full_test` (the twin) measures each bound; the numbers are in
`libraries/net/ntp/README.md` ("Verification").
