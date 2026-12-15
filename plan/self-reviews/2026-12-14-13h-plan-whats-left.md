# Self-review: tools/plan.py and PLAN.md's "What's left" (13h, 2026-12-14)

- Date: 2026-12-14. Task: a tool that says what is left in the plan, a generated section
  in `PLAN.md`, `check` in `ci.sh deps` (the owner's request). Plan item: 13h, "From the
  owner (2026-12-14): plan What's left". Branch: `worktree-agent-a25999fefd5a14159`;
  merged as `b4dad830`.
- The lead's merge notes: no conflicts. The lead rewrote the 13h, 13g and 13j status
  rows that my drift notes flagged (12d and 12f were no longer flagged by then), ran
  `plan.py write`, and added the conflict note I suggested to the `merge-worker` skill.
  After the merge `plan.py check`, `docs_check`, `decisions.py check` and `ci.sh deps`
  (133 s) passed. The lead kept the first-sentence display.

## Process

The order worked: rules.md's "Closing a phase", then `tools/indexes.py` (the marker
helpers to reuse), then PLAN.md's two tables, then a scratch run of the parser over the
real files before any output format. The run showed 345 open items, which ruled out a
full list in PLAN.md and set the cut to three per phase before I wrote `section()`.

What I would change: decide the merge-conflict question in one pass. I spent several
paragraphs of reasoning on four ways to regenerate (same commit, deps writes, lead only,
a union merge driver) before seeing that the vtr-worker brief already makes PLAN.md the
lead's. That made the brief's exception the real decision, and it should have been the
starting point. I would also read `.claude/agents/vtr-worker.md`'s PLAN.md line before
choosing, since my choice needed an edit there.

Testing came after the tool worked on the real tree. The first test run had one failure,
from the real 13b `WAITING` entry leaking into the fixtures. The first spec run had one
survivor, depth counting, which needed a deeper fixture. Both took about a minute each.

## Inefficiency

- About 15 minutes of deliberation on the conflict scheme and the status-table column,
  most of it circling. Nothing tool-related was slow.
- A `cmake --preset linux-clang` started in the background at the start, out of habit
  from the brief ("configure at the start"). This was a Python-only item where the lead
  had said "build nothing". It cost a configure's CPU on a shared machine and bought
  nothing.
- `ci.sh deps` took 131 s, nearly all of it outside plan.py. It ran once, which was
  enough.
- Sentence-cut heuristics took three iterations (`;` cut inside parentheses, then the
  "E3." label, then `e.g.`). Each showed up only when I looked at real 10 and 13j output.
  Looking at `left` over all 23 files once before writing the cut would have found all
  three together.

## Rework

- The sentence cutter, rewritten twice. The cause was a wrong assumption that a regex
  for the first `.:;` would do, while real items put `;` inside parentheses and start
  with labels.
- `WAITING` leaked into the fixture tests. The cause was module-level state the real
  tree needs; it is fixed by patching it in `setUp`.
- The section's "and N more" lines moved into the phase line ("the first 3 of N below")
  to keep the section near 90 lines. I chose this after seeing the first output (about
  120 lines).
- The lead's merge fixes were the status sentences, which are the lead's, and the skill
  note I recommended. None of my code needed a fix.

## The work product

- The package split (items, report, cli) is right for about 330 lines. `report.py`
  holds both the listing and the checks; if `check` gains more rules, a `checks.py` would
  be the next split. Not worth doing now.
- `WAITING` as a dict in code is a small ratchet. If closures become routine, a JSON
  beside the other ratchets would let the lead edit it without touching Python. Not now:
  it has one entry.
- The drift detection knows only "Not started". A row that says "Done" over open items,
  or "Started" with nothing ticked, is not flagged. Cheap to add if the lead wants more.
- `REVIEW_ID` is a generic id regex, not `indexes.py`'s per-report prefixes, so it will
  list `RFC-...`-shaped strings that are not review ids. Good enough for `--ids`; exact
  ids would come from `indexes.declaration` over every report.
- The tests are fixture-based and fast (0.3 s). The single real-tree test only checks
  that the tree parses, which is right: the real counts change daily.

## Scripts and tools

- I ran `plan.py write && plan.py check` and then `docs_check` and `decisions.py check`
  by hand three times. A `plan.py write --check-docs`, or simply a documented "after
  editing the plan: write, then docs_check", would save the repetition. Minor.
- `ci.sh deps` prints one line on success and writes its log only on failure. That is
  fine, but I redirected it into the scratchpad expecting a log and got one line. The
  tools README could say it prints only a summary.

## Instructions

- The brief said "Start configuring linux-clang (`cmake --preset linux-clang`) in the
  background at the start". This sits under "Before you start" with no exception for
  light items, while "A text-only item ... skips the build steps" covers only text
  items. A Python-tool item falls between the two, and I followed the wrong one. The
  agent file should say Python-only tool items skip the configure too.
- vtr-worker.md, "Do not edit `PLAN.md`": this contradicted any generated section in
  PLAN.md. I amended it in the branch; it is now consistent.
- The brief's "the item's first line, trimmed" versus what reads well: I deviated and
  said so in the report, and the lead kept it. Fine, but a brief that names an output
  format could say "or better, say why".

## Recommendations

- [agent] vtr-worker.md "Before you start": items that change only Python tools and
  documents skip the linux-clang configure as well (the brief said "build nothing";
  the file's step ran anyway).
- [script] `plan.py check`: flag "Done" or "Started" status rows that disagree with the
  counts, not only "Not started" (cheap, in `report.drift`).
- [script] `plan.py left --ids`: take the prefixes from `indexes.py`'s report
  declarations, so only real review ids are listed.
- [skill] merge-worker: after a merge that changes phase files, `plan.py write` is part
  of the merge commit (the lead has added the conflict note; this covers the no-conflict
  case, where deps would fail "stale").
- [prompt] For a light item, the brief's conflict-scheme question could name the
  constraint up front ("workers do not edit PLAN.md; the lead does"), which settles the
  choice quickly.
