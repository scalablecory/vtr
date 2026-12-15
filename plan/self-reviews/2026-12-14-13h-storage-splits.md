# Self-review: storage header splits (13h D7, B14, 13j)

## Header

- Date: 2026-12-14.
- Task: the storage group of 13h D7 and B14's `header-bodies` backlog. Eight headers move
  their bodies into `detail/` as pure moves: `partition.hpp`, `sdhci.hpp`, `sd/card.hpp`,
  `sd/testing/sim_card.hpp`, `nvme.hpp`, `fat/check.hpp`, `fat/fat.hpp` and
  `exfat/exfat.hpp`. The work also covers 13j's nvme and card item. `virtio/blk.hpp` was
  left out, because hal/virtio was off limits.
- Branch: `worktree-agent-a11eae4ccc5ee70a5`. The lead merged it at cb747cfd. The loose
  ends are in bac07a62.
- The lead's merge notes: merged into main with no fixes reported. Four loose ends to
  file: the bcm demo flake, `check.py build` leaving an image stale, `size_check`'s
  `class` scope, and the `inline` rule.

## Process

What I would do differently:

- **Measure on both compilers from the first header.** The first split (sdhci) showed
  GCC's `.text` grow without `inline`. I added `inline` to every out-of-line definition
  and measured from then on on linux-gcc only: test binaries compared per symbol against
  the merge base. The images are built by clang. I compared them only at the very end,
  after the gates and three build-tests had passed. Clang turns an explicit `inline` into
  an inlining hint, so `storage_demo_uefi` was 5440 bytes larger. That needed another
  commit, another test run on two presets, and two more build-tests.
- **Make the first unit the measurement.** The first unit should have been one header plus
  the comparison of every binary that includes it, linux-gcc tests and clang images
  together, before the other seven. The script took under a minute once written. These are
  its parts:
  - compile one TU two ways, with a scratch include directory placed first that holds the
    variant;
  - test the cause with `-mllvm -inlinehint-threshold=225`.
- **Read the release check first.** I read `check_release` only after the first gate
  failed. Three of six gates failed on `## Files` not naming the new detail files, and
  partition had no Files section at all. Reading what `check_release` wants before the
  first commit would have saved one gate round (three gates, about 10 minutes).
- **Order of the work, which held up.**
  - Smallest header first (partition), largest last (fat and exfat, which needed three
    detail files each to stay under 1000 lines).
  - Each move in its own commit, with the ratchet and spec entries moving alongside.
  - The Errors paragraphs and the prune in later, separate commits.

## Inefficiency

- **The late `inline` rework**, above. It cost a scratch measurement (about 10 minutes),
  the gcc and clang test runs (about 3 minutes each, because the TU set was large), and a
  qemu-aarch64-kernel plus kvm-x86_64 build-test (about 4 minutes).
- **`check.py build` with image targets.** It returned `[ok]` in 0.2 s three times
  (target names, then `.elf` paths) while `ninja -n -d explain` found the ELF dirty. The
  first comparisons therefore read stale files and showed "differences" that made no
  sense: equal `.text` totals with differing symbols. Four rounds of builds and
  comparisons went by before I switched to `ninja -C build/PRESET` directly.
- **My own output filter.** I piped a 42-test `check.py test` run through `tail -15`,
  which hid the fat and exfat results, against CLAUDE.md. The unfiltered rerun was moved to
  the background after 180 s, and its trailing `grep -v` made the job "fail" with exit 1.
- **The test list.** `tools/check.py list sd` matched gpsdo, mdns_sd and cxxabi tests by
  substring. The run built and ran about 15 tests unrelated to storage.
- **Context.** The summary at compaction lost the exact `inline` measurements, so I
  re-derived them from binaries rather than from notes.

## Rework

- **`inline` added, then removed** (131 definitions). Cause: a wrong assumption that GCC's
  behaviour is the one that matters, measured on one compiler.
- **The `size_check.py` scanner fix**, written and reverted. Cause: I fixed a tool's bug
  inside a pure-move task. It changed results tree-wide, so it belonged in its own item. I
  used the `typename V` workaround instead, now filed.
- **`## Files` in three READMEs** (dcbd3c88). Cause: I did not read `check_release` first.
- **A docs_check path failure committed through an `&&` chain**, then amended. Cause: I
  wrote a short path (`hal/virtio/blk.hpp`) and did not keep docs_check's exit code, which
  the brief had asked for.
- **An amended commit message** with a wrong line count (575 vs 574). Cause: I counted by
  hand instead of from `wc`.
- **Trailing spaces lost in Edit `new_string`** gave `inlinebool`. Cause: a `new_string`
  ending in a space; I fixed it with replace_all.
- **The size prune also tightened two off-limits entries** (virtio_test, cadence
  gem_fuzz). Cause: `--prune` is tree-wide. I reverted them by hand.
- **The lead had no merge fixes to make.**

## The work product

- **Detail files.** Each opens with what it holds and how it is included. The fat and
  exfat splits follow the files' seams (mount and path ops, the table and allocation, the
  directory), which I think is right.
  - `exfat_table_impl.hpp` is 590 lines, closest to the 1000 limit; fine.
  - D3 (a shared `sector_cache` for fat and exfat) would shrink both table files. The
    split makes that easier, not harder.
- **`typename V` in `check_impl.hpp`.** It works around a tool, and its comment says so.
  It should go once size_check is fixed.
- **GCC cost.** The final choice (no `inline`) leaves GCC's `sd_test` and `sdhci_test`
  objects about 1.1 KB larger than in-class. No GCC image includes those headers today. If
  a cortex-m33 or riscv32 board ever takes SD, re-measure there.
- **Ratchet duplicates.** The moves added "name `l` in `read`" to fat and exfat, and the
  card_impl short-name items, because the item keys name a file. These are honest
  duplicates of the old items, not new debt, but renaming them in a later pass would
  shrink the backlog.
- **Nothing worth changing now.**

## Scripts and tools

- **`split.py`, `ratchet_move.py`, `spec_move.py`** (scratch). Moving a ratchet item or
  spec entry from a header to its detail file, with the dedent, ran 8 times.
  - Proposal: `tools/lint/move_entries.py --from HEADER --to DETAIL --symbols a,b,...`
    rewrites `ratchet.json`, `exceptions.json` and every `mutations.json` entry whose
    `file` and quoted `from` now sit in DETAIL, dedenting where the text left a class
    body. It prints one line per moved entry, then runs `--check-spec`.
  - Saved: hand reconciliation after each split, and one exfat spec rewrite.
- **`symdiff.sh` and `symdelta.py`** (per-symbol `nm -S` comparison of two binaries,
  totals and the largest deltas).
  - Proposal: `tools/footprint/symdiff.py A B [--top N] [--ignore REGEX]` prints the sum,
    the count and the N largest per-symbol deltas, with template arguments folded.
  - Saved: four rounds of eyeballing `nm` diffs with 200-character names.
- **`gccni.py`** (compile each TU of a build directory two ways and compare `.text`).
  - Proposal: `tools/probe.py --variant DIR` compiles the compile_commands TUs matching a
    path with DIR first on the include path and prints per-TU `.text` deltas. This is the
    general "would this header change alter codegen" tool.
- **`tools/check.py build` misled me:** it reported `[ok]` for an image target it did not
  rebuild (filed in 13h).
- **`tools/check.py list WORD` matches by substring.** `sd` matched gpsdo. An exact-name
  mode (`--exact`) would have kept the test run to the storage components.
- **`size_check.py --prune` is tree-wide.** A `--paths` restriction would have kept the
  off-limits entries out of the diff.

## Instructions

- **`.claude/rules/headers.md` said only "Template bodies go in `detail/`".** It gave no
  word on how to check that a split is pure. Added in bac07a62: no `inline` on template
  definitions, compare the clang images per symbol.
- **The brief said "pure move … no behaviour change"** but named no measure of "pure".
  I picked per-symbol identity on linux-gcc test binaries, which was the wrong population.
  A brief for a move should name the binaries to compare, or the rule should.
- **CLAUDE.md:** "don't filter its output (it is short; a filter once hid a failure)". I
  broke it with `tail -15` and it cost a rerun. The line is right; a hook that warns on
  `check.py ... | tail` would catch it.
- **The worker file says "Never filter a check's output to its last lines".** Same as
  above.

## Recommendations

- **rule** (done in bac07a62): a split leaves `inline` off template definitions, and its
  check is a per-symbol comparison of the clang images with main.
- **script:** `tools/footprint/symdiff.py`, a per-symbol delta with folded names.
- **script:** `tools/lint/move_entries.py`, to move ratchet, size and mutation entries
  with code.
- **script:** `tools/check.py build` must rebuild the image it names, or say it did not
  (filed in 13h).
- **script:** `tools/check.py list --exact`; `size_check.py --prune --paths`.
- **prompt:** a header-split brief names the images to compare and "identical per symbol
  on every compiler that builds an image including it" as the bar.
- **code:** fix `size_check.py`'s `template <class V>` scope (filed), then drop
  `check_impl.hpp`'s `typename` workaround.
- **code:** `bcm_demo.cpp`'s 20 ms compare under load (filed beside the load failures).
