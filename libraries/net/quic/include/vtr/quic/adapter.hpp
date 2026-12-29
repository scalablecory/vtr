// Runs QUIC over any io::datagram_socket and io::timer_service (decision 0063): a client
// connection, or a server endpoint with its connection slots, on one socket. Each turn it
// lets the application act (the handler), sends what the connections have, then waits for
// a datagram until the earliest connection timer, and feeds what arrives or fires what is
// due. A failed receive or send waits (1 ms doubling to 1 s) instead of retrying at once.
// wake() ends a wait early, for writes made outside the handler. A server's work depends on
// the connections that something happens to, not on how many there are.
//
// An empty datagram pool is answered at once (decision 0124), never waited out: a datagram
// to send stays with its connection, which sends it at a later turn, and the driver
// goes on to its wait; a datagram to receive is received into the driver's one reserve
// buffer and dropped (QUIC tolerates loss), so the driver suspends on the next receive
// completion, not on a timer, and does not spin while the pool stays empty. A send the
// socket refuses for want of space (no_buffer_space) is dropped the same way. Both are
// counted in driver_stats::no_buffer. The reserve is taken from the pool at the first wait
// that finds a buffer and held until the driver is destroyed; while the pool has given none
// at all, a wait lasts until the connections' next timer, wake() or `stop`.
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

// What a driver did; written only by its own coroutines.
struct driver_stats {
  std::uint64_t datagrams_in = 0, datagrams_out = 0, truncated = 0;
  // Datagrams dropped for want of a buffer (received into the reserve, a send not made or
  // refused with no_buffer_space), and waits begun with no buffer at all.
  std::uint64_t no_buffer = 0;
  std::uint64_t socket_errors = 0;
  std::uint64_t turns = 0; // server: handler and send-loop runs (one slot each)
};

template <io::datagram_socket Socket, io::timer_service Timers,
          class Frames = vtr::alloc::default_pool>
class driver {
  static_assert(vtr::frame_allocator_source<Frames>);

public:
  using endpoint_type = typename Socket::endpoint_type;
  // Of a server: so many turns before it looks at the socket again, so that many due timers do
  // not keep it from receiving. After a datagram it is fewer, since more may be there, but two:
  // one for the datagram's connection, and one of those that wait, whose number so sinks.
  static constexpr unsigned turns_between_looks = 64;
  static constexpr unsigned turns_after_datagram = 2;
  // How long at most it waits before it tries again to send, when it had no buffer.
  static constexpr time::duration longest_hold = time::milliseconds(16);

  driver(Socket& s, Timers& t, buffer_pool& pool, driver_stats& stats,
         Frames& frames = vtr::default_frames) noexcept
      : sock_(&s), timers_(&t), pool_(&pool), stats_(&stats), frames_(frames) {}

  [[nodiscard]] decltype(auto) coroutine_frame_allocator() const noexcept { return frames_.get(); }

  // Has the client connection, or every connection of the endpoint, a turn soon: its handler
  // runs again and what it has is sent. Of a server only this one, wake(connection), costs the
  // same for any number of connections.
  void wake() noexcept {
    all_ = true;
    end_wait();
  }
  // The same for one connection of the endpoint that serve runs, for who writes to it or
  // closes it outside its own turn, or has something for the handler to do there: without it
  // that waits until a datagram or a timer of that connection's. One that ended meanwhile gets
  // no turn; when a new client has its slot, that one gets a needless one.
  void wake(connection& which) noexcept {
    if (serving_ != nullptr)
      serving_->ready(which);
    end_wait();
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

  // Serves an endpoint until `stop`, by turns: a connection has one when a datagram went to
  // it, its timer is due, or wake() asked for it, and `handler(connection&)` runs at its
  // start. Nothing is done for the others, whose number does not matter. After at most
  // turns_between_looks turns the socket is looked at, however many more are due.
  //
  // When a datagram could not be sent (no buffer, or a failure), the connection keeps its turn
  // and those behind it wait, until a datagram finds a buffer to be received into, a wake(),
  // or 1 ms, doubling to longest_hold; due timers go on meanwhile.
  //
  // A connection its timer closed (the idle timeout, or the end of closing or draining) gets
  // one more run, so the handler sees its closed event: a closed slot is not run again, and
  // without that run a silent peer's state would outlive its connection. A datagram never
  // closes a server's connection at once (a stateless reset drains it). The connections
  // accepted advertise the pool's buffer size as their receive limit
  // (endpoint::limit_receive). A handler with `sent(connection&) noexcept` is told after each
  // turn's send loop, once what that turn packed has been handed to the socket (what
  // connection::send_ended then says of a stream was sent); one without it pays nothing.
  template <class Handler>
  vtr::task<void> serve(endpoint& ep, Handler& handler, io::cancel_token stop) {
    ep.limit_receive(pool_->buffer_size());
    time::duration backoff = time::milliseconds(1);
    std::array<std::byte, 1500> reply_buf{};
    const serving_scope scope(*this, ep);
    all_ = true;        // connections that were there before
    unsigned turns = 0; // since the last look at the socket
    bool held = false;  // a datagram could not be sent: only due timers have turns
    time::duration hold = time::milliseconds(1);
    while (!stop.requested()) {
      if (all_) {
        all_ = false;
        ep.ready_all();
      }
      const time::instant now = timers_->now();
      connection* const c = turns < turns_between_looks ? ep.next_turn(now, held) : nullptr;
      if (c != nullptr) {
        ++turns;
        ++stats_->turns;
        handler(*c);
        if (c->next_timeout() <= now) {
          c->on_timeout(now);
          if (c->state() == conn_state::closed) { // the idle timeout: its closed event
            ++stats_->turns;
            handler(*c);
            continue;
          }
        }
        const send_end sent = co_await send_all(*c, backoff, stop);
        if constexpr (requires { handler.sent(*c); })
          handler.sent(*c);
        if (sent != send_end::all)
          ep.ready(*c);
        if (sent == send_end::held)
          held = true;
        else
          hold = time::milliseconds(1);
        ep.settle(*c);
        continue;
      }
      // With turns left to give, only what the socket has already.
      time::instant at = !held && (all_ || ep.any_ready()) ? now : ep.next_timeout();
      turns = 0;
      if (held && now + hold < at) {
        at = now + hold;
        hold = hold < longest_hold ? hold * 2 : hold;
      }
      woken_ = false; // whom it was for is ready, and `at` knows
      vtr::lease in;
      const wait_result r = co_await wait(at, in, backoff, stop);
      if (r == wait_result::dropped)
        continue; // no connection saw it, and there is still no buffer
      held = false;
      if (r != wait_result::datagram)
        continue;
      turns = turns_between_looks - turns_after_datagram;
      const endpoint_type from = source_;
      const auto o = ep.receive(in.bytes(), to_path(from), timers_->now(), reply_buf);
      if (o.conn != nullptr)
        ep.ready(*o.conn);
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
  // A wait's end: a datagram in `in`; the timer, wake() or stop; a failure (counted, its
  // back-off waited); a datagram received into the reserve and dropped (counted).
  enum class wait_result : std::uint8_t { datagram, timeout, failed, dropped };
  // How a turn's sending ended: nothing is left; more is, after so many datagrams that the
  // others are next; or there was no buffer, or the socket did not take one.
  enum class send_end : std::uint8_t { all, more, held };

  // wake(connection)'s endpoint, while serve runs.
  struct serving_scope {
    serving_scope(driver& on, endpoint& ep) noexcept : of(on) { of.serving_ = &ep; }
    serving_scope(const serving_scope&) = delete;
    serving_scope& operator=(const serving_scope&) = delete;
    ~serving_scope() { of.serving_ = nullptr; }
    driver& of;
  };

  void end_wait() noexcept {
    woken_ = true;
    if (waiting_)
      waiting_->request_cancel();
  }

  // Sends everything `c` has, one datagram per buffer; with none free, what is left stays
  // with the connection (the header comment).
  vtr::task<send_end> send_all(connection& c, time::duration& backoff, io::cancel_token stop) {
    for (int i = 0; i < 64 && !stop.requested(); ++i) {
      vtr::lease out = pool_->try_acquire();
      if (out.empty()) {
        ++stats_->no_buffer;
        co_return send_end::held;
      }
      const auto d = c.send(out.spare(), timers_->now());
      if (d.size == 0)
        co_return send_end::all;
      out.commit(static_cast<std::uint32_t>(d.size));
      if (!co_await send_one(std::move(out), from_path<endpoint_type>(d.to), backoff, stop))
        co_return send_end::held;
    }
    co_return send_end::more;
  }

  vtr::task<bool> send_one(vtr::lease out, endpoint_type to, time::duration& backoff,
                           io::cancel_token stop) {
    auto s = co_await sock_->send_to(std::move(out), to, stop);
    if (!s.status) {
      const io::error e = s.status.error();
      if (e == io::error::no_buffer_space) {
        ++stats_->no_buffer; // dropped: exhaustion is not waited out
      } else if (e != io::error::canceled) {
        ++stats_->socket_errors;
        co_await back_off(backoff, stop);
      }
      co_return false;
    }
    ++stats_->datagrams_out;
    backoff = time::milliseconds(1);
    co_return true;
  }

  // Waits for a datagram until `at` (or a wake()); with the pool empty, receives into the
  // reserve and drops what comes (the header comment).
  vtr::task<wait_result> wait(time::instant at, vtr::lease& in, time::duration& backoff,
                              io::cancel_token stop) {
    if (woken_) {
      woken_ = false;
      co_return wait_result::timeout;
    }
    if (reserve_.empty())
      reserve_ = pool_->try_acquire();
    vtr::lease buf = pool_->try_acquire();
    const bool dropping = buf.empty();
    io::linked_cancel_source link(stop);
    if (dropping && reserve_.empty()) {
      ++stats_->no_buffer; // no buffer at all: only a timer, wake() or stop ends the wait
      waiting_ = &link.source();
      co_await io::pause_until(*timers_, at, link.token());
      waiting_ = nullptr;
      woken_ = false;
      co_return wait_result::timeout;
    }
    if (dropping) {
      reserve_.clear();
      buf = std::move(reserve_);
    }
    std::optional<typename Timers::deadline> dl;
    if (at != time::instant::max())
      dl.emplace(*timers_, link.source(), at);
    waiting_ = &link.source();
    auto c = co_await sock_->receive_from(std::move(buf), link.token());
    waiting_ = nullptr;
    woken_ = false;
    if (dropping)
      reserve_ = std::move(c.buffer);
    if (dropping && c.status) {
      ++stats_->no_buffer;
      co_return wait_result::dropped;
    }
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

  // The wait after a failure, `d` doubled for the next (up to 1 s).
  auto back_off(time::duration& d, io::cancel_token stop) noexcept {
    const time::instant until = timers_->now() + d;
    d = d * 2 > time::seconds(1) ? time::seconds(1) : d * 2;
    return io::pause_until(*timers_, until, stop);
  }

  Socket* sock_;
  Timers* timers_;
  buffer_pool* pool_;
  driver_stats* stats_;
  [[no_unique_address]] vtr::alloc::held_allocator<Frames> frames_;
  endpoint* serving_ = nullptr; // while serve runs
  io::cancel_source* waiting_ = nullptr;
  bool woken_ = false; // the next wait ends at once
  bool all_ = false;   // server: every connection has a turn
  // The buffer a wait receives into when the pool is empty (the datagram is dropped); taken
  // by the first wait that finds one, lent to each such receive and taken back from it.
  vtr::lease reserve_;
  endpoint_type source_{};
};

} // namespace vtr::quic
