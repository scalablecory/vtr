# The shop: one REST application, written once for each platform

What the servers of the benchmark suite (decision 0285, phase 12r) all do, exactly enough
that three people who never talk write the same thing. A small online shop: people look at
products, order some, and look at their orders.

Version 1, since the first server passed the conformance test (`conformance.py`). A change
is a new version, and results of two versions are not compared.

A second part, `techempower.md`, has seven more calls that each server answers beside
these, for readers who know TechEmpower's tests. It changes nothing here.

## The eight calls

| | Call | Answer | Database work |
|---|---|---|---|
| 1 | `POST /login` `{"email":"...","password":"..."}` | 200 `{"token":"...","expires_at":"..."}` | read, a password hash, insert |
| 2 | `POST /logout` | 204, no body | delete |
| 3 | `GET /me` | 200 `{"id":7,"name":"...","email":"..."}` | none beyond the token |
| 4 | `GET /products?category=3&after=0` | 200 `{"products":[{"id":..,"name":"..","price_cents":..,"stock":..}],"next":1523}` | 20 rows by an index |
| 5 | `GET /products/{id}` | 200 `{"id":..,"name":"..","description":"..","price_cents":..,"stock":..}` | one row |
| 6 | `POST /orders` `{"lines":[{"product_id":5,"quantity":2}]}` | 201 with `Location: /orders/{id}` and the order as call 8 gives it | a transaction |
| 7 | `GET /orders` | 200 `{"orders":[{"id":..,"placed_at":"..","total_cents":..}]}`, the newest 20 | 20 rows by an index |
| 8 | `GET /orders/{id}` | 200 `{"id":..,"placed_at":"..","total_cents":..,"lines":[{"product_id":..,"name":"..","quantity":..,"price_cents":..}]}` | a join |

Calls 2 to 8 need `Authorization: Bearer <token>`.

- `after` may be left out and is then 0. `next` is the last id of a full page, and `null`
  when fewer than 20 came.
- An order has 1 to 10 lines, each product at most once, each quantity 1 to 100. Its lines
  are answered in the order of their product ids.
- An id is a whole number from 1 to 2^53 - 1, a category one from 1 to 2^31 - 1, and
  `after` one from 0 to 2^53 - 1. A category that no product has is an empty page. Neither
  comes twice in a query.
- An email has no NUL character. An empty password is a wrong one.
- A request's body comes with `Content-Type: application/json`. A member of it that the
  table does not name is ignored, and a number in quotes is not a number.
- The token is looked at before the rest of the request: without a good one a call answers
  401, whatever else is wrong. A path that is no call answers 404, with or without one.
  What `/` answers, and whether a call's path with one more slash at its end is still that
  call, is the platform's own affair, and no scenario asks it.
- A server may refuse a request whose `Host` is neither an address of this machine nor a
  name that it was told, in its own words. vtr does, with 421. Whoever asks names the
  address that it asks.

## Failures

The body is `{"error":"<word>"}`.

| Status | Word | When |
|---|---|---|
| 400 | `bad_request` | JSON, a member, a number or a query that is not as above |
| 401 | `not_signed_in` | no token, or one that nobody has or that has expired; with `WWW-Authenticate: Bearer` |
| 401 | `wrong_email_or_password` | call 1; an email that nobody has costs the same password hash |
| 404 | `not_found` | no such product, no such order, an order of somebody else, no such path |
| 409 | `not_available` | a product of the order does not exist or has too little stock; nothing is changed |
| 413 | `too_large` | a body over the limit below |
| 503 | `busy` | the server could not do it now, the database being away among the reasons |

What a server says to a known path with another method, or to a body without its type, is
the platform's own.

## Bytes

- JSON in UTF-8, members in the order above, no spaces or line breaks. So the bodies of
  all servers are the same bytes, but for tokens, new ids and times. Of the characters in
  the data only `"` and `\` are escaped; `é`, `漆`, `&` and `<` are sent as they are.
  Control characters are escaped, each in one of JSON's ways.
- Money is a whole number of cents. Ids are positive and below 2^53. Times are UTC to the
  second: `2026-12-28T17:47:27Z`.
- `Content-Type: application/json`; `; charset=utf-8` behind it is allowed. `Date` is
  sent. Other fields are the platform's own, and the result page says how many bytes a
  head has.
- No compression, no log line for each request.

## Tokens

- A token is 32 random bytes as base64url without padding, 43 characters. It is good for
  30 days.
- Neither PostgreSQL nor memcached holds a token, only its SHA-256 (of the 43 characters),
  so that who reads them cannot sign in.
- The key in memcached is `session:` and the hash in lower-case hex. The value is four
  lines: the customer's id, the time of expiry in Unix seconds, the email, the name. It
  is kept for 150 to 300 seconds, a number drawn anew for each time, or until the token
  expires if that is sooner. With 300 for all, sessions that came together also end
  together, again and again, and PostgreSQL gets all their look-ups at once.

Each call with a token, in this order:

1. Ask memcached. A value whose time has not passed is the answer. Each request asks for
   itself: nobody keeps an answer for the next one, and requests with the same token that
   come at the same moment do not share one look-up. That would be honest, and it is
   another amount of work: the load tool counts the look-ups.
2. Else ask PostgreSQL (`session`). A row is put into memcached, and that is awaited.
3. No row: 401. That there was none is not kept.

A memcached that does not answer is a miss, not a failure, also for calls 1 and 2; it is
waited for at most 1 second for each command. Once it answers again it is asked again
within 5 seconds: else a full server, whose commands take that long too, would leave its
work to PostgreSQL. Call 1 puts the new session
into memcached too. Call 2 deletes the row first, then the key. A look-up that crosses a
logout can keep the token good for 300 seconds more; the short time is there for that.
vtr's client closes that gap, since it fills by token (decision 0288), and the clients of
the other two have no such call. A look-up costs the same commands on all three; vtr's
call 1 asks before it fills, which is one command more.

## Passwords

Argon2id, version 19, 19,456 KiB, 2 passes, 1 lane, 16 bytes of salt, 32 of result, kept
as a PHC line (`$argon2id$v=19$m=19456,t=2,p=1$...`). It is what
`libraries/security/passwords` makes with `small_machine()`. The other requests go on
while a password is hashed; how is each platform's own affair.

## Schema

```sql
create table customers (
  id            bigint generated always as identity primary key,
  email         text not null unique,
  name          text not null,
  password_line text not null
);
create table sessions (
  token_hash  bytea primary key,
  customer_id bigint not null references customers,
  expires_at  timestamptz not null
);
create table products (
  id          bigint generated always as identity primary key,
  category    int not null,
  name        text not null,
  description text not null,
  price_cents int not null,
  stock       int not null check (stock >= 0)
);
create index products_by_category on products (category, id);
create table orders (
  id          bigint generated always as identity primary key,
  customer_id bigint not null references customers,
  placed_at   timestamptz not null default now(),
  total_cents bigint not null
);
create index orders_by_customer on orders (customer_id, id desc);
create table order_lines (
  order_id    bigint not null references orders,
  product_id  bigint not null references products,
  quantity    int not null,
  price_cents int not null,
  primary key (order_id, product_id)
);
```

## Statements

Every server sends these texts, as prepared statements that a connection keeps. It sends
no others while it serves.

```sql
-- customer (call 1)
select id, name, password_line from customers where email = $1;
-- sign_in (call 1)
insert into sessions (token_hash, customer_id, expires_at) values ($1, $2, $3);
-- session (calls 2 to 8, after a miss)
select c.id, c.email, c.name, s.expires_at
  from sessions s join customers c on c.id = s.customer_id
 where s.token_hash = $1 and s.expires_at > now();
-- sign_out (call 2)
delete from sessions where token_hash = $1;
-- products (call 4)
select id, name, price_cents, stock from products
 where category = $1 and id > $2 order by id limit 20;
-- product (call 5)
select id, name, description, price_cents, stock from products where id = $1;
-- orders (call 7)
select id, placed_at, total_cents from orders
 where customer_id = $1 order by id desc limit 20;
-- order (call 8)
select o.id, o.placed_at, o.total_cents, l.product_id, p.name, l.quantity, l.price_cents
  from orders o join order_lines l on l.order_id = o.id join products p on p.id = l.product_id
 where o.id = $1 and o.customer_id = $2 order by l.product_id;
```

Call 6 is one transaction at PostgreSQL's usual level, read committed:

```sql
begin;
-- lock: always in the order of the ids, so that two orders never wait for each other
select id from products where id = any($1::bigint[]) order by id for update;
-- take
update products p set stock = p.stock - w.quantity
  from unnest($1::bigint[], $2::int[]) as w(product_id, quantity)
 where p.id = w.product_id and p.stock >= w.quantity
 returning p.id, p.name, p.price_cents;
-- fewer rows than lines: rollback, and 409. Else
-- place
with placed as (
  insert into orders (customer_id, total_cents) values ($1, $2) returning id, placed_at
), kept as (
  insert into order_lines (order_id, product_id, quantity, price_cents)
  select placed.id, l.* from placed, unnest($3::bigint[], $4::int[], $5::int[]) as l
)
select id, placed_at from placed;
commit;
```

Statements that do not need each other's answers go out together: `begin`, `lock` and
`take`, then `place` and `commit`. So a call waits for PostgreSQL at most this often, once
its statements are prepared and its token is in memcached:

| Calls | Round trips |
|---|---|
| 3 | 0 |
| 2, 4, 5, 7, 8 | 1 |
| 1, 6 | 2 |

A token that memcached does not have costs one more. The conformance test measures it,
with a relay that holds back what PostgreSQL answers, and prints what each server needs.

A server changes none of PostgreSQL's settings, neither by a statement nor when it
connects. `synchronous_commit` above all stays `on`, as PostgreSQL has it: an order that
was answered is on the disk. The conformance test looks for that after each of 20 orders
and 20 sign-ins.

## Limits that all servers share

| | Default | Why |
|---|---|---|
| connections to PostgreSQL, for the whole server | at most 100, or one for each processor when a server has more than 100; within that, each server's own best number, which the run sets | PostgreSQL has a process for each, and 100 is its own default. vtr's cores share no connection, so each needs one. One small number for all would favor a client that sends many statements over one connection |
| connections to memcached | at most 1,024 | memcached's own default |
| largest request body | 16 KiB | ten lines of an order are far below it |
| connections and requests | none | nobody configured one |
| a connection of HTTP/1.1 on which no request comes | closed after 120 s | one time for all; Tokio has none of its own, Kestrel's is 130 s and vtr's 30 s. A client that rests longer connects again, which costs a handshake |
| connections that wait to be accepted, at each TCP port | 4,096 | Linux's own limit (`somaxconn`). With 128, Tokio's default, a client that opens thousands at once waits a second for half of them. On Windows `listen` gets -4096 (winsock's `SOMAXCONN_HINT`): with 4096, or its own `SOMAXCONN`, 200 of 1,000 found room (measured 2026-12-29) |
| requests at once on one connection of HTTP/2 or HTTP/3 | 100 | Kestrel's default; the load tool stays within it |
| receive buffer of the UDP port | 4 MiB asked for | one socket receives for all connections. The system gives no more than `rmem_max`; the page says what it gave |
| TLS | TLS_AES_128_GCM_SHA256 and X25519 | the load tool offers these alone, which decides it for every server. Browsers mostly choose X25519MLKEM768 today, so the page's handshakes are cheaper than theirs |

Both are reached over plain TCP; PostgreSQL asks for the password by SCRAM-SHA-256.

How long a call may wait for a free connection to PostgreSQL is no rule here: 30 s at vtr
and 15 s at ASP.NET Core, the defaults of their libraries, and 15 s at Tokio, set by the
shop, since its pool has no limit of its own.

## A ninth call, for the tool alone

`GET /counters`, without a token, asked before and after a run. During one the load tool
asks it alone, twice, of a server without an operating system, for `busy_ns`:
`{"postgres":{"open":8,"behind":0,"waited":0,"waited_ns":0},"memcached":{"open":8,"behind":0,"waited":0,"waited_ns":0},"busy_ns":[]}`.

- `open`: connections now. `behind`: requests to it, since the start, that were sent on a
  connection which still owed an answer to another call, also when nobody waits for that
  answer any more. Each counts once, however many are before it. What one transaction
  sends together does not count, nor has a connection any that serves one call at a time.
  `waited`: those that had to wait for a connection first, one that is just being made
  among them, and `waited_ns` how long all of these waited together. A connection that is
  being made is not `open` yet, and a call that still waits is not in `waited` yet; so the
  tool asks when no request is under way.
- A number that a platform's client does not tell is `null`, and the result page says so.
- `busy_ns`: for each core of a server without an operating system the pair
  `[busy, elapsed]` in nanoseconds since its start, all of one moment:
  `[[4000,10000],[0,10000]]` are two cores, of which one computed for 40 % of the time.
  Busy is what is not spent asleep, so interrupts of a core that is awake count, and so
  does time that a hypervisor takes from it. Empty for the other servers, whose system is
  asked instead.
- `machine`: only such a server has it, and none needs to. What its cores did since its
  start, core 0 first: `{"frames_between_cores":0,"cores":[{"connections":17,"passes":9,
  "sleeps":4,"interrupts":5,"frames_received":30,"frames_sent":29}]}`. `connections` are
  those of TCP that are open on the core at that moment, with its own to the databases;
  `passes` how often its loop went round, and `sleeps` how often it slept. `frames_between_cores`
  came to one core and were for another. The other cores' numbers are up to some 10 ms
  older than those of the core that answers.

## How a server starts

`SERVER --listen 127.0.0.1:8080 --postgres 127.0.0.1:5432 --memcached 127.0.0.1:11211
--connections 100`, the last being the most that it opens to PostgreSQL. User, password
and database are `shop`. It uses the processors that it was started with, and ends at
SIGTERM or Ctrl-C, on Windows at Ctrl+Break.

The address of `--listen` speaks HTTP/1.1. The same calls are answered at two more:

- `--listen-tls 127.0.0.1:8443 --certificate FILE --key FILE`, both files PEM: by TLS 1.3
  alone, HTTP/1.1 and HTTP/2, as the client asks for by ALPN, and HTTP/3 at the UDP port of
  the same number.
- `--listen-h2c 127.0.0.1:8081`: HTTP/2 without TLS, for a client that knows it beforehand
  (RFC 9113 3.3); a server may answer HTTP/1.1 there too. It has a port of its own, since
  without TLS not every server can tell which version a client speaks.

## The data at the start

Made by the database from the formulas in `data.sql`, so that it is the same everywhere
without a large file; `database.py` runs them:

- 10,000 products in 20 categories, with descriptions of 400 characters and 1,000,000,000
  of each in stock, but product 10,000, which has none (for the 409);
- 10,000 customers, `customer<n>@shop.test`, whose password is `password-<n mod 10>`. The
  10 password lines stand in `data.sql`, since only a program can make them;
- 200,000 orders of 3 lines, 20 for each customer: as many as call 7 answers, so its
  answers do not grow while a run places orders, which would give a faster server more
  to do for each request;
- one session for each customer, whose token is the base64url of
  `SHA-256("bench-session-<n>")`, so that a load needs no 10,000 logins first. The warm-up
  brings these into memcached;
- 20 more for each customer, 200,000, of `"bench-cold-<n>"`, which it does not bring
  there.

These secrets are public. The database holds nothing else and listens where only the
machines of a benchmark reach it. Each measured run starts from a fresh copy of it.

## What is asked for

`browse`, the usual load: of 100 requests 40 are call 4, 30 call 5, 10 call 3, 8 call 7, 7
call 8 and 5 call 6, on random customers and products from a fixed seed. Each call can
also be measured alone, login too.

**The main line of a comparison** is the requests a second of `browse`, without a rate.
It is named here before the first measurement, so `compare.py` judges it by itself: with
17 lines judged together, the clearest of them by chance is clearer, and it takes more
starts to see the same difference. All other lines are judged together.

5 of 100 requests, whatever their call, carry a cold session, each used once, so that
memcached does not have it and PostgreSQL is asked. Which is the next one is kept in a
file beside the database (`run/cold`), from which every run takes its own, also two at the
same time or one that is broken off. memcached's own count of what was stored is on
the page, and is compared with the number of cold sessions that were sent and of logins.
Its count of misses would not do: a look-up that is also a claim to fill (decision 0288)
counts as a hit. A run that would need more of
them than are left is refused, and one without a rate ends when they are used up.

A long run gets as many as it needs from the start: `database.py --sessions N` goes on
with the formula, on the fresh copy. An hour of 20,000 requests a second uses 3.6 million,
which take 2 minutes and 550 MB (30 us and 153 bytes each). The customers do not sign in
for new ones instead: that would be 1,000 password hashes a second, the work of 20
processors, and no longer this load. With so many the table of sessions is larger than
PostgreSQL's 256 MB of buffers, so a long run is compared with runs of the same `N` alone.

After each run the database is asked what became of the work: as many new orders, order
lines and sessions as the right answers said, fewer sessions by those that signed out,
from the stock what the new orders have, their totals and prices, and their customers'
numbers, added up. A difference makes the run a failed one. So a server that answers well
and keeps nothing gets no number. What an answer can hide from that is tried by the
conformance test, which the baseline runs before it measures. memcached's own count of
what it was asked for shows a server that looks for sessions in its own memory.

`browse-login` is `browse` with a login in every 1,000 requests. One password hash takes
about 20 ms of a processor, some hundred times a small answer: in every 100 requests it
would be most of the work.

## What is the same, and what is each platform's own

The question for a doubt: would somebody who runs this in production write it so?

The owner, 2026-12-29: "The Tokio and ASP servers should be written with high perf
idiomatic design that those projects would consider a fair implementation."

Claude's reading: the judge is a maintainer of axum and tokio-postgres, or of ASP.NET Core
and Npgsql. Where a platform's idiom differs from what the other servers do, the idiom
wins, as long as the answers and the work in the databases stay the same.

| Must be the same | Is each platform's own |
|---|---|
| this contract, the statements, the number of transactions | the web framework, the JSON library, the clients of the database and the cache |
| the limits above, the password's cost | threads, memory allocator, garbage collector, as the platform's guide for production says |
| the certificate (ECDSA P-256), TLS 1.3, and the cipher and key exchange above | the TLS library |
| an optimized build | how the build is optimized, by documented options |

Nobody keeps products or orders in the server, sends an answer that was made before its
request, leaves out a check of the input, or has a branch for the benchmark. A tuning that
helps one server is looked for in the others too, and is written down with its number.
