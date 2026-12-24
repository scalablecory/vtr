# Self-review: `parse-lookahead` and `protocol-list`

## 1. Header

- Date: 2026-12-24, on the owner's Windows PC (WSL2).
- `parse-lookahead`: a kernel with more than two bytes of lookahead panicked at a seam of
  its input (phase 12h). Branch `parse-lookahead`, e93a187b7, merged as 174c1295f.
- `protocol-list`: `dns`, `dhcp`, `dhcp6`, `mdns` and `linklocal` held to the list in
  section 9 of `2026-12-24-12l-batch-5-network-services.md` (phase 12h, the group "From
  phase 12l batch 5's self-review"). Branch `protocol-list`, 24d7d3c9b.
- The lead's notes: merged with a conflict in `PLAN.md` alone. The two gaps that I reported
  as design changes are defects under "no deviation on output", and are the next batch.

## 2. Process

- `parse-lookahead` went in the right order: the panic reproduced, a test that made every
  cut of the input, the fix, then instruction counts against the merge base (every case
  within 0.01%). It took from 12:55 to 13:05.
- The sweep header came first, with a toy that has each fault. That was right: its own test
  found two mistakes in the header (an early end reported as "no work", a moment that
  slipped to the next event) before any protocol ran on it.
- I should have begun with a slow link. The first `dhcp` sweep ran on a link without
  latency, where a request and its answer fall in one instant, so that no stop came between
  them. The one real finding about `dhcp` was in that window. `dns` had 20 ms from the start.
- I should have read each library's arithmetic before its scenarios. The defect in `dns`
  (the doubled wait overflowed) came from reading `resolve()` with "the largest
  configuration" in mind, not from a sweep.
- I found RFC 9520 by asking "what does the same failure for ever cost", and only then
  looked for an RFC. A look for later RFCs that update the implemented ones, first, would
  have found it when `dns` was written.

## 3. Inefficiency

- Three quiet windows cut the batch. In the second I had chained a mutant, a commit and six
  gates in one command, so that "let the running command end" meant two minutes more. One
  gate for each command would have ended in 30 s.
- I ran `check.py gate NAME --only release,lint` six times in a row, and twice. Lint is
  shared, and ran 12 times at about 20 s. `gate` takes several names separated by commas,
  as its `--help` says; I looked only before the last run.
- The harness asked twice for a report while a pause held. One line was enough.

## 4. Rework

- **The peer's model was wrong four times, the library never:** the `dhcp` server held an
  expired lease; the "away" event fired in the second run too; a `dhcp6` server socket threw
  while its address was tentative; and a forger in the `dns` test outlived its counter, which
  ASan alone saw.
- **A count of frames differs by compiler.** The loop that refuses the n-th frame expected
  5, then 2, then 1, because Clang elides awaited frames. In `dns` it refused none at all,
  and the bound caught that. Calling through a `volatile` member pointer keeps the first
  frame; `dhcp`, `dhcp6` and `mdns` have the lowered bound instead.
- **Mutants:** three survived or hung at first. `dhcp`'s stop during the address check, the
  sweep's own "at its moment" and `dhcp6`'s insisting server needed better tests. `mdns`'s
  new name without a wait renamed for ever: a mutant of a pace keeps a small pace.
- **A stale entry in another component's spec** (`hello-web`, on `dns`'s doubled wait)
  stopped the lint of all six gates. The worker brief says to grep the specs after an edit;
  I ran `--check-spec` on `dns`'s own.
- **A name:** `stop_sweep_test.cpp` had to become `simulation_stop_sweep_test.cpp`, which
  `tests.md` says and the release step checks.
- `dns_sweep_test.cpp` was written in a pause without a compiler, and had four errors, all
  from signatures that I had read and not looked at again.

## 5. The work product

- **I let a sweep allow what it should have refused.** Over a slow link `dhcp`'s sweep
  counts a lease that is left at the server and passes, and the README calls it a hazard. A
  sweep that allows a state says that the state is right. I took it for a design question,
  and the standing rule had answered it. The same for `dns` and RFC 9520.
- `stop_sweep.hpp` asks a world for four functions, and three of the five worlds are over
  100 lines. Most of that is the peer. A neighbour's cache and a lease server that keeps
  count are models that `sim` twins could use too. Not worth moving before a second user.
- The `dns` world checks buffers, sockets, connections and frames; the others check less of
  the host. None looks at `executor::armed_timers()`, which would show a timer left behind.
- Two reasons for a line left out are in my report and in no README (`mdns`'s off-link IPv6
  asker, `dhcp6`'s stranger).

## 6. Scripts and tools

- `check.py gate A,B,C`: used once, too late. It did the six components in 8 min 02 s.
- `tests linux-asan simulation` took 2 min 50 s of that, nearly all building the dependents
  of the header.
- Wanted: `mutate.py --check-spec --quotes FILE`, every spec's entries that quote a line
  changed in FILE since main. It would have named the `hello-web` entry at once. The whole
  check over 227 specs does it too, in a few seconds, if one remembers it.
- `readme_image.py measure --check` reports a drift without saying whether the branch made
  it. I compared by hand with the footprint's base: 48 bytes were mine, 4,512 were not.

## 7. Instructions

- The worker brief: "After editing a library header, run `mutate.py --check-spec` on every
  spec, not only your own". Right, and I missed it: it is one clause in the middle of a
  paragraph under "Commits and gates".
- The brief for this batch: "a design change is reported before it is built". I read a
  deviation from an RFC as a design change. One more sentence would do: a deviation on
  output is a defect, whatever its cure costs.
- The list's line 1, "a stop at each wait", does not say that the link needs latency.

## 8. Recommendations

- **Rule** (`protocols.md`, with the list): a sweep's network has a latency longer than its
  step, so that a stop comes between each message and its answer. A sweep allows no state
  that the README would call a hazard.
- **Rule** (`protocols.md`): before a protocol library is held to the list, look up which
  later RFCs update the ones it implements, and which speak of failures.
- **Rule** (`tests.md`, for refused frames): call the coroutine through a `volatile` member
  pointer, or Clang elides the frame that the test refuses. Assert that one was refused.
- **Code:** use that pointer in the frame cases of `dhcp`, `dhcp6` and `mdns`, whose bounds
  I lowered. The first two are in the next batch.
- **Agent** (`vtr-worker.md`): `check.py gate A,B,C` for a batch; one gate for each command
  where a quiet window may come.
- **Script:** `readme_image.py measure --check` names the part of a drift that the merge
  base has already.
- **Code:** the sweep compares `executor::armed_timers()` after a stop with the count before
  the run, for every world, so that a timer left behind is seen.

## 9. The next batch, `dns-failures`

2026-12-24, merged as 21701ca66 with a conflict in `PLAN.md` alone. `dns` remembers a
failure (RFC 9520, decision 0236); `dhcp` and `dhcp6` wait for an open question's answer
after a stop, and give the lease back.

**Three mutants survived their first run.** In each case the test passed for a reason other
than the line that the mutant changed, and I had chosen the oracle by its name.

- `dns`, failures push each other out before answers: the test's failures lived 1 s and its
  answers 300 s. The cache evicts what ends first, so a failure went anyway. With failures
  of 30 s and answers of 20 s the rule itself decides.
- `dhcp`, a stop does not begin the address check anew: the sweep allowed 7.1 s, which is
  enough for a whole second check. A bound that holds for every moment is too loose for one
  moment. The case that kills it stops 100 ms before the check's known end and expects the
  end within 250 ms.
- `dhcp`, a release is owed while the address is checked: a second condition, that an answer
  is open within 4 s of the REQUEST, was true as well at every moment that the test tried. My
  first new filter missed it too. It died once the link came back later than those 4 s.

The common cure is the one in `tests.md`, "Choosing the oracle", done before the run and
not after: for the mutant's line, write down the input for which it alone decides.

**What I would do otherwise.**

- Run `footprint.py diff` on `hello_minimal` after the first build of the changed `dhcp`. I
  ran it at the end, saw that a state of its own for the wait cost 464 bytes, and folded it
  into the check. That redid the frame budgets, the example's output and two mutations.
- Settle how long a stop may take as one derived time, before the tests that quote it.
- Run `check.py gate NAME --only release` as soon as a matrix is added. A second component's
  name in its `Scope:` line made `mdns`'s release step fail in the last gate.
- Search with a path. A `find /` went on in the background until I stopped it.

**Recommendations.**

- **Script:** `mutate.py --append-to` takes a list of entries from a scratch file and refuses
  those that do not apply. I computed about 25 entries in a scratch spec and then copied each
  by hand, since files change only through Edit.
- **Rule** (`tests.md`): a sweep's bound is the longest of all moments, so a defect that costs
  less than that needs a case at its own moment.
- **Rule** (`tools.md` or the brief): read the `symbols` line of `footprint.py`; the change of
  `.text` can hide growth behind a section's padding on qemu-aarch64.
