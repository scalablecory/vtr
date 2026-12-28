# Self-review: a vault with a passphrase, and the passwords of a server's users

- **Date:** 2026-12-28. **Plan items:** phase 12m, the open sub-items of "a secret that a
  program keeps"; decisions 0279 and 0282.
- **Branch:** `worktree-agent-a62d7cb893cf9358c`, reported at 1a03f8e3d, merged on the PC
  lead's line in 7424c32fa.
- **The lead's notes:** no conflicts but `PLAN.md` and the index of decisions, both
  regenerated. The claim names 0282, `passwords` and the hidden lock file on Windows. The
  vault test's raised limit and the open items are accepted.

## The lead's three questions

### 1. What would have found the reader's worst findings on the first day?

| Finding | What I had tested | What was missing |
|---|---|---|
| Whoever signs up as ada is ada | one sign-up, then logins | a second person who wants the first one's name |
| A yes for a password that was changed meanwhile, found only at the second look | the write after the await | the answer after the same await |
| `first_answer(check, gone)` lets a wrong password in | `if (answer)`, and `io::within` | each other thing in the tree that asks a result whether it is there |
| `std::optional<login_answer> a = ...; if (a)` | the same | the same: a box around the answer |
| A new vault over one that came back | two windows at once | a file that changes while the program waits for a person |

The cryptography had the reference program's lines, a fuzz target and a model to compare
with. The guide's programs had one test each, and it compared their output on a good day.
I treated them as documents. They are the code that people copy, and the only place where
the rule "whose line is it" exists at all.

Two checks would have found all five. Neither needs a reader.

- **A table of awaits for each guide program.** One row for each `co_await`, and for each
  wait for a person. The columns: what was read before it and is used after it (to write,
  **and to answer**), who else can change that meanwhile, and what happens then. `join`,
  `opens_for` and `add` have five such rows together. The first repair shows why "to
  answer" is a column of its own: I looked again before the write, because the finding
  spoke of a write, and left the answer three lines below it.
- **The answer put through all that takes an answer.** When a type means yes or no, list
  what in the tree and in the standard library turns a result into a `bool`:
  `when_any`, `first_answer`, `io::within`, `io::is_answer`, `std::optional`,
  `std::expected`, a `task<bool>`. Compile each with a WRONG password and run what
  compiles. It is one scratch file. Three of the spellings said yes.

The test that then proves such a rule is cheap. `passwords_club_test` includes the guide's
program and lets the member change, leave or be replaced **at each turn** of a login. It
is some 130 lines, and runs in half a second. Written first, it fails on both versions of
`opens_for` that I had committed.

The seven questions of the agent file did not find these. Question 1 asks how a call is
written wrongly, and I answered it for the arguments. Question 2 asks what differs at the
next start. No question asks **what may change while the call waits**, or **what the
caller does with the answer**.

### 2. What did the step `users` cost, and who reads what it did not run?

It cost 228 s over four gates: 89.8, 67.5, 25.8 and 44.9 s, of some 36 minutes of gates.
For `crypto` it compiled 163 sources. **It found nothing.** That was to be expected: the
batch took no public name away. It does show that the deleted conversions of the answer
harm nobody.

**The list of what it did not run was read by me too late, and it held the answer.** The
first gate printed, as the last of its seven lines:

    [note] users: not run, the tests of other libraries that use net-windows:
    tools/check.py test --dependents net-windows -p windows-clang

These are 23 tests, priced at 16 s to run, and `web_server_system_test` is the last of
them: the one that failed over the lock file. I read the lines as something to copy into
the report. From `crypto`'s seven I picked the four `iocp_*` programs, since they were
named, and passed over this one, which names no test. The fault came out an hour later
through another note ("not passed on windows-clang at this code: web-server"). I ran the
command while writing this: 23 of 23 pass at 1a03f8e3d.

So nobody reads the list as it is, for two reasons. "And 85 more" of kvm-x86_64 stands
beside a command of 16 s with the same weight. And nothing says which line can fail: the
images were the same to the byte, so their 105 boots could tell nothing, while a driver
whose behaviour had changed had 23 tests that could. The step should **run** what is cheap
(a list priced under 30 s) and print the rest shortest first with its price. A list of
images that the footprint diff finds unchanged could be left out by name.

### 3. What cheap early check names each of the two late faults?

- **The vault's time in the unoptimized build.** `check.py gate crypto --only standalone`
  after the commit that made the driver longer: 1 to 2 minutes. I had left the step out
  after be490a7e8, and called only `lint,release,careless`, although the brief asked for
  it after the first code commit. The step `early` has it now. Cheaper still is a sum when
  the driver is written: starts that open the vault, times what one takes at `-O0`. One
  start took 3.7 s there and 0.64 s on linux-clang. `check.py test` could print this for
  an example whose time on linux-gcc is over 10 s: "a build without optimization may take
  6 times as long, over its limit of 60 s". 14.4 s on linux-gcc was the warning, and I had
  read it as a pass.
- **The lock file on Windows.** The command above, in the commit of item 4. That commit
  changed what a driver leaves on the disk, and I ran three suites that I thought of. The
  message of the commit even says what had changed: "the .lock file beside a key is gone".
  The rule that covers it stands in the agent file (list every caller outside the
  component), but for "what an interface returns or throws". **What it leaves behind**, a
  file, a lock, a record, is part of the interface too.

## Process

- The order that the lead changed was the right one: item 3's half page before its code,
  and measuring slices before building them. The design with threads would have been a
  larger library for a question that nobody had.
- Sending f2a6edccb to the reader when the first tests were green saved the mutation run
  from being done twice. The reader's programs were kept, so the second look took them up
  again, and I could read them instead of a retelling.
- I would write the guide's program's test, by turns, before the guide.

## Inefficiency

- The presets were built twice, before the hold ended (some 36 minutes with 3 jobs) and
  after the merge (some 14). The first was asked for and used the wait, but a merge that
  changes `charconv`'s headers voids most of it.
- `check.py gate ... --price` in one line with a commit, in a job that ran into another
  message: its output was lost, and I asked again.

## Rework

- `opens_for` twice, for the reason above. The class of the finding was "after an await",
  and I repaired the case.
- 0282 item 12 said "no spelling that compiles". I had tried seven and wrote "no". The
  rule exists ("a sentence with never or none is tried in every branch"); I had applied it
  to the README and not to the record.
- The vault's driver: starts added for each finding without a look at their sum.
- `passwords`' CHANGELOG lacked its hazards until the release step refused it.

## The work product

- `keeper` is right in size: two calls, no thread, one page of promises. The rule of
  `opens_for` belongs to whoever has the store, and 0282 item 13 says so. When the first
  store that is awaited exists in the tree, that item is to be looked at again.
- Deleted conversions give the message "ambiguous", which does not say why. C++26's
  `= delete("reason")` would. Not worth more now.
- `crypto_vault` always opens at 256 MiB, so its test is slow by design. A driver that
  tries refusals could do so on a vault that was made at a lower cost and kept as a file
  beside the test. Worth doing when the next case is added.

## Scripts and tools

- **N-new.** `gate`'s step `users` runs the lists that are cheap, and prints the others
  shortest first, each with its price (question 2).
- **N-new.** `check.py test` and the gate say when an example's or a test's time on
  linux-gcc, times what the standalone build has taken for others, is over its limit
  (question 3).
- **N-new.** `tools/usage` lists the `co_await`s of a guide's example with the names that
  are read before and used after each: the rows of the table in question 1. Its verdict is
  a person's.
- `merge.py commit --trailer` takes one line, and this session gives two, so I committed
  the merge with `git commit -F`.

## Instructions

- The seven questions (agent file, "A design for a user who is no expert") lack: **what
  may somebody else change while this call waits, and is the answer still about the same
  thing? What do the tree's own helpers make of the answer?**
- "Before changing what an interface returns or throws, list every caller": add "or leaves
  behind on the disk".
- "A finding is repaired as a class" was not enough for me, though I knew it. A form that
  can be checked helps more: the repair's commit message names the class, and the other
  places that were looked at.

## Recommendations

- **agent:** the eighth question, and "leaves behind", as above.
- **skill (`usage-guide`, `new-library`):** a guide's program that awaits between a look
  and an answer or a write gets a test by turns that includes the program, as
  `libraries/security/passwords/tests/passwords_club_test.cpp` does.
- **script:** the three N-new items. The first is the one that would have saved an hour
  here.
- **prompt:** after a repair round, name `gate NAME --only early` for each component whose
  tests or examples grew.
