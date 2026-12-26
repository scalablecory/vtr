# 0261: Each layer knows its user, and a finished one stands on top

- Status: proposed
- Date: 2026-12-26
- Phase: 12m (the shared item "a finished layer over the protocols")
- Governs: `libraries/net/`, `libraries/security/tls-stream/`,
  `platforms/web-host/`, `plan/phase-12l-usage.md`

## Context

The owner (2026-12-26): "i think the DNS API we have is really nice. while looking at
usage examples, find opportunities for us to add a compositional layer that takes
fine-grained protocol work and exposes it with a refined mondern easy to consume API. the
underlying layers also need to look beautiful, but they may then have a different target
consumer. it's important for each library to understand its user." Everything else in this
record is Claude's reading. No code was written for it: the target programs are designs
that no compiler has seen.

### What makes `dns` nice

- **Three layers, each whole.** `<vtr/dns/message.hpp>` makes and reads messages and does
  no I/O. `dns::resolver` is for who brings the sockets, the servers and the memory.
  `dns::system_resolver` and `net::resolver` bring all three themselves.
- **The finished form is made in one line**, from what the program has already:
  `dns::system_resolver resolver(ring, loop, chance)`. Linux and Windows have it under the
  same header path. An image has
  `net::resolver names(machine, loop, {.seed = secret}, address)`.
- **All of them are called alike**: `co_await names.resolve("www.example.com", family)`.
  So `dns::connector` takes any of them, and one part is replaced without the others.
- **It does what a person means**, not only what the RFC says: the hosts file, the search
  list, a text that is an address already, a file that changes while the program runs.
- **The answer carries its reason.** A name that does not exist is a value with a
  `describe`, not an exception and not a number to look up.
- **The guide sends most readers to the finished form first**, compares it with
  `getaddrinfo` fairly, and gives the cost of a lookup in frames, bytes and buffers, from
  a tested example.

What is not nice there yet: the first program of the `dns` guide is for the reader whom
its second paragraph sends elsewhere (it reads the name server's address by hand). In
`hal/linux/dns-linux/examples/knock.cpp`, `main` makes a ring, checks it, and makes a
clock, an executor and an entropy source before the resolver, and `connect` needs a stream
source that says `uring::legacy` and its type twice. A time limit on `connect` takes two
more objects.

### What programs join by hand

Lines of code before the first line that does what the program is for, without comments,
includes and blank lines:

| A program that | does today | lines before |
|---|---|---|
| fetches a page | `libraries/net/http/examples/http_fetch.cpp`: an address and a port, no name, no TLS | 39 |
| the same over TLS | adds what `libraries/security/tls-stream/examples/tls_first.cpp` has: a clock, 70,415 bytes of buffers, an entropy source, a PEM file | 65 more |
| serves a JSON API | `libraries/net/web-json/examples/web_json_first.cpp` | 31 of 36 |
| gets an address on a virtual machine without an OS | `hal/virtio/examples/virtio_network.cpp`, `virtio_image.cpp` beside it, and the image's `main` | 82 |
| asks for the time | `libraries/net/ntp/examples/ntp_first.cpp`: an address, no name | 63 |

Nearly all of it is the same everywhere: a ring, a clock, an executor, entropy, buffers.

## Decision

### The pattern

- **1. Three layers.** *Protocol*: bytes, time and events in and out; no I/O, no executor,
  and it names no socket. *Joined*: the protocol over the I/O concepts, with sockets,
  servers, memory and limits from the caller. *Finished*: what a person asks for in the
  words of their task, made from a network or a device in one line. A library has the
  layers that somebody needs, not always three (item 11).
- **2. A library says whom it is for.** The first paragraphs of its guide say: "This is
  for a program that ...", and, when it is not the finished form, "You probably want
  NAME", with a link, as `mdns` and `dhcp` do. One guide, one user. A library with two
  layers in it (as `dns`) starts with the finished one, and its first program is that
  user's.
- **3. Made in one line, from one thing.** A finished network object takes a *network*
  (item 4) and options that all have defaults, except secrets on a machine that has no
  entropy source. It takes no buffer, clock, pool, arena or stats object.
- **4. A network is one object** and the same calls everywhere: `net::system_network` on
  Linux and Windows, `net::machine` on a computer without an operating system, the
  simulated office in a test. A program is written once, over the concept `net::network`,
  and `net::run` starts it. Opportunity A has the details.
- **5. Called like its siblings.** Two finished forms that do the same thing have the same
  calls, so what stands above takes either. A new one copies the calls of its sibling
  before it invents any.
- **6. The way down is one argument, not a rewrite.** Each part that a finished form makes
  for itself can be given to it instead (`web::client web(net, names)` with your resolver,
  `{.authorities = mine}`). Who needs more takes the joined layer, which is public, and
  which the finished one uses through its public headers only: if it needs `detail/`, the
  layer below lacks something.
- **7. Errors** (decision 0096). What the caller's next line decides on is a value: a
  status, "no such name" from a lookup, a stop. What makes the result impossible is
  thrown, as one of the kinds in `<vtr/core/failure.hpp>`, with a `what()` that a person
  can act on. One `catch (const vtr::failure&)` is enough for a program. A call to which
  no token was given has no "canceled" to check.
- **8. A time limit is an option of the call** (`{.within = 5_s}`), with a default that
  ends. It covers all that the call does, the lookup and the handshake too.
- **9. What it costs stands in its guide**, from a tested example as
  `libraries/net/dns/examples/` has: the object's size, the frames of one call and how
  many, buffers held while waiting, and what is allocated from where. Memory comes from
  `alloc::pages` and the default frame pool, never from a fixed table, and an idle object
  holds no buffer. Exhaustion fails at once (decision 0124).
- **10. Names, directories, dependencies.** The finished form over one protocol lives in
  that protocol's component, or in the system's (`dns-linux`), if the dependency lists
  allow it. A join of several protocols is a component of its own above them, in the same
  area: nothing below learns of it. So `http` still knows no TCP or TLS. The namespace is
  the subject's (`vtr::web`, `vtr::tls`), not the component's. What names an OS is in
  `hal/`, under one header path for each system, chosen in CMake as `x509-system` is
  (decision 0242). `platforms/` holds only what is about a board; a join found there moves
  down.
- **11. No layer without a user.** A finished form is built when two programs would lose
  their set-up to it. It adds nothing to a program that does not name it: it is a header
  or a component that nobody else includes, and its options are types, so that HTTP/2 is
  not linked by who does not say it.

### The order

By what a person who tries vtr gains. A is first because it takes most of the set-up out
of every program with a socket, and because the others stand on it. Building goes A, D, B,
C, since B needs D's connection.

| | Opportunity | User | On the lead's list |
|---|---|---|---|
| A | `net::system_network`, `net::machine`, `net::run` | everybody with a socket, with or without an OS | in part: one object for all systems is new |
| B | `web::client`: a page or an API by its URL | a program that asks a web service | yes |
| C | `web::serve`: a web server in your own program | a program that wants a page or an API of its own | yes |
| D | `tls::connect`: a secure stream from a name | who speaks a protocol of their own, or mail, or MQTT | yes |
| E | `net::testing::office` with servers in it: the test network of B, C and D | who tests any of these programs | new |
| F | `ntp::time_keeper`: the right time, by name | a device without a clock, a logger | yes |
| G | `vtr::any_drive`: a card of either format | who writes files on a card | yes |
| H | `mdns` names and services on Linux and Windows | a program that wants to be found | yes |
| I | An update that only its maker can make, written so that a power cut leaves the old one | who ships a device | new |
| J | A device's own certificate, kept | who serves HTTPS on a local network | new |
| K | USB devices by what they are | a board with a keyboard or a stick | yes |

### A. The network

**User:** everybody who has a socket, or wants one on a board.

**Today:** the finished resolver itself needs 8 lines of set-up in
`hal/linux/dns-linux/examples/host.cpp`; a board that only wants an address needs the 82
of `hal/virtio/examples/virtio_network.cpp` and what is around it.

A program that reports a fridge's temperature, for Linux, for a PC without an operating
system, and in a test. The work is written once:

```cpp
// fridge.hpp: sends the temperature every minute. A minute that fails is told, and passes.
template <net::network Network>
task<void> report(Network& net, fridge& inside) {
  web::client web(net);
  while (true) {
    try {
      const auto answer = co_await web.post("http://lab.example/fridges/3", inside.text(),
                                            {.within = 5_s});
      inside.show(answer.ok() ? "sent" : answer.reason());
    } catch (const failure& e) { // no such name, nobody answers, no cable
      inside.show(e.what());
    }
    co_await net.loop().sleep_for(1_min);
  }
}
```

```cpp
// On Linux and Windows.
int main() try {
  fridge inside("/dev/ttyUSB0");
  net::run([&](auto& net) { return report(net, inside); });
} catch (const failure& e) { // this system gives no sockets
  std::println(stderr, "{}", e.what());
  return 1;
}
```

```cpp
// On a PC with an Intel network card and nothing else on it.
int platform::app_main() noexcept {
  static platform::pc pc; // its clock, interrupts, entropy and PCI bus
  static net::machine<e1000::card<e1000::igb_chip>> net(pc, {.hostname = "fridge-3"});
  fridge inside(pc);
  net::run(net, [&](auto& net) { return report(net, inside); });
}
```

```cpp
// In a test, where an hour takes a moment.
net::testing::office office;
auto& lab = office.add_web_server("lab.example");
office.start([&](auto& net) { return report(net, inside); });
office.run_for(1_h);
assert(lab.requests("/fridges/3") == 60);
```

- **What the object is.** `net::system_network` holds a ring or a completion port, the
  executor and the system's entropy, and nothing else. It has `loop()`,
  `connect(endpoint, stop)`, `listen(endpoint)`, `bind(endpoint)` and `entropy()`, and it
  *names* the types that go with it (`resolver_type`, `stream_type`). Who needs a resolver
  makes one from it, so a server pays for none. Where there is one, it also has
  `authorities()` and a wall clock; what needs them does not compile with a network that
  has none, unless the option gives them, and says which.
- **What `net::machine` is.** The card, its frames, the stack, DHCP and IPv6
  configuration, and the watch on the cable, as `net-config` has them. `run` starts them,
  then the program, and gives the address back at the end. A `connect` before the first
  address waits for it, within the call's own limit.
- **Under it:** `hal/linux/uring/`, `hal/windows/iocp/`, `libraries/net/netstack/`,
  `libraries/net/net-config/`, and `exec::run(machine, launch)` of decision 0252 item 12,
  which `net::run` calls. **Missing:** a ring that throws when it cannot start (in 12m's
  `uring`); streams that throw, without `legacy`; `platform::pc` (the image's `main` makes
  its six parts by hand); the concept and its contract test, which runs one suite over all
  three.
- **Where:** hal/linux/net-linux and hal/windows/net-windows, both with
  `<vtr/net/system_network.hpp>`, chosen as net-system; `net::machine` in `net-config`.
- **Memory:** the object lies where the program puts it. A ring's memory is the kernel's
  and mapped once; the stack's tables come from pages as connections come. One frame for
  `run`, the program's own, and on a machine those of DHCP, the receive loop and the cable
  watch, as today.
- **Size:** four items. Linux with the concept and its suite; Windows; `net::machine`;
  `platform::pc`. **Files:** `uring`, `netstack` and the platforms are the Linux lead's;
  `net-config` and `iocp` the PC's.
- **Not twice:** 12i's A1 has a *host type* with sockets, listeners, entropy and DNS
  servers. This object is that part of it, and A1 adds the ready line, start and stop.
  12m's `netstack` item asks for `net::machine<card_type>`: this is it.

### B. A page or an API by its URL

**User:** a program that asks a web service, or loads a file.

**Today:** 39 lines before the first request, for an address and without TLS (above). A
name, HTTPS, redirects and a second request on the same connection are each the reader's
work. `web::fetcher` (`libraries/net/web/include/vtr/web/fetch.hpp`) joins the name and
the request for a handler: GET over plain HTTP, bodies to 4 KiB.

```cpp
// Says when the next trains leave: trains STATION
struct train {
  std::string to;
  int minutes = 0;
  static constexpr auto json = json::members();
};

task<void> show_trains(net::system_network& net, std::string_view station) {
  web::client web(net);
  const auto page = uri::with_query("https://trains.example/next", {{"from", station}});
  auto answer = co_await web.get(page, {.within = 10_s});
  if (!answer.ok()) {
    std::println("no trains: {}", answer.reason()); // 404 Not Found
    co_return;
  }
  const auto text = co_await answer.text();
  if (const auto trains = json::read<std::vector<train>>(text))
    for (const train& next : *trains)
      std::println("{:>3} min  {}", next.minutes, next.to);
  else
    std::println("{}", json::explain(text, trains.error()));
}

int main(int argc, char** argv) try {
  if (argc != 2)
    return std::puts("usage: trains STATION"), 1;
  net::run([&](auto& net) { return show_trains(net, argv[1]); });
} catch (const failure& e) { // no such name, nobody answers, a certificate for another name
  std::println(stderr, "{}", e.what());
  return 1;
}
```

A file larger than memory, in pieces, and a part replaced:

```cpp
auto film = co_await web.get("https://films.example/night.mkv");
while (const auto piece = co_await film.read()) // borrowed until the next read
  co_await file.write(*piece);

dns::resolver office_names(...);                       // your own servers
web::client web(net, office_names, {.authorities = our_company});
```

**Without an operating system** the function is the same, over `auto& net`. An image has
no list of authorities, so
`web::client web(net, {.authorities = trains_authority, .clock = time})` is what compiles
there, with `time` from F. Without it only `http://` URLs do, and HTTPS code is not
linked.

- **What it does without being told:** both address families at once (RFC 8305), the
  certificate's chain, name and dates, the connection kept for the next request to the
  same origin, up to ten redirects. A redirect never goes from `https` to `http`, and
  `Authorization` and cookies do not go to another origin.
- **What an answer is:** `status()`, `ok()` for 200 to 299, `reason()`, `field(name)`,
  `text(limit)` (1 MiB unless told; more is thrown, not cut), `read()`. A `text()` on an
  answer that is about to go does not compile, since the view would outlive it. An answer
  that is not read to its end closes its connection.
- **Under it:** `<vtr/http/client.hpp>`, `<vtr/dns/connect.hpp>`,
  `<vtr/tls_stream/stream.hpp>`, `x509::system_anchors()` in
  `<vtr/x509/system_anchors.hpp>`, `uri`. **Missing:** A and D; the pool of open
  connections; redirects (their rules can be `uri`'s, with no I/O, and be fuzzed); later
  HTTP/2 when both sides offer it, which asks `http2` for bodies in pieces (12m has that).
- **Where:** libraries/net/web-client, `<vtr/web_client/client.hpp>`, namespace
  `vtr::web`.
- **Memory:** the client holds a resolver (3,120 bytes, or a little over 5 KB with the
  system's files) and, from the first `https` on, the authorities: the system's whole list
  on Linux and Windows, the ones that the program names on a board. A kept connection
  holds its TLS buffers, 70,415 bytes as `tls-stream` is today; that must fall to the
  state alone while it is idle, and is `tls-stream`'s part of the work. Frames: a `get`
  waits in one of its own above `connect`'s (5,184 to 5,632 bytes) and then the
  handshake's; after the head has come, an answer holds none. No numbers of its own before
  it is built.
- **Size:** three items: plain and secure requests with limits; kept connections and
  redirects; HTTP/2. **Files:** new ones; `http`, `tls-stream` and `web` are the Linux
  lead's, `dns` and `uri` the PC's.
- **Not twice:** this is `web::client` of 12i's B2, which replaces the fetcher, and
  `http::fetch(url)` of 12m's `http` item, which `http` cannot have (it may know no TCP or
  TLS). B2 keeps the binding to a handler.

### C. A web server in your own program

**User:** a program that wants a page or an API of its own, beside what else it does.

**Today:** `libraries/net/web-json/examples/web_json_first.cpp`: 31 of its 36 lines make a
ring, a port, a listener, a clock, an executor, two pools, a config, a counter and a stop.
`web::run<api>(state)` is one line and has HTTPS, HTTP/2 and HTTP/3, but only for programs
in this tree, and it is the whole program.

```cpp
// The lamp on the porch: GET /porch, PUT /porch/on, PUT /porch/off
struct house {
  bool porch = false;
};

std::string_view porch(const house& home) { return home.porch ? "on\n" : "off\n"; }

web::no_content_t turn_on(house& home) {
  home.porch = true;
  return web::no_content();
}
web::no_content_t turn_off(house& home) {
  home.porch = false;
  return web::no_content();
}

struct lamp_api : web::routes<web::get<"/porch", porch>, web::put<"/porch/on", turn_on>,
                              web::put<"/porch/off", turn_off>> {};

int main() try {
  house home;
  net::run([&](auto& net) { return web::serve<lamp_api>(net, home); });
} catch (const failure& e) { // the port is taken
  std::println(stderr, "{}", e.what());
  return 1;
}
```

It prints `serving on http://127.0.0.1:8080/` and ends with Ctrl-C, after the requests
that run have had their answer. The next wishes are each a word:

```cpp
web::serve<lamp_api>(net, home, web::port{80}, web::from_everywhere{});
web::serve<lamp_api>(net, home, web::https{}, web::h2{}, web::h3{}); // its own certificate
web::serve<lamp_api>(net, home, web::https{.credentials = shop}, stop);
exec::when_all(web::serve<lamp_api>(net, home), watch_the_door(net, home));
```

**Without an operating system** the same call stands in `net::run(net, ...)`, with
`net::machine`. There it listens for everybody, since nobody else is on the machine.

- **The options are those of `web::run`**, the same types: what is not named is not
  linked. `web::run` stays the short form for a whole program on a board of this tree.
- **It listens on this machine only** until told otherwise, on port 8080, and says at
  which address. A taken port is thrown.
- **Under it:** `<vtr/web/router.hpp>`, `<vtr/http/server.hpp>`, `<vtr/http2/server.hpp>`,
  `<vtr/http3/server.hpp>`, and in `platforms/web-host/` the HTTPS, HTTP/2 and HTTP/3
  parts, the certificate made at start, `Alt-Svc`. **Missing:** those parts outside the
  platform, over A's network; a default for every pool, limit and counter.
- **Where:** libraries/net/web-server, `<vtr/web_server/serve.hpp>`, namespace `vtr::web`.
- **Memory:** a buffer for a request and one for its answer while it runs, from pages; an
  idle connection holds what `http`'s server holds today. One frame for `serve` and one
  tree for each connection. Numbers with the first version.
- **Size:** two items: `serve` with HTTP/1.1 and the port (new files only); then the
  secure parts out of web-host, which is 12i's A1 and waits for M5 as it does. **Files:**
  the Linux lead's.
- **Not twice:** 12m's `web` item asks for `web::serve<site>(state, at)` and `web-json`'s
  for `web::run` outside the tree. Both are this. `http::serve(listener, handler)` of the
  `http` item stays: it is the joined layer, for a handler that is no table of routes.
