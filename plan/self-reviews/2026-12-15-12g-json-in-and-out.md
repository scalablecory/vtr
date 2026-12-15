# Self-review: 12g (a) JSON in and out

- Date: 2026-12-15
- Task: 12g item "(a) JSON in and out": decision 0110 (how a type describes its JSON
  mapping), `json`'s typed binding, the `vtr::web-json` adapter, hello.cpp's
  `GET /items/{id}` and `POST /items`, the root README.
- Plan item: `plan/phase-12g-showcase.md`, hello-web (a).
- Branch: `worktree-agent-a94e43238c06a04d3`; merged as 2bd37b23.
- Lead's merge notes: a conflict only in PLAN.md's generated section (`plan.py
  resolve`); no fixes by the lead; the 80-line hello.cpp goes to the owner. Two findings
  filed as unticked items under (a): `json_bench_smoke` at its limit in the -O0
  standalone build, and the cut-off body's pointer.

## Process

The order was: the decision record, json's binding (`fields.hpp`, `bounded.hpp`,
`bind.hpp`) with its test, web's hooks, then the adapter, then hello.cpp, the twin, the
Linux and QEMU tests, the README, the mutation specs and the gates. The binding and
adapter were built and tested early, which held: the twin, Linux and QEMU tests each
found only a test expectation to change (a body that read "boot" now reads JSON), not a
library bug.

What I would do differently:

- **Lint before the specs, on every file.** `tools/check.py lint --fix` checks changed
  files only, and `bind_read.hpp` had not changed in the run before the specs, so its
  one-letter locals (`t`, `d`) and `invoke`'s 158-line function surfaced only in `ci.sh
  deps` after the merge. The rename made eight spec entries stale and the formatter two
  more: a second edit-and-check round. Running `tools/lint/source_lint.py` on every new or
  touched header at the first build, as the brief says, would have caught all three.
- **The standalone build earlier.** `gate web` was the first standalone build, and it
  found `web_footprint_unused` failing on `write_unavailable` at -O0. That fix
  (`retries<R>` in `write_result`) came after two gate runs. A
  `tools/ci.sh standalone` on web right after its hooks landed would have found it then.
- **The footprint diff at the first build**, which I did: it found the 413 and 507
  reason phrases I had added to web's table (+16 `.text`, +64 `.rodata` in
  `hello_minimal`), and they moved into web-json before anything else was built on
  them. That is the brief's rule paying for itself.
- **Mutation specs written with their test, not after.** I wrote both specs in one pass
  after the tests. Four entries then needed new or sharper tests: the object and array
  refusals, the pointer's bound, and the 201 with no Location. Those tests are better than
  the first ones, but the brief says to write each entry right after its test, and these
  weak tests would have shown up then.

## Inefficiency

- About an hour of wall time in two `gate web-json` runs and one `gate web` run (each
  with a standalone step of 1 to 3 minutes and an ASan build), most of it for problems
  a cheaper step would have found (above).
- The first `mutate.py` runs took about 25 minutes for 89 entries. An `[INVALID]`
  entry (`top` unused once its use was removed) cost a rerun of that one entry. The
  compile pass caught it in seconds, but only after I had queued the run behind other work.
- Waiting: with one build-heavy job at a time I spent much of the session waiting. I
  wrote Markdown meanwhile (READMEs, matrices, plan), which was the right use. Twice I
  ended a turn while a job ran, and a waiter loop on a log file (`until grep ...`)
  needed a regex that matched mutate's summary line. I got it wrong once, and the waiter
  fired on the first `[INVALID]` line.

## Rework

- **The 413 and 507 phrases** moved from web's table to web-json's own code after the
  footprint diff. Cause: I treated a reason-phrase table entry as free; strict
  pay-for-use counts it.
- **Short names and the function size** after the merge (above). Cause: lint ran on
  changed files only, and I took a clean lint run to mean a clean tree.
- **`write_unavailable` at -O0.** Cause: an `if` on a function that returns
  `std::nullopt` for most `result` types still compiles the call at -O0. It was probably
  already broken on main; the standalone step runs only when CMake changes.
- **UBSan's memcpy from null** in `http::response::write` for an empty view, which the
  JSON writer passes. Found by the ASan preset in `gate web-json`; fixed in web-json's
  sink. Cause: no ASan or UBSan run before the gate.
- **The `\u` escapes the Write tool decoded** in the test and corpus files. I knew the
  rule (it is in `tests.md`), wrote `\x5c` in C++, and used a placeholder plus Edit
  `replace_all` for the corpus. That cost about ten minutes.

## The work product

- **API.** `json::read<T>(text, store)` returning `std::expected<T, read_failure>` and
  `json::write(writer, value)` read well, and the description is one line per type. The
  `string_store` concept (any `allocate(n, align)`) lets web pass its arena without json
  knowing about arenas. `read_failure::pointer_lost` is awkward but honest.
- **web's hooks.** `body_reader` and `body_writer` are general (a form or CBOR adapter
  can use them). `body_answered`, a flag in the high bit of the binding status, is a
  little clever: a separate struct field would read better, at the cost of a wider
  return. Not worth changing now.
- **The name `body_reader`** will clash in readers' minds with the planned streaming
  `http::server` body reader ("bodies stream"). Renaming web's trait to `body_binding`
  before others use it would be cheap now. Worth doing with the streaming work.
- **hello.cpp grew from 64 to 80 lines.** `item` (5 lines), the store's count, and
  `add` (7 lines) are the cost. A `web::slots<item, 8>` helper with `add` returning a
  result would save about four lines. That is the owner's call.
- **Files.** `bind_read.hpp` is about 240 lines and `invoke.hpp` is near its function
  limit again: the next parameter kind will need `invoke`'s binding fold split into its
  own function.
- **Tests.** `web_json_test` has its own fixture, close to web's `web_fixture.hpp`, plus a
  body and a Content-Type. Extending web's fixture with an optional body would let both
  share one fixture; queue that with the next web test that needs a body.

## Scripts and tools

- **Waiting for a job's verdict.** I wrote `until grep -q PATTERN LOG; do sleep N; done`
  in the background three times, with a different pattern each time. Proposal:
  `tools/wait.py log FILE --until-summary mutate|check|gate`, which knows each tool's
  final line and exits with its verdict. It would have saved the wrong-pattern waiter
  and one turn.
- **A lint pass over a component.** `source_lint.py PATHS` exists, but I wanted
  "everything this branch touched since main, plus every file of the components it
  touched". Proposal: `tools/check.py lint --since main --components`, a few lines of
  output. It would have caught the short names and the function size before the specs.
- **`mutate.py`'s run order.** One `--spec` run per spec, queued by hand behind other
  jobs. A `--spec A --spec B` form that runs the compile passes of both first would have
  shown the INVALID entry before the long run.
- **`check.py gate`** prints a standalone failure in another component's test (here
  `json_bench_smoke` in web-json's gate) as web-json's failure. A note saying "the
  failing test is not this component's" would have saved a look through the log.

## Instructions

- The brief's "Run `tools/lint/source_lint.py` on every new or moved header, source and
  test file at its first build" covers new files, not files edited in place;
  `bind_read.hpp` was new, but I first linted it before its later growth. Suggest:
  "...and again on each file you edit, before writing mutation entries for it".
- "The gate skips the standalone build when no CMake file it reads changed since main":
  true, and it means a component's -O0 behaviour goes unchecked between CMake changes
  (`write_unavailable`). Worth a line in `new-library`: run `ci.sh standalone NAME` once
  after changing a header's control flow that -O0 does not fold.
- The prompt asked to "keep growth minimal" for hello.cpp but gave no target. A number
  ("at most N more lines") would have let me judge whether to propose the `slots` helper
  in this branch.

## Recommendations

- rule (`tests.md` or `code.md`): lint every file a branch touched, not only those
  changed since the last lint, before writing mutation specs. A `check.py lint
  --since main` mode would make this one command (script).
- skill (`new-library`): run `ci.sh standalone NAME` after a change to a header's
  control flow; -O0 keeps calls that optimized presets drop.
- script: `tools/wait.py log FILE --until-summary TOOL` for agents waiting on a log.
- code (web): rename the `body_reader` trait (`body_binding`) before the streaming
  `http::server` body reader lands.
- code (json): `json_bench_smoke` under its limit at -O0 (filed under (a)).
- prompt: give hello.cpp growth a number when asking to keep it minimal.
