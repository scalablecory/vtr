# Self-review: hello-web dashboard batch (memory gauges, err event, refusals by version)

## Header

- Date: 2026-12-22. Task: 12g part (i) batch — `/metrics`' memory gauges, the live log's
  error event, the server's own refusals by version.
- Plan items: `plan/phase-12g-showcase.md`, "Server metrics panels" (memory gauges, "What
  it cannot see") and "Run in a browser" (the `log_stream` "error" sub-item).
- Branch: `worktree-agent-ad9585da98f4c59d2`, final 83535c7d9; merged as 9adfc937f.
- Lead's notes: merged cleanly; deps passed; pushed.

## Process

- About 5,900 s of wall time. The biggest costs:
  - Waiting on six kvm-x86_64 footprint diffs, about 4 min each (two hello_web and
    hello_minimal pairs I reran after fixes, then the final three-preset table).
  - The hello-web mutation selection: 15 min for 19 entries.
  - The gate: 3 min.
  - The three-preset composition run: about 8 min.
- One footprint pair was lost to a context compaction. I stopped it to restart it,
  wasting a build.
- Done differently: run one hello_minimal diff right after the first registry edit
  compiled, before the hello_web diff. The +8 B (below) and the `__cxx_global_var_init`
  from making `tcp_pools` an `inline` global both showed only on the image, and each cost
  one more pair of diffs.
- Done differently: write the arenas' unit case (counters set by hand) with the fill
  itself. The load case never takes a run, so mutant #293 survived and cost a rerun after
  the 15-minute selection.

## Inefficiency

- Sleep-then-cat waits on long jobs, each moved to the background at 180 s, left stray
  tasks to stop. Ending the turn and acting on the notice would have cost nothing.
- I removed `report_pool` lines with Edit, and a dropped newline merged two lines in two
  files. That cost two more edits.
- `rewrap.py` on a long list item reflowed 80 to 160 lines of decision 0113, and I reverted
  it by hand. A paragraph of old wrapping makes a one-line edit a large diff.

## Rework

- **The 8-byte empty member.** UEFI `option_services` already had
  `[[no_unique_address]] std::conditional_t<metered, time::instant, not_metered> started_`.
  Adding `pools_` with the same `not_metered` fallback made two empty members of one
  type. The language requires distinct addresses for them, so the unselected program's set
  grew 8 bytes (`run_services<>::s` 480 → 488 in hello_minimal). A distinct empty type,
  `no_pools`, fixed it. The sim bundle had the same pattern. Cause: a reused fallback type;
  only the image's footprint diff showed it.
- **A global's initializer.** I made `inline constinit tcp_buffer_pools<> tcp_pools` a
  global, and hello_web gained `__cxx_global_var_init` (+43). A function-local static
  restored +0. Cause: `constinit` did not hold for the type as I assumed; only the diff
  showed it.
- **Fetcher pools as globals.** They would have linked into images that do not fetch; I
  moved them into a function-local static (`fetch_storage()`). Caught by reading the diff,
  not by a check.
- **`web::h2` not declared in the sim header** (one build). The Linux host declares it;
  the sim host's forward list did not.
- **Stale screenshot spec entries.** They quoted log.js and metrics.js lines I rewrote.
  `gate --only lint` caught it; I would have caught it earlier by grepping every spec for
  the JS lines before rewriting the scripts.
- **A survives entry that crashed instead.** My first mutant, `(grow(), false)`, would
  write through a null entries pointer, so it would not have survived. I replaced it with
  `++unlisted_ → (void)0` before running.

## The work product

- `pool_registry` pulls counts on read, so the pools need no change, and a program without
  `web::metrics` names none of it. Good.
- Its `list_pools` duplication across three hosts (conn and resp in each set) is small.
  Not worth extracting now.
- `fill_requests` now takes `const H2*` with `H2 = void`, so call sites branch with
  `if constexpr`. A `requests_sources` struct per host would read better. Leave it.
- HTTP/2's `bad_requests` and a refused registry join are only unit-tested (open
  sub-items). An HTTP/2 over-limit case in `twin_https.cpp` is the next useful test.
- `dashboard.png` is stale against the new panel rows.

## Scripts and tools

- **`footprint.py diff --pair IMAGES`.** I ran hello_web and hello_minimal back to back
  five times. One invocation building both images once, at one base worktree, would halve
  the work. An `--empty-members` hint listing a size change in a `[[no_unique_address]]`
  owner would name the cause of an 8-byte growth directly.
- **`mutate.py --check-spec --touching FILE`.** Before rewriting a file, list every spec
  entry that quotes it, across all specs. The screenshot spec's log.js entries would have
  shown before I rewrote log.js.
- **`rewrap.py --lines A-B`.** Refill only the lines edited, not the whole list item.

## Instructions

- The brief said "one kvm-x86_64 footprint diff of hello_web and hello_minimal right after
  the first edit an image links builds". It did not say a fix needs another pair: each
  layout fix (empty member, global init) needed one. A line saying "rerun the unselected
  image's diff after each layout fix" would set that expectation.
- The brief listed `m1_sim` and `hello_web_memory` among the composition tests but not
  `twin_limits.cpp`'s cases, which item 3 needed. They are in `hello_web_twin`, which
  covered them; nothing was missed, but it took a search to know.
- The mid-batch change from two build-heavy agents to one arrived through a main merge
  (`vtr-worker.md`), not a message. I ran serially from then on.

## Recommendations

- rule (`code.md`): two `[[no_unique_address]]` members whose fallback is one empty type
  take distinct bytes. Give each optional member its own empty type, and check the
  unselected program's owner size.
- rule (`code.md`): a namespace-scope `inline` object with a constructor may get a dynamic
  initializer even when it looks constant. Prefer a function-local static for objects only
  some images use, and diff the image.
- script: `footprint.py diff` taking several images in one base build.
- script: `mutate.py --touching FILE` across all specs, run before rewriting a file.
- script: `rewrap.py --lines A-B`.
- prompt: briefs that change a fill function's signature should name every spec entry
  quoting its call sites (here, #375 to 377).
