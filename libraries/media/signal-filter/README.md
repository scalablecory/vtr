# signal-filter

Status: experimental (0.1.0).

Target `vtr::signal-filter`, include `<vtr/signal_filter/section.hpp>`, namespace
`vtr::signal_filter`. Portable C++23 normalized second-order section arithmetic,
independent of audio formats, sample rates, processing windows and I/O.

Untrusted input: none
Footprint gate: `signal-filter_footprint`

`section_coefficients` names b0/b1/b2/a1/a2 with denominator
`1+a1*z^-1+a2*z^-2`; `section_state` names z1/z2. `validate` checks finite stored
coefficients and strict pole stability. `evaluate` is pure arithmetic returning
output and candidate state; `finite` checks that result. `advance` validates
coefficients/input/state and commits only a finite candidate, returning a specific
`section_error` on failure without modifying state. Prepared consumers can use
`evaluate` after cold coefficient validation and perform their own frame commit.

`project_state` maps caller-supplied two-sample input/output history to new DF2T
coordinates. `record` advances that optional history. This establishes the new
recurrence's history, not click-free automation or physical-circuit equivalence.

## Ownership

The caller owns coefficients, state and optional history. All functions are
synchronous and retain no references. Checked failure leaves the passed state
unchanged; `evaluate` does not mutate it. No allocation or asynchronous cancellation.

## Limits and frames

Binary64 arithmetic only. Coefficients are normalized (a0=1). No dynamic
allocation, ownership transfer, coroutine frames, OS services or global mutable
state. One state is two doubles, one coefficient set five doubles. History adds
four doubles only when the caller selects it; normal evaluation stores no history.
All objects are caller-owned; concurrent mutation is the caller's responsibility.
IEEE round-to-nearest arithmetic as written with gradual underflow is assumed;
no floating-point mode is changed. `evaluate` permits nonfinite arithmetic results;
use `finite` or `advance` for fault containment. No hidden clipping or state flushing.

## Known hazards

Stable frozen coefficients do not prove arbitrary moving controls stable. A cold
validation result becomes invalid if its borrowed coefficients are mutated.
`project_state` is not a guarantee against switching transients. Saturation,
unstable inputs and output narrowing need explicit policies in higher layers.

## Not supported

Coefficient design in Hz, resampling, frame/channel adapters, graph scheduling,
automatic parameter ramps, physical ZO calibration, denoising and limiting.

## Verification

Eight `signal_filter_test` cases compare with an independent long-double direct recurrence,
checks stored-coefficient boundaries, errors, constexpr behavior and history
projection. The cross-component `smartvektor_model_test` adds 80-digit reference
fixtures and 27 instrumented caller-storage/transition cases. GCC, optimized
Clang, ASan/UBSan and FMA-enabled probes pass. The component gate passes host,
four freestanding link builds, standalone tests, dependency/release checks and
the selected example footprint gate. Fourteen retained cross-component mutations
are killed (`python3 tools/mutate.py --spec tests/audio-model/mutations.json`),
including section recurrence, projection and exact stored-coefficient stability.
Independent review and numerical conditioning evidence are linked from the
[refactor report](../../../research/projects/smartvektor/code-refactor.md).

`signal_filter_bench` measures prepared arithmetic and checked advance. A quiet
machine baseline remains pending: `tools/perf/lock.py` waits for load below 1 and
no active builders. Smoke runs establish execution only; no throughput or
real-time claim is made from shared-machine timings. Exact final lint and
benchmark disposition are recorded in the owning ad-hoc plan.
The first 600-second attempt refused at load 12.45 with other builds active
(exit 75); no benchmark ran. Host: cory-ThinkPad-W541, Intel i7-4810MQ at 2.80 GHz,
x86-64. This first timing baseline remains an open verification item.
