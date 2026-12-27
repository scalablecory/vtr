# linklocal: an IP address when no router gives one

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

The machine is this program, and what is at the other end of its cable is Linux. Your PC
is the machine's board, [`desk::board`](../../../hal/linux/desk-board/USAGE.md): its
network card is a TAP device, a network interface of Linux on one side, and on the other a
file through which the program sends and gets whole frames.

<!-- example: examples/linklocal_first.cpp -->
```cpp
// A machine that nobody gives an address takes one that is free, and has it until Ctrl-C. The
// others on its cable are Linux, at the other end of the TAP device tap0.
#include <cstdio>
#include <vtr/desk/board.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/linklocal/agent.hpp>
#include <vtr/linklocal/arp.hpp>
#include <vtr/net/device.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

namespace io = vtr::io;
namespace linklocal = vtr::linklocal;

void tell(const char* what, io::ipv4_address address) {
  std::printf("%s %s\n", what, io::text(address).c_str());
  std::fflush(stdout);
}

// Gives each address to the stack, and tells of it.
struct telling_host : vtr::net::link_local_host_adapter {
  using link_local_host_adapter::link_local_host_adapter;
  void bind(io::ipv4_address address) noexcept {
    link_local_host_adapter::bind(address);
    tell("this machine is", address);
  }
};
using agent = linklocal::agent<vtr::exec::executor, telling_host>;

vtr::task<void> machine_life(vtr::net::stack& machine, vtr::exec::executor& loop,
                             vtr::random::key secret, io::cancel_token stop) {
  telling_host host(machine);
  agent own_address(loop, host, {.seed = secret, .mac = machine.mac()});

  // When another machine takes the address, choose another one.
  machine.set_address_lost_hook([](void* a) noexcept { static_cast<agent*>(a)->lost(); },
                                &own_address);

  co_await own_address.run(stop); // and your program beside it, in a vtr::exec::when_all
  machine.set_address_lost_hook(nullptr, nullptr);
}

int main() try {
  // In an image, your board's card, clock and entropy are in the place of these.
  vtr::desk::board board("tap0");
  vtr::paged_buffer_pool<> frames{2048};
  auto card = board.make_card(frames);

  // The machine: a network stack on the card, and a loop that gives it what the card receives.
  vtr::net::protocol_stack<vtr::net::stack_protocols{.tcp = false}> machine(
      {.secret = vtr::random::make_key(board.entropy()), .mac = card.mac()},
      {.connections = 0, .listeners = 0}, board.loop(), frames, {});
  // Lets all others hear who has the address, and not only who asked for it.
  vtr::net::attach_device<&linklocal::broadcast_link_local_arp>(machine, card);
  io::cancel_source over;
  board.loop().spawn(vtr::net::receive_loop(machine, card, frames, over.token()));

  tell("this machine asks for", linklocal::first_candidate(card.mac()));
  vtr::exec::run(board.loop(),
                 machine_life(machine, board.loop(), vtr::random::make_key(board.entropy()),
                              board.off()), // which Ctrl-C and `kill` request
                 board, machine);
  over.request_cancel();
  vtr::exec::drain(board.loop(), board, machine);
} catch (const vtr::io_failure&) {
  return 1; // there is no such device, or it is not up: the board has said so
}
```

<!-- output: examples/linklocal_first.out -->
```text
$ unshare -rn
# ip tuntap add dev tap0 mode tap
# ip address add 169.254.201.169/16 dev tap0
# ip link set tap0 up
# ./linklocal_first &
this machine asks for 169.254.201.169
this machine is 169.254...
# ping -c 1 169.254...
PING 169.254... 56(84) bytes of data.
64 bytes from 169.254...: icmp_seq=1 ttl=64 time=... ms

--- 169.254... ping statistics ---
1 packets transmitted, 1 received, 0% packet loss, time 0ms
rtt min/avg/max/mdev = ... ms
```

Linux has the address that the machine asks for first, so the machine has to take another
one, and Linux finds it there: give `ping` the address that the program prints. This takes
seven to nine seconds: Linux objects to the first address at once, and for the second the
machine asks three times whether anybody has it, a second or two apart, and waits two
more.

In a network that `unshare -rn` makes for one shell, you can try it without being root, if
your system has `/dev/net/tun` and allows such networks and `io_uring`. In this repository
`tools/check.py build -p linux-gcc linklocal_first` builds the program, in
`build/linux-gcc/vtr/linklocal`.

- **The address** follows from the number of the network card, so it is the same after
  each start, unless a neighbor has it. A machine that had to take another one keeps that
  as long as the agent lives, and tries the first again after a restart.
- **`telling_host`** gives the address to the network stack, and tells of it. `unbind()`
  is called in the same way when the address is gone. Both come from inside the agent, so
  do little there: set an event, and let a task do the drawing.
- **The hook** lets the stack tell the agent when another machine has taken the address.
  It keeps a pointer to the agent: take it back, as here, when the stack lives longer.
- **`attach_device`** connects the card to the stack, here with a small change: the
  answers to "who has this address?" go to everybody. The standard wants that for these
  addresses, so that two machines with the same one notice it.
- **`run` works until you cancel its token**, and then takes the address from the stack.
  Let it end before you destroy the agent. You may call it again.
- **`exec::when_all`** runs tasks side by side until all have ended. If one ends by an
  exception, it cancels `stop` for the others. If one just returns, the others go on.
- **The seed** is for the next address when the first is taken. Take it from the
  machine's entropy, so that nobody can tell in advance which one that is.

No person can guess 169.254.201.169. (A program can: it follows from the number of the
network card.) So show the address, or let the machine have a name:
[`mdns`](../mdns/USAGE.md) works with such an address too.

Link `vtr::linklocal`, `vtr::netstack` and `vtr::executor`, and for the PC
`vtr::desk-board`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## When a neighbor takes the address

The hook is where the machine hears of it. It must call `lost()`, and may do more, like
telling of it:

<!-- example: examples/linklocal_neighbors.cpp#lost -->
```cpp
w.machine.set_address_lost_hook(
    [](void* self) noexcept {
      auto* m = static_cast<machine*>(self);
      std::printf("%6.1f s: the address is lost\n", m->shop.seconds());
      m->own_address.lost();
    },
    this);
```

[`linklocal_neighbors.cpp`](examples/linklocal_neighbors.cpp) puts one of three neighbors
on a cable that exists only in the program, where an hour takes no time:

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

## When it goes wrong

Nothing that the network does ends `run` or makes it throw. The constructor throws
`vtr::invalid_argument` if you changed the waiting times to something that cannot work;
leave them alone, for the standard fixes them. Memory that runs out for its one coroutine
frame shows when you call `run`, as `vtr::out_of_space`.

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

[`workshop.hpp`](examples/workshop.hpp) has a machine without an address and a laptop, on
a cable that exists only in the program:

<!-- example: examples/linklocal_workshop.cpp#look -->
```cpp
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
```

<!-- output: examples/linklocal_workshop.out -->
```text
 6.1 s: the machine is 169.254.195.236
 6.1 s: the laptop reaches it
```

Copy it into your tests, and link `vtr::simulation`.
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
