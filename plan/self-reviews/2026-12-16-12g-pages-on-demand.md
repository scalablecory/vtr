# Self-review: decision 0113, pools take pages on demand

## Header
- Date: 2026-12-16. Task: write the decision record for 12g's "Pools draw pages on
  demand" (proposed, for the owner), and file the implementation's sub-items.
- Branch `worktree-agent-a7ee9c06cb470dfae`; work commit 6829354e, merged with main as
  87d7697e. Text only.
- The lead's merge notes: the `heap_bytes` correction and the hello_minimal +0 statement
  were right. The merge commit lacks the attribution trailers. One scratch file went
  briefly to the scratchpad root.

## Process
The order was right: the direction first, then 0014 and 0040, then `pages.hpp` and
`provider.hpp`, then nm on the built images. Two facts settled the design, and both came
late: x86_64 and AArch64 map RAM by identity and DMA through that map
(`hal/x86_64/README.md`), and `span_provider` takes back only its most recent allocation.
Reading the HAL README's paging paragraph right after the allocators README would have
ruled out reserve-and-commit about twenty minutes sooner. I spent that time thinking
through a non-identity virtual window that the DMA constraint ruled out.

## Inefficiency
- I spent time deciding the hosted page source three ways (operator new, mmap through a
  hook, one source per preset) before writing. The record ended up with F3 as an open
  question anyway: I could have stated the options and moved on.
- An `awk strtonum` call failed (mawk), costing one extra run. The `nm | while read`
  decimal conversion I used instead also gave a meaningless total.

## Rework
- I wrote the commit message to the scratchpad root through a `printf >` inside a
  compound command, then removed it and rewrote it with Write into a subdirectory. The
  cause was a missed rule ("Scratch files go in a subdirectory"), with the shell's
  `||` fallback hiding the mistake.
- The merge commit was made with `git commit --no-edit` after `plan.py resolve`, so it
  has no attribution trailers. The cause: a merge's default message never passes through
  my message file.
- docs_check refused a not-yet-existing path in backticks. The rule was in my brief; I
  reread it only after the failure.
- `rewrap.py --check` on the whole phase file listed old long lines from other items. I
  had to filter its output to my own range.

## The work product
- The record is long (about 340 lines), but items 13 and 14 are what a brief needs: the
  list of arrays by file, and the cost basis.
- Item 7 (the state byte of a large buffer kept in the page heap's chunk header) couples
  `pools` to the page heap's layout. A better shape is for the page heap to expose a tag
  byte per run as a small API, and for the record to name that API. Worth fixing when
  (b) and (d) are briefed, not now.
- The cost estimate is by analogy with existing function sizes, not measured. Sub-item
  (b) asks for the footprint diff at its first build, which is the right check.

## Scripts and tools
- `tools/footprint/footprint.py` has no "largest .bss/.data symbols of an image, in
  decimal, grouped by name pattern" mode. I ran nm with shell conversions three times.
  Proposal: `footprint.py bss IMAGE [--top N] [--match RE]`, printing size, kind and a
  demangled name cut to 100 characters, plus a total for the matches. It would have
  replaced every nm call in this task.
- `rewrap.py --check FILE` would benefit from `--lines A-B`, to check only an edited
  range of a long plan file.

## Instructions
- The brief's "hello_minimal stays +0" assumed it selects no pool; the image shows it
  does. A brief's footprint target could name the image only after an nm check, or say
  "an image that selects no pool".
- The brief's "Commit a scratch plan file first" was clear once I read merge-worker's
  reason (a worktree with no commits is removed). The vtr-worker file could say where
  the note goes for a decision-record task (the record's own skeleton worked).
- Nothing says that the merge commit of main into a worker branch carries the
  attribution trailers.

## Recommendations
- script: `footprint.py bss IMAGE [--top N] [--match RE]` (above).
- script: `rewrap.py --check FILE --lines A-B`.
- agent: "a merge of main into your branch uses `git commit -F` with the trailers, not
  `--no-edit`".
- prompt: a footprint target in a brief names an image only after nm shows what it
  selects.
- agent: read the HAL README's memory and DMA paragraphs first, for any allocator or
  pool design.
