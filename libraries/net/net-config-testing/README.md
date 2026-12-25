# net-config-testing

Status: experimental (0.1.0). Hosted-only, as `simulation` is. Decision 0248.

Names: target `vtr::net-config-testing`, include `<vtr/net_config/testing/...>`, namespace
`vtr` (all is in `vtr::net::testing`).

A network that exists only in the program, for testing what a program on the native stack
does in good networks and bad ones. It is a component beside `net-config` because it needs
the simulator, which no image links. [USAGE.md](USAGE.md) shows it in use.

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
An `office` owns its network, its servers and its neighbors; the program's objects are
made after it and go before it. `run_to_the_end` runs the loop until the program's tasks
have ended, an hour of its time at most, and says whether they have. It allocates freely,
from the heap.

### Errors
What the simulator and `machine_name` throw goes through; nothing else is thrown.
`laptop_finds` panics for a name that is not under `.local`: its task has nobody to throw
to.

## Limits and frames
A neighbor's address counts up from 10.0.0.10: thirty at most, which nothing checks.

## Known hazards
- **A task that never waits stops the clock.** `run_for` and `run_to_the_end` do not come
  back while a task is always ready to run.
- **A refused neighbor stays on the cable without a name.** After `add_neighbor` has
  thrown, the next neighbor gets the same address. Begin again with a new office.

## Not supported
- More than one cable, and a router that sends anything on.
- Losing or delaying frames by a member of its own: `office.network.seg.config()` has the
  cable's faults.
- Unplugging and pulling the program's own cable: `office.card` can only fail for good.

## Verification
`net_config_testing_test`: two runs with one seed, a task that does not end, neighbors
that go and come back. The servers' manners are the causes in `net_config_test`, whose
cases each name one, and which fails when a server does something else.

## Benchmarks
`net_config_testing_bench`: an office made, an hour of its time with a router in it, and
gone: 57 µs. 2026-12-25, AMD Ryzen 9 5950X (32 hardware threads, not pinned) under WSL2,
clang 20 optimized (linux-clang), fastest of 5 runs under the measurement lock at a
1-minute load average of 0.95 to 1.12. No program of a test runs in it, whose own work
comes on top.
