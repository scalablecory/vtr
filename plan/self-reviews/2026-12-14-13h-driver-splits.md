# Self-review: the drivers' header splits

- Date: 2026-12-14
- Task: 13h D7 "header splits by the header rule" (the drivers group, part of B14's
  `header-bodies` backlog) and 13j's sub-item that moves `hal/virtio`'s `blk.hpp` bodies
  into `detail/` so its header gets back an errors summary.
- Headers: `xhci.hpp`, `virtio/net.hpp`, `virtio/blk.hpp`, `cadence/gem.hpp`,
  `lan95xx.hpp`, `dwc2.hpp`, `usb/cdc_ecm.hpp`, `usb/testing/sim_host.hpp`.
- Branch: `worktree-agent-ad0cf9a88d75f8c00`, report at 510ccc8d (merge of main), merged
  into main as a fast-forward.
- Lead's merge notes: no conflicts and no fixes. decisions, docs_check, source_lint, deps
  and compliance passed. Mid-task, the lead relayed the storage worker's finding that an
  explicit `inline` on an out-of-line template definition changes clang's code. I had
  found the same thing from my own footprint diff, about ten minutes earlier.

## Process

The order was: one commit per header, split by a scratch script (`split.py`) and checked
by building that component's tests; then the ratchet, the mutation specs, the docs and
the plan; then the footprint comparison against the merge base; then the gates and the
four-preset build-test. Knowing the outcome, I would change three things.

- **Compare `.text` after the first split, not after the eighth.** The `inline` effect
  showed up only in the clang images (kvm-x86_64). I compared footprints at the end, so
  the fix touched eight detail files, needed a reformat of all eight, and was a ninth
  commit instead of part of the first. A per-symbol check of one virtio image after the
  `blk.hpp` commit would have caught it on the first header.
- **Decide the `inline` question by reading what the compiler does, not by copying a
  pattern.** I wrote `inline` on every out-of-line definition because it looked like the
  safe ODR choice. For a template member it is not needed, and in clang it is not free:
  an explicitly `inline` function gets an `inlinehint` that an in-class definition does
  not.
- **Take the baseline footprints before the first edit, in the same tree.** I did this,
  and it paid off: `base.txt` at the merge base made the before-and-after diff one
  `diff`. Keep doing it.

## Inefficiency

- **Two rebuilds of three presets for the footprint check, about 25 minutes of machine
  time each.** The first found the `inline` growth; the second confirmed the fix. With the
  check done after the first split, the first rebuild would have covered one header.
- **The six gates in sequence took 27 minutes.** They were needed: the brief asked for
  them. Each gate builds linux-clang and linux-asan for one component. Several of these
  components share a build (usb with xhci, dwc2 and lan95xx), so a multi-component gate
  would have built the shared parts once.
- **The mutation specs' mixed JSON style.** Some entries are one line and some are
  indented, so a `json.dump` round trip rewrote whole files. I wrote a per-entry
  retargeter (`retarget2.py`) that keeps each entry's own style. That cost about 20
  minutes; a tool for it would have saved them.
- **The context compaction mid-task.** The split work, the ratchet move and the mutation
  retarget all filled the context with script output and diffs. The summary kept what was
  needed, but some detail (exact counts) had to be recomputed.

## Rework

- **`inline` on template members (d0c2c04b).** Cause: a wrong assumption that `inline`
  on an out-of-line definition is codegen-neutral. Nothing in `headers.md` said
  otherwise, and the exemplar (`http/detail/server_body.hpp`) did not settle it, because
  I did not check how it writes its definitions. Fixed, and the rule now says it (merged
  with the storage worker's wording).
- **The two `either_cancel` constructors moved back into their classes.** They are
  non-template, so they need `inline` out of line, and that would have kept the hint. The
  pure-move goal was better served by leaving them in place.
- **The clang-format reorder of xhci.hpp's two trailing includes** forced an amended
  commit. Cause: I committed before running `lint --fix --format-only`.
- **Five mutation entries were not killed on rerun.** None was caused by the move; all
  date from before it. At the lead's request after the merge, I fixed the three that
  needed no new test: two whose `to` left a variable unused (now killed), and one that
  lacked its `expect` (now an expected survivor). xhci #4 and usb #33 still survive and
  are filed.
- **74 lint findings at the first `source_lint` run** after the splits: stale entries for
  the public paths and new findings in the detail paths. Cause: I ran the lint after all
  eight splits rather than after the first. I fixed them with a scripted ratchet
  recomputation (`reratchet.py`) and verified the result against it.

## The work product

- **File sizes.** `xhci_impl.hpp` is 893 lines, near the 1,000 limit. Its next growth
  will need another split (TD handling into its own file). `net_impl.hpp` (772) and
  `lan95xx_impl.hpp` (about 650) have room.
- **The split's seams.** xhci's split (bring-up, rings, slots and commands in one file;
  events and teardown in the other) follows the driver's structure. The others are one
  detail file per header, which is right at their sizes.
- **The scanner blind spot.** `size_check.functions()` treats a template head with
  `class F` or `class L` as a class scope, so it does not see most of the bodies in
  xhci's detail files. The ratchet "fixed" twelve short-name locals that still exist. The
  numbers in the ratchet for those files understate the real backlog. This is filed;
  fixing it changes results tree-wide.
- **`sim_host_impl.hpp`** keeps `inline` on its non-template members. It is a test model
  linked into no image, so the hint costs nothing that matters. Moving those bodies to a
  `.cpp` would be the header rule's answer (non-template bodies in `src/`), but the
  component has no test-support library to put them in. Not worth doing now.
- **The `.text` evidence is by section totals, not per symbol.** Identical totals over
  every image of three presets is strong evidence, but the lead asked for a per-symbol
  check. A per-symbol comparison needs a second build of main or the base, which I no
  longer had.

## Scripts and tools

- **A split tool.** `split.py` (scratch) moved a class's in-class bodies into a detail
  file: it wrote out-of-line definitions, kept the declarations, used trailing return
  types for member types, and dropped default arguments. I ran it eight times. A
  `tools/split_header.py HEADER CLASS... --to detail/X.hpp` that does this, writes no
  `inline` on template members, leaves non-template members in place, and prints the
  before and after line counts would make the remaining 24 headers mostly mechanical. It
  would have saved the `inline` rework and most of a day across the two split workers.
- **A per-symbol image comparison.** `tools/footprint/compare.py --base REV --presets P...
  [--images REGEX]` would build the images at REV in a scratch worktree, build them at
  HEAD, and print only the symbols whose size changed (`nm -S --size-sort`), with a
  one-line summary per image. I wrote `footprints.sh` to get section totals and diffed by
  hand; the lead then asked for per-symbol, which I could not give without a second tree.
- **A spec retargeter.** `mutate.py --retarget OLD_FILE NEW_FILE` would point each
  entry whose `from` now occurs in NEW_FILE (and no longer in OLD_FILE) at the new file,
  keeping each entry's JSON style. `retarget2.py` did this; every split worker needs it.
- **A ratchet mover.** `source_lint.py --move-findings OLD NEW` would move an entry's
  findings from a header to its detail files after a pure move. `reratchet.py` computed
  it here.
- **`check.py gate` for several components at once**, so shared builds happen once
  (above).

## Instructions

- `.claude/rules/headers.md`, "Template bodies go in `detail/`, non-template bodies in
  `src/`", said where bodies go but not how to write them. The `inline` trap is now in
  the rule; the storage worker and I both hit it independently on the same day.
- The brief said "check that ... `.text` is unchanged against the merge base
  (footprint.py report)". `footprint.py report` gives section totals, which is what I
  compared. The lead's later message asked for a per-symbol comparison of the clang
  images. The brief and the rule should name one method; per-symbol is the stronger one
  and should be the one named.
- The vtr-worker file says "Run `tools/lint/source_lint.py` on every new or moved
  header ... at its first build". I ran it after all eight splits, not at the first, and
  paid for it with the 74 findings at once. The instruction was right; I did not follow
  it at the granularity it meant.

## Recommendations

- [script] `tools/split_header.py` for pure-move splits, with no `inline` on template
  members, non-template members left in class, and the line counts printed.
- [script] `tools/footprint/compare.py --base REV`: per-symbol image diff in a scratch
  worktree, short output.
- [script] `mutate.py --retarget OLD NEW` and `source_lint.py --move-findings OLD NEW`
  for the bookkeeping every split repeats.
- [rule] `headers.md`: after a split, compare the clang images per symbol with main
  (done in this branch, merged with the storage worker's wording).
- [prompt] A split brief names per-symbol comparison of the clang images as the
  evidence, and asks for it after the first header, not at the end.
- [code] Fix `size_check.functions()`'s template-head scope bug before more splits
  land; until then the ratchet entries for detail files understate the backlog.
- [script] `check.py gate A,B,C` for several components with shared builds.
