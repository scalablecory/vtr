# TechEmpower's tests, beside the shop

A second part of the suite's contract (`contract.md` is the first): the seven tests by
which readers compare web frameworks, on the shop's servers, ports and database. The rules
are [the project's
own](https://github.com/TechEmpower/FrameworkBenchmarks/wiki/Project-Information-Framework-Tests-Overview),
read at the source on 2026-12-28. The project ended in March 2026, so nobody checks our
numbers but we: **they are our own runs of its tests, and are never called TechEmpower
results.**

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
- Write the same new number into all rows, or answer before the rows are written.
- Use a plain map as the cache of `/cached-queries`. It is a cache library that people of
  the platform use, with a limit of its size and a way to choose what goes; what it lacks
  is read from `cachedworld`, with a statement for each row.
- Ask PostgreSQL to sort the fortunes, or make the list as long as it knows the table is.
- Build the page of `/fortunes` without a template, or trust a message.

No server has an ORM (decision 0285 item 2), so all of this is what TechEmpower called
"raw". A plan for its other class would need one on every side.

## The page of `/fortunes`

`text/html; charset=utf-8`. All rows of `fortune`, and one more that is made in the
request, with the id 0 and `Additional fortune added at request time.`, sorted by the
bytes of the message:

```html
<!DOCTYPE html><html><head><title>Fortunes</title></head><body><table><tr><th>id</th><th>message</th></tr><tr><td>11</td><td>&lt;script&gt;alert(...)</td></tr>...</table></body></html>
```

No white space is between the elements. Which of its ways to escape a character a
platform takes is its own affair, but letters of other languages are sent as they are,
since all pages of our time are.

## Schema

```sql
create table world (id int primary key, randomnumber int not null);
create table cachedworld (id int primary key, randomnumber int not null);
create table fortune (id int primary key, message varchar(2048) not null);
```

`techempower.sql` fills them: 10,000 rows in each of the first two, and twelve fortunes.

## Statements

As in the shop: these texts, prepared, and no others.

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

## What differs from the project's own runs

The page says these, since each moves the numbers:

- Its PostgreSQL answered an update before the disk had it (`synchronous_commit = off`,
  `wal_level = minimal`); the suite's waits, as a shop's has to. So `/updates` is slower
  here than in its rounds, for every server alike.
- It let a server open up to 2,000 connections to PostgreSQL; here all have at most 100.
- Its server, database and load came from three machines.

For `/plaintext` alone the shop on Tokio is started with `--pipeline-flush`, so that the
answers to 16 requests at once leave together. hyper calls that option experimental, so no
other row has it, and the row of `/plaintext` names it.
