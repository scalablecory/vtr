# Code self-review implementation evidence

2026-12-11. Follow-up to the five code recommendations in the
[author self-review](../../../plan/adhoc/smartvektor-patents-self-review.md).
The [earlier baseline](software-verification.md) remains historical evidence.

## Implemented mechanisms

| Recommendation | Current code and direct evidence |
| --- | --- |
| Separate arithmetic, frames and lifecycle | Independently packaged experimental `signal-filter`; private `frame_filter.hpp`, `stream_driver.hpp` and optional `crossfade_filter.hpp` compose it. The kernel has no frame count, channel, EOF, output format or allocation policy. |
| Named coefficients and state | `section_coefficients {b0,b1,b2,a1,a2}`, `section_state {z1,z2}` replace positional arrays; optional history is a separate four-double object. Layout/constexpr and independent long-double recurrence tests cover the extracted kernel. |
| Deliberate coefficient transitions | Explicit reset replacement, optional history projection, and caller-backed two-bank cold crossfade. Analytic stereo endpoints, excited DC, excited cascade partition equivalence, busy/invalid requests, float32 conversion after mixing, reset/EOF/table-borrow tests exercise these choices. |
| Evaluate order and gain distribution | `conditioning.py` searches all six section orders and bounded exact power-of-two numerator redistributions. `time_domain.py` uses the selected layout and retains the old layout for comparison. Denominators and root pairing remain unchanged. |
| Specific errors and lifecycle | Section errors distinguish coefficient stability/finiteness, input, state, history and overflow. Frame errors add location and storage/view/conversion causes. Stream phases are unbound/open/draining/drained/failed; sticky failure retains the original detail and reports actual admitted/committed progress. |

Only the kernel is a shipping component; the adapters remain verification code.
The generic graph runner, arbitrary control automation, public audio adapters and
the calibrated default two-knob EQ are still broader planned work. ADR0047 is a
proposal, not an owner-accepted architecture decision.

Later in this session, the owner's [WAV extension](wav-example.md) adds public
sample/container/design/frame components and a hosted app. The private transition
adapters above remain test-only; the full graph, automation and calibrated preset
remain open. This report records the earlier refactor's evidence.

## Numerical and transition observations

The conditioning comparison covers six rates (10k, 11,111.25, 44.1k, 48k, 96k,
192k) and three wiper combinations. Fourteen of eighteen layouts change; the best
measured maximum intermediate-output/state peak ratio is **0.90689**. Each chosen
layout must avoid worsening the aggregate sampled-tone maximum and each transient
stimulus maximum. Five transient
stimuli, low-frequency/log/linear/DC/Nyquist tone points and both state values
enter the metric. Actual conditioned transient execution is checked separately
from predicted prefix scaling. Numerator magnitude is constrained; power-of-two
scales must be exactly representable, including subnormals. This finite search is
neither a global optimum nor an arbitrary-waveform peak/stability bound.
The regression also requires identical multisets of stored binary64 denominator
coefficients before/after conditioning, preserving every section's exact Jury
stability margins. Root pairing itself remains the reference heuristic.

The conditioned binary64 realization agrees with the independent 80-digit time
oracle to **3.74e-13** worst peak-normalized error over 30 × 512-sample cases.
Float32 I/O relative RMS error remains **2.67e-8** in the six low-level cases;
the sampled stored-coefficient stability result remains 216/216 binary64 passing
and 22/216 binary32 failing. No blanket binary64 safety claim follows.

An excited same-DC-gain first-order change gives about 0.91 on raw state reuse,
about 1 with history projection, and exactly 1 at the start of a 128-frame cold
crossfade. The cold target only reaches about 0.724 at its last fade frame: the
policy trades the initial jump for a settling dip. It does not promise inaudible
transitions. Crossfading is optional and reports twice the ordinary state/scratch;
no second bank or transition fields are stored in the ordinary frame processor.

RF-01/RF-02 now specify replacement-table adoption and pending-target disposal at
terminal drain. CB-01/CB-02/CB-03 hardened the offline search against overflowing
candidates/metrics, suppressed NaNs and inexact subnormal scaling. Reports were
committed before fixes; retained boundary cases reproduce each finding.

## Reproduction and scope

Use the commands in the baseline report, plus:

```sh
python3 tools/check.py gate signal-filter --base 37a2ae4
python3 tools/check.py test signal_filter_test,smartvektor_model_test
python3 tools/check.py test -p linux-clang signal_filter_test,smartvektor_model_test
python3 tools/check.py test -p linux-asan signal_filter_test,smartvektor_model_test
python3 tools/mutate.py --spec tests/audio-model/mutations.json
```

The new boundary tests live in `conditioning.py` and are included by the same
Python discovery command. Fixture regeneration uses the conditioned layout.
Native allocation instrumentation retains positive controls for both C and C++
routes and now covers the selected two-bank lifecycle on excited stereo input.

The 29 Python tests, eight kernel tests and 27 native adapter cases pass. Native
cases pass GCC debug, optimized Clang and ASan/UBSan; both native suites also pass
FMA-enabled probes. Fixture regeneration matches exactly and the empty-window
negative control detects its injected state advance. The new-component gate
passes all three host profiles, four freestanding link builds, dependency/release
checks and standalone build/tests. Final explicit lint checks ten files (none
reformatted), builds optimized Clang and passes tidy on six translation units.
Fourteen of fourteen retained mutations are killed; after restoration all 35
native cases pass. Freestanding runtime probes pass in QEMU on all four target
architectures, including the runtime section arithmetic/error path.

Final mutation, quiet benchmark and independent follow-up results are recorded in
the owning plan. No result here recovers production ZO values or identifies the
owner's preferred analog character. No noise injection, clipping, denormal flush
or implicit floating-point-mode change was added.

The first quiet benchmark attempt waited 600 seconds and refused with exit 75:
load 12.45 (limit 1.00), with other builds active. It executed no benchmark.
Host: cory-ThinkPad-W541, Intel i7-4810MQ at 2.80 GHz, x86-64. The mandatory first
ns/op baseline remains open; all code, correctness, gate and review work above
is committed. After three consecutive goal turns confirmed external contention,
the owning goal is blocked solely on this measurement requirement. The latest
guarded attempt refused at load 14.62 with external builders active (exit 75).
Resume the recorded command when the host is quiet; no benchmark has yet run.
