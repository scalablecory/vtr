# neighbors

Status: experimental (0.1.0). Decision 0261.

Names: target `vtr::neighbors`, include `<vtr/neighbors/...>`, namespace `vtr::net`.

A program on a computer at home is found as `coffee.local`, and finds the printer beside it,
without a server for names. It works over each `network` that can say on which links the
computer is, with multicast DNS (`mdns`) on every one of them. It is not a resolver for the
wide world's names; that is `net.resolver()`.

- One name on all links, cable and wireless, whichever come and go meanwhile; `coffee-2` on
  all of them when somebody on one has `coffee`.
- The program's services with it, for whoever looks for a web page or a printer.
- Beside the system's own responder, or another program's, on the same port.
- The reason when there is no name, and another try without the program's doing.
- `find`: a neighbor's address, from whoever answers first on any link.

API: `vtr/neighbors/machine_name.hpp` (`machine_name`, `name_options`, `network_name_state`),
`vtr/neighbors/name_state.hpp` (`name_state`), `vtr/neighbors/run_waits.hpp`.

```cpp
constexpr mdns::service page{.instance = "Coffee machine", .type = "_http._tcp", .port = 80};

net::machine_name name(net, {.hostname = "coffee"}, page);
scope.start(name.run(scope.token()));
const auto called = co_await name.wait_for_name();          // "coffee", or "coffee-2"
const auto grinder = co_await name.find("grinder.local");   // its address
```

On a machine without an operating system the same lines work with `net-config`'s
`name_on_machine.hpp`, on a `net::machine`.

Example: `examples/coffee_at_home.cpp` (a name, and a neighbor's address, in three
networks).

Standards: RFC 6762, RFC 6763, by `mdns`.

Untrusted input: none (`mdns` and `dns` parse; this reads their results).
Footprint gate: `neighbors_footprint`

## Files
- `include/vtr/neighbors/machine_name.hpp`: `machine_name` over a network with links, its
  options and its state.
- `include/vtr/neighbors/name_state.hpp`: the class template's name, the state that every
  one tells, which names are allowed, and what stands in a name's way.
- `include/vtr/neighbors/run_waits.hpp`: the waits beside an object's `run`.
- `include/vtr/neighbors/testing/names_contract.hpp`: what every `machine_name` does, as a
  suite: 8 cases, for a system's network and for a bare stack.
- `include/vtr/neighbors/detail/finder.hpp`: the search behind `find`.

## Ownership, cancellation, allocation
The network must outlive a `machine_name`, and so must the texts of its services; the
services themselves and the host name are copied. While `run` runs, each link has a socket,
a buffer pool that takes its memory by the page, and a responder, all in one coroutine frame,
which goes when the link does. `run` ends when its `stop` is requested, after a goodbye on
every link that is still there. `find` has a socket for each link and needs no `run`.

### Errors
The constructor throws `invalid_argument` with an `mdns::text_error` for a name, type or text
that is not allowed, and `io_failure` when the network has no random numbers; nothing is made
then. `run` throws nothing of what goes wrong with the network: `now()` tells it
(`mdns::trouble`), and it is tried again after ten seconds. `find` throws `invalid_argument`
for what is no name under `.local`, `io_failure` when the system shows the program no links,
and `out_of_space` without memory for the wait. That nobody answers, or that a name is taken,
are values: they are the others' doing.

## Limits and frames
Sixteen links, and eight services. A wait without a limit of its own ends after ten seconds,
and `find` after three. Three programs of one computer may have the same name, which makes
them one for the others.

## Known hazards
- **Two programs with one name are one computer.** Both answer for `coffee.local`, and
  nobody can tell them apart by it. Give each a name of its own when they are two things.
- **What the system gives names is the system's.** A program that takes the computer's own
  name offers its services under it, and leaves the addresses to the system's responder.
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
- Neighbors that have IPv6 alone: `find` asks for IPv4 addresses.
- Links that are tunnels or containers' bridges, unless `name_options::links` names them.
- A search for services, but on a bare stack (`net-config`'s `service_browser`).

## Verification
- `neighbors_test` (20 cases), on `network-testing`'s made-up network: the names contract;
  the computer's own name, when nobody answers for it and when somebody does, and when it
  is given later; a second run; two programs with one name of which one ends; two networks
  of which one goes, comes back, and does so in a moment; a computer that slept, with and
  without a question as it wakes; another address; a name taken on one link, and every
  name taken; two links that are one network; a port that another program keeps; a
  computer that finds itself; nobody's name; an answer from elsewhere; no network at
  first.
- The names contract also runs on a machine without an operating system, in `net-config`'s
  `net_machine_test`.
- Mutations: `tests/mutations.json`, and those of the shared parts in `net-config`'s. One is
  expected to survive: the made-up network ends a socket's wait too fast for it.

## Benchmarks
`neighbors_bench`: `now()` of a name on two links, which a page may ask for with each
visitor. What it sends is a few messages a minute. No numbers from a quiet machine yet.
