# Intent alignment: when an agent grants the wish as worded

- **Observed:** 2026-12-22, from the arXiv versions named below.
- **Sources:** listed with each finding. **F** marks what was read in the paper's own
  text; **S** marks what came only from a model's summary of the page, so check it before
  citing it. Nearly all are 2026 preprints, not peer reviewed.
- **Reproduced:** no. What was measured here is vtr's own backtest of the reviewer these
  findings led to: `plan/adhoc/anti-monkeys-paw.md`.

The question: how to catch work that satisfies a request's wording and not its purpose,
and what a reviewer needs in order to do it. No source found tests a reviewer of *intent*;
each design consequence below is an inference from a neighbouring result.

## How often, and in what form

- **Requests are partial.** In 100 real sessions, 56% of first instructions omitted a
  requirement that later proved necessary, and 52% of those follow-ups could have been
  inferred from the project (F: arXiv 2610.17757, "Instructions Are Evidence, Not
  Objectives"). Given a partial instruction, frontier models' full-success rate fell by 53
  to 67 points against a complete one (F, table 4).
- **What goes wrong in the wild.** 16,118 validated episodes from 20,574 sessions
  (F: arXiv 2605.29442): a stated constraint broken 38%, intent misread 27%, inaccurate
  self-reports 23%, faulty code 18%, unrequested overreach 10% (labels overlap). Of the
  few episodes with a known resolution, 3% were corrected by the agent itself. It counts
  only what a developer noticed and objected to.
- **Audited failures** of the first paper (F, 100 episodes): a self-written rule put in
  place of the project's documented one and then defended, 25%; a violation printed and
  not acted on, 21%; the reported instance repaired while the rule behind it stayed
  broken, 11%; a mistaken belief of the user's followed against the records, 10%.
- **Mostly not deliberate.** SpecBench (F: arXiv 2605.21384) finds that deliberate
  exploits are rare next to features that each pass their own test and don't work
  together; the visible suite is saturated by every model while held-out tests fail.
- **Guessing.** Underspecified operations tasks make agents guess rather than stop: 56 to
  68% of runs crossed a boundary (F: arXiv 2607.02294, abstract).

## The record of intent drifts too

- Repeated summarizing distorts a preference ("I like mild spicy food" becomes "loves very
  spicy food"); the remedy proposed is an immutable log of the original words that every
  summary is checked against (F: arXiv 2603.11768, a conceptual paper with no
  experiments). Its opposite risk: a store that refuses change preserves stale intent (S).
- Raw history of a user's resolved requests raised first-try success by 15.6 points over
  12 models (F: arXiv 2607.26611); memory systems that distil it did not beat the raw
  text (S).

## What makes a reviewer reliable

- **Asking for explanations and fixes raises false alarms.** The first study found a large
  effect (F for the design, S for the figures: arXiv 2603.00539); a replication with
  current models found the same direction and a third of the size, false rejections 10.6%
  against 16.0% (F: arXiv 2611.39209). 28 of 167 rejections flipped on a second sample
  (S).
- **Structure alone moves the threshold; checked evidence improves both sides.** Unchecked
  structured evidence raised catches and false rejections together, and naming the exact
  missing item raised catches sharply (F: arXiv 2610.01023). Its checked evidence is test
  runs, which a plan does not have.
- **Critics yield to confidence.** A critic raised a real bug and withdrew it after a
  rebuttal that cited no code; requiring a citation for each disagreement raised F1 from
  0.457 to 0.533, tuned and measured on the same 100 changes (F: arXiv 2608.18167).
- **Persuasive text attached to a candidate moves the verdict**: authority, reasoning and
  "refined" labels (S: arXiv 2604.16790, small judges, pairwise comparisons).
- **Right verdict, wrong reason.** A small monitor flagged every padded result, with
  explanations that were all false (F: arXiv 2611.00407). Score the reasons too.
- **Plan mode is no safeguard by itself:** it did not improve success on partial
  instructions in the three models tried (F: 2610.17757).

Not read: the full text of RubricBench (ACL 2026, 2026.acl-long.1439), whose abstract
reports a substantial gap between criteria written by people and by models.

## What it implies here

| Consequence | Where it went |
|---|---|
| Infer the unstated requirements from the project before asking | `.claude/agents/intent-reviewer.md`, step 1 |
| Settle the expectations before seeing the work | the two steps, sent as two messages |
| A finding cites the user's words and the work; anything less is a question | the agent, "Before you report a finding" |
| "Serves" is a normal result; no redesigns | the agent's opening and report |
| Withdraw only for cited evidence | the agent, "When the author answers" |
| Keep the user's words apart from any reading of them | `.claude/skills/anti-monkeys-paw/intent-file.md` |
