# dns: find the address behind a name

A program is told to reach `www.example.com`, and the network only knows addresses. The C
library's `getaddrinfo` finds one, and stops your thread until it has, which can take many
seconds. Here a lookup is something a coroutine waits for with `co_await`: other work goes
on, you can give it up at any moment, and it runs over the sockets you have, on Linux or
in an image without an operating system. It asks the name servers of your network; it is
not one itself.

**You may want one of its two finished forms.** Both are a line to make, and are called as
the resolver of this page is:

- on Linux, `dns::system_resolver resolver(ring, loop, chance);` of
  [dns-linux](../../../hal/linux/dns-linux/USAGE.md) asks whom your system asks, completes
  short names as it does, and knows `/etc/hosts`; on Windows it is the same object of
  [dns-windows](../../../hal/windows/dns-windows/USAGE.md), with a port in place of the
  ring;
- on the native stack, `net::resolver names(machine, loop, {.seed = secret}, address);` of
  [net-config](../net-config/USAGE.md#ask-for-a-name-of-the-internet) asks the servers
  that came with the machine's address.

Make a `dns::resolver` yourself, as here, when the servers, the sockets or the memory are
yours to choose. What each of them knows, beside Linux' C library with its usual settings:

| | `getaddrinfo` | `system_resolver` | `net::resolver` | `dns::resolver` |
|---|---|---|---|---|
| Whom it asks | `/etc/resolv.conf`, 3 at most | the same; again when the file changes | the DHCP and DHCPv6 servers' and the routers', 3 at most | whom you say, 3 at most |
| A server that says nothing | is asked first each time | is asked last for 5 minutes | the same | is asked first, or last with `silent_last` |
| `/etc/hosts` | yes | yes | there is none | no; `find_in_hosts` reads a text |
| `localhost` | if `/etc/hosts` has it | yes | yes | asks a server |
| A bare `printer` | tries the search domains, then `printer` | the same; `full_name()` says which it was | asks for `printer` alone | the same |
| `printer.lab`, with a dot | tries it, then the search domains | asks for it alone | the same | the same |
| The same, with `options ndots:2` in the file | tries the search domains, then it | the same | there is no file | asks for it alone |
| The file's other `options` | yes | no | there are none | `config` |
| `grinder.local` | with a plugin, if installed | says `local_name`; ask [mdns](../mdns/USAGE.md) | the same; `machine_name::find` finds it | asks a server |
| `db.cluster.local`, with the search domain `cluster.local` | asks a server | the same | says `local_name` | asks a server |
| `.invalid`, `.onion` | asks a server | do not exist | do not exist | asks a server |
| Remembers answers | no | yes, 8 | yes, 8 | yes, as many as you say |
| Addresses of one name | all | 4 at most | 4 at most | 4 at most |
| An answer too long for a packet | asks again over TCP | the same | the same | the same, if you give it `streams` |

None of the three on the right checks DNSSEC signatures, asks for anything but addresses,
or asks a server with a link-local IPv6 address. So for a program on Linux desktops that
must find every name that the user can, take `getaddrinfo` in a thread, or
systemd-resolved, and for other kinds of records c-ares.

The two on the right never complete a name, because that sends it to more servers than the
program thinks. `system_resolver` completes one with a dot only if whoever set the machine
up asked for it, by `ndots`: otherwise `www.bank.example` would be asked for as
`www.bank.example.office.example` too, and whoever has that name could answer (RFC 1535).

Some domains end in `.local` themselves, a company's or a Kubernetes cluster's.
`system_resolver` asks the servers for a name under one, such as
`db.shop.svc.cluster.local`, when the domain is a search domain of the system. It does not
ask for `cluster.local` itself, which could be a computer of the local network, and a
search domain `local` changes nothing. For those, and on the native stack, take
`dns::resolver`: it asks for whatever you say.

**On Windows** its own lookup is another program, the DNS Client service, and
`system_resolver` does not go through it:

| | Windows (`getaddrinfo`, `DnsQueryEx`) | `system_resolver` |
|---|---|---|
| Whom it asks | the servers of all adapters, the next ones after a second | the same servers, one after the other, 2 s each at first |
| A name that a VPN or a company has servers for (the policy table) | asks those | asks the usual ones |
| Encrypted questions | where they are set up (DNS over HTTPS) | no: they go out in plain text. A program that wants them private names a server for [dns::over_tls](../dns-over-tls/README.md) |
| Suffixes for a bare `printer` | the list for all adapters if there is one, else the PC's domain and the adapters' | the same, 6 at most |
| A PC of the local network, without a server | asks it (LLMNR, mDNS, NetBIOS) | no |
| `grinder.local` | asks the local network | says `local_name`; ask [mdns](../mdns/USAGE.md) |
| `files.corp.local`, with the suffix `corp.local` | asks the servers, too | asks the servers |
| Remembers answers | for all programs | 8, for itself |
| The hosts file | yes | yes |

## A first program

A small `host`: it prints the addresses of the names on its command line.

<!-- example: examples/dns_first.cpp -->
```cpp
// Prints the addresses of the names on its command line. It asks the servers that this machine
// uses, from /etc/resolv.conf.
#include <array>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <span>
#include <string>
#include <vtr/core/output.hpp>
#include <vtr/dns/resolv_conf.hpp>
#include <vtr/dns/resolver.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/random/getrandom.hpp>
#include <vtr/uring/legacy.hpp>

namespace dns = vtr::dns;
namespace io = vtr::io;

vtr::task<void> look_up(auto& resolver, std::span<char*> names) {
  for (const char* name : names) {
    const dns::result found = co_await resolver.resolve(name, dns::family::ipv4);
    if (found.code != dns::status::ok)
      std::printf("%s: %s\n", name, describe(found.code));
    for (std::size_t i = 0; i < found.count; ++i)
      std::printf("%s has address %s\n", name, io::text(found.v4(i)).c_str());
  }
}

int main(int argc, char** argv) {
  // The servers to ask.
  std::ifstream file("/etc/resolv.conf");
  const std::string text(std::istreambuf_iterator<char>(file), {});
  std::array<io::ipv4_address, 3> addresses;
  std::array<io::ipv4_endpoint, 3> servers;
  const std::size_t count = dns::parse_resolv_conf(text, addresses);
  for (std::size_t i = 0; i < count; ++i)
    servers[i] = {addresses[i], dns::server_port};

  // What the resolver runs on: an event loop, sockets, memory, and a secret.
  vtr::uring::ring ring;
  vtr::random::getrandom_source entropy;
  vtr::random::key secret{0, 0};
  if (!ring.init() || !vtr::random::make_key(entropy, secret)) {
    std::puts("no io_uring, or no random numbers");
    return 1;
  }
  vtr::uring::monotonic_clock clock;
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  vtr::uring::legacy::udp_socket_source sockets{vtr::uring::udp_socket_source{&ring}};
  vtr::paged_buffer_pool<> buffers{2048};

  dns::resolver resolver(sockets, loop, buffers, {.seed = secret});
  resolver.set_servers(std::span(servers).first(count));
  vtr::exec::run(loop, look_up(resolver, std::span(argv, argc).subspan(1)), ring);
  return vtr::end_of_output(); // 1 when a full disk did not take all of it
}
```

<!-- output: examples/dns_first.out -->
```text
$ dns_first www.example.com
www.example.com has address 192.0.2.10
www.example.com has address 192.0.2.11
$ dns_first nowhere.example.com ipv6-only.example.com www..com
nowhere.example.com: there is no such name
ipv6-only.example.com: it has no address of this kind
www..com: that is not a name
$ dns_first 192.0.2.53
192.0.2.53 has address 192.0.2.53
```

The `code` of the result tells how it went, also when a server lies or says nothing, and
`describe` has the words. `resolve` throws only when there is no memory for its coroutine
frame. For IPv6 addresses ask for `dns::family::ipv6` and read `found.v6(i)`. At most
four addresses come back. An answer is kept for as long as its server allows, a day at
most, and until then the same name is not asked for again (`found.from_cache` tells).

An address as text is its own answer, so a user can type either.

To ask other servers than the machine's, fill `servers` yourself:
`io::parse_ipv4("192.0.2.53")` gives an address, or nothing for a text that is none.

Link `vtr::dns`; for the rest of this program `vtr::uring`, `vtr::executor`, `vtr::pools`
and `vtr::random-linux`. It needs a Linux that allows io_uring. The output is that of a
test, which runs the program in a network of its own with a small name server.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Ask for several things at once

One resolver serves all coroutines of its loop at the same time. So a name's IPv4 and IPv6
addresses can be under way together, each with a time limit:

<!-- example: examples/dns_both.cpp#both -->
```cpp
vtr::task<void> ask(auto& resolver, std::string_view name, dns::family kind, dns::result& found) {
  found = co_await resolver.resolve(name, kind, vtr::time::seconds(4));
}

vtr::task<void> show_addresses(auto& resolver, std::string name) {
  dns::result four, six;
  co_await vtr::when_all(ask(resolver, name, dns::family::ipv4, four),
                         ask(resolver, name, dns::family::ipv6, six));

  for (std::size_t i = 0; i < four.count; ++i)
    std::printf("  %s\n", io::text(four.v4(i)).c_str());
  for (std::size_t i = 0; i < six.count; ++i)
    std::printf("  %s\n", io::text(six.v6(i)).c_str());
  if (four.count + six.count == 0)
    std::printf("  no address\n");
}
```

<!-- output: examples/dns_both.out -->
```text
a server that answers:
  192.0.2.10
  2001:db8::10
  after 0 s
one that does not:
  no address
  after 4 s
```

When the time is up, the lookup ends with `timed_out`. To give it up for another reason,
pass an `io::cancel_token` as the last argument, with or without a limit: the lookup ends
with `canceled` when you request it.

A lookup that is under way uses the resolver, and the resolver its sockets, loop and
buffers. Three rules follow:

- **Every lookup ends before the resolver goes**, and the resolver before what it was
  given. `exec::run` returns when its own task is done and does not wait for one that you
  started with `loop.spawn`. A lookup left over like that uses freed memory, or ends the
  program with `assertion failed: stats_.live_bytes == 0`, from the buffer pool.
  `when_all` waits, so prefer it.
- **The name is copied at the call.** Only the older form, `resolve(text, dns::type_a)`,
  reads it at the `co_await`: whoever keeps that task keeps the text too.
- **One thread only.** The resolver has no locks: a second thread needs a loop and a
  resolver of its own.

## Connect by name

Most programs want the address only to connect to it. A `dns::connector` does both, and
deals with what makes this hard: a name with several addresses, some of which do not
answer. These sockets reach IPv4 and IPv6 alike:

<!-- example: examples/dns_banner.cpp#make -->
```cpp
// Sockets that reach IPv4 and IPv6 alike.
vtr::uring::legacy::udp6_socket_source sockets{vtr::uring::udp6_socket_source{&ring}};
vtr::uring::legacy::tcp6_stream_source streams{vtr::uring::tcp6_stream_source{&ring}};
dns::resolver resolver(sockets, streams, loop, buffers, {.seed = secret});
resolver.set_servers(std::span(servers).first(count));
dns::connector connector(resolver, streams, loop);
```

[`dns_banner.cpp`](examples/dns_banner.cpp) prints the line with which a mail or SSH
server greets, and gives up after ten seconds, whatever it is waiting for then:

<!-- example: examples/dns_banner.cpp#banner -->
```cpp
vtr::task<void> show_banner(auto& connector, vtr::exec::executor& loop, vtr::buffer_pool& buffers,
                            const char* host, std::uint16_t port, int seconds, bool& greeted) {
  io::cancel_source stop;
  vtr::exec::executor::deadline limit(loop, stop, loop.now() + vtr::time::seconds(seconds));

  auto made = co_await connector.connect(host, port, stop.token());
  if (made.status != dns::connect_status::connected) {
    std::printf("%s: %s\n", host, describe(made.status));
    co_return;
  }
  char address[48] = {};
  io::format(made.peer.address(), address);
  std::printf("connected to %s, addresses tried: %u\n", address, made.attempts);

  // The line may come in pieces: read until it ends, the server does, or the time is up.
  vtr::lease buffer = buffers.try_acquire();
  std::string_view text;
  const char* cut = buffer.empty() ? "no memory to read into" : nullptr; // why there is no line
  while (!cut && !text.contains('\n')) {
    auto got = co_await made.stream->read(std::move(buffer), stop.token());
    buffer = std::move(got.buffer);
    text = {reinterpret_cast<const char*>(buffer.bytes().data()), buffer.size()};
    if (!got.status)
      cut = stop.token().requested() ? "the time is up" : "the connection broke";
    else if (*got.status == 0)
      cut = "it hung up";
    else if (buffer.tailroom() == 0)
      cut = "it goes on without an end";
  }
  const std::string line(text.substr(0, text.find_first_of("\r\n")));
  if (!line.empty())
    std::printf("it says: %s\n", line.c_str());
  greeted = text.contains('\n');
  if (cut && !greeted)
    std::printf("no whole line: %s\n", cut);
}
```

<!-- output: examples/dns_banner.out -->
```text
$ dns_banner mail.example.com 25
connected to ::ffff:192.0.2.25, addresses tried: 2
it says: 220 mail.example.com ready
$ dns_banner busy.example.com 25
connected to ::ffff:192.0.2.26, addresses tried: 1
it says: 421 too bu
no whole line: it hung up
$ dns_banner broken.example.com 25
connected to ::ffff:192.0.2.27, addresses tried: 1
no whole line: the connection broke
$ dns_banner silent.example.com 25 1
connected to ::ffff:192.0.2.28, addresses tried: 1
no whole line: the time is up
$ dns_banner old.example.com 25
old.example.com: nothing at the name's addresses took the connection
$ dns_banner nowhere.example.com 25
nowhere.example.com: no address was found for the name
```

The mail server has an IPv6 address, where nobody listens, and an IPv4 one (printed in its
IPv6 form). The connector asks for both kinds at once and tries the addresses in turn,
IPv6 first. When one does not answer, the next starts 250 ms later while the first goes
on, and the first connection wins. Each attempt gets 5 seconds, `connect_config` changes
that.

A peer can also accept and then disappoint, so `show_banner` says why there is no whole
line. `got.status` holds an error both when the time is up and when the connection breaks;
`stop` tells the two apart.

A resolver that was given `streams` also asks again over TCP when an answer does not fit
in a packet. Without them, as in the first program, such an answer counts as a failure of
that server.

## Know what it costs

<!-- example: examples/dns_cost.cpp#type -->
```cpp
template <std::size_t Slots> // the answers it can keep
using counted_resolver = dns::resolver<udp_sockets, vtr::exec::executor, Slots, my_frames>;

// Your coroutine, which waits for a lookup.
vtr::task<bool> yours(std::allocator_arg_t, my_frames&, auto& resolver) {
  const dns::result found = co_await resolver.resolve("www.example.com", dns::type_a);
  co_return found.code == dns::status::ok;
}
```

[`dns_cost.cpp`](examples/dns_cost.cpp) counts all that is allocated while `yours` runs,
and then while a connector connects, as above. With GCC 14 in this repository's debug
build:

<!-- output: examples/dns_cost.gcc.out -->
```text
$ dns_cost
the first one:  found, frames: 3 of 2816 bytes together, other allocations: 1
asked again:    found, frames: 3 of 2816 bytes together, other allocations: 0
from the cache: found, frames: 2 of 1376 bytes together, other allocations: 0
buffers at once: 1 of 2048 bytes
the resolver: 3120 bytes, without a cache 600
a connect:      made, frames: 8, at most 7000 bytes at once, from elsewhere: 2
buffers at once: 2 of 2048 bytes
```

Clang 20 in its optimized one:

<!-- output: examples/dns_cost.clang.out -->
```text
$ dns_cost
the first one:  found, frames: 1 of 1624 bytes together, other allocations: 1
asked again:    found, frames: 1 of 1624 bytes together, other allocations: 0
from the cache: found, frames: 1 of 1624 bytes together, other allocations: 0
buffers at once: 1 of 2048 bytes
the resolver: 3120 bytes, without a cache 600
a connect:      made, frames: 3, at most 5872 bytes at once, from elsewhere: 2
buffers at once: 2 of 2048 bytes
```

- **Where is it allocating?** Only for coroutine frames. They come from the default pool,
  or from an allocator of your own, which is the last argument of the resolver's
  constructor and of the connector's, as `my_frames` is here. The one other allocation of
  a lookup is the buffer pool's, when it takes its first memory. A connect has a second:
  the frame in which the Linux sockets wait for TCP comes from the default pool, whatever
  you gave.
- **What does a lookup need?** Some two and a half kilobytes of frames while it waits for
  a server. Clang, when it optimizes, makes one frame of the three, of 1.5 kilobytes.
  `yours` is counted in both. And one of your buffers.
- **What does a connect need?** Some six and a half kilobytes of frames and two buffers,
  because it looks for both kinds of addresses at once. Each further address that it tries
  while the ones before are still silent adds a frame.
- **How large is the resolver?** Three kilobytes, nearly all of it for the eight answers
  it can keep. When it is full, the answer that would end first goes. The number is the
  third template argument. With 0 it keeps none, only the last failure.

## When it goes wrong

[`dns_trouble.cpp`](examples/dns_trouble.cpp) lets one lookup after the other meet a name
server with bad manners:

<!-- output: examples/dns_trouble.out -->
```text
an honest server:                  ok             after 0.0 s
it says nothing:                   timed_out      after 10.0 s
it fails:                          server_failure after 0.0 s
its answer is cut short:           server_failure after 0.0 s
it sends garbage:                  timed_out      after 10.0 s
five forged answers, then its own: ok             after 0.0 s
a thousand forged ones a second:   timed_out      after 10.0 s
two servers, both say nothing:     timed_out      after 20.0 s
with a second, honest server
the first says nothing:            ok             after 2.0 s
  and the next name:               ok             after 2.0 s
the first fails:                   ok             after 0.0 s
  and the next name:               ok             after 0.0 s
the first forges:                  ok             after 2.0 s
  and the next name:               ok             after 2.0 s
on your side
no buffer is free:                 no_resources   after 0.0 s
you cancel after 1.5 s:            canceled       after 1.5 s
```

- **Silence takes ten seconds.** A server gets 2 seconds, then 4 and 4 more; each further
  silent server adds as much. It is asked three times because packets get lost: on a
  network that loses one in ten, one lookup in some 150 fails, and with two times it would
  be one in 28. `config::timeout` and `config::attempts` (one to three rounds) change
  that, or give `resolve` a limit for the whole.
- **`timed_out` is not always silence.** It means that no usable answer came in time. The
  servers may have sent garbage, or more than eight aliases one after the other, or your
  network interface is down and no question got out.
- **A dead first server slows every new name.** The resolver always starts with the first
  one and does not remember that it was silent. With `dns::silent_last` as its sixth
  template argument, which the finished forms have, it does: two lookups pay, and then the
  dead one is asked last for five minutes. "No such name" from another server is not sure,
  since the first may know names that the others do not. So it is remembered as a failure
  is, for a second and then longer each time, to half a minute, and no more than that.
- **Forged answers are dropped.** To be believed, an answer needs the server's address,
  the question, and two numbers that are drawn at random for each question: its ID and the
  port it was sent from. A stranger who guesses is right once in almost two billion tries,
  with the ports that Linux uses by default. If you ask for one name a hundred times at
  once, a hundred queries go out, and he is right a hundred times as often: let one
  coroutine ask and the others wait. All this does not stop one who can read your network,
  nor a name server that lies. Treat the address as a hint, and let TLS tell you who is
  there.
- **`no_resources` is on your side**: no socket or no buffer was free. It comes at once,
  so pause before you try again. (When only the network card is full for a moment, the
  lookup waits for it by itself.)
- **`server_failure`** means that a server answered with an error or with too much, and
  that no other did better. It comes at once when none was silent: a server that has just
  said that it cannot answer is not asked again.
- **A failure is remembered.** Ask again within a second and you get the same failure at
  once, with `found.from_cache` true, and no server is troubled. While the name goes on
  failing the time doubles, to half a minute: `found.expires` says until when, and
  `config::max_failure_ttl` changes it. When you know that something changed, a cable that
  is plugged in again say, call `flush()`, and the next lookup asks.

`config::seed` is what makes those two numbers hard to guess, so take it from the system
as the first program does, and never a constant outside a test.

## Testing your program

Write the code that looks names up as a template over the resolver and the loop, and a
test can give it a network that exists only in the program, where three seconds take no
time:

<!-- example: examples/dns_app_test.cpp#code -->
```cpp
// The code under test: where the printer is, or nothing when that is not known in 3 seconds.
vtr::task<std::optional<io::ipv4_address>> find_printer(auto& resolver) {
  const dns::result found =
      co_await resolver.resolve("printer.office.example", dns::family::ipv4, vtr::time::seconds(3));
  if (found.code != dns::status::ok)
    co_return std::nullopt;
  co_return found.v4(0);
}
```

The name server in the test follows a script, from `<vtr/dns/testing/server.hpp>`:

<!-- example: examples/dns_app_test.cpp#test -->
```cpp
// A name server on a host of the network, which follows its script until it is stopped.
vtr::task<void> name_server(vtr::net::stack& host, server_script& script, io::cancel_token stop) {
  vtr::paged_buffer_pool<> buffers{2048};
  auto socket = host.udp_bind(dns::server_port);
  co_await dns::testing::serve(socket, buffers, script, stop);
}

vtr::task<void> check(const char* what, test_network& office) {
  const double start = office.seconds();
  const auto printer = co_await find_printer(office.resolver);
  std::printf("%-17s %-10s after %.0f s\n", what, printer ? io::text(*printer).c_str() : "nowhere",
              office.seconds() - start);
}

bool run(const char* what, server_script script) {
  test_network office;
  office.loop.spawn(name_server(*office.servers[0], script, office.stop.token()));
  return office.net.run(check(what, office));
}
```

<!-- example: examples/dns_app_test.cpp#cases -->
```cpp
server_script script;
script.hosts[0] = {"printer.office.example", io::ipv4_address::from_octets(10, 0, 0, 77)};
bool ran = run("it answers:", script);

script.hosts[0].name = "scanner.office.example";
ran &= run("another name:", script);

script.mode = server_script::reply::silent;
ran &= run("it says nothing:", script);
```

<!-- output: examples/dns_app_test.out -->
```text
it answers:       10.0.0.77  after 0 s
another name:     nowhere    after 0 s
it says nothing:  nowhere    after 3 s
```

[`test_network.hpp`](examples/test_network.hpp) is the network, forty lines to copy: your
host, two that can be name servers, and a resolver. Its sockets are the ones that a
program has in an image without an operating system:
`vtr::net::legacy::udp_socket_source`, made from a `vtr::net::stack`. That is the whole
difference to the programs above. Its `net.run` runs a task to its end and is `false` when
the task got stuck. The script has to outlive the network, whose server reads it. The
server's socket queues eight packets and drops more, so keep to eight lookups at a time.
Link `vtr::netstack` and `vtr::simulation`.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The lookups themselves are ready for work: silence, garbage and forgeries end in a value
within a time you can compute, and nothing is allocated that you cannot place. The two
finished forms are short to set up. What is missing is around the resolver that you make
yourself: sources of sockets that need no wrapping, and a network for its tests.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `vtr::uring::legacy::udp_socket_source sockets{vtr::uring::udp_socket_source{&ring}};`
  breaks 1: a source of sockets is wrapped in another one, in a namespace called `legacy`.
  Wanted: `vtr::uring::udp_socket_source sockets(ring);`.
- "Lookups must end before their resolver" breaks 2: one that does not is found by the
  buffer pool, whose message names neither the lookup nor the resolver. Wanted: the
  resolver says `a lookup of www.example.com is still under way`.
- `vtr::exec::executor::deadline limit(loop, stop, loop.now() + vtr::time::seconds(seconds));`
  breaks 1: a connect's time limit takes two objects and a sum. Wanted:
  `connector.connect(host, port, vtr::time::seconds(10))`.
- `struct test_network {` breaks 4: a test needs a network, and has to build it. Wanted:
  `dns::testing::network office;`.
- "merging concurrent identical lookups" breaks 3: coroutines that need the same name at
  the same time send a query each, and each query helps a forger. Wanted: the later ones
  wait for the first one's answer.
- "(4) addresses per answer" breaks 4: the others are dropped, and the result does not say
  so. Wanted: `found.dropped`.
- Held by the release check: `vtr/dns/resolver.hpp config`.
