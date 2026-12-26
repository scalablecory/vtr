# net-linux: a program's sockets, names and timers in one object

Your program has a protocol of its own, over TCP or UDP. It wants several things to go on
at once, without threads. `net::run` gives it a network: connections, listeners, the names
that the system knows, timers, and a loop on which all of that waits with `co_await`. For
a web page or service take [web-client](../../../libraries/net/web-client/USAGE.md), for a
protocol over TLS [tls-connect](../../../libraries/security/tls-connect/USAGE.md): both
start with the same line. A program that waits for one server and does nothing else
meanwhile needs none of this; `getaddrinfo` and `connect` do.

It needs Linux 5.11 or later with io_uring, which some containers forbid, or Windows.

## A first program

A door bell. Whoever connects rings it:

<!-- example: examples/net_linux_first.cpp -->
```cpp
// A door bell: whoever connects rings it, and hears that somebody comes. Three rings, and it
// goes to sleep. Try it with `nc localhost 7000` or a browser.
#include <algorithm>
#include <array>
#include <cstdio>
#include <span>
#include <string_view>
#include <vtr/core/failure.hpp>
#include <vtr/net/system_network.hpp>

using namespace vtr;

task<void> answer_the_door(net::system_network& net) {
  auto door = net.listen({io::ipv6_address::any(), 7000}); // IPv4 and IPv6
  std::puts("the bell is on port 7000");
  for (int rings = 0; rings < 3; ++rings) {
    auto visitor = co_await door.accept();
    if (!visitor)
      continue; // it has hung up already
    std::printf("ding! %s\n", io::text(visitor->peer_endpoint().address()).c_str());
    std::array<std::byte, 32> room;
    auto words = lease::borrow(room);
    constexpr std::string_view coming = "somebody comes\n";
    std::ranges::copy(std::as_bytes(std::span(coming)), words.append(coming.size()).begin());
    (void)co_await visitor->write(std::move(words));
  }
}

int main() try {
  net::run(answer_the_door);
} catch (const failure& e) { // the port is taken, or this system gives no sockets
  return std::puts(e.what()), 1;
}
```

<!-- output: examples/net_linux_first.out -->
```text
the bell is on port 7000
ding! ::ffff:127.0.0.1
ding! ::1
ding! ::ffff:127.0.0.1
```

`net::run` returns when the program's task has ended, and so has everything that it
started. IPv4 callers come as `::ffff:` addresses, so one listener serves both. Link
`vtr::net-system`: that is this library on Linux, and on Windows
[net-windows](../../windows/net-windows/README.md), over which these programs run as they
stand. A connection that is refused is given up there after two seconds, and Windows'
firewall may ask the person at the screen about the bell.

[In your own program](../../../libraries/USAGE.md#in-your-own-program): how CMake gets
this library.

## Ask many at the same time

Which of these computers take connections? Each gets a second, and all of them together
too:

<!-- example: examples/knock.hpp#knock -->
```cpp
// What `host` does when somebody comes to `port`, given a second.
task<void> knock(auto& net, auto& names, std::string_view host, std::uint16_t port,
                 std::string& found) {
  try {
    const auto made = co_await io::within(net.loop(), 1_s, [&](io::cancel_token stop) {
      return net::connect(net, names, host, port, stop);
    });
    found = made ? "is there" : "says nothing";
  } catch (const connection_failure& e) { // no such name, or nobody answers
    found = e.what();
  }
}

task<std::vector<std::string>> knock_everywhere(auto& net, auto& names,
                                                std::span<const std::string_view> hosts,
                                                std::uint16_t port) {
  std::vector<std::string> found(hosts.size());
  co_await exec::with_scope([&](exec::open_scope& all) {
    for (std::size_t i = 0; i < hosts.size(); ++i)
      all.start(knock(net, names, hosts[i], port, found[i]));
  });
  co_return found;
}
```

<!-- example: examples/whos_there.cpp#tell -->
```cpp
task<void> tell(auto& net, std::span<const std::string_view> hosts) {
  auto names = net.resolver(); // as this system finds them
  const auto found = co_await knock_everywhere(net, names, hosts, 80);
  for (std::size_t i = 0; i < hosts.size(); ++i)
    std::printf("%s: %s\n", hosts[i].data(), found[i].c_str());
}

int main(int argc, char** argv) try {
  const std::vector<std::string_view> hosts(argv + 1, argv + argc);
  net::run([&](auto& net) { return tell(net, hosts); });
} catch (const failure& e) { // this system gives no sockets
  return std::puts(e.what()), 1;
}
```

<!-- output: examples/whos_there.out -->
```text
$ whos_there attic.example cellar.example garage.example moon.example
attic.example: is there
cellar.example: nobody answers there
garage.example: says nothing
moon.example: there is no such name
```

`net::connect` looks the name up and tries its IPv6 and IPv4 addresses side by side. It
has no time limit of its own, and `io::within` gives any such call one. `exec::with_scope`
goes on when all that was started in it has ended.

The functions take `auto& net` and `auto& names`: they run on every network that has the
calls of [network](../../../libraries/net/network/README.md).

## Know what it costs

<!-- example: examples/net_linux_cost.cpp#cost -->
```cpp
auto door = net.listen({io::ipv6_address::loopback(), 0});
auto names = net.resolver();
const auto before = alloc::default_pool::stats().allocations;
auto caller = co_await net.connect(door.local_endpoint());
auto visitor = co_await door.accept();
std::printf("the network:  %5zu bytes\n", sizeof(net));
std::printf("a listener:   %5zu bytes\n", sizeof(door));
std::printf("a resolver:   %5zu bytes\n", sizeof(names));
std::printf("a connection: %5zu bytes\n", sizeof(*visitor));
```

<!-- output: examples/net_linux_cost.out -->
```text
the network:    624 bytes
a listener:      16 bytes
a resolver:    5304 bytes
a connection:    24 bytes
```

That is on Linux; on Windows each is about the same. The network also has a ring, in the
kernel's memory, and room for 1,024 operations at a
time, which grows. A connection has no buffer: a read fills yours. What waits takes memory
for its frame alone. A resolver is only there while you keep it.

What you write goes out at once and is not collected into larger packets (Nagle's
algorithm is off). Write a message whole, or many small packets go.

## When it goes wrong

- `net::run` throws `vtr::io_failure` before your program starts where there are no
  sockets, and says why: a kernel that is too old, or a rule that forbids io_uring.
- `net.listen` throws `vtr::state_conflict` when the port is taken.
- `net::connect` throws `vtr::connection_failure`, and `what()` says which it was, as
  above. `net.connect`, to an address, throws the same kind with the system's words.
- **A task that never ends** keeps `net::run` from returning. Start it in
  `exec::with_scope`, which stops it with the rest.
- On a machine without IPv6, connections go out over IPv4, and `listen` and `bind` throw.

Ctrl-C ends the program at once, as it does any other.

## Testing your program

Port 0 takes any that is free, and `made_up_names` is a resolver that asks nobody:

<!-- example: examples/net_app_test.cpp#test -->
```cpp
task<void> test(net::system_network& net) {
  constexpr auto here = io::ipv6_address::from_groups(0, 0, 0, 0, 0, 0, 0, 1);
  auto door = net.listen({here, 0}); // 0: any port that is free
  net::testing::made_up_names names(
      net.loop(), {{"attic.example", here}, {"lost.example", {}, dns::status::timed_out}});
  const std::array<std::string_view, 3> hosts{"attic.example", "lost.example", "moon.example"};
  const auto found = co_await knock_everywhere(net, names, hosts, door.local_endpoint().port());
  for (const std::string& each : found)
    std::puts(each.c_str());
}
```

<!-- output: examples/net_app_test.out -->
```text
is there
no name server answered
there is no such name
```

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The network itself is ready for a program on Linux. Sending a line of text over it is
still work by hand.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `std::ranges::copy(std::as_bytes(std::span(coming)), words.append(coming.size()).begin());`
  breaks 1: a text that is sent has to be copied into a lease first. Wanted:
  `co_await io::write_text(*visitor, "somebody comes\n");`.
- "Listeners and UDP sockets on a machine without IPv6" breaks 4: a server cannot run
  there. Wanted: `net.listen` opens an IPv4 socket.
- "Ending the program in order at Ctrl-C." breaks 4: open connections are cut off. Wanted:
  a token that Ctrl-C sets.
