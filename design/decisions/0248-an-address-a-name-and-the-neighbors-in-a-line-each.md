# 0248: An address, a name and the neighbors in a line each

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-24)
- Date: 2026-12-24
- Phase: 12m (batch 5)
- Governs: `hal/linux/dns-linux/`, `hal/windows/dns-windows/`, `hal/windows/iphelper/`,
  `libraries/io/async-io/`, `libraries/net/dhcp/`, `libraries/net/dhcp6/`,
  `libraries/net/dns/`, `libraries/net/linklocal/`, `libraries/net/mdns/`,
  `libraries/net/net-config/`, `libraries/net/net-config-testing/`,
  `libraries/net/netstack/`

## Context

`dhcp`, `dhcp6`, `linklocal`, `mdns` and `dns` are protocol machines. A program that wants
an address, a name or a neighbor binds a port, joins a group, sets a hook on the stack,
derives a host class, compares counters and polls. Each guide of 12l wrote its share of
that, and `platforms/web-host` has parts of it again. Two of the mistakes that wait there
are bad ones: a hook that stays set after its client is gone, and an IPv6 address that is
used before anybody has checked that it is free.

The wishes are Claude's, from writing the guides, and the PC lead chose among them. The
owner has not asked for them. The target programs were written out in full before the
library: `coffee_machine.cpp`, `router_comes_later.cpp` and `coffee_and_neighbors.cpp`, now
in `net-config`'s `examples/`, and one for `dhcp6` and one for `dns`, which come with the
part that they need.

Bounds: `dhcp`'s source is the Linux lead's, and so are `netstack`, `platforms/web-host`
and the log's lines in `dns` and `mdns`. `hello_web` uses the clients and the responder as
they are, and grows by nothing but the hook of its stack ("One addition to `netstack`").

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
| `resolver` | names of the wide world, from the servers that came with the address | `dns::resolver` (item 12) |

- **2. One shape.** `X x(machine, loop, {.seed = secret, ...})`, then `x.run(stop)` beside
  the program's own work in a `when_all`. The object owns its socket and buffers, joins
  and leaves its group, copies the host name, and takes its hooks back when it goes. It is
  not moved. The seed has no default. `any_address` takes one, and makes two of it. It
  takes the network card too, so that the rule for ARP from a link-local address (RFC 3927
  2.5) cannot be forgotten.
- **3. The three addresses answer alike:**
  - `wait_for_address(limit, stop)` gives the address, or `timed_out`, or `canceled`. The
    address may be used: for IPv6 it has been checked;
  - `now()` gives a `net::address_state`: the `address`, 0.0.0.0 without one,
    `from_server`, the `trouble` (item 4) and up to three `name_servers`;
  - `wait_for_change(seen, stop)` gives the state once it differs from `seen` in any of
    these. So a display has the present reason and not that of the first fifteen seconds.
    A change between two calls is not lost, and any number of tasks may wait;
  - `cable_in()` is for a machine that may have been carried elsewhere.
- **4. Why there is no address** is one enumeration for all three, `net::address_trouble`,
  with `describe`, in the form that 12m's shared item fixes. It is what stood in the way
  of the last attempt, and `none` while there is an address from a server. The clients
  count what they meet, but not in which order. The object gives them a socket that
  passes everything on to the real one, and so knows of each question that goes out. At
  each it judges what was counted since the one before. An old refusal thus gives way to a
  new silence at the next question, 4 to 65 seconds later. The clients do not change.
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
  `now()` gives the name with an `mdns::trouble`, in the form that the addresses have. The
  machine's address is looked at once a second, because the stack tells nobody of an IPv4
  address; `address_changed()` says it at once, and `.address_poll` zero ends the looking.
  `names.find("grinder.local", limit, stop)` asks from a port of its own (RFC 6762 5.1)
  and takes the first answer.
- **7. `service_browser`** is made of `names`, whose socket it shares, because port 5353
  can be bound once. Where nobody has a name there is `lone_service_browser`, made of a
  machine and a loop: a type of its own, so that the usual browser has no field for a
  socket. One `machine_name` has any number of browsers, one for each type of service. A second one
  costs its object, the frame of its `run`, its questions, and one more reading of each
  message that comes. The responder hands what others send to the group on to an observer
  that has `heard(message, from)`, and one without it compiles to today's code (measured:
  +0 for `hello_web` and `hello_minimal`, on x86-64 and AArch64). What it knows is in
  `mdns::browse_table`, a plain machine without sockets and with time as an argument, in
  `mdns`:
  - each service found has a place of its own from the frame pool, or from an allocator
    that the program names. There are at most `most`, 32 unless the program says another
    number (no bound unless it says one, since decision 0261, G). The object holds none of
    them, so a task that has a browser has a small frame;
  - `next(stop)` gives what came, moved or went, with a copy of the name, host, address
    and port. Each place remembers what the program was told, so nothing is queued: a
    service that came and went in between is not told of, and one that moved twice is told
    once. One task calls it. `each(visit)` is for who draws a list anew;
  - a service is told of when it is whole: name, host, port and address;
  - names are what strangers send, and UTF-8 is legal in them: "Küche" stays "Küche". A
    question mark replaces only a control character (U+0000 to U+001F, U+007F to U+009F),
    the end of a line or paragraph (U+2028, U+2029), a mark that turns the direction of
    writing (U+202A to U+202E, U+2066 to U+2069), and each byte that is not UTF-8. The raw
    bytes are in `label()`.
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
  is made, and owns the sockets, for TCP too, and the buffers. It answers `localhost`
  itself (RFC 6761 6.3) and refuses `.local` with `status::local_name` instead of telling
  a server (RFC 6762 22.1). `.invalid` and `.onion` do not exist for it (RFC 6761 6.4, RFC
  7686), and no server is told of them. `net::resolver` does the same with all these
  names. `dns::find_in_hosts(text, name, family)` is in `dns`, and fuzzed from its first
  commit. A lookup first looks whether the files are the ones that were read, by time,
  size and number, at most once a second, and reads what is new. That is two short system
  calls that block the loop, as glibc's lookups do, and is as slow as the disk where
  `/etc` is not in memory. A file that can no longer be read leaves the old answers and is
  counted. `reload()` does the same at once, and throws.
  - **A hosts file over 4 KiB gets a table of its names** when it is read, on both
    systems, and it is read and the table made in steps with the loop's other work between
    them. A search in steps would let the others run too, but each lookup would still wait
    and compute for the 2 to 3 ms that 100,000 lines take, at every connect. The table
    takes 0.1 us for a name, 17 to 21 ms once for each new file, no step of them over 0.1
    ms (drafts on a busy machine), and 1.6 MB besides the text's 4.4. A short file, which
    nearly all machines have, is searched as before and has no table; the object grew by
    one pointer. Without memory for the table a lookup searches the text whole, and
    without memory for a new text the old names stay. The hash is keyed with a secret of
    the resolver, because the lists are written by strangers.
  - **A name without a dot is completed,** because this object says that it sees names as
    the machine sees them, and `printer` works in every other program there. The suffixes
    of the last `search` or `domain` line are tried in order, six at most, in the hosts
    file and at the servers, and then the name as it is: the DNS of a Docker network knows
    its containers by bare names. Only "no such name" leads on to the next. A failure ends
    the search, or a server that is down for a moment would make `printer` another
    machine. `system_result::full_name()` says which name was found, and owns its bytes.
  - **A name with a dot is whole,** as is one with a dot at its end. Otherwise
    `www.bank.example` is asked for under the company's suffix too, and whoever has that
    name can answer (RFC 1535). `dns::resolver` and `net::resolver` complete nothing: they
    have no list, and a program that is told of servers has not said that it wants its
    short names sent about.
  - **`options ndots:N` calls more names short,** as resolv.conf(5) has it: a name with
    fewer than N dots goes through the list first, and then as it is. That sends names
    with a dot to more servers, but it is the administrator of the machine who wrote the
    option. Without it N is 1, 15 at most. Under `ndots:0`, which Docker writes, a name
    without a dot is asked for as it is first, and then through the list. glibc goes a
    step further: a name with N dots or more, which was not found as it is, goes through
    the list too. That is left out, since it sends whole names, every mistyped one among
    them, to other servers, and nobody wrote that down.
  - **Names under a listed suffix that ends in `.local` are asked of the servers, and of
    them alone: a deviation from RFC 6762 3 (MUST) and 22.1 (SHOULD NOT) that the owner
    accepted on 2026-12-25,** for names under a domain of the machine's own list only.
    Many companies have `corp.local`, and a Kubernetes cluster's domain is `cluster.local`
    unless somebody changed it. Without this `system_resolver` finds neither `db.shop` nor
    `db.shop.svc.cluster.local` there.
    - **RFC 6762 3:** "Any DNS query for a name ending with ".local." MUST be sent to the
      mDNS IPv4 link-local multicast address 224.0.0.251 (or its IPv6 equivalent
      FF02::FB). [...] Implementers MAY choose to look up such names concurrently via
      other mechanisms (e.g., Unicast DNS) and coalesce the results in some fashion." It
      adds that a suffix of a search list, typed in or from DHCP, is no exception.
    - **Why it is left here:** multicast would announce each such name to the local
      network, and let every computer there answer for a cluster's services.
    - **How the owner decided** (2026-12-25), in two questions of the PC lead. The first:
      "may our DNS lookup send `.local` names to the machine's name servers when they fall
      under a domain in the machine's own search settings, such as `cluster.local`? The
      mDNS standard advises against it in general. I'd allow it for those listed domains
      only." The answer: "yes you may send .local names". That question did not name the
      MUST. The second said that RFC 6762 wants every such lookup sent by multicast, with
      a name server allowed only as an extra, gave the choices below with their drawbacks,
      and ended: "May our DNS lookup send `.local` names under the machine's listed search
      domains to its name servers only, as a deliberate exception to that rule of RFC
      6762?" The answer: "go with your recommendation", which was this one.
    - Section 22.1 says SHOULD NOT, and why: servers have no useful answers to give about
      `.local`. For a domain that somebody put into the machine's list they have.
    - **The other choices.** Asking the servers and by multicast at once keeps to the
      RFC's words, needs `mdns` in both resolvers, and has the two drawbacks named above.
      Or nothing is sent, and whoever needs such a network takes `dns::resolver`, whose
      caller decides about `.local`.
    - **What counts as under a suffix:** whole labels, in any capitals, with or without a
      dot at the end, by the list as it is at that moment. The name may be written whole
      or completed. The hosts file comes first, and "no such name" is an answer, as for
      every other name.
    - **The suffix itself does not count** (Claude's reading). `cluster.local` has the
      form of a computer's mDNS name, one label before `.local`. So a company's
      `corp.local` that has an address of its own is not found, and `dns::resolver` is the
      way out.
    - **A suffix `local` opens nothing** (Claude's reading). Every computer's mDNS name is
      under it, so it would send them all out, which is what 22.1 is about. Nor is it put
      behind a name with a dot, which `ndots` can make a short one (RFC 6762 21: a host
      "MUST NOT append the search suffix ".local.", if present, to any relative (partially
      qualified) host name containing two or more labels").
    - **`grinder.local`, under no suffix, goes to no server.** It is refused at once under
      `ndots:5` too, and `grinder.local.cluster.local` is asked of nobody (Claude's
      reading).
    - **Who can give a suffix.** On Windows the network can, by DHCP, and on Linux where a
      DHCP client writes the file. A stranger's network that gives `corp.local` then hears
      of the names under `corp.local` that the program asks for, and can answer them. It
      hears of all names outside `.local` anyway, and can give `corp.example` to the same
      end, so this adds little. It cannot get the names of the local network's computers,
      because they are no names under a suffix that counts. That is acceptable: TLS tells
      who is there.
    - **What does not change.** `dns::known_here` refuses `.local` as before.
      `net::resolver` has no list, and refuses it too. `dns::resolver` asks what its
      caller says. `dns::connector` does as its resolver. `mdns` and `machine_name::find`
      ask by multicast for one label under `.local`, and never for these names. A CNAME is
      followed within the server's own answer, so a target under `.local` leads to no new
      question. Reverse zones are never asked, as only addresses are looked up.
  - **Without IPv6** the sockets are IPv4 ones, and IPv6 servers are left out. The object
    finds that out once, when it is made: only "this kind of address does not exist here"
    counts, and too few descriptors do not.
  - **`dns-windows`** has the same object for Windows, with the port in the ring's place.
    Its servers are those of all adapters that are up, by `GetAdaptersAddresses`, as
    `GetNetworkParams` knows IPv4 alone. Its suffixes are the machine-wide list where
    there is one, by policy or by hand, and it replaces the others. Else they are the
    machine's own domain, and then for each adapter, the one with the lowest metric first,
    the suffix that its network gave and its own list. An adapter with servers and no
    suffix adds its servers. It asks for all this again when Windows says that the
    network changed, and every ten seconds, as a suffix can change without such news. No
    server at all is `no_servers`, because nothing answers at 127.0.0.1 there as on Linux.
    It does not go through Windows' DNS Client service, and so knows nothing of a VPN's
    servers for single domains, encrypted questions and the names of the local network.
  - **One base:** `net::resolver` and the two share `dns::machine_resolver`: the resolver
    with its sockets and buffers, the calls, the count of lookups. The two share
    `dns::searching_resolver` over it, which has the order above. Each says only where its
    servers, suffixes and hosts come from.
- **11. A silent server is asked last.** It is an option of the resolver's type, which
  `system_resolver` and `net::resolver` have, and one without it has none of its fields.
  The order is the program's otherwise, because a company's first server knows names that
  the second does not:
  - a server is silent after two questions in a row without any reply, of one lookup or of
    two. One lost packet does not do it, and any reply, a refusal too, ends the count;
  - it is asked after the others for five minutes. Then one lookup asks it in its place
    again. That is the trial: a reply gives it its place back, and silence, 2 s of that
    one lookup, costs it five minutes more. `flush()` and new servers forget it all;
  - "no such name" and "no such record" from a server that stands in for an earlier one
    are given to the program, and not remembered. If the earlier one has missed only one
    question, it is asked once more first. So one lost packet does not make `intranet`
    unknown, and two do so only for the lookup that they hit;
  - when all are silent, the order is the program's;
  - a server that no query can be sent to, for want of a way there, costs no time: the next
    one is asked at once. It is not silent, so its place is its own as soon as there is a
    way. A round of which no query could leave takes its time all the same, 6 s for a
    lookup whatever the number of servers, so that a program without a network does not
    ask in a circle.
- **12. `net::resolver`** follows the servers that came with an address:
  `net::resolver lookup(machine, loop, {.seed = secret}, four, six)`, with one address
  object or two. Before each lookup it compares their `name_servers` with those that it
  has, and takes the new ones, which empties its memory. It needs no task of its own, and
  a program without one has nothing of it. DHCP gives one server today (below), DHCPv6
  three. A router's advertisement can carry servers too (RFC 8106), the usual case where
  addresses are one's own, but the stack drops them. It needs the hook of the next
  section.
- **13. `io::text(address)`** in `<vtr/io/address.hpp>` gives an address, endpoint or MAC
  address as text that is an object of its own: `c_str()`, a `std::string_view`, and
  nothing allocated. `format`, which it calls, stays.

### One addition to `netstack`

`set_ipv6_events(const ipv6_events*, void*)`: two functions, "an address became usable or
went", and "a router told of these name servers, for so long". The stack keeps no servers,
only the pointer. `any_address6` then waits without a timer; a poll of this kind was
removed from the web host on the owner's word (12g, 2026-12-15). The calls are where the
state of an address changes and where an advertisement is read, not in the path of a
packet. The hook is refused to a second taker. `hello_web` has IPv6, so its stack has two
pointers more and a few branches. Measured against main: `hello_web` has 40 bytes more in
its symbols on x86-64 (64 in `.text`) and 84 on AArch64 (within the section's padding), in
the five functions that call the hook; `hello_minimal`, without IPv6, has +0 on both.

### One form for a limit

`io::within(time, limit, call)` of decision 0243 is the only code for it. The calls here
that take a duration are one line around it, and answer `timed_out` when the limit came
and `canceled` when the program did. `dns::result` has the outcome in its `code`, which
`within` has to find: it asks for a function `outcome_of(result)`, or takes the error of
an `expected`. `within` and `outcome_of` come from batch 10.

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
message or a table, and no wait polls. The objects are usually locals of a coroutine, so
their size is part of its frame:

| | bytes in the object, on 64 bits | elsewhere |
|---|---|---|
| `leased_address` | 1,072 (928 on 32 bits): the client is 544 | a pool's first pages, when the first message goes |
| `any_address` | 1,352 (1,136): and the agent, 184 | the same |
| `any_address6` | 1,440 (1,264): the client is 760 | the same |
| `machine_name` | 1,720 (1,536), and 2,992 (2,760) with a service: the responder is 1,328 or 2,560 | the same |
| `service_browser` | 544 (384): `neighbors`' class, since decision 0261 (G). A lone one has its socket too: 792 (536) | from the frame pool, for each that is found: 5,856 for a printer that speaks four ways over IPv4 and IPv6 |
| `net::resolver` | 3,440, and 3,512 with IPv6: `dns::resolver` with its 8 answers is 3,120, and 600 without | the same as the addresses |
| `system_resolver` | 5,296, and 5,272 on Windows: 1,500 of it for the suffixes | the same, and the files' text |

All are measured on x86-64, and all but the two resolvers on `qemu-cortex-m`. The addresses
are a third larger than was estimated: the copy of the host name, the two copies of the
counters that the trouble is judged by, and for IPv6 the routers' name servers.

### Memory, and what a stranger can do

| | memory | a stranger |
|---|---|---|
| the addresses | the client, its socket and a pool that grows by pages | as today: whoever answers first as a DHCP server is believed |
| `machine_name` | the same; four bytes and a copy of each service more than the responder | can take the name; it then becomes "coffee-2" |
| `service_browser` | what the neighbors announce, some kilobytes each, and no bound that the program did not set (decision 0261, G); `.most = 8` for a small chip | can fill the memory where `most` is not set; below |
| `system_resolver` | the resolver, two texts of at most 8 MiB each (a list against advertisements has some megabytes) | who writes `/etc/hosts` is the administrator |
| `net::resolver` | the resolver | who gives the address gives the name server too, as on every network |

Where a program sets `most`, a flood of invented services fills the places and no more.
Who goes when they are full: the place that has been without an address the longest. A
whole service is never pushed out, and one address on the network can hold half of the
places. What finds no place is counted in `left_out()`. So a stranger with one address
cannot hide the printer that is known, and can keep a new one out only with a second
address. One who forges many addresses can, as on every network with mDNS. Questions about
half-known services go out at six a second at most, so nobody can make the machine loud. A
lie about a port or an address is believed, as mDNS has no proof. Only messages from port
5353 of this network are read (RFC 6762 6, 11).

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
| a dead name server | the answer of the next one, 2 s later the first two times |
| `www..com` | `bad_name`: "that is not a name" |

### Tests of a program that uses them

`<vtr/net_config/testing/office.hpp>` is one network for all five guides, in place of the
`small_office`, `small_office6`, `small_house`, `workshop` and `test_network` that they
have now: a machine with its card, a laptop, a DHCP server and a DHCPv6 server with good
or bad manners, a router, and neighbors with names that can be switched off or unplugged.
It is in a component of its own, `net-config-testing`, because it needs `simulation`, which
no image may link.

### What waits for the Linux lead

Nothing here needs these. Each is better with them.

| | where | until then |
|---|---|---|
| all name servers of a lease, `config::reboot_attempts` | `dhcp` | the first server; four attempts |
| `native_ipv6` waits by the new IPv6 hook | `platforms/web-host` | its look once a second |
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
| the texts of a service (TXT) in the browser | up to 1,300 bytes each. When a program needs a path or a model. Done with decision 0261 (G) |
| services over IPv6 alone | the table has room for one IPv4 address. A dual-stack one when `machine_name` gets the IPv6 socket. The table has them with decision 0261 (G); the bare stack's browser still asks over IPv4 |
| stored leases for `dhcp6` | a feature of the client, not of this shape |
| one question for equal lookups at the same time | a security item of phase 11d |
| Windows' rules for single domains (the policy table) | when somebody's VPN needs them: they are in the registry, or `DnsQueryEx` follows them |

### Order

Each step is of use alone: the addresses; then the name and the browser; then `dns` with
`dns-linux`. If the batch grows too large, it ends after the second.

## Consequences

A machine's address, name and neighbors are three objects and a `when_all`. There are two
copies of the link-local fallback until `platforms/web-host` changes. The component knows
one stack only. `netstack` gets a hook, and the protocols' libraries two small things:
`heard()` and the table in `mdns`, and the calls of item 9 in `dns`.

We revisit item 1 when a second stack wants these objects, item 7's sizes when a program
on a small chip browses, and item 11's five minutes when a real network shows another
need.

## Evidence

Built and measured:

- `heard()`: +0 in `hello_minimal` and `hello_web`, on `kvm-x86_64` and `qemu-aarch64`,
  against main. The stack's hook: the numbers of its section above;
- the same address written with today's calls (the class that `linklocal`'s guide told the
  reader to copy) and with `any_address`, each a program's one object file, Clang 20,
  optimized, x86-64: 63.2 and 67.3 KB of code. The 4 KB are the reasons, which the copied
  class did not have. The objects' sizes are in the table above, and the frames in
  `net-config`'s README;
- `any_address`, `machine_name`, `find` and `service_browser` on a TAP device, in a network
  namespace without a way out, against BusyBox udhcpd and Avahi 0.8: each found what the
  other told, in both directions, with the goodbyes. The first run found a browser that
  never asked and never slept: it compared two readings of the clock, and the simulator's
  clock stands still between two. `sim::virtual_clock::move_at_each_reading` is a clock that
  moves, for every test, and `net_config_test` uses it;
- `any_address6` and `net::resolver` likewise against dnsmasq 2.91: what happened is in
  `net-config`'s `tests/README.md`;
- a lookup with a dead first server, three times: 2 s, 2 s and then none (`dns_order_test`,
  and on Linux the example `host`). One lost packet, and a name that only the first server
  knows: `dns_order_test`;
- without IPv6: a process that may open no IPv6 socket (a seccomp filter), and a network
  namespace with IPv6 switched off (`dns_linux_family_test`). A kernel built without it was
  not at hand;
- `dns-windows` on Windows 11 with its own settings: names of the Internet were found.
  Windows' first server, over IPv6, answered nobody, Windows' own tools neither, and cost
  two lookups 2 s each and later ones nothing. The committed tests ask scripted servers;
- a flood of invented services: at most six questions a second (`mdns_browse_test`).
  `mdns_browse_fuzz` and `dns_hosts_fuzz` are the two new parsers' fuzz targets.

Measured on a quiet machine, 2026-12-25 (AMD Ryzen 9 5950X, linux-clang): the browser
takes 573 ns for each invented service with 32 known (`mdns_bench`). A search takes 283 ns
in a hosts file of 13 lines and 2.65 ms in one of 100,000, before the long one had its
table.
