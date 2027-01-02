# hello-web: a web API that boots without an OS

hello-web is one C++ file,
[examples/hello-web/hello.cpp](../examples/hello-web/hello.cpp), and its colours in
another, [colors.cpp](../examples/hello-web/colors.cpp). Built for x86-64 UEFI, it is a
bootable image: a virtual machine starts it directly, with no operating system underneath.
The network stack, TLS 1.3, HTTP/1.1, HTTP/2 and HTTP/3 over QUIC, DHCP, DNS, mDNS, NTP,
the network driver, the coroutine runtime and the exception unwinder in it are all this
project's code, written from scratch; only the C++ standard library's headers come from
the toolchain.

![The event log's operations on the QEMU display, from the boot's timeline through a mix of HTTP/1.1, HTTP/2 and HTTP/3 requests, a QR code of the image's address in the Time zone's corner](../examples/hello-web/docs/event-log.gif)

*The image's screen under QEMU, from boot: each operation a bar in one of four lanes
(HTTP, TLS, NET, and OTHER for DNS, mDNS, DHCP, NTP and the boot) in its subsystem's
colour, and a line in its zone, a ring while it runs, then a check or a cross. The first
screen is the boot's timeline in the Web zone's BOOT rows: the platform ready with its
memory, the NIC up, the listeners, then the address and the clock, each at the instant it
happened. The QR code in the Time zone's corner opens `http://` and the leased address
(with no lease, the IPv6 address SLAAC gave, in a slightly larger code);
under QEMU's NAT that is the guest's own 10.0.2.15, which only the host reaches, through
its forwards. The lease and vtr.local's claim run at once, the claim's probes and
announcement shown as they go. QEMU's user-mode network carries the image's traffic
through the host's own connection: pool.ntp.org resolves to public pool servers and
time.home.arpa to the home network's own time server, and the clock moves from the RTC's
time to NTP's, the times turning to UTC. Then two live-log streams stay open, pinned live
at the Web zone's foot, while three clients on the host send requests at once: HTTP/1.1,
HTTP/2 on one TLS connection (one handshake line, then its requests) and HTTP/3 over QUIC,
JSON posted and read, a 404, a 400 and the two failing routes with a cross. A request is
handled in microseconds once its head has arrived, so its line ends at once, and only the
held `/log` streams stay live in the Web zone, saying "streaming". Each connection is an
operation with its handshake and requests under it, an HTTP/3 connection over QUIC too,
whose requests end when their FIN went; a request on the native stack says "acked at" once
the client acknowledged its last byte, and a strip at the left edge marks the newest
request's chain: the connection it runs under and what runs under it. The dashboard is
open in a browser through the traffic, and its live-log stream's row says "you" at its
label's end (the display's visitor: the page that opened the newest `/log` stream). At the
end a few requests come over new connections, one of each kind: HTTP/1.1 in plain text and
over TLS, HTTP/2 and HTTP/3. The last frame has their three handshakes, each with the
protocol that ALPN chose, their requests, and a live-log stream that is still open. The
Network zone keeps a live line for each open connection, its protocol and the requests it
has carried so far, and the Time zone shows ten whole lines of NTP's queries, their
offsets and the clock's moves. The status bar counts the operations in flight, the core's
busy share and the requests served. The user-mode network carries no multicast, so
vtr.local is advertised with nobody to answer, and its IPv6 is QEMU's own, not the LAN's.
Each frame is a QMP screendump, exact to the pixel
([still](../examples/hello-web/docs/event-log.png); the build is in
[docs/README.md](../examples/hello-web/docs/README.md)).*

## The whole application

```cpp
#include "colors.hpp"
#include <hello_web/dashboard.hpp>
#include <hello_web/dashboard_js.hpp>
#include <hello_web/log_js.hpp>
#include <hello_web/metrics_js.hpp>
#include <hello_web/waterfall_js.hpp>
#include <hello_web/zones_js.hpp>
#include <vtr/web/h2.hpp>
#include <vtr/web/h3.hpp>
#include <vtr/web/html.hpp>
#include <vtr/web/https.hpp>
#include <vtr/web/ipv6.hpp>
#include <vtr/web/json.hpp>
#include <vtr/web/link_local.hpp>
#include <vtr/web/live_log.hpp>
#include <vtr/web/log.hpp>
#include <vtr/web/mdns.hpp>
#include <vtr/web/metrics.hpp>
#include <vtr/web/ntp.hpp>
#include <vtr/web/script.hpp>
#include <vtr/web/stability.hpp>
#include <vtr/web/style.hpp>
#include <vtr/web/time_json.hpp>
#include <vtr/web/zoned_display.hpp>

namespace web = vtr::web;

struct item {
  std::optional<std::uint32_t> id;
  vtr::json::bounded<char, 32> name;
  static constexpr auto json = vtr::json::fields("id", &item::id, "name", &item::name);
};

struct store {
  item items[8] = {{0, "boot"}, {1, "serve"}, {2, "ship"}};
  std::uint32_t count = 3;
};

std::string_view hello() {
  return "Hello from vtr!\n";
}

web::html dashboard() {
  return {hello_web::dashboard};
}

web::style theme() {
  return {hello_web::theme_css};
}

web::script dashboard_panel() {
  return {hello_web::dashboard_js};
}

web::script metrics_panel() {
  return {hello_web::metrics_js};
}

web::script log_panel() {
  return {hello_web::log_js};
}

web::script waterfall_panel() {
  return {hello_web::waterfall_js};
}

web::script zones_panel() {
  return {hello_web::zones_js};
}

web::result<item, web::not_found_t> find(store& db, std::uint32_t id) {
  if (id < db.count)
    return db.items[id];
  return web::not_found();
}

std::span<const item> list(store& db) {
  return {db.items, db.count};
}

web::result<web::created_with<item>, web::insufficient_storage_t> add(store& db, item posted) {
  if (db.count == 8)
    return web::insufficient_storage();
  posted.id = db.count;
  return web::created(db.items[db.count++] = posted);
}

web::result<web::time_reading, web::unavailable_t> now(web::wall_clock& clock) {
  if (const auto time = clock.now())
    return web::reading(*time);
  return web::unavailable(clock.next_poll_s());
}

[[gnu::noinline]] void take(store& db, std::uint32_t n) {
  if (n > db.count)
    vtr::raise<vtr::state_conflict>(vtr::errc::out_of_range);
  db.count -= n;
}

vtr::task<void> ship(store& db) {
  take(db, 9);
  co_return;
}

struct order_failed : std::exception {
  const char* what() const noexcept override { return "the order could not ship"; }
};

web::handler_task<std::string_view> fail(store& db, web::arena&) {
  try {
    co_await ship(db);
  } catch (const vtr::state_conflict&) {
    std::throw_with_nested(order_failed{});
  }
  co_return "shipped\n";
}

struct oops : std::exception {
  const char* what() const noexcept override { return "<oops> & \"why\""; }
};

std::string_view fail_plain() {
  throw oops{};
}

using api = web::routes<
  web::get<"/", hello, web::accepts<"text/plain">>,
  web::get<"/", dashboard, web::accepts<"text/html">>,
  web::get<"/theme.css", theme>,
  web::get<"/dashboard.js", dashboard_panel>,
  web::get<"/items/{id}", find>,
  web::get<"/items", list>,
  web::post<"/items", add>,
  web::get<"/now", now>,
  web::get<"/ntp", web::time_status_page, web::accepts<"text/plain">>,
  web::get<"/ntp", web::time_status_json, web::accepts<"application/json">>,
  web::get<"/stability", web::stability_json>,
  web::get<"/metrics", web::metrics_json>,
  web::get<"/metrics.js", metrics_panel>,
  web::events<"/log", web::log_stream>,
  web::get<"/log.js", log_panel>,
  web::get<"/waterfall.js", waterfall_panel>,
  web::get<"/zones.js", zones_panel>,
  web::get<"/cert", web::tls_identity_page>,
  web::get<"/fail", fail>,
  web::get<"/fail/plain", fail_plain>
>;

int vtr::platform::app_main() noexcept {
  return web::run<api>(
    store{},
    web::tls_identity{},
    web::https{},
    web::h2{},
    web::h3{},
    web::ntp("pool.ntp.org", {.local = "time.home.arpa"}),
    web::stability{},
    web::metrics{},
    web::mdns("vtr"),
    web::ipv6{},
    web::link_local{},
    web::error_page{},
    web::event_log_levels{}.with(vtr::log::cat::ntp, vtr::log::level::debug),
    web::live_log{.records = 128},
    web::zoned_display{hello_web::display_look}
  );
}
```

Its build is one line:

```cmake
vtr_app(NAME hello_web SOURCES hello.cpp colors.cpp DEPS tls tls-stream crypto x509 random telemetry http2 http3 mdns dhcp6 web-json stability canvas theme TRACES EVENT_LOG DISPLAY LINK_LOCAL)
```

## Reading it top to bottom

**Handlers are plain functions.** A handler's parameters say what it needs, and the
router supplies them: application state by type (`store&`), typed values from the path
(`std::uint32_t id`), and services the host provides (`web::wall_clock&`, the request's
`web::arena&`). Nothing is looked up by string at run time, and nothing is registered:
if a handler asks for something the application does not provide, it does not compile.

**`item`** is a type the API sends and receives as JSON. Its `json` member names each
field's JSON member and points at it; C++ has no reflection yet, so this one line is the
mapping, checked when it compiles (a duplicate or non-ASCII name, or a member under two
names, is an error). `std::optional` makes `id` optional: a client posting an item leaves
it out, and the server fills it in. `json::bounded<char, 32>` is a name of at most 32
bytes held inside the item, so reading one never allocates and a longer name is refused.

**`store`** is the application's state. It is passed to `web::run` by value, lives as
long as the server, and every handler that names `store&` gets the same object. It is a
plain struct; there is no base class or interface to implement. Its eight slots are all
the memory items will ever take.

**`hello`** returns text. A `std::string_view` becomes a `200 OK` with a `text/plain`
body.

**`dashboard`** returns the page a browser gets at `/`: `web::html` over
`hello_web::dashboard`, which the build makes from
[dashboard.html](../examples/hello-web/dashboard.html), one static file; its style is
**`theme`**'s `/theme.css`, the sheet the colour theme writes (below).
**`dashboard_panel`** serves its clock and chart script at `/dashboard.js`
([dashboard.js](../examples/hello-web/dashboard.js)), keeping each asset within one
response buffer (decision 0116). `/` has two routes told apart by `web::accepts`, as
`/ntp` has: curl and the tests, which accept anything or name no type, get the greeting
first; a browser, which rates `text/html` above everything else, gets the page. Its script
reads the showcase's own JSON routes every five seconds and redraws in place: the clock
and the NTP sources from `/ntp`, and the clock's stability from `/stability` as two
log-log charts (ADEV and MDEV, and TDEV, against the averaging time). The page has no
server-side templating; the build refuses one larger than a response buffer, so each
further panel's script is a file of its own: **`metrics_panel`** answers `/metrics.js`
([metrics.js](../examples/hello-web/metrics.js)) as `web::script`, and the page loads it
for its server panel.

**`web::stability{}`** asks the NTP service to keep the clock's stability: one actual slew's
offset per nominal poll interval is a phase sample, with a 1% monotonic arrival-time
tolerance. Early burst and near-concurrent source updates are ignored; missed intervals
restart the series. No sample is repeated or interpolated, and
`libraries/time/stability/` keeps ADEV, MDEV and TDEV over eight octave averaging times
exactly in integers as the samples come. `web::stability_json` answers them; a step or a
new poll interval starts a new series. Leave the option out and none of it is linked.

**`web::metrics{}`** shows what the host counts: `web::metrics_json` answers `/metrics`
with the uptime, the HTTP server's connections and requests, the router's refusals, the
answers by HTTP version and status class (with the requests the server refused itself, per
version, and the connections refused before a version was known), the TLS handshakes, on
the native stack (the image and the twin) its IP and TCP counters, and the memory gauges:
the page heap's pages, the default pool's chunks, each of the host's buffer pools with its
buffers held and leased, and the request arenas, and on an image with the zoned display
the frames its paint task drew and how long the longest and the average took (on
kvm-x86_64, 419 frames in 21.5 s of hello_web_qemu's run, 19.5 a second, the longest 6.38
ms and the mean 1.96 ms), as one JSON document the server panel draws as a table, a row
per pool (decision 0116 amendments A1, A3 and A5). The list of pools is the option's: a
program without `web::metrics` keeps none. Both options reach their handler through
`web::host_view`, which the host binds into the router only when one of them is passed.

**`web::zoned_display{hello_web::display_look}`** draws the event log's operations on the
screen in place of its lines (decision 0244; `libraries/media/canvas`): a status bar with
the address, the time and NTP's state, and the operations in flight, the core's busy share
(the host times each idle halt of its run loop: "3% busy" while serving the traffic) and
the requests served, a waterfall of the last seconds with four lanes, HTTP, TLS, NET and
OTHER (DNS, mDNS, DHCP, NTP and the boot, each in its own colour), each operation a bar
from its start to its end that grows while it waits (a short one a rounded
mark), and zones (web, network, time) of lines that evolve: an anti-aliased ring while the
operation is live, then a check, a cross or a dash, with its start, category, label, state
and a duration that ticks. A line still live when newer ones would scroll it away stays
pinned at its zone's foot until it ends. The first screen is the boot's timeline: in the
Web zone a BOOT line for each step, at the instant it happened (the platform ready with
its memory, the NIC up, the listeners, the first address, the clock synchronized by NTP),
which the first requests then push out; `/log` carries the same lines, the console none of
them, since it printed those steps already. Each connection, HTTP/3's QUIC ones included,
is an operation from its first packet to its close and the parent of its handshake and its
requests, a fetch the parent of its DNS lookup; a request on the native stack ends when
its response's last byte went out (over TLS, the record holding it; over HTTP/3, the
packet carrying its FIN), and a tick on its lane marks when the client acknowledged that
byte. A request still streaming or reading its body says so on its line. A line that waits
on a timer or a peer says what for and how long is left: the lease's "offer, 3.2 s left",
a probe's "timer, 180 ms left", a lookup's "answer from 10.0.0.1, 1.4 s left". The time is
the deadline of the timer the library armed, counted down at each paint (decision 0244
amendment A4). Its task paints
only the rows that changed, and nothing at all while nothing moves. The colours are
`hello_web::display_look`, from [colors.hpp](../examples/hello-web/colors.hpp): one theme,
`vtr::theme`'s, built from a single brand colour and checked when it compiles (text
contrast on its surface, the lanes told apart from each other and from the status colours,
under the three common colour vision deficiencies too). The same theme writes the
dashboard's `/theme.css`, so the screen and the browser match. On the Linux host the
option changes nothing; an image without it keeps text-grid's line log, and one without
`DISPLAY` neither.

**`web::live_log{.records = 128}`** streams the event log to the page as it happens
(decision 0116 amendment A2). `web::events<"/log", web::log_stream>` is a server-sent
events route: each log record becomes one event named for its level (an error line's
`err`, amendment A4: an event named `error` would also reach the browser's `onerror`), its
data the line as the console prints it. The page's log panel
([log.js](../examples/hello-web/log.js), at `/log.js`) colours each part of a line from
the theme's properties in `/theme.css`: the time faint, the level and a warning's or
error's message in the level's colour, the category in its lane's, an operation's mark in
the colour of how it ended. The host keeps one ring of recent lines, formatted once, and
each open stream reads it at its own pace: the logger never waits for a stream, and a
stream that falls a ring's length behind is told how many lines it missed (a `dropped`
event) and goes on from the oldest line the ring still holds. Each line's event carries
its sequence number as its `id`, so a browser that reconnects sends the last one it read
(`Last-Event-ID`) and the stream resumes after it instead of repeating the ring. The
page's operations panel ([waterfall.js](../examples/hello-web/waterfall.js), at
`/waterfall.js`) reads the same events and draws what the display draws, by its rules: the
same four lanes with a bar per operation in its category's colour over the last four
seconds (whole while live, faint once ended, a live one on a sub-row no other bar holds,
three sub-rows and "+N"), and below it the Web, Network and Time zones
([zones.js](../examples/hello-web/zones.js), at `/zones.js`), a row per operation with a
ring, a check or a cross. Pointing at a row, or clicking it to keep it, marks its chain:
the operations it runs under (a request's connection) and those it started, by the parent
each line names ("in #41"), as the display marks the newest request's. The page adds a tag
of its own to each request it makes (`?you=` and seven letters and digits, which the
routes ignore), so its rows say "you", and so do the display's for the page that opened
the newest stream, even when other browsers share its address; the tag is only that mark,
and no path on the page or the display shows it. The log panel is a text log, so it leaves
out what the console leaves out (a request's "acked at", the boot's steps), which the
operations panel draws. It needs nothing more from the image than the console's lines.

<img src="../examples/hello-web/docs/dashboard.png" alt="The dashboard at / in a browser: the clock and NTP source, the clock's stability charts, the server's counters, the operations' lanes and zones with the page's own requests marked "you", and the live event log" width="760">

*The dashboard in headless Chromium, served by the booted image under QEMU on the same
live network, after the event log's traffic: the clock synchronized to its NTP sources
(the real pool servers and the home network's own), the stability charts' first averaging
time (they grow one octave at a time as NTP polls every 64 s), the server's counters after
the traffic of the event log above, the operations panel drawing the same lines as the
display does (the held `/log` stream a live bar and row, the connections live in the
Network zone, the requests just served checked, the page's own marked "you"), and the
log panel's last lines over `/log`, the page's own polling among them, coloured from the
theme. The run fails on any script error or failed
request on the page. Taken by `tools/screenshots/screenshots.py`; the build is in
[examples/hello-web/docs/README.md](../examples/hello-web/docs/README.md).*

**`find`** shows typed path captures and typed results. The `{id}` in `/items/{id}` takes
its type from `find`'s parameter, so `/items/abc` and `/items/-1` are answered `400 Bad
Request` before `find` runs. The return type, `web::result<item, web::not_found_t>`,
lists every answer the handler can give, here the item or a `404`; returning anything
else is a compile error, so the type is the handler's documentation. An `item` is
answered as `application/json` (`{"id":1,"name":"serve"}`), written straight into the
response's buffer.

**`list`** answers `GET /items` with every item, as a JSON array. The span points into
the store: nothing is copied before the array is written into the response's buffer.

**`add`** answers the same path when the method is `POST`, and takes a request body. An
`item` parameter on a `POST` route is read from the body as JSON, and `add` runs only with
a whole, valid item. A body of another media type is answered
`415 Unsupported Media Type`, and one that is not an `item`, `400 Bad Request` with an RFC
9457 problem naming the first bad member as a JSON pointer:
`{"title":"Bad Request","status":400,"detail":"value of the wrong type","pointer":"/name"}`.
A body larger than the server takes is `413 Content Too Large`. `add` answers
`201 Created` with the item and its new id, or `507 Insufficient Storage` once the store
is full.

**`now`** reads the time from the clock that `web::ntp` disciplines. Each reading says
where its time comes from, as a value a handler can branch on: on a machine with a
real-time clock, the RTC's time from boot, not yet synchronized; NTP's once the first
exchange sets the clock; and NTP's still, marked as past its holdover, if the servers go
quiet for a day. `clock.now()` is empty only with neither (no RTC and no NTP answer yet);
then the handler answers `503 Service Unavailable` with a `Retry-After` header naming the
next poll, so a client knows when to come back. Otherwise it answers the reading as JSON,
`web::reading` making a described type of it, as `item` is:
`{"time":"2026-12-15T10:20:30.123Z","quality":"synchronized","stratum":2,"offset_s":0.000123,"since_sync_s":12.5}`,
the time in RFC 3339 with its quality, and from NTP the stratum, the last adjustment's
offset and the seconds since it; an RTC's reading is the time and `"quality":"rtc"`
alone, as it has nothing synchronized to claim. Responses carry a `Date` header only once
NTP has set the clock: nothing vouches for the RTC.

**`fail` and `fail_plain`** throw on purpose, to show what a failure looks like. `fail` is
a coroutine: a handler returning `web::handler_task` may `co_await` (here `ship`, a
`vtr::task`), and it asks for the request's `web::arena&`, which holds its frame. `ship`
calls `take` for nine items from a store holding three, and `take` raises one of vtr's own
failure kinds with a code. `fail` catches it and throws its own `order_failed` in its
place with `std::throw_with_nested`, which keeps the failure inside as its cause. The page
says that first: `order_failed` was thrown while the failure, the root cause, was handled.
Then it lists the calls that led to the failure: `take`, then `ship`, awaited by `fail`,
the router and the connection, and what ran them all. `fail` is named with the line where
it waits, its `co_await ship(db);`, on Linux and in the 64-bit images, which build with
`VTR_ASYNC_FRAMES`. The application's own calls
(hello.cpp's functions) are shaded, each with its line number and that line of the source;
the platform's (the libraries, the host, the runtime) are folded, so the application's
call chain stands out among the calls that serve it. The build knows which functions
hello.cpp declares from its debug information, and writes their names, places and source
lines into the image.
`fail_plain` throws an ordinary C++ exception from a plain function, whose message
contains `<`, `&` and `"` to show they are escaped on the page. C++ exceptions work in
every build, the bootable image included: the project carries its own unwinder and C++
runtime for it. `[[gnu::noinline]]` keeps `take` as a frame of its own. The page needs
that of no function: it names one that the compiler has inlined too.

Once captured, a trace stays with its exception through later throws and rethrows.
The Linux host shares one table across threads; it grows as needed, and a trace that finds
no memory is counted as dropped. In an image the trace lies in memory beside its exception,
and goes when the exception does.

<img src="../examples/hello-web/docs/error-page-fail.png" alt="The error page for GET /fail: the order could not ship, order_failed thrown from fail at its line of hello.cpp, while handling the root cause, out of range, thrown from take; then the calls that led to each, hello.cpp's shaded with their source lines, fail waiting at its co_await ship(db) line, the platform's folded" width="374"> <img src="../examples/hello-web/docs/error-page-fail-plain.png" alt="The error page for GET /fail/plain: the exception oops, its what() with markup escaped, thrown from fail_plain at its line of hello.cpp, and the calls that led to it" width="374">

*`/fail` and `/fail/plain` in a browser, served by the booted image under QEMU: what was
thrown and from which line, for `/fail` also what it was thrown while handling, then the
calls that led there, named from the image's own table. How they were taken, and from
which build, is in
[examples/hello-web/docs/README.md](../examples/hello-web/docs/README.md).*

**`api`** is the route table, and it is a type. Each `web::get<pattern, handler>` or
`web::post<pattern, handler>` is one route. The table is turned into matching code at
compile time, the equivalent of a hand-written `switch` over the path's characters; two
routes that overlap are a compile error. HEAD requests, `405 Method Not Allowed` with an
`Allow` header, and `OPTIONS` are answered from the same table.
`web::time_status_page` is a handler the library provides: it shows the NTP service's
state the way chrony's `tracking` and `sources` do. `web::time_status_json` is the same
state as JSON (seconds, ppm and poll exponents, each unit in its member's name). The two
`/ntp` routes differ only by `web::accepts`, so the router negotiates between them: a
client that asks for `application/json` gets the JSON, and a browser or `curl`, which
prefer neither, get the text, declared first. Both carry `Vary: Accept`, so a cache keeps
them apart. `web::tls_identity_page` is another:
it shows the server certificate's SHA-256 fingerprint and its key's pin.

**`app_main`** is the program's entry point on every host, and `web::run` starts the
server. Its first arguments are the state: `store`, and `web::tls_identity`, through which
`/cert` reads the certificate the host made. Each further argument turns on one service.

- `web::https{}`: serves the same route table on port 443 over TLS 1.3, written from
  scratch in this project like everything under it: the handshake, the record layer, the
  ciphers, and the X.509 code. Given no certificate, the host issues itself one at boot: a
  P-256 key from the machine's entropy, and a certificate naming `vtr.local` and each
  address the host holds, issued again when an address changes, or when another host
  already answers for `vtr.local` and this one takes `vtr-2.local`. Its SHA-256
  fingerprint and key pin are printed on the console, so a client can pin it
  (`curl --pinnedpubkey`), and `/cert` serves both.
- `web::h2{}`: HTTP/2 beside HTTP/1.1 on port 443. The client picks one in the TLS
  handshake (ALPN, `h2` or `http/1.1`); the same route table answers both, and nothing in
  a handler says which version carried its request.
- `web::h3{}`: HTTP/3 over QUIC on UDP port 443, the same route table again, the
  dashboard and the streaming log included. Ports 80 and 443 announce it with
  `Alt-Svc: h3=":443"; ma=86400` (port 80 lists HTTP/2 too), so a browser that first
  came over TCP moves to it; an image without the option links none of QUIC, QPACK or
  HTTP/3.
- `web::ntp("pool.ntp.org", {.local = "time.home.arpa"})`: finds independent pool servers
  and the home network's own time server (RFC 8375's `home.arpa`) through DNS, then
  filters, intersects, clusters and combines their measurements into an ensemble clock.
  The dashboard reports the contributing sources and their individual measurements, reach
  and packet counts. It keeps the clock set and disciplined: a large error is stepped out,
  a small one slewed, and a server that refuses service or disagrees with the others is
  replaced from the pool. In a UEFI image the clock starts from the machine's real-time
  clock.
- `web::mdns("vtr")`: answers as `vtr.local` on the local network, and advertises the
  server through DNS-SD (`_http._tcp`, and `_https._tcp` with `web::https`), so `curl
  http://vtr.local/` works without any DNS setup.
- `web::ipv6{}`: takes an IPv6 address without a server (SLAAC), DNS servers from
  DHCPv6, and listens on both IPv4 and IPv6 through one dual-stack socket per port. NTP,
  DNS and mDNS then work over either family.
- `web::link_local{}`: with no DHCP server answering for ten seconds, takes an IPv4
  address in 169.254/16 (RFC 3927) after checking with ARP that no other host holds it,
  and gives it up when a lease arrives; DHCP keeps trying meanwhile. Two machines on one
  cable, with no router, still find each other as `vtr.local`.
- `web::error_page{}`: a `500` becomes a page showing the exception, the calls that led to
  its throw and the application's source lines, as HTML or text according to the request's
  `Accept` header. It is opt-in because it shows internals to everyone who can reach the
  server.
- `web::event_log_levels{}.with(vtr::log::cat::ntp, vtr::log::level::debug)`: a
  color-coded, scrolling log of what the server does (leases, addresses, NTP steps, each
  request with its status and time), with a level per category that can change while the
  server runs (NTP's slews shown from the start). What takes time is an operation: its
  start (`>`), its steps (`~`) and its end (`<`, `x` when it failed) share a number, the
  end says how long it took, and a request's upstream fetch says `(in #N)`, so lookups,
  handshakes and requests that overlap read as overlapping. It shows on the serial console
  and, in a UEFI image, on the screen under a status line with the address, the time
  (the RTC's, marked `~`, until NTP sets the clock, then NTP's UTC; the uptime with
  neither), the request count, the clock's offset and the NTP server it came from (or the
  kiss-o'-death a server sent):
  the animation at the top of this page. When the addresses `vtr.local` answers with
  change, the log lists every one it now advertises, a line each, and the ones it lost:

  ```
  I mdns vtr.local advertises 192.168.100.79 (1 of 2)
  I mdns vtr.local advertises fd00:76:74:0:5054:ff:fe12:3456 (2 of 2, added)
  ```

Leave an argument out and its code is not in the program: each service is a separate type
chosen at compile time, not a run-time flag, and the build's footprint gates check that a
program without a service links none of it. JSON is the same: its code comes with
`<vtr/web/json.hpp>` and a handler that takes or returns a described type, and a program
without one links none of it. (The Linux process serves both families through dual-stack
listeners, the OS owning the addresses, and answers for vtr.local on the interface of its
default route, beside avahi.)

## Three builds of one file

| Build | What it is | Run it |
|---|---|---|
| `hello_web` (linux-gcc, linux-clang) | a Linux process on io_uring sockets | `tools/run.py hello-web --host linux --port 8080` |
| `hello_web.efi` (kvm-x86_64, qemu-aarch64) | a UEFI image with no OS, booted by QEMU | `tools/run.py hello-web --host uefi-x86_64 --port 8080` |
| `hello_web_sim` (hosted presets) | its simulated twin, a deterministic network in one process | `tools/check.py test hello_web_twin` |

A ctest test boots the image under QEMU on a lab network with DHCP, IPv6 router
advertisements, DHCPv6 and an NTP server. The image leases an address, takes an IPv6
address, sets its clock from NTP and serves each route over IPv4 and IPv6, on HTTP and on
HTTPS (curl pinning the certificate the image printed, over HTTP/1.1 and HTTP/2, an item
posted and read back among them) and over HTTP/3 (aioquic and curl `--http3-only` pinning
the same key, clients following `Alt-Svc` to it); the test reaches it as `vtr.local`
through mDNS and reads its screen. The twin test covers the same routes on IPv4-only,
IPv6-only and dual-stack networks, adds packet loss, reordering and NTP servers that
refuse or lie, and posts each body `add` refuses and a ninth item. A separate test program
exercises awaited fetches and throws on all three hosts, including both UEFI
architectures: upstream and DNS failures recover, and a request after a 500 uses the same
TCP connection. The other tests are listed in
[examples/hello-web/README.md](../examples/hello-web/README.md#verification).

## What is in the image

<!-- generated by tools/readme_image.py: do not edit by hand -->
`hello_web.efi` for x86-64 is **1,928,704 bytes**, 1,522,001 bytes of them code. Its
zero-initialized storage (`.bss`), which takes no space in the file, is 0.6 MB. Each
byte of the file is in one row, and the rows stand in groups with their sums:

| Part | Contents | Size |
|---|---|---|
| **Network** | | **317.0 KB** |
| Network driver | virtio-net | 16.1 KB |
| Ethernet and IP | ARP, IPv4, IPv6 with its address configuration, ICMP, multicast groups, UDP | 98.6 KB |
| TCP | its connections, listeners, timers and SYN cookies | 60.1 KB |
| QUIC | the transport under HTTP/3, over UDP | 142.2 KB |
| **Security** | | **203.1 KB** |
| TLS | TLS 1.3 server: the handshake and record layer, the stream over TCP | 119.7 KB |
| X.509 | certificate parsing, and the writer of the certificate issued at boot | 20.4 KB |
| Cryptography | TLS 1.3's AEAD ciphers, key exchange and signatures, SHA-2, HMAC, the DRBG | 62.9 KB |
| **HTTP** | | **328.2 KB** |
| HTTP/1.1 | its parser, and its server compiled twice: over TCP and over TLS | 136.6 KB |
| HTTP/2 | its server, HPACK | 98.5 KB |
| HTTP/3 | its server, QPACK | 73.1 KB |
| Shared by all three | requests, responses and their fields, URIs, the Huffman code of HPACK and QPACK | 20.0 KB |
| **Addresses, names and time** | | **177.6 KB** |
| DHCP | clients for IPv4 and IPv6, and the link-local address taken without a server | 58.5 KB |
| DNS | the resolver | 21.5 KB |
| mDNS | the `vtr.local` responder, over IPv4 and IPv6 | 50.8 KB |
| NTP and the clock | the pool, the clock discipline and its filter, the wall clock, the statistics of its stability | 46.8 KB |
| **Application** | | **341.7 KB** |
| Web framework | routing, parameter binding, error pages, the host's services | 184.9 KB |
| JSON | the reader and writer, typed binding, problem details | 30.2 KB |
| Event log | the log, its sinks, and how a line is written | 69.2 KB |
| Screen | drawing the log's rows and lanes, the text grid; the font is in the read-only data | 57.4 KB |
| **C++ and the machine** | | **392.2 KB** |
| Boot and platform | UEFI entry, x86-64 CPU and interrupts, ACPI, PCI, the RTC | 31.3 KB |
| Runtime | cooperative executor, tasks, allocators and pools, buffers, entropy, timers, number formatting | 50.6 KB |
| Exceptions | the in-tree unwinder and C++ runtime, stack-trace capture | 43.2 KB |
| Unwind tables | what exceptions and stack traces unwind by (`.eh_frame`, `.gcc_except_table`) | 199.8 KB |
| Function names | for stack traces, appended by elf2efi.py (`.vtrn`) | 67.3 KB |
| **The rest of the file** | | **169.1 KB** |
| Read-only data | constants, strings, tables, the font | 85.1 KB |
| Data | initialized variables | 23.2 KB |
| Relocations | the ELF's and the PE's (`.rela.dyn`, `.reloc`) | 28.7 KB |
| Other code | alignment between functions, and the little that no row above takes, such as hello.cpp's own functions | 29.4 KB |
| Headers and alignment | the PE headers, each section's padding to its file alignment, the ELF's dynamic-link remnants | 2.6 KB |
| **Total** | | **1,928.7 KB** |

The same greeting and items with no option, `hello_minimal.efi` (tests/hello-minimal),
is **381,952 bytes**.

These figures were measured on 2027-01-02 by `tools/readme_image.py`, from the symbol
table of the kvm-x86_64 build (Clang 20), with every option above selected.
<!-- end generated -->

The image has no kernel and no POSIX layer. It runs no threads; its memory comes from an
in-tree page heap that grows and gives back as the image's use does (decision 0113).
Multitasking is cooperative, written as C++ coroutines.

Part by part:

- **The protocols**, the table's first four groups, are about two thirds of the code. HTTP/3
  brings a second instance of the TLS server, over QUIC's handshake transport, which is
  most of the TLS row's growth since 2026-12-15.
- **Unwind tables**, larger than any protocol's row, are what exceptions cost. Every
  function has an entry, so an exception can unwind through it and a stack trace can walk
  it, in every build, the image included.
- **Function names** are the table the error page names its calls from, with the places
  and source lines of hello.cpp's own, 658 bytes of it; an image without `web::error_page`
  has none (`hello_minimal_footprint_no_trace`).
- **The event log and screen** carry a font and the text grid that draws it; an image
  without `web::event_log` has neither (`hello_minimal_footprint_no_log`, `_no_display`).
- **Trace records** occupy 1,120 bytes per configured core. The current x86-64 image
  reserves 17,920 bytes for its sixteen-core maximum; the single-core profile reserves
  1,120 bytes. This is static capture storage, separate from the four ordinary exception
  slots each core already has. The current image's total `.bss` is 581,669 bytes.
- **Buffers and pools** take no space in the file, and since decision 0113 no space in the
  loaded image either: every pool (the NIC's receive and transmit buffers, the
  connections' and responses' buffers, TCP's, the services') and every TLS connection's
  memory comes from the page heap as it is used and goes back with one spare, so an idle
  image holds what it uses, not its peak. `hello_web.efi`'s `.bss` went from 3,768,357
  to 548,901 bytes on x86-64 (`hello_minimal.efi`'s from 2,699,329 to 516,161; both
  measured on 2026-12-17, [examples/hello-web/README.md](../examples/hello-web/README.md)
  has the AArch64 figures); what it still holds is the boot CPU's stacks, its page
  tables, the exception slots and the driver objects. Idle after the tests' requests, the
  page heap's gauge reads 2,048 KiB taken from the firmware, 1,192 KiB of it held, the
  NIC's 260 posted receive buffers the most of it (520 KiB); the NTP service's 128-byte
  pool holds one 4 KiB page, DHCPv6's and mDNS's 8 KiB each (the README's table, from a
  test build of the image that reports them).
- **Connections** are a run-time limit, not a table sized at compile time: hello.cpp
  passes none, so an image serves its default of 32 at once and the Linux process as many
  as it may have descriptors for; an image that wants more passes
  `web::connection_limit{N}` in its `web::run` call (the UEFI image reads no start-up
  options, so the call is its configuration). The TCP connection table grows in chunks as
  connections come, and at boot the image prints the limit, the request head's limit and
  what they imply at worst (each connection's buffers and head, and the body `POST /items`
  may pull) beside the RAM it found, flagging a configuration that could ask for more: it
  is reported, not refused, since past what memory holds a connection is turned away like
  any other back-pressure (a SYN dropped, a 503).

## Prepared responses

Most of an HTTP response's head is the same every time: the status line and the
Content-Type. The router knows at compile time every status the table can answer with a
text body or none (each handler's result type, each refusal it makes), and builds each
head then (`http::prepared_head`, decision 0028): the HTTP/1.1 bytes, and the HTTP/2 HPACK
image of the same fields. At run time the server copies the prepared bytes and adds only
what varies: `Server`, `Date`, `Content-Length`.

hello.cpp's table answers eleven such statuses (200, 400, 404, 405, 406, 413, 415, 500,
501, 503, 507). Their prepared heads are 1,544 bytes of read-only data in the image: 856
for HTTP/1.1, 336 for HTTP/2's images and a 352-byte table pairing them (kvm-x86_64,
Clang 20, the image measured above). A JSON answer (`find`'s item) has its body type's own
Content-Type and gets the head built at run time.

What it saves: a minimal keep-alive GET's round trip through the HTTP server in memory
takes 474.9 ns with the head built at run time and 445.5 ns with it prepared, 6.2% less
per request (`http_bench`, Clang 20, Intel Core i7-4810MQ, under the measurement lock at
a load average of 0.97 to 1.34, 2026-12-15;
[libraries/net/http/README.md](../libraries/net/http/README.md#benchmarks)). A later run
of the same two cases at a load of 0.93 to 1.00 gave 475.5 and 445.9 ns.

## Where a request's memory comes from

A request's memory comes from three places:

- **The request's arena** (`alloc::arena`, decision 0114), which takes pages as the
  request needs them from the heap, 4 KiB pages by default (the page size is a host
  option: `--arena-page BYTES` on Linux), and gives them back whole when the response has
  gone; the host keeps one page as a spare for the next request, so a request after a
  request takes its page without the heap. An allocation larger than a page is a run of
  its own size from the heap. The head's bytes and its fields, a body the router reads for
  `add`, the text `now` formats and a coroutine handler's frame all go there. Nothing in
  it is freed one object at a time, so nothing fragments, and a handler cannot leak: the
  pages go back when the request ends, whatever the handler did. There is no ceiling on an
  arena; the server's limits (head size, body size) bound what a request can take.
- **Coroutine frames** for the connection's own work and the router's, from the default
  pool's size classes; where the compiler can, it places a callee's frame inside its
  caller's (`fail`'s await of `ship` takes no frame of its own).
- **The application's state**, `store`, made once by `web::run` and never reallocated.

Counted by `hello_web_memory` (`examples/hello-web/sim/memory_test.cpp`): hello.cpp's
route table served as the hosts serve it, over simulated streams, linux-clang (Clang 20,
`-O2`), rechecked 2026-12-28. Per request:

| Request | Arena pages | Heap runs | The router's frame | The connection's frames | Arena used (bytes) |
|---|---|---|---|---|---|
| `GET /` | 1 | 0 | 1 | 1 | 64 |
| `GET /items/1` | 1 | 0 | 1 | 1 | 72 |
| `POST /items` | 1 | 0 | 1 | 5 (its body is read) | 199 |
| `GET /now` (503: no time yet) | 1 | 0 | 1 | 1 | 64 |
| `GET /ntp` | 1 | 1 | 1 | 1 | 4,160 |
| `GET /cert` | 1 | 0 | 1 | 1 | 85 |
| `GET /fail/plain` | 1 | 0 | 1 | 1 | 72 |
| `GET /fail` (a coroutine) | 1 | 0 | 1 | 1 | 248 |

Every page and allocation is given back when the connection ends, and nothing else is
taken: the greeting is a constant, and `find`'s JSON goes straight into the response's
buffer. `/ntp`'s page text is larger than a page, so it is a run of its own from the heap
beside the request's page. `/fail`'s frame is in its arena, the 176 bytes it uses beyond
`/fail/plain`'s, in the same page: the request takes from the pool what `/fail/plain`
takes. The router's frame is its body-pulling coroutine (`router::pull_body`), which every
request of a table with a body route goes through. The connection's frame for a request
without a body is its peer watch; a POST's body is read through two body-stream reads
with the watch restarted after each and once more for the next pipelined request that
the measure's connection carries (five per request, four for a connection's last
request). GCC 14 at `-Og` (linux-gcc) elides fewer frames: four of the connection's per
request, eleven for the POST, and `ship`'s frame from the pool.
