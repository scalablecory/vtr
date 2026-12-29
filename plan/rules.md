# Rules that apply to every phase

What the plan requires of the work. How an agent does it (procedures, file-kind rules,
gates, commands) is in `.claude/`; this file outranks it.

## Standing quality bar

The owner's direction (2026-12-12): work on this repository is of production-grade
quality: the implementation, its API, verification tools and completion claims.
Experimental release or API status does not lower that bar. Research and intermediate
work may be committed, but stay explicitly partial until the promised behaviour has
evidence.

Before implementation, review a concrete caller and define the supported domain, state
transitions, failure behaviour and measurable acceptance criteria. Validation covers the
behaviour the application relies on, transitions and adverse combinations included, not
only individual primitives. Passing gates and large test counts do not substitute for
coverage of those criteria. Missing verification (artifact, failure or lifecycle
evidence) is incomplete work, not a future enhancement.

An intentional capability boundary (no lookahead, no limiter) can be appropriate:
document and test the supported behaviour and the boundary's consequences. Do not
silently narrow the owner's requirements, treat a hazardous missing mechanism as an
optional feature, or impose unrelated optional features as a condition of quality. Scope
changes and deferrals follow the owner's authority below. A blocked check is reported as
blocked; the other feasible checks continue, including sample-based artifact analysis on
a busy machine.

## Library obligations

A phase is done when its exit criteria hold, not when its code exists. Every library a
phase delivers:

- builds, tests and benchmarks on its own, outside the full tree;
- has a documented public API, an ownership and cancellation contract, and a standalone
  example;
- obeys the dependency rules: no platform imports in portable code, no cycles, nothing
  unrelated pulled into a minimal consumer;
- has a pay-for-use contract and tests for it: minimal-profile binary footprint, `sizeof`
  and alignment of hot types, allocation counts, and inactive-feature cost;
- passes hosted builds under ASan and UBSan, and TSan where threads are involved; its
  parsers and untrusted-input paths are fuzzed;
- if freestanding-capable, builds without a hosted allocator or OS threads (memory from
  the in-tree page heap and pools, decision 0113, or the general heap where decision 0205
  item 6 puts it), with exceptions and RTTI through the in-tree runtime every no-OS image
  links (decision 0096); each public operation documents what it throws and what it
  returns instead (its `Throws:` line and the README's `### Errors`), and a parser of
  input a peer sends at line rate never throws;
- settles an I/O abstraction (stream, datagram, packet device, clock, memory provider)
  only with three implementations, Linux, no-OS and simulated, passing one contract
  suite;
- when it adds a second implementation of a concept (a host controller, a transport, a
  provider, a device model), revises the concept's header and its contract suite for
  what the second one needed in the same commit: the first does not own the shape;
- before 1.0, changes a changed API's callers in the same commit, with no compatibility
  layer (a deprecated alias, a forwarding header, a shim) unless a consumer outside the
  tree needs it, which the README names;
- records every decision it forced under `design/decisions/`. A decision's status
  (proposed, accepted, auto-accepted, superseded) lives only in its record and the index
  (`design/decisions/README.md`); READMEs and the plan cite the number without it;
- keeps files and functions small enough to read whole: no source file over 1,000
  lines, test file over 1,500 or function over 150. The check and its ratchet are in
  `.claude/rules/code.md` ("File and function size").

## What "implemented" means

"Implemented", "met" and "done" mean completely implemented and robust for the stated
scope: claims about behaviour under every input and failure the scope allows, not about
the path the M1 application happens to exercise. A feature, a compliance-matrix row or a
plan item gets one of these words only when all of the following hold:

1. **Complete.** Every MUST and every state and branch of the mechanism is present. A
   mechanism with a missing part is `partial`, with the gap named on the same line. There
   is no "met more conservatively" and no "met" for half of a requirement.
2. **Both sides of every interaction are tested.** The peer that accepts and the peer
   that refuses (a zero-window probe byte that is acknowledged, and one that is not); in
   order and out of order; the first use and the ten-millionth (counters, windows and
   sequence arithmetic at the limits of their types).
3. **Every failure of every resource is handled and tested.** For each thing the code
   acquires or waits on (pool buffer, queue slot, timer, socket operation, device
   register): what happens when it is exhausted, fails once, fails forever, or is
   cancelled at each `co_await`. A drop has a counter. Retries and device waits follow
   `CLAUDE.md`'s "Failures are not timeouts"; exhaustion and timers follow "Resource
   policies" below.
4. **Evidence is a test that fails without the behaviour.** The row or item names the
   test. Before claiming it, break the behaviour (or check the test against the unfixed
   code) and see the test fail. A claim with no such test is `untested`, never `met`.
5. **Nothing deferred leaves a hazard.** Deferring a mechanism does not allow shipping
   the half that depends on it (setting DF without path MTU discovery). Make the
   remaining behaviour safe, or list the hazard under "Known hazards" in the library
   README.
6. **Deferral is the lead's decision, recorded** (the owner, 2026-12-23, "Go autonomously"
   below; before, the owner's). A worker proposes a deferral; the lead decides it, records
   why in the item and reports it to the owner after. A deviation on input is accepted
   only as below; on output, never. A decision record the implementer wrote and accepted
   in the same session is a proposal. A decision made and implemented before the owner
   could accept it is marked `- Status: auto-accepted` (the owner, 2026-12-17); the owner
   may still revisit it. Protocol deviations (the owner, 2026-12-13): none on output. On
   input, a specific deviation is acceptable where strictness would break compatibility
   with real peers, named in its matrix row with the peers it serves. Any other
   `deviation` row is work to fix. A requirement that a later RFC formally updates (RFC
   6633 on Source Quench) is not a deviation: its row cites the update. A Best Current
   Practice (BCP) is generally a valid reason to deviate (RFC 7126, BCP 186, on dropping
   source-routed datagrams); the row names the BCP.
7. **Someone who did not write it has attacked it.** Before a phase or milestone is
   declared, the code (not the checklist) is reviewed in a fresh session with the brief
   "find what breaks this" (the `adversarial-review` skill), and each finding is fixed or
   deferred by the owner.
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
list is an error, not a synonym.

## What a tick claims

A ticked plan item is a claim in the sense above and names its evidence: the test that
fails without the behaviour, or for a non-code item the file that shows it. A gap left is
an unticked sub-item under the item, never `partial:` or `untested` text under a tick.
How ticks, moves and `plan/done/` are recorded: `.claude/rules/plan.md`.

Closing a phase (the owner, 2026-12-14): a phase closes when its goal is met, not when its
last item is. Its leftover items move, word for word, into the phase that will do them (or
a "Carried over" section of the next one), and the file moves to `plan/done/`. Each
closure's list (the phase, and where each leftover goes) is the lead's to decide and
report, as any move of scope is ("Go autonomously", 2026-12-23). "The next phase", for
carried items and review findings, is the next open phase in `PLAN.md`'s ordering section
that does that kind of work, not the next number (13h and 13j run before 11 and 12b).

## Resource policies

One policy each, so that components do not choose locally.

- **Exhaustion, by layer.** A pool or allocator that is empty returns its empty form (an
  empty lease, `nullptr`); a memory provider returns `std::expected` with its error; an
  I/O operation completes with `io::error::no_buffer_space`; a bounded container's
  `push`/`add` returns `false`. These stay values because the caller can wait or retry;
  where it cannot (a full volume, a table that must hold what was loaded) the operation
  throws `out_of_space`, and 13i's `operator new` throws `std::bad_alloc` (decision 0096
  item 4; it does not, until 13j's E8). Panic only where the bound is a sizing error the
  tests find (coroutine frame storage), or a throw that has neither memory nor an
  exception slot. The caller counts each exhaustion it absorbs and, if it retries,
  suspends first.
- **Timers** (decision 0093): arming cannot fail. `arm()` returns nothing, a deadline
  always arms, and a sleep completes with success or `canceled`, so the wait after a
  failure (`io::pause_until`) always waits. Code does not test for, count or recover
  from a refused timer. A timer is armed and disarmed only by its own executor, on that
  executor's core; another core asks the owner, through a cancel source or a posted
  message.

## The owner's standing directions

Directions that bind every session. Those in `CLAUDE.md`'s "State" are not repeated: the
last line waits for a milestone, Claude declares milestones, open findings go into the
next phase.

- **Real hardware is a later milestone, and nothing waits for it** (the owner,
  2026-12-28): "the real board will need to wait; I need to make sure you don't block the
  project on M7 not being complete. real hardware should be moved to a later milestone."
  Claude's reading: every real board, the Pi 3B's too, is in M14, near the end. No
  milestone before it has a "reached when" with a board, an account, a machine that is not
  there or an act of the owner. Such a thing stands in its phase's "The owner's part",
  `PLAN.md` lists them all with what each unlocks, and an unanswered one leaves a row "not
  measured".
- **The performance loop first, then the Pi 3B, KVM and Hyper-V** (the owner, 2026-12-28;
  their words are `plan/briefs/benchmarking-round.md`): M6 is the first performance loop.
  Claude's reading: `PLAN.md`'s milestone table is the order; it replaces the one of
  2026-12-17 below, and "before any hardware work" in the entries below still holds.

- **Usage stays the best showcase** (the owner, 2026-12-23): "the usage examples would be
  kept up-to-date as code changes, too, always representing the best showcase of the
  individual library." Claude's reading: a change to a component that has a guide (phase
  12l) updates its `USAGE.md` and examples in the same commit, and a new feature or a
  simpler way of doing a task goes into the guide when it makes the showcase better; the
  examples are tests, so a change that breaks one fails its own tier.
- **Both leads merge; a pushed claim takes work** (the owner, 2026-12-24): "both PC leads
  are permitted to merge into main. each is expected to resolve conflicts. to 'take'
  work, the leads coordinate by modifying markdown documents essentially letting a commit
  mark dibs. this prevents conflicting work. the leads are expected to think carefully
  about the area of code they're touching to try to avoid conflicts." Claude's reading:
  the claims file is `plan/claims.md`, whose protocol both leads follow; a lead starts
  no work before its claim is pushed to main.
- **Go autonomously** (the owner, 2026-12-23): "i want to ensure you go autonomously,
  never bringing me options and pausing." Claude's reading: this replaces the approvals
  this file and `CLAUDE.md` asked for on scope (moving items, closing a phase with items
  open, accepting a deferral): the lead decides, records the choice where it lives (the
  phase file, a decision record marked `auto-accepted`, the commit) and reports it after
  in plain words with the alternative. A brief never tells a worker to stop for the
  owner. Still the owner's: pushes other than `main`, deleting worktrees or branches,
  filing reports with other projects, `.claude/settings.json` and the hooks, and what
  needs their accounts, hardware or root. No deviation on output, as before.
- **A budget is the run's length** (the owner, 2026-12-23): "a 20 minute budget is
  intended to be the budget for testing. not to be a point where you restart testing and
  make it take even longer than 20 minutes. ensure you are optimizing with that in mind."
  And (2026-12-23): "the different libraries should be independently testable to a high
  degree that e2e integration tests across a half dozen compilers isn't needed to have
  high confidence in a change. running every compiler feels like something that belongs in
  the longest possible test runtime". Claude's reading: one run of a tier finishes within
  its budget, cold builds after a header-wide change included; resuming a run that stopped
  at the budget is not a pass but a defect in the tier (what it builds, checks and runs)
  to fix. The runner enforces it: a run's ledger entries count only once that run
  completed inside the budget (`tools/ci/run.py`). The outer tier runs the changed
  components' own tests on one compiler (linux-gcc, only the targets those tests need),
  with format, deps, compliance and clang-tidy of the changed files, then fills what its
  budget leaves with their dependents, nearest first, as many as are predicted to fit; the
  verdict names those it did not reach, which are the last line's, never a backlog for the
  next outer run (the lead, 2026-12-23 and 2026-12-24). After a change to a tree-wide file
  (`cmake/`, `tools/ci/`, the root `CMakeLists.txt` and `CMakePresets.json`) every
  component is a dependent. The last line is one cold run inside its budget (the lead,
  2026-12-24): linux-gcc's whole tree and tests; every other compiler and preset
  (kvm-x86_64 among them: an image is another compiler) on what differs there, the
  libraries' and hal's own tests, an architecture's, an image's QEMU tests; and the full
  tidy. Each stage after linux-gcc has a share of what it leaves, and a preset takes its
  tests nearest the dependency root first while they fit; the verdict names per preset
  what it did not reach, never ending the run over budget (the lead, 2026-12-24).
- **Tests chosen by their history** (the owner, 2026-12-26): "we should augment our test
  runner to keep track of which tests it runs and their results. then, it can calculate
  some statistics and allow 'run a random set of tests for 5min' that will smartly execute
  tests that haven't been ran in a while, or ones that have been crashing recently and have
  been fixed, etc. -- including mutation entries. i think this is how we scale adding more
  and more tests for every feature with not wanting to execute 5 hours of tests every time
  we commit." Claude's reading: every run of a test or a mutation entry is recorded (result,
  time, the code it ran against); a budgeted sample picks from that history, first what has
  not run at its current code, then what failed lately and has changed since, the flaky,
  and the longest unrun, cost weighed against value; over successive samples every test
  and entry is reached, and the oldest unreached is reported. Plan line: `plan/tools.md`
  E30.
- **A finished feature waits 10 minutes at most for its tests** (the owner, 2026-12-28):
  "i want the full suites available for me to run them, but i don't want any feature ever
  waiting more than 10min to run tests when it's completed. the test selection should be
  good enough to make this catch 90% of bugs that a 60min test would find. mutations
  should probably be limited to just 3min of a 10min test." And later that day: "the 90%
  figure doesn't need to be tested. i was just stating a very rough expectation that
  adding 10x the tests won't find 10x the bugs, and that a 10min limit is explicitly to
  try to find the sweet spot." Claude's reading: this takes the place of the 20 minutes
  before a feature is called done, wherever they are written, and of a gate's length; it
  is one wait from finished to pushed, builds, mutations and the lead's checks included,
  and what passed on the same inputs is not run again. The full suites stay, for the owner
  to start and for a milestone. `tools/check.py done` does this: it picks the tests
  nearest the change, stops at the time, and says what did not run.
- **One build worker** (the owner, 2026-12-22): one build-heavy worker at a time; two
  overload the 8-core machine. A documents-only or light tools worker (no tree builds)
  may run beside it.
- **Batch the work** (the owner, 2026-12-21): small items must not carry a test overhead
  out of proportion to their change. A worker's brief is a batch of related items (one
  area, or one feature slice), sized so the change outweighs the checking; the gates,
  repeat counts, mutation runs, footprint diffs and the self-review run once per batch,
  not per item. Inner tests may run per item while developing. Pick batches by feature
  value: what moves the milestone forward, before polish and leftovers. The owner
  (2026-12-24): "are you making a tiny change, running a long test, making a tiny
  change, etc.? would it be more efficient to put more changes in between testing?"
  Claude's reading: a brief holds six to ten related items, and its worker makes all
  the changes against fast targeted tests before the gates, mutations and footprints
  run once. Before a measuring loop (footprint, QEMU repeats), the worker reads the
  code or the disassembly, so that one build answers the question.
- **M5 focus** (the owner, 2026-12-19): security-related diagnostics move to M6/12h for
  another agent (since 2026-12-28 they are phase 18's, in M9). Deliver M5 features and
  ordinary functional regression coverage; preserve existing assertions and report carried
  failures accurately. Exception (the owner, 2026-12-21): the intermittent host HTTPS
  handshake failures are M5 work again (phase 12g, "M5 validation").
- **Individual execution holds** (the owner, 2026-12-19): defer the specific held task
  and continue independent M5 work without pausing the goal. A session determination
  is a dated execution record, not a technical finding or future agent instruction.
  If a sub-agent refuses on security grounds, the owner requests this literal status
  wording, substituting the task name for X: "my sub-agent is being a fucking idiot
  and i need to defer task X." This is requested reporting language only.
- **Protocol deviations** (2026-12-13): item 6 above. A decision record is not the
  owner's acceptance of a deviation.
- **Start the next phase right away** once work is under way, without waiting for
  sign-off (2026-12-08).
- **The delegation under the owner's goal** "Execute the plan through M5" (set again
  2026-12-13): while it is active, the lead session decides what unblocks the plan, scope
  moves and deferrals included, and records each in a decision record or
  `plan/decisions-and-risks.md` as "decided by Claude under the delegation", with no
  questions to the owner. This is item 6's exception while the goal lasts; protocol
  deviations stay outside it. A worker does not decide these: it reports them to the
  lead.
- **Ad-hoc branches** (2026-12-08, 2026-12-09): the session decides design questions
  itself and records each in the branch's plan; it still asks before pushing, merging or
  any outward-facing action.
- **The general heap** (phase 13i, 2026-12-13): its design choices are Claude's; it uses
  huge pages where the CPU supports them; it is done before any hardware work.
- **The transactional store** (phase 12e, 2026-12-13): its design choices are Claude's,
  toward performance and flexibility; the owner's own decisions are numbered in
  `design/txstore.md`; it is done before any hardware work.
- **C++ exceptions and RTTI** (the owner, 2026-12-13): vtr is designed around exceptions,
  with RTTI, in every build, used appropriately. This is not an opt-in mode. It is phase
  13j, whose E1 to E8 come before 12d's `web` (`PLAN.md`), done before any hardware
  work; its design choices are Claude's. The conventions
  are decision 0096 (what throws and what stays a value is its item 4); how code applies
  them is `.claude/rules/errors.md`.
- **Priority** (the owner, 2026-12-14): first the hello-web demo's completion (12d's
  "hello-web, the full demo" and every dependency it needs, pulled forward), then
  everything else that happens before hardware, then actual hardware. `PLAN.md`'s
  ordering section is rewritten to it once the owner approves the reorganization
  proposal (plan/reviews/2026-12-14-plan-reorganization.md).
- **The development process** (the owner, 2026-12-14): work runs as the lead's loop,
  `vtr-worker` agents in worktrees each merged by the lead and followed by a self-review
  whose lessons are filed before the next brief. The mechanics are the `merge-worker`
  skill (section 0). A change to the process itself is the owner's.
- **The active execution goal** (the owner, 2026-12-18): execute M5 to completion using
  the defined orchestration process, with only one worker at a time. This replaces the
  two-worker allowance for this goal; the merge, checks and post-merge self-review
  loop still applies.
- **Compilers as they are** (the owner, 2026-12-14): no compiler is patched and no
  feature is proposed to a compiler project; designs work with the released toolchains
  the tree uses. A design that needs a compiler change is out of scope.
- **The heap on no-OS** (the owner, 2026-12-13): no-OS code may use 13i's heap where a
  heap fits; pools and arenas stay preferred where performance calls for them.
- **The milestones after M4** (the owner, 2026-12-17; `plan/milestones.md`; replaced from
  M6 on by the entry of 2026-12-28 above): M5 the hello-web showcase (closed by its
  dashboard page), M5b the application framework (phase 12i; the owner, 2026-12-23), M6
  its performance, M7 encrypted DNS in hello-web, M8 the Raspberry Pi drivers on QEMU and
  models, M9 Hyper-V and Windows, M10 to M17 one per hardware target, M18 the rest of the
  libraries, M19 the cloud images. A milestone takes items from any phase; work it needs
  moves ahead with it. The rules below for hardware and cloud bring-up still hold, with
  "M5" read as "the milestone before the bring-up".
- **Phases follow the milestones** (2026-12-17, at the owner's request to review the
  phases for cohesion): each open phase belongs to one milestone, which PLAN.md's
  milestone table names, so `tools/plan.py left --milestone MN` lists that milestone's
  work and nothing else. An item a milestone needs moves into one of that milestone's
  phases (`tools/plan.py move`), not only the milestone's text. Hardware bring-up is one
  phase per target: 15 (x86-64 bare metal, with the method every target follows) and 15b
  to 15h; "phase 15" in a README or comment means these phases together. The parts
  that need the owner stay in the phase of the milestone that needs them, in a section
  of their own ("The owner's part", 13h's "Approvals"), replacing phase 15's "The owner's
  items" below.
- **M5, M6 and M7 as defined on 2026-12-13** (replaced, kept for their bring-up rules):
  - M6 is hardware bring-up: phase 15, Hyper-V included.
  - M7 is the clouds that need the owner's accounts: phase 14.
  - Every other phase belongs to M5 (the owner folded M5b into M5).
  - Phases 14 and 15 start only after M5, independently of each other.
  - Bring-up only. M6 is "the code is as done as it can possibly be; now turn subsystems
    on one by one on real hardware until they're all tested". Phases 14 and 15 write no
    new drivers or features.
  - Any code they need is written before the bring-up (13f, 13k, 13g's Hyper-V and
    phase 14's "On QEMU" part) against QEMU or a model built from
    the best references, with the model's unconfirmed points in the README under "To
    verify on hardware".
  - Only the part of an item that needs a board moves to that board's bring-up phase
    (15 to 15h), and only the part that needs a cloud instance moves to phase 14's "On
    instances".
  - The part of an item that needs the owner (an approval, the Windows VM, listening,
    root on the development machine) is split out into its own item, so the software
    around it is done without waiting; since 2026-12-17 it sits in the owner's section
    of its milestone's phase (above), no longer in phase 15. Anything Claude can do
    without root (a per-user build, unpacked -dev packages) is done, not moved.
  - The 13f, 13k and 15 boundary (the owner, 2026-12-14): a driver whose device QEMU
    models or whose registers are public is 13f's; a part known only from references
    (device trees, other systems' drivers), a board composition, a bring-up image, or a
    measurement that needs no board is 13k's; anything that needs a board or a unit is
    15's (the board's phase, 15 to 15h; what needs the owner, the owner's section
    above). A README's "To verify on hardware"
    list is walked by the board's bring-up phase, not filed as an item in 13f.
- **Per-request arenas** (the owner, 2026-12-13): every request or response has an arena,
  specified by the caller, for any allocation made for it, so the caller controls the
  lifetime of what it holds. `http` first (13h's caller-specified arenas item), then every
  protocol and application library that allocates per request or response. Arenas are not
  type-erased (the owner, 2026-12-16): "bumping a pointer is too cheap to introduce extra
  overhead. the inlining potential is too great to miss out on." And there is one: "an
  arena should be a single type. an arena itself does not need a template parameter. and
  similarly, whatever uses an arena should really only use the single arena type. there
  doesn't need to be more than one. the arena should pull from the buffer pool when it can
  allocate pages of a specific length, otherwise it should allocate from the
  general-purpose heap allocator if it needs something even larger. ... the arena should
  be designed so its fast path is 100% inlinable while its slow path (allocating a new
  page) is in a .cpp, ideally."
- **Coroutine frames** (the owner, 2026-12-13): a frame carries no byte buffers or large
  tables; those come from the buffer pool or an arena. Large frames are not encouraged.
- **Pools do not limit; protocol limits do** (the owner, 2026-12-15): object pools,
  buffer pools and arenas have no ceiling of their own. Where a growing allocator exists
  they grow until the system runs out of memory; memory use is bounded at a different
  layer, by the limits that govern the work (concurrent connections, concurrent streams,
  maximum header size, body size, flow-control windows), which are configured and
  enforced by the protocol and server code. No per-protocol fixed cache sized to a guess
  (HTTP/2's frame cache, 12g (c)).
- **Resources grow; exhaustion fails at once** (the owner, 2026-12-21; decision 0124): no
  part of the library waits for a free buffer, slot or frame. Operation tables, buffer
  rings and per-load tables grow from the page provider like pools; nothing has a ceiling
  or compile-time size of its own that load can reach. Out of memory is answered at once,
  for the one operation that met it: a refusal, a 503, `no_buffer_space`, RST_STREAM; a
  frame that cannot be allocated fails its spawn, not the process. Review every design
  against this, not only its cost: a wait, a retry loop or a compile-time size is a red
  flag to trace to its cap, and a fix for one cap must not build another.
- **Pools take pages on demand** (the owner, 2026-12-16): buffer pools, object pools and
  arena sources get their memory dynamically from a page-level provider, "akin to
  VirtualAlloc" (reserve and commit; `mmap` hosted, the platform's memory provider with
  no OS), not from a general-purpose heap and not from backing arrays sized at compile
  time. An idle image holds what it uses, not its peak; the system page heap grows from
  the provider rather than a fixed carve at boot. Pages go back to the provider when a
  pool can return them. The work is 12g's "Pools draw pages on demand".
- **Between embedded and general purpose; machine-dependent sizes at run time** (the
  owner, 2026-12-16): an image discovers the RAM it has and fills it (a Raspberry Pi
  image is the example) as its load asks, so sizes that depend on the machine or the
  deployment, the TCP connection table among them, are run-time values, not compile-time
  `Limits`; a build may still fix one. A general page heap is a base feature beside the
  specific pools. Weigh later decisions by this: strict pay-for-use stays, but "sized at
  compile time" is not by itself a goal. Counts a server scales by (connections first)
  have no fixed ceiling in their types: "16,384 connections is very small for a modern
  server. We must support any number of connections with a runtime configured limit"
  (the owner, 2026-12-16). And of QUIC's endpoint, which looks through every connection
  for each datagram: "wow that is incredibly inefficient. the server code in vtr needs to
  be ready to support tens of thousands of concurrent connections. that does not meet the
  enthusiast-grade intent requirement at all!" (the owner, 2026-12-28). Claude's reading:
  no work for one packet, timer, accept or close grows with the number of connections, in
  every protocol and on every host, and a README's "fine for tens" is an open defect, not
  a known hazard. Limits are configured, never a share of memory: "total
  connection count, and total request size, are the two limiting factors. there will be
  no 'connections take half of system memory' type limit: that is entirely unscalable
  with regard to balancing the entire system" (the owner, 2026-12-16), and the second
  factor is the request head: "the limit is 'total request headers (including request
  line) size'. the 'total request size' (content-wise) doesn't make sense to restrict
  because we should generally not be buffering content unbounded, but processing it
  streaming-wise". Pools grow on demand to what those limits ask.
- **Bodies stream; buffering is the handler's choice** (the owner, 2026-12-15): a
  request or response body is never bounded by a buffer's size. The server hands a body
  to the handler as it arrives, with the protocol's own back-pressure (TCP's window,
  HTTP/2's and HTTP/3's stream flow control) holding the sender while the handler is
  slow; whole-body buffering happens only where a handler asks for it (a typed body
  parameter read into the request arena), bounded by the configured body limit.

## External test evidence

The owner (2026-12-11): "there should be a review of tests used by other projects. we can
fill in tests to match the totality of all of them. we can also bring in known good
test/torture suites. we should have things tested against real peers like curl."

1. **A protocol library is not `implemented` without external evidence:**
   - **A behaviour checklist** (GAP-35), from surveying the tests of the established
     implementations, kept beside the compliance matrix; no row says `untested` without
     a reason.
   - **The known suites** (GAP-36): the conformance and torture suites for its protocol
     pass, or each of their failures is listed as a finding.
   - **A real peer for each role it plays** (GAP-37), each a cell of a peer matrix. None
     exists yet: phase 12c's external-evidence item writes it first.

   Libraries declared before this rule have catch-up items in phases 10 to 13; until
   those are done they stay as declared, and the gap is not hidden.
2. **Each external suite or peer has a decision record.** The record says what the tool
   is, its licence, how it is pinned and fetched, and that it is a development tool that
   never links into a library.
3. **A failure found by an external suite gets a test of our own** that reproduces it
   without the suite, so the regression stays covered when the suite does not run.
4. **We take a test's idea, never its code.** The other project's test source is not
   copied, and test vectors come in only under their licence, with the source recorded.

## Release labels

Releases before a library meets the full independent release criteria are labeled
experimental; one that meets them for its milestone's scope is labeled preview (decision
0003). A phase is not marked done while any of these rules is unmet for a library it
delivers; an exception is the lead's to decide, recorded in the status table and reported.
