# Software-only verification results

Historical baseline at `ce5314a` (23 Python tests, 16 native cases). Commands,
numbers and scope below describe that revision. The subsequent independent
`signal-filter` extraction, conditioned fixtures and explicit transition policies
are documented in [current refactor evidence](code-refactor.md); the current
worktree's test counts and mutations supersede this baseline.

2026-12-11. The owner explicitly requested the best testing available without ZO
hardware, captures or listening data. These results test ideal-circuit numerical
realizations and executable **test models** of proposed contracts. They do not
identify production component values, implement the shipping streaming libraries,
select the final two-knob response surface or prove the preferred texture.

## Reproduce

Use the pinned reference environment from decision 0034:

```sh
tools/reference/python -m unittest discover -s research/projects/smartvektor -p '*.py' -v
tools/reference/python research/projects/smartvektor/time_domain.py --verify-cpp tests/audio-model/reference.hpp
tools/reference/python research/projects/smartvektor/time_domain.py --negative-empty-control
python3 tools/check.py build smartvektor_model_test
python3 tools/check.py test smartvektor_model_test
python3 tools/check.py build -p linux-clang smartvektor_model_test
python3 tools/check.py test -p linux-clang smartvektor_model_test
python3 tools/check.py build -p linux-asan smartvektor_model_test
python3 tools/check.py test -p linux-asan smartvektor_model_test
python3 tools/mutate.py --spec tests/audio-model/mutations.json
```

The explicit target build avoids a whole-tree fallback in a fresh test discovery.
No third-party runtime dependency is added: mpmath 1.2.1 generates/verifies offline
80-digit references, while the native test uses committed hexadecimal fixtures.
`time_domain.py --emit-cpp` prints exactly those fixtures. Native builds use the
repository's C++23 settings, including `-ffp-contract=off`.

On the current FMA-capable x86-64 host, also ran:

```sh
python3 tools/probe.py tests/audio-model/smartvektor_model_test.cpp --link testing --flags='-mfma -ffp-contract=fast -fno-exceptions -fno-rtti -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=aligned_alloc,--wrap=posix_memalign,--wrap=free'
```

All 16 cases pass with that counterfactual contraction setting; disassembly
contains fused operations. Normal target settings remain unchanged. These runs
are correctness experiments, not throughput or real-time benchmarks.

## Numerical evidence

The sampled rates are 10k, **11,111.25**, 44.1k, 48k, 96k and 192k frames/second.
All circuit values and wiper excursions are explicitly hypothetical. The time
oracle expands exact-rational bilinear coefficients into an 80-digit recurrence;
the candidate independently factors poles/zeros into real second-order sections
and rounds its arithmetic to the selected precision. This tests independent
realizations of the same ideal model, not independent identification of a device.

| Check | Observed result | Scope |
| --- | --- | --- |
| High-precision section response versus independent node equations | Worst relative discrepancy 1.16e-14 | 24 frequency/rate points, at bilinear-warped analog frequencies |
| Binary64 sections versus 80-digit expanded time oracle | Worst peak-normalized error 4.01e-13 | 30 cases × 512 samples: six rates and five wiper combinations |
| Float32 I/O, binary64 internals | Worst relative RMS error 2.67e-8 | Six 1024-sample cases at input amplitude 1e-12 units; no hardware voltage/dBFS calibration inferred |
| Rounded-section strict stability | Binary64: 216/216 pass; binary32: 22/216 fail | 24 seeded positive parts sets × three rates × three sections; failures can include unit-circle poles |
| Baseline impulse decay | Worst late/peak ratio 2.64e-13 at 1.9–2 seconds | Six baseline-rate cases; not a universal decay bound |
| Initial silence and scalar-block partitions | Exact zero from zero state; identical outputs across sampled partitions | Real block-wrapper empty calls plus 52,048 samples including long silence |
| Float32 subnormal-state counterexample | A stable first-order model retains about 7.01e-44 output units; wide-state float32 output reaches zero | A separate arithmetic example, not measured ZO noise or a claim of audibility |
| Frozen-stability modulation counterexample | Alternating stable denominators amplify an excited state beyond 1e50 in 200 steps | Generic warning against accepting arbitrary moving controls solely from endpoint poles |

These are regression/error-detection tolerances, not owner-approved perceptual
limits. Same-Hz warping error remains separate from transform accuracy (ZD-02).
The tested precision/parts/rate grid is finite and does not prove every allowed
configuration, long-run limit or transition strategy safe.

## Native contract evidence

`smartvektor_model_test` has **16 cases**; all pass under GCC debug, optimized
Clang, and ASan/UBSan. The model uses caller-owned typed coefficient/state/scratch
spans. No installed headers or public DSP component are added. It covers:

- Six independent fixture sets, mono/stereo/eight channels and float32 output.
- Random offered input/output windows, zero capacity/budget, repeated unchanged
  backpressure, partial final suffixes, explicit bounded tails, done and reset.
- Exact/disjoint in-place agreement, rejected partial overlap, channel isolation,
  invalid inputs and per-channel output overflow. In-place failure checks compare
  the **entire uncommitted suffix** bitwise, including NaN representations.
- Checked state/scratch byte counts, short storage, size overflow, caller canaries,
  failed updates and checked lifetime input-counter exhaustion.
- Zero, 3, 4, 17 and 257 configured sections. Extra sections are nonidentity gains
  with a wider-precision expected gain, so silently skipping them fails the test.
- An illustrative buffering predecessor that accepts 64 external frames before
  EQ rejects local frame eight: the external report remains 64 consumed/8 produced.
- Zero observed heap operations for the exercised query/bind/update/process/drain/
  reset/unbind path (64,000 real frames plus tail), construction/destruction inside
  the watched scope, and bind/advance with eight channels up to 257 sections.

Allocation instrumentation wraps direct C allocation APIs and global C++ new/
delete. Positive controls use volatile function-pointer calls and inspect hits
**before** freeing, so free alone cannot masquerade as allocation detection and
optimized allocation elision cannot invalidate a fixed call-count assumption.
This is evidence for the instrumented test model, not a claim about future
components, arbitrary foreign code or every caller-supplied implementation.

## Test strength and review

All **8 retained mutations are killed**: wrong recurrence, omitted output-range
check, late NaN admission, partial channel-frame writes, never-ending tail,
injected C allocation, truncating execution to three sections, and state advance
under unchanged output blockage. The Python empty-block negative control also
detects an injected zero-input state advance. Fixture regeneration matches exactly.

Fresh review [AM-01/AM-02](../../../plan/reviews/2026-12-11-audio-model.md) found an
optimization-sensitive allocation positive control and a vacuous Python empty-call
assertion. Both were corrected after recording the report. Review also identified
identity-only extra sections as weak evidence; the test now uses nonidentity gains
and the fixed-three-section mutant fails.

The full generic scheduler, multi-rate/lookahead/control-watermark adapters,
planar views, byte-buffer lifetime/alignment binding, real control transitions,
runtime coefficient generation and every independently shipped component gate
remain untested by this model. Hardware/desired-character identification remains
uncertain; that uncertainty did not prevent the software testing reported here.
