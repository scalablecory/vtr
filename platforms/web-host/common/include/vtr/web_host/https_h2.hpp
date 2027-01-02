// HTTP/2 over TLS on every web host (decision 0108 item 14): the option `web::h2` and what
// web_host::https_server serves with it, `h1_h2`: ALPN "h2" then "http/1.1" (RFC 7301; the
// order is the server's preference), and a connection that chose "h2" served by http2's
// server (RFC 9113 3.2), the same handler as HTTP/1.1's, so one route table answers both.
// Included by <vtr/web/h2.hpp> only: an application without web::h2 links no HTTP/2.
//
// Memory: an HTTP/2 connection takes its buffers from the host's connection pool, as an HTTP/1.1
// connection does: its input (a frame longer than the buffer is taken in pieces), its output while
// it has something to send, and a body per request being received (http2's server.hpp, "Memory");
// its responses from the host's response pool. What bounds them is the protocol's limits, not a
// pool of HTTP/2's own: the connection budget (at most max_https_connections over TLS), h2_streams
// streams each, max_request_buffers bodies each, and the body limit. A dry pool is answered at once
// (decision 0124): the connection closes or the stream is refused. Each connection's coroutine
// frame comes from the default pool, and each stream's record from the memory of its request.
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
// Streams one HTTP/2 connection serves at once (SETTINGS_MAX_CONCURRENT_STREAMS), since a host's
// pools have an end: h1_h2's `cfg` may say another number.
inline constexpr std::uint32_t h2_streams = 16;

// HTTP/1.1 and HTTP/2 over TLS (tls_versions<true>): https_server's `Versions`.
struct h1_h2 {
  static constexpr std::span<const std::string_view> alpn = h2_alpn;

  // Takes the HTTP/1.1 config's server name, limits and timeouts (https_server::serve
  // calls it before accepting). A body is gathered into one connection buffer, as
  // HTTP/1.1's is: one longer than the buffer or max_body is answered 413.
  void configure(const http::server_config& h1) noexcept {
    cfg.server_name = h1.server_name;
    cfg.limits = h1.limits;
    cfg.idle_timeout = h1.idle_timeout;
    cfg.read_timeout = h1.body_timeout; // streams open and the peer silent
    // A request's whole receipt, as HTTP/1.1's head and body deadlines bound it together.
    cfg.request_timeout = h1.head_timeout + h1.body_timeout;
    cfg.head_timeout = h1.head_timeout;
    cfg.write_timeout = h1.write_timeout;
    // A response held back by a closed window, as HTTP/1.1's write_timeout bounds a send
    // the client does not take.
    cfg.window_timeout = h1.write_timeout;
    cfg.accept_backoff = h1.accept_backoff;
    cfg.cut = h1.cut; // a host's end waits no longer for a client of HTTP/2
  }

  // Serves one TLS stream whose ALPN is "h2" until it ends or `stop`, its buffers from
  // `conn_pool` and its responses' from `resp_pool` (the host's, which HTTP/1.1 shares),
  // its requests' arenas over `memory`.
  template <class Stream, class Timers, class Handler>
  vtr::task<void> serve(Stream& stream, Timers& timers, buffer_pool& conn_pool,
                        buffer_pool& resp_pool, Handler& handler, alloc::arena_memory& memory,
                        io::cancel_token stop) {
    static_assert(http2::gives_rounds<Timers>, "busy streamed answers share no packets");
    return http2::serve_connection(std::move(stream), timers, conn_pool, resp_pool, handler, cfg,
                                   stats, stop, memory);
  }

  // The counters, as `h2.*`; buffers_peak is the most connection buffers one HTTP/2
  // connection held at once.
  template <class Emit>
  void report(Emit&& emit) const {
    const telemetry::counter c[] = {{"connections", stats.connections},
                                    {"requests", stats.requests},
                                    {"responses", stats.responses},
                                    {"handler_failures", stats.handler_failures},
                                    {"refused_no_slot", stats.refused_no_slot},
                                    {"no_buffer", stats.no_buffer},
                                    telemetry::peak("buffers_peak", stats.buffers_peak)};
    emit("h2", std::span<const telemetry::counter>(c));
  }

  http2::server_config cfg{.protocol = {.max_concurrent_streams = h2_streams}};
  http2::server_stats stats{};
};

// With web::h2: HTTP/2 beside HTTP/1.1.
template <>
struct tls_versions<true> {
  using type = h1_h2;
};

} // namespace vtr::web_host
