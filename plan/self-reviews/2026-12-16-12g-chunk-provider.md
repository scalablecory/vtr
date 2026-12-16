# Self-review: 12g (a), chunk providers that free what they give

## 1. Header

- Date: 2026-12-16. Task: phase 12g, "Pools draw pages on demand", sub-item (a)
  (decision 0113 item 2).
- Branch `worktree-agent-a9d4bc5c23aff4a5b`, last commit `8444bf16`; merged on main as
  `6919223c`. The lead's note: merged, push pending its checks; no fixes reported.

## 2. Process

- The order worked: read 0113, the provider header and contract, then grepped the
  providers' callers before designing. The grep (`region_provider` and
  `memory().allocate` across `platforms/`) decided the design: the platforms ask for
  arbitrary sizes (DMA rings, display cells, per-core memory), so a provider that
  serves only 2 MiB chunks could not replace `region_provider` in (a) without breaking
  them. Chunk size became a constructor argument with the page as default.
- I would have run `footprint.py diff` on one image before writing the tests, not after:
  the .data growth (+776, a field per region times 32 regions) led to dropping the free
  count and a second four-image diff (about 10 minutes). One image's diff after the first
  header compile would have shown it.
- I designed the contract's run case around `page_size()` first, then saw that a 2 MiB
  chunk provider would panic freeing page pieces of one chunk, and rewrote the file to
  take the unit from `chunk_size()`. Thinking through (b)'s configuration before writing
  the contract would have saved that rewrite.

## 3. Inefficiency

- A first `check.py test` run guessed two test names (`mmap_provider_test`,
  `sim_contracts_test`) and failed; `check.py list --exact allocators-hosted` lists test
  names, and I ran it only afterwards.
- I edited `provider.hpp` (an unused accessor) while the first footprint diff was
  building the branch side: harmless here, but it broke the rule and made that run's
  numbers slightly uncertain.
- I searched for a fork-and-wait panic helper by grepping `bool dies(` and found four
  copies in tests before finding `vtr/testing/panics.hpp`; the tests rule's shared-helper
  list does not name `panics.hpp`.
- Waiting: two four-image footprint diffs (about 10 minutes each, each building the base
  in a temporary worktree), a 14-minute mutation estimate (actual shorter), and the gate.

## 4. Rework

- Two mutants survived the first `--only new` run:
  - `allocate(SIZE_MAX, 1).error()` on a mutant that returned a value read the span
    pointer's low byte, 0, which is `out_of_memory`. Cause: calling `.error()` without
    first checking `!has_value()`. The fix is `REQUIRE(!huge.has_value())`.
  - No test freed a span starting below the bump and running past it.
- One mutant did not build (`skip = 0` left `base` unused under `-Werror`): the tests rule
  says to write `(void)name`, and I missed it.
- The release step failed once: a new Known hazard must also be named in the CHANGELOG's
  unreleased hazard list. Running `--only release` first, as the brief said, made this
  cost 6 seconds.
- I rewrapped two overlong README paragraphs (an old defect) and then reverted it to keep
  the arenas worker's merge clean; it stays open.

## 5. The work product

- Giving `span_provider` the free list kept every caller and the platform aliases
  unchanged, and the faulty simulated provider passes as it is. The cost: a type once
  documented as "stack discipline, for static storage" now rounds every allocation to a
  chunk; nothing in the tree depended on byte granularity.
- The images' cost is not zero:
  - .data +544: 16 bytes per region times 32 regions, plus 8.
  - .text +384 to +528 on x86 (allocate out of line at 271 bytes, plus boot-path
    inlining); +0 on AArch64, where section padding absorbs it.
  - A constructor path without the power-of-two assert for `region_provider::add`, and
    32-bit page and chunk fields, would cut about 200 to 300 bytes. Not worth doing until
    (b) changes the platforms' provider anyway.
- `used()` walks the free list. That is fine for a diagnostic, but (b) should not call it
  on a hot path.
- With a 2 MiB chunk, small platform allocations would each take a whole chunk; this is
  filed under (a) as an open sub-item for (b).

## 6. Scripts and tools

- I ran the four-image footprint diff as a shell loop twice. A
  `footprint.py diff --symbols --base REV -p P1,P2 T1,T2` mode would build the base once
  per preset and print one table, saving about half the base-side builds.
- Finding which background job is safe to edit beside took thought each time. A
  `check.py busy` that names the running builds and mutation specs of this tree, and the
  files they read, would answer it.
- `mutate.py`'s survivor report for the `.error()` case gave no hint that the test read
  UB. That cannot be detected cheaply; noted only.

## 7. Instructions

- The vtr-worker agent file says "fixed in its own commit, not only reported" for old
  defects. The brief said to keep the change to the provider files so it merges cleanly
  with the arenas work. The two conflict for shared READMEs; nothing says which wins (I
  followed the brief).
- The tests rule's list of shared helpers ("Search this list before writing a fake")
  omits `vtr/testing/panics.hpp`, while four test files carry their own `dies()` copy.
- The brief's "+0 or near it" for a change to an inline header's allocate path was
  optimistic: any change to an inlined function the boot path calls moves .text. A brief
  could say "measure and explain", as the result here needed anyway.

## 8. Recommendations

- rule (tests.md): add `vtr/testing/panics.hpp` to the shared-helper list; file the four
  local `dies()` copies (pools, time, executor x2) as an upkeep extraction.
- rule (tests.md): before `.error()` on a `std::expected` in a test, `REQUIRE(!x)`.
  Otherwise a mutant returning a value can read 0 as the first enumerator.
- script: `footprint.py diff` with several presets and targets in one call, one table out.
- agent: say which wins when the old-defect rule meets a brief's merge-isolation request
  (suggest: the brief wins, and the defect goes into the report as an open item).
- prompt: for a header change on the boot path, ask for "measured and explained" rather
  than "+0 or near it".
- code: the allocators README's two overlong paragraphs (lines 20 to 26, 89 to 100),
  after the arenas branch merges.
