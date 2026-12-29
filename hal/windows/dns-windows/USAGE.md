# dns-windows: find names on a Windows PC without stopping

Your program runs on an event loop and has to reach `www.example.com`. `getaddrinfo` would
find the address and hold up everything else until it has, for many seconds on a bad day.
Here a lookup is one line with `co_await`, and the rest of your program goes on. It asks
the servers that this PC's network adapters have, and knows the hosts file.

**It is not Windows' own lookup.** That one, `DnsQueryEx`, does not stop your program
either, if you can take a callback. Take it when a VPN or a company sends some names to
servers of their own, when Windows is set to encrypt its questions, or when the names of
PCs on the local network must be found. This library knows nothing of the three, and the
guide of [dns](../../../libraries/net/dns/USAGE.md) has a table of the differences. What
you get here is one kind of coroutine for everything, a limit for each lookup, and code
that also runs [on Linux](../../linux/dns-linux/USAGE.md).

## A first program

The addresses of the names on the command line:

<!-- example: examples/dns_windows_host.cpp -->
```cpp
// Prints the addresses of the names on its command line, as this PC sees them: with its name
// servers and suffixes, its hosts file and localhost.
#include <cstdio>
#include <span>
#include <string>
#include <string_view>
#include <vtr/core/failure.hpp>
#include <vtr/core/output.hpp>
#include <vtr/dns/system_resolver.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/iocp/port.hpp>
#include <vtr/random/system.hpp>

namespace dns = vtr::dns;
namespace io = vtr::io;

vtr::task<void> look_up(dns::system_resolver& resolver, std::span<char*> names) {
  for (const std::string_view name : names) {
    const auto found = co_await resolver.resolve(name, dns::family::ipv4, vtr::time::seconds(4));
    if (found.code != dns::status::ok)
      std::printf("%s: %s\n", name.data(), describe(found.code));
    const std::string whole(found.full_name()); // printer.office.example for printer
    for (std::size_t i = 0; i < found.count; ++i)
      std::printf("%s has address %s\n", whole.c_str(), io::text(found.v4(i)).c_str());
  }
}

int main(int argc, char** argv) try {
  vtr::iocp::port port;
  vtr::iocp::monotonic_clock clock;
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  vtr::random::system_source chance;

  dns::system_resolver resolver(port, loop, chance);
  vtr::exec::run(loop, look_up(resolver, std::span(argv, argc).subspan(1)), port);
  return vtr::end_of_output();    // 1 when a full disk did not take all of it
} catch (const vtr::failure& e) { // Windows did not say its servers, or no sockets
  return std::puts(e.what()), 1;
}
```

The build runs it with names that need no server, because a test asks nobody outside:

<!-- output: examples/dns_windows_host.out -->
```text
localhost has address 127.0.0.1
192.0.2.7 has address 192.0.2.7
nowhere.invalid: there is no such name
grinder.local: names under .local are asked for on the local network (mdns), not of a server
```

- **`full_name()` says which name was found.** A `printer` without a dot is tried with the
  suffixes of your network, and is then `printer.office.example`. A name with a dot is
  never completed, and neither is `printer.` with a dot at its end.
- **Your company's domain may end in `.local`.** When it is one of the system's suffixes,
  `files.corp.local` is asked of the servers. `corp.local` itself is refused, as it could
  be a PC of the local network, and so is `grinder.local`. A
  [`dns::resolver`](../../../libraries/net/dns/USAGE.md) asks the servers for any name.
- **`describe` has the words** for each way that a lookup can end. `resolve` throws only
  when there is no memory. For IPv6 ask for `dns::family::ipv6` and read `found.v6(i)`.
- **The four seconds are your limit.** Without it a lookup ends when the servers have had
  their time, which is ten seconds for one that is silent. Then the code is `timed_out`.
  An `io::cancel_token` as the last argument gives a lookup up when you request it.
- **A dead server costs two lookups two seconds each**, and the third nothing: it is asked
  last from then on, for five minutes.
- **Keep the object for the whole program.** It serves all coroutines of its loop, and
  remembers eight answers for as long as their servers allow. Let it go when its lookups
  have ended: it stops the program with `lookups_ == 0` otherwise.
- **The network may change.** A lookup notices within a second, also a new server that
  somebody typed in. On a PC where Windows does not let your program watch for that, it
  takes up to ten, and `watching()` is false. `reload()` looks now.

Link `vtr::dns-windows` and `vtr::random-windows`. You need Clang 20 on Linux, in WSL for
example, as [`iocp`'s guide](../iocp/USAGE.md) says.

[In your own program](../../../libraries/USAGE.md#in-your-own-program): how CMake gets
this library.

## Connect to a name

Most programs want the address only to connect to it. A `dns::connector` takes the object
as its resolver, and tries each address of the name, IPv6 and IPv4 side by side:

<!-- example: examples/dns_windows_knock.cpp#knock -->
```cpp
vtr::task<void> knock(iocp::port& port, vtr::exec::executor& loop, dns::system_resolver& names,
                      const char* host, std::uint16_t at) {
  // Sockets that reach IPv4 and IPv6 alike.
  io::legacy_stream_source streams(iocp::tcp6_stream_source{&port});
  dns::connector connector(names, streams, loop);

  const auto made = co_await connector.connect(host, at, {});
  if (made.status == dns::connect_status::connected)
    std::printf("somebody listens at %s\n", io::text(made.peer.address()).c_str());
  else
    std::printf("%s\n", describe(made.status));
}
```

<!-- output: examples/dns_windows_knock.out -->
```text
somebody listens at ::1
```

It knocks at a door that the program itself has opened. `made.stream` is the connection,
for as long as `made` lives. An address is printed in its IPv6 form, because these sockets
reach both families. `{}` is where a cancel token goes. More about it is in the guide of
[dns](../../../libraries/net/dns/USAGE.md#connect-by-name).

## When it goes wrong

- **A name that `ping` finds is not found here:** then Windows knows it from elsewhere. It
  is a PC of the local network, or your VPN has servers of its own for it. Ask
  `DnsQueryEx`.
- **"no name server gave a usable answer in time"** means that the servers were silent, or
  your four seconds were over, or the network is down. `resolver.servers()` has those that
  it asks.
- **`status::no_servers`:** no adapter that is up has a server.
- **It throws at the start:** the hosts file is there and cannot be read, or Windows did
  not say its servers. `what()` says which.
- **A new line in the hosts file has no effect:** an editor saves it only as an
  administrator, and else into a copy. `resolver.files_stats().failed` counts the times
  that the file could not be read again; the old answers stay then.
- **"this machine has no socket or buffer free"** comes at once, so pause before you try
  again.

## Testing your program

Give it settings of your own as the fourth argument, `{.hosts = "my.hosts", .names =
&my_names}`, where `my_names` is a function that returns an `iphelper::name_settings`. A
name in your hosts file is then found without any network, and with an empty
`name_settings` no question leaves your PC. For servers that are silent or lie, write the
code that looks names up as a template over the resolver, and test it as the guide of
[dns](../../../libraries/net/dns/USAGE.md#testing-your-program) does, on a network inside
the program.

## Know what it costs

The object is a little over five kilobytes. A lookup that waits for a server takes a
buffer of 4 kilobytes besides its coroutines; one that the hosts file answers takes none.
The question for the servers holds your loop for a few milliseconds, every ten seconds
while names are looked up and after each change that Windows tells of
([README](README.md#limits-and-frames)). A long hosts file, such as one that blocks
advertisements, is read in short steps between which your loop goes on. Only the lookups
that come first wait for it, and it takes 16 bytes for each name besides its text.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

Ready for a program that looks up names of the Internet, and of a network without a VPN.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- "It does not know the rules for single domains" breaks 4: people work over a VPN and
  expect its names. Wanted: the table is read, and each name asked of the servers that it
  says.
- "Questions go out as they are" breaks 4: who set Windows to encrypt them did it for a
  reason. A program can name a private server for
  [dns::over_tls](../../../libraries/net/dns-over-tls/README.md), but does not learn that
  Windows has one. Wanted: it says so when it is made, or encrypts them too.
- "a real change of network" breaks 5: no test has seen one. Wanted: a run in the virtual
  machine, whose network a test may change.
