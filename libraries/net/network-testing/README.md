# network-testing

Status: experimental (0.1.0). Hosted-only, as `simulation` is. Decision 0261.

Names: target `vtr::network-testing`, include `<vtr/net/testing/...>`,
`<vtr/web/testing/...>`, `<vtr/ntp/testing/...>` and `<vtr/dns/testing/...>`, namespace
`vtr` (all is in `vtr::net::testing`, `vtr::web::testing`, `vtr::ntp::testing` and
`vtr::dns::testing`).

A network that a test makes up, for a program that is written over
[`network`](../network/README.md) or [`web-client`](../web-client/README.md) and runs on a
system's network otherwise. What such a program calls works there: connections, listeners,
UDP on its own machine, names, https, random numbers, the time of day. For a program that
sets up a network itself, on the native stack (DHCP, routers, mDNS), the test network is
[`net-config-testing`](../net-config-testing/README.md)'s office. The guides of
[`net-linux`](../../../hal/linux/net-linux/USAGE.md#testing-your-program) and
[`web-client`](../web-client/USAGE.md#testing-your-program) show it in use.

- Machines with a name, that refuse, are silent, or have servers.
- A server that plays a list of steps: right or wrong bytes, waits, a byte a second, a
  close, a reset, a cable pulled out in the middle.
- A server that speaks UDP: a function called with each datagram, which answers late,
  twice or not at all.
- A web server that answers by path, over http and https, and has bad days.
- A time server that is right, or wrong, slow, silent or broken.
- A private name server, for a program over [`dns::over_tls`](../dns-over-tls/README.md).
- Its own authority for certificates, trusted by this network alone, and a date. For a
  program that is a server itself, the two files that such an authority gives it
  (`certificate_for`).
- Time is a number, so an hour takes none, and the same seed gives the same run.
- A program that waits for what never comes is told for what.
- The test presses Ctrl-C, and reads what the program told its user.
- A cable and a wireless link that come and go, lose and double, with neighbors that have
  names under `.local` and offer services, for a program over
  [`neighbors`](../neighbors/README.md).
- A machine with several cores, for a program that runs on all of them: a core can stand
  still or come late, and an accept can fail.

API: `vtr/net/testing/made_up_network.hpp` (`made_up_network`),
`vtr/net/testing/server.hpp` (`server`, `step`), `vtr/net/testing/datagram_server.hpp`
(`datagram_server`), `vtr/net/testing/expect_failure.hpp` (`expect_failure`),
`vtr/web/testing/server.hpp` (`web::testing::server`), `vtr/ntp/testing/time_server.hpp`
(`ntp::testing::time_server`), `vtr/dns/testing/private_server.hpp`
(`dns::testing::private_server`),
`vtr/net/testing/made_up_neighbor.hpp` (`made_up_neighbor`),
`vtr/net/testing/made_up_cores.hpp` (`made_up_cores`).

Example: `examples/many_seeds.cpp` (finds a bug that shows with some seeds only).

Untrusted input: none
Footprint gate: `network-testing_footprint`

## Files
- `include/vtr/net/testing/made_up_network.hpp`: `made_up_network` and its config.
- `include/vtr/net/testing/made_up_ports.hpp`: its streams, listeners, sockets, names.
- `include/vtr/net/testing/made_up_chance.hpp`: its random numbers.
- `include/vtr/net/testing/made_up_links.hpp`: its links, and the sockets of their group.
- `include/vtr/net/testing/made_up_neighbor.hpp`: another machine there, with a name.
- `include/vtr/net/testing/made_up_cores.hpp`: a program on every core of the machine.
- `include/vtr/net/testing/made_up_shared_socket.hpp`, `src/made_up_shared_socket.cpp`: a
  UDP port that all its cores have.
- `include/vtr/net/testing/server.hpp`: `server` and the `step`s that it plays.
- `include/vtr/net/testing/expect_failure.hpp`: runs a program that has to fail.
- `include/vtr/net/testing/test_authority.hpp`: signs certificates.
- `include/vtr/web/testing/server.hpp`: the web server.
- `include/vtr/ntp/testing/time_server.hpp`: the time server, and how it behaves.
- `include/vtr/net/testing/detail/network_state.hpp`: what the network consists of.
- `include/vtr/net/testing/detail/links_state.hpp`: who is on a link, and who hears what.
- `include/vtr/net/testing/detail/player.hpp`: how a server plays its steps.
- `src/made_up_links.cpp`, `src/made_up_neighbor.cpp`: the links and the machines on them.
- `src/made_up_network.cpp`: connecting, time, and the text for a program that is stuck.
- `src/made_up_ports.cpp`: addresses, accepting, UDP and names.
- `include/vtr/net/testing/datagram_server.hpp`, `src/datagram_server.cpp`: a server that
  speaks UDP, and the way there and back.
- `src/server.cpp`, `src/web_server.cpp`: the two servers of connections.
- `src/test_authority.cpp`: the certificates.
- `include/vtr/dns/testing/private_server.hpp`, `src/private_server.cpp`: a name server
  that speaks DNS over TLS.

## Ownership, cancellation, allocation
The network outlives its servers and all that the program made from it. A server is made and
ended while no program runs; its end takes none of the network's time. It allocates freely,
from the heap.

### Errors
| Operation | Throws |
|---|---|
| `made_up_network(config)` | `invalid_argument` for a `one_way` of zero or less |
| `connect` | `connection_failure`: `connection_refused` where nobody listens; `timed_out` after two minutes for a machine that is silent, does not exist, or lies behind a cable that is out |
| `listen`, `bind` | `state_conflict` (`address_in_use`); `invalid_argument` (`address_unavailable`) for another machine's address |
| `add_host`, a server's constructor | `invalid_argument` for what is no name or origin; `state_conflict` (`address_in_use`) for a port that a server has |
| `silence`, `address_of` | `state_conflict` (`not_found`) for a name that no machine has |
| `expect_failure` | `unexpected_end`, a `std::exception` of its own: the result of a test, and no failure |

Two mistakes of the program under test are panics with a text that says which: it waits, and
nothing can happen any more that would wake it; or it goes round without waiting (a million
turns in which the time does not move). They are no exceptions because the program's tasks
cannot be destroyed in general while they wait: nobody knows those that it spawned, and a
scope, a lock or an event with somebody waiting in it panics when it goes.

## Limits and frames
128 connections wait for an accept, and a write waits once 64 KiB have not been read.

## Known hazards
- **A program that is stuck ends the whole test program.** The tests after it do not run.
  Give the program's calls a time limit, or run such a test in a process of its own.

## Not supported
- A datagram server that speaks first, or hears of a datagram that it sent and nobody
  took.
- HTTP/2, and a client certificate, in the web server.
- A path that loses, reorders or delays: its streams are the simulator's, without TCP.
- Two cores at one object at the same moment: the made-up ones take turns on one thread.

## Verification
- `network_testing_test` (23 cases): the contract suite that the systems' networks pass
  (`network`'s `network_contract.hpp`), at `::1` and `127.0.0.1` and with no case left
  out; machines, names, the cable, the date, the seed, Ctrl-C, files with a secret, the
  files of a server's certificate,
  the processor's instructions, datagram servers, and the texts of `expect_failure`.
- `network_testing_server_test` (15 cases): each step of a server, and what ends a program
  that is stuck, or does not end one that waits for a time.
- `network_testing_links_test` (14 cases): the contract suite of a neighborhood
  (`network`'s `neighborhood_contract.hpp`), who hears what, a machine that slept, two
  machines with one name, what a neighbor offers, its text, its addresses, its plug, its
  end, and a link that loses and doubles. `neighbors`' tests are over these links too.
- `network_testing_cores_test` (21 cases): who gets a connection on 1 to 16 made-up cores,
  and what becomes of it when a core stands still, comes late, leaves, throws or is told
  to stop; limits, ports, failed accepts, a core's mailbox.
  `network_testing_cores_ends_test` (10 cases): what ends when, and who takes over.
  `network_testing_cores_together_test` (12 cases): what a server on all of them needs
  beside connections, and `network`'s contract suite of a UDP port that all have, where
  who sent a datagram to nobody hears of it.
  `network_testing_cores_refused_0` to `_18`: what a program on every core may not be
  given does not compile.
- `web-client`'s `web_client_made_up_test`: the web server, with the client that it is
  for; its examples `trains_test` and `web_client_app_test`, and `net-linux`'s
  `net_app_test` and `thermometer_test`, use both servers.
- `ntp-keeper`'s `ntp_keeper_test`: the time server, with the client that it is for.
- `dns-over-tls`' `dns_over_tls_test`: the private name server, with the network that it is
  for.
- `many_seeds_runs`: the example.
- Mutations: `tests/mutations.json`.

## Benchmarks
`network_testing_bench`: a network with one connection, one with a handshake over TLS, and
a minute's wait. No numbers from a quiet machine yet.
