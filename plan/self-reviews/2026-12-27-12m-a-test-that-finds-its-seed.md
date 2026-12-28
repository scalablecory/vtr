# Self-review: a test that finds its seed

- **Date:** 2026-12-27. **Plan item:** phase 12m, `simulation` (decision 0275).
- **Branch:** `worktree-agent-a0167d2f6e83ad297`, reported at 09d7ba560, about two hours
  after the design's commit (16:34 to 18:46).
- **The lead's notes:** merged without a conflict. The lead read the headers,
  `search.cpp`, the harness's changes and the guide's first half: nothing to change. It
  repaired `mdns_test`'s seed, which was an address, in the merge. The round after the
  merge had not run when this was written.

## The lead's two questions

### Which of the 16 first findings would a table have found?

Eleven, with one table of 11 rows and 6 columns, and three more with a second one of
another kind. Two needed something else. This is said afterwards, with the findings in my
hand; that I would have filled in each cell is a hope.

**The first table: what a test can ask for, against how it can go unanswered.** The rows
are the public calls: `search`, `run`, `try_run`, `start`, `must`, `always`, `when` and
`after`, `watch`, a `CHECK`, `VTR_SEED`, and "something of the test's that a run uses".

| Column | Findings |
|---|---|
| it is never reached, or nobody takes it | 1 (an evening that is a coroutine), 14 (`VTR_SEED` without a case) |
| the value makes no sense | 4 (`VTR_SEED=abc`), 5 (0 seeds) |
| the test turns the loop itself, or asks late | 2 (`always`, `when`), 11 (`watch` after the SYN) |
| the last step, and what still waits after it | 3 (`always`), 7 (`try_run`) |
| it outlives the run | 8 (a pool outside), 13 (a static) |
| it is called from another process or thread | 16 (a `CHECK` in a child) |

The same table finds three of the second look's seven: `must` never reached (1), `try_run`
with a task that waits for `closing()` (2), and `always` in a loop of the test's own with
the clock standing still (6). The last two are cells in which I had already repaired
something. I had repaired the case that the reader showed, not the cell.

**The second table: each sentence that the story can print, against what else could be so
when it is printed.** "Arrives at", "no other card", "AGAIN", "all of them were the same",
"window 0". It finds 9, 10 and 12, and the second look's 3 and 7. For 9 and 10 the rows
must come from the devices: each line in `devices.cpp` that drops, refuses or keeps a
message needs its sentence. I wrote the sentences from what a good run does.

**Not found by either:** 6 (`when()` makes a source ready that is only looked at, which
needs the executor's rule for "stuck"), and 15 (ASan's handler of `SIGABRT` takes three
arguments).

The heading that I lacked is that of the whole first table: **silence**. The tool's worst
answer is "no rule broken" about something it did not do. The lead said so after the first
look; it was known to me from the design's first page, as a danger of the old loops and
not of my own search.

### Which of our 117 seed loops should move first?

My table in the plan ranked them by reading, and put `netstack` first. The question asks
for bugs, so I measured: 19 loops over a lossy network, in a scratch copy, with 300 seeds
in place of their 2 to 16 (60 for three of `net-config`). **Five break, 14 hold.** The
order by that, now in the plan with each failure:

1. **`net-config`, "a cable that loses every tenth frame costs time and nothing else"**:
   22 of 300 end with an exception, the first at seed 6. The test stops at 5. This is what
   a person would see: a machine that finds no name server, or no address. I would start
   here.
2. **`http3_streams_test`'s lossy answers**: 3 of 300 are late, and in one of them (95) a
   connection dies of its idle timeout although every answer was acknowledged. I do not
   know why. If one of the five hides a fault of a library, I expect it here.
3. **`tcp_test_pacing`**: 9 of 300 panic in the test's own harness when the SYN is lost.
   So no paced transfer of ours has ever begun with a lost SYN.
4. **`quic`'s two lossy links**: 1 of 300 does not shake hands in 10 s. Four lost packets
   in a row would explain it; I did not check.

`netstack` falls behind these: the fault that its patch catches is caught by at least
seven of `tcp`'s own cases. The applications' twins (`https`, the proxy, `sntp`,
multicore) held for 300 seeds each, so they can stay as they are.

Two lessons. **The number of seeds was the fault, not the loop.** Someone chose 5 or 6
once, perhaps the largest that passed; 300 take a second or two for most. And I should
have run this for the design: it is the best argument for the item, and the guide could
have shown a real one.

## Process

- **The prototype and the design first** was right: the thread that sleeps for good, the
  one broken run and "no threads" were settled there and did not change.
- **Reader before mutants** was kept for the library, and it paid: 23 findings, most of
  them in lines that the mutants would have shown as well tested. It was not kept for
  `usb_pull_out_test`, the guide's examples and the second look's repairs. I said so in
  the report instead of asking.
- **The trace comparison came last** and could have been the first job after the library's
  first commit, beside everything else. If a draw had changed, two conversions and the
  guide's numbers would have been made again.
- The conversions (`sd`, `usb`) found real gaps of the API (`run_first`, two names on the
  bench). They belong before the reader's first look, not after.

## Inefficiency

- A context summary each half hour or so. `build/brief.md` with a state line after each
  step made each restart cheap; the older lead messages in it were read four times.
- `gate simulation,testing` ended at once: `testing` is no component for the gate.
- My measurement of the seed loops took three tries. The script stopped at a loop without
  braces and the chain went on, so 3 of 19 were raised and 16 tests "passed"; a count of
  seeds per loop, which I printed, showed it. Then a build failed, and 600 processes ran
  the old programs for four minutes before I looked.

## Rework

| What | Cause |
|---|---|
| 16 findings, then 7 | no table, as above |
| `fixed_traces.hpp`'s capturing coroutine lambdas | CLAUDE.md forbids them. clang-tidy first ran in the closing gate, 80 minutes after they were written. The chip-on-a-wire review had the same an hour earlier, and its cure (tidy in `precheck`) is filed |
| `usb_pull_out_test`'s names of one letter | `source_lint.py` not run at the file's first build, as the rule asks |
| 65 decision records rewritten and committed, amended out | `decisions.py governs --write` without a number rewrites all; its help says so, and I had not read it |
| the search's mutants, run twice | proven, then the merge and an edit of a test header made them unproven |
| "`tcp` has a hole", told to the lead and taken back | I took an equivalent mutant for a missing test before I had asked `tcp`'s own cases |

## The work product

- `search.cpp` holds three things: the search, the thread that sleeps, and the signal. The
  second and third would be better in files of their own. Not worth a change now.
- `trial` and `test_bench` have some twenty calls between them. `start()`, `run_first()`
  and `try_run()` are for the few; the guide leaves them to its last part, and I would not
  add another before somebody asks.
- A `CHECK` that holds is not counted, so a test of `CHECK`s alone must say a `must()`. It
  is the one place where a correct test is refused. It is told by name, but a counter in
  the harness, on only while a search runs, may be cheap enough: it was priced by reading
  (60,000 sites), not measured.

## Scripts and tools

Filed as N-new: `traces.py` (the comparison of 115,875 worlds), `more_seeds.py` (a loop
with more seeds) and what the gate says of `testing`.

## Instructions

- "clang-tidy" waits for the gate by the agent file's own order
  ("`check.py precheck NAME`, which runs no clang-tidy"), and names
  `gate NAME --only standalone,lint,release` after the first code commit. I ran that for
  the library's files, not again when the tests grew.
- "The gate without `--only` stops while a mutation entry has no proving verdict" and
  "never `git commit` between the mutants and the gate" together mean that a repair of a
  test's header after a failed gate asks for a run of 46 entries again. The gate did not
  insist, and I do not know why.

## Recommendations

- **agent:** for a tool that judges (a test helper, a check, a gate) the table before the
  code is each thing that it can be asked against each way in which it could stay silent.
  What it prints gets the second table: each sentence, and what else could be so.
- **agent:** a finding is repaired as its cell of the table, not as its case.
- **rule (`tests.md`):** a loop over seeds is run once with 300 before its number is
  chosen, and the comment says what broke. A title with "every" or "nothing else" says how
  many seeds it stands for.
- **prompt:** a brief for a shared tool asks for one real fault that the tool finds in the
  tree, before its guide is written.
- **code:** the five loops, in the order above.
- **script:** the N-new item.
