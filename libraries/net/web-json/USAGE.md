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
it has no login, and structs hold no `std::string` or `std::vector`
([what they can hold](../../formats/json/USAGE.md#read-lists-and-structs-in-structs)).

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
GET /rooms
  200 [{"id":0,"name":"kitchen","wanted":18.5,"measured":19.5},{"id":1,"name":"bath","wanted":23}]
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
  422 Unprocessable Content
PUT /rooms/0 (the same as text/plain)
  415 Unsupported Media Type
PUT /rooms/0 (a body of 535 bytes)
  413 Client Error
```

Link `vtr::web-json`, and for this server on Linux `vtr::uring`, `vtr::executor` and
`vtr::pools`.

### What it costs, and who can reach it

Two lines of `main` are the server's memory: 64 buffers of 16 KB for what comes in, one
for each connection and some to spare, and 64 of 4 KB for the answers. A body is kept
beside them, in memory that is taken for the request and given back after it. With the 500
bytes allowed here that is little. [Without a limit](#set-limits) a body may have 64 KB,
which is 3 MB for 48 clients.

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

The API is a file of its own, because the [tests](#testing-your-program) use it, too:

<!-- example: examples/house.hpp -->
```cpp
// The heating of a house as a web API: its rooms, their temperatures, and what is asked for.
#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <vtr/json/bounded.hpp>
#include <vtr/web/json.hpp>
#include <vtr/web/routes.hpp>

namespace json = vtr::json;
namespace web = vtr::web;

// What a client may say about a room.
struct wish {
  json::bounded<char, 20> name;
  double wanted = 0;
  static constexpr auto json =
      json::fields("name", &wish::name, "wanted", &wish::wanted, json::refuse_unknown);
};

// What it gets to see. `measured` is missing until the room's sensor has spoken.
struct room {
  std::uint32_t id = 0;
  json::bounded<char, 20> name;
  double wanted = 0;
  std::optional<double> measured;
  static constexpr auto json = json::fields("id", &room::id, "name", &room::name, "wanted",
                                            &room::wanted, "measured", &room::measured);
};

struct house {
  json::bounded<room, 8> rooms;
};

inline bool sensible(const wish& w) { return !w.name.empty() && w.wanted >= 5 && w.wanted <= 30; }

inline std::span<const room> all_rooms(const house& h) { return h.rooms.span(); }

inline web::result<room, web::not_found_t> one_room(const house& h, std::uint32_t id) {
  if (id >= h.rooms.size())
    return web::not_found();
  return h.rooms[id];
}

inline web::result<web::created_with<room>, web::unprocessable_t, web::insufficient_storage_t>
add_room(house& h, const wish& w) {
  if (!sensible(w))
    return web::unprocessable();
  const room added{static_cast<std::uint32_t>(h.rooms.size()), w.name, w.wanted, {}};
  if (!h.rooms.push_back(added))
    return web::insufficient_storage();
  return web::created(added);
}

inline web::result<room, web::not_found_t, web::unprocessable_t>
change_room(house& h, std::uint32_t id, const wish& w) {
  if (id >= h.rooms.size())
    return web::not_found();
  if (!sensible(w))
    return web::unprocessable();
  h.rooms[id].name = w.name;
  h.rooms[id].wanted = w.wanted;
  return h.rooms[id];
}

using house_api = web::routes<web::get<"/rooms", all_rooms>, web::get<"/rooms/{id}", one_room>,
                              web::post<"/rooms", add_room, web::json_limit<500>>,
                              web::put<"/rooms/{id}", change_room, web::json_limit<500>>>;
```

- **A parameter that is a struct with `json::fields` is read from the body.** A function
  can have one, for POST, PUT and PATCH. `house&` is your own object, and `id` comes from
  the `{id}` in the path. Where they stand among the parameters does not matter. With two
  `{...}` in a path, the first goes to the first parameter that is a number or a
  `std::string_view`, whatever the names are.
- **What you return is written as JSON:** a struct with `json::fields`, or a
  `std::span<const room>` as a list. A text goes out as plain text. `web::result` names
  the other answers that a function may give, here `not_found`, `unprocessable` and
  `insufficient_storage`; one that is missing from the list does not compile. With no list
  at all, `web::result<room>`, everything is allowed. There are also `bad_request`,
  `unauthorized`, `forbidden`, `conflict`, `no_content` and `unavailable(seconds)`, each
  with a type that ends in `_t`, in `<vtr/web/results.hpp>`. `web::created` answers 201.
- **The span is read after your function has returned,** so it must point into something
  that stays, such as `house`, and never into a local variable. For a list that you put
  together, return a struct with a `json::bounded<room, 8>` in it.
- **A member is required unless it is a `std::optional`.** One that is missing is a 400.
- **`wish` is what a client may send, `room` what it sees.** With one struct for both, a
  client could set `measured`. `json::refuse_unknown` lets it know that it cannot; without
  that, a member that is not in your struct is skipped.
- **JSON knows types, not sense.** That 95 degrees is no wish for a room is for `sensible`
  to say.

### Keep what was sent

`wish` holds its name in a `json::bounded<char, 20>`, that is, in itself, so a room can
keep it. **A `std::string_view` in such a struct points into the request, and is gone when
the request is answered.** Use one for what you only look at, and `json::bounded` for what
you store. The 20 are bytes, and an `é` has two of them. A longer name is refused with 400
and never cut. `name.view()` gives the text.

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
in pieces, such as `/rooms?from=100`, with a parameter `web::query<"from", std::uint32_t, 0>`,
or set more memory aside.

## When it goes wrong

| Status | When | Body |
|---|---|---|
| 400 | the body is not the JSON of your struct | JSON: `detail` in words, `pointer` to the member |
| 400 | the request is broken, or a number in the path is too large for its type | text |
| 404 | no such path, `/rooms/seven` and `/rooms/-1` among them, or your `web::not_found()` | text |
| 405 | the path exists, with another method | text |
| 413 | the body is larger than its limit | text, which differs with the limit |
| 415 | `Content-Type` is missing or is not JSON, or names another `charset` than UTF-8, or the body is compressed | text |
| 422 | your `web::unprocessable()` | text |
| 500 | your function threw; the answer found too few buffers, or holds an infinite number, a NaN, or text that is not UTF-8 | none |
| 503 | all connections are taken, or no buffer is left to begin an answer; or your `web::unavailable(seconds)` | none for the first, else text |
| 507 | your `web::insufficient_storage()` | text, `Server Error` |

HTTP itself adds a few, such as 408 for a body that comes too slowly and 431 for a head
over about 8 KB. So a client looks at the status and the `Content-Type` before it reads a
body as JSON.

**After a 500, what your function had changed stays changed.** Check first and change
last, as `change_room` does: that helps when a function throws. It does not when the
answer could not be written. The change is made then, the client sees a 500, and one that
repeats its POST adds a second room.

The 400 for a body follows RFC 9457, "problem details", and tells the first mistake only.
`pointer` is empty when no single member is meant, as with the missing bracket above.

`curl -d` sends another `Content-Type` than JSON. Write `curl -X PUT --json '{...}'`,
which needs curl 7.82; without `-X` it is a POST.

## Testing your program

A router is an object that is called with a request, so a test needs no server and no
port. This function makes the request:

<!-- example: examples/web_json_check.cpp#ask -->
```cpp
struct reply {
  int status = 0;
  std::string body;
};

template <class App>
reply ask(App& app, std::string_view method, std::string_view target, std::string_view json) {
  static vtr::fixed_buffer_pool<4096, 1> buffers;
  auto arena = vtr::alloc::arena_from(vtr::alloc::default_heap);
  const vtr::http::field type{"Content-Type", "application/json"};
  vtr::http::request_head head{};
  head.method = method;
  head.target = target;
  head.fields = &type;
  head.field_count = 1;
  const vtr::http::request request(head, std::as_bytes(std::span(json)), nullptr, arena);
  vtr::lease buffer = buffers.try_acquire(vtr::http::response::header_room);
  vtr::http::response response(buffer);
  app(request, response);
  const auto body = buffer.bytes();
  return {response.status, std::string(reinterpret_cast<const char*>(body.data()), body.size())};
}
```

<!-- example: examples/web_json_check.cpp#checks -->
```cpp
int main() {
  house home;
  web::router<house_api, house> app(home);
  int wrong = 0;
  const auto expect = [&](const reply& got, int status, std::string_view body) {
    if (got.status == status && got.body == body)
      return;
    ++wrong;
    std::println("wanted {} {}\n   got {} {}", status, body, got.status, got.body);
  };
  expect(ask(app, "GET", "/rooms", ""), 200, "[]");
  expect(ask(app, "POST", "/rooms", R"({"name":"attic","wanted":16})"), 201,
         R"({"id":0,"name":"attic","wanted":16})");
  for (int i = 1; i < 8; ++i)
    ask(app, "POST", "/rooms", R"({"name":"cell","wanted":12})");
  expect(ask(app, "POST", "/rooms", R"({"name":"one too many","wanted":12})"), 507,
         "Server Error\n");
  expect(ask(app, "POST", "/rooms", R"({"name":"hall"})"), 400,
         R"({"title":"Bad Request","status":400,"detail":"required member missing",)"
         R"("pointer":"/wanted"})");
  home.rooms[3].measured = 11.75; // what a sensor said
  expect(ask(app, "GET", "/rooms/3", ""), 200,
         R"({"id":3,"name":"cell","wanted":12,"measured":11.75})");
  expect(ask(app, "PUT", "/rooms/3", R"({"name":"","wanted":12})"), 422, "Unprocessable Content\n");
  std::println("{} wrong", wrong);
  return wrong == 0 ? 0 : 1;
}
```

<!-- output: examples/web_json_check.out -->
```text
0 wrong
```

The state is an ordinary object: a test sets what a sensor would, and looks at it
afterwards. The headers are `<vtr/arena/arena_from.hpp>`, `<vtr/pools/buffer_pool.hpp>` and
`<vtr/web/router.hpp>`; link `vtr::web-json`, `vtr::pools` and `vtr::arena`.

`ask` differs from the server in this: an answer of more than about 3000 bytes is a 500,
because there is one buffer, an exception comes out of `ask`, and `max_body` is not looked
at. With `web::host` in the table, set `head.host`, or everything is a 404.

**It is for tables of plain functions only.** As soon as one function in the table is a
coroutine, `ask` works for none of them: nothing runs, and every answer is a 200 without a
body. What `app(request, response)` returns has to be awaited then.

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
- `return web::unprocessable();` breaks 2: the client learns that something is wrong, and
  not that it was 95 degrees. Wanted: `web::problem(422, "between 5 and 30", "/wanted")`,
  answered as the 400 is.
- `reply ask(App& app, std::string_view method, std::string_view target, std::string_view json) {`
  breaks 1: everybody who tests has to write this function. Wanted:
  `web::testing::ask(app, "GET", "/rooms")`.
- `json::bounded<room, 8> rooms;` breaks 4: a service on a computer has a heap, and wants
  a `std::vector` and a `std::string`. Wanted: both, as in
  [json](../../formats/json/USAGE.md#where-it-stands).
- `inline std::span<const room> all_rooms(const house& h) { return h.rooms.span(); }`
  breaks 5: a span of a local variable compiles as well, and then reads what is gone.
  Wanted: a `json::bounded<room, 8>` that can be returned, which is refused today.
- `json::bounded<char, 20> name;` breaks 3: whoever writes a `std::string_view` there and
  keeps it holds a text that is gone. Wanted: a word in the handler's signature that says
  so, or a `std::string` that needs no such care.
