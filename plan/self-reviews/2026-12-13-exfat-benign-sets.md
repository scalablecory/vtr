# Self-review: exfat check and repair on entries outside a set (13h F6)

## Header

- Date: 2026-12-13.
- Task: `exfat_fuzz` trapped on its repair invariant: after `repair()`, `check()` still
  counted 4 orphan entries. Second round, from the lead: two findings I had recorded, an
  unknown critical primary (exFAT 8.2) and a mutation that survived `exfat_test`.
- Plan items: 13h F6, the finding "`exfat_fuzz` traps within 2 minutes on its repair
  invariant", then the two findings recorded under it.
- Branch `worktree-agent-aaab0b631e254f3ca`. Round 1 (`46ead42e`, `cf3242a8`, merge
  `511e2264`) merged as a fast-forward. The lead's notes: docs_check, source_lint and size
  passed, with no fixes needed. Round 2: `0cd5bb58` (a move), `9f87a338`, `f6d2a4d3`.

## Process

What I would do differently, in order:

1. **Read the limits before the first edit.** The agent file says to run `source_lint.py`
   and `size_check.py` on the headers first. I ran them and both printed `[ok]`. Neither
   says how much room is left, so I learned only after the edits that:
   - `exfat.hpp` (1969) and `check.hpp` (429) sat exactly at their `header-bodies` ratchet;
   - `exfat_test.cpp` was 73 lines from its size entry.

   In round 1 I then reworded comments so that both headers stayed at net zero lines. In
   round 2 I moved the bodies into `detail/` anyway. That move was the right fix from the
   start: if I had made it first, as the agent file asks ("split a file at its limit
   first, as a move"), round 1's comment juggling would not have happened.
2. **Read the whole spec section before deciding.** The web-fetch report already quoted
   §8.2 item 1: "any critical primary directory entry, except File directory entries, in
   any non-root directory, renders the hosting directory invalid". Even so, round 1's test
   put a label in `/dir` to test "a secondary after a critical primary". Round 2 made that
   directory invalid, and I rewrote the case to use the root.
3. **Testing was early enough.** Each unit was built and tested on linux-gcc before the
   next. The full mutation spec ran once per round, about 30 s per entry.

## Inefficiency

- **Moving code through Edit.** Moving the checker tests (about 300 lines) and three
  function bodies (130, 75 and 110 lines) meant sending each body twice: once as the
  removed `old_string`, once in the new file. One attempt to compute a renamed copy into
  the scratchpad with inline Python was refused by `no_shell_edits.py`. The script only
  read the repository file and wrote to the scratchpad, but the hook matched it as a
  write. I then did the renames as about 15 `replace_all` edits, each of which had to be
  checked for unintended matches.
- **Repeated reruns.**
  - The existing 16 mutations: about 8 minutes in round 1, rerun after the split.
  - The surviving mutation, once more at the base: I checked out `HEAD~1`'s exfat
    directory and restored it after, about 1 minute.
  - The gate: about 4 minutes, twice.
  - Fuzzing: 600 s in round 1 and 180 s in round 2.

  All of these were run deliberately. No reruns were caused by flaky tests.
- **The spec fetch** returned verbatim text only from §7.8.1 on. §5 to §7.8 came as a
  model summary, so for the section numbers I cite most (6.3.2 and 7.1 to 7.3) I had a
  paraphrase marked as possibly inexact. I did not fetch again.

## Rework

- **Round 1's label-in-`/dir` case** was rewritten in round 2 to use the root. The bitmap
  entry is moved to the root's free slot so that a secondary can follow the label. Cause:
  I missed a rule I had already been quoted (§8.2).
- **Round 1's line-count juggling.** I reflowed the header comment of `check.hpp` twice
  and moved members in `scan_state` to keep `exfat.hpp` at 1969. Round 2 superseded both
  with the `detail/` moves. Cause: I measured the headroom too late, and no tool reports
  it.
- **`size_check.py --prune` changed a file that was not mine.** It also lowered
  `libraries/net/http/include/vtr/http/pipeline.hpp` from 1297 to 1293 in
  `tools/size/exceptions.json`, and I reverted that line by hand. Cause: the prune works
  on the whole tree and has no path argument.
- **The surviving mutation** ("a growing directory's set is copied into its parent")
  survived at the base too. The test that should have killed it either never existed or
  was lost before this branch. The new test checks the set's position and that the old
  file entry is no longer in use.
- **No fixes from the lead after the merge.**

## The work product

- **`scan_state` has grown five flags and counters:** `stop_on_broken`, `benign_left`,
  `in_root`, `misplaced` and `orphans`. The classification is now split between
  `orphan()` and an inline branch for misplaced primaries in `scan_step`. A single
  function `classify(type, entry, state)` returning an enum (member, orphan, misplaced,
  system, file) would put the whole §6.3/§8.2 table in one place. It would need about
  40 lines in `detail/scan.hpp`. It is worth doing when D3 next touches the scan; not now.
- **Repair deletes a subdirectory's critical primary with `broken_removed` as its
  counter.** A separate `misplaced_removed` would read better. I avoided it because
  `check.hpp` was at its ratchet then; after the move it is no longer listed, so the field
  could be added now at little cost.
- **The `damaged` fixture's root is 15 of 16 entries full** with 512-byte clusters, so
  root-level cases have to shuffle entries (the label case moves the bitmap entry). A
  fixture variant with one fewer file, or with the root grown to two clusters, would make
  root cases plain.
- **The decisions are recorded in the plan sub-item, the README and the header comment:**
  repair never deletes an unknown critical primary in the root (the mount refuses), and
  it deletes a misplaced one in a subdirectory. There is no decision record. If the owner
  wants these choices to bind fat too, one is warranted.
- **The `detail/` splits.** `exfat.hpp` went from 1969 to 1787 non-blank lines, and
  `check.hpp` left the ratchet. They also overlap D3 ("both headers split"): D3 now has
  less to move, and its worker should know the scans are in `detail/`.

## Scripts and tools

- **`tools/lint/headroom.py FILE...` (proposed).** For each file, print one line with each
  limit it is under and the lines left: size entry or default limit, `header-bodies` held
  count, function sizes near their limit. It would have caught both ratchets before the
  first edit and saved round 1's comment rewrites and the second split decision.
- **`--prune PATH...` for `size_check.py` and `source_lint.py`.** Prune only the named
  files. That avoids touching other components' entries, as the `pipeline.hpp` change did.
- **`tools/mutate.py --at REV` (proposed).** Run one mutation against a commit's version
  of the component without disturbing the worktree. I did it by hand with `git checkout
  HEAD~1 -- dir` followed by a restore.
- **A move helper:** `tools/refactor/move_body.py FILE FUNCTION --to DETAIL`. It would
  write the out-of-class template definition to the scratchpad, with the class's template
  head and `auto ... -> step` return types. The worker would then Write it, so the edit
  rule holds. Each of my three moves was about 2 to 4k tokens of hand-copied text.
- **`no_shell_edits.py`** flagged a Python script that only read the repository and wrote
  to the scratchpad. The hook should check the write targets, not the presence of
  `open(... 'w')` beside a repository path.

## Instructions

- The agent file: "run `tools/lint/source_lint.py` and `tools/size/size_check.py` on its
  headers to see which limits are tight". Neither tool says how tight a limit is: both
  print `[ok]` at exactly the ratchet. The instruction cannot be followed as written
  without a headroom mode.
- The prompt asked me to decide "from the specification (... sections 6 and 7 ...)". There
  is no local copy of the spec, and the web-fetch agent summarizes long pages: verbatim
  text came back only for §7.8.1 to §11. How a worker should get the verbatim text:
  - **Fetch the Markdown source rather than the rendered page.** The page is built from
    Microsoft's docs repository on GitHub (the win32 docs, `desktop-src/FileIO/exfat-specification.md`).
    It can be fetched as raw text, for example with `gh api` or curl on
    raw.githubusercontent.com, into a scratchpad directory, and grepped by section
    heading.
  - **Better: keep that file**, with its source URL, commit and checksum, under
    `research/protocols/specs/` as a lookup-only document, and list it in
    `research/protocols/standards.md`. Spec-driven items (fat, exfat, and later NTFS-like
    formats) could then cite and grep the exact text.
  - **Failing both, a skill or `.claude/rules/protocols.md` line** saying that a
    web-fetch summary is not a citation: when a decision rests on a clause, get that
    clause verbatim.
- `.claude/rules/headers.md` says to split along `detail/` and says why. It does not say
  that an out-of-class member definition of a class template needs the class's template
  head, and that its nested return types need a trailing return type. This is easy to
  find, but an example (`libraries/storage/exfat/include/vtr/exfat/detail/scan.hpp`)
  would save a build round.

## Recommendations

- **script:** `tools/lint/headroom.py FILE...`, one line per file with the lines left
  under each ratchet and limit. Reference it from the agent file's "see which limits are
  tight" line.
- **script:** a path argument for `size_check.py --prune` and `source_lint.py --prune`.
- **script:** `tools/mutate.py --at REV`, to show that a mutation survives at the base.
- **rule or research:** a verbatim local copy of the exFAT specification, and the FAT one,
  under `research/protocols/specs/` with provenance. Add a `protocols.md` line that a
  fetched summary is not a citation.
- **code:** one `classify()` for directory entries in `detail/scan.hpp`, replacing
  `orphan()` and the misplaced-primary branch; do it with D3.
- **code:** a `misplaced_removed` field in `repair_report` (`check.hpp` is now off its
  ratchet).
- **code:** a test fixture with a root that has room for root-level cases.
- **agent:** the `no_shell_edits.py` hook should not refuse scripts that write only to
  the scratchpad.
- **prompt:** when an item asks for a spec verdict, the brief should name where the
  verbatim text is, or say to fetch the Markdown source.
