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

It believes whoever answers. DHCP has no passwords, so anyone on the same cable can give
your machine an address and a router of their choice. Let TLS tell you whom you talk to.

## A first program

A coffee machine gets its address, keeps it for two hours and gives it back. The office
around it, with its DHCP server, exists only in the program, in
[`small_office.hpp`](examples/small_office.hpp): you can run this now, and it takes no
time.

<!-- example: examples/dhcp_first.cpp -->
```cpp
// A machine without an address asks the network for one, uses it for two hours and gives it
// back. The network, with its DHCP server, exists only in this program, where time is a number.
#include "small_office.hpp"

#include <cstdio>
#include <vtr/coro/when_all.hpp>
#include <vtr/dhcp/dhcp.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

namespace dhcp = vtr::dhcp;
namespace io = vtr::io;

namespace {

// Gives each address to the machine's network stack, and tells about it.
class telling_host : public vtr::net::dhcp_host_adapter {
public:
  telling_host(vtr::net::stack& machine, vtr::exec::executor& loop)
      : dhcp_host_adapter(machine), loop_(&loop) {}

  // We have an address, or may keep the one we have for longer.
  void bind(const dhcp::lease_info& lease) noexcept {
    dhcp_host_adapter::bind(lease);
    char address[16] = {}, router[16] = {}, dns[16] = {};
    io::format(lease.address, address);
    io::format(lease.router, router);
    io::format(lease.dns, dns);
    std::printf("%5.0f s: %s/%d for %lld s, router %s, name server %s\n", seconds(), address,
                lease.prefix_length, static_cast<long long>(lease.lease_time.ns / 1'000'000'000),
                router, dns);
  }
  // The address is no longer ours.
  void unbind() noexcept {
    dhcp_host_adapter::unbind();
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
  auto socket = vtr::net::legacy::udp_bind(machine, dhcp::client_port);
  if (!socket)
    co_return;
  vtr::paged_buffer_pool<> buffers{2048};
  telling_host host(machine, loop);
  dhcp::client client(*socket, loop, host, machine.mac(), buffers,
                      {.seed = secret, .hostname = "coffee-machine"});
  vtr::net::report_address_loss(machine, client);

  io::cancel_source stop;
  co_await vtr::when_all(client.run(stop.token()), work(loop, stop));
  machine.set_address_lost_hook(nullptr, nullptr); // the client ends here, the machine goes on
}

} // namespace

int main() {
  small_office office;
  const bool ran = office.run(machine_life(office.machine, office.loop, vtr::random::key{1, 2}));
  std::printf("addresses given back: %u\n", office.server.releases);
  return ran ? 0 : 1;
}
```

<!-- output: examples/dhcp_first.out -->
```text
    6 s: 10.0.0.50/24 for 3600 s, router 10.0.0.1, name server 10.0.0.1
 1746 s: 10.0.0.50/24 for 3600 s, router 10.0.0.1, name server 10.0.0.1
 3639 s: 10.0.0.50/24 for 3600 s, router 10.0.0.1, name server 10.0.0.1
 5532 s: 10.0.0.50/24 for 3600 s, router 10.0.0.1, name server 10.0.0.1
 7200 s: no address
addresses given back: 1
```

An address is a loan, here for an hour. The client renews it after about half that time,
and you do nothing for it. The first six seconds are mostly its question to the neighbors
whether one of them uses the address.

- **The host** is told of each address, by `bind` and `unbind`.
  `vtr::net::dhcp_host_adapter` gives it to the network stack: the address, the router,
  the routes, the packet size. Derive from it, as here, when the program wants to know
  too. The stack has no place for the name server: `lease.dns` is there for your resolver.
- **`run` works until you cancel its token.** Then it gives the address back, which takes
  a tenth of a second. Let it end before you destroy the client.
- **`report_address_loss`** lets the stack tell the client when another machine has taken
  the address. The stack keeps a pointer to the client, so take it back, as the last line
  of `machine_life` does, when the stack lives longer.
- **The seed** makes the client's numbers hard to guess. Take it from the machine's
  entropy, and never a constant outside a test.
- `hostname` is what many routers show in their list. The text must live as long as the
  client.

In an image, the stack stands on your network card's driver, and `machine_life` stays as
it is. [`uefi.hpp`](../../../platforms/web-host/uefi/include/vtr/web_host/uefi.hpp) of
this repository's web host is a whole one, with its loop, its entropy and its card. Link
`vtr::dhcp` and `vtr::netstack`; for the office of this page also `vtr::simulation`.

## Know why there is no address

"No network" is the call that you will get. The client goes on trying by itself, for as
long as it runs, and it counts what it meets. From the counters you can say what is wrong:

<!-- example: examples/address_watch.hpp#why -->
```cpp
// Why no address came between two moments, from what the client had counted at each.
inline const char* why_no_address(const vtr::dhcp::client_stats& before,
                                  const vtr::dhcp::client_stats& now) {
  if (now.send_no_buffer != before.send_no_buffer ||
      now.receive_no_buffer != before.receive_no_buffer)
    return "this machine has no buffer free";
  if (now.declines != before.declines)
    return "another machine uses the address that we were given";
  if (now.naks != before.naks)
    return "the server offers an address, then refuses it";
  if (now.acks != before.acks)
    return "we have one, and are checking that nobody else uses it";
  if (now.offers != before.offers)
    return "a server offers an address, but does not confirm it";
  if (now.ignored != before.ignored)
    return "messages come, but no offer that we can use";
  return "no server answers";
}
```

Compare with a moment since the trouble began, for the counters never go back: a server
that refused last week is not the reason today. But leave the client time to meet
something. It may pause for 65 seconds between two attempts, so after the first look this
task takes 90 seconds for each. The first can come sooner, because the client begins at
once; a good server needs about six seconds. The task runs beside the client, in the list
of `when_all`, as `work` did above:

<!-- example: examples/dhcp_watch.cpp#report -->
```cpp
// Tells of each address that comes or goes, and without one, why: after 15 s, and then every
// 90 s. The client pauses for up to 65 s between two attempts, so each 90 s hold one.
template <class Client>
vtr::task<void> report(const Client& client, address_watch& address, small_office& office,
                       io::cancel_source& stop) {
  while (true) {
    dhcp::client_stats before = client.stats();
    vtr::time::duration patience = vtr::time::seconds(15);
    while (!co_await address.wait_for_address(patience)) {
      std::printf("%6.0f s: %s\n", office.seconds(), why_no_address(before, client.stats()));
      before = client.stats();
      patience = vtr::time::seconds(90);
    }

    char text[16] = {};
    io::format(client.lease().address, text);
    std::printf("%6.0f s: the address is %s\n", office.seconds(), text);

    if (!co_await address.wait_for_loss(vtr::time::seconds(4000))) {
      stop.request_cancel(); // enough for this program; yours goes on
      co_return;
    }
    std::printf("%6.0f s: the address is gone\n", office.seconds());
  }
}
```

Here it meets one bad network after the other. The bad servers turn honest after 110
seconds, unless the line says otherwise, and the machine has its address at the client's
next attempt, without a restart:

<!-- output: examples/dhcp_watch.out -->
```text
an honest server
     6 s: the address is 10.0.0.50
a silent server
    15 s: no server answers
   105 s: no server answers
   131 s: the address is 10.0.0.50
a server that refuses
    15 s: the server offers an address, then refuses it
   105 s: the server offers an address, then refuses it
   130 s: the address is 10.0.0.50
a server that refuses, and after 50 s is silent
    15 s: the server offers an address, then refuses it
   105 s: the server offers an address, then refuses it
   195 s: no server answers
   285 s: no server answers
   319 s: the address is 10.0.0.50
a server that offers the broadcast address
    15 s: messages come, but no offer that we can use
   105 s: messages come, but no offer that we can use
   131 s: the address is 10.0.0.50
a server that stops after its offer
    15 s: a server offers an address, but does not confirm it
   105 s: a server offers an address, but does not confirm it
   127 s: the address is 10.0.0.50
two addresses in use already
    15 s: another machine uses the address that we were given
    31 s: the address is 10.0.0.52
no buffer free on this machine
    15 s: this machine has no buffer free
   105 s: this machine has no buffer free
   131 s: the address is 10.0.0.50
a server that dies after a minute, for an hour
     6 s: the address is 10.0.0.50
  3600 s: the address is gone
  3615 s: no server answers
  3666 s: the address is 10.0.0.50
```

| It says | Then look at |
|---|---|
| no server answers | the cable first: the client cannot tell a dead cable from a dead server, and your card's driver can. Then whether there is a server on this network at all |
| messages come, but no offer that we can use | the server's settings: it offers an address that no machine may have. On a busy network the messages may also be answers to other machines, and then it means the same as the line above |
| the server offers an address, then refuses it | two servers on one network, or one that knows this machine and wants it elsewhere |
| a server offers an address, but does not confirm it | the same; or its answers get lost, or give the address for zero seconds |
| another machine uses the address that we were given | who has it: often someone typed it in by hand. The client asks for another one after ten seconds |
| this machine has no buffer free | your program: who holds the buffers? One is enough for the client |

`address_watch`, on which the task waits, is a host as in the first program, with two
events. It is yours to copy. The client never changes from one address to another without
an `unbind` between them:

<!-- example: examples/address_watch.hpp#watch -->
```cpp
// Gives each address to the machine's network stack, and wakes who waits for one.
class address_watch : public vtr::net::dhcp_host_adapter {
public:
  address_watch(vtr::net::stack& machine, vtr::exec::executor& loop)
      : dhcp_host_adapter(machine), loop_(&loop), there_(loop), gone_(loop) {
    gone_.set();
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

  // Waits until there is an address, or until there is none; false when `limit` came first.
  vtr::task<bool> wait_for_address(vtr::time::duration limit) { return wait(there_, limit); }
  vtr::task<bool> wait_for_loss(vtr::time::duration limit) { return wait(gone_, limit); }

private:
  vtr::task<bool> wait(vtr::sync::event& event, vtr::time::duration limit) {
    vtr::io::cancel_source late;
    vtr::exec::executor::deadline timer(*loop_, late, loop_->now() + limit);
    (void)co_await event.wait(late.token());
    co_return event.is_set();
  }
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
the server is dead for 2 minutes: 10.0.0.57  after 128 s
the server has lost its records:  10.0.0.64  after  67 s
the same, and nothing was kept:   10.0.0.64  after   6 s
```

The second line is what it is for: other machines came, and ours still has its address.
But it is not faster, and it can be much slower.

- The client does not use the address before the server has confirmed it. Without a server
  there is none, as before.
- **A server that does not know the machine says nothing**, as the standard wants it to.
  The client asks four times, for a minute, before it begins anew. That is what happens to
  a machine that is carried to another network, so keep the address only in one that
  stays where it is.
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
the client: 512 bytes
frames:     at most 2720 bytes at once
buffers:    at most 1 of 2048 bytes at once
renewals:   1
```

Clang 20 in its optimized one, which makes one large frame of the many small ones:

<!-- output: examples/dhcp_cost.clang.out -->
```text
the client: 512 bytes
frames:     at most 5000 bytes at once
buffers:    at most 1 of 2048 bytes at once
renewals:   1
```

- **Where is it allocating?** Only for coroutine frames, from the default pool, or from an
  allocator of your own as here.
- **How many buffers?** One, while it sends or waits for an answer. Between two renewals
  it holds none. An answer may be 1500 bytes long, so let the pool have buffers of 2048,
  as here.
- **How much traffic?** Two messages for each renewal, that is about every half hour with
  a loan of an hour. A machine that finds no server asks about once a minute.

## When it goes wrong

No network makes the client throw, and `run` does not give up. Only memory that runs out
for its coroutine frames ends it, with `vtr::out_of_space`. What changes is whether the
machine has an address, and `bind` and `unbind` tell you.
[`dhcp_losses.cpp`](examples/dhcp_losses.cpp) makes trouble for a machine that has one:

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
```

- **A dead server is no hurry.** The address is ours until the loan ends, and a server
  that is back before that renews it without a gap.
- **A loss is a loss at once.** When the loan ends, or the server or a neighbor takes the
  address away, the stack has none, and connections from the old one end. Whatever
  wrote the address down, a display or a name service, has to be told.
- **Tell it of the cable.** The client cannot see it. Call `client.link_changed(true)`
  when the card's driver says that the link is back. The client then asks at once whether
  its address is still right, and learns that it is in another network. Without the call
  it finds out at a renewal, or when the loan ends.
- **A neighbor's address** can show at two times. If the server offers one that a neighbor
  has, the client tells the server, waits ten seconds and asks for another; after ten such
  offers in a row it waits a minute each time. If a neighbor takes ours while we have it,
  as here, the client asks for another at once.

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
    co_await vtr::when_all(client.run(stop), show(client, address, stop));
    machine.set_address_lost_hook(nullptr, nullptr);
  }

private:
  template <class Client>
  vtr::task<void> show(const Client& client, address_watch& address, io::cancel_token stop) {
    while (!stop.requested()) {
      if (co_await address.wait_for_address(vtr::time::seconds(10))) {
        char text[16] = {};
        io::format(client.lease().address, text);
        display = std::string("http://") + text;
        while (!stop.requested())
          if (co_await address.wait_for_loss(vtr::time::seconds(10)))
            break;
      } else {
        display = "coffee only";
      }
    }
  }
};
```

It gets the stack and the loop from outside, and that is all that a test needs. The office
has the same two, a server with a list of bad habits, and a clock that jumps to where
something happens:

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
  return office.run(both(office, machine, stop));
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
a server that is silent at first:
     1 s: starting
    12 s: coffee only
    60 s: coffee only
   120 s: http://10.0.0.50
a server that refuses at first:
     1 s: starting
    12 s: coffee only
    60 s: coffee only
   120 s: http://10.0.0.50
```

Copy [`small_office.hpp`](examples/small_office.hpp) into your tests. `office.server.now`
is `honest`, `silent`, `refuses`, `offers_wrong`, `stops_short` or `forgetful`, and you
can change it while the test runs, as well as `office.server.lease_seconds`; the names are
explained in the file. `office.net.add_host(50)` puts a neighbor on the address 10.0.0.50,
which the server gives first. `office.run` is `false` when your program is not done within
a day of the office's time. With the same seed, every run is the same. Do not let that
server answer real machines: it keeps no list of them.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The client itself is ready for work: it gets an address through each of the troubles above
without help, and it does not flood a network whose server misbehaves. What is missing is
between it and your program: it can be asked neither to wait for an address nor why there
is none.

- `class address_watch : public vtr::net::dhcp_host_adapter {` breaks 4: the first thing
  that a program wants, to go on when there is an address, takes a class and two events.
  Wanted: `co_await client.wait_for_address(vtr::time::seconds(15))`.
- `inline const char* why_no_address(const vtr::dhcp::client_stats& before,` breaks 4: the
  client knows best what it met last, and leaves you to compare counters. Wanted:
  `dhcp::describe(client.last_trouble())`.
- `return "a server offers an address, but does not confirm it";` breaks 2: a confirmation
  that the client cannot use, with a bad address or for zero seconds, is not counted, so
  it looks like silence. Wanted: `client.stats().unusable_acks`.
- `return "no server answers";` breaks 2: a question that could not be sent is not counted
  either. Wanted: `client.stats().send_errors`.
- `machine.set_address_lost_hook(nullptr, nullptr); // the client ends here, the machine goes on`
  breaks 2: whoever forgets this line leaves the stack a pointer to a client that is gone.
  Wanted: `vtr::net::address_loss_report lost(machine, client);`, which ends by itself.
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
- `struct small_server {` breaks 4: a test needs a server, and has to write its messages
  byte by byte. Wanted: `dhcp::testing::server`.
- "Only the first name server of a lease" breaks 4: networks name two, for the day on
  which one is down. Wanted: `lease.dns_servers()`.
- Held by the release check: `vtr/dhcp/dhcp.hpp config`.
