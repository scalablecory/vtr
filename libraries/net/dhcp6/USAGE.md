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
#include <optional>
#include <vtr/dhcp6/dhcp6.hpp>
#include <vtr/exec/when_all.hpp>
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
      : dhcp6_host_adapter(machine), machine_(&machine), loop_(&loop) {}
  // Leaves the machine without the client, and without an address that nobody renews.
  ~telling_host() {
    machine_->set_router_flags_hook(nullptr, nullptr); // report_router_flags set it
    if (lease_)
      unbind(dhcp6::lease(*lease_)); // the client ended by an exception
  }

  // We were given an address, or may keep the one we have for longer.
  void bind(const dhcp6::lease& lease) noexcept {
    dhcp6_host_adapter::bind(lease);
    lease_ = lease;
    char address[48] = {}, dns[48] = "none";
    io::format(lease.address, address);
    if (!this->dns().empty())
      dns[io::format(this->dns()[0], dns)] = '\0'; // format writes no end of its own
    std::printf("%5.0f s: %s for %u s, name server %s\n", seconds(), address, lease.valid, dns);
  }
  // The address is no longer ours.
  void unbind(const dhcp6::lease& lease) noexcept {
    dhcp6_host_adapter::unbind(lease);
    lease_.reset();
    std::printf("%5.0f s: no address\n", seconds());
  }

private:
  [[nodiscard]] double seconds() const { return static_cast<double>(loop_->now().ns) * 1e-9; }
  vtr::net::stack* machine_;
  vtr::exec::executor* loop_;
  std::optional<dhcp6::lease> lease_;
};

// The program's own work. The client works beside it, until `stop`.
vtr::task<void> work(vtr::exec::executor& loop, io::cancel_source& stop) {
  (void)co_await loop.sleep_for(vtr::time::seconds(7200), stop.token());
  stop.request_cancel();
}

vtr::task<void> machine_life(vtr::net::stack& machine, vtr::exec::executor& loop,
                             vtr::random::key secret) {
  auto socket = vtr::net::legacy::udp6_bind(machine, dhcp6::client_port);
  if (!socket) {
    std::puts("the network stack has no IPv6, or another part of the program has the port");
    co_return;
  }
  vtr::paged_buffer_pool<> buffers{2048};
  telling_host host(machine, loop); // before the client, so that it goes after it
  dhcp6::client client(*socket, loop, host, machine.mac(), buffers, {.seed = secret});
  vtr::net::report_router_flags(machine, client);

  io::cancel_source stop; // when one of the two ends by an exception, this stops the other
  co_await vtr::exec::when_all(stop, client.run(stop.token()), work(loop, stop));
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
- **`report_router_flags`** wakes the client when the router changes its mind. For that
  the stack keeps a pointer to the client. The host's destructor takes it back, which
  matters when the stack lives longer than the client.
- **`run` works until you cancel its token.** Then it gives the address back, which takes
  a tenth of a second. Let it end before you destroy the client.
- **`exec::when_all`** runs the client and your program side by side. When one of them
  ends by an exception, it stops the other. The plain `vtr::when_all` would let the
  program go on for its two hours without a client.
- **The seed** makes the client's numbers hard to guess. Take it from the machine's
  entropy, and never a constant outside a test.

The server knows a machine by its hardware address. In an image, the stack stands on your
network card's driver, and `machine_life` stays as it is.
[`native_ipv6.hpp`](../../../platforms/web-host/common/include/vtr/web_host/native_ipv6.hpp)
of this repository's web host does it. Link `vtr::dhcp6` and
`vtr::netstack`; for the office of this page also `vtr::simulation`.

**A stack has no IPv6 until you ask for it.** Set `stack_limits::ipv6_addresses`, which is
0 by default, to the number of addresses that it may have: one for the neighbors only,
one for each network of which the router tells, and one for the DHCPv6 server. Four is
what the office has. Without any, the program above says so and ends. With too few there
is no room for the server's address: the client refuses it as if a neighbor had it, asks
for the next, and refuses that too.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Only the name servers

The same client serves a network whose machines make their own addresses: it asks for the
name servers alone when the router says so. They come to the host's `configure`. With an
address too, it is called before each `bind`, that of a renewal included. When the router
says nothing of DHCPv6, the client does not ask, and `configure` is never called. The
host of this example derives from `tidy_host`, which is shown under "When it goes wrong":

<!-- example: examples/dhcp6_names.cpp#host -->
```cpp
// Hands the name servers to `resolver`, a dns::resolver over IPv6 for instance. That forgets
// all answers when it is given servers, so it gets them all in one call, and only new ones.
template <class Resolver>
class name_server_host : public tidy_host {
public:
  name_server_host(vtr::net::stack& machine, Resolver& resolver)
      : tidy_host(machine), resolver_(&resolver) {}

  void configure(const dhcp6::other_config& settings) noexcept {
    tidy_host::configure(settings);
    std::array<io::ipv6_endpoint, dhcp6::max_dns_servers> servers{};
    std::ranges::transform(dns(), servers.begin(),
                           [](const io::ipv6_address& a) { return io::ipv6_endpoint{a, 53}; });
    if (dns().empty() || servers == known_)
      return; // a server that names none takes away none
    known_ = servers;
    resolver_->set_servers(std::span(servers).first(dns().size()));
  }

private:
  Resolver* resolver_;
  std::array<io::ipv6_endpoint, dhcp6::max_dns_servers> known_{};
};
```

<!-- output: examples/dhcp6_names.out -->
```text
     3 s: ask for names: 2001:db8::53 2001:db8::54
100000 s: (the network gets a third name server)
172804 s: ask for names: 2001:db8::53 2001:db8::54 2001:db8::55
200000 s: (its server names none any more)
```

It asks again after a day, or when the server wants it to, but never sooner than after ten
minutes. `host.dns()` has the servers of the last answer at any time, three at most. It
keeps them when the server is gone, but is empty after an answer that names none, as the
last one here. The resolver above keeps what it has.

## Know why there is no address

The client goes on trying by itself, for as long as it runs. What it does now, and what it
has counted, say what is wrong. The counters never go back, so compare with a moment that
is not long past. But the client may pause for more than an hour between two questions,
and it does not count them, so `trouble_log` repeats the last thing that it knows until
there is news, or until the silence is longer than any pause:

<!-- example: examples/address_watch6.hpp#why -->
```cpp
// Says why there is no address. Make one where the wait begins, and ask it now and then.
template <class Client>
class trouble_log {
public:
  trouble_log(const Client& client, vtr::exec::executor& loop)
      : client_(&client), loop_(&loop), before_(client.stats()), since_(loop.now()) {}

  const char* why() {
    using vtr::dhcp6::state;
    if (client_->current() == state::idle)
      return "no router has told us to ask for one";
    if (client_->current() == state::information)
      return "the router has told us to ask for the name servers alone";
    const char* news = met();
    // The client may pause for 66 minutes. Only silence that is longer means anything.
    if (news == nullptr && loop_->now() - since_ > vtr::time::seconds(4000))
      news = "no server answers";
    if (news != nullptr) {
      last_ = news;
      before_ = client_->stats();
      since_ = loop_->now();
    }
    return last_;
  }

private:
  // What the client has met since the last news; null for nothing.
  const char* met() const {
    using stats = vtr::dhcp6::client_stats;
    using vtr::dhcp6::state;
    const auto more = [this](auto count) { return client_->stats().*count != before_.*count; };
    if (more(&stats::receive_no_buffer))
      return "this machine has no buffer free";
    if (more(&stats::receive_errors))
      return "this machine's network stack fails to receive";
    if (more(&stats::declines))
      return "a neighbor has the address, or our stack has no room for it";
    if (client_->current() == state::checking)
      return "we have one, and are checking that nobody else uses it";
    if (more(&stats::advertises) || client_->current() == state::requesting)
      return "a server offers an address, but does not give it";
    if (more(&stats::ignored))
      return "a server answers, but has no address for us";
    return nullptr;
  }
  const Client* client_;
  vtr::exec::executor* loop_;
  vtr::dhcp6::client_stats before_;
  vtr::time::instant since_;
  const char* last_ = "no server has answered yet";
};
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

// Waits until has_address() is `wanted`; false when `limit` or `stop` came first.
template <class Client>
vtr::task<bool> wait_for_address(const Client& client, vtr::exec::executor& loop,
                                 vtr::time::duration limit, vtr::io::cancel_token stop,
                                 bool wanted = true) {
  const vtr::time::instant end = loop.now() + limit;
  while (has_address(client) != wanted) {
    if (loop.now() >= end || stop.requested())
      co_return false;
    (void)co_await loop.sleep_for(vtr::time::milliseconds(250), stop); // there is no event for it
  }
  co_return true;
}
```

This task runs beside the client, in the list of `exec::when_all`, as `work` did above:

<!-- example: examples/dhcp6_watch.cpp#report -->
```cpp
// Tells of each address that comes or goes, and without one, why: after 15 s, and then every
// ten minutes.
template <class Client>
vtr::task<void> report(const Client& client, vtr::exec::executor& loop, io::cancel_token stop) {
  using vtr::time::seconds;
  const auto say = [&loop](const char* what, const char* which = "") {
    std::printf("%6.0f s: %s%s\n", static_cast<double>(loop.now().ns) * 1e-9, what, which);
  };
  while (!stop.requested()) {
    trouble_log trouble(client, loop);
    vtr::time::duration patience = seconds(15);
    while (!co_await wait_for_address(client, loop, patience, stop)) {
      if (stop.requested())
        co_return;
      say(trouble.why());
      patience = seconds(600);
    }
    char text[48] = {};
    io::format(client.current_lease().address, text);
    say("the address is ", text);

    while (has_address(client) && !stop.requested())
      (void)co_await wait_for_address(client, loop, seconds(3600), stop, false);
    if (!stop.requested())
      say("the address is gone");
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
    15 s: no server has answered yet
   146 s: the address is 2001:db8::50
a server without addresses
    15 s: a server answers, but has no address for us
   146 s: the address is 2001:db8::50
a server that stops after its offer
    15 s: a server offers an address, but does not give it
   104 s: the address is 2001:db8::50
an address in use already
    15 s: a neighbor has the address, or our stack has no room for it
    20 s: the address is 2001:db8::51
no buffer free on this machine
    15 s: this machine has no buffer free
   146 s: the address is 2001:db8::50
a server that dies after a minute, for 4000 s
     6 s: the address is 2001:db8::50
  3604 s: the address is gone
  3619 s: no server has answered yet
  4098 s: the address is 2001:db8::50
a server without addresses, and after 100 s silent for 5000
    15 s: a server answers, but has no address for us
   615 s: a server answers, but has no address for us
  1215 s: a server answers, but has no address for us
  1815 s: a server answers, but has no address for us
  2415 s: a server answers, but has no address for us
  3015 s: a server answers, but has no address for us
  3615 s: a server answers, but has no address for us
  4215 s: a server answers, but has no address for us
  4815 s: no server answers
  5415 s: no server answers
  6015 s: no server answers
  6615 s: no server answers
  7215 s: no server answers
  7815 s: no server answers
  8415 s: no server answers
  8744 s: the address is 2001:db8::50
```

| It says | Then look at |
|---|---|
| no router has told us to ask for one | whether the machine has made an address of its own, as under "Testing your program". If so, the router has nothing to say about DHCPv6: the usual case, and no fault. If not, the cable, and whether there is a router at all; or the client does not run yet |
| the router has told us to ask for the name servers alone | nothing: here too the machine makes its own address |
| no server has answered yet | nothing in the first seconds. Later the same as in the next line |
| no server answers | the cable first: the client cannot tell a dead cable from a dead server, and your card's driver can. Then the server, or the router that should pass the question on to it. A question that this machine did not send looks the same: buffers under 310 bytes, or a network card that refuses it |
| a server answers, but has no address for us | the server: it has given all away, or offers one that no machine may have |
| a server offers an address, but does not give it | the server: it is overloaded, or its answers get lost |
| we have one, and are checking that nobody else uses it | nothing: it takes two seconds |
| a neighbor has the address, or our stack has no room for it | the client cannot tell the two apart. Count `machine.ipv6_addresses()`: if all have an address, raise `stack_limits::ipv6_addresses`. If not, look who has it: often someone typed it in by hand. The client asks for another one |
| this machine has no buffer free | your program: who holds the buffers? One is enough for the client |
| this machine's network stack fails to receive | your program: whether it has closed the client's socket or the stack |

The answer can be old, by a little more than an hour at most. In the last case the server
was silent from 100 seconds on, and until 4215 it is said to have no address.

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
  allocator of your own as here. The numbers are of these two hours, in which nothing went
  wrong: they are what it took, and no upper limit.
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
for its coroutine frames ends it, with `vtr::out_of_space`. The client then does not call
`unbind`, and nobody renews the address. So the host takes it from the stack when it goes,
as the first program's does. This one has no more than that, for you to derive from:

<!-- example: examples/address_watch6.hpp#host -->
```cpp
// Gives each address to the machine's network stack. Make it before the client: it goes after
// the client then, and leaves the stack without either.
class tidy_host : public vtr::net::dhcp6_host_adapter {
public:
  explicit tidy_host(vtr::net::stack& machine) : dhcp6_host_adapter(machine), machine_(&machine) {}
  tidy_host(const tidy_host&) = delete;
  tidy_host& operator=(const tidy_host&) = delete;
  ~tidy_host() {
    machine_->set_router_flags_hook(nullptr, nullptr); // report_router_flags set it
    if (lease_)
      dhcp6_host_adapter::unbind(*lease_); // the client ended by an exception
  }
  void bind(const vtr::dhcp6::lease& lease) noexcept {
    dhcp6_host_adapter::bind(lease);
    lease_ = lease;
  }
  void unbind(const vtr::dhcp6::lease& lease) noexcept {
    dhcp6_host_adapter::unbind(lease);
    lease_.reset();
  }

private:
  vtr::net::stack* machine_;
  std::optional<vtr::dhcp6::lease> lease_;
};
```

`exec::when_all` ends the rest and throws on. Catch it around `machine_life`, wait a
little, and call that again.

All else changes only whether the machine has an address.
[`dhcp6_losses.cpp`](examples/dhcp6_losses.cpp) makes trouble for a machine that has one:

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
the machine is carried away
     6 s: 2001:db8::50
    60 s: (it is in the socket of a network whose server says nothing to its address)
   660 s: (it still has the old address, which is of no use here)
   660 s: (the machine is switched off)
```

- **A dead server is no hurry.** The address is ours until the loan ends. The client asks
  on, in the end every ten or eleven minutes, so a server that is back a quarter of an
  hour before the end renews the loan without a gap.
- **After a long silence it takes long.** The standard makes the pauses grow up to an
  hour, so that a building full of machines does not shout at a server that has just come
  back. Here it took 35 minutes. When someone pulls the cable and puts it back, and the
  client is told, it asks at once.
- **Tell it of the cable.** The client cannot see it. Call `client.link_changed(true)`
  when the card's driver says that the link is back. The client then asks whether its
  address is still right, and gives it up when a server says no. Without the call it asks
  at the next renewal.
- **The router's word does not end a loan.** When it stops speaking of DHCPv6, the machine
  keeps the address that it has.
- **A server that has lost its records** may answer a renewal with another address. The
  client takes it at once, and `has_address` above is true before the stack has asked the
  neighbors. The stack's own list, as in the next section, is right here too.
- **Silence is not a no.** The server of another network may say nothing to an address
  that it does not know, as in the last case. The client cannot tell this from its own
  server being dead, and keeps the old address until the loan ends. A machine that is
  carried about does better with a new client in each network:

<!-- example: examples/dhcp6_moved.cpp#carried -->
```cpp
// The client of a machine that is carried about. Call moved() when the link is back: that ends
// the client with its address, and a new one asks for another.
class carried_client {
public:
  vtr::task<void> run(vtr::net::stack& machine, vtr::exec::executor& loop, vtr::random::key secret,
                      io::cancel_token stop) {
    auto socket = vtr::net::legacy::udp6_bind(machine, dhcp6::client_port);
    if (!socket)
      co_return;
    vtr::paged_buffer_pool<> buffers{2048};
    tidy_host host(machine);
    const forget_at_end end{this};
    while (!stop.requested()) {
      io::linked_cancel_source here(stop);
      here_ = &here.source();
      dhcp6::client client(*socket, loop, host, machine.mac(), buffers, {.seed = secret});
      ++secret.k1; // other numbers for the next one
      vtr::net::report_router_flags(machine, client);
      co_await client.run(here.token());
    }
  }
  void moved() noexcept {
    if (here_ != nullptr)
      here_->request_cancel();
  }

private:
  struct forget_at_end {
    carried_client* self;
    ~forget_at_end() { self->here_ = nullptr; }
  };
  io::cancel_source* here_ = nullptr; // ends the client that runs now
};
```

Call `moved()` when the link is back, in place of `link_changed`. It costs the open
connections each time:

<!-- output: examples/dhcp6_moved.out -->
```text
  60 s: the first network            its address: 2001:db8::50
  61 s: just moved                   its address: none
  70 s: ten seconds later            its address: 2001:db8::77
  70 s: switched off                 its address: none
```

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
    tidy_host host(machine);
    dhcp6::client client(*socket, loop, host, machine.mac(), buffers, {.seed = secret});
    vtr::net::report_router_flags(machine, client);
    io::linked_cancel_source both(stop); // or when one of the two ends by an exception
    co_await vtr::exec::when_all(both.source(), client.run(both.token()),
                                 show(machine, loop, both.token()));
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
    display = "coffee only"; // the client gives the address back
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
  const bool ran = office.run(both(office, machine, stop));
  std::printf("   at the end: %s\n", machine.display.c_str());
  return ran;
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
   at the end: coffee only
a server without addresses at first:
     1 s: starting
    12 s: coffee only
    60 s: coffee only
   150 s: http://[2001:db8::50]
   at the end: coffee only
a network whose machines make their own:
     1 s: starting
    12 s: http://[2001:db8:0:1:5aa2:f4fd:28fd:e426]
    60 s: http://[2001:db8:0:1:5aa2:f4fd:28fd:e426]
   150 s: http://[2001:db8:0:1:5aa2:f4fd:28fd:e426]
   at the end: coffee only
```

The display asks the stack for an address, and not the client, and so it is right in the
last network too, where the machine makes its own and the client has nothing to do. An
address that is `preferred` has been checked. One that is `deprecated` still works, but
its time is running out, so do not show it to anybody new; one that is `tentative` or
`duplicate` must not be used. A link-local one, which every machine has,
would be of use to the neighbors only.

Copy [`small_office6.hpp`](examples/small_office6.hpp) into your tests.
`office.server.now` is `honest`, `silent`, `has_none`, `stops_short`, `withdraws`,
`elsewhere` or `tongue_tied`, all explained in the file, and you can change it while the
test runs, as well as `office.server.valid_seconds` and `name_servers`. `office.managed`
(`true` unless you change it), `office.other` and `office.own_addresses` (`false`) are
what the router says two seconds after the start, and
`office.router_says(for_address, for_rest)` has it speak again. `office.run` is `false`
when your program is not done within a day. With the same seed, every run is the same. Do
not let that server answer real machines: it keeps no list of them.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The client does what the router says and comes through each of the troubles above without
help. What is missing is between it and your program, which learns of an address by
looking for it, and, on a small machine, thirty kilobytes.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `(void)co_await loop.sleep_for(vtr::time::milliseconds(250), stop); // there is no event for it`
  breaks 4: `bind` comes before the address may be used, and nothing comes when it may.
  Wanted: `co_await client.wait_for_address(vtr::time::seconds(15))`.
- `class trouble_log {` breaks 4: the client knows best what it met last and when it
  asked, and leaves you to compare counters. Wanted:
  `dhcp6::describe(client.last_trouble())`.
- `std::printf("frames:     at most %zu bytes at once\n", frames.peak);` breaks 2: it
  prints 30,728, though the client does one thing at a time. Wanted: the frames share
  their place, as the client's design has it.
- `return "a neighbor has the address, or our stack has no room for it";` breaks 2: a full
  address table looks like a neighbor, and each address of the server is refused in turn.
  Wanted: a count of its own, and no refusal sent.
- `class carried_client {` breaks 4: a machine that moves needs a class to be rid of its
  old address. Wanted: `client.start_over()`.
- `return "a server answers, but has no address for us";` breaks 2: a server that has none
  left, one that offers a bad one and a message to someone else count as the same. Wanted:
  `client.stats().no_addresses`.
- `news = "no server answers";` breaks 2: a question that could not be sent is not
  counted, a buffer that is too short included. Wanted: `client.stats().send_errors`.
- `machine_->set_router_flags_hook(nullptr, nullptr); // report_router_flags set it`
  breaks 2: whoever forgets this line leaves the stack a pointer to a client that is gone.
  Wanted: `vtr::net::router_flags_report flags(machine, client);`, which ends by itself.
- `dhcp6_host_adapter::unbind(*lease_); // the client ended by an exception` breaks 2: the
  address outlives the client that renews it. Wanted: `run` calls `unbind` before it
  throws.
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
