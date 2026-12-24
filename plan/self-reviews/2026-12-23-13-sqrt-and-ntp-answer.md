# Self-review: the square root, the NTP server's answer, and a merge with half a repair

## 1. Header

- 2026-12-23. WR-C7 (`sqrt`) and the NTP server's answer, and the merge of main's RATE
  repair with the bound on a burst; `plan/phase-13-precision-time.md`. Branch `speed`,
  41bc0cd5d, daf06a211 and the merges after them. Written before the merge into main.
- The lead's notes: merge first, because main had the first burst repair and the RATE
  repair but not the bound, so it could send 15 requests in 64 s.

## 2. Process

- Both items began with an instruction count, which ordered the work well: `sqrt` was
  1,486 instructions and is 14.5; the server's answer was 4,121 and is 2,714.
- The larger part of the answer's gain was in `timebase`, a division by a power of two,
  not in the server. I saw it only by reading the callees' counts. Reading `ntp` alone
  would have ended the item at the clock's second conversion.
- The RATE patch and the bound touched the same function, and both were mine. Git merged
  the code by itself and it was right, but only a comparison with the remade patch showed
  that; the conflicts were all in prose.

## 3. Inefficiency

- The gate failed on one skipped test: ntpsec's binaries are fetched into `build/` of one
  checkout, and a new worktree has none. They were in the main checkout all along. A copy
  and a run took 9 s, after a gate of 5 minutes had said FAILED.
- I passed `check.py test` a `-j` it does not have, and the command's exit status was that
  of the `tail` after it: a run of 0.06 s was reported as a success.

## 4. Rework

- `fmath.hpp` was at its size limit, so `sqrt` moved to a header of its own after it was
  written. The size check first, as the worker brief says, would have put it there.
- A comment named a test that I had yet to write. Nothing checks paths in a comment of an
  example.

## 5. The work product

- `sqrt` has three ways to one result: the instruction by two builtins, and integers. The
  integer one is also the constant evaluation, so each run-time test compares the two.
- `sqrt` is an instruction on x86 with GCC, but still integers with GCC on other targets.
  It costs nothing today: the only such presets are the Cortex-M33 and RV32 ones, which
  have no instruction for doubles, and both aarch64 toolchains are Clang.
- `showcases/hello-web.md` holds the image's table and is not mine to edit; the root
  README is. The two disagree until its owner measures again.

## 6. Scripts and tools

- `readme_image.py measure` has no way to write the root README alone. I ran it and
  reverted the other file, for the third time.
- `insn.py --base-rev` fails on a revision whose bench harness lacks `--iterations`.

## 7. Instructions

- "Gate the components touched" and a gate that fails on a skip do not say what to do
  with a test whose tool is absent from the worktree.

## 8. Recommendations

- script: `interop_ntpsec_test.py` looks in the main checkout's `build/interop` too, or
  the worktree set-up copies that directory.
- script: `readme_image.py measure --only README.md`.
- skill (`merge-worker`): when a patch waits for one side and its code changes on the
  other, name in the patches README the commit it needs; "applies only after its merge"
  was there, and the older copy was applied.
