# Changelog: net-config

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- `bind_beside` takes 0.4 MB on each core but the first, where it took 1.6: QUIC asks for
  room before it makes a datagram, so a short ring to the first core loses none.
Usage guide unchanged: a program binds as before.
- `machine::socket_type::room_to_send()`: whether the card has a place for a datagram,
  asked before one is made. On several cores it is this core's part of the card, its own
  queue of it, or its way to the first core. With the cable out there is room: what is
  sent is lost there. The lane of a `spreading_card` has `has_room()` for it.
Usage guide unchanged: a program sends, and looks at the answer.
- `run_on_every_core` on a card with a queue for each core: each core receives and sends
  its connections' frames on its own queue, and core 0 gets the rest. The card is taken
  back after the last program and before the last core leaves. Other cards are used as
  before. A connection that a core opens has a local port whose answers come to that core,
  and the key of the hash is one that spreads consecutive ports evenly. A datagram to a
  group or to all reaches every core that listens, on whichever queue it comes.
- Fixed: `run_on_every_core` on a board whose `off()` finds no memory throws
  `out_of_space`, where it panicked.
Usage guide unchanged: a program is written as before; the board chooses.
- On every core of a machine the places of the card are divided between core 0 and the
  others by their number, so that neither starves the other at a card that is always
  full: a waiting connection of core 0 got one place in a thousand. The card of a
  `many_core_board` has `tx_places()` and `tx_in_flight()` for it. Frames that a core
  receives wait for a free buffer, and are not lost. The last frames of the other cores go
  out before the end also on a slow card.
Usage guide unchanged: nothing is called for it.
- On every core of a machine, core 0 sends one frame for each other core before each of
  its own. Without a free buffer the others' frames wait; they were lost, and not counted
  as on their way out. A core with a socket at a UDP port of all has a ring of 1,024
  frames of its own to core 0. A crowd of 2,000 clients lost thousands of answers there.
  `between_cores().unsent` and `no_buffer` count both.
Usage guide unchanged: nothing is called for it.
- `bind_beside` on every core of a machine: a UDP socket for each at the port of a
  listener, whose senders are divided as connections are. A server with `web::h3` uses it.
Usage guide unchanged: a server uses it, and a program does not.
- `machine::hold_datagrams`, as the networks of Linux and Windows have it: a server with one
  UDP socket for all its clients asks for more than the eight datagrams that a new socket
  holds. `web::h3` does.
Usage guide unchanged: `web::serve` asks, and a program does not.
- `watched_board`, around a program's own board: how long each core was busy, for a
  program that shares out work or says how full its machine is.
Usage guide unchanged: its programs do not ask.
- `every_core.hpp`: `net::run_on_every_core` on a computer without an operating system,
  whose cores have one card and one address (decision 0289). A `machine` on one core is as
  it was. `machine_name`, `service_browser` and `find_services` take the network of a core
  as they take a `machine`.
Usage guide unchanged: a program for all cores is `net-linux`'s guide's, with a board
here.
- Known hazards (README): A program that computes on core 0 stops all cores' network. On
  every core, one has the name and the browsers.
- `machine::crypto_features`, where the card says what the processor has for AES-GCM
  (`knowing_card`), as a system's network has it.
Usage guide unchanged: a library that has TLS asks, and a program does not.
- `machine::wait_for_way` waits for an address from which one of several others can be
  reached, as `connect` does for its own: for who connects with less patience than the
  machine has, as `dns::over_tls` with its name servers.
Usage guide unchanged: the guide's programs connect, and wait by that.
- The questions of `resolver` and `machine` have an EDNS record (`dns`), so an answer of
  up to 1,232 bytes comes in one packet. A server that drops such questions costs 2 s for
  each new name.
Usage guide unchanged: a lookup is written as before.
- `resolver`, and so a `machine`, finds a hundred or a thousand names at once, over 12 of
  the stack's 16 UDP sockets, or over all but 4 of another number. 14 of a hundred were
  found, and the others ended with `no_resources`.
- A `machine` on a cable that loses frames connects by name far more often: with one frame
  in ten lost, 1 start in 14 failed. A server asked again gets the same question, whose
  late answer counts, and three questions in place of two (`dns`);
  `machine_config::patience` is 40 s, not 30; and beside an IPv6 address, what cannot go
  on without an IPv4 one waits for it as long, not 15 s, also when a DHCP server has made
  an offer and is slow to confirm it. In a network without a DHCP server a connect says so
  10 s later than before, and in one with IPv6 alone a first connect to an IPv4 address 25
  s later. A lookup whose name servers are silent asks one that the machine has heard of
  meanwhile as its next question, and goes on when the address goes; another that begins
  without an address says so at once. New hazard: A bad cable can end a program's first
  connect.
- On a `machine` a name server that cannot say (SERVFAIL, REFUSED) is asked again for up
  to `patience`, as long as none of this network has said anything: a router that was
  switched on with the machine says so until its line is up, and a program's first connect
  failed at once. After the first answer it is believed at once, as before. Lookups that
  wait at the same time take turns, and in the last turn, some 36 s after the start, each
  asks for itself: names that are broken for good are not in a good one's way.
- `machine::resolver_type::resolve_more`, for who has an address of the host already: it
  does not wait until this one can be connected to. `dns::named_pool` calls it, so an NTP
  pool that has IPv6 addresses no longer waits up to 40 s for an IPv4 one.
- `net::board` says what a device's program may ask of a board: `off()`, the token of its
  switch (decision 0271).
Usage guide unchanged: its fridge ends by itself; `desk-board`'s guide has a device that
is switched off.
- The usage guide begins with a fridge on a TAP device (`fridge_first`), which gets its
  address from dnsmasq and asks a web page how cold to be; its bad day in the simulated
  office, `fridge_day`, is under "Testing your program".
- `fridge_first` runs on `desk::board` of `desk-board`, in place of a header of its own.
- Fixed: on a `machine`, a name that was asked for before the network was given up failed
  with `no_address` when the cable was back meanwhile, though an address was on its way.
  The lookup now begins again in the next network.

- `service_browser` is `neighbors`' class, on a `machine_name` as before and now on a
  `net::machine` itself, with `find_services` beside it. What it tells is a
  `net::service_news` with what the service says of itself, and `news->address` has the
  port. It keeps as many as there are unless `most` is set (the default was 32), and tells
  `found`, `changed` and `gone` once an address has settled. It asks anew when the cable
  was out or the card has another hardware address. `lone_service_browser` takes a
  `lone_browser_config`. `find` gives a `net::neighbor_address`; `v4()` is what it gave.
  Its `trouble()` says when its last question did not go out.
- Fixed: a `machine` made before its card had an address asked DHCPv6 servers as the
  client of address zero, as every other such machine did. `any_address6::new_mac` tells
  it the first.
Usage guide unchanged: a program calls nothing for it.
- `changing_card`: a card that says `mac_may_change` may have another hardware address
  when its adapter was replaced. `machine` takes it and sends nothing from the old one,
  ends what is open, and asks for addresses as another client; a `machine_name` goes on
  with the new one. Any other card has no code for it. `leased_address::new_mac` is the
  same for a program with its own stack.
Usage guide unchanged: its cards keep their address; `hyperv-board`'s guide shows one that
does not.
- `net::machine_name name(net, {.hostname = "coffee"}, page)` on a `net::machine`
  (`name_on_machine.hpp`): the lines that a program for a system's network has. It asks for
  the name again when the cable was out (RFC 6762 10.2), and finds itself.
Usage guide unchanged: it gets this with the first program that has a name on every network.
- `machine::has_cable` and `cable_since`.
- `machine_name` is a specialization of `neighbors`' class template, whose third argument is
  the network and has the bare stack as its default: `machine_name<2, pages>` is what it
  was. `name_state` and the waits have moved there, with their names.
- `machine_name` is 8 bytes larger: `mdns`' responder remembers when it last spoke, so that
  it says nothing twice within a second.
- `net::machine` (`machine.hpp`, decision 0261): the network of a computer without an
  operating system as one object, a `net::network` for `net::run`, `net::connect` and
  `web::client`: the card, the stack, addresses of both families, names, and the watch on
  the cable. The usage guide begins with it (`examples/fridge_day.cpp`).
- `machine_config` (`machine_config.hpp`): a limit of 0 is the usual one, so that
  `{.limits = {.connections = 100}}` changes one thing; a value that will not do is
  refused with a `machine_config_error`, whose text names the field.
- `resolver` asks an IPv6 server only when there is an address to ask it from, and once
  more when all were silent and others have come meanwhile. A router's name servers arm no
  timer while their `any_address6` does not run.
- `leased_address::cable_back()` and `any_address6::cable_back()`: the cable was out for a
  moment, so the server is asked whether the address still holds, which is used meanwhile.
- `leased_address`, `any_address` and `any_address6` (decision 0248): the address of a machine
  on the native stack as one object, from a server or of the machine's own, with waits, the
  reason when there is none, and the name servers that came with it.
- `machine_name`: a name under `.local` and the services offered with it, why there is no
  name, and `find`, which gives a neighbor's address.
- `service_browser` tells which services of one type come, move and go, beside a
  `machine_name`; `lone_service_browser` does without one.
- `resolver`: names to addresses, asked of the name servers that came with the machine's
  address, or with those of several address objects.
- `address_loss_report` and `router_flags_report`: the stack's hooks as objects, for a
  program that runs `dhcp::client` or `dhcp6::client` itself.
- Known hazards: "An address is no proof of a cable", "Whoever answers is believed", "Two
  reports alone on one stack", "`any_address` attaches the card anew", "The trouble is
  that of the last question", "One name on a stack", "The machine tells everybody about
  itself", "A resolver believes the servers that it was told of", "What was on its way
  when the cable went may still go out", "A quick move can keep a server's IPv6 address".
