// A connection's options, `config` (tcp::connection::reset()). Included by <vtr/tcp/tcp.hpp>,
// which defines the build's feature macros and names the ABI namespace it lives in.
#pragma once

#include <cstdint>
#include <vtr/io/receive_window.hpp>
#include <vtr/time/time.hpp>

namespace vtr::tcp {
inline namespace VTR_TCP_ABI {

// What one connection does where the RFCs leave a choice. The defaults suit a server.
struct config {
  std::uint16_t mss = 1460; // what we advertise and the most we send
  // The smallest peer MSS we honor: a smaller option is raised to this, so a peer cannot
  // make us send a response one byte per segment and hold a connection slot for minutes
  // (the low-MSS resource exhaustion of CVE-2019-11479; Linux's tcp_min_snd_mss is 48).
  std::uint16_t min_mss = 64;
  // Initial congestion window in segments: 10 per RFC 6928 (as Linux), above RFC 5681's
  // bound of 2 to 4 (decision 0022); set 4 or fewer for RFC 5681 alone. After a lost SYN
  // or SYN-ACK it is one segment (RFC 5681 3.1).
  std::uint32_t initial_window = 10;
  time::duration rto_initial = time::seconds(1);
  time::duration rto_min = time::milliseconds(200);
  time::duration rto_max = time::seconds(60);
  unsigned max_retransmissions = 12;
  // 7 retransmissions with a 1 s initial RTO keep trying a SYN for about 183 s: RFC 9293
  // MUST-23 asks for at least 3 minutes (Linux's 6 give up after about 127 s).
  unsigned max_syn_retransmissions = 7;
  time::duration time_wait = time::seconds(60); // 2 MSL
  // How long an orphaned connection (the application has closed it: orphan()) may wait in
  // FIN-WAIT-2 for the peer's FIN before it is dropped silently. RFC 9293 sets no limit,
  // but without one a peer that never closes holds the slot forever (Linux's
  // tcp_fin_timeout, also 60 s by default, RFC 9293 3.10.7 note).
  time::duration orphan_fin_timeout = time::seconds(60);
  time::duration persist_min = time::milliseconds(500);
  // `false` turns Nagle's algorithm on: a short segment then waits while data is
  // unacknowledged (RFC 1122 4.2.3.4). What to hold is otherwise the writer's to say
  // (write()'s `more`), who knows whether more follows.
  bool nodelay = true;
  // Delayed ACKs (RFC 1122 4.2.3.2) unless `quickack`: at most `delayed_ack` late, and an
  // ACK for at least every second full-sized segment.
  bool quickack = false;
  // The most that a peer may send before the reader has taken it, in bytes: the window begins at
  // 64 KiB and follows what is read in a round trip (io::receive_window), and what nobody has
  // read takes memory. Our SYN has to choose the steps in which windows can be told: as small as
  // this size allows. So the default, nearly 64 MiB in steps of 1 KiB, holds one connection to
  // 3.5 Gbit/s over 150 ms. TCP allows io::receive_window::most, but in steps of 16 KiB: nothing
  // is told of less, and where the window closes the edge may seem to go back by nearly as much.
  std::uint32_t largest_window = std::uint32_t{65535} << 10;
  // 40 ms (Linux's minimum), well under `rto_min`: a 200 ms delay would let a peer with a
  // 200 ms RTO floor time out on a lone tail segment before our ACK leaves.
  time::duration delayed_ack = time::milliseconds(40);
  // Window scaling is offered on SYNs and used if the peer offers it too (RFC 7323). Without
  // it no window is over 65,535 bytes.
  bool window_scaling = true;
#if VTR_TCP_TIMESTAMPS
  bool timestamps = true; // offer and accept the timestamps option (RFC 7323)
  // A window above 64 KiB only with timestamps (PAWS): set for peers off the local link,
  // where a scaled window lets the sequence space wrap within a segment's lifetime. The
  // shift is still negotiated; without timestamps the window stays at 65535 bytes, told in
  // the shift's steps (64512 by default).
  bool scaled_window_needs_timestamps = false;
#endif
#if VTR_TCP_SACK
  bool sack = true; // offer and accept selective acknowledgment (RFC 2018)
#endif
#if VTR_TCP_RACK
  // RACK-TLP (RFC 8985) on SACK connections: time-based loss detection and tail loss
  // probes, beside RFC 6675's IsLost.
  bool rack = true;
#endif
#if VTR_TCP_ECN
  // ECN (RFC 3168): `accept` uses it when a peer's SYN asks (Linux's default), `request`
  // also asks on our SYN, `off` neither.
  enum class ecn_use : std::uint8_t { off, accept, request };
  ecn_use ecn = ecn_use::accept;
#endif
  // Keep-alive (RFC 9293 3.8.4): off by default; when on, probes after `keepalive_idle`
  // without receiving anything, every `keepalive_interval`, and aborts (timed_out, with a
  // reset) after `keepalive_probes` probes sent and unanswered. Only while nothing is
  // unacknowledged or waits to be sent, whose own timers decide otherwise, and in the
  // half-closed states too (CLOSE-WAIT, FIN-WAIT-2; an orphan's FIN-WAIT-2 has
  // `orphan_fin_timeout` instead).
  bool keepalive = false;
  time::duration keepalive_idle = time::seconds(7200);
  time::duration keepalive_interval = time::seconds(75);
  unsigned keepalive_probes = 9;
  // Path MTU black holes (RFC 4821 2, RFC 2923 2.1): after this many retransmission
  // timeouts in a row with full-sized segments outstanding, the connection sends 536-byte
  // segments (the IPv4 576-byte minimum MTU) and reports it (take_mss_reduction()).
  unsigned black_hole_timeouts = 2;
#if VTR_TCP_PACING
  // Pacing, in a build with VTR_TCP_PACING (decision 0042): new data goes at
  // `pacing_ss_percent` of cwnd / SRTT in slow start and `pacing_ca_percent` after
  // (Linux's 200 and 120), not as a burst; on unless turned off per connection. Fast and
  // RACK retransmissions, ACKs and window probes are not paced, nor anything before an
  // RTT sample; go-back-N after a timeout is.
  bool pacing = true;
  unsigned pacing_ss_percent = 200, pacing_ca_percent = 120;
#endif
};

} // namespace VTR_TCP_ABI
} // namespace vtr::tcp
