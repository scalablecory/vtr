# Self-review: board support pages (12n, batch 1)

2026-12-23. Phase 12n's batch 1, branch `boards` from 7cf9a4810. Reviewed before its merge
into `usage`, as the PC's lead asked. The lead reviewed the first two pages while the rest
were written; a fresh session's check of the rows is still to come.

## Process

- Two boards first, shown to the lead, was the right order: the wrong word ("modeled" for
  libraries that only ran their own tests) was corrected before ten more pages had it.
- The check that a named test links what it is named for came last, and it should have come
  with the tool. It found a wrong claim at once (`barrier` in the SMP demos of both UEFI
  boards) and led to the defect in `tools/cmake_tests.py`.
- The planned boards' rows should have started from a search of every phase file for the
  chip's name. I wrote "In no plan item" for the RP2350's watchdog and ADC from the
  README's list of what is not supported; 13e's item F3 names both. The ZCU102's USB was
  the same: the page said that the plan had no work on it, and 13f runs the DWC3 there first.

## Inefficiency

- Test commands were printed whole, several times, to see which machine a test boots. They
  filled more of the context than all the pages.
- Facts for ten boards were gathered before the manifests were written, and then partly
  gathered again.

## Rework

- `tools/cmake_tests.py` took every included file for one with `include_guard(GLOBAL)`; two
  of them have it. Cause: a comment that said "every cmake/ helper has one", true when it
  was written. Only links and commands were wrong, never a test's name, so no earlier check
  could notice.
- Tests and mutation entries of the first commit followed the new level.

## The work product

- "exercises" is a claim by a person that only a reader can check. The tool refuses what is
  impossible (a test of another machine, a component that is not linked), not what is
  untrue. Finer evidence would be coverage of an image's functions; not worth it now.
- Many boards share rows (the two Pis' SoC). They are repeated in two manifests: a shared
  part would save about 40 lines and make each manifest harder to read.
- The counts treat each row alike, so a board with finely cut rows looks further along.

## Scripts and tools

- `tools/check.py list` could print one test's command, machine and image in a line:
  `check.py list --command TEST -p PRESET`. I wrote that as inline Python four times.
- `boards.py check` runs in about the time of reading six presets; if deps grows, the
  presets' parse could be shared with the other checks that use `cmake_tests.py`.

## Instructions

- The phase says that `tools/check.py list` resolves each name and that `ctest -N` gives the
  tests. Both need a configured tree in some cases, and `ci.sh deps` must not; reading the
  CMake files does both. The item's text now says what is built.

## Recommendations

- Script: `check.py list --command TEST` (above).
- Rule (`.claude/rules/plan.md` or the phase): before a document says that the plan has no
  item for something, search every phase file for it by two names.
- Plan, for the Linux lead: no item covers the ESP32's own Wi-Fi, Bluetooth or flash.
- Hardware: record a Hyper-V run with `tools/hyperv/hv_run.py`; it would be the first
  "tested" row of any board. (Done the same day: six runs.)

## After the second reader

- The tool held the emulator's tests to what they link and exempted the board's own tests,
  the ones that give the highest level. The strictest check belongs on the strongest claim.
- `record` asked only for the lines a test prints, which QEMU prints as well. A record of
  where something ran needs a line that no other place can print; I had not asked.
- "Unfinished" meant "a component is named", so a driver written for another board made
  this one look begun. The phase's own words ("code exists for this board") said otherwise.
- One demo said in its first lines that the emulator cannot show what I credited to it.
  Read the head of each demo before naming it, and search for "cannot show".
- The first picture of the screen came after the machine had stopped, and a run was
  repeated: read a demo's running time before choosing when to act on it.
- Recommendation (skill `add-board`): the manifest's `board_mark` is written with the
  bring-up image, by looking at what the emulator prints in its place.
