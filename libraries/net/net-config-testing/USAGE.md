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

The office is made first and the program's objects after it. At the end, also when a check
fails halfway, the order is: ask your tasks to stop, then `run_to_the_end`. This test
prints what it sees, and another program compares the print. With a test framework,
compare `tickets.screen()` in its place. `laptop_finds` wants the whole name with
`.local`, lets up to three seconds go by, and gives the address, or an empty
`std::optional`.

Real servers in Linux's network namespaces, dnsmasq and avahi for two, are the other way
to do this. They are the real thing, and they need the rights to make a network, minutes
for each minute, and patience with a failure that does not come twice.

Link `vtr::net-config-testing`.
[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Try the bad days

A test of its own for each trouble is a lot of tests. A list of days is one, and each day
runs with five seeds. There are two in each run: the office's chooses which frames the
cable loses, and the one that you give your own objects changes how long they wait before
they speak. Vary both. The DHCP server gives 10.0.0.50 first, so a day on which somebody
has that address already is worth a line.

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

A seed that gave another answer would have a line of its own. The cable and the servers
may also change while your program runs, and these may, too:

| Line | What happens then |
|---|---|
| `office.dhcp.next = ...` | the address for the next machine that asks for none in particular |
| `office.dhcp.lease_seconds = 120` | how long an address is good for, from the next answer on |
| `office.router6 = office::router::prefix` | a router tells the machine to make itself an IPv6 address, once a minute, or at once with `office.advertise_now()` |
| `office.dhcp6.now = manner::has_none` | the DHCPv6 server has no address left; a program with `net::any_address6` asks there when `router6` is `router::managed` |
| `office.name_server.hosts[1] = {.name = "shop.example", .address = ...}` | a name that it knows, besides `www.example.com` |

| Manner | What the server does | DHCP | DHCPv6 |
|---|---|---|---|
| `honest` | gives an address | yes | yes |
| `silent` | hears, and answers nothing | yes | yes |
| `stops_short` | offers an address, then answers nothing | yes | yes |
| `refuses` | offers an address, then says no | yes | |
| `offers_wrong` | offers an address that no machine may have | yes | |
| `has_none` | answers that no address is left | | yes |
| `withdraws` | takes the address back when the machine wants to keep it | | yes |

A server shows its new manner when a machine next asks. One that has its address asks
again after half of the lease, which is half an hour: give a short lease, or let an hour
go by. `office.dhcp.requests` and its like count what a server heard.

A test that is not about addresses begins with `office.give_addresses()`. The machine has
10.0.0.2 then, and the servers are on 10.0.0.1.

`add_neighbor` gives a machine with a name, from 10.0.0.10 on, thirty at most. For one
that does more, such as a server for your client, `office.network.add_host(100).net` is a
bare `net::stack` on 10.0.0.100. Take the numbers from 100 to 150: one that somebody has
is not refused.

## When it goes wrong

- **`run_to_the_end` gives false.** One of your tasks still runs, an hour of the office's
  time after you asked. It was not given the stop token, or it waits for something without
  one. End the program there, as the example does: that task uses objects which the end of
  the test would destroy.
- **The test never ends.** One of your tasks goes round without waiting: it tries again at
  once after an error, for instance. The clock stands still as long as anybody has work,
  so neither `run_for` nor `run_to_the_end` comes back. Give the test a time limit of its
  own.
- **Your task throws.** When nothing in it catches the exception, the program panics, as
  an image would. `laptop_finds` panics, too, for a name without `.local`.
- **A neighbor is not found.** It needs about a second to claim its name. Let a few
  seconds go by with `run_for` first, and more when the cable loses frames.
- **A neighbor that is switched off is still there.** On a bad cable its goodbye may be
  lost. Then it is gone after two minutes, as if somebody had pulled its plug.
- **`switch_on` panics.** The neighbor is on, or not yet off: after `switch_off` and after
  `pull_plug`, let a second go by.
- **A neighbor is refused.** `add_neighbor` throws `invalid_argument` for a name that no
  machine can have, such as one with a dot or a blank, and for a service whose type is not
  like `_ipp._tcp`. Begin again with a new office then.
- **A text has changed.** The texts of a service are not copied, and neither are the names
  in `office.name_server.hosts`: text in quotes is right.

## Testing your program

The page is about nothing else, so here is what such a test cannot tell you.

- The code of the network stack is that of your image. Its tables have other sizes, and it
  always has IPv6: a program that runs out of sockets in its image may pass here.
  `office office(1, limits)` takes sizes of your own.
- No time passes while your program computes. One that is too slow for its network passes.
- The servers are simple. They keep no list of machines, offer the same address until
  somebody declines it, and confirm whatever address a machine asks for, also one of
  another network. A program that holds on to an old address wrongly passes.
- There is one cable, and no way out to other networks.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

This repository tests its own `net-config` with it. It is made for tests on a PC, takes
its memory from the heap as it likes, and is in no image. The office is easy to make and
to spoil. Its end is not, and one bad day is missing.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `std::abort(); // a task still runs, and uses what the end of main would destroy` breaks
  5: the obvious `return 1` would use destroyed objects. Wanted: `office.finish(stop);`,
  which stops the tasks, waits, and ends the program with a reason when one stays.
- `o.network.seg.config().loss = 0.1;` breaks 2: the first bad day that comes to mind goes
  through the simulator's inside. Wanted: `o.cable.loss = 0.1;`.
- "pulling the program's own cable" breaks 4: the neighbors have `pull_plug`, and the
  machine that is tested has nothing like it. Wanted: `office.unplug();` and
  `office.plug_in();`.
