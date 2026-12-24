# dhcp6: get this machine the IPv6 address that the network has for it

In most IPv6 networks a machine makes its own address, from what the router tells it, and
the network stack here does that by itself. Some networks want to decide: a company that
must know which machine had which address, or a data center. Their router says "ask for an
address", and a machine that cannot ask has none. More often the router says "ask for the
rest", which means the name servers. This library does both, as the router says.

**You may not need it.** On Linux the system does all this before your program starts.
Take this library when the network stack is in your program, `vtr::net::stack` with IPv6,
in an image that boots by itself or in a Linux process on a TAP device. And if the network
is your own, and its machines make their own addresses and get by with a name server over
IPv4, leave it out. It asks only, it is not a server; for IPv4 there is `dhcp`.

It believes whoever answers: DHCPv6 has no passwords here, so anyone on the same cable can
give your machine an address and a name server of their choice. Let TLS tell you whom you
talk to.

## A first program

A machine starts in a network that gives addresses out, keeps its own for two hours and
gives it back. The network, with its router and its server, exists only in the program, in
[`small_office6.hpp`](examples/small_office6.hpp): you can run this now, and it takes no
time.

<!-- example: examples/dhcp6_first.cpp -->
```cpp
// A machine in a network that gives IPv6 addresses out by DHCPv6 asks for one, uses it for two
// hours and gives it back. The network exists only in this program, where time is a number.
#include "small_office6.hpp"

#include <cstdio>
#include <vtr/coro/when_all.hpp>
#include <vtr/dhcp6/dhcp6.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

namespace dhcp6 = vtr::dhcp6;
namespace io = vtr::io;

namespace {

// Gives each address to the machine's network stack, and tells about it.
class telling_host : public vtr::net::dhcp6_host_adapter {
public:
  telling_host(vtr::net::stack& machine, vtr::exec::executor& loop)
      : dhcp6_host_adapter(machine), loop_(&loop) {}

  // We were given an address, or may keep the one we have for longer.
  void bind(const dhcp6::lease& lease) noexcept {
    dhcp6_host_adapter::bind(lease);
    char address[48] = {}, dns[48] = "none";
    io::format(lease.address, address);
    if (!this->dns().empty())
      io::format(this->dns()[0], dns);
    std::printf("%5.0f s: %s for %u s, name server %s\n", seconds(), address, lease.valid, dns);
  }
  // The address is no longer ours.
  void unbind(const dhcp6::lease& lease) noexcept {
    dhcp6_host_adapter::unbind(lease);
    std::printf("%5.0f s: no address\n", seconds());
  }

private:
  [[nodiscard]] double seconds() const { return static_cast<double>(loop_->now().ns) * 1e-9; }
  vtr::exec::executor* loop_;
};

// The program's own work. The client works beside it, until `stop`.
vtr::task<void> work(vtr::exec::executor& loop, io::cancel_source& stop) {
  co_await loop.sleep_for(vtr::time::seconds(7200));
  stop.request_cancel();
}

vtr::task<void> machine_life(vtr::net::stack& machine, vtr::exec::executor& loop,
                             vtr::random::key secret) {
  auto socket = vtr::net::legacy::udp6_bind(machine, dhcp6::client_port);
  if (!socket)
    co_return;
  vtr::paged_buffer_pool<> buffers{2048};
  telling_host host(machine, loop);
  dhcp6::client client(*socket, loop, host, machine.mac(), buffers, {.seed = secret});
  vtr::net::report_router_flags(machine, client);

  io::cancel_source stop;
  co_await vtr::when_all(client.run(stop.token()), work(loop, stop));
  machine.set_router_flags_hook(nullptr, nullptr); // the client ends here, the machine goes on
}

} // namespace

int main() {
  small_office6 office;
  const bool ran = office.run(machine_life(office.machine, office.loop, vtr::random::key{1, 2}));
  std::printf("addresses given back: %u\n", office.server.releases);
  return ran ? 0 : 1;
}
```

<!-- output: examples/dhcp6_first.out -->
```text
    4 s: 2001:db8::50 for 14400 s, name server 2001:db8::53
 3604 s: 2001:db8::50 for 14400 s, name server 2001:db8::53
 7200 s: no address
addresses given back: 1
```

An address is a loan, here for four hours, of which the machine should use it for two.
The client renews it after one, and you do nothing for it.

- **The host** is told of each address, by `bind` and `unbind`, and tells the client what
  the router says. `vtr::net::dhcp6_host_adapter` does both for the network stack. Derive
  from it, as here, when the program wants to know too.
- **`bind` comes too early to use the address,** by two seconds or a little more. The
  stack first asks the neighbors whether one of them has it. See `has_address` below.
- **`report_router_flags`** wakes the client when the router changes its mind. The stack
  keeps a pointer to the client, so take it back, as the last line of `machine_life` does,
  when the stack lives longer.
- **`run` works until you cancel its token.** Then it gives the address back, which takes
  a tenth of a second. Let it end before you destroy the client.
- **The seed** makes the client's numbers hard to guess. Take it from the machine's
  entropy, and never a constant outside a test.

The server knows a machine by its hardware address. In an image, the stack stands on your
network card's driver, and `machine_life` stays as it is.
[`native_ipv6.hpp`](../../../platforms/web-host/common/include/vtr/web_host/native_ipv6.hpp)
of this repository's web host does it. Link `vtr::dhcp6` and
`vtr::netstack`; for the office of this page also `vtr::simulation`.

## Only the name servers

The same client serves a network whose machines make their own addresses: it asks for the
name servers alone when the router says so. They come to the host's `configure`. With an
address too, it is called before each `bind`, that of a renewal included. When the router
says nothing of DHCPv6, the client does not ask, and `configure` is never called:

<!-- example: examples/dhcp6_names.cpp#host -->
```cpp
// Hands on the name servers, each time that a server tells them.
class name_server_host : public vtr::net::dhcp6_host_adapter {
public:
  explicit name_server_host(small_office6& office)
      : dhcp6_host_adapter(office.machine), office_(&office) {}

  void configure(const dhcp6::other_config& settings) noexcept {
    dhcp6_host_adapter::configure(settings);
    for (const io::ipv6_address& server : dns()) { // your resolver's set_servers goes here
      char address[48] = {};
      io::format(server, address);
      std::printf("%6.0f s: ask %s for names\n", office_->seconds(), address);
    }
  }

private:
  small_office6* office_;
};
```

<!-- output: examples/dhcp6_names.out -->
```text
     3 s: ask 2001:db8::53 for names
 86403 s: ask 2001:db8::53 for names
```

It asks again after a day, or when the server wants it to, but never sooner than after ten
minutes. `host.dns()` has the servers at any time, three at most, and keeps the last ones
when the server is gone.

## Know why there is no address

The client goes on trying by itself, for as long as it runs. What it does now, and what it
has counted, say what is wrong:

<!-- example: examples/address_watch6.hpp#why -->
```cpp
// Why there is no address, from what the client does now and what it has counted since `before`.
template <class Client>
const char* why_no_address(const vtr::dhcp6::client_stats& before, const Client& client) {
  using vtr::dhcp6::state;
  const vtr::dhcp6::client_stats& now = client.stats();
  if (client.current() == state::idle)
    return "no router has told us to ask for one";
  if (client.current() == state::information)
    return "the router has told us to ask for the name servers alone";
  if (now.receive_no_buffer != before.receive_no_buffer)
    return "this machine has no buffer free";
  if (now.declines != before.declines)
    return "another machine uses the address that we were given";
  if (client.current() == state::checking)
    return "we have one, and are checking that nobody else uses it";
  if (now.advertises != before.advertises)
    return "a server offers an address, but does not give it";
  if (now.ignored != before.ignored)
    return "a server answers, but has no address for us";
  return "no server answers";
}
```

There is no event for "now you may use it", so waiting is looking, four times a second.
These functions know only of an address from a DHCPv6 server. Where machines make their
own, ask the stack, as the program under "Testing your program" does:

<!-- example: examples/address_watch6.hpp#wait -->
```cpp
// Whether the machine has an address that it may use. While the client is still checking that
// no neighbor uses it, it may not.
template <class Client>
bool has_address(const Client& client) {
  return client.bound() && client.current() != vtr::dhcp6::state::checking;
}

// Waits until has_address() is `wanted`; false when `limit` came first.
template <class Client>
vtr::task<bool> wait_for_address(const Client& client, vtr::exec::executor& loop,
                                 vtr::time::duration limit, bool wanted = true) {
  const vtr::time::instant end = loop.now() + limit;
  while (has_address(client) != wanted) {
    if (loop.now() >= end)
      co_return false;
    co_await loop.sleep_for(vtr::time::milliseconds(250)); // the client has no event for it
  }
  co_return true;
}
```

This task runs beside the client. It compares with what the client had counted when it
began to look for an address, for the counters never go back:

<!-- example: examples/dhcp6_watch.cpp#report -->
```cpp
// Tells of each address that comes or goes, and without one, why: after 15 s, and then every
// ten minutes.
template <class Client>
vtr::task<void> report(const Client& client, small_office6& office, io::cancel_source& stop) {
  using vtr::time::seconds;
  while (true) {
    const dhcp6::client_stats before = client.stats();
    vtr::time::duration patience = seconds(15);
    while (!co_await wait_for_address(client, office.loop, patience)) {
      std::printf("%6.0f s: %s\n", office.seconds(), why_no_address(before, client));
      patience = seconds(600);
    }

    char text[48] = {};
    io::format(client.current_lease().address, text);
    std::printf("%6.0f s: the address is %s\n", office.seconds(), text);

    if (!co_await wait_for_address(client, office.loop, seconds(4000), false)) {
      stop.request_cancel(); // enough for this program; yours goes on
      co_return;
    }
    std::printf("%6.0f s: the address is gone\n", office.seconds());
  }
}
```

Here it meets one bad network after the other. Unless the line says otherwise, the trouble
ends after 100 seconds:

<!-- output: examples/dhcp6_watch.out -->
```text
an honest server
     6 s: the address is 2001:db8::50
a router that does not speak of DHCPv6
    15 s: no router has told us to ask for one
   104 s: the address is 2001:db8::50
a router that speaks of the name servers alone
    15 s: the router has told us to ask for the name servers alone
   104 s: the address is 2001:db8::50
a silent server
    15 s: no server answers
   146 s: the address is 2001:db8::50
a server without addresses
    15 s: a server answers, but has no address for us
   146 s: the address is 2001:db8::50
a server that stops after its offer
    15 s: a server offers an address, but does not give it
   104 s: the address is 2001:db8::50
an address in use already
    15 s: another machine uses the address that we were given
    20 s: the address is 2001:db8::51
no buffer free on this machine
    15 s: this machine has no buffer free
   146 s: the address is 2001:db8::50
a server that dies after a minute, for 4000 s
     6 s: the address is 2001:db8::50
  3604 s: the address is gone
  3619 s: no server answers
  4098 s: the address is 2001:db8::50
```

| It says | Then look at |
|---|---|
| no router has told us to ask for one | the router: either there is none, or it has nothing to say about DHCPv6, and then the machine makes its own address. This is the usual case, and no fault |
| the router has told us to ask for the name servers alone | nothing: here too the machine makes its own address |
| no server answers | the cable first: the client cannot tell a dead cable from a dead server, and your card's driver can. Then the server, or the router that should pass the question on to it |
| a server answers, but has no address for us | the server: it has given all away, or offers one that no machine may have |
| a server offers an address, but does not give it | the server: it is overloaded, or its answers get lost |
| another machine uses the address that we were given | who has it: often someone typed it in by hand. The client asks for another one |
| this machine has no buffer free | your program: who holds the buffers? One is enough for the client |

If one trouble follows another, it names one that was there since the address went, and
not always the last.

## Know what it costs

[`dhcp6_cost.cpp`](examples/dhcp6_cost.cpp) counts everything that the client takes in two
hours, in frames of a coroutine that runs it, `yours`:

<!-- example: examples/dhcp6_cost.cpp#yours -->
```cpp
// Your coroutine, which runs the client.
vtr::task<void> yours(std::allocator_arg_t, my_frames&, client_type& client,
                      io::cancel_token stop) {
  co_await client.run(stop);
}
```

<!-- example: examples/dhcp6_cost.cpp#frames -->
```cpp
my_frames frames;
client_type client(*socket, office.loop, host, office.machine.mac(), buffers,
                   {.seed = vtr::random::key{1, 2}}, frames);
```

With GCC 14 in this repository's debug build:

<!-- output: examples/dhcp6_cost.gcc.out -->
```text
the client: 712 bytes
frames:     at most 7064 bytes at once
buffers:    at most 1 of 2048 bytes at once
renewals:   1
```

Clang 20 in its optimized one:

<!-- output: examples/dhcp6_cost.clang.out -->
```text
the client: 712 bytes
frames:     at most 30728 bytes at once
buffers:    at most 1 of 2048 bytes at once
renewals:   1
```

- **Where is it allocating?** Only for coroutine frames, from the default pool, or from an
  allocator of your own as here.
- **Thirty kilobytes, with Clang?** Yes, for as long as the client runs. Clang puts the
  frames of all that the client may do into one, side by side, though it does one thing at
  a time. On a small machine, count with it.
- **How many buffers?** One, while it sends or waits for an answer. Between two renewals
  it holds none. An answer may fill a packet, so let the pool have buffers of 2048 bytes,
  as here.
- **How much traffic?** Two messages for each renewal. A machine that finds no server asks
  ever more seldom, in the end about once an hour.

## When it goes wrong

No network makes the client throw, and `run` does not give up. Only memory that runs out
for its coroutine frames ends it, with `vtr::out_of_space`. What changes is whether the
machine has an address. [`dhcp6_losses.cpp`](examples/dhcp6_losses.cpp) makes trouble for
a machine that has one:

<!-- output: examples/dhcp6_losses.out -->
```text
the server
     6 s: 2001:db8::50
    60 s: (the server dies)
 10060 s: (it is back, in time)
 20060 s: (it dies again)
 32234 s: no address
 48860 s: (it is back, eight hours later)
 50945 s: 2001:db8::50
 58860 s: (the machine is switched off)
the server takes the address back
     6 s: 2001:db8::50
    60 s: (the server wants the address back)
  3604 s: no address
  3608 s: 2001:db8::51
  5060 s: (the machine is switched off)
the router
     6 s: 2001:db8::50
    60 s: (the router does not speak of DHCPv6 any more)
 10060 s: (the machine is switched off)
the cable
     6 s: 2001:db8::50
    60 s: (the cable is out)
   120 s: (it is in again, on the same network)
   180 s: (it is in another network's socket)
   181 s: no address
   184 s: 2001:db8::51
   240 s: (the machine is switched off)
```

- **A dead server is no hurry.** The address is ours until the loan ends, and a server
  that is back before that renews it without a gap.
- **After a long silence it takes long.** The standard makes the pauses grow up to an
  hour, so that a building full of machines does not shout at a server that has just come
  back. Here it took 35 minutes. When someone pulls the cable and puts it back, and the
  client is told, it asks at once.
- **Tell it of the cable.** The client cannot see it. Call `client.link_changed(true)`
  when the card's driver says that the link is back. The client then asks whether its
  address is still right, and learns that it is in another network. Without the call it
  keeps an address that nobody can reach until a renewal, or the end of the loan.
- **The router's word does not end a loan.** When it stops speaking of DHCPv6, the machine
  keeps the address that it has.

## Testing your program

Your program has to do something sensible without an address, and a test can show it. This
is a coffee machine's display:

<!-- example: examples/dhcp6_app_test.cpp#code -->
```cpp
// The code under test: a coffee machine, whose display tells how to reach it. It makes coffee
// without a network too, so it does not wait for one for more than ten seconds.
struct coffee_machine {
  std::string display = "starting";

  vtr::task<void> run(vtr::net::stack& machine, vtr::exec::executor& loop, vtr::random::key secret,
                      io::cancel_token stop) {
    auto socket = vtr::net::legacy::udp6_bind(machine, dhcp6::client_port);
    if (!socket)
      co_return;
    vtr::paged_buffer_pool<> buffers{2048};
    vtr::net::dhcp6_host_adapter host(machine);
    dhcp6::client client(*socket, loop, host, machine.mac(), buffers, {.seed = secret});
    vtr::net::report_router_flags(machine, client);
    co_await vtr::when_all(client.run(stop), show(machine, loop, stop));
    machine.set_router_flags_hook(nullptr, nullptr);
  }

private:
  vtr::task<void> show(vtr::net::stack& machine, vtr::exec::executor& loop, io::cancel_token stop) {
    for (int second = 0; !stop.requested(); ++second) {
      std::string found;
      for (const auto& slot : machine.ipv6_addresses()) // from the server, or its own
        if (slot.state == vtr::net::v6::address_state::preferred && !slot.address.is_link_local()) {
          char text[48] = {};
          io::format(slot.address, text);
          found = std::string("http://[") + text + "]";
        }
      if (!found.empty())
        display = found;
      else if (second >= 10)
        display = "coffee only";
      (void)co_await loop.sleep_for(vtr::time::seconds(1), stop);
    }
  }
};
```

It gets the stack and the loop from outside, and that is all that a test needs. The office
has the same two, a router, a server with a list of bad habits, and a clock that jumps to
where something happens:

<!-- example: examples/dhcp6_app_test.cpp#test -->
```cpp
// What the display says after each of these many seconds, while the server is of this manner
// for the first minute, and then an honest one.
vtr::task<void> look(small_office6& office, coffee_machine& machine, io::cancel_source& stop) {
  for (const int seconds : {1, 11, 48, 90}) {
    co_await office.loop.sleep_for(vtr::time::seconds(seconds));
    std::printf("%6.0f s: %s\n", office.seconds(), machine.display.c_str());
    if (office.seconds() >= 60)
      office.server.now = manner::honest;
  }
  stop.request_cancel();
}

vtr::task<void> both(small_office6& office, coffee_machine& machine, io::cancel_source& stop) {
  co_await vtr::when_all(
      machine.run(office.machine, office.loop, vtr::random::key{1, 2}, stop.token()),
      look(office, machine, stop));
}

bool test(const char* what, manner of_the_server, bool own_addresses = false) {
  std::printf("%s\n", what);
  small_office6 office;
  office.server.now = of_the_server;
  office.managed = !own_addresses;
  office.own_addresses = own_addresses;
  coffee_machine machine;
  io::cancel_source stop;
  return office.run(both(office, machine, stop));
}
```

<!-- example: examples/dhcp6_app_test.cpp#cases -->
```cpp
bool ran = test("an honest server:", manner::honest);
ran &= test("a server without addresses at first:", manner::has_none);
ran &= test("a network whose machines make their own:", manner::honest, true);
```

<!-- output: examples/dhcp6_app_test.out -->
```text
an honest server:
     1 s: starting
    12 s: http://[2001:db8::50]
    60 s: http://[2001:db8::50]
   150 s: http://[2001:db8::50]
a server without addresses at first:
     1 s: starting
    12 s: coffee only
    60 s: coffee only
   150 s: http://[2001:db8::50]
a network whose machines make their own:
     1 s: starting
    12 s: http://[2001:db8:0:1:5aa2:f4fd:28fd:e426]
    60 s: http://[2001:db8:0:1:5aa2:f4fd:28fd:e426]
   150 s: http://[2001:db8:0:1:5aa2:f4fd:28fd:e426]
```

The display asks the stack for an address, and not the client, and so it is right in the
last network too, where the machine makes its own and the client has nothing to do. An
address that is `preferred` has been checked. One that is `deprecated` still works, but
its time is running out, so do not show it to anybody new; one that is `tentative` or
`duplicate` must not be used. A link-local one, which every machine has,
would be of use to the neighbors only.

Copy [`small_office6.hpp`](examples/small_office6.hpp) into your tests.
`office.server.now` is `honest`, `silent`, `has_none`, `stops_short`, `withdraws` or
`elsewhere`, all explained in the file, and you can change it while the test runs, as well
as `office.server.valid_seconds`. `office.managed` (`true` unless you change it),
`office.other` and `office.own_addresses` (`false`) are what the router says two seconds
after the start, and `office.router_says(for_address, for_rest)` has it speak
again. `office.run` is `false` when your program is not done within a day. With the same
seed, every run is the same. Do not let that server answer real machines: it keeps no list
of them.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The client does what the router says and comes through each of the troubles above without
help. What is missing is between it and your program, which learns of an address by
looking for it, and, on a small machine, thirty kilobytes.

- `co_await loop.sleep_for(vtr::time::milliseconds(250)); // the client has no event for it`
  breaks 4: `bind` comes before the address may be used, and nothing comes when it may.
  Wanted: `co_await client.wait_for_address(vtr::time::seconds(15))`.
- `const char* why_no_address(const vtr::dhcp6::client_stats& before, const Client& client) {`
  breaks 4: the client knows best what it met last, and leaves you to compare counters.
  Wanted: `dhcp6::describe(client.last_trouble())`.
- `std::printf("frames:     at most %zu bytes at once\n", frames.peak);` breaks 2: it
  prints 30,728 where the client does one thing at a time, and the largest of them needs
  half. Wanted: the frames share their place, as the client's design has it.
- `return "a server answers, but has no address for us";` breaks 2: a server that has none
  left, one that offers a bad one and a message to someone else count as the same. Wanted:
  `client.stats().no_addresses`.
- `return "no server answers";` breaks 2: a question that could not be sent is not
  counted. Wanted: `client.stats().send_errors`.
- `machine.set_router_flags_hook(nullptr, nullptr); // the client ends here, the machine goes on`
  breaks 2: whoever forgets this line leaves the stack a pointer to a client that is gone.
  Wanted: `vtr::net::router_flags_report flags(machine, client);`, which ends by itself.
- `auto socket = vtr::net::legacy::udp6_bind(machine, dhcp6::client_port);` breaks 1: the
  socket of a client that needs just this one, on just this port, from a namespace called
  `legacy`. Wanted:
  `dhcp6::client client(machine, loop, host, buffers, {.seed = secret});`.
- `struct small_server6 {` breaks 4: a test needs a server and a router, and has to write
  their messages byte by byte. Wanted: `dhcp6::testing::server`.
- "stored leases across restarts" breaks 4: after a power cut the machine asks for any
  address, and takes the one that the server picks. Wanted: `dhcp`'s `lease_store`.
- Held by the release check: `vtr/dhcp6/dhcp6.hpp other_config`.
- Held by the release check: `vtr/dhcp6/dhcp6.hpp config`.
