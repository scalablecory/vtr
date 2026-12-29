// The bodies of adapter.hpp's functions. Their declarations and contracts are in
// `../adapter.hpp`, which includes this file at its end; included first, it includes
// adapter.hpp, which then finishes this file's definitions.
#pragma once

#include <vtr/quic/adapter.hpp> // IWYU pragma: keep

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

template <io::datagram_socket Socket, io::timer_service Timers, class Frames>
template <class Handler>
vtr::task<void> driver<Socket, Timers, Frames>::run(connection& c, Handler& handler,
                                                    io::cancel_token stop) {
  while (!stop.requested() && c.state() != conn_state::closed) {
    handler(c);
    co_await send_all(c, stop);
    const time::instant at = c.next_timeout();
    if (at <= timers_->now()) {
      c.on_timeout(timers_->now());
      continue;
    }
    vtr::lease in;
    const wait_result r = co_await wait(at, in, stop);
    if (r == wait_result::datagram)
      c.receive(in.bytes(), to_path(source_), 0, timers_->now());
    else if (r == wait_result::timeout && timers_->now() >= c.next_timeout())
      c.on_timeout(timers_->now());
  }
  handler(c);
}

template <io::datagram_socket Socket, io::timer_service Timers, class Frames>
template <class Handler>
vtr::task<void> driver<Socket, Timers, Frames>::serve(endpoint& ep, Handler& handler,
                                                      io::cancel_token stop) {
  ep.limit_receive(pool_->buffer_size());
  std::array<std::byte, 1500> reply_buf{};
  const serving_scope scope(*this, ep);
  all_ = true;        // connections that were there before
  unsigned turns = 0; // since the last look at the socket
  bool held = false;  // there was no buffer to send with: only due timers have turns
  time::duration hold = time::milliseconds(1);
  while (!stop.requested()) {
    if (all_) {
      all_ = false;
      ep.ready_all();
    }
    const time::instant now = timers_->now();
    if constexpr (keeps_backlog)
      if (backlog_.look_due(now))
        backlog_.take(*sock_, pool_->buffer_size(), *stats_);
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
      const send_end sent = co_await send_all(*c, stop);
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
    const wait_result r = co_await wait(at, in, stop);
    if (r == wait_result::dropped)
      continue; // no connection saw it, and there is still no buffer
    held = false;
    if (r != wait_result::datagram)
      continue;
    turns = turns_between_looks - turns_after_datagram;
    const endpoint_type from = source_;
    const auto o = ep.receive(in.bytes(), to_path(from), timers_->now(), reply_buf);
    if (o.conn != nullptr)
      ep.ready_first(*o.conn);
    if (o.reply) {
      vtr::lease out = std::move(in);
      out.clear(out.headroom());
      const auto spare = out.spare();
      if (spare.size() >= o.reply) {
        for (std::size_t i = 0; i < o.reply; ++i)
          spare[i] = reply_buf[i];
        out.commit(static_cast<std::uint32_t>(o.reply));
        co_await send_one(std::move(out), from, stop);
      }
    }
    if constexpr (requires { handler.no_turn(); })
      if (o.conn == nullptr)
        handler.no_turn();
  }
}

template <io::datagram_socket Socket, io::timer_service Timers, class Frames>
auto driver<Socket, Timers, Frames>::send_all(connection& c, io::cancel_token stop)
    -> vtr::task<send_end> {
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
    if (!co_await send_one(std::move(out), from_path<endpoint_type>(d.to), stop))
      co_return send_end::held;
  }
  co_return send_end::more;
}

template <io::datagram_socket Socket, io::timer_service Timers, class Frames>
vtr::task<bool> driver<Socket, Timers, Frames>::send_one(vtr::lease out, endpoint_type to,
                                                         io::cancel_token stop) {
  auto s = co_await sock_->send_to(std::move(out), to, stop);
  if (s.status) {
    ++stats_->datagrams_out;
    co_return true;
  }
  const io::error e = s.status.error();
  if (e == io::error::no_buffer_space)
    ++stats_->no_buffer; // dropped: exhaustion is not waited out
  else if (e != io::error::canceled)
    ++stats_->socket_errors;
  co_return !io::is_outcome(e);
}

template <io::datagram_socket Socket, io::timer_service Timers, class Frames>
auto driver<Socket, Timers, Frames>::wait(time::instant at, vtr::lease& in, io::cancel_token stop)
    -> vtr::task<wait_result> {
  if (woken_) {
    woken_ = false;
    co_return wait_result::timeout;
  }
  if constexpr (keeps_backlog)
    if (!backlog_.empty()) {
      const time::instant now = timers_->now();
      time::instant again = now; // others have a turn, and then this goes on
      if (backlog_.may_give()) {
        in = pool_->try_acquire();
        if (!in.empty()) {
          source_ = backlog_.pop(in);
          co_return wait_result::datagram;
        }
        again = now + time::milliseconds(1); // they wait here for a buffer
      }
      at = at < again ? at : again;
    }
  const bool resting = timers_->now() < receive_at_;
  vtr::lease buf;
  if (resting) {
    at = at < receive_at_ ? at : receive_at_;
  } else {
    if (reserve_.empty())
      reserve_ = pool_->try_acquire();
    buf = pool_->try_acquire();
  }
  const bool dropping = buf.empty();
  io::linked_cancel_source link(stop);
  if (resting || (dropping && reserve_.empty())) {
    // Without a buffer at all, only a timer, wake() or stop ends the wait.
    stats_->no_buffer += !resting;
    waiting_ = &link.source();
    const time::instant soonest = timers_->now() + shortest_pause;
    co_await io::pause_until(*timers_, at < soonest ? soonest : at, link.token());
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
  if constexpr (keeps_backlog)
    backlog_.at_socket();
  if (dropping)
    reserve_ = std::move(c.buffer);
  if (!c.status) {
    if (c.status.error() == io::error::canceled)
      co_return wait_result::timeout;
    ++stats_->socket_errors;
    rest(c.status.error());
    co_return wait_result::failed;
  }
  reported_ = false;
  backoff_ = time::milliseconds(1);
  if (dropping) {
    ++stats_->no_buffer;
    co_return wait_result::dropped;
  }
  ++stats_->datagrams_in;
  if (c.status->truncated) {
    ++stats_->truncated; // a datagram larger than the buffer: not QUIC we can read
    co_return wait_result::failed;
  }
  source_ = c.status->source;
  in = std::move(c.buffer);
  if constexpr (keeps_backlog)
    if (!backlog_.empty() && backlog_.put(source_, in.bytes())) { // older ones go first
      in.clear();
      source_ = backlog_.pop(in);
    }
  co_return wait_result::datagram;
}

template <io::datagram_socket Socket, io::timer_service Timers, class Frames>
void driver<Socket, Timers, Frames>::rest(io::error why) noexcept {
  const time::instant now = timers_->now();
  if (io::is_datagram_outcome(why) && !io::is_outcome(why)) {
    // Of an earlier datagram, and perhaps a stranger's word: the datagrams that wait behind
    // it are looked at first. Only a second one in a row waits, so that it is no spin.
    receive_at_ = reported_ ? now + time::milliseconds(1) : now;
    reported_ = true;
    return;
  }
  // Want of memory passes sooner than what else can be wrong with a socket.
  const time::duration longest = why == io::error::no_buffer_space ? longest_hold : longest_rest;
  receive_at_ = now + (backoff_ < longest ? backoff_ : longest);
  backoff_ = backoff_ * 2 < longest ? backoff_ * 2 : longest;
}

} // namespace vtr::quic
