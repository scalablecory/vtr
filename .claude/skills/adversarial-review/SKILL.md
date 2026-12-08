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
answers late, twice, never, or with the largest and smallest legal values? The zero-window
probe was tested only against a peer that refused the byte; one that accepted it stalled
the connection for good.

**Every resource.** For each acquire or await (pool buffer, queue slot, timer, socket
operation, device register): exhausted, failing once, failing forever, cancelled here.
- Does a retry loop suspend on failure, or only on timeout? ("nullopt on timeout or error"
  inside `for (;;)` is a spin on a single core.)
- Is the frame or the segment taken from its owner before the buffer to carry it exists?
- Is a drop counted? Is a device wait bounded?
- Can the deadline fail to arm (full timer heap), and what is unprotected then?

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

**Claims.** `tools/compliance/compliance.py check <spec>` lists claims with no test or a
test that does not exist. For each remaining row marked implemented or met in the area
(`compliance.py show <spec> --status met`): does the named test (`tools/check.py list`)
exercise the requirement, or only the happy path? For each comment
and README statement about behaviour: is it still true?

## 3. Prove it
A finding is `confirmed` only with a repro: a failing test case, or a small program in
the scratch directory built against the library (`/usr/bin/g++-14 -std=c++23 -I ...`).
Otherwise it is `plausible`, with the reasoning. Don't report what you could not explain
from the code.

## 4. Report, don't fix
- Findings ranked: confirmed bugs, plausible bugs, incomplete mechanisms and hazards,
  performance, documentation that disagrees with the code. Each with `file:line`, the
  failing scenario and the repro path.
- Say what was read in full and what was only sampled.
- Rows and plan items that must change status (`partial: <gap>`, `untested`), listed for
  the owner. Changing a phase or milestone status is the owner's decision.
- Fixes are separate work items: each lands with the test that failed first.
