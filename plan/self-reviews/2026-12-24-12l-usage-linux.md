# Self-review: `usage-linux`, 12l batch 13a, with `iphelper-defects`

## 1. Header

- Date: 2026-12-24. Tasks: usage guides for seven Linux backends (phase 12l batch 13a
  without `uring`), branch `usage-linux`, handed over at 56f123ee0, merged as ecfd3b63e.
  Before it `iphelper-defects`, merged as fddeb299e, which had no review of its own.
- The lead's notes: conflicts only in `PLAN.md`'s generated part, no fixes. One of my
  observations, that `gheap`'s guide compares with glibc's defaults only, came back as the
  next task.

## 2. Process

- The pilot was committed at 06:49, the six short guides at 07:08, the newcomer's findings
  at 07:12. The numbers came in at 07:32, after a quiet window that four workers paused
  for.
- **The new `today:` line did its work.** Asked what a reader on Linux does today, I tried
  `malloc_trim` and `GLIBC_TUNABLES=glibc.malloc.hugetlb=1` before I wrote the pilot's
  first page. With the setting the trim takes 1 ms and not 21, and most of what I meant to
  sell was one environment variable away. The page says so in its second paragraph.
- The intent review ran after the guides, with the numbers missing. It judged sentences
  whose numbers were still to come, and had to say so. After the window would have been
  the right place for it.
- **`iphelper-defects`:** the guide of batch 13b could only warn that `default_interface`
  was wrong under a VPN, and a second branch then fixed it and took the warning out. The
  guide found the defect, so the order was right. For a small one, the lead could let the
  batch carry the fix in a commit of its own, and save a gate and a merge.

## 3. Inefficiency

- **The first dry run of the measurements hung on itself.** I ran `collect.py`, which
  takes the lock and waits for a quiet machine, inside `lock.py run`. That is H7, filed
  long before. I had not looked.
- A merge of origin/main was tried and aborted, since the lead's stack was not pushed yet.
  `git merge-tree --write-tree` answers that question without touching the tree.
- I handed back once with a partial report, only because I ended a turn while I waited for
  the lead's GO, and the harness then asks for the report.
- `check.py gate` got its names separated by spaces, and `check_release.py` as well. Both
  refused; `usage.py status` takes them that way.

## 4. Rework

- **Claims that a try refuted,** all mine and all before the merge:
  - "look at mimalloc first": it kept 213 to 290 of 364 MiB.
  - "large pages make the first touch cheaper": dropped.
  - `malloc-shim` sees a write to a freed block: only one to its first 16 bytes.
  - `discover` "reads some hundred small files": 740 here. I counted only when the README
    had to name a number. The old README's 190 was for another machine.
- **"About as fast as glibc's" was written before the number.** With 8 threads the shim's
  median turned out slower (14.7 against 12.3 ns), in two groups of runs, 10 and 15. The
  guide now gives both ranges. A sentence with a placeholder in it should not hold the
  conclusion yet.
- `document = {}` in an example kept the vector's memory: it picks the overload for a
  list. The printed MiB showed it.
- The bakery's trace subtracted the program's start itself and was wrong with `-no-pie`.
  `backtrace_symbols_fd` does it. The newcomer's build would not have shown it; trying
  both ways of linking did.
- `mmap_example` printed 192 MiB under ThreadSanitizer, whose shadow memory counts as
  resident. An example that prints resident memory is not built there.
- `throw-trace-linux`'s Verification was over its fifteen lines. The intent reviewer saw
  it, and no tool did (G7).
- **From `iphelper-defects`:**
  - A `SKIP` in the IPv6 case made `check.py test` fail on this PC, which has no IPv6
    route out. The case now compares with what Windows answers, which holds either way.
  - I edited `iocp/net.hpp` and an example while a mutation run was going, and the tool
    warned me. The rule against it was in my file from the start.
  - `default_interface` asks for the longest route to one documentation address in each
    family. Routes longer than /24 and /48 are not seen, and under a VPN the answer is the
    VPN's interface and not the local network's. Both are in its documentation.

## 5. The work product

- Two comparisons rest on loops that are not in the tree: 8 threads on the shim, and
  `arc4random_uniform`. The READMEs say so. The first belongs in `malloc_shim_bench`,
  whose benchmarks have one thread only.
- In `gheap_linux_malloc.out` every number is `...`, so no test holds glibc's side of the
  comparison. Only the README's table does, with its date and machine.
- Every guide so far is an informed demo. For the thin backends the friction is mostly the
  parent's, and 12m now has the same wish in two places for `random` and `topology`.

## 6. Scripts and tools

- `usage.py sync` stops at the first block without a marker. It could name all of them.
- `rewrap.py --check` takes one file. I ran it in a loop over fourteen, twice. Several
  files, and a mode that refills every paragraph it finds, would save that.
- `measure.py` in the scratchpad ran five programs with different environments and printed
  one line a run. I took the medians by eye from ninety lines. The window runner (H61)
  should take an environment for each entry, since `LD_PRELOAD` and `GLIBC_TUNABLES` were
  the whole difference here.

## 7. Instructions

- The skill has the intent review at the end of a batch, and says nothing of numbers that
  are still missing then.
- The worker's file: "When a turn ends while a job runs, say which job and that the report
  is still to come." There is no such way to wait for a message of the lead: the harness
  asked for the report.

## 8. Recommendations

- **skill** (`usage-guide`): the quiet window comes before the intent review. Until it, a
  sentence has a placeholder for its conclusion too, not only for its number.
- **skill** (`usage-guide`): an example that prints memory says in CMake under which
  sanitizers it is not built.
- **skill** (`merge-worker`): a worker that has nothing left but a window hands back a
  partial report, and is resumed with GO.
- **script** (H61): an environment for each entry, and the median and range of any number
  in a line, not only `ns/op`.
- **script** (H7): fix it, or let `collect.py` say that its own parent holds the lock.
- **script** (`rewrap.py`): several files, and all paragraphs of each.
- **script** (`usage.py sync`): name every unmarked block.
- **script** (G7): the fifteen lines of Verification, enforced.
- **code**: a benchmark of `malloc-shim` with several threads.
