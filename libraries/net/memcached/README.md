# memcached

Status: experimental (0.1.0). Decisions 0285 (item 8) and 0288.

Names: target `vtr::memcached`, include `<vtr/memcached/...>`, namespace
`vtr::memcached`.

A client for one memcached of version 1.6, for a server that remembers answers and
sessions there. A cache may lose anything at any time, so a server that is away, slow or
full is a miss and no failure. It runs on any `net::network`: Linux, Windows, vtr's own
stack, and the made-up one of the tests.

[USAGE.md](USAGE.md) shows it in use.

- `get` finds a value, or gives the right to put one there, which `fill` uses.
- `remove` takes a value away for good: what somebody read before that is not filled in
  behind it, by whatever program and however late.
- That right goes back by itself when it is not used, and is then the next one's.
- `remove_surely` throws when a sign-out was not confirmed; `find` only looks.
- All calls of a core share one connection, many on their way at once.
- A limit in time for every call, and a token that stops it.
- An answer that comes too late is read in its place and dropped: nobody else gets it.
- A server that went away costs a wait only to those who asked at that moment.
- The protocol without I/O, for programs with a stream of their own.

API: `vtr/memcached/cache.hpp` (`cache`), `vtr/memcached/found.hpp` (`found`,
`fillable`), `vtr/memcached/entry.hpp` (`keep_time`, `until_evicted`, `removal`),
`vtr/memcached/config.hpp` (`cache_config`, `cache_stats`), `vtr/memcached/error.hpp`;
below it `vtr/memcached/wire.hpp`.

Examples: `examples/primes.cpp` (an answer that is remembered), `examples/prices.cpp` (the
truth changes), `examples/sessions.cpp` (who is signed in), `examples/accounts.cpp` (the
same with a database behind it), `examples/sessions_test.cpp` (testing such a program).

Standards: memcached's `doc/protocol.txt`, version 1.6, "Meta Commands".

Untrusted input: `memcached_fuzz` (the server's answers, against a plain reader)
Footprint gate: `memcached_footprint`

## Files

- `include/vtr/memcached/cache.hpp`: the cache, and how it behaves.
- `include/vtr/memcached/entry.hpp`: a key, a value, its time, and whether it is gone.
- `include/vtr/memcached/found.hpp`: a value that owns the bytes it looks into, or the
  right to put one there.
- `include/vtr/memcached/config.hpp`: how a cache is reached, and its counts.
- `include/vtr/memcached/error.hpp`: what is thrown, and why a connection ended.
- `include/vtr/memcached/wire.hpp`, `src/wire.cpp`: commands as bytes and answers back,
  without I/O.
- `include/vtr/memcached/detail/line.hpp`, `src/line.cpp`: one connection and who waits on
  it, without its stream.
- `include/vtr/memcached/detail/keeper.hpp`, `src/keeper.cpp`: when a connection is
  opened, who waits for it, and the calls.
- `include/vtr/memcached/detail/drive.hpp`: moves its bytes over the program's network.
- `include/vtr/memcached/detail/buffers.hpp`: the memory of a connection.
- `include/vtr/memcached/testing/cache_server.hpp`: a made-up memcached behind a port.
- `include/vtr/memcached/testing/beside.hpp`: runs a program next to it.

## Ownership, cancellation, allocation

The network outlives the cache, and the cache its calls, from the making of their tasks:
one that outlives it ends the program with a line that says so. A call has its own copy of
the key. The value stays until the call has been awaited; a `std::string` made on the spot
does not compile as one. What `get` and `find` give owns the block in which the value
came, and may outlive the cache. What `get` gave to be filled can go as soon as `fill` was
called, and is good at the cache that gave it: another one ends the program with a line.
When it goes unused, a command tells the server, for which nobody waits; it stays on its
cache's core, and is nothing any more once that connection has ended or the cache is gone.

A call that is stopped, comes too late or is destroyed leaves its command on the
connection, where the answer is read and dropped. Once an answer is late and nothing at
all came for as long as a call waits, calls are a miss at once, and nothing more is sent
until the server says something. The connection ends when the server owes an answer and
has completed none for as long as a call waits and a second more, and one that does not
open after five. A server that is late with each answer, but gives them, keeps it.

While its oldest answer is late, `get` and `find` are a miss at once: sent, they would
wait behind it and come late too, and a server that is asked for more than it can do would
give nearly every answer to nobody. `fill`, `remove` and `remove_surely` are sent all the
same, since they do good when they come late, until the oldest answer is late by a second
more; so no line grows behind such a server. The first `get` after that answer asks again.
So a server that is too slow is asked about once for each answer that it gives, and one
that has become fast is noticed with the first. When the way to the server always takes
longer than `within`, as to another continent, nothing is ever found in time: the program
then gives a larger one (`.within = 1_s`). `cache_stats::unanswered` shows it: it grows
with almost every call although `connected` is true.

A program that computed for so long that the answers wait to be read does not take
that for silence: it reads first, for half a second.

Each connection begins with a command of its own, whose answer shows that a memcached is
there. Until a server that was away has given it, nobody waits but `remove_surely`. A
server that hung up after it had answered a call is asked again at once, as one that was
started again; any other is left alone for a second.

A connection is read and written by a coroutine that the cache lets go
(`vtr::start_detached`); a program starts nothing for it. It holds nothing of the cache's,
and when the cache goes it ends at once, whatever the server still owes.

### Errors

Thrown is `vtr::invalid_argument`, for what the program does wrong: `bad_config` and
`bad_address` by the constructor, `bad_key` by a call, which has then sent nothing; and
`vtr::connection_failure` (`not_confirmed`) by `remove_surely` alone, when the server did
not say that the entry is gone. A call whose frame gets no memory throws `out_of_space`.
The cache is usable after each.

All else that goes wrong with the server is a value, since a server chooses how often: no
value, a `fill` that gives false, or `removal::unsure`. `cache_stats` counts it
(`unanswered`, `refused`), `last_trouble` names the last end of a connection, and the
network's console hears of a server that is away, at most once a minute, and of its
return. Of a program on every core the first one tells it. A `fill` that came too late, or
was somebody else's, gives false too and is no trouble (`overtaken`).

What a server sends is checked, the key and the number of each answer too: one that does
not fit the first command that is owed closes the connection, and those who wait on it
have a miss.

GCC 14 does not warn when `co_await cache.remove(...)` drops its answer; Clang does. What
must be gone goes through `remove_surely`.

## Limits and frames

A key has 1 to 250 bytes without blanks and control characters. A value has at most
`largest_value`, 1 MiB unless told, as in memcached; a larger one found there is read past
and is a miss. A call has `within`, 100 ms unless told: ten calls one after the other lose
a second at most to a server that is always just in time, and 100 ms to one that stands
still. An entry is kept for whole seconds, 30 days at most, or until the server needs the
room, and the place of one to be filled for 10 seconds.

How many calls wait at once is not limited here: each is a coroutine of the program's.
What waits to be sent is a copy of what they gave. A `fill` is not taken while a write has
been under way for a quarter of `within`, nor while more than `largest_value` and 64 KiB
wait: so of values there are never more than two of the largest, and as much again on its
way.

All memory is the default pool's. A call takes one frame, 250 bytes of it the key; its
command and value go into the connection's buffer, and a place of 24 bytes into its list.
A connection reads into blocks of 16 KiB, or one of the value's size, which it shares with
the values found; so a small value that is kept keeps 16 KiB.
(`tools/frames/frames.py list` on `primes` lists the frames.)

## Known hazards

- **Nothing on the way is encrypted, and memcached asks nobody who they are.** Whoever
  reaches its port reads and changes every session. Keep it on the machine itself or in a
  network that is yours.
- **A removal rests on its order.** Change the truth first and call `remove` then; and
  read the truth after the `get`. The other way round, or with a truth that is read from a
  copy that lags behind, an old value can be filled in and found until its time is over.
- **After an outage old values can be there again.** A program that could not remove an
  entry while the server was away finds the old one when it is back, if it was not started
  anew. What must be true is kept in a database, and here a copy.
- **What was read behind a `find` must not be filled in.** With a `find`, the database,
  and then a `get` and its `fill`, a session that ended meanwhile is good again. Where
  there is something to fill in, ask with `get` first.
- **With the cache alone, a server that is away signs everybody out.** So does one that is
  started again. Sessions that must not end so are kept in a database, with copies here.
- **Another program's plain `set` ends the promise.** What it writes behind a removal is
  found. All that write to these keys have to fill by token.
- **Texts look into their value.** `std::string_view name = price.text()` is good while
  `price` is there. `text()` of a value that nobody holds does not compile; a view that
  outlives a named one is not caught.

## Not supported

- TLS, and signing in (SASL).
- Several servers behind one cache: each needs a `cache` of its own, and the program says
  which key goes where.
- To wait for the one who fills: all who ask meanwhile have a miss.
- A longer time for what is there already: a session ends when its time is over, however
  often its visitor comes, and is not prolonged by each visit.
- Counters, `append`, flags and compression.
- memcached before version 1.6, the binary protocol, UDP and Unix domain sockets.

## Verification

- `memcached_wire_test` (11 cases): commands, and answers at every cut against a second,
  plain reader (`tests/plain_reader.hpp`).
- `memcached_cache_test` (26 cases): the calls, who may fill, and what ends the program.
- `memcached_orders_test` (2 cases): every order in which programs ask, read, change,
  remove and fill, with the server standing still for each stretch of it.
- `memcached_trouble_test` (31 cases): a server that is away, silent, slow, full, started
  again or no memcached; late answers, and callers that leave.
- `memcached_line_test` (8 cases): when a connection is given up, also by a program that
  computed for seconds.
- `memcached_cores_test` (2 cases), `memcached_memory_test` (1 case): a cache for each
  core; how many blocks a large value takes.
- `memcached_random_test` (1 case): many callers on two caches under faults by chance.
- `memcached_peer_test`, `primes_runs`, `sessions_runs`: a real memcached 1.6 of their
  own, stopped with a fill on its way, killed, started again and filled up.
- Mutations: `tests/mutations.json`.

## Benchmarks

`benchmarks/memcached_bench.cpp`, linux-clang (optimized), Ryzen 9 5950X under WSL2, not
pinned, load 0.98, 2026-12-29 (`tools/bench/collect.py memcached_bench --runs 10`). The
server is made up and runs in the same program over loopback, so its half and the
system's are in each number, and memcached's own work is in none:

| Case | ns for each get |
|---|---|
| 100 bytes, one after the other | 12,648 |
| 100 bytes, 64 at once | 976 |
| 100,000 bytes | 82,463 |

With 64 at once a get takes 7,704 instructions (`tools/perf/insn.py`, linux-clang), and
the made-up server, which makes strings of each command, takes most of them. That each
answer has its key in it, which is compared, makes the same case 256 ns and 1,045
instructions dearer here. The client's part of these is some 7 ns and 100 instructions:
reading one answer, alone in a loop, on a machine in use. The rest was not timed alone.
