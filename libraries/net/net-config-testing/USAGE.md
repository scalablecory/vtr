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
    while (co_await printers.next(stop)) { // one was found, changed or went
      printer.clear();
      printers.each([this](const net::service& one) {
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

  office.finish(stop);
}
```

<!-- output: examples/office_evening.out -->
```text
the DHCP server is off: no network: no server answers
it is on: no printer
a printer comes: prints on Laser at 10.0.0.10:631
a laptop finds tickets.local: yes
it is switched off: no printer
and on: prints on Laser at 10.0.0.10:631
a minute after its plug is pulled: prints on Laser at 10.0.0.10:631
after two and a half: no printer
```

`ticket_machine` knows nothing of the test: it gets the stack, the loop and a secret, as
it would in an image. The address, the name and the browser are those of
[net-config](../net-config/USAGE.md). Look at the last two lines. A printer without power
cannot say goodbye, and what it said of its address is good for two minutes, so for that
time the machine sends its tickets to nobody. A test is a good place to find that out.

The office is made first and the program's objects after it. `office.finish(stop)` is the
end of every test, also when a check fails halfway: it asks your tasks to stop and lets
them, before the objects go that they use. This test prints what it sees, and another
program compares the print. With a test framework, compare `tickets.screen()` in its
place. `laptop_finds` wants the whole name with `.local`, lets up to three seconds go by,
and gives the address, or an empty `std::optional`.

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
    {"somebody has 10.0.0.50 already", [](office& o) { o.add_machine(50); }},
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
  office.finish(stop);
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
| `office.add_name_server(at).delay = 300_ms` | a second name server, which takes its time; its `script` starts as a copy of `office.name_server` and is changed alone. Tell the machine of it: `office.dhcp.name_server = ...` |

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

`add_neighbor` gives a machine with a name, from 10.0.0.10 on, thirty at most. Is your
program a server? Then a neighbor can visit it as another computer in the office would, by
its name: `co_await anna.ask("clip.local", 80, "GET / HTTP/1.1\r\n...")`, in a task on
`office.loop`, gives all that the server says until it hangs up. It gives nothing when the
name or the server is not there, or does not hang up within two seconds, or the limit that
you name last. [This day of a
clipboard](../../../hal/hyperv-board/examples/clipboard_day.cpp) has two such neighbors.
For a machine that does more, such as a server for your client, `office.add_machine(100)`
is a bare `net::stack` on 10.0.0.100. A number that somebody has is refused.

## Pull your own cable

Somebody sweeps the floor, and the ticket machine is off the network for a quarter of an
hour. This office loses a frame in ten besides, and its DHCP server lends an address for
ten minutes only. `ticket_machine` is a shorter one here, whose `screen` shows its address
and the printers.

<!-- example: examples/office_unplugged.cpp#cable -->
```cpp
int main() {
  net::testing::office office;
  office.network.seg.config().loss = 0.1;
  office.dhcp.lease_seconds = 600;
  office.add_neighbor("laser", {.instance = "Laser", .type = "_ipp._tcp", .port = 631});
  ticket_machine tickets(office.machine, office.loop);
  io::cancel_source stop;
  office.loop.spawn(tickets.run(stop.token()));

  const auto after = [&](int seconds, const char* what) {
    office.run_for(vtr::time::seconds(seconds));
    std::printf("%s: %s\n", what, tickets.screen().c_str());
  };
  after(60, "a minute after the start");
  office.unplug();
  after(60, "a minute without the cable");
  after(240, "five minutes");
  after(600, "a quarter of an hour");
  office.plug_in();
  after(60, "a minute after it is back");
  office.finish(stop);
}
```

<!-- output: examples/office_unplugged.out -->
```text
a minute after the start: 10.0.0.50, Laser
a minute without the cable: 10.0.0.50, Laser
five minutes: 10.0.0.50
a quarter of an hour: no server answers
a minute after it is back: 10.0.0.50, Laser
```

Nobody tells the program that its cable is out. It keeps its address for as long as it
was lent, knows the printer until two minutes after the last word from it, and says that
no server answers when the ten minutes are over. Once the cable is back, everything
returns without a restart, and that is the line to test for in a program of your own. What
the machine sends without its cable is lost, and so is what the others say meanwhile.

A program on `net::machine` is told, for the machine looks at its card. It comes into the
office on a `net::testing::office_board`, and `net.card()` has its cable:
[its guide](../net-config/USAGE.md#testing-your-program) has such a test.

## When it goes wrong

- **"a task of the test still runs, an hour after its stop was requested".** It was not
  given the stop token, or it waits for something without one. The program ends there,
  since the task uses objects that the end of the test would destroy. For tasks that end
  by themselves, `run_to_the_end` lets time go by until they have, and says whether.
- **"a task goes round without waiting, so the clock stands still".** One of your tasks
  tries again at once after an error, for instance. As long as anybody has work, no time
  goes by, so the program ends here too, after a million turns.
- **The test hangs.** A task computes for ever, or awaits only what is ready at once, and
  gives nobody else a turn. Give the test a time limit of its own.
- **Your task throws.** When nothing in it catches the exception, the program panics, as
  an image would.
- **`laptop_finds` throws `invalid_argument`.** It wants the whole name, `tickets.local`.
- **A neighbor is not found.** It needs about a second to claim its name. Let a few
  seconds go by with `run_for` first, and more when the cable loses frames.
- **A neighbor that is switched off is still there.** On a bad cable its goodbye may be
  lost. Then it is gone after two minutes, as if somebody had pulled its plug.
- **`switch_on` panics.** The neighbor is on, or not yet off: after `switch_off` and after
  `pull_plug`, let a second go by.
- **A neighbor is refused.** `add_neighbor` throws `invalid_argument` for a name that no
  machine can have, such as one with a dot or a blank, and for a service whose type is not
  like `_ipp._tcp`. After thirty it throws `out_of_space`. The office goes on as if you
  had not asked. `add_machine` throws `state_conflict` for a number that somebody has.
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
its memory from the heap as it likes, and is in no image. The office is easy to make, to
spoil and to end. The most common trouble of all is still hard to find.

This is what we want to improve. What comes after "Wanted" does not exist yet.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `o.network.seg.config().loss = 0.1;` breaks 2: the first bad day that comes to mind goes
  through the simulator's inside. Wanted: `o.cable.loss = 0.1;`.
