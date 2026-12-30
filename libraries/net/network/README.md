# network

Status: experimental (0.1.0). Decision 0261 (A).

Names: target `vtr::network`, include `<vtr/net/...>` (which `netstack` and `net-linux`
share), namespace `vtr::net`.

What a program with sockets takes as one object, whichever machine it runs on: the concept
`net::network`, the function that starts a program on one, and a connection to a name.
It is no network itself: `net-linux` has the one of a Linux system.

[The guide of net-linux](../../../hal/linux/net-linux/USAGE.md) shows it in use, also in a
test, on the network that [`network-testing`](../network-testing/README.md) makes up.

- One concept for connections, listeners, UDP sockets, names, entropy and time.
- `net::run`: runs a program on a network until all that it started has ended, gives what
  it returned, and throws what it threw.
- `net::connect`: looks a name up and connects, over IPv6 and IPv4 side by side.
- A contract suite for networks, and a resolver for tests whose names are made up.

API: `vtr/net/network.hpp` (`network`), `vtr/net/run.hpp` (`run`), `vtr/net/connect.hpp`
(`connect`, `connect_error`).

Example: `examples/network_first.cpp` (waits until a server takes connections).

Untrusted input: none (the resolver that it is given parses the answers of name servers)
Footprint gate: `network_footprint`

## Files

- `include/vtr/net/network.hpp`: the concept, with what each call gives and throws.
- `include/vtr/net/run.hpp`: `run`, `run_on` and `needs_network`.
- `include/vtr/net/connect.hpp`: `connect` and its errors.
- `include/vtr/net/free_port.hpp`: a listener at any port whose number UDP has free too,
  for who writes a system's network.
- `include/vtr/net/told_time.hpp`: the time of day of a machine without a clock, from what
  a time server told it once.
- `include/vtr/net/secret_file.hpp`: what a network's calls for a secret file give, which the
  systems' networks have beside the concept.
- `include/vtr/net/secret_file_error.hpp`: what those calls throw.
- `include/vtr/net/neighborhood.hpp`: the links that a computer has neighbors on, and sockets
  in their multicast group; `neighbors` uses it, and a network may be without it.
- `include/vtr/net/sleep_watch.hpp`: whether the computer has slept, from two of its
  clocks, for those who write a neighborhood.
- `include/vtr/net/every_core.hpp`: what a program on every core may be given (`one_each`,
  `at_most`), and what does not compile. The call itself is each system's.
- `include/vtr/net/core_parts.hpp`: `core()` and a counted stream, whatever the cores are
  made of; an image's cores have them too.
- `include/vtr/net/on_core.hpp`: the network of one core, with `core()` and listeners that
  all cores share.
- `include/vtr/net/run_cores.hpp`: the call itself, for who writes it for a system that has
  threads, as `net-linux` and `net-windows` do.
- `include/vtr/net/together.hpp`: an object that the cores have together at one port, for
  who writes a server on them.
- `include/vtr/net/detail/doors.hpp`: what the cores of one run share, and the thread that
  accepts for them.
- `include/vtr/net/detail/dealing.hpp`: how that thread deals connections out.
- `include/vtr/net/detail/passing.hpp`: the way of a datagram from the core whose socket it
  came to, to the one that it belongs to.
- `include/vtr/net/detail/one_core.hpp`: which types belong to one core, also inside of
  others.
- `include/vtr/net/testing/neighborhood_contract.hpp`: its contract suite, 5 cases.
- `include/vtr/net/testing/network_contract.hpp`: the contract suite, 11 cases.
- `include/vtr/net/testing/shared_port_contract.hpp`: the suite of a UDP port that all
  cores have, 4 cases.
- `include/vtr/net/testing/system_network_checks.hpp`: what an operating system's own
  network must pass, over its loopback interface.
- `include/vtr/net/testing/made_up_names.hpp`: a resolver over a table.

## Ownership, cancellation, allocation

`run` borrows the network, which outlives it, and may be called again with the same one.
`connect` reads its `host` until its task has ended, and holds a copy of the name in its
frame. With a token its task gives an empty `std::optional` when it was stopped, in the
lookup and in the connecting alike; the sockets it had open are closed. Neither allocates
but for coroutine frames, which come from the default pool.

### Errors

- `run` throws what `launch` and its task threw, when what they left has ended, for a
  second at most. A task that still runs then cannot be stopped by anybody: that is a
  panic, as in `exec::run`.
- A system's network that goes gives coroutines that nobody counts (`vtr::start_detached`)
  a second to end after their stream was closed. One that still waits then, for a time or
  on an open stream or socket, is a panic.
- `connect` throws `connection_failure` with `connect_error::no_such_name`, `local_name`
  (one under `.local`, which this network asks nobody for), `names_silent`,
  `names_failed` or `nobody_answers`, and `out_of_space` with `no_memory`. Nothing is left
  open.
- A network that knows its machine's own trouble says so by a member
  `std::optional<connect_error> trouble() const noexcept`: `not_running` (its `run` has
  ended, or not begun), `no_cable`, `no_address` or `no_name_server`. `connect` throws
  that where it explains the failure, and `trouble_of` gives it to whoever else gives up
  on a peer (`tls::connect`, `web::client`). Systems' networks have no such member, and
  pay nothing.
- A network whose system limits a program's connections may explain an accept that failed
  with `no_descriptors` or `no_buffer_space` by a member
  `std::string_view why_full(io::error why, std::span<char> room) noexcept`, for a line
  that `web::serve` tells. Systems' networks have it. Without it the server says nothing
  and pays nothing, as in an image, whose accept has no such failure.
- On every core of Linux and Windows, `bind_beside(listener)` gives a core its own UDP
  socket at the listener's address and port, for HTTP/3. The system divides the senders
  between the cores by a hash, and anew when one of these sockets comes or goes. It throws
  `state_conflict` (`address_in_use`) when another program has the port: on the first core
  that asks, and on each other one, as a `listen` that failed.
- On every core, `listen` throws as the system's, and `out_of_space` (`no_buffer_space`)
  without memory. A port that the first core could not open fails on each other core that
  asks for it, too, and is as if nobody had asked. A core that calls `listen` once more
  tries it anew, for all.

### A network that works too

A network may do something of its own beside the program, as asking for its address
(`net::machine` of `net-config`). It has `start()`, which `run` calls before the program,
`leave() noexcept`, called when the program and all that it spawned have ended, and
`has_left() const noexcept`, which `run` waits for. `run` returns 10 s after the program's
end at the latest, whatever timers there still are. When there are some, it says so in one
line through the network's `tell(line)`, if it has that.

Drivers whose timers never end have them on another loop, as `hyperv-board` does: `run`
could not tell them from a sleeping coroutine of the program's.

## Limits and frames

`connect` has no time limit of its own; each address gets the connector's 5 s
(`dns::connect_config`). `io::within` limits the whole.

## Known hazards

- **A service that never ends keeps `run` from returning.** Start it in
  `exec::with_scope`, which stops it with the rest.
- **A task that nobody waits for can outlive what it uses.** One that was let go with
  `vtr::start_detached` may still sleep when `run` returns. The network, its executor and
  all else that the task refers to must live as long as it does. Spawn what uses the
  network on `loop()`: `run` waits for that.

## Not supported

- Which address refused, and how: `nobody_answers` is all that `dns::connector` tells.

## Verification

- `network_test` (18 cases), on `net-linux`'s and `net-windows`' networks: what `run`
  gives and throws, that it waits for what was left but for a quiet timer, and its panic;
  a network that works too; coroutines that nobody counts when a network goes; which types
  need the network; `connect` to an address of either family, each error, the machine's
  own trouble in place of one, and a stop during the lookup; that an address needs no
  resolver; a sleep, told from two clocks.
- `network_run_refused_0` to `_2`: a program that returns a part of the network that `run`
  made does not compile.
- `network_dealing_test` (27 cases): how connections are dealt out to cores, also beside a
  plain model and between threads with two ports. `network_dealing_model_test` (9 cases):
  every schedule of a few steps loses nothing. `network_doors_test` (8 cases): where the
  thread that accepts sleeps, the port that its line names, and a port that cannot be
  opened, of TCP or UDP, which one core tells. `network_doors_memory_test` (2 cases):
  memory refused at each step of opening one, and a thread that accepts without asking for
  any.
- `network_passing_test` (8 cases) and `network_passing_model_test` (3 cases): datagrams
  between cores arrive once and whole, or are dropped and counted, and wake who sleeps.
- `network_free_port_test` (4 cases): which number a listener at any port gets.
- `network_first_runs`: the example, whose server starts late.
- The contract suite runs on both networks (`net_linux_test`, `net_windows_test`).
- Mutations: `tests/mutations.json`.

## Benchmarks

`network_bench`: a connection over the loopback interface, to an address and to a name.
