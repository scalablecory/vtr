# Self-review: the two split gaps and the Pi 3B's check sheet

- **Date:** 2026-12-23. **Task:** Clear_TT_Buffer and a TT's interrupt packets
  (`hal/dwc2`), the web image's SD card, a check sheet for a Pi 3B.
- **Plan items:** 13f, "DWC2 split transactions" and "The Pi 3B web image uses its SD card
  after boot"; 13k, "Raspberry Pi".
- **Branch:** `pi`, 21ad651aa to 2aee44e23. **Merge:** accepted and pushed at 2aee44e23. It
  held main's bb844ffd4 already, so it merged with no conflict. The SD card item waits for
  12i.

## Process
- Writing the check sheet found more than the code review had: the keyboard demo looked at
  one port of the hub, the SD demo called a boot card a failure, and the bus demos read an
  EEPROM while it was still storing. All passed on QEMU. "Could someone do this on a board?"
  should be asked when a demo is written.
- The SD card item was read before any code, and stopping took under an hour.

## Inefficiency
- One test took five attempts to see its mutant (the time a TT has starts again with each
  frame). I guessed at counters three times before I read what the driver does with a
  finished channel. Following the mutated value through the code first would have taken two
  minutes.

## Rework
- A test that had killed its mutant stopped doing so when I changed what a count means
  (`abandoned` at a lost start split). Only the run of the whole spec showed it.
- Two mutants did not build: an unused variable, and a `static_assert` on the function
  mutated. Both are in `tests.md`; I had not run the entries when I wrote them.
- A default condition passed by value to `transfer_queue::next` cost images without splits
  8 to 12 bytes. The footprint diff found it on its first run.

## The work product
- The budget is greedy and counts one frame. That is enough for a few keyboards, and the
  record says what it does not do.
- `usb_demo.cpp` now has three variants by macro. A fourth should be a file of its own.

## Scripts and tools
- `check.py gate rpi-3b` picks the preset kvm-x86_64, which has no such target. The gate
  should take a platform's preset from where it is registered.
- `mutate.py --estimate` said 41 minutes for a run of 7 min 42 s.

## Instructions
- None was in the way. "Stop there and tell me" for the SD card item was exact.

## Recommendations
- rule (`compositions.md`): a demo for a board says what a person plugs in and what of
  theirs it writes to.
- rule (`tests.md`): after changing what a counter counts, rerun the entries whose tests
  read it.
- tool (`check.py gate`): the preset of a platform.
