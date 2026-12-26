// The native stack's IPv6 state (decision 0043): addresses, the neighbor cache, routers,
// on-link prefixes, frames waiting for resolution, MLD groups and path MTUs. A stack's
// table run holds it only when its protocols include IPv6 (stack_protocols::ipv6); the
// stack reaches it through a hook, so an IPv4-only stack has none of it.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/buffer/lease.hpp>
#include <vtr/io/address.hpp>
#include <vtr/ip/reassembly.hpp>
#include <vtr/net/stack_reports.hpp>
#include <vtr/random/siphash.hpp>
#include <vtr/time/time.hpp>

namespace vtr::net::v6 {

// An address of the interface (RFC 4862 5.4: tentative until Duplicate Address Detection
// passes; deprecated past its preferred lifetime, removed past its valid lifetime).
enum class address_state : std::uint8_t { unused, tentative, preferred, deprecated, duplicate };
struct address_slot {
  io::ipv6_address address{};
  std::uint8_t prefix_length = 64;
  address_state state = address_state::unused;
  bool autoconfigured = false; // from a router advertisement's prefix (SLAAC)
  std::uint8_t dad_left = 0;   // neighbor solicitations still to send
  // From an RFC 7217 identifier (the link-local address and SLAAC's): its DAD_Counter, the
  // retries after a duplicate (RFC 7217 6).
  bool stable = false;
  std::uint8_t dad_counter = 0;
  time::instant dad_at = time::instant::max();          // the next DAD step
  time::instant preferred_until = time::instant::max(); // max(): forever
  time::instant valid_until = time::instant::max();
  // The Nonce option of this address's DAD solicitations (RFC 7527 4.1): one coming back
  // is our own, looped back by the link, not another node's.
  std::uint64_t nonce = 0;
  [[nodiscard]] bool usable() const noexcept {
    return state == address_state::preferred || state == address_state::deprecated;
  }
};

// Neighbor reachability (RFC 4861 7.3.2).
enum class nud : std::uint8_t { unused, incomplete, reachable, stale, delay, probe };
struct neighbor {
  io::ipv6_address ip{};
  io::mac_address mac{};
  nud state = nud::unused;
  bool router = false;
  std::uint8_t probes = 0;                    // solicitations sent in this state
  time::instant timer = time::instant::max(); // the state's next step
  time::instant used{};                       // last use, for eviction
};

struct router {
  io::ipv6_address ip{};
  time::instant until{}; // lifetime end; an unused entry has a zero address
};
struct prefix {
  io::ipv6_address prefix{};
  std::uint8_t length = 0; // 0: unused
  time::instant until = time::instant::max();
};
struct pending_frame {
  vtr::lease frame; // a complete Ethernet frame missing only its destination MAC
  io::ipv6_address next_hop{};
  std::uint32_t seq = 0; // queued order: the oldest goes first on overflow (7.2.2)
};
// A group the interface listens to (MLDv2, RFC 3810): solicited-node groups of our
// addresses and those the application joined, counted.
struct group {
  io::ipv6_address group{};
  std::uint8_t refs = 0;         // 0: unused
  std::uint8_t app_refs = 0;     // of `refs`, the application's joins (join_group6)
  std::uint8_t reports_left = 0; // unsolicited reports still to send (Robustness Variable)
  time::instant report_at = time::instant::max();
  bool leaving = false; // a state-change report for leaving is pending
  // A pending answer to a query for this group (RFC 3810 6.2, the Multicast Address
  // Timer); `query_sources`: it answers the sources in state::query_sources (rule 3, 5).
  bool query_sources = false;
  time::instant query_at = time::instant::max();
};
// The queried sources of a pending answer to a Multicast Address and Source Specific Query
// (RFC 3810 6.2 rules 3, 5). One group at a time has them; another group's, or more than
// fit, make that answer the group's full current state.
inline constexpr std::size_t query_source_capacity = 8;
// A path MTU estimate below the link's (Packet Too Big, RFC 8201), or a redirect (RFC
// 4861 8.3): the destination cache's entries this stack keeps.
struct destination {
  io::ipv6_address dst{};
  std::uint16_t mtu = 0;                          // 0: the link MTU
  io::ipv6_address redirect{};                    // a better first hop; any(): none
  io::ipv6_address redirected_by{};               // the router whose redirect it was
  time::instant expires = time::instant::max();   // when the entry was made (eviction order)
  time::instant mtu_until = time::instant::max(); // the estimate ages out (RFC 8201 4)
  [[nodiscard]] bool in_use() const noexcept { return mtu != 0 || !redirect.is_any(); }
};
// The addresses of a UDP socket's last ICMPv6 error, indexed like the stack's UDP slots
// (the slot's udp_error keeps the rest).
struct udp_error_addrs {
  io::ipv6_address destination{}, reporter{};
};

struct stats {
  std::uint64_t received = 0, sent = 0, bad_packets = 0, not_for_us = 0, bad_icmp = 0,
                nd_invalid = 0, neighbor_solicitations_sent = 0, neighbor_advertisements_sent = 0,
                router_solicitations_sent = 0, router_advertisements = 0, redirects = 0,
                dad_duplicates = 0, address_conflicts = 0, echo_replies = 0, mld_reports = 0,
                mld_queries = 0, no_route = 0, resolution_failures = 0, pending_dropped = 0,
                neighbors_evicted = 0, prefixes_ignored = 0, parameter_problems = 0,
                unknown_next_header = 0, fragments_dropped = 0, packet_too_big = 0,
                errors_received = 0, errors_sent = 0, errors_rate_limited = 0, bad_udp = 0,
                udp_no_port = 0, errors_ignored = 0, path_mtu_lowered = 0, path_mtu_clamped = 0,
                path_mtu_expired = 0, datagrams_fragmented = 0, fragments_sent = 0,
                fragmentation_failures = 0, fragments_received = 0, reassembled = 0,
                reassembly_timeouts = 0, reassembly_overlaps = 0, reassembly_evictions = 0,
                address_unreachable = 0, // queued packets whose next hop never answered
      // source-specific queries answered with the full state (no room, 6.2)
      mld_query_sources_dropped = 0;
  // Group joins refused for want of an entry (join_group6 false, or an address not added),
  // our own DAD solicitations heard back from the link (RFC 7527), destination cache
  // entries (path MTU estimates, redirects) evicted for want of room, datagrams not sent
  // because their fragments would not all fit in the resolution queue, and packets from
  // the loopback address, or TCP and UDP from the unspecified one (RFC 4291 2.5.2, 2.5.3).
  std::uint64_t groups_full = 0, dad_looped_back = 0, destinations_evicted = 0,
                fragments_unqueued = 0, bad_source = 0;
};

// A packet being reassembled (RFC 8200 4.5): fragments are told apart by source,
// destination and identification. The lease holds 48 bytes of room (an IPv6 and a fragment
// header, to rebuild the packet or quote the first fragment), then the fragmentable part.
struct reasm_slot {
  vtr::lease buf;
  io::ipv6_address source{}, destination{};
  std::uint32_t id = 0;
  std::uint8_t next_header = 0;   // the first fragment's fragment header's
  std::uint16_t first_length = 0; // the first fragment's data, for the time exceeded quote
  time::instant deadline = time::instant::max();
  ip::fragment_tracker tracker{};
  // Discarded for overlapping or inconsistent fragments: the buffer is gone, the key stays
  // until the deadline so the packet's later fragments are dropped too (RFC 5722 4).
  bool abandoned = false;
  [[nodiscard]] bool in_use() const noexcept { return !buf.empty() || abandoned; }
};
inline constexpr std::size_t reasm_room = 48;

// Protocol constants (RFC 4861 10, RFC 4862, RFC 3810 9).
inline constexpr time::duration max_rtr_solicitation_delay = time::seconds(1);
inline constexpr time::duration rtr_solicitation_interval = time::seconds(4);
inline constexpr unsigned max_rtr_solicitations = 3;
inline constexpr unsigned max_multicast_solicit = 3, max_unicast_solicit = 3;
inline constexpr time::duration delay_first_probe = time::seconds(5);
inline constexpr std::uint32_t reachable_time_ms = 30000, retrans_timer_ms = 1000;
// ReachableTime is drawn again this often even when its base does not change (6.3.2:
// "at least every few hours").
inline constexpr time::duration reachable_redraw = time::seconds(2 * 3600);
inline constexpr unsigned mld_robustness = 2;
inline constexpr time::duration mld_unsolicited_interval = time::seconds(1);
inline constexpr time::duration two_hours = time::seconds(7200); // RFC 4862 5.5.3 (e)
// RFC 7217 6: after a duplicate, at most this many new identifiers (the next DAD_Counter),
// each after a random delay of up to IDGEN_DELAY.
inline constexpr std::uint8_t idgen_retries = 3;
inline constexpr std::uint32_t idgen_delay_ms = 1000;
// A lowered path MTU estimate is tried again after this (RFC 8201 4 and 5.3: at least five
// minutes, ten recommended).
inline constexpr time::duration path_mtu_age = time::seconds(600);
// Fragments of a packet not completed in this time are discarded (RFC 8200 4.5).
inline constexpr time::duration reassembly_timeout = time::seconds(60);

// Everything else the IPv6 side keeps, besides the tables.
struct state {
  random::key iid_key{0, 0};   // RFC 7217 interface identifiers (ipv6_config::stable_secret)
  std::uint8_t hop_limit = 64; // Cur Hop Limit, from router advertisements
  std::uint32_t base_reachable_ms = reachable_time_ms;
  std::uint32_t reachable_ms = reachable_time_ms; // randomized from the base (6.3.2)
  std::uint32_t retrans_ms = retrans_timer_ms;
  time::instant reachable_until = time::instant::max(); // when ReachableTime is drawn again
  std::uint16_t link_mtu = 0; // from an RA's MTU option; 0: the interface MTU
  bool started = false;
  // The last router advertisement's Managed and Other flags (RFC 4861 4.2): DHCPv6 for
  // addresses, or for other configuration only (RFC 8415 18.2).
  bool ra_seen = false, ra_managed = false, ra_other = false;
  void (*flags_hook)(void* ctx) noexcept = nullptr; // called when they change
  void* flags_ctx = nullptr;
  const ipv6_events* events = nullptr; // stack::set_ipv6_events; null: nobody is told
  void* events_ctx = nullptr;
  std::uint8_t rs_left = 0;
  std::uint8_t router_next = 0;  // where the round robin over routers starts (6.3.6)
  std::uint32_t pending_seq = 0; // the next queued frame's order
  time::instant rs_at = time::instant::max();
  time::instant general_report_at = time::instant::max(); // answer to a general query
  time::instant v1_querier_until{};                       // MLDv1 compatibility (RFC 3810 8)
  bool v1_mode = false; // Host Compatibility Mode is MLDv1 (8.2.1)
  // From the last MLDv2 query (5.1.8, 5.1.9): for the Older Version Querier Present
  // Timeout (9.12).
  std::uint8_t mld_robustness = 2;
  std::uint32_t mld_query_interval_s = 125;
  // The sources of the one group whose pending answer has query_sources set.
  io::ipv6_address query_sources[query_source_capacity]{};
  std::uint8_t query_source_count = 0;
  // Fragment identifications (RFC 7739 5.1: unpredictable): a keyed hash of the destination
  // and a counter.
  random::key frag_key{0, 0};
  std::uint32_t frag_id = 0;
  // Flow labels (RFC 6437 3): a keyed hash of each flow's 5-tuple (stack::flow_label6).
  random::key flow_key{0, 0};
  stats st;
};

// What one who watches the stack's cable keeps for it between the calls of look_at_link and
// ask_routers_again, which alone change it.
struct link_watch {
  bool out = false;           // as of the last look
  std::uint64_t asked = 0;    // router solicitations sent, as of the last look
  std::uint64_t asked_in = 0; // those of them before the cable was last put in
  time::instant asked_at{};   // the look that saw the last one, so not before it was sent
  // When what the routers told ends unless they repeat it (none: `known_until` is 0), how long it
  // has at each return of the cable, and the first end that a router had given to any of it.
  time::instant known_until{}, told_until{};
  time::duration known_for{};
};

// The IPv6 addresses of a TCP connection, in its slot's chunk after the slots (the slot
// keeps only the ports; decision 0043; stack::addrs6).
struct conn_addrs {
  io::ipv6_address local{}, remote{};
  std::uint32_t flow_label = 0; // its packets' (RFC 6437 3), fixed when it is set up
};

// What the stack sees of it: the tables and the state, in the stack's table run, sized by
// stack_limits (stack_tables.cpp): `pending` has a place for each neighbor entry
// that may be resolving (RFC 4861 7.2.2: at least one packet each) and never fewer than
// four; `groups` an entry for each address's solicited-node group and `ipv6_groups` for
// the application's; `udp_errors` as many as the stack's UDP slots.
struct view {
  std::span<address_slot> addresses;
  std::span<neighbor> neighbors;
  std::span<router> routers;
  std::span<prefix> prefixes;
  std::span<pending_frame> pending;
  std::span<group> groups;
  std::span<destination> destinations;
  std::span<udp_error_addrs> udp_errors;
  std::span<reasm_slot> reasm;
  state* s = nullptr;
};

} // namespace vtr::net::v6
