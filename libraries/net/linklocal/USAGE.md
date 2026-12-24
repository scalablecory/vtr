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
address when there is one, and this one while there is none.
[The class below](#beside-dhcp) does that, and it is probably what you came for.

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

Link `vtr::linklocal` and `vtr::netstack`, for the next section also `vtr::dhcp`, and for
the workshop of this page `vtr::simulation`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Beside dhcp

A machine waits ten seconds for a server, then helps itself, and changes to a server's
address as soon as it gets one. The whole program is
[`linklocal_dhcp.cpp`](examples/linklocal_dhcp.cpp):

<!-- example: examples/linklocal_dhcp.cpp#use -->
```cpp
any_address address(w.machine, w.card, w.loop, vtr::random::key{1, 2}, vtr::random::key{3, 4});
io::cancel_source display_off;
io::linked_cancel_source stop(display_off.token()); // whoever stops the display stops both
co_await vtr::exec::when_all(display_off, address.run(stop.token()),
                             report(address, w.loop, display_off.token()),
                             router_comes_and_goes(w, stop.source(), display_off));
```

<!-- output: examples/linklocal_dhcp.out -->
```text
    16 s: 169.254.195.236, our own
    60 s: (the router is plugged in)
    67 s: 10.0.0.50
  3600 s: (it is pulled out)
  3960 s: 0.0.0.0 (none)
  3975 s: 169.254.195.236, our own
  7200 s: (the program stops its network)
  7200 s: 0.0.0.0 (none)
```

`any_address` is yours to copy, from [`any_address.hpp`](examples/any_address.hpp). This
is what you call:

<!-- example: examples/any_address.hpp#any -->
```cpp
// Gets the machine an address and keeps one: a server's, or its own while there is no server.
class any_address {
public:
  // Waits `patience` for a server before it takes an address of its own. The two secrets come
  // from the machine's entropy, each by itself. `machine`, `card` and `loop` must outlive this.
  // Throws what udp_bind throws when the client's port is taken.
  template <class Card>
  any_address(vtr::net::stack& machine, Card& card, vtr::exec::executor& loop,
              vtr::random::key secret, vtr::random::key other_secret,
              vtr::time::duration patience = vtr::time::seconds(10))
      : machine_(&machine), loop_(&loop), patience_(patience), changed_(loop), lease_news_(loop),
        socket_(machine.udp_bind(vtr::dhcp::client_port)),
        dhcp_side_(machine, changed_, lease_news_),
        client_(socket_, loop, dhcp_side_, machine.mac(), buffers_, {.seed = secret}),
        own_side_(machine, changed_),
        agent_(loop, own_side_, {.seed = other_secret, .mac = machine.mac()}) {
    vtr::net::attach_device<&vtr::linklocal::broadcast_link_local_arp>(machine, card);
    machine.set_address_lost_hook(
        [](void* self) noexcept { static_cast<any_address*>(self)->lost(); }, this);
  }
  any_address(const any_address&) = delete;
  any_address& operator=(const any_address&) = delete;
  ~any_address() {
    machine_->set_address_lost_hook(nullptr, nullptr);
    own_side_.unbind(); // both are gone already after a run that has ended in good order
    if (dhcp_side_.leased())
      dhcp_side_.unbind();
  }

  // May run again after it has ended.
  vtr::task<void> run(vtr::io::cancel_token stop) {
    cable_in(); // a client that has run before believes that it has its address still
    vtr::io::linked_cancel_source both(stop); // or when one of the two ends by an exception
    co_await vtr::exec::when_all(both.source(), client_.run(both.token()), stand_in(both.token()));
  }

  // The cable is in again, and maybe in another network: lets go of a server's address, which
  // is of no use there, and asks as at the start. Open connections end.
  void cable_in() noexcept { client_.set_mac(machine_->mac()); }

  // Until the address may have changed or is gone, also because `run` ends; or until `stop`.
  // For one caller at a time, who tells the others.
  vtr::task<void> wait_for_change(vtr::io::cancel_token stop) {
    (void)co_await changed_.wait(stop);
    changed_.reset();
  }
  // 0.0.0.0 while there is none.
  [[nodiscard]] vtr::io::ipv4_address address() const noexcept {
    return machine_->interface().address;
  }
  // Is it a server's, with a router and the world behind it?
  [[nodiscard]] bool from_server() const noexcept { return dhcp_side_.leased(); }
```

And this is how a display follows it:

<!-- example: examples/linklocal_dhcp.cpp#report -->
```cpp
// Tells of each new address. A display would draw it, and a name service would be told.
vtr::task<void> report(any_address& address, vtr::exec::executor& loop, io::cancel_token stop) {
  io::ipv4_address shown;
  while (!stop.requested()) {
    if (address.address() != shown) {
      shown = address.address();
      char text[16] = {};
      io::format(shown, text);
      std::printf("%6.0f s: %s%s\n", static_cast<double>(loop.now().ns) * 1e-9, text,
                  shown.is_any()          ? " (none)"
                  : address.from_server() ? ""
                                          : ", our own");
    }
    co_await address.wait_for_change(stop);
  }
}
```

- **The change ends connections.** Whoever is connected to the old address has to connect
  anew, and a program that shows or announces the address has to be told. Do it where
  `report` prints.
- **A new server is found within about a minute**, here after seven seconds: the client
  asks less and less often while nobody answers.
- **A server that is gone is missed late.** The machine keeps the server's address until
  the loan ends, here for six minutes after the router was pulled out, and waits ten
  seconds more. That is right: a router that restarts must not cost the address.
- **After a server's address has come, a laptop with a 169.254 address gets no answer from
  the machine any more**, for the answers go to the router. In a real house the laptop has
  an address from the same server then.
- **No person can guess 169.254.195.236.** (A program can: it follows from the number of
  the network card.) Show it, or let the machine have a name:
  [`mdns`](../mdns/USAGE.md) works with such an address too. Call its `address_changed()`
  where `report` prints; only one task may wait for the change.

**Tell it when the cable is in again.** A machine that comes from a house keeps the
address from there until the loan ends, often after a day, and here after ten minutes. So
long the laptop on its cable gets no answer. The class does not see the cable. Your card's
driver does: call `cable_in()` from there. Without a driver that can tell, switch the
machine off and on. [`linklocal_moved.cpp`](examples/linklocal_moved.cpp) carries a
machine from a house to a workshop, both ways:

<!-- output: examples/linklocal_moved.out -->
```text
nobody tells it
    60 s: in the house: a server's address
    93 s: on the laptop's cable: 10.0.0.50, and the laptop does not reach it
   693 s: ten minutes later: 169.254.195.236, and the laptop reaches it
with cable_in()
    60 s: in the house: a server's address
    90 s: on the laptop's cable: 169.254.195.236, and the laptop reaches it
   690 s: ten minutes later: 169.254.195.236, and the laptop reaches it
```

If you write your own class, three things in it are easy to miss. The first two are in the
sides that it shows to the stack:

<!-- example: examples/any_address.hpp#sides -->
```cpp
// The DHCP client's host. The stack asks "does anybody have this address?" for one of the two
// at a time, so they share it. While the machine has no lease, the server answers to all, for
// the machine may have an address that the server does not know.
class dhcp_side : public vtr::net::dhcp_host_adapter {
public:
  dhcp_side(vtr::net::stack& machine, vtr::sync::event& changed, vtr::sync::event& news)
      : dhcp_host_adapter(machine), series_(machine), changed_(&changed), news_(&news) {}
  void bind(const vtr::dhcp::lease_info& lease) noexcept {
    dhcp_host_adapter::bind(lease);
    now_leased(true);
  }
  void unbind() noexcept {
    dhcp_host_adapter::unbind();
    now_leased(false);
  }
  void probe(vtr::io::ipv4_address address) noexcept { series_.probe(address); }
  void probe_done() noexcept { series_.done(); }
  [[nodiscard]] bool conflict() const noexcept { return series_.conflict(); }
  [[nodiscard]] bool broadcast_replies() const noexcept { return !leased_; }
  [[nodiscard]] bool leased() const noexcept { return leased_; }

private:
  void now_leased(bool leased) noexcept {
    leased_ = leased;
    changed_->set(); // for the program
    news_->set();    // for stand_in
  }

  vtr::net::probe_series series_;
  vtr::sync::event* changed_;
  vtr::sync::event* news_;
  bool leased_ = false;
};
struct own_side : vtr::net::link_local_host_adapter {
  own_side(vtr::net::stack& machine, vtr::sync::event& changed) noexcept
      : link_local_host_adapter(machine), changed_(&changed) {}
  void bind(vtr::io::ipv4_address address) noexcept {
    link_local_host_adapter::bind(address);
    changed_->set();
  }
  void unbind() noexcept {
    link_local_host_adapter::unbind();
    changed_->set();
  }
  vtr::sync::event* changed_;
};

// Another machine has taken the address: whose was it?
void lost() noexcept {
  if (dhcp_side_.leased())
    client_.address_lost();
  else
    agent_.lost();
  changed_.set();
}
```

- The stack can ask only for one address at a time whether anybody has it. With
  `probe_series` the agent and the client take turns. With the plain
  `net::dhcp_host_adapter`, each may take the answer to the other's question for its own.
- `broadcast_replies` has the server answer to everybody. Otherwise it may send its answer
  to an address that the machine does not have.
- The agent has to stop when a server's address comes, and to start again when that is
  gone:

<!-- example: examples/any_address.hpp#stand_in -->
```cpp
// Has an address of our own whenever there has been no lease for `patience_`.
vtr::task<void> stand_in(vtr::io::cancel_token stop) {
  while (!stop.requested()) {
    lease_news_.reset();
    if (dhcp_side_.leased()) {
      (void)co_await lease_news_.wait(stop);
      continue;
    }
    vtr::io::linked_cancel_source enough(stop);
    vtr::exec::executor::deadline timer(*loop_, enough.source(), loop_->now() + patience_);
    (void)co_await lease_news_.wait(enough.token());
    if (lease_news_.is_set() || stop.requested())
      continue;
    vtr::io::linked_cancel_source leased(stop);
    co_await vtr::exec::when_all(leased.source(), agent_.run(leased.token()),
                                 cancel_at_news(leased.source()));
  }
}
vtr::task<void> cancel_at_news(vtr::io::cancel_source& agent_run) {
  (void)co_await lease_news_.wait(agent_run.token());
  agent_run.request_cancel();
}
```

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
- **`any_address` costs what the DHCP client costs**, and this comes on top. See
  [its guide](../dhcp/USAGE.md#know-what-it-costs).

## Testing your program

Copy [`workshop.hpp`](examples/workshop.hpp) into your tests. `w.router = true` plugs in
the router, whose server gives 10.0.0.50 for ten minutes, and `false` pulls it out.
`w.net.add_host(30, {address, 0, {}})` adds a neighbor that has had an address for long
and does not speak of it; `w.net.add_host(30, false).net.configure({address, 0, {}})` adds
one that takes it now and says so.
`linklocal::first_candidate(mac)` is the one that a machine will try first. The clock
jumps to where something happens, and with the same seeds every run is the same.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The agent does its one thing well, and needs little for it. But nearly every machine wants
it beside `dhcp`, and to join the two takes a class with things in it that nobody would
guess.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `class any_address {` breaks 4: the usual case has no type of its own. Wanted:
  `net::any_address address(machine, card, loop, secret);`, with `address.wait()`.
- `[[nodiscard]] bool broadcast_replies() const noexcept { return !leased_; }` breaks 2:
  who leaves it out has a machine that gets an address from some servers and not from
  others. Wanted: the client finds out itself that the stack has an address of ours.
- `vtr::net::attach_device<&linklocal::broadcast_link_local_arp>(machine, card);` breaks
  2: nothing reminds you of it, and nothing tells when it is missing. Wanted: the host
  adapter does it.
- `machine.set_address_lost_hook(nullptr, nullptr);` breaks 2: whoever forgets this line
  leaves the stack a pointer to an agent that is gone. Wanted:
  `vtr::net::address_loss_report lost(machine, own_address);`, which ends by itself.
- `cable_in(); // a client that has run before believes that it has its address still`
  breaks 2: without it, a client that runs a second time asks nobody. Wanted: every `run`
  begins anew.
