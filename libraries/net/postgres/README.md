# postgres

Status: experimental (0.1.0). Decision 0285 (items 7 and 13).

Names: target `vtr::postgres`, include `<vtr/postgres/...>`, namespace `vtr::postgres`.

A client for PostgreSQL, for a server that asks its database many things at once. Rows
become the program's own structs, read where the network put them, and many statements
share a few connections. It is no mapper of objects and builds no SQL. It runs on any
`net::network`: Linux, Windows, vtr's own stack, and the made-up one of the tests.

[USAGE.md](USAGE.md) shows it in use.

- Statements that the compiler reads: their values are counted, two statements in one or a
  text made at run time do not compile. Each is prepared once for a connection.
- One row, all rows, single values, or the count of changed rows; rows as plain values in
  the caller's arena.
- Transactions that keep all or nothing, whose statements and commit can leave in one
  write.
- Batches: many statements that one caller sends in one piece, each with its own answer.
- A pool for one core: single statements share connections, a transaction has its own.
- A limit in time for every call, and a token that stops it.
- Errors by name, and the truth about what may have been done when a connection breaks.
- The sign-in with SCRAM-SHA-256, by which the server has to prove itself too.
- The protocol without I/O, for programs with a stream of their own.

API: `vtr/postgres/database.hpp` (`database`, `transaction`, `isolation`),
`vtr/postgres/batch.hpp` (`batch`, `answer`),
`vtr/postgres/config.hpp` (`database_config`, `database_stats`),
`vtr/postgres/answer.hpp` (`row`, `rows`), `vtr/postgres/value.hpp` (the types),
`vtr/postgres/statement.hpp` (`made_at_run_time`), `vtr/postgres/error.hpp`; below it
`vtr/postgres/session.hpp`, `startup.hpp`, `sign_in.hpp` and `message.hpp`.

Examples: `examples/lamp_shop.cpp` (a list and a sale), `examples/lamp_report.cpp`
(several questions at once, a limit, an arena), `examples/lamp_shop_test.cpp` (testing
such a program), `examples/postgres_cost.cpp` (ways there and back).

Untrusted input: `postgres_fuzz` (the server's bytes, through the sign-in and a session)
Footprint gate: `postgres_footprint`

## Files

- `include/vtr/postgres/database.hpp`: the database and its transactions.
- `include/vtr/postgres/batch.hpp`, `src/batch.cpp`: many statements in one piece.
- `include/vtr/postgres/answer.hpp`: rows that own the bytes they look into.
- `include/vtr/postgres/statement.hpp`: a statement as the compiler reads it.
- `include/vtr/postgres/value.hpp`: which C++ types stand for which of PostgreSQL's.
- `include/vtr/postgres/row_type.hpp`, `src/row_type.cpp`: columns against members.
- `include/vtr/postgres/error.hpp`, `src/error.cpp`: what can go wrong, and SQLSTATE.
- `include/vtr/postgres/session.hpp`, `src/session.cpp`: statements on one connection,
  without I/O.
- `include/vtr/postgres/startup.hpp`, `src/startup.cpp`: a connection until it takes
  statements, without I/O.
- `include/vtr/postgres/sign_in.hpp`, `src/sign_in.cpp`: SCRAM-SHA-256.
- `include/vtr/postgres/message.hpp`, `src/message.cpp`: messages as bytes, and back.
- `include/vtr/postgres/config.hpp`: how a database is reached, and its counts.
- `include/vtr/postgres/detail/pool.hpp`, `src/pool.cpp`: who gets which connection.
- `include/vtr/postgres/detail/line.hpp`, `src/line.cpp`: one connection and who waits on
  it.
- `include/vtr/postgres/detail/drive.hpp`: moves its bytes over the program's network.
- `include/vtr/postgres/detail/calls.hpp`: the calls, between their types and the pool.
- `include/vtr/postgres/detail/block.hpp`: the memory that a connection shares with
  answers.
- `include/vtr/postgres/detail/sql_scanner.hpp`,
  `include/vtr/postgres/detail/statement_check.hpp`: what a statement's text says of
  itself.
- `include/vtr/postgres/testing/made_up_database.hpp`,
  `include/vtr/postgres/testing/reply.hpp`,
  `include/vtr/postgres/testing/detail/scram_server.hpp`: a made-up server without I/O.
- `include/vtr/postgres/testing/database_server.hpp`: the same behind a port.
- `include/vtr/postgres/testing/beside.hpp`: runs a program next to it.

## Ownership, cancellation, allocation

The network outlives the database, and the database its transactions and calls: one that
outlives it ends the program with a line that says so. An answer owns the blocks in which
its rows came and may outlive the database. Scalars are copied into a call; the bytes of a
`std::string_view` or a `std::span` stay until the call has been awaited. A `std::string`
does not compile as a value; a view of one that the program keeps does.

A connection reads into blocks of 16 KiB of the default pool, which it shares with the
answers that look into them; a row that does not fit into one gets a block of its size.
The last one to let go gives a block back, so one row that is kept keeps 16 KiB.
`keep(arena)` and `all(arena, ...)` copy. The server decides how much that is, so give
them an arena that grows: one of a fixed size ends the program when the rows do not fit.

A batch copies its values, texts too, into the caller's arena, and its answers lie there:
they are good for as long as the arena keeps them, and a batch that ends before may go.
The arena has to outlive the task of `run()` too. When a batch goes with statements that
no `run()` has sent, `database_stats::unsent` counts them, unless an exception takes it
along. One that is stopped or destroyed leaves the connection as a call does: the server
is not asked to cancel while answers still come. But when more than 64 statements are left
and nobody waits for any on that connection, it is closed after a second, since nothing
could go behind them.

A call that is stopped, comes too late or is destroyed leaves its statement on the
connection. When everything on the connection is given up, and for a second nothing came,
the server is asked to cancel; while that request is under way nothing new goes out on the
connection, so it cannot hit a later statement. If the server does not hang up on the
request within 5 seconds, or the statement does not end within the call's limit after it,
the connection is closed.

A transaction that goes without `commit()` sends ROLLBACK and waits for nothing.

A connection is read and written by a coroutine that the pool lets go
(`vtr::start_detached`); a program starts nothing for it. It holds nothing of the
database's, and when the database goes it ends at once, whatever the server still owes, so
`net::run` returns without a wait for a server that is dead.

### Errors

Everything is thrown as `postgres::error`; `error.hpp` lists the kinds. Values are: no row
(`one`), and a call that was stopped by its token.

A failed call leaves the database usable. A failure of a statement in a transaction ends
the transaction: it can only be undone. `connection_lost`, `timed_out` and
`all_in_transactions` say that nothing was changed, `maybe_done` that it is not known,
`kept_unread` that it was. A batch's `run()` throws the first failure of its statements
when all are over, and each `answer::get()` its own. `commit()` throws what the server
finds only at the end, and then nothing is kept.

What a server sends is checked before a row reaches the program. A message that makes no
sense closes the connection, and those who wait on it get `broken_protocol`, or
`maybe_done` for what may have been done.

## Limits and frames

At most `connections` for the whole program, which its cores divide; without a number 16,
or two for each core when that is more. Fewer than cores are refused. One is kept for
single statements, so a transaction waits when it is the last idle one. Two get it
nevertheless. One that begins while no other has a connection does, as long as more can be
opened: another one is opened behind it, and a single statement that comes meanwhile waits
for that sign-in. And where there can be no second connection, a transaction gets the only
one: then every other call waits for its end, and gets `all_in_transactions` at its limit.
A call has `within`, 30 seconds unless told, and a connection 10 seconds to open. A
message before the end of the sign-in has 64 KiB at most, and a password's rounds
10,000,000; an answer has no limit but the memory. A single row can have 1 GiB, as in
PostgreSQL.

A statement costs one way to the server and back, on its first use on a connection too:
its text, the question for its columns, its values and the call to run it leave in one
piece, and a whole batch or `when_all` does so. What the columns are is known before the
first row, and compared with the program's struct then. A connection that is opened costs
three ways more, for its sign-in, once TCP has it, and each core opens its own.

A connection that many share has 64 statements under way at most. All others wait in the
pool, and are served in the order in which they came, transactions too. A single statement
passes a transaction only while no connection can be lent to that one. A batch is one
caller there and takes one place, however long it is: whoever comes later gets another
connection as long as one has fewer than 64.

A call goes behind the fewest statements and does not wait for a connection that owes
nothing, so when one of PostgreSQL's processes stands still, all that is stacked on its
connection does. With a processor for each connection this order is the better one in rate
and in the slowest hundredth; with many connections for each processor the processes wait
for each other, a time slice at a time. `connections` is what to turn. 64 callers of
batches of 20 rows, PostgreSQL 16 on 4 processors of a busy machine, against a pool that
waits for a connection without debt:

| Connections | Behind the fewest | Waiting for an idle one |
|---|---|---|
| 4 | 16,663 a second, P99 9.3 ms | 11,840 a second, P99 10.2 ms |
| 20 | 18,773 a second, P99 24.8 ms | 17,260 a second, P99 7.5 ms |

A connection on which nothing came for 30 seconds has to answer a look, within 2 seconds,
before it gets a statement. One that nobody uses for 5 minutes is closed. After a refusal
for want of places the next try is a second later.

All memory is the default pool's. A call takes its request, 352 bytes, and two frames: of
216 and 960 bytes with Clang, 432 and 648 with GCC, and one of 456 or 528 while it waits
for a connection. Its statement and values go into the connection's buffer. A connection
at rest has its frames, 3 to 4 KiB, and a block of 16 KiB; while it opens, a frame of
12 to 15 KiB for the names and the tries beside it. (`tools/frames/frames.py list` on
`lamp_shop`.)

## Known hazards

- **Nothing on the way is encrypted.** Whoever can read the network between the program
  and its server reads statements, values and rows, and who can write there changes them.
  The password itself is never sent.
- **A function can change a connection for others.** A function that sets a role, creates
  a temporary table or takes an advisory lock does it on a shared connection, and nobody
  is told. Do that on a `database` of its own with one connection for each core. A
  transaction left open and a changed `client_encoding` are noticed, and the connection is
  closed.
- **A view that writes is taken for a read.** When the connection breaks under a `select`
  whose view or operator calls a function that writes, the failure says `connection_lost`,
  though it may have been done. A function named in the statement is seen.
- **Texts look into their answer.** `std::string_view name = found->name` is good while
  `found` is there. `*`, `->` and `begin()` of an answer that nobody holds do not compile;
  a view that outlives a named one is not caught.

## Not supported

- TLS: what goes to the server and back can be read by who is in between. Passwords by
  MD5 or in clear are refused; there is no channel binding.
- A batch in a transaction: `when_all` over a list of its calls sends them together.
- `copy`, `listen` and `notify`, cursors, savepoints by name through an interface of their
  own (the statement `savepoint` works in a transaction).
- numeric, uuid, date, time and interval in their own forms: they go as texts. Arrays go
  to the server and do not come back.
- Unix domain sockets, `.pgpass`, `PGHOST` and a service file.
- TCP keepalive: a server's machine that loses its power within 30 seconds of its last
  word is noticed after `within`.

## Verification

- `postgres_message_test` (8 cases), `postgres_value_test` (8 cases),
  `postgres_sign_in_test` (4 cases, with RFC 7677's exchange), `postgres_startup_test`
  (5 cases), `postgres_statement_test` (6 cases), `postgres_session_test` (21 cases): the
  layers without I/O, each length and order that a server can get wrong.
- `postgres_database_test` (20 cases): the calls and their answers.
- `postgres_trouble_test` (39 cases): lost connections, full and silent servers, limits.
- `postgres_care_test` (21 cases): what a caller is told, against what was done.
- `postgres_turn_test` (13 cases): who is served next when there are more than places, and
  that nobody waits for ever, whatever happens to callers and connections by chance.
- `postgres_batch_test` (23 cases): how often a batch waits, who stands behind it, and
  what each answer says when one or all of them fail.
- `postgres_random_test` (1 case): many callers under faults by chance; each caller's
  words against what the server kept.
- `postgres_memory_test` (3 cases): each allocation refused in turn.
- `postgres_peer_test`: every type and error with a real PostgreSQL 16, and a request to
  give up that comes late. `postgres_outage_test`: that server killed, stopped and started
  under 60 callers, each of whom is served again after every one of these.
- `lamp_shop_runs`, `lamp_report_runs`, with a real one too, and `lamp_shop_test_runs` and
  `postgres_cost_runs`. Each test with a real server starts one for itself alone
  (`tests/own_server.py`).
- Mutations: `tests/mutations.json`.

## Benchmarks

`benchmarks/postgres_bench.cpp`, linux-clang (optimized), Ryzen 9 5950X under WSL2, not
pinned, load 0.95, 2026-12-29 (`tools/bench/collect.py postgres_bench --runs 10`). The
server is made up and runs in the same program over loopback, so its half and the
system's are in each number, and PostgreSQL's own work is in none:

| Case | ns for each statement |
|---|---|
| one row, one statement after the other | 13,054 |
| one row, 64 statements at once on 2 connections | 1,672 |
| 1,000 rows | 245,627 |

How many statements share a connection was counted in instructions (`tools/perf/insn.py`),
with 2,000 at once on 2 connections: 12,381 for each with at most 64 on one, 12,506 with
32, 12,415 with 128. One after the other it is 14,986.
