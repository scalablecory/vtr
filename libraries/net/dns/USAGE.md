# dns: find the address behind a name

A program is told to reach `www.example.com`, and the network only knows addresses. The C
library's `getaddrinfo` finds one, and stops your thread until it has, which can take many
seconds. Here a lookup is something a coroutine waits for with `co_await`: other work goes
on, you can give it up at any moment, and it runs over the sockets you have, on Linux or
in an image without an operating system. It asks the name servers of your network; it is
not one itself.

**It knows only what a name server says.** On an ordinary system `getaddrinfo` finds more
names, and you will miss these:

- `localhost` and the names in `/etc/hosts`;
- a bare `printer`, which the search list of `/etc/resolv.conf` would complete. Of that
  file only the servers are read, three at most, and not its options. A server with a
  link-local IPv6 address is skipped;
- anything but addresses: it asks for A and AAAA records only.

It does not check DNSSEC signatures, nor use EDNS, with which larger answers come in one
packet. So for a program that runs on Linux desktops and must find every name that the
user can, take `getaddrinfo` in a thread, or systemd-resolved, and for other kinds of
records c-ares. Take this library when your program runs on `vtr`'s loop and asks for
names that a name server knows, or when there is no operating system to ask.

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
#include <vtr/dns/resolv_conf.hpp>
#include <vtr/dns/resolver.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/random/getrandom.hpp>
#include <vtr/uring/legacy.hpp>

namespace dns = vtr::dns;
namespace io = vtr::io;

const char* in_words(dns::status code) {
  switch (code) {
  case dns::status::no_such_name:
    return "there is no such name";
  case dns::status::no_data:
    return "it has no IPv4 address";
  case dns::status::bad_name:
    return "that is not a name";
  case dns::status::no_servers:
    return "/etc/resolv.conf has no server with an IPv4 address";
  case dns::status::timed_out:
    return "no server gave a usable answer in time";
  case dns::status::no_resources:
    return "this machine has no socket or memory left";
  default:
    return "the servers could not say";
  }
}

vtr::task<void> look_up(auto& resolver, std::span<char*> names) {
  for (const char* name : names) {
    const dns::result found = co_await resolver.resolve(name, dns::type_a);
    if (found.code != dns::status::ok)
      std::printf("%s: %s\n", name, in_words(found.code));
    for (std::size_t i = 0; i < found.count; ++i) {
      char address[16] = {};
      io::format(found.v4(i), address);
      std::printf("%s has address %s\n", name, address);
    }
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
}
```

<!-- output: examples/dns_first.out -->
```text
$ dns_first www.example.com
www.example.com has address 192.0.2.10
www.example.com has address 192.0.2.11
$ dns_first nowhere.example.com ipv6-only.example.com www..com
nowhere.example.com: there is no such name
ipv6-only.example.com: it has no IPv4 address
www..com: that is not a name
$ dns_first 192.0.2.53
192.0.2.53 has address 192.0.2.53
```

The `code` of the result tells how it went, also when a server lies or says nothing.
`resolve` throws only when there is no memory for its coroutine frame. For IPv6 addresses
ask for `dns::type_aaaa` and read `found.v6(i)`; other types end with `bad_name`. At most
four addresses come back. An answer is kept for as long as its server allows, a day at
most, and until then the same name is not asked for again (`found.from_cache` tells).

An address as text is its own answer, so a user can type either. An empty text is a name
too, that of the root of all names, which has no address.

To ask other servers than the machine's, fill `servers` yourself:
`io::parse_ipv4("192.0.2.53")` gives an address, or nothing for a text that is none.

Link `vtr::dns`; for the rest of this program `vtr::uring`, `vtr::executor`, `vtr::pools`
and `vtr::random-linux`. It needs a Linux that allows io_uring. The output is that of a
test, which runs the program in a network of its own with a small name server.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Ask for several things at once

One resolver serves all coroutines of its loop at the same time. So a name's IPv4 and IPv6
addresses can be under way together, with one time limit for both:

<!-- example: examples/dns_both.cpp#both -->
```cpp
vtr::task<void> ask(auto& resolver, std::string name, std::uint16_t type, io::cancel_token stop,
                    dns::result& found) {
  found = co_await resolver.resolve(name.c_str(), type, stop);
}

vtr::task<void> show_addresses(auto& resolver, vtr::exec::executor& loop, std::string name) {
  io::cancel_source stop;
  vtr::exec::executor::deadline limit(loop, stop, loop.now() + vtr::time::seconds(4));
  dns::result four, six;
  co_await vtr::when_all(ask(resolver, name, dns::type_a, stop.token(), four),
                         ask(resolver, name, dns::type_aaaa, stop.token(), six));

  char address[48] = {};
  for (std::size_t i = 0; i < four.count; ++i)
    std::printf("  %.*s\n", static_cast<int>(io::format(four.v4(i), address)), address);
  for (std::size_t i = 0; i < six.count; ++i)
    std::printf("  %.*s\n", static_cast<int>(io::format(six.v6(i), address)), address);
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

When the time is up, a lookup that waits ends with `canceled`. If its servers used up
their own time before that, it ends with `timed_out`, so expect either. A cached answer is
given even when the time is up already.

A lookup that is under way uses the resolver, and the resolver its sockets, loop and
buffers. Three rules follow:

- **Every lookup ends before the resolver goes**, and the resolver before what it was
  given. `exec::run` returns when its own task is done and does not wait for one that you
  started with `loop.spawn`. A lookup left over like that uses freed memory, or ends the
  program with `assertion failed: stats_.live_bytes == 0`, from the buffer pool.
  `when_all` waits, so prefer it.
- **The name is read at the `co_await`**, not at the call. With both in one line, as here,
  anything will do. If you keep the task to await it later, keep the text too.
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
                            const char* host, std::uint16_t port, int seconds) {
  io::cancel_source stop;
  vtr::exec::executor::deadline limit(loop, stop, loop.now() + vtr::time::seconds(seconds));

  auto made = co_await connector.connect(host, port, stop.token());
  if (made.status != dns::connect_status::connected) {
    std::printf("%s: %s\n", host, in_words(made.status));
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
  if (cut && !text.contains('\n'))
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
old.example.com: none of its addresses takes the connection
$ dns_banner nowhere.example.com 25
nowhere.example.com: there is no such name, or it has no address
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
the first one:  found, frames: 3 of 2176 bytes together, other allocations: 1
asked again:    found, frames: 3 of 2176 bytes together, other allocations: 0
from the cache: found, frames: 2 of 952 bytes together, other allocations: 0
buffers at once: 1 of 2048 bytes
the resolver: 3120 bytes, without a cache 600
a connect:      made, frames: 8, at most 5632 bytes at once, from elsewhere: 2
buffers at once: 2 of 2048 bytes
```

Clang 20 in its optimized one:

<!-- output: examples/dns_cost.clang.out -->
```text
$ dns_cost
the first one:  found, frames: 1 of 1360 bytes together, other allocations: 1
asked again:    found, frames: 1 of 1360 bytes together, other allocations: 0
from the cache: found, frames: 1 of 1360 bytes together, other allocations: 0
buffers at once: 1 of 2048 bytes
the resolver: 3120 bytes, without a cache 600
a connect:      made, frames: 3, at most 5168 bytes at once, from elsewhere: 2
buffers at once: 2 of 2048 bytes
```

- **Where is it allocating?** Only for coroutine frames. They come from the default pool,
  or from an allocator of your own, which is the last argument of the resolver's
  constructor and of the connector's, as `my_frames` is here. The one other allocation of
  a lookup is the buffer pool's, when it takes its first memory. A connect has a second:
  the frame in which the Linux sockets wait for TCP comes from the default pool, whatever
  you gave.
- **What does a lookup need?** A little over two kilobytes of frames while it waits for a
  server. Clang, when it optimizes, makes one frame of the three, of 1.3 kilobytes.
  `yours` is counted in both. And one of your buffers.
- **What does a connect need?** Between five and six kilobytes of frames and two buffers,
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
it says nothing:                   timed_out      after 6.0 s
it fails:                          server_failure after 0.0 s
its answer is cut short:           server_failure after 0.0 s
it sends garbage:                  timed_out      after 6.0 s
five forged answers, then its own: ok             after 0.0 s
a thousand forged ones a second:   timed_out      after 6.0 s
two servers, both say nothing:     timed_out      after 12.0 s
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

- **Silence takes six seconds.** A server gets 2 seconds, and in a second round 4; each
  further silent server adds as much. `config::timeout` and `config::attempts` (three
  rounds at most) change that, or bound the whole with a deadline, as `show_banner` does:
  the lookup ends with `canceled`.
- **`timed_out` is not always silence.** It means that no usable answer came in time. The
  servers may have sent garbage, or more than eight aliases one after the other, or your
  network interface is down and no question got out.
- **A dead first server slows every new name.** The resolver always starts with the first
  one and does not remember that it was silent.
- **Forged answers are dropped.** To be believed, an answer needs the server's address,
  the question, and two numbers that are drawn at random for each query: its ID and the
  port it was sent from. A stranger who guesses is right once in almost two billion tries,
  with the ports that Linux uses by default. If you ask for one name a hundred times at
  once, a hundred queries go out, and he is right a hundred times as often: let one
  coroutine ask and the others wait. All this does not stop one who can read your network,
  nor a name server that lies. Treat the address as a hint, and let TLS tell you who is
  there.
- **`no_resources` is on your side**: no socket or no buffer was free. It comes at once,
  so pause before you try again.
- **`server_failure`** means that a server answered with an error or with too much, and
  that no other did better.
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
vtr::task<std::optional<io::ipv4_address>> find_printer(auto& resolver, auto& loop) {
  using deadline = typename std::remove_reference_t<decltype(loop)>::deadline;
  io::cancel_source stop;
  deadline limit(loop, stop, loop.now() + vtr::time::seconds(3));
  const dns::result found =
      co_await resolver.resolve("printer.office.example", dns::type_a, stop.token());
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
  const auto printer = co_await find_printer(office.resolver, office.loop);
  char address[16] = "nowhere";
  if (printer)
    io::format(*printer, address);
  std::printf("%-17s %-10s after %.0f s\n", what, address, office.seconds() - start);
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
within a time you can compute, and nothing is allocated that you cannot place. What is
missing is around them: a short way to set one up, texts for its outcomes, and the names
that only your machine or your network knows.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `const char* in_words(dns::status code) {` breaks 2: the outcomes have no texts, so
  every program begins with a switch like this one, or prints a number. Wanted:
  `dns::describe(found.code)`.
- `const std::size_t count = dns::parse_resolv_conf(text, addresses);` breaks 1: reading a
  file, two arrays and a loop, to ask whom everybody on this machine asks. Wanted:
  `resolver.set_servers(vtr::system_name_servers());`.
- `vtr::uring::legacy::udp_socket_source sockets{vtr::uring::udp_socket_source{&ring}};`
  breaks 1: a source of sockets is wrapped in another one, in a namespace called `legacy`.
  Wanted: `vtr::uring::udp_socket_source sockets(ring);`.
- `return "the name servers could not say, or this machine has no socket or memory left";`
  breaks 2: a connector has one status for two causes, of which only one is yours to
  mend. Wanted: `dns::connect_status::no_resources`.
- "a record type other than" breaks 3: `dns::type_srv` and `dns::type_txt` are there and
  compile, for the messages of `mdns`, and `resolve` refuses them while it runs. Wanted:
  `resolver.resolve(name, dns::family::ipv4)`.
- "Lookups must end before their resolver" breaks 2: one that does not is found by the
  buffer pool, whose message names neither the lookup nor the resolver. Wanted: the
  resolver says `a lookup of www.example.com is still under way`.
- `found = co_await resolver.resolve(name.c_str(), type, stop);` breaks 1: `resolve` takes
  a C string and reads it late. Wanted: `resolver.resolve(name, type, stop)` with a
  `std::string_view`, copied at the call.
- `vtr::exec::executor::deadline limit(loop, stop, loop.now() + vtr::time::seconds(4));`
  breaks 1: a time limit takes two objects and a sum. Wanted:
  `resolver.resolve(name, type, vtr::time::seconds(4))`.
- `ran &= two_servers("the first says nothing:", manner::silent);` breaks 4: with a dead
  first server, every new name takes two seconds more. Wanted: the resolver starts with
  the server that answered last.
- `struct test_network {` breaks 4: a test needs a network, and has to build it. Wanted:
  `dns::testing::network office;`.
- "search lists, `/etc/hosts`" breaks 4: `localhost`, a bare `printer` and the names an
  administrator put into that file go to the name server, which may never have heard of
  them. Wanted: `resolver.add_host("printer", address)`, and a reader for the file.
- "merging concurrent identical lookups" breaks 3: coroutines that need the same name at
  the same time send a query each, and each query helps a forger. Wanted: the later ones
  wait for the first one's answer.
- "(4) addresses per answer" breaks 4: the others are dropped, and the result does not say
  so. Wanted: `found.dropped`.
- Held by the release check: `vtr/dns/resolver.hpp config`.
