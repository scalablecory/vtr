# Self-review: raster, the library and its speed

- **Date:** 2026-12-27. **Plan item:** 12q, "Faster, in WebAssembly and native", and the
  library before it, whose own review is `2026-12-26-12q-raster.md`. Decision 0268.
- **Branch:** `worktree-agent-a1229a500c447db52`, 3d49ff990, merged as 7a96ad3b8.
- **The lead's notes:** no conflict, no fix but the text of a claim. A reader looked three
  times and found a fault that is seen each of the first and the third time.

## Process

**What would have shown the fault of the part that ends too early, before a reader did.**
Three areas beside each other in a column were not drawn, because the sums of their widths
and of their widths times places are both 0 (9c86d2448, cured in db9f8f7c6).

- *Random areas on a coarse grid.* I had run 40,000 random groups of the same kind against
  the slow count, with places in hundredths and in 4096ths of a pixel: none was wrong but
  for a tolerance. On quarters of a pixel 978 of 800,000 pixels are wrong, in a run of
  seconds. A fault that needs two numbers to be equal is not found by fine random numbers.
  The fuzzer has the same gap: its places are fine too, and a minute of it was clean.
- *Asking for the proof.* I had met the fault twice in a smaller form. First the widths
  alone were not enough, so I added the places. Then a mutant lived that left the widths
  out, and I killed it with an example made by hand, 3, 4 and 5, in which one of the two
  sums is 0 by chance. That was the moment to ask whether both can be. I had a
  counterexample to each sum and took the pair for a proof. What the condition has to say
  is one sentence, "at each place the turns add up to 0", and the code that says it is
  fifteen lines.
- My message to the lead named the right question for the reader: can a part end where
  something still goes on below it? A question that I can write down for somebody else I
  can try myself first.

**Whether the slow count could have been the first test.** Yes, and it should have been.
`fuzz/edge_area.hpp` has 63 lines and needs only the list of edges, which did not change.
I committed the new core at a3a17cbcf and the count after it at 9db0a0d92; the fuzzer's
older count allowed 6 % of a pixel on average, so it could not see one lost slice. With
the count and random crosses first, the reader's first finding (a slice lost where two
steep lines cross) would very likely have failed while I wrote that function. It would
also have shown that the *old* way was off by 1/8 at upright sides, which the first batch
learned from the fuzzer by luck. What it could not have found is the write outside the
memory: that is in the making of the edges, which the count takes as given. For that the
fuzzer needed odd numbers *among* good ones.

**What the next speed batch should do first,** in this order:

1. The slow count of the answer, and random inputs on coarse grids and on fine ones.
2. Every benchmark that exists, counted in instructions, as a limit in a test
   (`counts.json`), before the first change. Mine came after the core. So ten thin lines
   were three times as slow (14.2 to 42.5 million) for several commits, and nothing said
   so until I compared all of them with main by hand.
3. A profile of what a person waits for, by parts (`time.html?parts`), to say what can be
   won at all. Of the 4.3 ms that a knob's step lost at 2343 wide, 2.1 are clearing and
   laying what had not changed, and 2.0 the drawing itself.
4. The question which *ordinary* inputs take the new way's worst path. For the columns it
   is lines that lie almost on each other, which each chart with several curves has.

## Inefficiency

**Why a busy machine's numbers misled twice, both times about ten lines.**

- The first time it was not the machine: I had no time at all, only instructions, 14 %
  more natively, which I reported as such. In the window the browser was 28 % slower. I
  had written nothing about the browser, and should have said that it was not measured.
- The second time I ran both builds in turn, eight rounds, and took the least time of
  each: 1.88 and 1.87 ms. The window's median said 2.15 and 2.20. I wrote "no slower" into
  the commit's title. The least of eight runs answers another question than the median.
- The quiet windows do not agree with themselves either. The same old build took 1.79 ms
  in the first and 2.15 in the second, in the browser, and 1.53 and 1.60 native. So "2 to
  4 % slower" is smaller than what lies between two windows, and no run of mine or the
  lead's can say whether it is so. Instructions say 11 % fewer. What would settle it is
  many short turns of both builds in one window, with the spread printed.
  `tools/bench/collect.py --ab` does that for programs; for the browser there is nothing.

Other time that bought nothing:

- Fewer slices for many edges (be386c07c) was built, tested, documented and taken out
  again (261639dba), since it showed in a dense wave. The wave of a sound was in nobody's
  test until the reader drew it, though it is the next use that one thinks of.
- The whole mutation spec ran three times, about 10 minutes each, since the header under
  it changed after each. The second run was before the reader had seen `parts`.

## Rework

- Finding 1, a slice lost at a crossing: a function returned one number for two things, "a
  place to cut" and "done", told apart by comparing it with an end. Rounding made them the
  same. An optional would not have had the fault.
- Finding 2, a write outside the memory: one call took the raw places where all others
  went through `within_reach`. The fuzzer had made odd numbers from random bytes, so
  hardly ever one beside good ones.
- A `continue` in a `do` loop goes to the condition: seen in the counted instructions
  before a test ran, and it would have ended parts too early as well.
- The title of 12697bcee is wrong, and cd1b0f7bf says so. A message of 9c86d2448 said
  "less than half" for three shapes where one is at 60 %; I checked it after the commit
  and mended it before anybody had it. Numbers belong into the message from the file,
  before.
- I tried once to change a test's file with a script meant for scratch copies. It was
  refused, rightly.

## The work product

- `column.hpp` has 453 lines and four ways: two sides, parts, slices, crowded slices. Each
  has its reason and its numbers, but the lost slice, the slices that were too coarse and
  the part that ended too early were all there. I would not add a fifth.
- `parts` could replace the slices for most columns if it knew how to deal with lines that
  lie on each other. That is also where ten thin lines lose. It is one open item, not two.
- The comparison of the 392 pictures and the page's times are still scripts in `build/`,
  which go with the worktree. The first review calls that done in this batch. It is not.

## Scripts and tools

- *The pictures' comparison* (`compare.html`, `compare.sh`): two builds of the site, how
  many pixels differ by more than 1, and the most. Used after each step that changed the
  picture. It should be beside the site's tests.
- *The browser's benchmark, two modules in turn*:
  `browser_bench.py --ab OLD.wasm NEW.wasm`, with rounds, the median and the spread of
  each. My `wasm.sh` did it with the least time only. It would have saved the wrong title
  and perhaps the last window.
- *A benchmark with other headers*: I built `raster_bench` with some twenty copies of the
  headers, to compare ideas before one went into the tree. `insn.py` takes a base
  revision, not a folder of headers.

## Instructions

- "Report once ... with what you wait for" (`vtr-worker.md`) and a harness that asks for a
  report whenever a turn ends do not go together: three reports went out for one batch,
  two of them while I waited for a quiet window.
- "What a design says no stranger can do ... are tried in the first round" has a sister
  that is missing: what the design takes for a proof is attacked with inputs in which
  numbers are equal.

## Recommendations

- rule (`tests.md`): random numbers for geometry, times or sums are drawn on a coarse grid
  as well as a fine one; a condition that compares sums is tested where they are equal by
  chance.
- agent: for a new core with an old, slower answer or a plain count, the count is the
  first commit, and the core comes after it.
- skill (`measure`): a difference that is smaller than what lies between two windows is
  written as "not told apart"; a claim about the browser needs a run in the browser.
- skill (`measure`) or agent: a speed batch puts limits on the instructions of every
  benchmark before its first change.
- script: `browser_bench.py --ab`.
- script: `insn.py` with a folder of headers in place of a revision.
- code: the pictures' comparison and the page's times into `examples/website/tests/`.
