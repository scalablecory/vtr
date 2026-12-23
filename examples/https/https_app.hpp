// The HTTPS composition, generic over the transport, its listener and the timers: the
// io_uring program (https.cpp) and its simulated twin on the native stack (sim.cpp) run
// this code. HTTPS is the HTTP library unchanged over tls::stream (tls-stream), which is
// an io::byte_stream over the transport's.
//
// Server: an accept loop that gives each connection a slot (its TLS buffers; a fixed set,
// no heap: a connection that finds none is closed), then a task that runs the handshake
// under a deadline, serves HTTP over the TLS stream, and waits for the stream's last send
// before the slot is reused. Client: a connection, the handshake, one or more requests.
#pragma once

#include <array>
#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vtr/arena/arena.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/http/client.hpp>
#include <vtr/http/server.hpp>
#include <vtr/io/accept_loop.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/error.hpp>
#include <vtr/io/legacy.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/tls/client.hpp>
#include <vtr/tls/server.hpp>
#include <vtr/tls_stream/stream.hpp>

namespace https_app {

using provider = vtr::tls::default_provider;
using signer = vtr::crypto::ecdsa_p256_sha256::signer;
using auth_t = vtr::tls::x509_authenticator<provider::schemes>;

// One connection's TLS memory: received records, records to send, plaintext held while
// the transport is busy, and the handshake's reassembly storage (a ClientHello split
// across records on the server, the certificate chain on the client).
struct slot {
  std::array<std::byte, vtr::tls::max_record> in{};
  std::array<std::byte, 2 * vtr::tls::max_record> out{};
  std::array<std::byte, 16384> plain{};
  std::array<std::byte, 16384> storage{};
  bool busy = false;
  vtr::tls::stream_buffers spans() noexcept { return {.in = in, .out = out, .plain = plain}; }
};

// The transports arrive in the form from before decision 0096 (io::legacy_stream, every
// failure a value) because http and http2 take that form; tls::stream_state takes the
// converted stream under it, and gives http and http2 its own handle in the old form
// (legacy_handle). Mirrored in platforms/web-host/common/include/vtr/web_host/https.hpp:
// change both.
template <class T>
struct converted_of {
  using type = T;
};
template <class S>
struct converted_of<vtr::io::legacy_stream<S>> {
  using type = S;
};
template <class T>
using converted_t = typename converted_of<T>::type;

template <class State>
auto legacy_handle(State& st) {
  return vtr::io::legacy_stream<decltype(st.handle())>(st.handle());
}

// The handshake, a failure (an alert, ours or the peer's; the transport's) ending it as
// false as a cancellation does: the connection ends either way, and failure() names the
// alert. The catch only records (decision 0096 item 16).
template <class State>
vtr::task<bool> handshake_ended(State& st, vtr::io::cancel_token token = {}) {
  bool connected = false;
  try {
    connected = co_await st.handshake(token);
  } catch (const vtr::failure&) {
    connected = false;
  }
  co_return connected;
}

template <std::size_t N>
struct slots {
  std::array<slot, N> all;
  slot* take() noexcept {
    for (auto& s : all)
      if (!s.busy) {
        s.busy = true;
        return &s;
      }
    return nullptr;
  }
  [[nodiscard]] std::size_t in_use() const noexcept {
    std::size_t n = 0;
    for (const auto& s : all)
      n += s.busy;
    return n;
  }
};

// The origin: answers "hello METHOD PATH BODY-SIZE".
struct greeter {
  void operator()(const vtr::http::request& rq, vtr::http::response& rs) {
    rs.write("hello ");
    rs.write(rq.method());
    rs.write(" ");
    rs.write(rq.path());
    rs.write(" ");
    rs.write_number(rq.body.size());
  }
};

// What the server's connections share; it outlives them.
struct server_context {
  vtr::tls::server_config<provider, signer> tls;
  vtr::http::server_config http;
  vtr::http::server_stats stats;
  vtr::buffer_pool* conn_pool;
  vtr::buffer_pool* resp_pool;
  greeter g{};
  vtr::time::duration handshake_timeout = vtr::time::seconds(10);
  std::uint64_t handshakes = 0, handshake_failures = 0, refused = 0;
  std::uint64_t h2_connections = 0; // served by HTTP/2 (ALPN "h2")
  // Connections, after their handshake, that ended with a TLS alert other than
  // close_notify: one we sent (our TLS refused what arrived, or failed itself) or one the
  // peer sent (it refused what we sent). A clean run has none (review P11T-9).
  std::uint64_t tls_alerts_sent = 0, tls_alerts_received = 0;
};

// Without HTTP/2: every connection is HTTP/1.1, and nothing of http2 is linked.
struct no_h2 {};

// With an HTTP/2 server H2 (a callable `task<void>(Stream, Timers&, server_context&,
// cancel_token)`, https_h2.hpp), a connection whose ALPN protocol is "h2" (RFC 9113 3.2,
// RFC 7301) is served by it, from ctx's pools as HTTP/1.1 is; ctx.tls.alpn lists "h2" then.
template <vtr::io::byte_stream Transport, vtr::io::timer_service Timers, class H2 = no_h2>
vtr::task<void> serve_one(Transport t, slot& sl, Timers& timers, server_context& ctx,
                          vtr::io::cancel_token stop, H2* h2 = nullptr) {
  {
    vtr::tls::server<provider, signer> conn(ctx.tls, sl.storage);
    vtr::tls::stream_state<vtr::tls::server<provider, signer>, converted_t<Transport>> st(
        conn, std::move(t), sl.spans());
    bool ok = false;
    {
      vtr::io::linked_cancel_source src(stop);
      typename Timers::deadline dl(timers, src.source(), timers.now() + ctx.handshake_timeout);
      ok = co_await handshake_ended(st, src.token());
    }
    if (ok) {
      ++ctx.handshakes;
      bool served = false;
      if constexpr (!std::is_same_v<H2, no_h2>) {
        if (conn.alpn() == "h2") {
          ++ctx.h2_connections;
          co_await (*h2)(legacy_handle(st), timers, ctx, stop);
          served = true;
        }
      }
      if (!served)
        co_await vtr::http::serve_connection(legacy_handle(st), timers, *ctx.conn_pool,
                                             *ctx.resp_pool, ctx.g, ctx.http, ctx.stats, stop);
      if (const auto f = st.failure(); f && *f != vtr::tls::alert::close_notify)
        ++(st.peer_failed() ? ctx.tls_alerts_received : ctx.tls_alerts_sent);
    } else {
      ++ctx.handshake_failures;
    }
    st.close();
    co_await st.quiesce(); // the last send is done with the slot's buffers
  }
  sl.busy = false;
  ctx.stats.accept_gate.connection_ended();
}

// serve's admission (vtr::io::accept_policy): a TLS slot per connection, closed at once
// when none is free, or when its task's frame was refused (out of memory, decision 0124),
// counted in ctx.refused. accept_errors shows when accept is pausing.
template <class Stream, vtr::io::timer_service Timers, class Spawner, std::size_t N, class H2>
struct serve_policy {
  Timers& timers;
  Spawner& sp;
  slots<N>& pool;
  server_context& ctx;
  H2* h2;

  vtr::io::accept_gate& gate() noexcept { return ctx.stats.accept_gate; }
  std::uint64_t& accept_errors() noexcept { return ctx.stats.accept_errors; }
  std::uint64_t active() const noexcept { return pool.in_use(); }
  vtr::time::duration backoff() const noexcept { return vtr::time::milliseconds(100); }

  [[gnu::always_inline]] bool admit(Stream& accepted, vtr::io::cancel_token stop) {
    slot* sl = pool.take();
    if (!sl) { // no TLS memory for it: closed at once
      ++ctx.refused;
      return false;
    }
    vtr::io::no_delay(accepted);
    // A refused frame closes the stream, which was moved into serve_one's parameter, and
    // gives its slot back.
    bool started = false;
    try {
      started =
          vtr::http::spawn_started(sp, serve_one(std::move(accepted), *sl, timers, ctx, stop, h2));
    } catch (const vtr::out_of_space&) {
    }
    if (started)
      return true;
    sl->busy = false;
    ++ctx.refused;
    return false;
  }
};

template <vtr::io::stream_listener Listener, vtr::io::timer_service Timers, class Spawner,
          std::size_t N, class H2 = no_h2>
vtr::task<void> serve(Listener& l, Timers& timers, Spawner& sp, slots<N>& slots,
                      server_context& ctx, vtr::io::cancel_token stop, H2* h2 = nullptr) {
  using policy = serve_policy<typename Listener::stream_type, Timers, Spawner, N, H2>;
  return vtr::io::accept_loop(l, timers, policy{timers, sp, slots, ctx, h2}, stop);
}

// One request on `c`; the body goes to `out`. False on any failure.
template <class Client>
vtr::task<bool> fetch(Client& c, std::string_view method, std::string_view path,
                      std::string_view host, std::string_view body, std::string* out, int* status) {
  if (!c.begin(method, path, host))
    co_return false;
  if (!body.empty() && !co_await c.write(body))
    co_return false;
  if (!co_await c.finish())
    co_return false;
  // The response's head and trailers: an arena of its own over heap pages, given back once
  // it is read.
  vtr::alloc::arena_memory heap{};
  vtr::alloc::arena arena(heap);
  auto head = co_await c.receive(arena);
  if (!head)
    co_return false;
  *status = (*head)->status;
  for (;;) {
    auto piece = co_await c.read();
    if (!piece)
      co_return false;
    if (piece->empty())
      co_return true;
    out->append(reinterpret_cast<const char*>(piece->data()), piece->size());
  }
}

struct exchange_result {
  bool handshake = false;
  bool ok = false; // every request completed
  int first_status = 0, second_status = 0;
  std::string first, second;
  bool clean_close = false; // our close_notify went out with the FIN
};

// The client's side of the self test on a connected transport: the handshake, GET /first,
// POST /second with `body` on the same connection, then close_notify.
template <vtr::io::byte_stream Transport, vtr::io::timer_service Timers>
vtr::task<void> exchange(Transport t, slot& sl, Timers& timers, vtr::buffer_pool& pool,
                         const vtr::tls::client_config<provider, auth_t>& cfg,
                         std::string_view host, std::string_view body, exchange_result* out) {
  using conn_t = vtr::tls::client<provider>;
  conn_t conn(cfg, sl.storage);
  vtr::tls::stream_state<conn_t, converted_t<Transport>> st(conn, std::move(t), sl.spans());
  out->handshake = co_await handshake_ended(st);
  if (out->handshake) {
    auto s = legacy_handle(st);
    vtr::http::client_config ccfg;
    vtr::http::client_stats cstats;
    vtr::http::client<decltype(s), Timers> c(s, timers, pool, ccfg, cstats);
    out->ok = co_await fetch(c, "GET", "/first", host, {}, &out->first, &out->first_status);
    if (!body.empty() || out->ok)
      out->ok = out->ok &&
                co_await fetch(c, "POST", "/second", host, body, &out->second, &out->second_status);
    // The graceful end: close_notify (and the FIN), then the transport closes.
    std::array<std::byte, 1> none{};
    auto w = co_await s.write(vtr::lease::borrow(std::span(none).first(0)), {},
                              vtr::io::write_option::flush_and_shutdown_write);
    out->clean_close = w.status.has_value();
    s.close();
  }
  st.close();
  co_await st.quiesce();
}

} // namespace https_app
