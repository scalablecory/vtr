// How a host fills /metrics (decision 0116 amendment A1, <vtr/web/metrics.hpp>): each host with
// web::metrics sets the host view's metrics hook to a function of its own (`metrics_of`, which
// reads its counters where they live), and that calls these for the objects it has a source for.
// Each takes its counters by any type with their members' names (http::server_stats,
// web::router_stats, web_host::https_stats, web_host::h3_service, net::stack_stats,
// dhcp::client_stats, mdns::responder_stats), and fills `Metrics` (web::server_metrics), so this
// header names none of their libraries and the hosts include it before <vtr/web/metrics.hpp>
// defines the document. Called only by a host with the option: a program without it has none of
// this.
#pragma once

#include <vtr/time/time.hpp>

namespace vtr::web_host {

// `uptime_s` from `up`, `http` from the HTTP server's counters (`server`) and `routes` from
// the router's (`router`): what every host has.
template <class Metrics, class Server, class Router>
void fill_http(Metrics& out, time::duration up, const Server& server,
               const Router& router) noexcept {
  out.uptime_s = static_cast<double>(up.ns) / 1e9;
  out.http = {.connections = server.connections,
              .active = server.active,
              .refused = server.rejected_connections,
              .requests = server.requests,
              .bad_requests = server.bad_requests,
              .timeouts = server.timeouts,
              .handler_failures = server.handler_failures,
              .no_buffer = server.no_buffer,
              .arena_refusals = server.arena_refusals};
  out.routes = {.not_found = router.not_found,
                .method_not_allowed = router.method_not_allowed,
                .not_acceptable = router.not_acceptable,
                .bad_request = router.bad_request,
                .refused = router.refused,
                .failures = router.failures};
}

// `tls` from the HTTPS part's counters (web_host::https_stats).
template <class Metrics, class Tls>
void fill_tls(Metrics& out, const Tls& tls) noexcept {
  out.tls.emplace();
  out.tls->handshakes = tls.handshakes;
  out.tls->failures = tls.handshake_failures;
  out.tls->slot_refusals = tls.slot_refusals;
}

// `h3` and the HTTP/3 row's `bad_requests` from HTTP/3's service (web_host::h3_service:
// its server's, driver's and slots' counters; amendment A6). After fill_requests, whose row
// it completes.
template <class Metrics, class Service>
void fill_h3(Metrics& out, const Service& service) noexcept {
  const auto& server = service.stats();
  if (out.requests)
    out.requests->http3.bad_requests = server.protocol_answers;
  out.h3.emplace();
  out.h3->connections = server.connections;
  out.h3->refused_connections = server.refused_connections;
  out.h3->refused_requests = server.refused_requests;
  out.h3->slot_refusals = service.slot_refusals();
  out.h3->no_datagram_buffer = service.driver_stats().no_buffer;
}

// `ip` and `tcp` from the native stack's counters (net::stack_stats).
template <class Metrics, class Stack>
void fill_stack(Metrics& out, const Stack& stack) noexcept {
  out.ip.emplace();
  out.ip->rx_frames = stack.rx_frames;
  out.ip->tx_frames = stack.tx_frames;
  out.ip->rx_dropped = stack.rx_dropped;
  out.ip->tx_dropped = stack.tx_dropped;
  out.ip->bad_ip = stack.bad_ip;
  out.ip->fragments_dropped = stack.fragments_dropped;
  out.ip->icmp_echo = stack.icmp_echo;
  out.tcp.emplace();
  out.tcp->segments_in = stack.tcp_segments_in;
  out.tcp->segments_out = stack.tcp_segments_out;
  out.tcp->retransmissions = stack.tcp_retransmissions;
  out.tcp->resets_sent = stack.tcp_resets_sent;
  out.tcp->closed = stack.tcp_closed;
  out.tcp->timed_out = stack.tcp_timed_out;
  out.tcp->reset_by_peer = stack.tcp_reset_by_peer;
  out.tcp->syn_dropped = stack.tcp_syn_dropped;
}

// `dhcp` from the DHCPv4 client's counters (dhcp::client_stats).
template <class Metrics, class Dhcp>
void fill_dhcp(Metrics& out, const Dhcp& dhcp) noexcept {
  out.dhcp.emplace();
  out.dhcp->discovers = dhcp.discovers;
  out.dhcp->offers = dhcp.offers;
  out.dhcp->requests = dhcp.requests;
  out.dhcp->acks = dhcp.acks;
  out.dhcp->naks = dhcp.naks;
  out.dhcp->renewals = dhcp.renewals;
  out.dhcp->rebinds = dhcp.rebinds;
  out.dhcp->expirations = dhcp.expirations;
  out.dhcp->addresses_lost = dhcp.addresses_lost;
}

// `display` from the zoned display's paint task's counters (canvas::zoned_stats): the mean
// is frame_ns_total over frames, 0 before the first.
template <class Metrics, class Display>
void fill_display(Metrics& out, const Display& display) noexcept {
  out.display.emplace();
  out.display->frames = display.frames;
  out.display->still = display.still;
  out.display->frame_ns_max = display.frame_ns_max;
  out.display->frame_ns_mean = display.frames != 0 ? display.frame_ns_total / display.frames : 0;
}

// `mdns` from the mDNS responder's counters (mdns::responder_stats).
template <class Metrics, class Mdns>
void fill_mdns(Metrics& out, const Mdns& mdns) noexcept {
  out.mdns.emplace();
  out.mdns->queries = mdns.queries;
  out.mdns->answered_multicast = mdns.answered_multicast;
  out.mdns->answered_unicast = mdns.answered_unicast;
  out.mdns->probes = mdns.probes;
  out.mdns->announcements = mdns.announcements;
  out.mdns->conflicts = mdns.conflicts;
  out.mdns->malformed = mdns.malformed;
  out.mdns->rate_limited = mdns.rate_limited;
  out.mdns->send_failures = mdns.send_failures;
}

} // namespace vtr::web_host
