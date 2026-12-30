# TechEmpower's tests, beside the shop

A second part of the suite's contract (`contract.md` is the first): the seven tests by
which readers compare web frameworks, on the shop's servers, ports and database. The rules
are [the project's
own](https://github.com/TechEmpower/FrameworkBenchmarks/wiki/Project-Information-Framework-Tests-Overview),
read at the source on 2026-12-28. The project ended in March 2026, so nobody checks our
numbers but we: **they are our own runs of its tests, and are never called TechEmpower
results.**

PostgreSQL has other settings for these tests than for the shop ("Its PostgreSQL").

A server says what the shop's does unless this page says otherwise: the same limits, the
same failures (503 `busy` when PostgreSQL is away), at every port and over each version of
HTTP. No call has a token.

## The calls

| Call | Answer |
|---|---|
| `GET /plaintext` | `Hello, World!` as `text/plain`, with or without a charset |
| `GET /json` | `{"message":"Hello, World!"}` |
| `GET /db` | one row of `world` whose id was drawn: `{"id":3217,"randomNumber":2149}` |
| `GET /queries?queries=20` | a list of so many rows of `world`, drawn one by one |
| `GET /updates?queries=20` | as many rows, each read, given a new number and written back; the list has the new numbers |
| `GET /cached-queries?count=100` | as many rows of `cachedworld`, from a cache in the server |
| `GET /fortunes` | the page below |

- `queries` and `count` are from 1 to 500. One that is missing, no whole number or less
  than 1 counts as 1, and one over 500 as 500.
- Ids and new numbers are drawn from 1 to 10,000, each alike, for each request. The ids of
  one `/updates` are all different, so that what it answers is what is kept.
- Each answer has `Server` (whatever is normal for the platform, and there is one if the
  platform sends none), `Date`, and a length or chunks. None is compressed.
- JSON is written as in the shop. A row is an object made from what the database sent and
  serialized for each request; so is the object of `/json`.
- The text of `/plaintext` may be one buffer for all requests; the head around it is made
  for each.

## What a server must not do

- Keep a row of `world` or `fortune` from one request for another.
- Read several rows of `world` with one statement: each is a `select` of its own. They may
  go out together, as the rules allow since they allow pipelining, with a Sync between
  each two (PostgreSQL's protocol), so that one that fails does not end the others.
- Write the same new number into all rows, or answer before PostgreSQL says that they are
  written.
- Use a plain map as the cache of `/cached-queries`. It is a cache library that people of
  the platform use, with a limit of its size and a way to choose what goes; what it lacks
  is read from `cachedworld`, with a statement for each row.
  **vtr breaks this rule**: it has no cache library yet (decision 0291). Its cache is the
  server's own (`servers/vtr/cached.hpp`) and fits this very test. So the page marks its
  number NOT TO COMPARE, and gives no verdict on it.
- Ask PostgreSQL to sort the fortunes, or make the list as long as it knows the table is.
- Build the page of `/fortunes` without a template, or trust a message.

ASP.NET Core's program has Dapper, a small ORM, as its entry at TechEmpower does (decision
0285 item 2), but for the reads of `/queries` and `/updates`. vtr and Tokio have none,
which TechEmpower called "raw", and the page says which is which.

On reads that go out together the project's rules say (general requirement 7): "If using
PostgreSQL's extended query protocol, each query must be separated by a Sync message."

## The programs

vtr's shop answers these calls too. The other two servers have a program of their own for
them, after the project's own entries at revision
57d92fbec6f8fd7431bc77326dd0484e60c96e20 (2026-03-23), so that each is what its people
chose for these tests. The shop has none of their settings.

| | ASP.NET Core | Tokio |
|---|---|---|
| Entry | `frameworks/CSharp/aspnetcore/src/Minimal`. Its other one, Platform, answers without routes and is faster | `frameworks/Rust/axum`, its programs `axum`, `axum-pg` and, for the cache, `axum-sqlx` |
| Taken from it | Npgsql 10.0.0, Dapper 2.1.66, RazorSlices 0.9.5 with its encoder, no logging, its connection string but for multiplexing (below), its 18 connections and the three settings of .NET (`environment.json`) | a runtime of one thread for each processor, one connection to PostgreSQL for each, `pipeline_flush` for every call, yarte 0.15.7, quick_cache, `target-cpu=native` |
| Different here | `/queries` and the reads of `/updates` go out together, with a Sync behind each and by Npgsql alone, since Dapper has nothing for this; the entry waits for each. `/cached-queries` is Platform's, with a limit of the cache's size; a statement is prepared at its first use; no connection is reset between two requests (`No Reset On Close`), as with multiplexing; .NET itself goes with the program on Linux | newer versions of the same crates; `/cached-queries` too has a runtime for each processor, where `axum-sqlx` has one for all, and tokio-postgres; twice the rows as the limit of the cache, since quick_cache divides it unevenly and would drop some |

Both have this page's `renew`, its failures, the shop's limits, and the shop's ways other
than HTTP/1.1, which no entry has. vtr's build for these rows is for the same processor
(`-march=native`, the presets `linux-clang-native` and `windows-clang-native`), as .NET's
compiler does by itself.

- **Tokio's threads share the port and nothing else on Linux**: the system gives each
  connection to one of them for good (`SO_REUSEPORT`), and a thread with little to do
  takes no work from another. Over HTTP/3 a client whose address changes on its way loses
  its connection, since the system may then choose another thread. Windows cannot share a
  port so, and there the program has one runtime with a thread for each processor that it
  is given: an ordinary server on Tokio, not the entry's design.
- **ASP.NET Core's program has no multiplexing**, Npgsql's way to send the statements of
  many requests over one connection. With the entry's own code and setting some requests
  were never answered here: 1 of 5 runs of `/queries` and 2 of 5 of `/updates` stopped
  short of their 25,600 requests, and in later runs a minute passed without an answer.
  Without it every run ended. That was on 2026-12-29 with Npgsql 10.0.0, .NET 10.0.16 and
  PostgreSQL 16, 64 clients, on three busy processors of a Ryzen 9 5950X under WSL 2; it
  says nothing about how often it happens elsewhere. Npgsql's maintainers have removed the
  feature for 11.0
  ([issue 6449](https://github.com/npgsql/npgsql/issues/6449)).
- **RazorSlices with the entry's encoder** sends Latin letters without accents, Hiragana
  and Katakana as they are, and others as numbers, which a browser shows alike.
- **A cache may be filled when the server starts**, with one statement for all of
  `cachedworld`. What it lacks later is still read by `cached`.

## The page of `/fortunes`

`text/html; charset=utf-8`. All rows of `fortune`, and one more that is made in the
request, with the id 0 and `Additional fortune added at request time.`, sorted by the
bytes of the message:

```html
<!DOCTYPE html><html><head><title>Fortunes</title></head><body><table><tr><th>id</th><th>message</th></tr><tr><td>11</td><td>&lt;script&gt;alert(...)</td></tr>...</table></body></html>
```

No white space is between the elements. Which of its ways to escape a character a
platform takes is its own affair, but Japanese kana are sent as they are.

## Schema

```sql
create table world (id int primary key, randomnumber int not null);
create table cachedworld (id int primary key, randomnumber int not null);
create table fortune (id int primary key, message varchar(2048) not null);
```

`techempower.sql` fills them: 10,000 rows in each of the first two, and twelve fortunes.

## Statements

As in the shop: these texts, prepared, and no others once the server answers.

```sql
-- world (/db, /queries, /updates)
select id, randomnumber from world where id = $1;

-- renew (/updates)
with locked as (
  select id from world where id = any($1::int[]) order by id for no key update
)
update world w set randomnumber = n.number
  from unnest($1::int[], $2::int[]) as n(id, number) join locked using (id)
 where w.id = n.id;

-- cached (/cached-queries)
select id, randomnumber from cachedworld where id = $1;

-- fortunes (/fortunes)
select id, message from fortune;
```

`renew` locks its rows in the order of their ids before it writes them, as the shop's
`take` does. Ids that the server has sorted are not enough: PostgreSQL may join in another
order, and of 800 updates of 100 rows by 32 clients seven then waited for each other until
it ended one of them, after a second. The lock costs an update of 20 rows about a tenth of
its time, the same for every server.

| Calls | Waits for PostgreSQL at most |
|---|---|
| `/plaintext`, `/json`, `/cached-queries` once its rows are in the cache | 0 |
| `/db`, `/queries`, `/fortunes` | 1 |
| `/updates` | 2 |

Also when four ask for 500 rows at once, each of them.

## What is asked for

| Test | Connections | `queries` or `count` |
|---|---|---|
| `/json`, `/db`, `/fortunes` | 16, 32, 64, 128, 256, 512 | |
| `/queries`, `/updates` | 512 | 1, 5, 10, 15, 20 |
| `/cached-queries` | 256 | 1, 10, 20, 50, 100 |
| `/plaintext` | 256, 1,024, 4,096, 16,384, each with 16 requests at once | |

These are TechEmpower's, over HTTP/1.1; the suite also takes them over the other versions,
which the project never did. The 16 requests at once are not in the rules but in its load
script (`toolset/test_types/plaintext/plaintext.py`).

**The main line of a comparison** is the requests a second of `/db`, without a rate, named
before the first measurement: a small answer that needs the database, as most requests of
real sites do, and all three servers have it. Where a page has it at several numbers of
connections, these lines are judged together and apart from all others (`contract.md`).

## Its PostgreSQL

For these tests PostgreSQL has TechEmpower's settings, for all servers alike
(`database.py --techempower`): those of `toolset/databases/postgres/postgresql.conf` at
the revision above. The page says so, and that an update is answered **before the disk has
it** (`synchronous_commit = off`), so a power cut could lose the last ones. The shop's
rows keep PostgreSQL's own way, since an order that was answered has to be kept.

Of that file these are left out:

| Setting there | Here | Why |
|---|---|---|
| `listen_addresses = '*'` | `127.0.0.1`, and the address of their machine for servers on Windows | all runs on one computer, and nobody else is to reach it |
| `io_workers`, a quarter of its processors | none | PostgreSQL 18 brought it, and here it is 16 |

What its Docker image adds is not taken either: `kernel.shmmax` and `kernel.shmall` are
settings of the whole computer, and PostgreSQL starts without them. `jit` is off here and
on there, by PostgreSQL's own default; these statements cost far less than what it begins
at.

**Tokio has its entry's own number of connections**, one for each processor. For ASP.NET
Core and vtr a search over these database calls is to find it, by one rule for both and
with 18 and 100 in its list. ASP.NET Core's entry has 18, but with multiplexing, by which
many requests share a connection; without it no more requests than that are in PostgreSQL
at once. 100 is Npgsql's default. Until the search has run, ASP.NET Core starts with 18
and vtr with the shop's number, only to see that the rows work: no number counts before.

## What differs from the project's own runs

The page says these, since each moves the numbers:

- It had PostgreSQL 18; here it is 16, with the settings of the section above.
- Its server, database and load came from three machines.

hyper calls `pipeline_flush` experimental: the answers to requests that came together
leave together. Tokio's program for these tests always has it, as the entry does.
