# Self-review: storage in runs of sectors, and a card or stick exchanged in use

## 1. Header

- 2026-12-23, the PC's task C, branch `pi`. Plan: phase 13f, "12. FAT and exFAT in runs of
  sectors", and three items it led to: the cache that starved a step, the SD card as a
  block device, the exchanged card. Also the owner's mark on every storage demo's disk.
- Written before the merge, as the PC's lead asked. It covers both halves, FAT and exFAT.

## 2. Process

- **The device was measured first, and that was right.** One boot each on NVMe and SD
  answered the plan's stop condition before any code. The SD answer was "slower through
  SDHCI" for a reason of QEMU's own, so without NVMe the item would have ended wrongly.
- **I would write the crash sweep's cases before the run code.** They decide where the
  flush goes. For FAT they came after, and one mutant survived until the case with a whole
  number of sectors was added.
- **Fuzz earlier.** 60 s of `fat_fuzz` found a defect that the FAT volume had since its
  first version (a cache full of dirty sectors asks for two FAT sectors in turn without
  end). It ran last, after the size work, and the runs then had to be rebased on its fix.
- **A concept check would have found the SD gap when `sd` was written.** `sd::card` said
  in prose that it was an `io::block_device`. No `static_assert` and no FAT mount existed,
  and it was not one.

## 3. Inefficiency

- **Size, four shapes.** Estimated 600 bytes, measured 2.3 KB. I tried a run held in the
  volume (saved 100 bytes in three volumes), a trimmed one that failed the request count,
  and a pointer form, about 20 minutes with the questions. What did pay came later, with
  exFAT: `[[gnu::noinline]]` on two helpers that the header already said were compiled
  once (533 bytes back for exFAT, 502 for FAT). I had believed the comment and not read
  `nm`.
- **Mutation estimates.** Two pairs: 14 minutes said, 2 taken (15 exFAT entries); 13 said,
  1.9 taken (15 SD entries). Each cost a question to the lead and a wait.
- `fat_run_test` copied a 20 MiB image for each of some 600 cuts: 17.9 s under ASan. A
  FAT12 volume proves the same in 3.7 s.
- Three pauses for measurement windows, each with the tree half built.

## 4. Rework

- FAT's run read did not compile for 32 bits (`-Wconversion`), and that was committed. I
  had compiled it for 32 bits only from a scratch file, before that line. Cause: no file
  in `tests/freestanding/` instantiated a volume. `storage_probe.cpp` now does.
- `run_sectors` inlined and unrolled eight times (above).
- The plan said that the storage demo links exFAT; it has three FAT volumes. Written from
  memory, corrected in two places.
- Mutant 0 of exFAT survived with the filter I gave it: the case named for the order of a
  sync's writes counts flushes only. Renamed; the crash sweep is the order's test.
- I launched one mutation run in the same step as its estimate, which was over the limit.
  The estimate is now a step of its own.
- Two test faults of mine: a model keeps a `never` fault until it is cleared, and the
  simulated card counts the first command after a reset it was not told of as a violation.

## 5. The work product

- `sector_run.hpp` and `sector_cache.hpp` in `block` are used by both volumes. What is
  still copied is each volume's `run_at()` and the read and write loops around it. Not
  worth sharing now: exFAT's bounds (valid data, contiguous files) are most of them.
- A volume is 55 to 70 KB, of which the runs are 1 to 2 KB. The item worth doing is the
  read-only volume, filed: a reader saves only 1.4 KB today.
- The exchanged card is found by comparing the CID at the next identification. It needs no
  change of the block contract, but each driver of removable media must do it by itself,
  and `usb::msc::disk` still has a gap (filed with its sequence). A medium's identity as
  an optional part of the block contract, which a volume checks at a flush, would do it
  once. That is a design for the Linux lead, not a fix.

## 6. Scripts and tools

- **A type's size per user, before any image:** `size_users.py ROOT PRESET SOURCE USER...`
  compiled one source per `-DUSER_x` with an image's own flags. Run about 15 times, in
  seconds, where a footprint diff takes minutes. `plan/tools.md` D18 asks for it.
- **An old header tree in a new benchmark:** `bench_old2.py NAME ROOT OUT` rebuilds one
  benchmark with another revision's headers, for `collect.py --ab`. B22 asks for it.
- `mutate.py --estimate` (A5): the two pairs above. Both specs' mutants shared one or two
  oracles that build in seconds.
- `mutate.py` refuses a whole spec when one oracle skips a case. Entries with a `filter`
  avoid it. The message could say so.
- `no_shell_edits.py` stopped harmless writes to the scratchpad four times (a relative
  redirect, an inline script). A literal absolute path passes.

## 7. Instructions

- `vtr-worker.md`: "a header-only template is built there only if a file in
  `tests/freestanding/` instantiates it: check, and add the instantiation when none does."
  Right, and I compiled a scratch file instead. The scratch file cost the defect above.
- "Before making a fixed pool grow…" has no counterpart for a cache: "a step that needs N
  slots at once is tested with the smallest cache and every other slot dirty" would have
  found the starved step when the volumes were written.

## 8. Recommendations

- **rule** (`drivers.md`): a driver whose text says that it models a concept asserts it
  (`static_assert(io::block_device<...>)`) and passes the contract suite through it.
- **rule** (`drivers.md`): a driver of removable media says what it does when another
  medium is found, and tests that nothing held for the first is written to the second.
- **rule** (`tests.md`): a cache is tested at its smallest size with every slot dirty.
- **rule** (`tests.md`): a case that copies a whole image per power cut uses the smallest
  volume that shows the behaviour.
- **script:** D18, B22 and A5 of `plan/tools.md`, with the evidence in section 6.
- **code:** the medium's identity in the block contract, as a design first (section 5).
