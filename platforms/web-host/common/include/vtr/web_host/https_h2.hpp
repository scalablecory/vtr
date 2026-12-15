// HTTP/2 over TLS on every web host (decision 0108 item 14): the option `web::h2` and what
// web_host::https_server serves with it, `h1_h2`: ALPN "h2" then "http/1.1" (RFC 7301; the
// order is the server's preference), and a connection that chose "h2" served by http2's
// server (RFC 9113 3.2), the same handler as HTTP/1.1's, so one route table answers both.
// Included by <vtr/web/h2.hpp> only: an application without web::h2 links no HTTP/2.
//
// Memory, all inside the https_server (static on the images): the HTTP/2 connections' frame
// buffers and request bodies come from a pool of their own (`h2_buffers` of a frame each,
// SETTINGS_MAX_FRAME_SIZE plus its header: the hosts' HTTP/1.1 buffers are smaller), sized
// for `h2_connections` connections each holding all it may. A dry pool is back-pressure:
// a connection that finds no pair waits for one (http2's `buffer_waits`) up to the idle
// timeout, and a body that finds none is refused (REFUSED_STREAM, retryable). Responses
// take the host's response pool, as HTTP/1.1's. Each connection's coroutine frame, its connection
// storage (h2_storage: h2_streams streams) inside, comes from the default pool.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <utility>
#include <vtr/http2/server.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/telemetry/counters.hpp>
#include <vtr/web_host/https.hpp>
#include <vtr/web_host/options.hpp>

namespace vtr::web {

// The option (a host_option, decision 0104): HTTP/2 beside HTTP/1.1 on the HTTPS port.
// Requires web::https in the same set (each host's part refuses it alone at compile time).
struct h2 {
  static constexpr web_host::option_needs needs{};
};

} // namespace vtr::web

namespace vtr::web_host {

// The ALPN list offered with web::h2, most preferred first.
inline constexpr std::string_view h2_alpn[] = {"h2", "http/1.1"};
// Streams one HTTP/2 connection serves at once (SETTINGS_MAX_CONCURRENT_STREAMS).
inline constexpr std::uint32_t h2_streams = 16;
using h2_storage = http2::connection_storage<h2_streams>;
// Request bodies one connection holds at once (http2's max_request_buffers).
inline constexpr std::uint32_t h2_request_buffers = 2;
// A frame of SETTINGS_MAX_FRAME_SIZE's initial value and its 9-octet header (RFC 9113 4.1).
inline constexpr std::size_t h2_buffer_size = 16384 + 9;
// HTTP/2 connections served at once with every buffer they may hold; more wait for buffers
// (the header comment). A browser or curl opens one per origin, multiplexing its requests.
inline constexpr std::size_t h2_connections = 4;
// The most one connection holds: its input and output frames, and a body for each of
// h2_request_buffers streams (http2's README, "Limits"). hello-web's
// tests/hello_linux_test.py bounds curl's measure by it: change both.
inline constexpr std::size_t h2_buffers_per_connection = 2 + h2_request_buffers;
inline constexpr std::size_t h2_buffers = h2_connections * h2_buffers_per_connection;

// HTTP/1.1 and HTTP/2 over TLS (tls_versions<true>): https_server's `Versions`.
struct h1_h2 {
  static constexpr std::span<const std::string_view> alpn = h2_alpn;

  // Takes the HTTP/1.1 config's server name, limits and timeouts (https_server::serve
  // calls it before accepting).
  void configure(const http::server_config& h1) noexcept {
    cfg.server_name = h1.server_name;
    cfg.limits = h1.limits;
    if (cfg.limits.max_body > h2_buffer_size)
      cfg.limits.max_body = h2_buffer_size; // a body is gathered into one buffer
    cfg.idle_timeout = h1.idle_timeout;
    cfg.read_timeout = h1.body_timeout; // streams open and the peer silent
    cfg.write_timeout = h1.write_timeout;
    cfg.accept_backoff = h1.accept_backoff;
  }

  // Serves one TLS stream whose ALPN is "h2" until it ends or `stop`.
  template <class Stream, class Timers, class Handler>
  vtr::task<void> serve(Stream& stream, Timers& timers, buffer_pool& resp_pool, Handler& handler,
                        io::cancel_token stop) {
    return http2::serve_connection<h2_storage>(std::move(stream), timers, buffers, resp_pool,
                                               handler, cfg, stats, stop);
  }

  static constexpr std::uint64_t buffer_count = h2_buffers;

  // The most buffers the HTTP/2 connections held at once, of h2_buffers.
  [[nodiscard]] std::uint64_t buffers_peak() const noexcept {
    return buffers.stats().high_water_live / h2_buffer_size;
  }

  // The counters, as `h2.*`.
  template <class Emit>
  void report(Emit&& emit) const {
    const telemetry::counter c[] = {{"connections", stats.connections},
                                    {"requests", stats.requests},
                                    {"responses", stats.responses},
                                    {"handler_failures", stats.handler_failures},
                                    {"refused_no_slot", stats.refused_no_slot},
                                    {"no_buffer", stats.no_buffer},
                                    {"buffer_waits", stats.buffer_waits},
                                    {"buffers_peak", buffers_peak()}};
    emit("h2", std::span<const telemetry::counter>(c));
  }

  http2::server_config cfg = [] {
    http2::server_config c;
    c.max_request_buffers = h2_request_buffers;
    return c;
  }();
  http2::server_stats stats{};
  fixed_buffer_pool<h2_buffer_size, h2_buffers> buffers;
};

// With web::h2: HTTP/2 beside HTTP/1.1.
template <>
struct tls_versions<true> {
  using type = h1_h2;
};

} // namespace vtr::web_host
