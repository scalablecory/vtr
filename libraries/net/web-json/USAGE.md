# web-json: a JSON API from structs and plain functions

The heating of a house is to be read and set by other programs. So there is a URL for each
room, JSON in both directions, and somebody who sends `"18.5"` with quotes, or 95 degrees.
Here you write what a room is, and a function that takes one and gives one back. The rest
is made from the function's parameters: a body that does not fit is answered with the
member that is wrong, and your function is not called.

**On an ordinary computer, look at [Drogon](https://github.com/drogonframework/drogon)
first.** It is a whole web framework: it can use all processor cores, talks to databases,
and has sessions and templates. For a small tool with few dependencies,
[cpp-httplib](https://github.com/yhirose/cpp-httplib), which is one header, and
[glaze](https://github.com/stephenberry/glaze) for the JSON are the shorter way. All of
them run on Windows and macOS, too.

This is for a service with a bound on what a client can make it use: on Linux with
io_uring, or as an image that boots without an operating system. It serves from one core,
and it has no login.

## A first program

The rooms, and what can be done with them, are in `house.hpp`, which comes
[right after](#say-what-a-room-is). This serves them:

<!-- example: examples/web_json_first.cpp -->
```cpp
// Serves the house's API on this machine, port 8080 or the one given. Ends with Ctrl-C.
#include "house.hpp"
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <print>
#include <vtr/exec/event_loop.hpp>
#include <vtr/http/server.hpp>
#include <vtr/uring/legacy.hpp>
#include <vtr/web/router.hpp>

int main(int argc, char** argv) {
  house home;
  home.rooms.push_back({.id = 0, .name = "kitchen", .wanted = 21, .measured = 19.5});
  web::router<house_api, house> app(home);

  vtr::uring::ring ring;
  if (!ring.init()) {
    std::println(stderr, "no io_uring here");
    return 1;
  }
  std::uint16_t port = 8080;
  if (argc > 1 &&
      std::from_chars(argv[1], argv[1] + std::strlen(argv[1]), port).ec != std::errc{}) {
    std::println(stderr, "{} is no port", argv[1]);
    return 1;
  }
  auto listener =
      vtr::uring::legacy::listen(ring, {vtr::io::ipv4_address::from_octets(127, 0, 0, 1), port});
  if (!listener) {
    std::println(stderr, "cannot listen on port {}", port);
    return 1;
  }
  std::println("http://127.0.0.1:{}/rooms", listener->local_endpoint().port());
  std::fflush(stdout);

  vtr::uring::monotonic_clock clock;
  vtr::exec::executor executor{vtr::time::clock_ref(clock)};
  static vtr::fixed_buffer_pool<16384, 64> requests;
  static vtr::fixed_buffer_pool<4096, 64> answers;
  const vtr::http::server_config config;
  vtr::http::server_stats stats;
  vtr::io::cancel_source stop;
  constexpr unsigned connections = 48; // fewer than the 64 buffers of `requests`
  vtr::exec::run(executor,
                 vtr::http::serve(*listener, executor, executor, requests, answers, app, config,
                                  stats, connections, stop.token()),
                 ring);
}
```

Here is a talk with it, each request and below it the answer's status and body:

<!-- output: examples/web_json_first.out -->
```text
GET /rooms
  200 [{"id":0,"name":"kitchen","wanted":21,"measured":19.5}]
POST /rooms {"name": "bath", "wanted": 23}
  201 {"id":1,"name":"bath","wanted":23}
PUT /rooms/0 {"name": "kitchen", "wanted": 18.5}
  200 {"id":0,"name":"kitchen","wanted":18.5,"measured":19.5}
POST /readings {"list": [{"room": 0, "celsius": 20}, {"room": 1, "celsius": 17.5}]}
  204
GET /rooms
  200 [{"id":0,"name":"kitchen","wanted":18.5,"measured":20},{"id":1,"name":"bath","wanted":23,"measured":17.5}]
GET /rooms/7
  404 Not Found

PUT /rooms/0 {"name": "kitchen", "wanted": "18.5"}
  400 {"title":"Bad Request","status":400,"detail":"value of the wrong type","pointer":"/wanted"}
PUT /rooms/0 {"name": "kitchen", "wanted": 18.5, "measured": 99}
  400 {"title":"Bad Request","status":400,"detail":"unknown member","pointer":"/measured"}
PUT /rooms/0 {"name": "kitchen"}
  400 {"title":"Bad Request","status":400,"detail":"required member missing","pointer":"/wanted"}
PUT /rooms/0 {"name": "the room under the stairs", "wanted": 18.5}
  400 {"title":"Bad Request","status":400,"detail":"array or string too long","pointer":"/name"}
PUT /rooms/0 {"name": "kitchen"
  400 {"title":"Bad Request","status":400,"detail":"unexpected end of text","pointer":""}
PUT /rooms/0 {"name": "kitchen", "wanted": 95}
  422 {"title":"Unprocessable Content","status":422,"detail":"between 5 and 30","pointer":"/wanted"}
PUT /rooms/0 (the same as text/plain)
  415 Unsupported Media Type
PUT /rooms/0 (a body of 535 bytes)
  413 Content Too Large
```

Link `vtr::web-json`, and for this server on Linux `vtr::uring`, `vtr::executor` and
`vtr::pools`.

### What it costs, and who can reach it

Two lines of `main` are the server's memory: 64 buffers of 16 KB for what comes in, one
for each connection and some to spare, and 64 of 4 KB for the answers. A body is kept
beside them, in memory that is taken for the request and given back after it. With the 500
and 4096 bytes allowed here that is little. [Without a limit](#set-limits) a body may have
64 KB, which is 3 MB for 48 clients, and what is made of it can be a multiple.

**A 49th connection is answered with 503, or sees the connection end.** Whoever holds all
48 without asking anything keeps everybody else out for 30 seconds at a time.

**Only programs on this machine reach it,** because of the `127, 0, 0, 1`. Leave it so, as
there is no login and no HTTPS here. For a phone, put a server in front that has them,
such as nginx or Caddy. One hole remains even so. Whoever runs a web site can make its
name lead to 127.0.0.1, and in the browser on this machine that page may then talk to your
program ("DNS rebinding"). `web::host<"127.0.0.1">`, from `<vtr/web/predicates.hpp>`,
answers 404 to a request for any other name. Put it after every function of the table.
`localhost` is refused then as well, and a server in front has to send
`Host: 127.0.0.1`.

In this repository a program can leave all of `main` to a ready-made one and write
`web::run<house_api>(house{})`, as [hello-web](../../../examples/hello-web/README.md)
does, which then runs on Linux or boots by itself. Take care: **that one listens on every
address of the machine,** so everybody in the network can set your heating.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Say what a room is

The API is a file of its own, because the [tests](#testing-your-program) use it, too. It
includes `<vtr/web/json.hpp>`, `<vtr/web/routes.hpp>` and `<vtr/json/memory.hpp>`, and
says `namespace json = vtr::json;` and `namespace web = vtr::web;`:

<!-- example: examples/house.hpp#wish -->
```cpp
// What a client may say about a room.
struct wish {
  std::string name;
  double wanted = 0;
  static constexpr auto json = json::members(json::at_most(20, &wish::name), json::refuse_unknown);

  // Asked before a function gets it. What it finds is sent as 422, and no function is called.
  std::optional<web::problem> check() const {
    if (name.empty())
      return web::problem{"a room needs a name", "/name"};
    if (wanted < 5 || wanted > 30)
      return web::problem{"between 5 and 30", "/wanted"};
    return std::nullopt;
  }
};

// What it gets to see. `measured` is missing until the room's sensor has spoken.
struct room {
  std::uint32_t id = 0;
  std::string name;
  double wanted = 0;
  std::optional<double> measured;
  // Named one by one: strangers read these words, and a member renamed must not rename theirs.
  static constexpr auto json = json::fields("id", &room::id, "name", &room::name, "wanted",
                                            &room::wanted, "measured", &room::measured);
};
```

- **`wish` is what a client may send, `room` what it sees.** With one struct for both, a
  client could set `measured`. `json::refuse_unknown` lets it know that it cannot; without
  that, a member that is not in your struct is skipped.
- **`json::members()` takes the names from the struct,** and `json::fields` lists them.
  For an answer that strangers read, list them. Then a member that you rename keeps its
  name for them, and one that you add is not shown until you say so.
- **A member is required unless it is a `std::optional`** or named in `json::or_default`.
  One that is missing is a 400. So is a name of more than 20 bytes, and an `é` has two.
- **A member that is one word out of a few** is an enumeration with
  [its names](../../formats/json/USAGE.md#one-word-out-of-a-few). Another word is a 400
  whose `names` lists the ones there are.
- **JSON knows types, not sense.** That 95 degrees is no wish for a room is for `check()`
  to say. You cannot forget to ask it: each function with a `wish` gets one that has
  passed. It has to return a `std::optional<web::problem>` and be `const`. **When a body
  holds a `wish`, or a list of them, give the body a `check()` that asks theirs;** without
  one it does not compile. The two texts in a `problem` are read after `check()` has
  returned, so use literals.

And this is what the rooms can do:

<!-- example: examples/house.hpp#api -->
```cpp
struct house {
  std::vector<room> rooms;
};

inline std::vector<room> all_rooms(const house& h) { return h.rooms; }

inline web::result<room, web::not_found_t> one_room(const house& h, std::uint32_t id) {
  if (id >= h.rooms.size())
    return web::not_found();
  return h.rooms[id];
}

inline web::result<web::created_with<room>, web::insufficient_storage_t> add_room(house& h,
                                                                                  const wish& w) {
  if (h.rooms.size() == 8)
    return web::insufficient_storage();
  h.rooms.push_back({static_cast<std::uint32_t>(h.rooms.size()), w.name, w.wanted, {}});
  return web::created(h.rooms.back());
}

inline web::result<room, web::not_found_t> change_room(house& h, std::uint32_t id, const wish& w) {
  if (id >= h.rooms.size())
    return web::not_found();
  h.rooms[id].name = w.name;
  h.rooms[id].wanted = w.wanted;
  return h.rooms[id];
}

inline web::no_content_t take_readings(house& h, const readings& sent) {
  for (const reading& r : sent.list)
    if (r.room < h.rooms.size())
      h.rooms[r.room].measured = r.celsius;
  return web::no_content();
}

using house_api = web::routes<web::get<"/rooms", all_rooms>, web::get<"/rooms/{id}", one_room>,
                              web::post<"/rooms", add_room, web::json_limit<500>>,
                              web::put<"/rooms/{id}", change_room, web::json_limit<500>>,
                              web::post<"/readings", take_readings, web::json_limit<longest>>>;
```

- **A parameter that is such a struct is read from the body.** A function can have one,
  for POST, PUT and PATCH. A body that is itself a list, `[...]`, cannot be read: give the
  list a name, as `readings` below does. `house&` is your own object, and `id` comes from
  the `{id}` in the path. Where they stand among the parameters does not matter. With two
  `{...}` in a path, the first goes to the first parameter that is a number or a
  `std::string_view`, whatever the names are.
- **What you return is written as JSON:** such a struct, or a `std::vector`, `std::array`
  or `json::bounded` of them as a list. A text goes out as plain text. `web::result` names
  the other answers that a function may give, here `not_found` and `insufficient_storage`;
  one that is missing from the list does not compile. With no list at all,
  `web::result<room>`, every plain status is allowed; `unavailable` has to be listed all
  the same, and `created` needs its `created_with<room>`. There are also `bad_request`,
  `unauthorized`, `forbidden`, `conflict`, `unprocessable` and `unavailable(seconds)`,
  each with a type that ends in `_t`, in `<vtr/web/results.hpp>`. `web::created`
  answers 201.
- **`all_rooms` copies the list.** For a long one that your object keeps, return
  `std::span<const room>`, which copies nothing. It is read after your function has
  returned, so it must never point into a local variable.
- **Any other list works too,** alone or as a member of the struct that you return, if it
  has `size()`, `begin()` and `end()`. The rows of a `vtr::postgres` answer are one: move
  them into what you return, and each goes into the answer without a list in between.

### What is kept, and what is only looked at

A sensor sends no wish, but a list of what it has measured:

<!-- example: examples/house.hpp#readings -->
```cpp
// What the sensors say, a whole list at once. It is only looked at, so it stays in the
// request's memory: a std::span, as a std::string_view would be for a text.
struct reading {
  std::uint32_t room = 0;
  double celsius = 0;
  static constexpr auto json = json::members();
};
struct readings {
  std::span<const reading> list;
  static constexpr auto json = json::members();
};

// The longest body of readings, and what it can make the server take beside the body itself.
constexpr std::size_t longest = 4096;
static_assert(json::most_memory<readings>(longest) <= 4096);
```

- **`std::string` and `std::vector` are for what you keep,** as a room keeps its name.
  They take their memory from the heap.
- **`std::string_view` and `std::span` are for what you only look at.** They are in the
  memory of the request, which is taken once and given back when it is answered. Nothing
  is copied out of the body unless it has an escape such as `\n`, and a list may be of any
  length. **After the answer they are gone:** a `house` that keeps one reads what somebody
  else has sent, and nothing warns you.

**How much memory a list takes is up to the client,** so bound it. A body of 4096 bytes
can hold 177 readings of 23 bytes, 16 bytes each in memory. `json::most_memory` computes
the most for any body of that length, and the `static_assert` holds you to it when
somebody gives the struct another member. A struct in which nothing is required is the bad
case, as `[{},{},...]` then makes one from 3 bytes ([the
numbers](../../formats/json/USAGE.md#how-much-a-text-can-take)). When the heap has no more
for a `std::string` or a `std::vector`, the answer is 503. When the request's own memory
has no more, for a `std::span` or a text with escapes, it is 413. The server goes on after
both.

An object like `house` needs no lock: there is one core, and one of these functions runs
to its end before the next begins. For the same reason nobody else is served while a
function waits or works for long. Two things to know:

- A sensor that is read in another thread may not write to `house`. Read it in a coroutine
  on the same `executor` as the server, with a read that is awaited. If the sensor can
  only be read by waiting, leave it in its thread, and let a coroutine here fetch the
  value from there ([`sync`](../../core/sync/USAGE.md)). This page shows neither.
- `web` also takes functions that are coroutines
  ([its README](../web/README.md)). These let others in at each `co_await`, so what you
  read before it may have changed after it.

The number of a room is its place in the list here, which is fine as long as no room goes
away. With `web::delete_`, give each room a number of its own and look for it.

### Set limits

`web::json_limit<500>` after a function says how many bytes its body may have; more is
413. The server's own limit, `config.limits.max_body`, holds as well: 64 KB, unless you
set it before `serve` gets the `config`. The smaller of the two counts.

**An answer has to fit into the free buffers of `answers`,** as a whole, and all clients
share them. In a trial with the 64 of 4 KB above, a list of 248 KB went out, and one of
270 KB was a 500. A client has 30 seconds for each buffer, so one that reads slowly on
purpose can hold a long list for many minutes. Meanwhile a long list for somebody else is
a 500, and when no buffer is left at all, every request is a 503. So give long lists out
in pieces, such as `/rooms?from=100`, with a parameter
`web::query<"from", std::uint32_t, 0>`, or set more memory aside.

## When it goes wrong

| Status | When | Body |
|---|---|---|
| 400 | the body is not the JSON of your struct | JSON: `detail` in words, `pointer` to the member |
| 400 | the request is broken, or a number in the path is too large for its type | text |
| 404 | no such path, `/rooms/seven` and `/rooms/-1` among them, or your `web::not_found()` | text |
| 405 | the path exists, with another method | text |
| 413 | the body is larger than its limit, or the request's memory has no room for its spans and texts | text, which differs with the limit |
| 415 | `Content-Type` is missing or is not JSON, or names another `charset` than UTF-8, or the body is compressed | text |
| 422 | your `check()` found something | JSON, as for the 400, with your two texts |
| 422 | your `web::unprocessable()` | text |
| 500 | your function or `check()` threw; the answer found too few buffers, or holds an infinite number, a NaN, or text that is not UTF-8 | none |
| 503 | all connections are taken, no buffer is left to begin an answer, or the heap has no room for the body's strings and vectors, or for what your `check()` takes of it; or your `web::unavailable(seconds)` | none for the first, else text |
| 507 | your `web::insufficient_storage()` | text, `Insufficient Storage` |

HTTP itself adds a few, such as 408 for a body that comes too slowly and 431 for a head
over about 8 KB. So a client looks at the status and the `Content-Type` before it reads a
body as JSON.

**After a 500, what your function had changed stays changed.** Check first and change
last, as `change_room` does: that helps when a function throws. It does not when the
answer could not be written. The change is made then, the client sees a 500, and one that
repeats its POST adds a second room.

The 400 for a body, and the 422 of a `check()`, follow RFC 9457, "problem details", and
tell the first mistake only. `pointer` is empty when no single member is meant, as with
the missing bracket above. An object with `answer_refusal`
([`web`'s guide](../web/USAGE.md#when-it-goes-wrong)) writes these two answers as well, in
its own form, and is not told which member was wrong.

`curl -d` sends another `Content-Type` than JSON. Write `curl -X PUT --json '{...}'`,
which needs curl 7.82; without `-X` it is a POST.

## Testing your program

A router is an object that is called with a request, so a test needs no server and no
port. `ask`, from `<vtr/web/testing/ask.hpp>`, makes the request and gives you the
answer's `status`, `body`, `content_type` and `location`:

<!-- example: examples/web_json_check.cpp#checks -->
```cpp
int main() {
  house home;
  web::router<house_api, house> app(home);
  int wrong = 0;
  const auto expect = [&](const web::testing::answer& got, int status, std::string_view body) {
    if (got.status == status && got.body == body)
      return;
    ++wrong;
    std::println("wanted {} {}\n   got {} {}", status, body, got.status, got.body);
  };
  expect(ask(app, "GET", "/rooms"), 200, "[]");
  expect(ask(app, "POST", "/rooms", R"({"name":"attic","wanted":16})"), 201,
         R"({"id":0,"name":"attic","wanted":16})");
  for (int i = 1; i < 8; ++i)
    (void)ask(app, "POST", "/rooms", R"({"name":"cell","wanted":12})");
  expect(ask(app, "POST", "/rooms", R"({"name":"one too many","wanted":12})"), 507,
         "Insufficient Storage\n");
  expect(ask(app, "PUT", "/rooms/3", R"({"name":"cell","wanted":95})"), 422,
         R"({"title":"Unprocessable Content","status":422,"detail":"between 5 and 30",)"
         R"("pointer":"/wanted"})");
  expect(ask(app, "POST", "/readings", R"({"list":[{"room":3,"celsius":11.75}]})"), 204, "");
  expect(ask(app, "GET", "/rooms/3"), 200,
         R"({"id":3,"name":"cell","wanted":12,"measured":11.75})");
  std::println("{} wrong", wrong);
  return wrong == 0 ? 0 : 1;
}
```

<!-- output: examples/web_json_check.out -->
```text
0 wrong
```

The state is an ordinary object: a test can look at it afterwards, or set what it likes.

`ask` differs from the server in this: an answer of more than 64 KB is a 500, an exception
comes out of `ask`, and `max_body` is not looked at. The host that it asks for is
`localhost`, so with the `web::host<"127.0.0.1">` from above every answer is a 404 until
you say `ask(app, "GET", "/rooms", "", {.host = "127.0.0.1"})`. In the same place,
`.content_type = "text/plain"` gets you the 415. It is for tables of plain functions only.
With one coroutine in the table it does not compile, as an answer of that comes later,
from a server.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

It works from the structs to the socket, and is fuzzed with broken bodies. It is
experimental. On a laptop of 2014 the router and the JSON took 0.9 µs to read one item and
answer it, and 0.35 µs to write one, without the network
([measured](README.md#benchmarks)).

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `static vtr::fixed_buffer_pool<16384, 64> requests;` breaks 1: half of `main` is memory
  and plumbing that a newcomer copies without understanding it. Wanted: the one line of
  `web::run`, as a library that a program outside this repository can link.
- `return web::insufficient_storage();` breaks 2: from inside a function the client learns
  that something is wrong, and not that there is room for 8. Wanted:
  `return web::problem{"no room for a ninth", ""};` with a status, answered as what
  `check()` finds is.
- "Only the body's own `check()` is asked" breaks 4: a body with a list of wishes has to
  go through them itself. Wanted: that each one's `check()` is asked, and the pointer in
  the answer says which it was, `/wishes/3/wanted`.
