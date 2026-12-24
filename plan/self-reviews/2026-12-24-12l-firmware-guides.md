# Self-review: `dhcp6-release` and batch 13c, the firmware guides

## 1. Header

- Date: 2026-12-24, on the owner's Windows PC (WSL2).
- `dhcp6-release`: a Release is sent until it is answered, and the address leaves the
  interface first (phase 12h). Branch `dhcp6-release`, 618988dcb, merged as 8537b688c.
- 12l batch 13c: the guides of `hal/uefi`, `hal/virtio` and `hal/hyperv`. Branch
  `usage-firmware`, a7a31d3bc, merged as c7e919f20.
- The lead's notes: both merges conflicted in generated files only. The lead renamed the
  gone `virtio_example` in phase 13j. The Hyper-V boot of the guide's program waits for
  the lead, and its run with a second disk waits for the owner.

## 2. Process

- `virtio` first, with its readers before the other two guides, was right. Its newcomer
  had to guess names. The newcomers of `uefi` and `hyperv` had to guess others: for each
  thing that a guide hands to its reader, the page needs the names of what is in it.
- I wrote the sentences about faults from the driver's happy path. "After a failed write,
  read the block before you count on it" stood in two guides and is wrong for a disk with
  a cache. The sceptic found it by asking what each sentence promises after a power cut. I
  should have asked that of every sentence under "When it goes wrong" myself.
- I dropped the result of `card.stop()` with `(void)` in an example whose comment said
  that the memory is safe after it. A dropped result is the first thing to look at in an
  example, since a reader copies it. The run of the example was clean, because the
  simulated host does not notice memory lent twice.
- `dhcp6-release` went header, client and RFC sections first, then the change, then its
  tests, from 07:31 to 07:57. The sections on the Release and the Decline (18.2.7, 18.2.8)
  side by side showed that a stop cut the Decline short as well.

## 3. Inefficiency

- Four gates for 13c, and one would have done. The first failed on a stale
  `platforms/support/hyperv-x86_64.md` (`tools/boards.py write`), the second on an include
  that `check_deps` refuses, the third I stopped, because `origin/main` had moved by 15
  commits: I had compared with the local `main`, which was older. The fourth took 7 min
  15 s. `ci.sh deps` right after the first commit that added files, as the worker file
  asks, would have found the first two.
- Messages that arrive while a batch of edits runs refuse the rest of the batch. It
  happened at least twice, and each time I had to find out which edits were in.
- `dhcp6-release` ran `footprint.py diff` twice. The first compared with the merge base of
  the local `main`, which was older than the commit that I had begun from; `--base` with
  that commit was right. It is the same trap as with the gates.

## 4. Rework

- `demo/guides_virtio_demo.cpp` included `hal/virtio/examples/machine.hpp`. The rule (a
  shared header does not come out of another component's `examples/`) is one that I knew
  for tests. The cause: I ran `check.py test` and `usage.py status`, and neither sees it.
- `hyperv`'s cost section was missing until the intent review's second reading asked for
  it. `usage.py` then refused the section, as a `##` without code.
- `keep` in the adapter's example, `write_diary` when `stop` throws, and four sentences:
  after the sceptic.
- The plan's batch line named `serves` and `hyperv` in backticks, and `usage.py` read them
  as components.
- `dhcp6-release`: one mutant of 34 survived, since its case did not look at when the run
  ended.

## 5. The work product

- The friction lists of the three guides name the same thing three ways: the caller puts
  the machine together. One type for "what an image has ready" (clock, loop, interrupts,
  sleep) would shorten all three. It belongs to 12m, across the three items.
- `virtio_image.cpp` repeats a signature of twelve parameters in the demo. It is the price
  of the rule above. If the models of `virtio` move to a public header, as 12m wants, the
  machine's struct can go with them, and the file goes.
- The table "Where it works today" is written by hand in each guide. It can go stale when
  an image runs somewhere new. `platforms/support/` has the facts for boards.

## 6. Scripts and tools

- I asked the lead for a script that appends several killed mutations to a spec, and it
  exists: `mutate.py --spec PROPOSED.json --append-to SPEC`. I had looked in
  `.claude/rules/tests.md` only. Its line begins "one given by `--from`, `--to` and
  `--why`", and the list comes after that; I had read the first half. `mutate.py`'s help
  has both forms, and I had not opened it. `dhcp6-release` still wrote its entries with
  some 18 edits of the JSON file. The rule could begin with the form for several.
- `check.py gate` could run the checks of a second (`boards.py check`, `check_deps`,
  `usage.py check`) before `deps`' unit tests and stop there, also with `-k`: the first
  two gates would have ended in seconds.
- `check.py precheck` or the gate could say "origin/main is N commits ahead of this
  branch". I found it by accident.
- To see a coroutine's cost I ran `frames.py list` on an image and on a GCC test and typed
  the numbers. An output file of such a run, as `dhcp6_cost` has, would keep them true.

## 7. Instructions

- `usage-guide` says that every task section shows code, and the rubric that a coroutine
  library's guide says what allocates. An answer in prose has to become a `###` under
  another task. Say so, or allow a section "What it allocates" without code.
- The worker file says "Merge main into your branch". On this PC the lead's merges are in
  `origin/main` or in the local `main`, whichever moved last. The brief could name one.
- "`ci.sh deps` after the first commit adding an include or a file" was right, and I did
  not follow it.

## 8. Recommendations

- skill (`usage-guide`): look at each `(void)` and each dropped result in an example: what
  does it say when something is wrong?
- skill (`usage-guide`): for each sentence under "When it goes wrong", ask what is true
  after a power cut, and after the peer keeps what it was lent.
- skill (`usage-guide`): a header that an image's demo needs from an example's folder is
  refused; the example's folder gets a file that takes plain library types.
- rule (`tests.md`): begin the line on `--append-to` with `--spec PROPOSED.json`.
- script (`check.py gate`): the checks of a second first, and "origin/main is N ahead".
- code: a simulated peer notices each misuse that the real one would punish. The batch
  `probe-again` does it for the simulated Hyper-V host; ask it of every model that lends
  or borrows memory.
