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

## Evidence
- Bierman, "Factorization Methods for Discrete Sequential Estimation" (1977); Thornton
  and Bierman, "Gram-Schmidt algorithms for covariance propagation" (1975).
- Zucca and Tavella, "The clock model and its relationship with the Allan and related
  variances", IEEE UFFC 52(2), 2005.
- NIST SP 1065 (Riley 2008) for the stability measures and power-law noise.
- u-blox ZED-F9T integration notes (qErr in UBX-TIM-TP); STM32H7 reference manual
  (Ethernet PTP addend and subsecond increment) for the hardware model.
