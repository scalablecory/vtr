# Self-review: the repairs of the two BCM2835 reviews (13f)

## Header
- Date: 2026-12-23. Plan items: 13f's review sub-items of `hal/bcm2835`, findings BDG-01
  to 08 and BSF-01 to 11.
- Branch `pi`, reviewed off main; the coordinator pushes it and the Linux lead merges it.
- Merge notes: none yet. Conflicts when taking in main and the reviews were in generated
  sections only (`PLAN.md`, `plan/reviews/README.md`).

## Process
- The two causes that repeated (a line shared with a device's write; `next_due()` blind to
  a cancel) were searched for in every driver before the first repair. That found five
  more drivers with the second fault, and one (DWC2) with the first. The second review
  then found the same two causes in the PWM and in the property buffer: my search had
  looked for operation queues and for DMA engines. The PWM keeps its applies in a list of
  its own, and the VideoCore is not a DMA engine. A search for a cause should start from
  what the contract says ("due when `poll()` can act", "a device writes this memory"), not
  from the type that had the fault.
- A shared rule (`machine::owns_dma_lines`) made the later repairs small. For the PWM the
  same step was `update_slot::due()`, which removed a special case from the simulator.
- The test beside each repair was written first from the review's repro. One repro was
  wrong (it took an 8-bit frame as one byte), so repros are read, not pasted.

## Inefficiency
- The gate was started without `--base origin/main`: on this machine the local `main` is
  157 commits behind, so it began to lint hundreds of files. An earlier self-review of
  this branch says so in its first line of "Inefficiency", and I read it only while
  waiting.
- A stray `cat > /dev/null` in a command waited for input until its limit of 2 minutes.
- Looking for a way to compile changed templates for 32 bits took three tries: the link
  probe fails in QUIC, `tools/probe.py` compiles for the host only, and the simulated card
  needs `<set>`, which the freestanding headers refuse.

## Rework
- Two of 37 new mutants survived at first. In one the oracle counted releases that the
  model does not count for an unknown tag; counting messages is exact. In the other the
  case lacked an apply that is both replaced and canceled: the table of the four states
  should have been written before the test.
- Adding the alignment check to `parse_framebuffer` made an older case pass for the wrong
  reason: its address past 1 GiB was also unaligned. It was seen only because the case
  beside it failed. Every case with a hand-written bad input has to be read again when a
  check is added before the one it aims at.

## The work product
- `machine/dma_lines.hpp` is a free function that each driver has to call. The better
  place is the DMA domain's own contract, which is not mine to change here; until it says
  so, the next driver can forget the call.
- The coefficients of the thermal sensor have no default now. The old default was right
  for two of three SoCs and wrong for the only one we boot; the QEMU pattern had been
  written from the output, 5 degrees beside the firmware's own reading on the same line.
- BSF-05 is open: the contract promises more than two drivers do. The proposal is in the
  plan item.

## Scripts and tools
- Compiling a scratch file with a cross preset's flags: a mode of `tools/probe.py`
  (`-p qemu-cortex-m --no-run`) that takes the preset's compiler and flags from
  `compile_commands.json`. My script did that in 30 lines. It would have saved three tries
  here, and it is needed for each portable header until the link probe builds again.
- `check.py gate` could warn when local `main` is behind `origin/main`, or take the later
  of the two as its base.

## Instructions
- The brief asks for a 32-bit build of each portable change, and the one target that does
  it is known to fail. `freestanding_link_probe` stops at its first broken library, so it
  says nothing of the others.
- "Tick only where the report covers the area whole" was easy to follow, because the
  report has a "What was read" list. It says itself that the revision tables were compared
  with nothing but memory, so that item stays open.

## Recommendations
- [script] `tools/probe.py`: compile with a cross preset's compiler and flags.
- [script] `tools/check.py gate`: name a base that is behind `origin/main`.
- [rule] `.claude/rules/drivers.md`: memory that a device writes is whole cache lines, by
  `machine::owns_dma_lines`; `next_due()` is due at once when `poll()` can act on a
  cancel.
- [rule] `.claude/rules/tests.md`: when a check is added, read again each bad input of the
  checks after it.
- [code] `machine.hpp`: state the whole-line need on `dma_domain`.
