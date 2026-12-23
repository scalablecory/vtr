# 0112: IPv4 link-local addresses: an opt-in host option over a sans-I/O core

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-17)
- Date: 2026-12-16
- Phase: 12c
- Governs: `cmake/vtr-app.cmake`, `examples/hello-web/`, `libraries/net/dhcp/`,
  `libraries/net/linklocal/`, `libraries/net/netstack/`, `platforms/web-host/`,
  `tests/hello-minimal/`

## Context
M1's premise is a device that appears on a network with no configuration (phase 12c,
"Zero configuration on the local link"). With a DHCP server it gets a lease; without one
it has no IPv4 address, and mDNS has nothing to answer with. RFC 3927 gives such a host an
address in 169.254/16 that it picks itself, checks with ARP probes, announces and defends,
and gives up when a routable address arrives (1.9).

Forces:
- CLAUDE.md's pay-for-use invariant: "an unselected feature adds no code, object fields,
  global initializers, allocations, atomics or recurring work; prefer static composition
  (concepts, `if constexpr`, `[[no_unique_address]]`) to runtime flags". An image that
  does not ask for link-local addresses must not grow.
- `.claude/rules/protocols.md`: a protocol's decisions are plain functions over state
  with time passed in, and a driver does the I/O and timers.
- RFC 3927 1.9: a host "SHOULD NOT have both an operable routable address and an IPv4
  Link-Local address", and must not change how it uses DHCP because it holds one; 2.1:
  the first and last 256 addresses of the prefix are reserved, and the generator is
  seeded so that different hosts do not generate the same sequence, from the interface's
  hardware address; 2.2 to 2.5: probe (PROBE_WAIT, PROBE_NUM probes PROBE_MIN to
  PROBE_MAX apart), announce (ANNOUNCE_WAIT, then ANNOUNCE_NUM announcements
  ANNOUNCE_INTERVAL apart), rate-limit after MAX_CONFLICTS (RATE_LIMIT_INTERVAL), and
  defend at most once per DEFEND_INTERVAL; 2.5: an ARP packet whose sender address is
  link-local goes as link-layer broadcast; 2.6.2: a host with only a link-local address
  ARPs for every destination and sends nothing to a router.
- The DHCP client (`libraries/net/dhcp`) never gives up: it retransmits DISCOVER with
  RFC 2131 4.1's backoff (4, 8, 16, 32, 64 s, each +/- 1 s) for as long as it runs. So
  "DHCP failed" is a choice the host makes, not an event the client reports.
- While a link-local address is configured, the stack accepts unicast only to that
  address, so a DHCP server that answers a client without the BROADCAST flag by unicast
  to the offered address (RFC 2131 4.1 allows either) is not heard: the lease that should
  replace the link-local address never arrives.
- The stack answers ARP requests by unicast (`stack::on_arp`). Choosing broadcast there
  for a 169.254/16 address measured +16 bytes of `.text` in `hello_minimal` (kvm-x86_64,
  `footprint.py diff --symbols`), paid by every image.

## Alternatives
- **On by default in every host.** Every image with DHCP would carry the core, its
  driver and a task: code, a frame and recurring timer work in images that never meet a
  network without DHCP (most deployments). Against the invariant.
- **A run-time flag in `stack_config` or `dhcp::config`.** The code stays linked behind
  the flag; against the invariant.
- **Inside the netstack** (the stack picking and defending its own address). The stack
  already has the probe and the RFC 5227 2.4 defence; but the policy (when to start,
  when to stop, the address sequence) is a configuring agent's, like DHCP's, and putting
  it in the stack puts it in every image. The stack keeps its primitives.
- **Inside the DHCP client** (falling back from its own state machine). Couples two
  protocols RFC 3927 1.9 keeps apart, and every DHCP image pays for it.
- **ARP replies broadcast by a branch in the stack** (+16 bytes in every image,
  measured) or **by a rewrite on the transmit path** that only an image with the option
  instantiates (`net::attach_device<Edit>`): the second.
- **Recovery by a stack change** (accepting UDP to port 68 at any unicast address while
  a link-local address is configured): a branch on every received datagram of every
  image. **By the BROADCAST flag** (RFC 2131 4.1: a client that cannot receive unicast
  before it is configured sets it): the server broadcasts its replies, which the stack
  accepts in any state; a compile-time property of the DHCP host type, so other images
  are unchanged. The second.

## Decision
- **1. Opt-in.** A host option `web::link_local{}` (decision 0104's option mechanism)
  selects it; an image without it links none of the component, and its DHCP and stack
  code are unchanged.
- **2. A component of its own.** `libraries/net/linklocal` (`vtr::linklocal`): a sans-I/O
  `engine` whose decisions are plain functions over its state with time passed in (what
  to send, when to wake, which address to bind or give up), and an `agent` coroutine over
  `io::timer_service` and a `host` concept (`probe`, `conflict`, `probe_done`, `bind`,
  `unbind`; the probe calls are `dhcp::dhcp_host`'s), so it depends on no stack.
  `net::link_local_host_adapter` (netstack's `host_adapters.hpp`) binds it to a stack,
  as `dhcp_host_adapter` does for DHCP.
- **3. The address sequence.** Candidates are uniform over 169.254.1.0 to
  169.254.254.255. The first is a hash of the MAC alone, so a host takes the same address
  each time it starts on a quiet link; each later one, after a conflict, comes from a
  generator keyed by the MAC and the host's entropy key (no default, as every seed here),
  so hosts whose first candidates collide still diverge.
- **4. RFC 3927's constants**, from section 9, which says they are not for users to
  configure; the engine's `timing` exists so tests can shorten them.
- **5. Defence is the stack's.** The stack's RFC 5227 2.4 defence (one announcement,
  the address given up at a second conflict within 10 s) is RFC 3927 2.5's (b) with
  DEFEND_INTERVAL; the stack's address-lost hook sends the agent on to a new candidate,
  counting the conflict.
- **6. The interface while link-local.** The address with prefix length 0 and no
  gateway: every destination is on the link (2.6.2: ARP for it, send nothing to a
  router) and broadcast is 255.255.255.255 (2.8). ARP packets whose sender address is
  link-local go as link-layer broadcast (2.5): the host attaches its device with
  `net::attach_device<&linklocal::broadcast_link_local_arp>`, which rewrites such a
  frame's destination on the way out.
- **7. When to start and stop.** The host starts the agent when no lease has been bound
  for `web::link_local::after` (10 s by default: the client's DISCOVER at 0 s and its
  first retransmission at about 4 s have gone unanswered, with time left for a slow
  server's OFFER and the REQUEST and ACK; avahi-autoipd under dhclient waits for
  dhclient's 60 s timeout, longer than M1's boot-to-ready target) since the host started
  or the last lease was lost. The DHCP client keeps running throughout (1.9). When a
  lease is bound the agent stops, and the lease's configuration replaces the link-local
  one; the host's `address_changed()` hook runs after each change either way, so mDNS
  and NTP see the address they serve. The host part
  (`platforms/web-host/common/include/vtr/web_host/native_link_local.hpp`) tells a lease
  from its own address by the interface's address: one outside 169.254/16 is a lease. The
  stack has one probe series, which the DHCP client's probe of an acknowledged address
  and an agent's probe share, each through its own `net::probe_series`: the DHCP probe
  always starts its series (a lease is worth more than a link-local address), the agent
  waits while another's series runs or replaced its own and then probes the same
  candidate again from the start (`engine::interrupted`, not a conflict), and neither
  reads nor ends the other's verdict. A second series slot in the stack would have been
  simpler, but it is a field and code every image pays for; `probe_series` is paid only
  by an image with both probers (the UEFI host's `link_local_dhcp_host`).
- **8. Recovery by the BROADCAST flag.** A DHCP host type that declares
  `bool broadcast_replies()` (`dhcp::broadcast_host`) makes the client set the flag in
  what it sends while that returns true; the link-local host returns true while it holds
  no lease, and other hosts are unchanged. On UEFI that host is a type of its own
  (`uefi_host::link_local_dhcp_host`), not a member a macro adds to the shared one: the
  option set names it as its `dhcp_host` when it has `web::link_local`, `run_services`
  builds the machine and its DHCP client on it, and the link-local part `static_assert`s
  that its set's host is a `dhcp::broadcast_host`, so a mismatch fails to compile. The
  host's `finish_start` is instantiated for both host types in `src/host.cpp`; the image
  links the one its call names.

## Consequences
- Images without the option: no change (`footprint.py diff --symbols` on
  `hello_minimal`; the README records it). Images with it: the component, one task and
  its frame, and the transmit rewrite.
- A host that loses its link-local address to a conflict probes the next candidate;
  past MAX_CONFLICTS, one per minute, so a link with many hosts and no DHCP may take
  minutes to settle, as RFC 3927 expects.
- Revisit if a host with persistent storage appears: RFC 3927 2.1 lets it start from the
  address it used last.

## Evidence
- RFC 3927 sections 1.9, 2.1 to 2.8 and 9, read 2026-12-16.
- `dhcp::client::backoff` (`libraries/net/dhcp/include/vtr/dhcp/detail/dhcp_impl.hpp`):
  4 s initial retransmission doubling to 64 s, +/- 1 s.
- The stack-branch measurement above (`hello_minimal`, kvm-x86_64, 2026-12-16).
