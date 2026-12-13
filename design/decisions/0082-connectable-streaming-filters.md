# 0082: Connectable streaming filters with caller-owned storage

- Status: proposed
- Date: 2026-12-10
- Phase: none; ad-hoc `research/smartvektor-patents`
- Governs: none cited

## Context

The owner requested connectable streaming filters, like SoX effects expressed in
code, with the parametric EQ as the first consumer. Existing requirements include
float32 audio, 10-192 kHz, queried moving-window needs, no internal allocation,
caller-supplied storage and independently shippable primitives. See the
[plan](../../plan/adhoc/smartvektor-patents.md) and
[design specification](../streaming-filters.md).

## Alternatives

1. A sample-in/sample-out function composition: cheap, but cannot express unequal
   rates, lookahead, buffered output, backpressure or tails without a second model.
2. A generic lazy C++ range pipeline: attractive syntax, but ordinary iterator
   contracts do not state bounded storage, partial block progress or EOF draining.
3. An allocating runtime effect graph, like a full multimedia engine: flexible,
   but introduces runtime dispatch, memory ownership and scheduling costs even
   for a small static EQ chain; conflicts with the requested allocation contract.
4. A coroutine/async-I/O filter for every stage: composes I/O, but forces frames,
   cancellation and scheduler dependencies into pure arithmetic kernels.
5. A typed synchronous block/window protocol with a bounded serial runner and
   separate audio/I/O adapters (proposed). More explicit lifecycle/planning work,
   but one contract handles both causal EQ and bounded buffering/rate changes.

## Decision

Propose `stream-filter` in `libraries/core/stream-filter` with matching include
directory/namespace `stream_filter`, depending on checked `workspace` facilities.
Its contracts are generic over logical-item views. It has no audio, math, OS,
allocator, executor or coroutine dependency. New generic math remains in separate
libraries; EQ/SmartVektor depend on them.

Use explicit consumed/produced counts with `need_input`, `need_output`, selected
`need_control`, `yielded` and `done` outcomes. Report both static memory/window
bounds and jointly sufficient next-step demands, covering every lifecycle state.
Final-input handling and tail draining are explicit; retain filter state between
calls without retaining borrowed call buffers. Sizing and the entire lifecycle
are allocation-free. Return partial external progress even on processing errors.

Prefer typed serial composition, with each chain also satisfying the filter
contract. Prepare compatible formats, bounded edge capacities and state layout;
then run a demand-driven iterative schedule under a caller-supplied work budget.
No implicit conversion, clipping, dither or asynchronous execution. In-place
specialization requires end-to-end prefix commitment, pre-reserved work and either
caller-backed tile workspace or a genuinely total fused operation. Individual
in-place flags alone are insufficient. Buffered edges initially admit explicitly
relocatable trivial value items; arbitrary owning objects are not supported.

Sample-indexed controls additionally require an explicit published availability
watermark and rejection of late events; otherwise lookahead and varying block sizes
could change the effective automation. Work credits cover scans, copying and
nested scheduling, not just the count of kernel calls.

`audio-process` becomes the domain adapter for frame/format/time/control semantics,
not a competing chain scheduler. The EQ/ZO-inspired enhancement is the first real
consumer. Runtime heterogeneous dispatch, DAGs and async I/O are separately selected
extensions with explicit contracts/costs; the proposed initial implementation does
not claim those features. The specification records constraints for future joins
and splits so the serial protocol does not accidentally promise unbounded queues.

## Consequences

- General filters can ship/use independently of the first audio application.
- Users control all memory, stage counts and scheduling. No hidden whole-stream
  pass, thread, reference count, heap allocation or mandatory I/O runtime.
- Buffered serial execution pays for edge storage, cursors and scheduling per
  selected stage/block; window compaction can copy. These costs must be measured.
  A declared one-to-one in-place chain may avoid intermediate sample buffers;
  this optimization is not promised for arbitrary effects.
- Count-changing/buffering stages need truthful finite demand and progress bounds.
  The framework cannot infer liveness for arbitrary opaque code. Protocol-violation
  checks and bounded yielding prevent silent infinite retry loops.
- No zero-latency or click-free claim for arbitrary filters: latency, tails and
  state transitions remain explicit stage properties with audio validation.
- This record remains a proposal until accepted by the owner; no library is
  implemented or released by this documentation change.

## Evidence

The [specification's research basis](../streaming-filters.md#research-basis)
records SoX flow/drain and buffer scheduling, GStreamer transform/size negotiation,
and FFmpeg temporary-unavailability/EOF semantics, read 2026-12-10. Existing vtr
decision 0009 supports separate components and static composition; 0011 separates
asynchronous buffer ownership; 0035 fixes new component naming. No performance,
runtime correctness or acoustic claim has yet been tested.
