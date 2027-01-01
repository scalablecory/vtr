# web: routes to plain functions, checked when they compile

A device has a few things to show and a few to change: its lamps, a reading, a switch.
Each should be a URL, each URL a function, and each part of the URL a parameter of the
right type, with the refusals (no such path, the wrong method, a number too large)
answered without code of yours. This library is that router: the table of routes is a
type, two routes that would take the same request with neither the more specific do not
compile, and a handler is a function whose parameters say what it needs, the
application's state, a capture of the path, a query value or the request's memory. The
router does no I/O of its own:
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

// Sends the lamps as an event when they have changed, looking ten times a second, and a
// comment every 15 s while nothing changes: a client that vanished without closing is
// found by a send that fails, never by waiting.
vtr::task<void> follow(web::event_writer& events, house& home, vtr::exec::executor& loop) {
  std::uint64_t seen = ~std::uint64_t{0};
  for (unsigned quiet = 0;; ++quiet) {
    bool sent = true;
    if (home.changes != seen) {
      seen = home.changes;
      quiet = 0;
      char text[64];
      const int n = std::snprintf(text, sizeof text, "hall=%d kitchen=%d porch=%d",
                                  home.lamps[0].on, home.lamps[1].on, home.lamps[2].on);
      sent = co_await events.send({.data = std::string_view(text, static_cast<std::size_t>(n))});
    } else if (quiet == 150) {
      quiet = 0;
      sent = co_await events.comment("still here");
    }
    if (!sent)
      co_return; // the response failed: the client gone, write_timeout, or no buffer
    if (!co_await loop.sleep_for(vtr::time::milliseconds(100), events.stop()))
      co_return; // the client has gone, or the server stops
  }
}

struct site : web::routes<lamp_routes, web::events<"/changes", follow>> {};

int main(int argc, char** argv) {
  std::uint16_t port = 8080;
  if (argc > 1) {
    const char* end = argv[1] + std::strlen(argv[1]);
    const auto [last, ec] = std::from_chars(argv[1], end, port);
    if (ec != std::errc{} || last != end) { // all digits, and in range
      std::println(stderr, "{} is no port", argv[1]);
      return 1;
    }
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
  // At once, each open events stream among them; the next one is answered 503 and closed
  // (a client that had sent its request may see only a reset: lingering_rejections).
  constexpr unsigned connections = 64;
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
#include <array>
#include <cstdint>
#include <cstring>
#include <string_view>
#include <vtr/web/router.hpp>

namespace web = vtr::web;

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

// "hall: off" and so on, a line per lamp (only those that are on, for "?lit=true"), in
// the request's arena. A `lit` that is not "true" or "false" counts as false.
web::result<std::string_view, web::unavailable_t> list(house& home, web::arena& arena,
                                                       web::query<"lit", bool, false> lit) {
  std::size_t size = 0;
  for (const lamp& each : home.lamps)
    size += each.name.size() + std::strlen(": off\n");
  auto text = arena.make_array<char>(size);
  if (!text)
    return web::unavailable(1); // the request's memory is gone: 503, ask again in 1 s
  std::size_t used = 0;
  for (const lamp& each : home.lamps) {
    if (lit.value && !each.on)
      continue;
    const std::string_view state = each.on ? ": on\n" : ": off\n";
    std::memcpy(text.data() + used, each.name.data(), each.name.size());
    std::memcpy(text.data() + used + each.name.size(), state.data(), state.size());
    used += each.name.size() + state.size();
  }
  return std::string_view(text.data(), used);
}

// `id` is the `{id}` of the path, read as a number: "/lamps/x" is no route, so the
// router's 404; "/lamps/7" is this one's.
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

// The table alone, for the test: a struct, so that the router's functions are named for it.
struct lamp_api : web::routes<lamp_routes> {};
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

Nothing in the program answers 405 or 501, or the 404 of `/lamps/x`: the router does,
from the table. `{id}` is read as the parameter's type, so `/lamps/x` matches no route;
`/lamps/7` matches, and its 404 is `one`'s own. Two routes that could take the same
request, `get<"/{id}", one>` beside `get<"/{name}", by_name>`, are a compile error, and
so is a parameter that no part of the route gives; a literal segment beside a capture
(`/lamps/all` beside `/lamps/{id}`) is not, and the literal wins.

The parameters a handler can name, in any order: state objects the router was given
(`house&`), captures by their name in the path (`std::uint32_t id`), query values
(`web::query<"lit", bool, false>`, which takes its default when the value is missing or
does not convert; `web::required_query<"name", T>`, which answers 400 then; both do for
one that is sent twice),
`web::arena&`, the request and the response (`const vtr::http::request&`,
`vtr::http::response&`) and the server's stop
(`vtr::io::cancel_token`); `bind.hpp`'s header comment lists the rest. A handler's view
into its arena lives until the answer has gone; a view into its own stack does not.

What it costs: no route allocates but `list`, which takes its text from the request's
arena (`web::arena&`), given back when the answer has gone, and answers 503 at once when
the arena refuses; the router itself holds no memory of its own. The table is matched by
code made when it compiles. The router is `http`'s handler, so the server's buffers and
frames are `http`'s ([its guide](../http/USAGE.md#a-first-program)).

Link `vtr::web`, and for the program as it stands `vtr::uring`, `vtr::executor` and
`vtr::pools`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Send each change as it happens

A page that shows the lamps should not ask every second. An events route keeps the
response open and sends server-sent events (a browser's `EventSource`), each one awaited
until it has gone, so a slow page holds one buffer:

<!-- example: examples/web_first.cpp#events -->
```cpp
// Sends the lamps as an event when they have changed, looking ten times a second, and a
// comment every 15 s while nothing changes: a client that vanished without closing is
// found by a send that fails, never by waiting.
vtr::task<void> follow(web::event_writer& events, house& home, vtr::exec::executor& loop) {
  std::uint64_t seen = ~std::uint64_t{0};
  for (unsigned quiet = 0;; ++quiet) {
    bool sent = true;
    if (home.changes != seen) {
      seen = home.changes;
      quiet = 0;
      char text[64];
      const int n = std::snprintf(text, sizeof text, "hall=%d kitchen=%d porch=%d",
                                  home.lamps[0].on, home.lamps[1].on, home.lamps[2].on);
      sent = co_await events.send({.data = std::string_view(text, static_cast<std::size_t>(n))});
    } else if (quiet == 150) {
      quiet = 0;
      sent = co_await events.comment("still here");
    }
    if (!sent)
      co_return; // the response failed: the client gone, write_timeout, or no buffer
    if (!co_await loop.sleep_for(vtr::time::milliseconds(100), events.stop()))
      co_return; // the client has gone, or the server stops
  }
}

struct site : web::routes<lamp_routes, web::events<"/changes", follow>> {};
```

`events.send` and `events.comment` say false once the response has failed (the client
gone, `write_timeout` passed, no buffer), and stay false. `events.stop()` is a token that
`http`'s connection requests when the client closes or the server stops (this program
never stops; Ctrl-C ends it): the sleep ends with it, so a page that closes ends its loop
at once and not at the next change. A client that half-closes its side after the request
is taken for gone.

You needn't say when the bytes shall leave. An event goes as soon as the other handlers
that are ready have had their turn, which is at once when there are none. So when a
hundred pages wait for one change, their events leave together. A handler that computes
for long after a `send`, without waiting for anything, keeps the event back for that long:
it says `co_await events.flush()` first, and what it has sent is on its way when that
returns.

A handler that streams a page or a file through the server's own `response_stream` needn't
say it either: the server fills buffers and lets the rest go when the handler is done.
There `out.flush()`, or `io::flush` beside the write, is for a reader who shall see it now
([more, write or flush](../../io/async-io/USAGE.md#say-whether-more-is-coming)). Before a
long computation, await `out.flush()`:
`co_await out.write(row); co_await out.flush(); compute();`. Over HTTP/1.1 and HTTP/2 the
bytes have left when a flush returns; HTTP/3 sends when the handler next waits for
something.

Each open stream holds one of `connections` for as long as it is open, so count the pages
you expect against that limit. A client that vanishes without closing (a pulled cable) is
not seen while nothing is sent: the comment every fifteen seconds is what finds it, when
the kernel gives up on the unanswered bytes (minutes, by its retransmission limit) and the
send fails. Without the comment such a stream would hold its connection for ever.

An events route's path is literal, it takes no predicates, and its parameters after the
writer are state objects or the request's head. A table without an events route has none
of this code.

A handler can also be a coroutine that waits for something before it answers (another
server, a device): it returns `web::handler_task<T>`, its frame lives in the request's
arena, and its answer goes out when it finishes. The README's "Coroutine handlers" and
`fetch.hpp` show it; no example of this guide has one yet.

## Let only a customer in

Some routes are for everybody, and some are for the person they are about. Put those into
a group, and a filter in front of them that finds out who asks:

<!-- example: examples/web_accounts.cpp#filter -->
```cpp
#include <array>
#include <span>
#include <vtr/crypto/bytes.hpp>
#include <vtr/http/parser.hpp>
#include <vtr/web/bind.hpp>
#include <vtr/web/router.hpp>

namespace web = vtr::web;

struct customer {
  std::string_view name, bill;
};

struct shop {
  struct account {
    std::string_view token;
    customer owner;
  };
  std::array<account, 3> accounts{{{"q8Zr2vLw", {"Ann", "Ann: 12.50\n"}}, // from a database
                                   {"m3Xk9tPb", {"Bob", "Bob: 7.00\n"}},
                                   {"", {"Cat", "Cat: 3.00\n"}}}}; // has not signed in yet
};

// Who sends this request, or the answer 401: "Authorization: Bearer q8Zr2vLw" is Ann.
web::result<customer, web::unauthorized_t<"Bearer">> who_asks(shop& s,
                                                              web::field<"authorization"> given) {
  constexpr std::string_view scheme = "Bearer ";
  if (!vtr::http::iequal(given.value.substr(0, scheme.size()), scheme))
    return web::unauthorized<"Bearer">();
  const auto token = std::as_bytes(std::span(given.value.substr(scheme.size())));
  if (token.empty()) // else whoever sends none is the first account that has none
    return web::unauthorized<"Bearer">();
  for (const shop::account& each : s.accounts)
    if (vtr::crypto::equal(token, std::as_bytes(std::span(each.token)))) // not ==: see below
      return each.owner;
  return web::unauthorized<"Bearer">();
}

std::string_view prices() { return "lamp: 12.50\n"; }
std::string_view bill(const customer& c) { return c.bill; }
std::string_view news() { return "for customers only\n"; }

struct shop_api
    : web::routes<web::get<"/prices", prices>,
                  web::group<"/me", web::filter<who_asks>, // before each route of this group
                             web::get<"/bill", bill>, web::get<"/news", news>>> {};
```

What each request gets, with its `Authorization` field in brackets:

<!-- output: examples/web_accounts.out -->
```text
/prices []: 200 lamp: 12.50
/me/bill [Bearer q8Zr2vLw]: 200 Ann: 12.50
/me/bill [bearer m3Xk9tPb]: 200 Bob: 7.00
/me/news [Bearer m3Xk9tPb]: 200 for customers only
/me/news []: 401 Unauthorized
/me/bill [Bearer q8Zr2vL]: 401 Unauthorized
/me/bill [Bearer ]: 401 Unauthorized
/me/bill [Basic q8Zr2vLw]: 401 Unauthorized
```

`who_asks` runs before every route below `/me`. When it returns a customer, the handler
runs, and gets that customer if it asks for one; when it returns `web::unauthorized`, that
is the answer and the handler does not run. `news` never asks for the customer, and a
stranger does not get it either.

- A handler that takes a `const customer&` and stands outside of the group does not
  compile. One that does not take it is open to everybody there, so put a route that is
  not for everybody inside.
- Return who it is as a struct of your own, in a `web::result` that names the refusal. A
  `std::optional<customer>` or a pointer does not compile: the handler would run for
  nobody. Nor does a struct that is also read from a request's body (with `web-json`).
- To the router every customer that you return is somebody, also one with the number 0
  or with nothing in it, as an empty row of a database gives: look at what you found, and
  return `web::unauthorized` when it is nobody.
- A filter lets a request through by what it returns, and refuses it with a 4xx or 5xx
  alone. One that hands on the `200` of another server answers 500 and says in the
  server's log which filter it was.
- A path that no route has is 404 before anybody is asked, so a stranger can find out
  which paths exist.

Compare a secret with `vtr::crypto::equal`, never with `==`: `==` stops at the first byte
that differs, and its time tells a patient stranger how many were right. A database that
looks a token up compares it too: store a hash of each token, and look up the hash.

A filter that has to wait for that database is a coroutine: it returns
`web::handler_task<web::result<customer, web::unauthorized_t<"Bearer">>>` and takes a
`web::arena&`. A group may have several filters, each of which can take what the ones
before it found (`const customer&`) and answer `web::forbidden()`. Whoever can read the
connection can read the token: serve such routes over HTTPS alone.

Link `vtr::web` and `vtr::crypto`, and `vtr::web-json` for the call that asks the router
here without a network ([below](#testing-your-program)).

## Show what others have written

A guest book, a search, a list of orders: a page with texts in it that you did not write.
Write the HTML as it is, with the name of a member in braces where its value belongs:

<!-- example: examples/web_guest_book.cpp#page -->
```cpp
#include <string>
#include <vector>
#include <vtr/web/bind.hpp>
#include <vtr/web/page.hpp>
#include <vtr/web/router.hpp>

namespace web = vtr::web;
namespace http = vtr::http;

struct entry {
  int id;
  std::string name, words;
  bool today;
};
struct guest_book {
  std::vector<entry> entries;
};

// What every page has around it; `inside` adds the rest.
web::page in_our_layout(http::response& answer, std::string_view title, auto inside) {
  struct head {
    std::string_view title;
  };
  web::page out(answer);
  out.add<"<!DOCTYPE html>\n<html lang=\"en\">\n<title>{title}</title>\n"
          "<style>h1 {{ color: teal }}</style>\n<h1>{title}</h1>\n">(head{title});
  inside(out);
  out.add<"</html>\n">();
  return out;
}

web::page show(guest_book& book, web::query<"from", std::string_view> from,
               web::query<"today", bool> today, http::response& answer) {
  struct search {
    std::string_view from;
    bool today;
  };
  return in_our_layout(answer, "Guests & friends", [&](web::page& out) {
    out.add<"<form><input name=\"from\" value=\"{from}\">\n"
            "<input type=\"checkbox\" name=\"today\" value=\"true\" checked=\"{today}\"></form>\n">(
        search{from.value, today.value});
    for (const entry& each : book.entries)
      if (each.name.contains(from.value) && (each.today || !today.value))
        out.add<"<p id=\"e{id}\"><a href=\"/?from={name}\">{name}</a>: {words}</p>\n">(each);
  });
}

struct guest_book_site : web::routes<web::get<"/", show>> {};
```

Two requests, with what guests have left who tried to put HTML of their own on the page:

<!-- output: examples/web_guest_book.out -->
```text
GET /: 200
<!DOCTYPE html>
<html lang="en">
<title>Guests &amp; friends</title>
<style>h1 { color: teal }</style>
<h1>Guests &amp; friends</h1>
<form><input name="from" value="">
<input type="checkbox" name="today" value="true" ></form>
<p id="e1"><a href="/?from=Ann">Ann</a>: What a lovely lamp!</p>
<p id="e2"><a href="/?from=Tom%20%26%20Jerry">Tom &amp; Jerry</a>: &lt;script&gt;alert(&quot;boo&quot;)&lt;/script&gt;</p>
<p id="e3"><a href="/?from=%22%20onclick%3D%22boo%28%29">&quot; onclick=&quot;boo()</a>: 1 &lt; 2, isn&#39;t it?</p>
</html>
GET /?from=%26&today=true: 200
<!DOCTYPE html>
<html lang="en">
<title>Guests &amp; friends</title>
<style>h1 { color: teal }</style>
<h1>Guests &amp; friends</h1>
<form><input name="from" value="&amp;">
<input type="checkbox" name="today" value="true" checked=""></form>
<p id="e2"><a href="/?from=Tom%20%26%20Jerry">Tom &amp; Jerry</a>: &lt;script&gt;alert(&quot;boo&quot;)&lt;/script&gt;</p>
</html>
```

- Each value is escaped for the place where it stands: as text between tags and in quotes,
  as one word of an address behind a `/`, a `?` or a `#`. You cannot forget it, and there
  is no way to switch it off: HTML of your own is a piece, not a value.
- A `bool` in `checked`, `disabled`, `hidden` and their like puts the attribute there or
  leaves it out.
- `href="tel:{phone}"` and `href="mailto:{email}"` take a number and one mailbox. What is
  neither is left out: the link is there and does nothing.
- In a drawing `fill="{color}"` takes a color. A value that asks for a file is `none`.
- A piece begins and ends between tags. An element may begin in one piece and end in
  another, as `<html>` does in the layout.
- Where no text is safe, a value does not compile, and the message says what to write
  instead: `href="{url}"`, where a stranger's address could be a script; `onclick="..."`
  and `<script>`, which take a value from `data-value="{it}"`; a value without quotes;
  words that a browser obeys, as in `rel`, `target`, `type` or a script's `nonce`; and
  attributes that are not the standard's, as a library's `x-text`.
- In a script on the page, write a space behind each `<`: `i < n`. A piece has 8 KB at
  most; a longer script has a file of its own.
- An error page can be returned at any time, `if (!found) return missing(answer);`: what
  the first page had written is gone.
- A browser drops a line end right behind the tag of a `pre` element. It is kept when the
  value stands in the same piece as that tag.
- A brace that belongs to the text, as in a style, is written twice.
- Prices and other fractions: choose the places, `vtr::charconv::fixed(price, 2)`, and
  give the text.

The page is written straight into the answer. When there is no memory for all of it, the
answer is a 500, never a page that stops in the middle.

A text on a page can still do harm when a script of yours treats it as more than text:
`element.innerHTML = element.dataset.value` undoes all of this.

## When it goes wrong

The router answers what it can tell from the request and the table, before or instead
of your handler, and counts it in `router_stats`:

| The request | The answer |
|---|---|
| a path that no route has, or a capture of the wrong form (`/lamps/x`) | 404 |
| a path that a route has, with another method | 405, with `Allow` |
| a method that no route names and no standard defines (`BREW`) | 501 |
| a capture that does not fit its type or holds a bad escape; a required query missing or not converting | 400 |
| a route's `accepts<...>` that the `Accept` field refuses | 406, with `Vary: Accept` |
| a route's `content_type<...>` that the request's does not match | 415 |
| a body (with `web-json`) over its limit, or one the arena cannot hold | 413 |
| a handler that throws before its head went out; memory the arena refuses for a decoded value or a frame; a body with no buffer left | 500 (after the head: the stream is cut) |

An optional query that does not convert is not refused: it takes its default, as
`/lamps?lit=yes` does in the test below. The server answers before the router sees the
request: a head too large (431), the server's memory gone (503), and its timeouts
([`http`'s table](../http/USAGE.md#when-it-goes-wrong)).

A handler answers its own outcomes with `web::result<T, Errors...>`, whose errors are the
status tags `bad_request_t`, `forbidden_t`, `not_found_t`, `conflict_t`,
`unprocessable_t`, `unavailable_t` and `insufficient_storage_t`, a 401 that names its
challenge (`web::unauthorized_t<"Bearer">`, returned as `web::unauthorized<"Bearer">()`),
one or several (`web::result<T, web::not_found_t, web::conflict_t>`): `list` above can
say 503 (`web::unavailable(1)`, with `Retry-After: 1`) and nothing else, because its type
names only that one. A 401 carries the challenge as `WWW-Authenticate` (RFC 9110
15.5.2), and a runtime 401 with no declared challenge is answered 500 Internal Server
Error; every standard status the framework answers has its standard reason phrase.

Two outcomes of one status are told apart by a word:
`web::status_of<409, "sold_out">` beside `web::status_of<409, "not_yet_open">`, and
`web::unauthorized<"Bearer", "expired">()`. The word is the text of the answer.

An API whose answers are all JSON wants its refusals in JSON too. Give the router, or the
server, an object with `answer_refusal` (`refusals.hpp`): it returns the body of every
answer of 400 to 599 that no handler wrote, as a handler returns one, and may choose
another status with `web::with_status`.
[`web-server`'s guide](../web-server/USAGE.md#say-no-in-your-own-form) has a program. Its
fields stay the library's: `WWW-Authenticate`, `Allow`, `Retry-After`. It is asked for all
in the table above, for the outcomes of results and filters, and for what an HTTP/1.1
server refuses before the router sees it. It is not asked for these:

| The answer | What the client gets |
|---|---|
| over HTTP/2 and HTTP/3, what the server refuses itself: a head or a body too large (431, 413), a request too slow (408), no room (503), a handler's status that is none, as 700 (500) | the status and no body |
| plain HTTP to a port that speaks TLS | one line of text: to write `https://` |
| with `web::password`, what a stranger gets, and what is refused with its head (400, 408, 431, and 413 for a declared length) or finds no room (503), when it is not known yet who asks | the page or the line that asks for the password; the server's line of text; for the 503 no body |
| an error page's, when a `web::error_page` stands beside it | the page |
| what a handler wrote itself to a `http::response&`, or a type of yours with its `body_writer` | what it wrote |

When the body cannot be written, because it is longer than the server's buffer or is JSON
with text that is not UTF-8 (a header field can be anything), the client gets the status
with its usual words, as "Not Found". A refusal does not become a 401, 405, 407 or 426 if
it was none: each of these needs a field that only the library's own has, as `Allow`.

What a handler throws is a bare 500, unless the state you pass holds an error handler. One
comes with the library (`errors.hpp`): a page that says what was thrown, where, and what
called it. On a web host (a program made with `vtr_app(... TRACES)`) it is
`web::error_page`, and it names the functions, files and lines of your own code, also of a
short function that the compiler has inlined, and shows the lines themselves:

| Passed to `web::run` | What a client gets when a handler threw |
|---|---|
| nothing | a bare 500 |
| `web::error_page{}` | the page, with your source lines |
| `web::error_page{.source_lines = false}` | the page, with files and line numbers alone |
| `web::error_page{.shown = false}` | a bare 500, until something sets `shown` |
| `web::error_page_without_source{}` | the page, with files and line numbers alone, and no source line anywhere in the program |

**Everyone who can reach the server can read that page.** It is for development and for
demonstrations. On a public server leave it out, or let the program decide when it starts,
from an option of yours: `web::error_page{.shown = !public_server}`.

`shown` and `source_lines` may also change while the server runs. `run` keeps the page
among your state, so a handler that takes a `web::error_page&` reaches it and sets them;
the next failure is answered by what they then are, also that of a request already under
way. But such a route is a switch for whoever finds it: the router does not know who asks,
so the handler has to check that first.

A host runs one executor on one core and has one page. In a program that serves from
several cores, each with a router of its own, each router needs its own page too: they are
not safe to share, and a change in one is seen by that core's requests alone.

Two things the router cannot see. A capture is decoded and refused (400) when it holds a
control byte, `/`, `\`, or is `.` or `..`, so a join onto a folder that splits on `/` or
`\` stays inside it; `C:` or `~` are still data. A query value is refused only for a
control byte (it then takes its default, or is 400 when required), so `?file=../x` reaches
the handler. And `web::arena&` is the request's own: a handler that calls its `release()`
frees the parameters it was given.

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
  expect(web::testing::ask(app, "GET", "/lamps?lit=true"), 200, "porch: on\n");
  // A query value that does not convert takes its default: every lamp.
  expect(web::testing::ask(app, "GET", "/lamps?lit=yes"), 200,
         "hall: off\nkitchen: off\nporch: on\n");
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
ok    200 porch: on
ok    200 hall: off
ok    404 Not Found
ok    400 Bad Request
changes: 1
```

What `ask` leaves out is the server: its body limit, its timeouts, its refusal of target
bytes outside visible ASCII, and the heads as they are sent (a HEAD's body is kept). Its
arena is the heap, which never refuses, so the 503 of `list` is not reached here, and each
request carries `Content-Type: application/json` unless told otherwise. `ask` compiles for
a table with an events route but answers that route's path 404: a table with an events
route or a coroutine handler is tested through a server over simulated streams, as
[`http`'s guide](../http/USAGE.md#testing-your-program) does.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The routing is what a real program needs: typed captures and queries, refusals from the
table, groups and controllers, content negotiation, events, coroutine handlers, and an
error page, all checked when the table compiles and none of it in a program that does
not name it. What it lacks is around it: the program writes the whole of `http`'s server
setup, a test needs another component's header, and plain text answers are built by hand.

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
- `size += each.name.size() + std::strlen(": off\n");` breaks 1: a text answer made of
  values is sized by hand before it is written, and then copied in by hand: a guess
  instead, with `snprintf`, reads and writes past the arena's array when a name is longer.
  Wanted: `return web::text(arena, "{}: {}\n", ...)`, or a writer bound as a parameter.
- `} else if (quiet == 150) {` breaks 4: an events stream has no keep-alive of its own,
  and a client that vanished holds its connection until a send fails, so each handler
  counts its quiet turns and sends a comment. Wanted: `web::events<"/changes", follow,
  {.keepalive = 15s}>`, the comment sent by the route.
- `#include <vtr/web/testing/ask.hpp>` breaks 3: the way to test a table lives in another
  component, so the test links `vtr::web-json` too. Wanted: `vtr/web/testing/ask.hpp` in
  `web`.
- `if (!co_await loop.sleep_for(vtr::time::milliseconds(100), events.stop()))` breaks 4: an
  events route looks for changes ten times a second, because the router has no way for
  state to wake its streams. Wanted: `co_await home.changed.wait(events.stop())`, a change
  that wakes every listener.
- "A coroutine handler that streams its response" breaks 4: is not supported; only an
  events route streams. Wanted: a route that writes a large answer in pieces, as `http`'s
  streaming handler does.
