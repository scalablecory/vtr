# net-config: an address for your machine, and why it has none

You have built a machine: a board, or a virtual one, that runs your program and no
operating system. It hangs on the network, and nobody can reach it before it has an
address. When it gets none, somebody will stand in front of it and ask why. With this
library both are an object: it asks for the address, keeps it, gives it back at the end,
and says in words what stands in the way.

Take it when the network stack is in your program: `vtr::net::stack`, in an image that
boots by itself or in a Linux process on a TAP device. A program on the system's sockets
does not need it, for there the system has the address.

| You want | Take |
|---|---|
| the address that a router or a company's server gives | `net::leased_address` |
| the same, and one that works on a bare cable while there is no server | `net::any_address` |
| the same for IPv6 | `net::any_address6` |

## A first program

A coffee machine shows on its display how to reach it. The test tries it in three networks
that exist only in the program, so you can run this now, and it takes no time.

<!-- example: examples/coffee_machine.cpp -->
```cpp
// A coffee machine whose display tells how to reach it, and its test in three networks.
#include <cstdio>
#include <string>
#include <vtr/exec/when_all.hpp>
#include <vtr/net_config/leased_address.hpp>
#include <vtr/net_config/testing/office.hpp>

namespace io = vtr::io;
namespace net = vtr::net;
using net::testing::manner;

struct coffee_machine {
  std::string display = "starting";

  vtr::task<void> run(net::stack& machine, vtr::exec::executor& loop, vtr::random::key secret,
                      io::cancel_token stop) {
    net::leased_address address(machine, loop, {.seed = secret, .hostname = "coffee-machine"});
    io::linked_cancel_source both(stop); // or when one of the two ends by an exception
    co_await vtr::exec::when_all(both.source(), address.run(both.token()),
                                 show(address, both.token()));
  }

private:
  // The address, or why there is none, whenever one of the two is another.
  vtr::task<void> show(net::leased_address& address, io::cancel_token stop) {
    auto now = address.now();
    while (true) {
      display = now.address.is_any() ? std::string("coffee only: ") + describe(now.trouble)
                                     : std::string("http://") + io::text(now.address).c_str();
      const auto next = co_await address.wait_for_change(now, stop);
      if (!next)
        co_return;
      now = *next;
    }
  }
};

bool test(const char* what, manner of_the_server) {
  net::testing::office office;
  office.dhcp.now = of_the_server;
  coffee_machine coffee;
  io::cancel_source stop;
  office.loop.spawn(coffee.run(office.machine, office.loop, vtr::random::key{1, 2}, stop.token()));
  office.run_for(vtr::time::seconds(20));
  std::printf("%s: %s\n", what, coffee.display.c_str());
  stop.request_cancel();
  return office.run_to_the_end();
}

int main() {
  bool ran = test("a good server", manner::honest);
  ran &= test("no server", manner::silent);
  ran &= test("one that takes its offer back", manner::refuses);
  return ran ? 0 : 1;
}
```

<!-- output: examples/coffee_machine.out -->
```text
a good server: http://10.0.0.50
no server: coffee only: no server answers
one that takes its offer back: coffee only: a server refuses the address that it offered
```

`run` does the work until you request its token, and `show` runs beside it.
`exec::when_all` ends both when one of them ends by an exception. `now()` has the address,
or none (`is_any()`) and the `trouble`, for which `describe` has the words. The seed makes
the messages' numbers hard to guess: take it from the machine's entropy, and never a
constant outside a test. Link `vtr::net-config`, and `vtr::simulation` for the test.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## An address with no server around

Somebody connects a laptop to your machine with one cable, or the router is not there yet.
`any_address` waits ten seconds for a server (`.patience`), then takes a number that
starts with 169.254, as the laptop does, and goes on asking. It needs the network card too:

<!-- example: examples/router_comes_later.cpp#report -->
```cpp
// Tells of each new address. A display would draw it.
vtr::task<void> report(net::any_address& address, vtr::exec::executor& loop,
                       io::cancel_token stop) {
  auto seen = address.now();
  while (const auto now = co_await address.wait_for_change(seen, stop)) {
    seen = *now;
    std::printf("%5.0f s: %s (%s)\n", static_cast<double>(loop.now().ns) * 1e-9,
                seen.address.is_any() ? "none" : io::text(seen.address).c_str(),
                seen.from_server ? "a server's" : describe(seen.trouble));
  }
}

vtr::task<void> machine_life(net::testing::office& office, vtr::random::key secret,
                             io::cancel_token stop) {
  net::any_address address(office.machine, office.card, office.loop, {.seed = secret});
  io::linked_cancel_source both(stop);
  co_await vtr::exec::when_all(both.source(), address.run(both.token()),
                               report(address, office.loop, both.token()));
}
```

Here the router is plugged in after a minute and pulled out after an hour:

<!-- output: examples/router_comes_later.out -->
```text
    5 s: none (no server answers)
   16 s: 169.254.195.236 (no server answers)
   (the router is plugged in)
   66 s: 10.0.0.50 (a server's)
   (it is pulled out)
 5571 s: none (the lease is over, and no server renewed it)
 5575 s: none (no server answers)
 5587 s: 169.254.195.236 (no server answers)
```

- **A server's address wins.** It replaces the machine's own within about a minute of the
  router's coming, and connections from the old address end.
- **A dead router is no hurry.** The address is good until its lease ends, here an hour
  after it was last renewed. Then the machine helps itself again.
- With an address of its own, `trouble` still says why there is no server's.

## IPv6, and which name servers to ask

`any_address6` does what the network's routers say: it asks a DHCPv6 server, or takes the
address that the stack has made from the router's prefix, or both, and then the server's
is the one you get. The stack must have been made with IPv6
(`vtr::net::stack_protocols::ipv6`). This sensor waits for the address, but not for ever:

<!-- example: examples/sensor_on_ipv6.cpp#wait -->
```cpp
vtr::task<void> send_reading(net::any_address6& address, io::cancel_source& done) {
  const auto ready = co_await address.wait_for_address(vtr::time::seconds(30), done.token());
  const net::address_state6 now = address.now();
  if (ready) {
    std::printf("  from %s (%s)\n", io::text(*ready).c_str(),
                now.from_server ? "a server's" : "our own");
    for (const io::ipv6_address& server : now.name_servers)
      std::printf("  names from %s\n", io::text(server).c_str());
    // ... send it ...
  } else {
    std::printf("  no network: %s\n", describe(now.trouble));
  }
  done.request_cancel(); // the address is not needed any longer
}

vtr::task<void> sensor(net::stack& machine, vtr::exec::executor& loop, vtr::random::key secret) {
  net::any_address6 address(machine, loop, {.seed = secret});
  io::cancel_source done;
  co_await vtr::exec::when_all(done, address.run(done.token()), send_reading(address, done));
}
```

<!-- output: examples/sensor_on_ipv6.out -->
```text
a router and a DHCPv6 server
  from 2001:db8::50 (a server's)
  names from 2001:db8::53
a router alone
  from 2001:db8:0:1:5aa2:f4fd:28fd:e426 (our own)
  names from 2001:db8:0:1::53
no IPv6 around
  no network: no router tells of an address
```

`wait_for_address` gives the address once it may be used: nobody else on the network has it.
Without one it gives `timed_out` at the limit, or `canceled` when its token was requested
or `run` has ended. Leave the limit out and it waits for as long as `run` does.
`leased_address` and `any_address` have the same call.

`name_servers` holds three at most, the best first. They come from the DHCP or DHCPv6
server, and for IPv6 from the routers too. One whose time is over leaves the list, and
`wait_for_change` tells.

## When it goes wrong

The network never makes `run` throw or give up. It goes on asking, about once a minute, and
`trouble` has what became of the last question:

| It says | Then look at |
|---|---|
| no answer yet | nothing: it takes about six seconds, of which most are the question to the neighbors whether one has the address |
| no server answers | the cable first, for a dead cable looks the same from here. Then whether this network has a server |
| messages come, but none that we can use | the server's settings: it offers an address that no machine may have |
| a server offers an address, but does not confirm it | two servers on one network, or answers that get lost |
| a server refuses the address that it offered | the same two servers, or one that wants this machine elsewhere |
| a server answers, but has no address for us | the server's range of addresses: it is used up |
| a server gives an address that no machine can use | the server's settings |
| another machine uses the address that we were given | who has it: often somebody typed it in by hand. The next one comes by itself |
| the server has taken back the address that we had | the server. A new address comes by itself, if it has one |
| the lease is over, and no server renewed it | whether the server is still there |
| no router tells of an address | IPv6: whether the router speaks it |
| this machine's network stack has no room for another address | your program: `ipv6_addresses` in the stack's limits |
| this machine has no buffer free | your program: who holds the memory |
| this machine's network stack fails to send or to receive | the network card's driver |
| nobody is asking for an address | your program: `run` has not begun, or it has ended |

- **When the cable comes back**, call `cable_in()`. The machine may be in another network,
  where its old address is of no use and the server says nothing about it. The call lets go
  of the address and asks as at the start; it costs the open connections.
- **What is thrown** is a mistake of the program, when the object is made:
  `vtr::state_conflict` when the stack has another such object already,
  `vtr::invalid_argument` for a host name with a space, a negative time, or a stack without
  IPv6. `run` and the waits throw `vtr::out_of_space` when there is no memory for a
  coroutine frame. The address has been given up then, and you may call `run` again.
- **End `run` before the object goes**: request its token and let the `when_all` come back.
  Giving the address back takes a moment, and seven seconds when it was still being checked.

## Know what it costs

<!-- output: examples/net_config_cost.out -->
```text
leased_address: 1072 bytes
any_address:    1352 bytes
any_address6:   1440 bytes
frames sent:    15 in the first minute
                107 after 23 hours, with a lease of an hour
```

- **The objects are large for a local variable of a coroutine**, whose frame then holds
  them. On a small chip make them where your other long-lived objects are.
- **Where is it allocating?** For coroutine frames, from the default pool, and one buffer of
  2048 bytes for each message, which goes back when the message is out or read. Name a
  source of pages of your own as the last argument.
- **It polls nothing.** A wait sleeps until something happens.

## Testing your program

`net::testing::office` is the network of this page: a machine with its card, a DHCP server,
a DHCPv6 server and an IPv6 router. `office.dhcp.now = manner::silent` changes what the
server does from then on; the others are `honest`, `stops_short`, `refuses` and
`offers_wrong`, and for DHCPv6 `has_none` and `withdraws`. `office.router6` says what the
router tells, and `office.dhcp.next` which address is given next.
`office.network.add_host(50)` adds a neighbor that has 10.0.0.50. `run_for` lets time go by,
which takes none, and `run_to_the_end` waits for your tasks, an hour at most. With the same
seeds every run is the same.

## Where it stands

Grade: **shippable**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

Ready for machines on the native stack with one network card. It has not met a real server
as an object yet; the clients inside it have. To keep an address over a power cut, use
`dhcp::client` with a store: its [guide](../dhcp/USAGE.md#keep-the-address-over-a-power-cut)
shows how.
