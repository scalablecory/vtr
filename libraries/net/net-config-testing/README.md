# net-config-testing

Status: experimental (0.1.0). Hosted-only, as `simulation` is. Decision 0248.

Names: target `vtr::net-config-testing`, include `<vtr/net_config/testing/...>`, namespace
`vtr` (all is in `vtr::net::testing`).

A network that exists only in the program, for testing what a program on the native stack
does in good networks and bad ones. It is a component beside `net-config` because it needs
the simulator, which no image links. A program that runs on a network somebody else set
up, over `net::run` or `web::client`, is tested with
[`network-testing`](../network-testing/README.md). [USAGE.md](USAGE.md) shows it in use.

- One cable with a machine that has no address yet, a laptop, a DHCP server, a DHCPv6
  server, an IPv6 router and a name server, whose manners a test changes at any time.
- More name servers, each with answers and a delay of its own.
- Neighbors with names and services, which are switched off or lose their power, and who
  ask the program's server by its name (`neighbor::ask`).
- The machine's own cable, unplugged and plugged in again.
- `office_board`: one more machine there, for a program that runs on `net::machine`: the
  program is tested as it is, `net::run` included, until `switch_off()`.
- `office_cores`: that machine with several processor cores, for a program on
  `net::run_on_every_core`. They take turns, in an order that the seed draws, so it does
  not show what two cores do in the same instant. `with_cores<Board>` does it for the
  simulated board of a hypervisor.
- Time is a number, so an hour takes none, and the same seeds give the same run.

API: `vtr/net_config/testing/office.hpp` (`net::testing::office`),
`vtr/net_config/testing/office_board.hpp` (`net::testing::office_board`),
`vtr/net_config/testing/office_cores.hpp` (`net::testing::office_cores`),
`vtr/net_config/testing/with_cores.hpp` (`net::testing::with_cores`),
`vtr/net_config/testing/core_contract.hpp` (`net::testing::core_contract`).

Untrusted input: none
Footprint gate: `net-config-testing_footprint`

## Files
- `include/vtr/net_config/testing/office.hpp`: `office`, the network and its clock.
- `include/vtr/net_config/testing/servers.hpp`: its DHCP server and DHCPv6 server, and
  `manner`, what they do.
- `include/vtr/net_config/testing/neighbor.hpp`: `neighbor`, a machine with a name.
- `include/vtr/net_config/testing/pluggable_card.hpp`: `pluggable_card`, the machine's
  network card, whose cable can be out.
- `include/vtr/net_config/testing/office_board.hpp`: `office_board`, a machine of the
  office for `net::machine`.
- `include/vtr/net_config/testing/office_cores.hpp`: `office_cores`, the same with several
  processor cores.
- `include/vtr/net_config/testing/with_cores.hpp` and `src/core_turns.cpp`: `with_cores`,
  which gives any simulated board several cores, and whose turn it is.
- `include/vtr/net_config/testing/core_contract.hpp`: `core_contract`, the contract of
  `net::network` on the network of each core.

## Ownership, cancellation, allocation
An `office` owns its network, its servers and its neighbors; the program's objects are
made after it and go before it. `finish(stop)` requests the stop of the program's tasks
and runs the loop until they have ended, an hour of its time at most; `run_to_the_end`
does the second half alone and says whether they have. It allocates freely, from the heap.

### Errors
What the simulator throws goes through. The office is as it was after each of these:

| Operation | Throws |
|---|---|
| `add_neighbor` | `invalid_argument` with the `mdns::text_error` of a name, type or text; `out_of_space` (`no_space`) for the 31st, or when 10.0.0.10 to 10.0.0.49 are all taken |
| `add_machine` | `state_conflict` (`address_in_use`) for a number that is taken or that the office keeps; `invalid_argument` for 0 and 255 |
| `add_name_server` | `state_conflict` (`address_in_use`) for an address where somebody is; `invalid_argument` for one outside the office's networks; `out_of_space` (`no_space`) when no number is left for its machine |
| `laptop_finds`, `neighbor::ask` | `invalid_argument` for what is no name under `.local`. A server that is not there, breaks off or takes too long is an empty answer of `ask` |

Mistakes of the program under test are panics with a text that says which: a task that
goes round without waiting while time should go by (a million turns of the loop in which
the clock does not move), one that still runs an hour after `finish`, and a program on an
`office_board` that has not ended after a day of the office.

## Limits and frames
`office::max_neighbors`, thirty, with the addresses 10.0.0.10 to 10.0.0.49.

## Known hazards
- **A task that never suspends hangs the test.** One that computes for ever, or that
  awaits only what is ready at once, never gives the loop a turn in which the office could
  notice it. Give the test a time limit of its own.
- **Nobody tells the machine of its cable.** The network stack has no notion of a link
  that is down, so after `unplug` a program on `office::machine` learns of it from what no
  longer answers, or asks `office::card.link_up()`. `net::machine` on an `office_board`
  watches its card.

## Not supported
- More than one cable, and a router that sends anything on.
- Losing or delaying frames by a member of its own: `office.network.seg.config()` has the
  cable's faults.

## Verification
`net_config_testing_test` (19 cases): two runs with one seed, tasks that do not end or do
not wait, a name server that says something else and later, or is refused, neighbors that
go and come back or are refused, what one hears from a server that answers, breaks off,
says nothing or is not there, numbers that are taken, the machine without its cable, each
way, and a program on an `office_board` that never ends and one that is switched off. What
works on that board is `net_machine_test` in `net-config`, and on `office_cores`
`net_every_core_test` there. The servers' manners are the
causes in `net_config_test`, whose cases each name one, and which fails when a server does
something else. Mutations: `tests/mutations.json`.

## Benchmarks
`net_config_testing_bench`: an office made, an hour of its time with a router in it, and
gone: 57 µs. 2026-12-25, AMD Ryzen 9 5950X (32 hardware threads, not pinned) under WSL2,
clang 20 optimized (linux-clang), fastest of 5 runs under the measurement lock at a
1-minute load average of 0.99 to 1.00. No program of a test runs in it, whose own work
comes on top.
