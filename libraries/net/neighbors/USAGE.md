# neighbors: find the printer, and be found

A program wants to print, and somebody has to type the printer's address, which is another
one next week. But the printer has a name, and tells it to whoever asks in the same
network. So do coffee machines, speakers and other computers. Here one line asks them,
`co_await net::find_services(net, net::kind::printers)`, and another line gives your own
program such a name. If you want to look once, by hand, `avahi-browse -a` on Linux or
`dns-sd -B _ipp._tcp` on a Mac does it without a program.

It works on Linux, on Windows, and on a machine without an operating system.

## A first program

<!-- example: examples/printers.cpp -->
```cpp
// Says which printers are in this computer's network.
#include "printers.hpp"

#include <vtr/core/output.hpp>
#include <vtr/net/system_network.hpp>

int main() try {
  vtr::net::run([](auto& net) { return say_printers(net); });
  return vtr::end_of_output(); // 1 when a full disk did not take all of it
} catch (const vtr::failure& e) {
  std::println("{}", e.what());
  return 1;
}
```

`say_printers` is in a header, so that a test can have it too:

<!-- example: examples/printers.hpp -->
```cpp
// The printers in this computer's network, as a person would name them.
#pragma once

#include <print>
#include <vtr/neighbors/find_services.hpp>

vtr::task<void> say_printers(auto& net) {
  const auto printers = co_await vtr::net::find_services(net, vtr::net::kind::printers);
  if (printers.empty())
    std::println("no printer answered");
  for (const vtr::net::service& printer : printers)
    std::println("{}, a {}, at {}", printer.name, printer.text["ty"].value_or("printer"),
                 vtr::io::text(printer.address).c_str());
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

`kind::printers` is every printer, whichever way it is printed to, and each comes once,
also when it is on the cable and on the wireless. For anything else, say the type of the
service as its makers do: `"_http._tcp"` is a web page, `"_ssh._tcp"` a computer to log in
to. `text["ty"]` is what printers say of their model; other services have entries of their
own. Link `vtr::neighbors`, and `vtr::net-system` for the network of the system you build
for.

It looks for two seconds, and that misses who answers later: a printer that sleeps, or one
on a radio that lost two questions. When nobody is waiting, let it look longer:
`net::find_services(net, net::kind::printers, {.within = 10_s})`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Talk to what you found

An address goes to `net.connect(printer.address)` as it is. For a web page there is
`url`, which a web client takes:

<!-- example: examples/coffee_status.cpp#ask -->
```cpp
task<void> how_is_the_coffee(auto& net) {
  web::client web(net);
  const auto pages = co_await net::find_services(net, "_http._tcp");
  for (const net::service& machine : pages) {
    if (std::string_view(machine.name) != "Coffee machine")
      continue;
    auto page = co_await web.get(machine.url("/status"));
    const std::string_view said = co_await page.text(1000);
    std::println("{}: {}", machine.url("/status").c_str(), said);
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

**Everything you find was said by a stranger.** Any computer in the network can say that
it is the coffee machine, so send it nothing that only the coffee machine may know.
`name`, `host` and `text["..."]` are safe to print: what would steer a terminal is a
question mark in them. In a web page of yours they are text from outside like any other:
write `<` as `&lt;` and `&` as `&amp;`, or somebody's printer writes your page.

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
  (void)co_await net.ctrl_c();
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

The lines with a dash are the test's, which plays the evening. One that is switched off
properly says goodbye, and has gone within two seconds. One whose plug is pulled says
nothing, so it is asked again, and has gone when it did not answer: after two minutes at
most, by the times that printers usually give. `printers.each(...)` goes through all that
are there now, for a list on a screen.

Take `find_services` when somebody asks and waits for the list, and `service_browser` when
the program stays and wants to know. The browser asks ever more seldom who else is there,
down to once an hour, since one that is switched on says so itself. Of what it knows it
asks again only shortly before that would run out.

What it finds costs about 1200 bytes each, for as many as there are. In a network of
strangers, a café's for example, one of them can announce a million printers, and they are
kept until memory is out. There, say how many you want, and `left_out()` counts the rest:
`net::service_browser printers(net, net::kind::printers, {.most = 100})`. `find_services`
takes `.most` too.

A look or a browser has one task for each network that the computer is in, and allocates
their coroutine frames, the largest of 3 KiB with GCC and 8 KiB with Clang.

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

`page` is what others find: with it this machine is in the list of the program above.
Somebody next door had the name `coffee`, so it is `coffee-2` there; show the name that
`wait_for_name` gave, not the one that you wished for. The name is there while `run` runs,
on every network of the computer, and beside the responder that the system has itself.
Two programs of one computer that take the same name are one computer for the others.

## When it goes wrong

`find_services` returns an empty list when it asked and nobody answered. When it could not
ask, it throws a `vtr::failure`, whose text the first program prints:

| You see | What to do |
|---|---|
| this machine is in no network with neighbors | look at the cable, then try again |
| another program on this machine keeps UDP port 5353 for itself | end that program |
| this system does not let the program look for its neighbors | look at the program's rights |
| there is no memory or socket left | look less often, or free some |

`e.is(net::look_error::no_network)` asks for one; they are in
`vtr/neighbors/look_error.hpp`. A type like `"printer"` that is no type throws
`invalid_argument`: write `"_ipp._tcp"`.

A `service_browser` and a `machine_name` stay, so they throw nothing of this. They try
again by themselves, and `printers.trouble()` and `name.now().trouble` say what is in the
way.

What no error tells you: **a firewall that drops the answers looks like nobody there.**
Windows asks its user once whether a new program may be reached. And a wireless network
for guests often keeps its guests from each other: then nobody finds anybody.

A connection to what you found can still fail, as every one can: it was there a moment
ago. `net.connect` and the web client throw then, with a text of their own.

## Testing your program

The first program again, in networks that the test makes up. Nothing leaves the test, and
the two seconds pass at once:

<!-- example: examples/printers_test.cpp -->
```cpp
// The test of printers.hpp, on a network that the test makes up: a printer on two links, two of one
// name, nobody, and no cable. Nothing leaves the program, and the two seconds pass at once.
#include "printers.hpp"

#include <vtr/neighbors/look_error.hpp>
#include <vtr/net/testing/made_up_neighbor.hpp>
#include <vtr/net/testing/made_up_network.hpp>

using net_lab = vtr::net::testing::made_up_network;
using vtr::net::testing::made_up_link;
using vtr::net::testing::made_up_neighbor;

int main() {
  const auto say = [](auto& net) { return say_printers(net); };
  const vtr::net::testing::made_up_neighbor_config printer{
      .offers = {{"Office", "_ipp._tcp", 631, {"ty=Model 5"}}}};
  {
    std::println("by cable and by radio:");
    net_lab net;
    net.join(made_up_link::wireless);
    const made_up_neighbor by_cable(net, made_up_link::cable, "office", printer);
    const made_up_neighbor by_radio(net, made_up_link::wireless, "office", printer);
    vtr::net::run(net, say);
  }
  {
    std::println("two of one name:");
    net_lab net;
    const made_up_neighbor upstairs(net, made_up_link::cable, "upstairs", printer);
    const made_up_neighbor downstairs(net, made_up_link::cable, "downstairs", printer);
    vtr::net::run(net, say);
  }
  std::println("nobody:");
  net_lab net;
  vtr::net::run(net, say);

  net.leave(made_up_link::cable);
  vtr::net::testing::expect_failure(net, say, vtr::net::look_error::no_network);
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

`made_up_neighbor` is `network-testing`'s. It can also pull its own plug, get another
address, say something that is not true, or have IPv6 alone.
`net.radio(made_up_link::wireless, {.lost = 10, .twice = 20})` loses ten packets in a
hundred, and doubles twenty.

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
