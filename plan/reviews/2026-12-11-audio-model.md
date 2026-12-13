# Independent software-only audio-model review

Index: ids `AM-`. Subject: The software-only audio model.

2026-12-11. Review of the uncommitted software verification experiment, before
fixes. This is not a review of a released audio library, a generic streaming
runner, recovered production circuitry or an identified ZO preset.

## Scope and evidence

Read in full: `research/projects/smartvektor/time_domain.py`,
`tests/audio-model/smartvektor_model_test.cpp`, generated
`tests/audio-model/reference.hpp`, `research/projects/smartvektor/digital_probe.py`,
the CMake and tests-README additions, and the current parametric-EQ profile.
Also inspected the test registration/link settings, reference-Python launcher and
optimized self-test disassembly. Prior independent review established the exact
BLT/Schur conventions and ideal circuit algebra; this review does not turn those
hypothetical component values into production evidence.

Commands run from the worktree:

```
tools/reference/python research/projects/smartvektor/time_domain.py
tools/reference/python research/projects/smartvektor/time_domain.py --verify-cpp tests/audio-model/reference.hpp
tools/check.py test -p linux-gcc smartvektor_model_test
tools/check.py test -p linux-clang smartvektor_model_test
tools/check.py test -p linux-asan smartvektor_model_test
objdump -d -C build/linux-clang/smartvektor_model_test
```

The eight Python cases pass, and fixture regeneration matches exactly. GCC and
ASan/UBSan each pass all 14 C++ cases. Optimized Clang runs all 14 cases and fails
the allocation-instrumentation self-test (AM-01). No new build configuration was
initiated while another build was active.

The Python results are 30 circuit/rate cases of 512 samples against an 80-digit
expanded recurrence (worst peak-normalized discrepancy 4.01e-13); 24 section/node
frequency comparisons (worst relative discrepancy 1.16e-14); six baseline impulse
decays (worst late/peak 2.64e-13 at 1.9–2 seconds); and 216 seeded section stability
checks (22 binary32 denominators fail strict stability, zero binary64 failures).
Float32 I/O at 1e-12 input scale has worst relative RMS discrepancy 2.67e-08.
These are sampled numerical evidence, not universal error or stability bounds.

## AM-01 — Confirmed: optimized self-test assumes allocation call counts survive optimization

Severity: medium; test failure, not a demonstrated allocation in model processing.

Evidence: `tests/audio-model/smartvektor_model_test.cpp:261–269`. Repro: run the
Clang command above. The failed assertion is `allocation_watch::calls >= 4`.

The self-test allocates/frees an unused object through direct `operator new` and
`operator delete`, then calls the C wrappers explicitly. In the optimized binary,
`vtr_test_0()` starts by storing 2 into the counter, calls `calloc`, increments the
counter once, and calls `free`. It therefore leaves 3, and the threshold fails.
The expected number of wrapper hits is not invariant under allocation/deallocation
optimization and inlining. This does not show that the numerical model allocates;
its separate zero-allocation case passes.

The detector's positive control must make each intended allocation/deallocation
observable in a way appropriate to the tested optimized build. Verify C and C++
paths separately; do not merely lower the threshold and claim both paths are
exercised. Keep the model's no-allocation result scoped to the instrumented calls
and tested operations/builds.

## AM-02 — Confirmed test-evidence defect: Python empty-call assertion invokes no API

Severity: low; overstated test coverage, not a demonstrated streaming defect.

Evidence: `research/projects/smartvektor/time_domain.py:232–248`. The alleged empty
call is `for x in []: candidate.step(x)`. Its body cannot execute. The subsequent
state-equality assertion compares a snapshot with untouched state, so it cannot
detect incorrect empty-window behavior in any processing API. `Cascade` exposes
only a scalar `step`; no empty-window API is called. Partitioning likewise slices
the same scalar call sequence and is useful only as a scalar recurrence consistency
check, not as independent evidence for window/query/EOF semantics.

This is confirmed directly by the empty iteration domain: changing the behavior
of an empty-window handler cannot change this assertion because there is no such
handler in this model. Retitle/scope this case to the numerical long-silence and
scalar-sequence checks, or exercise a genuine block adapter with empty calls and
boundary state. The C++ tests do separately call `step({}, ...)` and randomize
output capacities/budgets; those are actual protocol evidence and remain useful.

## Remaining limits and disposition

No confirmed arithmetic, bounds, narrowing or progress defect was found in the
reviewed private C++ model. It validates all input channels before accepting a
frame; checks final range before narrowing; stages output in caller memory; and
allows partial state advancement only behind sticky failure. The fixture stimulus
is exactly representable as float32, so comparing its C++ input with the Python
oracle does not introduce an unnoticed input-rounding mismatch.

The two numerical paths are distinct realizations: exact-rational expanded BLT
coefficients feed the high-precision time recurrence, while offline pole/zero
factorization feeds the SOS candidate. Their analog source/feedback formulas share
the same hypothesized topology. Frequency comparison with the earlier nodal model
adds useful cross-checking; none of this identifies the real product's sound.

The model intentionally does not implement planar/strided views, arbitrary control
maps, event watermarks, smooth/interrupted transitions, or the general compositional
scheduler. Its fixed 64-item buffering predecessor is a targeted failure-count
regression, not a reusable live FIFO runner. Do not mark those runtime gates met.
The current C++ narrowing and invalid-frame tests use disjoint output; nonidentity
in-place success is tested separately. Combined in-place multi-channel failure
suffix tests remain an explicit profile acceptance gap, rather than evidence of a
known defect in the current staging algorithm.

The Python `peak` instrumentation is not an asserted headroom bound, and seeded
fixed-coefficient stability plus a switching counterexample does not validate a
control-transition policy. Software-only work can resolve these gaps without
hardware. Identification of the preferred original-ZO texture, actual default
curves and voltage-dependent behavior remains a separate evidence question.

Owner disposition required: record AM-01 as a failing optimized test and AM-02 as
partial/misnamed streaming evidence until corrected. Keep all shipped-component,
generic-runner and ZO-fidelity implementation statuses unchanged. Fixes and any
additional acceptance cases must follow this report in separate commits.

## Follow-up after corrections

AM-01 now uses volatile function-pointer positive controls, separate C/C++ routes
and allocation hits observed before free; GCC, optimized Clang and ASan/UBSan each
pass all 16 native cases. AM-02 now invokes an actual scalar block wrapper on
empty/nonempty blocks, with its limited numerical scope explicit; an injected
empty-block state advance is detected. Combined in-place multichannel NaN and
narrowing-failure tests compare the entire uncommitted suffix bitwise.

Follow-up also identified identity-only extra sections as insufficient execution
evidence. Extra sections are now nonidentity gains with a wider-precision expected
product. The fixed-three-section mutation fails. Bind/advance allocation checks
also cover eight channels with up to 257 sections and exact caller-state canaries.

All eight retained native mutations are killed. The 23 Python tests pass, fixtures
regenerate exactly, and all 16 native cases pass an additional FMA-enabled probe.
Final independent read-only review checked the code changes, mutation definitions,
retained build logs and software-verification report; no new substantive issue or
overclaim was found. These findings are resolved for the verification model only;
the full scheduler/controls, shipping components and hardware identity remain open.
