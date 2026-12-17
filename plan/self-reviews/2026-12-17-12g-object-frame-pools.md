# Self-review: 12g (g), object and frame pools

- Date: 2026-12-17
- Task: object_pool grows by slabs; the web app's frame set replaced; fixed_frame_pool and
  frame_pool_set removed (decision 0113 item 9)
- Plan item: `plan/phase-12g-showcase.md`, (g) under "Pools draw pages on demand"
- Branch: `worktree-agent-ace3414102c59dc59`; merge commit on main `2be11762`
- Lead's merge notes: merged with no conflicts or fixes reported; push after its checks.

## Process

- The scope grew from "the mDNS frame set" to "every frame of the web app" once I saw that
  `frame_pools` was one set for the whole app. The decision (no frame pool at all) was
  right, but I made it after converting object_pool. Reading `app.hpp`'s frame users and
  every `frame_pool_set` caller first would have sized the item before the first build:
  the removal touched coro, dhcp, dhcp6, mdns, http (tests and two `frames.json`), the
  web-app hosts, the twin and the m1 Python test, which is most of the work.
- The gate's `release,lint` pre-step ran last, after QEMU and the twins. Both failures it
  found (a clang-tidy warning on a `static_assert`, a CHANGELOG hazard title wrapped over
  two lines) were cheap to find a minute after the first commit. Running
  `gate NAME --only release,lint` right after the first commit of each library, not
  before the first gate, would have saved a rerun of the pools tests on both compilers.
- Building a merge-base worktree myself for `insn.py` and `footprint.py` worked, but it
  was one more full build on a shared machine; `footprint.py diff --base` already builds
  the base in its own worktree, and I could have used its tree for `insn.py` too.

## Inefficiency

- The twin run (141 m1_sim tests plus hello_web twins) took 151.6 s of build alone on
  linux-gcc; I ran it once, which was right. The QEMU runs (three presets, two tests each,
  17 to 28 s a test) were cheap.
- `tools/perf/insn.py` is not executable; my first call failed, and my first benchmark
  path guessed the source layout (`build/linux-clang/libraries/...`) when the build tree
  is `build/linux-clang/vtr/pools/`.
- `check.py test pools_example` is not a test name (`pools_example_runs`); `check.py list
  --exact pools` would have said so.
- `ci.sh deps` failed once on three stale `history` ratchet entries: the comments I
  removed with the twin's frame checks had been listed. `source_lint.py --prune` fixed it;
  running it after the deletion commit would have caught it a step earlier.
- Deciding whether to run the composition mutation specs cost time: `--only branch`
  selected 0 entries, `--since` selected every entry (http 95, ~90 min; web-app 30, ~81
  min). I ran dhcp's 6 (6 of 6 killed) and left the rest; no tool told me which entries'
  oracles actually lost an assertion.

## Rework

- `static_assert(sizeof(T) <= UINT32_MAX)` was refused by clang-tidy
  (bugprone-sizeof-expression). I first deleted it and wrote a commit message claiming the
  paged pool refuses an oversized buffer; checking showed it takes a `uint32_t` and the
  cast would truncate, so I restored the bound as `std::in_range<std::uint32_t>(sizeof
  (T))`. Cause: I wrote the justification before reading the callee.
- coro's release step refused the CHANGELOG because the hazard title "A frame the pages
  cannot hold panics" was split across a line break; `check_release` matches the title as
  one string. Cause: the rewrap tool produced a correct paragraph that the checker cannot
  read.
- coro's README kept benchmark rows naming `fixed_frame_pool` with a note explaining the
  removal; the identifier check refused the name. Dropping the rows was the right fix
  from the start (a README states what is, history goes to the CHANGELOG).
- A test helper used `auto` with a `volatile` function pointer; rewritten with a named
  type alias.

## The work product

- `object_pool` over `paged_buffer_pool` is small and costs the same instructions (65.8);
  the cost is that `pool_ptr` now holds three words (object, release function, context)
  where it held two. Worth revisiting only if an object_pool user keeps many handles.
- `counting_frames` grew four fields to replace what `frame_pool_set` reported. It is a
  testing header; fine as is.
- `/stats frames.*` now comes from `default_pool::stats()`, which counts every frame of
  the process, not only the app's; the field names did not change, so the m1 test checks
  presence and nonzero rather than exact counts. A per-app count would need a counting
  wrapper on the frame source, which pay-for-use forbids for a counter nobody asked for.
- The twin lost its frame-exhaustion scenario. Frame exhaustion now means the pages run
  out, which the allocator tests and the page-shortage scenarios cover; no twin case
  drives a frame allocation into an empty page source. That gap is not recorded in the
  plan; it may deserve an unticked sub-item.

## Scripts and tools

- `tools/mutate.py --affected-by-removed-asserts SPEC --base REV` (proposal): list the
  entries whose oracle test case lost a `CHECK`/`REQUIRE` line or was removed since REV,
  instead of `--since`'s "file or oracle changed". It would have selected 0 of http's 95
  and web-app's 30 here and replaced my manual grep of the removed test names.
- `check_release.py` could join wrapped lines before matching hazard titles in a
  CHANGELOG (Markdown wraps are whitespace); the failure says the title is missing when
  it is present.
- `insn.py` should be executable like the other tools.

## Instructions

- The brief's "the web app's mDNS `frame_pool_set` is replaced" undersold the item: the
  set served every frame of the app. A brief that quotes a decision's text should also
  name the code's actual users (`git grep frame_pool_set` would have shown them).
- Agent file: "Before the first gate: ... then `gate NAME --only release,lint`" reads as
  a step at the end. It finds the commonest failures in a minute; "after the first commit
  of each library you change" would place it where it saves work.
- Agent file, "a composition's mutation spec with `--only branch`, not `--since main`":
  when the branch changes oracles and adds no entries, `--only branch` runs nothing, and
  the line does not say what proves the existing entries still killed.

## Recommendations

- script: `mutate.py` mode that selects entries whose oracle case lost an assertion or
  was removed (above).
- script: `check_release.py` matches CHANGELOG hazard titles across line wraps.
- script: make `tools/perf/insn.py` executable.
- rule (agent file): run `gate NAME --only release,lint` after the first commit of each
  changed library.
- prompt (merge-worker brief): when an item removes an API, list its users from `git
  grep` in the brief, so the item's size is known.
- plan: an unticked sub-item for a twin case that exhausts the page source under frame
  allocation, replacing the removed frame-class scenario.
