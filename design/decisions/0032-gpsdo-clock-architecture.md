# 0032: GPSDO clock architecture: hardware profile, numerics and estimator forms

- Status: accepted (by the owner, 2026-12-09; decided on the branch under the owner's
  delegation, 2026-12-08: "make
  the best decisions ... represent my desire for quality")
- Date: 2026-12-08
- Phase: none; ad-hoc branch `ntp-math` (`plan/adhoc/ntp-math.md`). Overlaps phase 13
  (PPS, oscillator support, simulated twin) and phase 15 (hardware).
- Governs: `libraries/core/fmath/`, `libraries/core/linalg/`, `libraries/net/ntp/`,
  `libraries/time/clocksim/`, `libraries/time/estimation/`, `libraries/time/gpsdo/`,
  `libraries/time/oscillator/`, `libraries/time/robust/`, `libraries/time/servo/`,
  `libraries/time/timebase/`

## Context
The owner's target is a standalone GPSDO with an integrated GNSS timing receiver, an
OCXO, a TCXO, Ethernet and a microcontroller, serving NTP and PTP with hardware
timestamps. This branch documents that hardware profile and builds the algorithms it
needs, without the NTP or PTP protocols themselves. Decision 0031 chose exact integer
arithmetic for the stability estimators; state estimation (Kalman filters, recursive
least squares) and control need a numeric policy too, and the algorithms need a fixed
time representation and clock model.

## Alternatives
Numerics for estimation and control:
- **Exact rationals.** Kalman covariance recursions grow numerators and denominators
  without bound; not feasible.
- **Fixed-point** (Q formats). Feasible for a hand-tuned 2-state filter, but every
  covariance and gain needs its own scaling analysis, and dynamic range (covariances
  span 1e-30 to 1e-6 in s^2) defeats 64-bit fixed point.
- **Double precision (chosen)** for estimator state, covariances, gains and servo
  internals, in factorized forms that keep covariances positive definite. Exact integers
  remain for everything measured or counted: timestamps, phase differences, counter
  values, DAC codes, regression sums, stability accumulators.

Kalman filter form:
- Conventional covariance update: loses symmetry and positive definiteness with
  1e-24-scale clock variances.
- Joseph form: robust but costs more and still forms P explicitly.
- Square-root (Cholesky) filter: robust, needs square roots.
- **Bierman-Thornton UD filter (chosen)**: P = U D U^T, measurement update by Bierman's
  scalar algorithm, time update by Thornton's modified weighted Gram-Schmidt. As robust
  as the square-root filter, no square roots, the long-standing form for GNSS clock
  estimation.

## Decision
1. **Hardware profile**: `design/hardware/gpsdo.md`. The OCXO is the system clock (MCU,
   timers and PTP hardware clock derive from it); the TCXO free-runs on its own timer;
   the GNSS PPS is captured in both domains and corrected by the receiver's qErr; the
   EFC is a 20-bit-class DAC; an MCU of the Cortex-M7 class with a double-precision FPU
   and an IEEE 1588 MAC. Both analog (EFC) and digital (NCO) disciplining are modelled.
2. **Time representation**: device time is TAI as signed Q64.64 seconds (`Int<128>`,
   2^-64 s resolution, +/- 2.9e11 years), epoch 1970-01-01 TAI (the PTP epoch).
   Protocol formats (NTP 64-bit with eras, PTP 48+32 with the 2^-16 ns correction
   field) and timescales (UTC with leap seconds, GPS) convert at the edges, exactly.
   Rates between clock domains are exact fixed-point (Q0.64 fractional deviation) or
   rational.
3. **Numerics**: double precision for estimation and control, exact integers elsewhere
   (above). Freestanding code gets no libm, so `fmath` provides double `sqrt` (correctly
   rounded, from an exact integer square root, or at run time by the target's instruction,
   which gives the same bits), `exp`, `log`, `lgamma`, the regularized incomplete gamma
   function and chi-squared quantiles, each tested against the host libm.
4. **Estimators**: a generic UD Kalman filter over a fixed-size state; clock models with
   phase, frequency and drift (2- and 3-state) and process noise from the power-law
   coefficients q1 (white FM), q2 (random-walk FM), q3 (random-run FM) per Zucca and
   Tavella (2005), fitted from measured Hadamard and Allan variances by non-negative
   least squares. Recursive least squares (exponentially weighted) and exact windowed
   regression for frequency estimation and calibration.
5. **Control**: a PI servo with anti-windup, slew limiting, bumpless transfer and gain
   scheduling, fed forward with the estimator's frequency and drift and a temperature
   model; actuators behind one interface (EFC DAC with sigma-delta dither, NCO addend).
6. **Ensemble**: the GNSS PPS, OCXO and TCXO form a three-cornered hat, which separates
   the three noise levels from the three pairwise phase records; an ensemble filter
   estimates OCXO and TCXO states jointly against GNSS, and the TCXO serves warm-up and
   integrity cross-checks.
7. **Integrity**: normalized innovation squared against chi-squared bounds, two-sided
   CUSUM on innovations, a Hampel filter on raw measurements, and a source state machine
   (healthy, suspect, quarantined, recovering) that distinguishes outliers, steps and
   slow bias.
8. **PTP and NTP**: not implemented here. When they are, the PTP default profile
   (IEEE 1588-2019 delay request-response over UDP/IPv4) and IEEE 802.1AS are the
   targets; the GPSDO provides the PHC and its quality to them.

## Consequences
- Double precision costs little on the target (FPU) and needs software emulation on an
  MCU without one; at 1 Hz that is negligible. Results are no longer bit-identical across
  compilers that contract floating-point expressions differently; tests use tolerances
  for double results and exact comparison for integer ones.
- `fmath` is a new numerical surface to keep correct; its tests compare with the host
  libm over wide random ranges.
- The time representation is 16 bytes per timestamp; compact protocol formats are only
  at the edges.
- Revisit if the target MCU lacks a double-precision FPU and the estimator rate rises
  above a few hundred Hz.

## Amendment (auto-accepted, 2026-12-24): how often a good source may be refused

Decided by Claude and implemented before the owner could review it.

Item 7's CUSUM had a threshold (`monitor_config::cusum_h`) of 8, in standard deviations.
On independent errors that is a false alarm in 9.6e3 samples (Siegmund's approximation of
the run length; measured 9.3e3): a good receiver was quarantined five times a day, and two
receivers of which one drifts by 0.1 ns/s followed it by 0.1 to 5.7 us in a day (with 15,
by less than 0.5 ns).

1. **The rate.** The default refuses one receiver by mistake at most once in 100 days, at
   one sample a second, its errors independent and as large as the filter was told. The
   reason: each refusal is a minute of holdover and a line in a log that somebody has to
   judge. A clock with four receivers then has at most one in 25 days, few enough to look
   at each, and there is room for a noise that is told a little too small (below).
2. **The threshold** that gives it is 15: 1.05e7 samples or 121 days by the
   approximation, where 14 gives 45. The firmware's own 15 had been chosen for the same
   rate; it now uses the default, so there is one constant.
3. **Errors that last** break the rate at any threshold; the remedy is `bias_allowance`,
   three times their standard deviation. Its default stays 0: the library cannot know
   them.

Measured with a simulated receiver of 2 ns white noise (told 2.1) and a quartz of q1
1e-24 and q2 1e-29. 15 was chosen on seeds 1 to 15; the table's figures come from other
seeds, in brackets the worst try:

| | threshold 8 | threshold 15 |
|---|---|---|
| A good receiver refused | 5 times a day (40 days) | 31 times in 5996 days, once in 193 |
| Drift of 1 ns/s refused after (301 tries) | 8 s (14) | 13 s (17) |
| Drift of 0.1 ns/s | 27 s (40) | 35 s (47) |
| Drift of 0.01 ns/s | 148 s (9622) | 189 s (267) |
| Output moved until then, at 0.01 ns/s | 0.02 ns (101) | 0.03 ns (0.19) |
| Jump of 2 ns | 17 s (1176) | 33 s (103) |
| Jump of 5 ns | 5 s (11) | 9 s (17) |
| Jump of 20 ns | 4 s (4) | 4 s (4) |
| One of four drifts by 0.01, 0.1, 1 ns/s, refused after (41 tries) | 138, 27, 8 s | 166, 35, 13 s |

At the faster drifts and the jumps the output moved less than 0.1 ns before the refusal
with 15 (up to 4 ns with 8). The long tails of 8 are false alarms: the monitor takes back
the source at the line it has settled on, which by then is the drift's.

What is lost: with one receiver, a drift of 2 ps/s was refused at some time in 94 of 101
tries of six hours with 8, and in 11 with 15. The output followed it by up to 44 ns
either way. At 3 ps/s 15 still refuses it in 92 of 101.

The noise told too small, on seeds 1 to 6 and 300 days: by 10%, one refusal in 37 days
(with 8, 22 a day); by 20%, one in 1.7 days.

An error that lasts, added to the 2 ns and told to the filter, refusals a day of 200 days
on seeds 500 to 503 (1 ns over 100 s means a standard deviation of 1 ns and a time
constant of 100 s):

| | 8 | 15 | 30 | 15, allowing twice it | 15, three times |
|---|---|---|---|---|---|
| 0.5 ns over 10 s | 45 | 1.0 | 0 | 0 | 0 |
| 0.5 ns over 100 s | 54 | 12 | 1.1 | 0.08 | 0 |
| 0.5 ns over 1000 s | 18 | 1.6 | 0.1 | 0 | 0 |
| 1 ns over 10 s | 208 | 45 | 1.4 | 0.003 | 0 |
| 1 ns over 100 s | 129 | 74 | 39 | 0.8 | 0.007 |
| 1 ns over 1000 s | 36 | 19 | 10 | 0.02 | 0 |

(The two last columns: 300 days on seeds 700 to 705.) What an allowance hides: with 3 ns,
a jump of 5 ns is refused after 43 s (86), one of 2 ns never, and a drift of 0.01 ns/s in
13 of 101 tries of five hours; with 6 ns, a jump of 5 ns never and one of 10 ns after 6 s.

Alternatives: a higher threshold instead of an allowance (30 still refuses 39 times a day
at 1 ns over 100 s, and finds a small shift at half the speed); a default allowance (it
would hide small faults from users whose errors are independent); estimating the
correlation in the loop, which is phase 12m's wish and would make the allowance
unnecessary to know.

## Evidence
- Siegmund, "Sequential Analysis" (1985), for the CUSUM's run length: with k = 0.5 and
  b = h + 1.166, two-sided, e^b - b - 1 samples.
- Bierman, "Factorization Methods for Discrete Sequential Estimation" (1977); Thornton
  and Bierman, "Gram-Schmidt algorithms for covariance propagation" (1975).
- Zucca and Tavella, "The clock model and its relationship with the Allan and related
  variances", IEEE UFFC 52(2), 2005.
- NIST SP 1065 (Riley 2008) for the stability measures and power-law noise.
- u-blox ZED-F9T integration notes (qErr in UBX-TIM-TP); STM32H7 reference manual
  (Ethernet PTP addend and subsecond increment) for the hardware model.
