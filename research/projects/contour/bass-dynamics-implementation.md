# Bass dynamics implementation evidence

2026-12-12. Owner-authorized implementation of the
[integration analysis](bass-dynamics.md), under decision
[0085](../../../design/decisions/0085-bass-dynamics-and-wet-frame-stages.md).
Software validation is complete below; first quiet timing baselines remain
pending. No calibrated/preferred voicing is claimed.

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

## Verification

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
| Selected storage exhaustion, cross-stage alias rejection / zero-strength no-buffer path | `contour_wav_sim` dynamics resource case |
| Moving windows, output backpressure and zero budgets preserve exact samples and all histories | `contour_model_test` optional dynamics moving-windows case |
| C/C++ allocation instrumentation with existing positive controls | `contour_model_test` optional dynamics case |
| Real files, encoding, disabled equivalence, global bypass, invalid configs | `contour_wav_cli` |
| Basic profile excludes dynamics/envelope/gain symbols | `contour_static_no_dynamics` |
| Untrusted config parser | Extended `contour_config_fuzz` seeds and campaign |

GCC, optimized Clang and ASan each pass 76 native cases, the independent real-file
CLI, three corpus replays (38 sample, 41 WAV, 40 config inputs) and the
static-no-dynamics symbol footprint check. Counts: envelope 3, gain curve 3,
dynamics 6, sample conversion 5, WAV 6, filter design 4, audio process 7, Contour 3,
WAV simulation 9, cross-component model/allocation/streaming 30.

All six component gates pass: signal-envelope, gain-curve, audio-dynamics,
filter-design, audio-process and Contour. Each includes three hosted profiles,
four freestanding links, dependencies, release packaging and standalone build/tests.
Actual dynamic processing also passes the freestanding runtime link probe on
x86-64, AArch64, Cortex-M and RV32 QEMU profiles. The production C++ addition
passes format and 32-TU tidy; the late-channel regression passes its selected
1-TU tidy. Final simulation/model additions pass formatting and all three host
profiles (the repository's tidy selection covers library/HAL TUs).

Explicit x86-64-v3/FMA contraction passes 37 cases: the seven component/simulation
probes (35 cases) and both selected cross-component dynamics cases. The config
parser's ASan/UBSan fuzz campaign completes 6,421,663 executions in 60 seconds,
172 edges / 580 features, with no finding. The corpus was not merged. The scoped
riff-wave compliance check passes.

The [independent review](../../../plan/reviews/2026-12-12-bass-dynamics.md) found
no confirmed production defect. BD-R1 documentation drift is corrected; BD-R2
now exercises failure on channel one after channel zero succeeds. A read-only
follow-up accepts both fixes and the cross-stage alias/moving-window tests.
All 22 compile-valid retained mutations are killed, including BD-R2 early sample
publication, cross-stage scratch aliasing, mean-power/group routing, onset relief,
cut sign, continuous amount, binary64 intermediates, global bypass, parser units,
sticky faults and a forced C allocation. The first batch killed 21/22 with one
invalid unused-parameter mutant; that invalid compile proves nothing. The corrected
group-routing mutant retains a reference to its channel parameter and is killed
in a separate 1/1 retry. No mutant survived. Originals are restored byte-for-byte,
no saved mutation files remain, and the restored-source GCC suite again passes
all 76 native cases, CLI, footprint and three replays.

Reproduction commands use the repository wrappers:

```
python3 tools/check.py gate audio-dynamics
python3 tools/check.py test -p linux-asan contour_wav_sim,contour_model_test,contour_wav_cli
python3 tools/check.py test -p qemu-riscv32 freestanding_link_probe_qemu
python3 tools/mutate.py --spec examples/contour-wav/dynamics-mutations.json
python3 tools/probe.py research/projects/contour/bass_dynamics_measure.cpp
```

Build named native/app targets before test discovery in a fresh preset, as
documented in the tools guidance. Local logs: `build/bass-gates.log`,
`bass-final-integrations.log`, `bass-qemu-runtime.log`, `bass-fma.log`,
`bass-final-fma.log`, `bass-final-fma-sim.log`, `bass-config-fuzz.log`,
`bass-artifacts-final.log`, `bass-mutations.log`, `bass-mutations-retry.log`,
`bass-restored-gcc.log`. Logs are generated, not checked in.

## Measured modulation artifacts

The retained [real-processor probe](bass_dynamics_measure.cpp) runs the actual
dynamic node with float32-quantized inputs and amount 1, otherwise default
controls. It measures the final half-second of three-second signals, without
resets or parameter changes during a signal. Single tones: 40/120 Hz at peak
amplitudes 0.2/0.5. Two-tone: 40+70 Hz at 0.2 each. Ratios are linear amplitude
ratios, not percentages; the harmonic metric includes only harmonics 2–5.

| Rate | Largest gain ripple, dB | Largest harmonic ratio | Selected two-tone IMD ratio | DC / fundamental RMS |
| --- | --- | --- | --- | --- |
| 10 kHz | 0.002764 | 2.2037345e-5 | 2.45562871e-4 | 2.82150194e-6 |
| 48 kHz | 0.002763 | 2.19193615e-5 | 2.45326429e-4 | 2.85283810e-6 |
| 192 kHz | 0.002763 | 2.18958253e-5 | 2.45267988e-4 | 2.85811587e-6 |

IMD includes only 10/100/150/180 Hz markers relative to combined fundamental RMS.
The maximum reported harmonic ratio is about 0.002204%; selected IMD about
0.02456%. Sample peaks are printed by the probe; these are not true-peak bounds.
These measurements characterize deterministic modulation products, not desired
analog character. They establish neither perceptual acceptance nor universal
alias/ringing/noise limits across controls, material or rates. No hiss/random
noise is injected. The frozen-gain bound is not a time-varying peak guarantee.
Broader sweeps, comparative listening, hardware-character identification and
preferred voicing remain open. The present stage provides causal sustain
reduction/onset relief, not guaranteed preservation of an attack arriving while
the gain is already reduced.

## Remaining performance gate

After all worktree-owned compiler/test/mutation jobs exited, guarded first baseline
attempts for all three new benchmarks refused at load 15.03 (limit 1.00), exit 75.
The guard observed external compiler/build jobs; their working directories were
verified to be other worktrees. No measurement ran and no process was interrupted.
Host: Intel Core i7-4810MQ at 2.80 GHz, x86-64 Linux 7.0.0-44, glibc 2.39.
Log: `build/bass-quiet-final.log`. Reproduction:

```
python3 tools/perf/lock.py run --wait 0 -- build/linux-clang/vtr/audio-dynamics/dynamics_bench --cpu 0
```

The new-library skill requires "Take numbers only on a quiet machine".
Performance baselines remain an explicit release-check gap; the owning work item
is partial until those are recorded. This does not change the functional results
above or establish a real-time CPU budget.
