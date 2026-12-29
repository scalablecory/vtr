# Scratch: libraries/net/memcached

Plan item: phase 12r, "libraries/net/memcached (0285 item 8)". Removed before the report.

## What a program writes

```cpp
memcached::cache sessions(net, {.address = "127.0.0.1:11211"});
if (const auto found = co_await sessions.get("session:4f1c"))
  use(found->text());
co_await sessions.set({.key = "session:4f1c", .value = line, .keep_for = time::seconds(300)});
if (!co_await sessions.remove("session:4f1c"))
  ... // nobody answered: it may be there still
```

- `set` takes a struct: two strings side by side would be swapped without a word.
  `keep_for` is a type without a default, so that leaving it out does not compile;
  `memcached::until_evicted` for ever. Over 30 days the protocol reads the number as a date
  of 1970: 30 days is the most, and a longer one is 30 days. Part of a second is rounded
  up. A time that is over (0 or less) keeps nothing: a remove is sent.
- A blank, a control byte, no byte or more than 250 in a key would be a second command on
  the connection: refused before a byte is written (invalid_argument), never cut.
- `get` gives a value or none. An away server, a refusal, a wait past `within` are none,
  and counted. No failure of the server is thrown; the console hears of the first one.
- `set` and `remove` give a bool: true when the server has done it; false when what was
  there before may be there still. A value over the most is not sent: a remove is, so that
  the old one does not stay, and the answer is false.

## The wire

Meta commands (protocol.txt of 1.6.24): `mg KEY v O<n>`, `ms KEY LEN T<s> O<n>`, `md KEY
O<n>`, `mn`. Many on their way on one connection, answered in order.

| Comes | Is |
|---|---|
| `VA LEN O<n>` and LEN bytes and CRLF | the value of the first that waits, when it is a get and n is its number |
| the same with a LEN over the most | that one's miss; the bytes are read and dropped (another program may keep larger ones) |
| `HD`, `NS`, `EX`, `NF` with `O<n>` | the first's, when its kind can have it |
| `EN` | a miss of the first, which must be a get; it carries no number |
| `MN` | the answer to `mn` |
| `SERVER_ERROR ...` | the first's, refused (a value too large, no memory). The connection goes on |
| anything else, a wrong number, a line over 2 KiB, an answer to nobody | the connection ends |

## One connection for each core, and no pool

Decision 0285 item 8. So there is nobody to choose between and nothing to wait for: what is
asked while the connection opens lies in its buffer and goes out when it is open. The first
thing on each connection is `mn`, whose answer proves that it is a memcached of 1.6.

- A server that was never heard, was silent for `within`, or hung up without an answer
  counts as away for a second: a call is a miss at once. Then the next call opens a
  connection, and is a miss too, as all are until the `mn` was answered. So an away server
  costs nobody a wait but those that asked when it went.
- A server that answered before and hung up (a restart) is asked again at once, and calls
  wait for that connection.

## A late answer

`within` (1 s) ends the call, not the exchange: the request stays in its place, with nobody
waiting, and its answer is read there and thrown away. So the next request cannot get it by
its place, and by its number neither. The connection is closed when the first request is
late and nothing came for `within`, or when it is late by as much again: else a server that
trickles would let the list grow for ever.

All requests have the same time, so the oldest is the first to be late: one timer for the
line, armed when it fires or when nothing is armed, not one for each call.

## Every way to end, against who is still there

| End | A call that waits | A place whose caller left | The driver |
|---|---|---|---|
| answer comes | gets it | passed | goes on |
| server hangs up, broken line | nothing | gone | ends, the cache has let go of the line |
| `within` is over | nothing | stays | ends when nothing was heard |
| the call is stopped or destroyed | - | stays | goes on |
| the cache goes | cannot be: it panics | gone | ends by itself, and frees the line |

A place is 24 bytes in a ring of the line's; the call itself lies in its caller's frame.

## Order

1. `wire.hpp` (commands, answers, key check) against a plain model at every cut; fuzz target.
2. Line and cache, with a made-up server in the simulator: silent, slow, cut, wrong number,
   late, too much, trickling, hang-up before and after the write.
3. The real memcached 1.6.24, stopped with SIGSTOP, killed, started again.
4. A fresh reader (ask the lead) before mutants, documents and gates.
