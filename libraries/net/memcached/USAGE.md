# memcached: remember what was slow to find out

An answer took a second to compute, and the next visitor asks the same. Another program on
another machine asks it too. A memcached between them keeps the answer for all, and asking
it takes one line, `co_await answers.get(key)`. When the memcached is gone, the program is
slower and not broken: there is no error to catch. For what one program alone remembers, a
`std::map` in it is faster and simpler.

It runs on Linux with io_uring and on Windows, with memcached 1.6. Nothing on the way is
encrypted and memcached asks for no password: use it on the machine itself or in a network
that is yours.

## A first program

How many primes are below a number? Whoever asks first waits for the count:

<!-- example: examples/primes.cpp -->
```cpp
// How many primes are below a number: counted once, and remembered for everybody who asks later.
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <print>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/core/output.hpp>
#include <vtr/memcached/cache.hpp>
#include <vtr/net/system_network.hpp>

using namespace vtr;

// The whole text as a number, or 0.
std::uint32_t number(std::string_view text) {
  std::uint32_t value = 0;
  const char* const end = text.data() + text.size();
  const auto [last, wrong] = std::from_chars(text.data(), end, value);
  return wrong == std::errc{} && last == end ? value : 0;
}

std::uint32_t count_primes_below(std::uint32_t end) {
  std::vector<bool> divided(end);
  std::uint32_t count = 0;
  for (std::uint64_t each = 2; each < end; ++each) {
    if (divided[each])
      continue;
    ++count;
    for (std::uint64_t next = each * each; next < end; next += each)
      divided[next] = true;
  }
  return count;
}

task<void> tell(auto& net, std::string_view server, std::uint32_t end) {
  // A person waits here, and not a page: a second is nothing beside counting again.
  memcached::cache answers(net, {.address = server, .within = 1_s});
  const auto known = co_await answers.get("primes-below:" + std::to_string(end));
  if (known) {
    std::println("{} primes, as somebody has counted", known.text());
    co_return;
  }
  const std::string count = std::to_string(count_primes_below(end));
  std::println("{} primes, counted now", count);
  // Whether it was kept does not matter: at worst somebody counts again.
  (void)co_await answers.fill(known, count, memcached::until_evicted);
}

int main(int argc, char** argv) try {
  const std::uint32_t end = argc == 3 ? number(argv[2]) : 0;
  if (end == 0 || end > 100'000'000)
    return std::puts("usage: primes SERVER NUMBER (at most 100000000)"), 1;
  net::run([&](auto& net) { return tell(net, argv[1], end); });
  return end_of_output();
} catch (const failure& e) {
  std::println(stderr, "{}", e.what());
  return 1;
}
```

<!-- output: examples/primes.out -->
```text
$ primes localhost 10000000
664579 primes, counted now
$ primes localhost 10000000
664579 primes, as somebody has counted
$ primes localhost 10000000   # memcached is not running any more
memcached: localhost, port 11211: nobody answers there. While that is so, nothing is found there and nothing is kept.
664579 primes, counted now
```

The third time nobody is there, and the answer is the same. The console heard why it took
longer.

A program makes its `memcached::cache` once and keeps it, one for each core: the first
call opens the connection, and all later ones share it. You start nothing for it, and need
not close it. What is stored are bytes, so numbers go as text here. Link `vtr::memcached`,
and `vtr::net-system` for the network of the system you build for.

`fill` takes what `get` gave, and says for how long the answer is good: `5_min`, or
`memcached::until_evicted`, which is until the server needs the room. When ten ask at once
for what is not there, all ten find it out by themselves; the first one fills, and the
`fill` of the others does nothing. So write it the same way for all. The server keeps the
place for ten seconds: what takes longer to find out is not kept. When there turns out to
be nothing to fill in, do nothing: the next one who asks can fill.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## When the truth changes

Prices are in the database, and here for five minutes. Somebody changes one, just while a
page is about to remember the old one. Write the new price to the database first, and
take the old one away here behind that:

<!-- example: examples/prices.cpp#change -->
```cpp
task<void> change_price(memcached::cache& prices, std::string& in_database) {
  in_database = "17.00"; // there first
  (void)co_await prices.remove("price:lamp");
}

task<void> morning(memcached::cache& prices) {
  std::string in_database = "19.50";
  const auto first = co_await prices.get("price:lamp"); // there is none
  const std::string old = in_database;
  co_await change_price(prices, in_database); // somebody else, just now
  const bool kept = co_await prices.fill(first, old, 5_min);
  std::println("the first page shows {}, and it is {}", old, kept ? "kept" : "not kept");

  const auto second = co_await prices.get("price:lamp");
  (void)co_await prices.fill(second, in_database, 5_min);
  const auto third = co_await prices.get("price:lamp");
  std::println("the third page finds {}", third ? third.text() : "nothing");
}
```

<!-- output: examples/prices.out -->
```text
the first page shows 19.50, and it is not kept
the third page finds 17.00
```

The page that had read the old price puts nothing there, however late it comes. That is
why there is no `set`.

## Keep who is signed in

A web server behind a load balancer runs on several machines, and a visitor who signed in
on one asks the next one. The session is in memcached, under a number that nobody can
guess:

<!-- example: examples/sessions.hpp -->
```cpp
// Who is signed in, by a number that nobody can guess: what sessions.cpp does with a real server,
// and sessions_test.cpp with one that it makes up.
#pragma once

#include <print>
#include <string>
#include <string_view>
#include <vtr/charconv/hex.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/memcached/cache.hpp>
#include <vtr/random/entropy.hpp>

using namespace vtr;

inline constexpr auto session_time = 5_min;

// Gives a session's number to whoever has shown who they are.
task<bool> sign_in(auto& net, memcached::cache& sessions, std::string_view name) {
  const auto chance = random::make_key(net.entropy());
  const std::string id =
      std::string(charconv::hex(chance.k0, 16)) + std::string(charconv::hex(chance.k1, 16));
  const auto none = co_await sessions.get("session:" + id);
  if (!co_await sessions.fill(none, name, session_time)) {
    std::println("nobody can sign in now: try again in a moment");
    co_return false;
  }
  std::println("{}", id);
  co_return true;
}

// `id` is what a visitor sent, so it can be anything.
inline task<bool> say_who(memcached::cache& sessions, std::string_view id) {
  const std::string key = "session:" + std::string(id);
  if (memcached::good_key(key)) {
    const auto name = co_await sessions.find(key);
    if (name) {
      std::println("{}", name.text());
      co_return true;
    }
  }
  std::println("nobody: sign in");
  co_return false;
}

inline task<bool> sign_out(memcached::cache& sessions, std::string_view id) {
  const std::string key = "session:" + std::string(id);
  if (memcached::good_key(key)) {
    try {
      co_await sessions.remove_surely(key);
    } catch (const connection_failure&) { // it may be good still, so nobody is told otherwise
      std::println("you may be signed in still: try again, or it ends by itself in 5 minutes");
      co_return false;
    }
  }
  std::println("signed out");
  co_return true;
}
```

<!-- output: examples/sessions.out -->
```text
$ sessions localhost in Mia
43c09d2b7e55a18f6
$ sessions localhost who 43c09d2b7e55a18f6
Mia
$ sessions localhost out 43c09d2b7e55a18f6
signed out
$ sessions localhost who 43c09d2b7e55a18f6
nobody: sign in
$ sessions localhost in Noor
53c09d2b7e55a18f6
$ sessions localhost out 53c09d2b7e55a18f6   # memcached is stuck
you may be signed in still: try again, or it ends by itself in 5 minutes
```

The prime numbers did not care whether they were kept. A session has to be:

- **A sign-out calls `remove_surely`**, which throws when the server has not confirmed it.
  The session may be good still, and a page that said "signed out" would be wrong. Say so.
  (`remove` gives `memcached::removal::unsure` instead, for prices.)
- **What a visitor sends goes through `good_key` first.** A cookie can hold anything, and
  a key with a blank in it throws: without the question a visitor could make your page
  fail.
- **`find` instead of `get`,** since nobody else knows the sessions: there is nothing that
  could be filled in.

The other way round, a memcached that is started again has forgotten all sessions, and
while it is away nobody is signed in. If that is too much for your visitors, keep the
sessions in your database, and here only copies.

## Keep the sessions in a database, and copies here

Then ask with `get`, not with `find`, and only behind it the database:

<!-- example: examples/accounts.cpp#who -->
```cpp
task<std::optional<std::string>> who_is(memcached::cache& copies, database& db, std::string id) {
  const std::string key = "session:" + id;
  if (!memcached::good_key(key)) // a visitor can send anything
    co_return std::nullopt;
  const auto copy = co_await copies.get(key); // first here
  if (copy)
    co_return std::string(copy.text());
  const auto name = db.name_of(id); // and then there
  if (name)
    (void)co_await copies.fill(copy, *name, 5_min);
  co_return name;
}

task<void> sign_out(memcached::cache& copies, database& db, std::string id) {
  db.sessions.erase(id); // first there
  const std::string key = "session:" + id;
  if (memcached::good_key(key))
    co_await copies.remove_surely(key); // throws when it may be good here still
}
```

<!-- output: examples/accounts.out -->
```text
4f1c: Mia, and the database was asked 1x
4f1c: Mia, and the database was asked 1x
made-up: nobody, and the database was asked 2x
signed out: nobody
```

The order counts. A session that was read from the database first, and then filled in,
could have ended in between, and would be good again for five minutes.

## When it goes wrong

- The server is away, silent or full: `get` gives nothing and `fill` false. A call waits
  100 ms at most (`.within`), and the one that finds out is the only one: those behind it
  do not wait at all, and the server is asked again every second or two.
- The console says so, once a minute at most, and says when the server answers again.
  `cache.stats()` counts the same for a page of yours: `unanswered`, `refused`, and
  `last_trouble` with `memcached::describe`.
- A server far away needs more time than 100 ms: `.within = 1_s`. Without it nothing is
  found there, and `stats().unanswered` grows although `connected` is true. A page that
  asks ten times one after the other can then take ten seconds with a slow one.
- A key with a blank in it, or of more than 250 bytes, throws `vtr::invalid_argument`:
  "a key has 1 to 250 bytes, without blanks and control characters".
- A value of more than 1 MiB is not kept, by memcached's own usual limit. Another limit is
  its option `-I`, and `.largest_value` here.

Any call takes an `io::cancel_token` as its last value, and is then a miss when it was
stopped.

## Testing your program

The sessions again, with a server that the test makes up. It keeps what it is given, and
has a switch for each trouble. Its clock is the network's, so five minutes take no time:

<!-- example: examples/sessions_test.cpp#cases -->
```cpp
task<void> days(auto& net, memcached::cache& sessions, auto& server) {
  co_await sign_in(net, sessions, "Mia");
  const std::string id = server.entries.begin()->first.substr(std::string_view("session:").size());

  // It ends by itself.
  (void)co_await net.loop().sleep_for(4_min);
  co_await say_who(sessions, id);
  (void)co_await net.loop().sleep_for(2_min);
  co_await say_who(sessions, id);

  // The server has no memory left, and then says nothing any more.
  server.full = true;
  co_await sign_in(net, sessions, "Noor");
  server.full = false;
  co_await sign_in(net, sessions, "Noor");
  server.silent = true;
  co_await sign_out(sessions, server.entries.begin()->first.substr(8));
}

int main() {
  net::testing::made_up_network net; // whose hours take no time
  net::run(net, memcached::testing::beside([](auto& on, auto& sessions, auto& server) {
             return days(on, sessions, server);
           }));
}
```

<!-- output: examples/sessions_test.out -->
```text
...
Mia
nobody: sign in
nobody can sign in now: try again in a moment
...
you may be signed in still: try again, or it ends by itself in 5 minutes
```

`server.entries` is what it keeps, and a test may put things there. The other switches are
in `vtr/memcached/testing/cache_server.hpp`. Link `vtr::network-testing` for the network.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

It is good for a server beside its memcached, on Linux with io_uring and on Windows, tried
against memcached 1.6 while that was stopped, killed and filled up.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- "Several servers behind one cache" breaks 4: a cache larger than one machine needs the
  program to choose the server for each key.
  Wanted: `{.addresses = {"cache-1", "cache-2"}}`.
- `const std::string count = std::to_string(` breaks 2: a number or a struct goes in and
  out as a text that the program writes and reads itself. Wanted:
  `co_await answers.get<std::uint32_t>(key)`.
