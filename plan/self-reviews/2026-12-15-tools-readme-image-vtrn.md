# Self-review: readme_image.py reports the .vtrn name table (2026-12-15)

- Task: `plan/tools.md`, "From the 12g names and async frames self-review":
  `readme_image.py` reports the appended `.vtrn` name table as its own row; also ticks
  phase 12g's matching gap.
- Branch: worktree-agent-a8b0c1986ab95af18, work commit d4629d1d; merge commit d5add8ca.
- Lead's merge notes: no conflicts; plan, docs_check, sources, `measure --check` and
  deps passed after the merge.

## Process

The order worked: read the tool and its tests, started the kvm-x86_64 configure and
the two-target build in the background, looked at the real image's section tables
(`llvm-objdump-20 -h`, `llvm-readobj-20 --sections`, `llvm-size-20 -A`) before
designing, then wrote code, tests and mutations, then ran the spec. Seeing the numbers
first decided the design: the PE's `.rdata` (207 KB) is much more than the ELF's
`.rodata` (79 KB), so a `.vtrn` row alone would still have left about 140 KB
unexplained. The item's "make sure the rows add up" needed rows for the unwind tables
and `.rela.dyn` too. With hindsight I would have done nothing differently. Total time
was about 25 minutes.

## Inefficiency

- The worktree's kvm-x86_64 configure and build were cheap (the build was already up
  to date), so no time went to waiting.
- I ran `mutate.py --only new` in the foreground. It finished in about a minute, but
  the rule says to run it in the background. That cost nothing here, and the habit is
  risky.
- The first configure log went to the scratchpad root, not a task subdirectory. It was
  a slip, the rule is clear, and no harm came of it.

## Rework

- Two mutation entries went stale on the first run. One was an old entry whose `from`
  quoted the render call's continuation line (`s['.bss'] / 1e6))`), which my rewrite of
  the sentence reflowed. The other was a new entry I wrote with the wrong number of
  closing parentheses. `--check-spec` named both at once, and both were fixed in one
  edit. Cause: I wrote `from` text from memory instead of copying it from the file.
  Grepping the edited line first would have avoided it.
- I renamed the "Function names" row to the brief's "Function names (stack traces)"
  after the first README rewrite. The brief said it, and I should have used its words
  the first time.

## The work product

- `file_rows` hard-codes the ELF section names and the row texts in Python, while
  the code parts live in `readme_image_parts.json`. Moving the file rows into that JSON
  would let the README's wording change without a code edit. That is not worth doing
  until a second image or a different layout needs it.
- The last row is a remainder ("Headers and alignment", 2.6 KB): the PE headers (1 KB),
  file-alignment padding, and the ELF's `.dynamic`, build id and dynamic-link
  remnants. It is honest but not checked. If an ELF section the rows do not name grew
  (a new linker-script section), it would silently land there. A bound (for example,
  this row under 1 % of the file, or an error naming the unaccounted sections) would
  catch that. It might be worth a small follow-up.
- "Code outside the symbols" (8.6 KB) is labelled as alignment and code with no
  symbol size, without being measured as such. I did not split it.
- The finding filed in the plan: the ELF's `.rela.dyn` (18.5 KB) stays in the loaded
  rodata segment beside the PE `.reloc` built from it.

## Scripts and tools

- To see an image's file layout I ran `llvm-readobj-20 --sections X.efi | grep`
  plus `llvm-size-20 -A X.elf | awk` by hand. With the new `pe_sections`, a
  `readme_image.py layout [--efi F]` mode could print the PE sections (raw and virtual
  sizes, file offsets) and the ELF sections mapped into each, about 15 lines. That
  would make the next "what is in this image" question one command.
- `mutate.py --check-spec` without `--spec` checks all 133 specs. To check one spec
  I used `--spec F --check-spec`, which also printed the tree-wide line; both forms
  worked.

## Instructions

- The brief was precise and named the tools and the merge order; nothing was missing.
- The worker file's "Scratch files go in a subdirectory of the scratchpad named for your
  task" is clear. My first command was written before I read it closely, so the rule
  belongs at the point of the first background command, which is where it bit.

## Recommendations

- [script] `readme_image.py layout`: the PE and ELF section map of an image in about
  15 lines.
- [code] Bound the remainder row in `readme_image.py` (fail, or name the unaccounted
  ELF sections, past a threshold), so a new linker section cannot hide in "Headers and
  alignment".
- [rule] tests.md, "Proving a test": copy an entry's `from` from the file (grep the
  line), never retype it; run `--check-spec` right after any reflow of a line an entry
  quotes.
