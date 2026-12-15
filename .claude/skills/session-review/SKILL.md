---
name: session-review
description: A root-cause review of how vtr agent sessions went - reads a batch of worker self-reviews in plan/self-reviews/ and the session numbers from tools/sessions/stats.py, finds the problems that repeat across workers, checks each against what the tree already fixed or plans, and proposes changes to rules, skills, scripts, prompts or code. Use when asked for a session review or root-cause review, after a batch of self-reviews has accumulated (about ten), or at a milestone.
---

# Root-cause review of sessions

Self-reviews are observations, one worker each; a problem that one worker hit may be
noise, and one that three hit is a cause. This review turns the batch into a short list
of causes, each with the change that would remove it. It runs in a session that wrote
none of the self-reviews. It proposes; the changes are work items for later sessions
(and the owner's when they move scope or change how every session works).

The lead already files each self-review's recommendations as it merges them
(`merge-worker`, section 2, step 7). So this review does what one-at-a-time filing
cannot do:
- finds causes that repeat across workers;
- checks that what was filed took effect: a rule that workers still break, or a filed
  tool entry ("From the <slug> self-review" in `plan/tools.md`) that is still open after
  several sessions;
- groups the open tool entries into the next tools batch.

## 1. The batch

- `plan/self-reviews/README.md`, "Root-cause reviews", names the self-reviews earlier
  reviews read. The batch is every self-review since (`ls plan/self-reviews/`), and the
  ad-hoc branches' self-reviews beside their plans (`plan/adhoc/`).
- Extract the two sections that carry the evidence into one file, rather than reading
  every review whole:

```sh
mkdir -p build/session-review
for f in plan/self-reviews/2026*.md; do echo "=== $f"
  awk '/^#+ .*(Instructions|Recommendations)/{p=1;print;next} /^#+ /{p=0} p' "$f"; done \
  > build/session-review/batch.txt
```

  Read `batch.txt`, then a review's Inefficiency and Rework sections where a cluster needs
  its numbers (seconds lost, reruns).

## 2. The numbers

- `tools/sessions/stats.py --since <the last review's date>` (about 20 s): calls before
  the first edit, searches, text read and tool error rate, medians for leads and
  sub-agents. Compare with the last recorded values (phase 13h's E2 table, or the last
  review's report). The numbers are comparable only between windows of similar work.
- For a session that stands out, or one a self-review describes, `tools/sessions/digest.py
  SESSION.jsonl --summary` (tools, errors, edits per file, commits), then `--around N
  --context 20` at the events that matter; `--find TITLE` locates a transcript. Write a
  timeline to `build/session-review/`, never into the context whole.

## 3. Cluster

- Group the items by the problem, not by the wording: "compliance on a comment-only
  branch" in four reviews is one cluster. Keep each item's target tag (rule, skill,
  script, agent, prompt, CLAUDE.md, code).
- A cluster is a cause when two or more workers on different items report it, or one
  reports it with a measured cost. Name its cost: seconds, reruns, conflicts, a wrong
  merge.
- For each cause, check the tree before proposing anything:
  - already fixed: grep the current agent file, skills, `.claude/rules/` and `tools/`; a
    fix that landed after the self-review closes the cluster (say so, with the commit);
  - already planned: grep `plan/phase-*.md` and `plan/upkeep.md`; a cluster a tool item
    will close is left to that item, not restated as a rule;
  - otherwise, propose the smallest change that removes it, preferring a check or a
    script over prose (a rule nobody can check is advice, `.claude/README.md` "States").

## 4. Report

Write `plan/reviews/<date>-session-review.md`:

- the batch (file names) and the numbers, with the previous values;
- one table of causes: the problem, the self-reviews that report it, the cost, the
  existing fix or plan item, and the proposed change with its target;
- the clusters set aside as single reports, in one line each;
- what the owner decides (a rule that binds every session, a scope change).

Add the review's row to "Root-cause reviews" in `plan/self-reviews/README.md` (its date,
the self-reviews it read, what it changed), and its row to `plan/reviews/README.md`.
Proposed changes become items in the open phase or `plan/upkeep.md`, not edits made by
the review itself, unless the task says to make them.
