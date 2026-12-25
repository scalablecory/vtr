# Self-review: a value and files that a power cut leaves whole (`kept`, `fat::drive`)

## 1. Header

- 2026-12-24. Phase 12m, "a card with its volume, and a file kept whole"; decision 0245,
  items 1 to 18. Two parts, one worker.
- Branch `storage-apis`. Part one merged from df3779b42, part two as 08bc85031.
- The lead's notes: only generated files were in conflict, both times. Between the parts
  the lead found the hole in part one: a half written copy that the disk cannot read made
  `load()` fail beside a good copy.

## 2. Process

- **An ordinary case stood in my report as an open gap.** A disk that answers a torn
  sector with a failure is the usual disk. The models could only give wrong bytes, so no
  test could show it, and I named the gap without asking how common it is. Known now: the
  models' faults come first, taken from what real media do, and the promise after them.
- **I took over a claim and wrote it into the record.** "No layout can tell a cut from a
  sector that went bad later" was in the brief and in my header. Writing the reason down
  made me check it, and the mark behind each copy does tell them apart.
- **Fresh readers found more than the tests did.** Four defects in `kept` and eight in
  `drive`, each time after every test, mutant and fuzz run was green. Two of the eight
  wrote to a stranger's card. I had tests for refused frames and tests for a drive that
  only reads, and none for both at once. A table of how the drive was opened against what
  goes wrong, before the tests, has that empty cell in plain sight.
- The readers came last. They would have cost the same after the first green build, and
  the documents, mutants and gates would have been done once.

## 3. Inefficiency

- The first `drive,fat,sd` gate ran 6 minutes and was thrown away: it had failed in
  `fat_cache_test`, and the reader's findings changed the code anyway.
- `mutate.py` with 31 entries under `timeout 590` at a load of 60 was cut off at 28. Its
  estimate had said up to 7 minutes.
- Whole mutation specs, headers and decision records printed by `sed` filled the context
  twice. Most of it was wanted for one line.

## 4. Rework

- **`fat_cache_test` failed only in the gate.** After changing `remove()` I reran the
  tests that I thought of. `check.py test --component-set fat` is one line.
- **`partition_fuzz` got a new check and only its replay.** The first real campaign, at
  the end of the part, broke it after 3,823 runs. The rule asks for a real run at a new
  target's first commit; I did not read a new check in an old target as one.
- **Frames were measured after the tests.** Clang made one step of `keep()` 26 KB, a copy
  of the volume's call for each place that awaited it. `code.md` says to await a callee
  from one place. `frames.py` at the first build shows it.
- **Two tests passed for the wrong reason.** "Ends after five tries" ended for another
  one, and only its mutant showed it. A random sweep that had killed a mutant no longer
  did when the bytes of the format changed: a rare state wants an input made for it.
- A gate failed at `deps` because I edited the phase file while it ran.
- An edit whose text ended in a space lost the space, twice, in `CMakeLists.txt`.

## 5. The work product

- The cut test that lists **every** name in the directory found that `fat::remove()` could
  leave a file under its short name. A test of only the file in hand would not have.
- `drive` is built for two file systems and has one. What FAT put into it by accident
  shows with exFAT, which is next.
- `exfat`'s mount has a defect that `fat`'s had (the dirty mark before a repair). The two
  are siblings by copy. A finding in one is a question to the other at once.
- Nothing of this has met a real card, or QEMU's. That should have been part of part two.

## 6. Scripts and tools

- `rewrap.py` joins the README's `Untrusted input:` and `Footprint gate:` lines, which
  `check_release.py` reads one by one. It could leave a line alone that begins so.
- `check.py test` has no `-k`, and `build` and `gate` have one. It cost one round.
- `fuzz/campaign.py` deletes the crash of the last run when it starts again. A line that
  says so, or a kept copy, would do: I had made the input a seed by luck of order.
- `mutate.py --check-spec` finds a stale entry only at the commit. After an edit of a
  line, `--check-spec FILE` of the component takes a second.

## 7. Instructions

- `.claude/agents/vtr-worker.md`: "Run a new fuzz target for real at its first commit".
  It should also name a new check in an old target.
- The same file asks for frames "at the first build" for code that an image links. A
  header-only library over coroutines wants it too, before its tests.
- `plan/rules.md`, "Batch the work", asks for gates once at the end, and I put the fresh
  reader there too. The reader belongs before the documents.

## 8. Recommendations

- agent: a fresh reader when the first tests are green, before mutants and documents.
- rule (tests): for a call with modes, a table of modes against faults before the cases.
- agent: a new check in a fuzz target counts as a new target: 60 s at its commit.
- rule (storage): a defect found in `fat` is looked for in `exfat` in the same turn.
- script: `rewrap.py` leaves `Untrusted input:` and `Footprint gate:` lines alone.
- script: `check.py test -k`; `campaign.py` keeps an earlier crash.
