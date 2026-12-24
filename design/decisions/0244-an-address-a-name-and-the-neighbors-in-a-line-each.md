# 0244: An address, a name and the neighbors in a line each

- Status: proposed
- Date: 2026-12-24
- Phase: 12m (batch 5)
- Governs: `libraries/net/dhcp/`, `libraries/net/dhcp6/`, `libraries/net/dns/`,
  `libraries/net/linklocal/`, `libraries/net/mdns/`

## Context

`dhcp`, `dhcp6`, `linklocal`, `mdns` and `dns` are protocol machines. A program that wants
an address, a name or a neighbor binds a port, joins a group, sets a hook on the stack,
derives a host class, compares counters and polls. Each guide of 12l wrote its share of
that, and `platforms/web-host` has parts of it again. Two of the mistakes that wait there
are bad ones: a hook that stays set after its client is gone, and an IPv6 address that is
used before anybody has checked that it is free.

The wishes are Claude's, from writing the guides, and the PC lead chose among them. The
owner has not asked for them. The target programs are written out in full, before the
library: `dhcp_target.cpp`, `dhcp6_target.cpp`, `linklocal_target.cpp`, `mdns_target.cpp`
and `dns_target.cpp`, in the components' `examples/`.

Bounds: `dhcp`'s source is the Linux lead's, and so are `netstack`, `platforms/web-host`
and the log's lines in `dns` and `mdns`. `hello_web` uses the clients and the responder as
they are, and grows by nothing.

## Alternatives

- **The calls inside each client** (`dhcp::client::wait_for_address`). Every image pays
  for the waiters, or each client gets one more template parameter. The clients know no
  stack and no executor, so the port, the group and the hooks stay the program's work.
- **In `netstack`, beside its host adapters.** It would then know DHCP, mDNS and the
  executor, and it is not ours to change.
- **In each protocol's library.** `linklocal` would need `dhcp`, all four `netstack`, and
  each would have its own idea of waiting. As they are, they can be used without the
  stack.
- **A callback for each change.** A program that waits is a line, and one that is called
  back is a class. The hooks of the clients stay for who wants them.
- **A queue of events in the browser.** It needs a size, and what to do when it is full.
  Item 7 needs none.
- **One object for address and name.** Shorter by two lines. A machine with a fixed
  address has a name too, and a sensor has an address and no name.

## Decision

### `net-config`, a new component

- **1. libraries/net/net-config** (`<vtr/net_config/...>`, namespace `vtr::net`) puts the
  protocols on the native stack, one header for each object. It needs `netstack`,
  `executor`, `sync`, `pools`, `random` and the protocols, and only headers that a program
  includes cost it anything. On Linux and Windows the system has the addresses, so there
  only `dns` (item 9) is of use, and `mdns` with sockets of the program's own, as today.

| | what it is | made of |
|---|---|---|
| `leased_address` | an IPv4 address from a server | `dhcp::client` |
| `any_address` | the same, or one's own while no server gives any | and `linklocal::agent` |
| `any_address6` | an IPv6 address from a server, or one's own by a router's prefix | `dhcp6::client`, and the stack's own |
| `machine_name` | a name under `.local`, and services | `mdns::responder` |
| `service_browser` | who offers a service, as it changes | `mdns::browse_table` (item 7) |

- **2. One shape.** `X x(machine, loop, {.seed = secret, ...})`, then `x.run(stop)` beside
  the program's own work in a `when_all`. The object owns its socket and buffers, joins
  and leaves its group, copies the host name, and takes its hooks back when it goes. It is
  not moved. The seed has no default. `any_address` takes one, and makes two of it. It
  takes the network card too, so that the rule for ARP from a link-local address (RFC 3927
  2.5) cannot be forgotten.
- **3. The three addresses answer alike:**
  - `wait_for_address(limit, stop)` gives the address, or `timed_out`, or `canceled`. The
    address may be used: for IPv6 it has been checked;
  - `wait_for_change(known, stop)` gives the address once it is another than `known`,
    0.0.0.0 when it is gone. A change between two calls is not lost, and any number of
    tasks may wait;
  - `address()`, `last_trouble()`, and `cable_in()` for a machine that may have been
    carried elsewhere. `any_address` has `from_server()`.
- **4. Why there is no address** is one enumeration for all three, `net::address_trouble`,
  with `describe`, in the form that 12m's shared item fixes. `last_trouble()` gives the
  last thing that stood in the way, and `none` while there is an address from a server. It
  is read from what the clients count, so it costs them nothing. For IPv6 the client does
  not count its questions, and an optional member of its host, `asked()`, tells of each. A
  host without it compiles to today's code, as `broadcast_replies` does (decision 0112).
- **5. The hooks** also exist alone: `net::address_loss_report lost(machine, client)` and
  `net::router_flags_report flags(machine, client)`, whose destructors clear them. The
  stack has one place for each hook, so a second address object on a stack is refused when
  it binds its port: `state_conflict` (`address_in_use`). Of two reports used alone, the
  second takes the first one's place, and nothing tells: `netstack` cannot say today
  whether a hook is set.

### Names and neighbors

- **6. `machine_name`** takes the services as further arguments and copies them, but not
  their texts. `name()` is what others see, "coffee-2" after a conflict, and null while
  there is none; `wait_for_name` and `wait_for_change` are as in item 3. A text that is
  not allowed throws `invalid_argument` with one of six codes of `mdns::text_error`, which
  says whether it is the host name, a service's name, its type or its size.
  `last_trouble()` is an `mdns::trouble` of its own.
  `names.find("grinder.local", limit, stop)` asks from a port of its own (RFC 6762 5.1)
  and takes the first answer.
- **7. `service_browser<Most = 32>`** is made of `names`, whose socket it shares, because
  port 5353 can be bound once; or of a machine and a loop, where nobody has a name. The
  responder hands each response on to an observer that has `heard(message, from)`, and one
  without it compiles to today's code. What it knows is in `mdns::browse_table<Most>`, a
  plain machine without sockets and with time as an argument, in `mdns`:
  - `next(stop)` gives what came, moved or went, with a copy of the name, host, address
    and port. Each place remembers what the program was told, so nothing is queued: a
    service that came and went in between is not told of, and one that moved twice is told
    once. One task calls it. `all()` is for who draws a list anew;
  - a service is told of when it is whole: name, host, port and address;
  - names are what strangers send. What could steer a display is a question mark in `name`
    and `host`, and the raw bytes are in `label()`.
- **8. The network's rules for one who keeps asking** (RFC 6762) hold from the first
  commit: the first question after 20 to 120 ms, the second a second or more later, then
  twice the pause up to an hour, with the known answers in it (5.2, 7.1); a record asked
  for again at 80, 85, 90 and 95 percent of its life, moved by up to 2; a goodbye believed
  after one second (10.1), and the cache-flush bit (10.2); a question that another machine
  has just asked is not asked again (7.3). A printer whose plug is pulled goes when its
  address runs out, in two minutes with the usual 120 s.

### Names of the wide world

- **9. `dns`**: `resolve(name, dns::family::ipv4, stop)` takes a `std::string_view`,
  copied at the call, and with a duration in place of the token, or before it, a limit.
  `describe` for `status` and `connect_status`. `connect_status::no_resources` is no
  longer folded into `resolver_failure`. The calls that exist stay, for `ntp`, `web` and
  `web-host`.
- **10. `dns::system_resolver`** is in a new component, `dns-linux`, and takes the ring,
  the loop and the source of chance. It reads `/etc/resolv.conf` and `/etc/hosts` when it
  is made and at `reload()`, and owns the sockets, for TCP too, and the buffers. It
  answers `localhost` itself (RFC 6761 6.3) and refuses `.local` with `status::local_name`
  instead of telling a server (RFC 6762 22.1). `dns::find_in_hosts(text, name, family)` is
  in `dns`, and fuzzed from its first commit.
- **11. A silent server is asked last** for five minutes, and then has its place again.
  The order is the program's otherwise, because a company's first server knows names that
  the second does not. It is an option of the resolver's type, `system_resolver` has it,
  and one without it has none of its fields.

### One form for a limit

`io::within(time, limit, call)` of decision 0243 is the only code for it. The calls here
that take a duration are one line around it, and answer `timed_out` when the limit came
and `canceled` when the program did. `dns::result` has the outcome in its `code`, which
`within` has to find: it asks for a function `outcome_of(result)`, or takes the error of
an `expected`. This is an addition to 0243, for its author to agree to. Whoever builds
first builds `within`.

### Values and exceptions (decision 0096)

| | value | thrown |
|---|---|---|
| making any of the objects | | `state_conflict` (the port is taken), `out_of_space` (no place for a socket or a group), `invalid_argument` (a text, a negative time) |
| `run` | | what the client's `run` throws today; the address is gone first |
| `wait_...`, `next` | the address, the news, `timed_out`, `canceled` | `out_of_space` for its frame |
| `find` | the address, `timed_out`, `canceled` | the same, and `invalid_argument` for what is no name under `.local` |
| `resolve` | `result`, with its `code` | `out_of_space` for its frame |
| making a `system_resolver`, `reload` | | `io_failure`: a file that is there and cannot be read, or no random numbers |
| a peer's message, a full table, no free buffer | counted, and a trouble | |

A `run` that ends by an exception ends every wait with `canceled`. The clients and the
resolver convert whole with 13j's E9. The new calls do not change then, because the
`legacy` sockets are inside the objects.

### What a wait costs

| | allocates | frame of its own | how it ends |
|---|---|---|---|
| `wait_for_address`, `wait_for_change`, `next` | nothing else | one, until it returns, from the loop's frame pool | the event, the limit or the token |
| `find` | a buffer for each question, from the object | one | the first answer, the limit or the token |
| `resolve` | a buffer for each question | as today, and the name's 256 bytes | an answer, the servers' time, the limit or the token |
| `leased_address::run` | a buffer for each message | the client's own, 2.3 KB at most together (GCC, measured in `dhcp_cost`) | the token, and up to 7 s for the server |
| `any_address6::run` | the same | the client's own, 2.9 KB at most together (Clang, `dhcp6_cost`) | the token, and up to 20 s for the server |
| `service_browser::run` | a buffer for each question | one, and a second one if it has its own socket | the token |

Clang puts the frame of a call that is awaited at once into the caller's. No frame holds a
message or a table. `any_address6` looks at the stack four times a second while a task
waits for the first address, and once a second while one waits for a change, because
`netstack` has no hook for an address that it made itself. Without a waiting task it does
not look.

### Memory, and what a stranger can do

| | memory | a stranger |
|---|---|---|
| the addresses | the client, its socket and a pool that grows by pages | as today: whoever answers first as a DHCP server is believed |
| `machine_name` | the same; four bytes and a copy of each service more than the responder | can take the name; it then becomes "coffee-2" |
| `service_browser<32>` | 32 places in the object, about 450 bytes each by estimate, so 14 KB; `<8>` for a small chip | below |
| `system_resolver` | the resolver, two texts of at most 1 MB each | who writes `/etc/hosts` is the administrator |

A flood of invented services fills the places and no more. Who goes when they are full:
the place that has been without an address the longest. A whole service is never pushed
out, and one address on the network can hold half of the places. What finds no place is
counted in `left_out()`. So a stranger with one address cannot hide the printer that is
known, and can keep a new one out only with a second address. One who forges many
addresses can, as on every network with mDNS. Questions about half-known services go out
at six a second at most, so nobody can make the machine loud. A lie about a port or an
address is believed, as mDNS has no proof. Only messages from port 5353 of this network
are read (RFC 6762 6, 11).

### Refusals side by side

| | says |
|---|---|
| no DHCP server | `timed_out`; "no server answers" |
| a server that takes its offer back | "a server refuses the address that it offered" |
| the address is another machine's | "another machine uses the address that we were given" |
| no IPv6 router | "no router tells of an address" |
| the pool is empty | "this machine has no buffer free" |
| two `leased_address` on one stack | `state_conflict` when the second is made |
| a host name with a space | `invalid_argument`: "a host name has letters, digits and hyphens, 50 at most" |
| a dead name server | the answer of the next one, 2 s later the first time |
| `www..com` | `bad_name`: "that is not a name" |

### Tests of a program that uses them

`<vtr/net_config/testing/office.hpp>` is one network for all five guides, in place of the
`small_office`, `small_office6`, `small_house`, `workshop` and `test_network` that they
have now: a machine with its card, a laptop, a DHCP server and a DHCPv6 server with good
or bad manners, a router, and neighbors with names that can be switched off or unplugged.
Not for images, and no other header includes it.

### What waits for the Linux lead

Nothing here needs these. Each is better with them.

| | where | until then |
|---|---|---|
| `asked()` in the host, as in `dhcp6` | `dhcp` | `last_trouble()` for IPv4 weighs all since the address was lost, so an old refusal can hide a new silence |
| all name servers of a lease, `config::reboot_attempts` | `dhcp` | the first server; four attempts |
| a hook for an IPv6 address that became usable or went | `netstack` | the look in "What a wait costs" |
| setting a hook that is already set is refused | `netstack` | item 5's last sentence |
| `native_link_local`, `native_ipv6` and `native_mdns` made of these objects | `platforms/web-host` | two copies |
| `resolve` with a family | `ntp`, `web`, `web-host` | the present call stays |

### Wishes of 12m that are refused

- `set_servers(vtr::system_name_servers())`: `system_resolver` has them, with the names of
  `/etc/hosts`, which such a call would leave out.
- `resolver.add_host(...)`: a table in every resolver. A program with names of its own has
  a text like `/etc/hosts` and `find_in_hosts`.
- `dns::testing::network`: the shared office, with `dns::testing::serve`, which exists.
- `found.dropped`: a store in every image, and no program that would act on it.
- An assertion in the resolver for a lookup that outlives it: a counter in every image.
  `system_resolver` has it.
- A client that finds out by itself that the stack has a link-local address: only
  `any_address` can have that state, and it says so to the client.
- `config::reclaim_after`: two machines with one name would take turns. A person changes
  the name.

### Not now

| | why |
|---|---|
| `dns-windows` | the same for Windows, by `GetNetworkParams` and its hosts file. The next one, once `dns-linux` has shown the shape |
| the texts of a service (TXT) in the browser | up to 1,300 bytes each. When a program needs a path or a model |
| services over IPv6 alone | the table has room for one IPv4 address. A dual-stack one when `machine_name` gets the IPv6 socket |
| stored leases for `dhcp6` | a feature of the client, not of this shape |
| one question for equal lookups at the same time | a security item of phase 11d |
| search lists | they send a name to more servers than the program thinks |

### Order

Each step is of use alone: the addresses; then the name and the browser; then `dns` with
`dns-linux`. If the batch grows too large, it ends after the second.

## Consequences

A machine's address, name and neighbors are three objects and a `when_all`. There are two
copies of the link-local fallback until `platforms/web-host` changes. The component knows
one stack only. The protocols' libraries get three small things: `asked()` in `dhcp6`,
`heard()` and the table in `mdns`, and the calls of item 9 in `dns`.

We revisit item 1 when a second stack wants these objects, item 7's sizes when a program
on a small chip browses, and item 11's five minutes when a real network shows another
need.

## Evidence

Nothing is built and nothing measured yet, but for the frames quoted from the guides. The
numbers go here:

- `hello_minimal` and `hello_web` on `kvm-x86_64` and `qemu-aarch64`, against main: +0 in
  every symbol. `heard()`, the option of item 11 and the calls of item 9 are the ones that
  could fail this, and are measured first;
- the same address written with today's calls and with `any_address`, as an image on
  `kvm-x86_64`: bytes of code, and bytes of memory;
- the size of each object and frame, on 64 and 32 bits, with both compilers;
- the browser: a flood of 10,000 invented services, its time for each message and its
  questions for each second; and its fuzz target;
- the browser and `find` against another implementation (avahi, in a network namespace
  without a way out);
- a lookup with a dead first server, twice: 2 s and then none.
