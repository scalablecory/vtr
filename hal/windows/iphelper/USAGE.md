# iphelper: ask Windows which network you are on

Your program tells the others on the network where it is, or asks a name server itself. So
it has to know its own address and the server's, and to notice when the laptop goes from
the cable to the wireless network. Windows knows all of that. Its answer is a list of
linked structures in a buffer that you size by trying, with every virtual adapter in it
and with name servers that do not exist. This library picks out what a server needs, and
calls you when it is time to look again.

**You may not need it.**

- **To look up a host name,** call `getaddrinfo`, or `DnsQueryEx` when you cannot wait.
  Windows then asks the right server for you. vtr's resolver for a program on an event loop,
  [`dns-windows`](../dns-windows/USAGE.md), takes the name servers from here by itself.
- **For your own address alone,** `connect` a UDP socket to an address outside, and ask
  `getsockname`. Nothing is sent. It is the address that Windows would use for that way, a
  VPN included.
- **To listen for clients,** bind to any address, and you need not know yours.
- **For more than this**, such as names of networks, speeds, metered connections or all
  addresses of all adapters, call `GetAdaptersAddresses` yourself, or the Windows Runtime's
  `NetworkInformation`.

You need Clang 20 on Linux, in WSL for example, as
[`iocp`'s guide](../iocp/USAGE.md) says.

## A first program

<!-- example: examples/iphelper_first.cpp -->
```cpp
// Prints what this machine's network looks like: whom it asks for names, and which address
// others can reach it at. Give it a connection's name, "WLAN" for one, to see that one.
#include <array>
#include <cstdio>
#include <exception>
#include <vtr/core/output.hpp>
#include <vtr/iphelper/network.hpp>

namespace io = vtr::io;
namespace iphelper = vtr::iphelper;

namespace {

void print(const char* what, const io::ipv4_address& address) {
  std::printf("%-12s %s\n", what, io::text(address).c_str());
}

int show(const char* name) {
  std::array<io::ipv4_address, 3> servers{};
  const std::size_t count = iphelper::name_servers(servers);
  if (count != 0)
    print("name server:", servers[0]); // the first to ask, and the others when it is silent
  else
    std::puts("name server: none");

  const std::uint32_t index =
      name != nullptr ? iphelper::find_interface(name) : iphelper::default_interface();
  if (index == 0) {
    std::puts(name != nullptr ? "no such connection" : "no IPv4 network");
    return name != nullptr ? 1 : 0;
  }
  const iphelper::interface_state home = iphelper::read_interface(index, {});
  print("address:", home.address);
  print("mask:", home.mask);
  std::printf("%-12s %s\n", "connected:", home.running ? "yes" : "no");
  return 0;
}

} // namespace

int main(int argc, char** argv) {
  try {
    return vtr::end_of_output(show(argc > 1 ? argv[1] : nullptr));
  } catch (const std::exception& e) { // Windows refused the question
    std::printf("%s\n", e.what());
    return 1;
  }
}
```

It prints this, with this machine's own addresses in place of the dots:

<!-- output: examples/iphelper_first.out -->
```text
name server: ...
address:     ...
mask:        ...
connected:   yes
```

- **`name_servers` fills your array,** and says how many it wrote, so never more than fit.
  They are those of all connections that are up, in the order in which Windows prefers the
  connections, and each comes once.
- **For a resolver of your own, `read_name_settings`** gives all servers, IPv6 ones too, and
  the suffixes that make `printer.office.example` of a `printer`, as two `std::vector`s.
- **`default_interface` is the connection by which your IPv4 packets to the Internet
  leave,** as a number. While a VPN takes them, it is the VPN
  ([below](#when-it-goes-wrong)). Whether they arrive is not tested. `default_interface6`
  is the same for IPv6.
- **`find_interface` takes a name instead,** the one that Windows shows in its settings, in
  UTF-8. Text from `argv` is in UTF-8 only if your program asks Windows for it, so a name
  like `Büro` may not be found.
- **"None" is a value:** 0 servers, or number 0, which `read_interface` answers with an
  empty state: address `0.0.0.0`, and not `running`. When Windows refuses the question itself,
  the call throws a `vtr::failure`, and without memory a `std::bad_alloc`.
- **`read_interface` takes an array for IPv6 addresses** as its second argument, empty
  here. An address that Windows still checks for a duplicate is left out.

Link `vtr::iphelper`. It changes no setting, sends nothing and needs no rights.

[In your own program](../../../libraries/USAGE.md#in-your-own-program): how CMake gets
this library.

## Notice when the network changes

`change_watch` rings when an address, a connection or a route may have changed, and
`name_settings_watch` when a name server or a suffix may have. For the address the first
is enough. For the name servers take both, since they change with the connection, too.
They ring anything that has a `ring()`, here an event of Windows':

<!-- example: examples/iphelper_event.cpp#event -->
```cpp
// An event of Windows', which the watches ring.
struct event {
  HANDLE handle = ::CreateEventW(nullptr, FALSE, FALSE, nullptr);
  event() = default;
  event(const event&) = delete;
  event& operator=(const event&) = delete;
  ~event() { ::CloseHandle(handle); }
  void ring() noexcept { ::SetEvent(handle); }
};

// Shows the network at the start and after each change, until none came for `patience`
// milliseconds. With INFINITE it goes on for good.
void follow(DWORD patience) {
  event changed; // before the watches, so that it lives longer
  const iphelper::change_watch connections(changed);
  const iphelper::name_settings_watch names(changed);
  std::optional<network> last;
  while (::WaitForSingleObject(changed.handle, patience) == WAIT_OBJECT_0) {
    try {
      const network now = look();
      if (now != last)
        show(now);
      last = now;
    } catch (const std::exception& e) { // the next change is another chance
      std::printf("the network: %s\n", e.what());
    }
  }
}
```

<!-- output: examples/iphelper_event.out -->
```text
address ..., name server ...
```

This needs `vtr::iphelper` alone. `look` and `show` are in
[`iphelper_event.cpp`](examples/iphelper_event.cpp). In a server on a completion port, a
coroutine does the same, and a doorbell takes the place of the event. `doorbell`, `loop`
and `stop` are in [`iocp`'s guide](../iocp/USAGE.md), and the whole program is
[`iphelper_watch.cpp`](examples/iphelper_watch.cpp):

<!-- example: examples/iphelper_watch.cpp#follow -->
```cpp
struct follower {
  vtr::exec::executor& loop;
  iocp::doorbell bell;
  iphelper::interface_state home{};
  iphelper::name_settings names{};
  int looked = 0;

  // Announces this machine's address and takes its name servers, now and each time they have
  // changed, until `stop`.
  vtr::task<void> follow(io::cancel_token stop) {
    try {
      const iphelper::change_watch connections(bell);
      const iphelper::name_settings_watch name_servers(bell);
      while (co_await bell.wait(stop)) { // they ring at the start, too
        look();
        // One change of network is many calls. Let most of them come before the next look.
        (void)co_await loop.sleep_for(vtr::time::milliseconds(200), stop);
      }
    } catch (const std::exception& e) {
      std::printf("Windows does not let us watch: %s\n", e.what());
    }
  }

  void look() { // holds the loop, and all that it serves, for about 4 ms
    ++looked;
    try {
      const std::uint32_t index = iphelper::default_interface();
      const iphelper::interface_state now = iphelper::read_interface(index, {});
      // Most calls concern something else.
      if (looked == 1 || now.index != home.index || now.address != home.address)
        announce(now.address);
      home = now;
      iphelper::name_settings asked = iphelper::read_name_settings();
      if (looked == 1 || asked != names)
        ask_names_of(asked.servers);
      names = std::move(asked);
    } catch (const std::exception& e) { // the next change is another chance
      std::printf("the network: %s\n", e.what());
    }
  }
};
```

<!-- output: examples/iphelper_watch.out -->
```text
we are at ...
names are asked of the network's servers
a call from Windows, and nothing that concerns us
```

- **`ring` is called on threads of Windows',** and by two at once if it comes to that. So
  it does one thing only: it wakes your own thread. It must be `noexcept`.
- **A ring says "look again", and not what is new.** Most are about another adapter, and
  one change of network brings many. That is why `look` compares, and why `follow` waits a
  moment. The 200 ms are our guess.
- **It compares the connection too, not the address alone.** Two networks may give you the
  same `192.168.1.5`, and the new neighbours have not heard of you.
- **The first rings come at once,** on your thread, before the constructor returns. The
  first look and the later ones are then the same code.
- **The constructor throws** a `vtr::failure` when Windows refuses to watch.
- **A company's policy for names** is watched if the machine had one at the start. When it
  is taken away, the bell rings and `names.lost()` is true. Only a new watch sees the next
  policy.
- **The watch ends when it is destroyed,** and waits for a ring that is under way. The
  event, or the doorbell, must live longer than the watch. Never destroy the watch from
  inside `ring`: that waits for itself, for good.

Link `vtr::iocp` and `vtr::executor` for the second one, too.

**We have not seen either report a real change.** Our tests may change no setting. They
see the rings at the start, and make up a new name server.

## When it goes wrong

- **Everything stops for a moment, now and then.** `name_servers` and `read_interface` hold
  the thread that calls them for a few milliseconds. Call them at the start and after a
  change, and never for each request. `default_interface` is quicker. The
  [README](README.md#benchmarks) has the times.
- **The address is `0.0.0.0`.** There is no connection, or it has no IPv4 address yet. Wait
  for the next call.
- **Your neighbours cannot reach the address.** While a VPN takes all traffic,
  `default_interface` names the VPN's connection, and the printer next door is behind the
  cable. A program for the local network lets its user name the connection, and asks
  `find_interface`.
- **The address is one that nobody else can reach.** In a virtual machine or a container,
  the connection that leads out may be a virtual one.
- **A name server is missing.** Left out are those of connections that are down, IPv6
  servers when you ask for IPv4 ones, link-local ones, and three (`fec0:0:0:ffff::1` to
  `::3`) that Windows lists when nobody has set any.
- **A call throws:** Windows refused, or there was no memory. Keep what you know, as
  `look` does, and look again at the next call.

## Testing your program

Give the part of your program that acts on a change an `interface_state`, as `announce`
gets an address, and a test can hand it any network it likes. To see a real change, pull
the cable, or switch the wireless network off and on.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

It is ready to try. What a finished one would have first is a test in which the network
really changes.

"Breaks 5" means the last of the five points, and what is in quotation marks is from the
README.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- "a real change, since the tests alter no setting" breaks 5: nobody has seen a watch
  report one. Wanted: a test in a virtual machine whose network it may change.
