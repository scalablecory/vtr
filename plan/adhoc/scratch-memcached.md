# Scratch: libraries/net/memcached

Plan item: phase 12r, "libraries/net/memcached (0285 item 8)". Removed before the report.

## What a program writes

```cpp
memcached::cache sessions(net, {.address = "127.0.0.1:11211"});
if (const auto found = co_await sessions.get("session:4f1c"))
  use(found.text());
co_await sessions.set({.key = "session:4f1c", .value = line, .keep_for = time::seconds(300)});
const auto gone = co_await sessions.remove("session:4f1c"); // removed, not_there, unknown
```

- `set` takes a struct: two strings side by side would be swapped without a word.
  `keep_for` is a type without a default, so that leaving it out does not compile;
  `memcached::until_evicted` for ever. Over 30 days the protocol reads the number as a date
  of 1970: 30 days is the most, and a longer one is 30 days. Part of a second is rounded
  up. A time that is over (0 or less) keeps nothing: the entry goes.
- A key comes from a request more often than not. A blank, a control byte, an empty one or
  one over 250 bytes would be a second command on the connection: refused before a byte is
  written (invalid_argument), never cut.
- `get` gives a value or none. An away server, a refusal, a wait past `within` are none,
  and counted (`stats().missed_away`). No failure of the server is thrown.
- `remove` says `unknown` when no answer came: whoever must have it gone has to know it.
- With a token as the last argument a call can be stopped, as in postgres.

## The wire

Meta commands (protocol.txt of 1.6.24): `mg KEY v O<n>`, `ms KEY LEN T<s> O<n>`, `md KEY
O<n>`. Many on their way on one connection, answered in order.

| Comes | Is |
|---|---|
| `VA LEN O<n>` and LEN bytes and CRLF | the value of the first that waits, when it is a get and n is its number |
| `HD`, `NS`, `EX`, `NF` with `O<n>` | the first's, when its kind can have it |
| `EN` | a miss of the first, which must be a get; it carries no number |
| `SERVER_ERROR ...` | the first's, refused (a value too large, no memory). The connection goes on |
| `CLIENT_ERROR ...`, `ERROR` | the connection ends: what follows cannot be told apart |
| anything else, a wrong number, a line over 2 KiB, a LEN over the most, an answer to nobody | the connection ends |

## A late answer

`within` (1 s) ends the call, not the exchange: the request stays in its place, with nobody
waiting, and its answer is read there and thrown away. So the next request cannot get it by
its place, and by its number neither. When nothing at all came on the connection since the
request was sent, the connection is closed, and the others on it are misses at once.

After that the server counts as away for a second: a call is a miss at once, and one call
tries again.

## Who holds what

A line, its driver, the pool, the credentials: as in postgres (`detail/line.hpp`), without
loans, cancel requests and the sign-in. Shared with it, if they are really the same after
both are written: `doorbell`, `out_bytes`, `send_all`, `read_some`, `block`. First a copy
that names the other file; then the question where the shared ones live.

## Every way to end, against who is still there

| End | A call that waits | A request whose caller left | The driver |
|---|---|---|---|
| answer comes | gets it | freed | goes on |
| server hangs up, broken line | a miss, `unknown` | freed | ends, tells the pool |
| `within` is over | a miss, `unknown` | - | ends when nothing was heard |
| the call is stopped or destroyed | - | stays in its place | goes on |
| the cache goes | cannot be: it panics | freed by the line | ends by itself |

## Order

1. The model: a plain reader of a whole answer text; the parser against it at every cut.
2. `wire.hpp` (parser, writer, key check), its tests, its fuzz target with seeds.
3. Line and pool, with a made-up server in the simulator: silent, slow, cut, wrong number,
   late, too much, hang-up before and after the write.
4. `cache.hpp`; the real memcached 1.6.24, stopped with SIGSTOP, killed, started again.
5. A fresh reader (ask the lead) before mutants, documents and gates.
