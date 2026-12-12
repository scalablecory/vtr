# Reusable WAV and executable Contour file path

2026-12-11. Contour is the owner-selected engine name; SmartVektor remains an
inspiration and the historical research topic. Current commands below use Contour.

2026-12-11. Owner-requested extension to the ad-hoc plan. The runnable example is
[contour-wav](../../../examples/contour-wav/README.md), with a small
[default configuration](../../../examples/contour-wav/default.conf).

The reusable pieces are independently packaged experimental 0.1.0 components:

| Component | Boundary |
| --- | --- |
| audio-sample | PCM8/16/24/32 and IEEE float32/64 encoding/decoding to/from float32, explicit quantization/clipping policy |
| wav | Incremental RIFF/WAVE preamble and trailer parsing, caller-managed payload, known-size header writing |
| filter-design | Order-one/two bilinear transforms, bounded positive-Hurwitz cubic factorization, Q-based peaking sections |
| audio-process | Arbitrary caller-backed section/channel cascade, one-frame windows, progress, named sticky faults and explicit lifecycle |
| contour | Enhancement profile preparation; initial four-section Figure-3 reference with hypothetical values and continuous bass/treble |

The hosted example owns files and checked allocations. Its memory-source/sink
twin executes the same preparation/rendering code. Coefficients, state, scratch,
sample and byte workspaces are all caller-provisioned. File memory scales with
channels, configured bands and a fixed 256-frame block, never audio duration.
No runtime Python solver or copied third-party DSP implementation is used.

Strength is a continuous dry/wet blend; zero skips wet arithmetic. The ideal
inverting stage's global polarity is compensated before blending. Default
bass/treble matches the research fixture; arbitrary repeated extra peaking bands
append independently controllable sections. No production-ZO calibration or
preferred analog texture is inferred from these hypothetical values.

Output defaults to float32 so amplitudes above one survive without automatic
clipping. Integer encoding rejects overrange unless hard clipping is explicitly
selected. Nonfinite/overflow faults remain visible; no limiter, injected noise,
dither, subnormal flushing or global floating-point mode change is introduced.
Metadata is skipped, not preserved; compressed/64-bit/big-endian containers and
multiple data chunks are rejected. The app validates RIFF trailers and actual EOF,
refuses an existing output and removes its own incomplete file on failure.

## Evidence as checks complete

GCC, optimized Clang and ASan pass 28 new unit/simulation cases plus 28
cross-component model cases, the real-file CLI integration and three seed-corpus
replays. PCM16 normalization is
checked exhaustively over all 65,536 codes. Independent long-double transfer and
center-gain checks accompany cubic reconstruction and the 96 rate/control-grid
preparations. Six default rates agree with committed 80-digit time fixtures,
including fractional-rate library preparation. The public library lifecycle is
watched for C/C++ allocations while processing excited stereo blocks, using the
existing positive-control instrumentation.

The initial uniform 1e-10 bilinear response test was too strict near cancellation:
the 192 kHz/.001-radian probe measured about 1.62e-10 relative error. The retained
test compares with an independent long-double analog response and applies both a
stored-coefficient conditioning budget and a 1e-8 ceiling. No universal precision
or headroom bound follows from this finite grid.

CLI output is decoded independently in Python for every offered encoding,
including exact PCM24/32 widened codes, float64 values, six-channel extensible
payload order, GUIDs, fact count and odd-byte padding. It also checks bypass,
actual DSP changes, truncation, bad config and
input/output alias protection. Memory I/O tests bound retries and verify partial
transfers, exhausted workspaces and permanent failures.

Independent review found WAV-R1 (zero-strength wet overflow), WAV-R2 (trailer
counter underflow) and WAV-R3 (unreachable trailer fuzz coverage); the report was
committed before fixes. Original reprobes now pass, and the reviewer's 2,160-case
trailer search is retained as a unit test. Three real binary WAV seeds exercise
PCM, float and trailing metadata. Thirty-second ASan/UBSan/libFuzzer campaigns
finish clean: sample 457,992 executions; config 672,171; WAV 562,014. A further
config campaign after the doubled-sign correction passes 1,033,479 executions,
totaling 2,725,656. No corpus merge or throughput claim is made from those
busy-host runs. Review also found WAV-R4 (doubled numeric signs) and WAV-R5
(weak precision/channel assertions); the corrected parser and exact independent
CLI assertions pass follow-up review without further material findings.

Twenty-two current numerical/simulation cases pass explicit FMA-enabled probes
(`-march=x86-64-v3 -ffp-contract=fast`): five conversion, three design, five
cascade, three model and six composition cases. Disassembly of the final
simulation probe contains fused instructions. The many-band wiring assertion
initially required bitwise coefficient equality between differently inlined
preparation calls. A retained diagnostic measures one b0 difference of 0.99023
scaled double epsilons under contraction. Comparing all five coefficients at
eight epsilons resolves that inappropriate exact-equality requirement; independent
numerical bounds and production `-ffp-contract=off` remain unchanged. Independent
review confirms the revised assertion still distinguishes materially wrong bands.
All six simulation cases pass GCC, Clang and ASan after the correction; the
two-extra-bands-only mutant is killed again (1/1).

Twenty-two retained mutation specifications cover conversion, clipping policy,
RIFF bounds/format/trailers, bypass, coefficient design/oracle, config ambiguity,
allocation instrumentation, fact count, zero-progress I/O, arbitrary sections/bands
and output-file protection. All 22 compile-valid mutants are killed. The first
run killed 21 and rejected one constant-false mutant at compile time; replacing
that invalid mutant with a widened integer acceptance interval produces a valid
mutant that the same transactional rejection test kills (1/1 rerun). No survivor
or invalid attempt is counted as a pass. The restored-source run passes all 56
native cases, the CLI and three corpus replays. All mutated production sources
match their committed originals after restoration, with no saved `.orig` files
left behind; the later test-only FMA correction is described above.

All five component gates pass: three hosted profiles, four freestanding link
targets, dependency/release/footprint checks, standalone builds and tests. The
final lint formats six changed files (three reformatted) and passes both selected
tidy translation units, following the earlier full 23-unit pass. The standalone
fmath dependency initially exceeded its 120-second budget on the busy host; its
unchanged fixed-work accuracy sweep passes with a bounded 600-second budget
(final standalone gate: 206.7 seconds). No cases or numerical thresholds changed.
Representative public operations also execute under all four QEMU targets.

The real CLI test exposed check.py's whole-tree script-test build fallback. An
opt-in CTest `build-target:<name>` label now declares the app prerequisite;
undeclared scripts preserve legacy behavior. Six driver tests and independent
review pass, including a negative control for the old unnecessary full build.
An earlier profile driver was intentionally stopped during that unrelated ASan
build; the corrected targeted ASan run is the authoritative result above.

Quiet-machine benchmark baselines remain an open release item. Experimental
functional support does not establish a calibrated ZO sound or a full graph runner.
After all owned compiler/test jobs exited, an immediate guarded WAV benchmark
attempt refused with exit 75: load **130.72**, maximum **1.00**, external CMake/
Ninja processes active. No benchmark executed and no timing numbers were collected.
The [new-library skill](../../../.claude/skills/new-library/SKILL.md) requires:
"Take numbers only on a quiet machine". The five first baselines remain unclaimed;
resume this guarded command, then the other component benchmarks, when quiet:

```sh
python3 tools/perf/lock.py run --wait 600 -- build/linux-clang/vtr/wav/wav_bench --cpu 0
```

## Reproducing checks

Run the five component gates with `python3 tools/check.py gate NAME` for
`audio-sample`, `wav`, `filter-design`, `audio-process` and `contour`.
The targeted cross-component suite is:

```sh
python3 tools/check.py test sample_test,wav_test,filter_design_test,audio_process_test,contour_test,contour_wav_sim,contour_wav_cli,contour_model_test,audio_sample_fuzz_replay,wav_fuzz_replay,contour_config_fuzz_replay
python3 tools/mutate.py --spec examples/contour-wav/mutations.json
python3 -m unittest discover -s tools/tests -p test_check_targets.py -v
python3 tools/compliance/compliance.py check riff-wave
```

Repeat the targeted suite with `-p linux-clang` and `-p linux-asan`. Numerical
stress probes use `tools/probe.py SOURCE --link testing` with the FMA flags above;
run sources sequentially because identically named test files share a probe path.
Mutation runs modify source temporarily and must run after every compiler/tidy/
probe process exits; rerun normal tests after restoration.
