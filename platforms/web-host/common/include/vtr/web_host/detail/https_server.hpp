// The bodies of <vtr/web_host/https.hpp>'s https_server and its key helpers.
#pragma once

#include <vtr/core/panic.hpp>

namespace vtr::web_host {

inline crypto::hmac_drbg drbg_or_panic(random::entropy_ref entropy) noexcept {
  auto drbg = crypto::hmac_drbg::instantiate({.entropy = entropy});
  if (!drbg)
    vtr::panic("https: no DRBG (the entropy source failed)");
  return std::move(*drbg);
}

inline tls_signer signer_or_panic(const web::tls_credentials& credentials) noexcept {
  auto key = tls_signer::from_private(credentials.key);
  if (!key)
    vtr::panic("https: the private key is not a P-256 scalar");
  std::size_t chain = 0;
  for (auto cert : credentials.chain)
    chain += cert.size() + 8;
  if (credentials.chain.empty() || chain > max_chain_bytes)
    vtr::panic("https: no certificate chain, or one over max_chain_bytes");
  if (!key_matches_leaf(credentials.chain, *key))
    vtr::panic("https: the key is not the leaf certificate's (or the leaf is not P-256)");
  return std::move(*key);
}

template <io::stream_listener Listener, class Frames, class Reports, class Versions, class Provider>
https_server<Listener, Frames, Reports, Versions, Provider>::https_server(
    const web::tls_credentials& credentials, random::entropy_ref entropy, tls::clock_ref clock,
    time::duration handshake_timeout) noexcept
    : drbg_(drbg_or_panic(entropy)), signer_(signer_or_panic(credentials)),
      tls_cfg_{.random = drbg_,
               .clock = clock,
               .certificates = credentials.chain,
               .key = signer_,
               .cpu = cpu_crypto_features()},
      timeout_(handshake_timeout) {
  if constexpr (!std::is_same_v<Versions, h1_only>)
    tls_cfg_.alpn = Versions::alpn;
}

template <io::stream_listener Listener, class Frames, class Reports, class Versions, class Provider>
template <class Stream, class Timers, class Spawner, class Handler>
struct https_server<Listener, Frames, Reports, Versions, Provider>::plain_policy {
  https_server& self;
  Timers& timers;
  Spawner& spawner;
  buffer_pool& conn_pool;
  buffer_pool& resp_pool;
  Handler& handler;
  const http::server_config& cfg;
  http::server_stats& stats;
  Frames& frames;

  io::accept_gate& gate() noexcept { return stats.accept_gate; }
  std::uint64_t& accept_errors() noexcept { return stats.accept_errors; }
  std::uint64_t active() const noexcept { return stats.active; }
  time::duration backoff() const noexcept { return cfg.accept_backoff; }
  time::duration reply_timeout() const noexcept { return cfg.reject_timeout; }

  [[gnu::always_inline]] io::admission admit(Stream& accepted, io::cancel_token stop) {
    // Admitted but here past the spawn: its frame was refused (as http::serve's).
    const bool admitted = self.budget_.admit(connection_budget::plain);
    if (admitted) {
      io::no_delay(accepted);
      ++stats.active;
      bool started = false;
      try {
        started = http::spawn_started(
            spawner, run_plain<Stream>(std::allocator_arg, frames, std::move(accepted), timers,
                                       conn_pool, resp_pool, handler, cfg, stats, self, stop));
      } catch (const vtr::out_of_space&) {
      }
      if (started)
        return {.taken = true, .reply = {}};
      --stats.active;
      self.budget_.release(connection_budget::plain);
      ++stats.frame_refusals;
    } else {
      ++stats.rejected_connections;
    }
    // As http::serve: a 503. Up to cfg.lingering_rejections close gracefully at once, each
    // in a task of its own (the 503, FIN, the request drained), so a request already
    // received does not turn the close into a reset the client may see instead of the 503
    // (RFC 9293 3.10.4). Past them, or with its frame refused, the accept loop writes the
    // 503 under a short deadline and closes at once.
    vtr::lease reply = http::busy_reply(resp_pool, handler);
    if (!reply.empty() && !admitted && stats.rejecting < cfg.lingering_rejections) {
      ++stats.rejecting;
      bool started = false;
      try {
        started = http::spawn_started(spawner, reject_plain<Stream>(std::allocator_arg, frames,
                                                                    std::move(accepted), timers,
                                                                    std::move(reply), cfg, stats));
      } catch (const vtr::out_of_space&) {
      }
      if (started)
        return {.taken = true, .reply = {}};
      --stats.rejecting;
      ++stats.frame_refusals;
    }
    // A refused lingering spawn threw before its frame existed: `reply` is still ours.
    return {.taken = false, .reply = std::move(reply)}; // NOLINT(bugprone-use-after-move)
  }
};

// A rejected plain connection's graceful close, as http::serve's: the 503, FIN, then input
// discarded into the reply's own buffer until the client's FIN, an error or the deadline
// (reject_timeout + linger), which is short: the server's stop cuts none of it, `cfg.cut` does.
// Its frame comes from `frames`, its deadline in the frame.
template <io::stream_listener Listener, class Frames, class Reports, class Versions, class Provider>
template <class Stream, class Timers>
vtr::task<void> https_server<Listener, Frames, Reports, Versions, Provider>::reject_plain(
    std::allocator_arg_t, Frames&, Stream&& in, Timers& t, vtr::lease&& reply_in,
    const http::server_config& cfg, http::server_stats& st) {
  Stream s = std::move(in);
  vtr::lease reply = std::move(reply_in);
  {
    io::linked_cancel_source src(cfg.cut);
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

template <io::stream_listener Listener, class Frames, class Reports, class Versions, class Provider>
template <class Stream, class Timers, class Handler>
vtr::task<void> https_server<Listener, Frames, Reports, Versions, Provider>::run_plain(
    std::allocator_arg_t, Frames& f, Stream&& in, Timers& t, buffer_pool& cp, buffer_pool& rp,
    Handler& h, const http::server_config& cfg, http::server_stats& st, https_server& self,
    io::cancel_token stop) {
  Stream s = std::move(in);
  bool refused = false;
  if constexpr (reports_events<Reports>) {
    // The event log follows the connection (delivery.hpp): a handler copy for it.
    connection_watch conn;
    self.connection_started(conn, s, false);
    conn.responses_told(); // HTTP/1.1: http::connection tells each response written
    Handler served = handler_for(h, conn);
    {
      http::connection<Stream, Timers, Handler, Frames> c(s, t, cp, rp, served, cfg, st, f,
                                                          *self.memory_);
      try {
        co_await c.run(stop);
      } catch (const vtr::out_of_space&) { // a frame the connection needed was refused
        refused = true;
      }
    }
    self.connection_ended(conn);
  } else {
    http::connection<Stream, Timers, Handler, Frames> c(s, t, cp, rp, h, cfg, st, f, *self.memory_);
    try {
      co_await c.run(stop);
    } catch (const vtr::out_of_space&) { // a frame the connection needed was refused
      refused = true;
    }
  }
  if (refused) [[unlikely]] {
    ++st.frame_refusals;
    s.close();
  }
  --st.active;
  self.budget_.release(connection_budget::plain);
  st.accept_gate.connection_ended();
}

template <io::stream_listener Listener, class Frames, class Reports, class Versions, class Provider>
template <class Stream>
void https_server<Listener, Frames, Reports, Versions, Provider>::connection_started(
    connection_watch& conn, Stream& transport, bool secure) const noexcept {
  io::ipv6_address peer{};
  if constexpr (http::peer_stream<Stream>)
    peer = io::ipv6_endpoint(transport.peer_endpoint()).address();
  reports_.events->connection_started(conn, peer, secure);
  conn.follow(transport);
}

template <io::stream_listener Listener, class Frames, class Reports, class Versions, class Provider>
void https_server<Listener, Frames, Reports, Versions, Provider>::connection_ended(
    connection_watch& conn) const noexcept {
  reports_.events->connection_ended(conn);
}

template <io::stream_listener Listener, class Frames, class Reports, class Versions, class Provider>
template <class Timers, class Spawner, class Handler>
struct https_server<Listener, Frames, Reports, Versions, Provider>::tls_policy {
  https_server& self;
  Timers& timers;
  Spawner& spawner;
  buffer_pool& conn_pool;
  buffer_pool& resp_pool;
  Handler& handler;
  const http::server_config& cfg;
  http::server_stats& stats;
  Frames& frames;

  io::accept_gate& gate() noexcept { return stats.accept_gate; }
  std::uint64_t& accept_errors() noexcept { return stats.accept_errors; }
  std::uint64_t active() const noexcept { return stats.active; }
  time::duration backoff() const noexcept { return cfg.accept_backoff; }

  [[gnu::always_inline]] bool admit(stream_type& accepted, io::cancel_token stop) {
    if (!self.budget_.admit(connection_budget::secure)) {
      ++stats.rejected_connections;
      return false;
    }
    slot_type* sl = self.take_slot();
    if (sl == nullptr) { // the heap refused: exhaustion, so the connection is closed
      self.budget_.release(connection_budget::secure);
      ++stats.rejected_connections;
      return false;
    }
    io::no_delay(accepted);
    ++stats.active;
    // A refused frame leaves the stream here: closed at once (no handshake, so no 503),
    // counted.
    bool started = false;
    try {
      started = http::spawn_started(
          spawner, run_tls(std::allocator_arg, frames, std::move(accepted), *sl, self, timers,
                           conn_pool, resp_pool, handler, cfg, stats, stop));
    } catch (const vtr::out_of_space&) {
    }
    if (started)
      return true;
    self.give_slot(sl);
    --stats.active;
    self.budget_.release(connection_budget::secure);
    ++stats.frame_refusals;
    return false;
  }
};

template <io::stream_listener Listener, class Frames, class Reports, class Versions, class Provider>
template <class Timers, class Handler>
vtr::task<void> https_server<Listener, Frames, Reports, Versions, Provider>::run_tls(
    std::allocator_arg_t, Frames& f, stream_type&& in, slot_type& sl, https_server& self, Timers& t,
    buffer_pool& cp, buffer_pool& rp, Handler& h, const http::server_config& cfg,
    http::server_stats& st, io::cancel_token stop) {
  {
    // Whether the handshake completed, and its operation in the event log (decision 0244): an
    // empty token without one, which then takes no byte beside the flag in this frame.
    // With the event log also the connection it follows (delivery.hpp), the handshake's
    // parent, and the handler's copy for it.
    struct no_connection {};
    struct no_handler {};
    struct no_waits {};
    constexpr bool followed = reports_events<Reports>;
    // With the event log, where the reads' waits go (tls_pump_marks' `waits`): the events
    // and the handshake's deadline.
    struct read_waits {
      typename reports_events_of<Reports>::type events = nullptr;
      time::instant until{};
    };
    struct handshake_outcome {
      bool ok = false;
      [[no_unique_address]] decltype(self.reports_.handshake_started(io::ipv6_address{})) op;
      [[no_unique_address]] std::conditional_t<followed, connection_watch, no_connection> conn;
      [[no_unique_address]] std::conditional_t<followed, std::optional<Handler>, no_handler> served;
      [[no_unique_address]] std::conditional_t<followed, read_waits, no_waits> waits;
    } shake;
    if constexpr (followed) {
      io::ipv6_address peer{};
      if constexpr (http::peer_stream<stream_type>)
        peer = io::ipv6_endpoint(in.peer_endpoint()).address();
      self.reports_.events->connection_started(shake.conn, peer, true);
      shake.op = self.reports_.handshake_started(peer, &shake.conn);
      shake.served.emplace(handler_for(h, shake.conn));
    }
    sl.conn.emplace(self.tls_cfg_, sl.storage);
    // `in` moves into the slot before the first suspension (https.hpp's run_* comment).
    auto& state =
        sl.state.emplace(*sl.conn, std::move(in),
                         tls::stream_buffers{.in = sl.in, .out = sl.out, .plain = sl.plain}, f);
    if constexpr (followed) {
      shake.conn.follow_tls(state);
      // The deadline below's, read the same way a moment before it.
      shake.waits = {.events = self.reports_.events, .until = t.now() + self.timeout_};
      auto& hook = state.hook();
      hook.wait_ctx = &shake;
      hook.waits = [](void* ctx, tls_pump_marks::read_told what) noexcept {
        auto& s = *static_cast<handshake_outcome*>(ctx);
        // tls_waits.hpp's, found on the events' type.
        if (what == tls_pump_marks::read_told::flight)
          tls_flight_waiting(*s.waits.events, s.op, s.waits.until);
        else
          tls_record_waiting(*s.waits.events, s.conn,
                             what == tls_pump_marks::read_told::record_over);
      };
    }
    {
      io::linked_cancel_source src(stop);
      typename Timers::deadline dl(t, src.source(), t.now() + self.timeout_);
      // A failure (an alert, ours or the peer's; the transport's) ends the connection as a
      // cancellation does; the catch only records (decision 0096 item 16).
      if constexpr (requires {
                      self.reports_.handshake_error(io::error::canceled, false, false,
                                                    std::uint8_t{}, false);
                    }) {
        static_assert(noexcept(self.reports_.handshake_error(io::error::canceled, false, false,
                                                             std::uint8_t{}, false)),
                      "handshake_error must be noexcept");
      }
      try {
        shake.ok = co_await state.handshake(src.token());
        if constexpr (requires {
                        self.reports_.handshake_error(io::error::canceled, false, false,
                                                      std::uint8_t{}, false);
                      }) {
          if (!shake.ok) {
            const auto alert = state.failure();
            self.reports_.handshake_error(
                io::error::canceled, stop.requested(), alert.has_value(),
                alert ? static_cast<std::uint8_t>(*alert) : std::uint8_t{}, state.peer_failed());
          }
        }
      } catch (const vtr::failure& error) {
        if constexpr (requires {
                        self.reports_.handshake_error(error.code(), false, false, std::uint8_t{},
                                                      false);
                      }) {
          const auto alert = state.failure();
          self.reports_.handshake_error(error.code(), stop.requested(), alert.has_value(),
                                        alert ? static_cast<std::uint8_t>(*alert) : std::uint8_t{},
                                        state.peer_failed());
        }
        shake.ok = false;
      }
    }
    if (shake.ok) {
      ++self.stats_.handshakes;
      if constexpr (reports_anything<Reports>)
        self.reports_.handshake(shake.op, sl.conn->server_name(), sl.conn->alpn());
      io::legacy_stream<decltype(state.handle())> ts(state.handle());
      bool served = false;
      // A frame the connection needed was refused: it ends, counted (decision 0124).
      try {
        if constexpr (!std::is_same_v<Versions, h1_only>) {
          if (sl.conn->alpn() == "h2") { // RFC 9113 3.2: HTTP/2 from the first octet
            if constexpr (followed)
              shake.conn.responses_told(); // HTTP/2 tells each stream's response written
            co_await self.versions_.serve(ts, t, cp, rp, handler_of(h, shake.served), *self.memory_,
                                          stop);
            served = true;
          }
        }
        if (!served) {
          if constexpr (followed)
            shake.conn.responses_told(); // HTTP/1.1 tells each response written
          http::connection<decltype(ts), Timers, Handler, Frames> c(
              ts, t, cp, rp, handler_of(h, shake.served), cfg, st, f, *self.memory_);
          co_await c.run(stop);
        }
      } catch (const vtr::out_of_space&) {
        ++st.frame_refusals;
      }
    } else {
      ++self.stats_.handshake_failures;
      if constexpr (reports_anything<Reports>) {
        const auto alert = state.failure();
        self.reports_.handshake_failed(shake.op, alert.has_value(),
                                       alert ? static_cast<std::uint8_t>(*alert) : std::uint8_t{0},
                                       state.peer_failed());
      }
    }
    if constexpr (followed) {
      state.hook().waits = nullptr; // the connection's operation has ended
      self.connection_ended(shake.conn);
    }
    state.close();
    co_await state.quiesce(); // the last send is done with the slot's buffers
    sl.state.reset();
    sl.conn.reset();
  }
  self.give_slot(&sl);
  --st.active;
  self.budget_.release(connection_budget::secure);
  st.accept_gate.connection_ended();
}

} // namespace vtr::web_host
