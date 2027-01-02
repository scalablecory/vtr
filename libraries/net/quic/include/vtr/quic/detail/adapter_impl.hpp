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
  time::duration hold = time::milliseconds(1); // as serve's
  while (!stop.requested() && c.state() != conn_state::closed) {
    handler(c);
    send_end sent = send_end::more;
    for (int i = 0; i < most_datagrams && sent == send_end::more && !stop.requested(); ++i) {
      endpoint_type to{};
      vtr::lease out = next_datagram(c, to, sent);
      if (out.empty())
        break;
      if (co_await sending(*this, std::move(out), to, stop) == taken::held) {
        c.datagram_held();
        sent = send_end::held;
      }
    }
    time::instant at = c.next_timeout();
    if (at <= timers_->now()) {
      c.on_timeout(timers_->now());
      continue;
    }
    if (sent != send_end::held) {
      hold = time::milliseconds(1);
    } else if (timers_->now() + hold < at) { // no timer of the connection's knows of it
      at = timers_->now() + hold;
      hold = hold < longest_hold ? hold * 2 : hold;
    }
    vtr::lease in;
    const wait_result r = co_await waiting(*this, at, in, stop);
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
  using sends_type = typename std::conditional_t<sends_together, together<Handler>, one_by_one>;
  [[maybe_unused]] sends_type sends(*this, ep, handler, stop);
  constexpr bool rounds =
      io::gives_rounds<Timers> && requires(connection& c) { handler.gathers(c); };
  while (!stop.requested()) {
    if constexpr (sends_together) {
      sends.rethrow();
      if (std::exchange(sends.went, false))
        hold = time::milliseconds(1);
      if (std::exchange(sends.was_held, false)) [[unlikely]]
        held = true;
    }
    if (all_) {
      all_ = false;
      ep.ready_all();
    }
    const time::instant now = timers_->now();
    if constexpr (keeps_backlog)
      if (backlog_.look_due(now))
        backlog_.take(*sock_, pool_->buffer_size(), *stats_);
    connection* const conn = turns < turns_between_looks ? ep.next_turn(now, held) : nullptr;
    if (conn != nullptr) {
      if constexpr (sends_together) {
        if (sends.puts_off(*conn))
          continue;
      }
      ++turns;
      if (!take_turn(handler, *conn, now))
        continue;
      send_end sent = send_end::more;
      constexpr bool hears_missed = requires { handler.missed(*conn); };
      [[maybe_unused]] bool missed = false;
      for (int i = 0; i < most_datagrams && sent == send_end::more && !stop.requested(); ++i) {
        if constexpr (sends_together)
          while (sends.full())
            co_await typename sends_type::one_ended{sends};
        endpoint_type to{};
        vtr::lease out = next_datagram(*conn, to, sent);
        if constexpr (sends_together) {
          if (out.empty()) {
            if (sent == send_end::all || !sends.any() || !has_room())
              break;             // no end of a send says that the card has room
            --stats_->no_buffer; // it is made yet: those on their way give theirs back
            sent = send_end::more;
            co_await typename sends_type::one_ended{sends};
          } else if (!sends.begin(*conn, out, to)) [[unlikely]] {
            sends.sent_alone(co_await sending(*this, std::move(out), to, stop));
          }
          if (sends.held()) [[unlikely]]
            sent = send_end::held;
          continue;
        }
        if (out.empty())
          break;
        const taken how = co_await sending(*this, std::move(out), to, stop);
        if (how == taken::held) {
          conn->datagram_held();
          sent = send_end::held;
        }
        if constexpr (hears_missed)
          missed |= how != taken::yes;
      }
      if (sent != send_end::all)
        ep.ready(*conn); // before `sent`, which may ask whether anybody has more to send
      else if constexpr (rounds)
        if (handler.gathers(*conn))
          ep.after_round(*conn);
      if constexpr (sends_together) {
        if (sent == send_end::held)
          held = true;
        ep.settle(*conn); // for the driver's wait, which may be under way when these have ended
        sends.turn_over(*conn);
        continue;
      }
      if constexpr (hears_missed)
        if (missed) [[unlikely]]
          handler.missed(*conn);
      if constexpr (requires { handler.sent(*conn); })
        handler.sent(*conn);
      if (sent == send_end::held)
        held = true;
      else
        hold = time::milliseconds(1);
      ep.settle(*conn);
      continue;
    }
    // Nobody can have a turn now, so what came is read. When nothing did, those that gather have
    // their round of the ready tasks: here where the socket can be asked, else in the wait below.
    if constexpr (sends_together)
      if (sends.any() && !can_receive()) { // those on their way give their buffers back
        co_await typename sends_type::one_ended{sends};
        continue;
      }
    if constexpr (rounds && keeps_backlog)
      if (ep.only_gathering() && nothing_came()) {
        co_await timers_->yield();
        ep.round_over();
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
    wait_result r = wait_result::timeout;
    {
      waiting wait(*this, at, in, stop);
      r = co_await wait;
      if constexpr (rounds)
        if (wait.waited())
          ep.round_over(); // the ready tasks have run
    }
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
      vtr::lease out = refilled(std::move(in), std::span(reply_buf).first(o.reply));
      const endpoint_type to = o.evicted.host_len == 0 ? from : from_path<endpoint_type>(o.evicted);
      if (!out.empty())
        (void)co_await sending(*this, std::move(out), to, stop);
    }
  }
  if constexpr (sends_together) {
    while (sends.any())
      co_await typename sends_type::one_ended{sends};
    sends.rethrow();
  }
}

template <io::datagram_socket Socket, io::timer_service Timers, class Frames>
template <class Handler>
bool driver<Socket, Timers, Frames>::take_turn(Handler& handler, connection& c, time::instant now) {
  ++stats_->turns;
  handler(c);
  if (c.next_timeout() > now)
    return true;
  c.on_timeout(now);
  if (c.state() != conn_state::closed)
    return true;
  ++stats_->turns; // the idle timeout: its closed event
  handler(c);
  return false;
}

template <io::datagram_socket Socket, io::timer_service Timers, class Frames>
bool driver<Socket, Timers, Frames>::can_receive() noexcept {
  if (reserve_.empty() && pool_->can_lend())
    reserve_ = pool_->try_acquire();
  return pool_->can_lend();
}

template <io::datagram_socket Socket, io::timer_service Timers, class Frames>
bool driver<Socket, Timers, Frames>::nothing_came() noexcept
  requires keeps_backlog
{
  if (backlog_.empty())
    backlog_.take(*sock_, pool_->buffer_size(), *stats_);
  return backlog_.empty();
}

template <io::datagram_socket Socket, io::timer_service Timers, class Frames>
vtr::lease driver<Socket, Timers, Frames>::refilled(vtr::lease buffer,
                                                    std::span<const std::byte> with) noexcept {
  buffer.clear(buffer.headroom());
  const auto spare = buffer.spare();
  if (spare.size() < with.size())
    return {};
  for (std::size_t i = 0; i < with.size(); ++i)
    spare[i] = with[i];
  buffer.commit(static_cast<std::uint32_t>(with.size()));
  return buffer;
}

template <io::datagram_socket Socket, io::timer_service Timers, class Frames>
bool driver<Socket, Timers, Frames>::has_room() const noexcept {
  if constexpr (requires { sock_->room_to_send(); })
    return sock_->room_to_send();
  else
    return true;
}

template <io::datagram_socket Socket, io::timer_service Timers, class Frames>
vtr::lease driver<Socket, Timers, Frames>::next_datagram(connection& c, endpoint_type& to,
                                                         send_end& ended) noexcept {
  // Before send(), which notes what it makes as sent.
  vtr::lease out = has_room() && pool_->can_lend() ? pool_->try_acquire() : vtr::lease{};
  if (out.empty()) {
    ++stats_->no_buffer;
    ended = send_end::held;
    return out;
  }
  const auto d = c.send(out.spare(), timers_->now());
  if (d.size == 0) {
    ended = send_end::all;
    return {};
  }
  out.commit(static_cast<std::uint32_t>(d.size));
  to = from_path<endpoint_type>(d.to);
  if constexpr (io::whole_datagram_socket<Socket>)
    asks_ = d.asks;
  return out;
}

template <io::datagram_socket Socket, io::timer_service Timers, class Frames>
class driver<Socket, Timers, Frames>::sending {
public:
  sending(driver& by, vtr::lease out, endpoint_type to, io::cancel_token stop)
      : by_(by), asks_(by), send_(by.sock_->send_to(std::move(out), to, stop)) {}
  sending(const sending&) = delete;
  sending& operator=(const sending&) = delete;

  bool await_ready() { return send_.await_ready(); }
  template <class Promise>
  auto await_suspend(std::coroutine_handle<Promise> waiter) {
    return send_.await_suspend(waiter);
  }
  taken await_resume() {
    if constexpr (io::whole_datagram_socket<Socket>) {
      // A probe of the path's size has nothing of anybody's in it, so nobody hears that it is lost.
      const taken lost = asks_.it_does ? taken::yes : taken::lost;
      try {
        const taken how = answered(send_.await_resume());
        return how == taken::lost ? lost : how;
      } catch (const vtr::failure& failure) { // one larger than the link takes is a lost one
        if (!failure.is(io::error::message_too_long))
          throw;
      }
      ++by_.stats_->socket_errors;
      return lost;
    } else {
      return answered(send_.await_resume());
    }
  }

private:
  taken answered(const io::completion<std::size_t>& s) noexcept {
    if (s.status) {
      ++by_.stats_->datagrams_out;
      return taken::yes;
    }
    const io::error e = s.status.error();
    if (e == io::error::no_buffer_space)
      ++by_.stats_->no_buffer; // dropped: exhaustion is not waited out
    else if (e != io::error::canceled)
      ++by_.stats_->socket_errors;
    return io::is_outcome(e) ? taken::held : taken::lost;
  }

  // connection::datagram::asks of the one that is sent; over other sockets there is none.
  struct asking {
    explicit asking(driver& by) noexcept : it_does(by.asks_) {}
    bool it_does;
  };
  struct never {
    explicit never(driver&) noexcept {}
  };

  driver& by_;
  [[no_unique_address]] std::conditional_t<io::whole_datagram_socket<Socket>, asking, never> asks_;
  decltype(std::declval<Socket&>().send_to(std::declval<vtr::lease>(),
                                           std::declval<endpoint_type>(),
                                           std::declval<io::cancel_token>())) send_;
};

template <io::datagram_socket Socket, io::timer_service Timers, class Frames>
class driver<Socket, Timers, Frames>::waiting {
public:
  waiting(driver& by, time::instant at, vtr::lease& in, io::cancel_token stop) : by_(by), in_(in) {
    if (by.woken_) {
      by.woken_ = false;
      return;
    }
    if constexpr (keeps_backlog)
      if (!by.backlog_.empty()) {
        const time::instant now = by.timers_->now();
        time::instant again = now; // others have a turn, and then this goes on
        if (by.backlog_.may_give()) {
          if (by.pool_->can_lend()) {
            in = by.pool_->try_acquire();
            by.source_ = by.backlog_.pop(in);
            known_ = wait_result::datagram;
            return;
          }
          again = now + time::milliseconds(1); // they wait here for a buffer
        }
        at = at < again ? at : again;
      }
    begin(at, stop);
  }
  waiting(const waiting&) = delete;
  waiting& operator=(const waiting&) = delete;
  ~waiting() {
    if (on_ == what::nothing)
      return;
    by_.waiting_ = nullptr;
    if (on_ == what::time)
      pause_.~pause_type();
    else
      receive_.~receive_type();
  }

  // Whether its end was not known at once.
  [[nodiscard]] bool waited() const noexcept { return on_ != what::nothing; }
  bool await_ready() {
    return on_ == what::nothing ||
           (on_ == what::time ? pause_.await_ready() : receive_.await_ready());
  }
  template <class Promise>
  auto await_suspend(std::coroutine_handle<Promise> waiter) {
    using handle = std::coroutine_handle<>;
    constexpr bool transfers =
        suspends_by_handle<pause_type, Promise> || suspends_by_handle<receive_type, Promise>;
    using answer = std::conditional_t<transfers, handle, bool>;
    return on_ == what::time ? suspend<answer>(pause_, waiter) : suspend<answer>(receive_, waiter);
  }
  wait_result await_resume() {
    if (on_ == what::nothing)
      return known_;
    if (on_ == what::time) {
      pause_.await_resume();
      ended();
      return wait_result::timeout;
    }
    auto got = receive_.await_resume();
    ended();
    return by_.received(std::move(got), dropping_, in_);
  }

private:
  enum class what : std::uint8_t { nothing, time, datagram };
  using pause_type = decltype(io::pause_until(std::declval<Timers&>(), time::instant{},
                                              std::declval<io::cancel_token>()));
  using receive_type = decltype(std::declval<Socket&>().receive_from(
      std::declval<vtr::lease>(), std::declval<io::cancel_token>()));

  void begin(time::instant at, io::cancel_token stop) {
    const bool resting = by_.timers_->now() < by_.receive_at_;
    vtr::lease buf;
    if (resting) {
      at = at < by_.receive_at_ ? at : by_.receive_at_;
    } else {
      if (by_.reserve_.empty() && by_.pool_->can_lend())
        by_.reserve_ = by_.pool_->try_acquire();
      if (by_.pool_->can_lend())
        buf = by_.pool_->try_acquire();
    }
    dropping_ = buf.empty();
    link_.emplace(stop);
    if (resting || (dropping_ && by_.reserve_.empty())) {
      // Without a buffer at all, only a timer, wake() or stop ends the wait.
      by_.stats_->no_buffer += !resting;
      const time::instant soonest = by_.timers_->now() + shortest_pause;
      ::new (static_cast<void*>(__builtin_addressof(pause_)))
          pause_type(io::pause_until(*by_.timers_, at < soonest ? soonest : at, link_->token()));
      on_ = what::time;
    } else {
      if (dropping_) {
        by_.reserve_.clear();
        buf = std::move(by_.reserve_);
      }
      if (at != time::instant::max())
        until_.emplace(*by_.timers_, link_->source(), at);
      ::new (static_cast<void*>(__builtin_addressof(receive_)))
          receive_type(by_.sock_->receive_from(std::move(buf), link_->token()));
      on_ = what::datagram;
    }
    by_.waiting_ = &link_->source();
  }
  void ended() noexcept {
    by_.waiting_ = nullptr;
    by_.woken_ = false;
  }

  template <class Awaiter, class Promise>
  static constexpr bool suspends_by_handle =
      std::is_convertible_v<decltype(std::declval<Awaiter&>().await_suspend(
                                std::declval<std::coroutine_handle<Promise>>())),
                            std::coroutine_handle<>>;
  // Suspends in one of the two, whose await_suspend may answer in different ways. Touches
  // nothing of this object afterwards: the coroutine may have run on and ended by then.
  template <class Answer, class Awaiter, class Promise>
  static Answer suspend(Awaiter& in, std::coroutine_handle<Promise> waiter) {
    using answered = decltype(in.await_suspend(waiter));
    if constexpr (std::is_same_v<answered, Answer>) {
      return in.await_suspend(waiter);
    } else if constexpr (std::is_same_v<Answer, bool>) {
      in.await_suspend(waiter);
      return true;
    } else if constexpr (std::is_void_v<answered>) {
      in.await_suspend(waiter);
      return std::noop_coroutine();
    } else if constexpr (std::is_same_v<answered, bool>) {
      return in.await_suspend(waiter) ? Answer(std::noop_coroutine()) : Answer(waiter);
    } else {
      return in.await_suspend(waiter);
    }
  }

  driver& by_;
  vtr::lease& in_;
  std::optional<io::linked_cancel_source> link_;
  std::optional<typename Timers::deadline> until_; // of a receive
  union {                                          // the one that on_ says
    pause_type pause_;
    receive_type receive_;
  };
  what on_ = what::nothing;                  // nothing: the end was known at once, `known_`
  bool dropping_ = false;                    // it receives into the reserve
  wait_result known_ = wait_result::timeout; // when nothing was waited for
};

template <io::datagram_socket Socket, io::timer_service Timers, class Frames>
auto driver<Socket, Timers, Frames>::received(io::completion<io::datagram_info<endpoint_type>> got,
                                              bool dropping, vtr::lease& in) noexcept
    -> wait_result {
  if constexpr (keeps_backlog)
    backlog_.at_socket();
  if (dropping)
    reserve_ = std::move(got.buffer);
  if (!got.status) {
    if (got.status.error() == io::error::canceled)
      return wait_result::timeout;
    ++stats_->socket_errors;
    rest(got.status.error());
    return wait_result::failed;
  }
  reported_ = false;
  backoff_ = time::milliseconds(1);
  if (dropping) {
    ++stats_->no_buffer;
    return wait_result::dropped;
  }
  ++stats_->datagrams_in;
  if (got.status->truncated) {
    ++stats_->truncated; // a datagram larger than the buffer: not QUIC we can read
    return wait_result::failed;
  }
  source_ = got.status->source;
  in = std::move(got.buffer);
  if constexpr (keeps_backlog)
    if (!backlog_.empty() && backlog_.put(source_, in.bytes())) { // older ones go first
      in.clear();
      source_ = backlog_.pop(in);
    }
  return wait_result::datagram;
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
