# Contour API-reviewed follow-through

2026-12-12. Owner-authorized behavior and organization changes after the
[self-review](../../../plan/adhoc/smartvektor-patents-self-review.md). Baseline
`61e30f20`. Work stays in the git-cow worktree on `research/smartvektor-patents`.
This document records the new implementation separately from the previous
[bass dynamics evidence](bass-dynamics-implementation.md), whose measurements
and counts describe the earlier revision.

## Review before implementation

The [component contract](../../../plan/adhoc/smartvektor-patents-api-review.md)
defines object roles, borrows, reset/update semantics, a concrete two-stage
caller and failure transport. The independent
[API review](../../../plan/reviews/2026-12-12-contour-api.md) was committed in
`debdc18e` before runtime edits. Its API-R1 through API-R4 exposed finite-ramp/
bypass ordering, borrowed-node lifecycle, typed bind errors/detail validity and
access-aware cross-stage aliasing. Written resolutions preceded implementation.

The two-stage example (`contour/examples/chain.cpp` then; today's is
[contour_two.cpp](../../../libraries/media/contour/examples/contour_two.cpp)) compiled and
ran early using `tools/probe.py`, before migrating the WAV caller. It queries storage,
supplies two disjoint named workspaces, binds both bands and the cascade, updates a live
target, advances windows using frame counts, and coordinates reset/unbind. All
setup/process results are checked.

The [source review](../../../plan/reviews/2026-12-12-contour-api-code.md) found
CR-R1: process-time stage-owned alias rejection lost detail. The report was
committed in `07568de6` before the fix. A retained test built against the unfixed
branch failed exactly on missing `stage_detail` (one case, one failure; local
`build/contour-api-cr-r1-before.log`). The implementation now captures cause/index
before the sticky failure. Final evidence is recorded below.

Further caller inspection found CR-R2: adding an empty base preserved layout
but broke the original positional progress aggregate initializer. The independent
report was committed before fixes in `03e4f4cb`. The retained
[compatibility probe](progress_compatibility.cpp) failed to compile on that form,
then compiled/ran after `8f2fafbd` restored four direct fields for the no-detail
specialization. Native audio-process tests now compile positional/designated
initializers and assert unchanged default cascade size/alignment. Typed selected
progress remains separate. Both findings have independent follow-up dispositions.

## Code boundaries and costs

- Core supplies a shared non-dereferencing byte-overlap helper. Media packages
  declare the core dependency; no new all-purpose runtime service is introduced.
- Gain-curve prepares immutable transfer constants once. Existing convenience
  calls still validate/prepare per call; prepared evaluation checks new levels.
- Audio-dynamics separates power-controller preparation/evaluation, band
  preparation, named workspace/layout, and stateful execution. The umbrella
  remains `band.hpp`. The controller is usable without an audio filter.
- Channel membership/normalization geometry is separate from five-double group
  histories. All geometry/state/scratch sizes and alignments are queried. Nodes
  are noncopyable/nonmovable and borrow all variable storage.
- Audio-process adds named workspace binding and fixed-length homogeneous
  serial wet stages. Typed bind/progress details exist only for selected detailed
  stages; default/untyped error APIs remain base-only. Each serial failure carries
  the original cause and stage index by value.
- WAV parsing, preparation, bounded I/O and rendering have separate headers.
  Application failures preserve base category, origin and optional typed detail
  before local processors die; CLI causes are named rather than numeric codes.

The selected controller pays for five group-state doubles plus a separate
membership-count/weight geometry record, and one processor-owned live control
ramp shared by all groups. The old state had three doubles plus a cold count.
These costs are deliberate and queried; default static Contour selects none of
the dynamic state. No performance gain is claimed from moving constant work into
preparation until a guarded measurement is possible.

## Behavior and limits

Sustain reduction has engage/recovery smoothing. Onset relief has independent
rise/fall smoothing (defaults 5/30 ms), is limited to the current sustained cut,
and never produces positive dynamic dB gain. This separates two response duties
that previously shared one gain smoother. It changes enabled dynamic sound;
the disabled/default static path stays unchanged.

Live amount/punch targets ramp over exactly N admitted frames, with N the ceiling
of sample-rate times positive `control_seconds` (default 10 ms, UINT32_MAX bound).
Retargeting starts from current values; the final frame assigns exact endpoints.
Same-target updates do not restart. Invalid updates preserve the old ramp.
Punch-only ramps finish at zero amount while unused wet histories freeze.
Rejected input/backpressure/zero budgets do not advance a ramp; admitted arithmetic
failure may advance it and is sticky. Reset restores both current and target to
prepared initial controls, clears histories and preserves cold geometry.

Structural frequency/Q/curve/timing/map changes still require prepare/rebind.
Rebind/reset is not click-free; no full coefficient-transition or lookahead system
is silently added. Only target updates/read-only inspection are allowed directly
on a node while a cascade exclusively owns its processing. No synchronization,
positive attack boost, limiter or instrument-separation guarantee is added.

## Verification ledger

The compiled two-stage caller and failing-first CR-R1/CR-R2 reproductions are
recorded above. Initial integration configuration found a duplicate CTest
footprint name on the second example; the second example now has a distinct run
test and uses the existing minimal-consumer footprint gate. No product behavior
was exercised by that configuration failure.

GCC, optimized Clang and ASan pass 97 native cases: core 8, envelope 3, gain curve
3, dynamics 6, controller 6, sample conversion 5, WAV 6, filter design 4, audio
process 7, Contour 3, serial composition 7, WAV simulation 9, cross-component
model/allocation/streaming 30. The example, CLI and default no-dynamics footprint
also pass. ASan replays 38 sample, 41 WAV and 42 configuration corpus inputs;
the two new configuration seeds were added after the first GCC/Clang replays.

After the narrow default-progress compatibility fix, all three hosted profiles
again pass the 56 affected native consumer cases (audio process, both Contour
suites, WAV simulation and cross-component model), example/CLI/footprint and 42
config seeds. Unchanged primitive checks remain covered by the earlier full run.
Explicit x86-64-v3/FMA contraction passes 43 cases across changed media suites,
WAV simulation and both selected cross-component dynamics cases; affected
post-compatibility FMA consumers pass again (18 cases). Logs:
`build/contour-api-hosts.log`, `contour-api-compat-consumers.log`,
`contour-api-fma.log`, `contour-api-compat-fma.log`.

The parser's ASan/UBSan campaign is clean over 3,931,021 executions in 60 seconds,
179 edges / 592 features, with no corpus merge (`build/contour-api-fuzz.log`).
The scoped riff-wave compliance check passes. Independent review reads all new
production headers, tests/caller, split WAV composition, configs/seeds and retained
probes; it reports no remaining concrete source defect after CR-R1/CR-R2 fixes.
All five affected component gates pass: core, gain-curve, audio-dynamics,
audio-process and Contour. They include three hosted profiles, dependency/release
checks, standalone build/tests and four freestanding links. The final runtime
probe actually executes one- and two-stage dynamic processing plus a live target
update on x86-64, AArch64, Cortex-M and RV32 QEMU; all four pass.

Formatting passes for the changed implementation; the full optimized build and
77-TU tidy pass. The compatibility-only native test also passes its selected tidy
check. Independent review resolves both CR-R1 and CR-R2 and reads the final
freestanding lifecycle and automation measurement, with no further concrete defect.

All 40 retained compile-valid source mutations are killed: 22 migrated dynamics
recipes and 18 API/parser/I/O recipes, with zero invalid or surviving mutations.
They prove independent relief timing, finite/retargeted ramps, zero-amount
advancement, state bounds, cross-access conflicts, original bind/runtime causes,
sticky detail, reset targets, allocation freedom, numerical transfer and parser/
I/O termination. Originals are restored byte-for-byte; no saved mutation files
remain. The restored-source GCC build again passes all 97 native cases, example,
CLI, footprint and three replays (38/41/42 inputs). The compatibility and layout
probes compile/run against that restored source. Scoped compliance and whitespace
checks pass; no PDFs are tracked.

Local logs: `build/contour-api-gates.log`, `contour-api-final-lint.log`,
`contour-api-compat-lint.log`, `contour-api-qemu-mutations.log`,
`contour-api-restored.log`. Reproduce mutations serially, with no other
source-reading build/probe/fuzz/tidy job active:

```
python3 tools/mutate.py --spec examples/contour-wav/dynamics-mutations.json
python3 tools/mutate.py --spec examples/contour-wav/api-mutations.json
```

## Layout and modulation characterization

The retained [layout probe](layout_measure.cpp) compares the default path with
the original field-layout mirrors. On this x86-64 host:

| Object | Bytes |
| --- | --- |
| Default cascade / progress | 104 / 48 (unchanged) |
| Single detailed dynamic cascade / progress | 144 / 80 |
| Two-stage detailed cascade / progress | 192 / 88 |
| Per-group mutable control state / cold geometry | 40 / 16 |
| Caller-owned prepared band plan / dynamics processor object | 424 / 192 |

The default layout checks are compile-time assertions, including alignment;
selected sizes are target-specific observations, not fixed ABI promises. There is
still no heap allocation, hidden stream buffering or coroutine frame. Local
output: `build/contour-api-layout.log`.

Rerunning the actual-node [artifact probe](bass_dynamics_measure.cpp) gives the
same printed stationary numbers as the earlier implementation across 10/48/192
kHz: maximum observed gain ripple 0.002764 dB; harmonics 2–5/fundamental at most
2.2037345e-5; selected two-tone IMD at most 2.45562871e-4; DC/fundamental RMS at
most 2.85811587e-6 (`build/contour-api-artifacts.log`). The earlier report states
the exact signals, settled measurement interval and marker bins. This is a new
run, not an assumption that the implementation change preserved those numbers.

The new repeated-attack control test separates relief speed from sustained
recovery and compares an independent long-double oracle. Those mechanism tests
and stationary measurements do not establish preferred musical voicing, universal
alias/true-peak limits or original-ZO texture. No random hiss/noise is introduced.
Structural changes/reset still have explicit transition hazards. Calibration,
broader artifact sweeps and comparative listening remain separate open work.

The retained [live amount probe](automation_measure.cpp) also measures the new
10 ms fade from amount 0.8 to zero after two seconds of a settled 120 Hz cosine.
It checks exact completion and isolates the per-sample gain-modulation increment
using the discrete product difference, independently tracking the band state.
For peak amplitude 0.5:

| Rate | Ramp frames | Hypothetical abrupt jump at the event, FS | Largest observed modulation increment, FS |
| --- | --- | --- | --- |
| 10 kHz | 100 | 0.211676923 | 0.00254711534 |
| 48 kHz | 480 | 0.212253843 | 0.000527308617 |
| 192 kHz | 1920 | 0.212278395 | 0.000131658290 |

The probe also checks amplitude 0.2; all six cases pass. This characterizes one
fade-down event, including the detector's own gain variation. It is not a noise
floor, spectral/alias bound, audibility threshold or re-enable-transient test.
It gives no click-free guarantee for every waveform/control combination. Log:
`build/contour-api-automation.log`. Stationary and automation measurements are
amplitude/control observations, not CPU timing measurements.

## Remaining timing gate

After all owned compiler/test/mutation/probe jobs exited, guarded measurements
for signal-envelope, gain-curve, audio-dynamics, audio-process and Contour all
refused at load 19.32 (limit 1.00), exit 75. No benchmark ran. The guard found
external tidy jobs; still-running process directories were confirmed in other
worktrees. Host: Intel Core i7-4810MQ at 2.80 GHz, Linux 7.0.0-44 x86-64,
glibc 2.39. Log: `build/contour-api-perf-attempt.log`.

The [new-library skill](../../../.claude/skills/new-library/SKILL.md) requires
"Take numbers only on a quiet machine". First quiet baselines and measured
before/after CPU costs remain an explicit release-check gap; no throughput or
real-time CPU-budget improvement is claimed. The functional checks above are
complete for their stated mechanisms; they do not establish production artifact
quality across the full accepted parameter/event surface. Overall quality
validation remains partial for broad artifact/lifecycle acceptance and timing.
Calibration and comparative listening remain open as well.

On 2026-12-12 the owner explicitly made production-grade quality the standing
requirement and deprioritized a release contract. Experimental status is not a
quality exemption. The existing broad artifact/state-event gaps are unfinished
engineering work, not gaps excused by the unavailable timing baseline or an
automatic optional-future-feature label. The
[artifact investigation plan](../../../plan/adhoc/smartvektor-patents-artifact-plan.md)
records the next proposed work. Optional limiter/lookahead capability is a
separate decision from proving supported behavior safe and well characterized.
