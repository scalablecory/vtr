// Reporters (report.hpp) for the native stack and the DHCP client: the compositions that
// own addressing include this; the Linux sockets composition does not link either.
#pragma once

#include "report.hpp"

#include <vtr/dhcp/dhcp.hpp>
#include <vtr/net/stack.hpp>

namespace web_app::report {

template <class Emit>
void stack(Emit&& emit, const vtr::net::stack& st) {
  const auto& s = st.stats();
  // Frames, and drops by reason.
  const counter net[] = {{"rx_frames", s.rx_frames},
                         {"tx_frames", s.tx_frames},
                         {"rx_dropped", s.rx_dropped},
                         {"tx_dropped", s.tx_dropped},
                         {"no_buffer", s.no_buffer},
                         {"tcp_output_blocked", s.tcp_output_blocked},
                         {"device_errors", s.device_errors},
                         {"tcp_segments_refused", s.tcp_segments_refused},
                         {"path_mtu_lowered", s.path_mtu_lowered},
                         {"path_mtu_black_holes", s.path_mtu_black_holes},
                         {"path_mtu_clamped", s.path_mtu_clamped},
                         {"path_mtu_expired", s.path_mtu_expired},
                         {"bad_ip", s.bad_ip},
                         {"bad_tcp", s.bad_tcp},
                         {"bad_udp", s.bad_udp},
                         {"bad_options", s.bad_options},
                         {"unknown_protocol", s.unknown_protocol},
                         {"udp_no_port", s.udp_no_port},
                         {"udp_queue_drops", s.udp_queue_drops},
                         {"fragments_dropped", s.fragments_dropped},
                         {"reassembled", s.reassembled},
                         {"reassembly_timeouts", s.reassembly_timeouts},
                         {"arp_pending_dropped", s.arp_pending_dropped},
                         {"icmp_errors_sent", s.icmp_errors_sent},
                         {"icmp_errors_rate_limited", s.icmp_errors_rate_limited},
                         {"address_conflicts", s.address_conflicts}};
  emit("net", std::span<const counter>(net));
  const counter tcp[] = {vtr::telemetry::gauge("connections", st.connections_in_use()),
                         {"segments_in", s.tcp_segments_in},
                         {"segments_out", s.tcp_segments_out},
                         {"tso_frames", s.tso_frames},
                         {"retransmissions", s.tcp_retransmissions},
                         {"rto_expiries", s.tcp_rto_expiries},
                         {"fast_retransmits", s.tcp_fast_retransmits},
                         {"out_of_order", s.tcp_out_of_order},
                         {"ranges_dropped", s.tcp_ranges_dropped},
                         {"bad_segments", s.tcp_bad_segments},
                         {"closed", s.tcp_closed},
                         {"timed_out", s.tcp_timed_out},
                         {"reset_by_peer", s.tcp_reset_by_peer},
                         {"aborted", s.tcp_aborted},
                         {"resets_sent", s.tcp_resets_sent},
                         {"syn_dropped", s.tcp_syn_dropped},
                         {"syn_evicted", s.tcp_syn_evicted},
                         {"orphans_reset", s.tcp_orphans_reset},
                         {"challenge_acks_suppressed", s.challenge_acks_suppressed}};
  emit("tcp", std::span<const counter>(tcp));
}

template <class Emit>
void dhcp(Emit&& emit, const vtr::dhcp::client_stats& d) {
  const counter c[] = {
      {"discovers", d.discovers}, {"offers", d.offers},   {"requests", d.requests},
      {"acks", d.acks},           {"naks", d.naks},       {"declines", d.declines},
      {"renewals", d.renewals},   {"rebinds", d.rebinds}, {"expirations", d.expirations},
      {"ignored", d.ignored},     {"reboots", d.reboots}};
  emit("dhcp", std::span<const counter>(c));
}

} // namespace web_app::report
