# net-config

Status: experimental (0.1.0). Decision 0248.

Names: target `vtr::net-config`, include `<vtr/net_config/...>`, namespace `vtr::net`.

The network of a computer without an operating system as one object, `net::machine`, and
what is in it, one object for each thing that a machine on the native stack needs to be
reached and to find others. The protocols are in `dhcp`, `dhcp6`, `linklocal`, `mdns` and
`dns`; this component puts them on `vtr::net::stack`: the port, the buffers, the hooks,
the waits, and the reason when there is no address or no name. Not for a program that uses
the system's sockets, where the system has the addresses. [USAGE.md](USAGE.md) shows it in
use.

- `machine`: a card, the stack, an address of each family and a resolver, as a
  `net::network`: a program that `net::run` starts on it is the program for Linux. It
  watches the cable, and its errors say what is wrong with the machine itself.
- `run_on_every_core`: a program on every processor core of such a computer, as on a
  system with threads (decision 0289): one card with one queue, one address and one name
  for the network, and a whole `net::network` for each core.
- `watched_board`: a board that also knows how long each of its cores was busy.
- `leased_address`: an IPv4 address from a DHCP server.
- `any_address`: the same, and an address of the machine's own (169.254.x.y, RFC 3927)
  while no server gives any.
- `any_address6`: an IPv6 address from a DHCPv6 server, or the one that the stack makes
  from a router's prefix, and the name servers of both (RFC 8106).
- Each has `run`, `now`, `wait_for_address`, `wait_for_change` and `cable_in`, and one
  enumeration, `address_trouble`, of why there is no address.
- `machine_name`: a name under `.local` with the services offered, the next name after a
  conflict, one enumeration of why there is none, and `find` for a neighbor's address.
- `service_browser` and `find_services`, `neighbors`' own, on a `machine` or on the port
  of a `machine_name`: which services there are, and which come, change and go;
  `lone_service_browser` is for a stack without either.
- `resolver`: the addresses of a name, asked of the name servers that came with the
  machine's address, or with several.
- `net-config-testing`, beside it, is a network in the program for tests, with servers of
  good or bad manners and neighbors.

API: `vtr/net_config/machine.hpp`, `vtr/net_config/every_core.hpp`,
`vtr/net_config/watched_board.hpp`,
`vtr/net_config/leased_address.hpp`, `vtr/net_config/any_address.hpp`,
`vtr/net_config/any_address6.hpp`, `vtr/net_config/address_state.hpp`,
`vtr/net_config/reports.hpp`, `vtr/net_config/machine_name.hpp`,
`vtr/net_config/service_browser.hpp`, `vtr/net_config/resolver.hpp`.

Untrusted input: frames, whose core `run_on_every_core` looks for (`net_config_received_frame_fuzz`); `dhcp`, `dhcp6`, `mdns`, `dns` and the stack parse the rest.
Footprint gate: `net_config_footprint` (a program with one object links none of the others).
Compliance matrices (`research/protocols/compliance/`): `rfc3442.md`, `rfc5227.md`,
`rfc8415.md`, `rfc6762.md`; the routers' name servers of RFC 8106 are row 47 of `rfc4861.md`.

## Files
- `include/vtr/net_config/machine.hpp`: `machine`, and the concepts `board` and
  `machine_card` for what it is made from; `changing_card` for a card whose adapter may be
  replaced by one with another hardware address; `knowing_card` for one that says what the
  processor has for AES-GCM.
- `include/vtr/net_config/machine_config.hpp`: `machine_config`, and
  `machine_config_error` for a field that is refused.
- `include/vtr/net_config/detail/machine_impl.hpp`: its member functions.
- `include/vtr/net_config/detail/machine_stream.hpp`: its connections and listeners.
- `include/vtr/net_config/detail/self_reach.hpp`: what the machine sends to itself.
- `include/vtr/net_config/every_core.hpp`: `run_on_every_core`, the concept
  `many_core_board` for what it is made from, and what is otherwise than with threads.
- `include/vtr/net_config/watched_board.hpp`: `watched_board`, around a board for one core
  or for several.
- `include/vtr/net_config/detail/crew.hpp`: what the cores have together: the rings
  between them, the ports in use, the news of the network and the end.
- `include/vtr/net_config/detail/crew_lanes.hpp`: the same on a card with a queue for each
  core, and what such a card is.
- `include/vtr/net_config/detail/core_card.hpp`: the card and an address as each core has
  them, and how a frame finds its core.
- `include/vtr/net_config/detail/card_shares.hpp`: how core 0 and the others divide the
  places of a card, and whose the frames in it are.
- `include/vtr/net_config/detail/received_frame.hpp`: what a frame says about its core.
- `include/vtr/net_config/detail/core_network.hpp`: the network of one core.
- `include/vtr/net_config/detail/machine_sharing.hpp`: what core 0's `machine` tells the
  others, and what they do with it.
- `include/vtr/net_config/address_state.hpp`: `address_state`, `address_state6`,
  `address_trouble` with `describe`, `name_server_list`.
- `include/vtr/net_config/leased_address.hpp`: `leased_address` and its config.
- `include/vtr/net_config/any_address.hpp`: `any_address` and its config.
- `include/vtr/net_config/any_address6.hpp`: `any_address6` and its config.
- `include/vtr/net_config/reports.hpp`: `address_loss_report` and `router_flags_report`,
  the stack's hooks as objects, also for a program that runs a client itself.
- `include/vtr/net_config/machine_name.hpp`: `neighbors`' class `machine_name` on a stack, and
  its config.
- `include/vtr/net_config/name_on_machine.hpp`: the same on a `machine`, made as on a
  system's network, which asks again after the cable was out.
- `include/vtr/net_config/service_browser.hpp`: how `neighbors`' `service_browser` hears
  and asks on a stack, and `basic_lone_service_browser` with its config.
- `include/vtr/net_config/detail/cable_watch.hpp`: who is told when the cable is in anew.
- `include/vtr/net_config/resolver.hpp`: `resolver`, its config and `knows_name_servers`.
- `include/vtr/net_config/detail/address_waits.hpp`: the waits of the three address objects.
- `include/vtr/net_config/detail/mdns_port.hpp`: port 5353 and the group, `find`, and the
  list of browsers that hear what comes.
- `include/vtr/net_config/detail/message_buffers.hpp`: the pool for messages.
- `include/vtr/net_config/detail/question_log.hpp`: from a client's counters to a trouble.
- `include/vtr/net_config/detail/dhcp_part.hpp`: the DHCP client with its port and
  buffers.
- `include/vtr/net_config/detail/router_servers.hpp`: the routers' name servers, each for
  its time.

## Ownership, cancellation, allocation
A `machine` owns its card, the stack, their buffers and the address objects. Its board
must outlive it, and it must outlive every connection, listener, socket and resolver made
from it. It belongs to one core and is not moved. `net::run` starts its work before the
program and ends it after: connections that the program closed have a second for their
last bytes, the rest end with a reset, the addresses go back to their servers, and only
then the card stops receiving, all within 10 s whatever the network does.

What a `machine` does when its cable is out, or its address goes:

| What happens | Connections | Meanwhile and after |
|---|---|---|
| The cable is out for less than `cable_patience` (10 s) | go on | the server is asked whether the address holds; it is used until it says no |
| It says no, or nobody answers within 10 s | all end with `connection_aborted` | addresses of both kinds go, and are asked for as at the start |
| The cable is out for longer | all end with `connection_aborted` | connects and lookups fail at once, `no_cable`; back in, addresses are asked for |
| The card has another hardware address (`changing_card`) | all end with `connection_aborted` | nothing goes out from the old one; addresses are asked for at once, and a `machine_name` is asked for again |
| A lease ends with the cable in | those of that address end | those over IPv6 go on |

A home router that was switched on with the machine gives it an address at once, and its
name server says SERVFAIL or REFUSED until the router's own line is up. So a `machine`
does not believe that at first: as long as no name server of this network has given an
address or said "no such name", a lookup that ends `server_failure` asks again after 1, 2,
4, 8 and 16 s, within `patience` after the start or the cable's return. Lookups that wait
at the same time take turns, who has asked least first, and all go on when one has its
answer. In the last turn, some 36 s after the start, each asks for itself. From then on,
and once a server has said something, a `server_failure` is believed at once, until the
machine is in another network. So a name that is broken for good costs up to 40 s only
when it is the first that a program asks for. A line that comes up after the last turn is
missed by the lookups that waited for it, and the next one finds its name: a failure may
be asked about again only after a time that grows while it lasts (RFC 9520 3.2), and the
question after the one at 36 s would come at 68 s.

"The server" is the DHCP server. A machine with IPv6 alone asks the routers, and keeps its
address when one tells of its network again. The routers are asked in each case, and what
they told before holds for 10 s more unless they repeat it. Those begin again at each
return of the cable, so a loose plug ends nothing. No IPv6 address is used before its
check has run with the cable in. A machine that has forgotten a network, at a second
`net::run` too, sends nothing more under its old addresses, and its resolvers empty their
memory.

`net::run` waits for what the program spawned on `loop()`, and for no other task. A
detached one that sleeps goes on in the next `net::run`, if there is one; what it asks of
the network after the end fails with `not_running`. The machine and its board must outlive
it: at the end of `net::run` a line through the board's `tell` says when there is one.

With `run_on_every_core` each core has a `machine` of its own, with all of the above for
it alone; a connection, a listener and a socket belong to the core that made them. Core 0
has the card, asks for the addresses and tells the others. What crosses between cores is
copied: a frame lies in a ring of 256 for each core until that core has time, and one to
send in a ring of 256 that all others share. When a ring is full the frame is lost, as on
a cable. A connection's core follows from a hash of its addresses and ports with a key
from the board's entropy, and a core that does not listen there hands it on to the next.
No core remembers anything of a stranger's frame for that. `between_cores()` counts the
frames handed over, those that no core knew, and those lost, of which `unsent` were on
their way out.

Core 0 sends one frame of the others for each other core before each of its own. The
places in the card for frames to send are divided by the number of cores: the others
together never have those of one core, which stay free for core 0, and it takes more than
these only while none of the others waits. Its TCP tries again when half of its frames
have left, or after a millisecond. The board's card says how many places it has and how
many are taken (`tx_places()`, `tx_in_flight()`), and a board whose card does not is
refused by the compiler. The others look for free places at each turn of core 0's loop,
and each millisecond while it sleeps, so with 256 places at 4 cores they send 192 frames
in a millisecond at most then. Frames for which a core has no free buffer wait in their
ring too, those that it receives as those that core 0 sends for others, and `no_buffer`
counts how often. A received one may wait up to a millisecond though a buffer is free
again. At the end core 0 waits until the last frames of the others are out, within the ten
seconds that a network has to leave.

A UDP port is one core's, by `bind`, or all cores', by `bind_beside(listener)`: then each
sender stays with the core that its address and port give. While that core has no socket
there, the next one that has gets its datagrams, and no other sender moves. A datagram in
fragments to such a port is lost, and its fragments count among those lost.

With its first `bind_beside` each core but core 0 takes 0.4 MB until the program ends, a
ring of 256 frames of its own to core 0. `room_to_send()` of its sockets is then true only
when the next datagram does find a place. Of the answers to 2,000 clients who called four
cores at once over HTTP/3 (QEMU, an emulated Intel card) none was lost in four runs; with
one ring of 256 for all cores, where another core can be faster, it was 105 to 138 in each
of three.

With a `watched_board` the program asks for a core's `busy` and `elapsed` time since its
clock began, up to the moment of the question, from any core. Busy is all but the time in
the board's `wait`, so these count too: interrupts that come while the core is awake,
looking for work that is not there, and in a virtual machine the time in which the host
gave the processor to somebody else. The interrupt that ends a sleep does not count, nor
does what the host does for the machine, as to carry its frames: the machine sees neither.
Each sleep costs two readings of the clock more, and a program with another board nothing.

An address object owns its socket, its buffers and the client. The stack, the loop and the
network card must outlive it, and its `run` must have ended before it goes. It is not
moved or copied; the host name is copied. Its destructor takes back the stack's hooks.

A `machine_name` copies its host name and its services, but not the services' texts, which
must outlive it. It must outlive the browsers made of it. `next` of a browser is for one
task at a time; `each` may be called at any time.

The address objects must outlive a `resolver` made with them, and it must outlive its
lookups, which it counts: its destructor asserts that none is under way. It has no `run`.
Each lookup compares the servers that the address objects have now with those it knows,
and others empty its memory. An IPv6 server counts when there is an IPv6 address to ask it
from. It compares them again before each question, so servers that come while the first
are silent are asked next. Without an address it has no servers, and a lookup ends with
`no_servers` at once. A lookup copies its name at the call. It holds a buffer of 2048
bytes for each lookup that waits for a server.

`run(stop)` works until `stop` is requested, and may be called again after it has ended.
Any number of tasks may wait. A wait ends with the address or the new state, with
`timed_out` at its limit, and with `canceled` when its token is, or when a `run` ends,
also by an exception. A wait begun before the first `run` lasts until that one has ended.

Buffers come from the pages of `Pages`, a template parameter, `alloc::pages` unless named:
one of 2048 bytes for each message, and none between two. Coroutine frames come from the
default pool, and from there come the 1200 bytes or so for each service that a browser
knows, unless the program names another allocator, and the texts. Nothing else is
allocated.

### Errors
- `machine`: its constructor throws `invalid_argument` with a `machine_config_error`,
  which names the field of its config and what it may be, `io_failure` for a board without
  random numbers, `out_of_space`, and what the card throws. `connect` throws
  `connection_failure` (`network_unreachable`) when the machine has no way to there;
  `trouble()` says which it is, and `net::connect`, `tls::connect` and `web::client` throw
  that: `not_running`, `no_cable`, `no_address`, `no_name_server`. A machine with an IPv6
  address alone waits as long for an IPv4 one as a machine with none, `patience` (40 s)
  after the start or the cable's return, when nothing else will do: for a name without an
  IPv6 address, or a server whose IPv6 address refuses. `wait_for_way` waits so for who
  connects with less patience, and throws nothing. `listen` and `bind` throw
  `invalid_argument` for a place that is not this machine. `start` throws `out_of_space`,
  and nothing is begun then. A connection that the machine ends throws
  `connection_aborted`.
- `run_on_every_core` throws what the first program threw that did, once all cores have
  ended: the exception itself when it was core 0's, else its like, with its kind, its code
  and as much of its text as fits (`vtr/core/failure_note.hpp`). Besides,
  `invalid_argument` for no core at all, and what `machine`'s constructor and `start`
  throw, on any core. `bind` throws `state_conflict` (`address_in_use`) for a UDP port
  that another core has, and `bind_beside` for one that a core has alone. On several cores
  `bind_beside` throws `invalid_argument` for a port from 49152 on.
- The constructors of the parts throw `state_conflict` (`address_in_use`) when the
  client's port is taken on this stack, by another address object for one, or, for
  `any_address6`, when somebody has the stack's `set_ipv6_events`; `out_of_space` when the
  stack has no place for a socket; `invalid_argument` for a host name that is not allowed,
  a negative time, and a stack without IPv6 (`unsupported`). `machine_name` and the
  browsers throw the same three: `state_conflict` for port 5353, and `invalid_argument`
  with a code of `mdns::text_error` for a text. Nothing of a refused object stays on the
  stack.
- `find` throws `invalid_argument` for what is no name under `.local`, and `out_of_space`
  when the stack has no place for its socket. Nobody there is a value, `timed_out`.
- `run` throws `out_of_space` when there is no memory for a coroutine frame, and nothing
  for what the network does. The address is given up first, and every wait ends with
  `canceled`. `run` may be called again.
- `resolver::resolve` throws `out_of_space` for a coroutine frame. All that the servers do
  or leave undone is a value, `dns::status`.
- The waits throw `out_of_space` for their own frame, and leave all as it was.
- A silent server, a refusal, a page that the allocator does not give and a send that
  fails are values, `address_trouble`: the client meets them again and again and goes on.

## Limits and frames
- 3 name servers (`name_server_list::most`): the DHCPv6 server's first, then the routers'.
  Of a DHCP server's list only the first, because `dhcp::lease_info` has one.
- A host name has 63 characters at most.
- On several cores 16 datagrams in fragments to a port of one core are put together at a
  time, and 8 fragments may come before the first of theirs. Anybody can fill both with
  fragments to such a port, and others' are lost then. Datagrams to a port of all cores
  take one of the 16 places in all. The 8 are for each fragment whose first one is not
  known, whatever port it is for: also for the last ones of a datagram that has lost its
  place among the 16.
- `machine`, on `kvm-x86_64` with an e1000e card (`examples/fridge/tests/cost.hpp`; pages
  are of 4 KiB): 38,800 bytes, and 203 pages at rest, of which the card's receive ring of
  256 buffers takes 128. A `web.post` by name takes 28 more at its peak, and 24 of them
  stay in the pools until the next. The same parts put together by hand take 37,560 bytes
  and the same pages; `fridge_cost_qemu` and `fridge_cost_by_hand_qemu` hold both under
  240.
- Sizes, x86-64: `leased_address` 1072 bytes, `any_address` 1352, `any_address6` 1448
  (`examples/net_config_cost.cpp` holds them). On `qemu-cortex-m`: 928, 1136 and 1272.
- `machine_name` 1728 bytes and 3000 with one service, `service_browser` 544,
  `lone_service_browser` 792; on `qemu-cortex-m` 1544, 2768, 384 and 536.
- `resolver` 3536 bytes over IPv4 and 3608 with an `any_address6` among its address
  objects. It asks 3 servers at most, of the address objects in the order that they were
  given in, and remembers 8 answers. Frames of a lookup that waits for a server: 3.6
  kilobytes in four (GCC), 4.9 in three (Clang).
- Up to 8 services with a `machine_name`, as `mdns::responder` has them. A browser knows
  as many as there are, or as the program says; `left_out()` counts the rest.

Frames on x86-64, in bytes, by `tools/frames/frames.py`, GCC 14 (debug) and then Clang 20
(optimized, which puts callees into their caller): `wait_for_address` 200 and 160,
`wait_for_change` 392 and 352, both until they return, and one of `io::within` with a
limit; `run` of `leased_address` 104 and 432, of `any_address` 176 and 1432, of
`any_address6` 112 and 232, beside those of the clients, which their READMEs give.
`wait_for_name` 216 and 168, `find` 1312 and 712, `next` 976 and 944; `run` of
`machine_name` 232 and 1208, beside the responder's, of `service_browser` 536 and 264, and
of `lone_service_browser` 168 and 1064 with another of 760 and 408 for what it hears.

## Known hazards
- **A bad cable can end a program's first connect.** In a network with IPv4 alone, one
  start in 700 fails when one frame in twenty is lost, and one in 75 when it is one in
  ten. Where a router gives IPv6 addresses too, it is one in 9000 and one in 1100 for a
  server that has both kinds, and one in 1300 and one in 150 for one that has IPv4 alone
  (9000 starts each, `net_config_machine_lossy.cpp`). A program that has to go on asks
  again, as the machine does.
- **What was on its way when the cable went may still go out.** A `machine` looks at its
  cable four times a second. What it hands to the card before it has seen that the cable
  is out can lie there and go out when the cable is back, perhaps in another network.
- **A quick move can keep a server's IPv6 address.** A `machine` that has only an address
  from a DHCPv6 server, is carried to another network within `cable_patience`, and finds a
  router there but no DHCPv6 server that answers, takes the network for the old one. The
  address stays until its lease ends.
- **An address is no proof of a cable.** Only `machine` sees the network card's link. With
  the parts alone, in another network the old address may stay until its lease ends, as
  that network's server can be silent about it: call `cable_in()` when the link comes
  back.
- **A program that computes on core 0 stops all cores' network.** With
  `run_on_every_core`, every frame goes through core 0, once in each turn of its loop.
  What computes for long without a `co_await` runs on another core.
- **Whoever answers is believed**, as DHCP and router advertisements have no proof.
- **Two reports alone on one stack.** The second `address_loss_report` or
  `router_flags_report` takes the first one's place, and whichever goes first clears it:
  the stack does not say whether a hook is set. The address objects cannot meet this, as
  their port is refused first.
- **`any_address` attaches the card anew**, with the rewrite that sends ARP from a
  link-local address to all. A program that attached the card with a rewrite of its own
  loses that one, and the card stays so after the object has gone.
- **A resolver believes the servers that it was told of**, and whoever answered the DHCP
  question told it. Let TLS tell who is there.
- **The trouble is that of the last question.** A client waits up to 65 seconds between
  two, so what changed in the network shows no earlier.
- **One name on a stack.** Port 5353 can be bound once, so a `machine_name`, a
  `lone_service_browser` and the program's own `mdns::responder` exclude each other: the
  second throws `state_conflict`.
- **On every core, one has the name and the browsers.** Several cores can each have a
  `machine_name`, and none hears that another has the same name. An answer that a neighbor
  sends to this machine alone goes to one of the cores that have port 5353, so a browser
  on another one finds that neighbor a second later.
- **The machine tells everybody about itself.** Name, services and address go to all who
  are on the network, unasked, and a browser tells what it looks for.

## Not supported
- A `machine` with a fixed address, with one of its own (169.254.x.y) or without IPv6, and
  its loopback address for a listener: nobody else is on it.
- A fixed address: `stack::configure` is one line.
- Keeping a DHCP lease over a restart: `dhcp::client` with a store does.
- More than one network card, and more than one queue of a card.
- `run_on_every_core`: segments that the card cuts (TSO), frames over 1,500 bytes, and TCP
  in fragments, which is dropped.
- A `machine` needs a board (`net::board`), and there is not yet a board that comes with
  the library: `examples/fridge/pc_board.hpp` is one to copy.
- Names and services over IPv6 on the native stack, which takes no part in `ff02::fb`: a
  neighbor that has IPv6 alone is not found from it.
- Name servers of a router for IPv4-only machines, search lists, and a hosts file for
  `resolver`.

## Verification
`net_machine_test` (82 cases): a thousand names at once; three name servers that disagree;
`net::network`'s contract on `machine`, and the names contract of `neighbors` on its
`machine_name`; `neighbors`' list of printers on it, with and without a cable and beside a
name, and a browser when the cable was out for a moment and when its card has another
address; a card whose hardware address changes, seen by a look at the cable or not, with
IPv4, with IPv6 alone and with a name, what a DHCPv6 server knows it by, and when its
neighbors follow; forged frames, what a connect says without a cable, an address, a name
server or an answer, each family alone and one after the other, who waits for a DHCP
server that is silent or never confirms and who does not, a name server that cannot say
until its router's line is up, every way that the cable and the address go, a loose plug,
a check with the cable out, another network after each time without the cable and what
goes out there, a name asked for in the last one, 900 starts with one frame in a hundred
lost, which all connect, and 900 with one in ten, of which 3 % may fail, each refused
config, and the end: what was written just before it, and 240 seeds with routers and
servers that go on talking. In QEMU it is `fridge_network_contract_qemu`
(`examples/fridge`).

`net_every_core_test` (64 cases), on the threads of `net-config-testing`'s `office_cores`:
one lease, one address of each kind and one answer to a ping for four cores, each of which
has visitors and can ping others; `net::network`'s contract on all of them at once;
connections out, by name and to the machine itself; ports that are shared, taken and free
again, and a free one when nearly all are taken; datagrams of several frames, also in
another order; a UDP port of all cores (`network`'s suite of one, senders from another
machine, a core that comes late or leaves, room of its own to send, fragments); who else
claims the address; a card that takes nothing for a while, or for good at the end, or is
always full: then neither core 0 nor the others have less than half of an equal part, or
are without a frame for over 2 ms, with passes of one length from 2 us to 1 ms (4 ms with
mixed ones: the longest was 2.4 ms, and 3.2 ms at a card that tells of 64 sent frames at
once); a core without a free buffer; another network, and a cable that is out; each way to
end; and how long each core was busy (`watched_board`). In QEMU, on four processors, it is
`every_core_qemu` (`examples/every-core`). `net_crew_threads_test` (7 cases), with threads
that do run at the same time, and under ThreadSanitizer: the frames between the cores, the
news, who sleeps and is woken, one frame round cores without a timer, the ports, several
failures at once.

`net_config_test`: the waits (several waiters, limits, a run that ends or throws), each
trouble with a server that causes it and its order after another, a lease that ends, an
address that a neighbor has or takes, another network, a second object on a stack, no
memory for a buffer, the change between a server's address and the machine's own in both
directions, ARP sent to all, IPv6 with a server, a prefix, both and neither, and the
routers' name servers with their times. Names: a conflict, refused texts, no memory, sends
that fail, the goodbye before the address goes, `find` with nobody there and with
strangers. Browsers: two on one port, a neighbor without power, another address, no room,
no memory, and each end of `next`, on a clock that moves at each reading too. `resolver`:
which servers it asks, with one address object and with two, new servers, none, and its
end before a lookup's. All on the native stack in the simulator, under fixed seeds. The
guide's programs run against their expected output, `fridge_first` with dnsmasq and a web
server on a TAP device. `freestanding_link_probe` compiles and
links every member on the no-OS presets. Mutations: `tests/mutations.json`, and for cores
with lanes of their own `hal/hyperv-board/tests/mutations.json`. With real peers, by hand:
`tests/README.md`.

## Benchmarks
`net_config_bench`: `now()` of an address object that has its address, IPv4 and IPv6. Each
waiter takes one whenever something may have changed, a few times an hour: nothing here is
in a packet's path.

2026-12-25, AMD Ryzen 9 5950X (32 hardware threads, not pinned) under WSL2, clang 20
optimized (linux-clang), fastest of 5 runs under the measurement lock at a 1-minute load
average of 0.95 to 1.12.

| Benchmark | ns/op |
|---|---|
| `any_address`: `now()` | 2.2 |
| `any_address6`: `now()`, of three addresses on the stack | 17.0 |
