# Phase 12m: APIs from their examples (M5c)

Added on 2026-12-23 with phase 12l, at the owner's request (quoted in full in
`plan/phase-12l-usage.md`): "for the ones where that isn't the case, we should put them
into a new phase for improving the APIs itself from the perspetive of a shippable highly
concise and understandable example."

Claude's reading: this phase takes each component that 12l graded "informed demo" and
reshapes its API until the example 12l wanted to write is the example it can write. The
example comes first, as a specification, as the collector's source does in 12i. Placement
is milestone M5c, decided by the lead (12l says why).

**Reached when** every component 12l graded "informed demo" has met the rubric of 12l
(regraded shippable, with its guide and examples rewritten to the new API), or has an
open item here that the lead closed with the reason, recorded in its guide's "Where it
stands".

## How each item runs

1. **The target example.** Written in the component's `examples/`, as its author would
   want to write it: 12l's first program and the real-world tasks, with no friction from
   12l's list. It is compiled and run in a test only once the API supports it.
2. **The API change, measured.** Each friction is closed in the library, with the
   project's invariants kept: pay-for-use (`footprint.py diff` on the programs that use
   the component and on one that links it without the changed part), no buffer waits
   (decision 0124), errors by decision 0096, three implementations of an I/O
   abstraction. A change to a public API's shape that other components share (an I/O
   concept, the executor, the error kinds) gets a decision record first.
3. **Callers converted** in the same batch: other components, the platforms, hello-web,
   the collector, the twins. The component's CHANGELOG names each breaking change.
4. **Regraded** by 12l's rubric. The guide and examples are rewritten to the new API, and
   the grade in 12l's index (libraries/USAGE.md) changes.

Work is batched by area, as in 12l. A batch starts once 12l's batch for that area has
graded its components. Batches whose components share an API (the web stack, the network
stack) go together.

## Items

- [ ] One item per component 12l grades "informed demo", added by 12l's batch, holding
      its friction list (each friction the example line that shows it and the rubric
      point it breaks) and the target example's path.
