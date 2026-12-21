# Self-review: 12g T1, the boundary chain's open sub-items

- Date: 2026-12-21
- Task: finish T1's three open sub-items (a `task_scope` case, `coro_exceptions_qemu`
  prints the chain, the footprint check for programs without the capture)
- Plan item: `plan/phase-12g-showcase.md`, T1 (0107 items 1 to 3)
- Branch: `worktree-agent-ad77796f2f3f0d80e`, tip `ab9f7ac5`; merged to main as
  `94072449`
- Lead's notes: merged and pushed, deps rc=0; no fixes needed after the merge

## Process

- I wrote the image's SYMBOLIZED regexes from the kvm-x86_64 output, then ran the other
  four presets. Two presets failed on things one probe per preset would have shown. On
  aarch64-kernel, uefi-common's runtime relocates the image, so the frames need the
  image line. On cortex-m and riscv32, the destroy functions' DWARF names the `.Frame*`
  parameter, not `int`. Next time: one boot per architecture first, then regexes that
  hold on all five.
- I read the sub-item "prints the chain ...: the panic for an exception that leaves a
  detached task prints no record" as saying why the item was open, not as asking the
  panic to print a record. I said so in the tick, but did not ask the lead. A one-line
  question at the start would have settled it.
- I ran the footprint check last, after the tests and mutants. It found the only real
  gap (the starter's header). Running it first would not have changed the work, since I
  did not change `coro`, but the lead would have known sooner.

## Inefficiency

- **The pre-T1 footprint comparison** cost about 15 minutes of my attention, not
  compute; ccache made the builds fast.
  - `footprint.py diff --base 42c1e5db` against the branch was useless. 1,376 commits
    lie between, including the frame-pool removal (`2b5478b1`), so the diff showed about
    100 changed names, nearly all allocator symbols.
  - I had to find which commits make up T1 by hand (`git log 42c1e5db..73d5f1c3 --
    libraries/core/coro`). Then I created two scratch worktrees (`42c1e5db` and
    `1f6b10fc`), configured and built three targets in each, found the binaries with
    `find`, and ran `footprint.py diff A B` three times.
  - The cause took another round: `llvm-objdump-20 --disassemble-symbols` (`-C` breaks
    local symbol lookup), then a `sed` to mask addresses before `diff`.
- I ran the QEMU suite on all five presets twice (15 tests each time), because of the
  regex and image-line misses above.
- `mutate.py --append-to` with `-p kvm-x86_64` did not store the preset. The entry then
  failed `--check-spec` (`coro_exceptions_qemu` is not a ctest name in linux-gcc), and I
  added the preset by hand.
- The first `ci.sh deps` failed twice: a new 0107 citation in `coro_exceptions.cpp`
  needed the Governs line, and my rewrite of `symbolize.py` made entry #1 stale. Each
  deps run takes about 107 s. I should have run `mutate.py --check-spec` on the tool spec
  right after editing `symbolize.py`, which the rules already say.

## Rework

- **Symbolize regexes and the image-line condition, rewritten once.** I assumed kernel
  images run at their linked address and that DWARF names match across targets. Both
  were wrong.
- **The in-image check ("all nine chain frames equal"), relaxed to eight.** Clang elides
  `chain(8)` into `chain_top`, and the elided frame is named by its `.cleanup` clone.
  Decision 0107 item 2 says exactly this; I had read it and still wrote the strict
  check.
- **Mutation spec fixes.** Symbolize entry #1 was rewritten after my own edit (a missed
  rule step). Entry #66 got its preset by hand (the tool did not keep it).
- The lead made no fixes after the merge.

## The work product

- The `task_scope` case proves the chain ends at the scope's starter. Its mutant
  (#65) also dies in the three-awaits-deep case: no mutant is unique to the scope
  path, because the scope reuses `start_detached`. That is honest, but the case adds
  evidence rather than covering new code.
- The image prints only the awaited part, not the machine frames. Printing both would
  show the whole record, but would make the log longer on the MCUs.
- The real finding is the gap. The detached starter's header grows its frame by 16
  bytes (one size class on x86-64 Clang) and adds an `exception_ptr` release to its
  destroy, in every program, with or without the capture. That conflicts with 0107
  item 3's "nothing is added", and it is the owner's decision. The GCC forwarder fix
  (always inline) is small and worth doing with that decision.

## Scripts and tools

- **`footprint.py diff --base REV --head REV TARGET`**: build TARGET at two revisions
  in scratch worktrees and diff them. It takes two revisions and a preset, and prints
  the usual sections and symbols output. It would have replaced the hand-made worktrees,
  builds and binary lookups (about 10 commands). It should also have a `--disasm SYMBOL`
  mode that prints the address-masked instruction diff of one symbol between the two
  builds: I ran that pipeline by hand twice.
- **`mutate.py --append-to` with `-p`**: keep `-p` as the entry's `preset` when the
  oracle is not a test of the default preset. As it is, the appended entry is stale at
  once.
- **`tools/symbolize/symbolize.py`**: its DWARF names differ by target, so a
  `SYMBOLIZED` regex written on one preset fails on the MCUs. A note in
  `cmake/vtr-native.cmake` beside `SYMBOLIZED`, saying to match the function's qualified
  name up to `(`, would have saved the second round.

## Instructions

- The brief says: "footprint.py diff --symbols for programs without the capture, against
  73d5f1c3". My branch changes no library, so that diff is +0 by construction. The plan's
  claim ("as before") needs the revision before T1. The brief should name the comparison
  that tests the claim, here pre-T1 `42c1e5db` against `1f6b10fc`.
- `.claude/rules/tests.md` says "Before asserting on a counter ... read where it is
  incremented". No rule says that a hand-written expectation about frame identity must
  allow for elided clones. 0107 item 2 has the fact, but the image-test rule does not
  point to it.
- The sub-item text "prints the chain ...: the panic ... prints no record" reads either
  as a requirement or as the reason the item is open. A plan item should say which.

## Recommendations

- **script:** `footprint.py diff --base REV --head REV` and `--disasm SYMBOL`, as above.
- **script:** `mutate.py --append-to` keeps `-p` as `preset` when the oracle is not a
  test of the spec's default preset.
- **prompt:** a footprint claim's brief names the revision before the feature, not the
  branch's base.
- **rule** (`.claude/rules/tests.md` or `cmake/vtr-native.cmake`'s comment): `SYMBOLIZED`
  regexes match the qualified function name up to `(`; write them only after one boot
  per architecture.
- **plan:** an open sub-item states its requirement apart from its evidence.
- **code (owner's decision):** the detached starter's header cost and GCC's forwarder,
  both recorded under T1.
