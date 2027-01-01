// HTTP/2 over TLS for the HTTPS composition (RFC 9113 3.2): the server offers "h2" and
// "http/1.1" by ALPN (RFC 7301) and serves a connection that chose "h2" with the http2
// library's server (https_app::serve's H2 parameter); the client offers "h2" and sends its
// requests as HTTP/2 streams on one connection. Included only by the HTTP/2 build
// (https_h2), so the HTTP/1.1-only one links no HTTP/2.
#pragma once

#include "https_app.hpp"

#include <string>
#include <string_view>
#include <vtr/arena/arena.hpp>
#include <vtr/http2/client.hpp>
#include <vtr/http2/server.hpp>

namespace https_app {

// The server's ALPN list (its order is its preference) and the client's.
inline constexpr std::string_view server_alpn_h2[] = {"h2", "http/1.1"};
inline constexpr std::string_view client_alpn_h2[] = {"h2"};

// serve()'s H2: HTTP/2 connections, their buffers from the context's pools, which HTTP/1.1
// shares (http2's server.hpp, "Memory"): an input buffer for the connection's life, an
// output buffer while it has something to send, and one per request body it buffers (at
// most cfg.max_request_buffers; more streams with a body are refused, retryable); a
// response buffer per response until it is sent. A frame longer than a buffer is taken in
// pieces. A dry pool is answered at once (decision 0124): the connection closes or the
// stream is refused.
struct h2_server {
  vtr::http2::server_config cfg{};
  vtr::http2::server_stats stats{};

  template <vtr::io::byte_stream Stream, vtr::io::timer_service Timers>
  vtr::task<void> operator()(Stream s, Timers& timers, server_context& ctx,
                             vtr::io::cancel_token stop) {
    cfg.cut = ctx.http.cut;
    return vtr::http2::serve_connection(std::move(s), timers, *ctx.conn_pool, *ctx.resp_pool, ctx.g,
                                        cfg, stats, stop);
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
  vtr::tls::stream_state<conn_t, converted_t<Transport>> st(conn, std::move(t), sl.spans());
  out->handshake = co_await handshake_ended(st);
  *alpn = std::string(conn.alpn());
  if (out->handshake && conn.alpn() == "h2") {
    auto s = legacy_handle(st);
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
      // Both responses' fields, in an arena over a room of the frame's (nothing past it).
      using vtr::alloc::arena;
      alignas(arena::fast_align) std::array<std::byte, arena::header_bytes + 1024> room{};
      arena fields(room);
      vtr::http2::client_response rs[2];
      for (std::size_t i = 0; i < 2; ++i) {
        rs[i].body_storage = bodies[i];
        rs[i].arena = &fields;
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
