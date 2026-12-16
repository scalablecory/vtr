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
- Freestanding-capable libraries build without a general-purpose heap or OS threads, and
  with exceptions and RTTI through the in-tree runtime (decision 0096), which every no-OS
  image links. Each public operation
  documents what it throws and what it returns instead (its `Throws:` line and the
  README's `### Errors`); a parser of input a peer sends at line rate never throws.
- An I/O abstraction (stream, datagram, packet device, clock, memory provider) is not
  considered settled until it has a Linux implementation, a no-OS implementation and a
  simulated one, all passing the same contract test suite. An abstraction with one
  implementation is a guess.
- The commit that adds a second implementation of a concept (a host controller, a
  transport, a provider, a device model) revises the concept's header and its contract
  suite for what the second one needed. The first implementation does not own the shape.
- Before 1.0 a changed API changes its callers in the same commit. No compatibility
  layer (a deprecated alias, a forwarding header, a shim) without a named consumer
  outside the tree, which the README names.
- Every decision it forced is recorded under `design/decisions/`. A decision's status
  (proposed, accepted, superseded) lives in its record and the index
  (`design/decisions/README.md`) only: READMEs and the plan cite the number without
  repeating the status, so accepting a record changes two files (C-O7). CHANGELOG
  entries keep what was true at their release.
- Files and functions stay small enough to read whole: a source file over 1,000 lines, a
  test file over 1,500, or a function over 150 fails `tools/check.py lint` (the `size`
  check of `tools/lint/source_lint.py`, scanner `tools/size/size_check.py`). The
  outliers it held when it became a ratchet are listed in `tools/size/exceptions.json` at
  their size then; a listed one may not grow, and its entry goes when it is split. Split a
  file or function along its seams; never add or raise an entry.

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
   on a device has a bound. A drop has a counter. Exhaustion and timers follow
   "Resource policies" below.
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
8. **The code and its documents describe what is.** A stale comment or README line in
   the touched code is part of the work. History goes to the CHANGELOG and the commit
   message, not into comments, READMEs or plan text.
9. **The work deletes what it made obsolete.** The README lines, comments and index rows
   that described the old behaviour, the helper it replaced, the test of a removed path,
   and the plan text that is now history go in the same change. Nothing else in the
   process deletes.

Status vocabulary for matrices, READMEs and plan files is the one
`tools/compliance/compliance.py` checks (`VOCABULARY`): the claims `met` (a requirement
row) and `implemented` (a feature or item), both meaning all of the above; `partial:
<gap>`; `untested`; `deferred (owner, date)`; `not offered` (a boundary the README
states); `unmet` and `not done` (work owed); `deviation` (only as item 6 allows, else
work owed); `n/a` (the requirement does not apply, with the reason). A word outside the
list is an error, not a synonym. `tools/ci.sh` stages passing is necessary and never
sufficient.

## What a tick claims

A ticked plan item is a claim in the sense above and names its evidence: the test that
fails without the behaviour, or for a non-code item the file that shows it. A gap left
is an unticked sub-item under the item, never `partial:` or `untested` text under a
tick. Phase files hold open work: a finished phase's file, and the ticked body of a
phase still open, move to `plan/done/`, with a one-line stub where the body was.

Closing a phase (the owner, 2026-12-14): a phase closes when its goal is met, not when
its last item is. Its leftover items move, word for word, into the phase that will do
them (or a "Carried over" section of the next one), and the file moves to `plan/done/`.
Each closure's list (the phase, and where each leftover goes) is the owner's to approve,
as any move of scope is. A phase file with no open item is in `plan/done/`, and the
open work is the generated "What's left" section of `PLAN.md`, never a hand count. At
the move, a moved sub-item goes under a one-line bullet naming its old parent, and a
group heading left open only by sub-items that moved is ticked. "The next phase", for
carried items and review findings, is the next open phase in `PLAN.md`'s ordering
section that does that kind of work, not the next number (13h and 13j run before 11 and
12b).

## Resource policies

One policy each, so that components do not choose locally (review
2026-12-13-agent-workability, AW-25).

- **Exhaustion, by layer.** A pool or allocator that is empty returns its empty form (an
  empty lease, `nullptr`); a memory provider returns `std::expected` with its error; an
  I/O operation completes with `io::error::no_buffer_space`; a bounded container's
  `push`/`add` returns `false`. These stay values because the caller can wait or retry;
  where it cannot (a full volume, a table that must hold what was loaded) the operation
  throws `out_of_space`, and 13i's `operator new` throws `std::bad_alloc` (decision 0096
  item 4; it does not, until 13j's E8). Panic only where the bound is a sizing error the tests
  find (coroutine frame storage, the exception pool). The caller counts each exhaustion it absorbs and, if
  it retries, suspends first (CLAUDE.md, "Failures are not timeouts").
- **Timers: arming cannot fail** (decision 0093). `arm()` returns nothing, a deadline
  always arms, and a sleep completes with success or `canceled`, so the wait after a
  failure (`io::pause_until`) always waits. Code does not test for, count or recover
  from a refused timer.
- **A timer is armed and disarmed only by its own executor, on that executor's core.**
  Another core asks the owner, through a cancel source or a posted message. The heap
  checks part of this (decision 0093, "Decision"); a cross-core call on the owner's own
  heap is not checked.

## The owner's standing directions

Directions that bind every session (CLAUDE.md, "Standing directions"). Those in
`CLAUDE.md`'s "State" are not repeated: the last line waits for M5, Claude declares
milestones, open findings go into the next phase, hardware is last.

- **Protocol deviations** (2026-12-13): item 6 above. A decision record is not the
  owner's acceptance of a deviation.
- **Start the next phase right away** once work is under way, without waiting for
  sign-off (2026-12-08).
- **The delegation under the owner's goal** "Execute the plan through M5" (set again
  2026-12-13): while it is active, the lead session decides what unblocks the plan,
  scope moves and deferrals included, and records each in a decision record or
  `plan/decisions-and-risks.md` as "decided by Claude under the delegation", with no
  questions to the owner. This is item 6's exception while the goal lasts; protocol
  deviations stay outside it. A worker does not decide these: it reports them to the
  lead.
- **Ad-hoc branches** (2026-12-08, 2026-12-09): the session decides design questions
  itself and records each in the branch's plan; it still asks before pushing, merging
  or any outward-facing action.
- **The general heap** (phase 13i, 2026-12-13): its design choices are Claude's; it uses
  huge pages where the CPU supports them; it is done before any hardware work.
- **The transactional store** (phase 12e, 2026-12-13): its design choices are Claude's,
  toward performance and flexibility; the owner's own decisions are numbered in
  `design/txstore.md`; it is done before any hardware work.
- **C++ exceptions and RTTI** (the owner, 2026-12-13): vtr is designed around exceptions,
  with RTTI, in every build, used appropriately. This is not an opt-in mode. It is phase
  13j, whose E1 to E8 come before 12d's `web` (`PLAN.md`), done before any hardware
  work; its design choices are Claude's. The conventions are decision 0096: what throws
  and what stays a value (item 4), the kinds, `Throws:` lines and the README's `###
  Errors`. Every build has exceptions and RTTI (E6), and the kinds and `vtr::raise` are in
  `vtr/core/failure.hpp` (E8): new code throws. Code written before them returns
  failures as values, classified by item 4, until 13j's E9 converts it (item 22).
- **Priority** (the owner, 2026-12-14): first the hello-web demo's completion (12d's
  "hello-web, the full demo" and every dependency it needs, pulled forward), then
  everything else that happens before hardware, then actual hardware. `PLAN.md`'s
  ordering section is rewritten to it once the owner approves the reorganization
  proposal (plan/reviews/2026-12-14-plan-reorganization.md).
- **The development process** (the owner, 2026-12-14): work runs as the lead's loop in
  the `merge-worker` skill (section 0): two build-heavy `vtr-worker` agents in worktrees
  with light ones beside, each merged by the lead, each followed by a self-review whose
  lessons the lead files into the rules, the worker brief, the skills or the tool list
  (`plan/tools.md`) before the next brief. A change to the process itself is the owner's.
- **Compilers as they are** (the owner, 2026-12-14): no compiler is patched and no
  feature is proposed to a compiler project; designs work with the released toolchains
  the tree uses. A design that needs a compiler change is out of scope.
- **The heap on no-OS** (the owner, 2026-12-13): no-OS code may use 13i's heap where a heap
  fits; pools and arenas stay preferred where performance calls for them.
- **M5, M6 and M7** (the owner, 2026-12-13):
  - M6 is hardware bring-up: phase 15, Hyper-V included.
  - M7 is the clouds that need the owner's accounts: phase 14.
  - Every other phase belongs to M5 (the owner folded M5b into M5).
  - Phases 14 and 15 start only after M5, independently of each other.
  - Bring-up only. M6 is "the code is as done as it can possibly be; now turn subsystems
    on one by one on real hardware until they're all tested". Phases 14 and 15 write no
    new drivers or features.
  - Any code they need is written in M5 (13g, 13k) against QEMU or a model built from
    the best references, with the model's unconfirmed points in the README under "To
    verify on hardware".
  - Only the part of an item that needs a board moves to phase 15, and only the part
    that needs a cloud instance moves to phase 14.
  - The part of an item that needs the owner (an approval, the Windows VM, listening,
    root on the development machine) moves to phase 15's "The owner's items", so M5
    waits on nothing the owner must do (the owner, 2026-12-13). Anything Claude can do
    without root (a per-user build, unpacked -dev packages) is done, not moved.
  - The 13f, 13k and 15 boundary (the owner, 2026-12-14): a driver whose device QEMU
    models or whose registers are public is 13f's; a part known only from references
    (device trees, other systems' drivers), a board composition, a bring-up image, or a
    measurement that needs no board is 13k's; anything that needs a board, a unit or the
    owner is 15's. A README's "To verify on hardware" list is walked by phase 15, not
    filed as an item in 13f.
- **Per-request arenas** (the owner, 2026-12-13): every request or response has an
  arena, specified by the caller, for any allocation made for it, so the caller controls
  the lifetime of what it holds. `http` first (13h's caller-specified arenas item), then
  every protocol and application library that allocates per request or response.
- **Coroutine frames** (the owner, 2026-12-13): a frame carries no byte buffers or large
  tables; those come from the buffer pool or an arena. Large frames are not encouraged.
- **Pools do not limit; protocol limits do** (the owner, 2026-12-15): object pools,
  buffer pools and arenas have no ceiling of their own. Where a growing allocator exists
  they grow until the system runs out of memory; memory use is bounded at a different
  layer, by the limits that govern the work (concurrent connections, concurrent streams,
  maximum header size, body size, flow-control windows), which are configured and
  enforced by the protocol and server code. No per-protocol fixed cache sized to a guess
  (HTTP/2's frame cache, 12g (c)). Without a growing allocator a pool holds what memory
  it was given, and running dry is back-pressure, not a failure.
- **Pools take pages on demand** (the owner, 2026-12-16): buffer pools, object pools and
  arena sources get their memory dynamically from a page-level provider, "akin to
  VirtualAlloc" (reserve and commit; `mmap` hosted, the platform's memory provider with
  no OS), not from a general-purpose heap and not from backing arrays sized at compile
  time. An idle image holds what it uses, not its peak; the system page heap grows from
  the provider rather than a fixed carve at boot. Pages go back to the provider when a
  pool can return them. The work is 12g's "Pools draw pages on demand".
- **Between embedded and general purpose; machine-dependent sizes at run time** (the
  owner, 2026-12-16): an image discovers the RAM it has and fills it (a Raspberry Pi image
  is the example) as its load asks, so sizes that depend on the machine or the deployment,
  the TCP connection table among them, are run-time values, not compile-time `Limits`; a
  build may still fix one. A general page heap is a base feature beside the specific
  pools. Weigh later decisions by this: strict pay-for-use stays, but "sized at compile
  time" is not by itself a goal. Counts a server scales by (connections first) have no
  fixed ceiling in their types: "16,384 connections is very small for a modern server. We
  must support any number of connections with a runtime configured limit" (the owner,
  2026-12-16). Limits are configured, never a share of memory: "total connection count,
  and total request size, are the two limiting factors. there will be no 'connections take
  half of system memory' type limit: that is entirely unscalable with regard to balancing
  the entire system" (the owner, 2026-12-16), and the second factor is the request head:
  "the limit is 'total request headers (including request line) size'. the 'total request
  size' (content-wise) doesn't make sense to restrict because we should generally not be
  buffering content unbounded, but processing it streaming-wise". Pools grow on demand to
  what those limits ask.
- **Bodies stream; buffering is the handler's choice** (the owner, 2026-12-15): a
  request or response body is never bounded by a buffer's size. The server hands a body
  to the handler as it arrives, with the protocol's own back-pressure (TCP's window,
  HTTP/2's and HTTP/3's stream flow control) holding the sender while the handler is
  slow; whole-body buffering happens only where a handler asks for it (a typed body
  parameter read into the request arena), bounded by the configured body limit.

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
