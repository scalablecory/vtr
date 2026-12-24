# Self-review: Hyper-V's idle source leaves an earlier timer armed

## 1. Header

2026-12-23. Phase 12k item 5, the sub-item about `hal/hyperv`. Branch `hyperv`, from
383850eef; not merged to main when this was written.

## 2. Process

- Reading the rule against this timer first was worth it. It fitted, but it needs to know
  the time, and `hyperv::idle_source` had no clock: that is the one change of an interface.
- The image from before the change was kept before the first edit, so both could run in
  turn on the same machine.
- The write is worth 645 ns on Hyper-V and 3.6 us on a KVM nested in it. I had only the
  second number until the end. The timer demo printing its own costs gave both.

## 3. Inefficiency

- The two gates, the platform's lint and `ci.sh deps` took 21 minutes, over the 20 of a
  batch's end. The same 324 files went through clang-tidy three times, 197 s each. `gate`
  takes several names and lints once for all; I gave it one at a time. `vectors.hpp`, of
  which only a comment changed, reaches most of those files.
- The count script asked the image for `/stats`, which the shipped image answers with 404.
  One run was lost.

## 4. Rework

- A mutant survived: the case for a lost expiry filled the message slot, and emptying it
  brought the message after all. A case that stops the timer behind the driver's back shows
  what was meant. The first case stays, under its true name.
- Adding a test's line to `CMakeLists.txt` joined two words (`..._testSOURCES`), exactly as
  the self-review of `x86_64`'s change says: Edit drops a space at the end of its text. Seen
  in the tool's echo of the file.
- The gates' lint failed on two scripts of main without their executable bit, which main had
  corrected meanwhile. I should have merged main before the gates, as my instructions say.

## 5. The work product

- `timer_cases.hpp` holds the booted cases for both timers, so a third idle source gets them
  by naming its clock and its way to expire early.
- `core_block::timer_armed` belongs to whichever idle source runs. This one clears it as it
  starts and ends; `x86_64::idle_source` has no constructor and does neither. After another
  source of its own kind that is harmless, since they share the register.
- On a hypervisor without a valid reference TSC page the two clock reads of a wait cost more
  than the write they save. No host seen is like that; the README says it.

## 6. Scripts and tools

- `count.py` (12k's self-review) was used again, with `/stats` taken out. As
  `tools/perf/exits.py` it should not need the image to have that page.
- `check.py gate hyperv,x86_64,x86_64-uefi` in one run would have saved two of the three
  tidy passes: read `tools/README.md` before the commands of a batch's end.

## 7. Instructions

- "Merge main into your branch ... then" gates: right, and not followed here.

## 8. Recommendations

- script: `tools/perf/exits.py`, with the guest's counters optional.
- agent file: name `gate A,B` where it speaks of a batch's gates.
- rule (`cmake.md`): begin and end an Edit's text at a line's end, not at a space.
