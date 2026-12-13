# Self-review: phase 13h, D17 (the missing `## Files` sections)

- Date: 2026-12-13
- Task: write the `## Files` sections that the review found missing (AW-2), largest
  components first, and shrink `FILES_PENDING`.
- Plan item: `plan/phase-13h-workability.md`, D17 (left `partial:`: aarch64-kernel,
  async-io, bcm2835).
- Branch: `worktree-agent-a2b29b55833df5648`; commit 0204fbd0. The lead fast-forwarded main
  to it, with no conflicts and no fixes.
- Lead's note: I could not see other workers' uncommitted churn (covered in 6 and 7).

## Process

The order worked: count first, then write, then check once at the end.

- **Recount.** I configured build/linux-gcc (`cmake --preset linux-gcc`, about 10 s). A
  scratch Python loop over `vtr-manifest.json` and `check_release.source_files` then
  listed every component over the threshold that had no section. The list matched the
  review's 19, including `tools/testing`, which the check never reads.
- **Summaries.** A scratch script (`summ.py`) printed each file's line count, its leading
  comment and its top-level declaration names. For 17 components this was about 60 KB of
  output, against several hundred KB for the files themselves. The leading comments in
  this tree are good, so this was enough for most headers.
- **Gaps.** For `src/` files whose first comment is a helper's comment (x509, uring, http,
  tcp.hpp's nested namespace) I grepped the definitions instead.

Knowing the outcome, I would change two things:

- **Run the full check before writing.** Running `check_release.py` over every component
  with the list emptied would have shown up front that platforms are not in the
  linux-gcc manifest. Instead, `aarch64-kernel` surfaced only at the end. It also showed
  that gpsdo's section had drifted.
- **Check the other branches first.** I should have compared the other agents' branches
  with main before choosing what to skip, not after writing.

## Inefficiency

Little time was lost; the whole task took about 35 tool calls.

- **Blocked redirect.** My first batch command wrote the summaries through a shell
  variable (`> $S/$n.txt`). The `no_shell_edits` hook refused it, because it cannot
  resolve `$S` and so cannot tell that the target is outside the checkout. One rerun with
  the literal path fixed it.
- **Wrong subcommand.** I tried `tools/check.py configure`, which does not exist. My
  prompt said "after `tools/check.py build` or a configure". A full build would have cost
  minutes; plain `cmake --preset` was enough.
- **Platform discovery.** I found out late that platform components are added outside the
  manifest. This cost a second look at the manifest and at `platforms/`.

## Rework

- **gpsdo.** Its section already existed. Taking it off `FILES_PENDING` exposed the drift
  that AW-2 names (no `capture.hpp`), so I added the line. I had read AW-2 and should have
  fixed it on purpose, first.
- **aarch64-kernel.** I first removed it from the list. The check failed, and the bcm2835
  worker's branch touches `platforms/aarch64-kernel`, so I put it back. Cause: my count
  used the linux-gcc manifest, which lacks platforms. The check adds them by another
  route.
- **tls `provider.hpp` line.** I edited it once after grepping, to name
  `with_record_size_limit` and `with_quic`. The first draft came from the declaration
  list alone, which was truncated at 25 names.

## The work product

- **Placement.** The sections sit just before the first section after the API,
  untrusted-input and footprint lines. That is consistent, but the skill's template does
  not say where the section goes. Executor puts it before "Targets and profiles", and
  gpsdo puts it before "Not supported". A fixed position would let a script find and
  rewrite the section.
- **Subgroups.** I grouped lines (public, `detail/`, `src/`) in crypto and ntp only. The
  others are flat lists. For 39 files the grouping helps; for under 15 it would be
  noise.
- **Shared lines.** Some lines name two or three files (`src/ecdh_p256.cpp`,
  `src/ecdh_p384.cpp`: ...). The check accepts that, and it avoids repeating a sentence.
- **tools/testing/README.md.** It is minimal and nothing enforces it, because kind `tool`
  is skipped. Whether tools should be checked is the lead's call, not worth doing in this
  item.
- **What the check does not catch.** It checks only that each file is named, not that
  the description is still true. A description drifts silently when a file's contents
  move, as the tcp `next_output` rows in D21 show for compliance matrices. B2, the
  reverse direction (a listed file that does not exist), is still open and would catch
  renames.

## Scripts and tools

- **`check_release.py --files-report`** (proposed). It would list, for every component in
  every configured manifest plus the platforms, the over-threshold components without a
  section, their file counts, and whether `FILES_PENDING` exempts them: one line each. My
  ad-hoc Python loop did this and was nearly right, but missed the platforms. That
  mistake cost the aarch64-kernel round trip.
- **`tools/check.py list --files <component>`** (proposed). For each header and `src/`
  file, it would print the line count, the first doc comment and the top-level names,
  capped at about 400 bytes per file. This is my `summ.py`. Any agent writing READMEs,
  reviews or a Files section would use it, and it replaces reading 200 files.
- **Footprint-gate failures.** `check_release.py` reports footprint gates registered only
  in unconfigured presets as `[FAIL] ... not a registered test`. In a worktree with only
  linux-gcc configured, half the output was failures unrelated to the change, and I had
  to filter them by hand (`grep -v "not a registered test"`). Two options would fix it:
  - report such gates as `skipped (preset X not configured)`; or
  - add a `--only-section files` mode.
- **Seeing other workers' uncommitted state** (the lead's note). The isolation hook
  refuses any git command whose path is outside my worktree, `git status` included, even
  though it only reads. `git diff main...<branch>` shows only committed work. Two
  options:
  - a read-only script, for example `tools/agents/churn.py`, run by the lead or allowed
    for workers, printing each live worktree's branch and its modified paths, one line
    per component; or
  - the lead passing the busy components in the prompt, which it partly did.

  As it stands, "skip any hal/ component you find with uncommitted churn" is not
  something a worker can check.

## Instructions

- **The churn check** (the lead's note). My prompt said: "Skip ... any hal/ component you
  find with uncommitted churn." The worktree isolation forbids the only way to find it.
  The instruction should name the components, or name a tool that reports churn. It
  should not ask the worker to look.
- **The configure step.** My prompt said: "the release check needs only a configured
  build/linux-gcc, which exists in your worktree after `tools/check.py build` or a
  configure". `check.py` has no configure, and CLAUDE.md says to build through
  `check.py`, not plain `cmake`. One of these should change: say `cmake --preset
  linux-gcc` is acceptable for configure-only, or add `check.py configure`.
- **The README template.** The new-library skill says: "`## Files`, one line per header
  and source file saying what lives there". It does not say where the section goes, or
  whether platforms and tools need one. The check covers platforms; the template does not
  mention them.
- **The plan line.** The phase file said "the 19 missing `## Files` sections", but
  `FILES_PENDING` held 33 names. The difference (15 stale, under the threshold) is
  explained only in a comment in the script. It was easy to miss, and removing names
  under the threshold is a judgment the item does not cover.
- **The worker rules.** The agent file's quality rules (mutations, fuzz targets, waits)
  do not apply to a docs-only item. That was clear enough; I recorded "no tests,
  mutations" rather than inventing evidence.

## Recommendations

- [script] Add `tools/check.py list --files <component>`: per file, its line count, doc
  comment and top-level names, in short output.
- [script] Have `check_release.py` report a footprint gate from an unconfigured preset as
  skipped, not FAIL. Add a mode that lists missing or drifting Files sections across
  manifests and platforms.
- [script] Add a read-only churn report over all worktrees, `tools/agents/churn.py`, for
  the lead to run before assigning skip lists.
- [prompt] Give workers the explicit list of busy components. Don't ask them to discover
  uncommitted churn they cannot see.
- [prompt] Write "configure with `cmake --preset linux-gcc`", or add `check.py
  configure`.
- [skill] Fix the place of `## Files` in the README template (just before Ownership), and
  say that platforms need one too.
- [code] B2: make the Files check run both ways (listed files exist), so that renames are
  caught.
