---
name: anti-monkeys-paw
description: The procedure for checking that a plan, design, worker brief or changeset is what the user actually wants, in the spirit of their request and of the project, not only its wording. Use before building from a brief or design proposal, before merging a batch, whenever the user asks whether something is what they wanted, and to create or update INTENT.md (the record of what they want). The session that has the conversation runs it; it starts the intent-reviewer agent to judge.
---

# Anti monkey's paw

Two parts, kept apart on purpose:

| | Who | Does | Does not |
|---|---|---|---|
| This skill | the session with the conversation | gathers the user's words, runs the two steps, fixes, rebuts or asks; keeps `INTENT.md` | judge its own work |
| `intent-reviewer` agent | a fresh context | works out what was wanted, judges the work, gives a verdict | see the conversation, fix, or ask the user |

It answers "is this what they wanted?", not "is this correct?", and replaces no code
review. `INTENT.md`, the project's record of what the user wants, has its rules in
[intent-file.md](intent-file.md): read that before creating or changing it.

## 1. Gather the ask, in the user's words

- Copy the user's request **verbatim**, with everything they said later that changes or
  explains it, each with its date or place. Include corrections and answers to questions.
- Do not summarize, tidy or explain it. What you believe they meant is exactly what is
  being tested. If you must add context, put it under "Added by the lead, not the user".
- If the request reached you through a plan item, brief or decision record, give its exact
  text and path, and any user quote it cites. Say so when no words of the user's exist.
- For a batch, give each item its own ask.

## 2. Step 1: the ask alone

Start the `intent-reviewer` agent with the request, the revision *before* the work
(`git merge-base` for a branch), and nothing about the work: not the plan, the approach,
or your opinion.

> Step 1. The user's request: <verbatim>. The project before the work: <path>, at
> <revision>. The work exists but is not described here; do not look for it.

It returns the outcome, the implied requirements and the ways this request could be
granted badly. If the work has not begun, read these now: they are cheapest to use here.

## 3. Step 2: the work

Send the same agent the work with `SendMessage`, so that step 1 is already committed:

> Step 2. The work: <the plan's path, or `git diff <base>...<branch>`>.

Give the location, not a defence of it. If the agent cannot be resumed, start it once with
both, the work last; it is told to write step 1 first.

## 4. Act on it

- **`serves`**: go on. Don't ask for more findings.
- **A finding**: fix it, or rebut it with evidence, sent to the same agent, once. Evidence
  is the user's words or behaviour that can be checked. "It was in the plan" is not: the
  plan is what is under review.
- **A finding that stands after your rebuttal, or a question the user's words don't
  answer**: ask the user. Quote what they said, say what they would get, recommend one
  option. Ask only this kind; settle the rest yourself.
- **A technical disagreement between agents** in an area the user has not spoken on:
  settle it by measurement; where that can't decide, by what the best existing projects
  do; only then ask the user. What the user *wants* is never settled this way.
- **A choice under "Decided without the user"**: pass it on to them in your report, in
  plain words, with the alternative. It blocks nothing and is not a question; it is how
  they learn of what they would otherwise never see.
- **A reading marked as an agent's addition**: correct the record where it stands, whether
  or not the work changes.

Record the verdict and how each finding was resolved with the work (the commit message,
the merge, the plan). Never report `serves` for a review that did not finish.

An answer that outlives the task goes into `INTENT.md` the same day, by the rules in
[intent-file.md](intent-file.md).

## When to run it

- On a design or brief, before building: a wrong direction costs a message to fix here.
- On finished work, before merging: what was built can depart from a plan that was right.
- Not on mechanical work (a rename, a regenerated file, a typo), and not twice on the same
  revision.

Signs that it is overdue: the machinery is growing faster than the feature; the second or
third fix for the same symptom; "the user wants" with no source behind it; a long report
about gates and little about what the user can now do.
