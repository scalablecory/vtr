# ntp-math: exact clock arithmetic, stability estimators and clock estimation

- Status: merged (82268a9, 2026-12-09); 13 work items still open (partial or not
  started, below)
- Started: 2026-12-08, from c255261
- Worktree: ~/.worktrees/vtr/ntp-math (removed with its branch, 2026-12-09)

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
- [x] Hardware profile: `design/hardware/gpsdo.md`; decision 0032 (proposed).
- [ ] `fmath` (core): freestanding double sqrt, exp, log, lgamma, incomplete gamma,
      chi-squared quantiles. Partial: implemented, accuracy measured against glibc
      (`fmath_test`), gates pass; adversarial review not run.
- [ ] `linalg` (core): fixed-size matrices, UD and Cholesky factorizations, solves.
      Partial: LDL^T, Cholesky, UD, Householder least squares and NNLS implemented and
      tested (`linalg_test`, NNLS against enumeration), gates pass; adversarial review
      not run.
- [ ] `timebase`: Q64.64 TAI time, generic fixed-point and wrap facilities, counter
      extension, affine clock maps, NCO, slewing, leap seconds. Partial: implemented and
      tested (`timebase_test`), gates pass; adversarial review not run. The NTP and PTP
      formats themselves are not here (owner, 2026-12-08: they belong in the `ntp` and
      `ptp` libraries); `fixed.hpp` has what they need (32.32 is `to_binary_fixed<32>`,
      eras are `unwrap`, PTP's ns + 2^-16 ns is `split_decimal(.., 1e9, 16)`).
- [ ] `robust`: exact moments, rolling median and MAD, Hampel, P2 quantiles, CUSUM, NIS.
      Partial: implemented and tested (`robust_test`: brute-force medians and MADs,
      CUSUM run lengths, NIS coverage), gates pass; adversarial review not run.
- [ ] `estimation`: exact and irregular regression, RLS, UD Kalman, clock models and
      q-parameter fit, alpha-beta-gamma. Partial: implemented and tested
      (`estimation_test`: UD against Joseph form, NIS consistency, noise fit from
      simulated AVAR, holdover variance against Monte Carlo), gates pass; adversarial
      review not run.
- [ ] `servo`: PI with anti-windup, slew limit, bumpless transfer, gain schedule,
      feed-forward, sigma-delta dither, EFC gain estimation. Partial: implemented and
      tested (`servo_test`), gates pass; adversarial review not run.
- [ ] `clocksim`: power-law noise oscillators and GNSS PPS for the simulated twin.
      Partial: implemented and tested (`clocksim_test`: AVAR against the model, flicker
      flatness, sawtooth and qErr), gates pass; adversarial review not run.
- [ ] `gpsdo`: qErr correction, PPS capture to phase, steering-corrected phase, mode
      state machine, temperature compensation, ensemble of OCXO and TCXO, holdover
      prediction; closed-loop twin tests. Partial: implemented and tested against the
      simulated twin (`gpsdo_test`: cold start to lock, with and without qErr, two-hour
      holdover and recovery, outliers, a GNSS step, ensemble fault attribution, steering
      ledger), gates pass; gaps: temperature feed-forward and EFC gain learning are in
      `servo` but not wired into the loop; adversarial review not run.
- [ ] `stability` additions: confidence intervals (EDF, chi-squared), three-cornered hat,
      holdover simulation on steering-corrected phase. Partial: lag-1 noise
      identification, SP 1065 EDF for the overlapping AVAR, chi-squared intervals (coverage
      tested), three-cornered hat; the steering-corrected phase comes from
      `gpsdo::steering_ledger`; gaps: EDF for the other estimators, flicker FM misread on
      short records (documented); adversarial review not run.
- [ ] Benchmarks for every library of this branch: deferred (owner, 2026-12-08: another
      session competes for the machine). The benchmark programs exist and run as smoke
      tests; numbers are to be taken on an idle machine.

## Decisions
- 0031 Exact integer stability estimators, wide integers and the `time` area: proposed;
  accepted by the owner after the merge (2026-12-09), with 0032.
  Lists the definitional choices (PDEV windows, Theo1's 0.75, TheoBR's n, TheoH's k,
  uncorrected MTOT and HTOT, DAVAR window convention).

## Changes to shared rules
- New library area `libraries/time/` (`cmake/vtr.cmake`, `tools/check.py`,
  `tools/check-deps/check_deps.py`, `CLAUDE.md`, the `new-library` skill,
  `libraries/README.md`), proposed in decision 0031.
- `tools/check.py`: a build tree copied from another checkout (a git-cow worktree) is
  reconfigured; a gate in a freshly configured tree builds the component before
  listing its tests; `test` and `gate` reconfigure once when a test or component was
  added since the last configure; `lint` builds the linux-clang tree before clang-tidy
  (a never-built target's compile command names a module map that does not exist yet).
- This process (`plan/adhoc/`) and its pointer in `CLAUDE.md`.
- `tools/testing`: `CHECK_EQ` compares inside one function call instead of binding its
  operands to `auto&&` locals, which left references into temporaries
  (`CHECK_EQ(*f(), x)`) dangling; ASan caught it twice on this branch. All 161 linux-gcc
  tests pass with the change.
- `tools/footprint/footprint.py`: the namespaces of the ten new libraries are in its
  table, so a consumer gate (`<name>_footprint`) catches one of them linked into a
  binary that did not select it; without the entries those gates would check nothing.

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
None. The owner delegated the decisions for this session (2026-12-08, "make the best
decisions ... i don't want you to pause to ask me questions in this session"); they are
recorded in decision 0032 and the log.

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
- 2026-12-08: the owner's hardware profile: a standalone GPSDO with integrated GNSS,
  OCXO, TCXO, Ethernet and a microcontroller, serving NTP and PTP with hardware
  timestamps; this session documents the profile and builds its algorithms, not the NTP
  or PTP protocols. Decisions taken under the owner's delegation (decision 0032):
  double precision for estimation and control (exact integers for everything measured
  or counted); a Bierman-Thornton UD Kalman filter; Q64.64 TAI device time; the OCXO as
  system clock with the TCXO as second oscillator (three-cornered hat, warm-up,
  integrity); PTP default profile and 802.1AS as the later protocol targets; ensemble
  from the start; order: numerics, time representation, statistics, estimation,
  control, simulation, the GPSDO itself.
- 2026-12-08: first target parts from the owner: GNSS u-blox NEO-M9N and Quectel LC99T,
  OCXO CTI OSC5A2B02, rest TBD (added to the profile with the values still to confirm);
  consequence: the algorithms must work with and without per-pulse qErr.
- 2026-12-08: `fmath` built. Its first accuracy tests found lgamma off by 4e-15 near
  small arguments (shifted Stirling cancels), the incomplete gamma prefactor losing
  1e-10 relative for a ~ 1e3 (a log x - x - lgamma(a) cancels), and the chi-squared
  quantile diverging for nu > 2500 (a converged point rejected by a strict bracket test)
  and NaN for nu ~ 0.01 (quantiles below the double range); fixed with the zeta series
  about 2, the Stirling-error prefactor, rtsafe-style iteration in log x, and an
  explicit zero below 2^-1073.
- 2026-12-08: `timebase` built. The owner asked that NTP and PTP timestamp formats live
  in the protocol libraries, with only the generic facilities here; the format code was
  replaced by `fixed.hpp` (binary fixed point, decimal split, scaled counts, unwrap) and
  the same cases are tested through it.
- 2026-12-08: `robust` and `estimation` built. The estimation tests caught an inverted
  column scaling in `fit_noise` (harmless in exact arithmetic, fatal to NNLS's rank
  test) and a test-side noise generator that silently produced no process noise for a
  singular Q; both fixed. The Zucca-Tavella AVAR formula and the holdover variance are
  confirmed against simulation.
- 2026-12-08: `servo`, `clocksim` and `gpsdo` built. The closed-loop twin found, in
  order: online EFC gain learning without excitation diverging (removed from the loop;
  gain learning needs code steps); a filter diverged before lock never recovering
  (re-initialize after a run of gross rejections); warm-up ending on a noisy drift
  estimate (now on the frequency estimate's change over 600 s); the CUSUM calling the
  warm-up tail and flicker FM a step (noise model, and reacquire now re-aligns the
  frequency too); a locked oscillator's capture quantization not averaging (a hanging
  bridge on the capture side, up to 2 ns at 240 MHz: a bias allowance in the monitor,
  and the TDC in the profile becomes worth having); counter extension failing after a
  two-hour outage (now extended from the elapsed GNSS seconds). With those, two hours
  of holdover on the simulated OCXO end within about 2 ns.
- 2026-12-08: the owner set this up as an ad-hoc branch outside the roadmap: the phase 7
  and phase 13 edits and the `PLAN.md` status changes were taken back out, and this
  document and the process in `plan/adhoc/README.md` were added.
- 2026-12-09: `tools/ci.sh all`. Under ASan `m1_sim_exhausted` (web-app simulator, not
  touched here) timed out at 900 s on a machine at load 12; alone it passed in 446 s
  (main's last run: 695 s, close to the limit even then). The release check failed all
  ten new libraries (no example, no "Untrusted input:" or "Footprint gate:" line): each
  now has a runnable example and a footprint gate. The timebase example found
  `counter_map::inverse` returning count n - 1 for `apply(n)` (its exact floor ignored
  `apply`'s rounding to 2^-64 s), against its documented contract; the test had
  tolerated it. Fixed, and the test now requires the round trip. Every other stage
  passed.
- 2026-12-09: merged into `main` as 82268a9 (status recorded afterwards, from the color
  session); the worktree and branch were removed. The open items above stay open.
- 2026-12-09: the open items were carried into phase 8 ("Carried from the merged ad-hoc
  branches") by the 2026-12-09 review (`plan/reviews/2026-12-09-s4-s6.md`, P-3); they
  are tracked there, not here.
