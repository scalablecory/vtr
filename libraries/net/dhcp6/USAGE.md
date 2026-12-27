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

**You probably want [`net-config`](../net-config/USAGE.md#ipv6-and-which-name-servers-to-ask),**
which has this client inside: one object that a program can ask to wait until the address
may be used, and why there is none. This page is about the client itself.

It believes whoever answers: DHCPv6 has no passwords here, so anyone on the same cable can
give your machine an address and a name server of their choice. Let TLS tell you whom you
talk to.

## A first program

A machine gets its address from a real DHCPv6 server on your Linux PC, `dnsmasq`, which
also speaks for the router. The machine is this program, and your PC is its board,
[`desk::board`](../../../hal/linux/desk-board/USAGE.md). Its network cable is a TAP
device, a network interface of Linux on one side and on the other a file through which the
program sends and gets whole frames, as a network card would.

<!-- example: examples/dhcp6_first.cpp -->
```cpp
// A machine in a network that gives IPv6 addresses out by DHCPv6 asks for one, keeps it until
// Ctrl-C and gives it back. The network is Linux, with a router's advertisements and a DHCPv6
// server, at the other end of the TAP device tap0.
#include <cstdio>
#include <vtr/desk/board.hpp>
#include <vtr/dhcp6/dhcp6.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/net/device.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

namespace dhcp6 = vtr::dhcp6;
namespace io = vtr::io;

// Gives each address to the machine's network stack, and tells of it.
struct telling_host : vtr::net::dhcp6_host_adapter {
  explicit telling_host(vtr::net::stack& stack) : dhcp6_host_adapter(stack), machine(&stack) {}
  telling_host(const telling_host&) = delete;
  telling_host& operator=(const telling_host&) = delete;
  ~telling_host() { machine->set_router_flags_hook(nullptr, nullptr); } // see below
  // We were given an address, or may keep the one that we have for longer.
  void bind(const dhcp6::lease& lease) noexcept {
    dhcp6_host_adapter::bind(lease);
    std::printf("this machine is %s for %u s\n", io::text(lease.address).c_str(), lease.valid);
    for (const io::ipv6_address& server : dns())
      std::printf("  names: %s\n", io::text(server).c_str());
    std::fflush(stdout);
  }
  // The address is no longer ours.
  void unbind(const dhcp6::lease& lease) noexcept {
    dhcp6_host_adapter::unbind(lease);
    std::puts("this machine has no address");
    std::fflush(stdout);
  }
  vtr::net::stack* machine;
};

vtr::task<int> machine_life(vtr::net::stack& machine, vtr::exec::executor& loop,
                            vtr::random::key secret, io::cancel_token stop) {
  auto socket = vtr::net::legacy::udp6_bind(machine, dhcp6::client_port);
  if (!socket) {
    std::puts("the network stack has no IPv6, or another part of the program has the port");
    co_return 1;
  }
  vtr::paged_buffer_pool<> buffers{2048};
  telling_host host(machine);
  dhcp6::client client(*socket, loop, host, machine.mac(), buffers, {.seed = secret});
  // When the router says something new: the stack tells the client, until the host goes.
  vtr::net::report_router_flags(machine, client);

  co_await client.run(stop); // and your program beside it, in a vtr::exec::when_all
  co_return 0;
}

int main() try {
  // In an image, your board's card, clock and entropy are in the place of these.
  vtr::desk::board board("tap0");
  vtr::paged_buffer_pool<> frames{2048};
  auto card = board.make_card(frames);
  const auto secret = [&] { return vtr::random::make_key(board.entropy()); };

  // The machine: a network stack on the card, and a loop that gives it what the card receives.
  // It has the address that every one gives itself for its neighbors alone, and room for three.
  vtr::net::protocol_stack<vtr::net::stack_protocols{.tcp = false, .ipv6 = true}> machine(
      {.secret = secret(), .mac = card.mac()},
      {.connections = 0, .listeners = 0, .ipv6_addresses = 4},
      {.stable_secret = secret(), .reassembly = frames}, board.loop(), frames, {});
  vtr::net::attach_device(machine, card);
  io::cancel_source over;
  board.loop().spawn(vtr::net::receive_loop(machine, card, frames, over.token()));

  std::puts("waiting for a router's word");
  std::fflush(stdout);
  const int status = vtr::exec::run(board.loop(),
                                    machine_life(machine, board.loop(), secret(),
                                                 board.off()), // which Ctrl-C and `kill` request
                                    board, machine);
  over.request_cancel();
  vtr::exec::drain(board.loop(), board, machine);
  return status;
} catch (const vtr::io_failure&) {
  return 1; // there is no such device, or it is not up: the board has said so
}
```

<!-- output: examples/dhcp6_first.out -->
```text
$ unshare -rn
# ip tuntap add dev tap0 mode tap
# ip address add fd00::1/64 dev tap0
# ip link set tap0 up
# dnsmasq -d -C /dev/null -hR5 --leasefile-ro -i tap0 --enable-ra -F fd00::50,fd00::99 2> server.log &
# sleep 1
# ./dhcp6_first &
waiting for a router's word
this machine is fd00::5d for 86400 s
  names: fd00::1
# sleep 2; ping -c 1 fd00::5d
PING fd00::5d (fd00::5d) 56 data bytes
64 bytes from fd00::5d: icmp_seq=1 ttl=64 time=... ms

--- fd00::5d ping statistics ---
1 packets transmitted, 1 received, 0% packet loss, time 0ms
rtt min/avg/max/mdev = ... ms
# kill %2
this machine has no address
# grep -o DHCPRELEASE.* server.log
DHCPRELEASE(tap0) 00:03:00:01:02:d0:ac:07:ef:fc
```

The machine has its address after three to five seconds, and four more when the machine's
first question to the router gets lost: the router has to speak first, and then the client
asks. An address is a loan, here for a day. The client renews it long
before the end, and you do nothing for it.

`unshare -rn` gives one shell a network of its own, where you may do all this without
being root and where nothing reaches your real network. Your system has to allow that, and
to have `/dev/net/tun`, `io_uring`, `ip`, `dnsmasq` and `ping`. In this repository
`tools/check.py build -p linux-gcc dhcp6_first` builds the program, in
`build/linux-gcc/vtr/dhcp6`; go there first. `-C /dev/null` and `-hR` keep `dnsmasq` from
your system's settings, and `server.log` has its side of the story. `--enable-ra` makes it
the router's voice too, which says "ask for an address". It runs until you type `kill %1`,
also after you have left the shell.

- **The host** is told of each address, by `bind` and `unbind`, and tells the client what
  the router says. `vtr::net::dhcp6_host_adapter` does both for the network stack. Derive
  from it, as here, when the program wants to know too.
- **`bind` comes too early to use the address,** unlike that of `dhcp`. The stack first
  asks the neighbors for a second whether one of them has it, and the client looks at the
  answer after two, hence the `sleep 2`. See `has_address` below.
- **`report_router_flags`** tells the client what the router says, each time that it
  changes. For that the stack keeps a pointer to the client. The host here takes it back
  at its end, also when an exception ends the coroutine: make it before the client, so
  that it goes after it.
- **`run` works until you cancel its token.** Then it gives the address back, and ends as
  soon as the server has confirmed that. A server that is gone confirms nothing: the client
  then tries four times, which takes up to 19 seconds. If your program cannot wait so long,
  set `release_limit` in the client's configuration, for example to two seconds. Let `run`
  end before you destroy the client.
- **`exec::when_all`** runs the client and your program side by side, as under "Know why
  there is no address". When one of them ends by an exception, it stops the other. The
  plain `vtr::when_all` would let the program go on without a client.
- **The seed** makes the client's numbers hard to guess. Take it from the machine's
  entropy, and never a constant outside a test.

The server knows a machine by its hardware address. In an image, the stack stands on your
network card's driver, and `machine_life` stays as it is.
[`native_ipv6.hpp`](../../../platforms/web-host/common/include/vtr/web_host/native_ipv6.hpp)
of this repository's web host does it. Link `vtr::dhcp6`, `vtr::netstack` and
`vtr::executor`, and for the PC `vtr::desk-board`.

For both, IPv4 with `dhcp` and IPv6, take the `main` of this page, whose stack has the
two.

**A stack has no IPv6 until you ask for it.** Set `stack_limits::ipv6_addresses`, which is
0 by default, to the number of addresses that it may have: one for the neighbors only, one
for each network of which the router tells, and one for the DHCPv6 server. The machine
above has room for four. Without any, the program above says so and ends. With too few
there is no room for the server's address: the client gives it back, and asks again after
ten seconds.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Only the name servers

The same client serves a network whose machines make their own addresses: it asks for the
name servers alone when the router says so. They come to the host's `configure`. With an
address too, it is called before each `bind`, that of a renewal included. When the router
says nothing of DHCPv6, the client does not ask, and `configure` is never called. The
host of this example derives from `tidy_host`, a host that takes the stack's pointer back
as the one above does, and tells of nothing. It is shown under "When it goes wrong":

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
    if (more(&stats::send_no_buffer) || more(&stats::receive_no_buffer))
      return "this machine has no buffer free";
    if (more(&stats::send_short_buffer))
      return "this machine's buffers are too short";
    if (more(&stats::send_errors) || more(&stats::receive_errors))
      return "this machine's network stack fails to send or to receive";
    if (more(&stats::address_refused))
      return "this machine's network stack has no room for another address";
    if (more(&stats::declines))
      return "a neighbor has the address that we were given";
    if (client_->current() == state::checking)
      return "we have one, and are checking that nobody else uses it";
    if (more(&stats::no_addresses))
      return "a server answers, but has no address for us";
    if (more(&stats::advertises) || client_->current() == state::requesting)
      return "a server offers an address, but does not give it";
    if (more(&stats::ignored))
      return "messages come, but none that we can use";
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

This task looks for the first time after ten seconds, for a network that works may need
nine:

<!-- example: examples/address_watch6.hpp#report -->
```cpp
// Tells of each address that comes or goes, and without one, why: after 10 s, and then every
// ten minutes.
template <class Client>
vtr::task<void> report(const Client& client, vtr::exec::executor& loop,
                       vtr::io::cancel_token stop) {
  using vtr::time::seconds;
  const auto say = [&loop, began = loop.now()](const char* what, const char* which = "") {
    std::printf("%6.0f s: %s%s\n", static_cast<double>((loop.now() - began).ns) * 1e-9, what,
                which);
    std::fflush(stdout);
  };
  while (!stop.requested()) {
    trouble_log trouble(client, loop);
    vtr::time::duration patience = seconds(10);
    while (!co_await wait_for_address(client, loop, patience, stop)) {
      if (stop.requested())
        co_return;
      say(trouble.why());
      patience = seconds(600);
    }
    say("the address is ", vtr::io::text(client.current_lease().address).c_str());

    while (has_address(client) && !stop.requested())
      (void)co_await wait_for_address(client, loop, seconds(3600), stop, false);
    if (!stop.requested())
      say("the address is gone");
  }
}
```

It runs beside the client, and so does a third task, which tells the client of the cable.
`card` is anything that `io::link_change` can ask, such as this repository's network
cards; here it is the PC's TAP device. This is from
[`dhcp6_watch.cpp`](examples/dhcp6_watch.cpp), which has the includes:

<!-- example: examples/dhcp6_watch.cpp#life -->
```cpp
// Tells the client when the cable is pulled out or put in: it sees neither by itself.
template <class Client, class Card>
vtr::task<void> watch_cable(Client& client, Card& card, vtr::exec::executor& loop,
                            io::cancel_token stop) {
  while (const auto in = co_await io::link_change(card, loop, stop))
    client.link_changed(*in);
}

vtr::task<int> machine_life(vtr::net::stack& machine, auto& card, vtr::exec::executor& loop,
                            vtr::random::key secret, io::cancel_token stop) {
  auto socket = vtr::net::legacy::udp6_bind(machine, dhcp6::client_port);
  if (!socket) {
    std::puts("the network stack has no IPv6, or another part of the program has the port");
    co_return 1;
  }
  vtr::paged_buffer_pool<> buffers{2048};
  tidy_host host(machine);
  dhcp6::client client(*socket, loop, host, machine.mac(), buffers, {.seed = secret});
  vtr::net::report_router_flags(machine, client);

  io::linked_cancel_source all(stop); // or when one of the three ends by an exception
  co_await vtr::exec::when_all(all.source(), client.run(all.token()),
                               report(client, loop, all.token()),
                               watch_cable(client, card, loop, all.token()));
  co_return 0;
}
```

Three networks, each made anew, with the first lines again where `...` stands: the router
comes late, the server has no address left, and the cable leads to a network with other
addresses.

<!-- output: examples/dhcp6_watch.out -->
```text
$ unshare -rn
# ip tuntap add dev tap0 mode tap
# ip address add fd00::1/64 dev tap0
# ip link set tap0 up
# ./dhcp6_watch &
    10 s: no router has told us to ask for one
# dnsmasq -d -C /dev/null -hR5 --leasefile-ro -i tap0 --enable-ra -F fd00::50,fd00::99 2> server.log &
# sleep 1
... s: the address is fd00::5d
$ unshare -rn
...
# dnsmasq -d -C /dev/null -hR5 --leasefile-ro -i tap0 --enable-ra -F fd00::50,fd00::50 -G id:01:02,[fd00::50] 2> server.log &
# sleep 1
# ./dhcp6_watch &
    10 s: a server answers, but has no address for us
$ unshare -rn
...
# dnsmasq -d -C /dev/null -hR5 --leasefile-ro -i tap0 --enable-ra -F fd00::50,fd00::99 2> server.log &
# sleep 1
# ./dhcp6_watch &
... s: the address is fd00::5d
# kill %1
# ip address add fd01::1/64 dev tap0; ip address del fd00::1/64 dev tap0
# dnsmasq -d -C /dev/null -hR5 --leasefile-ro -i tap0 --enable-ra -F fd01::50,fd01::99 2> server.log &
# sleep 1
# ip link set tap0 carrier off; sleep 2; ip link set tap0 carrier on
... s: the address is gone
... s: the address is fd01::5d
```

- **The router comes late.** The client asks nothing before a router tells it to, so this
  is what a network without DHCPv6 looks like too. Once the router speaks, the address is
  there within seconds.
- **No address is left**, for the only one is kept for another machine. Unlike a DHCP
  server for IPv4, this one says so.
- **Other addresses.** When the cable is back the client asks whether its address is still
  right, hears no, and has a new one after a few seconds.

`carrier off` is the cable's end pulled out. `ip link set tap0 down` is the same for the
program, but Linux forgets its own address `fd00::1` then: give it again after `up`.

| It says | Then look at |
|---|---|
| no router has told us to ask for one | whether the machine has made an address of its own, as under "Testing your program". If so, the router has nothing to say about DHCPv6: the usual case, and no fault. If not, the cable, and whether there is a router at all; or the client does not run yet |
| the router has told us to ask for the name servers alone | nothing: here too the machine makes its own address |
| no server has answered yet | nothing in the first seconds. Later the same as in the next line |
| no server answers | the cable first: the client cannot tell a dead cable from a dead server, and your card's driver can. Then the server, or the router that should pass the question on to it |
| a server answers, but has no address for us | the server: it has given all away, or offers one that no machine may have |
| a server offers an address, but does not give it | the server: it is overloaded, or its answers get lost |
| we have one, and are checking that nobody else uses it | nothing: it takes two seconds |
| a neighbor has the address that we were given | who has it: often someone typed it in by hand. The client asks for another one after ten seconds |
| this machine's network stack has no room for another address | your program: raise `stack_limits::ipv6_addresses` |
| messages come, but none that we can use | the server: it answers something else than what was asked |
| this machine has no buffer free | your program: who holds the buffers? One is enough for the client |
| this machine's buffers are too short | your program: give the client a pool with buffers of 2048 bytes |
| this machine's network stack fails to send or to receive | the network card's driver, if it refuses what it should send. Then your program: whether it has closed the client's socket or the stack |

The answer can be old, by a little more than an hour at most.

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
the client: 760 bytes
frames:     at most 2544 bytes at once
buffers:    at most 1 of 2048 bytes at once
renewals:   1
```

Clang 20 in its optimized one:

<!-- output: examples/dhcp6_cost.clang.out -->
```text
the client: 760 bytes
frames:     at most 3160 bytes at once
buffers:    at most 1 of 2048 bytes at once
renewals:   1
```

- **Where is it allocating?** Only for coroutine frames, from the default pool, or from an
  allocator of your own as here. The numbers are of these two hours, in which nothing went
  wrong: they are what it took, and no upper limit.
- **How many buffers?** One, while it sends or waits for an answer. Between two renewals
  it holds none. An answer may fill a packet, so let the pool have buffers of 2048 bytes,
  as here.
- **How much traffic?** Two messages for each renewal. A machine that finds no server asks
  ever more seldom, in the end about once an hour.

## When it goes wrong

No network makes the client throw, and `run` does not give up. Only memory that runs out
for its coroutine frames ends it, with `vtr::out_of_space`. The client calls `unbind`
first, so no address stays that nobody renews. What stays is the stack's pointer to the
client, and the host takes that back when it goes, as the first program's does. This one
has no more than that, for you to derive from:

<!-- example: examples/address_watch6.hpp#host -->
```cpp
// Gives each address to the machine's network stack. Make it before the client: it goes after
// the client then, and the stack no longer tells the client.
class tidy_host : public vtr::net::dhcp6_host_adapter {
public:
  explicit tidy_host(vtr::net::stack& machine) : dhcp6_host_adapter(machine), machine_(&machine) {}
  tidy_host(const tidy_host&) = delete;
  tidy_host& operator=(const tidy_host&) = delete;
  ~tidy_host() {
    machine_->set_router_flags_hook(nullptr, nullptr); // report_router_flags set it
  }

private:
  vtr::net::stack* machine_;
};
```

`exec::when_all` ends the rest and throws on. Beside the client, `watch_cable` ends with
`vtr::io_failure` when the card itself is gone, as a USB adapter may be; the PC's TAP
device is waited for instead. Catch both in a coroutine around `machine_life`, for what
leaves the outermost one ends the program. After the first, wait a little and call
`machine_life` again; after the second there is no network to go back to.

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
   660 s: (it asks anew)
   660 s: no address
   664 s: 2001:db8::51
   720 s: (the machine is switched off)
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
  old one goes at once, and the machine has none until the new one is checked.
- **Silence is not a no.** The server of another network may say nothing to an address
  that it does not know, as in the last case. The client cannot tell this from its own
  server being dead, and keeps the old address until the loan ends. A machine that is
  carried about makes this call when the link is back, in place of `link_changed`. It
  costs the open connections each time:

<!-- example: examples/dhcp6_losses.cpp#anew -->
```cpp
client.start_over(); // forget the address, and ask for one as a new machine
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
in [`small_office6.hpp`](examples/small_office6.hpp) is a network that exists only in the
test. It has the same two, a router, a server with a list of bad habits, and a clock that
jumps to where something happens:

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

No PC has a server that stops after its offer, or time for a silence of an hour. In the
office, [`dhcp6_manners.cpp`](examples/dhcp6_manners.cpp) runs the `report` task of this
page in one bad network after the other. Unless the line says otherwise, the trouble ends
after 100 seconds:

<!-- output: examples/dhcp6_manners.out -->
```text
an honest server
     6 s: the address is 2001:db8::50
a router that does not speak of DHCPv6
    10 s: no router has told us to ask for one
   104 s: the address is 2001:db8::50
a router that speaks of the name servers alone
    10 s: the router has told us to ask for the name servers alone
   104 s: the address is 2001:db8::50
a silent server
    10 s: no server has answered yet
   146 s: the address is 2001:db8::50
a server without addresses
    10 s: a server answers, but has no address for us
   146 s: the address is 2001:db8::50
a server that stops after its offer
    10 s: a server offers an address, but does not give it
   104 s: the address is 2001:db8::50
an address in use already
    10 s: a neighbor has the address that we were given
    20 s: the address is 2001:db8::51
no buffer free on this machine
    10 s: this machine has no buffer free
   146 s: the address is 2001:db8::50
a server that dies after a minute, for 4000 s
     6 s: the address is 2001:db8::50
  3604 s: the address is gone
  3614 s: no server has answered yet
  4098 s: the address is 2001:db8::50
a server without addresses, and after 100 s silent for 5000
    10 s: a server answers, but has no address for us
   610 s: a server answers, but has no address for us
  1210 s: a server answers, but has no address for us
  1810 s: a server answers, but has no address for us
  2410 s: a server answers, but has no address for us
  3010 s: a server answers, but has no address for us
  3610 s: a server answers, but has no address for us
  4210 s: a server answers, but has no address for us
  4810 s: no server answers
  5410 s: no server answers
  6010 s: no server answers
  6610 s: no server answers
  7210 s: no server answers
  7810 s: no server answers
  8410 s: no server answers
  8744 s: the address is 2001:db8::50
```

In the last case the server was silent from 100 seconds on, and until 4210 it is said to
have no address: the client may pause for so long that `trouble_log` cannot know better.

Copy [`small_office6.hpp`](examples/small_office6.hpp) into your tests, and link
`vtr::simulation`. `office.server.now` is `honest`, `silent`, `has_none`, `stops_short`,
`withdraws`, `elsewhere` or `tongue_tied`, all explained in the file, and you can change
it while the test runs, as well as `office.server.valid_seconds` and `name_servers`.
`office.managed` (`true` unless you change it), `office.other` and `office.own_addresses`
(`false`) are what the router says two seconds after the start, and
`office.router_says(for_address, for_rest)` has it speak again. `office.run` is `false`
when your program is not done within a day. With the same seed, every run is the same. Do
not let that server answer real machines: it keeps no list of them.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The client does what the router says and comes through each of the troubles above without
help. By itself it leaves your program to look for the address. On the native stack
[`net-config`](../net-config/USAGE.md) waits for it and says why there is none, has a hook
that ends by itself, and a server and a router for tests, so this list is of what remains.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `auto socket = vtr::net::legacy::udp6_bind(machine, dhcp6::client_port);` breaks 1: the
  socket of a client that needs just this one, on just this port, from a namespace called
  `legacy`. Wanted:
  `dhcp6::client client(machine, loop, host, buffers, {.seed = secret});`.
- "stored leases across restarts" breaks 4: after a power cut the machine asks for any
  address, and takes the one that the server picks. Wanted: `dhcp`'s `lease_store`.
- Held by the release check: `vtr/dhcp6/dhcp6.hpp other_config`.
- Held by the release check: `vtr/dhcp6/dhcp6.hpp config`.
