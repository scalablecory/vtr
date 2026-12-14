// HTTPS for the M1 web application (M4): the TLS builds of every composition serve plain
// HTTP on one listener (port 80) and HTTPS with TLS 1.3 on another (port 443) at once, from
// the same handler, under one connection budget. HTTPS is the http library unchanged over
// tls::stream (tls-stream) over the composition's TCP stream.
//
// Only the TLS builds include this header. An env selects it by providing
//   https()            an https_server<Listener>: the TLS configuration, the TLS memory and
//                      the budget
//   https_listener()   the io::stream_listener on port 443
// and app.hpp then runs https_server::serve() in place of http::serve; without them (the
// plaintext builds) none of this is instantiated, and their footprint gates check that no
// TLS, X.509 or DRBG code is linked.
//
// The budget (connection_budget): `total` connections are served at once over both
// listeners, and each listener is guaranteed `reserve` of them: a listener may take a
// connection only if the other could still reach its reserve afterwards. So a flood of
// connections on one port (handshakes that never finish, slow requests) holds at most
// total - reserve, and the other port is never starved. A plain connection over the budget
// gets a 503 and is closed; a TLS one is closed (nothing can be said before a handshake).
//
// Per TLS connection: a slot of TLS memory (tls_slot: received records, records to send,
// plaintext held while the transport is busy, the handshake's reassembly storage, the
// tls::server and the stream state), from a fixed set of total - reserve slots; no heap.
// The handshake runs under a deadline (10 s), then http's connection over the TLS stream;
// the slot is freed once the stream's last send has completed (quiesce()).
#pragma once

#include "app.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstring>
#include <optional>
#include <span>
#include <vtr/coro/when_all.hpp>
#include <vtr/crypto/ecdsa.hpp>
#include <vtr/crypto/hmac_drbg.hpp>
#include <vtr/http/server.hpp>
#include <vtr/io/legacy.hpp>
#include <vtr/tls/server.hpp>
#include <vtr/tls_stream/stream.hpp>
#include <vtr/x509/certificate.hpp>

namespace web_app {

using tls_provider = tls::default_provider;
using tls_signer = crypto::ecdsa_p256_sha256::signer;

// Connections served at once over both listeners (the same as the plaintext builds' one),
// and the share of them each listener is guaranteed.
inline constexpr unsigned listener_reserve = 8;
static_assert(2 * listener_reserve <= max_http_connections);
// The most TLS connections at once, so the number of TLS slots.
inline constexpr unsigned max_https_connections = max_http_connections - listener_reserve;

// The connection budget shared by the plain (0) and TLS (1) listeners.
struct connection_budget {
  static constexpr unsigned plain = 0, secure = 1;
  unsigned total = max_http_connections;
  unsigned reserve = listener_reserve;
  std::array<unsigned, 2> active{}, peak{};
  std::array<std::uint64_t, 2> refused{};

  // Takes a connection for listener `i` if, afterwards, the other listener can still reach
  // its reserve: active[i] + 1 + max(active[other], reserve) <= total.
  bool admit(unsigned i) noexcept {
    const unsigned other = active[1 - i];
    if (active[i] + 1 + std::max(other, reserve) > total) {
      ++refused[i];
      return false;
    }
    peak[i] = std::max(peak[i], ++active[i]);
    return true;
  }
  void release(unsigned i) noexcept { --active[i]; }
};

// The server's certificate chain (DER, leaf first) and its leaf's key. No default
// constructor: an https_config that leaves it out does not compile.
struct tls_credentials {
  tls_credentials(tls::certificate_chain chain_, const tls_signer& key_) noexcept
      : chain(chain_), key(&key_) {}
  tls::certificate_chain chain;
  const tls_signer* key;
};

// True when `key` is the private half of the key in the leaf's (chain[0]) certificate. A
// mismatch would start cleanly and fail every handshake at the client (review M4R-8), so
// https_server refuses it at construction and the Linux builds at startup.
inline bool key_matches_leaf(tls::certificate_chain chain, const tls_signer& key) noexcept {
  if (chain.empty())
    return false;
  const auto cert = x509::parse(chain[0]);
  if (!cert || cert->key.algorithm != x509::key_algorithm::ec_p256)
    return false;
  return std::ranges::equal(cert->key.key, std::span<const std::byte>(key.public_key()));
}

// What a TLS build configures. The generator, the clock and the credentials have no
// default, so a composition that forgets one fails to compile; the generator is an
// HMAC-DRBG instantiated from the platform entropy source (RDSEED/RDRAND, getrandom, the
// simulator's seed).
struct https_config {
  tls_provider::random& random;
  tls::clock_ref clock; // tickets are off: the server reads it for nothing the clients see
  tls_credentials credentials;
  time::duration handshake_timeout = time::seconds(10);
};

// The largest server flight is its first (the chain plus about 400 bytes; tls README), and
// `out` holds it whole; a record of application data is at most `plain` plus its overhead.
inline constexpr std::size_t tls_out_size = 8192;
inline constexpr std::size_t tls_plain_size = 4096;
// A ClientHello split across records is reassembled here (curl's is under 1 KiB; one with
// a post-quantum key share about 2 KiB).
inline constexpr std::size_t tls_storage_size = 8192;
inline constexpr std::size_t max_chain_bytes = tls_out_size - 1024;

// The listeners give streams in the form from before decision 0096 (io::legacy_stream,
// every failure a value) because http takes that form; tls::stream_state takes the
// converted stream under it, and http gets the TLS stream's handle in the old form.
// Mirrored in examples/https/https_app.hpp: change both.
template <class T>
struct converted_of {
  using type = T;
};
template <class S>
struct converted_of<io::legacy_stream<S>> {
  using type = S;
};

// One TLS connection's memory.
template <class Stream>
struct tls_slot {
  using conn_type = tls::server<tls_provider, tls_signer>;
  using state_type = tls::stream_state<conn_type, typename converted_of<Stream>::type, frame_pools>;
  std::array<std::byte, tls::max_record> in{};
  std::array<std::byte, tls_out_size> out{};
  std::array<std::byte, tls_plain_size> plain{};
  std::array<std::byte, tls_storage_size> storage{};
  std::optional<conn_type> conn;
  std::optional<state_type> state;
  bool busy = false;
};

struct https_stats {
  std::uint64_t handshakes = 0, handshake_failures = 0;
};

template <io::stream_listener Listener>
class https_server {
public:
  using stream_type = typename Listener::stream_type;
  using slot_type = tls_slot<stream_type>;
  // The memory a TLS connection holds while it is served (README: per-connection cost).
  static constexpr std::size_t slot_bytes = sizeof(slot_type);

  explicit https_server(const https_config& c) noexcept
      : tls_cfg_{.random = c.random,
                 .clock = c.clock,
                 .certificates = c.credentials.chain,
                 .key = *c.credentials.key},
        timeout_(c.handshake_timeout) {
    std::size_t chain = 0;
    for (auto cert : c.credentials.chain)
      chain += cert.size() + 8;
    if (c.credentials.chain.empty() || chain > max_chain_bytes)
      vtr::panic("web-app: no certificate chain, or one over max_chain_bytes");
    if (!key_matches_leaf(c.credentials.chain, *c.credentials.key))
      vtr::panic("web-app: the key is not the leaf certificate's (or the leaf is not P-256)");
  }
  https_server(const https_server&) = delete;
  https_server& operator=(const https_server&) = delete;

  [[nodiscard]] const connection_budget& budget() const noexcept { return budget_; }
  [[nodiscard]] const https_stats& stats() const noexcept { return stats_; }
  [[nodiscard]] unsigned slots_in_use() const noexcept {
    unsigned n = 0;
    for (const auto& s : slots_)
      n += s.busy ? 1u : 0u;
    return n;
  }

  // Both accept loops until `stop`; every connection's frames from `frames`.
  template <io::stream_listener Plain, io::timer_service Timers, http::spawner Spawner,
            class Handler, class Frames>
  vtr::task<void> serve(Plain& plain, Listener& secure, Timers& t, Spawner& sp, buffer_pool& cp,
                        buffer_pool& rp, Handler& h, const http::server_config& cfg,
                        http::server_stats& st, io::cancel_token stop, Frames& frames) {
    co_await when_all(accept_plain(plain, t, sp, cp, rp, h, cfg, st, stop, frames),
                      accept_tls(secure, t, sp, cp, rp, h, cfg, st, stop, frames));
  }

  // The counters (report.hpp).
  template <class Emit>
  void report(Emit&& emit) const {
    const telemetry::counter c[] = {{"handshakes", stats_.handshakes},
                                    {"handshake_failures", stats_.handshake_failures},
                                    telemetry::gauge("plain_active", budget_.active[0]),
                                    telemetry::gauge("tls_active", budget_.active[1]),
                                    telemetry::peak("plain_peak", budget_.peak[0]),
                                    telemetry::peak("tls_peak", budget_.peak[1]),
                                    {"plain_refused", budget_.refused[0]},
                                    {"tls_refused", budget_.refused[1]},
                                    telemetry::gauge("slots_in_use", slots_in_use())};
    emit("https", std::span<const telemetry::counter>(c));
  }

private:
  slot_type* take_slot() noexcept {
    for (auto& s : slots_)
      if (!s.busy) {
        s.busy = true;
        return &s;
      }
    return nullptr;
  }

  template <io::stream_listener Plain, class Timers, class Spawner, class Handler, class Frames>
  vtr::task<void> accept_plain(Plain& l, Timers& t, Spawner& sp, buffer_pool& cp, buffer_pool& rp,
                               Handler& h, const http::server_config& cfg, http::server_stats& st,
                               io::cancel_token stop, Frames& frames) {
    using stream = typename Plain::stream_type;
    while (!stop.requested()) {
      auto s = co_await l.accept(stop);
      if (!s) {
        const auto action = io::after_failed_accept(s.error());
        if (action == io::accept_action::stop)
          co_return;
        ++st.accept_errors;
        if (action == io::accept_action::back_off)
          co_await io::pause_until(t, t.now() + cfg.accept_backoff, stop);
        continue;
      }
      if (!budget_.admit(connection_budget::plain)) {
        // As http::serve: a 503. Up to cfg.lingering_rejections close gracefully at once,
        // each in a task of its own (the 503, FIN, the request drained), so a request
        // already received does not turn the close into a reset the client may see instead
        // of the 503 (RFC 9293 3.10.4; review M4R-2). Past them, the accept loop writes the
        // 503 under a short deadline and closes at once.
        ++st.rejected_connections;
        static constexpr std::string_view busy = "HTTP/1.1 503 Service Unavailable\r\n"
                                                 "Content-Length: 0\r\n"
                                                 "Retry-After: 1\r\n"
                                                 "Connection: close\r\n\r\n";
        vtr::lease reply = rp.try_acquire(0);
        if (reply.capacity() >= busy.size()) {
          std::memcpy(reply.append(static_cast<std::uint32_t>(busy.size())).data(), busy.data(),
                      busy.size());
          if (st.rejecting < cfg.lingering_rejections) {
            ++st.rejecting;
            sp.spawn(reject_plain<stream>(std::allocator_arg, frames, std::move(*s), t,
                                          std::move(reply), cfg, st, stop));
            continue;
          }
          io::cancel_source src;
          typename Timers::deadline dl(t, src, t.now() + cfg.reject_timeout);
          (void)co_await s->write(std::move(reply), src.token());
        }
        s->close();
        continue;
      }
      if constexpr (requires { s->set_nodelay(true); })
        s->set_nodelay(true);
      ++st.active;
      sp.spawn(run_plain<stream>(std::allocator_arg, frames, std::move(*s), t, cp, rp, h, cfg, st,
                                 budget_, stop));
    }
  }

  // A rejected plain connection's graceful close, as http::serve's: the 503, FIN, then input
  // discarded into the reply's own buffer until the client's FIN, an error or the deadline
  // (reject_timeout + linger). Its frame comes from `frames` (frame_users counts
  // lingering_rejections), its deadline in the frame.
  template <class Stream, class Timers, class Frames>
  static vtr::task<void> reject_plain(std::allocator_arg_t, Frames&, Stream s, Timers& t,
                                      vtr::lease reply, const http::server_config& cfg,
                                      http::server_stats& st, io::cancel_token stop) {
    {
      io::linked_cancel_source src(stop);
      typename Timers::deadline dl(t, src.source(), t.now() + cfg.reject_timeout + cfg.linger);
      auto w = co_await s.write(std::move(reply), src.token());
      if (w.status && s.shutdown_write()) {
        vtr::lease drain = std::move(w.buffer);
        while (!drain.empty() && !src.token().requested()) {
          drain.clear();
          auto r = co_await s.read(std::move(drain), src.token());
          if (!r.status || *r.status == 0)
            break;
          drain = std::move(r.buffer);
        }
      }
      s.close();
    }
    --st.rejecting;
  }

  template <class Stream, class Timers, class Handler, class Frames>
  static vtr::task<void> run_plain(std::allocator_arg_t, Frames& f, Stream s, Timers& t,
                                   buffer_pool& cp, buffer_pool& rp, Handler& h,
                                   const http::server_config& cfg, http::server_stats& st,
                                   connection_budget& b, io::cancel_token stop) {
    {
      http::connection<Stream, Timers, Handler, Frames> c(s, t, cp, rp, h, cfg, st, f);
      co_await c.run(stop);
    }
    --st.active;
    b.release(connection_budget::plain);
  }

  template <class Timers, class Spawner, class Handler, class Frames>
  vtr::task<void> accept_tls(Listener& l, Timers& t, Spawner& sp, buffer_pool& cp, buffer_pool& rp,
                             Handler& h, const http::server_config& cfg, http::server_stats& st,
                             io::cancel_token stop, Frames& frames) {
    while (!stop.requested()) {
      auto s = co_await l.accept(stop);
      if (!s) {
        const auto action = io::after_failed_accept(s.error());
        if (action == io::accept_action::stop)
          co_return;
        ++st.accept_errors;
        if (action == io::accept_action::back_off)
          co_await io::pause_until(t, t.now() + cfg.accept_backoff, stop);
        continue;
      }
      if (!budget_.admit(connection_budget::secure)) {
        ++st.rejected_connections;
        s->close();
        continue;
      }
      slot_type* sl = take_slot(); // there is one: the budget allows no more than the slots
      VTR_ASSERT(sl != nullptr);
      if constexpr (requires { s->set_nodelay(true); })
        s->set_nodelay(true);
      ++st.active;
      sp.spawn(run_tls(std::allocator_arg, frames, std::move(*s), *sl, *this, t, cp, rp, h, cfg, st,
                       stop));
    }
  }

  template <class Timers, class Handler, class Frames>
  static vtr::task<void> run_tls(std::allocator_arg_t, Frames& f, stream_type s, slot_type& sl,
                                 https_server& self, Timers& t, buffer_pool& cp, buffer_pool& rp,
                                 Handler& h, const http::server_config& cfg, http::server_stats& st,
                                 io::cancel_token stop) {
    {
      sl.conn.emplace(self.tls_cfg_, sl.storage);
      auto& state =
          sl.state.emplace(*sl.conn, std::move(s),
                           tls::stream_buffers{.in = sl.in, .out = sl.out, .plain = sl.plain}, f);
      bool ok = false;
      {
        io::linked_cancel_source src(stop);
        typename Timers::deadline dl(t, src.source(), t.now() + self.timeout_);
        // A failure (an alert, ours or the peer's; the transport's) ends the connection as a
        // cancellation does; the catch only records (decision 0096 item 16).
        try {
          ok = co_await state.handshake(src.token());
        } catch (const vtr::failure&) {
          ok = false;
        }
      }
      if (ok) {
        ++self.stats_.handshakes;
        io::legacy_stream<decltype(state.handle())> ts(state.handle());
        http::connection<decltype(ts), Timers, Handler, Frames> c(ts, t, cp, rp, h, cfg, st, f);
        co_await c.run(stop);
      } else {
        ++self.stats_.handshake_failures;
      }
      state.close();
      co_await state.quiesce(); // the last send is done with the slot's buffers
      sl.state.reset();
      sl.conn.reset();
    }
    sl.busy = false;
    --st.active;
    self.budget_.release(connection_budget::secure);
  }

  tls::server_config<tls_provider, tls_signer> tls_cfg_;
  time::duration timeout_;
  connection_budget budget_{};
  https_stats stats_{};
  // The TLS memory, inside the server: a composition makes the server static (the
  // images' .bss), so it is counted in the image's memory rather than taken from a heap.
  std::array<slot_type, max_https_connections> slots_{};
};

} // namespace web_app
