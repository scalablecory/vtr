// Runs QUIC over any io::datagram_socket and io::timer_service (decision 0063): a client
// connection, or a server endpoint with its connection slots, on one socket. Each turn it
// lets the application act (the handler), sends what the connections have, then waits for
// a datagram until the earliest connection timer, and feeds what arrives or fires what is
// due. A failed receive or send, or no free buffer, waits (1 ms doubling to 1 s) instead
// of retrying at once; a timer that cannot be armed is counted and the wait is bounded by
// the same back-off. wake() ends a wait early, for writes made outside the handler.
//
// One socket: the connection's local path index is always 0 here. Client migration to a
// second socket is the connection's API (migrate) and is not wired in this driver.
#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <vtr/coro/task.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/quic/connection.hpp>
#include <vtr/quic/endpoint.hpp>

namespace vtr::quic {

inline path_address to_path(const io::ipv4_endpoint& e) noexcept {
  path_address p;
  const std::uint32_t v = e.address().value;
  for (int i = 0; i < 4; ++i)
    p.host[static_cast<std::size_t>(i)] = static_cast<std::byte>(v >> (24 - 8 * i));
  p.host_len = 4;
  p.port = e.port();
  return p;
}
inline path_address to_path(const io::ipv6_endpoint& e) noexcept {
  path_address p;
  const auto& b = e.address().bytes;
  for (std::size_t i = 0; i < 16; ++i)
    p.host[i] = static_cast<std::byte>(b[i]);
  p.host_len = 16;
  p.port = e.port();
  return p;
}
template <class E>
E from_path(const path_address& p) noexcept {
  if constexpr (std::is_same_v<E, io::ipv4_endpoint>) {
    std::uint32_t v = 0;
    for (std::size_t i = 0; i < 4; ++i)
      v = (v << 8) | static_cast<std::uint8_t>(p.host[i]);
    return E(io::ipv4_address{v}, p.port);
  } else {
    io::ipv6_address a;
    for (std::size_t i = 0; i < 16; ++i)
      a.bytes[i] = static_cast<std::uint8_t>(p.host[i]);
    return E(a, p.port);
  }
}

struct driver_stats {
  std::uint64_t datagrams_in = 0, datagrams_out = 0, truncated = 0;
  std::uint64_t no_buffer = 0, socket_errors = 0, timer_failures = 0;
  std::uint64_t turns = 0; // server: handler and send-loop runs (one slot each)
};

template <io::datagram_socket Socket, io::timer_service Timers,
          class Frames = vtr::alloc::default_pool>
class driver {
  static_assert(vtr::frame_allocator_source<Frames>);

public:
  using endpoint_type = typename Socket::endpoint_type;

  driver(Socket& s, Timers& t, buffer_pool& pool, driver_stats& stats,
         Frames& frames = vtr::default_frames) noexcept
      : sock_(&s), timers_(&t), pool_(&pool), stats_(&stats), frames_(frames) {}

  [[nodiscard]] decltype(auto) coroutine_frame_allocator() const noexcept { return frames_.get(); }

  // Ends the current wait (the handler runs again soon).
  void wake() noexcept {
    woken_ = true;
    if (waiting_)
      waiting_->request_cancel();
  }

  // Runs a client connection (already connect()ed) until it is closed or `stop`.
  // `handler(connection&)` runs every turn: poll events, read, write.
  template <class Handler>
  vtr::task<void> run(connection& c, Handler& handler, io::cancel_token stop) {
    time::duration backoff = time::milliseconds(1);
    while (!stop.requested() && c.state() != conn_state::closed) {
      handler(c);
      co_await send_all(c, backoff, stop);
      const time::instant at = c.next_timeout();
      if (at <= timers_->now()) {
        c.on_timeout(timers_->now());
        continue;
      }
      vtr::lease in;
      const wait_result r = co_await wait(at, in, backoff, stop);
      if (r == wait_result::datagram)
        c.receive(in.bytes(), to_path(source_), 0, timers_->now());
      else if (r == wait_result::timeout && timers_->now() >= c.next_timeout())
        c.on_timeout(timers_->now());
    }
    handler(c);
  }

  // Serves an endpoint until `stop`. `handler(connection&)` runs for a slot that is not
  // idle when a datagram went to it, its timer is due, or after a wait that ended without
  // a datagram (a timer or wake()); a datagram costs the handler and send loop of its own
  // connection only, not of every slot (review P11Q-40).
  template <class Handler>
  vtr::task<void> serve(endpoint& ep, Handler& handler, io::cancel_token stop) {
    time::duration backoff = time::milliseconds(1);
    std::array<std::byte, 1500> reply_buf{};
    bool all = true;
    const connection* only = nullptr;
    while (!stop.requested()) {
      time::instant at = time::instant::max();
      const time::instant now = timers_->now();
      for (connection* c : ep.slots()) {
        if (c->state() == conn_state::idle || c->state() == conn_state::closed)
          continue;
        if (all || c == only || c->next_timeout() <= now) {
          ++stats_->turns;
          handler(*c);
          if (c->next_timeout() <= now)
            c->on_timeout(now);
          co_await send_all(*c, backoff, stop);
        }
        const time::instant t = c->next_timeout();
        at = t < at ? t : at;
      }
      all = false;
      only = nullptr;
      if (at <= timers_->now())
        continue;
      vtr::lease in;
      const wait_result r = co_await wait(at, in, backoff, stop);
      if (r != wait_result::datagram) {
        all = true;
        continue;
      }
      const endpoint_type from = source_;
      const auto o = ep.receive(in.bytes(), to_path(from), timers_->now(), reply_buf);
      only = o.conn;
      if (o.reply) {
        vtr::lease out = std::move(in);
        out.clear(out.headroom());
        const auto spare = out.spare();
        if (spare.size() >= o.reply) {
          for (std::size_t i = 0; i < o.reply; ++i)
            spare[i] = reply_buf[i];
          out.commit(static_cast<std::uint32_t>(o.reply));
          co_await send_one(std::move(out), from, backoff, stop);
        }
      }
    }
  }

private:
  enum class wait_result : std::uint8_t { datagram, timeout, failed };

  // Sends everything `c` has, one datagram per buffer.
  vtr::task<void> send_all(connection& c, time::duration& backoff, io::cancel_token stop) {
    for (int i = 0; i < 64 && !stop.requested(); ++i) {
      vtr::lease out = pool_->try_acquire();
      if (out.empty()) {
        ++stats_->no_buffer;
        co_await back_off(backoff, stop);
        co_return;
      }
      const auto d = c.send(out.spare(), timers_->now());
      if (d.size == 0)
        co_return;
      out.commit(static_cast<std::uint32_t>(d.size));
      if (!co_await send_one(std::move(out), from_path<endpoint_type>(d.to), backoff, stop))
        co_return;
    }
  }

  vtr::task<bool> send_one(vtr::lease out, endpoint_type to, time::duration& backoff,
                           io::cancel_token stop) {
    auto s = co_await sock_->send_to(std::move(out), to, stop);
    if (!s.status) {
      if (s.status.error() != io::error::canceled) {
        ++stats_->socket_errors;
        co_await back_off(backoff, stop);
      }
      co_return false;
    }
    ++stats_->datagrams_out;
    backoff = time::milliseconds(1);
    co_return true;
  }

  // Waits for a datagram until `at` (or a wake()).
  vtr::task<wait_result> wait(time::instant at, vtr::lease& in, time::duration& backoff,
                              io::cancel_token stop) {
    if (woken_) {
      woken_ = false;
      co_return wait_result::timeout;
    }
    vtr::lease buf = pool_->try_acquire();
    if (buf.empty()) {
      ++stats_->no_buffer;
      co_await back_off(backoff, stop);
      co_return wait_result::failed;
    }
    io::linked_cancel_source link(stop);
    std::optional<typename Timers::deadline> dl;
    if (at != time::instant::max()) {
      dl.emplace(*timers_, link.source(), at);
      if (!dl->active()) {
        // No timer: wait a bounded time instead, so the connection's timers still run.
        ++stats_->timer_failures;
        dl.reset();
        co_await back_off(backoff, stop);
        co_return wait_result::timeout;
      }
    }
    waiting_ = &link.source();
    auto c = co_await sock_->receive_from(std::move(buf), link.token());
    waiting_ = nullptr;
    woken_ = false;
    if (!c.status) {
      if (c.status.error() == io::error::canceled)
        co_return wait_result::timeout;
      ++stats_->socket_errors;
      co_await back_off(backoff, stop);
      co_return wait_result::failed;
    }
    ++stats_->datagrams_in;
    if (c.status->truncated) {
      ++stats_->truncated; // a datagram larger than the buffer: not QUIC we can read
      co_return wait_result::failed;
    }
    source_ = c.status->source;
    in = std::move(c.buffer);
    backoff = time::milliseconds(1);
    co_return wait_result::datagram;
  }

  vtr::task<void> back_off(time::duration& d, io::cancel_token stop) {
    if (!co_await io::pause_until(*timers_, timers_->now() + d, stop) && !stop.requested())
      ++stats_->timer_failures;
    d = d * 2 > time::seconds(1) ? time::seconds(1) : d * 2;
  }

  Socket* sock_;
  Timers* timers_;
  buffer_pool* pool_;
  driver_stats* stats_;
  [[no_unique_address]] vtr::alloc::held_allocator<Frames> frames_;
  io::cancel_source* waiting_ = nullptr;
  bool woken_ = false;
  endpoint_type source_{};
};

} // namespace vtr::quic
