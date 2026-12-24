# Self-review: the batches `coro-gheap` and `core-defects`

## 1. Header

- Date: 2026-12-24. Task: defects the usage guides of phase 12l found in the core
  libraries, done by one worker on the Windows PC's WSL.
- `coro-gheap`, items 1 to 3: `coro`'s refusal of a class that is no frame allocator, its
  other finding, and `gheap`'s `collect()` answering `more`. Reported at 0eb87394e, merged
  as ec901a3b7. Item 4, what `gheap` retains, goes on on the branch `gheap-retention`.
- `core-defects`: `sync`, `buffer` (`chain`, `shared_slice`), `random` (`between`),
  `allocators` (`from_pmr`, `from_std`). Reported at d6c32d25f, merged as 954b2454c.
- The lead's notes: conflicts in generated files for the first; `PLAN.md`, the CHANGELOG
  and `mutations.json` of `allocators` for the second, where another branch had added
  beside mine. The image sizes in `README.md` and `showcases/hello-web.md` were left out,
  since another lead has them under claim. After the merge `deps`, a linux-clang build with
  86 tests, 42 tests on linux-asan and four boots passed.

## 2. Process

- I would grep every user of a type before making `coro` refuse it. The refusal of item 2
  was right for the cases it was written for and also refused `dns`'s IPv4 connector, whose
  `coroutine_frame_allocator()` had a requires clause it does not meet: nothing tells such
  a member from a private one. One commit on the branch
  (1d216ba12) does not build `dns`; d1c42a88e repairs it. The brief's rule "list every
  caller outside the component" covers this, and I read it as being about signatures.
- I would take a footprint diff of `hello_web` right after the first edit of `between`, as
  the worker file says. I took it after the commit. `between`'s wide loop inlined at each
  use had added 453 bytes on x86-64; two more variants still grew; the whole function out
  of line made the image smaller than before.
- Measuring before designing paid for item 4: the baseline of today's heap showed that the
  swing between full and a tenth, where it beats glibc, was what a bound could lose.

## 3. Inefficiency

- `ci.sh outer` ran twice for `core-defects` (638 s, then 610 s after merging main). The
  second was needed only because main had moved between the first and the report.
- I read a stale outer log once and took its count for the new run's.
- `outer` prints "0 own tests" for a tree-wide change. I spent time finding out that it is
  meant, and counted the tests in `build/ci-logs/ci-linux-gcc.log` by hand.

## 4. Rework

- **`between`, three times:** see above. Cause: a rule known and not followed.
- **The refusal in `coro`, twice:** see above. Cause: too narrow a search.
- **A gate failed on a CHANGELOG:** `rewrap.py` had split a hazard's title over two lines,
  and `check_release` wants it on one, equal to the README's. Cause: two tools disagree.
- **`buffer`'s guide went stale:** formatting `photo.hpp` after `usage.py sync` changed the
  quoted lines. Cause: the order of two steps; format first, then sync.
- **A test that did not fail first:** the case for `shared_slice` on two threads passed with
  the old code until its release function wrote to the shared memory. Running it against
  the old code found that; reading it did not.
- **A lint failure late:** a one-letter parameter in a public constructor of `chain`, found
  by the gate and not at the first build.

## 5. The work product

- `coro`'s check is a compile error with a message at the call, which is the right place.
  Its conditions are now in a concept and in twelve refusal tests; a thirteenth kind of
  near-allocator would still be found by a user first.
- `between` out of line is smaller and costs a call. No benchmark of it was taken. Worth
  doing only if a hot path uses it.
- `http`'s `turn_awaiter` is a use after free that I proved and did not fix, since `http`
  is another lead's.

## 6. Scripts and tools

- `tools/lint/rewrap.py` could leave a line alone that `check_release` compares whole (a
  bold hazard title). Saves the failed gate above.
- `tools/usage/usage.py sync` could be a step of `check.py lint --fix`, which knows which
  example files it reformatted. Saves the stale guide.
- `ci.sh outer`'s summary could say how many tests ran in the dependents beside "own
  tests 0", and the time the log is from.
- The hook against shell edits refused inline Python that only read files and printed. It
  could name what in the command it took for a write.

## 7. Instructions

- "list every caller outside the component" (`vtr-worker.md`, "Designing the change")
  speaks of "what an interface returns or throws". A new compile-time refusal belongs in
  that sentence.
- README image sizes: `readme_image.py measure --build --check` "with that first diff, so a
  changed image size lands in the same commit" contradicts a claim that reserves those
  files. The brief won, but only after I had written them once.

## 8. Recommendations

- Agent: add compile-time refusals to the rule on listing callers.
- Script: `rewrap.py` keeps hazard titles on one line.
- Script: `lint --fix` runs `usage.py sync` for the example files it reformats.
- Script: `ci.sh outer` counts the dependents' tests in its summary.
- Prompt: a brief that puts image sizes under another claim says so beside the footprint
  step.
