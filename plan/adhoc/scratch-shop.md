# Scratch: the shop on vtr (12r, section 4)

Removed before the hand-over. The contract is `benchmarks/suite/contract.md`.

Files, each about one thing, for a visitor to read, in a folder vtr beside `tokio` and
`aspnet` in `benchmarks/suite/servers`:

- `models.hpp`: what the calls take and give, described for JSON; ids and times as types
  that check themselves.
- `store.hpp`: the statements, and a function for each. One transaction (call 6): `begin`,
  `lock`, `take` in one `when_all`, then `place` and `commit` in one.
- `sessions.hpp`: the filter `who_asks`: token, hash, memcached `get`, else PostgreSQL and
  `fill`; begin and end of a session. It passes a `signed_in` (customer, hash).
- `calls.hpp`: the eight handlers and `/counters`; the table of routes.
- `answers.hpp`: `answer_refusal` (one form for each failure, 422 becomes 400) and
  `answer_failure` (503 for what the database could not do, and no word of its text).
- `shop.hpp`: what a program keeps: database, cache, passwords; made for each core
  (`net::one_each`), starts no tasks of its own.
- `main.cpp`: the options and `web::serve`, one for each address.
- `shop_test.cpp`: the twin, on `made_up_network` with a made-up database and cache.

## On every core

State: built (`tally.hpp`); a reader looks at it before the merge. `net::run` became
`net::run_on_every_core(program, net::one_each<services>(places), options)`, and the same
program runs on one core when it is given one.

| What | How it divides over the cores | What that costs, and how it is seen |
|---|---|---|
| Connections to PostgreSQL | `--connections` is the whole server's number. `postgres::database` takes `net.core().share_of` of it by itself: 100 on 8 cores are 13 or 12 each, never more than 100 together. Fewer than cores are refused at the start | A core whose connections are all lent waits while another has a free one. Single statements share a connection, so only an order (call 6) lends one: some 12 orders at once on a core before the 13th waits. `waited` in the counters shows it; the run then sets a better number |
| Connection to memcached | one for each core: 8 of the 1,024 allowed | none expected |
| Sessions | not at all: they lie in memcached and PostgreSQL, and no core keeps one in its own memory. So a logout on one core holds on all at once | Two cores that miss the same token at one moment both ask PostgreSQL; memcached lets one of them fill, and a removal ends that place (`memcached_orders_test` has two caches) |
| Passwords | a keeper for each core, one hash at a time there, 19 MiB each | 8 hashes at once on 8 cores, as Tokio's and ASP.NET Core's bound. But a login waits in its own core's line though another core is idle, and its slices of 0.5 ms go between that core's other requests; the others have threads beside. `browse-login` shows it in P99 |
| Clients | the core with the fewest connections gets the next, at both addresses | a core with few but busy clients: seen in the spread of the cores' time |
| Counters | **the only thing that needs code** | below |

**Counters.** `/counters` has to tell the whole server's sum, and a database's `stats()`
belongs to its core. Three ways:

1. Each core writes its counters into one `sync::guarded` after each request: work in
   every request for a number that is asked twice in a run. No.
2. `stats()` of `postgres` and `memcached` may be read from any thread. Then the handler
   sums in one line, but both libraries count with atomics for this one reader, on a
   microcontroller too. No.
3. The core that is asked sends a question to the others (`sync::mailbox`), each answers
   with its own counters, and the sum is made when all have. Nothing runs until somebody
   asks. **This one**, some 30 lines in a file of its own.

What can go wrong with 3: a core that stands still or has ended does not answer, and a sum
without it would be wrong without a word. So the wait has a bound (1 s), and then the
answer is a 503. Two who ask at once on one core: one after the other. A question that
finds a full box: 503 too.

It is a gap of vtr that Tokio's and ASP.NET Core's shops do not have, since there all
threads share one pool. It goes into the README's list. If a second program wants it, it
becomes a call of the network's (`net.core()` asks all cores a function).

**The twin** runs on `made_up_cores`: 1, 2 and 4 cores, a token begun on one core and
ended on another, the sum of connections never over the number, counters from a core that
stands still. Races between cores do not show there, so the shop's real program goes
through `conformance.py` on 8 processors and on 1, and a ThreadSanitizer build once.

## TechEmpower's seven calls

State: not built. `techempower.md` is the contract. The calls lie in a file of their own,
`techempower.hpp`, and their routes stand beside the shop's in one table, without a token.

| Call | On vtr today | What is missing |
|---|---|---|
| `/plaintext`, `/json` | a handler of one line each; `http` sends `Server: vtr` and `Date` | nothing |
| `/db` | `database.one<world>` | nothing |
| `/queries` | one `one<world>` for each id, all on their way at once, each answered by itself as the contract wants | `when_all` over a number that is known at run time (open in the phase file, `coro`). Without it a scope with a task for each row |
| `/updates` | the same, then `renew` with two spans, as the shop's order does. Different ids: draw again what was drawn | the same |
| `/fortunes` | `all<fortune>` into the arena, one row more, a sort by bytes | **a template that escapes.** `web::html` takes a finished text |
| `/cached-queries` | nothing | **a cache in the program**, with a limit and a way to choose what goes. The contract forbids a map |

**The template.** The text is a literal that the compiler reads, as a statement of
`postgres` is, and `{name}` is a member of the row:

```cpp
constexpr web::markup<"<tr><td>{id}</td><td>{message}</td></tr>"> row;
```

It always escapes `& < > " '`; there is no way to say "do not". Where escaping does not
help (in a tag's name, an attribute without quotes, `href`, `style`, `script`) a `{name}`
does not compile. No loops and no conditions in the text: the program has those, and puts
one piece after another into the arena. A home of its own in `web`, so that `hello_web`
stays at +0. ASP.NET Core's shop has Razor here; Tokio's gets `askama`.

**The cache.** A new library in `libraries/core`, since any program can use it: a bounded
number of entries, each with a cost and perhaps an end, one owner, no lock. On every core
its own, so 10,000 rows lie there 8 times (400 KB each, a guess); the others have one for all
threads. A core that lacks a row asks PostgreSQL for it, so the first seconds have 8 times
as many statements, which the warm-up covers. What goes is chosen by an algorithm to be
settled by hit rates over drawn and recorded keys, not by taste. Who needs it beside this
call: a page's parts that are dear to make, names that were looked up.

**Order.** The first five calls and `when_all`; then the template with `/fortunes`; then
the cache with `/cached-queries`. Until the last two are there, `/fortunes` and
`/cached-queries` are 404, and no page compares vtr in them. Both are new public
interfaces, so each has its page of wrong calls (`vtr-worker.md`, "A design for a user who
is no expert") before its code. The main line of a comparison is `/db`, which needs
neither.

To look at on the way: 7 routes more in the one table (its compile time before and after),
500 answers of one request in the arena, 16 requests at once on a connection for
`/plaintext`.

## The first step

One core, HTTP/1.1 plain (`--listen`) and by TLS (`--listen-tls`), then
`conformance.py`. `/` and unknown paths are the refusal form's 404 without a token.

To find out at the first build, each a line for `build/more.md` when it costs code:
a time as a JSON member; 400 for a capture that is no number (else 404); two ports; the
command line; body of a login longer than allowed; the size and the compile time of the
route table (for the one matcher).
