# dhcp: get this machine an address

You have built a machine: a board, or a virtual one, that runs your program and no
operating system. It is on the network, and nobody can reach it, because it has no address
yet. The router in the corner would give it one, if it asked. This library asks, checks
that no neighbor uses the address already, keeps it for as long as the machine runs, and
hands it back at the end.

**On Linux you do not need it.** There the system gets the address, before your program
starts. Take this library when the network stack is in your program: `vtr::net::stack`, in
an image that boots by itself or in a Linux process on a TAP device. It is the asking side
only, not a server, and for IPv4 only: `dhcp6` is its sister for IPv6.

**You probably want [`net-config`](../net-config/USAGE.md),** which has this client inside:
one object that a program can ask to wait for the address, and why there is none. This page
is about the client itself: for another network stack, for an address that has to live over
a power cut, or to see what happens in there.

It believes whoever answers. DHCP has no passwords, so anyone on the same cable can give
your machine an address and a router of their choice. Let TLS tell you whom you talk to.

## A first program

A coffee machine gets its address from a real DHCP server, `dnsmasq`, on your Linux PC.
The machine is this program, and your PC is its board,
[`desk::board`](../../../hal/linux/desk-board/USAGE.md). Its network cable is a TAP
device, a network interface of Linux on one side and on the other a file through which the
program sends and gets whole frames, as a network card would.

<!-- example: examples/dhcp_first.cpp -->
```cpp
// A coffee machine without an address asks its network for one, keeps it until Ctrl-C and gives
// it back. The network is Linux, with a DHCP server, at the other end of the TAP device tap0.
#include <cstdio>
#include <vtr/desk/board.hpp>
#include <vtr/dhcp/dhcp.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/net/device.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

namespace dhcp = vtr::dhcp;
namespace io = vtr::io;

// Gives each address to the machine's network stack, and tells of it.
struct telling_host : vtr::net::dhcp_host_adapter {
  explicit telling_host(vtr::net::stack& stack) : dhcp_host_adapter(stack), machine(&stack) {}
  telling_host(const telling_host&) = delete;
  telling_host& operator=(const telling_host&) = delete;
  ~telling_host() { machine->set_address_lost_hook(nullptr, nullptr); } // see below
  // We have an address, or may keep the one that we have for longer.
  void bind(const dhcp::lease_info& lease) noexcept {
    dhcp_host_adapter::bind(lease);
    std::printf("this machine is %s/%d for %lld s\n", io::text(lease.address).c_str(),
                lease.prefix_length, static_cast<long long>(lease.lease_time.ns / 1'000'000'000));
    std::printf("  the way out: %s, names: %s\n", io::text(lease.router).c_str(),
                io::text(lease.dns).c_str());
    std::fflush(stdout);
  }
  // The address is no longer ours.
  void unbind() noexcept {
    dhcp_host_adapter::unbind();
    std::puts("this machine has no address");
    std::fflush(stdout);
  }
  vtr::net::stack* machine;
};

vtr::task<int> machine_life(vtr::net::stack& machine, vtr::exec::executor& loop,
                            vtr::random::key secret, io::cancel_token stop) {
  auto socket = vtr::net::legacy::udp_bind(machine, dhcp::client_port);
  if (!socket) {
    std::puts("another part of the program has the client's port already");
    co_return 1;
  }
  vtr::paged_buffer_pool<> buffers{2048};
  telling_host host(machine);
  dhcp::client client(*socket, loop, host, machine.mac(), buffers,
                      {.seed = secret, .hostname = "coffee-machine"});
  // When another machine takes the address: the stack tells the client, until the host goes.
  vtr::net::report_address_loss(machine, client);

  co_await client.run(stop); // and your program beside it, in a vtr::exec::when_all
  co_return 0;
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
  vtr::net::attach_device(machine, card);
  io::cancel_source over;
  board.loop().spawn(vtr::net::receive_loop(machine, card, frames, over.token()));

  std::puts("asking for an address");
  std::fflush(stdout);
  const int status =
      vtr::exec::run(board.loop(),
                     machine_life(machine, board.loop(), vtr::random::make_key(board.entropy()),
                                  board.off()), // which Ctrl-C and `kill` request
                     board, machine);
  over.request_cancel();
  vtr::exec::drain(board.loop(), board, machine);
  return status;
} catch (const vtr::io_failure&) {
  return 1; // there is no such device, or it is not up: the board has said so
}
```

<!-- output: examples/dhcp_first.out -->
```text
$ unshare -rn
# ip link set lo up
# ip tuntap add dev tap0 mode tap
# ip address add 10.0.0.1/24 dev tap0
# ip link set tap0 up
# dnsmasq -d -C /dev/null -hR5 --leasefile-ro -i tap0 -F 10.0.0.50,10.0.0.99 2> server.log &
# sleep 1
# ./dhcp_first &
asking for an address
this machine is 10.0.0.94/24 for 3600 s
  the way out: 10.0.0.1, names: 10.0.0.1
# dig +short @10.0.0.1 coffee-machine
10.0.0.94
# ping -c 1 10.0.0.94
PING 10.0.0.94 (10.0.0.94) 56(84) bytes of data.
64 bytes from 10.0.0.94: icmp_seq=1 ttl=64 time=... ms

--- 10.0.0.94 ping statistics ---
1 packets transmitted, 1 received, 0% packet loss, time 0ms
rtt min/avg/max/mdev = ... ms
# kill %2
this machine has no address
# grep -o DHCPRELEASE.* server.log
DHCPRELEASE(tap0) 10.0.0.94 02:d0:ac:07:ef:fc
```

The machine has an address, a way out, and a name: the server gives it to whoever asks for
`coffee-machine`. This takes four to seven seconds, nearly all of them for the question to
the neighbors whether one of them uses the address. When the first question gets lost, as
it does if the server starts a moment too late, it takes four seconds more. An address is
a loan, here for an hour. The client renews it after about half that time, and you do
nothing for it.

`unshare -rn` gives one shell a network of its own, where you may do all this without
being root and where nothing reaches your real network. Your system has to allow that, and
to have `/dev/net/tun`, `io_uring`, `ip`, `dnsmasq`, `dig` and `ping`. In this repository
`tools/check.py build -p linux-gcc dhcp_first` builds the program, in
`build/linux-gcc/vtr/dhcp`; go there first. `-C /dev/null` and `-hR` keep `dnsmasq` from
your system's settings, and `server.log` has its side of the story. With `5` it leaves out
a check of its own that takes three seconds. It runs until you type `kill %1`, also after
you have left the shell.

- **The host** is told of each address, by `bind` and `unbind`.
  `vtr::net::dhcp_host_adapter` gives it to the network stack: the address, the router,
  the routes, the packet size. Derive from it, as here, when the program wants to know
  too. The stack has no place for the name server: `lease.dns` is there for your resolver,
  and is 0.0.0.0 when the network names none.
- **`run` works until you cancel its token.** Then it gives the address back, which takes
  a tenth of a second. If you stop it while it still checks the address, it finishes that
  first, seven seconds at most: only the owner of an address may give it back. If you stop
  it while a server decides on its request, it first waits for the answer, four seconds at
  most, and then checks the address, eleven in all. Let `run` end before you destroy the
  client. You may call it again.
- **`report_address_loss`** lets the stack tell the client when another machine has taken
  the address. For that the stack keeps a pointer to the client. The host here takes it
  back at its end, also when an exception ends the coroutine: make it before the client,
  so that it goes after it.
- **`exec::when_all`** runs the client and your program side by side, as the next program
  shows. When one of them ends by an exception, it stops the other. The plain
  `vtr::when_all` would let the program go on without a client.
- **The seed** makes the client's numbers hard to guess. Take it from the machine's
  entropy, and never a constant outside a test.
- `hostname` is what many routers show in their list. The text must live as long as the
  client.

In an image, the stack stands on your network card's driver, and `machine_life` stays as
it is. [`uefi.hpp`](../../../platforms/web-host/uefi/include/vtr/web_host/uefi.hpp) of
this repository's web host is a whole one, with its loop, its entropy and its card. Link
`vtr::dhcp`, `vtr::netstack` and `vtr::executor`, and for the PC `vtr::desk-board`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Know why there is no address

"No network" is the call that you will get, and the program above says nothing while no
server answers. The client goes on trying by itself, for as long as it runs, and it counts
what it meets. The counters, and what the client does now, say what is wrong:

<!-- example: examples/address_watch.hpp#why -->
```cpp
// Why no address came, from what the client does now and what it has counted since `before`.
template <class Client>
const char* why_no_address(const vtr::dhcp::client_stats& before, const Client& client) {
  using stats = vtr::dhcp::client_stats;
  using vtr::dhcp::state;
  const auto more = [&](auto counter) { return client.stats().*counter != before.*counter; };

  if (more(&stats::send_no_buffer) || more(&stats::receive_no_buffer))
    return "this machine has no buffer free";
  if (more(&stats::send_short_buffer))
    return "this machine's buffers are too short";
  if (more(&stats::send_errors) || more(&stats::receive_errors))
    return "this machine's network stack fails to send or to receive";
  if (more(&stats::declines))
    return "another machine uses the address that we were given";
  if (more(&stats::naks))
    return "a server refuses the address that it offered, or that we had";
  if (more(&stats::unusable_acks))
    return "a server confirms an address that no machine can use";
  if (more(&stats::expirations))
    return "the loan is over before we have checked the address";
  if (more(&stats::acks))
    return "we have one, and are checking that nobody else uses it";
  if (more(&stats::offers) || client.current() == state::requesting)
    return "a server offers an address, but does not confirm it";
  if (client.current() == state::rebooting)
    return "no server confirms the address that we had before";
  if (more(&stats::ignored))
    return "messages come, but no offer that we can use";
  if (!more(&stats::discovers))
    return "nothing new: the client waits before it asks again";
  return "no server answers";
}
```

Compare with a moment since the trouble began, for the counters never go back: a server
that refused last week is not the reason today. But leave the client time to meet
something. It asks at once when it starts, so the first look is after 8 seconds. Later it
may pause for 65 seconds between two attempts, so each further look is 90 seconds after
the one before. If you change the client's `max_retransmit`, change that too:

<!-- example: examples/address_watch.hpp#report -->
```cpp
// Tells of each address that comes or goes, and without one, why: after 8 s, and then every
// 90 s. The client pauses for up to 65 s between two attempts, so each 90 s hold one.
template <class Client>
vtr::task<void> report(const Client& client, address_watch& address, vtr::exec::executor& loop,
                       vtr::io::cancel_token stop) {
  const auto say = [&loop, began = loop.now()](const char* what, const char* which = "") {
    std::printf("%6.0f s: %s%s\n", static_cast<double>((loop.now() - began).ns) * 1e-9, what,
                which);
    std::fflush(stdout);
  };
  while (!stop.requested()) {
    vtr::dhcp::client_stats before = client.stats();
    vtr::time::duration patience = vtr::time::seconds(8);
    while (!co_await address.wait_for_address(patience, stop)) {
      if (stop.requested())
        co_return;
      say(why_no_address(before, client));
      before = client.stats();
      patience = vtr::time::seconds(90);
    }
    say("the address is ", vtr::io::text(client.lease().address).c_str());

    if (co_await address.wait_for_loss(stop))
      say("the address is gone");
  }
}
```

It runs beside the client, and so does a third task, which tells the client of the cable.
`card` is anything that `io::link_change` can ask, such as this repository's network
cards; here it is the PC's TAP device. A cable that is out does not take the address away:
the client asks about it when the cable is back. This is from
[`dhcp_watch.cpp`](examples/dhcp_watch.cpp), which has the includes:

<!-- example: examples/dhcp_watch.cpp#life -->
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
  auto socket = vtr::net::legacy::udp_bind(machine, dhcp::client_port);
  if (!socket) {
    std::puts("another part of the program has the client's port already");
    co_return 1;
  }
  vtr::paged_buffer_pool<> buffers{2048};
  address_watch address(machine, loop);
  dhcp::client client(*socket, loop, address, machine.mac(), buffers,
                      {.seed = secret, .hostname = "coffee-machine"});
  vtr::net::report_address_loss(machine, client);

  io::linked_cancel_source all(stop); // or when one of the three ends by an exception
  co_await vtr::exec::when_all(all.source(), client.run(all.token()),
                               report(client, address, loop, all.token()),
                               watch_cable(client, card, loop, all.token()));
  co_return 0;
}
```

Three networks, each made anew, with the first lines again where `...` stands: the server
comes late, it has no address left, and it changes its mind.

<!-- output: examples/dhcp_watch.out -->
```text
$ unshare -rn
# ip tuntap add dev tap0 mode tap
# ip address add 10.0.0.1/24 dev tap0
# ip link set tap0 up
# ./dhcp_watch &
     8 s: no server answers
# dnsmasq -d -C /dev/null -hR5 --leasefile-ro -i tap0 -F 10.0.0.50,10.0.0.99 2> server.log &
# sleep 1
# ip link set tap0 carrier off; sleep 2; ip link set tap0 carrier on
... s: the address is 10.0.0.94
$ unshare -rn
...
# dnsmasq -d -C /dev/null -hR5 --leasefile-ro -i tap0 -F 10.0.0.50,10.0.0.50 -G 02:00:00:00:00:09,10.0.0.50 2> server.log &
# sleep 1
# ./dhcp_watch &
     8 s: no server answers
# grep -m 1 -o DHCPDISCOVER.* server.log
DHCPDISCOVER(tap0) 02:d0:ac:07:ef:fc no address available
$ unshare -rn
...
# dnsmasq -d -C /dev/null -hR5 --leasefile-ro -i tap0 -F 10.0.0.50,10.0.0.99 2> server.log &
# sleep 1
# ./dhcp_watch &
... s: the address is 10.0.0.94
# kill %1
# dnsmasq -d -C /dev/null -hR5 --leasefile-ro -i tap0 -F 10.0.0.100,10.0.0.149 --dhcp-authoritative 2> server.log &
# sleep 1
# ip link set tap0 carrier off; sleep 2; ip link set tap0 carrier on
... s: the address is gone
... s: the address is 10.0.0.144
```

- **The server comes late.** The client asks on by itself, at first after 4 seconds, in
  the end once a minute. When the cable is back it asks at once.
- **No address is left**, for the only one is kept for another machine. `dnsmasq` says so
  in its own log and nothing to the machine, which cannot tell this from no server.
- **The server changes its mind.** Another one has taken its place and gives out other
  addresses. When the cable is back the client asks whether its address is still right,
  hears no, and has a new one after a few seconds. It hears no because this server is
  told, by `--dhcp-authoritative`, that no other one is there; without that it would say
  nothing, and the client would ask for a minute before it begins anew. Whoever wrote the
  address on a display is told of both.

`carrier off` is the cable's end pulled out. `ip link set tap0 down` is the same for the
program.

| It says | Then look at |
|---|---|
| no server answers | the cable first: the client cannot tell a dead cable from a dead server, and your card's driver can. Then whether there is a server on this network at all, and in its log whether it has an address left |
| no server confirms the address that we had before | nothing yet. It is in the first minute of a client that kept its address over a restart: the server does not know it, or is not there. After that minute the client takes any address, though it still asks for the old one |
| messages come, but no offer that we can use | the server's settings: it offers an address that no machine may have. On a busy network the messages may also be answers to other machines, and then it means the same as the line above |
| a server refuses the address that it offered, or that we had | once, after a restart or in another network: nothing, the client asks for a new one. Again and again: two servers on one network, or one that knows this machine and wants it elsewhere |
| a server offers an address, but does not confirm it | the same two servers; or its answers get lost |
| a server confirms an address that no machine can use | the server's settings: the address is no machine's, or it lends for zero seconds |
| we have one, and are checking that nobody else uses it | nothing: it takes about six seconds |
| the loan is over before we have checked the address | the server's settings: it lends for less than those six seconds, and the client never gets to use it |
| another machine uses the address that we were given | who has it: often someone typed it in by hand. The client asks for another one after ten seconds |
| this machine has no buffer free | your program: who holds the buffers? One is enough for the client |
| this machine's buffers are too short | your program: give the client a pool with buffers of 2048 bytes |
| this machine's network stack fails to send or to receive | the network card's driver, if it refuses what it should send. Then your program: whether it has closed the client's socket or the stack |
| nothing new: the client waits before it asks again | nothing: it is between two attempts, and the next answer will tell. Only a task that began to look later than the client says it |

`address_watch`, on which the task waits, is a host as in the first program, with two
events. It is yours to copy. The client never changes from one address to another without
an `unbind` between them:

<!-- example: examples/address_watch.hpp#watch -->
```cpp
// Gives each address to the machine's network stack, and wakes who waits for one. Make it
// before the client: it goes after the client then, and the stack no longer tells the client.
class address_watch : public vtr::net::dhcp_host_adapter {
public:
  address_watch(vtr::net::stack& machine, vtr::exec::executor& loop)
      : dhcp_host_adapter(machine), machine_(&machine), loop_(&loop), there_(loop), gone_(loop) {
    gone_.set();
  }
  address_watch(const address_watch&) = delete;
  address_watch& operator=(const address_watch&) = delete;
  ~address_watch() {
    machine_->set_address_lost_hook(nullptr, nullptr); // report_address_loss set it
  }
  void bind(const vtr::dhcp::lease_info& lease) noexcept {
    dhcp_host_adapter::bind(lease);
    gone_.reset();
    there_.set();
  }
  void unbind() noexcept {
    dhcp_host_adapter::unbind();
    there_.reset();
    gone_.set();
  }

  // Wait until there is an address, or until there is none. False when `limit` or `stop` came
  // first.
  vtr::task<bool> wait_for_address(vtr::time::duration limit, vtr::io::cancel_token stop) {
    return wait(there_, loop_->now() + limit, stop);
  }
  vtr::task<bool> wait_for_loss(vtr::io::cancel_token stop) {
    return wait(gone_, vtr::time::instant::max(), stop);
  }

private:
  vtr::task<bool> wait(vtr::sync::event& event, vtr::time::instant end,
                       vtr::io::cancel_token stop) {
    while (!event.is_set() && !stop.requested() && loop_->now() < end) {
      vtr::io::linked_cancel_source late(stop);
      vtr::exec::executor::deadline timer(*loop_, late.source(), end);
      (void)co_await event.wait(late.token());
    }
    co_return event.is_set();
  }
  vtr::net::stack* machine_;
  vtr::exec::executor* loop_;
  vtr::sync::event there_, gone_;
};
```

## Keep the address over a power cut

A server mostly gives a machine the address that it had. To ask for it even so, give the
client a place where it can write the address down:

<!-- example: examples/dhcp_restart.cpp#store -->
```cpp
// Where the address stays while the power is off. Here that is a variable; yours is a file or a
// sector of flash. The client keeps a copy of this object, so the memory itself is elsewhere.
struct notebook {
  std::optional<dhcp::stored_lease>* page;

  std::optional<dhcp::stored_lease> load() noexcept { return *page; }
  void save(const dhcp::stored_lease& lease) noexcept {
    if (*page && (*page)->address == lease.address && (*page)->server == lease.server)
      return; // each renewal saves again: spare the flash
    *page = lease;
  }
  void clear() noexcept { page->reset(); }
};
```

<!-- example: examples/dhcp_restart.cpp#client -->
```cpp
// Without a release at the end: a machine whose power fails sends none.
dhcp::client client(*socket, office.loop, address, office.machine.mac(), buffers,
                    {.seed = vtr::random::key{1, 2}, .release_on_stop = false}, kept);
```

<!-- output: examples/dhcp_restart.out -->
```text
the first start:                  10.0.0.50  after   6 s
again, after others came:         10.0.0.50  after   7 s
the server is dead for 2 minutes: 10.0.0.50  after 128 s
the server has lost its records:  10.0.0.50  after  67 s
the same, and nothing was kept:   10.0.0.64  after   6 s
```

The second line is what it is for: other machines came, and ours still has its address.
But it is not faster, and it can be much slower.

- The client does not use the address before the server has confirmed it. Without a server
  there is none, as before.
- **The server may be away for longer**, after a power cut that restarts the router too.
  The client asks on, and names the address that it had: the third line.
- **A server that does not know the machine says nothing**, as the standard wants it to.
  The client asks four times, for a minute, before it begins anew. It still names the old
  address then, and here the server has it free. That minute is also what a machine loses
  that was carried to another network, so keep the address only in one that stays where it
  is.
- When you stop the client in good order, it gives the address back and clears the note.
  Set `release_on_stop` to `false` if a restart of the program should keep it.

## Know what it costs

[`dhcp_cost.cpp`](examples/dhcp_cost.cpp) counts everything that the client takes in its
first hour, in frames of a coroutine that runs it, `yours`:

<!-- example: examples/dhcp_cost.cpp#yours -->
```cpp
// Your coroutine, which runs the client.
vtr::task<void> yours(std::allocator_arg_t, my_frames&, client_type& client,
                      io::cancel_token stop) {
  co_await client.run(stop);
}
```

<!-- example: examples/dhcp_cost.cpp#frames -->
```cpp
my_frames frames;
client_type client(*socket, office.loop, host, office.machine.mac(), buffers,
                   {.seed = vtr::random::key{1, 2}}, {}, frames);
```

With GCC 14 in this repository's debug build:

<!-- output: examples/dhcp_cost.gcc.out -->
```text
the client: 544 bytes
frames:     at most 2568 bytes at once
buffers:    at most 1 of 2048 bytes at once
renewals:   1
```

Clang 20 in its optimized one:

<!-- output: examples/dhcp_cost.clang.out -->
```text
the client: 544 bytes
frames:     at most 1832 bytes at once
buffers:    at most 1 of 2048 bytes at once
renewals:   1
```

- **Where is it allocating?** Only for coroutine frames, from the default pool, or from an
  allocator of your own as here. The numbers are of this one hour, in which nothing went
  wrong: they are what it took, and no upper limit.
- **How many buffers?** One, while it sends or waits for an answer. Between two renewals
  it holds none. An answer may be 1500 bytes long, so let the pool have buffers of 2048,
  as here.
- **How much traffic?** Two messages for each renewal, that is about every half hour with
  a loan of an hour. A machine that finds no server asks about once a minute.

## When it goes wrong

No network makes the client throw, and `run` does not give up. Only memory that runs out
for its coroutine frames ends it, with `vtr::out_of_space`. The client calls `unbind`
first, so no address stays that nobody renews, and `exec::when_all` ends the rest and
throws on. Beside it `watch_cable` ends with `vtr::io_failure` when the card itself is
gone, as a USB adapter may be; the PC's TAP device is waited for instead. Catch both in a
coroutine around `machine_life`, for what leaves the outermost one ends the program. After
the first, wait a little and call `machine_life` again; after the second there is no
network to go back to.

All else changes only whether the machine has an address, and `bind` and `unbind` tell
you. [`dhcp_losses.cpp`](examples/dhcp_losses.cpp) makes trouble for a machine that has
one:

<!-- output: examples/dhcp_losses.out -->
```text
the server
     6 s: 10.0.0.50
    60 s: (the server dies)
  3060 s: (it is back, in time)
  6060 s: (it dies for good)
  8642 s: no address
 10060 s: (the machine is switched off)
the server refuses to renew
     6 s: 10.0.0.50
    60 s: (the server wants the address back)
  1746 s: no address
  1756 s: 10.0.0.51
  1806 s: (the machine is switched off)
  1806 s: no address
a neighbor
     6 s: 10.0.0.50
    60 s: (a neighbor is given the same address by hand)
    60 s: no address
    65 s: 10.0.0.51
   120 s: (the machine is switched off)
   120 s: no address
the cable
     6 s: 10.0.0.50
    60 s: (the cable is out)
   120 s: (it is in again, on the same network)
   180 s: (it is in another network's socket)
   180 s: no address
   190 s: 10.0.0.51
   240 s: (the machine is switched off)
   240 s: no address
the machine is carried away
     6 s: 10.0.0.50
    60 s: (it is in the socket of a network whose server does not know it)
   660 s: still 10.0.0.50, which is of no use here
   660 s: (it asks anew)
   660 s: no address
   666 s: 10.0.0.51
   720 s: (the machine is switched off)
   720 s: no address
```

- **A dead server is no hurry.** The address is ours until the loan ends. The client asks
  on, more often as the end comes near but at most once a minute, so a server that is back
  a few minutes before it renews the loan without a gap.
- **A loss is a loss at once.** When the loan ends, or the server or a neighbor takes the
  address away, the stack has none, and connections from the old one end. Whatever
  wrote the address down, a display or a name service, has to be told.
- **Tell it of the cable.** The client cannot see it. Call `client.link_changed(true)`
  when the card's driver says that the link is back. The client then asks at once whether
  its address is still right, and gives it up when a server says no. Without the call it
  asks at the next renewal.
- **A neighbor's address** can show at two times. If the server offers one that a neighbor
  has, the client tells the server, waits ten seconds and asks for another; after ten such
  offers in a row it waits a minute each time. If a neighbor takes ours while we have it,
  as here, the client asks for another at once.
- **Silence is not a no.** The server of another network may say nothing to a machine that
  it does not know, as in the last case. The client cannot tell this from its own server
  being dead, and keeps the old address until the loan ends. For a machine that is carried
  about, make this call when the link is back, in place of `link_changed`. It costs the
  open connections each time, and mostly gives the same address in the same network:

<!-- example: examples/dhcp_losses.cpp#anew -->
```cpp
client.start_over(); // forget the address, and ask for one as a new machine
```

## Testing your program

Your program has to do something sensible without a network, and a test can show it. This
is the coffee machine's display:

<!-- example: examples/dhcp_app_test.cpp#code -->
```cpp
// The code under test: a coffee machine, whose display tells how to reach it. It makes coffee
// without a network too, so it does not wait for one for more than ten seconds.
struct coffee_machine {
  std::string display = "starting";

  vtr::task<void> run(vtr::net::stack& machine, vtr::exec::executor& loop, vtr::random::key secret,
                      io::cancel_token stop) {
    auto socket = vtr::net::legacy::udp_bind(machine, dhcp::client_port);
    if (!socket)
      co_return;
    vtr::paged_buffer_pool<> buffers{2048};
    address_watch address(machine, loop);
    dhcp::client client(*socket, loop, address, machine.mac(), buffers, {.seed = secret});
    vtr::net::report_address_loss(machine, client);
    io::linked_cancel_source both(stop); // or when one of the two ends by an exception
    co_await vtr::exec::when_all(both.source(), client.run(both.token()),
                                 show(client, address, both.token()));
  }

private:
  template <class Client>
  vtr::task<void> show(const Client& client, address_watch& address, io::cancel_token stop) {
    while (!stop.requested()) {
      if (co_await address.wait_for_address(vtr::time::seconds(10), stop)) {
        char text[16] = {};
        io::format(client.lease().address, text);
        display = std::string("http://") + text;
        (void)co_await address.wait_for_loss(stop);
      }
      display = "coffee only"; // at once, for nobody answers at the old address
    }
  }
};
```

It gets the stack and the loop from outside, and that is all that a test needs. The office
in [`small_office.hpp`](examples/small_office.hpp) is a network that exists only in the
test. It has the same two, a server with a list of bad habits, and a clock that jumps to
where something happens:

<!-- example: examples/dhcp_app_test.cpp#test -->
```cpp
// What the display says after each of these many seconds, with a server of this manner that
// becomes an honest one after a minute.
vtr::task<void> look(small_office& office, coffee_machine& machine, io::cancel_source& stop) {
  for (const int seconds : {1, 11, 48, 60}) {
    co_await office.loop.sleep_for(vtr::time::seconds(seconds));
    std::printf("%6.0f s: %s\n", office.seconds(), machine.display.c_str());
    if (office.seconds() >= 60)
      office.server.now = manner::honest;
  }
  stop.request_cancel();
}

vtr::task<void> both(small_office& office, coffee_machine& machine, io::cancel_source& stop) {
  co_await vtr::when_all(
      machine.run(office.machine, office.loop, vtr::random::key{1, 2}, stop.token()),
      look(office, machine, stop));
}

bool test(const char* what, manner of_the_server) {
  std::printf("%s\n", what);
  small_office office;
  office.server.now = of_the_server;
  coffee_machine machine;
  io::cancel_source stop;
  const bool ran = office.run(both(office, machine, stop));
  std::printf("   at the end: %s\n", machine.display.c_str());
  return ran;
}
```

<!-- example: examples/dhcp_app_test.cpp#cases -->
```cpp
bool ran = test("an honest server:", manner::honest);
ran &= test("a server that is silent at first:", manner::silent);
ran &= test("a server that refuses at first:", manner::refuses);
```

<!-- output: examples/dhcp_app_test.out -->
```text
an honest server:
     1 s: starting
    12 s: http://10.0.0.50
    60 s: http://10.0.0.50
   120 s: http://10.0.0.50
   at the end: coffee only
a server that is silent at first:
     1 s: starting
    12 s: coffee only
    60 s: coffee only
   120 s: http://10.0.0.50
   at the end: coffee only
a server that refuses at first:
     1 s: starting
    12 s: coffee only
    60 s: coffee only
   120 s: http://10.0.0.50
   at the end: coffee only
```

No PC has a server that refuses on demand, or one that lends for three seconds. In the
office, [`dhcp_manners.cpp`](examples/dhcp_manners.cpp) runs the `report` task of this
page in one bad network after the other. The bad servers turn honest after 110 seconds,
unless the line says otherwise, and the machine has its address at the client's next
attempt, without a restart:

<!-- output: examples/dhcp_manners.out -->
```text
an honest server
     6 s: the address is 10.0.0.50
a silent server
     8 s: no server answers
    98 s: no server answers
   131 s: the address is 10.0.0.50
a server that refuses
     8 s: a server refuses the address that it offered, or that we had
    98 s: a server refuses the address that it offered, or that we had
   130 s: the address is 10.0.0.50
a server that refuses, and after 50 s is silent
     8 s: a server refuses the address that it offered, or that we had
    98 s: a server refuses the address that it offered, or that we had
   188 s: no server answers
   278 s: no server answers
   319 s: the address is 10.0.0.50
a server that offers the broadcast address
     8 s: messages come, but no offer that we can use
    98 s: messages come, but no offer that we can use
   131 s: the address is 10.0.0.50
a server that stops after its offer
     8 s: a server offers an address, but does not confirm it
    98 s: a server offers an address, but does not confirm it
   127 s: the address is 10.0.0.50
a server that lends for three seconds
     8 s: the loan is over before we have checked the address
    98 s: the loan is over before we have checked the address
   117 s: the address is 10.0.0.50
two addresses in use already
     8 s: another machine uses the address that we were given
    31 s: the address is 10.0.0.52
no buffer free on this machine
     8 s: this machine has no buffer free
    98 s: this machine has no buffer free
   131 s: the address is 10.0.0.50
a server that dies after a minute, for an hour
     6 s: the address is 10.0.0.50
  3600 s: the address is gone
  3608 s: no server answers
  3666 s: the address is 10.0.0.50
```

Each answer speaks of the time since the one before. So the server that is silent after 50
seconds still "refuses" at 98, for it did so within those 90 seconds, and the next answer
has it right.

Copy [`small_office.hpp`](examples/small_office.hpp) into your tests, and link
`vtr::simulation`. `office.server.now`
is `honest`, `silent`, `refuses`, `offers_wrong`, `stops_short` or `forgetful`, and you
can change it while the test runs, as well as `office.server.lease_seconds`; the names are
explained in the file. `office.net.add_host(50)` puts a neighbor on the address 10.0.0.50,
which the server gives first. `office.run` is `false` when your program is not done within
a day of the office's time. With the same seed, every run is the same. Do not let that
server answer real machines: it keeps no list of them.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The client itself is ready for work: it gets an address through each of the troubles above
without help, and it does not flood a network whose server misbehaves. By itself it can be
asked neither to wait for an address nor why there is none. On the native stack
[`net-config`](../net-config/USAGE.md) can, and has a hook that ends by itself, a copy of
the host name, and a server for tests, so this list is of what remains.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `auto socket = vtr::net::legacy::udp_bind(machine, dhcp::client_port);` breaks 1: the
  socket of a client that needs just this one, on just this port, from a namespace called
  `legacy`. Wanted:
  `dhcp::client client(machine, loop, host, buffers, {.seed = secret});`.
- `{.seed = secret, .hostname = "coffee-machine"});` breaks 2: the client keeps the
  pointer and not the text, so a name that was put together in a local variable is gone
  when it is sent. Wanted: a copy, of the 63 bytes that fit.
- `start("the server has lost its records:");` breaks 3: a machine that moves pays a
  minute for having kept its address. Wanted: `config::reboot_attempts`, apart from
  `request_attempts`.
- "Only the first name server of a lease" breaks 4: networks name two, for the day on
  which one is down. Wanted: `lease.dns_servers()`.
- Held by the release check: `vtr/dhcp/dhcp.hpp config`.
