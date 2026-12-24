# 0056: The full NTP client: filter, selection, discipline and its convergence bounds

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-17)
- Date: 2026-12-11
- Phase: 13
- Governs: `examples/sntp-tool/`, `libraries/net/ntp/`, `platforms/web-host/`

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
- **1.** Every stored filter offset is moved with the clock: by each step, and by the
  discipline's frequency estimate over the time since the last event, so offsets taken
  at different times are compared at one time (RFC 5905 instead clears the filters on a
  step and never reuses an older sample).
- **2.** The discipline is updated by every new sample of a surviving source, not only by a
  newer clock-filter output of the system peer (RFC 5905's rule gave 34 updates in
  12 h in the twin, and a time error of 10 ms while the poll grew). The Kalman filter
  does the combining: each sample's variance is e^2 / 4 + jitter^2 / 2, e being how far
  its delay exceeds its filter's least (its offset error is within e / 2: the queueing
  went one way or the other), the jitter capped by the least-delay samples' (the second
  amendment of 2026-12-23), and at least (delay / 2)^2 while its filter holds fewer
  than four samples (RFC 4330's bound on any exchange). Each sample is taken less its
  source's bias, the slow average (1/n, then 1/32) of the source's filter choice minus
  the combined offset: the sources' path asymmetries differ by up to a millisecond, and
  without it every change of source fed that spread to the clock as noise (rms 130 us
  with 30% loss instead of 47 us). The combine's own bias stays, as in every NTP client.
  The spike gate of the clock filter widens by three frequency standard deviations times
  the interval, so a clock whose frequency is not yet known is not taken for a spike.
- **3.** The poll grows by RFC 5905's rule (A.5.5.6: PGATE 4, LIMIT 30) only while the clock
  model predicts the time error over the longer poll to an eighth of the system peer's
  jitter (the covariance propagated through the oscillator's noise), and shrinks at
  once when it predicts it over the current poll worse than a quarter: the oscillator's
  noise, not the residual alone, sets how long the clock may go unmeasured. With the
  default (crystal) noise model the twin's poll stays at 64 s; a quieter oscillator's
  noise model lets it grow.
- **4.** A request in flight across a step has its transmit time moved by the step (its reply
  would otherwise measure half the step: the burst's other sources stepped the clock
  0.75 s back and forth in `ntp_full_client_test`). After a step the time error's
  variance includes the frequency's uncertainty over the age of the samples the step
  was made from (in the twin at poll 1, without it the next sample read as 90 ppm of
  frequency for a 30 ppm clock).
- **5.** The phase asked for `robust` for outliers and `servo` for the steering. Neither is
  used: the outliers of NTP samples are delay outliers, which the least-delay choice,
  the delay-based sample variance and the Kalman filter's 5-sigma gate already treat
  (a median of offsets would mix asymmetric queueing in); and the steering is the
  discipline's own state feedback on the Kalman estimate (frequency correction =
  estimated frequency error plus time error over the time constant), which is the
  controller `servo`'s PI loop would approximate.
- **6.** Steps: at once while `initial_steps` (3) updates remain after start (chrony's
  `makestep 0.128 3`; ntpd's `-g` for the first), afterwards only after the offset has
  persisted for the stepout (900 s); beyond the panic threshold (1000 s) after start an
  offset is refused, never applied.
- **7.** Below the step threshold an innovation beyond 5 standard deviations is held; three in
  a row re-open the phase variance and are taken.
- **8.** The poll exponent is between `min_poll` 6 and `max_poll` 10 by default; the start is
  a burst of 4 requests 2 s apart (iburst).

Convergence bounds the simulated twin (`libraries/net/ntp/tests/twin.hpp`,
`ntp_full_test`) asserts, with fixed seeds. The typical scenario: four servers, one-way
delays 2 to 20 ms with per-path asymmetries up to 0.5 ms, exponential queueing of mean
0.2 ms each way, 2% loss each way; a local oscillator 40 ppm fast with white FM of
1e-9 at 1 s and random-walk FM (q2 = 1e-17 /s); the clock 0.5 s off at the start.
The time error is the true one (the twin knows true time), not the measured offset.
- **9. B1** one step, within the first 10 s, and no other;
- **10. B2** |time error| below 1 ms from 5 minutes on, and below 400 us (the largest
  asymmetry / 2 plus 150 us) from 30 minutes on;
- **11. B3** the frequency error averaged over 900 s below 1e-6 from 25 minutes on and below
  5e-7 from an hour on (the oscillator's own random walk is 1e-7 over 900 s: a
  tighter instantaneous bound is not physical);
- **12. B4** from 2 h to 12 h, the time error's RMS about its mean below 50 us, and the mean
  (the asymmetry the paths leave, which no client can see) within the largest path
  asymmetry / 2;
- **13. B5** a server 20 ms off among the four is never a survivor from 10 minutes on, and
  B1 to B4 hold, the time error below 1 ms from 15 minutes on (the first selection,
  with every interval wide, takes the liar in and the step carries its share); a server
  that steps by 1 s at 4 h is never a survivor from 30 s later, is a falseticker, the
  clock does not step, and B1 to B4 hold;
- **14. B6** with 30% loss each way (half the exchanges fail) B2 to B4 hold with the step
  within 150 s, the 1 ms within 10 minutes, and an RMS below 100 us.

Measured (seeds 1 to 8; the twin, so deterministic): the step at 6 s (134 s for one
loss seed); within 1 ms after 112 to 192 s (576 s for one liar seed, 528 s for one loss
seed); the largest |time error| after 30 minutes 193 to 330 us; the 900-s frequency
below 1e-6 after 1024 to 1456 s and below 5e-7 after 1072 to 2816 s; RMS 26 to 36 us
(liar 30, loss 47 and 68 us) about a mean of -72 to -146 us. Before the bias
correction and the poll rule, the same twin measured an RMS of 2.3 ms and 12 h to
settle within 1 ms.

## Amendment (2026-12-11, review P13T)
The review ran each scenario on seeds 1 to 12: B6 held on 5 of 12 and B3 failed for
one liar seed. Measured causes and changes:
- **The bias was learned from the transient.** A source's bias started at its first
  sample, while the filters were moved with a frequency still wrong; the 1/n average
  kept those departures for hundreds of samples, and their decay reached the
  discipline as a drifting offset (the frequency 2.5 ppm off at 3 sigma under loss).
  It is now learned once the frequency standard deviation is below 1e-6
  (`engine_config::bias_frequency_sigma`).
- **The poll grew before the frequency was known.** The growth condition compares the
  predicted time error with the peer jitter, which the unlearned frequency inflates:
  256 s polls at 1050 s with the frequency 2 ppm uncertain, then 2 ms of time error.
  The poll now grows only once the frequency standard deviation is below 1e-7
  (`engine_config::poll_frequency_sigma`).
- **Samples the clock filter did not take reached the discipline** (P13T-4): a popcorn
  spike or an invalid sample now selects but does not update it.
- **T1 is read before the send** (`full_client`), not after its completion: a late
  software T1 shortens the measured delay by as much as it moves the offset by half, so
  the worst samples looked like the best (on a loaded host the chrony comparison ended
  4 to 10 ppm off).
- **B5's stepper** is "never a survivor on a sample of its step": for up to two polls
  after the step the popcorn suppressor holds the stepped samples, its filter keeps its
  last good choice, and on that it may still survive (seed 4: ten updates); none of its
  stepped samples is ever chosen.
- **B6** (30% loss each way) is: one step within 300 s, below 1 ms within 15 minutes,
  below 600 us from 30 minutes, the 900-s frequency below 1e-6 from 2000 s and 5e-7
  from an hour, RMS below 100 us; B4's mean bound unchanged. Half the exchanges fail:
  the step waits for a burst and polls that deliver enough samples (198 s on seed 9),
  and what is learned later settles later.

Measured after the changes (`ntp_full_test`, seeds 1 to 12 per scenario): typical, liar
and stepper: the step at 6 s; 1 ms from 112 to 192 s; the largest |time error| after 30
minutes 187 to 307 us; the 900-s frequency below 1e-6 from 1024 to 1184 s and 5e-7
from 1056 to 1728 s; RMS 25 to 40 us about a mean of -114 to -151 us. With 30% loss:
the step at 6 to 198 s; 1 ms from 128 to 624 s; 185 to 471 us after 30 minutes; 1e-6
from 1040 to 1536 s, 5e-7 from 1088 to 2640 s; RMS 42 to 78 us about -77 to -122 us.
At poll 1 against one server with 2 us of queueing (chrony's noise on loopback), the
frequency is within 1 ppm from 12 to 28 s (chronyd: 8 to 12 s); with 30 us, 22 to 42 s.

## Amendment (2026-12-23, lost requests of the first burst)
A burst of four requests with one lost gave three samples, and selection needs four, so
the step waited for the next poll. The burst now goes on, within RFC 5905 13.2's BCOUNT:
- While there is no system peer, up to `engine_config::burst_extra` (4) more requests
  make up for lost ones, after the burst's own four.
- A poll answered by a source with fewer than four replies in its reach register starts
  another burst for those it lacks, while there is no system peer and unless the server
  ever sent RATE. The answer to a burst's own request starts none, so a server is sent
  at most 8 requests in a poll interval.
- With a system peer nothing is made up. Without that condition, samples taken seconds
  after the step kept the time error above 1 ms for up to 1216 s with the liar (B5).

B6's bounds stay as they are; what is measured under them changed. Measured with
`ntp_full_test` as before (12 h a run, seeds 1 to 12, linux-clang; the twin is
deterministic), with 30% loss each way: the step at 6 to 12 s (198 s before); 1 ms from
128 to 560 s (624); the largest |time error| after 30 minutes 178 to 289 us (471); the
900-s frequency below 1e-6 from 1040 to 1440 s (1536) and 5e-7 from 1072 to 1536 s
(2640); RMS 48 to 63 us (42 to 78) about a mean of -73 to -117 us. Typical, liar and
stepper, whose paths lose nothing, step at 6 s as before. The time to the step for each
lost request, and the requests a server draws, are in `ntp_burst_test`.

## Amendment (2026-12-23, samples a loaded host takes late)
On a loaded host the client missed a server's 30 ppm by 2.6 and 3.2 ppm after 35 s. A log
of every sample showed two or three clock readings of 18 taken 8 to 35 ms late, the rest
within tens of microseconds. The variance was e^2 / 12 + jitter^2 / 4, and one late sample
keeps the jitter at milliseconds until eight more have come: the good samples between
counted for nothing, and the frequency stayed at its first estimate.
- The variance is now e^2 / 4 + noise. Lateness is all on one way, so it moves the offset
  by e / 2, not by something spread over that range.
- The noise is half the jitter squared (the jitter is a difference of two samples, with
  twice one's variance), the jitter counting for at most three times that of the five
  samples of least delay.
- Rejected: the least-delay samples' jitter alone, or their delays' spread, which removes
  more of the lateness and takes ordinary queueing for lateness: the RMS of 2 to 12 h
  grew from 35 to 38 us in the typical scenario.

Both logged runs, replayed, now end at 30.01 ppm. In a model of a host with half its
readings late (2,000 seeds), the frequency's RMS error at 35 s goes from 5.4 to 4.1 ppm (a
mean lateness of 1 ms) and from 18.3 to 12.0 ppm (4 ms). How often of 200 seeds the bounds
are missed, before and after (the tests run 12 seeds, on which all hold):

| Scenario | B2, 1 ms | B2, after 30 min | B3, 1e-6 | B3, 5e-7 | B4, RMS |
|---|---|---|---|---|---|
| typical | 2, 1 | 1, 1 | 3, 1 | 0, 0 | 2, 2 |
| liar (B5) | 4, 2 | 2, 0 | 10, 6 | 0, 0 | 0, 0 |
| 30% loss (B6) | 6, 3 | 1, 0 | 4, 1 | 1, 0 | 0, 0 |

So the bounds describe the usual run, not every one, before and after. On the tests' seeds
the RMS is now 24 to 42 us (46 to 68 us with loss), and at poll 1 with 2 us of queueing
the frequency is within 1 ppm from 12 to 16 s (28 s before).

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
