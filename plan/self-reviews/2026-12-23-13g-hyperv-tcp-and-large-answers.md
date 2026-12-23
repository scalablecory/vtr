# Self-review: Hyper-V batch 11, resent segments and what limits large answers

## Header

- Date: 2026-12-23. Task: batch 11 of phase 13g (M9): the record on late segments on the
  real host, segmentation offload over NetVSC, and what limits hello-web's large answers
  over HTTP/1.1, HTTP/2 and HTTP/3.
- Plan item: `plan/phase-13g-virtual-machines.md`, the Hyper-V compositions and NetVSC;
  patches for the Linux lead in `plan/briefs/windows-pc-patches/`.
- Branch: `hyperv`, not merged to main when this was written. The PC's lead accepted it at
  25e6b31f2 without changes; `windows` changed the same patches README and merges this
  branch.

## Process

- HTTP/3's cause was found by changing one number in the client, its acknowledgement
  delay: rate times delay was constant. That took minutes, and came after profiles and
  counters on the server. For a transfer limited by a window, vary the round trip first.
- The cost of a frame at half the segment size answered the question about segmentation
  offload before any of it was built. That order was right.
- The three HTTP/3 ring sizes should have been built from one base with every earlier patch
  applied. They were not, which cost the rebuild below.

## Inefficiency

- `ci.sh outer` stopped at its 20 minutes and its remainder took another 322 s. On this PC
  the tier does not fit one run at 10 jobs.
- A fuzz run started while its preset was unconfigured built far more than its target.
- One real-host boot measured nothing (the segment size below).

## Rework

- The 730-byte segment experiment was put in `tcp_input.cpp`, which sets the size for a
  connection the stack opens; a server's is set in `tcp.cpp`. Cause: the first match of a
  grep was taken without checking which side runs it.
- The first HTTP/3 variants lacked the AES patch and showed a fourfold difference in CPU
  time that was AES in software. Cause: no list of patches recorded with each binary.
- The check of listener options demanded `no_delay` on every port; the echo and discard
  ports have no use for it. It now names 80 and 443.
- Two figures in the record were corrected after a second reading of the logs (a run
  described as within a range it was just below; 18% for 19%).

## The work product

- Two of the defects were defaults that nobody saw: `cpu_features{}` means no AES
  instructions, and `io::no_delay` is off unless asked for. Both patches add a check, but
  the types still allow the silent default. A `cpu_features` without a default constructor
  would make forgetting it fail to compile, as the seeds' fields do.
- `h3-send-ring.patch` fixes the rate by reserving 32 KiB for each stream, used or not.
  That is against `INTENT.md`; the next batch looks at a ring that grows.
- The seven patches apply only in one order, which only their README states.

## Scripts and tools

- Applying a series of patches, building and testing with them, and putting the tree back
  was done by hand several times. `git apply --index` and a reset leave the files a patch
  created. A `tools/patches.py check DIR` that applies the README's order in a scratch
  worktree and runs the named tests would replace it.
- The rate of an HTTP/3 download by acknowledgement delay lives in a scratch script
  (`h3_ack.py`). With a `--ack-delay` option in the tree's HTTP/3 client it would have been
  one command.
- The compiler cache keeps paths of another worktree in its debug information, so
  `coro_exceptions_detached_qemu` fails here for no fault in the tree. It took a failing
  QEMU test to find that.

## Instructions

- `vtr-worker.md` says never to run `tools/ci.sh outer`; the PC's lead asks for the affected
  presets at a batch's end. The 20 minutes hold only if the list is chosen by hand.
- docs-check refuses a path in backticks that only a patch creates. The rule for proposals
  (plain text) covers it, but does not mention patches.

## Recommendations

- code: no silent default for `cpu_features` where HTTPS is built (the Linux lead's).
- tool: `tools/patches.py check`, as above.
- tool: an acknowledgement delay option in the HTTP/3 test client.
- skill (`measure`): for a transfer below the link's rate, vary the round trip or the
  client's acknowledgement delay before profiling; record the patches in each binary.
- skill (`measure`): before changing a protocol constant for an experiment, confirm in one
  capture that the changed side is the one that sends.
