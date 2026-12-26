# dns-linux: find names as your Linux system does, without stopping

Your program runs on an event loop and has to reach `www.example.com`. `getaddrinfo` would
find the address and hold up everything else until it has, for many seconds on a bad day.
Here a lookup is one line with `co_await`, and the rest of your program goes on. It asks
the servers that the system asks, completes a bare `printer` with the system's search
domains, and knows the names in `/etc/hosts`.

**It is not all that `getaddrinfo` knows.** What `/etc/nsswitch.conf` brings in, a
company's directory for one, is not asked. Computers of the local network, such as
`grinder.local`, are for [mdns](../../../libraries/net/mdns/USAGE.md). The guide of
[dns](../../../libraries/net/dns/USAGE.md) has a table of the differences. When a user
must reach every name that their desktop knows, call `getaddrinfo` in a thread.

## A first program

The addresses of the names on the command line:

<!-- example: examples/host.cpp -->
```cpp
// Prints the addresses of the names on its command line, as this machine sees them: with its
// name servers and search domains, its /etc/hosts and localhost.
#include <cstdio>
#include <span>
#include <string>
#include <string_view>
#include <vtr/core/failure.hpp>
#include <vtr/dns/system_resolver.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/random/system.hpp>
#include <vtr/uring/ring.hpp>

namespace dns = vtr::dns;
namespace io = vtr::io;

vtr::task<void> look_up(dns::system_resolver& resolver, std::span<char*> names, bool& all_found) {
  for (const std::string_view name : names) {
    const auto found = co_await resolver.resolve(name, dns::family::ipv4, vtr::time::seconds(4));
    if (found.code != dns::status::ok) {
      std::printf("%s: %s\n", name.data(), describe(found.code));
      all_found = false;
    }
    const std::string whole(found.full_name()); // shop.example.com for shop
    for (std::size_t i = 0; i < found.count; ++i)
      std::printf("%s has address %s\n", whole.c_str(), io::text(found.v4(i)).c_str());
  }
}

int main(int argc, char** argv) try {
  vtr::uring::ring ring;
  if (!ring.init())
    return std::puts("this system does not allow io_uring"), 1;
  vtr::uring::monotonic_clock clock;
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  vtr::random::system_source chance;

  dns::system_resolver resolver(ring, loop, chance);
  bool all_found = argc > 1;
  vtr::exec::run(loop, look_up(resolver, std::span(argv, argc).subspan(1), all_found), ring);
  if (std::fflush(stdout) != 0) // a full disk, behind a > on the command line
    return std::perror("the addresses cannot be written"), 1;
  return all_found ? 0 : 1;
} catch (const vtr::failure& e) { // a file that cannot be read, or no sockets
  return std::puts(e.what()), 1;
}
```

It runs here with a printer in the hosts file and `example.com` as the search domain, then
with the settings of a container in Kubernetes, and then three times with a first name
server that is dead:

<!-- output: examples/host.out -->
```text
$ host localhost printer shop www.example.com nowhere.example.com grinder.local
localhost has address 127.0.0.1
printer has address 192.0.2.77
shop.example.com has address 192.0.2.30
www.example.com has address 192.0.2.10
nowhere.example.com: there is no such name
grinder.local: names under .local are asked for on the local network (mdns), not of a server
$ host db.shop db.shop.svc.cluster.local www.example.com grinder.local
db.shop.svc.cluster.local has address 192.0.2.40
db.shop.svc.cluster.local has address 192.0.2.40
www.example.com has address 192.0.2.10
grinder.local: names under .local are asked for on the local network (mdns), not of a server
$ host www.example.com
www.example.com has address 192.0.2.10
(2 s)
$ host www.example.com mail.example.com
www.example.com has address 192.0.2.10
mail.example.com has address 192.0.2.25
(4 s)
$ host www.example.com mail.example.com shop.example.com
www.example.com has address 192.0.2.10
mail.example.com has address 192.0.2.25
shop.example.com has address 192.0.2.30
(4 s)
```

- **`full_name()` says which name was found:** `shop` is `shop.example.com` here. A name
  without a dot is tried with each search domain in turn, and then as it is, which finds
  the other containers of a Docker network. A name with a dot is taken as whole, unless the
  system's file asks for more dots (`options ndots:5`).
- **In Kubernetes it finds the services,** `db.shop` as well as
  `db.shop.svc.cluster.local`. Names under `.local` go to the servers only when they are
  under a search domain of the system's file. So `grinder.local` goes to none, and neither
  does `cluster.local` itself, which could be a computer of the local network.
- **`describe` has the words** for each way that a lookup can end. `resolve` throws only
  when there is no memory. For IPv6 ask for `dns::family::ipv6` and read `found.v6(i)`.
- **The four seconds are your limit.** Without it a lookup ends when the servers have had
  their time, which is six seconds for one that is silent. Then the code is `timed_out`.
  An `io::cancel_token` as the last argument gives a lookup up when you request it.
- **A dead server costs two lookups two seconds each**, and the third nothing: it is asked
  last from then on, for five minutes.
- **Keep the object for the whole program.** It serves all coroutines of its loop, and
  remembers eight answers for as long as their servers allow. Let it go when its lookups
  have ended: it stops the program with `lookups_ == 0` otherwise.
- **The files may change.** A lookup looks at them once a second at most, so a laptop that
  joins another network needs nothing from you. `reload()` reads them now.
- **The network was away, and is back?** Call `flush()`. Names that failed meanwhile are
  asked for again at once.

Link `vtr::dns-linux` and `vtr::random-linux`. It needs a Linux that allows io_uring.

[In your own program](../../../libraries/USAGE.md#in-your-own-program): how CMake gets
this library.

## Connect to a name

Most programs want the address only to connect to it. A `dns::connector` takes the object
as its resolver, and tries each address of the name:

<!-- example: examples/knock.cpp#knock -->
```cpp
vtr::task<void> knock(vtr::uring::ring& ring, vtr::exec::executor& loop,
                      dns::system_resolver& names, const char* host, std::uint16_t port) {
  // Sockets that reach IPv4 and IPv6 alike.
  vtr::uring::legacy::tcp6_stream_source streams{vtr::uring::tcp6_stream_source{&ring}};
  dns::connector connector(names, streams, loop);

  const auto made = co_await connector.connect(host, port, {});
  if (made.status == dns::connect_status::connected)
    std::printf("somebody listens at %s\n", io::text(made.peer.address()).c_str());
  else
    std::printf("%s\n", describe(made.status));
}
```

<!-- output: examples/knock.out -->
```text
$ knock printer 631
somebody listens at ::ffff:127.0.0.7
$ knock shop.example.com 80
somebody listens at ::ffff:127.0.0.8
$ knock printer 80
nothing at the name's addresses took the connection
$ knock nowhere.example.com 80
no address was found for the name
```

`made.stream` is the connection, for as long as `made` lives. An address is printed in its
IPv6 form, because these sockets reach both families. `{}` is where a cancel token goes.
More about it is in the guide of
[dns](../../../libraries/net/dns/USAGE.md#connect-by-name).

**In a container without IPv6** the lookups work as they are. `knock`'s own sockets do not
where the kernel gives no IPv6 ones at all: there take
`dns::either_family_streams(streams, streams4)`, with a second source of
`tcp_stream_source`, in the place of `streams`.

## When it goes wrong

- **It throws at the start:** one of the two files is there and cannot be read, or the
  system gives no sockets. `what()` says which.
- **"no name server gave a usable answer in time"** means that the servers were silent, or
  your four seconds were over, or the network is down. `resolver.servers()` has those that
  it asks.
- **"this machine has no socket or buffer free"** comes at once, so pause before you try
  again.
- **A name that `ping` finds is not found here:** then the system knows it from elsewhere,
  or completes a name with a dot after it was not found as written. Try the whole name.
- **Your company's `corp.local` is refused,** though `files.corp.local` is found. The
  domain itself is taken for a computer of the local network. A `dns::resolver` asks the
  servers for it.
- **A new line in `/etc/hosts` has no effect:** `resolver.files_stats().failed` counts the
  times that a file could not be read again. The old answers stay then.

## Testing your program

Give it files of your own, `{.servers = "my.conf", .hosts = "my.hosts"}` as the fourth
argument: a name in your hosts file is found without any network. For servers that are
silent or lie, write the code that looks names up as a template over the resolver, and
test it as the guide of [dns](../../../libraries/net/dns/USAGE.md#testing-your-program)
does, on a network inside the program.

## Know what it costs

The object is a little over five kilobytes. A lookup that waits for a server takes about
5 kilobytes for its coroutines and a buffer of 4; one that the hosts file answers takes
no buffer. The hosts file stays in memory. One with a hundred thousand lines against
advertisements takes 1.6 MB besides its text, and answers as fast as a short one. The
first lookup after such a file changed waits about 20 ms, and your loop goes on meanwhile
([README](README.md#ownership-cancellation-allocation)).

## Where it stands

Grade: **shippable**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

Ready for a program whose names are in the DNS or in `/etc/hosts`, in a container too. The
settings of a Kubernetes cluster are tested with a server of our own, not yet in a real
cluster, and a kernel that was built without IPv6 has not been tried.

Names under a search domain that ends in `.local` are asked of the servers alone. RFC 6762
wants every name under `.local` asked on the local network. That is left on purpose:
everybody on that network would hear of your cluster's names and could answer for them.
