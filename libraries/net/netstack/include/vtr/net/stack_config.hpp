// The native stack's configuration (stack.hpp): the run-time settings (`stack_config`), the
// protocols a composition links (`stack_protocols`, compile time), its table sizes
// (`stack_limits`, run time) and IPv6's own configuration (`ipv6_config`).
#pragma once

#include <cstddef>
#include <cstdint>
#include <vtr/ethernet/ethernet.hpp>
#include <vtr/ip/ipv4.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/random/generator.hpp>
#include <vtr/tcp/tcp.hpp>
#include <vtr/time/time.hpp>

namespace vtr::net {

// A send ring, and each buffer that received bytes lie in.
inline constexpr std::uint32_t default_tcp_buffer = 16 * 1024;

// What one interface's stack is built with: its secret, addresses and protocol settings.
struct stack_config {
  // The stack's secret, from the platform entropy source. It keys TCP initial sequence
  // numbers (RFC 6528), ephemeral port selection (RFC 6056 algorithm 3), table hashing, SYN
  // cookies, IPv6 flow labels (RFC 6437) and the generator of randomized protocol delays,
  // each under its own derived subkey. random::key has no default: leaving this out of a
  // designated initializer does not compile.
  random::key secret;
  io::mac_address mac{};
  ip::interface_config ip{}; // may start unconfigured (DHCP)
  // Its `largest_window` bounds what a connection receives ahead of its reader: 64 KiB at
  // first, and by default nearly 64 MiB for one that reads as fast as that needs.
  tcp::config tcp{};
  std::uint32_t tcp_tx_buffer = default_tcp_buffer; // the most copied and not acknowledged
  bool verify_checksums = true;
  // IP header fields of what the stack sends (RFC 1122 3.2.1.7: the TTL is configurable;
  // RFC 9293 MUST-48: the application chooses the Diffserv field, passed unchanged).
  // Multicast and IGMP go out with TTL 1 (RFC 1112 6.1, RFC 2236 2) unless the socket
  // sets its own (mDNS sets 255, RFC 6762 11).
  std::uint8_t ttl = 64;
  std::uint8_t tos = 0; // DSCP and ECN bits of TCP and UDP datagrams
  // Challenge ACKs (RFC 5961) across all connections: at most this many in each
  // `challenge_ack_window` (below).
  unsigned challenge_acks_per_window = 10;
  // ICMP errors we generate (port and protocol unreachable, reassembly time exceeded) are
  // limited by a token bucket (decision 0022).
  unsigned icmp_errors_per_second = 10;
  unsigned icmp_error_burst = 10;
  // The next four bytes sit in what was padding before `neighbors` (8-byte aligned): the
  // configuration is no larger for them (netstack_test "the configuration's small fields
  // sit in padding" checks it on 64-bit targets).
  // SYN cookies (RFC 4987 3.6): a SYN that finds no free connection slot is answered
  // without state instead of evicting the oldest half-open connection; the ACK that
  // returns a valid cookie (within two minutes) takes a slot then. Off: eviction alone
  // (decision 0022).
  bool syn_cookies = true;
  // Neighbor solicitations duplicate address detection sends for each IPv6 address
  // (DupAddrDetectTransmits, RFC 4862 5.1); 0 turns detection off: an address is usable as
  // soon as it is added.
  std::uint8_t ipv6_dad_transmits = 1;
  // Per-core stacks sharing one address (net/steering.hpp): this stack is share
  // `flow_share` of `flow_shares` and takes only ephemeral ports p with
  // p % flow_shares == flow_share, so the replies to what it opens are steered back to it.
  // One share (the default): every ephemeral port.
  std::uint8_t flow_share = 0, flow_shares = 1;
  // Neighbor (ARP) cache: how long an entry is reachable, the request interval and how
  // many requests before giving up (RFC 1122 2.3.2.1: the timeout is configurable).
  ethernet::neighbor_cache<16>::config neighbors{};
  time::duration challenge_ack_window = time::seconds(1);
  // Fragments of one datagram must all arrive within this time (decision 0022).
  time::duration reassembly_timeout = time::seconds(30);
  // How long a connection the application has closed may take to deliver its data and FIN
  // (decision 0065): past it, the application's ABORT (RFC 9293 3.10.5), carried out when
  // a full table needs the slot. max(): none (decision 0064's silent peers only).
  time::duration tcp_orphan_drain_limit = time::duration::max();
};

// The pools a stack with TCP leases each connection's buffers from (decisions 0113 item 8 and
// 0297), `paged_buffer_pool`s over the page source, so memory follows the traffic:
// - from `rx` buffers for what came and is not read, as many as it fills (tcp's
//   receive_buffer), and given back as it is read. What comes while a read waits goes to the
//   reader's lease, and takes none. A quiet connection holds none;
// - from `tx` a send buffer of tcp_tx_buffer bytes from the first byte that a write copies
//   until all that was copied is acknowledged, or the connection has ended. A connection that
//   has nothing to send holds none, nor does a lent write (write_owned of over a segment).
// Without memory the program ends (decision 0295). Both pools must outlive the stack. A buffer
// of `rx` may have any size over its 32 bytes of bookkeeping; one of `tx` has tcp_tx_buffer
// bytes at least (asserted). None (`{}`) for a stack without TCP.
struct tcp_pools {
  tcp_pools() noexcept = default;
  tcp_pools(buffer_pool& receive, buffer_pool& send) noexcept : rx(&receive), tx(&send) {}
  buffer_pool* rx = nullptr;
  buffer_pool* tx = nullptr;
};

// The protocols a stack links, chosen at compile time (`protocol_stack<P>`; decision 0113
// item 15). The stack reaches TCP, IPv4 reassembly and IPv6 only through hooks the
// protocol_stack picks from these, so a composition without one links none of its code
// (with section GC, as every vtr build links: footprint-gated by `netstack_udp_only`).
// IGMP's code is linked by a call of join_group, whatever these say.
struct stack_protocols {
  bool tcp = true;
  bool reassembly = true; // IPv4 reassembly
  bool ipv6 = false;      // IPv6 (decision 0043): its tables, code and its own reassembly
};

// Table sizes of a stack, run-time values given to its constructor (decision 0113 item 15):
// the tables are one run the stack takes from its page source when it is built, so a
// composition pays for the entries it asks for. A count of a protocol the stack does not
// link (stack_protocols) is taken as 0; a protocol it links needs entries (the
// constructor's invalid_argument names the checks). A zero `listeners`, `udp_sockets`,
// `arp_pending`, `path_mtus`, `groups` or `routes` leaves that table out (no listeners in
// a client; no groups: join_group refuses).
struct stack_limits {
  // TCP connection slots, 1 to 2^31 - 1 with TCP: the run holds about 31 to 47 bytes each,
  // the slots come in chunks as connections open (slot_chunks.hpp). All listeners share them:
  // those that wait at one whose program doesn't accept give way only to a client or an open
  // that finds none free.
  std::size_t connections = 32;
  std::size_t listeners = 8;    // TCP listening ports (at most 2^31 - 1)
  std::size_t udp_sockets = 16; // at most 2^32 - 2
  std::size_t arp_pending = 16; // frames waiting for address resolution
  std::size_t reassembly = 4;   // IPv4 datagrams being reassembled at once; 1 or more with it
  std::size_t path_mtus = 8;    // destinations with a path MTU estimate (RFC 1191)
  std::size_t groups = 4;       // multicast groups joined at once
  std::size_t routes = 4;       // static routes besides the gateway (DHCP option 121)
  // IPv6 (decision 0043): interface addresses, the link-local one among them (1 to 16).
  // Neighbor cache entries (1 or more), and IPv6 groups the application may join at once
  // (join_group6 refuses more; at most 64); the addresses' solicited-node groups have
  // entries of their own.
  std::size_t ipv6_addresses = 0;
  std::size_t ipv6_neighbors = 8;
  std::size_t ipv6_groups = 4;
  // IPv6 packets being reassembled at once (leases from ipv6_config::reassembly, which
  // serves IPv4 too); at least 1 with IPv6 (RFC 8200 5: a node MUST reassemble).
  std::size_t ipv6_reassembly = 2;
  // The default router list (1 to 255), the on-link prefix list (RFC 4861 5.1; more are
  // counted in `prefixes_ignored`) and the destination cache entries kept: path MTU
  // estimates and redirects (the oldest is evicted, counted in `destinations_evicted`);
  // 1 or more each.
  std::size_t ipv6_routers = 2;
  std::size_t ipv6_prefixes = 4;
  std::size_t ipv6_destinations = 8;
};

// The protocols a composition whose limits are constants links: TCP with connections,
// IPv4 reassembly with reassembly slots, IPv6 with IPv6 addresses.
constexpr stack_protocols protocols_of(const stack_limits& limits) noexcept {
  return {.tcp = limits.connections > 0,
          .reassembly = limits.reassembly > 0,
          .ipv6 = limits.ipv6_addresses > 0};
}

// IPv6's own configuration (decision 0043), given to the constructor of a protocol_stack
// that links IPv6, and only to that one.
struct ipv6_config {
  // RFC 7217 5's secret_key: keys the stable interface identifiers, so the link-local and
  // SLAAC addresses are the same after a restart only if this is. Generate it once from the
  // platform entropy source and keep it (RFC 7217 5: set at installation, not per boot); it
  // is not the per-boot stack_config::secret. random::key has no default: leaving it out of
  // a designated initializer does not compile.
  random::key stable_secret;
  // Reassembly (RFC 8200 5: a node MUST accept a 1500-octet packet after reassembly): its
  // leases hold the packets being put together, each at least 1548 bytes (1500 and room
  // for the headers; checked at construction), and serve IPv4's reassembly too
  // (stack::enable_reassembly). A reference: an IPv6 stack without one does not compile.
  buffer_pool& reassembly;
};
// The smallest reassembly lease an IPv6 stack takes: 1500 octets reassembled (RFC 8200 5).
inline constexpr std::uint32_t ipv6_min_reassembly_lease = 1548;

} // namespace vtr::net
