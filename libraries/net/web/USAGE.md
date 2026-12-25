# web: routes to plain functions, checked when they compile

A device has a few things to show and a few to change: its lamps, a reading, a switch.
Each should be a URL, each URL a function, and each part of the URL a parameter of the
right type, with the refusals (no such lamp, the wrong method, a number too large)
answered without code of yours. This library is that router: the table of routes is a
type, two routes that would take the same request do not compile, and a handler is a
function whose parameters say what it needs, the application's state, a capture of the
path, a query value or the request's memory. It does no I/O of its own:
[`http`](../http/USAGE.md) or `http2` serves it, on Linux or in an image without an
operating system.

**On an ordinary computer, look elsewhere first.** [Drogon](https://github.com/drogonframework/drogon)
and [Crow](https://github.com/CrowCpp/Crow) are web frameworks with years of outside use,
sessions, templates and every processor core; [cpp-httplib](https://github.com/yhirose/cpp-httplib)
has routes by regular expression in one header. None was installed here, so none was
measured. Take this one where the table must be known when the program compiles (a
footprint gate, an image), where every request's memory must come from its own arena,
or where the same table is served by HTTP/1.1 and HTTP/2 alike. For JSON in and out,
[`web-json`](../web-json/USAGE.md) adds bodies to the parameters.

## A first program

The lamps of a house: a list, one lamp, and a switch for each, served on io_uring's
sockets with one more route that sends each change as it happens (below):

<!-- example: examples/web_first.cpp -->
```cpp
// The lamps of a house over HTTP (lamps.hpp): read them, switch them, and follow their
// changes as server-sent events. Serves on 127.0.0.1, port 8080 or the one given; ends
// with Ctrl-C. Try: curl -X POST http://127.0.0.1:8080/lamps/1/on
#include "lamps.hpp"
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <print>
#include <vtr/exec/event_loop.hpp>
#include <vtr/http/server.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/uring/legacy.hpp>
#include <vtr/web/events.hpp>

// Sends the lamps as an event when they have changed, looking ten times a second, for as
// long as the client listens.
vtr::task<void> follow(web::event_writer& events, house& home, vtr::exec::executor& loop) {
  std::uint64_t seen = ~std::uint64_t{0};
  for (;;) {
    if (home.changes != seen) {
      seen = home.changes;
      char text[64];
      const int n = std::snprintf(text, sizeof text, "hall=%d kitchen=%d porch=%d",
                                  home.lamps[0].on, home.lamps[1].on, home.lamps[2].on);
      if (!co_await events.send({.data = std::string_view(text, static_cast<std::size_t>(n))}))
        co_return; // the client has gone
    }
    if (!co_await loop.sleep_for(vtr::time::milliseconds(100), events.stop()))
      co_return; // the client has gone, or the server stops
  }
}

struct site : web::routes<lamp_routes, web::events<"/changes", follow>> {};

int main(int argc, char** argv) {
  std::uint16_t port = 8080;
  if (argc > 1 &&
      std::from_chars(argv[1], argv[1] + std::strlen(argv[1]), port).ec != std::errc{}) {
    std::println(stderr, "{} is no port", argv[1]);
    return 1;
  }
  vtr::uring::ring ring;
  if (!ring.init()) {
    std::println(stderr, "no io_uring here");
    return 1;
  }
  auto listener =
      vtr::uring::legacy::listen(ring, {vtr::io::ipv4_address::from_octets(127, 0, 0, 1), port});
  if (!listener) {
    std::println(stderr, "cannot listen on port {}", port);
    return 1;
  }
  std::println("http://127.0.0.1:{}/lamps", listener->local_endpoint().port());
  std::fflush(stdout);

  vtr::uring::monotonic_clock clock;
  vtr::exec::executor executor{vtr::time::clock_ref(clock)};
  house home;
  web::router<site, house, vtr::exec::executor> app(home, executor);

  vtr::paged_buffer_pool<> requests{16384}; // a connection's buffer
  vtr::paged_buffer_pool<> answers{4096};   // a response's
  const vtr::http::server_config config;
  vtr::http::server_stats stats;
  vtr::io::cancel_source stop;
  constexpr unsigned connections = 64; // at once; the next one is answered 503
  vtr::exec::run(executor,
                 vtr::http::serve(*listener, executor, executor, requests, answers, app, config,
                                  stats, connections, stop.token()),
                 ring);
}
```

The state and the routes it serves, in a header of their own so that a test can ask them
too:

<!-- example: examples/lamps.hpp#lamps -->
```cpp
struct lamp {
  std::string_view name;
  bool on = false;
};

// The application's state: the router hands it by reference to each handler that names
// it as a parameter.
struct house {
  std::array<lamp, 3> lamps{{{"hall"}, {"kitchen"}, {"porch"}}};
  std::uint64_t changes = 0; // counts each switch, for the events route
};

// "hall: off" and so on, a line per lamp, in the request's arena.
web::result<std::string_view, web::insufficient_storage_t> list(house& home, web::arena& arena) {
  auto text = arena.make_array<char>(home.lamps.size() * 32);
  if (!text)
    return web::insufficient_storage(); // the request's memory is gone: 507
  std::size_t used = 0;
  for (const lamp& each : home.lamps)
    used += static_cast<std::size_t>(std::snprintf(text.data() + used, text.size() - used,
                                                   "%.*s: %s\n", static_cast<int>(each.name.size()),
                                                   each.name.data(), each.on ? "on" : "off"));
  return std::string_view(text.data(), used);
}

// `id` is the `{id}` of the path, read as a number: "/lamps/x" is no route, so 404.
web::result<std::string_view, web::not_found_t> one(house& home, std::uint32_t id) {
  if (id >= home.lamps.size())
    return web::not_found();
  return std::string_view(home.lamps[id].on ? "on\n" : "off\n");
}

web::result<std::string_view, web::not_found_t> turn(house& home, std::uint32_t id, bool on) {
  if (id >= home.lamps.size())
    return web::not_found();
  if (home.lamps[id].on != on) {
    home.lamps[id].on = on;
    ++home.changes;
  }
  return std::string_view(on ? "on\n" : "off\n");
}
auto turn_on(house& home, std::uint32_t id) { return turn(home, id, true); }
auto turn_off(house& home, std::uint32_t id) { return turn(home, id, false); }

using lamp_routes = web::group<"/lamps", web::get<"", list>, web::get<"/{id}", one>,
                               web::post<"/{id}/on", turn_on>, web::post<"/{id}/off", turn_off>>;
```

What a client sees, the changes on a connection held open beside the others:

<!-- output: examples/web_first.out -->
```text
GET /changes (held open)
  data:hall=0 kitchen=0 porch=0
GET /lamps
  200 hall: off | kitchen: off | porch: off
POST /lamps/1/on
  200 on
  event: data:hall=0 kitchen=1 porch=0
POST /lamps/2/on
  200 on
  event: data:hall=0 kitchen=1 porch=1
GET /lamps/1
  200 on

GET /lamps/7
  404 Not Found
GET /lamps/x
  404 Not Found
DELETE /lamps/1
  405 Method Not Allowed  Allow: GET, HEAD
POST /lamps
  405 Method Not Allowed  Allow: GET, HEAD
BREW /lamps
  501 Not Implemented
```

Nothing in the program answers 404, 405 or 501: the router does, from the table. `{id}`
is read as the parameter's type, so `/lamps/x` matches no route. Two routes that could
take the same request, `get<"/{id}", one>` beside `get<"/{name}", by_name>`, are a
compile error, and so is a parameter that no part of the route gives.

What it costs: no route allocates but `list`, which takes its text from the request's
arena (`web::arena&`), given back when the answer has gone; the router itself holds no
memory of its own. The table is matched by code made when it compiles. The router is
`http`'s handler, so the server's buffers and frames are `http`'s
([its guide](../http/USAGE.md#a-first-program)).

Link `vtr::web`, and for the program as it stands `vtr::uring`, `vtr::executor` and
`vtr::pools`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Send each change as it happens

A page that shows the lamps should not ask every second. An events route keeps the
response open and sends server-sent events (a browser's `EventSource`), each one awaited
until it has gone, so a slow page holds one buffer:

<!-- example: examples/web_first.cpp#events -->
```cpp
// Sends the lamps as an event when they have changed, looking ten times a second, for as
// long as the client listens.
vtr::task<void> follow(web::event_writer& events, house& home, vtr::exec::executor& loop) {
  std::uint64_t seen = ~std::uint64_t{0};
  for (;;) {
    if (home.changes != seen) {
      seen = home.changes;
      char text[64];
      const int n = std::snprintf(text, sizeof text, "hall=%d kitchen=%d porch=%d",
                                  home.lamps[0].on, home.lamps[1].on, home.lamps[2].on);
      if (!co_await events.send({.data = std::string_view(text, static_cast<std::size_t>(n))}))
        co_return; // the client has gone
    }
    if (!co_await loop.sleep_for(vtr::time::milliseconds(100), events.stop()))
      co_return; // the client has gone, or the server stops
  }
}

struct site : web::routes<lamp_routes, web::events<"/changes", follow>> {};
```

`events.send` says false once the client has gone, and `events.stop()` is a token that the
router requests when it goes or the server stops: the sleep ends with it, so a closed page
ends its loop at once and not at the next change. Its path is literal, it takes no
predicates, and its parameters after the writer are state objects or the request's head.
A table without an events route has none of this code.

A handler can also be a coroutine that waits for something before it answers (another
server, a device): it returns `web::handler_task<T>`, its frame lives in the request's
arena, and its answer goes out when it finishes. The README's "Coroutine handlers" and
`fetch.hpp` show it; no example of this guide has one yet.

## When it goes wrong

The router answers what it can tell from the request and the table, before or instead
of your handler, and counts it in `router_stats`:

| The request | The answer |
|---|---|
| a path that no route has, or a capture of the wrong form (`/lamps/x`) | 404 |
| a path that a route has, with another method | 405, with `Allow` |
| a method that no route names and no standard defines (`BREW`) | 501 |
| a capture or a query value that does not fit its type, a bad escape, a required query missing | 400 |
| a route's `accepts<...>` that the `Accept` field refuses | 406, with `Vary: Accept` |
| a route's `content_type<...>` that the request's does not match | 415 |
| a handler that throws, or memory the arena refuses for a decoded value or a frame | 500 |

A handler answers its own outcomes with `web::result<T, Errors...>`: `list` above can say
507 (`web::insufficient_storage()`) and nothing else, because the type names only that
one. Statuses whose reason `http` does not know go out as `HTTP/1.1 507 Status` (406, 409,
415, 422 and 507 among them, the router's own 406 and 415 too; a client reads the number).
What a handler throws is a bare 500, unless the router's state holds an error handler
(`web::basic_error_page`, `errors.hpp`, shows the exception and where it was thrown).

Two things the router cannot see. A text that a capture or query gives is decoded and
refused when it holds a control byte, a `/`, or `.` and `..` (so a join onto a folder
stays inside it), but any other byte reaches the handler as data. And `web::arena&` is
the request's own: a handler that calls its `release()` frees the parameters it was given.

## Testing your program

A table without coroutine handlers can be asked without a server or a network:
`web::testing::ask(app, method, target)` hands the request to the router by a call and
gives the status and the body as text. It is in `web-json`'s headers
(`vtr/web/testing/ask.hpp`), so a test links `vtr::web-json` too:

<!-- example: examples/web_lamps_test.cpp#test -->
```cpp
int wrong = 0;

void expect(const web::testing::answer& got, int status, std::string_view body) {
  const bool right = got.status == status && got.body == body;
  std::println("{} {} {}", right ? "ok   " : "WRONG", got.status,
               std::string_view(got.body).substr(0, got.body.find('\n')));
  wrong += !right;
}

int main() {
  house home;
  web::router<lamp_api, house> app(home);
  expect(web::testing::ask(app, "GET", "/lamps"), 200, "hall: off\nkitchen: off\nporch: off\n");
  expect(web::testing::ask(app, "POST", "/lamps/2/on"), 200, "on\n");
  expect(web::testing::ask(app, "POST", "/lamps/2/on"), 200, "on\n"); // twice: one change
  expect(web::testing::ask(app, "GET", "/lamps/2"), 200, "on\n");
  expect(web::testing::ask(app, "GET", "/lamps/3"), 404, "Not Found\n");
  // Digits that do not fit the parameter's type: the route matched, its capture did not.
  expect(web::testing::ask(app, "GET", "/lamps/4294967296"), 400, "Bad Request\n");
  std::println("changes: {}", home.changes);
  wrong += home.changes != 1;
  return wrong == 0 ? 0 : 1;
}
```

<!-- output: examples/web_lamps_test.out -->
```text
ok    200 hall: off
ok    200 on
ok    200 on
ok    200 on
ok    404 Not Found
ok    400 Bad Request
changes: 1
```

What `ask` leaves out is the server: its body limit, its timeouts and the heads as they
are sent. A table with an events route or a coroutine handler is tested through a server
over simulated streams, as [`http`'s guide](../http/USAGE.md#testing-your-program) does.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The routing is what a real program needs: typed captures and queries, refusals from the
table, groups and controllers, content negotiation, events, coroutine handlers, and an
error page, all checked when the table compiles and none of it in a program that does
not name it. What it lacks is around it: the program writes the whole of `http`'s server
setup, a test needs another component's header, and text answers are built by hand.

"Breaks 1" means the first of the five points, and what is in quotation marks is from the
README.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `vtr::http::serve(*listener, executor, executor, requests, answers, app, config, stats,
  connections, stop.token())` breaks 1: a routed program repeats `http`'s whole server
  setup, ten arguments and two pools. The hosts in `platforms/web-host` have
  `web::run<api>(state)`, which no program outside the tree can link. Wanted:
  `web::serve<site>(home, executor, at)` in this library.
- `return std::string_view(home.lamps[id].on ? "on\n" : "off\n");` breaks 1: a
  `web::result<std::string_view, ...>` takes no `const char*`, so a literal chosen by `?:`
  is cast by hand. Wanted: `return home.lamps[id].on ? "on\n" : "off\n";`.
- `auto text = arena.make_array<char>(home.lamps.size() * 32);` breaks 1: a text answer
  made of values is sized by a guess and formatted by hand (`snprintf`, below it). Wanted:
  `return web::text(arena, "{}: {}\n", ...)`, or a writer bound as a parameter.
- `#include <vtr/web/testing/ask.hpp>` breaks 3: the way to test a table lives in another
  component, so the test links `vtr::web-json` too. Wanted: `vtr/web/testing/ask.hpp` in
  `web`.
- `if (!co_await loop.sleep_for(vtr::time::milliseconds(100), events.stop()))` breaks 4: an
  events route looks for changes ten times a second, because the router has no way for
  state to wake its streams. Wanted: `co_await home.changed.wait(events.stop())`, a change
  that wakes every listener.
- "The reason phrase of a status that `http` does not name" breaks 2: the server knows the
  reason of 22 statuses, and 406, 409, 415, 422 and 507, which the router or a result type
  can answer, are not among them; they go out as `HTTP/1.1 507 Status`. Wanted: the reason
  of every status RFC 9110 defines.
- "A coroutine handler that streams its response" breaks 4: is not supported; only an
  events route streams. Wanted: a route that writes a large answer in pieces, as `http`'s
  streaming handler does.
