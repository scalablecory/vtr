// server.hpp's server: the driver's turns (each QUIC connection's state and events), the
// requests' records and tasks, and the answers. Part of server.hpp, which includes it at
// its end; included first, it includes server.hpp.
#pragma once

#include <array>
#include <cstring>
#include <new>
#include <type_traits>
#include <utility>
#include <vtr/http3/server.hpp> // IWYU pragma: keep

namespace vtr::http3 {

namespace detail {
// Appends the fields of `lines` (an HTTP/1.1 field block: "Name: value" lines, each ending
// CR LF, as a prepared set's image) to `out` from `count`; false when a line has no colon
// or `count` would pass `limit` (the fields up to there stay appended). Mirrored in
// `libraries/net/http2/include/vtr/http2/detail/server_answer.hpp`: change both.
inline bool split_lines(std::string_view lines, http::field* out, std::size_t& count,
                        std::size_t limit) noexcept {
  while (!lines.empty()) {
    const std::size_t end = lines.find("\r\n");
    const std::string_view line = lines.substr(0, end);
    lines = end == std::string_view::npos ? std::string_view{} : lines.substr(end + 2);
    const std::size_t colon = line.find(':');
    if (count == limit || colon == std::string_view::npos)
      return false;
    std::string_view value = line.substr(colon + 1);
    while (!value.empty() && (value.front() == ' ' || value.front() == '\t'))
      value.remove_prefix(1);
    out[count++] = {line.substr(0, colon), value};
  }
  return true;
}
} // namespace detail

// One QUIC connection's HTTP/3: its server_connection and its requests' handlers. Live from its
// connection's handshake to its end, and reached from it (quic::connection::user); after that
// it holds only what its running handlers need, and goes when the last ends. Its timer node
// is its next deadline, in the server's alarms_ (set_alarm).
template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
struct server<Socket, Timers, Handler, Frames>::session final : quic::connection_user,
                                                                time::timer_node,
                                                                list_hook {
  session(server& in, quic::connection& c, const config& cfg, const io::ipv6_endpoint& from,
          detail::address_shares::share* counted_in) noexcept
      : connection_user(gone), self(&in), quic(&c), h3(c, *in.memory_, cfg), peer(from),
        share(counted_in) {
    c.set_user(this);
  }
  // The connection was taken for another client, or destroyed.
  static void gone(connection_user& user) noexcept {
    auto& s = static_cast<session&>(user);
    s.quic = nullptr;
    s.self->leave(s);
  }
  // For http::peer_handler: the client's address (an IPv4 one mapped).
  [[nodiscard]] io::ipv6_endpoint peer_endpoint() const noexcept { return peer; }

  server* self;
  quic::connection* quic; // null once not live
  server_connection h3;
  run* runs = nullptr;     // this connection's handler tasks (an intrusive list)
  std::size_t running = 0; // their number
  bool live = true;        // false once its QUIC connection ended or was replaced
  io::ipv6_endpoint peer;
  detail::address_shares::share* share; // where it counts while live; null without that bound
  std::uint64_t counted = 0; // of h3's answered_here and stream_errors, what count_answers
                             // has added to the server's protocol_answers
  // The idle bound (watch_idle): `idle` while the turns find no request using it, since
  // `idle_since`; `idle_goaway` once its GOAWAY went, at `idle_since`.
  time::instant idle_since{};
  bool idle = false;
  bool idle_goaway = false;
  // A stop (drain): `acked` once the turns found every answer acknowledged, and the close
  // then waits until `acked_close_at` (a closing period later), for the client's application
  // to read what its QUIC stack acknowledged.
  bool acked = false;
  bool in_turn = false; // from a turn's start until its packets are with the socket (`streamed`)
  time::instant acked_close_at{};
  // While a request uses the connection: when its client gets the next PING ({}: none does).
  struct asked_part {
    time::instant ping_at{};
  };
  struct not_asked {};
  [[no_unique_address]] std::conditional_t<timed, asked_part, not_asked> asked{};
};

// One request served by a task: what the task and the turns share.
template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
struct server<Socket, Timers, Handler, Frames>::run {
  session* owner;
  quic::stream_id stream;
  run* next = nullptr;
  std::coroutine_handle<> task{};
  bool gone = false;                    // the peer reset the stream, or the connection ended
  bool taken = false;                   // the handler took the request's arena (its head is gone)
  bool flushing = false;                // `waiting` is a flush's, for the next turn's packets
  bool missed = false;                  // the socket refused a packet, maybe one with its bytes
  io::cancel_source* stop = nullptr;    // the handler's stop, in the task's frame
  io::cancel_source* waiting = nullptr; // a streaming write or flush that waits, in its frame
  // A pulled body's: the read waiting for input (in its frame; the turn's event_kind::body
  // cancels it), and the status its failure is answered with (0: none). `stopped`: it failed since
  // the server ends.
  struct pull_part {
    io::cancel_source* reading = nullptr;
    std::uint16_t failed_status = 0;
    bool stopped = false;
  };
  struct no_pull {};
  [[no_unique_address]] std::conditional_t<pulled, pull_part, no_pull> pull{};
  // The request's own object (`for_one`), which outlives its task.
  struct own_part {
    std::optional<one> object;
    bool streams = false;  // served by `stream`: a server's end asks it to stop at once
    bool returned = false; // its handler has: the rest of its response goes out (drop_written)
  };
  struct no_own {};
  [[no_unique_address]] std::conditional_t<one_each, own_part, no_own> own{};
};

// The quic driver's handler: one turn of one connection.
template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
struct server<Socket, Timers, Handler, Frames>::turn {
  server* self;
  void operator()(quic::connection& c) noexcept { self->on_turn(c); }
  void no_turn() noexcept { self->end_if_drained(); }
  void missed(quic::connection& c) noexcept
    requires streamed
  {
    self->packets_missed(c);
  }
  void sent(quic::connection& c) noexcept
    requires streamed
  {
    self->packets_sent(c);
  }
};

// The same, for serve with a watch: the watch reads the connection after its turn, and one with
// `may_go_on` before it too.
template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
template <class Watch>
struct server<Socket, Timers, Handler, Frames>::watched_turn {
  server* self;
  Watch* watch;
  void operator()(quic::connection& c) noexcept {
    if constexpr (requires(const quic::connection& conn) { watch->may_go_on(conn); }) {
      if (!watch->may_go_on(static_cast<const quic::connection&>(c))) {
        // It has no session yet, and with these events, a client's first requests among them, it
        // would get one.
        for (quic::event unheard; c.poll_event(unheard);) {
        }
      }
    }
    self->on_turn(c);
    watch->turned(static_cast<const quic::connection&>(c));
  }
  void no_turn() noexcept { self->end_if_drained(); }
  // After the turn's packets went to the socket (quic::driver::serve's `sent`), for a watch
  // that reads what they carried (quic::connection::send_ended), and for flushes.
  static constexpr bool hears = requires(Watch& w, const quic::connection& conn) { w.sent(conn); };
  void missed(quic::connection& c) noexcept
    requires streamed
  {
    self->packets_missed(c);
  }
  void sent(quic::connection& c) noexcept
    requires(hears || streamed)
  {
    if constexpr (hears)
      watch->sent(static_cast<const quic::connection&>(c));
    if constexpr (streamed)
      self->packets_sent(c);
  }
};

// The awaiter a handler's task ends in: the request is released, the task's frame (this
// awaiter's storage) destroyed and its record freed, so nothing here is touched after
// run_ended; serve resumes when the last task of its end has gone.
template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
struct server<Socket, Timers, Handler, Frames>::end_of_run {
  server* self;
  run* ended;
  [[nodiscard]] bool await_ready() const noexcept { return false; }
  std::coroutine_handle<> await_suspend(std::coroutine_handle<>) const noexcept {
    server* const owner = self;
    return owner->run_ended(*ended);
  }
  void await_resume() const noexcept {}
};

// What serve awaits at its end until every handler has ended.
template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
struct server<Socket, Timers, Handler, Frames>::all_ended {
  server* self;
  [[nodiscard]] bool await_ready() const noexcept { return self->running_ == 0; }
  void await_suspend(std::coroutine_handle<> h) const noexcept { self->serve_waiter_ = h; }
  void await_resume() const noexcept {}
};

template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
server<Socket, Timers, Handler, Frames>::server(Socket& socket, Timers& timers,
                                                buffer_pool& datagrams, buffer_pool& responses,
                                                Handler& handler, alloc::arena_memory& memory,
                                                const server_config& cfg, server_stats& stats,
                                                quic::driver_stats& driver_stats,
                                                Frames& frames) noexcept
    : timers_(&timers), responses_(&responses), h_(&handler), memory_(&memory), cfg_(&cfg),
      stats_(&stats), driver_(socket, timers, datagrams, driver_stats), shares_(memory),
      frames_(frames) {
  VTR_ASSERT(cfg.valid()); // a contract: the composition's configuration
  alarm_reg_.self = this;
  stop_reg_.self = cut_reg_.self = this;
}

template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
server<Socket, Timers, Handler, Frames>::~server() {
  VTR_ASSERT(running_ == 0);                            // serve has returned
  sessions_.for_each([this](session& s) { leave(s); }); // or its frame went without that
}

template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
vtr::task<void> server<Socket, Timers, Handler, Frames>::serve(quic::endpoint& ep,
                                                               io::cancel_token stop) {
  watch_stop(ep, stop);
  turn t{this};
  co_await driver_.serve(ep, t, stop_);
  end_serve();
  co_await all_ended{this};
}

template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
template <class Watch>
vtr::task<void> server<Socket, Timers, Handler, Frames>::serve(quic::endpoint& ep,
                                                               io::cancel_token stop,
                                                               Watch& watch) {
  watch_stop(ep, stop);
  watched_turn<Watch> t{this, &watch};
  co_await driver_.serve(ep, t, stop_);
  end_serve();
  co_await all_ended{this};
}

// serve's start: the drive_ source fresh, `stop` watched (begin_drain at once if it came).
template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
void server<Socket, Timers, Handler, Frames>::watch_stop(quic::endpoint& ep,
                                                         io::cancel_token stop) noexcept {
  ep_ = &ep;
  draining_ = drain_over_ = false;
  if (drive_.requested())
    drive_.reset();
  stop_ = drive_.token();
  if (!stop.register_callback(stop_reg_, &stop_requested) && stop.requested())
    begin_drain();
}

// serve's end, the driver stopped: every handler's stop requested. A state without handlers goes
// now, the others with their last (run_ended).
template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
void server<Socket, Timers, Handler, Frames>::end_serve() noexcept {
  stop_reg_.unregister(); // (fired already, unless the driver stopped otherwise)
  cut_reg_.unregister();
  sessions_.for_each([this](session& s) { leave(s); });
  ep_ = nullptr;
}

// --- The turns ---------------------------------------------------------------------------

template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
void server<Socket, Timers, Handler, Frames>::on_turn(quic::connection& c) noexcept {
  session* state = static_cast<session*>(c.user());
  quic::event e;
  while (c.poll_event(e)) {
    if (e.kind == quic::event_kind::connected) {
      state = open_session(c);
      if (state == nullptr)
        continue; // refused, and closed
    }
    if (state != nullptr)
      state->h3.on_quic_event(e);
  }
  if (state != nullptr) {
    if constexpr (streamed)
      state->in_turn = true;
    time::instant next = time::instant::max(); // this connection's next deadline
    // Before the events: a claimed request it resets is reported by poll below.
    if (cfg_->stall_timeout != time::duration{}) [[unlikely]]
      next = watch_stalls(*state);
    if constexpr (timed)
      next = std::min(next, watch_clients(*state));
    event ev;
    while (state->live && state->h3.poll(ev)) {
      if (ev.kind == event_kind::request)
        start(*state, ev.stream);
      else if (ev.kind == event_kind::reset)
        on_reset(*state, ev.stream);
      else if (ev.kind == event_kind::body)
        wake_reader(*state, ev.stream);
      else if (ev.kind == event_kind::stalled)
        stop_run(*state, ev.stream);
      else if (ev.kind == event_kind::closed)
        close_session(*state);
    }
    count_answers(*state);
    if constexpr (one_each)
      drop_written(*state);
    if (state->live) {
      wake_writers(*state);
      if (draining_) [[unlikely]]
        next = std::min(next, drain(*state));
      else if (cfg_->idle_timeout != time::duration{}) [[unlikely]]
        next = std::min(next, watch_idle(*state));
      set_alarm(*state, next);
    } else if (state->running == 0) {
      free_session(*state);
    }
  }
  if (draining_) [[unlikely]]
    end_drained(c);
  arm_timer();
}

// --- The stop's drain --------------------------------------------------------------------

template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
void server<Socket, Timers, Handler, Frames>::stop_requested(io::cancel_registration* r) noexcept {
  static_cast<stop_alarm*>(r)->self->begin_drain();
}

template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
void server<Socket, Timers, Handler, Frames>::cut_requested(io::cancel_registration* r) noexcept {
  server& self = *static_cast<stop_alarm*>(r)->self;
  self.drain_until_ = self.timers_->now();
  self.wake_all();
}

// Every connection gets its GOAWAY at its next turn (the wake turns every open slot, and
// each turn arms the drain's end); with no slot open, the driver stops at once.
template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
void server<Socket, Timers, Handler, Frames>::begin_drain() noexcept {
  draining_ = true;
  const bool cut = cfg_->cut.requested();
  drain_until_ = timers_->now() + (cut ? time::duration{} : cfg_->drain_timeout);
  (void)cfg_->cut.register_callback(cut_reg_, &cut_requested);
  if (ep_->in_use() == 0) {
    drive_.request_cancel();
    return;
  }
  wake_all();
}

template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
void server<Socket, Timers, Handler, Frames>::wake(const session& s) noexcept {
  if (s.live)
    driver_.wake(*s.quic);
}

// Whether `c` is neither ended nor in its closing period, whose end is QUIC's own.
template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
bool server<Socket, Timers, Handler, Frames>::open(const quic::connection& c) noexcept {
  return c.state() == quic::conn_state::handshaking || c.state() == quic::conn_state::established;
}

// A turn of `s` while draining, before the drain's end: its GOAWAY, then its close once the client
// has acknowledged it and every answer. Its next deadline.
template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
time::instant server<Socket, Timers, Handler, Frames>::drain(session& s) noexcept {
  const time::instant now = timers_->now();
  if (!open(*s.quic))
    return time::instant::max();
  s.h3.shutdown(); // once: it sends GOAWAY at most once
  if constexpr (one_each)
    stop_streams(s);
  // Every answer acknowledged: nothing the client has not received is dropped. A closing
  // period's grace lets a client stack that drops unread data at CONNECTION_CLOSE hand its
  // application the rest; a client that closes first ends it.
  if (!s.acked && s.h3.answers_acknowledged()) {
    s.acked = true;
    s.acked_close_at = now + s.quic->closing_period();
  }
  if (!s.acked || now >= drain_until_)
    return time::instant::max(); // its answers' acknowledgements give it turns, or it ends now
  if (now < s.acked_close_at)
    return s.acked_close_at;
  ++stats_->acknowledged_closes;
  s.quic->close(code(error_code::no_error));
  return time::instant::max();
}

// The end of a turn of `c` while draining: past the drain's end it is closed; once it has ended
// and so has every other slot, the driver stops (nothing is left to send).
template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
void server<Socket, Timers, Handler, Frames>::end_drained(quic::connection& c) noexcept {
  if (open(c) && timers_->now() >= drain_until_) {
    ++stats_->drain_closes;
    c.close(code(error_code::no_error)); // its closing period starts at the next send
  } else {
    end_if_drained();
  }
}

// While draining, once every slot has ended, the driver stops. Also asked without a turn: the
// last connection's slot may go in its closing period to a client that is then refused.
template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
void server<Socket, Timers, Handler, Frames>::end_if_drained() noexcept {
  if (draining_ && ep_->in_use() == 0) [[unlikely]]
    drive_.request_cancel();
}

// Adds what `s`'s connection answered or reset itself since the last call to
// protocol_answers.
template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
void server<Socket, Timers, Handler, Frames>::count_answers(session& s) noexcept {
  const http3::stats& st = s.h3.statistics();
  const std::uint64_t now = st.answered_here + st.stream_errors;
  stats_->protocol_answers += now - s.counted;
  s.counted = now;
}

// The state of `c`, whose handshake has completed; or null, and `c` closed at once: the stop came
// first, its address has its share of connections, or there is no memory.
template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
auto server<Socket, Timers, Handler, Frames>::open_session(quic::connection& c) noexcept
    -> session* {
  if (draining_) [[unlikely]] {
    c.close(code(error_code::no_error));
    return nullptr;
  }
  const quic::path_address path = c.peer_address();
  const io::ipv6_endpoint peer = path.host_len == 4
                                     ? io::ipv6_endpoint(quic::from_path<io::ipv4_endpoint>(path))
                                     : quic::from_path<io::ipv6_endpoint>(path);
  const std::size_t most = cfg_->max_connections_per_address;
  detail::address_shares::share* share = nullptr;
  if (most != 0) [[unlikely]] {
    share = shares_.find(peer.address());
    if (share != nullptr && share->live >= most) {
      ++stats_->address_refusals;
      c.close(code(error_code::excessive_load));
      return nullptr;
    }
  }
  void* const at = most != 0 && share == nullptr
                       ? nullptr
                       : memory_->take(memory_->ctx, sizeof(session), alignof(session));
  if (at == nullptr) {
    if (share != nullptr)
      shares_.give(*share);
    ++stats_->refused_connections;
    c.close(code(error_code::internal_error));
    return nullptr;
  }
  if (share != nullptr)
    ++share->live;
  config protocol = cfg_->protocol;
  if constexpr (pulled)
    protocol.offer_heads = true;
  auto* const s = new (at) session(*this, c, protocol, peer, share);
  sessions_.push_back(*s);
  ++session_count_;
  ++stats_->connections;
  return s;
}

// `s` ends without an event of its QUIC connection: freed now, or with its last handler.
template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
void server<Socket, Timers, Handler, Frames>::leave(session& s) noexcept {
  close_session(s);
  if (s.running == 0)
    free_session(s);
}

// Its QUIC connection is no longer this one's: the server_connection is told it closed
// (so nothing touches the QUIC connection again), and every handler's stop is requested, which
// resumes none of them here.
template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
void server<Socket, Timers, Handler, Frames>::close_session(session& s) noexcept {
  if (!s.live)
    return;
  s.live = false;
  s.h3.on_quic_event(quic::event{.kind = quic::event_kind::closed});
  if (s.quic != nullptr)
    s.quic->set_user(nullptr);
  s.quic = nullptr;
  set_alarm(s, time::instant::max());
  if (s.share != nullptr) {
    --s.share->live;
    shares_.give(*s.share);
    s.share = nullptr;
  }
  for (run* r = s.runs; r != nullptr; r = r->next) {
    r->gone = true;
    if (r->stop != nullptr)
      r->stop->request_cancel();
    if (r->waiting != nullptr)
      r->waiting->request_cancel();
  }
  if constexpr (one_each)
    drop_written(s);
}

// Of one that is no longer live and has no handler left.
template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
void server<Socket, Timers, Handler, Frames>::free_session(session& s) noexcept {
  session_list::erase(s);
  --session_count_;
  count_answers(s);
  s.~session();
  memory_->give(memory_->ctx, &s, sizeof(session), alignof(session));
}

template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
void server<Socket, Timers, Handler, Frames>::on_reset(session& s, quic::stream_id id) noexcept {
  ++stats_->peer_resets;
  stop_run(s, id);
}

// The response on `id` can no longer go: its handler, if one runs, is stopped (it releases
// the request at its end), else the request is released now.
template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
void server<Socket, Timers, Handler, Frames>::stop_run(session& s, quic::stream_id id) noexcept {
  for (run* r = s.runs; r != nullptr; r = r->next)
    if (r->stream == id) {
      r->gone = true;
      if (r->stop != nullptr)
        r->stop->request_cancel();
      if (r->waiting != nullptr)
        r->waiting->request_cancel();
      return;
    }
  s.h3.release(id); // a request no task serves (answered already)
}

// Resets `s`'s stalled responses (stall_timeouts; a claimed one's handler is stopped when
// the turn's poll reports it, event_kind::stalled). The next one's deadline.
template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
time::instant server<Socket, Timers, Handler, Frames>::watch_stalls(session& s) noexcept {
  const stall_sweep sweep = s.h3.expire_stalled(timers_->now(), cfg_->stall_timeout);
  if (sweep.expired != 0) {
    stats_->stall_timeouts += sweep.expired;
    wake(s); // the resets go out
  }
  return sweep.next;
}

// Answers `s`'s late requests, and asks a client with a request open whether it is there. What the
// PING brings back begins QUIC's idle period again; without an answer that ends the connection.
// The next deadline.
template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
time::instant server<Socket, Timers, Handler, Frames>::watch_clients(session& s) noexcept {
  const time::instant now = timers_->now();
  const time::instant late = s.h3.expire_arriving(now, h_->request_times()).next;
  const time::duration quiet = s.quic->idle_period();
  if (quiet == time::duration::max() || s.h3.closed() || s.h3.idle()) {
    s.asked.ping_at = {};
    return late;
  }
  if (s.asked.ping_at != time::instant{} && now >= s.asked.ping_at) {
    (void)s.quic->ping();
    s.asked.ping_at = {};
  }
  if (s.asked.ping_at == time::instant{})
    s.asked.ping_at = now + quiet / 3;
  return std::min(late, s.asked.ping_at);
}

// A turn of `s` with idle_timeout set: a turn that finds a request using it stops its idle
// clock, one that finds none starts it; at idle_timeout its GOAWAY, then, unless the client
// closes first, its close (H3_NO_ERROR) one idle_timeout later. Not at the GOAWAY's
// acknowledgment: what the client's QUIC acknowledged its application may still be reading
// (a slow download's end), and a close can drop it there. A request the client opened after
// the GOAWAY is refused (its ID is past the GOAWAY's), so none is cut. Its next deadline.
template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
time::instant server<Socket, Timers, Handler, Frames>::watch_idle(session& s) noexcept {
  const time::instant now = timers_->now();
  if (!s.idle_goaway) {
    if (!s.h3.idle()) { // (a running handler's request is claimed: its record is there)
      s.idle = false;
      return time::instant::max();
    }
    if (!s.idle) {
      s.idle = true;
      s.idle_since = now;
    }
    if (now < s.idle_since + cfg_->idle_timeout)
      return s.idle_since + cfg_->idle_timeout;
    s.h3.shutdown();
    s.idle_goaway = true;
    s.idle_since = now;
    ++stats_->idle_closes;
  }
  if (now < s.idle_since + cfg_->idle_timeout)
    return s.idle_since + cfg_->idle_timeout;
  s.quic->close(code(error_code::no_error));
  return time::instant::max();
}

// `s` has a turn at `at` (max: none for that), instead of when it said before.
template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
void server<Socket, Timers, Handler, Frames>::set_alarm(session& s, time::instant at) noexcept {
  if (s.armed()) {
    if (s.when == at)
      return;
    alarms_.erase(s);
  }
  if (at == time::instant::max())
    return;
  s.when = at;
  alarms_.insert(s);
}

// The one timer runs for the first of the alarms and the drain's end, or for an earlier time,
// at which a deadline was that has moved since.
template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
void server<Socket, Timers, Handler, Frames>::arm_timer() noexcept {
  time::instant at = alarms_.next();
  if (draining_ && !drain_over_) [[unlikely]]
    at = std::min(at, drain_until_);
  if (at == time::instant::max())
    return;
  const bool running = timer_.has_value() && !timer_source_.requested();
  if (running && timer_at_ <= at)
    return;
  timer_.reset();
  alarm_reg_.unregister();
  if (timer_source_.requested())
    timer_source_.reset(); // (fired: its registration went with the call)
  (void)timer_source_.token().register_callback(alarm_reg_, &timer_fired);
  timer_.emplace(*timers_, timer_source_, at);
  timer_at_ = at;
}

// Who is due has a turn. The timer cannot be set anew from in here, only at the end of a turn,
// so when nobody is due, his deadline having moved, the next one has a turn all the same.
template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
void server<Socket, Timers, Handler, Frames>::timer_fired(io::cancel_registration* r) noexcept {
  server& self = *static_cast<alarm*>(r)->self;
  const time::instant now = self.timers_->now();
  if (self.draining_ && !self.drain_over_ && (now >= self.drain_until_ || self.alarms_.empty()))
      [[unlikely]] {
    self.drain_over_ = now >= self.drain_until_;
    return self.wake_all(); // also those still in their handshake, which have no alarm
  }
  time::timer_node* due = self.alarms_.pop_expired(now);
  if (due == nullptr)
    due = self.alarms_.first();
  for (; due != nullptr; due = self.alarms_.pop_expired(now))
    self.wake(static_cast<session&>(*due));
}

// --- Requests ----------------------------------------------------------------------------

template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
void server<Socket, Timers, Handler, Frames>::refuse(session& s, quic::stream_id id,
                                                     std::uint16_t status) noexcept {
  (void)s.h3.respond(id, status, {}, {}); // a refusal resets the stream instead
  wake(s);
}

// A refusal of a request no run serves: a response that could not go (the stream reset)
// leaves the request claimed, so it is released here, its record and arena with it.
template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
void server<Socket, Timers, Handler, Frames>::refuse_unserved(session& s, quic::stream_id id,
                                                              std::uint16_t status) noexcept {
  refuse(s, id, status);
  s.h3.release(id); // nothing when the answer went (respond released it)
}

template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
void server<Socket, Timers, Handler, Frames>::start(session& s, quic::stream_id id) noexcept {
  const http::request_head* head = s.h3.request_head(id);
  alloc::arena* arena = s.h3.request_arena(id);
  if (head == nullptr || arena == nullptr)
    return;
  if constexpr (mixed && !pulling) {
    // A request it does not stream is awaited with its body whole: gathered first, then
    // offered (and started) again at its stream's end.
    if constexpr (one_each) {
      if (s.h3.body_pulled(id) && awaits_whole(s, *head))
        return s.h3.gather(id);
    } else {
      if (s.h3.body_pulled(id) && !h_->streams(*head))
        return s.h3.gather(id);
    }
  }
  const std::span<const std::byte> body = s.h3.request_body(id);
  ++stats_->requests;
  if constexpr (requires(const quic::connection& c) { h_->stream_started(c, id); })
    h_->stream_started(static_cast<const quic::connection&>(*s.quic), id);
  run* held = nullptr;
  if constexpr (one_each) {
    held = add_run(s, id);
    if (held == nullptr) {
      ++stats_->refused_requests;
      return refuse_unserved(s, id, 503);
    }
    if (!make_one(s, *held)) {
      drop_run(*held);
      return refuse_unserved(s, id, 500);
    }
  }
  if constexpr (!tasked && one_each) {
    call_buffered(s, id, *head, body, *arena, object_of(*held));
    held->own.returned = true; // this turn's end gives it back, or a later one's
  } else if constexpr (!tasked) {
    call_buffered(s, id, *head, body, *arena, {});
  } else {
    bool streams = streaming;
    if constexpr (one_each) {
      if constexpr (mixed)
        streams = held->own.object->streams(*head);
      held->own.streams = streams;
    } else {
      if constexpr (mixed)
        streams = h_->streams(*head);
      held = add_run(s, id);
      if (held == nullptr) {
        ++stats_->refused_requests;
        return refuse_unserved(s, id, 503);
      }
    }
    detail::request_run<Frames> task{};
    if (streams) {
      if constexpr (streamed)
        task = run_streamed(*this, *held, *head, body, *arena, stop_);
    } else if constexpr (awaited) {
      vtr::lease rb = responses_->try_acquire();
      if (rb.empty()) {
        drop_run(*held);
        ++stats_->no_response_buffer;
        return refuse_unserved(s, id, 503);
      }
      task = run_awaited(*this, *held, *head, body, *arena, std::move(rb), stop_);
    }
    if (!task.handle) { // no frame (the response buffer went back with the argument)
      ++stats_->no_frame;
      if constexpr (one_each) {
        refuse_run(*held, 503);
        held->own.returned = true; // this turn's end gives it back, or a later one's
        return s.h3.release(id);
      } else {
        drop_run(*held);
        return refuse_unserved(s, id, 503);
      }
    }
    held->task = task.handle;
    ++s.running;
    if (++running_ > stats_->running_peak)
      stats_->running_peak = running_;
    task.handle.resume(); // to the handler's first suspension, or its end
  }
}

template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
auto server<Socket, Timers, Handler, Frames>::add_run(session& s, quic::stream_id id) noexcept
    -> run* {
  void* at = memory_->take(memory_->ctx, sizeof(run), alignof(run));
  if (at == nullptr)
    return nullptr;
  auto* r = new (at) run{.owner = &s, .stream = id};
  r->next = s.runs;
  s.runs = r;
  return r;
}

// Unlinks and frees a run whose task is gone (or never started).
template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
void server<Socket, Timers, Handler, Frames>::drop_run(run& r) noexcept {
  for (run** p = &r.owner->runs; *p != nullptr; p = &(*p)->next)
    if (*p == &r) {
      *p = r.next;
      break;
    }
  r.~run();
  memory_->give(memory_->ctx, &r, sizeof(run), alignof(run));
}

// A task reached its end_of_run (its answer already queued): the request is released, the
// task destroyed, its record freed; the connection's state too when it has ended and this
// was its last. Returns serve's coroutine when this was the last task of its end.
template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
std::coroutine_handle<> server<Socket, Timers, Handler, Frames>::run_ended(run& r) noexcept {
  session& s = *r.owner;
  s.h3.release(r.stream);
  const std::coroutine_handle<> task = r.task;
  if constexpr (one_each) {
    task.destroy(); // before the object, which the handler's own frame may refer to
    r.own.returned = true;
    if (!s.live || s.h3.pending_output(r.stream) == 0)
      drop_run(r);
  } else {
    drop_run(r);
    task.destroy(); // the frame: its response and buffers go back
  }
  --s.running;
  --running_;
  wake(s);
  if (!s.live && s.running == 0)
    free_session(s);
  if (running_ == 0 && serve_waiter_)
    return std::exchange(serve_waiter_, {});
  return std::noop_coroutine();
}

template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
void server<Socket, Timers, Handler, Frames>::call_buffered(session& s, quic::stream_id id,
                                                            const http::request_head& head,
                                                            std::span<const std::byte> body,
                                                            alloc::arena& arena,
                                                            whose request) noexcept {
  vtr::lease rb = responses_->try_acquire();
  if (rb.empty()) {
    ++stats_->no_response_buffer;
    return refuse_unserved(s, id, 503);
  }
  response rs(rb, responses_, arena.memory());
  bool taken = false;
  try {
    const http::request rq(head, body, nullptr, arena, stop_, &taken);
    http::detail::call_handler(handler_of(request), rq, rs, s);
  } catch (const std::exception& e) {
    handler_failed(request, taken ? http::request_head{} : head, &e, rs, rb);
  } catch (...) {
    handler_failed(request, taken ? http::request_head{} : head, nullptr, rs, rb);
  }
  answer(s, id, rs, rb);
  s.h3.release(id);
}

template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
detail::request_run<Frames> server<Socket, Timers, Handler, Frames>::run_awaited(
    server& self, run& r, const http::request_head& head, std::span<const std::byte> body,
    alloc::arena& arena, vtr::lease rb, io::cancel_token stop) {
  response rs(rb, self.responses_, arena.memory());
  io::linked_cancel_source handler_stop(stop);
  r.stop = &handler_stop.source();
  // The one place the handler is awaited, so the one catch (decision 0096 item 19).
  try {
    if constexpr (pulling) {
      body_reader reader(self, r, arena, handler_stop.token(), nullptr, &rs);
      http::body_stream source(reader);
      vtr::lease none;
      http::detail::detach_state d{.in = &none,
                                   .pool = nullptr,
                                   .body_from = 0,
                                   .body_size = 0,
                                   .consumed = 0,
                                   .stream = head.body == http::framing::none ? nullptr : &source,
                                   .gathered = true};
      const http::request rq(head, {}, &d, arena, handler_stop.token(), &r.taken);
      co_await http::detail::call_handler(self.handler_of(object_of(r)), rq, rs, *r.owner);
      if (r.pull.failed_status == 0 && reader.left_silent())
        r.pull.failed_status = 503; // what it wrote before is a part
    } else {
      const http::request rq(head, body, nullptr, arena, handler_stop.token(), &r.taken);
      co_await http::detail::call_handler(self.handler_of(object_of(r)), rq, rs, *r.owner);
    }
  } catch (const std::exception& e) {
    self.handler_failed(object_of(r), r.taken ? http::request_head{} : head, &e, rs, rb);
  } catch (...) {
    self.handler_failed(object_of(r), r.taken ? http::request_head{} : head, nullptr, rs, rb);
  }
  r.stop = nullptr;
  if (!r.gone) {
    std::uint16_t refused = 0; // a pulled body's failure is answered instead
    if constexpr (pulled)
      refused = r.pull.failed_status;
    if (refused != 0)
      self.refuse_run(r, refused);
    else
      self.answer(*r.owner, r.stream, rs, rb);
  }
  co_await end_of_run{&self, &r};
}

// Sends a buffered response: its head, then its body (the response buffer, the buffers past
// it, or the forwarded body), a DATA frame each. A head or body the heap refuses resets the
// stream (H3_INTERNAL_ERROR); one with more fields than a head holds, or an invalid status,
// is answered 500.
template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
void server<Socket, Timers, Handler, Frames>::answer(session& s, quic::stream_id id, response& rs,
                                                     vtr::lease& rb) noexcept {
  wake(s);
  if (!rs.valid_status()) {
    ++stats_->invalid_status;
    return refuse(s, id, 500);
  }
  http::retained forwarded = rs.take_forwarded();
  const std::uint64_t length =
      forwarded ? forwarded.size() : rb.size() + rs.more().size(http::response_more::part::body);
  if (!send_head(s, id, rs, rs.h1_prepared(), length, length == 0))
    return;
  // A response without content (HEAD, 1xx, 204, 304: respond_head's predicate, as http2's
  // server_connection::answer) ended with its head; the handler's body is dropped.
  if (length == 0 || s.h3.response_ended(id))
    return;
  bool ok = true;
  if (forwarded) {
    ok = s.h3.respond_data(id, forwarded.bytes(), true);
  } else {
    bool last = rs.more().size(http::response_more::part::body) == 0;
    ok = s.h3.respond_data(id, rb.bytes(), last);
    while (ok && !last) {
      const vtr::lease piece = rs.more().take(http::response_more::part::body);
      last = rs.more().size(http::response_more::part::body) == 0;
      ok = s.h3.respond_data(id, piece.bytes(), last);
    }
  }
  if (!ok)
    s.h3.reset(id, error_code::internal_error);
}

// The head of a response (the header comment's fields) with `length` as content-length
// (server_connection::unknown_length: none). False when it did not go: too many fields (500
// answered instead, nothing of the handler's), or the heap refused (the stream reset).
template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
template <class Fields>
bool server<Socket, Timers, Handler, Frames>::send_head(session& s, quic::stream_id id,
                                                        const Fields& rs,
                                                        const http::prepared_view& prepared,
                                                        std::uint64_t length, bool end) noexcept {
  http::field f[64];
  std::size_t count = 0;
  std::uint8_t has = 0;
  bool overflow = false;
  if (!prepared.empty()) {
    has = prepared.flags;
    std::string_view lines = prepared.image;
    if (prepared.status != 0)
      lines = lines.substr(lines.find("\r\n") + 2); // the status line
    overflow = !detail::split_lines(lines, f, count, 32);
  }
  if (!rs.without_content() && !(has & http::has_content_type))
    f[count++] = {"content-type", rs.content_type};
  if (!(has & http::has_server) && !cfg_->server_name.empty())
    f[count++] = {"server", cfg_->server_name};
  char date[29];
  if constexpr (http::dated_handler<Handler>) {
    const std::string_view dated = http::date_field(*h_, date);
    if (!dated.empty())
      f[count++] = {"date", dated};
  }
  if constexpr (http::fielded_handler<Handler>) {
    const http::prepared_view set = h_->always_fields();
    if (!set.empty() && !detail::split_lines(set.image, f, count, 56))
      overflow = true;
  }
  const std::span<const http::field> added = rs.added();
  if (added.size() > std::size(f) - count)
    overflow = true;
  for (std::size_t i = 0; !overflow && i < added.size(); ++i)
    f[count++] = added[i];
  if (overflow) {
    ++stats_->oversized_heads;
    refuse(s, id, 500);
    return false;
  }
  if (!s.h3.respond_head(id, rs.status, {f, count}, length, end)) {
    s.h3.reset(id, error_code::internal_error);
    wake(s); // the handler may go on for long
    return false;
  }
  ++stats_->responses;
  wake(s);
  return true;
}

template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
void server<Socket, Timers, Handler, Frames>::handler_failed(whose request,
                                                             const http::request_head& head,
                                                             const std::exception* what) noexcept {
  // Mirrored in libraries/net/http2/include/vtr/http2/detail/server_impl.hpp's
  // handler_failed: change both.
  ++stats_->handler_failures;
  if constexpr (requires(one& h) { h.on_failure(head, what); }) {
    static_assert(noexcept(handler_of(request).on_failure(head, what)),
                  "a handler's on_failure is noexcept (decision 0096 item 19)");
    handler_of(request).on_failure(head, what);
  }
}

template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
void server<Socket, Timers, Handler, Frames>::handler_failed(whose request,
                                                             const http::request_head& head,
                                                             const std::exception* what,
                                                             response& rs,
                                                             vtr::lease& rb) noexcept {
  handler_failed(request, head, what);
  (void)rb;
  rs.discard(); // a bare 500, unless failure_response answers
  if constexpr (requires(one& h) { h.failure_response(head, what, rs); }) {
    static_assert(noexcept(handler_of(request).failure_response(head, what, rs)),
                  "a handler's failure_response is noexcept (decision 0105)");
    handler_of(request).failure_response(head, what, rs);
  }
}

} // namespace vtr::http3
