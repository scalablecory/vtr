# mdns: give this machine a name

Your machine is on the network and shows a web page, and whoever wants to see it has to
type 192.168.1.47, until the router gives the machine another number. With this library
they type `coffee.local`. Nobody sets up a server for that: the machines on one network
ask each other. The machine can also say what it offers, and programs that look for such
services then list it.

Whoever types the name needs a computer that knows such names (multicast DNS, "Bonjour" to
some). We have tried ours from Linux, with Avahi and `dig`, and from nothing else yet: try
the computers and phones that you care about, and show the bare address as well.

**On Linux you mostly do not need it.** There Avahi or systemd-resolved does this for the
whole computer, and a program there or on Windows finds its neighbors, or has a name of
its own, with [`neighbors`](../neighbors/USAGE.md). Take this library when the network
stack is in your program: `vtr::net::stack`, in an image that boots by itself or in a
Linux process on a TAP device.

**On that stack you probably want [`net-config`](../net-config/USAGE.md),** which has this
library inside: `net::machine_name` is the name and its services in one object, with the
reason when there is no name, and `find` gives the address of `grinder.local`.
`net::service_browser` tells which printers there are, and which come and go. This page is
about the responder itself: for another network stack, to see what happens in there, and to
learn what the others see. It has a small class to copy, [`finder`](#find-the-others), which
asks and listens for a few seconds.

The names work in one network only: in a house, not through a router and not from outside.
And they prove nothing. Any machine there can say that it is `coffee.local`. Let TLS tell
you whom you talk to.

**The machine tells everybody about itself, unasked.** Its name, its services with their
titles, ports and remarks, and its addresses go to all who are on the network, also to
strangers in a café. A name with the number of the network card in it is the same
everywhere, so the machine can be recognized from one place to the next. Put no secret and
no serial number into any of these texts, and do not run this on a network where the
machine should stay unseen.

## A first program

A coffee machine takes the name `coffee`, and Linux finds it. The machine is this program,
and your PC is its board, [`desk::board`](../../../hal/linux/desk-board/USAGE.md). Between
the two is a TAP device: a network interface of Linux on one side, and on the other a file
through which the program sends and gets whole frames, as a network card would.

<!-- example: examples/mdns_first.cpp -->
```cpp
// A coffee machine at 192.0.2.2 takes the name coffee.local and offers its web page, until Ctrl-C.
// The others on its network are Linux, at the other end of the TAP device tap0.
#include <cstdio>
#include <vtr/desk/board.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/mdns/responder.hpp>
#include <vtr/net/device.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

namespace io = vtr::io;
namespace mdns = vtr::mdns;

// Tells of the name. It becomes ours at `announcing`, and may be another than we asked for.
struct telling {
  void state_changed(mdns::state now, const char* name) noexcept {
    if (now == mdns::state::announcing) {
      std::printf("this machine is %s.local\n", name);
      std::fflush(stdout);
    }
  }
};

// The last number: one service.
using responder = mdns::responder<vtr::net::legacy::udp_socket, vtr::exec::executor, telling,
                                  vtr::alloc::default_pool, 1>;

vtr::task<int> machine_life(vtr::net::stack& machine, vtr::exec::executor& loop,
                            vtr::random::key secret, io::cancel_token stop) {
  auto socket = vtr::net::legacy::udp_bind(machine, mdns::port);
  if (!socket || !machine.join_group(mdns::group)) {
    std::puts("this stack has a responder already, or is full");
    co_return 1;
  }
  vtr::paged_buffer_pool<> buffers{2048};
  const mdns::service web_page[] = {
      {.instance = "Coffee machine", .type = "_http._tcp", .port = 80}};
  responder names(*socket, loop, buffers, &vtr::net::interface_address, &machine,
                  {.seed = secret, .hostname = "coffee", .on_link = &vtr::net::interface_on_link});
  if (!names.set_services(web_page)) {
    std::puts("a text in web_page is not allowed, or too long");
    co_return 1;
  }
  co_await names.run(stop); // and your program beside it, in a vtr::exec::when_all
  co_return 0;
}

int main() try {
  // In an image, your board's card, clock and entropy are in the place of these.
  vtr::desk::board board("tap0");
  vtr::paged_buffer_pool<> frames{2048};
  auto card = board.make_card(frames);

  // The machine: a network stack on the card, and a loop that gives it what the card receives.
  vtr::net::protocol_stack<vtr::net::stack_protocols{.tcp = false}> machine(
      {.secret = vtr::random::make_key(board.entropy()),
       .mac = card.mac(),
       .ip = {.address = io::ipv4_address::from_octets(192, 0, 2, 2), .prefix_length = 24}},
      {.connections = 0, .listeners = 0}, board.loop(), frames, {});
  vtr::net::attach_device(machine, card);
  io::cancel_source over;
  board.loop().spawn(vtr::net::receive_loop(machine, card, frames, over.token()));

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

<!-- output: examples/mdns_first.out -->
```text
$ sudo ip tuntap add dev tap0 mode tap
$ sudo ip address add 192.0.2.1/24 dev tap0
$ sudo ip link set tap0 up
$ sudo ./mdns_first &
this machine is coffee.local
$ avahi-resolve -4 -n coffee.local
coffee.local	192.0.2.2
$ avahi-browse -rt _http._tcp
+   tap0 IPv4 Coffee machine                                Web Site             local
=   tap0 IPv4 Coffee machine                                Web Site             local
   hostname = [coffee.local]
   address = [192.0.2.2]
   port = [80]
   txt = []
```

You need root for the device, and a running Avahi, which most Linux desktops have, with
its tools (`avahi-utils`). `ping coffee.local` works too where Linux asks Avahi for names
(`libnss-mdns`). A firewall has to let UDP port 5353 in on `tap0`, and the kernel has to
allow `io_uring`. In this repository `tools/check.py build -p linux-gcc mdns_first` builds
the program, in `build/linux-gcc/vtr/mdns`. Bring it back with `fg` to end it with Ctrl-C;
`sudo ip link delete tap0` then takes the device away again.

`dig -p 5353 @224.0.0.251 coffee.local`, which you will find on the web, got no answer
with the `dig` that we tried (9.18): it asks the group, and hears only what the group's
own address sends. With the machine's address, `@192.0.2.2`, it works.

- **The name** needs a second at the start. The machine asks three times whether another
  one has it, and answers for it after that.
- **`telling`** is told when the name is ours. Print or show the name that it is given,
  not the one that you asked for: [it may be another](#two-machines-of-one-name).
- **`web_page`** is what a program lists: a title for people, the kind of service, and
  its port. A web page is `_http._tcp`, a printer `_ipp._tcp`; the
  [list of all kinds](https://www.iana.org/assignments/service-names-port-numbers) is
  public. If the name is enough, leave out `set_services` and the last two arguments of
  the type `responder`.
- **The group** is where all these questions go. Without `join_group` the program starts,
  says that it has the name, and hears nobody.
- **`interface_address`** and `interface_on_link` let the responder read the machine's
  address, once a second. When the address changes, it tells the others.
- **`run` works until you cancel its token.** Then it tells the others that the name is
  gone, and ends at once. Let it end before you destroy the responder.
- **`exec::when_all`** runs tasks side by side until all have ended. If one ends by an
  exception, it cancels `stop` for the others. If one just returns, the others go on:
  whoever wants them to end calls `stop.request_cancel()`.
- **The seed** spreads the first questions of machines that start together. Take it from
  the machine's entropy.
- All texts must live as long as the responder, which keeps pointers to them.

In an image, the stack stands on your network card's driver, and `machine_life` stays as
it is. Link `vtr::mdns`, `vtr::netstack` and `vtr::executor`, and for the PC
`vtr::desk-board`. The other programs of this page run in a small house that exists only
in the program ([Testing your program](#testing-your-program)), with `vtr::simulation`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## A name tag to copy

The parts belong together, so here they are in one class. It is yours: take it from
[`name_tag.hpp`](examples/name_tag.hpp). The rest of this page uses it.

<!-- example: examples/name_tag.hpp#tag -->
```cpp
// A name for this machine's IPv4 address, and up to four services under it. A name may have
// letters, digits and hyphens. All texts must live as long as this does.
class name_tag {
  struct watcher {
    name_tag* tag;
    void state_changed(vtr::mdns::state, const char*) noexcept { tag->changed_.set(); }
  };

public:
  using responder = vtr::mdns::responder<vtr::net::legacy::udp_socket, vtr::exec::executor, watcher,
                                         vtr::alloc::default_pool, 4>;

  // Throws state_conflict when `machine` has a responder already, invalid_argument for a text
  // that is not allowed or, with message_too_long, when those of one service do not fit in one
  // packet, and out_of_space when the stack has no room for a socket or a group.
  name_tag(vtr::net::stack& machine, vtr::exec::executor& loop, vtr::random::key secret,
           const char* hostname, std::span<const vtr::mdns::service> offers)
      : machine_(&machine), changed_(loop), socket_(machine.udp_bind(vtr::mdns::port)),
        responder_(socket_, loop, buffers_, &vtr::net::interface_address, &machine,
                   {.seed = secret, .hostname = hostname, .on_link = &vtr::net::interface_on_link},
                   watcher{this}) {
    if (!vtr::mdns::valid_hostname(hostname) || !responder_.set_services(offers)) {
      const bool too_long = responder_.message_size(offers) > responder_.message_room();
      vtr::raise<vtr::invalid_argument>(too_long ? vtr::errc::message_too_long
                                                 : vtr::errc::invalid_argument);
    }
    if (!machine.join_group(vtr::mdns::group))
      vtr::raise<vtr::out_of_space>(vtr::errc::no_space);
  }
  name_tag(const name_tag&) = delete;
  name_tag& operator=(const name_tag&) = delete;
  ~name_tag() { machine_->leave_group(vtr::mdns::group); }

  // Has the name until `stop`, and gives it back, for which it needs the address still. It may
  // run again after it has ended.
  vtr::task<void> run(vtr::io::cancel_token stop) {
    struct running {
      name_tag* tag;
      ~running() {
        tag->running_ = false;
        tag->changed_.set();
      }
    } mark{this};
    running_ = true;
    co_await responder_.run(stop);
  }

  // "coffee", or "coffee-2" if another machine had that. Null while we have none.
  [[nodiscard]] const char* name() const noexcept {
    using vtr::mdns::state;
    const state now = responder_.current();
    return running_ && (now == state::announcing || now == state::serving) ? responder_.hostname()
                                                                           : nullptr;
  }
  // Until the name may have changed, or `stop`. For one caller at a time.
  vtr::task<void> wait_for_change(vtr::io::cancel_token stop) {
    (void)co_await changed_.wait(stop);
    changed_.reset();
  }

  // Call these when the address has changed, and when the cable is in again.
  void address_changed() noexcept { responder_.address_changed(); }
  void link_changed(bool up) noexcept { responder_.link_changed(up); }

  [[nodiscard]] bool running() const noexcept { return running_; }
  [[nodiscard]] const responder& state() const noexcept { return responder_; }

private:
  vtr::net::stack* machine_;
  vtr::sync::event changed_;
  vtr::paged_buffer_pool<> buffers_{2048};
  bool running_ = false;
  vtr::net::legacy::udp_socket socket_;
  responder responder_; // last: it uses the others
};
```

A display shows what `name()` says, and draws again after `wait_for_change`; the
[test below](#testing-your-program) has one.

- **A name** has up to 50 letters, digits and hyphens. "Coffee machine" throws, for it has
  a space; the title of a service may have any letters.
- **A service has to fit into one packet, with its remarks.** A title of 63 letters does,
  with 1,000 bytes of remarks (`txt`) beside it. When it is too much, the exception has the
  code `message_too_long`: `state().message_size(offers)` is what the largest one needs,
  and `state().message_room()` what there is. Four services together may take several
  packets.
- **It is for IPv4.** On a network with IPv6 alone it says "this machine has no address".

The name can stand for the machine's IPv6 addresses too. That takes a stack that was built
with IPv6 (`vtr::net::stack_protocols::ipv6`, off unless you turn it on), and then the
socket, the groups and one more argument differ:

<!-- example: examples/mdns_ipv6.cpp#both -->
```cpp
auto socket = vtr::net::legacy::udp6_bind(machine, mdns::port); // takes IPv4 as well
if (!socket || !machine.join_group(mdns::group) || !machine.join_group6(mdns::group6))
  co_return;
vtr::paged_buffer_pool<> buffers{2048};
mdns::responder names(
    *socket, loop, buffers, &vtr::net::interface_address,
    {.addresses = &vtr::net::interface_ipv6_addresses, .on_link = &vtr::net::interface_on_link6},
    &machine, {.seed = secret, .hostname = "coffee", .on_link = &vtr::net::interface_on_link});
co_await names.run(stop);
```

<!-- output: examples/mdns_ipv6.out -->
```text
coffee.local is 10.0.0.2
coffee.local is fe80::6054:1223:e2a:141f
```

## Two machines of one name

You sell two coffee machines to one house, and both want to be `coffee`:

<!-- output: examples/mdns_twins.out -->
```text
the kitchen's first:
  23.0 s: "Coffee machine" on coffee.local, 10.0.0.2:80
  23.0 s: "Coffee machine (2)" on coffee-2.local, 10.0.0.3:80
the office's first:
  46.0 s: "Coffee machine (2)" on coffee-2.local, 10.0.0.2:80
  46.0 s: "Coffee machine" on coffee.local, 10.0.0.3:80
both at once, after a power cut:
  69.0 s: "Coffee machine (2)" on coffee-2.local, 10.0.0.2:80
  69.0 s: "Coffee machine" on coffee.local, 10.0.0.3:80
names of their own:
  92.0 s: "Coffee machine-000002" on coffee-000002.local, 10.0.0.2:80
  92.0 s: "Coffee machine-000003" on coffee-000003.local, 10.0.0.3:80
eight at once, of one name:
    46 s: all 8 are listed
eight at once, with names of their own:
     3 s: all 8 are listed
```

Whoever comes second gets a 2, for its name and for the title of its service. Nobody sees
two machines under one name. But after a power cut the numbers may change places, as they
do here, and a bookmark on `coffee.local` leads to the other machine. Also, each machine
tries one name after the other, so that eight machines that start at once need most of a
minute until the last one has a name.

So **if there may be two, give each a name of its own**:

<!-- example: examples/mdns_twins.cpp#own -->
```cpp
// "coffee-00002a": a maker gives each network card another number, and here is the end of it.
// The same after each restart.
std::string own_name(const char* what, vtr::io::mac_address mac) {
  char digits[8] = {};
  std::snprintf(digits, sizeof digits, "-%02x%02x%02x", unsigned{mac.bytes[3]},
                unsigned{mac.bytes[4]}, unsigned{mac.bytes[5]});
  return what + std::string(digits);
}
```

Better still, let the owner name the machine, "Kitchen", and keep that in flash. The
number is for the day on which it is unpacked. Should there be two of one name even so,
the library still puts a 2 behind one of them.

A machine keeps its new name until you make another responder: when `coffee` is free
again, `coffee-2` does not go back to it.

## Why does nobody find me?

The responder counts what it hears and sends. The counters, and what it does now, tell
where to look:

<!-- example: examples/name_tag.hpp#why -->
```cpp
// Why nobody finds this machine, from what its responder does now and has counted since
// `before`.
inline const char* why_not_found(const vtr::mdns::responder_stats& before, const name_tag& tag) {
  using stats = vtr::mdns::responder_stats;
  using vtr::mdns::state;
  const auto more = [&](auto counter) { return tag.state().stats().*counter != before.*counter; };

  if (!tag.running())
    return more(&stats::no_buffer) ? "it has ended: no buffer was free" : "it does not run";
  if (tag.state().current() == state::waiting_address)
    return "this machine has no address";
  if (more(&stats::send_failures))
    return "this machine cannot send: no buffer is free, or its network refuses";
  if (more(&stats::receive_errors))
    return "this machine's network stack fails to receive";
  if (more(&stats::conflicts))
    return "another machine has our name, or our service's";
  if (tag.state().current() != state::serving)
    return "the name is new: it is being checked and announced";
  if (more(&stats::answered_multicast) || more(&stats::answered_unicast) ||
      more(&stats::legacy_unicast) || more(&stats::suppressed) || more(&stats::rate_limited))
    return "somebody asked for us, and we sent an answer"; // or just had, for another
  if (more(&stats::queries))
    return "somebody asks, but not for what we have";
  return "we hear no question";
}
```

Compare with a moment since the trouble began, because the counters never go back. This
task does it once a minute, beside the name tag:

<!-- example: examples/mdns_watch.cpp#report -->
```cpp
// Tells of each new name, and once a minute what it hears. Runs beside `tag`.
vtr::task<void> report(name_tag& tag, vtr::exec::executor& loop, io::cancel_token stop) {
  const auto now = [&loop] { return static_cast<double>(loop.now().ns) * 1e-9; };
  mdns::responder_stats before = tag.state().stats();
  vtr::time::instant next = loop.now() + vtr::time::seconds(60);
  bool had_name = false;
  while (!stop.requested()) {
    io::linked_cancel_source late(stop);
    vtr::exec::executor::deadline timer(loop, late.source(), next);
    co_await tag.wait_for_change(late.token());
    const char* name = tag.name();
    if (name != nullptr && !had_name)
      std::printf("%6.1f s: we are %s.local\n", now(), name);
    had_name = name != nullptr;
    if (loop.now() >= next && !stop.requested()) {
      std::printf("%6.1f s: %s\n", now(), why_not_found(before, tag));
      before = tag.state().stats();
      next = loop.now() + vtr::time::seconds(60);
    }
  }
}
```

In [`mdns_watch.cpp`](examples/mdns_watch.cpp) one trouble comes after the other, while a
laptop types `coffee.local` and lists the web pages after 30 seconds:

<!-- output: examples/mdns_watch.out -->
```text
all is well
   1.0 s: we are coffee.local
  30.0 s: coffee.local is 10.0.0.2
  33.0 s: "Coffee machine" on coffee.local, 10.0.0.2:80
  60.0 s: somebody asked for us, and we sent an answer
no address
  33.0 s: coffee.local is not found
  36.0 s: nobody offers _http._tcp
  60.0 s: this machine has no address
questions do not reach us
   1.0 s: we are coffee.local
  33.0 s: coffee.local is not found
  36.0 s: nobody offers _http._tcp
  60.0 s: we hear no question
somebody looks for a printer
   1.0 s: we are coffee.local
  33.0 s: nobody offers _ipp._tcp
  60.0 s: somebody asks, but not for what we have
another machine has the name
   7.8 s: we are coffee-2.local
  30.0 s: coffee.local is 10.0.0.3
  33.0 s: "Coffee machine" on coffee-2.local, 10.0.0.2:80
  65.0 s: another machine has our name, or our service's
```

The last machine is switched on after five seconds. To hear that its name is taken, and to
get the next one, takes it three instead of one.

| It says | Then look at |
|---|---|
| somebody asked for us, and we sent an answer | the other side first: the port that you named, or a firewall there. But we do not know who asked, nor whether the answer arrived: it may be lost on the way back. And whoever wants an IPv6 address gets "there is none", which counts as an answer too |
| somebody asks, but not for what we have | the kind of service: `_http._tcp` on one side and `_https._tcp` on the other never meet. In most houses somebody asks for something all the time, and then it means the same as the next line |
| we hear no question | perhaps nothing is wrong: whoever has had an answer does not ask again for two minutes, and a sleeping phone does not ask at all. Ask now, from a second device that has never seen the name. If it still says so, look at the way between. Another Wi-Fi, a guest network or a second router is another network. Many access points hold back what goes to a group. If you wired this yourself: `join_group` |
| another machine has our name, or our service's | the name that we got instead: `tag.name()`, and `tag.state().instance_name(0)` for the title |
| the name is new: it is being checked and announced | nothing: this takes three seconds. If it says so for longer, another machine wants the same name at the same time |
| this machine has no address | your DHCP client. The name comes by itself a second after the address |
| this machine cannot send: ... | your program: who holds the buffers? The responder sends again after a second |
| this machine's network stack fails to receive | your program: whether it has closed the stack |
| it has ended: no buffer was free | your program. `run` takes one buffer at its start and ends if there is none |
| it does not run | your program: nobody calls `run`, or it has ended |

One more thing it cannot say: a cable that is out looks like a quiet network. Your card's
driver knows. Call `link_changed(true)` when the cable is in again, for the machine may be
in another network now, where somebody has its name.

## What others remember

Each computer keeps what it has heard, and does not ask again for a while. This is a
machine that starts, gets another address after a minute, and is stopped after two, as the
others in the house hear it:

<!-- output: examples/mdns_life.out -->
```text
it starts
   1.0 s: coffee.local is 10.0.0.2, for 120 s; the service, for 4500 s; where the service is, for 120 s;
   2.0 s: coffee.local is 10.0.0.2, for 120 s; the service, for 4500 s; where the service is, for 120 s;
it has another address
  61.0 s: coffee.local is 10.0.0.77, for 120 s; the service, for 4500 s; where the service is, for 120 s;
  62.0 s: coffee.local is 10.0.0.77, for 120 s; the service, for 4500 s; where the service is, for 120 s;
it stops
 120.0 s: coffee.local is 10.0.0.77, for 0 s; the service, for 0 s; where the service is, for 0 s;
name and address go at once
  61.0 s: goodbyes heard: 0
the name goes first
  61.0 s: goodbyes heard: 1
```

- **Stop it, do not just switch it off.** The line "for 0 s" takes the name out of all
  lists. A machine whose power fails says nothing: its address stays with the others
  for up to two minutes, and its service in their lists for up to 75. Nothing is broken
  then. They find nobody behind it, and the machine itself, once it is back, says all
  anew.
- **Another address** costs the name for a second: the machine checks it again before it
  tells the others. `tag.name()` is null meanwhile, so a display shows the bare address.
  It also takes the responder up to a second to see the change, and who asks in that time
  gets the old address. Save that second with a call from the `bind` and `unbind` of your
  DHCP client's host:

<!-- example: examples/mdns_life.cpp#moved -->
```cpp
house.machine.configure({io::ipv4_address::from_octets(10, 0, 0, 77), 24, {}});
tag.address_changed();
```

- **Stop the name before the network.** The goodbye needs the address. If one token stops
  the name and the DHCP client, the address may go first; then nothing is said, and the
  others keep the name for up to two minutes, as in the case "at once" above. So:

<!-- example: examples/mdns_life.cpp#order -->
```cpp
stop_name.request_cancel();
while (tag.running())
  co_await tag.wait_for_change({});
stop_network.request_cancel(); // the address goes here, and not before
```

- **In your own machine** nothing stays: `run` holds nothing when it has ended. The socket
  and the group go with the name tag.

## Find the others

On the native stack `net::machine_name` finds one machine, and `net::service_browser`
follows a service for as long as you like ([net-config](../net-config/USAGE.md)). Another
program can take [`finder.hpp`](examples/finder.hpp), which asks once. This is what you call:

<!-- example: examples/finder.hpp#finder -->
```cpp
struct found_service {
  std::string name; // for people: "Coffee machine"
  std::string host; // "coffee.local"
  vtr::io::ipv4_address address;
  std::uint16_t port = 0;
};

class finder {
public:
  // Anyone can answer, as often as they like: more services than this are left out. One that
  // nobody gives an address for makes room for the next.
  static constexpr std::size_t most = 32;

  finder(vtr::net::stack& machine, vtr::exec::executor& loop) : machine_(&machine), loop_(&loop) {}

  // The address of "coffee.local", from whoever answers first. Nothing after three seconds.
  vtr::task<std::optional<vtr::io::ipv4_address>> find_host(const char* host,
                                                            vtr::io::cancel_token stop) {
    vtr::dns::name wanted;
    if (!wanted.assign(host))
      co_return std::nullopt;
    auto socket = machine_->udp_bind(0); // any port: whoever hears it answers to this one
    for (int attempt = 0; attempt < 3 && !stop.requested(); ++attempt) {
      co_await ask(socket, wanted, vtr::dns::type_a);
      const vtr::time::instant end = loop_->now() + vtr::time::seconds(1);
      while (true) {
        const vtr::lease answer = co_await next_answer(socket, end, stop);
        if (answer.empty())
          break;
        std::optional<vtr::io::ipv4_address> address;
        each_record(answer, vtr::dns::type_a, [&](const record& r) {
          if (equal(r.rname, wanted))
            address = address_in(r);
        });
        if (address)
          co_return address;
      }
    }
    co_return std::nullopt;
  }

  // Who offers "_http._tcp"? Takes three seconds, because nobody can say that all have
  // answered, and up to ten while there is news. A machine does not find its own services.
  vtr::task<std::vector<found_service>> find_services(const char* type,
                                                      vtr::io::cancel_token stop) {
    std::vector<found_service> complete;
    vtr::dns::name wanted;
    if (!wanted.assign((std::string(type) + ".local").c_str()))
      co_return complete;
    std::vector<entry> found;
    auto socket = machine_->udp_bind(0);
    bool news = true;
    for (int round = 0; (round < 3 || (news && round < 10)) && !stop.requested(); ++round) {
      const std::size_t before = found.size();
      if (std::ranges::count_if(found, has_address) < static_cast<std::ptrdiff_t>(most))
        co_await ask(socket, wanted, vtr::dns::type_ptr, found);
      int asked = 0; // most answers have told it all; ask for what is missing, a few at a time
      for (entry& e : found)
        if (!has_address(e) && e.attempts < 3 && asked < 6) {
          ++e.attempts;
          ++asked;
          co_await ask(socket, e.port == 0 ? e.instance : e.host,
                       e.port == 0 ? vtr::dns::type_srv : vtr::dns::type_a);
        }
      const vtr::time::instant end = loop_->now() + vtr::time::seconds(1);
      while (true) {
        const vtr::lease answer = co_await next_answer(socket, end, stop);
        if (answer.empty())
          break;
        take(answer, wanted, found);
      }
      news = asked != 0 || found.size() != before;
    }
    for (const entry& e : found)
      if (has_address(e))
        complete.push_back({text(e.instance, wanted.size), text(e.host, 1), e.address, e.port});
    co_return complete;
  }
```

The laptop of this page lists services with it. It is good for "look for a printer now",
and not for a list that stays right: it does not hear when somebody comes or goes.

- What it finds was written by strangers. A character that could steer a display, or turn
  the direction of the text, becomes a question mark, and it never trusts a length. Before
  you put a title into a web page, escape it as any other foreign text.
- It takes at most 32 services. Names without an address make room for others. But a
  stranger who invents enough whole services, and answers before the coffee machine, hides
  it, and so does one who fills the socket's queue with answers. In
  [`mdns_crowd.cpp`](examples/mdns_crowd.cpp) one sits nearer to the laptop than the
  coffee machine does:

<!-- output: examples/mdns_crowd.out -->
```text
somebody invents 32 names, and no address for any
  15.0 s: "Coffee machine" on coffee.local, 10.0.0.67:80
somebody invents 20 whole services
   8.0 s: 21 services, the coffee machine among them
somebody invents 100 whole services
   8.0 s: 32 services, the coffee machine is not among them
somebody has a title with a purpose
   8.0 s: "??2J???exe.moc" on stranger.local, 10.0.0.66:80
   8.0 s: "Coffee machine" on coffee.local, 10.0.0.67:80
```

- It finds only answers that come in whole packets, as this library's do. For a machine
  that sends larger ones, give the stack `machine.enable_reassembly(pool)` with a buffer
  pool of its own.
- Two network cards on one network are two machines for these names, and rivals: run one
  responder on one of the two.
- It asks over IPv4 only, and does not give you the remarks that a service may have in its
  TXT record. Your own service can have some: `mdns::service::txt`, in the raw form of
  such a record, each remark after a byte with its length.
- It keeps nothing, so "not found" does not tell a machine that said goodbye from one that
  lost its power.
- It has met only responders of this library and the crooked ones of our tests, not yet
  the printers of a real house. A device that answers only to the whole group, and not to
  the one who asks, stays unseen: the class does not listen there.

## Know what it costs

[`mdns_cost.cpp`](examples/mdns_cost.cpp) lets a responder run for 23 hours, in which a
laptop asks for it once an hour. It counts the memory of this type, in the frames of a
coroutine that runs it:

<!-- example: examples/mdns_cost.cpp#type -->
```cpp
template <std::size_t Services>
using responder = mdns::responder<vtr::net::legacy::udp_socket, vtr::exec::executor,
                                  mdns::no_observer, my_frames, Services>;
```

<!-- example: examples/mdns_cost.cpp#yours -->
```cpp
// Your coroutine, which runs the responder.
template <class Responder>
vtr::task<void> yours(std::allocator_arg_t, my_frames&, Responder& names, io::cancel_token stop) {
  co_await names.run(stop);
}
```

With GCC 14 in this repository's debug build:

<!-- output: examples/mdns_cost.gcc.out -->
```text
a name
the responder: 1336 bytes
frames:        at most 3880 bytes at once
buffers:       at most 2 of 2048 bytes at once
messages sent: 29, for 23 questions
wakeups:       82834
a name and a service
the responder: 2568 bytes
frames:        at most 4048 bytes at once
buffers:       at most 2 of 2048 bytes at once
messages sent: 29, for 23 questions
wakeups:       82834
the same, with .address_poll = zero
the responder: 2568 bytes
frames:        at most 4048 bytes at once
buffers:       at most 2 of 2048 bytes at once
messages sent: 29, for 23 questions
wakeups:       37
```

Clang 20 in its optimized one:

<!-- output: examples/mdns_cost.clang.out -->
```text
a name
the responder: 1336 bytes
frames:        at most 2568 bytes at once
buffers:       at most 2 of 2048 bytes at once
messages sent: 29, for 23 questions
wakeups:       82834
a name and a service
the responder: 2568 bytes
frames:        at most 2624 bytes at once
buffers:       at most 2 of 2048 bytes at once
messages sent: 29, for 23 questions
wakeups:       82834
the same, with .address_poll = zero
the responder: 2568 bytes
frames:        at most 2624 bytes at once
buffers:       at most 2 of 2048 bytes at once
messages sent: 29, for 23 questions
wakeups:       37
```

- **Where is it allocating?** Only for coroutine frames, from the default pool, or from an
  allocator of your own as here. It holds one buffer all the time, and a second one while
  it sends. Buffers of 2048 bytes are enough: no message is larger than a packet. If your
  network has smaller packets than Ethernet's 1500 bytes, say so with `.mtu`.
- **It wakes the machine once a second** to look at the address. If your program calls
  `address_changed()` at each change, set `.address_poll = vtr::time::duration::zero()`.
  Then it wakes only when a message comes. Forget one such call, and the next one who asks
  gets the old address.

## When it goes wrong

A name that is taken, a missing address or a full network never throws. Only memory that
runs out for its coroutine frames ends `run`, with `vtr::out_of_space`: catch that around
the name tag, wait a little, and make it again. `run` also returns at once when no buffer
is free at its start, and that is not an exception: `state().stats().no_buffer` tells it.

[`mdns_strangers.cpp`](examples/mdns_strangers.cpp) invites three bad guests, each for a
minute:

<!-- output: examples/mdns_strangers.out -->
```text
it wants every name, and is there before us
    10 s: name: none      sent  10, heard 11
    70 s: name: none      sent  70, heard 71
    80 s: name: coffee-71 sent  75, heard 71
it wants every name, and comes after 10 s
    10 s: name: coffee    sent   5, heard 0
    70 s: name: none      sent  66, heard 61
    80 s: name: coffee-61 sent  71, heard 61
it asks a thousand times a second
    10 s: name: coffee    sent   5, heard 0
    70 s: name: coffee    sent  65, heard 60000
    80 s: name: coffee    sent  65, heard 60000
it sends noise, a thousand times a second
    10 s: name: coffee    sent   5, heard 0
    70 s: name: coffee    sent   5, heard 60000
    80 s: name: coffee    sent   5, heard 60000
```

| A stranger | What happens |
|---|---|
| says "that is mine" to every name | the machine has no name for as long as that goes on, and tries another one each second. It ends as `coffee-71` or so, and stays that. Its address still works: show it when `name()` is null |
| answers for our name with its own address | whoever asks may believe the stranger. Nothing in these names prevents it |
| asks without end | it gets one answer a second for all, not one for each question |
| asks from any other port | it gets an answer each time, as `finder` does: about as much work as each question makes for it. From outside your network nobody gets one: such a question is answered to the group, once a second at most |
| sends noise | it is thrown away |

## Testing your program

[`small_house.hpp`](examples/small_house.hpp) is a network that exists only in the
program, with a machine, at 10.0.0.2, and a laptop that looks for it. Its time is a
number, so the eleven seconds of this take none:

<!-- example: examples/mdns_house.cpp#house -->
```cpp
vtr::task<void> somebody(small_house& house, name_tag& tag, io::cancel_source& stop) {
  co_await house.type_in("coffee.local");
  house.loop.spawn(tag.run(stop.token())); // somebody switches the machine on
  co_await house.loop.sleep_for(vtr::time::seconds(2));
  co_await house.type_in("coffee.local");
  co_await house.list("_http._tcp");
  stop.request_cancel(); // and off
  co_await house.type_in("coffee.local");
}
```

<!-- output: examples/mdns_house.out -->
```text
   3.0 s: coffee.local is not found
   5.0 s: coffee.local is 10.0.0.2
   8.0 s: "Coffee machine" on coffee.local, 10.0.0.2:80
  11.0 s: coffee.local is not found
```

What does your program show when its name is taken, or when its address comes late? This
is the coffee machine's display:

<!-- example: examples/mdns_app_test.cpp#code -->
```cpp
// The code under test: a coffee machine, whose display tells how to reach it.
struct coffee_machine {
  std::string display = "starting";

  vtr::task<void> run(vtr::net::stack& machine, vtr::exec::executor& loop, vtr::random::key secret,
                      io::cancel_token stop) {
    const mdns::service web_page[] = {
        {.instance = "Coffee machine", .type = "_http._tcp", .port = 80}};
    name_tag tag(machine, loop, secret, "coffee", web_page);
    io::linked_cancel_source both(stop); // or when one of the two ends by an exception
    co_await vtr::exec::when_all(both.source(), tag.run(both.token()),
                                 show(tag, machine, both.token()));
  }

private:
  vtr::task<void> show(name_tag& tag, vtr::net::stack& machine, io::cancel_token stop) {
    while (!stop.requested()) {
      const io::ipv4_address address = machine.interface().address;
      if (tag.name() != nullptr) {
        display = "http://" + std::string(tag.name()) + ".local"; // the name it has, not "coffee"
      } else if (!address.is_any()) {
        char text[16] = {};
        io::format(address, text);
        display = std::string("http://") + text; // while the name is checked
      } else {
        display = "coffee only";
      }
      co_await tag.wait_for_change(stop);
    }
    display = "off";
  }
};
```

It gets the stack and the loop from outside, and that is all that a test needs:

<!-- example: examples/mdns_app_test.cpp#test -->
```cpp
vtr::task<void> look(small_house& house, coffee_machine& machine, io::cancel_source& stop) {
  for (const double seconds : {0.5, 9.5, 20.0}) {
    co_await house.loop.sleep_for(vtr::time::milliseconds(static_cast<int>(seconds * 1000)));
    std::printf("%6.1f s: %s\n", house.seconds(), machine.display.c_str());
    if (house.seconds() >= 10 && house.machine.interface().address.is_any())
      house.machine.configure({io::ipv4_address::from_octets(10, 0, 0, 2), 24, {}});
  }
  stop.request_cancel();
}

vtr::task<void> both(small_house& house, coffee_machine& machine) {
  io::cancel_source stop;
  co_await vtr::exec::when_all(
      stop, machine.run(house.machine, house.loop, vtr::random::key{1, 2}, stop.token()),
      look(house, machine, stop));
}

bool test(const char* what, small_house& house) {
  std::printf("%s\n", what);
  coffee_machine machine;
  const bool ran = house.run(both(house, machine));
  std::printf("   at the end: %s\n", machine.display.c_str());
  return ran;
}
```

<!-- example: examples/mdns_app_test.cpp#cases -->
```cpp
small_house alone;
bool ran = test("alone:", alone);

small_house with_a_twin;
name_tag twin(with_a_twin.net.add_host(3).net, with_a_twin.loop, vtr::random::key{3, 4}, "coffee",
              {});
io::cancel_source stop_twin;
with_a_twin.loop.spawn(twin.run(stop_twin.token()));
ran &= test("another machine is coffee already:", with_a_twin);
stop_twin.request_cancel();
ran &= with_a_twin.net.run_until([&] { return !twin.running(); });

small_house without_an_address;
without_an_address.machine.configure({});
ran &= test("the address comes after 10 s:", without_an_address);
```

<!-- output: examples/mdns_app_test.out -->
```text
alone:
   0.5 s: http://10.0.0.2
  10.0 s: http://coffee.local
  30.0 s: http://coffee.local
   at the end: off
another machine is coffee already:
   0.5 s: http://10.0.0.2
  10.0 s: http://coffee-2.local
  30.0 s: http://coffee-2.local
   at the end: off
the address comes after 10 s:
   0.5 s: coffee only
  10.0 s: coffee only
  30.0 s: http://coffee.local
   at the end: off
```

Copy [`small_house.hpp`](examples/small_house.hpp) and `finder.hpp` into your tests.
`house.net.add_host(3).net` is the stack of another machine, at 10.0.0.3, and a name tag
on it is a neighbor that has the name. `house.type_in("coffee.local")` and
`house.list("_http._tcp")` print what the laptop finds. The clock jumps to where something
happens, and with the same seeds every run is the same.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The responder itself is ready for work: Avahi and `dig` find the names that it gives, in
this repository's tests. By itself it takes a class to set it up. On the native stack
[`net-config`](../net-config/USAGE.md) has that class, the reason why there is no name, and
the search for others, so this list is of what remains.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `class name_tag {` breaks 1: a socket on the one possible port, the one possible group,
  buffers, and an address to look up, before there is a name. Wanted: a responder that
  takes its socket whole and throws its failures.
- `if (!names.set_services(web_page)) {` breaks 2: false for five different mistakes, and
  a name that is too long is found out only by a `run` that returns. Wanted: an exception
  that names the text, as `net::machine_name` throws.
- Held by the release check: `vtr/mdns/responder.hpp config`.
