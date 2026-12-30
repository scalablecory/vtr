// The native stack's counters (`stack::stats()`): frames, drops, ICMP, IPv4 options and
// reassembly, path MTU discovery and TCP, each counted where stack.hpp's sources say. Every
// field only grows while the stack lives.
#pragma once

#include <cstdint>

namespace vtr::net {

// One stack's counters, as `stack::stats()` returns them.
struct stack_stats {
  std::uint64_t tso_frames = 0; // of tx_frames, those the device cut (segmentation offload)
  std::uint64_t rx_frames = 0, tx_frames = 0, rx_dropped = 0, tx_dropped = 0, bad_ip = 0,
                bad_tcp = 0, bad_udp = 0, fragments_dropped = 0, arp_requests = 0, arp_replies = 0,
                arp_pending_dropped = 0, icmp_echo = 0, udp_queue_drops = 0, tcp_resets_sent = 0,
                tcp_syn_dropped = 0, no_buffer = 0;
  // TCP output held back for want of a frame or of device room (local backpressure: the
  // segment stays with the connection and is sent at the retry), and segments the device
  // refused that went back to their connection.
  std::uint64_t tcp_output_blocked = 0, tcp_segments_refused = 0;
  std::uint64_t device_errors = 0; // receive failures waited out (device_backoff())
  // Path MTU discovery: estimates lowered by ICMP "fragmentation needed" or by TCP
  // black-hole detection, ICMP that would have lowered one below 576 (clamped), and
  // estimates aged out (the interface MTU is tried again).
  std::uint64_t path_mtu_lowered = 0, path_mtu_black_holes = 0, path_mtu_clamped = 0,
                path_mtu_expired = 0;
  // IPv4 options and reassembly.
  std::uint64_t bad_options = 0, source_routed_dropped = 0, fragments_received = 0, reassembled = 0,
                reassembly_timeouts = 0, reassembly_overlaps = 0, reassembly_evictions = 0;
  // Datagrams sent in fragments, their fragments, and those lost for want of a frame.
  std::uint64_t datagrams_fragmented = 0, fragments_sent = 0, fragmentation_failures = 0;
  // Static routes given past the table's size (set_routes).
  std::uint64_t routes_dropped = 0;
  // ICMP.
  std::uint64_t icmp_errors_sent = 0, icmp_errors_rate_limited = 0, icmp_errors_received = 0,
                icmp_errors_ignored = 0, udp_no_port = 0, unknown_protocol = 0;
  // For a new connection that found no place: unaccepted connections evicted, half-open or
  // waiting for accept() (decisions 0022 and 0064), and closed ones reset whose peer stopped
  // acknowledging (decision 0064). Challenge ACK throttling (RFC 5961 7).
  std::uint64_t tcp_syn_evicted = 0, tcp_orphans_reset = 0, challenge_acks_suppressed = 0;
  // SYN cookies sent, and ACKs that returned a valid one (a connection made from it).
  std::uint64_t tcp_syn_cookies_sent = 0, tcp_syn_cookies_accepted = 0;
  // IGMP and ARP address defense (RFC 5227 2.4).
  std::uint64_t igmp_reports = 0, igmp_leaves = 0, address_defended = 0, address_conflicts = 0;
  // TCP, summed over every connection (closed ones and those in use when read).
  std::uint64_t tcp_segments_in = 0, tcp_segments_out = 0, tcp_retransmissions = 0,
                tcp_rto_expiries = 0, tcp_fast_retransmits = 0, tcp_out_of_order = 0,
                tcp_ranges_dropped = 0, // out-of-order data forgotten (a range set was full)
      tcp_bad_segments = 0, tcp_keepalive_probes = 0,
                tcp_direct_bytes = 0; // received straight into a waiting reader's lease
  // Connection slots released, and of those: timed out (retransmission or keep-alive),
  // reset or refused by the peer, aborted by us. The rest closed in order (orphans dropped
  // after FIN-WAIT-2 and SYN backlog evictions among them).
  std::uint64_t tcp_closed = 0, tcp_timed_out = 0, tcp_reset_by_peer = 0, tcp_aborted = 0;
};

} // namespace vtr::net
