# Self-review: what a drive may erase

- **Date:** 2026-12-27. **Plan items:** `drive`, `any-drive` and `partition` in
  `plan/phase-12m-apis-from-examples.md` (batch 7); decision 0267.
- **Branch:** `worktree-agent-a0e7bed0f9b2b4656`, 19588eb40, merged as 724f6e3a8.
- **The lead's notes:** no conflict but `PLAN.md`; the checks on all presets were running
  when this was written. Two questions: how the forms relate, and the 38 KB.

## Process

**The three forms.** All three have the same look at a blank medium. What changed is what
lets a medium go without that look.

| form | what let a medium go | what was wrong |
|---|---|---|
| ec2aa821c | a blank look, or a first block that names a volume | a first block stays when another system takes the disk: md, ZFS and others write elsewhere |
| 02d4bb70e | the volume holds together, and no known mark is beside it | an exception of mine: the name of exFAT or NTFS counted before a partition table in the same block |
| dc359624e | the same without the exception, and exFAT is proven by its FAT too | none known |

- The brief said "behind a blank first block", and I took that for the edge of the
  problem. I made a table of media for the blank case, and none for the case beside it,
  where the first block says something. My tests were green because their media were those
  that I had thought of.
- The reader did one thing that I had not: it took each condition that *permits*, and
  asked who else leaves a disk in which it is true. That question gives the second form at
  once. Asked again of each exception in the second form, it gives the third.
- So this would have brought the last form at the start, before any code: the list of all
  that permits, one line each, and beside each line every system that writes to a disk and
  leaves those bytes alone. "In doubt refuse" was in the brief; the list shows where the
  doubt is. My half page for the lead had the places that are looked at, their order and
  their price. It did not say what a first block that is not blank may permit.
- The first form was also built and tested before anybody asked it that. A reader could
  have asked it of the half page.
- Item 2 went better, because the state was written down first (three writes, and what
  each cut leaves). Its mistake was of the same kind: the mark permitted when only the
  first write had arrived. There too the question is what else can be true when it is
  seen.

**When it was tested.** I ran lists of tests that I had chosen. `drive_bench` was not on
one, and it was broken from the first form on: its stand-in disk refuses reads in its
middle. The closing gate found it, in a run of 23 minutes.

## Inefficiency

- The first closing gate stopped after 73 s (an unused function for clang-tidy), the
  second after 1,426 s (the benchmark).
  `check.py test --component-set drive,any-drive,partition` takes 59 s on linux-gcc once
  it is built, and has the benchmark's smoke test. One run of it after the first form
  would have saved the long gate.
- 14 mutation entries had never run here though I believed they had: I kept a list of
  indices by hand over two summaries. The gate's note named them exactly.
- A `cat` without input held a command for two minutes, until it was stopped.
- Main was merged four times in the last two hours. The last merge brought new checks, one
  of which asked for the footprint of images that link a drive. I had measured
  `hello_web`, which links none of it: +0 there says nothing.

## Rework

- The rule itself, twice (above). Cause: a missing question, not a missing test.
- The sweep of cuts drew 60 cuts of each of the first five writes and two of each later
  one, to keep the test short. So the last write, the one that makes the volume, was
  hardly cut, and a mutant lived there. The choice was in the code without a reason beside
  it. The sweep now cuts the last twelve writes as often, on one disk,
  and its shard takes 2.3 s (linux-gcc, exFAT).
- The benchmark's disk, and `drive_unusable.cpp`'s unnamed namespace.

## The work product

**The 38 KB.** The list of foreign marks is a table of offsets and bytes already
(`mark_kinds`): 53 entries of 24 bytes, and one loop that reads the places. To
pack it closer would save a few hundred bytes. The rest, for `kernel_guides_note_demo`, in
bytes:

| what | |
|---|---|
| the bodies of coroutines | 18,828 |
| their clean-up | 7,752 |
| all else, the starts of coroutines, the plain functions and the table | 12,300 |
| of that, `names_exfat_volume()` | 5,372 |
| of that, `mark_kinds` | 1,272 |

So data in place of code is right, but for the reading and not for the marks. Five library
coroutines each have their own loop of "read a place, judge it". One that reads, with
plain functions that say where to look next and judge the bytes, is the same idea one
level up. `names_exfat_volume()` is an accident: it copies 512 bytes, each with its own
load, to look at eleven. I estimate 15 KB less from these and from fewer steps in the
drive. The other 24 KB are the feature. A few KB for all of it cannot be had with these
rules. The plan has the steps in their order; nothing was tried.

**Is the list the right mechanism?** As the second question, yes; as the first, never.
What protects a disk is that only two things permit: blank wherever we look, or a volume
that holds together and is alone. The list only covers a whole old volume under a system
that came later, and it can never be complete. No image of the real tools has been tried,
and that is worth more now than another entry.

**What I would change now:** `names_exfat_volume()`, a few lines. The one reader is worth
a batch only together with other work on these files, since it goes through all that the
mutants guard.

## Scripts and tools

- `careless.py drive` looks for an example of that name and tries nothing. That was my
  call and not a hole in the examples: `--component drive` finds four, whose command lines
  take no input. It could say so (`plan/tools.md`).
- `check.py test NAME "CASE"` does not find a case in a test that is divided: I counted
  the case's number by hand (`plan/tools.md`).
- `footprint.py diff --symbols` lists a coroutine's parts as names of their own. A script
  of 50 lines that adds them up answered the question about the marks in one call
  (`plan/tools.md`).
- The gate's note about entries without a verdict is very good. It would be worth having
  in `check.py precheck`, before the gate.

## Instructions

- "The gate last" and "build all items against fast, targeted tests" together leave a
  hole: nothing asks for the component's whole set on one compiler before the gate, except
  after an edit of `CMakeLists.txt`.
- "Measure an image that links the changed code (`nm` it first)" is in the worker's file.
  I read it, and still put `hello_web` into my list because the order at the end names it.
- The rule about a rule with "no", "every" or "all" ("gets the list of its things before
  its tests") is nearly the one that I missed. It speaks of tests, and I needed it for the
  design.

## Recommendations

- **Rule (`drivers.md` or `plan/rules.md`):** code that may destroy something begins with
  the list of all that permits it, and beside each line who else can bring about the same
  state. Every exception to a refusal is a line of its own.
- **Prompt (briefs):** for such work the fresh reader gets that list before the code, and
  the code when its first tests are green.
- **Agent file:** the component's whole set on linux-gcc (`--component-set`) after the
  first commit that changes what a library does, and after the last, before the gate.
- **Agent file:** the order at the end names "an image that links the change" in place of
  `hello_web`.
- **Rule (`tests.md`):** a sweep that tries some steps less often than others says why
  beside the number, and does not spare the last step.
- **Code:** the three steps under "An image that erases with a drive" in the plan.
- **Test:** images made by the real mdadm, zpool, LVM, btrfs, cryptsetup, GEOM and DRBD,
  on a machine that has them, read once with `find_foreign_mark()`.
