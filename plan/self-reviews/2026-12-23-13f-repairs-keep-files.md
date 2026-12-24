# Self-review: repairs that keep the files the damage did not touch

## 1. Header

- 2026-12-23, the PC's task C, branch `pi`. Plan: phase 13f, the last batch of its reviews:
  BSF-05 (a PWM apply past withdrawing), BDG-02 (DWC2 reads into shared cache lines) and
  WR-T8 (fuzz targets that check what a repair keeps).
- Written before the merge, as the PC's lead asked. The batch ended with WR-T8; WR-A9,
  WR-A2 and five suspicions moved to the next one.

## 2. Process

- **The property was right, and cheap to state:** a file whose entry, chain and data bytes are
  the same in the sound and the damaged image must survive the repair. It needs no record
  of the damage, so one check serves both file systems and every input. It found two exFAT
  losses in minutes and showed the FAT one.
- **FAT's fault should have been shown on the old code before I fixed it.** I read it, fixed
  it and claimed it; the lead had to ask. The proof (the old headers beside the new ones,
  one probe over the corpus: 29 of 443 inputs lose a file with the old repair, none with
  the new) took a few minutes and would have cost less with the old code still in place.
- **The footprint diff came last and had to come first.** `check()` and `repair()` share
  `checker` behind what was a run-time flag, and a demo image calls `check()` only. The survey
  put 7,104 bytes in it. With the flag a template argument the same image is 16,852 bytes
  smaller than main's: the old repair had been in every image that only checks.

## 3. Inefficiency

- The storage tests, their mutants and the campaigns ran twice, the second time because of
  the template argument. The mutants alone were 43 entries again (estimated at 4 to 11 minutes).
- One exFAT mutation run was refused after its compile step: `exfat_check_test` without a
  filter counts as failing here, since a case of it needs exfatprogs. I had computed the
  list of entries that can run by hand, with 23 to 25 in it by mistake.
- origin/main moved between the fetch and the footprint diff, which refused a target name of
  mine and warned about the base. I fetched, but did not merge, at the start.

## 4. Rework

- **A wrong claim in my interim report:** that the campaign's merge had dropped the named
  seeds. I had listed one of the two corpora. The merge keeps every file whose name is not
  a SHA-1; nothing was lost, and `tools/fuzz` has no fault there.
- FAT's survey had a flag beside the shared starts that repeated what an empty claim says.
  A mutant that survived showed it; the flag is gone.
- An exFAT mutant that removed one guard survived: with either guard alone the repair refuses
  instead of losing data. The entry now removes both.
- `scan` in `fat` is at its size limit (198 lines), so a change of a few lines meant
  saving two elsewhere. It wants splitting, by what a slot is: long name, dot, directory,
  file.

## 5. The work product

- The FAT and exFAT repairs now decide by the same rule: whoever proves a cluster keeps it, and
  a tie changes nothing. The two `check_claims.hpp` are not shared; what proves a claim
  differs (a chain's length and the dot entries; the bitmap and the valid length).
- **A repair that gives up names no file.** The user copies everything off and compares it.
  That is an open sub-item, and the most useful next step.
- More than 32 directories pending at a time still make a check report `too_deep` and a
  repair refuse. That limit is old; the survey shares it.

## 6. Scripts and tools

- `tools/mutate.py` could leave out, and name, the entries whose oracle skips on this machine,
  instead of refusing the whole selection. That would have saved one run here and lets a
  machine without a tool run the rest of a spec.
- A way to run a fuzz target's corpus against the headers of another commit
  (`tools/fuzz/replay_at.py TARGET REV`: how many inputs fail there and here) would replace
  the copied headers and the probe. A new target's proof that it bites is exactly this.

## 7. Instructions

- vtr-worker.md says to run the footprint diff "right after the first edit of each such unit
  builds". It says "a library an image links", and I took a repair for something no image
  links. The question to ask is which images include the header.
- `.claude/rules/tests.md` says a fuzz target's oracle gets unit tests. It does not say that a
  target written for a known defect must be seen to fail on the code that has it.

## 8. Recommendations

- rule (`tests.md`): a fuzz target or case written for a defect is run once against the code
  with the defect, before the fix.
- agent (`vtr-worker.md`): the footprint question is "which images include this header", not
  "which images use this feature".
- script: the two in section 6.
- code: the names of the colliding entries in both `repair_report`s; `fat`'s `scan` split.
