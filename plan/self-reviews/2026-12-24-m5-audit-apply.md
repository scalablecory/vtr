# Self-review: applying the lead's M5 audit to the plan (documents only)

## 1. Header

- 2026-12-24. The task was to apply the CLOSE and MOVE rows of the lead's M5 open-item
  audit (a scratch table, one verdict per open line of phases 11, 11b and 12g) and leave
  every BUILD row alone. No plan item of its own.
- Branch `worktree-agent-af44605e7ceca994b`, from main fd3121d68. Commits: moves
  d6938dddd, closes b1760c173, merge of main 6262f6c6e. Merged as f0e8029fe.
- The lead's notes: merged and pushed with no conflicts and no fixes reported. Builds
  were off for the whole session, because another worker held the build slot.

## 2. Process

- The order the brief gave (moves first and committed, then closes) was right.
  `plan.py move` locates items by text, so the closes' line numbers no longer mattered.
- I checked that the three source phase files were unchanged since the audit's tree
  (`git diff --stat 62739803c HEAD -- <files>`) before using its line numbers. That
  saved a re-locate pass, and it belongs first in any audit-apply brief.
- I applied eleven moves before looking at the bullets they produced, then undid them
  with `git checkout -- plan/` and redid all eighteen with `--label`. Dry-running every
  move first and reading each bullet's length (`plan.py move` prints the bullet text)
  would have caught it before any write.
- I ran docs-check only after the closes were written. It refused a ticked line that
  began "partial:" (11:347), which cost a reword and a rewrap. The rule was in
  `.claude/rules/plan.md` ("reword the item's first clause from the defect to what
  landed"), and I had read it, but I did not apply it to a close.

## 3. Inefficiency

- The redo of the moves took about two minutes. It was the only real waste.
- Checking evidence took longer than expected for 11b:65. The audit cited "decision 0119
  item 6 (phase 11b:151-154)". `tools/decisions.py items 0119` printed nothing for my
  grep, and the record's numbered items are bold bullets (`- **6. ...**`), so three greps
  went to finding the item. The quote I first wrote was the phase file's words, not the
  record's. I caught that and corrected it before the commit.
- `ci.sh status outer` in the worktree says "no outer run recorded at this tree". The
  evidence for 12g:2454 is only in the main checkout's `build/`, so the status command
  had to run there.

## 4. Rework

- The move labels were redone because the default "From phase N, <parent>:" copies the
  parent's whole first sentence. One default came out at 267 characters (the QUIC
  interop runner's parent), another at about 400 (/metrics). Cause: the tool has no
  length check, and I did not dry-run first.
- The 11:347 first clause was reworded after docs-check. Cause: I treated "close" as
  "tick and annotate" and forgot that a tick rewords the first clause.
- The 11b:65 quote was corrected to decision 0119's own words ("multiple-producer send
  ring"). Cause: I trusted the audit's citation shape without opening the record first.

## 5. The work product

- The "Closed without the change" wording fits poorly where a parent landed but was
  never ticked (11:94, 11:108). I used "Ticked (the lead, 2026-12-24): landed as
  recorded" there instead. The brief grouped both kinds as CLOSE; an audit table could
  name them apart (CLOSE versus TICK).
- 12g:1085 is still open. Its evidence holds, but it sits between the two lines the build
  worker was ticking. It is a two-line close to make now that both branches are on main.
- The MCU half of 12g:1998 could not move: `plan.py move` moves whole items, and the
  brief forbade a hand split. The item needs a split first: a new sub-item written by
  hand as an additive edit, which the move tool could then carry.
- GAP-28 and GAP-30 changed their recorded phase (11b to 12h) as a side effect of
  ticking 11b's contract item. That is correct, but it was visible only through
  `indexes.py diff main`, after the fact.
- Two moves landed at the end of their sections, below prose that is not a list.
  13k's "Microcontrollers" bullets now sit after "Phase 15 has nothing left to write...".
  They are readable, but a section-end placement can follow closing prose.

## 6. Scripts and tools

- `plan.py move` should refuse, or warn about, a label line over 90 characters. Better,
  it should default to the parent's first clause (up to the first colon or period, cut
  to fit). That would have saved the redo.
- `plan.py move --dry-run-all FILE` (a list of first line, phase and section): dry-run
  every move of a batch and print one line each, with the bullet's length and the
  target line. It would replace my shell function over eighteen calls.
- `plan.py close "FIRST LINE" --reason R --alt A [--by lead]`: tick the item and append
  the standard sentence, wrapped at the item's indent. It would refuse a first clause
  that starts "partial:" or "untested" until it is reworded. Fourteen closes here were
  hand Edits of the same shape.
- `decisions.py items NNNN` printed nothing my grep matched, because the record numbers
  its items as `- **6. ...**`. A `decisions.py item NNNN 6` that prints one item would
  make an audit's citations checkable in one call.
- `ci.sh status outer --main` (or a note in its output): in a worktree it reports "no
  outer run recorded", while main's run is the evidence a plan close cites.

## 7. Instructions

- The brief's "These are 11:94, 11:108, 12g (d) and the display sink" listed 11:94 as a
  parent, but it has no sub-items. The instruction still worked, because it meant "tick
  with a note".
- The brief's "Don't touch these 12g lines: the DHCP and `send_from` sub-items" did not
  say whether 12g:1085, a DHCP sub-item without either keyword, was included. I read it
  as included, because editing it would conflict with the adjacent lines being ticked.
  A brief that lists line numbers, or exact first lines, removes the ambiguity.
- `.claude/rules/plan.md` says moved sub-items go under "a one-line bullet". The tool's
  default breaks that, and neither the rule nor the tool says to pass `--label` when the
  parent is long.

## 8. Recommendations

- script: `plan.py move` caps or shortens its default label to one wrapped line, and its
  dry run prints the length.
- script: `plan.py close` with a reason and an alternative, enforcing the first-clause
  reword.
- script: `decisions.py item NNNN N` prints one numbered item of a record.
- prompt: audit-apply briefs give exact first lines (or `plan.py find` output) for both
  the rows to apply and the rows reserved for another worker. They separate TICK (landed,
  never ticked) from CLOSE (not done, by decision).
- rule: in `.claude/rules/plan.md`'s moving paragraph, add "dry-run every move of a batch
  before the first `--write`".
- plan: close 12g:1085 now; split 12g:1998 into its aarch64-kernel and MCU parts, then
  move the MCU part to 13k.
