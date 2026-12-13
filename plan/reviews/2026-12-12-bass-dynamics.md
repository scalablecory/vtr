# Bass dynamics: independent adversarial review

Index: ids none. Subject: Bass dynamics (`audio-dynamics` and its stages).

Date: 2026-12-12. Baseline reviewed: `bd5941ff` against `2036a9fd` in the
Contour worktree. The reviewer did not implement this change. Brief: find what
breaks the new numerical primitives, linked dynamic band, optional wet stage,
and WAV integration under `plan/rules.md`.

## Findings

### BD-R1 — confirmed documentation drift (low)

`libraries/media/contour/README.md`, opening description, still says future
"texture and dynamics stages are separately planned". The same README now
documents the implemented opt-in `dynamics.hpp`, and the new library/app source
implements it. Describe the actual current dynamic band and distinguish any
future extensions from it.

The Verification paragraphs of `libraries/media/audio-process/README.md` and
`libraries/media/filter-design/README.md` retain counts of five and three test
cases. Their current source contains seven and four respectively. These touched
docs must agree with the added optional-stage and normalized-bandpass cases.

Reproduction is textual: inspect those paragraphs and count `TEST_CASE` entries
in the respective `tests/test.cpp`; compare Contour's opening paragraph with
its opt-in composition paragraph and `include/vtr/contour/dynamics.hpp`.

### BD-R2 — incomplete arithmetic frame-atomicity regression (low)

`libraries/media/audio-dynamics/tests/test.cpp`, case "frame atomic faults stay
sticky and zero amount skips wet arithmetic", uses `{1e300, 0}` for arithmetic
overflow. It fails while processing channel zero, so a faulty implementation
that commits each channel immediately could still pass. This does not establish
the claimed all-channel commit boundary after earlier channels succeed.

Move overflow to channel one, retain a nonzero finite first channel, assert
both samples unchanged and check fault channel one. The parent independently
identified this gap before the review and is strengthening the case. The current
production code stages results separately and copies to the frame only after
all channels succeed; no production frame-atomicity defect was found.

## Source read and conclusions

Read the repository rules and applicable `new-library`/`adversarial-review`
instructions. Read every new header, unit test, standalone example, benchmark,
CMake file, README and CHANGELOG in `signal-envelope`, `gain-curve` and
`audio-dynamics`; read `filter-design/bands.hpp`, the entire changed cascade and
Contour adapter, and the current WAV parser/render/file-driver implementation.
Read all added test code in filter-design, audio-process, WAV simulation/CLI and
the cross-component allocation test, the freestanding additions, configs/fuzz
seeds, registration, decision 0085, and implementation-evidence document.
Previously reviewed unchanged WAV/sample/model code was not audited anew.

No confirmed production-code defect was found in this pass. Specific checks:

- The soft-knee expression is algebraically the reference quadratic and joins
  the zero/linear branches. Ratio-one/range-zero paths validate inputs and return
  identity. Linear gain accepts explicit underflow to zero.
- Time preparation uses the small `expm1` update fraction, rejects zero/overflowed
  products and rounded frozen updates, and handles instantaneous sampled limits.
  Signed smoothing avoids overflowing the previous-to-target difference.
- The bandpass prewarps its center and uses fixed validated poles. Dynamic gain
  is parallel band weighting, not repeated pole preparation or global gain.
- Plan/map/state/scratch alias checks and map geometry checks precede successful
  bind reset. Failed rebind retains the earlier binding. Empty maps select one
  linked mean-power group; explicit groups must be nonempty and cover channels.
  Detection squares each channel separately, so opposite polarity cannot cancel.
- All input samples are validated before state mutation. Arithmetic may advance
  admitted histories; output samples are copied only after every channel/group
  succeeds. Failures are sticky until reset/rebind.
- Amount zero, range zero and ratio one skip dynamic arithmetic; global strength
  zero skips static sections and the selected wet stage. The dynamic stage is
  evaluated on binary64 scratch before dry/wet blending and output gain. The
  empty-stage type is selected statically and has no recurring stage call.
- All fifteen config names map to distinct duplicate bits; timing keys convert
  milliseconds to seconds. Finite/range/coupled-time checks remain explicit and
  preparation checks frequency against the file's rate. Main checks additional
  selected allocations before output creation; default/zero-strength rendering
  requires no dynamics workspace.

## Validation limits and remaining evidence

This is a read-only source review, not a rerun of gates. No repository source
was edited and no mutation or broad build was run by the reviewer. The parent
reported 75 GCC native cases, real-file CLI checks, three corpus replays,
static-no-dynamics footprint and 32-translation-unit lint passing. Other host
profiles, freestanding/standalone/release gates, FMA, mutation checks, real
processor artifact measurements and first quiet benchmark baselines were still
pending at report creation. Record their actual results before making completion
claims. Prior analysis is a proposal/reference, not evidence of runtime quality.

Fixes and their failing-first/mutation evidence should cite BD-R1/BD-R2. Existing
calibration, listening and causal attack/recovery limitations remain explicit;
this review does not establish a preferred voicing or hardware fidelity.

## Follow-up disposition

Read commit `f6a44010` and the complete added cross-stage scratch-alias assertion
in the WAV simulation and optional-dynamics moving-window/state case in the
cross-component model test. No new findings arose from this follow-up.

- **BD-R1 resolved:** `f6a44010` distinguishes the implemented optional dynamic
  band from future extensions and updates the audio-process/filter-design test
  counts to seven/four.
- **BD-R2 resolved:** `f6a44010` moves arithmetic overflow to channel one and
  checks both unchanged samples and the precise fault channel. The parent reports
  mutation 13 killed: replacing deferred `bands_[c]` storage with immediate
  `frame[c]` publication makes this late-channel atomicity regression fail.
- The added resource assertion supplies otherwise complete dynamic storage but
  aliases its band scratch with the cascade's frame scratch. It checks rejection
  before output and retains the zero-strength path requiring no dynamic
  workspace. The parent reports mutation 16 killed when the cross-stage scratch
  alias check is removed.
- The moving-window case checks exact progress, unchanged static/dynamic
  histories under zero progress, and complete output/state equivalence to whole
  processing, with a bounded driver loop.

The parent additionally reports final integrations passing 76 native cases on
GCC, optimized Clang and ASan, four QEMU runtime probes, all six component gates,
and 37 FMA cases. These are supplied results, not independently rerun by this
reviewer. The 22-mutation batch is still running, with one compile-invalid
unused-parameter mutant awaiting correction; this report does **not** claim the
complete batch passed. Quiet benchmark, calibration and listening limitations
remain as recorded. This follow-up changed only the report and ran no compiler
or mutation.

## Author validation addendum after follow-up

The serialized first mutation batch killed 21 cases and rejected one compile-invalid
unused-parameter mutant. The corrected group-routing mutation then compiled and
was killed (1/1). All 22 retained compile-valid recipes are therefore killed;
the invalid compile is not counted as evidence. Restored-source GCC passes 76
native cases, CLI, footprint and three replays, with no mutation originals left.
The guarded first baselines for the three new components refused at load 15.03
(limit 1.00), after owned jobs exited; external builds were verified in other
worktrees. No benchmark ran. Detailed conditions and logs are in the
[implementation evidence](../../research/projects/contour/bass-dynamics-implementation.md).
This addendum records the author's final results, not an independent rerun.
