# net-config-testing: a whole office network in a test

Your program works on the network at your desk. Then somebody pulls the plug of the
printer, or starts the DHCP server an hour late, and you hear of it by telephone. In this
library that office is an object in your test: a DHCP server that is silent when you say
so, neighbors that you switch off, and a clock that moves when you tell it to. Minutes of
waiting take no time, and the same seeds give the same run. It is for programs on this
repository's own network stack. One on the sockets of Linux or Windows cannot run on it.

## A first program

A ticket machine prints on whatever printer the office has. It wants an address, gives
itself a name, and follows the printers as they come and go. `main` is the test.

<!-- example: examples/office_evening.cpp -->
```cpp
// A ticket machine that finds its own printer, and its test: an evening on which the office's
// network does what networks do.
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vtr/exec/when_all.hpp>
#include <vtr/net_config/leased_address.hpp>
#include <vtr/net_config/machine_name.hpp>
#include <vtr/net_config/service_browser.hpp>
#include <vtr/net_config/testing/office.hpp>

namespace io = vtr::io;
namespace net = vtr::net;
using net::testing::manner;

struct ticket_machine {
  std::string trouble = "starting";
  std::string printer; // empty: none

  // What stands on its screen.
  std::string screen() const {
    if (!trouble.empty())
      return "no network: " + trouble;
    return printer.empty() ? "no printer" : "prints on " + printer;
  }

  vtr::task<void> run(net::stack& machine, vtr::exec::executor& loop, vtr::random::key secret,
                      io::cancel_token stop) {
    net::leased_address address(machine, loop, {.seed = secret});
    net::machine_name names(machine, loop, {.seed = secret, .hostname = "tickets"});
    net::service_browser printers(names, "_ipp._tcp");
    io::linked_cancel_source all(stop);
    co_await vtr::exec::when_all(all.source(), address.run(all.token()), names.run(all.token()),
                                 printers.run(all.token()), follow(address, all.token()),
                                 follow(printers, all.token()));
  }

private:
  vtr::task<void> follow(net::leased_address& address, io::cancel_token stop) {
    auto now = address.now();
    while (true) {
      trouble = now.address.is_any() ? describe(now.trouble) : "";
      const auto next = co_await address.wait_for_change(now, stop);
      if (!next)
        co_return;
      now = *next;
    }
  }
  vtr::task<void> follow(net::service_browser& printers, io::cancel_token stop) {
    while (co_await printers.next(stop)) { // one came, moved or went
      printer.clear();
      printers.each([this](const vtr::mdns::service_news& one) {
        if (printer.empty()) // any will do
          printer = std::string(one.name) + " at " + io::text(one.address).c_str();
      });
    }
  }
};

int main() {
  net::testing::office office;
  office.dhcp.now = manner::silent; // somebody has yet to start the server
  ticket_machine tickets;
  io::cancel_source stop;
  office.loop.spawn(tickets.run(office.machine, office.loop, vtr::random::key{1, 2}, stop.token()));

  const auto after = [&](int seconds, const char* what) {
    office.run_for(vtr::time::seconds(seconds)); // takes no time
    std::printf("%s: %s\n", what, tickets.screen().c_str());
  };
  after(60, "the DHCP server is off");
  office.dhcp.now = manner::honest;
  after(120, "it is on");

  auto& laser =
      office.add_neighbor("laser", {.instance = "Laser", .type = "_ipp._tcp", .port = 631});
  after(5, "a printer comes");
  std::printf("a laptop finds tickets.local: %s\n",
              office.laptop_finds("tickets.local") ? "yes" : "no");
  laser.switch_off(); // says goodbye
  after(5, "it is switched off");
  laser.switch_on();
  after(5, "and on");
  laser.pull_plug(); // says nothing, and its last word is good for two minutes
  after(60, "a minute after its plug is pulled");
  after(90, "after two and a half");

  stop.request_cancel();
  if (!office.run_to_the_end())
    std::abort(); // a task still runs, and uses what the end of main would destroy
}
```

<!-- output: examples/office_evening.out -->
```text
the DHCP server is off: no network: no server answers
it is on: no printer
a printer comes: prints on Laser at 10.0.0.10
a laptop finds tickets.local: yes
it is switched off: no printer
and on: prints on Laser at 10.0.0.10
a minute after its plug is pulled: prints on Laser at 10.0.0.10
after two and a half: no printer
```

`ticket_machine` knows nothing of the test: it gets the stack, the loop and a secret, as
it would in an image. The address, the name and the browser are those of
[net-config](../net-config/USAGE.md). Look at the last two lines. A printer without power
cannot say goodbye, and what it said of its address is good for two minutes, so for that
time the machine sends its tickets to nobody. A test is a good place to find that out.

Link `vtr::net-config-testing`.
[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Try the bad days

A test of its own for each trouble is a lot of tests. A list of days is one, and each day
runs with a few seeds, which change how long everybody waits before speaking.

<!-- example: examples/office_bad_days.cpp#days -->
```cpp
using net::testing::manner;
using net::testing::office;

struct day {
  const char* what;
  void (*begins)(office&);
};
const day days[] = {
    {"a good day", [](office&) {}},
    {"the cable loses a frame in ten", [](office& o) { o.network.seg.config().loss = 0.1; }},
    {"somebody has 10.0.0.50 already", [](office& o) { o.network.add_host(50); }},
    {"the server refuses everybody", [](office& o) { o.dhcp.now = manner::refuses; }},
    {"it offers, and says no more", [](office& o) { o.dhcp.now = manner::stops_short; }},
};

std::string evening_of(const day& today, unsigned seed) {
  office office(seed);
  today.begins(office);
  net::leased_address address(office.machine, office.loop, {.seed = vtr::random::key{seed, 2}});
  vtr::io::cancel_source stop;
  office.loop.spawn(address.run(stop.token()));
  office.run_for(vtr::time::seconds(120));

  const net::address_state now = address.now();
  stop.request_cancel();
  if (!office.run_to_the_end())
    std::abort();
  return now.address.is_any() ? describe(now.trouble) : vtr::io::text(now.address).c_str();
}

int main() {
  for (const day& today : days) {
    const std::string first = evening_of(today, 1);
    std::printf("%s: %s\n", today.what, first.c_str());
    for (unsigned seed = 2; seed <= 5; ++seed)
      if (const std::string other = evening_of(today, seed); other != first)
        std::printf("  but with seed %u: %s\n", seed, other.c_str());
  }
}
```

<!-- output: examples/office_bad_days.out -->
```text
a good day: 10.0.0.50
the cable loses a frame in ten: 10.0.0.50
somebody has 10.0.0.50 already: 10.0.0.51
the server refuses everybody: a server refuses the address that it offered
it offers, and says no more: a server offers an address, but does not confirm it
```

A seed that gave another answer would have a line of its own. All of this may also change
while your program runs, and so may these:

| Line | What happens then |
|---|---|
| `office.dhcp.next = ...` | the address for the next machine that asks for none in particular |
| `office.dhcp.lease_seconds = 120` | how long an address is good for, from the next answer on |
| `office.router6 = office::router::prefix` | a router tells the machine to make itself an IPv6 address |
| `office.dhcp6.now = manner::has_none` | the DHCPv6 server has no address left; `router::managed` sends the machine there |
| `office.name_server.hosts[1] = {.name = "shop.example", .address = ...}` | a name that it knows, besides `www.example.com` |

The manners of the DHCP server are `honest`, `silent`, `stops_short`, `refuses` and
`offers_wrong`. What the DHCPv6 server may do besides `honest` and `silent` is `has_none`
and `withdraws`. What they heard is counted, in `office.dhcp.requests` for one.

A test that is not about addresses begins with `office.give_addresses()`. The machine has
10.0.0.2 then, and the servers are on 10.0.0.1.

`add_neighbor` gives a machine with a name, from 10.0.0.10 on. For one that does more,
such as a server for your client, `office.network.add_host(100).net` is a bare
`net::stack` on 10.0.0.100.

## When it goes wrong

- **`run_to_the_end` gives false.** One of your tasks still runs, an hour of the office's
  time after you asked. It was not given the stop token, or it waits for something without
  one. End the program there, as the example does: that task uses objects which the end of
  the test would destroy.
- **Your task throws.** When nothing in it catches the exception, the program panics, as an
  image would.
- **A neighbor is not found.** It needs about a second to claim its name. Let a few
  seconds go by with `run_for` first. After `switch_off`, let a moment go by before
  `switch_on`: the neighbor says goodbye first, and the program panics if it is still at
  it.
- **A neighbor's name is refused.** `add_neighbor` throws `invalid_argument` for a name
  that no machine can have, such as one with a dot or a blank.
- **Something is destroyed too early.** Make the office first and your objects after it.
  The texts of a service that you give to `add_neighbor` are not copied: text in quotes is
  right.

## Testing your program

The page is about nothing else, so here is what such a test cannot tell you. The stack is
the one of your image, but the card is a model, and no time passes while your program
computes: a program that is too slow for its network passes. The office has one cable, and
no way out to other networks. Its servers do what the specifications say, or break them in
the ways of the list above. A real one finds others.

## Where it stands

Grade: **shippable**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

This repository tests its own `net-config` with it. It is made for tests on a PC, takes
its memory from the heap as it likes, and is in no image.
