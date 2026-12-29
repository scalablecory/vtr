# Scratch plan: 12r batches 3 and 4 (postgres, memcached, the shop on vtr)

Removed in a commit before the last report. The brief is `build/brief.md` in the worktree
(not in git); the plan items are in `plan/phase-12r-benchmark-suite.md`, batches 3, 4, 9.

## State

- [x] Design judged; PBKDF2, `members`, messages, session, startup; the first reader's
      findings repaired (`e4ab58ef5`).
- [x] The pool, the driver, `database` and `transaction`, with their tests.
- [x] Their reader (`ef0dc6fde`), and a real server under load.
- [ ] README, USAGE, CHANGELOG, benchmark, examples; freestanding probe; the number in
      `core::failure`; footprint of `hello_web`.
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
| a caller, for a connection to open | open; refused; 10 s; `within`; the token |
| a caller, for its statement's answer | the answer, the connection's end, `within`, the token |
| a transaction, for a connection of its own | one that comes free, first come first served; `within`; the token |
| a caller, for a connection when the server has no place for more | one that comes free; the next try, 1 s after the refusal; `within`; the token |
| a connection, for the answer to a statement that nobody waits for | the answer; after 1 s without progress a cancel request (at once for `rollback()`), when nobody else has a statement on it; `within` more and it is closed |
| the cancel request | the server hangs up; 5 s, and then the connection is closed. Until then nothing new goes out on it |
| an idle connection, for a sign of life before a statement (30 s without a word) | the answer to a Sync; 2 s, or half of `within`: then it is closed, with all others that were silent as long |
| an idle connection, for a use | 5 minutes, then it is closed |
| the reader, for bytes | bytes; the end; the line's token (`close()`) |
| the writer, for something to send | `send()`; `close()`, which rings |
| the writer, for a write that is stuck | done; the line's token |
| the reader, after the writer's failure | the end; 1 s |

A statement that was sent within 30 s of the last sign of life to a machine that is gone ends
after `within`: there is no keepalive yet.

## References: what outlives what

network > database > transactions, tasks. Answers (`row`, `rows`) own their blocks of the
default pool, so they may outlive the database. A line outlives the database: its driver
ends it, and it holds the credentials meanwhile. Arguments: until the task has ended.

## Events against states

States of a connection: opening, idle, statements on it, lent to a transaction, closing.
"Reads" is a statement that begins with a word that reads, has no `into`, and calls no function
but a few of PostgreSQL's own; "writes" is any other.

| Event | opening | idle | statements | transaction |
|---|---|---|---|---|
| server closes | all who wait fail with the reason, unless another connection is there | replaced at the next statement | not given to the stream: goes to another. Given: reads `connection_lost`, writes `maybe_done` | the statement `connection_lost`, with COMMIT behind it `maybe_done`; `commit()` after it `transaction_failed`; COMMIT under way `maybe_done` |
| 57P01 before the tag | `starting_up` | as close | the reason; nothing done, but `call` and `do` `maybe_done` | as close |
| `call`, `do` or `concurrently` fails | - | - | `maybe_done`: it may have committed a part | its failure |
| rows find no room in the caller's arena | - | - | reads `no_memory`, writes `kept_unread` | `no_memory`, and it can only be undone; with COMMIT on its way `kept_unread` |
| 53300 | `all_places_taken`, or one second without new ones when others are there | - | - | takes the only connection when it can take statements |
| `within` | `timed_out`; the opening goes on | - | reads `timed_out`, writes `maybe_done` | `timed_out`, and it can only be undone |
| token | empty; the opening goes on | - | empty; the answer is dropped | empty, and it can only be undone |
| task destroyed | as the token | - | as the token | as the token |
| the transaction object goes | - | - | - | ROLLBACK is sent; the connection is free at once, the next one stands behind it |
| the database object goes | closed | closed | panics while a call's frame is there; else closed | panics |
| no memory for a frame or buffer | `no_memory` for who waits | - | before it is sent: `no_memory` | the same, and it can only be undone |
| 26000, 0A000 at Bind | - | - | prepared anew and sent once more, once | the failure; the transaction is over |
| BEGIN refused | - | - | - | its failure; what follows does not run, or the connection ends with `maybe_done` |
| a transaction open behind a single statement, or none behind one of a transaction | - | - | the connection is closed, counted | the same; `maybe_done` |

Many callers against each other, with these events by chance: `postgres_random_test`.

## Questions of the rules, answered

- May the server speak unasked? Yes: NOTICE, ParameterStatus, NOTIFY at any time, and an
  error before it closes. So an idle connection always has a read under way.
- What waits behind a slow statement? Nobody, while a connection is free or more can be
  opened: one is opened for each who waits. At the most connections a statement goes where
  the fewest are, and of several to the one whose first statement is youngest.
- Where does the password lie? In the program's memory, borrowed. What SCRAM derives from it is
  kept (so a second connection costs no 4,096 rounds) and wiped with the database.
- What does a program pay when the server is dead for an hour? One try at a time; who asks
  while it runs shares it, and all of them fail with it.
