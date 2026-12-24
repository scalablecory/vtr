# Self-review: `gheap-retention`

## 1. Header

- Date: 2026-12-24. Task: item 4 of `coro-gheap`, how much memory `gheap` keeps after a
  peak and how it gives it back. Branch `gheap-retention`, merged as e38935d9a.
- The lead's notes: `PLAN.md` was the only conflict. After the merge `deps`, tests on four
  Linux presets, boots on kvm-x86_64 and a windows-clang build passed.

## 2. Process

- I would settle which programs pay before writing the bound. The first version put the
  bound into every heap: 720 bytes of code and 384 of heap object in an image that has no
  use for it. I measured it after the commit, and the lead refused it. As a property of
  the store, known when compiling, it adds no field to the image that does not want it,
  and `gheap_demo` ended 192 bytes smaller.
- I would count calls to the system before choosing the margin that keeps the heap from
  giving memory back and taking it again. I chose it first and counted later, and the
  decision record then held a figure (82 calls) from before the fixes. It is 107.

## 3. Inefficiency

- `gheap-linux` was run late. Two of its cases assumed that no page ever goes back, and
  failed at the first gate, long after the commit that broke them. The library's users in
  the tree belong in the first test run after a change of behaviour, not only its own tests.
- A gate was started and had to be stopped, because `check.py precheck` then found a stale
  mutation entry in `gheap-linux` and a missing line in a CHANGELOG. Precheck comes first.

## 4. Rework

- **A test whose mutant survived.** "Steady returns" freed one block each 200 ms, which is
  too slow for the defect to show. A trace of the pages kept showed that 50 ms tells the
  two apart, 88 pages against 348.
- **A mutant that came to survive.** The average rule's entry was killed when it was
  written, and survived after three fixes to the code around it. Only the rerun at the end
  showed it. It needed a test of its own, with segments emptied unevenly.
- **Three defects that a question found.** The lead asked what happens in an hour without
  a call, with returns closer together than the window, and when `collect()` is called
  while the raise holds memory. Each was wrong: the hour halved the raise once, close
  returns put the halving off for good, and `collect()` answered `none` with memory still
  held. No test of mine had asked any of the three.

## 5. The work product

- The bound, the raise and the average are three rules that act on one number. Each has
  its test, but no text shows them acting together over a day. The `swing` case of
  `gheap_compare` is the nearest.
- The first 20 rounds were slower by 19% in one quiet window and 23% in the other, with
  the same counts of calls. The cause is not known.

## 6. Scripts and tools

- The trace of the pages kept, which showed that the "steady returns" test was too slow,
  came from a scratch program. A `--trace` of `gheap_compare` that prints time, pages kept
  and calls would have shown it while the test was being written.

## 7. Instructions

- "When you change a library's behaviour, also rerun the composition twins and host tests
  that observe it" is the rule that I missed for `gheap-linux`. It names twins and hosts; a
  library that supplies the memory of the changed one reads as neither.

## 8. Recommendations

- Rule (`tests.md`): for a rule over time, the test's list has the idle hour, events closer
  together than the window, and a call in the middle of it.
- Agent: name the dependents' tests in "After the first fix commit".
- Script: `gheap_compare --trace`, as in section 6.
