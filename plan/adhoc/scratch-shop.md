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

First step: one core, HTTP/1.1 plain (`--listen`) and by TLS (`--listen-tls`), then
`conformance.py`. `/` and unknown paths are the refusal form's 404 without a token.

To find out at the first build, each a line for `build/more.md` when it costs code:
a time as a JSON member; 400 for a capture that is no number (else 404); two ports; the
command line; body of a login longer than allowed; the size and the compile time of the
route table (for the one matcher).
