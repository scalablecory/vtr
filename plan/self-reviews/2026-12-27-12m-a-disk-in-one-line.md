# Self-review: a disk in one line

- **Date:** 2026-12-27. **Plan item:** 12m, `block` and `partition`, and the two small
  faults under `drive`. Decision 0272.
- **Branch:** `worktree-agent-ad2eefce1baafef20`, reported at ae278100a.
- **The lead's notes:** merged without conflicts; `make_table.hpp` and `disk.hpp` read
  whole, nothing to change; 0272 auto-accepted. The round over all platforms was running
  when this was written. Taken again at the lead's wish: `block::write` against a lease,
  1838 and 1058 instructions for 4 KiB, 13358 and 6818 for 64 KiB. The README's numbers
  are within 0.2 % of that and stay.

## Process

The order was right in one thing: the two target programs came first, and the calls that
users write have hardly changed since. It was wrong in another: `make_table()` was
written, tested at every cut, documented and committed before anybody had asked what a
drive does with a sector that a cut has torn. The answer changed the order of the writes
twice, and with it the tests, the texts, the record and the mutation entries.

**What three readings by one reader found that my tests of every cut had not.** My first
sweep cut at each write, with lost, reordered and torn writes, and cut a second time in
the call that goes on. All passed. The reader then showed:

1. A drive that cannot read a torn sector: 44 of 180 cuts ended the device's life.
2. The same on a disk whose format had begun before: 13 of 1640.
3. A stranger's table replaced after two failed reads.
4. Sentences that promised more than the code does, the last four in the third reading.

The sweep was complete over the cuts and narrow in everything else. It had one model of
the medium (what is torn can be read), four kinds of new disks and no stranger's, and no
read that fails. So "every cut" was true and said little. The test that would have found 1
to 3 is a table with three sides: each state in which a disk can be found (blank, each
step of ours, each of the marks of others, our own old table under a newer system), each
fault (cut, torn and unreadable, one failed read, a block bad for good), and each call.
The check is one for all cells: a stranger's bytes are as before, or the same call
finishes. That is what `partition_disk_fuzz` does now. It came last, and it should have
been the second file, before the first guide.

The third reading was worth its 6 minutes, though it found no fault in the code: all four
of its corrections were in sentences with "never" or "both".

## Inefficiency

- **80 minutes in a commit that nobody looked at.** The merge commit runs the tool tests,
  2 to 3 minutes by the agent file. I ended my turn with "I continue when it reports", and
  the notice came after 85 minutes. The test looped over a link that my reader had left in
  `build/scratch`. The rule against polling is right for a job whose end is sure. I should
  have looked once, after twice the expected time. The lead found it, not I.
- **A gate over eight cold components.** Its price said "likely 10 min 58 s", and in the
  same line "39 of 41 steps run here for the first time, which has taken up to 4 times as
  long". I read the first number. It had 29 minutes when the lead ended it, at step 13.
  Six of the eight had only changed examples: lint, release and those examples on
  linux-asan took 4 minutes.
- **Four commands that were wrong in how they ran, not in what:** a gate piped into
  `head -30`, which starts it for real and would have cut it off; the next gate started
  with `&`, so that no notice came; `tools/wait.py --cap 0`, which gave up after 540 s;
  and `--only 0-200` on a spec of 78 entries, which refuses instead of taking what is
  there.
- **The crash** (a full disk, about 12:15) cost one commit, the lead's time to find that
  its objects were empty, and a second run of the tests that belong to it. The content was
  in the working tree by luck: a commit that had been followed by other work would have
  been gone. As far as I know git writes loose objects without waiting for the disk, so
  the newest commits go first in a crash. A copy that leaves the machine, or that setting,
  would have cost less. My own `build` held 5.5 GB at the end, with bases, probes and
  scratch copies of the tree that no step needed any more.

## Rework

| What | Cause |
|---|---|
| The order of the writes in `make_table()`, twice | The model of the medium was milder than a drive |
| `fail_reads(first, count)` taken for "count times", in the fuzz check and in the guide | I read the name and not its comment; the "crash" that the fuzzer found was my check's |
| `at_every_cut()` waited for ever, ignored what did not finish, and took a `void` look | The same reader; I had tested programs that behave |
| 11 of 43 new mutants survived | Entries written in one go at the end. Three named a real gap: no disk that does not answer, no locked card that takes writes, no copy that changes between two reads |
| `mft == 0` in `whole_volume.hpp` is a second guard since my first commit | The old entries of a changed function ran only at the close |
| `fat_size_table` red | Main's constants column was stale; `memory_device` moved the code by 368 bytes |

## The work product

- **`make_table.hpp` has 534 lines,** and its head is the list of what permits a write.
  That list was the best thing for the reader. The states could be a type that a function
  returns, with one test for each value, in place of `judge()`'s sentences.
- **`erase_whole_disk()` is `make_table()` with a flag,** so a program with only the first
  has the code that looks for a stranger's data. `drive` had that same fault, and its
  repair brought 34 KB. Here a device calls both, so I left it. Worth doing when a program
  calls only one.
- **`simulated_disk` lets a single block be written into a sector that cannot be read.** A
  real drive may refuse. This is an open item, and the one place where I know that the
  model is still milder than the thing.
- **`partition_disk_fuzz` tries 82 inputs a second.** A smaller disk would help.

## Scripts and tools

- **`commit_checks.py`: a limit for each test file.** `test_gate_progress.py` "ran no test
  after 5044 s". A file that says nothing for 5 minutes should be ended and named. It
  would have saved 80 minutes.
- **The gate's price: the upper end when most steps have no time of their own.** "Likely
  11 min" with 39 of 41 steps guessed is not a likely number. It should print 11 to 44,
  and refuse by the upper one.
- **The gate for a component of which only examples changed:** lint, release and those
  examples on linux-asan, which the lead spelled out by hand.
- **`mutate.py --only A-B`:** take what is there and say so.

## Instructions

- "No watch loops, polling" and "act on its completion notice" (the agent file) leave out
  a job that never ends. A sentence is missing: at twice the expected time, look once.
- "The gate's presets are built side by side before it": I skipped it after the last
  merge, and the gate then built each preset by itself.
- "Ask the lead for a fresh reader when the first tests are green" worked. It should say
  what to hand over besides the list of permissions: the faults that the test's model
  forgives.

## Recommendations

1. **Rule (tests.md):** a test "at every cut" or "at every step" names its model of the
   medium and what that forgives, and has the table of states, faults and calls.
2. **Agent:** look once at a job that has taken twice its expected time.
3. **Script (`tools/ci/unit_tests.py`):** a limit of time for each test file.
4. **Script (`tools/gate_price.py`):** the upper estimate decides when most steps are
   guessed.
5. **Script (`tools/gate.py`):** a shorter gate where only examples and guides changed.
6. **Setting, the lead's to decide:** let git wait for the disk when it writes objects.
7. **Code:** `torn_blocks_fail` that also refuses a part of a bad sector, then the healing
   of the first sector as a whole.
