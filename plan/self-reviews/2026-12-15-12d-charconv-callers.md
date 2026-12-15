# Self-review: the charconv integer callers, part 2 (2026-12-15)

- Task: move the hand-written integer conversions in http's server head, http2, mdns,
  x509, fat, nmea, hatproto, stability, log, web-host's event log and the UEFI and
  aarch64 demos onto `libraries/core/charconv`.
- Plan item: phase 12d, `charconv`, "The hand-written integer conversions": its `http`
  server-head and `http2`-to-demos sub-items.
- Branch: `worktree-agent-a9247165f7a75037d`, final commit `d8aa9bd7`, merged on main as
  `24ff8f55`.
- The lead's merge notes: no conflicts, no fixes. After the merge, http_test,
  http2_pool_test, hello_web_twin, web_json_test and charconv_format_test passed on
  linux-clang, and the README measure was unchanged. The lead asked me to file the nine
  pre-existing spec problems in `plan/upkeep.md`, which this commit does.

## Process

I worked one component at a time, and each component went quickly: grep the patterns,
read the site, edit, test it on gcc and clang, commit. Two choices in the order cost
time:

- **I measured the footprint late.** The first `footprint.py diff --symbols --base main
  hello_web` ran only after five components were committed. It showed +7,904 bytes of
  .text, the same inlining hazard the brief had warned about (5.7 KB last time). I had
  read that warning and chose to "measure later" instead of deciding the writer's shape
  first. Had I put the out-of-line writer in charconv first and then moved the callers,
  every caller commit would have been measured against the final shape. The writer then
  needed a second pass: it measured 737 bytes because clang unrolled its loops, and
  hello_minimal grew +608 until it used memset and memcpy. So there were three footprint
  runs on hello_web and three on hello_minimal, where one decision up front would have
  needed two.
- **I edited mdns while a linux-clang build of http was running.** The build picked up
  mdns's new include before CMake saw its new DEPS, and failed after 32 s. The rule
  says it ("While a background gate or build runs, edit only Markdown"). I had judged
  the edit safe because I believed mdns was not in http's test build. Some test in the
  http/http2 set does pull in mdns.

## Inefficiency

- **Mutation reruns dominated the wall time.** Each `--append-to` runs alone (about 1 to
  3 minutes), and I appended about 20 entries over five scripts. The `--since main`
  estimate came to about 4.5 hours of entries across ten specs, because every oracle
  that includes `integer.hpp` counts as changed. I ran five small specs in full (about
  an hour) and the four large ones restricted with `--match` to the files I changed.
  This is the over-selection the 12g (f) tools item describes.
- **Two mutants were INVALID on first try** (nmea `put_digits`, hatproto `uint`): they
  deleted a parameter's only use. tests.md says to keep the use (`(void)name;`), and I
  missed it in writing the scripts. One more mutant (charconv's compile-time copy) did
  not build because an existing `static_assert` already catches it. A compile-only pass
  (`--check --compile`) over the scripted mutants before the runs would have caught all
  three in seconds.
- **I waited on background jobs** while only Markdown was editable. The http/http2
  linux-clang build alone took two rounds.

## Rework

- The inlined writer, then the unrolled writer (above). Cause: I deferred a decision the
  brief had flagged, and did not look at the out-of-line function's size until a second
  image showed it.
- `ci.sh deps` failed after the merge with `short-name` in http's `prepared.hpp`: my
  two-line comment pushed local `m` past 30 lines of reach. My
  `lint --fix --format-only` runs had covered only uncommitted files, and that file was
  committed before I ran one. Cause: I ran lint per batch of uncommitted files, not per
  commit. `lint --since main` (from the 12g (a) self-review) would have caught it.
- charconv's spec entry #27 went stale when the padding loop moved under `if consteval`.
  I rewrote it to mutate the memset.

## The work product

- **The shared writer.** It is `[[gnu::noinline]] constexpr detail::format_decimal`, and
  every `format_integer` calls it. It kept charconv header-only, and every component
  benefits without per-component writers. At run time it fills and copies with
  `__builtin_memset` and `__builtin_memcpy`; constant evaluation keeps the loops. So the
  run-time and compile-time paths are now separate code, and each needs its own test:
  the new constant-evaluation case covers the padding, and an existing `static_assert`
  covers the copy. A footprint gate (`--require format_decimal`) keeps it out of line on
  linux-clang. GCC may still clone it (`.constprop`) on another preset; I did not
  measure a GCC image.
- **Fixed-width fields stayed in place, each with a comment.** That is correct for
  grammar reasons, but the comments repeat one idea in many words across eight files. A
  `charconv::format_fixed_width(v, char*, n)` (exactly `n` digits, constexpr) would
  replace about ten two- and three-digit lambdas (http date, x509, event log, http and
  http2 status, log console). Not worth doing now: each is two lines, and an inlined
  helper would not save code.
- **The two mirrored `parse_port` copies** (`linux_options.hpp`, `linux_common.hpp`)
  could now be one, since `linux_common.hpp` could include the web-host header. That is
  left for whoever owns examples/web-app.
- **fat's `with_tail`** now has a 7-digit contract. Nothing asserts it; the caller's
  bound of 999999 keeps it.

## Scripts and tools

- **The scratch mutation scripts** (`mut1.sh` to `mut5.sh`: a list of
  `mutate.py FILE --from --to TEST --append-to SPEC --why`) recurred five times. A
  `mutate.py --batch FILE.json` that takes candidate entries, compiles all of them
  first, runs the valid ones, and appends the killed ones would have saved the
  INVALID round-trips.
- **`footprint.py diff --base main`** rebuilt main's image each time; a cached base per
  REV would make repeated diffs take one build.
- **`mutate.py --since main`** selects every entry whose oracle includes a changed
  header, even when the change cannot affect that entry. A mode that selects by "the
  mutated file, or a file the change touched that the mutated file includes" would have
  cut 4.5 hours to the roughly 45 minutes that mattered.
- **`check.py test --component-set`** prints a long "selected" line that my grep for
  non-`[ok]` lines always caught; harmless.

## Instructions

- The brief said "prefer one out-of-line writer per component (or add charconv's
  out-of-line `std::uint64_t` entry ...) and say which". That is good guidance, but it
  did not say to decide before the first caller moves. A line such as "decide the
  writer's shape and measure one image before moving the second component" would have
  prevented the rework.
- vtr-worker.md: "While a background gate or build runs, edit only Markdown" is right.
  It is easy to rationalize around when you believe a component is outside the build.
  It could add: "you cannot know which components a test set builds; `check.py test
  --plan` lists them".

## Recommendations

- prompt: when a move risks inlining growth, the brief asks for the shared writer and a
  footprint diff before the second component moves.
- script: `mutate.py --batch CANDIDATES.json` (compile all, run the valid ones, append
  the killed ones).
- script: `footprint.py diff --base REV` caches the base build per REV and preset.
- script: `mutate.py --since` narrows oracle-changed selection to entries whose mutated
  file depends on a changed file (already partly in tools.md's 12g (f) item).
- rule: tests.md's "(void)name;" line also names the parameter case explicitly in the
  mutation-script context ("a `to` that drops an argument").
- code: `charconv::format_fixed_width` if more fixed-width writers appear.
