# Self-review: research notes for phase 13f's open driver items

- Date: 2026-12-13
- Task: for every open 13f driver item, write its sources, register subset, ordering and
  coherency, what QEMU models, the register model, the test plan, a size and the order,
  in `research/drivers-13f.md`. No builds. Report the order and the three items most at
  risk.
- Plan item: phase 13f, all unticked items (research only; nothing ticked).
- Branch: `worktree-agent-a5b214f338a5b68e2`, fast-forwarded into main; the lead's fix is
  d482d3d9.
- Lead's merge notes: `docs_check` failed on 7 backticked paths that name proposed,
  not-yet-existing files (`hal/rp1`, `hal/arm/smmuv3`, `hal/bcm2835/sdhost.hpp`,
  `hal/bcm2835/tests/sdhost_model.hpp`, `libraries/storage/sdio`,
  `libraries/storage/spi-nor`, `tests/sim_rp1.hpp`); the lead made them plain text. The
  lead also fixed 13f's SPI0 and PMU text from the corrections I reported.
- Cost: five forks of 6.5 to 9 minutes each (160k to 240k tokens each, about 950k in
  all), then about 30 minutes of mine to merge, check and commit.

## Process

- The split was right: five independent groups, each with QEMU source on disk and a
  public datasheet, researched in parallel while I did nothing. The forks were briefed
  with one section template, so every section has the same fields.
- What I would change: give the forks the output rules of the target file, not only its
  content. Two rules bit: tree paths in backticks must exist from the root
  (`docs_check`), and proposed files must not be in backticks. Had the brief said so, the
  forks' 11 shorthand paths (`demo/sd_demo.cpp`, `hal/rp2350/i2c.hpp`) and the 7
  proposed ones would have come back right.
- I checked paths myself with an ad-hoc loop. It listed all 18. I fixed the 11 shorthand
  ones and kept the 7 proposed ones on purpose, judging "a proposed path is fine in a
  plan". The rule existed; I did not know it, and the check that knew it ran and I did
  not read it (below).

## Inefficiency

- **The merge cost a full read and a full rewrite.** The five section files (142 KB) had
  to pass through my context twice: read in full (about 35k tokens) and written back
  through Write and five Edits (about 40k tokens), because no script, `cp` or redirect may
  write into the checkout. Concatenating five files is the one case where that rule buys
  nothing: I changed under 2% of the text. Alternative: have one fork write the final
  file in the worktree (Write is allowed for a fork in the same tree), or let the forks
  each own a range of the final file.
- **`ci.sh deps` ran past 120 s** and went to the background; for a text-only change the
  docs half of it (`docs_check.py`, "under a second") was all I needed.
- My path-check loop was an ad-hoc pipeline that reimplemented, worse, what
  `docs_check.py paths` does.

## Rework

- **The 7 paths the lead fixed.** Cause: I ran `tools/ci.sh deps 2>&1 | tail -3` as the
  second half of an `&&` chain. The pipeline's exit status is `tail`'s, so the task
  reported "exit code 0", and the last three lines only named the log
  (`build/ci-logs/deps.log`). The log's first eight lines were the `docs-check` failures,
  seven of them mine. The agent file asks for `tools/ci.sh deps` before the report and to
  act on what it reports; CLAUDE.md says not to filter `check.py` output because "a filter
  once hid a failure". I did exactly that, then wrote in my report that I had not read the
  summary, which should have stopped me rather than been reported.
- **Why no `docs_check` by name:** I did not know it existed. `vtr-worker.md` line 116
  says text-only work must grep its paths because "no check covers Markdown paths yet";
  `docs_check.py` landed at 11:45 the same day and the line was not updated. I followed
  the stale line (grepped by hand) and did not look in `tools/README.md`.
- **11 shorthand paths** from the forks, fixed by me before commit: a brief that did not
  state the path convention.

## The work product

- **Consistency of the five groups.** The fields matched (the brief's template), and no
  two groups contradicted each other where they overlapped: SPI0 on QEMU 11 (BCM and SPI
  NOR), the `dma_model.hpp` cache model (SD, BCM, RP1), GPCLK (BCM and RP1), the
  translating DMA domain (RP1 and PCIe). The form differed: USB used bulleted sections
  with bold labels, the others bold-led paragraphs; group D had no group preamble (I added
  a heading); two groups ended with their own order lists, which I folded into one
  cross-phase order at the top. I left the per-group styles rather than rewrite 140 KB.
- **Length.** 1,840 lines against "keep each section tight". The sections are dense, not
  padded, but the RP1 and SD sections run 70 to 110 lines each. A worker reads one
  section, so it is usable; a table of item, size, dependencies and risk at the top would
  serve the lead better than the prose order list.
- **The proposed paths** belong in plain text, or under a "Proposed files" line per
  section. Not worth changing now; the lead fixed them.
- Six QEMU citations were spot-checked and held; the others are as the forks read them.

## Scripts and tools

- **The missing step:** a docs-only worker needs one command that checks what it
  changed, fast, and fails loudly. `tools/check-deps/docs_check.py paths` on the changed
  files is that command; I would have run it had I known of it. Proposed: a `check.py
  docs [FILES]` front end (or a `--files` mode of `docs_check.py`) named in the agent
  file's text-only paragraph, printing only the failures.
- **`ci.sh deps` piped to `tail`** hid a non-zero exit. Proposed: `ci.sh` tiers print a
  final one-line verdict (`deps: FAIL (8 docs-check)`), so the last line is the answer even
  when an agent truncates.
- **Merging fork output:** a `tools/research/assemble.py` that concatenates section files
  from the scratchpad into a research document would be a script writing into the
  checkout, which the rules forbid; the better fix is the process one above.

## Instructions

- `vtr-worker.md`, text-only paragraph: "(no check covers Markdown paths yet)" is wrong
  since `docs_check.py` landed. It should name `docs_check.py` and say proposed paths go
  in plain text.
- `vtr-worker.md` says "Forks you start share your tree... no script, `cp` or redirect
  writes into the checkout". For research assembled from forks this forces a full
  read-and-rewrite; it should say a fork may write its own section of the target file
  with Write.
- `research/FORMAT.md` does not say how to write a path to a file that does not exist
  yet; a plan-like research note proposes many.
- My brief did not say the size estimates may be estimates (main gained that line in the
  merge-worker skill during my run); I added a sentence after the merge.

## Recommendations

- [agent] Replace "no check covers Markdown paths yet" with "run
  `tools/check-deps/docs_check.py`; write a proposed path in plain text".
- [agent] For forks writing parts of one document: let each fork Write its section into
  the target file, and give it the target's path conventions.
- [script] A `--files` mode for `docs_check.py` (or `check.py docs`) for text-only work,
  under a second.
- [script] `ci.sh` ends every tier with a one-line verdict, so a truncated read still sees
  the failure.
- [rule] `research/FORMAT.md`: proposed files and directories are written as plain text.
- [prompt] Research briefs that fan out to forks state the output file's path and
  backtick conventions in the brief.
