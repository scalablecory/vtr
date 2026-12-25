# Self-review: storage part three, `drive` for exFAT and what a cut leaves

## Header

2026-12-25. 12m's storage items: `exfat::drive`, `fat::volume::create()`, `may_be_older()` in
flash, the guides of `flash`, `block` and `drive`, a trial on a card of QEMU's. Branch
`storage-apis` at c8792b65a, merged as 6a9e1c3dc. Lead's notes: conflicts in `PLAN.md` and
`libraries/USAGE.md` only, regenerated; no fixes; the first gate was over the time limit.
Parts one and two are in `2026-12-24-12m-kept-and-drive.md`.

## Process

- The trial on QEMU's card found what no test had: `high_speed_card` had no
  `find_medium()`, so a drive never saw that card. A generic class whose parts are
  optional members (`requires`) needs a compile check against each device that it is meant
  for. That check costs a line, and would have come first.
- The torn long names came from one test with a name of 124 characters, written because four
  of eight mutants had survived. Every earlier test had names that fit one or two slots. Long
  inputs belong in the first test of a directory's writer.
- Three readers who had not written the code found more than my own second pass: the log lost
  over FAT, `create()` after an unsaved `remove()`, and `last_repair()`'s `tails`, which I had
  documented wrongly in `drive`'s README and in the first form of its guide. I wrote that
  sentence without opening `check_settle.hpp`, where the count is made.

## Inefficiency

- **The first gate took 22 min 36 s for seven components.** Where it went, by its own log:
  builds 8 min (linux-gcc 70 s, linux-clang 154 s, linux-asan 256 s), tests 6 min 28 s,
  standalone steps 4 min 34 s, `lint` and `deps` 92 s, all in one row. What would have kept
  it under 20 minutes:
  - `kept`, `block` and `flash` were finished at 68f737038, an hour earlier, but for a
    comment, documents, fewer draws in `kept_power_test`, and two line breaks that the gate's
    own formatter made. Their part of the gate was 4 min 20 s. Gated then, they would have
    left about 18 minutes for the other four, and `kept`'s one test to run again.
  - The three presets built before the gate, at the same time, which is allowed for different
    presets. The gate builds them one after the other, component by component.
  - The four small failures found before it. `check.py precheck` takes seconds and names the
    CHANGELOG line; I did not run it. The other three needed the examples run
    (`fat_log_runs`), one ASan run of `fat_torn_test`, and the formatter. They cost a second
    gate of 8 min 8 s.
- I added the seven up in one command because "gates once, at the end" was in the brief. Once
  for each component is what it means; the end of a component's work can be earlier than the
  end of the batch.
- The first run of the QEMU trial stopped at a limit of the trial itself (7999 lines), after
  300 boots. A trial says its own limit in its first line of output.

## Rework

- `fat_torn_test`: I cut the draws for emulated and ASan builds, and left a threshold that
  was right for 5000. A test that takes fewer draws has to be run at the smaller number
  before the commit; I ran it on linux-gcc only.
- A mutation entry of `kept` went stale because `lint --fix` joined two lines after the entry
  had been written. The rule "format first" exists; the commit before had skipped the format.
- `open_file`'s frame grew from 7.4 to 12.2 KB with Clang when it learned to make a file. It
  was split at once, since `drive_frames` failed. The 32-bit probe then failed on the split:
  it instantiates the whole class, exFAT's too.
- `drive`'s guide had a first form that wrote to a stranger's FAT partition while the
  program's log was on the exFAT one. The reader against the code found it.

## The work product

- `basic_drive` was right to be generic: exFAT needed one file of its own and no change to
  the calls. `may_hide_files`, a flag that told the two apart, was wrong in both directions
  and is gone. A flag that says "this file system does not have that problem" needs a test
  that shows the problem absent.
- A program that takes either kind of card needs 25 lines around the two drives.
  `vtr::any_drive` (12m) is worth doing next in this area; the example shows its rules.
- `create()` leaves `open()` with `.create` and `mkdir` without its promise. One way to make
  an entry would be better than two. Not worth doing now: a drive uses `create()`.

## Scripts and tools

- `check.py gate` could build the presets of all named components first, side by side, and
  print an estimate from the last runs before it starts, as `mutate.py --estimate` does. It
  would have said "22 minutes" before the 22 minutes.
- `check.py gate A,B` could skip a component whose files and dependencies have not changed
  since its last passing gate in this tree, and say so. The second gate was cut by hand.
- `lint --fix` could name the mutation entries whose text it has just broken; the check
  exists (`mutate.py --check-spec`), and `deps` finds it a minute later.

## Instructions

- The worker file's "Gates, mutations and footprints run once, at the end" collides with "20
  minutes for the whole end of a batch" from about five components on. Wanted: "a component
  that is finished is gated then, and not again unless it changed".
- `usage-guide` asks for two readers for each guide. For a short guide of a component whose
  siblings have guides they still found ten errors. The rule is right as it is.

## Recommendations

- agent: gate each component when its work is finished; the last gate takes what changed
  since.
- agent: a test with fewer draws on some build is run on that build before its commit.
- agent: before the first gate, `precheck`, the changed components' examples, and
  `lint --fix` followed by `mutate.py --check-spec`.
- rule (tests): code that writes names or records of several slots is tested with one that
  spans two sectors.
- code: a compile check, for each block device of the tree, that a drive finds its medium.
- script: an estimate and a skip of unchanged components in `check.py gate`.
