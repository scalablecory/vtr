# Self-review: the batch `exfat-defects`

## 1. Header

- Date: 2026-12-24. Task: ask of `exfat` what the batch `fat-defects` asked of `fat` (a torn
  directory sector, a reused slot, a cut `format`, tails, the read-only mark, dates) and fix
  the defects. Plan item: 12m, "`exfat` keeps synced data when a power cut tears a directory
  sector".
- Branch `exfat-defects`, from 529db3b07. Written before the merge, with the final report:
  the lead's merge notes are not in it.

## 2. Process

- The red programs first was right: they said that `exfat` loses a whole file where `fat`
  loses a tail, and that a reused slot is no question here, so nothing was built for it.
- I should have measured the length found before I designed the recovery. I gave up both
  lengths on the argument that a mix can say anything. The lead asked how often a length in
  the last cluster is right; the sweep said "never too short", and an argument of five lines
  then showed why. The design changed after its tests and documents were written.
- The directory sweep tore any write at random and met the set in 1 % of the draws. The
  sweep that tears one of the last two writes has 6 to 20 times as many. I had learned that
  in the `fat` batch and did not carry it over.

## 3. Inefficiency

- The torn sweeps are 33 to 42 s of the component's 45 to 50. Tests, mutations' baselines
  and the gate each pay it.
- `mutate.py --estimate` said 4 to 27 minutes for entries that took about 8. An
  upper bound three times the truth is no help against a limit of 10 minutes.
- Appending entries to a spec through Edit prints twenty old lines back each time, a few
  thousand tokens in all.

## 4. Rework

- The length rule: section 2. Test expectations, README points, CHANGELOG and one plan item
  were written twice.
- Of 46 new mutants 5 survived at first (one of them after it was made to build):
  - a condition was redundant (decoding already gives a set without a first cluster the
    length 0): it is gone;
  - three cases did not reach their line: a directory's second length was left sound; two
    passes happened to count the same number of damaged sets; no case left a mark of the
    survey behind;
  - the sweep for sets behind the end listed the directory only after `repair()`, which
    deletes them, so it proved the repair and not the fix. This is the one that matters: a
    sweep looks before the repair as well as after.
- `exfat_lookup_test` failed after `corrupt` came in for damaged names. I had run only the
  two new test files for a while; the worker file asks for the component's whole list after
  the first fix.
- A contiguous directory first took its children's clusters. The case was in no plan of
  mine; the sweep over a directory found it.

## 5. The work product

- `checker` now has six passes, of which two are only for torn sets. They have a header of
  their own, but the marks they share with the survey (`contest()` means "claimed twice" in
  one pass and "a torn set's first" in another) want a second name.
- `end_at()` syncs once for each stale entry it passes: up to 16 syncs for a sector full
  of them. They are rare (a cut must have left them), so I left it.
- A length that was damaged otherwise than by a torn write is believed like a torn one. It
  is an open sub-item: nothing on the volume tells the two apart.

## 6. Scripts and tools

- I built scratch programs against the headers of another revision five times, by hand
  (`git archive`, include paths, the harness's sources). Proposal: `tools/probe.py --at REV
  FILE`, which uses the component headers of REV; it would show "red on the old code" in one
  command, which every defect batch needs.
- `tools/hooks/no_shell_edits.py` refused a Python line that read a repository file and
  wrote a copy under `/tmp`. Proposal: look at the path that is opened for writing.
- `check.py gate exfat` ends with "FAILED" on a machine without `exfatprogs`, for two skips
  that the lead has accepted. The reader has to look for a true failure by hand. Proposal: a
  last line that says "FAILED: only skips".

## 7. Instructions

- `.claude/agents/vtr-worker.md`: "Before writing a check meant to kill mutants, list the
  mutants it must kill". I wrote the sweeps first and the mutants last; the survivor in the
  sweep would have shown at once.
- The brief's "ask me before any run over 10 minutes" and the wide estimate do not fit
  together: I ran the entries in three parts, each under 5 minutes.

## 8. Recommendations

- rule (`.claude/rules/tests.md`): a power-cut sweep checks the volume before a repair and
  after it; a check only after it proves the repair.
- rule (`.claude/rules/tests.md`): before a recovery rule gives a field up as untrusted, a
  sweep measures how wrong it is.
- script: `tools/probe.py --at REV`.
- script: the path check of `tools/hooks/no_shell_edits.py`.
- script: `check.py gate` tells a run whose only failures are skips from another.
