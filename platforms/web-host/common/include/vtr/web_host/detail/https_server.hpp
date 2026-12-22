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

template <io::stream_listener Listener, class Frames, class Reports, class Versions>
https_server<Listener, Frames, Reports, Versions>::https_server(
    const web::tls_credentials& credentials, random::entropy_ref entropy, tls::clock_ref clock,
    time::duration handshake_timeout) noexcept
    : drbg_(drbg_or_panic(entropy)), signer_(signer_or_panic(credentials)),
      tls_cfg_{.random = drbg_, .clock = clock, .certificates = credentials.chain, .key = signer_},
      timeout_(handshake_timeout) {
  if constexpr (!std::is_same_v<Versions, h1_only>)
    tls_cfg_.alpn = Versions::alpn;
}

template <io::stream_listener Listener, class Frames, class Reports, class Versions>
template <io::stream_listener Plain, class Timers, class Spawner, class Handler>
vtr::task<void> https_server<Listener, Frames, Reports, Versions>::accept_plain(
    Plain& listener, Timers& t, Spawner& sp, buffer_pool& cp, buffer_pool& rp, Handler& h,
    const http::server_config& cfg, http::server_stats& st, io::cancel_token stop, Frames& frames) {
  using stream = typename Plain::stream_type;
  while (!stop.requested()) {
    auto accepted = co_await listener.accept(stop);
    if (!accepted) {
      const auto action = io::after_failed_accept(accepted.error());
      if (action == io::accept_action::stop)
        co_return;
      ++st.accept_errors;
      if (action == io::accept_action::back_off)
        co_await io::pause_until(t, t.now() + cfg.accept_backoff, stop);
      continue;
    }
    // Admitted but here past the spawn: its frame was refused (as http::serve's).
    const bool admitted = budget_.admit(connection_budget::plain);
    if (admitted) {
      if constexpr (requires { accepted->set_nodelay(true); })
        accepted->set_nodelay(true);
      ++st.active;
      bool started = false;
      try {
        started = http::spawn_started(sp, run_plain<stream>(std::allocator_arg, frames,
                                                            std::move(*accepted), t, cp, rp, h, cfg,
                                                            st, budget_, *memory_, stop));
      } catch (const vtr::out_of_space&) {
      }
      if (started)
        continue;
      --st.active;
      budget_.release(connection_budget::plain);
      ++st.frame_refusals;
    } else {
      ++st.rejected_connections;
    }
    // As http::serve: a 503. Up to cfg.lingering_rejections close gracefully at once, each
    // in a task of its own (the 503, FIN, the request drained), so a request already
    // received does not turn the close into a reset the client may see instead of the 503
    // (RFC 9293 3.10.4). Past them, or with its frame refused, the accept loop writes the
    // 503 under a short deadline and closes at once.
    vtr::lease reply = http::busy_reply(rp);
    if (!reply.empty()) {
      if (!admitted && st.rejecting < cfg.lingering_rejections) {
        ++st.rejecting;
        bool started = false;
        try {
          started = http::spawn_started(sp, reject_plain<stream>(std::allocator_arg, frames,
                                                                 std::move(*accepted), t,
                                                                 std::move(reply), cfg, st, stop));
        } catch (const vtr::out_of_space&) {
        }
        if (started)
          continue;
        --st.rejecting;
        ++st.frame_refusals;
      }
      io::cancel_source src;
      typename Timers::deadline dl(t, src, t.now() + cfg.reject_timeout);
      (void)co_await accepted->write(std::move(reply), src.token());
    }
    accepted->close();
  }
}

// A rejected plain connection's graceful close, as http::serve's: the 503, FIN, then input
// discarded into the reply's own buffer until the client's FIN, an error or the deadline
// (reject_timeout + linger). Its frame comes from `frames`, its deadline in the frame.
template <io::stream_listener Listener, class Frames, class Reports, class Versions>
template <class Stream, class Timers>
vtr::task<void> https_server<Listener, Frames, Reports, Versions>::reject_plain(
    std::allocator_arg_t, Frames&, Stream&& in, Timers& t, vtr::lease&& reply_in,
    const http::server_config& cfg, http::server_stats& st, io::cancel_token stop) {
  Stream s = std::move(in);
  vtr::lease reply = std::move(reply_in);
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

template <io::stream_listener Listener, class Frames, class Reports, class Versions>
template <class Stream, class Timers, class Handler>
vtr::task<void> https_server<Listener, Frames, Reports, Versions>::run_plain(
    std::allocator_arg_t, Frames& f, Stream&& in, Timers& t, buffer_pool& cp, buffer_pool& rp,
    Handler& h, const http::server_config& cfg, http::server_stats& st, connection_budget& b,
    alloc::arena_memory& memory, io::cancel_token stop) {
  Stream s = std::move(in);
  bool refused = false;
  {
    http::connection<Stream, Timers, Handler, Frames> c(s, t, cp, rp, h, cfg, st, f, memory);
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
  b.release(connection_budget::plain);
}

template <io::stream_listener Listener, class Frames, class Reports, class Versions>
template <class Timers, class Spawner, class Handler>
vtr::task<void> https_server<Listener, Frames, Reports, Versions>::accept_tls(
    Listener& listener, Timers& t, Spawner& sp, buffer_pool& cp, buffer_pool& rp, Handler& h,
    const http::server_config& cfg, http::server_stats& st, io::cancel_token stop, Frames& frames) {
  while (!stop.requested()) {
    auto accepted = co_await listener.accept(stop);
    if (!accepted) {
      const auto action = io::after_failed_accept(accepted.error());
      if (action == io::accept_action::stop)
        co_return;
      ++st.accept_errors;
      if (action == io::accept_action::back_off)
        co_await io::pause_until(t, t.now() + cfg.accept_backoff, stop);
      continue;
    }
    if (!budget_.admit(connection_budget::secure)) {
      ++st.rejected_connections;
      accepted->close();
      continue;
    }
    slot_type* sl = take_slot();
    if (sl == nullptr) { // the heap refused: exhaustion, so the connection is closed
      budget_.release(connection_budget::secure);
      ++st.rejected_connections;
      accepted->close();
      continue;
    }
    if constexpr (requires { accepted->set_nodelay(true); })
      accepted->set_nodelay(true);
    ++st.active;
    // A refused frame leaves the stream here: closed at once (no handshake, so no 503),
    // counted.
    bool started = false;
    try {
      started = http::spawn_started(sp, run_tls(std::allocator_arg, frames, std::move(*accepted),
                                                *sl, *this, t, cp, rp, h, cfg, st, stop));
    } catch (const vtr::out_of_space&) {
    }
    if (started)
      continue;
    give_slot(sl);
    --st.active;
    budget_.release(connection_budget::secure);
    ++st.frame_refusals;
    accepted->close();
  }
}

template <io::stream_listener Listener, class Frames, class Reports, class Versions>
template <class Timers, class Handler>
vtr::task<void> https_server<Listener, Frames, Reports, Versions>::run_tls(
    std::allocator_arg_t, Frames& f, stream_type&& in, slot_type& sl, https_server& self, Timers& t,
    buffer_pool& cp, buffer_pool& rp, Handler& h, const http::server_config& cfg,
    http::server_stats& st, io::cancel_token stop) {
  {
    sl.conn.emplace(self.tls_cfg_, sl.storage);
    // `in` moves into the slot before the first suspension (https.hpp's run_* comment).
    auto& state =
        sl.state.emplace(*sl.conn, std::move(in),
                         tls::stream_buffers{.in = sl.in, .out = sl.out, .plain = sl.plain}, f);
    bool ok = false;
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
        ok = co_await state.handshake(src.token());
        if constexpr (requires {
                        self.reports_.handshake_error(io::error::canceled, false, false,
                                                      std::uint8_t{}, false);
                      }) {
          if (!ok) {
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
        ok = false;
      }
    }
    if (ok) {
      ++self.stats_.handshakes;
      if constexpr (reports_anything<Reports>)
        self.reports_.handshake(sl.conn->server_name(), sl.conn->alpn());
      io::legacy_stream<decltype(state.handle())> ts(state.handle());
      bool served = false;
      // A frame the connection needed was refused: it ends, counted (decision 0124).
      try {
        if constexpr (!std::is_same_v<Versions, h1_only>) {
          if (sl.conn->alpn() == "h2") { // RFC 9113 3.2: HTTP/2 from the first octet
            co_await self.versions_.serve(ts, t, cp, rp, h, *self.memory_, stop);
            served = true;
          }
        }
        if (!served) {
          http::connection<decltype(ts), Timers, Handler, Frames> c(ts, t, cp, rp, h, cfg, st, f,
                                                                    *self.memory_);
          co_await c.run(stop);
        }
      } catch (const vtr::out_of_space&) {
        ++st.frame_refusals;
      }
    } else {
      ++self.stats_.handshake_failures;
      if constexpr (reports_anything<Reports>) {
        const auto alert = state.failure();
        self.reports_.handshake_failed(alert.has_value(),
                                       alert ? static_cast<std::uint8_t>(*alert) : std::uint8_t{0},
                                       state.peer_failed());
      }
    }
    state.close();
    co_await state.quiesce(); // the last send is done with the slot's buffers
    sl.state.reset();
    sl.conn.reset();
  }
  self.give_slot(&sl);
  --st.active;
  self.budget_.release(connection_budget::secure);
}

} // namespace vtr::web_host
