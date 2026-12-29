# Self-review: files from damaged cards, and what went again (12m)

- **Date:** 2026-12-28. **Task:** a batch in `fat`, `exfat`, `drive`, `any-drive` and `sd`,
  cut short by the owner: "Note the purpose of this repo is not SD card recovery. Maybe this
  is getting an inappropriate level of focus".
- **Branch:** `worktree-agent-abd533ad09bf224f3`, at `477283e23`.
- **The lead's notes:** merged into `pc-line`, with a conflict in `PLAN.md` alone. The lead
  repaired two races in `test_careless` and runs the image tests, which I had not run.

## Where the focus could have been seen

The signs in their order. The first two were the lead's to see as well, the others mine.

1. **The brief's first sentence** serves "someone whose memory card was damaged". No program
   in the tree is that person: the tree's user is a logger that wants its next line to be
   safe. "Which program here calls this?" had no answer for items 4 to 6.
2. **Its item 5 has the number in it:** 8 of 3,000 simulated cuts. That is a reason to refuse
   with a clear sentence, not to build.
3. **My first count measured the wrong thing.** 564 of 4,000 cards gave nothing before, 469
   after. The share is over damage that the search made up. I reported it as a gain and the
   next question became "what do the 469 have in common?". A count over invented faults always
   has a rest, so it always asks for more work.
4. **The clearest point: the reader's 74 to 144 of each 154 disks, and then my 938 of 1,224.**
   `repair_from_copies()` wrote an old boot region onto a disk that somebody else had taken.
   `vtr-worker.md` says that the first repair to consider is to refuse or to take the feature
   out. I made the search for another owner larger instead (16 MiB, more marks). The
   lead called the number the most important find of the batch. It was the reason to stop.
5. **After that** the lead designed a look, a yes and a write in two steps. It took the
   owner's sentence to end it. The lead had asked me to think about the question from the
   side of the code, and I have no note that I ever proposed to leave it out.

What would have caught it: each brief and each answer to a finding says what a program loses
when the case is refused. Here: the user copies the files off and formats, which the message
now says.

## What the machinery that went had cost

- **Code:** `5aa8d6c1a` is 32 files, +239/-683. Of the drive's `copies_impl.hpp` 116 lines
  went, of exFAT's `check_impl.hpp` 88 lines changed.
- **It was not only this batch's.** FAT's part came with `837cd52b7` (2026-12-27), so the
  batch before had built, tested and documented it too. I cannot separate its share there.
- **Time:** I kept none by item. By the commits, the code of the batch ran from 14:31 to
  15:48, the removal was in at 16:11 and the documents at 16:14. The closing took until 18:05
  and later: longer than the building.
- **Other people's work:** three rounds of the reader were about whose disk it is, with
  programs of its own over 1,224 and 798 disks.
- **What it gave:** the sentence in 0241 and 0245 that nothing on a disk proves that it is
  still ours. The first dozen of those disks would have shown that.
- **What stayed is not free either:** `load()` alone grew by 2,352 bytes, `append()` by
  1,840. A program that never opens a damaged card pays for that. I reported it and did not
  look for which part it is; strict pay-for-use says somebody should.

## Which cuts of the drive's tests try the same state twice

From linux-gcc's gate log: `drive_flush_test` 68 s and its exFAT twin 88, `drive_bad_days_test`
63 and 56, `drive_copies_test` 50 and 56, `drive_tree_test` 51 and 37, `drive_unreadable_test`
49. I read `drive_flush_test.cpp` whole and parts of the copies and unreadable tests; I
measured nothing, so the shares below are for whoever does it.

- **`drive_flush_test`, all seeds before the first write.** The loops fail request `at`,
  reads included. Until the call has written something, the medium holds the same bytes for
  every `at` and every seed: the seed chooses what a failed flush loses, and nothing is
  waiting yet. One seed is enough there, not 6 or 8.
- **The same test, reads between two writes.** Two values of `at` with no write between them
  leave the same medium. The drive's memory can differ (what its cache has read), so this is
  "nearly the same", and one seed for the second of them would do.
- **"a change after one that threw":** 2 changes, 6 things between, 6 seeds, each `at`. The
  first half, up to the failure, is the same for all 6 things between and is run 6 times. The
  drive in memory cannot be copied, so it cannot simply be kept. But `load`, `open_to_read`
  and `open_from_copies` need not each meet all 6 seeds.
- **"a cut while lost sectors are written again":** 3 changes, 8 seeds, each `at`, up to 6
  cuts. Where `at` comes before the first write nothing was lost, and the second attempt is a
  plain change with a cut, which `drive`'s other cut tests have. These should go.
- **`drive_copies_test`, "whichever read fails":** since the refusal, the two of its four rows
  with a lost first block can write nothing on any path. They end early and cost little, but
  they no longer test what the case's name says. I missed that when I changed the file.
- **`drive_bad_days_test`** draws its days, so reading finds no doubles. Its price is the
  number of seeds.

How to do it: let the fixture note a digest of the medium and of what waits unflushed after
the first half, and count how many runs meet one that was seen. If most do, skip those with a
second seed, and rerun the mutants that name the test. The count comes first: it may show that
the time is in making and checking a 2 MiB card each time, and not in doubles.

## Process and rework

| What | Cause |
|---|---|
| GCC's internal error on both 32-bit presets, found at `warm` | I awaited a call through a pointer to a member; `begin()` in the same library has the comment that forbids it. `check.py precheck` after `936dd4360` would have found it over an hour earlier |
| Four `*_cost` outputs and two frame budgets, found at the gate | `*_runs` and `*_frames` not run when a class got a member. The self-review of the batch before has the same row |
| `exfat_stack_test` red in the standalone build | its bound was set from linux-gcc; the case it is about is GCC without optimization, where I had not run it |
| My first repair of that bound let a mutant live | 4 KB for every step where one step needed it; the mutant adds 3,152 bytes. Rerunning the two entries showed it in a minute |
| A comment that gave a cause I had not checked | written from a guess, replaced by what was measured |
| A mutation entry survived after the removal | its test had gone with the code; I looked for entries of removed lines, not for entries whose test was removed |
| The gate in five calls | failures above, a merge of `pc-line` that touched `frames.json`, and the pause for the owner's machine |

- **The machine:** my gate's lint could start 32 clang-tidy at once, which the lead thinks
  is what made the owner's desktop lag. The brief said 3 jobs and `nice`; I took both for
  enough and never looked at what lint starts. And when the lead had stopped `gate drive`,
  my script went on to `gate sd`: a chain of gates in one job has to end when one is
  killed.
- **Good:** reading the logs of the first gate whole gave all failures at once, and part two
  ran on meanwhile with `-k`.

## Recommendations

- **Prompt (`merge-worker`):** the brief names the program in the tree that calls the result.
  For a rare fault it says what a user loses by a refusal.
- **Agent file:** a count over faults that a search invents is not a measure of worth, and its
  rest is no list of work.
- **Agent file:** when a reader finds that a feature harms somebody else's data, the answer
  names the refusal first, with its cost, before any repair.
- **Agent file:** a chain of gates in one job stops when one of them is killed (exit status
  over 128).
- **Tool:** `check.py precheck` could name the `*_cost_runs` and `*_frames` tests of a
  component whose public class changed. Two batches in a row found them at the gate.
- **Code, small:** the digest count in `drive_flush_test`, and the two empty rows of
  `drive_copies_test`.
- **Code:** what of the 2,352 bytes in `load()` a program can be spared that never reads a
  damaged card.
