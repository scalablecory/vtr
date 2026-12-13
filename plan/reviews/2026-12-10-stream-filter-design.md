# Independent review: connectable streaming filters for a software ZO

Index: ids `SF-`. Subject: Connectable streaming filters for a software ZO.

- Date: 2026-12-10
- Reviewed commit: `60f8d02`
- Scope: documentation/design review, not a code correctness or release review.
- Method: fresh reviewer under `.claude/skills/adversarial-review/SKILL.md`.

No streaming/audio implementation exists in the reviewed change. No code bug is
called confirmed here and no runtime tests or benchmarks were run. The findings
below are incomplete contracts or planning hazards supported by concrete scenarios.
They must be resolved and then proved against an implementation; they are not
evidence that an unimplemented library has already failed a runtime test.

## Coverage

Read in full:

- `design/streaming-filters.md` (387 lines).
- `design/decisions/0082-connectable-streaming-filters.md` (82 lines at review;
  numbered 0044 at the reviewed commit, renumbered 2026-12-11 to avoid main's mDNS record).
- `plan/adhoc/smartvektor-patents.md` (440 lines).
- `research/projects/smartvektor-components.md` (326 lines).
- `plan/rules.md` and the adversarial-review skill.

The inherited patent/review summaries were context only; no independent hardware
inspection or primary-source patent analysis is claimed by this reviewer. Parent
research is responsible for those results. Line references below apply to the
reviewed commit, not to future fixed versions. Scratch findings were retained in
`tmp/stream-filter-review-notes.md`.

## Findings

### SF-01 — High: the in-place path needs an explicit prefix-commit protocol

Evidence: `design/streaming-filters.md:155`, `:200`, `:247`, `:278`.

The general protocol promises that uncommitted output is untouched, consumed input
may be immediately reused by the caller, budget can yield between stage calls,
and failures return committed external prefixes. The proposed in-place fast path
can avoid intermediate sample buffers, but its scheduling/commit conditions are
not specified. A straightforward stage-by-stage implementation breaks those
promises even when each individual filter is in-place-safe.

Concrete trace (a design counterexample, not executed library code):

1. Caller offers aliased input/output `[1, 2, 3, 4]` to `gain(2) -> gain(3)`.
2. The runner invokes the first gain over the whole window. The buffer is now
   `[2, 4, 6, 8]`.
3. The invocation budget expires before the second gain runs.
4. Reporting `produced = 0` violates the untouched uncommitted-output promise.
   Reporting `produced = 4` exposes incomplete output. Reporting `consumed = 4`
   permits immediate caller reuse before the second gain can read the intermediates.
5. A later-stage failure after the first mutation has the same problem even if
   the budget is large enough.

The existing contract *forbids* that trace but does not yet supply an implementable
fast-path rule that rules it out. In-place safety of individual stages is not a
sufficient composed capability.

Required resolution: specify atomic end-to-end prefix/tile commitment and reserve
enough budget before mutating caller storage; or use explicitly provisioned scratch
or a more restrictive fast-path profile. Define which failures are ruled out by
preflight and how a failure inside a tile preserves output-prefix semantics.
Test yields and failures after every stage of both buffered and in-place chains.

### SF-02 — High: sample-indexed controls lack an availability/deadline contract

Evidence: `design/streaming-filters.md:148`, `:181`, `:296`; plan `:227`.

Anchoring events to input-frame indices is necessary but does not establish
partition invariance without saying when events must be supplied and what happens
when a filter has already advanced beyond an event's effect boundary.

Concrete scenario: a stage with 256 frames of lookahead accepts frames 0-511 into
its retained buffer. Later the caller submits a control event for frame 128,
before output frame 128 has become visible. Is it rejected because the input
position passed 128, applied because the output has not passed 128, or applied to
all buffered samples when processing resumes? A caller using 64-frame windows
may reach a different answer from one offering 512 frames at once. An oversampled
subchain adds ambiguity about the event's local frame boundary and effective
filter state.

Required resolution: define control submission horizon/watermark, late-event
policy, ordering and input-to-processing boundary semantics for lookahead. The
runner must not accept/advance a prefix beyond the controls known to govern it
unless that behavior is part of the explicit contract. Test identical event/input
timelines under different input/output partitions and lookahead/rate transforms.
Also define event behavior while draining after input closure.

### SF-03 — High: generic item types need a storage/lifetime restriction

Evidence: `design/streaming-filters.md:72`, `:116`, `:226`.

The framework is generic over logical-item views and uses byte-backed intermediate
storage with compacting FIFO behavior. Its proposed conformance example uses
integers, so it cannot reveal the missing constraints for nontrivial element types.
The specification does not say whether items must be trivially copyable/destructible
or whether movement/construction/destruction are explicit adapter operations.

Concrete scenario: a consumer instantiates a generic filter on an owning element
type such as a string, or an element with an internal pointer to its own storage.
Byte copying/compaction can invalidate it; default constructing or copying it may
allocate or throw. Binding raw storage does not by itself establish all contained
object lifetimes. Float32 works, but that does not prove the generic contract.

Required resolution: select an explicit first-profile type constraint (for example,
appropriate trivial value types with validated view semantics), or define the
necessary lifetime/move callbacks and their no-throw/no-allocation costs. The
planner must derive size/alignment from actual edge element types. Test/reject
nonconforming types at the concept boundary, not after a buffer corruption.

### SF-04 — Medium: readiness and capacity bounds need a formal joint guarantee

Evidence: `design/streaming-filters.md:143`, `:162`, `:232`, `:241`.

The text demands finite liveness and offers a conservative edge-size policy, but
the shape of the readiness guarantee is still unspecified. Independent minimum
input/output values are not always a sufficient pair. Likewise the producer's
"atomic output requirement" could mean a current minimum or the maximum request
over all prepared states; only the latter can justify a fixed edge-capacity bound.

Concrete counterexample to a componentwise-minima interpretation: a filter can
progress with `(input >= 4, output >= 1)` or `(input >= 1, output >= 4)`. The
componentwise minima `(1, 1)` cannot make progress. A query that returns one valid
sufficient pair is fine, but that stronger meaning is not written. A filter whose
drain atom changes from one to eight output items also invalidates a capacity
planned from only its initial request.

Required resolution: specify that a query returns a jointly sufficient demand
pair (or a bounded set of alternatives), with all demands bounded by preparation
requirements across open/finishing/drained states. State the atomic-commit and
input/output-count relation needed for the edge-capacity proof. Test a conditional
demand filter and a changing drain atom. Derive liveness for the selected serial
algorithm rather than relying only on prose that a stall becomes a contract error.

### SF-05 — High for ZO fidelity: float32 amplitude has no hardware reference scale

Evidence: `research/projects/smartvektor-components.md:16`, `:198`, `:256`;
plan `:123`, `:165`, `:343`, `:352`.

The documents correctly acknowledge missing hardware parameters and leave accepted
sample magnitudes open. They still need a concrete calibration deliverable before
claiming an implementation-ready software ZO plan. Float32 is a representation,
not a mapping to the original device's input voltage, gain mode, supply headroom,
output current or headphone load.

Concrete scenario: a nonlinear reference fitted at 0.5 Vrms and a software waveform
with peak magnitude 1.0 have no defined correspondence. Two implementations can
match the same small-signal EQ curve but enter the proposed "analog" coloration at
different music levels. Normalizing each listening clip after processing hides this
difference rather than identifying it. Even a linear reference needs declared
source/load conditions to distinguish the contour from amplifier/load interaction.

Required resolution: record a reference amplitude convention and gain-staging
procedure, hardware input/output conditions and a level-sweep protocol. Separate
small-signal transfer matching from nonlinear/load-dependent matching. If the
hardware facts are missing, label this a fidelity blocker with the exact evidence
needed; do not fill it with an arbitrary soft clipper.

This is an acknowledged open area made concrete by review, not a claim that the
plan already implemented the wrong calibration.

### SF-06 — Medium: connectable-framework success is not a software-ZO milestone

Evidence: design `:330`; research `:276`; plan `:341`, `:347`, `:352`.

The component study says to establish an executable offline reference first, while
the detailed build order starts with storage and a full generic runner. Neither
gives the hardware-reference experiment a concrete artifact, pass/fail criteria or
a gate before finalizing the EQ/default mapping. The existing plan appropriately
keeps sound-quality work open, but can still allow substantial framework scope to
solidify around an ordinary EQ without informing the original product target.

Concrete scenario: the synthetic rate/window contract suite, cookbook EQ tests,
and all standalone-library gates pass; bass/treble defaults are chosen from generic
shelves. Nothing in those results establishes the desired original-ZO character,
even though the framework and generic EQ are useful and correct.

Required resolution: make the offline circuit/reference and identification work a
named early design deliverable, with provenance/uncertainty, representative curve
and level-sweep data, and comparison artifacts. Keep independent acceptance for
framework correctness, linear contour matching and owner-selected character. The
generic framework may progress in parallel, but it must not close the software-ZO
goal or freeze the preset model on the basis of infrastructure tests.

## Status consequences and follow-up

No phase/milestone status change is requested and no implementation item should be
ticked. The existing completed documentation-study checkboxes are reasonable as
records that documents were produced; they do not establish a complete validated
design. Add SF-01 through SF-06 to the active branch's work items and resolve their
contracts before calling the plan implementation-ready. The owner determines
acceptance of architecture/scope decisions.

This report is to be committed before fixes. Fixes should cite these IDs, update
the specification/plan, and later add tests that demonstrate the concrete failure
scenarios against the actual implementation. No design or plan fixes are part of
this review commit.

## Independent re-review addendum — 2026-12-10

Reviewed the parent's revised `design/streaming-filters.md` and decision 0082
against `e0a90d8`, including the subsequent explicit final-context query and
queued-event cancellation additions. These revisions were working-tree changes
when inspected. This addendum records independent documentation review, not an
implementation release gate or acceptance of the architecture on the owner's behalf.

### SF-01 through SF-04: documentation resolutions

- **SF-01:** the specification now prohibits whole-window stagewise mutation
  followed by a yield before the rest of the chain. It requires a complete
  pre-reserved atomic tile in caller-provided workspace, or a genuinely total
  fused end-to-end operation. It distinguishes those capabilities from individual
  in-place flags and `noexcept`, and keeps failure-prefix behavior explicit.
- **SF-02:** control publication now has a monotonic exclusive
  `controls_known_until` horizon, explicit `need_control` backpressure, atomic
  publication, rejected late events and retained associations through lookahead.
  It defines ramp behavior during drain. Previously queued events beyond the real
  final-input position are explicitly canceled and cannot trigger on synthetic tail
  positions. This closes the two timing ambiguities identified during re-review.
- **SF-03:** the initial buffered profile now restricts items to opted-in,
  relocation-safe trivial value types, rejects arbitrary owning objects, and
  requires real object lifetime establishment and actual layout/alignment accounting.
  Semantic no-self-reference requirements are distinguished from what concepts can
  mechanically check.
- **SF-04:** readiness now means a jointly sufficient demand pair bounded over
  all reachable lifecycle states, including the largest drain atom and short final
  input. The query explicitly receives offered capacities and `more`/`final`
  context. Copying, scans, event handling and nested scheduling consume work credits;
  required minimum budgets are reported rather than hidden.

These address the identified specification gaps at the documentation level. No
material new contradiction was found in this re-review. The corresponding code,
conformance tests, liveness/capacity proofs, allocation/footprint checks and numerical
equivalence evidence remain absent and **untested**. No runtime completion claim
can be inferred from this addendum.

### Independent circuit/reference and source check

Read `research/projects/smartvektor/ideal_circuit.py` and
`research/projects/smartvektor-hardware.md`; visually inspected the local patent
Figure 3 image and read the extracted paragraphs 0038-0045. Independently checked:

- The drawing's A1/rheostat connection is before C1. X1's output is directly wired
  to its inverting input; the ideal follower deduction is correct. R5 connects the
  ideal output nodes and changes their currents rather than this ideal voltage
  response. Finite output impedance/current limits are explicitly outside that model.
- The input divider includes C1/R1 loading; the secondary feedback path contains
  C3 in series with R3 parallel to C6; the output contains C2 and resistive R2.
- The third-order DC rejection and first-order eventual high-frequency roll-off
  follow for the stated positive finite components. These are asymptotic deductions
  about the ideal depicted circuit, not measurements of a product or guarantees
  for its audible band.

Ran `python3 research/projects/smartvektor/ideal_circuit.py`: all three research
tests passed. The 1,400 comparisons reported worst relative discrepancy
`2.65e-13`; the hypothetical loading counterexample reported `3.536 dB`.
The two formulations agree numerically under their shared ideal-model assumptions;
this does not recover a production BOM, identify nonlinearity or validate a
discretized software implementation.

Independent source reading found and the parent corrected the missed RMAA setup:
the int64 ZO 2.3 review specifies Xonar D2 line-out to line-in, a **75 ohm load**,
and 24-bit/48 kHz testing. Calibration voltages and response normalization are still
unknown. The corrected text also says the gain traces overlap *as displayed*,
without claiming a known level-alignment procedure. The patent's paragraph 0038
connection wording conflicts with Figure 3; the reference now explicitly follows
the drawing rather than presenting the source as unambiguous.

Mirrored manufacturer manuals independently support distinguishing original ZO
bass-contour control, ZO 2.3 contour plus gain/volume, and ZO FS independent
bass/treble settings. The software two-tone default is an owner-requested extension,
not evidence that the original/2.3 had those controls. Mirror/source confidence and
missing production-chip/board evidence are stated. Exact original-ZO fidelity and
the cause of the desired character remain unresolved; SF-05/SF-06 cannot be closed
as hardware-validation claims by these mathematical/source checks alone.
