# Self-review: 12d web router gaps (created/Location, Accept fuzz, coroutine refusals, Allow constants)

## 1. Header

- Date: 2026-12-15. Task: four open sub-items of `web` in
  `plan/phase-12d-application-libraries.md` (a `created` result with Location; a second fuzz
  table for Accept negotiation; compile-failure tests for the coroutine handler's rules;
  the dispatcher item's first step, `Allow` constants per trie leaf).
- Branch: `worktree-agent-ab9ce67e0f79c6eca`; work commits dea30975, c585c1b9, 5a7207cf,
  3dedf748; merged as 48d906da.
- Lead's merge notes: merged with no fixes; the MEASURE (web_bench wall time) waits for a
  quiet window; the 415-against-406 ordering I reported is filed as an unticked sub-item
  under the routing core (406 is the wanted answer).

## 2. Process

- Item 1 was mostly there already: `web::created(value, location)` existed with a Location
  field. I found that only after grepping, about ten minutes in; the plan line ("results
  cover the statuses only") was stale. Reading `results.hpp` before the plan text would have
  framed the item as "validate and test" from the start.
- I ran the footprint diff at the first build of the Allow change, as the brief said, and it
  paid off: the first design grew hello_minimal by 260 bytes (a 80-byte offsets table and
  the arena fallback kept), which led to the `unions` flag and the compact table (-415).
  I did not do the same for item 1: I chose `uri::parse` for the Location check, committed
  it, and only measured hello_web at the end (+2,278 bytes), then rewrote it as a byte check
  and amended docs, tests, mutation entries and the plan. Measuring hello_web (the program
  that uses `created`) at item 1's first build would have saved a commit and a rewrite.
- The coroutine refusal tests went fastest: trying the four cases by hand with both
  compilers before writing CMake meant the CMake tests passed first time.

## 3. Inefficiency

- The `--only new` mutation runs were short (each under a few minutes); no waiting of note.
- The first gate failed at deps on `tools/tests/test_perf_lock.py`, which asserts on the
  machine's live measurement lock; a benchmark held it. That cost a 151-second deps step,
  then `--only tests,release,standalone,probe` (about 10 minutes, the standalone build 271 s
  of it) and a second deps run. Nothing of mine was at fault.
- Getting the callgrind numbers needed a hand-made driver (`insn_driver.cpp` and `insn.sh`
  in the scratchpad) that `#include`s `web_bench.cpp` with the bench macros redefined, plus a
  `git archive main` tree for "before". About 15 minutes; the router self-review proposed
  `tools/perf/insn.py` for exactly this and it still does not exist.
- One footprint run failed to build on `-Wshadow` (a parameter named like a member), seen
  only on the kvm-x86_64 clang build; a linux-clang build first would have caught it in the
  same time.

## 4. Rework

- Location check: `uri::parse` → a byte check, after hello_web's footprint (+2.3 KB for a
  program that never sends a location). Cause: I applied pay-for-use to hello_minimal only,
  the program the brief named, not to the program that instantiates `created`.
- Mutation entries: four were weak or invalid on first run. One had a `to` that overflowed
  a constexpr array (INVALID: the compiler caught it, good property, wrong mutant); one was
  filtered to a test that could not see it (the HEAD bit, matched by another leaf's set);
  two Location entries were killed by `add_field`'s own CR LF refusal rather than mine
  (fixed with a space case over HTTP/2); and after the byte-check rewrite two `to`s left
  `uri_bytes` unused (`-Werror` INVALID). Cause each time: I wrote the entry before tracing
  which check rejects the input first, which `tests.md` says to do.
- Two reference-test entries survived until I added inputs with equal-specificity ranges and
  an escaped quote: the agreement test's inputs were chosen for coverage of the grammar, not
  for the decisions the code makes.
- A web-json mutation entry went stale when I rewrote `created`'s branch; `ci.sh deps`
  caught it. Cause: I did not grep other specs for the line I changed.

## 5. The work product

- `detail/allow.hpp`: the right shape for the size gain, but the `unions` test is
  conservative (any node with two ways on, including capture kinds that cannot both match a
  segment, such as digits and boolean). Tables like web_bench's keep the arena path for a
  union that a finer analysis would show is always some leaf's set. Worth refining only if a
  composition's footprint gate cares.
- `write_location` is 614 bytes in hello_web, more than I expected for a byte loop (the
  `string_view::find` over the delimiter set, inlined). A 256-bit table or a switch would be
  smaller; not worth doing now.
- The Accept fuzz's reference re-implements negotiate.cpp's documented rules, so a shared
  misreading of the RFC would pass both. The router-level part (repeated fields, groups,
  415/406 ordering) is where it adds most; it surfaced the 415-over-406 ordering.
- `web_created_test` is a new file rather than cases in `web_bind_test` or
  `web_heads_test`: right by topic, one more binary.

## 6. Scripts and tools

- **`tools/perf/insn.py`** (proposed again, now with a working prototype): inputs a bench
  source and a revision; builds a driver that runs each `BENCHMARK` body a fixed count with
  the harness's calibration bypassed, under callgrind, at the revision and here; prints
  instructions per operation for each, less a baseline. Mine was 30 lines of shell plus a
  15-line driver (`#undef VTR_BENCH_MAIN`, `#include` the bench). It would have saved the
  15 minutes above and makes "use callgrind for the claim" a one-liner. A `--fixed N` mode
  in `vtr/bench/bench.hpp` (run each body N times, no timing) would remove the driver.
- `footprint.py diff --symbols --base main` ran four times (three images). A
  `--targets A,B` mode building main once for several images would halve the waits.
- `tools/tests/test_perf_lock.py`'s `watch` case reads the machine's real lock, so it fails
  whenever a measurement runs: it should use a lock file in a temporary directory.

## 7. Instructions

- The brief's item 1 text, "A `created` result with a `Location` field (results cover the
  statuses only)", was stale: the type existed. Plan text that describes the gap rather than
  the state would have helped; the rule that a plan line is fixed when it proves wrong
  applies, and I rewrote it in the tick.
- The brief named hello_minimal for the footprint diff. The worker file's "measure what a
  program that does not opt in pays" was the rule that applied to item 1, and I read
  "does not opt in" as "the image the brief names". A line saying "and every image that
  instantiates the changed template" would have sent me to hello_web at the first build.
- `tests.md` says to trace the input's path before writing an entry; I skipped it under
  speed and paid with four reruns. The rule is right as written.

## 8. Recommendations

- [script] `tools/perf/insn.py`, or a fixed-count mode in `vtr/bench/bench.hpp`, for
  callgrind instructions per operation at two revisions.
- [script] `footprint.py diff --base main` over several targets at once.
- [code] `tools/tests/test_perf_lock.py`: use a temporary lock file, not the machine's.
- [agent] The pay-for-use bullet: "diff every image that instantiates the changed code
  (grep the tree's callers), not only the one the brief names".
- [rule] `tests.md`: when a library check sits behind another layer's check (here
  `add_field`'s CR LF refusal), its mutation's test input must be one only the library
  check refuses.
- [code] `allow.hpp`'s `unions`: use `kinds_overlap` between capture children (and a
  literal's `syntax_ok` against them) to keep the arena path out of more tables.
