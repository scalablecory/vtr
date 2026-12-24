# Self-review: exFAT's lookup and free search, the Pi suspicions

- Date: 2026-12-23. Phase 13f, "From the whole-repository review" (WR-A9, WR-A2) and the
  open suspicions of the two `hal/bcm2835` reviews; the names behind `undecided` (WR-T8).
- Branch `pi`, commits e5ece918d, 1b27c4144, a43fa5d1d, 4df9776b2. Reviewed before the
  merge into main, at the PC lead's request, so it holds no merge notes.

## Process

- The benchmark cases came first and the binaries before and after were kept, so one
  window of five minutes measured everything, the rejected NameHash variant included. Keep
  that order.
- The review's suggestion (reject on the name length) was checked first. It is not enough
  for names of one length; leaving the set at the first name entry that differs is what
  makes both cases three to four times faster.
- The specification calls a different NameHash a sure mismatch, and also says that no
  entry may be used before the set's checksum is verified. A test with a wrong stored
  hash decided it: that file is found today, so the hash is not used. I should have
  written that test before the variant.
- The FAT search was measured before it was changed, and was then not changed.
- The mailbox was changed twice: the drain first got a bound of its own, then one shared
  with the wait for the full flag. Writing down the longest wait of the whole call before
  the first version would have shown that two bounds add up.

## Inefficiency

- A footprint diff was started just before the quiet window and had to be stopped and run
  again. Ask for the window before starting a job of minutes.
- I guessed two test names of `storage_demo` for kvm-x86_64 (`storage_demo_qemu`); the
  tests are named after the image, `storage_demo_uefi`. `tools/check.py list` first.
- The exFAT tests that need exfatprogs count as failed here, so every run of the exFAT
  gate on this PC ends in `[FAIL]` and is read by hand.

## Rework

- I removed the limit "clusters not yet tried" from the free search as redundant. The
  wrap-around test failed: a search that finds nothing must end where it began. The limit
  is back, with a mutation entry.
- A fuzz merge replaced files of `exfat_repair_fuzz_corpus`, a target whose code had not
  changed; the 742 files were restored.
- The README line about the random generator first went under SDHOST's list; it is now in
  "Known hazards".

## The work product

- `detail/bitmap.hpp` is a pure function over bytes, which is why it could be compared
  with the bit-by-bit search over random ranges. The same shape would serve FAT if its
  search ever needs it.
- A lookup and a listing now leave a set in different places of `detail/scan.hpp`.
  `exfat_lookup_test` holds them together over damaged directories; a third reader of sets
  should be added to that comparison.
- The mailbox's wait still spins the core for up to 1 s. That is the next batch's item.

## Scripts and tools

- `tools/fuzz/campaign.py --no-merge` runs a target without touching its corpus. I did not
  use it for the rerun that only checked, and had to restore 742 files.
- `tools/check.py`: a test skipped only because a named program is missing could be
  reported apart from a failure, with the program's name, and still not count as passed.

## Instructions

- The worker brief says the self-review follows the merge; on this PC the lead asks for it
  before. The brief could name that case ("reviewed off-main handoff" is close).

## Recommendations

- agent: a fuzz rerun of a target whose code did not change uses `--no-merge`.
- script: `check.py` names tests skipped for a missing program apart from failures.
- rule: a test for what a check would lose is written before the check's fast variant.
- agent: run `check.py list` before naming a test of a component not worked on that day.
