# Reusable WAV and executable SmartVektor file path

2026-12-11. Owner-requested extension to the ad-hoc plan. The runnable example is
[smartvektor-wav](../../../examples/smartvektor-wav/README.md), with a small
[default configuration](../../../examples/smartvektor-wav/default.conf).

The reusable pieces are independently packaged experimental 0.1.0 components:

| Component | Boundary |
| --- | --- |
| audio-sample | PCM8/16/24/32 and IEEE float32/64 encoding/decoding to/from float32, explicit quantization/clipping policy |
| wav | Incremental RIFF/WAVE preamble and trailer parsing, caller-managed payload, known-size header writing |
| filter-design | Order-one/two bilinear transforms, bounded positive-Hurwitz cubic factorization, Q-based peaking sections |
| audio-process | Arbitrary caller-backed section/channel cascade, one-frame windows, progress, named sticky faults and explicit lifecycle |
| smartvektor | Four-section realization of the loaded Figure-3 transfer with hypothetical reference values and continuous bass/treble |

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

GCC passes 25 new unit/simulation cases plus 28 cross-component model cases, the
real-file CLI integration and three seed-corpus replays. PCM16 normalization is
checked exhaustively over all 65,536 codes. Independent long-double transfer and
center-gain checks accompany cubic reconstruction and the 96 rate/control-grid
preparations. Six default rates agree with committed 80-digit time fixtures,
including fractional-rate library preparation. The same library lifecycle is
watched for C/C++ allocations with the existing positive-control instrumentation.

The initial uniform 1e-10 bilinear response test was too strict near cancellation:
the 192 kHz/.001-radian probe measured about 1.62e-10 relative error. The retained
test compares with an independent long-double analog response and applies both a
stored-coefficient conditioning budget and a 1e-8 ceiling. No universal precision
or headroom bound follows from this finite grid.

CLI output is decoded independently in Python for every offered encoding,
including PCM24/32 GUIDs, six-channel extensible float, fact count and odd-byte
padding. It also checks bypass, actual DSP changes, truncation, bad config and
input/output alias protection. Memory I/O tests bound retries and verify partial
transfers, exhausted workspaces and permanent failures.

Independent review found WAV-R1 (zero-strength wet overflow), WAV-R2 (trailer
counter underflow) and WAV-R3 (unreachable trailer fuzz coverage); the report was
committed before fixes. Original reprobes now pass, and the reviewer's 2,160-case
trailer search is retained as a unit test. Three real binary WAV seeds exercise
PCM, float and trailing metadata. Thirty-second ASan/UBSan/libFuzzer campaigns
finish clean: sample 457,992 executions; config 672,171; WAV 562,014. No corpus
merge or throughput claim is made from those busy-host runs.

Nineteen numerical/simulation cases also pass the explicit FMA-enabled probes.
Eighteen retained mutation specifications cover conversion, clipping policy,
RIFF bounds/format/trailers, bypass, coefficient design/oracle, config ambiguity,
allocation instrumentation, fact count and zero-progress I/O. Mutation execution,
final lint and all independent library gates remain in progress, recorded in the
owning plan. Quiet-machine benchmark baselines remain an open release item.
