// HTTP/2 over TLS for the HTTPS composition (RFC 9113 3.2): the server offers "h2" and
// "http/1.1" by ALPN (RFC 7301) and serves a connection that chose "h2" with the http2
// library's server (https_app::serve's H2 parameter); the client offers "h2" and sends its
// requests as HTTP/2 streams on one connection. Included only by the HTTP/2 build
// (https_h2), so the HTTP/1.1-only one links no HTTP/2.
#pragma once

#include "https_app.hpp"

#include <string>
#include <string_view>
#include <vtr/http2/client.hpp>
#include <vtr/http2/server.hpp>

namespace https_app {

// The server's ALPN list (its order is its preference) and the client's.
inline constexpr std::string_view server_alpn_h2[] = {"h2", "http/1.1"};
inline constexpr std::string_view client_alpn_h2[] = {"h2"};

// Request bodies an HTTP/2 connection buffers at once (http2::server_config's
// max_request_buffers; more streams with a body are refused, retryable).
inline constexpr std::uint32_t h2_request_buffers = 2;

// The conn_pool buffers `slots` HTTP/2 connections need when each holds its two frame
// buffers and h2_request_buffers request bodies: with a pool this size, uploads on some
// connections cannot take the buffers a new connection needs (review P11T-8).
constexpr std::size_t h2_conn_buffers(std::size_t slots) noexcept {
  return slots * (2 + h2_request_buffers);
}

inline vtr::http2::server_config h2_config() noexcept {
  vtr::http2::server_config c;
  c.max_request_buffers = h2_request_buffers;
  return c;
}

// serve()'s H2: HTTP/2 connections, with their own buffers (a frame of 16384 octets and
// its header per input and output buffer, and per request body; h2_conn_buffers).
struct h2_server {
  vtr::http2::server_config cfg = h2_config();
  vtr::http2::server_stats stats{};
  vtr::buffer_pool* conn_pool = nullptr;
  vtr::buffer_pool* resp_pool = nullptr;

  template <vtr::io::byte_stream Stream, vtr::io::timer_service Timers>
  vtr::task<void> operator()(Stream s, Timers& timers, greeter& g, vtr::io::cancel_token stop) {
    return vtr::http2::serve_connection(std::move(s), timers, *conn_pool, *resp_pool, g, cfg, stats,
                                        stop);
  }
};

// The client's side of the HTTP/2 self test: the handshake (ALPN "h2"), GET /first and
// POST /second with `body` as two streams of one batch, then close_notify.
template <vtr::io::byte_stream Transport, vtr::io::timer_service Timers>
vtr::task<void> exchange_h2(Transport t, slot& sl, Timers& timers, vtr::buffer_pool& pool,
                            const vtr::tls::client_config<provider, auth_t>& cfg,
                            std::string_view host, std::string_view body, exchange_result* out,
                            std::string* alpn) {
  using conn_t = vtr::tls::client<provider>;
  conn_t conn(cfg, sl.storage);
  vtr::tls::stream_state<conn_t, Transport> st(conn, std::move(t), sl.spans());
  const vtr::io::result<void> shaken = co_await st.handshake();
  out->handshake = shaken.has_value();
  *alpn = std::string(conn.alpn());
  if (out->handshake && conn.alpn() == "h2") {
    auto s = st.handle();
    vtr::http2::client_config ccfg;
    vtr::http2::client_stats cstats;
    {
      vtr::http2::client<decltype(s), Timers> c(s, timers, pool, ccfg, cstats);
      const vtr::http2::client_request rq[] = {
          {.method = "GET", .scheme = "https", .authority = host, .path = "/first"},
          {.method = "POST",
           .scheme = "https",
           .authority = host,
           .path = "/second",
           .body = std::as_bytes(std::span(body.data(), body.size()))}};
      std::array<std::array<std::byte, 256>, 2> bodies{};
      std::array<std::byte, 1024> room{}; // both responses' fields
      vtr::alloc::span_arena fields(room);
      vtr::http2::client_response rs[2];
      for (std::size_t i = 0; i < 2; ++i) {
        rs[i].body_storage = bodies[i];
        rs[i].arena = fields;
      }
      out->ok = co_await c.exchange(rq, rs);
      const auto text = [](const vtr::http2::client_response& r) {
        return std::string(reinterpret_cast<const char*>(r.body_storage.data()), r.body_size);
      };
      out->first_status = rs[0].status;
      out->first = text(rs[0]);
      out->second_status = rs[1].status;
      out->second = text(rs[1]);
      co_await c.close(); // GOAWAY, then the stream is shut down (close_notify and FIN)
    }
    out->clean_close = true;
  }
  st.close();
  co_await st.quiesce();
}

} // namespace https_app
