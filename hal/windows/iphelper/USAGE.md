# iphelper: ask Windows which network you are on

Your program tells the others on the network where it is, or asks a name server itself. So
it has to know its own address and the server's, and to notice when the laptop goes from
the cable to the wireless network. Windows knows all of that. Its answer is a list of
linked structures in a buffer that you size by trying, with every virtual adapter in it
and with name servers that do not exist. This library picks out what a server needs, and
calls you when it is time to look again.

**You may not need it.**

- **To look up a host name,** call `getaddrinfo`, or `DnsQueryEx` when you cannot wait.
  Windows then asks the right server for you. Take the name servers only for a resolver of
  your own, such as [vtr's](../../../libraries/net/dns/USAGE.md).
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
#include <vtr/iphelper/network.hpp>

namespace io = vtr::io;
namespace iphelper = vtr::iphelper;

namespace {

void print(const char* what, const io::ipv4_address& address) {
  char text[32] = {};
  io::format(address, text);
  std::printf("%-12s %s\n", what, text);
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
    std::puts(name != nullptr ? "no such connection" : "no network");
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
    return show(argc > 1 ? argv[1] : nullptr);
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

- **`name_servers` fills your array,** and says how many it found. They are in the order
  in which Windows prefers their connections, and each comes once. A server that does not
  fit is left out.
- **`default_interface` is the connection that leads to the Internet,** as a number.
  `find_interface` takes a name instead, the one that Windows shows in its settings, in
  UTF-8. Text from `argv` is in UTF-8 only if your program asks Windows for it, so a name
  like `Büro` may not be found.
- **"None" is a value:** 0 servers, or number 0. When Windows refuses the question itself,
  the call throws a `vtr::failure`, and without memory a `std::bad_alloc`.
- **`read_interface` takes an array for IPv6 addresses** as its second argument, empty
  here. An address that Windows still checks for a duplicate is left out.

Link `vtr::iphelper`. It changes no setting, sends nothing and needs no rights.

[In your own program](../../../libraries/USAGE.md#in-your-own-program): how CMake gets
this library.

## Notice when the network changes

<!-- example: examples/iphelper_watch.cpp#follow -->
```cpp
struct follower {
  vtr::exec::executor& loop;
  iocp::doorbell bell;
  iphelper::interface_state home{};
  int looked = 0;

  // Announces this machine's address, now and each time it has changed, until `stop`.
  vtr::task<void> follow(io::cancel_token stop) {
    // Windows calls this from threads of its own.
    const iphelper::change_watch watch(
        [](void* bell) noexcept { static_cast<iocp::doorbell*>(bell)->ring(); }, &bell);
    for (;;) {
      const bool rang = co_await bell.wait(stop); // the watch rings at the start, too
      if (!rang)
        co_return;
      look();
      // One change of network is many calls. Let them all come before the next look.
      (void)co_await loop.sleep_for(vtr::time::milliseconds(200), stop);
    }
  }

  void look() {
    ++looked;
    try {
      const std::uint32_t index = iphelper::default_interface();
      const iphelper::interface_state now = iphelper::read_interface(index, {});
      if (now.address != home.address) // most calls are about something else
        announce(now.address);
      home = now;
    } catch (const std::exception& e) { // the next change is another chance
      std::printf("the network: %s\n", e.what());
    }
  }
};
```

<!-- output: examples/iphelper_watch.out -->
```text
we are at ...
a call from Windows, and nothing that concerns us
```

- **`change_watch` calls your function on a thread of Windows'.** So it does one thing
  only: it rings a doorbell, which wakes the coroutine on your own thread. (`doorbell`,
  `port` and `loop` are in [`iocp`'s guide](../iocp/USAGE.md).) A program without
  coroutines can set an event there.
- **A call says "look again", and not what is new.** Most are about another adapter, and
  one change of network brings many. That is why `look` compares, and why `follow` waits a
  moment.
- **The first calls come at once,** before the constructor returns. The first look and the
  later ones are then the same code.
- **The watch ends when it is destroyed,** and waits for a call that is under way. The
  function and the doorbell must live longer. Never destroy it from inside the function:
  that waits for itself, for good.

Link `vtr::iocp` and `vtr::executor` for this one, too.

A new name server alone brings no call. Read the name servers again when a server stops
answering.

## When it goes wrong

- **Everything stops for a moment, now and then.** `name_servers` and `read_interface` hold
  the thread that calls them for a few milliseconds. Call them at the start and after a
  change, and never for each request. `default_interface` is quicker. The
  [README](README.md#benchmarks) has the times.
- **The address is `0.0.0.0`.** The connection has no IPv4 address yet. Wait for the next
  call.
- **The address is one that nobody else can reach.** In a virtual machine, a container or
  WSL, the connection that leads out is a virtual one.
- **A call throws:** Windows refused, or there was no memory. Keep what you know, as
  `look` does, and look again at the next call.

## Testing your program

Give the part of your program that acts on a change an `interface_state`, as `announce`
gets an address, and a test can hand it any network it likes. To see a real change, pull
the cable, or switch the wireless network off and on. We have not done that: our own tests
change no setting, and see only the calls that Windows makes at the start.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

It is ready to try. What a finished one would have first is a test in which the network
really changes.

"Breaks 1" means the first of the five points, and what is in quotation marks is from the
README.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `[](void* bell) noexcept { static_cast<iocp::doorbell*>(bell)->ring(); }, &bell);`
  breaks 1: a cast of a `void*`, where the program wants to say which doorbell. Wanted:
  `iphelper::change_watch watch(bell);`.
- `char text[32] = {};` breaks 1: to print an address, one guesses the size of its text.
  Wanted: `std::printf("%s\n", io::text(address).c_str());`.
- "Word of a change of the name servers alone" breaks 4: a resolver finds out by a timeout.
  Wanted: a call for that, too.
- "a real change, since the tests alter no setting" breaks 5: nobody has seen the watch
  report one. Wanted: a test in a virtual machine whose network it may change.
