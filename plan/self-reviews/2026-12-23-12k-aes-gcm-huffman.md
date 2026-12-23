# Self-review: 12k batch 1 (AES-GCM kernels, Huffman table, their measurements)

- Date: 2026-12-23
- Task: file the whole-repository review, add item 1's crypto benchmarks, build item 2
  (AES-GCM) and item 9 (Huffman).
- Plan item: `plan/phase-12k-review-speed-findings.md`, items 1 (part), 2 and 9.
- Branch: `speed` on the owner's Windows PC, 1c18c8441 to cb1d1794d.
- Lead's notes: accepted at cb1d1794d after reading both kernels, the wipes, the tails and
  the Huffman refill; no changes asked. Not yet merged into main when this was written.

## Process

The order was the brief's: the review, benchmarks over the old code (their binaries kept
as the base), kernels, tests, mutations, sizes, Huffman, the window, documents, gates. The
context ran out once, in the middle of trimming `x86_ctr`.

- The saved base binaries paid for themselves: every later comparison was one command.
- The two scope questions should have come first. The item says "eight blocks ... are left
  until these numbers ask for them"; I widened the cipher to eight before asking, trimmed
  its code to fit the budget, and then went back to four when the window showed a loss at
  64 octets. A table of width against message size on the first evening would have said so.
- The stack search was written late, as a test for a mutation entry. It found a real spill
  of H in linux-gcc's build. Written with the first kernel, it would have shaped the code
  (one array that holds H, no second local) from the start.

## Inefficiency

- About 450 bytes of `x86_ctr` were one auto-vectorized loop over the last 15 octets. I
  read the disassembly by eye to find it, twice.
- Trimming the eight-block cipher to the budget was work for code that was then dropped.
- Both gates ran twice (about two minutes each): the first run failed at `deps` on a
  preset I had configured only to test the Arm path.
- The first final report was an interim one: ending a turn to wait for GO made the harness
  ask for the report at once.

## Rework

- **H spilled to the stack:** `h` was a local beside `power[0]`; GCC at -Og kept a copy the
  wipe did not reach. Cause: I assumed that a register variable stays in a register.
- **A mutation survived:** the wipe's entry left out only the last power, and the test ran
  the open over the seal's stack. Two causes: one stack for two operations, and a mutant
  weaker than its claim.
- **The Huffman loop was written twice:** a table lookup inside the old loop gained 14%,
  because the refill ran, and was mispredicted, for each symbol. Moving the refill out of
  the symbol loop gave 28%.
- **Width 8 to width 4**, by the lead's rule, with one more `tls_bench` run in the window.
- **The commit message of 1c18c8441** says 20 findings are placed; it is 21. I counted by
  hand what `tools/indexes.py` could have printed.

## The work product

- `aes_x86.cpp` and `aes_arm.cpp` now hold the same GHASH twice, with a comment in each
  pointing to the other. A template over a small vector wrapper would remove the copy;
  with two users and target attributes on every function it is not worth it yet.
- `crypto_aead_fuzz` runs only the portable AES path. The new kernels are covered by the
  every-length test and 300 random cases, not by a fuzzer. Worth a small item: the target
  could pick the path from its first octet.
- The stack search covers AES-GCM only. The same helper would serve ECDSA signing and the
  handshake secrets; it should move to `tools/testing` before its second user.
- The Arm cipher still builds counter blocks through memory. No board can measure it yet.

## Scripts and tools

- **Symbol sizes of one object, before and after:** I ran `nm -S --size-sort` with a shell
  loop about ten times. `footprint.py diff A B --symbols` takes two binaries, but its
  output needs the filter by hand; a `--match REGEX` would do.
- **`tools/cmake_tests.py`** reports 44 tests as extra for `linux-aarch64`, a preset it
  otherwise interprets. Any worker who configures that preset fails `deps`.
- **`tools/indexes.py open DIR`** crashes with IsADirectoryError; it wants the README.
- **`tools/bench/collect.py`** has no `--filter`, so a question about five AES cases runs
  RSA and Ed25519 too: three minutes instead of one, in a window that stops two workers.
- **The load average is not the machine's load under WSL2:** processes on the Windows side
  do not show in it. The lead found browser processes there after the window.
- **`tools/readme_image.py`** rewrites `README.md` and `showcases/` together, so a worker
  who may not touch `showcases/` can only report the drift.

## Instructions

- The agent file says "On `PAUSE`, ... end your turn" and that only `SubagentHandback`
  reaches the lead. Ending the turn to wait for GO triggers a demand for the report. The
  brief should say how a worker waits: hand back an interim report, or keep a background
  job whose completion ends the wait.
- "Before asking for a quiet window, read the measured loop's disassembly"
  (`.claude/rules/tests.md`) was right, and did not help with the width question. What was
  missing is a rule to measure the smallest size too: a kernel made wider for long
  messages has to show what it costs a short one.
- The preset list for a component with an Arm kernel (`linux-aarch64`) is in no gate:
  `check.py gate crypto` never runs `aes_arm.cpp`'s tests.

## Recommendations

- rule (`measure` skill): on a machine under WSL2, look at the Windows side's processes
  before a window, and treat differences under about 3% as not shown.
- rule (`tests.md`): a wipe is proved by searching a stack of its own for each operation,
  and its mutant leaves out the whole wipe.
- script: `collect.py --filter TEXT`, passed to each binary.
- script: `footprint.py diff --match REGEX`.
- script: `cmake_tests.py` and the `linux-aarch64` preset; `indexes.py open DIR`.
- code: the AES path in `crypto_aead_fuzz` chosen from the input; the stack search moved to
  `tools/testing` with its second user.
- agent file: how a worker waits for GO.
- agent file: name `linux-aarch64` among the presets of a component with an Arm kernel.
