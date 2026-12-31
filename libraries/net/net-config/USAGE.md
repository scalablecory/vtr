# net-config: set up the network of a device without an operating system

A fridge asks a web page how cold to be. On Linux that is a few lines, for the system has
the network: an address, the name servers, an eye on the cable. Your fridge has no system,
only your program. Here all of that is one object, `net::machine`, and the program is the
same few lines. When something fails, the display says in words what is wrong: the cable,
the address, the name or the other end.

You can also take the parts one by one: an object that has the address, one that has a
name such as `coffee.local`, one that knows which printers there are. A program on Linux
or Windows needs none of them, and takes `net::system_network`
([on Linux](../../../hal/linux/net-linux/USAGE.md)).

| You want | Take |
|---|---|
| to reach others by name, and be reached, on a device with one network card | `net::machine` |
| | **or the parts, on a stack that you have made:** |
| the address that a router or a company's server gives | `net::leased_address` |
| the same, and one that works on a bare cable while there is no server | `net::any_address` |
| the same for IPv6 | `net::any_address6` |
| the address of `www.example.com` | `net::resolver` |
| a name, `coffee.local`, and to be listed with what you offer | `net::machine_name` |
| the address of `grinder.local` | `find` of a `net::machine_name` |
| to know which printers there are, and which come and go | `net::service_browser` |

## A first program

You can run the fridge on a Linux PC now, in a real network with a real DHCP server,
`dnsmasq`:

<!-- example: examples/fridge_first.cpp -->
```cpp
// The fridge on your PC, until Ctrl-C. Its network is Linux, at the other end of the TAP device
// tap0.
#include "fridge.hpp"

#include <vtr/desk/board.hpp>
#include <vtr/net/run.hpp>
#include <vtr/net_config/machine.hpp>

int main() try {
  desk::board board("tap0"); // your PC; the fridge itself has another board
  net::machine net(board, {.hostname = "fridge-3"});
  net::run(net, [&](auto& on) { return keep_cold(on, board.off()); });
  std::println("the fridge is off");
} catch (const failure&) {
  return 1; // no such device, or it is not up: the board has said so
}
```

What the fridge does is one function, which knows nothing of the PC. It is in
[`fridge.hpp`](examples/fridge.hpp), with its includes: `<vtr/web/client.hpp>` has the
page and `<vtr/core/failure.hpp>` what is caught.

<!-- example: examples/fridge.hpp#fridge -->
```cpp
using namespace vtr;
using namespace vtr::literals;

// The number on the page, if there is nothing else and a fridge can do that.
inline std::optional<int> degrees_in(std::string_view page) {
  int degrees = 0;
  const char* const end = page.data() + page.size();
  const auto read = std::from_chars(page.data(), end, degrees);
  const std::string_view rest(read.ptr, end);
  if (read.ec != std::errc{} || degrees < 1 || degrees > 9 ||
      rest.find_first_not_of(" \r\n") != rest.npos)
    return std::nullopt;
  return degrees;
}

// Looks, and two seconds later again, for as long as the fridge is on. Whatever the network does,
// it goes on cooling as before, and its display says what is wrong.
template <net::network Network>
task<void> keep_cold(Network& net, io::cancel_token off) {
  web::client web(net);
  std::string on_display;
  const auto display = [&](std::string line) {
    if (line != on_display)
      std::println("display: {}", line);
    std::fflush(stdout);
    on_display = std::move(line);
  };
  while (!off.requested()) {
    try {
      auto page = co_await web.get("http://lab.example/degrees", {.within = 15_s}, off);
      if (page && !page->ok()) {
        display(std::string(page->reason()));
      } else if (page) {
        const auto text = co_await page->text(100, off);
        const auto degrees = degrees_in(text.value_or(""));
        if (text)
          display(degrees ? std::format("{} degrees", *degrees) : "no number from 1 to 9 there");
      }
    } catch (const failure& e) { // no cable, no address, no such name, nobody answers
      display(e.what());
    }
    (void)co_await net.loop().sleep_for(2_s, off);
  }
}
```

A `page` or a `text` is empty when `off` came first. Everything else that goes wrong is a
`failure`, also a page of more than the 100 bytes. `within` is how long one look may take.

[`desk::board`](../../../hal/linux/desk-board/USAGE.md) is your PC in the part of the
device. Its network card is a TAP device: Linux has one end of the cable, as `tap0`, and
the program the other. Four days of the fridge, each in a network of its own. `...` stands
for the first lines again, up to the one that follows:

<!-- output: examples/fridge_first.out -->
```text
$ unshare -rn
# ip link set lo up
# ip tuntap add dev tap0 mode tap
# ip address add 10.0.0.1/24 dev tap0
# ip link set tap0 up
# dnsmasq -d -C /dev/null -hR5 --leasefile-ro -i tap0 -F 10.0.0.50,10.0.0.99 --address=/lab.example/10.0.0.1 2> server.log &
# sleep 1
# echo 4 > degrees
# python3 -m http.server 80 2> web.log &
# ./fridge_first &
display: 4 degrees
# dig +short @10.0.0.1 fridge-3
10.0.0.94
# echo 3 > degrees
display: 3 degrees
# rm degrees
display: 404 File not found
# kill %2
display: nobody answers there
# kill %3
the fridge is off
# grep -o DHCPRELEASE.* server.log
DHCPRELEASE(tap0) 10.0.0.94 02:d0:ac:07:ef:fc
$ unshare -rn
...
# ./fridge_first &
display: 4 degrees
# ip link set tap0 carrier off
display: this machine has no link: no cable is plugged in, or its other end is off
# ip link set tap0 carrier on
display: 4 degrees
$ unshare -rn
...
# ip link set tap0 up
# ./fridge_first &
display: this machine has no address: nobody on its network gave it one
$ unshare -rn
...
# dnsmasq -d -C /dev/null -hR5 --leasefile-ro -i tap0 -F 10.0.0.50,10.0.0.50 -G 02:00:00:00:00:09,10.0.0.50 2> server.log &
# sleep 1
# ./fridge_first &
display: this machine has no address: nobody on its network gave it one
```

- **A good day:** the machine gets an address, finds `lab.example` and has the page, all
  within seven seconds, and the network knows it as `fridge-3`. Then somebody changes the
  number, loses the file and switches the web server off. The fridge goes on cooling as
  before, and gives its address back at the end.
- **The cable is out.** `carrier off` does that to a TAP device. The display says so
  within ten seconds, `.cable_patience`, for connections survive a pull that is shorter. A
  name that is asked for in that time may still fail with "no name server answered", and
  the next look finds it. After a longer pull the machine may be in another network, so it
  asks for an address anew.
- **No DHCP server, or none of its addresses is left:** nothing happens for 15 seconds,
  the `within` of the first look. The display cannot tell the two apart, as such a server
  says nothing. The machine asks on, and `dnsmasq` tells you in `server.log`: "no address
  available".

Nobody wrote any of that in `keep_cold`.

`unshare -rn` gives one shell a network of its own, where you may do all this without
being root and where nothing reaches your real network. Your system has to allow that, and
to have `/dev/net/tun`, `io_uring`, `ip`, `dnsmasq`, `dig` and `python3`. In this
repository `tools/check.py build -p linux-gcc fridge_first` builds the program, in
`build/linux-gcc/vtr/net-config`; go there first. `-C /dev/null` and `-hR` keep `dnsmasq`
from your system's settings, and with the `5` of `-hR5` it leaves out a check of its own
that takes three seconds. It runs until you type `kill %1`, also after you have left the
shell.

On a real device only the board is another one, and `main` has the same two lines:
`net::machine net(board, {.hostname = "fridge-3"})` and `net::run(net, ...)`. The board is
an object of yours that says where the time, the random numbers, the interrupts and the
network card come from. [`examples/fridge`](../../../examples/fridge/README.md) has one
for a PC with an Intel card, in 50 lines to copy, and an image that boots on it.

- **The first request waits for an address**, which takes four to seven seconds after the
  start: the server's answer, and then a question to the neighbors whether somebody has
  that address. `.within` counts from the call, so give a call that may be the first one
  15 seconds.
- **`net::run` starts the network, runs your program and ends the network:** open
  connections get a second for their last bytes, and the server gets its address back.
  Start what runs beside your program with `on.loop().spawn`: `net::run` waits for that.
  It does not wait for a coroutine that you let go with `vtr::start_detached`. That one is
  told `not_running` afterwards, so the network must outlive it, as a `static` one does.
- **It takes its memory in pages,** as they are needed. On the PC with the Intel card the
  network rests in 812 KiB, of which the card's receive buffers are 512.
  A request takes 112 KiB more while it runs, coroutine frames, TCP buffers and all, and
  96 of them stay in the pools for the next one.

Link `vtr::net-config` and `vtr::web-client`, and for the PC `vtr::desk-board`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Only the address

A coffee machine shows on its display how to reach it. It has a stack of its own making,
`vtr::net::stack`, and wants nothing but the address:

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

void test(const char* what, manner of_the_server) {
  net::testing::office office;
  office.dhcp.now = of_the_server;
  coffee_machine coffee;
  io::cancel_source stop;
  office.loop.spawn(coffee.run(office.machine, office.loop, vtr::random::key{1, 2}, stop.token()));
  office.run_for(vtr::time::seconds(20));
  std::printf("%s: %s\n", what, coffee.display.c_str());
  office.finish(stop);
}

int main() {
  test("a good server", manner::honest);
  test("no server", manner::silent);
  test("one that takes its offer back", manner::refuses);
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
constant outside a test. (`net::machine` takes its seeds from the board.)

## An address with no server around

Somebody connects a laptop to your machine with one cable, or the router is not there yet.
`any_address` waits ten seconds for a server (`.patience`), then takes a number that
starts with 169.254, as the laptop does, and goes on asking. It needs the network card
too:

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

`wait_for_address` gives the address once it may be used: nobody else on the network has
it. Without one it gives `timed_out` at the limit, or `canceled` when its token was
requested or `run` has ended. Leave the limit out and it waits for as long as `run` does.
`leased_address` and `any_address` have the same call.

`name_servers` holds three at most, the best first. They come from the DHCP or DHCPv6
server, and for IPv6 from the routers too. One whose time is over leaves the list, and
`wait_for_change` tells.

## Ask for a name of the internet

The coffee machine orders its beans from `www.example.com`. A `net::resolver` finds the
address: it asks the name servers that came with the machine's own address, or with both,
so there is nothing to set up. This machine has an address of each family:

<!-- example: examples/coffee_beans.cpp#machine -->
```cpp
struct coffee_machine {
  std::string line4 = "starting", line6 = "starting"; // the two lines of the display
  std::string shop = "not looked up";

  vtr::task<void> run(net::stack& machine, vtr::exec::executor& loop,
                      std::array<vtr::random::key, 3> secrets, io::cancel_token stop) {
    net::leased_address four(machine, loop, {.seed = secrets[0]});
    net::any_address6 six(machine, loop, {.seed = secrets[1]});
    net::resolver names(machine, loop, {.seed = secrets[2]}, four, six); // asks their servers
    io::linked_cancel_source all(stop);
    co_await vtr::exec::when_all(all.source(), four.run(all.token()), six.run(all.token()),
                                 show(four, line4, all.token()), show(six, line6, all.token()),
                                 find_shop(four, names, all.token()));
  }

private:
  // The same for both: an address, or why there is none.
  static vtr::task<void> show(auto& address, std::string& line, io::cancel_token stop) {
    auto now = address.now();
    while (true) {
      line = now.address.is_any() ? describe(now.trouble) : io::text(now.address).c_str();
      const auto next = co_await address.wait_for_change(now, stop);
      if (!next)
        co_return;
      now = *next;
    }
  }
  vtr::task<void> find_shop(net::leased_address& address, auto& names, io::cancel_token stop) {
    if (!co_await address.wait_for_address(stop))
      co_return;
    const auto found = co_await names.resolve("www.example.com", vtr::dns::family::ipv4, stop);
    shop = found.count > 0 ? io::text(found.v4(0)).c_str() : describe(found.code);
  }
};
```

The test tries it in four networks:

<!-- example: examples/coffee_beans.cpp#test -->
```cpp
void test(const char* what, auto set_up) {
  net::testing::office office;
  set_up(office);
  coffee_machine coffee;
  io::cancel_source stop;
  office.loop.spawn(
      coffee.run(office.machine, office.loop, {{{1, 2}, {3, 4}, {5, 6}}}, stop.token()));
  office.run_for(vtr::time::seconds(20));
  std::printf("%s\n  %s\n  %s\n  the shop: %s\n", what, coffee.line4.c_str(), coffee.line6.c_str(),
              coffee.shop.c_str());
  office.finish(stop);
}

int main() {
  using office = net::testing::office;
  test("both servers:", [](office& o) { o.router6 = office::router::managed; });
  test("addresses of one's own:", [](office& o) { o.router6 = office::router::prefix; });
  test("a server without addresses:", [](office& o) {
    o.router6 = office::router::managed;
    o.dhcp6.now = manner::has_none;
  });
  test("no IPv6, and a shop that has closed:",
       [](office& o) { o.name_server.hosts[0].name = nullptr; });
}
```

<!-- output: examples/coffee_beans.out -->
```text
both servers:
  10.0.0.50
  2001:db8::50
  the shop: 192.0.2.10
addresses of one's own:
  10.0.0.50
  2001:db8:0:1:...
  the shop: 192.0.2.10
a server without addresses:
  10.0.0.50
  a server answers, but has no address for us
  the shop: 192.0.2.10
no IPv6, and a shop that has closed:
  10.0.0.50
  no router tells of an address
  the shop: there is no such name
```

- **Wait for an address first**, as `find_shop` does. Before there is one a lookup ends at
  once with "no name server is known".
- **Give it a limit** when somebody waits:
  `names.resolve(name, vtr::dns::family::ipv4, vtr::time::seconds(4), stop)`. Without one
  it takes as long as the servers may, ten seconds for one that is silent.
- **Many names?** Start all the lookups at once: a hundred take some 20 milliseconds
  longer than one. The questions leave 64 at once and then one each half millisecond, so a
  lookup that you start behind a thousand others waits 0.47 seconds for its turn, which
  count in its limit.
- **Another network?** New servers are asked from the next lookup on, and what the old
  ones said is forgotten. After `cable_in()` of the address object call `flush()` here.
- **To connect to a name** give the resolver to a `dns::connector`. The guide of
  [dns](../dns/USAGE.md#connect-by-name) shows how, and says which names it does not know:
  there is no hosts file, and names under `.local` are for the next section.

## A name, and who else is there

The coffee machine wants to be found as `coffee.local`, and to be in the list of web pages
that a phone or a laptop shows. It looks for the grinder, and follows the printers and the
bean shops of the house:

<!-- example: examples/coffee_and_neighbors.cpp#machine -->
```cpp
constexpr mdns::service web_page{.instance = "Coffee machine", .type = "_http._tcp", .port = 80};

// Where the grinder is, from whoever answers first.
vtr::task<void> find_grinder(auto& names, io::cancel_token stop) {
  const auto grinder = co_await names.find("grinder.local", vtr::time::seconds(3), stop);
  std::printf("the grinder: %s\n", grinder ? io::text(*grinder).c_str() : "not here");
}

// Tells of each service that is found, changes or goes, until `stop`.
vtr::task<void> follow(net::service_browser& services, io::cancel_token stop) {
  while (const auto news = co_await services.next(stop))
    std::printf("%s: %s at %s\n", describe(news->what), news->name,
                io::text(news->address).c_str());
}

vtr::task<void> machine_life(net::stack& machine, vtr::exec::executor& loop,
                             vtr::random::key secret, io::cancel_token stop) {
  net::machine_name names(machine, loop, {.seed = secret, .hostname = "coffee"}, web_page);
  net::service_browser printers(names, "_ipp._tcp");
  net::service_browser shops(names, "_beans._tcp"); // as many as there are types to follow
  io::linked_cancel_source all(stop);
  co_await vtr::exec::when_all(all.source(), names.run(all.token()), printers.run(all.token()),
                               shops.run(all.token()), find_grinder(names, all.token()),
                               follow(printers, all.token()), follow(shops, all.token()));
}
```

The test gives it three neighbors, asks from a laptop, and switches the printer off, on,
and off by its plug:

<!-- example: examples/coffee_and_neighbors.cpp#test -->
```cpp
int main() {
  net::testing::office office;
  office.give_addresses(); // this test is not about them
  auto& grinder = office.add_neighbor("grinder");
  auto& printer =
      office.add_neighbor("printer", {.instance = "Laser", .type = "_ipp._tcp", .port = 631});
  office.add_neighbor("roaster", {.instance = "Küche", .type = "_beans._tcp", .port = 7000});
  io::cancel_source stop;
  office.loop.spawn(
      machine_life(office.machine, office.loop, vtr::random::key{1, 2}, stop.token()));
  office.run_for(vtr::time::seconds(5));
  std::printf("a laptop finds coffee.local: %s\n",
              office.laptop_finds("coffee.local") ? "yes" : "no");
  printer.switch_off(); // says goodbye
  office.run_for(vtr::time::seconds(5));
  printer.switch_on();
  office.run_for(vtr::time::seconds(5));
  printer.pull_plug(); // says nothing: its address is good for two minutes
  office.run_for(vtr::time::seconds(150));
  grinder.switch_off();
  office.finish(stop);
}
```

<!-- output: examples/coffee_and_neighbors.out -->
```text
found: Küche at 10.0.0.12:7000
found: Laser at 10.0.0.11:631
the grinder: 10.0.0.10
a laptop finds coffee.local: yes
gone: Laser at 10.0.0.11:631
found: Laser at 10.0.0.11:631
gone: Laser at 10.0.0.11:631
```

- **The name takes about a second.** The machine first asks whether somebody has it. If so
  it becomes `coffee-2`, for good. `names.name()` is the one it has, `wait_for_name` waits
  for it, and `now()` and `wait_for_change` tell its `trouble` as those of an address do.
- **`next` tells what is new to you**, and waits until something is. A service that came
  and went while you were busy is not told. `each` goes through all that are there now,
  for a list that you draw anew.
- **A printer without power stays for two minutes.** It said nothing, so it is believed
  until its time is over. One that is switched off says goodbye and goes at once.
- **Beside an address object** put `names.run` first in the `when_all`: at the end the
  goodbye then goes out before the address does.
- **Names come from strangers.** What would upset a display, a line's end for one, is a
  question mark in `news->name`. `news->label()` has the bytes that tell two services
  apart.
- **No name wanted?** With `net::machine`, `net::service_browser printers(net,
  "_ipp._tcp")` follows the printers alone; with a stack of your own it is
  `net::lone_service_browser printers(machine, loop, {.seed = secret, .type =
  "_ipp._tcp"})`. A machine has either that or a `machine_name`.

A phone's list wants `.type` to be a registered one; `_http._tcp` is a web page. How to
say more about a service is in the guide of [mdns](../mdns/USAGE.md), which does the work.

## When it goes wrong

With `net::machine` the call that failed says it, as the first program shows. The machine
itself goes on: it asks for an address until it has one. `net.trouble()` tells without a
call whether the cable, the address or the name server is missing, `net.own_address()`
where others reach the machine, and `net.ipv4().now().trouble` why there is no address, in
the words below.

- **A network with IPv6 alone, or IPv4 alone,** needs nothing from you. An address of the
  family that is missing fails at once, except in the first 40 seconds after the start or
  the cable's return (`.patience`), when the answer may still be on its way. A server that
  answers under the family that is there is reached without that wait.
- **A power cut ends, and the router starts with your machine.** For a minute or so its
  name server says that it cannot answer. The first lookup asks it again for up to 40
  seconds, and fails with `names_failed` when the router needs longer: ask again later.
- **What was open when the cable went for long** ends with an error, and never hangs.

The parts tell more. The network never makes `run` of an address object throw or give up.
It goes on asking, about once a minute, and `trouble` has what became of the last question
for an address:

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

A name has fewer troubles: the machine has no address yet, the name is still being
checked, another machine has it (the next one comes by itself), and the last three above.

- **"not here" from `find`** means that nobody answered in time. The machine may be off,
  in another network, or behind a Wi-Fi router that keeps its guests apart. A machine does
  not find itself.
- **A service that nobody sees** has another type than they look for, or `names.run` is
  not running. A browser made of `names` hears nothing without it either.
- **A program that keeps too many** follows a type that a stranger can offer thousands of.
  `{.most = 100}` as the third argument is where it ends, and `left_out()` counts the
  rest.

- **When the cable comes back**, call `cable_in()` of an address object of your own
  (`net::machine` does it for you). The machine may be in another network,
  where its old address is of no use and the server says nothing about it. The call lets
  go of the address and asks as at the start; it costs the open connections.
- **What is thrown** is a mistake of the program, when the object is made:
  `vtr::state_conflict` when the stack has another such object already,
  `vtr::invalid_argument` for a host name with a space, a service's type that is none, a
  negative time, or a stack without IPv6; its `what()` says which. `find` throws the
  second too, for what does not end with `.local`. `run` and the waits throw
  `vtr::out_of_space` when there is no memory for a coroutine frame. The address has been
  given up then, and you may call `run` again.
- **End `run` before the object goes**: request its token and let the `when_all` come
  back. Giving the address back takes a moment, and seven seconds when it was still being
  checked.

## Know what it costs

<!-- output: examples/net_config_cost.out -->
```text
leased_address:  1072 bytes
any_address:     1352 bytes
any_address6:    1448 bytes
machine_name:    1728 bytes, with a service 3000
service_browser: 544 bytes
lone_service_browser: 792 bytes
resolver:        3536 bytes, with IPv6 3608
frames sent:    15 in the first minute
                107 after 23 hours, with a lease of an hour
```

- **A machine is large**, for it holds the stack's tables: make it a `static` in `main`.
  Against the same parts put together by hand it adds 1,240 bytes and no page of memory.
- **The other objects are large for a local variable of a coroutine**, whose frame then
  holds them. On a small chip make them where your other long-lived objects are.
- **Where is it allocating?** For coroutine frames, from the default pool, and one buffer
  of 2048 bytes for each message, which goes back when the message is out or read. Name a
  source of pages of your own as the last argument.
- **A service that is found** takes about 1200 bytes more, from the default pool, until it
  is gone.
- **What wakes up by itself?** `machine_name` looks at the machine's address once a
  second, because the stack does not tell when it gets one. With `.address_poll` zero it
  does not, and you call `address_changed()`. The address objects and the waits sleep
  until something happens.
- **When does an answer leave?** What you write to a connection leaves when your program
  next waits for something. If it computes on after the write, give that write
  `io::flush`: it is with the card before the call returns.

## Testing your program

The fridge's bad day as a test. The office, its cable and the laboratory exist only in the
program, whose minute and a half takes no time:

<!-- example: examples/fridge_day.cpp -->
```cpp
// The fridge of fridge.hpp, and a bad day of its network: a test that needs no network and no time.
#include "fridge.hpp"
#include "lab.hpp"

#include <print>
#include <vtr/net/run.hpp>
#include <vtr/net_config/machine.hpp>
#include <vtr/net_config/testing/office_board.hpp>

// What happens to it.
task<void> bad_day(auto& net, laboratory& lab, io::cancel_source& off) {
  exec::executor& loop = net.loop();
  (void)co_await loop.sleep_for(12_s);
  std::println("12 s: somebody trips over the cable, and puts it back");
  net.card().unplug();
  (void)co_await loop.sleep_for(2_s);
  net.card().plug_in();
  (void)co_await loop.sleep_for(16_s);
  std::println("30 s: the cleaner needs the socket");
  net.card().unplug();
  (void)co_await loop.sleep_for(25_s);
  std::println("55 s: the cable is back");
  net.card().plug_in();
  (void)co_await loop.sleep_for(25_s);
  std::println("80 s: the laboratory closes");
  lab.close();
  (void)co_await loop.sleep_for(15_s);
  off.request_cancel();
}

int main() {
  net::testing::office office; // a network that exists only here: its hours take no time
  laboratory lab(office);
  net::testing::office_board board(office);

  net::machine net(board, {.hostname = "fridge-3"});
  io::cancel_source off;
  net::run(net, [&](auto& on) -> task<void> {
    on.loop().spawn(bad_day(on, lab, off));
    return keep_cold(on, off.token());
  });
}
```

<!-- output: examples/fridge_day.out -->
```text
display: 4 degrees
12 s: somebody trips over the cable, and puts it back
30 s: the cleaner needs the socket
display: this machine has no link: no cable is plugged in, or its other end is off
55 s: the cable is back
display: 4 degrees
80 s: the laboratory closes
display: nobody answers there
```

Two seconds without the cable are not worth a word on the display. Link
`vtr::net-config-testing` for this.

`net::testing::office` is the network of this page: a machine with its card, a DHCP
server, a DHCPv6 server and an IPv6 router. A `net::testing::office_board` puts your
`net::machine` into it, and `net.card().unplug()` and `plug_in()` are its cable.
`office.dhcp.now = manner::silent` changes what the server does from then on; the others
are `honest`, `stops_short`, `refuses` and `offers_wrong`, and for DHCPv6 `has_none` and
`withdraws`. `office.router6` says what the router tells, and `office.dhcp.next` which
address is given next. `office.name_server` knows `www.example.com`, and takes other hosts
and manners, those of `dns::testing::server_script`. `office.add_machine(50)` adds a
neighbor that has 10.0.0.50, and `add_neighbor` one with a name, which has `switch_off`,
`switch_on` and `pull_plug`. `run_for` lets time go by, which takes none. `finish(stop)`
asks your tasks to stop and waits for them. With the same seeds every run is the same.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- "a board that comes with the library" breaks 4: a device's program copies the one of the
  fridge, or writes its own. Wanted: one for each platform, as `platform::pc pc;`.

`net::machine` runs in QEMU, on x86-64 and AArch64, with an Intel card; no real computer
has booted it. The other objects have met real servers and neighbors by hand, each once
([which](tests/README.md)). All are for one network card. To keep an address
over a power cut, use `dhcp::client` with a store: its
[guide](../dhcp/USAGE.md#keep-the-address-over-a-power-cut) shows how.
