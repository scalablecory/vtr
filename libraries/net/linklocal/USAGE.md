# linklocal: an address when nobody gives one

You connect a laptop to your machine with one cable, to set it up. There is no router, so
no DHCP server gives either of them an address. A laptop with Windows or macOS helps
itself: after a while it takes a number that starts with 169.254. With this library your
machine does the same, and the two can talk. On another system, look whether the laptop
has such a number; you may have to turn that on ("link-local") in its network settings.

Take it when the network stack is in your program: `vtr::net::stack`, in an image that
boots by itself or in a Linux process on a TAP device. On Linux the system gives out the
addresses.

**It is a stand-in, not a replacement for `dhcp`.** Such an address works on one cable or
in one house, with no router and no way out. So most machines want both: a server's
address when there is one, and this one while there is none. That is
[`net::any_address`](../net-config/USAGE.md#an-address-with-no-server-around), one object
with both in it, and it is probably what you came for. This page is for a machine that
never meets a server, and for who builds such an object himself.

It is for IPv4. With IPv6 a stack gives itself such an address without help, if it was
built with it (`vtr::net::stack_protocols::ipv6`, off unless you turn it on).

## A first program

The machine and the laptop exist only in the program, in
[`workshop.hpp`](examples/workshop.hpp): you can run this now, and it takes no time.

<!-- example: examples/linklocal_first.cpp -->
```cpp
// A machine and a laptop on one cable, with no router and no server: the machine gives itself
// an address, and the laptop reaches it. The network exists only in this program.
#include "workshop.hpp"

#include <cstdio>
#include <vtr/exec/when_all.hpp>
#include <vtr/linklocal/agent.hpp>
#include <vtr/linklocal/arp.hpp>
#include <vtr/net/device.hpp>
#include <vtr/net/host_adapters.hpp>

namespace io = vtr::io;
namespace linklocal = vtr::linklocal;

namespace {

using agent = linklocal::agent<vtr::exec::executor, vtr::net::link_local_host_adapter>;

template <class Card>
vtr::task<void> machine_life(vtr::net::stack& machine, Card& card, vtr::exec::executor& loop,
                             vtr::random::key secret, io::cancel_token stop) {
  vtr::net::link_local_host_adapter host(machine);
  agent own_address(loop, host, {.seed = secret, .mac = machine.mac()});

  // When another machine takes the address, choose another one.
  machine.set_address_lost_hook([](void* a) noexcept { static_cast<agent*>(a)->lost(); },
                                &own_address);
  // Lets all others hear who has the address, and not only who asked for it.
  vtr::net::attach_device<&linklocal::broadcast_link_local_arp>(machine, card);

  co_await own_address.run(stop); // and your program beside it, in a vtr::exec::when_all
  machine.set_address_lost_hook(nullptr, nullptr);
}

vtr::task<void> somebody(workshop& w, io::cancel_source& stop) {
  while (w.machine.interface().address.is_any())
    co_await w.loop.sleep_for(vtr::time::milliseconds(100));
  char text[16] = {};
  io::format(w.machine.interface().address, text);
  std::printf("%4.1f s: the machine is %s\n", w.seconds(), text);
  const bool reached = co_await w.laptop_reaches_machine();
  std::printf("%4.1f s: the laptop %s it\n", w.seconds(), reached ? "reaches" : "does not reach");
  stop.request_cancel();
}

vtr::task<void> both(workshop& w) {
  io::cancel_source stop;
  co_await vtr::exec::when_all(
      stop, machine_life(w.machine, w.card, w.loop, vtr::random::key{1, 2}, stop.token()),
      somebody(w, stop));
}

} // namespace

int main() {
  workshop w;
  return w.run(both(w)) ? 0 : 1;
}
```

<!-- output: examples/linklocal_first.out -->
```text
 6.1 s: the machine is 169.254.195.236
 6.1 s: the laptop reaches it
```

It takes six seconds, because the machine first asks three times whether anybody has the
address already.

- **The address** follows from the number of the network card, so it is the same after
  each start, unless a neighbor has it. A machine that had to take another one keeps that
  as long as the agent lives, and tries the first again after a restart.
- **`host`** gives the address to the network stack.
- **The hook** lets the stack tell the agent when another machine has taken the address.
  It keeps a pointer to the agent: take it back, as here, when the stack lives longer.
- **`attach_device`** connects the card to the stack a second time, with a small change:
  the answers to "who has this address?" go to everybody. The standard wants that for
  these addresses, so that two machines with the same one notice it.
- **`run` works until you cancel its token**, and then takes the address from the stack.
  Let it end before you destroy the agent. You may call it again.
- **`exec::when_all`** runs tasks side by side until all have ended. If one ends by an
  exception, it cancels `stop` for the others. If one just returns, the others go on.
- **The seed** is for the next address when the first is taken. Take it from the
  machine's entropy, so that nobody can tell in advance which one that is.

Link `vtr::linklocal` and `vtr::netstack`, and for the workshop of this page
`vtr::simulation`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Show the address

No person can guess 169.254.195.236. (A program can: it follows from the number of the
network card.) Show it, or let the machine have a name: [`mdns`](../mdns/USAGE.md) works
with such an address too. The agent tells its host of each address, so derive from the
adapter:

<!-- example: examples/linklocal_neighbors.cpp#tell -->
```cpp
// Gives each address to the stack, and tells of it.
struct telling_host : vtr::net::link_local_host_adapter {
  explicit telling_host(workshop& w) : link_local_host_adapter(w.machine), shop(&w) {}
  void bind(io::ipv4_address address) noexcept {
    link_local_host_adapter::bind(address);
    char text[16] = {};
    io::format(address, text);
    std::printf("%6.1f s: %s\n", shop->seconds(), text);
  }
  workshop* shop;
};
```

`unbind()` is called in the same way when the address is gone. It comes from inside the
agent, so do little there: set an event, and let a task do the drawing.

## When it goes wrong

Nothing that the network does ends `run` or makes it throw. The constructor throws
`vtr::invalid_argument` if you changed the waiting times to something that cannot work;
leave them alone, for the standard fixes them. Memory that runs out for its one coroutine
frame shows when you call `run`, as `vtr::out_of_space`.

[`linklocal_neighbors.cpp`](examples/linklocal_neighbors.cpp) puts one of three neighbors
on the cable:

<!-- output: examples/linklocal_neighbors.out -->
```text
a neighbor has the address already
   9.0 s: 169.254.102.42
a neighbor takes it later
   6.1 s: 169.254.195.236
  60.0 s: (a neighbor takes the address)
  60.0 s: the address is lost
  66.1 s: 169.254.212.89
a neighbor takes every address
 600.0 s: (it stops, after 19 addresses)
 640.9 s: 169.254.197.133
```

| A neighbor | What happens |
|---|---|
| has the address already | the machine takes the next one, three seconds later |
| takes the address | the machine says once that it has it. The neighbor says the same, so the machine gives in, and has another address after six seconds. Connections end |
| takes every address | the machine has none. After ten attempts it tries one a minute, so as not to flood the network, until it has had one for a minute. `state().stats().conflicts` counts them |

`own_address.state().current()` tells where it is: `waiting` and `probing` in the first
seconds, `claiming` just before the end, `bound` when it has the address.

A neighbor that had the same address before you joined the two networks says nothing, and
both may keep it for long. Then a laptop reaches one or the other. Start one of them anew.

If the address is there and nobody reaches the machine, look at the other side: a laptop
that still waits for a server, which can take a minute, or one that has a server's address
from another network card. The cable the agent cannot see: it "has" an address without
one.

## Know what it costs

<!-- output: examples/linklocal_cost.out -->
```text
the agent:   184 bytes, and its host 32
frames sent: 5 in the first minute
             5 after 23 hours
```

- **Where is it allocating?** Once, for the coroutine frame of `run`, from the default
  pool: 256 bytes with GCC 14 in this repository's debug build, 208 with Clang 20 in its
  optimized one.
- **It sends five small messages**, three questions and two announcements. After that it
  sleeps until something happens, and wakes nobody.
- **`net::any_address`** has the agent and a DHCP client inside:
  [what that costs](../net-config/USAGE.md#know-what-it-costs).

## Testing your program

Copy [`workshop.hpp`](examples/workshop.hpp) into your tests.
`w.net.add_host(30, {address, 0, {}})` adds a neighbor that has had an address for long
and does not speak of it; `w.net.add_host(30, false).net.configure({address, 0, {}})` adds
one that takes it now and says so.
`linklocal::first_candidate(mac)` is the one that a machine will try first. The clock
jumps to where something happens, and with the same seeds every run is the same.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The agent does its one thing well, and needs little for it. For a machine that also asks a
server, `net::any_address` does the rest. By itself the agent leaves two lines to you that
nobody would guess.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `vtr::net::attach_device<&linklocal::broadcast_link_local_arp>(machine, card);` breaks
  2: nothing reminds you of it, and nothing tells when it is missing. Wanted: the host
  adapter does it.
- `machine.set_address_lost_hook(nullptr, nullptr);` breaks 2: whoever forgets this line
  leaves the stack a pointer to an agent that is gone. Wanted: the host adapter sets it and
  takes it back. (`vtr::net::address_loss_report` of `net-config` does, if you link that.)
