# Bass dynamics implementation evidence

2026-12-12. Owner-authorized implementation of the
[integration analysis](bass-dynamics.md), under decision
[0064](../../../design/decisions/0064-bass-dynamics-and-wet-frame-stages.md).
Validation is in progress; no new calibrated/preferred voicing is claimed.

## Code and composition

Three experimental portable packages independently expose power/signed smoothing
(`signal-envelope`), bounded dB gain curves (`gain-curve`), and linked fixed-band
dynamics (`audio-dynamics`). `filter-design` prepares a normalized prewarped
bandpass. The dynamic stage retains fixed poles, using fast/body mean-square
estimates, bounded onset relief and separately smoothed attenuation.

`audio-process::basic_cascade<Stage>` composes a selected binary64 frame stage
before the strength mix and output gain; the default `cascade` alias statically
omits stage work/storage. Static scalar evaluation/commit order stays intact.
The explicit Contour adapter borrows a bound dynamics processor. Detailed
group/error context remains on that processor. The example supports all-channel
power linking; the library separately supports explicit arbitrary group maps.

The WAV application selects the dynamic path only for positive dynamics amount
and whole-profile strength. The existing text keys/default contour remain valid.
Fifteen `dynamics_` keys add explicit amounts, band shape, threshold/ratio/knee/
range, envelope/gain timing, onset and floor controls. The parser retains duplicate,
unknown-key, finite-value, bounds and capacity checks. The
[example configuration](../../../examples/contour-wav/bass-dynamics.conf) is a
starting point, not a selected listening preference. Default amount is zero.

## Storage, progress and failure

One input/output frame, no lookahead buffer, caller-owned typed state/scratch.
Per dynamic band: C two-double section states; G group states with three doubles
and one cold membership count; C+G scratch doubles. Shared frame scratch adds C
doubles already present in the cascade. Exact byte/alignment queries and `sizeof`
include target-specific padding; the earlier analysis's three-double group count
excluded this now-explicit cold membership field.

All bind geometry/alias checks precede reset; failed rebind preserves the excited
old binding. Inputs are preflighted before admission; downstream arithmetic may
advance state but publishes no partial frame. Failures are sticky until reset or
rebind. Resets preserve group geometry, clear dynamics/EQ histories and do not
promise a click-free transition. Zero amount is identity without wet arithmetic;
global zero strength skips the entire wet path. Explicit zero input advances
tails; input/output backpressure and exhausted budgets advance no frame/state.

No library allocation, coroutine frame, OS API, global FP-mode change, hidden
normalization, positive attack boost, lookahead, instrument separation or limiter.
Library timing conventions are explicit 1-1/e constants. dB level uses per-channel
mean-square units; a full-scale sine is -3.0103 dBFS in this convention.

## Evidence to complete

| Mechanism | Tests / tool evidence |
| --- | --- |
| Smoother preparation, independent recurrence and extreme boundaries | `envelope_test` |
| Hard/soft knee and bounded gain against independent long-double formulas | `gain_curve_test` |
| Prewarped band and frozen parallel-gain response | `filter_design_test` normalized-bandpass case |
| Steady center attenuation and opposite-polarity group linking | `dynamics_test` sustained-cut case |
| Onset relief, explicit groups, silence/reset | `dynamics_test` onset/group cases |
| Storage, aliases, excited failed rebind, invalid/overflow/sticky faults | `dynamics_test` boundary cases |
| Double intermediates, placement before blend/gain, zero wet bypass, atomic stage faults | `audio_process_test` optional-stage cases |
| Independent full-chain long-double output, partial I/O and tails | `contour_wav_sim` dynamics composition case |
| Selected storage exhaustion / zero-strength no-buffer path | `contour_wav_sim` dynamics resource case |
| C/C++ allocation instrumentation with existing positive controls | `contour_model_test` optional dynamics case |
| Real files, encoding, disabled equivalence, global bypass, invalid configs | `contour_wav_cli` |
| Basic profile excludes dynamics/envelope/gain symbols | `contour_static_no_dynamics` |
| Untrusted config parser | Extended `contour_config_fuzz` seeds and campaign |

Native GCC passes 75 cases, CLI, three corpus replays and the static-no-dynamics
symbol footprint check. Final profiles, independent
review, mutation checks, FMA, runtime artifact probe, gates and quiet benchmark
attempts will be recorded as they complete. Existing hardware-character and
preferred-voicing work remains open; it does not block software verification.
