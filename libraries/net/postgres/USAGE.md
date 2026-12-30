# postgres: ask a PostgreSQL database from a coroutine

A web server answers a thousand requests at once, and each of them asks the database. A
thousand connections are more than PostgreSQL takes, and a thread for each question is
what a coroutine was to do away with. Here a question is one line,
`co_await shop.one<lamp>("select ...", id)`: it shares a few connections with all others,
and its answer is your own `struct`. If your program
asks one thing at a time and links libpq already, that does the same and more: TLS,
`copy`, notifications.

It runs on Linux with io_uring and on Windows. The way to the server is not encrypted yet:
use it on the machine itself or in a network that is yours.

## A first program

A shop's lamps, and a sale: the lamps leave the stock and the bill is written, or neither.
`main` reads what is asked for, and shows what was thrown:

<!-- example: examples/lamp_shop.cpp -->
```cpp
// Shows the lamps of a shop, or sells some.
#include "lamp_shop.hpp"

#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vtr/core/output.hpp>
#include <vtr/net/system_network.hpp>

// The whole word as a number of at least 1, or 0.
int number(const char* word) {
  int value = 0;
  const char* const end = word + std::strlen(word);
  const auto [last, wrong] = std::from_chars(word, end, value);
  return wrong == std::errc{} && last == end && value > 0 ? value : 0;
}

// What was asked for: a lamp of number 0 is none.
struct order {
  int lamp = 0, pieces = 0;
  const char* customer = "";
};

task<bool> serve(auto& net, postgres::database_config where, order wanted) {
  postgres::database shop(net, where);
  if (wanted.lamp == 0)
    co_return co_await show_lamps(shop);
  co_return co_await sell(shop, wanted.lamp, wanted.pieces, wanted.customer);
}

int main(int argc, char** argv) try {
  const char* const password = std::getenv("LAMP_SHOP_PASSWORD"); // others can see argv
  order wanted;
  if (argc == 6 && std::string_view(argv[2]) == "sell")
    wanted = {number(argv[3]), number(argv[4]), argv[5]};
  if (password == nullptr || (argc != 2 && (wanted.lamp == 0 || wanted.pieces == 0)))
    return std::puts("usage: LAMP_SHOP_PASSWORD=... lamp_shop USER@HOST/DATABASE "
                     "[sell LAMP PIECES CUSTOMER]"),
           1;
  const bool good = net::run(
      [&](auto& net) { return serve(net, {.address = argv[1], .password = password}, wanted); });
  return end_of_output(good ? 0 : 1);
} catch (const failure& e) {
  std::println(stderr, "{}", e.what());
  return 1;
}
```

The questions stand in a header, so that a test can have them too:

<!-- example: examples/lamp_shop.hpp -->
```cpp
// What a shop has and what it sells, in a PostgreSQL database: what lamp_shop.cpp does with a real
// server, and lamp_shop_test.cpp with one that it makes up.
#pragma once

#include <cstdint>
#include <print>
#include <string_view>
#include <vtr/postgres/database.hpp>

using namespace vtr;

// A row, by the names of its columns.
struct lamp {
  std::int64_t id;
  std::string_view name;
  std::int32_t euros;
  std::int32_t stock;
};

inline constexpr char all_lamps[] = "select id, name, euros, stock from lamps order by id";
inline constexpr char take_from_stock[] = "update lamps set stock = stock - $2 "
                                          "where id = $1 and stock >= $2 returning stock";
inline constexpr char write_bill[] = "insert into bills (lamp, pieces, customer) "
                                     "values ($1, $2, $3) returning id";

inline task<bool> show_lamps(postgres::database& shop) {
  const auto lamps = co_await shop.all<lamp>(all_lamps);
  for (const lamp& each : lamps)
    std::println("{}  {:<12}{:>4} EUR {:>3} left", each.id, each.name, each.euros, each.stock);
  co_return true;
}

// Both happen, the lamps leave the stock and the bill is written, or neither.
inline task<bool> sell(postgres::database& shop, std::int64_t id, std::int32_t pieces,
                       std::string_view customer) {
  auto sale = co_await shop.begin();
  const auto left = co_await sale.one<std::int32_t>(take_from_stock, id, pieces);
  if (!left) {
    std::println("there are not {} of those", pieces);
    co_return false; // `sale` goes, and with it all that it did
  }
  const auto bill = co_await sale.one<std::int64_t>(write_bill, id, pieces, customer);
  co_await sale.commit();
  std::println("bill {} for {}, {} left", *bill, customer, *left);
  co_return true;
}
```

<!-- output: examples/lamp_shop.out -->
```text
$ lamp_shop shop@localhost/shop
1  desk lamp     35 EUR   5 left
2  floor lamp   120 EUR   2 left
3  night light    9 EUR   0 left
$ lamp_shop shop@localhost/shop sell 1 2 Mia
bill 1 for Mia, 3 left
$ lamp_shop shop@localhost/shop sell 2 3 Noor
there are not 3 of those
$ lamp_shop shop@localhost/shop sell 1 1 Noor   # it may not write bills any more
the server's user may not do that
$ lamp_shop shop@localhost/shop
1  desk lamp     35 EUR   3 left
2  floor lamp   120 EUR   2 left
3  night light    9 EUR   0 left
$ lamp_shop shop@localhost/shop   # with another password
the server does not know this user, or not this password
```

`lamps` is read where the network put it, so `name` is a `std::string_view` into the
answer, good for as long as `lamps` is there. A member for each column and a column for
each member, by name: anything else is an error at the first use, not a wrong value.
Link `vtr::postgres`, and `vtr::net-system` for the network of the system you build for.

When the bill could not be written, the lamp that had left the stock was back in it.

Two things that C++ asks for: `serve` takes the config by value, as a coroutine's
reference to it would look at an object that is gone; and what asks questions takes a
`postgres::database&`, not `auto& net`, since inside a template `sale.one<...>` has to be
written `sale.template one<...>`.

A program makes its `postgres::database` once and keeps it: each new one signs in anew.
A call allocates about 1.5 KiB, and nothing for its rows but the blocks in which they
came. It opens connections as they are needed, 16 at most unless you say `.connections`,
and one that nobody uses for five minutes is closed. You start nothing for it, and need
not close it.

### Values stand behind the statement

`$1` and `$2` are the values behind the text. They travel beside it, so no name that a
customer types becomes a part of the statement. The compiler reads the text: another
number of values does not compile, nor a text that was put together while the program ran,
nor two statements in one, nor `begin` or `set`, which would change the connection for
everybody else. Where a program has to build its text (a filter with any number of
conditions), `postgres::made_at_run_time(text)` takes it, and the values still go behind.

A text that has a name is `static constexpr char text[] = "..."` inside a function, or
`inline constexpr` outside. With `constexpr` alone inside a function it does not compile.

The types are those of `vtr/postgres/value.hpp`: whole numbers of 16, 32 and 64 bits,
`bool`, `double`, texts, bytes and times. A column that can be NULL needs a
`std::optional`; one without gets an error that says so. For a numeric, a uuid or a date
ask for the text, `price::text`, and for a sum of `bigint` a cast, `sum(n)::bigint`.

`one` gives the row or nothing, `all` every row, `execute` how many rows were changed.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Ask several things at once

A page needs two lists, and a number that takes the server too long. Both lists are asked
together, and the number has a quarter of a second:

<!-- example: examples/lamp_report.cpp#report -->
```cpp
task<void> report(auto& net, postgres::database_config where) {
  postgres::database shop(net, where);
  alignas(std::max_align_t) std::array<std::byte, 4096> room;
  alloc::arena notes(room); // a web server has one for each request

  // Both are asked before the first is answered.
  const auto [day, gone] = co_await vtr::when_all(
      shop.all<sold>("select name, sum(pieces)::bigint as pieces, max(customer) as best_customer "
                     "from bills join lamps on lamps.id = lamp group by name order by name"),
      sold_out(shop, notes));
  for (const sold& each : day)
    std::println("{:<12}{:>3}  {}", each.name, each.pieces, each.best_customer.value_or("-"));
  for (const std::string_view name : gone)
    std::println("{:<12}sold out", name);

  // The report does not wait for this one longer than a quarter of a second.
  const auto visitors = co_await io::within(net.loop(), 250_ms, [&](auto stop) {
    return shop.one<std::int64_t>("select visitors from slow_count_of_visitors", stop);
  });
  if (visitors && *visitors)
    std::println("{} visitors", **visitors);
  else
    std::println("the number of visitors is not there yet");
}
```

<!-- output: examples/lamp_report.out -->
```text
$ lamp_report shop@localhost/shop
desk lamp     3  Noor
night light   4  -
night light sold out
the number of visitors is not there yet
```

Any call takes an `io::cancel_token` as its last value and then gives a `std::optional`
around its answer, empty when it was stopped. The connection goes on for the others, and
the server is asked to give the statement up when nobody else waits on that connection.
Without a token a call has 30 seconds, its wait for a connection included, or what
`.within` says.

What has to stay longer than its answer goes into an arena of yours, texts and all:

<!-- example: examples/lamp_report.cpp#arena -->
```cpp
// The names stay for as long as the arena does.
task<std::span<const std::string_view>> sold_out(postgres::database& shop, alloc::arena& notes) {
  co_return co_await shop.all<std::string_view>(
      notes, "select name from lamps where stock = 0 order by name");
}
```

## Ask once for each of a list

A shopping cart, or a page that shows what a customer looked at last: the same question
for each of a list. A batch sends them in one piece, so the page waits for the server
once, however long the list is and however many others ask at the same time:

<!-- example: examples/postgres_cost.cpp#batch -->
```cpp
// What this many lamps cost together, each looked up by its number.
task<std::int64_t> price_of(postgres::database& shop, alloc::arena& notes,
                            std::span<const std::int64_t> lamps) {
  postgres::batch asks(shop, notes);
  std::vector<postgres::answer<std::optional<std::int32_t>>> prices;
  for (const std::int64_t lamp : lamps)
    prices.push_back(asks.one<std::int32_t>(price, lamp)); // nothing is sent yet
  co_await asks.run();

  std::int64_t all = 0;
  for (const auto& each : prices)
    all += each.get().value_or(0); // no such lamp: nothing to pay
  co_return all;
}
```

It is no transaction, and promises no order: an update that stands in front of an insert
can run behind it, with both answers good. What depends on an order belongs in a
transaction, which is the next section. Each statement ends by itself, and one that the
server refuses takes no other with it. `run()` waits for all of them and then throws what
the first of those failed with that did; who wants to know more catches that, and asks
each answer: `get()` gives what its statement gave, or throws its failure. A batch may
go before its `run()`, as when a client leaves in the middle of the rows that it sends:
then nothing of it is sent. A forgotten `run()` looks the same, so look in a test whether
`shop.stats().unsent` is still 0. The arena has to outlive the batch and the task of its
`run()`.

What it costs:

- All of it goes to one connection. What stands behind a batch there waits until all of it
  is done, so give the server smaller ones of what takes it long.
- When the connection breaks, or the time is up, each statement that changes data and was
  not answered is `maybe_done`. After a batch of 500 updates that can be 500 to look for.
- Statements, values, texts and answers lie in the arena, and all that is sent lies in the
  connection's buffer first, which grows to that size.

One statement with `where id = any($1)` and a `std::span` of the ids gives many rows for
less than that, when all rows come from one table.

## Keep things together

`shop.begin()` gives a transaction with a connection of its own. What happens in it is
kept by `co_await sale.commit()`, and by nothing else: when `sale` goes before that, by a
`co_return` or an exception, all of it is undone. A `commit()` that nobody awaits ends the
program with a line that says so.

Inside of it ask `sale`, not `shop`: a question to `shop` goes over another connection,
does not see what the sale has changed, and waits for it when both want the same row.

The sale above goes to the server and back three times, since the bill needs to know
whether there were lamps. Statements that do not need each other's answers can leave
together, the commit too. That is one way there and back, and when one is refused nothing
is kept:

<!-- example: examples/postgres_cost.cpp#asked -->
```cpp
task<void> one_question(postgres::database& shop) {
  (void)co_await shop.one<std::int32_t>(price, std::int64_t{1});
}
task<void> a_thousand(postgres::database& shop) {
  co_await exec::with_scope([&](exec::open_scope& scope) {
    for (int i = 0; i < 1000; ++i)
      scope.start(one_question(shop));
  });
}
task<void> one_after_the_other(postgres::database& shop) {
  auto sale = co_await shop.begin();
  (void)co_await sale.execute(take_one, std::int64_t{1});
  (void)co_await sale.execute(write_bill, std::int64_t{1});
  co_await sale.commit();
}
task<void> all_at_once(postgres::database& shop) {
  auto sale = co_await shop.begin();
  co_await vtr::when_all(sale.execute(take_one, std::int64_t{1}),
                         sale.execute(write_bill, std::int64_t{1}), sale.commit());
}
```

<!-- output: examples/postgres_cost.out -->
```text
the first question, with the sign-in:   5 there and back,  1 connections
the next one:                           1 there and back,  1 connections
a thousand at once:                     5 there and back, 16 connections
a thousand more:                        1 there and back, 16 connections
500 in a batch:                         1 there and back, 16 connections
a sale, one after the other:            3 there and back, 16 connections
a sale, all at once:                    1 there and back, 16 connections
```

The network is made up for this, and nothing takes time but the way. `begin()` itself asks
nothing: its word goes with the first statement. A thousand questions at once share the
connections, many on each. Only a transaction keeps others off its connection, and one
connection is never given to any: with 16 of them, the sixteenth transaction at once waits
for the end of another.

Two transactions can want the same rows. `postgres::isolation::serializable` in `begin()`
has the server refuse one of them; `postgres::worth_another_try(code)` names the errors
after which the same transaction is run again from its start.

## When it goes wrong

What is thrown is a `postgres::error` with a text for people, as above. To act on one:

- `e.is(postgres::error::already_exists)`, `missing_reference`, `check_failed`,
  `not_null`: a rule of your tables said no.
- `serialization`, `deadlock`, `lock_unavailable`: another transaction was in the way. Run
  it again.
- `connection_lost`, `timed_out`: there is no answer, and nothing was changed.
- `all_in_transactions`: it waited for a connection, and transactions had them all until
  its time was over. Often the program waits for itself: a transaction inside of another.
- `maybe_done`: there is no answer to something that changes data, and nobody here knows
  whether it was done. Look before you ask again, or give each order a number of its own
  that the table takes once.
- `kept_unread`: it was done, and the program could not take the rows that it gave. Do not
  ask again.
- `nobody_answers`, `all_places_taken`, `starting_up`: the server is not there, has no
  room for one more connection, or needs a moment. Try later.
- `wrong_password`; and `server_unproven`, when what answers cannot show that it knows the
  password. A server that is set to `trust` everybody asks for none: say
  `.trusts_any_server = true`, or give no password.
- `wrong_statement`, `not_allowed`, `unlike_struct`, `null_value`: the program or the
  table is wrong, every time.

`connection_lost` is said only of what the library knows to change nothing: a `select` of
plain columns, or something in a transaction that was not kept. A `select` that calls a
function of yours counts as one that writes. What the library cannot see is a view or an
operator behind which somebody put a function that writes.

A statement that leaves something on its connection leaves it for others. The compiler
refuses those that it can see; a function that sets a role or takes an advisory lock it
does not see. Give such work a `postgres::database` of its own with `.connections = 1`, or
as many as the cores that the program runs on: they are divided, and each core needs one.

## Testing your program

The sale again, with a server that the test makes up. You say what it answers to each
statement; it does the rest of PostgreSQL's part: the sign-in, the order of answers,
transactions that fail.

<!-- example: examples/lamp_shop_test.cpp#cases -->
```cpp
const auto sells = [](postgres::database& shop) { return sell(shop, 1, 2, "Mia"); };
net::testing::made_up_network net;
postgres::testing::made_up_database knows;
knows.on(write_bill, {{"id", 20}}, [](const auto&) { return reply::of({{whole_number(17)}}); });

// There are five, and as many leave as are asked for.
knows.on(take_from_stock, {{"stock", 23}},
         [](const auto& values) { return reply::of({{whole_number(5 - values.whole(1), 4)}}); });
net::run(net, beside(knows, sells));

// There are not enough, so nothing is kept.
knows.on(take_from_stock, {{"stock", 23}}, [](const auto&) { return reply{}; });
knows.log.clear();
net::run(net, beside(knows, sells));
std::println("kept: {}", std::ranges::contains(knows.log, "commit"));

// The server goes while it keeps the sale, and nobody can say whether it did.
knows.on(take_from_stock, {{"stock", 23}},
         [](const auto&) { return reply::of({{whole_number(3, 4)}}); });
knows.on("commit", {}, [](const auto&) { return reply{.ends = true}; });
net::testing::expect_failure(net, beside(knows, sells), postgres::error::maybe_done);
```

<!-- output: examples/lamp_shop_test.out -->
```text
bill 17 for Mia, 3 left
there are not 2 of those
kept: false
```

It knows no SQL. Whether a statement says what you mean, only a real server tells: keep a
test against one, with your tables. Link `vtr::network-testing` for the network. For a
server that restarts under the program or falls silent there is
`vtr/postgres/testing/database_server.hpp`.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

It is good for a server beside its database, on Linux with io_uring and on Windows, tried
against PostgreSQL 16 while connections and the server itself were ended under load.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- "TLS: what goes to the server and back can be read" breaks 4: a database that a company
  rents is out of reach.
  Wanted: `{.address = "shop@db.example/shop", .authorities = ours}`.
- `postgres::batch asks(shop, notes);` breaks 4: it takes a database and no transaction,
  so 20 updates that belong together need a list of tasks for `when_all`.
  Wanted: `postgres::batch asks(sale, notes);`.
