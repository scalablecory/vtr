# net-config

Status: experimental (0.1.0). Decision 0244.

Names: target `vtr::net-config`, include `<vtr/net_config/...>`, namespace `vtr::net`.

What a machine on the native stack needs to be reached, one object for each thing. The
protocols are in `dhcp`, `dhcp6` and `linklocal`; this component puts them on
`vtr::net::stack`: the port, the buffers, the hooks, the waits, and the reason when there
is no address. Not for a program that uses the system's sockets, where the system has the
addresses. [USAGE.md](USAGE.md) shows it in use.

- `leased_address`: an IPv4 address from a DHCP server.
- `any_address`: the same, and an address of the machine's own (169.254.x.y, RFC 3927)
  while no server gives any.
- `any_address6`: an IPv6 address from a DHCPv6 server, or the one that the stack makes from
  a router's prefix, and the name servers of both (RFC 8106).
- Each has `run`, `now`, `wait_for_address`, `wait_for_change` and `cable_in`, and one
  enumeration, `address_trouble`, of why there is no address.
- A network with servers of good or bad manners, in the program, for tests.

API: `vtr/net_config/leased_address.hpp`, `vtr/net_config/any_address.hpp`,
`vtr/net_config/any_address6.hpp`, `vtr/net_config/address_state.hpp`,
`vtr/net_config/reports.hpp`, and for tests `vtr/net_config/testing/office.hpp`.

Untrusted input: none (`dhcp`, `dhcp6` and the stack parse; this reads their results).
Footprint gate: `net_config_footprint` (a program with one object links none of the others).
Compliance matrices (`research/protocols/compliance/`): `rfc3442.md`, `rfc5227.md`,
`rfc8415.md`; the routers' name servers of RFC 8106 are row 47 of `rfc4861.md`.

## Files
- `include/vtr/net_config/address_state.hpp`: `address_state`, `address_state6`,
  `address_trouble` with `describe`, `name_server_list`.
- `include/vtr/net_config/leased_address.hpp`: `leased_address` and its config.
- `include/vtr/net_config/any_address.hpp`: `any_address` and its config.
- `include/vtr/net_config/any_address6.hpp`: `any_address6` and its config.
- `include/vtr/net_config/reports.hpp`: `address_loss_report` and `router_flags_report`, the
  stack's hooks as objects, also for a program that runs a client itself.
- `include/vtr/net_config/detail/address_waits.hpp`: the waits that the three share.
- `include/vtr/net_config/detail/question_log.hpp`: from a client's counters to a trouble.
- `include/vtr/net_config/detail/dhcp_part.hpp`: the DHCP client with its port and buffers.
- `include/vtr/net_config/detail/router_servers.hpp`: the routers' name servers, each for its
  time.
- `include/vtr/net_config/testing/office.hpp`: `office`, a network in the program.
- `include/vtr/net_config/testing/servers.hpp`: its DHCP server and DHCPv6 server.

## Ownership, cancellation, allocation
An address object owns its socket, its buffers and the client. The stack, the loop and the
network card must outlive it, and its `run` must have ended before it goes. It is not moved
or copied; the host name is copied. Its destructor takes back the stack's hooks.

`run(stop)` works until `stop` is requested, and may be called again after it has ended.
Any number of tasks may wait. A wait ends with the address or the new state, with
`timed_out` at its limit, and with `canceled` when its token is, or when a `run` ends, also
by an exception. A wait begun before the first `run` lasts until that one has ended.

Buffers come from the pages of `Pages`, a template parameter, `alloc::pages` unless named:
one of 2048 bytes for each message, and none between two. Coroutine frames come from the
default pool. Nothing else is allocated.

### Errors
- The constructors throw `state_conflict` (`address_in_use`) when the client's port is taken
  on this stack, by another address object for one, or, for `any_address6`, when somebody has
  the stack's `set_ipv6_events`; `out_of_space` when the stack has no place for a socket;
  `invalid_argument` for a host name that is not allowed, a negative time, and a stack
  without IPv6 (`unsupported`). Nothing of a refused object stays on the stack.
- `run` throws `out_of_space` when there is no memory for a coroutine frame, and nothing for
  what the network does. The address is given up first, and every wait ends with `canceled`.
  `run` may be called again.
- The waits throw `out_of_space` for their own frame, and leave all as it was.
- A silent server, a refusal, a page that the allocator does not give and a send that fails
  are values, `address_trouble`: the client meets them again and again and goes on.

## Limits and frames
- 3 name servers (`name_server_list::most`): the DHCPv6 server's first, then the routers'. Of
  a DHCP server's list only the first, because `dhcp::lease_info` has one.
- A host name has 63 characters at most.
- Sizes, x86-64: `leased_address` 1072 bytes, `any_address` 1352, `any_address6` 1440
  (`examples/net_config_cost.cpp` holds them).

Frames on x86-64, in bytes, by `tools/frames/frames.py`, GCC 14 (debug) and then Clang 20
(optimized, which puts callees into their caller): `wait_for_address` 200 and 160,
`wait_for_change` 392 and 352, both until they return, and one of `io::within` with a limit;
`run` of `leased_address` 104 and 440, of `any_address` 176 and 1432, of `any_address6` 112
and 232, beside those of the clients, which their READMEs give.

## Known hazards
- **An address is no proof of a cable.** Nothing here sees the network card's link. In
  another network the old address may stay until its lease ends, as that network's server
  can be silent about it: call `cable_in()` when the link comes back.
- **Whoever answers is believed**, as DHCP and router advertisements have no proof.
- **Two reports alone on one stack.** The second `address_loss_report` or
  `router_flags_report` takes the first one's place, and whichever goes first clears it: the
  stack does not say whether a hook is set. The address objects cannot meet this, as their
  port is refused first.
- **`any_address` attaches the card anew**, with the rewrite that sends ARP from a link-local
  address to all. A program that attached the card with a rewrite of its own loses that one,
  and the card stays so after the object has gone.
- **The trouble is that of the last question.** A client waits up to 65 seconds between two,
  so what changed in the network shows no earlier.

## Not supported
- A fixed address: `stack::configure` is one line.
- Keeping a DHCP lease over a restart: `dhcp::client` with a store does.
- More than one network card.
- Name servers of a router for IPv4-only machines, and search lists.

## Verification
`net_config_test`: the waits (several waiters, limits, a run that ends or throws), each
trouble with a server that causes it and its order after another, a lease that ends, an
address that a neighbor has or takes, another network, a second object on a stack, no
memory for a buffer, the change between a server's address and the machine's own in both
directions, ARP sent to all, IPv6 with a server, a prefix, both and neither, and the routers'
name servers with their times. All on the native stack in the simulator, under fixed seeds.
`coffee_machine_runs`, `router_comes_later_runs`, `sensor_on_ipv6_runs` and
`net_config_cost_runs`: the guide's programs. `freestanding_link_probe` compiles and links
every member on the no-OS presets. Mutations: `tests/mutations.json`. Not run against a real
server: the clients' READMEs name their peers.

## Benchmarks
`net_config_bench`: `now()` of an address object that has its address, IPv4 and IPv6. Each
waiter takes one whenever something may have changed, a few times an hour: nothing here is
in a packet's path. No numbers yet: they need a quiet machine.
