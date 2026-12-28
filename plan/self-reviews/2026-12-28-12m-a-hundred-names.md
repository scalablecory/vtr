# Self-review: a hundred names at once, and every printer found (12m)

- **Date:** 2026-12-28
- **Task:** nine items around names and searches: `dns::machine_resolver` over few ports
  and at a pace (decision 0281), a browser that reads NSEC, a search that says whom it
  left out, name servers of the simulated office that disagree; "Five of our loops say
  more than is so" in `plan/phase-12m-apis-from-examples.md`
- **Branch:** `worktree-agent-abdd6998889d28fde`, reported at 9e4b8dc49 and merged as
  7f62fa7cc on the lead's line; one repair came after that, in the commit before this one
- **The lead's notes:** two conflicts, `PLAN.md` and two numbers of the showcase; the
  raised limits of the fridge's search accepted; a fourth look, at the last change of rule
  in `shared_ports.hpp`, found one more fault.

## 1. Why each look found something in the hand-over

Three things change hands in this code, and they did not fare alike.

| what | from whom to whom | faults found |
|---|---|---|
| the turn to read a port | a lookup that ends, to the next on the port | none, in any look |
| the question for a name | a lookup that gives up, to one that waits | looks 1 and 2 |
| the port of a question | a port that grows old, to a young one | looks 2, 3 and 4, and one of my own between |

The turn to read is only a right: who gets it loses nothing and has nothing to take along.
The other two are state with a past: when it was sent, which attempt it is, how long
somebody has waited, and which packets are still on their way. I built both as "stop here,
begin again there". Beginning again throws the past away, and the past was the point.

- **The question had no object of its own.** Its port, ID and waits lay in the frame of
  the lookup that came first, so "the asker leaves" had to mean "the question ends". Look
  1 found a patient lookup that was overtaken for ever. My repair chose a better heir.
  Look 2 found that an heir with little time left never gets an answer either: 0 of 600. I
  had repaired who inherits, and the fault was that there was an estate to divide.
- **I wrote the fault down as a price.** 0281 said that what the lookup before had waited
  is lost to its heir. A sentence like that in a record is a finding; I read it as candor.
- **The port's change had a reason that was not the user's.** A question left its port so
  that the age at which a port takes questions had a neat bound. Look 3 counted what that
  cost: 5,228 answers of 6,000, while 4 of 12 ports stood unused. My first repair was too
  timid and gave the bound away in a long flood (4.65 s for 2.0 s), which only a surviving
  mutant made me measure. My second was too eager where there is one port: a question left
  it and came back to the same one with a new ID, and 15 of 120 names were found with a
  server of 5 s. I had tried the rule in floods only: with 4 and 12 ports and slow
  servers, and with fewer sockets than ports against a silent one, where no answer can be
  lost. The table of 0281 has a row for two ports, and its next paragraph is about fewer
  sockets than ports. A slow server met neither of them in any run of mine.
- **Each repair added a rule to the old shape** (an heir, then a youth, then a time to
  leave, then a flag for when that counts, then a younger port to go to, then a port that
  stays longer for whoever joins it late). Each rule was right for the case that had been
  reported. Even the last repair was wrong at first: "younger" is not defined among four
  ports opened in one instant. An older test caught that one.

**The simplest form from the start:**

1. A question is a coroutine of its own, and lookups only wait for it. That is what
   2987b7e65 made of it, and no look found a fault in the way it ends after that. The
   record of e42945c9a names it and turns it down: it "needs a question that belongs to no
   lookup". That was the solution, written down as the objection. It needs nobody in the
   background to stop it either: the last who waits ends it.
2. A question keeps its port until its end, line of the pace included. Then
   `closes_by`, `wanted_` and the moving do not exist, and no answer can be lost by a
   move. The price is known: with 12 ports, 1,500 silent names a second for 16 s, a port
   takes questions for 4.65 s and not 2.0; with 4 ports 9.6 s and not 3.3. That is a
   weaker bound against a guesser, in a flood only. I think it is the better bargain, and
   0281 does not name it among its alternatives. The fourth look's fault cannot exist
   there. I repaired it as the lead asked, since a round was waiting; if a fifth fault is
   found in the moving, take it out rather than repair it.

The rule behind both: **what outlives a caller gets its own object before the first line,
and whoever hands over a wait hands over the wait itself, never permission to start
again.**

## 2. What would have replaced two of the three readers

Two tests, both with the plain resolver as judge, which gives every lookup a port and a
question of its own. It was there from the first day.

- **A twin with one question changed at a time.** The same arrivals, limits, servers and
  lost packets, once through the shared resolver and once through the plain one; no more
  may fail than there, within a small margin. My first comparison
  (`dns_shared_ports_test`) did this and left out what sharing is for: names that several
  want. With them it shows look 1's overtaken lookup and look 2's chain. With servers of 7
  and 9 s it shows the answers lost in look 3, and with one or two ports those of look 4:
  a table of ports, sockets and the server's time, with one name a second, takes a second.
- **A ledger over minutes.** For each port: when it opened, whose questions it saw, how
  old it was when it took one; and the sockets held at each moment. Under silent servers,
  with 16 and 4 sockets, this shows look 1's ages and its 16 of 16 sockets, and with a
  flood look 2's 10.7 s. `crowd.hpp` keeps such a ledger now. It came after look 1.

What went wrong with the model that I did write after look 1 (`dns_crowd_model_test`) is
more instructive than that it came late. It has names that many want, cancels and 16
sockets, and still missed look 2's chain. A comment in it says why: every server answers
"under the first wait of 2 s, or the question would be asked again, which other tests
have". It has no lost packet and no server slower than the first wait, so in the whole
model no question that has an answer was ever repeated. And its rule allowed a timeout to
any lookup whose own limit was short, without comparing how many of them there were. **I
had excluded the case that made the judge difficult, and that was the case.** A model's
exclusions belong at its top as a list, with the test that covers each instead; "other
tests have" named none, and none had it for a name that several want.

One finding neither test would have shown: that `net::stack` sends inside the call, which
the scripted sockets hide. A reader earns that one, or a rule that each new path runs once
over the real stack. So one look at the end, not three.

## 3. Where I would have cut the batch

By the commits the work ran from 09:11 to 13:24, a bit over four hours, not a day. The
number of rounds is the fair complaint: four looks at the names and two at NSEC, and a
change of rule of my own that I shipped without a look and that needed the fourth.

- **Batch A: item 1 alone**, with 5 and 7, which serve it (the time limit's sentence, the
  servers that disagree). Nothing else touches `dns`.
- **Batch B: items 2, 3, 4 and 8**, all in `mdns` and `neighbors`, with a reader for NSEC.
- **Items 6 and 9 in neither.** One needs a search of public pages, the other a sweep over
  old tests. Both went back undone, as the brief allowed.

The cut costs a second gate (15 minutes) and saves what the mixture cost: the two readers'
findings arrived in turns, each time while I was inside the other piece; edits for NSEC
were once refused half way by an incoming message; the mutants of both waited for the
slower one; and `fridge_home_uefi` went over its limit through NSEC and item 8, which I
saw only at the end, below 16 KB of growth from the names.

Within A the cut is "sockets and pace first, one question for one name second". They are
two designs with a merge between them, and I built them in one morning as one.

## Process and inefficiency

- **Every fault of the end was cheap to find at the start.**
  - `dns_linux_test` holds the resolver's size. I added a flag and ran `dns`' own tests;
    the mutation pass found the 8 bytes, since the baseline did not build. The users'
    tests (`check.py list --users dns`) belong after each change of a member.
  - `web_client_cost_runs` prints blocks of the pool. The question's own frame changed
    them at 10:52, and the first closing gate said so at 12:48.
  - windows-clang had not run `dns_crowd_test` at all: a clock that counts milliseconds
    made "0 < 0 * 6" of a timing test. And its tidy refused a move of `exception_ptr`.
  - `fridge_home_footprint` had been over its limit since the NSEC commit at the earliest;
    I measured `fridge_home_uefi` in between, and looked at the total, not at the test.
- **Two closing gates of 15 minutes** for these: the first failed in lint and sizes. Its
  own advice, `--only lint,release,sizes` first, takes a few minutes and would have
  found both.
- **Six of 43 mutants lived** on the first run. Two of them were not weak tests but the
  sign of the wrong rule for leaving a port. Looking for an input that needs the line,
  before writing a test for it, is what found the 4.65 s.
- **One mutant of mine lived because it was in the wrong function** (`take_leave`, while a
  cancel goes through `leaves_last`). I had not traced the path first, as `tests.md` asks.

## The work product

- `shared_ports.hpp` has over 430 lines, and the moving of questions is the part of it
  that is hard to say in a sentence.
- `neighbors` has a copy of two small functions of `mdns`, 1,034 bytes in an image, since
  item 8 made them private. The item was wrong as given: they had a second user. I should
  have said so before I copied them, not filed it afterwards.
- 2.3 KB are linked for a burst of more than 64 names that most images never make.
- What I would keep: a pace as a bucket, a report of ICMP that ends no question, and
  `dns::resolver` alone, whose machine code did not change.

## Scripts and tools

- **`check.py test --users`** ran for nobody in this batch, me included, though it exists.
  `precheck` could name the users' size tests (`static_assert(sizeof`, `*_cost_runs`) when
  a data member changes.
- **A comparison of variants of one header** over a program, side by side: I kept four
  folders with a changed copy each and ran `probe.py --at` for all four at once; three of
  the runs ended in an error, since they shared one object file in `build/probe/`, which
  `probe.py` neither refuses nor says. Wanted: `probe.py FILE --variants DIR...`, a column
  each, or a folder for each run.
- **`mutate.py`** said "baseline fails" for the size assertion and exits 1. Right, but its
  last line reads "42 of 43 killed, 1 expected survivor", which hides the spec that did
  not run one line above.

## Instructions

- `vtr-worker.md`, "Limits that always hold": "The component's whole set on linux-gcc runs
  after the first commit that changes what a library does". It has no users in it. Add:
  and the size and cost tests of its users, by name.
- `vtr-worker.md`: "A new core whose answer a slow and plain way can give too ... has that
  way as its first commit". I did that, and it did not help, because the inputs left out
  the feature. Add: the inputs include what the new core is for, and each thing that the
  model leaves out is on a list at its top.
- The brief's safety line and the gate disagree: a gate of `net-windows` runs its links
  tests, which multicast on the real network. I left it out by hand. A brief should not
  have to know that. (The lead: `net_windows_links_test` has its sockets on the loopback
  interface, and nothing leaves it, as its first lines say. The gate may run it.)

## Recommendations

1. **rule** (`code.md`): what may outlive its caller gets an object of its own; a wait is
   handed over whole or not at all.
2. **rule** (`tests.md`): a model lists at its top what it leaves out, each with the name
   of the test that has it. A model of repeated questions repeats some.
3. **rule** (`plan.md` or the reader's brief): a sentence in a record that says what
   somebody loses is a finding until a number beside it says how often.
4. **code:** decide whether a question should move between ports at all; the simple form
   and its price are in section 1.
5. **code:** one pair of block functions in `allocators`, and the fridge's limits down.
6. **script:** `precheck` names the users' size and cost tests when a data member changes;
   `probe.py` keeps parallel runs apart.
7. **script:** a label for tests that send to the real network, which a gate leaves out
   unless it is asked for.
8. **prompt:** one risky design in a batch, and nothing beside it that has a reader of its
   own.
