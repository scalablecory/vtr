# 0288: A cache is filled by token

- Status: proposed
- Date: 2026-12-29
- Phase: 12r
- Governs: `benchmarks/suite/conformance.py`, `benchmarks/suite/contract.md`,
  `libraries/net/memcached/`

## Context

`vtr::memcached` (decision 0285, item 8) had `get`, `set` and `remove`, and its header
said that a `remove` that was confirmed had removed. A fresh reader of the first version
showed that it did not last, in two ways:

- **A late command.** A `set` is on its way, the server stands still, the caller gives up
  and the connection is closed. On the next one a `remove` is confirmed. Then the server
  comes to the `set`, which still lay in the first connection's socket. One of 20 rounds
  on memcached 1.6.24 ended so.
- **Two programs, and no fault at all.** A asks for a price and finds none, and reads 10
  in the database. B writes 12 and removes the price. A sets 10, which is found until its
  time is over.

A session that comes back after a sign-out is one that somebody else may use. The lead
asked for a fill by token, and for tests that go through all orders rather than examples.
The names, the times and what else is here are the worker's; the owner has said nothing on
it.

memcached 1.6 has what is needed. `mg KEY k v c N10` of a key that is not there makes an
empty entry for 10 seconds, and tells the first who asks that it is its to fill (`W`) with
the entry's number (`c`); those who ask meanwhile are told that somebody is at it (`Z`).
`ms KEY C<number>` stores only where that entry still is.

## Alternatives

- **A plain `set`, with a sentence on when it is safe.** It is where nobody ever removes
  the key. Whoever adds the first `remove` a year later does not read that sentence again.
- **A version in each value,** which the reader compares. Right, and each program has to
  build it, for which it needs the version from the database in every look-up.
- **A `remove` that leaves a mark for some seconds** (memcached's `md ... I T30`), so that
  a `set` meanwhile is refused. The time is a guess of how late a command can be; a server
  that stood still for longer brings the fault back.
- **Leases as they are there, with a wait** for those who are told `Z`, so that one alone
  asks the database. It saves work when a hundred ask for one thing at once, and lets one
  slow or dead program hold up all others. Left out: they read the database, as without a
  cache.

## Decision

- **1. There is no `set`.** `get` gives a value, or for the first who asks the right to
  put one there, and `fill` uses it: `auto price = co_await prices.get(key); if (!price)
  { ...; co_await prices.fill(price, text, 5_min); }`. Its type is `fillable`, which only
  `get` makes, so a value cannot be put anywhere without having asked first.
- **2. Whoever has nothing to fill calls `fill` all the same,** and it sends nothing and
  gives false. The program has one path. False is no fault, and is not one in the counts:
  `overtaken` has those that a removal or another fill came before.
- **3. A place that nobody fills goes back by itself.** When what `get` gave goes unused
  (the database has none, or threw; the caller was stopped; the value was refused), and
  when the answer comes too late for its caller, `md KEY C<number>` is sent, for which
  nobody waits, and which removes that empty entry and nothing else. Else a key that
  everybody asks for would be a miss for all for 10 seconds. That time is left for a
  program that dies in the middle, and what takes longer to find out is not kept.
- **4. A right is good on its own connection alone.** A server that was started again
  begins to count anew, so an old number could be a new entry's. So the connection has a
  list of the rights that it gave, and lets go of them at its end: none leads to a cache
  that is gone, nor to another one at the same address in memory.
- **5. `find` asks without reserving,** and what it gives cannot be filled: that does not
  compile. It is for what the cache alone knows. `get` is the usual call, also for a
  number that a stranger sent, when a database knows more: the place goes back.
- **6. `remove` says `gone` or `unsure`, `remove_surely` throws** when the server has not
  confirmed it. GCC 14 does not warn when `co_await` drops a `[[nodiscard]]` answer, so a
  sign-out whose failure nobody looks at needs a call that cannot be overlooked. It takes
  no token to stop it: what is stopped is not sure. It alone waits for the connection to a
  server that was away before.
- **7. Gone means gone for all that anybody knew before.** The program's part is two
  sentences: read the truth after the `get`, and call `remove` when the change is made,
  not before.
- **8. A call waits 100 ms unless told,** no longer 1 second. memcached answers in a
  fraction of a millisecond, and the database that is asked instead in some, so more is
  waited for in vain. A page with ten calls one after the other loses a second at most to
  a server that is always just in time, and 100 ms to one that has stopped, since once an
  answer is late and nothing at all came for that long, no call waits or is sent.
- **9. The connection has more patience than a call:** it is ended a second after that. A
  server that stood still for less goes on on the same one, and its late answers are read
  and dropped. A fill is not taken while a write has been under way for a quarter of a
  call's time, nor while more waits than one of the largest values and 64 KiB. So at most
  two of the largest wait there, and as much again is on its way, without a limit that
  somebody would have to choose. The price: of many large values filled in one turn most
  are not kept.

## Consequences

- On the usual path, a miss and then a fill, nothing costs more: the `get` was there
  already. What is put there without a miss before it, as a session at its sign-in, costs
  two commands one after the other instead of one.
- A program cannot write a value that it knows already into the cache ahead of time
  without a `get`, nor put one in the place of another without a `remove`.
- A miss that is not filled costs one more command.
- Whoever meets a place that another one fills has a miss for up to 10 seconds if that
  one died. Many who ask for the same at once all ask the database, as before.
- When a removal is `unsure`, the old value may be found until its time is over, as with
  every cache. Whoever cannot have that keeps the truth in the database.
- The database has to give what was written: one that reads from a copy that lags behind
  can fill in the old value after the removal. The library cannot see that.
- To be looked at again when a program needs one asker for many (`Z` as a wait).

## Evidence

- memcached 1.6.24, 2026-12-29: `mg a k v c N10 O1` gives `VA 0 ka c1 O1 W`, the next one
  `Z`; after `md a` the `ms a 1 C1` gives `NF`, and `EX` once another place is there; `EN`
  carries the command's number and key. `md KEY C<number>` takes an entry away with its own
  number alone, and gives `EX` with another's.
- `memcached_orders_test`: every order in which a reader (get, read, fill) and a writer
  (write, remove) can interleave, with the server standing still for each stretch of it,
  on one connection or all, which are given up or not (900 runs), and every order of two
  readers and a writer (1,120 runs).
- `memcached_random_test`: many callers on two caches under faults by chance; 1,500 seeds
  beside its own 100, none with an old value.
- `memcached_peer_test`: 200 rounds of the first fault on the real server, and 1,000 by
  hand (6.8 s): no old value.
