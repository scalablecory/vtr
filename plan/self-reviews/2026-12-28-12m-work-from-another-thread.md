# Self-review: work from another thread, `sync::mailbox` and `sync::workers`

- **Date:** 2026-12-28, 12:10 to 15:48 by the clock. **Plan items:** 12m's `sync`,
  `pools`, `parse` and `buffer`; decision 0283.
- **Branch:** `worktree-agent-a1fe7aad69c63daaa`, reported at 6a96c2c47, merged as
  312297878 on the lead's line, not yet on origin/main.
- **The lead's notes:** conflicts only in `PLAN.md` and the decisions' index. 0283 became
  `auto-accepted`; the claim names `doorbell_for` in `uring` and the review file for the
  Linux lead. The lead builds net-linux on linux-asan, which my gate left out.

## The lead's three questions

**1. Which of the 17 findings could I have found?** Eleven, by my count: eight with a
table, three with a model, a test or an argument. Five needed another head, and one is a
collection of both kinds. D is the design's reader (ten findings), C the code's (seven).

| Finding | What would have found it |
|---|---|
| D1 a stop does not reach a job that waits in `send` | table: who can still wait, and what ends each. `code.md` asks for it before the code; mine had the stop of a job and the wait of a `send` in two rows and never crossed them |
| D2 failures of two threads vanish | table: each row again with two at once |
| D4 standing still without a word | table: each way to stand still, and who says so |
| D6 `make_sender` called inside the thread | the ten wrong ways to write each call; I had eleven rows for all calls together, not ten for each |
| C1 an array's address is copied | table: what `decay` does to each kind of argument. I refused `char*` and views, and stopped there |
| C3 a plain `run` whose job waits in `send` hangs silently | the table of D4, asked again of the new code |
| C6 an own `std::expected` is true on failure | the other values of D8's `io::result` |
| C7 `auto&` with a box: a message that hides the cause | writing the call wrongly and reading what the compiler says |
| D5 the machine can lose a wakeup | a model of the doorbell. I had one of the box, and took the machine under it for granted |
| D7 a later thread that cannot be made | a test: the promise was in my own table and nothing tried it |
| C5 the program's `ring()` needs an `exchange` | the argument of D5, for the other half of the same pair. No test of ours can show it |
| D3 a time limit does not limit | another head. My draft described the behaviour correctly and called it right; the reader asked what the user believes afterwards |
| D9 names | another head: the author cannot meet a name for the first time |
| D10 fork, signals, `exit()` | another head, once. It is a list now (below) |
| C2 a program that a job starts ignores Ctrl-C | another head. It came from the repair of D8, which I had not questioned |
| C4 a sender that stays in the task | another head: it is written correctly and compiles |
| D8 the smaller ones | mixed: ThreadSanitizer finds the unlocked read; the lease destroyed on another thread is a cell of an ownership table |

- **C3, C5 and C6 are the second half of a finding that I had repaired.** That is the
  cheapest lesson here: my agent file says "a finding is repaired as a class", and I
  repaired three as cases. Before the second reading I should have written, for each of
  the ten, the other places where the same sentence is true.
- **C3 I had told the reader myself,** as "by design". A hang that the author can name
  and the program cannot is a finding, whoever is right about the design.
- **The intent check found four things that are none of the 17,** since it compared the
  work with the request: two executors not tried, a `send` from another loop's task, the
  open sentence in 12m, the sensor that hangs at exit missing beside its example. No table
  about the code gives those. The brief beside the draft, sentence by sentence, would.

**2. What led away from `exec::program`?** I take the idea that it replaced to be
`exec::run(show)` hiding the machine altogether (your finding 9); the machine itself,
`wakeable_machine`, was mine.

- The brief said "an executor over `uring` or `iocp`, whose doorbells must be joined to
  it". I read executor, machine and doorbell as three things that the program holds and
  joins, and my draft put two of them into the first signature:
  `show(exec::executor& ex, exec::wakeable_machine& machine)`. It cited decision 0252's
  sketch too, which passes the machine and the box to `run`.
- The brief also described the user as "no expert in threads". I used that to judge the
  calls of the box, and not the line above them. The first line of a program is part of
  the interface.
- Hiding the machine altogether could not be built: a box needs the loop and something to
  ring, and without a parameter it finds them only through a global or through a field in
  every executor. One object with both is what was left. The network of `net::run` had
  that shape already, so there was an example in the tree that I had not looked at as one.
- For a brief: "show me the first ten lines that this user writes, with every name in
  them explained" would have met it before the reader did.

**3. Where did the closing gate's time go?** By the logs it was one hour and a half, not
three: the merge was committed at 14:16 and the report sent at 15:48. The whole batch took
3 h 38 min.

| From | Minutes | What |
|---|---|---|
| 14:16 | 4 | five questions for the price, one after another |
| 14:20 | 51 | building; tidy, the careless step and the Windows tests ran in its last minutes |
| 15:11 | 4 | the tests of linux-asan, linux-clang and linux-gcc |
| 15:15 | 7 | the lost output of three examples: repaired, sync's steps again |
| 15:22 | 19 | a gate that refused itself by its price, then deps, standalone, users, sizes and the probes in two parts |
| 15:41 | 7 | images, the showcase's size, the plan, the report |

- **Waiting for the machine:** the first build ran 19 min 50 s and used 29 minutes of
  processor time. Ninja's log has about 4,300 seconds of steps in that time, so its jobs
  were nearly always busy, and each step had the processor for about 40 % of its life. The
  other 60 % went to the scheduler (`nice`, load 17 to 22) or to the disk; I cannot tell
  which. With the machine to itself that build is perhaps half as long.
- **Waiting for my own mistakes,** about 20 minutes. Three builds ended at the time limit
  that I gave them; ninja keeps what is done, but each restart waited for me. Windows ran
  with one job and stopped 31 s before its end. linux-asan spent up to 19 minutes with
  net-linux in it, which I then left out.
- **Building what I did not need, the largest part.** Of the 4,066 seconds of steps on
  linux-asan, `net-config`, `netstack`, `http`, `dhcp6` and `neighbors` took 2,006;
  net-linux, network-testing and simulation, which I had changed, 385. linux-clang looks
  the same, with `web-server` first. I had changed one line in each of the network
  components. Which target asks for those tests I did not find out.

## Process

- **The order was right:** the draft in eleven minutes, items 2 to 5 while it was read,
  the build in 37 minutes from the amended record to the first green commit. The reader's
  programs as first tests, red before green, gave the build its order.
- **The record was amended before the code,** which cost 20 minutes and saved the second
  design: the box was built once.
- **I would do differently:** write the table of ends and the one of silences with the
  draft; run `check.py gate sync --only early,lint` after the first commit. The careless
  step is in it, and the lost output of the examples was found 100 minutes later.
- **The examples came after the code's reader.** The guide's programs showed the Windows
  time-out (a message kept in a pipe's buffer) and the full disk. With them written first,
  the reader would have had them too.

## Inefficiency

- The refused gate, and `precheck` with spaces between the names in place of commas:
  neither did any work.
- `deps` ran twice in the closing steps (150 s and 138 s) on the same files, since the two
  parts were two calls with `--only deps` in each. I asked for that myself.
- Five calls of `--price` for one plan. The first answer had named the parts already.

## Rework

- The line about a full box was written twice: the first form stayed set after a success
  (c7894d5cc). Cause: no test for "full, then taken, then full again" before the commit.
- Two bools made the shared block 64 bytes larger and `run` 8. They moved into padding.
  I should have looked at the layout before adding a member.
- Blocking all signals in our threads was put in on the first reading's advice and taken
  out on the second's. I implemented it without asking who inherits the mask.

## The work product

- `run`, `run(stop, ...)` and `run_with_copies` are three forms whose difference has to be
  read in a table. It is honest, but `run_with_copies` is the one that most programs with
  a limit want, and it has the longest name. Worth a look when the first application uses
  it; not now.
- `src/threads.cpp` (392 lines) holds threads, the lines on standard error and the jobs
  that are left behind. The lines could be a file of their own when a fourth comes.
- The weakest proof is `workers`' own hand-over: a mutex and a condition variable that
  only ThreadSanitizer and real threads look at, and the model of the box stops at TSO.
- A correction to my report: I kept `CMAKE_BUILD_PARALLEL_LEVEL` at 4 or less, but the
  lint step used 43 minutes of processor time in 6 min 41 s, so between six and seven
  processors. The limit of 4 jobs did not hold there, both times that it ran.

## Scripts and tools

- **`check.py warm NAMES` in the order of use, with a time limit of its own:** it ends
  after a finished component, says what is left with a price, and names the components
  outside NAMES that it builds, with their share. It would have shown the 2,006 seconds
  before they were spent.
- **The lint step should obey `CMAKE_BUILD_PARALLEL_LEVEL`,** or say that it does not.
- **Ninja's log, read by component and by five minutes:** I wrote that twice for question
  3 (20 lines). `tools/ci/cost.py` prices a tier; this would say afterwards where the time
  of a build went.
- `check.py gate --price` could take the presets' state and print the parts once with the
  time of each, so that one call is enough.

## Instructions

- The brief allowed "at most 4 jobs" and the closing gate names nine components, four of
  which had a tiny addition. "That component's tests run" was read by me as a full gate of
  each. A line such as "the component itself on two compilers, not its users" would have
  saved most of the building, if it is what was meant.
- The agent file's "a finding is repaired as a class" stands in the middle of a long
  paragraph about readers. Three of the seven later findings came from passing over it.

## Recommendations

1. **Agent file:** after a reader's findings, and before the next reading, one line for
   each: the other places where the same sentence is true, looked at or not.
2. **Rule (`code.md`):** beside the table of ends, one of silences: each way in which the
   program can stand still, how long, and what says so.
3. **Rule:** what a library changes for the whole process (a signal mask, a handler, the
   standard streams, `exit()`, `fork()`) gets the question who inherits it.
4. **Brief:** for an interface, ask for the first ten lines of the user's program, with
   each name in them explained, before the table of calls.
5. **Brief:** say what "its tests run" means for a component with a tiny addition.
6. **Script:** `warm` with its own limit and its list of what it builds for others.
7. **Script:** the lint step under the limit of jobs.
