# Self-review: an await that takes its task, and devices destroyed too early (12m)

- **Date:** 2026-12-26
- **Task:** a task destroyed while it waits for one that somebody else owns; the same
  question in the awaiters of `usb`, `lan95xx` and `sd`; whether callbacks deserve a
  second coroutine type; extended by seven messages of the lead.
- **Plan item:** 12m, "Batch 1, core", `coro`; one item of 13j ticked in passing.
- **Branch:** `worktree-agent-a430398f3f7d4a019`, 3a23ca829 to 497887585; merged as
  dc5f9ba0b.
- **The lead's notes:** no conflict. The check round had not begun when this was written.

## Process

The await was right at its fourth form. The first took the address back in a destructor,
and only moved the defect; the second made the awaiter own the frame, and Clang no longer
merged eight frames; the third kept a second owner; the last takes the task as a
parameter. **The lead asked for the last one**, in a question about which forms Clang can
follow. I had the elision counts of the second form in my hands and reported them as a
price, where they were a reason to look at how Clang recognizes a call.

**I fixed the waiter and did not ask about the owner.** Item 2 made a coroutine panic when
it is destroyed during its request. The request lies in the card, the bus, the hub, and
each of those can be destroyed too. The table for this has two columns, who waits and who
holds what the controller has the address of, and I filled in one. The reader filled in
the other. It became eight destructors, eight tests and nine mutants at the end of the
batch.

What was right: item 3's two programs before any code. They showed that a second type
would only forbid what already works.

## Inefficiency

- **The gate took 20 min 22 s, over the tier.** Six components went into one call, where
  the rule says to gate groups as they are finished when there are more than four. `sd`
  alone took 8 min 10 s of it (its build on three presets, 256, 120 and 141 steps): its
  examples and tests need `fat` and `drive`, and nothing had built them on this code. The
  dependency step took another 128 s, though it had passed 40 minutes earlier. `usb`,
  `lan95xx`, `sd` and `sdio` were finished at 08:23 and could have been gated then, beside
  the documents.
- **104 minutes in 14 waits of two minutes or more** (`stats.py --waits`), 23 of them for
  the dependents on linux-asan. Those ran whole on Clang, then on asan,
  then in part on GCC. For a change of what an await means that is right once. It was
  right before the first merge of main, and I stopped that run to edit headers.
- **Three runs that tested nothing.** `check.py list --tests` prints a note on its first
  line when a build is not configured; my script made it part of the names. The next try
  used `--skip-missing`, which main had just dropped. Both times the status was 2 and the
  count 0, and I saw it only at the completion notice, because the three presets and two
  checks were chained in one job. A look at the first lines of its log, seconds after the
  start, would have done.

## Rework

| What | Cause |
|---|---|
| Seven Clang frame budgets and two cost outputs raised at the end | the first build after the await's change ran the lifetimes' tests on Clang, not `*_frames` and `*_cost_runs`; an await is what these measure |
| The contract case demanded every buffer back | a driver with a ring keeps the caller's lease and gives back its own; I wrote the case against the double and not against `virtio` |
| Two entries of `shared_bus_mutations.json` | I joined the hub's two destructors and did not run `--check-spec` at once |
| A test for each preset's largest number of frames, 5 on GCC and 4 on Clang | an equality where the promise is a bound |
| An expected output without its trailing space | an Edit whose text ends in a space loses it; the rule says so, for mutation entries |
| A commit with the previous commit's message | the Write of the message was refused, and the commit ran in the same call |

**The reader's findings that I could have had:**

1. *The comment in `detached.hpp` claimed too much.* One grep for `operator co_await`
   lists the awaitables that do not go through the new way.
2. *Awaiting a member of an object that dies first.* It is the first question for any
   change from "borrows" to "takes": what used to work because nothing was taken?
3. *`co_return c ? co_await a : co_await b` runs both on GCC 14.* I had
   `research/gcc-coawait-operands.md` open, and did not try the operators it lacks.
4. *The owner of the request*, above.

What I could not have had: 69 shapes run at three points of destruction. A fresh reader is
worth its price for that list alone.

## The work product

- Each of the eight destructors holds its own sentence, and each `vtr::panic` carries the
  names of its file and function: 328 to 1,272 bytes of an image that never destroys one
  of them. A shared check that takes only the text would be smaller. It is worth measuring
  when an image next runs short.
- `hid::keyboard`'s and `hub_device`'s checks read a flag that counts requests, and so do
  not see a wait for a timer. A flag for "somebody is inside" is what the check means. It
  is in the next batch.
- **Letting `ecm_device` and `lan95xx` give up a receive: not worth it.** I looked for a
  program that would. Whoever receives from a packet device is `netstack`'s receive loop,
  or a demo that waits for one frame; each ends its receive by a token. A program that
  destroys the loop has destroyed the stack around it. The 140 lines would serve the
  contract's sentence and no person.

## Scripts and tools

- **`check.py test --dependents NAME`** with `--without` for footprint, image and browser
  tests: my `dependents.sh` is a list of 24 components by hand, and each new library that
  awaits a task (`network-testing` came during the batch) is missing until somebody
  thinks of it.
- **`check.py list --tests` should print its note on the error stream** when it is not a
  terminal, so that a script gets names alone.
- **`check.py gate` said "estimate: none, no step like these was timed in this
  checkout".** `ninja -n` knows the steps of a first build (sd's 256), and the other
  checkouts of the machine have timed them. It could say that the price is over the tier,
  with the split that fits.
- **`footprint.py diff --base` takes the working tree as the other side.** To know what
  the destructors cost after a merge of main took a second run against the commit before
  the merge. A `--head REV` would answer at once.

## Instructions

- **The brief lacked the price that decides.** "Smallest fix that costs nothing on the hot
  path" had no measure, so I came back with a table. The lead's rule of the second message
  (no request over 1 %, each new frame named) let me go on alone from there. It belongs in
  the first brief of a change to a shared primitive.
- **It lacked the second column.** "The awaiters of usb, lan95xx, sd" names the place
  where the defect was found. "Who else can be destroyed while the device holds an
  address?" would have named the defect.
- `vtr-worker.md`, "Early checks", names the `_frames` test for a commit that changes a
  public template. For `coro` that must read "of every component that has one": the
  template is used everywhere, and its own `_frames` test passed.

## Recommendations

1. **rule (`code.md`, the table of an end):** for each thing that a device, a list or a
   callback holds the address of, one row for each object it lies in, and what happens
   when that object goes first.
2. **agent (`vtr-worker.md`):** a change to `coro`'s or `core`'s templates runs all
   `*_frames` and `*_cost_runs` tests on linux-clang at its first build.
3. **agent (`vtr-worker.md`):** a script's first run is looked at after its first lines; a
   job of several parts prints each part's count, and a count of 0 stops it.
4. **prompt:** a brief for a shared primitive says which numbers decide, and from which
   value on to come back.
5. **script:** `check.py test --dependents`, and the note of `list --tests` on the error
   stream.
6. **tool:** `check.py gate` refuses a price over the tier unless told, as `mutate.py`
   does.
7. **code:** no abandoned receive in `ecm_device` and `lan95xx`.
