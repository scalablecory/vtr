# 11. Questions the owner did not ask

The request named six questions and asked for the ones it had missed. These are the
fourteen the evidence raised, each with the answer this review can give and where the
detail is. They are ordered by how much the answer changes what to do. Four more that
the owner asked after reading the first draft are answered in
[chapter 13](13-follow-up-questions.md).

## Q1. Is what is written true?

Asked: are there high-value comments? Not asked: are they right. This matters more.
The one controlled result on the subject is that wrong documentation lowers an agent's
success sharply and missing documentation barely does
([chapter 1](01-research.md), P18).

**Answer.** Mostly, with a measurable tail. Reviewers who sampled about a fifth of the
code found 81 comments and README statements that contradict the code
([chapter 4](04-comments.md), AW-11), and the document audit found the hand-kept
indexes stale throughout ([chapter 7](07-documents-and-plan.md)). Nothing checks either.
Wrong text concentrates in three places: prose that restates code (API lists in
READMEs, numbers in comments), comments in callers after a callee changed, and
documents that describe a plan instead of the tree.

## Q2. How does an agent actually find things here, and what does it cost?

**Answer.** By `grep` through the shell: 13,207 times, against 465 uses of the index
tool built for the purpose and none of the harness's search tools. A lead session
makes a median of 20 tool calls before its first edit and a sub-agent 46. A typical
task is told to read about 190 KB of documents first
([chapter 8](08-sessions.md); AW-39). This is the number to manage, and it is not
currently recorded anywhere.

## Q3. Which rules are actually followed?

**Answer.** The ones a tool enforces. The shell-edit hook held 129 times out of 129.
The prose rules about `sed -n`, `sleep` and filtering output were broken thousands of
times, and the size rule was outrun in two days ([chapter 8](08-sessions.md), 8.3;
AW-28). The question to ask of every rule, old and new, is "what makes this true?"

## Q4. What does an agent have to know that is written nowhere?

**Answer.** At least thirteen contracts that code depends on and no comment states
([chapter 4](04-comments.md), AW-10): that `flush_conn` and then `after_change` follow
every touch of a TCP connection in the stack, and may release it; which of the seven
connection lifecycle flags may be set together; that `exec::drain` waits only for
`executor::spawn` tasks; that a server keeps a pointer to its config; the thirteen
members an audio stage needs to be "ready"; which of xHCI's thirteen endpoint booleans
combine. The area notes hold more (the nine steps of `stack::poll()`, the rules for
writing a `sim::world` backend). Write them down (D2), and have the
`adversarial-review` skill ask for them explicitly (R-7): a reviewer who had to
reconstruct something from five call sites has found a missing comment.

## Q5. Can an agent tell what is settled?

**Answer.** Not reliably. Forty of eighty decision records are `proposed` while the
code depends on all of them. About 45 ticked plan items carry "partial" or "untested"
in their body. The architecture document is unmarked where it has been overridden.
The upkeep list shows finished work as open (AW-34, AW-35, AW-37). Each of these makes
an agent either redo settled work or build on something open.

## Q6. Do parallel workers degrade the code faster than one would?

**Answer.** Probably, in a specific way. There is no single-worker history to compare
with, so this is inference from the kind of defect: forks, re-typed test helpers and
convention drift are what independent workers produce when each needs the same thing
and cannot see the others (AW-17, AW-25, AW-26). The measured duplication is
still low (2.9%), so this is early. The lever is the lead's merge and the worker's
report, not the workers' diligence ([chapter 10](10-degradation.md), control 4).

## Q7. Who cleans up, and when?

**Answer.** Nobody, by process. `plan/upkeep.md` exists and its items get done when
assigned, but no rule schedules it, no session owns it, and its own list was not kept.
The research is consistent that clean-up must be continuous and done by a context that
did not write the code. Chapter 10 proposes the `upkeep` pass.

## Q8. Is the test suite itself workable?

Tests, fuzz targets and benchmarks are about half of the code lines
([chapter 2](02-measurements.md), 2.4), so they are half of what an agent reads.

**Answer.** Strong in the ways that matter most: no file over 2,300 lines after the
splits, test names are sentences (mean 66 characters) that the compliance matrices cite
by name, and a mutation tool proves a test fails. Weak in three: scaffolding re-typed
per file (75 run-loop definitions), some suites that reduce a scenario to one boolean,
and shared fixtures that live in one component's `tests/` and are used by six others
through an undeclared include path (AW-24, AW-26, AW-30).

## Q9. Are the tools as navigable as the code?

**Answer.** Their output is, and that is a real strength: one line per step, a short
excerpt, a log path. Their interfaces are less so: agents read `check.py`'s source 57
times and `ci.sh`'s 54, there is no reference for the CMake functions that every
component calls, and failures name the problem without the remedy (AW-7, AW-33).

## Q10. What should not be documented?

**Answer.** Restatements. A README API list that repeats the header, a comment that
repeats a constant's value, a prose copy of a JSON rule file, an index a script could
generate. Each is a second copy that goes stale and then misleads. The recommendation
throughout this review is fewer, truer statements: document what the code cannot say,
generate what can be derived, and delete the rest. A blanket "comment every function"
rule would add about 5,000 comments ([chapter 2](02-measurements.md), 2.2), many of
them restatements ([chapter 4](04-comments.md), 4.3).

## Q11. Does the structure hold at three times the size?

**Answer.** The component shape does: the hundredth component costs the same to open
as the first. Four things do not scale and should be fixed before they are needed:
single-class subsystems (`stack`, `xhci`, the mdns responder), shared index files that
every worker edits (AW-32), compositions built from preprocessor variants (AW-22), and
always-loaded instruction text that grows with every lesson (AW-38). Each has a
backlog item (D7, B10, D8, B11). The flat directories (`hal` has 23 components,
`libraries/net` 14) stay workable as long as their tables are generated and carry the
device index (B10, C12).

## Q12. How would we know if workability got better or worse?

**Answer.** Today, only by a review like this one. What was written for it is cheap
enough to keep: three scans (comment coverage, clones, document growth; E1) and four
session statistics (E2). Recording them at each milestone turns "is it degrading?"
from a judgment into a trend ([chapter 8](08-sessions.md), 8.6;
[chapter 12](12-recommendations.md), group E).

## Q13. Is the agent's working environment itself degrading?

**Answer.** It needs housekeeping. 99 branches (82 merged), 24 worktrees and 21 GB
under `.claude/worktrees`; ten memory files of which the main one is a log whose
entries supersede each other; one memory that contradicts the ad-hoc process document
(R-10). None of this is in the repository, so no review of the repository sees it, and
each new session inherits it.

## Q14. Is the naming system an asset or a cost?

**Answer.** Both. Component names are short and consistent in form. But the name an
agent has in mind (the device: "PL011", "the SD card driver", "the Pi's Ethernet") is
often not the name of the directory (`hal/arm`, `hal/sdhci`, `hal/lan95xx`), six
components have an include path that differs from their directory name, and several
names collide across components (AW-3, AW-5, AW-6). Inside functions, one-letter
names are the house style and about one in ten outlives its usefulness
([chapter 13](13-follow-up-questions.md), 13.4). A device index and a "names that
differ" table are cheap (C12); renaming published names is not, and is only worth it
before 1.0.

## Questions this review could not answer

- **Which DMA-barrier idiom is correct on AArch64** (AW-18). The two drivers' comments
  contradict each other. It needs someone to read the architecture reference and
  decide; it may be a latent bug in four drivers or an unnecessary cost in one.
- **Whether the ECM transmit deadline is missing from `lan95xx` by decision.**
- **How much of the measured session cost is avoidable.** That needs the before and
  after of an actual change.
- **Whether path-scoped rules are followed better than root-file rules in this
  repository.** The vendor guidance says they should be; the measurement of Q12 would
  show it.
