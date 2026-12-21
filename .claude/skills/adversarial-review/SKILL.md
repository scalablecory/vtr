---
name: adversarial-review
description: Fresh-session review of a vtr library, driver, platform or composition before it is called implemented, or before a phase or milestone is declared; reads the code (not the checklist) to find what breaks it, proves findings with a repro, and reports them without fixing. Use when asked to review, audit or verify work, and as the last step of the new-library gates.
---

# Adversarial review

The brief is "find what breaks this", against `plan/rules.md` "What implemented means".
Run it in a session that did not write the code. Passing gates, matrices and READMEs are
claims to test, not evidence.

## 1. Read the code, all of it
- List the files (`git ls-files <dir>`) and read every header and source with Read, in
  dependency order. Don't sample, and don't start from the README or the matrix.
- Keep findings in a scratch notes file as you go (`file:line`, what, why it matters,
  confirmed or to check). Context will compact; the notes are what survives.

## 2. Questions to ask of every mechanism
**The other side.** For each message sent: what if the peer accepts it, refuses it,
answers late, twice, never, or with the largest and smallest legal values?

**Every resource.** For each acquire or await (pool buffer, queue slot, timer, socket
operation, device register): exhausted, failing once, failing forever, cancelled here.
- Does a retry loop suspend on failure, or only on timeout? ("nullopt on timeout or error"
  inside `for (;;)` is a spin on a single core.)
- Is the frame or the segment taken from its owner before the buffer to carry it exists?
- Is a drop counted? Is a device wait bounded?
- Is a timer armed or disarmed from a core other than its executor's (decision 0093)?
- For each API that moves ownership (a take, an adopt, a release): what does each caller
  still read after the transfer, and where does that memory live? Compare sibling callers
  (http/1 against http2): a guard one has and the other lacks is a lead.

**Lifetime.** A waiter or slot whose coroutine frame is destroyed while queued or
completed; a buffer reused before terminal completion; a callback resuming from inside
another operation's submit path; fairness (can a new caller barge past a queued one, and
what does the woken one get?).

**Arithmetic.** Counters and windows at the limit of their type; sequence comparisons
across wrap; sizes truncated to a narrower type; a value from the wire used as a length.

**Half-built mechanisms.** A deferred feature whose dependent half shipped (DF without
path MTU discovery); a config field or template parameter that claims a choice the code
hard-codes; test services, polling loops or debug routes in the shipped composition.

**Scale and cost.** Fixed limits and who shares them; allocations, coroutine frames,
copies and timer operations per request or per packet; work done every loop pass or every
N milliseconds regardless of load.

**Domain checklists.** Walk the one that applies, in `.claude/skills/new-library/`:
`checklist-wire.md` (framing and length limits, header injection and smuggling, unasked
sources, clocks stepping backwards), `checklist-numerical.md` (worst-case arguments,
special values and branch boundaries against a higher-precision reference) or
`checklist-audio.md`. For numerics, ask what each existing test's verdict comes from: the
C library or libstdc++ is not a reference for doubles. Write mutants of the decision
branches before building a broad oracle: the mutants find the untested branches, the
oracle mostly confirms.

**Tests that pass anyway.** For the tests the claims rest on, break the behaviour with
`tools/mutate.py` and see that they fail. A `[SURVIVED]` mutation is a finding; so is a
test that returns early instead of `SKIP`, and a check that cannot fail (`CHECK(true)`).

**Claims.** `tools/compliance/compliance.py check <spec>` lists claims with no test or a
test that does not exist. For each remaining row marked implemented or met in the area
(`compliance.py show <spec> --status met`): does the named test (`tools/check.py list`)
exercise the requirement, or only the happy path? For each comment
and README statement about behaviour: is it still true?

## 2a. Close-out questions
Answer each before writing the report; each answer goes in it, "none" included.
1. **Unwritten contracts.** What did you have to work out from several call sites that
   no comment told you (an order two calls must come in, a state a caller must hold, who
   frees what)? Each is a finding: the contract belongs in the header.
2. **Contracts without cases.** For each concept or abstraction the component
   implements, which sentences of its header comment does no shared contract case (or
   unit test) cover? Each is a gap, listed by sentence.
3. **Callers that repeat an old belief.** When a finding changes what a function is
   understood to do, list its callers, and the comments and READMEs, that still state
   the old behaviour. They are fixed with the finding, not after.
4. **Rows that cite a dispatcher.** Does a matrix row cite a function that only
   dispatches to the one holding the rule? `compliance.py check` cannot tell; the row
   should name the function where the rule is enforced.
5. **Comments checked and found wrong.** Every comment and README line you checked
   against the code and found wrong goes in a table, `| path:line | says | code does |`,
   followed by one line naming what you checked and found correct. The format is in
   `plan/reviews/2026-12-13-agent-workability/areas/03-net-app.md` ("Wrong or stale
   comments and docs").

## 3. Prove it
A finding is `confirmed` only with a repro: a failing test case, or a small program in the
scratch directory built against the library (`tools/probe.py repro.cpp`, which adds every
include directory and the project's flags; `--link tcp,netstack` for compiled libraries).
Otherwise it is `plausible`, with the reasoning. A repro that may crash its binary (a
use-after-free) runs in a child through `vtr::testing::holds_in_child`
(`vtr/testing/panics.hpp`), and a repro's own handler must not commit the misuse it
reports. Don't report what you could not explain from the code. A search harness written
for the review (a worst-case argument search, a fuzz driver) is kept: it goes in the patch
beside the report, named `tests/<component>_*` so the release check accepts it when the
fixes land, or in `tools/`. Repro test cases go in a `.patch` beside the report (make the
edits with Edit and Write, then `tools/review_patch.py REPORT.md PATH...` writes the
changes under each PATH, new files included, as the report's `.patch` and restores the
files), and a repro of a bug that must pass once fixed is written so it fails now and
passes then (a concept check, not a call that stops compiling). Mutants killed only with
the patch belong in the review's spec, each marked `"needs_patch": true` when its filter
names a case the patch adds (`mutate.py --check-spec SPEC` then reads that case from the
`.patch` beside the spec). Surviving mutants go in a `-mutations.json` beside it;
`mutate.py --check-spec` does not scan `plan/`, so the fix moves them into the component's
spec. A hosted library or program is also run as shipped with its outputs blocked or
closed (stderr unread, a reader that exits). A review brief gives each fork its own
preset, so their builds don't collide.

Start the component's mutation spec (`mutate.py --spec ... --quiet`, output to a file)
in the background right after the first read, and wait on it with the completion notice:
it is often the longest step, and run last it sets the review's length. Run
`tools/check.py lint` on a probe before it goes into the patch. Findings come mostly from
asking what the code does not check (section 2), not from probes or mutants: ask first,
then prove.

## 4. Report, don't fix
- Add the report's `Index:` declaration and one indexed heading per finding,
  including plausible findings. Supporting Markdown in `plan/reviews/` declares
  `ids none` when it has no findings of its own. Stage new artifacts, run
  `tools/indexes.py write reviews`, and inspect `tools/indexes.py open REPORT`
  before handoff so every declared finding has its intended state and home.
- The report is a file: `plan/reviews/<date>-<subject>.md`, committed before any fix
  starts, so the repros and reasoning outlive the session. Plan items, fixes and commit
  messages cite its finding ids.
- Findings ranked: confirmed bugs, plausible bugs, incomplete mechanisms and hazards,
  performance, documentation that disagrees with the code. Each with `file:line`, the
  failing scenario and the repro path.
- Say what was read in full and what was only sampled.
- The answers to the close-out questions (2a), with the table of wrong comments.
- Rows and plan items that must change status (`partial: <gap>`, `untested`), listed for
  the owner. Changing a phase or milestone status is the owner's decision.
- Fixes are separate work items: each lands with the test that failed first. Findings
  not fixed now go into the plan (the next phase's carried items, or the branch's plan
  document) with the report's path and finding id; none is left only in the report.
