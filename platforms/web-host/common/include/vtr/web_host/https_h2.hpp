// HTTP/2 over TLS on every web host (decision 0108 item 14): the option `web::h2` and what
// web_host::https_server serves with it, `h1_h2`: ALPN "h2" then "http/1.1" (RFC 7301; the
// order is the server's preference), and a connection that chose "h2" served by http2's
// server (RFC 9113 3.2), the same handler as HTTP/1.1's, so one route table answers both.
// Included by <vtr/web/h2.hpp> only: an application without web::h2 links no HTTP/2.
//
// Memory, all inside the https_server (static on the images): the HTTP/2 connections' frame
// buffers and request bodies come from a pool of their own (`h2_buffers` of a frame each,
// SETTINGS_MAX_FRAME_SIZE plus its header: the hosts' HTTP/1.1 buffers are smaller); a
// connection that finds none is closed (http2's `no_buffer`), a body that finds none is
// refused (REFUSED_STREAM, retryable). Responses take the host's response pool, as
// HTTP/1.1's. Each connection's coroutine frame, its connection storage (h2_storage:
// h2_streams streams) inside, comes from the default pool.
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
// The HTTP/2 buffers: two per TLS slot, and room for some bodies.
inline constexpr std::size_t h2_buffers = 2 * max_https_connections + 16;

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
    cfg.always_fields = h1.always_fields;
  }

  // Serves one TLS stream whose ALPN is "h2" until it ends or `stop`.
  template <class Stream, class Timers, class Handler>
  vtr::task<void> serve(Stream& stream, Timers& timers, buffer_pool& resp_pool, Handler& handler,
                        io::cancel_token stop) {
    return http2::serve_connection<h2_storage>(std::move(stream), timers, buffers, resp_pool,
                                               handler, cfg, stats, stop);
  }

  // The counters, as `h2.*`.
  template <class Emit>
  void report(Emit&& emit) const {
    const telemetry::counter c[] = {{"connections", stats.connections},
                                    {"requests", stats.requests},
                                    {"responses", stats.responses},
                                    {"handler_failures", stats.handler_failures},
                                    {"refused_no_slot", stats.refused_no_slot},
                                    {"no_buffer", stats.no_buffer}};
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
