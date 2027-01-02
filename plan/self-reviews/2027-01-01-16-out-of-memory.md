# Self-review: out of memory is a crash, steps 1 and 2

2027-01-01, phase 16, `plan/adhoc/phase-16-out-of-memory.md`, merged as 93b29a784 without
conflicts; the lead remeasured the showcase. Most important first.

**The next worker**

1. When a call stops saying "no", grep every caller that tests its answer, `fuzz/` too,
   before the first repair. I went by red tests: seven fuzz targets that looked at
   `l.empty()` stayed green in replay and would have crashed falsely in a campaign.
2. Build and test the whole linux-gcc tree (19 minutes to build) right after the bottom
   layer changes. I did it last, and only then saw `designware_fuzz_replay` red.
3. Run `ci.sh deps` after the first commit that deletes a test: `users_run.py` lists names.
4. After the first test that does not fit a sanitizer (the page heap's gauge), grep for the
   others: `virtio` failed to build for the reason already met in `passwords`.
5. Read a check's whole output before the commit: my filter showed a remedy without its
   finding (`fixed-pool`), I committed, and moved the file in a second commit.

**The tools**

6. `check.py done` is made for a feature, not for 69 components: two crashes (repaired) and
   1,309 tests left out. A mode for a wide batch should print the pieces, each under ten
   minutes.
7. `check.py test --changed-sources -p PRESET` (tests whose own files changed) and
   `--never-ran` (no result on this branch): I made both lists by hand.
8. A lint check for an emptiness test on what `try_acquire` returns: it finds item 1's.

**The code:** `lent(pool)` stands in four fuzz targets; step 3 should give it one home.
