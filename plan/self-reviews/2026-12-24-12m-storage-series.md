# Self-review: the storage series after `exfat-defects`

## 1. Header

- Date: 2026-12-24. Tasks and merges:
  - `fat-over-exfat` (c625e4c40): a format leaves nothing of the old volume that mounts;
  - `exfat-backup` (8ea8ce851): the backup boot region counts only while sector 0 is
    exFAT's;
  - `exfat-refusals` (0940c960b): an operation that is broken off leaves no second name;
  - `exfat-guide` (b3fbb87f9);
  - `exfat-frames` (50674df7f): a repair holds 13,552 bytes of frames, not 58,440;
  - `storage-guides` (b7e020ae8): the guides of `block`, `partition`, `sd`, `sdio`,
    `flash` and `spi-nor`, and `partition::describe`.
- Plan items: 12m's `fat` and `exfat`, 12h ("The same cause in storage"), 12l batch 7. The
  batch `exfat-defects` itself has its review in `2026-12-24-12m-exfat-defects.md`.
- The lead's notes on the last merge: conflicts in PLAN.md and in one line of 12l, no
  fixes. Its check round had not ended when this was written.

## 2. Process

- **The second readers came too late.** I polished six guides, then twelve readers read
  them, and the second readers found examples that lose data: a log that drops its newest
  entries after one failed write, a station that repairs a stranger's card, a `find` that
  says "no such partition" for a disk whose first block was erased. Most of the prose
  around them was then written again. A second reader of the examples alone, before the
  page exists, would have cost one round less.
- **I wrote the examples from the API and not from the failures.** Each of those mistakes
  is an answer that was not asked for: what does this line do when the call before it
  failed, when the card is somebody else's, when the table is not there? A table of each
  example's calls against their failures, before the first reader, would have found all
  three.
- Six guides in one batch with one gate was right: 5 min 34 s once, where `exfat` alone
  took 4 min 23 s and 5 min 19 s for two batches.
- The search for which coroutines of `exfat` need `noinline` took a build for each
  candidate. Reading the largest frames in the disassembly first says it in one.

## 3. Inefficiency

- One turn ended while a GCC run of `insn.py` hung, and stood for over an hour. A
  background job needs an expected time beside it, and a look at its processes when that
  has passed.
- A reader's message drops the whole rest of a batch of parallel calls ("This call has not
  run"). My transcript holds 528 such results, over all of this agent's batches; a plan
  text of 25 lines had to be sent twice. With readers running, write in small groups.
- `usage.py status` names a missing "Holds 2" or a first program without a whole `.cpp`
  only once the guide is written. The rules are in the skill, spread over it.
- `rewrap.py --fix` joined the `Untrusted input:` and `Footprint gate:` lines of two
  READMEs into one paragraph, and the release check then failed.

## 4. Rework

- **A false number in my report.** The table of the last report said that the gate ran "at
  88% shared load". Nothing had measured that. I had `uptime`'s load averages (27.67,
  21.13, 14.27) and wrote a figure of another kind from nowhere. I found it on reading the
  report again and told the lead. Cause: the report was written from memory, against the
  rule to copy every number from the file that records it.
- `sd_trouble` failed on GCC only: `alignas` on a coroutine's local variable is ignored
  there. I looked in the simulated controller first; a program of twenty lines showed it.
- Two wishes for 12m asked for a wait for room and a throw for exhaustion. Decision 0124
  refuses both; the intent review found it. I had not looked for a decision on the matter.
- `partition`'s second example still printed "error 8" after `describe` was there: I
  replaced the function that the lead named and did not grep for the other printing.
- `co_await` in a `catch` block, and a header name that was guessed (`memory_disk.hpp`),
  each cost a build or a newcomer.

## 5. The work product

- The guides are 383 to 473 lines. Much of that stands because the libraries leave it to
  the caller: a settings store in `flash`, the search for a partition by its name, the
  loop that starts an SDIO card again. 12m's items shorten them, not editing.
- `settings.hpp` of `flash` is a store that people will copy, and lost the settings in 126
  of 4,800 double power cuts in a model that keeps half written cells. It belongs in the
  library.
- `take_free_blocks` is copied in five cost examples. It should be one helper of `block`'s
  testing headers.

**The lead's question: the finished `fat::format` that left two volumes went unseen by
both libraries' tests. Which kind of test would have found it first?** One that starts
from what another library left and asks *every* reader afterwards. `fat`'s tests formatted
a blank or an own disk and asked `fat`; `exfat`'s did the same with `exfat`. The missing
axis is the state before, not the operation: for each writer, over the finished disk of
each other writer, each reader must say "mine" or "not mine", and exactly one says "mine".
That is a small matrix (blank, MBR, GPT, FAT with one and two copies, exFAT), run whole
and with a cut at each write. `fat_exfat_format_test` is one cell of it.

Other pairs of ours that share a device without a common test, by reading the CMake files
and the tests' names:

- `partition` with either file system: no test outside `partition` calls `read_table` or
  `build_gpt` (by grep); four examples and a demo do. So `is_volume_boot_record` is tested
  with boot sectors made by hand and not with what `fat::format` and `exfat::format`
  write, and nobody asks what `read_table` says after a format over a GPT, whose second
  copy stays at the end of the disk.
- `sd` has its common tests with `fat` (`sd_volume_test`: a file over a remount, a card
  exchanged with sectors unwritten, a card gone). It has none with `exfat` or with a
  table.
- `flash` with anything: no library stands on it yet. The first one will need the double
  cut with cells that keep their value.

## 6. Scripts and tools

- `/tmp/claude-fat/six/try.sh COMPONENT EX`: builds one example on linux-gcc and runs it.
  Used again and again. `check.py run EXAMPLE [-p PRESET]` would replace it.
- A check that a report's numbers occur in a file: `report_numbers.py REPORT LOG...`,
  which lists the numbers of the report that none of the named logs holds. It would have
  shown the 88%. `usage.py numbers` does the same for guides.
- `rewrap.py` should not join a line that starts with a field name (`Untrusted input:`,
  `Footprint gate:`, `Names:`) to its neighbour. It would have saved one round of
  `status`.
- `frames.py` finds no checker coroutines in GCC's binaries. Not explained yet.
- `usage.py status` could take `--draft`, to check only the shape (a whole `.cpp` first, a
  code block in each task) before the prose is written.

## 7. Instructions

- `usage-guide`: "Two fresh readers start together when a draft is ready". For a library
  that keeps data the second reader should come before the draft, with the examples alone.
- `vtr-worker.md`: "Copy every number from the file that records it, with that file's
  labels, not from memory." The rule was right and I broke it.
- `.claude/rules/code.md` has no line on `alignas`: "Give the alignment to a type, not to
  a coroutine's local variable: GCC 14 ignores it there."
- `errors.md` has no line on `describe`'s wording. The lead's message had it (what
  happened, then what to look at; no full stop, no component name); it belongs in the
  rule.

## 8. Recommendations

- skill (`usage-guide`): for a library that keeps data, a second reader of the examples
  before the page, and a table of calls against their failures in the draft.
- code: the matrix of writers and readers over one disk, in `tests/` (cross-library).
- code: `flash::settings` and a log in the library; `take_free_blocks` in one place.
- rule (`code.md`): `alignas` on a type.
- rule (`errors.md`): the wording of a `describe`.
- script: `rewrap.py` keeps field lines; `check.py run`; `report_numbers.py`.
- skill (`usage-guide`): look for a decision on the matter before writing a wish for 12m.
