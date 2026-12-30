# Self-review: the shares of an image, and a pool that waited beside an idle connection

- **Date:** 2026-12-30. **Task:** phase 12r, the 25, 50 and 75 % of the shop as an image,
  a statement's first use, four small tools. Branch `image-shares`.
- **Merged:** b18d4e68e as 1a3a8c358.
- **The lead's notes:** no conflicts, no repairs. Thirteen tests on linux-clang, the
  shop's contract on linux-clang-native, two tests of the pool on windows-clang and the
  three tool tests passed after it.

## The question about `--union`

It was answered during the work and is missing in my report. The merge that took 03cc8fb11
is 6584afd52. Of the 24 entries that one side had deleted, `--union` brought back none. In
the older merges I found one that had come back, for `cpu_ = net.crypto_features()` in
`web/https.hpp` (200374518). Its line is still in the code and its test still names it, so
it stays. Nothing was removed. Since 9a527caf7 `--union` takes the merge base and names
what a side deleted.

## Process

- **The question about the state machine came after its first repair.** The pool got three
  repairs (27326f815, 4fdc7e8d5, f40223f74). The first lent the last connection to a
  second transaction as well, and with fewer places than allowed both waited until their
  limit. A table with what a caller holds, what is on its way and what the server refuses
  would have had that cell. The rule asks for one before the second repair; here it was
  due before the first, since the change was to who gets the last of something.
- **I defended a number instead of asking for it.** Two transactions and a statement had
  four connections. I wrote that down as the expected count in a message, and the reader
  and the lead had to ask what the fourth is for. A count that a test prints and nobody
  can derive is a finding.
- **What was right:** the wire was looked at before the code. The five round trips looked
  like waits for each Parse, and were a sign-in of another connection.

## Inefficiency

- The shares on 4 cores ran twice because the first runs were one second long beside other
  work. A share that is one second long is a coin toss on this computer.
- A run of the pool's tests on three presets was started before the reader had answered,
  and stopped when the code changed.
- One `find /` held a call for minutes, and a search of my own transcript two more.

## Rework

- Two mutants survived for the same reason: the test looked at the right thing at a moment
  at which something else had the same effect. In one the late caller came exactly when
  the first call ended, so no connection was on its way. In the other the answer to COMMIT
  woke the transaction within the millisecond that the test allowed. On virtual time there
  is no reason to allow a millisecond: such a test compares with `==`.
- My report left out an answer that stood in `build/brief.md`. I had read its end and not
  the whole list of questions.

## The work product

- `settle()`, `serve_in_turn()`, `lendable()` and `keep_one()` each look at all lines
  again, and what they promise one another stands in comments. It holds, but a fourth
  special case should not go in: then one function should decide for each who waits,
  "this line", "one that comes", or "open one". Not worth it now.
- "Not reached" is a result by its first words, which `suite_page.py` compares. A field in
  the result file would be better. Worth it when the format changes the next time.

## Scripts and tools

- I wrote the same small program twice: from the looks of a page, the processor time of a
  request, and the mean time of an answer (connections over rate). It says at once whether
  a share can be reached with these connections. The page could say it itself: "75 % needs
  an answer in 1.3 ms with 32 connections".

## Instructions

- "The report has `done`'s last lines" and the list of what a report holds do not ask for
  the questions of the messages. A line would have saved this one: each question in
  `build/brief.md` with its answer.

## Recommendations

- **agent:** the report answers each question of the brief and of later messages; before
  it, grep `build/brief.md` for question marks and "look whether".
- **agent:** a table of states before the first repair when it changes who gets the last
  of something, not only before the second.
- **rule (tests):** on virtual time a test of "at once" compares with `==`.
- **code:** the load tool says which mean time of an answer a share needs, beside the one
  it has seen.
