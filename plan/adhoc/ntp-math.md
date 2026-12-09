# ntp-math: exact clock arithmetic, stability estimators and clock estimation

- Status: active
- Started: 2026-12-08, from c255261
- Worktree: ~/.worktrees/vtr/ntp-math

## Request
2026-12-08: "Create a new worktree using git-cow. In it and this session, we will build
multi-precision arithmetic and various streaming oscillator algorithms for eventual use
with NTP." Then: streaming ADEV, MDEV, HDEV, TDEV, PDEV, MTIE, TIE rms, GCODEV, DAVAR;
TOTDEV, MTOTDEV, HTOTDEV, TTOTDEV, Theo1, TheoBR, TheoH; a holdover simulation ("if I
lost GNSS signal at time T, what is my estimated error at T+x"); exact-precision integer
arithmetic where possible, with `Int<bits>` and `UInt<bits>` using the platform's best
multi-precision arithmetic. "These will be used to drive and observe NTP, PTP, GNSS,
oscillators, and so on."

Later the same day: review of an outside proposal (`~/Documents/gpsdo-message.md`) for
the algorithms a GPSDO, NTP and PTP device needs; the owner asked which ones we will
build (answer under "Proposed next work").

## Scope
In: `wide` and `stability` (done, below); the clock estimation, control and time-transfer
algorithms under "Proposed next work", once the open questions are answered.

Out: protocol state machines and drivers beyond what the algorithms need to be tested;
hardware.

Roadmap overlap (for the owner to decide at merge; nothing in `PLAN.md` changed):
- Phase 13 "Statistics against PPS": `stability` provides the estimators; the PPS
  capture, telemetry export and oscillator selection remain.
- Phase 13 "Oscillator support" (disciplining loop): the proposed estimation and
  control work would provide it.
- Phase 7 "`ntp`: SNTP client and server": the proposed time representation and
  time-transfer core would be what it builds on.

## Work items
- [ ] `wide` (`libraries/core/wide`): `UInt<Bits>`, `Int<Bits>`. Partial: implemented,
      tested on 64- and 32-bit limbs (`wide_test`, `wide32_test`), gates pass, benchmark
      recorded on a loaded machine; adversarial review not run.
- [ ] `stability` (`libraries/time/stability`): streaming ADEV, HDEV, MDEV, TDEV, PDEV,
      TIE rms, MTIE, GCODEV, DAVAR; batch AVAR, HVAR, TOTVAR, MTOTVAR, TTOTVAR, HTOTVAR,
      Theo1, TheoBR, TheoH; holdover simulation (streaming statistics, one-loss
      trajectory). Partial: every estimator equals an independent exact reference
      (`tests/reference.py`), gates pass; gaps: holdover simulation assumes a free-running
      phase record (no steering correction), no confidence intervals, no bias
      corrections, no telemetry export, adversarial review not run.
- [ ] Rerun both benchmarks on an idle machine and replace the README numbers.

## Decisions
- 0031 Exact integer stability estimators, wide integers and the `time` area: proposed.
  Lists the definitional choices (PDEV windows, Theo1's 0.75, TheoBR's n, TheoH's k,
  uncorrected MTOT and HTOT, DAVAR window convention).

## Changes to shared rules
- New library area `libraries/time/` (`cmake/vtr.cmake`, `tools/check.py`,
  `tools/check-deps/check_deps.py`, `CLAUDE.md`, the `new-library` skill,
  `libraries/README.md`), proposed in decision 0031.
- `tools/check.py`: a build tree copied from another checkout (a git-cow worktree) is
  reconfigured; a gate in a freshly configured tree builds the component before
  listing its tests.
- This process (`plan/adhoc/`) and its pointer in `CLAUDE.md`.

## Proposed next work
From the review of the GPSDO proposal, in order:
1. Time representation: NTP 64-bit with eras, PTP 80-bit plus correction field, counter
   extension and modular differences, exact affine clock transforms (inverse,
   composition, piecewise-continuous corrections), an NCO with 2^-64 s phase, monotonic
   slewing, TAI/GPS/UTC with leap seconds.
2. Estimation: exact streaming regression over irregular sample times (sums about a
   moving origin), recursive least squares (plain and exponentially weighted), weighted
   least squares; a phase/frequency/drift Kalman filter in Bierman-Thornton UD form
   (no square roots), process noise from fitted q1, q2, q3 (non-negative least squares on
   the Hadamard and Allan variances); an alpha-beta-gamma fallback.
3. Control: PI with anti-windup, slew limit, bumpless transfer and gain scheduling;
   PLL/FLL hybrid; feed-forward of estimated frequency and drift; one actuator interface
   (DAC to VCOCXO, NCO, PTP hardware clock).
4. GPSDO specifics: PPS quantization (sawtooth) correction from the receiver's qErr, PPS
   capture with sub-tick interpolation, DAC dithering, online EFC gain estimation,
   cable and receiver delay calibration, temperature feed-forward, the warm-up /
   acquire / lock / holdover / recovery state machine.
5. Integrity: normalized innovation squared, CUSUM, Hampel filter, per-source quarantine
   and recovery that tells noisy, biased and stepped sources apart.
6. Time transfer: the four-timestamp core, minimum-delay filtering, rate ratio,
   cross-timestamp regression; NTP server first, then the RFC 5905 client algorithms;
   PTP ordinary clock and grandmaster (default profile, then 802.1AS), BMCA, servo.
7. Uncertainty and holdover: EDF and chi-squared intervals for the deviations, Kalman
   prediction intervals with coverage checks, and the steering correction for the
   holdover simulation (subtract the integrated control output, so a running GPSDO can
   backtest itself).
8. Ensemble, if the hardware has several oscillators: N-cornered hat, prediction-error
   covariance weighting, AT1-style weights, a composite clock Kalman filter.
Deferred: Welford and Pebay (exact sums make them unnecessary for integer data), UKF,
IMM, SVD, LQR/LQG, Wiener fusion, wavelets, Bayesian change points, spectral analysis
except Goertzel.

## Open questions
1. Floating point: amend 0031 so Kalman state and its factorization are double
   precision (exact integers stay for timestamps, phase, regression sums and the
   deviation accumulators)?
2. PTP profile and hardware: default profile, 802.1AS or a telecom profile (G.8275),
   and which MCU or PHY with a timestamp unit (the RP2350 has no Ethernet MAC)?
3. Ensemble: from the start, or after a single-oscillator GPSDO works?
4. Which of the proposed next items first (the suggestion is 1, 2, then 3, with the
   holdover steering correction)?

## Log
- 2026-12-08: worktree created with git-cow; its copied build tree pointed at the main
  checkout, which `check.py` now handles.
- 2026-12-08: `wide` built. gcov showed random operands never reached Knuth D's add-back
  with 64-bit limbs; a constructed case now does.
- 2026-12-08: `stability` built against an exact Python reference. Installing allantools
  to cross-check was not permitted; SP 1065 was read instead, which corrected TheoBR
  (n = floor(N/6) - 3, not NewTheo1's N/30) and TheoH (k at 20% of the record). An
  ASan run found a test reading a destroyed temporary (fixed). MTOT measured at 0.77 to
  0.80 of MVAR on white FM (the uncorrected estimator; recorded in 0031).
- 2026-12-08: reviewed the outside GPSDO/NTP/PTP algorithm proposal; next work and open
  questions recorded above.
- 2026-12-08: the owner set this up as an ad-hoc branch outside the roadmap: the phase 7
  and phase 13 edits and the `PLAN.md` status changes were taken back out, and this
  document and the process in `plan/adhoc/README.md` were added.
