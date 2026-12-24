# 0240: The network codecs have one shape

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-24)
- Date: 2026-12-24
- Phase: 12m (batch 4)
- Governs: `libraries/net/ethernet/`, `libraries/net/ip/`, `libraries/net/phy/`,
  `libraries/net/tcp/`, `libraries/net/udp/`, `tests/freestanding/link_probe.cpp`

## Context

`udp`, `ip`, `ethernet`, `tcp` and `phy` are each usable alone, and each grew its own
calls: loose addresses and ports, `true` for "check the sum", writers that trust the buffer,
IPv4 only in some. Their usage guides (12l batch 4) list the frictions, and 12m batch 4 asks
for them to be closed. The wishes are Claude's, from writing the guides. The owner has not
asked for them.

Two bounds: `netstack` keeps compiling and grows by no byte (`hello_minimal`, `hello_web`),
and `tcp::connection` does not grow. The target programs were written out in full before the
library. They are now the components' examples, built and run by tests: `udp_report.cpp`,
`ip_ping.cpp`, `ip_pieces.cpp`, `ethernet_send.cpp`, `tcp_page.cpp`, `phy_follow.cpp`, and one
that crosses the layers, `ethernet_report.cpp`: a report by UDP in a frame to a machine whose
address has to be found first.

## Alternatives

- **Five lists of fixes, one per component.** Less work, and five ways to say "too small".
- **A builder that stacks layers** (`packet().ethernet(...).ip(...).udp(...)`). Shorter in
  one example. It hides the size and the order, and it is a second API beside the codecs.
- **The family in the name** (`write_packet6`). Generic code then needs a switch.
- **An empty span or `optional` as the refusal.** It cannot say why, and the guides' programs
  then guess.
- **Throwing.** Decision 0096 item 4 keeps as values what a peer sends at line rate, and a
  full buffer, which is exhaustion.
- **`close(now, limit)` inside `tcp::connection`.** No new field is needed, but `on_timer` and
  the receive path get branches that every image with `netstack` links.
- **`close(now, limit)` as a per-build switch** like `VTR_TCP_SACK`. A program would need a
  CMake variable to be able to close.
- **The VLAN tag in `ethernet::header`.** It grows what `netstack` parses for each frame.
- **A `phy` wait that a task awaits.** It is the follower's loop with the executor's sleep,
  and would make `phy` depend on the executor's side. The guide shows the loop instead.

## Decision

- **1. Endpoints**: an address with its port is `io::ipv4_endpoint` or `io::ipv6_endpoint`.
  The family is in the types of the arguments, so one name has two overloads. Only
  `ip::parse` and `ip::v6::parse` differ in name, because bytes have no type.
- **2. No bare `bool`**: `ip::verify` says whether a sum is checked, `ip::offload` whether a
  device makes it.
- **3. Writers**: `write_...(room, what, from, to, how)` writes a whole packet or frame and
  returns `ip::written`, the filled part of `room` or an `ip::error`. `room` is the limit, so
  the MTU is given as `room.first(mtu)`. The data may lie in `room`, anywhere: an answer may
  be written over its question. What the writer chooses is item 8. `udp::write_headers` writes
  only what goes before the data, for a device that takes a packet in two pieces.
- **4. Readers**: a whole packet is parsed to `std::expected<..., ip::error>`. The transports'
  readers take what `ip::parse` or `ip::v6::parse` gave and refuse a fragment, another
  protocol and a source route themselves. They return the two endpoints, so an answer goes
  from `in->to` to `in->from`.
- **5. One `ip::error`** for `ip`, `udp`, `tcp` and `ethernet`, with `describe`, in
  `vtr/ip/error.hpp`. `phy::error` stays its own, with its own `describe`.
- **6. State with time**: `next_deadline()`, `now` as an argument, and output that is pulled
  until there is none, as `tcp::connection` has it. No callbacks. `ethernet::resolver` gives
  its questions and its failures through one `next_output`, so that neither is forgotten.
  `phy::link_follower` reports a cable that was out between two looks: down, then up at the
  next.
- **7. What costs is a type of its own**: `tcp::limited_connection` has `close(now, limit)`
  and `give_up_at`. It inherits `connection` privately, so no `connection&` can be made of it
  that would skip the limit; `view()` gives the read-only side. `connection` is unchanged.
  There is one deadline. Of several limits the earliest stands, whether they came from
  `close` or from `give_up_at`, so a visitor who sends a byte now and then cannot move it.
  `reset` clears it.
- **8. `ip::carriage`** holds everything that a writer would otherwise decide in silence:
  `tos` 0 (IPv6: the traffic class), `ttl` 64 (IPv6: the hop limit), `id` 0 and
  `dont_fragment` true (IPv4 only; RFC 6864 4.1 lets such a datagram have any
  identification), `flow_label` 0 (IPv6 only: unlabelled, RFC 6437 2), `offload` no. The two
  low bits of `tos` are TCP's own: `tcp::write_packet` takes them from `segment.ecn` (RFC
  3168 5) and keeps the caller's upper six, and `tcp::parse` fills `segment.ecn` in.
- **9. Reassembly has one engine**, `ip::fragment_table<Address, Store>`: places that the
  caller owns, each with a buffer that the caller's `Store` gives and takes back
  (`acquire(place)`, `bytes(buffer)`, `release(buffer)`). `ip::reassembler<Packets, Bytes>`
  is made of it with arrays inside itself, `ip::reassembler_in<Store, Packets>` with the
  program's memory, and both exist in `ip::v6`. It drops a packet whose pieces overlap, for
  both families (RFC 5722 for IPv6, the same policy for IPv4), and remembers it until its time
  is over, so that its other pieces do not start it anew. An exact repeat of a piece is
  harmless and ignored.
- **10. A datagram without a sum**: `udp::received::checked` says whether a sum was looked at
  and is right. Over IPv4 a sender may leave it out, and `checked` is then false, with
  `ip::verify::yes` too. Over IPv6 such a datagram is refused (RFC 8200 8.1).
- **11. Frames are filled up**: `ethernet::write_frame`, `write_arp_frame` and
  `write_arp_reply` write zeros up to 60 bytes, so nothing of the buffer's past goes out.
- **12. `phy` does its first steps itself**: `port.wait_for_link(clock, 5s)` asks ten times a
  second until the link is up or the time is over, and `c45_phy::status()` finds out by itself
  which parts the PHY has.

### State, memory and strangers

| | memory | what a stranger can do | time |
|---|---|---|---|
| `ethernet::resolver<N>` | N entries inside the object | An ARP packet not meant for us adds nothing. One that is meant for us adds an entry, and the entry with a MAC that was used longest ago goes. Entries still being asked for never go, and are at most half. A lie about a neighbour is believed, as ARP has no proof | `now`; `next_deadline()` |
| `ip::reassembler<P, B>` | P buffers of B bytes inside the object, and for each about 180 bytes (IPv6: 220) | Fill the places with first pieces. The packet that began first then goes, and a source that holds half of the places loses its own oldest instead. A packet whose pieces come within milliseconds survives a slow stranger, not a flood | `now`; 60 s for each packet (RFC 1122 3.3.2) |
| `phy::link_follower<Phy>` | itself, no buffer | Nothing: the bus is on the board | `now`; `next_deadline()` |
| `tcp::limited_connection` | `connection`, a deadline and a flag; the two buffers are the caller's | Keep the place until `give_up_at` or the limit of `close`, and no longer | `now`; `next_deadline()` |

### Refusals side by side

| | in the program | says |
|---|---|---|
| `udp` | `udp::write_packet(room.first(40), ...)` | `error::no_room` |
| `ip` | `ip::parse_echo(*outer, ip::verify::yes)` of a damaged ping | `error::bad_checksum` |
| `ethernet` | `ethernet::write_frame(room, header, too_long)` | `error::no_room` |
| `tcp` | `tcp::parse(*outer, ip::verify::yes)` of a UDP packet | `error::other_protocol` |
| `phy` | `port.trouble()` with the PHY gone | `phy::error::absent` |

### `netstack`'s copies

`netstack` is not changed with this record. 12m gets one item that lists these, for the
Linux lead, whose component it is. Until it is done there are two copies.

| in `netstack` | replaced by | when |
|---|---|---|
| `make_isn`, `make_ts_offset`, `isn_hash6` | `tcp::make_first_numbers`, the same hashes | can go now |
| `send_reset6` and its IPv4 twin | `tcp::refusal` | can go now |
| pseudo-header sums in `stack_udp6.cpp` and `stack_tcp6.cpp` | `udp::finish`, `udp::write_header`, `tcp::parse` and `tcp::write` for IPv6 | can go now |
| the source checks before an ICMP error | `can_answer` | can go now |
| the ARP steps of `send_ipv4` | `ethernet::resolver`, by its `find_hop` | can go now; its queue of waiting frames stays |
| both reassembly tables | `ip::fragment_table` with a store of leases | not yet: the IPv6 one alone adds 1636 bytes to `hello_web` ("Evidence") |
| the overloads with `bool` and loose ports in `ip`, `udp` and `tcp` | the new ones | removed when `netstack` no longer calls them |

### Wishes of 12m that are refused

- The tag in `ethernet::header`: `write_frame` with a `vlan_tag`, and `parse_tag`, instead.
- `config::give_up_after`: `give_up_at` instead, because every connection keeps a copy of its
  `config`.
- A link wait that a task can await: an example that runs, `phy_task.cpp`, instead.
- A resolver for IPv6: neighbour discovery has rules of its own (probes, router flags) that
  live in `netstack`. The target program sends to an IPv6 group, which needs no resolver.
  12m keeps it as an open item.
- "Vendor registers, PHY interrupts": nothing until the first board needs it.

## Consequences

A program goes from bytes to an answer without an offset or a sum by hand, in both families.
`ethernet` depends on `ip`, `tcp` on `random` and `phy` on `time`, all header-only here.
`netstack`'s path per packet stays the same code, because the old overloads stay. The copies
above last until its item is done, and those of the reassembly tables until `fragment_table`
costs an image less. We revisit if a composition needs a resolver for IPv6.

## Evidence

Sizes, on 2026-12-24:

- `tcp::connection` has 1488 bytes on LP64, as before, and `tcp::limited_connection` 1504.
  Private inheritance costs nothing itself: the 16 are the deadline and the flag.
- `hello_minimal` has the same bytes on `kvm-x86_64` and `qemu-aarch64`. `hello_web` has 15
  fewer in its symbols on the first and 48 on the second, from `ip::v6::parse`, which returns
  its error now. No other symbol of the new code is in them.

A copy and its sum, one loop against two: a UDP packet of 1472 bytes, clang 20, one core of an
AMD Ryzen 9 5950X that ran other work too (load 10), the fastest of 6 or 8 runs. The timings
are therefore for orientation only.

| | instructions | ns |
|---|---|---|
| one loop that copies and sums | 1575 | 70 |
| `memmove`, then the sum | 1253 | 81 |
| no copy, only the headers and the sum (`udp::write_headers`) | 1011 | 52 |

The copy before the sum took 64 ns in one build and 78 in another, for the same loops, so
the order of the first two rows depends on where the compiler puts the code. The writers have
the second form, because it needs no loop of its own. This is not the single pass that was
meant at first.

`ip::fragment_table` in `netstack`, tried and not kept: its IPv6 table was replaced, with a
store of leases, in a scratch build (`kvm-x86_64`). The 136 cases of `netstack_ipv6_test` pass.
`hello_web` grows by 1636 bytes, `hello_minimal` by none. New are `add` (1046), the search for
a place (324) and the assignment of an `optional` lease (347). `v6_on_fragment`, which did all
this before, gained 392 and did not shrink, but `v6::write` (296) and `v6::parse` (174) are no
functions of their own any more. How much of the 392 is theirs was not looked at. So `netstack`
keeps its tables until the shared one costs less. The IPv4 table was not tried; it would be a
second instance.
