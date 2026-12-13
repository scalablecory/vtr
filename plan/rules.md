# Rules that apply to every phase

## Standing quality bar

The owner's direction (2026-12-12) is that work on this repository must be of
production-grade quality. This applies to the implementation, its API, verification
tools and completion claims. Experimental release/API status does not lower that
bar. Research and intermediate work may be committed, but remain explicitly
partial until the promised behavior is supported by appropriate evidence.

Before implementation, review a concrete caller and define the supported domain,
state transitions, failure behavior and measurable acceptance criteria. Validation
must cover the behavior the application relies on, including transitions and
adverse combinations, rather than only individual primitives. Passing gates and
large test counts do not substitute for coverage of those criteria. Missing
verification is incomplete engineering work, not automatically a future enhancement:
missing artifact, failure or lifecycle evidence remains incomplete work.

An intentional capability boundary, such as no lookahead or no limiter, can be
appropriate. Document and test the supported behavior and the consequences of that
boundary. Do not silently narrow the owner's requirements, treat a hazardous
missing mechanism as an optional feature, or impose unrelated optional features
as a condition of quality. Scope changes and deferrals still follow the owner's
authority below. A blocked check is reported as blocked; other feasible checks
continue, including sample-based artifact analysis on a busy machine.

## Library obligations

A phase is done when its exit criteria hold, not when its code exists. For every library a
phase delivers:

- It builds, tests and benchmarks on its own, outside the full tree.
- It has a documented public API, an ownership and cancellation contract, and a standalone
  example.
- Its dependencies obey the dependency rules: no platform imports in portable code, no cycles,
  nothing unrelated pulled into a minimal consumer.
- It has a pay-for-use contract and tests for it: minimal-profile binary footprint, `sizeof`
  and alignment of hot types, allocation counts, and inactive-feature cost.
- Hosted builds pass under ASan and UBSan, and TSan where threads are involved. Parsers and
  untrusted-input paths are fuzzed.
- Freestanding-capable libraries build without exceptions, RTTI, a general-purpose heap or OS
  threads.
- An I/O abstraction (stream, datagram, packet device, clock, memory provider) is not
  considered settled until it has a Linux implementation, a no-OS implementation and a
  simulated one, all passing the same contract test suite. An abstraction with one
  implementation is a guess.
- Every decision it forced is recorded under `design/decisions/`. A decision's status
  (proposed, accepted, superseded) lives in its record and the index
  (`design/decisions/README.md`) only: READMEs and the plan cite the number without
  repeating the status, so accepting a record changes two files (C-O7). CHANGELOG
  entries keep what was true at their release.
- Files and functions stay small enough to read whole (a soft rule, review
  2026-12-11-navigability): a source file over 1,000 lines, a test file over 1,500, or a
  function over 150 gets a warning from `tools/check.py lint` (`tools/size/size_check.py`).
  It never fails lint or the gate. The outliers of 2026-12-11 are listed in
  `tools/size/exceptions.json` at their size then and warn only when they grow; split a
  file or function along its seams rather than raise its entry.

## What "implemented" means

"Implemented", "met" and "done" mean completely implemented and robust for the stated
scope. They are claims about behaviour under every input and failure the scope allows, not
about the path the M1 application happens to exercise. A feature, a compliance-matrix row
or a plan item gets one of these words only when all of the following hold:

1. **Complete.** Every MUST and every state and branch of the mechanism is present. A
   mechanism with a missing part is `partial`, with the gap named on the same line. There is
   no "met more conservatively" and no "met" for half of a requirement.
2. **Both sides of every interaction are tested.** The peer that accepts and the peer that
   refuses (a zero-window probe byte that is acknowledged, and one that is not); in order
   and out of order; the first use and the ten-millionth (counters, windows and sequence
   arithmetic at the limits of their types).
3. **Every failure of every resource is handled and tested.** For each thing the code
   acquires or waits on (pool buffer, queue slot, timer, socket operation, device
   register): what happens when it is exhausted, fails once, fails forever, or is cancelled
   at each `co_await`. A retry loop suspends on every failure, not only on timeout. A wait
   on a device has a bound. A drop has a counter. A deadline that could not be armed is an
   error, not a missing timeout.
4. **Evidence is a test that fails without the behaviour.** The row or item names the
   test. Before claiming it, break the behaviour (or check the test against the unfixed
   code) and see the test fail. A claim with no such test is `untested`, never `met`.
5. **Nothing deferred leaves a hazard.** Deferring a mechanism does not allow shipping the
   half that depends on it (setting DF without path MTU discovery). Make the remaining
   behaviour safe, or list the hazard under "Known hazards" in the library README.
6. **Deferral is the owner's decision.** The implementer proposes a deferral or deviation;
   only the owner accepts it, and the record carries the owner's approval and date. A
   decision record written and accepted in the same session by the implementer is a
   proposal.
   Protocol deviations (the owner, 2026-12-13): none on output. On input, a specific
   deviation is acceptable where strictness would break compatibility with real peers,
   named in its matrix row with the peers it serves. Any other `deviation` row is work
   to fix. A requirement that a later RFC formally updates (RFC 6633 on Source Quench)
   is not a deviation: its row cites the update. A Best Current Practice (BCP) is
   generally a valid reason to deviate (RFC 7126, BCP 186, on dropping source-routed
   datagrams); the row names the BCP.
7. **Someone who did not write it has attacked it.** Before a phase or milestone is
   declared, the code (not the checklist) is reviewed in a fresh session with the brief
   "find what breaks this", and each finding is fixed or deferred by the owner.
8. **Comments and documents say what the code does.** A stale comment or README line in
   the touched code is part of the work.

Status vocabulary for matrices, READMEs and plan files: `implemented` (all of the above),
`partial: <gap>`, `untested`, `deferred (owner, date)`, `not offered`. `tools/ci.sh`
stages passing is necessary and never sufficient.

## External test evidence

The owner (2026-12-11): "there should be a review of tests used by other projects. we can
fill in tests to match the totality of all of them. we can also bring in known good
test/torture suites. we should have things tested against real peers like curl." Written
up as GAP-35 to GAP-37 in `plan/reviews/2026-12-11-gaps/09-testing.md`; adopted as rules
by Claude under the delegation (2026-12-11).

1. **A protocol library is not `implemented` without external evidence.** That means
   three things:
   - **A behaviour checklist.** It comes from surveying the tests of the established
     implementations (GAP-35). It is kept beside the compliance matrix, and no row says
     `untested` without a reason.
   - **The known suites.** The conformance and torture suites for its protocol (GAP-36)
     pass, or each of their failures is listed as a finding.
   - **A real peer for each role it plays.** Each peer (GAP-37) is a cell of a peer
     matrix. None exists yet: phase 12c's external-evidence item writes it first.

   Libraries declared before this rule have catch-up items in phases 10 to 13. Until those
   are done they stay as declared, and the gap is not hidden.
2. **Each external suite or peer has a decision record.** The record says what the tool
   is, its licence, how it is pinned and fetched, and that it is a development tool that
   never links into a library.
3. **A failure found by an external suite gets a test of our own.** That test reproduces
   the failure without the suite, so the regression stays covered when the suite does not
   run.
4. **We take a test's idea, never its code.** Using the idea is free. The other project's
   test source is not copied, and test vectors come in only under their licence, with the
   source recorded.

## Release labels

Releases before a library meets the full independent release criteria are labeled
experimental; one that meets them for its milestone's scope is labeled preview (decision
0003). Libraries on the M1 path were built to a correct, tested subset first; phase
6b (M1b) finishes them to these rules for the M1 scope, and phase 9 and later extend that
scope. A phase is not marked done while any of these rules is unmet for a library it
delivers; an exception needs the owner's approval and is recorded in the status table.
