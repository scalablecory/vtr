# 0261: Each layer knows its user, and a finished one stands on top

- Status: proposed
- Date: 2026-12-26
- Phase: 12m (the shared item "a finished layer over the protocols")
- Governs: `cmake/vtr.cmake`, `examples/fridge/`, `hal/linux/desk-board/`,
  `hal/linux/net-linux/`, `hal/windows/net-windows/`, `libraries/io/executor/`,
  `libraries/net/`, `libraries/security/tls-connect/`, `libraries/security/tls-stream/`,
  `plan/phase-12l-usage.md`, `platforms/web-host/`

## Context

The owner (2026-12-26): "i think the DNS API we have is really nice. while looking at
usage examples, find opportunities for us to add a compositional layer that takes
fine-grained protocol work and exposes it with a refined mondern easy to consume API. the
underlying layers also need to look beautiful, but they may then have a different target
consumer. it's important for each library to understand its user."

They were then shown short forms of three of the designs below (2026-12-26):
`net::run([&](auto& net) {...})`; `web::client` with `get(..., {.within = 10_s})`;
`web::serve<lamp_api>(net, home, web::https{}, ...)`; the way down by one argument; and,
in words, that the client throws when there is no answer at all, while a 404 is a value
that `ok()` checks. Asked "Does this look like what you had in mind?", they said: "this
looks great." Claude's reading: that covers the look and the direction of A, B and C and
the throwing. They have not seen the rest.

Everything else in this record is Claude's reading. No code was written for it: the target
programs are designs that no compiler has seen.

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
  Linux and Windows, `net::machine` on a computer without an operating system,
  `net::testing::made_up_network` in a test. A program is written once, over the concept
  `net::network`, and `net::run` starts it. Opportunity A has the details.
- **5. Called like its siblings.** Two finished forms that do the same thing have the same
  calls, so what stands above takes either. A new one copies the calls of its sibling
  before it invents any.
- **6. The way down is one argument, not a rewrite.** Each part that a finished form makes
  for itself can be given to it instead (`web::client web(net, names)` with your resolver,
  `{.authorities = mine}`). Who needs more takes the joined layer, which is public, and
  which the finished one uses through its public headers only: if it needs `detail/`, the
  layer below lacks something.
- **7. Errors** (decision 0096). What the caller's next line decides on is a value: a
  status, "no such name" from a lookup. What makes the result impossible is thrown, as one
  of the kinds in `<vtr/core/failure.hpp>`, and one `catch (const vtr::failure&)` is
  enough for a program. `what()` says which step failed and why, from the component's own
  list: "nobody answers", "its certificate has expired". It cannot say who: an exception
  is at most 24 bytes beside its base and holds no text (decision 0257 item 18). The
  program knows whom it asked and prints that beside it. After a redirect it does not, so
  the object that asked says at whom it was (`web.host()`). Being stopped is a value: a
  call that is given a token returns a `std::optional`, empty when it was stopped, and one
  without a token has nothing of the kind to check.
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
- **11. A finished form knows something.** `system_resolver` knows the hosts file, the
  search list and which server is dead. One that knows no more than its parts is a
  constructor, and goes into the part. And two programs must lose their set-up to it. It
  adds nothing to a program that does not name it: it is a header or a component that
  nobody else includes, and its options are types, so that HTTP/2 is not linked by who
  does not say it.

### The order

By what a person who tries vtr gains. A is first because it takes most of the set-up out
of every program with a socket, and because the others stand on it.

| | Opportunity | User |
|---|---|---|
| A | `net::system_network`, `net::machine`, `net::run` | everybody with a socket, with or without an OS |
| B | `web::client`: a page or an API by its URL | a program that asks a web service |
| C | `web::serve`: a web server in your own program | a program that wants a page or an API of its own |
| D | `tls::connect`: a secure stream from a name | who speaks a protocol of their own, or mail, or MQTT |
| E | `net::testing::made_up_network` with servers in it | who tests any of these programs |
| F | `ntp::time_keeper`: the right time, by name | a device without a clock, a logger |
| G | names and neighbors (`mdns`) on Linux and Windows | a program that wants to be found |

It is built in slices, each with something to run at its end:

| Slice | What | At its end a visitor runs | Files |
|---|---|---|---|
| 1 | on Linux: the network, its concept, and `web::client` for `http` and `https`, with as much of D as that needs | `trains`, and `fetch https://...`, both below | new: network, net-linux, tls-connect, web-client; and `uri`, which has the redirect rules. `uring`, `http` and `tls-stream` are called as they are |
| 2 | the same on Windows | the same two sources | new: net-windows; `iocp` is the PC's |
| 3 | E | `trains` against an expired certificate and a server that hangs | new: network-testing; `simulation`'s streams get a cable and a limit, `dns` a status for `.local` |
| 4 | C over plain HTTP; then `web::https{}` with a certificate of its own | the porch lamp in a browser | new: web-server |
| 5 | `net::machine`, `platform::pc` | the fridge, booted in QEMU | `net-config` the PC's; `platform::pc` the Linux lead's |
| 6 | F | the door's log; from here on, HTTPS on a board | a new component; the clock moves by 12i's A2, the Linux lead's |
| 7 | G | `coffee.local`, found from a phone | `net-config` the PC's |

The Linux lead has been asked in `plan/claims.md` whether the network object is planned
already. Slices 1 to 3 need nothing of theirs changed. The headers that lie under each
opportunity, what is missing there, and its directory stand in its item of phase 12m.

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
// On a PC with an Intel network card and nothing else on it (examples/fridge/image.cpp).
int vtr::platform::app_main() noexcept try {
  static pc_board<e1000::e1000e_chip> pc; // its clock, interrupts, entropy and PCI bus
  static net::machine net(pc, {.hostname = "fridge-3"});
  fridge inside([](std::string_view line) { pc.tell(line); });
  net::run(net, [&](auto& on) { return report(on, inside); });
  return 0;
} catch (const failure& e) { // no card
  print("%s\n", e.what());
  return 1;
}
```

```cpp
// In a test, where an hour takes a moment.
net::testing::made_up_network net;
web::testing::server lab(net, "http://lab.example");
lab.answer("/fridges/3", "");
net::run(net, [&](auto& net) { return report_for(net, inside, 1_h); });
assert(lab.requests("/fridges/3") == 60);
```

`report_for` gives `report` a token and stops it with `io::within`, as `net-linux`'s guide
does with the program that watches a thermometer. A program that nobody can stop never
ends, on a made-up network as on a real one.

- **What the object is.** `net::system_network` holds a ring or a completion port, the
  executor and the system's entropy, and nothing else. It has `loop()`,
  `connect(endpoint, stop)`, `listen(endpoint)`, `bind(endpoint)` and `entropy()`, and it
  *names* the types that go with it (`resolver_type`, `stream_type`). Who needs a resolver
  makes one from it (`resolver()`), so a server pays for none. The concept and
  `net::connect(net, names, host, port)`, a connection by name, are a component of their
  own, `network`. What is written to a stream goes at once (Nagle's algorithm is off):
  with it on, the first request over TLS waited 40 ms for an acknowledgement. Where there
  is one, the network also has `authorities()` and a wall clock. With a network that has
  none, `tls::connect` without the options that give them throws `state_conflict` and says
  which is missing.
- **What it knows:** why there are no sockets (an old kernel, or `io_uring` forbidden);
  whether this machine has IPv6, and so which sockets reach whom; that Ctrl-C ends the
  program in order (with slice 4, whose server needs it); on a machine, that the cable was
  out and the address has to be asked for again.
- **What `net::machine` is.** The card, its frames, the stack, DHCP and IPv6
  configuration, and the watch on the cable, as `net-config` has them. `run` starts them,
  then the program, and gives the address back at the end. A `connect` before the first
  address waits for it, within the call's own limit. What was decided when it was built:
  - *Its template parameter is the card alone.* What is below the network, a `board` (the
    clock, the executor, the events, entropy, the card), is erased to a few function
    pointers. With the board as the parameter each function that takes a machine would
    carry the board's name. `pc_board` in `examples/fridge/` stands where `platform::pc`
    will.
  - *A cable that is out for less than ten seconds ends nothing.* A card and a switch need
    some three to agree again. Then the DHCP server is asked whether the address holds,
    which is used until it says no. Who pulls the cable for two seconds sees a pause.
    After ten seconds everything that is open ends, and nobody waits for a cable. Ending
    all at once was the alternative: a loose plug would then cost every connection.
  - *When no server answers that question* for ten seconds the machine starts over. RFC
    2131 (3.2) lets it keep the address until the lease ends; a device that was carried
    into another network would then be unreachable for hours. All ends then, IPv6 too.
  - *With IPv6 alone the routers are asked* whether the network is the same one, at each
    return of the cable. `netstack` got one call for it, `ask_routers_again(known_for)`:
    what was told holds that long unless a router repeats it, and with zero it is
    forgotten at once. Two calls, or RFC 6059's probing of the old routers, would have
    been the alternatives; one call needs no state in the stack and leaves the forgetting
    to the lifetimes that it has. A router that tells of no prefix decides nothing: ours
    may answer 3.5 s after a question (RFC 4861 6.2.6), so the machine waits its ten
    seconds. To take the first answer for all was the alternative, and cost every
    connection where two routers are.
  - *The stack is told of each look at the cable* (`look_at_link`). An address that was
    checked with the cable out was used though somebody had it, against RFC 4862 (5.4).
    What the watch needs to remember lies with the machine (`v6::link_watch`), so that a
    program without one has no byte more. To drop the frames alone, and repeat the checks
    at the return, was the alternative: a check could end between the two.
  - *A connect that is refused lets one look pass first*, 20 ms. A task that tries again
    at once would else stand still in time with everybody else.
  - *At its end `run` says when a detached task still sleeps*, through the board's `tell`.
    A panic was the alternative; nobody can tell a task that uses the network from one
    that blinks a lamp.
  - *`run` returns within ten seconds of the program's end*, and waits for nobody who was
    not spawned on its loop. A timer of a detached task cannot be told from the machine's
    own, and one that sleeps for a day would hold the program for a day. Who wants to be
    waited for is spawned on `loop()`. To count the machine's own timers was the
    alternative: `run` would then still wait for a stranger's day.
  - *After the end everything fails at once with `not_running`*, an error of its own.
    `no_address` was the alternative, and would send people to look at their router.
  - *A limit of 0 is the usual one*, so that naming one limit changes one. A config that
    will not do is refused with the name of its field.
  - *One family is waited for while it is being asked for*, or for the first 15 s after a
    start, when one lost message says nothing. In a network that has one family alone the
    error then comes at once. In those 15 s a server that refuses over one family is
    reported late, since it may take the other. To report it at once was the alternative,
    and would fail where a second later all is well.
  - *A call's limit counts from the call.* `{.within = 5_s}` on a machine that has just
    started ends before a DHCP server's address is there, which takes some seven. To count
    from the first address would make a promise to the user of the program depend on the
    network, and the guide says it in a sentence instead.
  - *The machine reaches itself* through a neighbor that does not exist, as the stack has
    no loopback: a frame for it goes back in and not to the card.
- **Memory:** the object lies where the program puts it. A ring's memory is the kernel's
  and mapped once; the stack's tables come from pages as connections come. One frame for
  `run`, the program's own, and on a machine those of DHCP, the receive loop and the cable
  watch, as today.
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
using namespace vtr;
using namespace vtr::literals; // 10_s

struct train {
  std::string to;
  int minutes = 0;
  static constexpr auto json = json::members();
};

task<void> show_trains(auto& net, std::string_view station) {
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
  std::println(stderr, "trains.example: {}", e.what());
  return 1;
}
```

`fetch URL` is the same `main` around a body larger than memory, in pieces:

```cpp
auto film = co_await web.get(url);
while (const auto piece = co_await film.read()) // borrowed until the next read
  co_await file.write(*piece);
```

A part replaced, and a request that somebody may stop:

```cpp
dns::resolver office_names(...); // your own servers
web::client web(net, office_names, {.authorities = our_company});
if (auto answer = co_await web.get(page, {}, stop)) // empty when `stop` came first
  ...
```

**Without an operating system** the function takes `auto& net`, and `http://` URLs need
nothing more. HTTPS does: an image has no list of authorities, and no time until F has
asked for it. There it is

```cpp
ntp::time_keeper time(net, {.servers = {"ntp.example"}});
web::client web(net, {.authorities = trains_authority, .clock = time});
```

and a request waits for the first good time, within its limit. Without the two options an
`https` URL throws and says which is missing, and no TLS code is linked.

- **Why it throws where a lookup gives a value.** A lookup asks whether a name exists, and
  "no" is an answer. A request asks for content; without it the next line has nothing to
  work on.
- **What it knows:** both address families, tried at once (RFC 8305); the certificate's
  chain, name and dates, and that no date can be checked by a clock that shows a time
  before vtr existed; that a kept connection may have been closed by the server meanwhile,
  or hold what nobody asked for, and a GET may then be sent anew but a POST may not; up to
  ten redirects, never from `https` to `http`, and that `Authorization` does not go to
  another origin.
- **What bounds it.** `.within` (30 s unless told) covers everything until the head is
  there. After it, a `read()` waits for its piece at most `.silence` (30 s unless told),
  whatever else than the body comes meanwhile; the whole of a streamed body has no limit,
  for it may be a film. `text()` has both a size and the `.within` of the request again,
  for all of it.
- **What an answer is:** `status()`, `ok()` for 200 to 299, `reason()`, `field(name)`,
  `text(limit)` (1 MiB unless told; more is thrown, not cut), `read()`. A `text()` on an
  answer that is about to go does not compile, since the view would outlive it. An answer
  that is not read to its end closes its connection, unless what is left is short and of a
  known length: the next request to that server reads it.
- **What is kept:** each connection, plain or secure, until 90 seconds after its last
  request (`.keep_for`), or for as long as the server's `Keep-Alive` field says when that
  is less, ten minutes in all, and no longer than its certificate is good. What must not
  be sent twice goes over one only within a second, or within that field's time: a server
  that hangs up just then leaves nobody knowing whether it arrived, and the failure says
  so (`maybe_done`).
- **Memory:** the client is 272 bytes and holds no resolver and no authorities: both are
  made for a connection and go when it stands, so an idle client costs nothing but its
  connections, and a changed system file is seen at the next one. An answer is a pointer
  to its request, about 1,780 bytes in the pool, with 16 KiB while a head or a body comes
  and two such buffers while a request goes out. A TLS connection takes 64 KiB of pages,
  also while it is kept: that is the price of the next request without a handshake, for a
  minute and a half, and who has no memory to spare says `.keep_for = 0_s`. When memory or
  sockets run out, the kept ones go first. An answer between two reads holds no frame. The
  guide of `web-client` counts the allocations.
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
web::serve<lamp_api>(net, home, web::limits{.requests = 1000, .header_bytes = 16384});
web::serve<lamp_api>(net, home, web::https{}, web::h2{}, web::h3{}); // its own certificate
web::serve<lamp_api>(net, home, web::https{.credentials = web::kept_in("house.key")}, stop);
exec::when_all(web::serve<lamp_api>(net, home), watch_the_door(net, home));
```

**Without an operating system** the same call stands in `net::run(net, ...)`, with
`net::machine`. There it listens for everybody, since nobody else is on the machine.

- **The options are those of `web::run`**: what is not named is not linked. `web::run`
  stays the short form for a whole program on a board of this tree.
- **What it knows:** that only this machine should reach it until told otherwise (port
  8080; a taken port is thrown); how to end, the listener first and the open requests with
  their answers; that a process without a free descriptor waits instead of spinning; with
  HTTPS, which names and addresses its own certificate must have, and that it has to be
  new when they change, under the same key; that HTTP/3 has to be announced to a browser.
- **Limits** are the owner's knobs (`INTENT.md`, "Limits"): the receive buffer, the size
  of the headers, the number of connections and of concurrent requests, soft and hard. All
  are set at run time. Connections and requests have none unless told, so the default of
  32 connections in `platforms/web-host` does not come along. The header size keeps
  `http`'s 8,192 bytes, which the guide names; whether that should be "none" is a question
  to the `http` item. Waiting times (a silent client) are no limits of that kind, and have
  `http`'s defaults.
- **`kept_in`** keeps the key and the certificate in a file, or in flash through
  `kept::value`. Today `web::https{}` makes a new key at each start, so a browser that was
  told to trust a device asks again after every restart.
- **Memory:** a buffer for a request and one for its answer while it runs, from pages; an
  idle connection holds what `http`'s server holds today. One frame for `serve` and one
  tree for each connection. Numbers with the first version.
- **Only this machine** means its browser too, which has pages of others open. A Host that
  is another name is refused with 421, against names that are pointed here (DNS
  rebinding), and a change that another website's page asks for with 403. `web::called`
  allows a name. With `from_everywhere` every name is answered, since the server cannot
  know its own; the alternative, 421 there too, would refuse a phone that uses a name that
  nobody listed. A server with `web::found_as` has a name (2026-12-27): it answers to
  addresses, to names that only a network at home can have (one label, `.local`, `.lan`,
  `.home.arpa`, `.internal`) and to those in `web::called`, and refuses the others
  with 421. The alternative, its own name alone, would refuse what a router or Windows
  calls it, and protects no better: no website can have such a name. Who gets that 421 is
  often a person who typed a router's name, so its page links to the server's own name,
  and a line tells the program's user which `web::called` allows it. A change is taken
  from a page whose origin has the request's own Host, port included, or a name in
  `web::called` at any port, and refused from every other. The scheme is not compared:
  behind a server that ends TLS the page is `https` and the request is not.
- **Servers that share a key file** make it one at a time, under a lock of the system
  (`flock` on the directory, on Windows a file that nobody else can open), and serve what
  is in it then. The wait for the lock ends after 2 s: a start never waits without a
  bound, and a file system without locks stops none. The price is a certificate that is in
  no file, when two write at once there. An unnamed file (`O_TMPFILE`) would leave nothing
  after a kill, but `linkat` cannot replace a file, so it would be a second way beside the
  rename.
- **The end** has a time, 5 s (`times::last_answers`); what is open then is cut off. A
  handler that ignores its token is waited for, with a line that says so, and a second
  Ctrl-C ends the program. The alternative, to return without it, would leave it running
  over objects that are gone.
- **One port speaks one protocol.** Plain HTTP on a port for https gets a 400 that says to
  write `https://`. A redirect is the alternative; it needs the request read and parsed
  before TLS, for a page that a person opens once.
- **A kept file that is damaged or foreign** stays as it is, and `serve` throws. One that
  others can read is told, and served with; refusing it would stop a device whose disk
  has no rights.
- **A client of such a server** takes its certificate alone (`exactly` of `web::client`
  and `tls::connect`), in its dates, whatever its name and the authorities. It is named by
  its bytes or by the fingerprint that the server prints; compared is the SHA-256 of all
  bytes, which nobody can make a second certificate for.
- **In three steps.** `serve` over plain HTTP. Then HTTPS with HTTP/1.1, over
  `tls-stream` and `own_certificate`, as `examples/https` joins them: it needs nothing
  from web-host, so it waits for nobody. Then HTTP/2, HTTP/3 and the certificate that
  follows the addresses: these exist once, in web-host, and a second copy would have to be
  tested twice, so they come out of it with 12i's A1, which waits for M5.
- **Not twice:** 12m's `web` item asks for `web::serve<site>(state, at)` and `web-json`'s
  for `web::run` outside the tree. Both are this. `http::serve(listener, handler)` of the
  `http` item stays: it is the joined layer, for a handler that is no table of routes.

### D. A secure stream from a name

**User:** who speaks a protocol for which vtr has no library, to a server with a name.
**Today:** `libraries/security/tls-stream/examples/tls_first.cpp`: 65 lines before the
first byte, to an address, and three steps to end it.

```cpp
// What does the mail server say? IMAP over TLS.
task<void> greet(net::system_network& net) {
  auto mail = co_await tls::connect(net, "imap.example", 993, {.within = 10_s});
  const auto hello = co_await io::read_line(mail);
  std::println("{}", hello.value_or("it hung up"));

  co_await io::write_text(mail, "a1 LOGOUT\r\n");
  while (const auto line = co_await io::read_line(mail))
    std::println("{}", *line);
  co_await mail.finish();
}

int main() try {
  net::run(greet);
} catch (const failure& e) { // no such name, nobody answers, or it is somebody else
  std::println(stderr, "imap.example: {}", e.what());
  return 1;
}
```

Without an operating system the options are B's: `{.authorities = ours, .clock = time}`.
`io::read_line` and `io::write_text` are the `async-io` item's and do not exist yet; until
then the example (`libraries/security/tls-connect/examples/mail_hello.cpp`) takes a
`line_reader` and a lease.

- **What it knows:** whom this system trusts; that the name must be in the certificate and
  in the first message; that a connection cut without a goodbye is a cut-off answer and
  not an end; how to say goodbye and hear the other's.
- **The way down:** `tls::over(net, stream, "imap.example", options)` for a connection
  that is open already (STARTTLS, a proxy), then `tls-stream` with every buffer the
  caller's.
- **What it does not trust:** a device's own certificate, which no authority signed, also
  when the program names it. `web::kept_in` (C) needs that, as an option of its own.
- **Memory:** one block of 64 KiB from pages with all buffers in it. Frames only while a
  call waits.

### E. The test network with servers in it

**User:** who has written one of these programs and wants to see it fail at their desk.
**Today:** the examples of `dns`, `dhcp` and `ntp` bring an office each (23, 107 and 28
lines). `net::testing::office` has addresses, names and neighbors, and nobody in it
answers a web request.

```cpp
int main() {
  const auto ask = [](auto& net) { return show_trains(net, "Utrecht"); };
  net::testing::made_up_network net;
  web::testing::server trains(net, "https://trains.example");
  trains.answer("/next?from=Utrecht", R"([{"to": "Leiden", "minutes": 4}])");
  net::run(net, ask); //   4 min  Leiden

  trains.certificate_expired(); // a Sunday morning
  net::testing::expect_failure(net, ask, web::error::certificate_expired);

  trains.works_again();
  trains.hang_after(10); // ten bytes of the answer, then nothing
  net::testing::expect_failure(net, ask, web::error::timed_out);
}
```

- **What it knows:** the bad days that real servers have, and an authority that this
  network trusts and nobody else. No check is left out of the client for it.
- **It is not the office.** An earlier draft put the servers into `net::testing::office`.
  That one is for who builds on the native stack: a machine that asks for its address, on
  a cable with routers. A program over `net::run` does not see any of it, would compile
  and link the whole stack for its test, and could not connect to itself. So
  `network-testing` is a component of its own, over the simulator's streams; it passes the
  contract suite of the systems' networks. The office is a `net::network` through
  `net::testing::office_board`, on which slice 5's `net::machine` runs.
- **A program that waits for what never comes** ends the test program with a panic that
  says what each server is at. It is certain: no timer is armed and nothing is on its way,
  so nothing can wake it. It is no exception, which one test could catch, because the
  tasks that it spawned are known to nobody, and a scope, a lock or an event panics when
  it is destroyed with somebody waiting in it.
- **Servers that are no web server** play a list of steps: say, hear, wait, drip, hang up,
  reset, pull the cable.
- **Memory:** a test's only. A test of DHCP links none of it, and no TLS.
- **Not twice:** 12i's B2 tests a server's own routes; this is for a client.

### F. The right time, by name

**User:** a device without a clock, and a program whose times others compare.
**Today:** `libraries/net/ntp/examples/ntp_first.cpp`, 63 lines and an address;
`libraries/net/ntp/examples/ntp_keep.cpp` steers a clock with a class and a callback of
its own. The join exists in `platforms/web-host/`, for its hosts alone.

```cpp
// The door of a laboratory, by a logger that knows when it does not know the time.
template <net::network Network>
task<void> log_door(Network& net, door& front) {
  ntp::time_keeper time(net, {.servers = {"time.lab.example", "ntp.example"}});
  co_await exec::when_any(time.run(), watch(front, time));
}

task<void> watch(door& front, const auto& time) {
  while (co_await front.moved()) {
    const ntp::reading now = time.now(); // costs no packet
    if (now.known())
      std::println("{} +/- {}  door", now.utc(), time::text(now.error()));
    else
      std::println("{} after the start  door", time::text(now.since_start()));
  }
}

// And once, no more: how wrong is this computer's clock?
const auto told = co_await ntp::ask(net, "ntp.example");
std::println("{}", timebase::format(told.offset).c_str()); // 1.250 s behind
```

`ntp::ask` is built (`libraries/net/ntp-keeper/`), and does this:

- **One question, one answer** by default. `.exchanges` takes up to 8, two seconds apart
  (RFC 5905's burst), and the shortest round trip counts. A second question by default
  would make everybody wait two seconds for what `error` tells already.
- **Every address** of the name, up to 8, IPv6 and IPv4 in turn a second apart, until one
  answers; the next at once after a refusal, or after 2 s when the server wants to be
  asked less often, for it may be the same one; a silent one again after 2, 4 and 8 s. An
  address that the system throws for costs only its turn, and one that needs IPv6 where
  the machine has none is not asked again. The limit is `.within`, 10 s. When no question
  left this machine, `ask` says why: its system refuses (a firewall of its own; told after
  the second refusal, a second later), has no room, has no IPv6, or no route. The last is
  tried to the end, since a route comes back.
- **The answer** has the offset with its direction, `clock_is_right()`, the error (half of
  the way, and the server's own root delay and dispersion), the round trip, the server's
  stratum and address, and `at(now)`, a clock for a device that has none: a `reading` with
  `utc()` and `error()`, which `time_keeper` can give too.
- **Refused** are a server that is not set, that may be wrong by over a second by its own
  word, or that sends a kiss; and one whose clock jumps while it is asked. Each has a
  text, and all are thrown (0096): no answer has no time in it.
- **One server is believed, and nothing proves who it is.** NTS is phase 13's. The guide
  says both.
- **Memory:** frames and no buffer pool: 5.4 KiB for the first on a machine without an
  operating system and 7.0 KiB on Linux, the resolver included (Clang; GCC the same to
  1 %). A program that does not ask pays nothing: it is a library of its own.
- **`ntp::client` is not under it**: its `sample` leaves out the root delay and
  dispersion, without which no error can be given. `judge_reply` and the codec are.

The rest of the program above, `time_keeper`, is not built.

- **What it knows:** which of its servers lies; that a pool's name gives other servers
  when one goes; how the error grows while nobody answers; leap seconds.
- **It names no server by default:** the operators of `pool.ntp.org` forbid their name as
  an application's default. The guide says so.
- **Memory:** the full client with up to eight sources, and a resolver; one frame and no
  buffer between two polls.
- **Not twice:** this object is A1's "one NTP part for both native hosts", and what 12m's
  `ntp` item asks for by name and as `disciplined_clock`.

### G. A name and the neighbors, on Linux and Windows too

**User:** a program that wants to be found as `coffee.local`, or to find a printer.
**Today:** an image has it finished
(`libraries/net/net-config/examples/coffee_and_neighbors.cpp`). For Linux there is only
`web::mdns`, with the whole web host around it.

```cpp
constexpr mdns::service page{.instance = "Coffee machine", .type = "_http._tcp", .port = 80};

template <net::network Network>
task<void> be_found(Network& net) {
  net::machine_name name(net, {.hostname = "coffee"}, page);
  net::service_browser printers(name, "_ipp._tcp");
  co_await exec::when_any(name.run(), printers.run(), show(printers));
}

task<void> show(net::service_browser& printers) {
  while (const auto news = co_await printers.next())
    std::println("{}: {}, {}", describe(news->what), news->name, io::text(news->address));
}
```

- **What it knows:** that the name may be taken, and which one it got instead; that it
  must speak again when the cable or the wireless network comes back; that the system has
  a responder of its own on the same port.
- **The computer's own name is its system's to give.** Avahi 0.8 leaves the link-local
  address out of its records and judges what it hears one record at a time, so our whole
  set (RFC 6762 6.2, a MUST) is a conflict for it while it probes, and it calls the
  computer `coffee-2`. Measured on 2026-12-27 with a program that announced at once: 15
  of 15 runs when avahi started 0.60 to 0.80 s after the program had the name, 4 of 9 from
  0.45 to 0.55 s and none of 60 at other times up to 1.35 s; and 16 of 24 when the
  program started up to 0.7 s after avahi had registered its addresses, none of 18 later.
  The reason of the second is read in avahi's `incoming_probe` (our greater record wins
  the tie-break), not captured. systemd-resolved 255 is read alone, not run: it says the
  link-local address too, but loses a tie-break in the same way. What Windows' responder
  does is not known.
- **So a program with that name begins without an address.** It asks at once, after 1 and
  after 3 s who has the name, offers its services meanwhile, and takes the name when
  nobody has answered after 7 s. A name seven seconds later is the price against a renamed
  computer, and only a program that wants the computer's own name pays it; `now()` says
  why. When the system's responder comes later the program gives the name back without a
  word; when that says goodbye, the seven seconds begin again, for it may be starting
  anew. With avahi started from 0.9 s before the program to 6.6 s after it: no conflict in
  51 runs. What is left is the second in which the program takes the name: 8 of 15 runs
  from 6.8 to 7.6 s, and 3 of 3 at 8.6 s, between the two announcements that 8.3 demands;
  none of 18 at the other times up to 9.2 s.
- **Memory:** what the two objects have today.
- **Not twice:** decision 0248 made both objects, and its calls stay. A1's mDNS part over
  a host's sockets is the same work.

As built (`neighbors`), with what the sketch did not say:

- **Two users, two forms.** Who wants a list asks once, `co_await
  net::find_services(net, net::kind::printers)`, looks for two seconds, and is thrown a
  `net::look_error` when this computer could not ask at all: an empty list means that
  nobody answered. Who stays has the browser, which throws nothing of that kind and tells
  its `trouble()`. The browser is made of a network or of a `machine_name`, and has
  `next(stop)`, `next(limit)` and `each`.
- **One list.** IPv4 and IPv6, each link and each type of service are conversations of
  their own (RFC 6762 20). There is a `mdns::browse_table` for each link and family, which
  asks for all types of the kind, and one list over them (`net::detail::service_book`).
  Two announcements of one name are one service when they are of one type on one link, at
  one host's name, or at one address on one link. A printer on the cable and the wireless
  is one, and has gone when it has gone from both. Only the services of a name that
  changed are compared anew, and nothing is remembered but what the program was told.
- **Services and hosts are two tables** in `mdns::browse_table`, found by a keyed hash. A
  host is asked for once and keeps all its addresses, however many services it has. Each
  has its next time in a heap, so a message or a look costs about log2(n) steps for what
  it changes. Before, a host's data lay in each of its services and a look went over all
  of them: 16,000 services took 16 seconds of one core, and now take 23 ms. First
  questions go before repeated ones and the senders take turns, so that a stranger's many
  names do not hold back a printer's.
- **`kind::printers`** is four types, since printers differ in what they offer: IPP, IPP
  over TLS, port 9100 and LPD, in this order. The first that a printer has is given, and
  one at port 0, which only keeps a name, is none. It is the only kind that ships.
- **No bound that nobody set.** `most` is unset unless the program says a number, and
  `left_out()` then counts who found no place. It counts devices, and the list over all
  links alone decides who has a place: the tables of the links keep whatever a listed
  device says, remember of all others only that somebody found no place, and ask again
  when one is free. So nobody in the list loses anything to a newcomer, but for a sender
  that has more than half of the places when another needs one. The table's 32 places of
  decision 0248 are no more.
- **Text of strangers.** `name`, `host` and `text["..."]` have a question mark for what
  steers a display. `label()` and `text.raw()` have the bytes. HTML is escaped by who
  writes the page.
- **An address with its link.** `net::service_address` converts to the endpoint that
  `net.connect` takes. A link-local one says its link, which that endpoint cannot
  (`plan/reviews/2026-12-27-ipv6-endpoint-zone.md`).
- **The bare stack** has the same class: `net-config` brings the ears that listen through
  a `machine_name`'s port, or take the port on a `net::machine`. There a look waits for
  the machine's first address before its two seconds begin.

### Found, and left where it is

- **A card of either format** (`vtr::any_drive`) is one library's next step, not protocol
  work. The `drive` item in 12m has its program; decision 0245 its design.
- **USB devices by what they are:** `usb::keyboards`, `usb::stick` and `usb::sockets` are
  finished forms since decision 0246. What is left is in 12m's `usb` and `raspberry-pi`.
- **An update that only its maker can make**, and that a power cut cannot break. Two
  examples have the halves (`libraries/security/crypto/examples/crypto_update.cpp`,
  `libraries/storage/spi-nor/examples/spi_nor_update.cpp`). It would deserve a layer, and
  is planned: phase 12b's signed images and A/B slots, and 13e's U4. They should be one
  library.

### The layers under A to D must be beautiful for their own users

They are not yet, and a finished layer on top does not mend them. Each has its list in
12m; this is what stands most in the way of its own user, and what would change it.

| Layer | Its user | Still ugly for them | The change |
|---|---|---|---|
| `uring`, `iocp` | who writes a fast server or a backend | `ring.init()` gives a value that every program checks and words itself; the names that say `legacy` are the ones everybody uses | the constructor throws why; streams that throw, so that `legacy` goes (13j's E9) |
| `netstack` | who gives a new card its stack | an empty pool turns `append` into a panic; what a lease holds is read through a cast; `table_bytes` wants the protocols again | `try_append`, `text()`, `table_bytes(limits)` |
| `net-config` | who builds a machine | shippable today; the IPv4 address comes without an event, so it looks each second | the event in `netstack` |
| `dns` | who brings the sockets | a stream source with its type written twice; a limit of three lines; a lookup that outlives its resolver is found by a pool's assertion | `connect(host, port, 10_s)`; the resolver's own assertion |
| `http` client | who has a stream | a time-out that reads `canceled`; the caller makes the arena for the head | `timed_out`; a client that keeps the head |
| `http` server | who writes a handler | ten arguments; a handler over types that have no names | `http::serve(listener, handler)`; `http::body_reader&`, `http::response_writer&` |
| `tls-stream` | who counts the bytes of each connection | four arrays declared by hand, 70,415 bytes also when idle; an end in three steps, where forgetting one closes | `stream_buffers::storage<>` that lends its memory while a record is there; one `finish()` |
| `tls` | who has a transport of their own | a key is 32 raw bytes, not the file that everybody has | `tls::read_key_pem` |
| `web` | who writes the functions | a page's text is measured with `strlen` and written with `snprintf`; a change is found by looking ten times a second | `web::text(arena, "{}", ...)`; an event that wakes its listeners |

### The grade of phase 12l

- **12. A guide is graded for the user it names.** 12l's five points stay. "A newcomer"
  in the first one is the newcomer of that layer: for a protocol core, somebody who has
  read its RFC and brings I/O of their own.
- **13. Naming an expert excuses the length of a program, and nothing else.** An expert's
  program is shippable when
  - every line in it is a decision of theirs: which transport, how much memory, which
    limit. A line that is the same in two examples is the library's to write;
  - sizes come from a name or a function of the limits, never from a number to copy;
  - it has no cast, no `legacy`, no template argument that the compiler could find;
  - every outcome has a text, and says which rule was broken;
  - what is wrong does not compile, or panics with the name of the mistake, never with
    that of somebody's pool;
  - its loop, from bytes in to bytes out, fits on one page, and a public model tests it.
- **14. No grade changes by this record.** Of the layers in the table above only
  `net-config` is shippable, and the others stay "informed demo" until their lists are
  done. A guide also has to say in its first paragraphs where most readers should go;
  until there is such a place, a newcomer's long program stays a friction.

### Where no layer is wanted

- **Codecs and arithmetic:** `ip`, `udp`, `tcp`, `ethernet`, `qpack`, `field-coding`,
  `phy`, `timebase`, `servo`, `estimation`. Their user is a stack, a tool or a test.
- **`tls` and `quic` without I/O.** A finished QUIC client for a protocol of one's own
  waits for a program that has one.
- **`crypto`'s primitives.** A layer would hide what is signed, where such programs go
  wrong. `seal_file` is wished for in its 12m item.
- **`rio`, `ioring`, `sdio`, `partition`, `flash`, `spi-nor`, `pci`, `block`:** for who
  writes the layer above.
- **One loop object** in place of ring, clock and executor exists:
  `exec::run(ring, launch)` (decision 0252 item 12). The examples have to take it.

### Outside vtr

From their documentation, read on 2026-12-26.

| | They | Ours |
|---|---|---|
| B | [reqwest](https://docs.rs/reqwest/latest/reqwest/): `reqwest::get(url).await?.text().await?`, ten redirects, a client keeps connections | as short; also without an OS, and against bad servers in a test. At first without HTTP/2, proxies, cookies and compression |
| C | [Deno.serve](https://docs.deno.com/api/deno/~/Deno.serve): one call with a function, on 0.0.0.0:8000 | routes that the compiler checks; nobody else reaches it until told. Theirs is shorter for one function |
| D | [Go's `tls.Dial`](https://pkg.go.dev/crypto/tls): the system's authorities, one limit for connecting and the handshake; [asyncio](https://docs.python.org/3/library/asyncio-stream.html)'s `open_connection(host, 443, ssl=True)` | as short, with a limit without asking. TLS 1.3 only, no client certificates |
| A | embassy-net's [example](https://github.com/embassy-rs/embassy/blob/main/examples/rp/src/bin/ethernet_w5500_tcp_server.rs): two tasks, storage, a seed and a wait, some forty lines of `main` before it listens | three lines, and the same function on Linux. Theirs runs on many more chips |
| F | [beevik/ntp](https://pkg.go.dev/github.com/beevik/ntp): `ntp.Time(name)`; with an error it returns the uncorrected local time | a kept clock that says how good it is. For one question theirs is as short. The pool's [rule](https://www.ntppool.org/en/vendors.html) on defaults |

### The libraries that were read

*P* protocol without I/O, *J* joined to I/O, *F* finished. "Wrong user": the guide's first
program is for somebody other than its reader. "Two": it serves two at once.

| Library | Layer | Its user | Its guide |
|---|---|---|---|
| `dns` | P, J | who brings servers and sockets | wrong user: most readers want `system_resolver` |
| `dns-linux`, `dns-windows` | F | who needs an address for a name | good |
| `net-config`, `net-config-testing` | F | who builds, or tests, a machine without an OS | good |
| `dhcp`, `dhcp6`, `linklocal` | J | who has a stack that is not `netstack` | good: sends others to `net-config` |
| `mdns` | P, J | who brings the sockets | good, but has nothing for a program on Linux or Windows (G) |
| `ethernet`, `ip`, `udp`, `tcp`, `phy` | P | who writes a stack, a tunnel, a driver | good |
| `netstack` | J | who gives a card its stack | two: also who writes a board's program (A) |
| `uri` | P | who takes a link from a stranger | good |
| `field-coding`, `qpack` | P | who writes HTTP/2 or HTTP/3 | good |
| `http` | P, J | who has a stream and bodies larger than memory | two: also who only wants a server or a page (B, C) |
| `http2`, `http3` | P, J | who builds a server from its parts | wrong user: they speak to a page's author, who wants `web::h2{}` |
| `quic` | P, J | who designs a protocol on QUIC | two: the state machine's user and the driver's |
| `web`, `web-json` | P | who writes the functions behind URLs | wrong user in `main`: some thirty lines of server (C) |
| `ntp` | P, J | who steers a clock or serves time | two: also who asks once (F) |
| `tls` | P | who has a transport of their own | good |
| `tls-stream` | J | who has a stream and counts bytes | wrong user: its first program wants D |
| `x509`, `x509-crypto` | P | who checks or makes certificates | good |
| `x509-linux`, `x509-windows`, `random-linux`, `random-windows` | F | who needs the system's authorities, or a secret | good |
| `crypto` | P | who knows what has to be signed | good |
| `async-io`, `executor`, `simulation` | J | who writes a protocol once, waits for many things, tests bad luck | good |
| `uring`, `iocp` | J | who writes a fast server or a backend | two: also everybody who wants a socket (A) |
| `rio`, `ioring`, `iphelper` | J | who needs that one thing of Windows | good |
| `json` | P | who reads what others wrote | good |
| `block`, `flash`, `partition`, `spi-nor`, `sdio` | P, J | who writes the storage layer above | good |
| `sd`, `nvme`, `sdhci`, `xhci`, `dwc2` | J | who starts that device on a machine | good |
| `fat`, `exfat` | J, F | who keeps files that a PC opens | two: the volume's user and the drive's |
| `drive`, `kept` | F | who writes on whichever card comes; who keeps one value | good |
| `usb` | J, F | a board with a keyboard or a stick | two: its first program enumerates by hand |
| `raspberry-pi` | F | who starts a Pi 3 without Linux | good |
| `virtio`, `e1000`, `cadence`, `lan95xx`, `hyperv` | J | who gives a stack its card | two in `virtio`: its network example is A's work |
| `clocksim`, `robust`, `servo`, `stability` and their like | P | who builds or judges a clock | good |
| `gpsdo`, `nmea` | F | who has a GPS receiver and needs the time | good |
| `platforms/web-host` | F | an application of this tree | joins in the wrong place (C, F, G) |

### Conflicts

- **12i** comes after M5, and its hosts stay untouched until then. A is the network part
  of A1's host type, B is B2's client, C's last item is A1's HTTPS part, F is A2 and A1's
  NTP part. Proposed to the Linux lead: 12i keeps these items, and builds them as
  components under `libraries/`, which the hosts then use.
- **`web::fetcher`** gives no name, no connection and no answer in time as values, by 0096
  item 4.2. B throws them, by 4.6: a request that gave up did not do what it promised. A
  handler that answers 502 or 504 catches `connection_failure`.
- **0096 item 12** wants one signature for an operation. A call with a token returns a
  `std::optional` and the one without does not (item 7). Decision 0252 item 4 has the
  empty `optional` for a "no"; that a call which cannot be stopped does not have it is
  new, and stands in 0096 item 12 since the first slice.
- **0252, 0245, 0246, 0248** stand. `net::run` is 0252's `exec::run` with a network.
- **Phase 11e** has pooled connections across versions, with shards for each core. It
  replaces what is behind B's calls when it comes.

## Alternatives

- **Better examples, no new layer.** The set-up is the same in all of them, and a program
  would still copy it.
- **The finished forms inside the protocol libraries** (`http::fetch`). Then `http` needs
  TLS and TCP, and an image that serves one page links a client.
- **One framework for everything**, 12i's `vtr::app` alone. A tool of thirty lines that
  asks one question has no settings, services or log.
- **A network behind virtual calls**, so that nothing is a template. A call through a
  pointer for each read; refused by pay-for-use.
- **A network that nobody names** (`web::get(url)`). One line shorter, and hidden global
  state that a test cannot replace and an image does not have.
- **An exception that names the host**, in a fixed room or as a kind of its own with
  fields. A host name has up to 253 bytes. It would not fit the slot that an image has for
  an exception when no memory is left, and a ninth kind would be one more to catch.

## Consequences

The programs above lose most of their set-up, and one function runs on Linux, Windows, a
board and in a test. Five or six small components are new, none in a protocol's way. The
guides marked "wrong user" or "two" get another first program or another first paragraph.
What would make us revisit: `net::network` needing more than a dozen names, or a finished
form that has to reach into `detail/`.

## Evidence

- The guides and examples at `6d44ebfb7`, read on 2026-12-26. Lines were counted by a
  script, without blank lines, comments and `#` lines, up to the call that starts the
  program's own work.
- Bytes come from the guides of `dns`, `dns-linux` and `tls-stream`, and for slice 1 from
  `libraries/net/web-client/examples/web_client_cost.cpp`. The programs of the later
  slices were not compiled.
- Slice 1: `trains` and `fetch` run in ctest against servers of Python and OpenSSL, by
  name, with an authority that the system there trusts (`trains_runs`, `fetch_runs`).
- Slice 2: the same two programs run on Windows with the same output, against servers
  inside the program (`libraries/net/web-client/tests/web_client_small_web_windows.cpp`),
  and both networks pass one contract suite. An https site whose authority Windows has not
  loaded yet was refused there, as `https://example.com/` was on one PC on 2026-12-26; now
  Windows is asked for it (0242 item 15). Partial: one that Windows would have to fetch
  from Microsoft is still refused.
- Slice 3: E's program is `libraries/net/web-client/examples/trains_test.cpp`, and an hour
  passes in `hal/linux/net-linux/examples/thermometer_test.cpp`; both run on Linux and
  Windows. Partial: UDP to other machines is lost, a server over TLS is a web server or
  none, and `tls-connect`'s own test keeps its server.
- Slice 4: C's program is `libraries/net/web-server/examples/porch_lamp.cpp`, and the ones
  over https and beside other work are next to it; all are asked by curl in ctest. The
  same server runs on Windows' sockets and files (`web_server_system_test`). An idle
  connection takes 6.4 KiB with GCC and 12.0 KiB with Clang. Partial: https without memory
  (`plan/reviews/2026-12-26-tls-stream-out-of-memory.md`); on a machine without an
  operating system it is compiled, and tried on a network of the test's own.
- Slice 5: A's fridge is `examples/fridge/`, one `report` for Linux, an image and two
  kinds of test. The image reports by name to a server outside its guest, on `kvm-x86_64`
  and `qemu-aarch64`, through a cable that is pulled for two seconds and for longer
  (`fridge_qemu`, `fridge_cable_qemu`, `fridge_server_qemu`), and `net::machine` passes
  the networks' contract there (`fridge_network_contract_qemu`) and on simulated cables
  (`net_machine_test`). Against the same parts put together by hand
  (`examples/fridge/tests/cost_by_hand.cpp`, `kvm-x86_64`) the object is 1,240 bytes
  larger, the image's code 36,016 bytes, and the pages the same: 203 of 4 KiB at rest, 231
  at a report's peak, 227 between two. hello-web's images do not change by a byte.
  Partial: the board is made by hand (`platform::pc` is the Linux lead's), one kind of
  card was tried, and no real computer has booted it.
- Slice 6, its first half: F's question is
  `libraries/net/ntp-keeper/examples/clock_check.cpp`, asked by name at port 123 on Linux
  (`clock_check_runs`), over loopback on Linux and Windows (`ntp_keeper_system_test`), and
  on a made-up network. The device without a clock is
  `libraries/net/ntp-keeper/examples/door_diary.cpp`, against `ntp`'s own server on
  simulated cables. Partial: `time_keeper`; no image has asked, and no server outside
  these tests.
- G's services: `printers` is `libraries/net/neighbors/examples/printers.cpp`, asked in a
  network namespace; avahi is found as a printer on two links
  (`net_linux_printers_avahi`), one is found on Windows' loopback interface
  (`net_windows_links_test`), and an evening's coming and going runs on a made-up network
  (`printer_evening_runs`). Messages of strangers are fuzzed (`neighbors_services_fuzz`).
  A printer that speaks four ways over IPv4 and IPv6 takes 6,152 bytes. `hello_web` and
  `fridge_uefi` do not change by a byte. Partial: no real
  printer was met; a connection to a link-local address; IPv6 on the bare stack.
- The pages linked under "Outside vtr".
