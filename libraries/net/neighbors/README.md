# neighbors

Status: experimental (0.1.0). Decision 0261.

Names: target `vtr::neighbors`, include `<vtr/neighbors/...>`, namespace `vtr::net`.

A program on a computer at home finds the printer beside it, and is found itself as
`coffee.local`, without a server for names. It works over each `network` that can say on
which links the computer is, with multicast DNS (`mdns`) on every one of them. It is not a
resolver for the wide world's names; that is `net.resolver()`. [USAGE.md](USAGE.md) shows
it in use.

- What is there, asked once: `find_services` has all who answer within two seconds.
- What is there, followed: `service_browser` tells what was found, changed or went, at
  once when it says goodbye, and in time when its plug is pulled.
- Each service once, with its name for a person, an address to connect to, and what it
  says of itself: a printer on cable and wireless is one, and has gone when it has gone
  from both.
- A name of the program's own on all links, whichever come and go meanwhile, with its
  services; `coffee-2` on all of them when somebody on one has `coffee`.
- Beside the system's own responder, or another program's, on the same port.
- The reason when there is no name or nothing can be asked, and another try without the
  program's doing.
- `find`: the address of a neighbor whose name is known, from whoever answers first.

API: `vtr/neighbors/find_services.hpp` (`find_services`, `look_options`, `service_list`),
`vtr/neighbors/service_browser.hpp` (`service_browser`, `browser_options`),
`vtr/neighbors/service.hpp` (`service`, `service_kind`, `kind::printers`),
`vtr/neighbors/machine_name.hpp` (`machine_name`, `name_options`, `network_name_state`),
`vtr/neighbors/name_state.hpp` (`name_state`), `vtr/neighbors/run_waits.hpp`.

```cpp
const auto printers = co_await net::find_services(net, net::kind::printers);
for (const net::service& printer : printers)
  std::println("{} at {}", printer.name, io::text(printer.address).c_str());

constexpr mdns::service page{.instance = "Coffee machine", .type = "_http._tcp", .port = 80};
net::machine_name name(net, {.hostname = "coffee"}, page);
scope.start(name.run(scope.token()));
const auto called = co_await name.wait_for_name();          // "coffee", or "coffee-2"
const auto grinder = co_await name.find("grinder.local");   // its address
```

On a machine without an operating system the same lines work with `net-config`'s
`service_browser.hpp` and `name_on_machine.hpp`, on a `net::machine`.

Examples: `examples/printers.cpp` (what is there, with its test), `coffee_status.cpp` (a
page of what was found), `printer_evening.cpp` (what comes and goes) and
`coffee_at_home.cpp` (a name, and a neighbor's address).

Standards: RFC 6762, RFC 6763, by `mdns`.
Compliance matrices (`research/protocols/compliance/`): `rfc6763.md`.

Untrusted input: messages of any machine in the network, which `mdns` and `dns` parse; what
is kept of them is fuzzed here (`neighbors_services_fuzz`).
Footprint gate: `neighbors_footprint`

## Files
- `include/vtr/neighbors/find_services.hpp`: `find_services`, its options and its list.
- `include/vtr/neighbors/service_browser.hpp`: `service_browser`, and what it can be made
  of.
- `include/vtr/neighbors/service.hpp`: a service that was found, the kinds of services,
  and what became of one.
- `include/vtr/neighbors/neighbor_address.hpp`: an address with the link on which it is
  good.
- `include/vtr/neighbors/look_error.hpp`: why `find_services` could not ask.
- `include/vtr/neighbors/machine_name.hpp`: `machine_name` over a network with links, its
  options and its state.
- `include/vtr/neighbors/name_state.hpp`: the class template's name, the state that every
  one tells, which names are allowed, and what stands in a name's way.
- `include/vtr/neighbors/run_waits.hpp`: the waits beside an object's `run`.
- `include/vtr/neighbors/testing/names_contract.hpp`: what every `machine_name` does, as a
  suite: 8 cases, for a system's network and for a bare stack.
- `include/vtr/neighbors/detail/service_book.hpp`: what a browser knows, without sockets;
  its bodies are in `include/vtr/neighbors/detail/service_book_impl.hpp` (links, messages,
  when there is work) and `include/vtr/neighbors/detail/service_group_impl.hpp` (which
  services are the same, and what the program is told).
- `include/vtr/neighbors/detail/service_impl.hpp`: the bodies of `service.hpp`.
- `include/vtr/neighbors/detail/find_services_impl.hpp`: those of `find_services.hpp`.
- `include/vtr/neighbors/detail/service_ears.hpp`: its sockets on each link.
- `include/vtr/neighbors/detail/finder.hpp`: the search behind `find`.

## Ownership, cancellation, allocation
The network must outlive a `machine_name` and a `service_browser`, and the texts of a
name's services must outlive the name; the services themselves, its host name and what a
browser looks for are copied. A `service` and a `service_list` own all that they say, and
stay as they are when the network changes.

While `run` runs, each link has a socket and a buffer pool that takes its memory by the
page, all in one coroutine frame, which goes when the link does; a name has a responder
there too. `run` ends when its `stop` is requested, a name's after a goodbye on every link
that is still there. `find` and `find_services` have a socket for each link and need no
`run`.

A browser keeps what it finds in the memory that it is given, the default pool unless
told, while memory lasts, or up to `most` devices. One that finds no place is counted
(`left_out()`), and is asked for again when another has gone. What the list shows loses
nothing to a newcomer, neither its place nor a better address, but for the sender with
more than half of the places ("Known hazards"). What found no memory is asked for again
after a second, then ever more seldom while there is none. A change among n services costs
about log2(n) steps; a long list is worked through in pieces of 64, with turns for the
program's other tasks between them.

Services of one name are one when they are of one type on one link, at one host's name, or
at one address on one link. The address given is of a network of this computer where there
is one, IPv4 before IPv6; then one behind a router; then one that is good on its link
alone.

### Errors
The constructors throw `invalid_argument` with an `mdns::text_error` for a name, type or
text that is not allowed, and `io_failure` when the network has no random numbers; nothing
is made then. `run` throws nothing of what goes wrong with the network: `now()` and
`trouble()` tell it (`mdns::trouble`), and it is tried again. `find` throws
`invalid_argument` for what is no name under `.local`, `io_failure` when the system shows
the program no links, and `out_of_space` without memory for the wait.

`find_services` throws a `look_error` when it could not ask: `connection_failure`
(`no_network`), `state_conflict` (`port_taken`), `io_failure` (`not_allowed`,
`not_heard`), `out_of_space` (`no_memory`) and `invalid_argument` (`bad_options`), all but
the last after the time that it had. A list that is empty says that it asked and heard of
nobody. That nobody answers, or that a name
is taken, are values: they are the others' doing. So is whatever a stranger sends: a
message that cannot be read is counted (`stats().malformed`) and forgotten.

## Limits and frames
Sixteen links, and eight services of a name's own. No bound on the services that are found
unless the program sets `most`. A wait without a limit of its own ends after ten seconds,
`find` after three, and `find_services` after two. Three programs of one computer may have
the same name, which makes them one for the others.

## Known hazards
- **What is found was said by a stranger.** Any machine in the network can say that it is
  the kitchen printer, and nobody has proved it. `name`, `host` and `text["..."]` steer no
  terminal, but in a web page they are escaped like any other text.
- **A stranger can announce a million printers.** They are kept while there is memory. A
  program for a network that it does not trust sets `most`. Then one address that has more
  than half of the places gives them up when another one's needs one; a stranger with many
  addresses still takes them all.
- **Two seconds miss who answers late**: a printer that sleeps, or one on a radio that
  lost two questions. `.within` makes `find_services` look longer.
- **Two programs with one name are one computer.** Both answer for `coffee.local`, and
  nobody can tell them apart by it. Give each a name of its own when they are two things.
- **What the system gives names is the system's.** A program that takes the computer's own
  name offers its services under it, and leaves the addresses to the system's responder.
- **Two machines that say the same are one.** Two printers of one name whose hosts have
  one name too, each in a network of its own, are given as one, with one address.
- **The computer's own name comes seven seconds later**, where no responder of the system
  answers for it. Until then the program says no address, for a responder that starts
  meanwhile would take it for a conflict and rename the computer. It is so after each
  start, after a sleep, when a link comes back and when the system's responder ends.
  `now()` says why (`own_name`).
- **The moment in which that name is taken.** When avahi starts 7 to 10 s after such a
  program, just as the program takes the name, it can still call the computer `coffee-2`
  (in a quarter of the runs). Give the program a name of its own, or start it after the responder.
- **What the computer is called is looked at once, as `run` begins.** A program that
  already runs when the computer is given its name leaves the addresses to the system's
  responder too, but asks for the name with an address of ours whenever one changes,
  which can rename the computer. Run it again after such a change.
- **Avahi with a `host-name` of its own** in `avahi-daemon.conf` has a name that the
  program does not know to be the computer's. Give the program another one.

## Not supported
- A connection to a neighbor that has a link-local IPv6 address alone: it is found, and
  its address says its link (`service_address::link`), but an `io::ipv6_endpoint` has no
  place for the link.
- IPv6 on a machine without an operating system: it asks over IPv4. A message over 2,048
  bytes is not read there.
- Links that are tunnels or containers' bridges, unless `link_choice` names them.

## Verification
- `neighbors_test` (21 cases), on `network-testing`'s made-up network: the names contract;
  the computer's own name, when nobody answers for it and when somebody does, and when it
  is given later; a second run; two programs with one name of which one ends; two networks
  of which one goes, comes back, and does so in a moment; a computer that slept, with and
  without a question as it wakes; another address; a name taken on one link, and every
  name taken; two links that are one network; a port that another program keeps; a
  computer that finds itself; nobody's name; a name that is read when its network has
  gone; an answer from elsewhere; no network at first.
- `neighbors_memory_test` (1 case): a service's text for which there is no memory.
- `neighbors_services_test` (76 cases): on the made-up network, printers that come, move,
  say goodbye, lose their power, are two of one name, are on two links, and have IPv6
  alone, also over a radio that loses and doubles packets; what stands in the way of a
  look, sockets that throw or fail among it; what a browser knows, with messages made by
  hand: which services are one, memory that is refused, places that are taken, and 200
  random evenings from a fixed seed; a model of random networks on three links, with and
  without `most` and memory (`tests/neighbors_model.hpp`); 16,000 services, and other
  tasks' turns meanwhile; and the connection and the web page of a service that was found.
- `neighbors_services_fuzz`: messages of strangers, links that go, and memory that
  refuses.
- The names contract also runs on a machine without an operating system, in `net-config`'s
  `net_machine_test`, and so does a browser.
- On systems: `net-linux`'s `net_linux_printers_avahi`, where avahi is the printer, and
  `net-windows`' `net_windows_links_test`, on the computer's own link.
- Mutations: `tests/mutations.json`, and those of the shared parts in `net-config`'s. One is
  expected to survive: the made-up network ends a socket's wait too fast for it.
- **Not tested**: a real printer.

## Benchmarks
`neighbors_bench`: `now()` of a name on two links, which a page may ask for with each
visitor. What it sends is a few messages a minute. No numbers from a quiet machine yet.

What the list of `service_browser` takes in instructions, which need no quiet machine
(2026-12-27, clang 20, linux-clang, `tools/perf/insn.py` on `neighbors_bench`): a printer
among 32 that says again what it is, 10,693; one that comes, is told and says goodbye,
30,093.
