// A connection's counters, `connection_stats` (tcp::connection::stats()). Included by
// <vtr/tcp/tcp.hpp>, which defines the build's feature macros and names the ABI namespace it
// lives in.
#pragma once

#include <cstdint>
#include <vtr/time/time.hpp>

namespace vtr::tcp {
inline namespace VTR_TCP_ABI {

// What a connection counted since it began, and its smoothed RTT and RTO now.
struct connection_stats {
  std::uint64_t segments_in = 0, segments_out = 0, retransmissions = 0, timeouts = 0,
                fast_retransmits = 0, dup_acks = 0, out_of_order = 0, bad_segments = 0,
                challenge_acks = 0, challenge_acks_suppressed = 0, window_probes = 0,
                delayed_acks = 0, nagle_holds = 0, keepalive_probes = 0, urgent_marks = 0,
                direct_bytes = 0,   // received bytes that went to an offered sink, not the ring
      not_sent = 0;                 // segments the host failed to transmit, taken back
                                    // (not_sent())
  std::uint64_t ranges_dropped = 0; // out-of-order data forgotten: the range set was full
  std::uint64_t mss_decreases = 0;  // the path MTU lowered the MSS (ICMP or black hole)
  std::uint64_t black_holes = 0;    // of those, by black-hole detection
  // The counters of per-build features exist only in builds that have them (decision
  // 0042).
#if VTR_TCP_PACING
  std::uint64_t pacing_holds = 0; // new data held for the pacing timer (config::pacing)
#endif
#if VTR_TCP_TIMESTAMPS
  std::uint64_t paws_rejected = 0; // segments older than TS.Recent (RFC 7323 5.3)
  std::uint64_t ts_missing = 0;    // segments without timestamps once negotiated, dropped
#endif
#if VTR_TCP_SACK
  std::uint64_t sack_retransmissions = 0; // holes past the first retransmitted from SACK
  std::uint64_t sack_cleared = 0;         // scoreboards cleared by a timeout (RFC 2018 8)
#endif
#if VTR_TCP_ECN
  std::uint64_t ecn_ce_received = 0; // segments that arrived marked CE (RFC 3168)
  std::uint64_t ecn_reductions = 0;  // congestion windows cut for an ECE
#endif
#if VTR_TCP_RACK
  std::uint64_t rack_recoveries = 0;           // recoveries RACK started (not 3 duplicate ACKs)
  std::uint64_t rack_lost_retransmissions = 0; // holes resent again: RACK found the
                                               // retransmission lost
  std::uint64_t tlp_probes = 0;                // tail loss probes sent (RFC 8985 7)
  std::uint64_t tlp_recoveries = 0;            // losses a probe repaired (RFC 8985 7.4)
#endif
  time::duration srtt{}, rto{};
};

} // namespace VTR_TCP_ABI
} // namespace vtr::tcp
