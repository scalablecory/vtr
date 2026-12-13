# Contour artifact API: independent pre-implementation review

Index: ids none. Subject: The Contour artifact API, before implementation.

- Date: 2026-12-12
- Baseline: `c36ec58e`; proposed artifact API document read before runtime changes
- Scope: API/acceptance design, not approval of an implementation or measured audio quality
- Owning plan: [smartvektor-patents](../adhoc/smartvektor-patents.md)
- Proposal: [artifact API](../adhoc/smartvektor-patents-artifact-api.md)
- Method: `.claude/skills/adversarial-review/SKILL.md`, fresh reviewer session

The proposal has a sound separation between measurement, optional runtime mechanisms
and subjective voicing. Its lifecycle and numerical contracts still have the gaps
below. Resolve these in the proposal before implementing the affected runtime APIs.
These are incomplete contracts and plausible hazards, **not confirmed new runtime
bugs**: the proposed components do not exist yet. Existing source behavior cited
below was traced directly; no executable repro, build, mutation or measurement was
run in this read-only review.

## Findings

### ART-API-R1 — High: cancellation during a fade has no audio contract

**Locations:** proposed API lines 80–87; existing test-only
`tests/audio-model/crossfade_filter.hpp:139`.

The proposal explicitly leaves warm-up/fade cancellation unspecified. Releasing
the target immediately while preserving the source histories is implementable,
but an interior fade can then jump from a mixture to the source on the next frame.
For opposite-polarity banks at the midpoint, the mixture can be approximately zero
while the continuing source is large. Calling this cancellation cannot imply
artifact-free continuation. The older drain hook concerns the end of a stream;
it is not an audio-continuation cancellation design.

**Required resolution:** choose an explicitly discontinuous immediate abort, a
fade-back that retains the target borrow until completion, or distinct APIs for
these behaviors. Define idle, warm-up, first/interior/last fade frame, failed state
and repeated cancellation results. A synchronous immediate cancellation cannot
both release the target now and use it for a subsequent fade-back. Define when
`active_bank()` and borrow authority change, independently of request admission.

**Acceptance scenarios:** opposite-polarity and high-gain banks, cancel at each
boundary, then continue with different windows/budgets; compare the exact declared
trajectory and target-release point. Verify that cancellation does not recover a
sticky failed source by silently resetting it.

### ART-API-R2 — High: candidate reset and configuration equivalence use different possible control states

**Locations:** proposed API lines 57–60 and 72–78;
`audio_dynamics/processor.hpp:114`, `control.hpp:108`.

Admission resets the candidate. Dynamics reset restores both current and target
controls from the prepared configuration and clears the pending ramp. A caller
can currently bind a candidate, call `set_controls()`, then request a transition;
the apparent requested target is discarded by that reset. An equivalence check
performed against the candidate's pre-reset live controls can therefore return a
no-op for a request that would have different controls after actual admission.
Comparing only coefficients/gain/current controls/map also omits controller timing,
threshold/knee/range/floor, and the proposed bypass policy.

**Required resolution:** define transition equivalence against the complete future
processing law **and the candidate's admission/reset basis**, including section
order, strength/gain, all prepared controller parameters, effective group mapping
and control defaults. Explicitly state whether pre-admission setters are discarded
or supported through an alternative preparation API. Specify which banks' pending
ramps prevent a no-op, and order no-op detection before any candidate reset. A
no-op must leave the candidate's state untouched and retain the old active plan
borrow exactly as the proposal already says.

**Acceptance scenarios:** same coefficients with different timing/curve/bypass
settings; same live controls but different prepared defaults; a pending ramp on
either bank; candidate histories containing sentinel values; repeated unchanged
requests while the source is excited. Include shared read-only plans/maps and
separate equivalent value copies.

### ART-API-R3 — High: bank readiness and wrapper ownership need explicit recursive lifecycle rules

**Locations:** proposed API lines 55–65 and 80–87;
`audio_process/cascade.hpp:179`, `audio_dynamics/processor.hpp:40`,
`contour/dynamics.hpp:10`.

Existing cascade lifecycle can be open while its borrowed dynamics processor has
already failed independently. `processor::bound(channels)` tests binding/channels,
not sticky failure, and `dynamics_stage::validate()` uses that query. Thus “ready”
cannot be inferred from these existing checks alone. Preserving an excited source
precludes resetting it merely to erase this ambiguity. The proposal also does not
state whether the wrapper itself can be copied/moved, whether a successful rebind
releases an existing target, or whether rebinding while busy/failed is allowed.
Copying a borrowing wrapper would allow two drivers to mutate the same banks.

**Required resolution:** define recursive readiness or explicitly document accepting
a sticky-failed child and its first-process failure. Make wrapper copy/move and
rebind rules explicit. State whether `active_bank()` exposes a mutable pointer only
as a lifetime token: obtaining it must not authorize prohibited processing/reset.
Provide a lifecycle table covering unbound, idle, warming, fading and failed,
including admission, bind, reset, cancel and unbind from each state. Decide whether
candidate failure can be recovered by the admission reset or is rejected.

**Acceptance scenarios:** source open with failed child, failed target, self-target,
two distinct cascade objects sharing a node, busy rebind, invalid rebind preserving
all old borrows, release/reuse of the old bank after successful publication, and
compile-time checks of the chosen wrapper copy/move policy.

### ART-API-R4 — Medium: the double-output specialization needs its own numeric and compatibility boundary

**Locations:** proposed API lines 34–40 and 86–87;
`audio_process/cascade.hpp:253`, `:275`, `:281`.

The existing bank rejects values exceeding float maximum before publication. Merely
changing its output span and final cast to double leaves that guard in place and
does not provide the intended ability to mix binary64 banks before one float32
conversion. Conversely, allowing arbitrary output template arguments creates an
unreviewed integer/extended-precision conversion API. “Double input/output aliasing”
also obscures that the proposed input remains float32.

**Required resolution:** restrict the output type to the supported float/double
choices. Specify that the double bank accepts finite binary64 output beyond the
float32 range, while the wrapper checks its final mixed frame against float32
range before publishing any channel. Preserve existing float behavior, member
call/array-to-span compatibility, progress aggregate shape, footprint and exact
in-place semantics. Reject any float-input/double-output byte overlap, including
the same starting address. State whether both banks are evaluated/fault-checked at
zero-weight endpoints; do not accidentally hide failed arithmetic with a zero
weight. Define faults originating in wrapper mixing/final conversion without
inventing a misleading source/target-bank cause.

**Acceptance scenarios:** an individual bank over float32 range whose attenuated
mixture is representable, final mixture overrange in only the last channel,
binary64 bank arithmetic overflow, both endpoints, overlapping mixed-width spans,
legacy source callers and unsupported output types.

### ART-API-R5 — Medium: conflict checks need an explicit region and customization contract

**Locations:** proposed API lines 62–64;
`audio_dynamics/processor.hpp:19`, `:58`; `audio_process/serial.hpp:25`.

The underlying dynamics conflict model distinguishes shared read-only plan/map
storage from exclusive object/workspace storage. A passive blanket `aliases()`
query does not encode that distinction. The wrapper introduces its own object and
two scratch views; these must conflict with both banks, all nested stages and
each other. Current cascade storage checks do not describe the cascade object's
own region. “Serial stages support cross-bank queries” also leaves unspecified
how custom stages that implement only the existing minimal stage protocol are
handled. Conservative equivalence fallback alone does not solve missing conflict
introspection.

**Required resolution:** enumerate read-only versus exclusive regions; include
wrapper and bank objects, nested borrowed node objects, plans, maps, coefficients,
all workspace and both input/output windows. Allow shared immutable storage while
rejecting either direction of read-only/exclusive overlap. Require an explicit
transition-capable stage concept/customization or reject unsupported stages at
compile time; never treat unavailable introspection as “no conflict.” Keep legacy
non-transition cascade custom stages usable.

**Acceptance scenarios:** writable-to-read-only overlap in each direction, shared
immutable plans/maps/coefficients, wrapper scratch over bank/node objects, scratch
views overlapping each other, source/target serial chains sharing a later child,
and a minimal legacy custom stage that remains valid outside the wrapper.

### ART-API-R6 — Medium: meter no-overflow is not yet an accuracy or atomicity contract

**Locations:** proposed API lines 91–100.

Scaled accumulation avoids square overflow but does not establish signed mean/DC
accuracy under cancellation or RMS accuracy over long, strongly varying streams.
“All inputs checked” and “counts cannot wrap” do not say whether count exhaustion,
invalid caller-owned state, or a calculation failure in a later channel can leave
earlier channels updated. The source sample type, empty query results, peak
definition, signed-zero policy and reset/rebind behavior are not stated.

**Required resolution:** define supported input type(s), finite-value domain,
absolute sample peak, strict `abs(x)>1` counting, count width/exhaustion error,
empty-meter results and reset/state lifetime. Preflight every channel's state and
capacity before frame mutation; either compute safely by construction after that
or stage all fallible updates. Specify sticky/nonsticky error behavior and
consumed/produced accounting. Set mean/RMS absolute/relative error budgets against
an independent higher-precision reference, including cancellation and long runs;
report a sum/mean accuracy limitation honestly if a bounded-cost algorithm has one.

**Acceptance scenarios:** alternating maximum floats, tiny values following huge
values, cancellation with a small known DC term, subnormals, positive/negative zero,
exactly unity/next float above unity, last-channel NaN/corrupted state, count at
maximum before a frame, zero-channel/short-storage/alias rejection and query/reset
before any sample. Failed frames must not partly advance channels.

### ART-API-R7 — Medium: baseline selection must lead to a versioned artifact acceptance domain

**Locations:** proposed API lines 104–112; investigation plan lines 40–62.

Deferring final spectral budgets until a calibrated baseline is appropriate. The
next step must still distinguish intended ringing/control products from unwanted
artifacts, and distinguish a finite search's coverage from a guarantee over every
accepted parameter. Existing timing, Q, level and gain surfaces permit extreme
valid combinations; common-rate defaults alone cannot close that obligation.

**Required resolution:** before tuning, retain an auditable table of metrics,
units/normalization, reference convergence/error floor, parameter/level/event
domain, expected intentional behavior, acceptance threshold and worst-case fixture.
Cover bypass policy interactions with live punch ramps and structural identity
paths; compare tracking against an independent tracked reference using the same
actual float32 input. Separate hard invariants from empirical ceilings and from
subjective preferences. Do not describe a sample maximum as a reconstructed peak
or a high-rate-model difference as aliasing without matching response/delay.

**Acceptance scenarios:** analyzer calibration deliberately fails for known added
DC, spurs, alias products and endpoint discontinuities; seeded search/refinement
retains provenance and worst cases; rerendered fixtures preserve frame-indexed
events under backpressure. A report that lacks these budgets remains partial,
even when ordinary functional gates pass.

## Proposed resolutions received during review

The implementation author proposed these changes after receiving early findings;
they have been reviewed as design choices, not verified as code:

- Preserve the candidate's pre-bound histories and pending live targets at
  admission, with no implicit reset. The caller chooses a cold bind or externally
  warmed candidate. This removes R2's reset-default ambiguity. Equivalence must
  still cover the entire processing law; unchanged requests explicitly ignore
  candidate history, preserve source history, and leave the candidate untouched.
- During warm-up/source-only publication, cancel immediately without target work.
  After interior fade publication, `cancel(N >= 2)` fades back from the last
  published target weight to exact source while retaining both borrows until
  successful endpoint publication; repeated requests are busy. This addresses
  R1 if boundary/failed-state behavior and exact sample scheduling are stated.
- Add recursive ready/healthy predicates to dynamics, stage chains and banks;
  do not reset the excited source. Preserve float behavior while permitting any
  finite binary64 result in double-output banks. These address the core of R3/R4;
  the remaining lifecycle/compatibility/fault cases above still need contracts.
- Restrict meter input to float32; use double Neumaier sums and squared sums with
  uint64 counts. Since `UINT64_MAX * FLT_MAX^2` is far below `DBL_MAX`, valid
  accumulation need not overflow even without a scaled RMS algorithm. Reject
  invalid input/state and counter exhaustion before any channel update, with
  explicit nonsticky errors. Proposed RMS/normalized-DC error budget is `2e-12`
  against independent long-double references. Define the normalization denominator
  and near-zero error metric before this becomes an executable R6 criterion.

These resolutions are suitable directions. Finding IDs remain open until the API
document incorporates their full contracts and subsequent implementation supplies
the named acceptance evidence. This report deliberately retains the original
proposal's shortcomings so their reasoning is reviewable before fixes.

## Read scope and limits

Read in full: the proposed artifact API and investigation plan; `CLAUDE.md`,
`plan/rules.md`, the new-library and adversarial-review skills; all current public
headers in `audio-process`, `audio-dynamics` and `contour`; and the existing
test-only `crossfade_filter.hpp`. Test names were searched for orientation, but
test bodies, dependency implementations, build tooling and previous artifact
results were not audited. This is not a full independent code review of those
libraries and does not repeat their earlier review/test claims.

No runtime edits, executable probes, builds, measurements, mutations or commits
were performed. The review report is the only file written by this reviewer.

## Status disposition

The artifact API remains **partial: lifecycle, equivalence, numeric and meter
acceptance contracts unresolved** until ART-API-R1 through R6 are incorporated.
The independent measurement harness/baseline can proceed without those runtime
choices. ART-API-R7 remains an explicit completion gate after baseline calibration
and before tuning/claiming artifact-quality coverage. Carry every unresolved
finding into the owning ad-hoc plan; do not leave it only in this report.
