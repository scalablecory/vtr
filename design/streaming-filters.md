# Connectable streaming filters

Design proposal, 2026-12-10. Decision [0045](decisions/0045-connectable-streaming-filters.md).
No API below is implemented or compiled; names are illustrative. The first real
consumer is the parametric EQ/ZO-inspired enhancement described in the
[ad-hoc plan](../plan/adhoc/smartvektor-patents.md).

## Goal and component boundaries

Compose stateful transformations in code as naturally as SoX effects, with explicit
progress, bounded memory and streaming behavior. Preserve vtr's independent packages,
freestanding support and strict pay-for-use. A filter need not be an audio effect,
need not consume and produce equal counts, and need not know the whole stream.

Proposed components:

| Component | Responsibility | Dependencies |
| --- | --- | --- |
| `stream-filter`, `libraries/core/stream-filter`, `<vtr/stream_filter/...>`, `vtr::stream_filter` | Typed filter concepts, progress/window protocol, serial planning and synchronous execution | `workspace`, standard freestanding facilities; no audio/math/executor |
| `workspace`, `libraries/core/workspace` | Checked byte-size/alignment layout and binding | Standard facilities; no allocator/provider |
| `audio`, `libraries/media/audio` | Float32 frame views and audio format descriptors | Standard facilities |
| `audio-process`, `libraries/media/audio-process` | Adapt the generic protocol to audio frames, rates, time mapping and control events | `stream-filter`, `audio`; no second scheduler |
| `parametric-eq`, `smartvektor` | EQ implementation/default controls; enhancement policy/composition | Audio adapter and independently shipped filter/design/control primitives |

The generic library is a transformation protocol, not a new I/O abstraction.
It never reads a device, waits, owns a coroutine or accesses an OS. Sources/sinks
are driven by caller code or separate adapters. Existing `async-io` continues to
own asynchronous operations and their leases. A synchronous processing call may
borrow spans only until it returns. Any adapter that suspends must retain the
appropriate ownership outside that call under decision 0011.

## Composition model

Prefer a statically typed serial chain. A composable chain is itself a filter,
so callers can nest a prepared subchain without changing the protocol. Compile-time
port/view compatibility and preparation-time format checks reject bad connections.
No implicit resampling, channel conversion, clipping, normalization or level matching.
Conversions and protection are ordinary, explicitly connected filters.

Illustrative compositions, not current API:

```cpp
auto spec = connect(
    input_gain(-6.0),
    parametric_eq(zo_default_controls()),
    output_meter());

// An independently usable subchain, if these optional effects are selected:
auto texture = connect(upsample<2>(), waveshape(curve), downsample<2>());
```

Effects selected in code determine capabilities and linked code. Runtime spans of
band specifications determine how many selected bands exist. Supporting an
arbitrary configured count does not require a variant containing every effect or
a function-pointer call for every sample. No fixed 32-step control quantization.

Proposed first implementation scope is complete serial transforms, including
count-changing and buffering stages in the contract tests. The design reserves
multi-input/output ports but does not claim a DAG scheduler exists. A runtime
heterogeneous filter reference may later be a separate explicit per-block adapter;
it must use caller-owned objects/tables and expose dispatch/storage costs.

For a future split/join extension: a split keeps data until each branch has consumed
it; a slow branch backpressures the split. A join must explicitly select zip,
concatenate, mix or another policy, with format/time alignment and shorter-input
EOF rules. Mixing needs an explicit latency compensator when paths differ. Cycles
must be rejected unless represented by an explicit bounded delay and a scheduler
designed for feedback. The initial serial planner does not silently admit them.

## Logical items, views and formats

The generic protocol counts logical input and output items in their respective
domains. A view adapter provides count/subview access and format compatibility.
For a simple scalar filter this may be `span<const T>` and `span<U>`; for audio
one logical item is a complete sample frame across channels, not one scalar float.
Planar/interleaved layouts require explicit view adapters. Input/output counts
cannot be used as byte offsets without checked layout conversion.

Initial buffered-profile items are implicit-lifetime, trivially copyable and
trivially destructible values with no address identity, self-relative pointers or
resource ownership (SF-03). Arithmetic/enumeration/byte types can opt in by default;
aggregate frames require explicit semantic opt-in in their view/item traits.
Owning strings and arbitrary C++ objects are rejected, not byte-relocated. A
concept can check triviality but cannot prove the no-self-reference rule; that
rule is part of the opt-in contract. Binding starts typed object lifetimes with a
toolchain-supported freestanding operation, not merely a cast of byte memory.
Queue compaction uses valid overlap-safe relocation of these opted-in values.
Size, alignment and stride come from the actual edge type/layout. Rich object
lifecycle adapters would be a separate profile, with explicit costs and tests.

Each filter describes its input/output formats and any count/time relationship:
one-to-one, exact rational ratio with retained phase, or bounded data-dependent.
The audio adapter provides sample rates, channel layout and time-axis meaning.
Do not use floating rounding independently for each resampling block: retained
phase makes count/position behavior independent of caller partitions.

EQ supports float32 I/O throughout 10,000-192,000 frames/second. Generic filters
do not inherit this audio-specific restriction. A fixed-ratio oversampling stage
can have a higher internal rate than the EQ's external-rate range; that rate must
be explicitly supported by the selected internal kernels.

## Preparation and caller-owned storage

Separate immutable configuration/planning, mutable retained state, edge buffers
and temporary workspace. The caller can put these in one aligned backing region
or separate regions using the reported layout. All operations, including sizing
and planning, are allocation-free; allocator callbacks do not satisfy the contract.

Illustrative lifecycle:

```text
requirements(specification, processing_bounds) -> sizes + alignments or error
caller provisions memory
prepare(specification, bounds, caller_plan_memory, caller_setup_scratch) -> plan
bind(plan, caller_state_memory, caller_edge_memory, caller_run_scratch) -> stream
process windows repeatedly
finish/drain, or reset/abort
unbind; caller may reclaim memory after references are no longer used
```

The query reports plan bytes, setup scratch, retained state, intermediate storage,
run scratch and required alignment. It includes stage descriptors, transition
state and internal lookahead/delay. Byte bounds depend on stage counts, formats,
sample rates, hard window limits and the chosen maximum invocation quantum.
Stack-local scalar temporaries are allowed; configuration-sized hidden stack
arrays and unreported large stack workspaces are not.

Use the same checked layout description for sizing and binding. Overflow, invalid
alignment, unsupported format, insufficient regions and forbidden aliasing are
errors before a usable stream is returned. Binding establishes object lifetimes
in supplied memory and unwinds any partial initialization without allocating.

Preparation snapshots the configuration it needs into caller-provided plan memory
or declares immutable borrowed dependencies explicitly. No pointers to temporary
builder expressions survive. Active instances keep stable addresses and exclusive
state access; views/handles can move only without relocating the referenced state.
Immutable prepared data may be shared across independent instances; mutable state,
edges and scratch may not be concurrently shared.

Connecting an already bound mutable instance twice is an error, not an implicit
clone or fan-out. A copied configuration may prepare independent instances with
separate state. A prepared chain keeps its stage/edge layout fixed until an
explicit reconfiguration; mutable graph edits cannot race a processing call.

Parallel instances can share a prepared plan with different backing state. Serial
stages may reuse scratch only after its previous user's call returns and only when
no retained state aliases it. The planner reports that reuse; persistent buffers
are never treated as scratch. No lazy cache, implicit pool, reference counting or
heap fallback.

## Report the window and advance it

Two queries serve different purposes:

1. **Preparation requirements:** hard maxima, minimum atomic output capacity,
   retained history/lookahead bounds, processing quantum and supported formats.
2. **Next-window requirements:** non-mutating query returning a *jointly sufficient*
   input/output demand pair for the current lifecycle state, the required control
   watermark (when controls are selected), minimum work credits for progress and
   preferred batch size (SF-04). Supplying that pair with its control coverage and
   sufficient budget must permit item progress or a finite lifecycle transition.
   Independent minima from different alternatives cannot be combined: if a stage
   can use (4 input, 1 output) or (1 input, 4 output), (1,1) is not a valid demand.
   A stage may choose a different sufficient pair based on offered capacities.
   The query receives offered input/output capacities and `more`/`final` context,
   so it can describe short-final-window progress without mutating the stream.

For an already-drained stream the query returns terminal readiness, with no
input/output/control demand or minimum work needed. It does not promise fresh
progress from a demand pair. Unbound/failed streams report their state/error;
only an open/finishing stream returns a progress-making demand. Querying any of
these states remains non-mutating and allocation-free.

All next-step demands are bounded by preparation-time maxima over *every* reachable
open/finishing state, including the largest atomic tail output and final-short-input
mode. The producer capacity bound is the maximum required output space for a
progress-making invocation, not its initial request or its usual batch size. A
state machine must distinguish demands that change on input closure. With `final`,
it cannot demand additional real input beyond the offered final suffix.

Window requirements distinguish consumed history already represented in retained
state, unconsumed input still owned by the caller, and future lookahead. The input
view of a call contains the next unconsumed logical prefix; it does not contain
previously consumed history. A windowed algorithm may copy accepted items into its
declared retained buffer. Alternatively it may leave an overlap unconsumed and ask
for more input. It never retains a pointer into an ephemeral call view.

The caller advances input by exactly `consumed`, makes output prefix `produced`
visible downstream, preserves the unconsumed suffix, and supplies another window.
All committed output is written within that prefix; the uncommitted output suffix
is untouched. Even partial input acceptance transfers no ownership of the caller's
underlying memory: the processor has completed any required copy/state update by
return, so consumed input can immediately be reused.

Requirements expose a *hard* upper bound on a window needed to make progress,
not just a preferred block size. Data-dependent algorithms must publish finite
storage and progress bounds for the prepared configuration, or preparation rejects
them for this bounded streaming profile. Arbitrarily long silence cannot force
accumulation of the entire input.

## One bounded processing primitive

Proposed shape, pseudocode rather than a final C++ declaration:

```text
step(input_view, output_view, input_end, work_budget)
  -> report { consumed, produced, reason }
  or failure { consumed, produced, error, stage_location }

input_end = more | final
reason    = need_input | need_output | need_control | yielded | done
```

`consumed` and `produced` may differ; either can be zero. A call may consume input
without immediately producing output, or produce retained output without consuming
new input. Count bounds and report consistency are runtime-validated by the chain.
A reason describes what stops further progress *after* the reported prefix, not
whether the call performed any work.

| Reason | Meaning and caller action |
| --- | --- |
| `need_input` | Another logical input item/window is needed; retain the suffix and obtain input, or mark it final. The query reports a satisfiable minimum within the preparation bounds. |
| `need_output` | More output capacity is needed; deliver the written prefix and supply capacity at least the reported minimum. No overwrite/drop to make room. |
| `need_control` | Input would advance beyond the published control watermark; provide the governing events or extend the known-empty horizon. Extra audio input cannot fix this blockage. Absent when the control capability is unselected. |
| `yielded` | Budget for this invocation is exhausted; resume the same state/windows later. This is a scheduling boundary, not an end or filter reset. |
| `done` | Final input has been accepted and the declared tail is complete. The same call may have produced the final output prefix. |

An empty input span with `more` is not EOF. An empty output span is not permission
to discard output. `step` may make bounded state-only progress, but cannot return
indefinite success without consumption, production or a finite lifecycle transition.
Repeated unchanged blocked calls do not mutate state or add noise. A stage that
requests input after its final input has been accepted violates the contract.

Each stage call has a prepared maximum quantum and a documented cost bound. The
chain charges stage work, scheduler visits/readiness queries, event handling and
FIFO copy/compaction work against `work_budget`; it stops with
`yielded` instead of monopolizing the audio callback. Work budget is not a
wall-clock deadline guarantee: each selected kernel still needs measured costs.
Budget zero returns immediately without mutation. Internal scheduling must not
retry an unchanged blocked stage in a busy loop.

A stage exposes a conservative credit cost for a proposed quantum; the runner
reserves it before the call. Credits are portable bounded-work units, not CPU
cycles. Bulk copying is charged by logical items/bytes, not as one constant-cost
operation. Large scans/compactions must be subdividable or require a published
minimum budget. Queries report that minimum so a too-small budget cannot look like
a permanently broken filter. Numerical kernels with iterative work publish their
own finite bounds. Merely counting calls while allowing unbounded work inside a
call would not establish bounded processing.

Nested subchains share the same work-budget accounting; they do not receive a
fresh full budget on each visit. A scheduler iteration either commits item
progress, performs a bounded lifecycle transition, returns a blockage/error, or
uses budget and yields. A stage may not report fictitious internal progress to
avoid the no-progress check. Forward progress of arbitrary user code cannot be
proved by a C++ concept; each implementation must pass the conformance suite.

## Backpressure and serial scheduling

Use demand-driven, iterative scheduling, not recursive pull calls on the C++ stack.
First try to empty the downstream-most ready stage. If it needs input, walk
upstream; after producing that input, revisit downstream. Never consume indefinitely
from the external source while the final sink/output window is blocked.

Both an input-driven caller (feed available input and deliver output) and an
output-driven caller (request output and obtain input on demand) use this same
primitive. Convenience drivers must not introduce a second EOF/buffering model.
No implicit source callbacks run from inside a numerical filter.

Each edge is a bounded caller-backed FIFO with read/write cursors. The initial
implementation may use a compacting contiguous FIFO to satisfy contiguous-window
filters. Wrapped two-segment views are an optional optimization, not an implicit
requirement on every kernel. Compaction is explicit bounded copying, measured and
accounted for; in-place fast paths are not promised for all chains.

Preparation must choose edge capacity sufficient for the consumer's maximum
required input window and producer's atomic output requirement. A conservative
initial policy can reserve the sum of those quantities, checked for overflow, and
clamp each invocation to that edge's available capacity. Smaller capacities require
an explicit liveness argument. Do not guess a global buffer size or apply an LCM
of every preferred block size. Filter contracts must provide enough information
to validate finite progress; opaque effects without such bounds are unsupported
by this profile.

If a chain is stalled, return the actual external blockage (input, output or
selected control horizon).
If no external action can unblock it within the prepared bounds, report a stage
contract/capacity violation rather than `need_input` forever. Failures name the
stage/edge and report external consumed/produced counts. Counters used for lifetime
positions are checked before wrap; their exhaustion is a defined error.

In-place safety of individual stages does not establish composed prefix safety
(SF-01). Never mutate a whole caller window with stage A and then yield before B.
The general aliased-input/output route uses a caller-provisioned tile workspace:
copy a tile, process the complete chain there, then commit the final tile. Reserve
enough credits for that tile's work and commit before starting it; otherwise yield
without accepting or changing it. Stages in this specialization are one-to-one
and complete a tile per call, without intermediate need-input/output/yield states.
A failure can leave internal state changed and mark the chain failed, but cannot
expose a partially transformed tile in caller output. Report actual input accepted
into private storage and prior fully committed output; reset/abort is required.

A truly no-tile-workspace specialization is permitted only for fused item/frame
processing whose complete end-to-end operation is total on the prevalidated input
domain and cannot fail or yield between first mutation and commit. Preflight all
format/control/capacity errors before mutating the item. Do not infer this capability
from `noexcept` or individual in-place flags. Otherwise use the tile/buffered path.
Thus some compatible chains can avoid sample intermediates, but arbitrary EQs
are not promised scratch-free in-place execution. Out-of-place input is never
modified. Partial overlap is rejected unless explicitly supported. Both paths
must match numerically and preserve control timing; bypass does not silently
change latency or reset state.

## End, drain, reset and failure

The `final` marker refers to the end of the entire offered input view. On partial
consumption the caller resubmits the remaining suffix with `final`. The stage
latches input closure only when that final view has been fully accepted, including
an empty final view. The stage must handle a short final window even if it is
smaller than its usual minimum: declared padding/truncation rules apply. Padding
generated internally is not counted as real input consumed.

Lifecycle: unbound -> open -> finishing -> drained. Failure is sticky until reset
or rebind. After input closure, calls with empty input drain retained output/tails;
new nonempty input is rejected. Once drained, empty calls report `done` with zero
counts. Output FIFO data must be delivered before EOF propagates to the next stage.
Each downstream filter receives final input exactly once in its logical timeline;
the whole chain is done only after the final FIFO and final filter are drained.

An IIR has no exact finite mathematical tail. The audio configuration must select
a finite tail policy (explicit truncation, bounded tolerance with a hard maximum,
or no appended tail), publish its consequences and test the end transition for
clicks. No infinite draining and no undocumented fixed padding. Reset discards
state/queued data and starts a new epoch; it is not a synonym for finish/drain.
Abort similarly permits deliberate discard, reports that choice, and adds no fade
or synthetic samples unless a separate selected effect requests them.

Errors detected before processing (invalid view/format/capacity) commit nothing.
A processing failure returns valid external prefix counts; earlier upstream input
may already have become queued internal data. The chain is not transactionally
rolled back. Do not report zero consumption if input was accepted before failure,
or ask the caller to replay it. Uncommitted queued data is discarded only by the
explicit reset/abort recovery rule. Stage implementations must likewise return a
failure with committed counts rather than hide partial writes in a bare error.

## Time, controls and reconfiguration

The generic engine tracks local item positions, not wall-clock time. The audio
adapter maps positions to sample frames and reports buffering latency, lookahead,
rate ratio, output duration and tail independently. Serial latency is composed in
time units/through rate mappings, not by adding frame counts at different rates.
Frequency-dependent group delay is an effect characteristic, not FIFO latency.
Data-dependent duration changes require a declared mapping or explicit unknown
result; never invent a constant ratio.

Controls are explicit caller-provided events anchored to a stage's input-frame
timeline, with stable order for simultaneous events. Anchoring alone does not
establish partition invariance: control availability must also be specified (SF-02).
For a controlled stage the caller publishes a monotonic exclusive watermark
`controls_known_until`: all events below it have been supplied, including the
knowledge that no event occurs at other covered positions. Do not accept audio
past that horizon; report `need_control`. A static uncontrolled configuration
has no event queue/watermark state or per-item control checks.

An event for frame k governs that frame at input acceptance and the relevant
subsequent state transition; the stage preserves its association with retained
lookahead data. It cannot reinterpret already accepted frames using a later knob
value. Events arriving behind the accepted-input frontier or previously published
watermark are rejected without changing the accepted timeline, even if output
for those frames is still buffered. A UI schedules at the earliest admissible
future position and can query its resulting latency. Rate-changing boundaries use
explicit stage-local frame/time mappings, not callback timestamps or fresh per-block
rounding. Causally equivalent partitions use the same event order and coverage.

Publishing events is an allocation-free bounded operation. Validate and reserve
queue space before advancing its watermark; an unsuccessful publication changes
neither events nor coverage. Capacity for pending events, transition state
and any two-instance crossfade is included in preparation. Invalid or over-capacity
updates return an error, not an allocation or silent event drop. Coefficient design
may be prepared outside processing, but every path remains allocation-free.

During drain no new input-timeline events are accepted. The last accepted target
settings and already-started ramps continue under the declared tail policy, with
control evolution advancing once per synthesized processing frame. A filter that
needs independently automated tail/output-domain events must expose that additional
timeline explicitly; it is not inferred from a closed input stream.
Previously queued input events at or beyond the real final-input position are
canceled deterministically when input closure is latched, with cancellation
reported by the selected control adapter. Synthesized tail positions never
activate those events just because their numerical indices would match.

Same-format parameter updates can run through a stage's declared smoothing/state
transition policy. A format/topology/window-capacity change requires a new prepared
configuration. First validate it against available capacity; no active-state mutation
on a rejected update. Then explicitly choose drain-and-rebind, reset-and-rebind,
or a supported preprovisioned state migration/crossfade. Queued frames cannot be
reinterpreted with a new sample rate or channel layout. Configuration epochs
distinguish reset/rebind timelines. No automatic locks or concurrent mutation:
the caller serializes processing and updates; an event-queue adapter is separate.

## Diagnostics and the first EQ

The engine does not silently sanitize, denoise, dither, clip or change floating-point
modes. Each numerical stage states finite-input limits and its invalid-sample
policy; selected fault containment may report/reset a failed stage. Optional
meters/counters are explicit filters or compile-time policies, without mandatory
global logging or telemetry. Error location and progress reports remain available
without meters. Character/noise validation follows the plan's required artifact
inventory and owner-selected "more analogy" sound target.

The first integrated chain uses float32 EQ input/output, the built-in bass/treble
configuration, continuous strength and extensible bands/controls. Causal IIR-only
EQ proposes a minimum of one new frame, no lookahead, retained per-channel filter
state, and zero additional buffering latency. It exercises the generic contract
without imposing an FFT window, lookahead limiter or resampler on every consumer.
Those other stage shapes still have synthetic conformance tests before the
framework can claim support for them.

## Acceptance evidence and build order

0. Establish the named offline circuit/reference and identification artifacts in
   `research/projects/smartvektor-hardware.md` and `smartvektor/ideal_circuit.py`
   (SF-05/SF-06). Separate framework correctness, contour/phase matching, calibrated
   level/load behavior and owner-selected character acceptance. Infrastructure
   work may progress alongside research but cannot freeze or validate the ZO model.
1. Specify and test `workspace` checked sizing/binding.
2. Implement `stream-filter` contracts and a complete typed serial runner. A
   non-audio integer transform example proves independence from audio/math/I/O.
3. Test identity, map, consume-only progress, buffered burst output, a finite
   lookahead stage, deterministic 2:3 rate conversion and a finite-tail stage.
   These synthetic transforms are contract peers, not a substitute for an EQ.
4. Add the `audio` views and `audio-process` adapter, then the independently shipped
   kernels/design/control libraries, parametric EQ and SmartVektor composition.
5. Compare the real EQ through the runner with direct kernel execution and an
   independent numerical reference. Meet the artifact/character acceptance criteria.

Shared conformance tests must cover:

- Random valid input/output partitions, one-item windows, huge caller windows
  split at the prepared maximum quantum, and sample-indexed control events.
- Need-input/output, no-progress calls, bounded yielding, backpressure, partially
  consumed final windows, short EOF windows and tails. Prove no duplication/loss.
- Terminal requirements queries and repeated empty `done` calls; failed/unbound
  queries must not revive a stream or invent an unsatisfiable demand.
- Empty chains, one stage, nested chains, many runtime bands and mismatched formats.
- Count-changing chains where intermediate buffers fill, final output arrives
  after external input is exhausted, and different stage quanta disagree.
- Sizing overflow, exact/short/misaligned memory, alias rules, object lifetimes,
  initialization failure, sticky failure after partial progress and recovery.
- A deliberately nonconforming stage (oversized counts, impossible demand,
  false progress) producing a bounded contract error instead of a hang.
- Zero allocation across query/prepare/bind/process/update/drain/reset/unbind;
  no configuration-sized stack spill, no locks and no unselected feature cost.
- Stable memory use for arbitrarily long streams, checked timeline overflow,
  reset/rebind epochs and failed format/capacity updates.
- Buffered and in-place fast paths, numerical/partition equivalence and optional
  adapter absence by footprint/symbol checks.
- SF-01: yield/failure after every stage of an aliased gain chain; no intermediate
  tile becomes visible or outlives the caller's borrowed view.
- SF-02: 256-frame lookahead with an event at frame 128 under 64/512-frame input
  windows, identical coverage, rejected late events and closure/drain behavior.
- SF-03: compile-time rejection of owning/nontrivial items, opt-in aggregate frame
  relocation, alignment and actual object lifetime checks.
- SF-04: alternative sufficient pairs (4,1)/(1,4), a drain atom growing to eight
  items, compaction charged by size and nested shared-budget yielding.

All shipped components need their own release gates, examples, benchmarks,
freestanding probes, sanitizer coverage and independent review. An asynchronous
source/sink adapter, if introduced, must separately satisfy the repository's
Linux/no-OS/simulated I/O contract requirements. Benchmarks report copies, state
bytes, calls and throughput at representative band/channel counts and 10-192 kHz;
no real-time claim from an unmeasured generic abstraction.

## Research basis

- [SoX public interface](https://raw.githubusercontent.com/chirlu/sox/master/src/sox.h):
  effect flow callbacks expose input/output counts, drain separates EOF completion,
  and effects record minimum input. This supports explicit progress/context fields.
- [SoX effects-chain implementation](https://raw.githubusercontent.com/chirlu/sox/master/src/effects.c):
  chain execution uses intermediate buffers and allocates them internally. vtr
  instead requires caller-provided memory and a bounded externally driven step.
- [GStreamer transform design](https://gstreamer.freedesktop.org/documentation/additional/design/element-transform.html):
  explicit format/size negotiation and distinct in-place/out-of-place contracts
  inform preparation and alias rules. Its buffer-pool machinery is not imported.
- [FFmpeg buffer-sink API](https://ffmpeg.org/doxygen/trunk/group__lavfi__buffersink.html):
  separates temporary lack of available output from final EOF. vtr additionally
  separates output backpressure and bounded scheduling yields.

Read 2026-12-10. These are conceptual references, not runtime dependencies or code
to copy. The proposal's particular API, scheduler, storage layout and performance
remain unimplemented and untested.
