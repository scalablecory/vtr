# Scratch plan: 12r batches 3 and 4 (postgres, memcached, the shop on vtr)

Removed in a commit before the last report. The brief is `build/brief.md` in the worktree
(not in git); the plan items are in `plan/phase-12r-benchmark-suite.md`, batches 3, 4, 9.

## State

- [ ] Design of `postgres` sent to the lead; a reader judges it. No code before the answer
      but what the answer cannot change (PBKDF2 in `crypto`, the names of a struct's
      members taken out of `json`).
- [ ] 1 postgres; hand over. [ ] 2 memcached; hand over. [ ] 3 the shop; hand over.
- [ ] 4 a sustained run of 20 minutes.

## The design in short

Three layers, each public and each with its user:

1. `postgres/message.hpp`: bytes to messages and back. For who writes a proxy or a tool.
2. `postgres/session.hpp`: one connection without I/O: the start with SCRAM, statements in
   flight in their order, what the server said, prepared statements by their text. For who
   brings their own stream. The model of the tests and the fuzz target drive this.
3. `postgres/database.hpp`: the finished layer: a pool for one core on a `net::network`.

Beside them `postgres/testing/`: a server that is made up, for programs' own tests.

- A statement is a literal that is read when the program compiles (as a `std::format`
  string): as many `$n` as arguments, or it does not compile. A text made at run time needs
  `postgres::made_at_run_time(text)`: so values put into a statement by hand, the injection,
  stand out. Literals are prepared once for each connection, found by a hash made at compile
  time. Texts made at run time are not kept: their number has no bound.
- Rows go into the program's own struct by the names of its members: number, names and
  types are compared once for each statement on a connection. A type that is too narrow is
  refused at the first use, not at the first large value. NULL needs a `std::optional`.
- The answer owns the bytes that came (slices of the receive buffer, counted); its texts
  look into them. A row that a buffer cuts is moved whole into the next one. `keep(arena)`
  copies what stays longer.
- Every statement is followed by a Sync, so one that fails takes no other with it.
- Everything that was asked in one turn of the loop leaves in one write.

## Strangers: what each may cause

| Who | What | Answer |
|---|---|---|
| the server's bytes | a length that lies, a message at the wrong time, a row with other columns than told | the connection is closed, `broken_protocol`; all lengths checked before a row is given to the program |
| | a message of 1 GiB before the password | over 64 KiB before the sign-in ends: refused |
| | 2^31 rounds of PBKDF2 | over 10,000,000: refused; the loop goes on between blocks of rounds |
| | a right password asked for in clear or by MD5 | refused, nothing is sent |
| | a server that skips the end of SCRAM | refused: it has not shown that it knows the password |
| who puts text into the program | SQL in a value | values never stand in the statement |
| other clients of the server | all places taken (53300), locks held | the pool stays as large as it is; `within` |

## Waits: who ends each

| Wait | Ended by |
|---|---|
| for a connection to open | open, refused, `within`, the token |
| for a statement's answer | the answer, the connection's end, `within`, the token |
| for a connection of its own (transaction), when all are taken | one that comes free, first come first served; `within`; the token |
| the answer of a statement nobody waits for any more | read and dropped; `within` closes the connection |

## References: what outlives what

network > database > transactions, tasks. Answers (`row`, `rows`) hold buffers of the
database's pool: one that outlives the database ends the program with a line that says so.
Arguments: until the task has ended.

## Events against states

States of a connection: opening, idle, statements on it, lent to a transaction, dying.

| Event | opening | idle | statements | transaction |
|---|---|---|---|---|
| server closes | next try once, else `nobody_answers` | replaced at the next statement, nobody hears of it | not sent yet: goes to another. Sent: `maybe_done` | not `begin` yet: another. Else `connection_lost`, nothing kept; at `commit` `maybe_done` |
| token | the caller leaves, the opening goes on for others | - | not sent: never sent. Sent: answer dropped | rolled back, then free |
| task destroyed | as token | - | as token | as token |
| the database object goes | closed | closed | asserted: nobody waits | asserted |
| server restarts (57P01) | as close | as close | as close, with its reason | as close |
| both: token, then close | - | - | nobody to tell | connection dropped |
| a table was changed (0A000) | - | - | prepared anew and sent once more: the server did nothing | fails: the transaction is over |

## Questions of the rules, answered

- May the server speak unasked? Yes: NOTICE, ParameterStatus, NOTIFY at any time, and an
  error before it closes. So an idle connection always has a read under way.
- What waits behind a slow statement? Those sent after it on that connection. A new one goes
  to the connection that owes least; while fewer than the most are open and all owe, one
  more is opened beside it.
- Where does the password lie? In the program's memory, borrowed. What SCRAM derives from it is
  kept (so a second connection costs no 4,096 rounds) and wiped with the database.
- What does a program pay when the server is dead for an hour? One try at a time; who asks
  while it runs shares it, and all of them fail with it.
