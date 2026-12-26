// What an application includes to show the host's counters (decision 0116 amendment A1):
// `web::metrics{}`, a host option `web::run<Api>(...)` takes, with which the host binds the
// host view (<vtr/web/host_view.hpp>) and fills it from its counters
// (<vtr/web_host/metrics_fill.hpp>); and `web::metrics_json`, a handler that answers them
// as one JSON document (web-json):
//
//   {"uptime_s":812.5,
//    "http":{"connections":31,"active":1,"refused":0,"requests":96,"bad_requests":0,
//            "timeouts":0,"handler_failures":2,"no_buffer":0,"arena_refusals":0},
//    "routes":{"not_found":3,"method_not_allowed":0,"not_acceptable":1,"bad_request":0,
//              "refused":0,"failures":2},
//    "requests":{"http1":{"1xx":0,"2xx":80,"3xx":0,"4xx":4,"5xx":2,"bad_requests":0},
//                "http2":{...},"http3":{...},"unknown":{"refused":0}},
//    "tls":{"handshakes":12,"failures":1,"slot_refusals":0},
//    "h3":{"connections":3,"refused_connections":0,"refused_requests":0,"slot_refusals":0,
//          "no_datagram_buffer":0},
//    "ip":{...},"tcp":{...},"dhcp":{...},"mdns":{...},
//    "memory":{"page_heap":{"page_bytes":4096,"taken":1023,"held":700,"free":322},
//              "default_pool":{"chunks":3,"given_back":1},
//              "pools":[{"name":"conn","buffer_bytes":16384,"buffers":4,"leased":1,
//                        "bytes":65536,"failures":0}, ...],"pools_unlisted":0,
//              "arenas":{"page_bytes":4096,"pages":1,"runs":0,"spare":true,"refusals":0,
//                        "peak_used":1800,"peak_held":4096}}}
//
// `uptime_s` is the host's executor time since the server was built; `http` the HTTP server's
// counters (http::server_stats; over HTTPS too, which shares them), `routes` the router's refusals
// (web::router_stats); `requests` the handler's answers by HTTP version and status class
// (web_host::request_counter: every host), with the server's own refusals per version and those
// made before a version was known (amendment A5); `tls` the HTTPS part's (with web::https); `h3`
// HTTP/3's service's (web_host::h3_service, with web::h3: amendment A6); `ip` and `tcp` the native
// stack's (net::stack_stats: the UEFI host and the twin; the Linux host's kernel stack gives none);
// `dhcp` the DHCPv4 client's (dhcp::client_stats: the UEFI host, the only one that runs one);
// `mdns` the responder's (mdns::responder_stats, with web::mdns); `memory` the memory gauges
// (web_host::fill_memory, amendment A3: every host): the page heap's pages, the default pool's
// chunks, each of the host's buffer pools and the request arenas; `display` the zoned display's
// paint task (canvas::zoned_stats: the UEFI host with web::zoned_display and a display): its
// frames drawn, the paints that found nothing, and its longest and mean frame in nanoseconds,
// so a client gives the rate as frames over uptime_s. An object is absent when the host
// has no source for it, so a client reads the objects it knows. Without web::metrics the handler
// answers 404. An application that does not include this has none of it.
#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <vtr/json/fields.hpp>
#include <vtr/web/host_view.hpp>
#include <vtr/web/json.hpp>
#include <vtr/web/results.hpp>
#include <vtr/web_host/memory_gauges.hpp>
#include <vtr/web_host/options.hpp>

namespace vtr::web {

// The host option (the header comment): needs nothing of the stack.
struct metrics {
  static constexpr web_host::option_needs needs{};
};

// The HTTP server's counters (http::server_stats, which says what each counts).
struct http_metrics {
  std::uint64_t connections = 0, active = 0, refused = 0, requests = 0, bad_requests = 0,
                timeouts = 0, handler_failures = 0, no_buffer = 0, arena_refusals = 0;
  static constexpr auto json = vtr::json::fields(
      "connections", &http_metrics::connections, "active", &http_metrics::active, "refused",
      &http_metrics::refused, "requests", &http_metrics::requests, "bad_requests",
      &http_metrics::bad_requests, "timeouts", &http_metrics::timeouts, "handler_failures",
      &http_metrics::handler_failures, "no_buffer", &http_metrics::no_buffer, "arena_refusals",
      &http_metrics::arena_refusals);
};

// The router's refusals (web::router_stats, which says what each counts).
struct route_metrics {
  std::uint64_t not_found = 0, method_not_allowed = 0, not_acceptable = 0, bad_request = 0,
                refused = 0, failures = 0;
  static constexpr auto json =
      vtr::json::fields("not_found", &route_metrics::not_found, "method_not_allowed",
                        &route_metrics::method_not_allowed, "not_acceptable",
                        &route_metrics::not_acceptable, "bad_request", &route_metrics::bad_request,
                        "refused", &route_metrics::refused, "failures", &route_metrics::failures);
};

// One HTTP version's answered requests by status class (web_host::request_counts), and the
// requests the server refused itself before routing them (`bad_requests`, amendment A5:
// over HTTP/1.1 the parser's refusals, over HTTP/2 the 431s and the streams reset for a
// stream error, over HTTP/3 the 413s, 431s and 503s its connections answered and the streams
// they reset for a stream error: http3::server_stats' protocol_answers, amendment A6).
struct status_classes {
  std::uint64_t c1xx = 0, c2xx = 0, c3xx = 0, c4xx = 0, c5xx = 0, bad_requests = 0;
  static constexpr auto json =
      vtr::json::fields("1xx", &status_classes::c1xx, "2xx", &status_classes::c2xx, "3xx",
                        &status_classes::c3xx, "4xx", &status_classes::c4xx, "5xx",
                        &status_classes::c5xx, "bad_requests", &status_classes::bad_requests);
};

// What the server turned away before a request's version was known (amendment A5): the
// connections refused at the connection limit (http::server_stats' rejected_connections).
struct unknown_version_metrics {
  std::uint64_t refused = 0;
  static constexpr auto json = vtr::json::fields("refused", &unknown_version_metrics::refused);
};

// The handler's answers by HTTP version (web_host::request_counter: what the router and its
// routes answered, a throw as 5xx), and the server's own refusals by version where known.
struct request_metrics {
  status_classes http1, http2, http3;
  unknown_version_metrics unknown;
  static constexpr auto json =
      vtr::json::fields("http1", &request_metrics::http1, "http2", &request_metrics::http2, "http3",
                        &request_metrics::http3, "unknown", &request_metrics::unknown);
};

// HTTP/3's service (web_host::h3_service, with web::h3; amendment A6): the QUIC connections
// it served and refused for want of their state, the requests refused for want of a record,
// the serve runs whose slots the heap refused (HTTP/3 then neither served nor announced), and
// the datagrams dropped or not sent for want of a buffer (quic::driver_stats' no_buffer).
struct h3_metrics {
  std::uint64_t connections = 0, refused_connections = 0, refused_requests = 0, slot_refusals = 0,
                no_datagram_buffer = 0;
  static constexpr auto json =
      vtr::json::fields("connections", &h3_metrics::connections, "refused_connections",
                        &h3_metrics::refused_connections, "refused_requests",
                        &h3_metrics::refused_requests, "slot_refusals", &h3_metrics::slot_refusals,
                        "no_datagram_buffer", &h3_metrics::no_datagram_buffer);
};

// The HTTPS part's handshakes (web_host::https_stats).
struct tls_metrics {
  std::uint64_t handshakes = 0, failures = 0, slot_refusals = 0;
  static constexpr auto json =
      vtr::json::fields("handshakes", &tls_metrics::handshakes, "failures", &tls_metrics::failures,
                        "slot_refusals", &tls_metrics::slot_refusals);
};

// The native stack's frame and IP counters (net::stack_stats).
struct ip_metrics {
  std::uint64_t rx_frames = 0, tx_frames = 0, rx_dropped = 0, tx_dropped = 0, bad_ip = 0,
                fragments_dropped = 0, icmp_echo = 0;
  static constexpr auto json = vtr::json::fields(
      "rx_frames", &ip_metrics::rx_frames, "tx_frames", &ip_metrics::tx_frames, "rx_dropped",
      &ip_metrics::rx_dropped, "tx_dropped", &ip_metrics::tx_dropped, "bad_ip", &ip_metrics::bad_ip,
      "fragments_dropped", &ip_metrics::fragments_dropped, "icmp_echo", &ip_metrics::icmp_echo);
};

// The native stack's TCP counters, summed over every connection (net::stack_stats).
struct tcp_metrics {
  std::uint64_t segments_in = 0, segments_out = 0, retransmissions = 0, resets_sent = 0, closed = 0,
                timed_out = 0, reset_by_peer = 0, syn_dropped = 0;
  static constexpr auto json = vtr::json::fields(
      "segments_in", &tcp_metrics::segments_in, "segments_out", &tcp_metrics::segments_out,
      "retransmissions", &tcp_metrics::retransmissions, "resets_sent", &tcp_metrics::resets_sent,
      "closed", &tcp_metrics::closed, "timed_out", &tcp_metrics::timed_out, "reset_by_peer",
      &tcp_metrics::reset_by_peer, "syn_dropped", &tcp_metrics::syn_dropped);
};

// The DHCPv4 client's exchanges and lease events (dhcp::client_stats, which says what each
// counts).
struct dhcp_metrics {
  std::uint64_t discovers = 0, offers = 0, requests = 0, acks = 0, naks = 0, renewals = 0,
                rebinds = 0, expirations = 0, addresses_lost = 0;
  static constexpr auto json = vtr::json::fields(
      "discovers", &dhcp_metrics::discovers, "offers", &dhcp_metrics::offers, "requests",
      &dhcp_metrics::requests, "acks", &dhcp_metrics::acks, "naks", &dhcp_metrics::naks, "renewals",
      &dhcp_metrics::renewals, "rebinds", &dhcp_metrics::rebinds, "expirations",
      &dhcp_metrics::expirations, "addresses_lost", &dhcp_metrics::addresses_lost);
};

// The mDNS responder's queries, answers and name events (mdns::responder_stats, which says
// what each counts).
struct mdns_metrics {
  std::uint64_t queries = 0, answered_multicast = 0, answered_unicast = 0, probes = 0,
                announcements = 0, conflicts = 0, malformed = 0, rate_limited = 0,
                send_failures = 0;
  static constexpr auto json = vtr::json::fields(
      "queries", &mdns_metrics::queries, "answered_multicast", &mdns_metrics::answered_multicast,
      "answered_unicast", &mdns_metrics::answered_unicast, "probes", &mdns_metrics::probes,
      "announcements", &mdns_metrics::announcements, "conflicts", &mdns_metrics::conflicts,
      "malformed", &mdns_metrics::malformed, "rate_limited", &mdns_metrics::rate_limited,
      "send_failures", &mdns_metrics::send_failures);
};

// The page heap's chunks, in pages of `page_bytes` (alloc::page_gauge: taken = held + free
// + a header page a chunk; the runs above half a chunk are in none of them).
struct page_heap_metrics {
  std::uint64_t page_bytes = 0, taken = 0, held = 0, free = 0;
  static constexpr auto json = vtr::json::fields(
      "page_bytes", &page_heap_metrics::page_bytes, "taken", &page_heap_metrics::taken, "held",
      &page_heap_metrics::held, "free", &page_heap_metrics::free);
};

// The default pool's arena chunks on the executor's core (every coroutine frame's): held now,
// the current and the spare included, and given back to the pages since start.
struct default_pool_metrics {
  std::uint64_t chunks = 0, given_back = 0;
  static constexpr auto json = vtr::json::fields("chunks", &default_pool_metrics::chunks,
                                                 "given_back", &default_pool_metrics::given_back);
};

// The request arenas' memory (web_host::arena_pages): its page size, the pages and the
// larger runs the live arenas hold now, whether a spare page is kept, the takes the heap
// refused (each a 503), and the largest bytes one request used and held.
struct arena_metrics {
  std::uint64_t page_bytes = 0, pages = 0, runs = 0;
  bool spare = false;
  std::uint64_t refusals = 0, peak_used = 0, peak_held = 0;
  static constexpr auto json = vtr::json::fields(
      "page_bytes", &arena_metrics::page_bytes, "pages", &arena_metrics::pages, "runs",
      &arena_metrics::runs, "spare", &arena_metrics::spare, "refusals", &arena_metrics::refusals,
      "peak_used", &arena_metrics::peak_used, "peak_held", &arena_metrics::peak_held);
};

// The memory gauges (web_host::fill_memory, the header comment): `page_heap` absent where the
// build's pages come from ::operator new (the sanitizers); `pools` each pool the host lists
// (web_host::pool_gauge), `pools_unlisted` those the heap left out of the list.
struct memory_metrics {
  std::optional<page_heap_metrics> page_heap;
  default_pool_metrics default_pool;
  std::span<const web_host::pool_gauge> pools;
  std::uint64_t pools_unlisted = 0;
  arena_metrics arenas;
  static constexpr auto json = vtr::json::fields(
      "page_heap", &memory_metrics::page_heap, "default_pool", &memory_metrics::default_pool,
      "pools", &memory_metrics::pools, "pools_unlisted", &memory_metrics::pools_unlisted, "arenas",
      &memory_metrics::arenas);
};

// The zoned display's paint task (canvas::zoned_stats, the header comment): `frames` drawn,
// `still` paints that found nothing to draw, and the drawn frames' longest and mean time,
// in nanoseconds (0 before the first).
struct display_metrics {
  std::uint64_t frames = 0, still = 0, frame_ns_max = 0, frame_ns_mean = 0;
  static constexpr auto json = vtr::json::fields(
      "frames", &display_metrics::frames, "still", &display_metrics::still, "frame_ns_max",
      &display_metrics::frame_ns_max, "frame_ns_mean", &display_metrics::frame_ns_mean);
};

// The host's counters as /metrics answers them (the header comment).
struct server_metrics {
  double uptime_s = 0.0;
  http_metrics http;
  route_metrics routes;
  std::optional<request_metrics> requests;
  std::optional<tls_metrics> tls;
  std::optional<h3_metrics> h3;
  std::optional<ip_metrics> ip;
  std::optional<tcp_metrics> tcp;
  std::optional<dhcp_metrics> dhcp;
  std::optional<mdns_metrics> mdns;
  std::optional<memory_metrics> memory;
  std::optional<display_metrics> display;
  static constexpr auto json = vtr::json::fields(
      "uptime_s", &server_metrics::uptime_s, "http", &server_metrics::http, "routes",
      &server_metrics::routes, "requests", &server_metrics::requests, "tls", &server_metrics::tls,
      "h3", &server_metrics::h3, "ip", &server_metrics::ip, "tcp", &server_metrics::tcp, "dhcp",
      &server_metrics::dhcp, "mdns", &server_metrics::mdns, "memory", &server_metrics::memory,
      "display", &server_metrics::display);
};

// A handler: the host's counters as JSON, or 404 when the host shows none (no
// web::metrics).
inline result<server_metrics, not_found_t> metrics_json(host_view& host) noexcept {
  server_metrics out;
  if (!host.metrics(out))
    return not_found();
  return out;
}

} // namespace vtr::web

#include <vtr/web_host/host_metrics.hpp>
#include <vtr/web_host/metrics_fill.hpp>
#include <vtr/web_host/request_counts.hpp>
