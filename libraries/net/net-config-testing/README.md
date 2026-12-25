# net-config-testing

Status: experimental (0.1.0). Hosted-only, as `simulation` is. Decision 0248.

Names: target `vtr::net-config-testing`, include `<vtr/net_config/testing/...>`, namespace
`vtr` (all is in `vtr::net::testing`).

A network that exists only in the program, for testing what a program on the native stack
does in good networks and bad ones. It is a component beside `net-config` because it needs
the simulator, which no image links. The section "Testing your program" of
[net-config's guide](../net-config/USAGE.md) shows it in use.

- One cable with a machine that has no address yet, a laptop, a DHCP server, a DHCPv6
  server, an IPv6 router and a name server, whose manners a test changes at any time.
- Neighbors with names and services, which are switched off or lose their power.
- Time is a number, so an hour takes none, and the same seeds give the same run.

API: `vtr/net_config/testing/office.hpp` (`net::testing::office`).

Untrusted input: none
Footprint gate: `net-config-testing_footprint`

## Files
- `include/vtr/net_config/testing/office.hpp`: `office`, the network and its clock.
- `include/vtr/net_config/testing/servers.hpp`: its DHCP server and DHCPv6 server, and
  `manner`, what they do.
- `include/vtr/net_config/testing/neighbor.hpp`: `neighbor`, a machine with a name.

## Ownership, cancellation, allocation
An `office` owns its network, its servers and its neighbors; the program's objects are made
after it and go before it. `run_to_the_end` runs the loop until the program's tasks have
ended, an hour of its time at most, and says whether they have. It allocates freely, from
the heap.

### Errors
What the simulator and `machine_name` throw goes through; nothing else is thrown.

## Limits and frames
None of its own. A neighbor's address counts up from 10.0.0.10.

## Known hazards
None known: it holds no state outside the object, and nothing in it runs in a product.

## Not supported
- More than one cable, and a router that sends anything on.
- A cable that loses or delays frames: `office.network` is a `sim_network`, whose link has
  such faults.

## Verification
`net_config_testing_test`: two runs with one seed, a task that does not end, neighbors that
go and come back. The servers' manners are the causes in `net_config_test`, whose cases each
name one, and which fails when a server does something else.

## Benchmarks
`net_config_testing_bench`: an office made, an hour of its time with a router in it, and
gone. No numbers yet: they need a quiet machine.
