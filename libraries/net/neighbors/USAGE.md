# neighbors: find the printer, and be found

A program wants to print, and somebody has to type the printer's address, which is another
one next week. But the printer has a name, and tells it to whoever asks in the same
network. So do coffee machines, speakers and other computers. Here one line asks them,
`co_await net::find_services(net, net::kind::printers)`, and another line gives your own
program such a name.

It works on Linux, on Windows, and on a machine without an operating system. It speaks
multicast DNS itself, as Apple's Bonjour and Linux' Avahi do, and needs neither of them:
your program has nothing to install and no service to start. If you want to look once, by
hand, `avahi-browse -art` on Linux or `dns-sd -B _ipp._tcp` on a Mac does it without a
program.

## A first program

<!-- example: examples/printers.cpp -->
```cpp
// Says which printers are in this computer's network.
#include "printers.hpp"

#include <print>
#include <vtr/core/output.hpp>
#include <vtr/net/system_network.hpp>

int main() try {
  std::print("{}", vtr::net::run([](auto& net) { return list_printers(net); }));
  return vtr::end_of_output(); // 1 when a full disk did not take all of it
} catch (const vtr::failure& e) {
  std::println("{}", e.what());
  return 1;
}
```

`list_printers` is in a header, so that a test can have it too:

<!-- example: examples/printers.hpp -->
```cpp
// The printers in this computer's network, as a person would name them.
#pragma once

#include <format>
#include <string>
#include <string_view>
#include <vtr/neighbors/find_services.hpp>

// A line for each.
vtr::task<std::string> list_printers(auto& net) {
  const auto printers = co_await vtr::net::find_services(net, vtr::net::kind::printers);
  if (printers.empty())
    co_return "no printer answered\n";
  std::string lines;
  for (const vtr::net::service& printer : printers) {
    const std::string_view model = printer.text["ty"].value_or(""); // some leave it empty
    lines += std::format("{}, a {}, at {}\n", printer.name, model.empty() ? "printer" : model,
                         vtr::io::text(printer.address).c_str());
  }
  co_return lines;
}
```

Here there is a printer, then none, and then the cable is out:

<!-- output: examples/printers.out -->
```text
$ printers
Hall printer, a LaserWriter 400, at 192.0.2.20:631
$ printers
no printer answered
$ printers
this machine is in no network with neighbors: no cable is plugged in, or it has no address there
```

`kind::printers` is every printer that announces itself, whichever way it is printed to,
and each comes once, also when it is on the cable and on the wireless. For anything else,
say the type of the service as its makers do: `"_http._tcp"` is a web page, `"_ssh._tcp"`
a computer to log in to. `text["ty"]` is what printers say of their model, and
`text["adminurl"]` their own web page, when they have one; other services have entries of
their own.

**It looks for three and a half seconds** from when the computer is in a network, and
misses who answers later: a printer that sleeps, or one on a poor radio. Where one packet
in ten is lost, one look in sixty misses a printer that is there, and one in five hundred
that looks for ten seconds. When nobody is waiting for the list, let it look longer:
`net::find_services(net, net::kind::printers, {.within = 10_s})`. (`10_s` comes with
`using namespace vtr::literals`.)

Link `vtr::neighbors`, and `vtr::net-system` for the network of the system you build for.
| For | Include |
|---|---|
| `find_services`, the list and its services | `vtr/neighbors/find_services.hpp` |
| `service_browser` | `vtr/neighbors/service_browser.hpp` |
| the codes of what `find_services` throws | `vtr/neighbors/look_error.hpp` |
| `machine_name`, a name of your own | `vtr/neighbors/machine_name.hpp` |
| `exec::with_scope`, to run a browser beside your work | `vtr/exec/with_scope.hpp` |
| `made_up_neighbor` and `made_up_network`, for a test | `vtr/net/testing/made_up_neighbor.hpp` |

`task`, `io::cancel_token` (`stop.requested()` says whether to stop) and `mdns::trouble`
come with `service_browser.hpp`. Keep a list in a variable before you go through it, as
the examples do: `for (auto& one : co_await net::find_services(...))` reads a list that is
gone already, with some compilers.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Talk to what you found

An address goes to `net.connect(printer.address)` as it is. For a web page there is `url`,
which a web client takes:

<!-- example: examples/coffee_status.cpp#ask -->
```cpp
task<void> how_is_the_coffee(auto& net) {
  web::client web(net);
  const auto pages = co_await net::find_services(net, "_http._tcp");
  for (const net::service& machine : pages) {
    if (std::string_view(machine.name) != "Coffee machine")
      continue;
    const net::service_url where = machine.url("/status");
    auto page = co_await web.get(where);
    if (page.ok()) {
      const std::string_view said = co_await page.text();
      std::println("{}: {}", where.c_str(), said);
    } else {
      std::println("{} answers with error {}", where.c_str(), page.status());
    }
    co_return;
  }
  std::println("no coffee machine here");
}
```

<!-- output: examples/coffee_status.out -->
```text
http://192.0.2.12:8080/status: two cups left
no coffee machine here
```

The second time, somebody had pulled the machine's plug. Keep the name and not the
address: look again when you need the machine again.

`net.connect` reaches every neighbor but one whose address is good on one link alone:
`printer.address.link()` is not 0 then. That is rare, as nearly every network gives out
others too.

**Everything you find was said by a stranger.** Any computer in the network can say that
it is the coffee machine, so send it nothing that only the coffee machine may know.
`name`, `host` and `text["..."]` are safe to print: what would steer a terminal, or what
nobody can see, is a question mark in them. In a web page of yours they are text from
outside like any other: write `<` as `&lt;` and `&` as `&amp;`, or somebody's printer
writes your page.

## Know when one comes or goes

A program that stays does not ask again and again. It follows, and is told:

<!-- example: examples/printer_evening.cpp#follow -->
```cpp
task<void> say_news(net::service_browser& printers, io::cancel_token stop) {
  while (const auto news = co_await printers.next(stop))
    std::println("{} {} at {}", describe(news->what), news->name, io::text(news->address).c_str());
}

task<void> until_ctrl_c(auto& net, net::service_browser& printers, exec::open_scope& scope) {
  scope.start(printers.run(scope.token())); // it asks and listens while this runs
  scope.start(say_news(printers, scope.token()));
  (void)co_await net.ctrl_c(scope.token()); // or until one of the two fails
  scope.cancel();
}

task<void> watch_printers(auto& net) {
  net::service_browser printers(net, net::kind::printers);
  co_await exec::with_scope(
      [&](exec::open_scope& scope) { return until_ctrl_c(net, printers, scope); });
}
```

<!-- output: examples/printer_evening.out -->
```text
found Study at 192.0.2.11:631
- its router gives it another address
changed Study at 192.0.2.77:631
- somebody pulls its plug
gone Study at 192.0.2.77:631
- and puts it in again
found Study at 192.0.2.77:631
```

The lines with a dash are the test's, which plays the evening.

- **What `news` is:** the whole service as it is now, and `news->what`, which is
  `service_change::found`, `changed` or `gone`. Changed is another address, another host,
  or another text: a printer may write there that it has no paper.
- **How soon.** One that is switched on says so itself, and is there at once. One that is
  switched off properly says goodbye, and has gone within two seconds. One whose plug is
  pulled says nothing. It is asked again, and has gone when the time is over that it gave
  itself: two minutes with most printers, a day at the most. When your own computer leaves
  a network, what was there has gone ten seconds later.
- **When it ends.** `next` gives nothing more once its token is cancelled, or `run` has
  ended. Without `run` nothing is found, and `next` waits. With a time,
  `co_await printers.next(5_s, stop)`, it also returns when there was no news for so long:
  `news.error()` is `io::error::timed_out` then, and `io::error::canceled` when it ended.
- **The whole list**, to draw it anew after each news:
  `printers.each([&](const net::service& one) { ... })`. Which two are the same one?
  Compare `label()`, the name as it was sent.

Take `find_services` when somebody asks and waits for the list, and `service_browser` when
the program stays and wants to know. The browser asks ever more seldom who else is there,
down to once an hour. So one that was switched on, and whose first words the radio lost,
can take that long to be found.

**In a network of strangers, say how many you want.** What is found is kept for as long as
it is there, a printer that speaks four ways in 6,152 bytes. In a café somebody can
announce a million printers, and they are kept until memory is out. There, write
`net::service_browser printers(net, net::kind::printers, {.most = 100})`. A printer that
is in the list stays there, however many come after it; when it goes, the browser asks who
else is there. Only a computer that has more than half of all places gives some up to
others. A print server is such a computer: with four printers and `.most = 6`, one of the
four leaves the list when a seventh printer comes from elsewhere. Set `most` to more than
twice what your largest server has, and it keeps all that are in the list. No number keeps
a place free for one that comes later: when many small computers fill the list first, the
server waits like everybody. `left_out()` says how often something found no place since
the browser was made. It never goes back to 0, so compare it with what it was a while ago:
while it grows, the list lacks somebody. `find_services` takes `.most` too, and
`left_some_out()` of its list says whether somebody found no place.

A look or a browser has one task for each network that the computer is in, and allocates
their coroutine frames, the largest of 3 KiB with GCC and 8 KiB with Clang.

### Which networks it looks in

Each cable and each wireless card of the computer, up to sixteen, whichever come and go.
Bridges of containers, tunnels and VPNs are left out, since a printer behind them is
seldom meant. Inside a container there is nothing else: write
`{.links = {.virtual_links = true}}` there, for `find_services`, `service_browser` and
`machine_name` alike. `{.links = {.only = "eth0"}}` is one network alone.

When one of two networks cannot be asked, the list has what is in the other. Only when
none can, `find_services` throws, and the browser has a `trouble()`.

A machine without an operating system includes `vtr/net_config/service_browser.hpp`, of
[net-config](../net-config/USAGE.md), and asks over IPv4 alone. When it has a
`machine_name` too, make the browser of that, `net::service_browser printers(name, ...)`:
the port is taken once there.

## Have a name of your own

A coffee machine that is found as `coffee.local`, and asks for the grinder by its name:

<!-- example: examples/coffee_at_home.cpp#machine -->
```cpp
constexpr mdns::service page{.instance = "Coffee machine", .type = "_http._tcp", .port = 80};

// Tells how to reach the machine, and where the grinder is.
vtr::task<void> look_around(auto& name, vtr::exec::open_scope& scope) {
  scope.start(name.run(scope.token())); // the name is there while this runs
  if (const auto mine = co_await name.wait_for_name(scope.token()))
    std::printf("  I am http://%s.local\n", *mine);
  else
    std::printf("  no name: %s\n", describe(name.now().trouble));

  const auto grinder = co_await name.find("grinder.local", scope.token());
  std::printf("  the grinder: %s\n", grinder ? io::text(*grinder).c_str() : "not here");
  scope.cancel(); // says goodbye
}

vtr::task<void> coffee_machine(auto& net) {
  net::machine_name name(net, {.hostname = "coffee"}, page);
  co_await vtr::exec::with_scope(
      [&](vtr::exec::open_scope& scope) { return look_around(name, scope); });
}
```

<!-- output: examples/coffee_at_home.out -->
```text
at home:
  I am http://coffee.local
  the grinder: 192.0.2.11
where somebody has the name:
  I am http://coffee-2.local
  the grinder: not here
without a cable:
  no name: this machine has no address yet
  the grinder: not here
```

`page` is what others find: with it this machine is in the list of who looks for
`"_http._tcp"`. It starts no server; that is [web](../web/USAGE.md)'s, whose
`web::found_as` gives a server its name in one word.

Somebody next door had the name `coffee`, so it is `coffee-2` there. Show the name that
`wait_for_name` gave, not the one that you wished for. The name can change when the
computer comes into another network: `name.now()` has the one of today.

The name is there while `run` runs, on every network of the computer, and beside the
responder that the system has itself. Two programs of one computer that take the same name
are one computer for the others.

The program can take the name that the computer itself has. Where the system answers for
that name, the program offers its services under it at once. Where it does not, the
program has the name after seven seconds, in which it asks whether somebody does, and
`name.now().trouble` is `mdns::trouble::own_name` meanwhile. Give a wait of your own ten
seconds or more. Any other name is there after about one.

## When it goes wrong

`find_services` returns an empty list when it asked and heard of nobody. When it could not
ask or not hear, it throws a `vtr::failure` after the time that it had to look. The first
program prints its text:

| You see | What to do |
|---|---|
| this machine is in no network with neighbors | look at the cable; in a container or with a VPN alone, see [which networks](#which-networks-it-looks-in) |
| another program on this machine keeps UDP port 5353 for itself | end that program |
| this system does not let the program look for its neighbors | look at the program's rights |
| this machine cannot ask its neighbors, or cannot hear them | let the program use UDP port 5353 in the firewall |
| there is no memory or socket left | close some, or look less often |
| one of the options cannot be | write a `within` and a `most` over 0 |

`e.is(net::look_error::no_network)` asks for one of them. A type like `"printer"` that is
no type throws `invalid_argument` at once: write `"_ipp._tcp"`.

A `service_browser` and a `machine_name` stay, so they throw nothing of this. They try
again by themselves, and `printers.trouble()` and `name.now().trouble` say what is in the
way: an `mdns::trouble`, which `describe` puts in words, and `mdns::trouble::none` while
one network at least works. Before `run` has begun it is `not_running`. No news comes for
it, so a program that shows it looks now and then, for example after each
`next(5_s, stop)`. What `run`, `next` and `find_services` do throw is `out_of_space`, when
there is no memory to go on.

What no error tells you: **a firewall that drops the answers looks like nobody there.**
Windows asks its user once whether a new program may be reached. And a wireless network
for guests often keeps its guests from each other: then nobody finds anybody.

A connection to what you found can still fail, as every one can: it was there a moment
ago. `net.connect` and the web client throw then, with a text of their own.

## Testing your program

The first program again, in networks that the test makes up. Nothing leaves the test, and
the seconds of the look pass at once:

<!-- example: examples/printers_test.cpp -->
```cpp
// The test of printers.hpp, on a network that the test makes up: a printer on two links, two of one
// name, nobody, and no cable. Nothing leaves the program, and the seconds pass at once.
#include "printers.hpp"

#include <cstdlib>
#include <print>
#include <vtr/neighbors/look_error.hpp>
#include <vtr/net/testing/made_up_neighbor.hpp>
#include <vtr/net/testing/made_up_network.hpp>

using net_lab = vtr::net::testing::made_up_network;
using vtr::net::testing::made_up_link;
using vtr::net::testing::made_up_neighbor;

// Ends the test with 1 when the program finds something else.
void expect(const char* where, net_lab& lab, std::string_view expected) {
  const auto list = vtr::net::run(lab, [](auto& net) { return list_printers(net); });
  std::print("{}:\n{}", where, list);
  if (list == expected)
    return;
  std::print("and not as it should be:\n{}", expected);
  std::exit(1);
}

int main() {
  const vtr::net::testing::made_up_neighbor_config printer{
      .offers = {{"Office", "_ipp._tcp", 631, {"ty=Model 5"}}}};
  {
    net_lab net;
    net.join(made_up_link::wireless);
    const made_up_neighbor by_cable(net, made_up_link::cable, "office", printer);
    const made_up_neighbor by_radio(net, made_up_link::wireless, "office", printer);
    expect("by cable and by radio", net, "Office, a Model 5, at 192.0.2.11:631\n");
  }
  {
    net_lab net;
    const made_up_neighbor upstairs(net, made_up_link::cable, "upstairs", printer);
    const made_up_neighbor downstairs(net, made_up_link::cable, "downstairs", printer);
    expect("two of one name", net,
           "Office, a Model 5, at 192.0.2.11:631\n"
           "Office (2), a Model 5, at 192.0.2.12:631\n"); // the second renames itself
  }
  net_lab net;
  expect("nobody", net, "no printer answered\n");

  net.leave(made_up_link::cable);
  vtr::net::testing::expect_failure(
      net, [](auto& lab) { return list_printers(lab); }, vtr::net::look_error::no_network);
}
```

<!-- output: examples/printers_test.out -->
```text
by cable and by radio:
Office, a Model 5, at 192.0.2.11:631
two of one name:
Office, a Model 5, at 192.0.2.11:631
Office (2), a Model 5, at 192.0.2.12:631
nobody:
no printer answered
```

Link `vtr::network-testing`, which has `made_up_network` and `made_up_neighbor`. The
second printer calls itself `Office (2)` since the name was taken, as real ones do. What
else can happen to a neighbor:

| In the test | What happens |
|---|---|
| `printer.unplug()`, `printer.plug_in()` | its plug is pulled, without a goodbye, and put in again |
| `printer.switch_off()` | it says goodbye, and nothing more |
| `printer.describe_as(0, {"ty=Model 5", "status=no paper"})` | it says something else of the first that it offers |
| `printer.give_address(...)` | its router gives it another address |
| `co_await printer.says("coffee.local", there, 120)` | it says something that is not true |
| `{.offers = ..., .addresses = made_up_addresses::ipv6}` | it has IPv6 alone |
| `net.radio(made_up_link::wireless, {.lost = 10, .twice = 20})` | of a hundred packets ten are lost, and twenty come twice |
| `net.leave(made_up_link::cable)`, `net.join(made_up_link::cable)` | the cable of the program's own computer is pulled out, and put in again |
| `net.has_slept(8_h)` | the program's own computer slept, and wakes |

To let time pass between two of them, start a second task on the test's network, and wait
there: `co_await net.loop().sleep_for(5_min)`. `examples/printer_evening.cpp` does it, and
the five minutes take no time. Make every neighbor before `net::run`, also one that comes
later: `unplug()` it at first, and `plug_in()` when it comes. A neighbor offers eight
things at most.

A made-up neighbor is found, and takes no connection. To talk to it, put a server at its
address:
`net::testing::server door(net, io::text(printer.address()).c_str(), 631, {...})`, of
[network-testing](../network-testing/README.md), or a `web::testing::server`, as
`examples/coffee_status.cpp` does.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

It is ready to list what is in a network at home, to follow it, and to give a program a
name there. On Linux it has found what Avahi announces. It has met no real printer yet,
and on Windows it has only looked inside one computer.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `vtr::io::text(printer.address).c_str());` breaks 1: an address does not print by
  itself. Wanted: `printer.address);`.
- "A connection to a neighbor that has a link-local IPv6 address alone" breaks 4: such a
  neighbor is in the list, and `net.connect` does not reach it. Wanted: an endpoint that
  knows its link.
