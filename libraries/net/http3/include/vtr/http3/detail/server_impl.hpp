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

// One QUIC connection's HTTP/3: its server_connection and its requests' handlers. Live
// while its QUIC connection is the one it was made for; after that it holds only what its
// running handlers need, and goes when the last ends.
template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
struct server<Socket, Timers, Handler, Frames>::session {
  session(quic::connection& c, alloc::arena_memory& memory, const config& cfg) noexcept
      : quic(&c), h3(c, memory, cfg) {
    const quic::path_address p = c.peer_address();
    peer = p.host_len == 4 ? io::ipv6_endpoint(quic::from_path<io::ipv4_endpoint>(p))
                           : quic::from_path<io::ipv6_endpoint>(p);
    const auto id = c.original_dcid();
    id_size = static_cast<std::uint8_t>(id.size() < odcid.size() ? id.size() : odcid.size());
    std::memcpy(odcid.data(), id.data(), id_size);
  }
  // Whether `c` is still the connection this was made for (an endpoint's slot is reused).
  [[nodiscard]] bool serves(const quic::connection& c) const noexcept {
    const quic::conn_state st = c.state();
    if (st == quic::conn_state::idle || st == quic::conn_state::handshaking ||
        st == quic::conn_state::closed)
      return false;
    const auto id = c.original_dcid();
    return id.size() == id_size && std::memcmp(id.data(), odcid.data(), id_size) == 0;
  }
  // For http::peer_handler: the client's address (an IPv4 one mapped).
  [[nodiscard]] io::ipv6_endpoint peer_endpoint() const noexcept { return peer; }

  quic::connection* quic;
  server_connection h3;
  session* next = nullptr;
  run* runs = nullptr;     // this connection's handler tasks (an intrusive list)
  std::size_t running = 0; // their number
  bool live = true;        // false once its QUIC connection ended or was replaced
  io::ipv6_endpoint peer{};
  std::array<std::byte, 20> odcid{}; // the QUIC connection's original DCID, which names it
  std::uint8_t id_size = 0;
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
  time::instant acked_close_at{};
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
  io::cancel_source* stop = nullptr;    // the handler's stop, in the task's frame
  io::cancel_source* waiting = nullptr; // a streaming write waiting for room, in its frame
  // A pulled body's: the read waiting for input (in its frame; the turn's event_kind::body
  // cancels it), and the status its failure is answered with (0: none).
  struct pull_part {
    io::cancel_source* reading = nullptr;
    std::uint16_t failed_status = 0;
  };
  struct no_pull {};
  [[no_unique_address]] std::conditional_t<pulled, pull_part, no_pull> pull{};
};

// The quic driver's handler: one turn of one connection.
template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
struct server<Socket, Timers, Handler, Frames>::turn {
  server* self;
  void operator()(quic::connection& c) noexcept { self->on_turn(c); }
};

// The same, for serve with a watch: the watch reads the connection after its turn.
template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
template <class Watch>
struct server<Socket, Timers, Handler, Frames>::watched_turn {
  server* self;
  Watch* watch;
  void operator()(quic::connection& c) noexcept {
    self->on_turn(c);
    watch->turned(static_cast<const quic::connection&>(c));
  }
  // After the turn's packets went to the socket (quic::driver::serve's `sent`), for a watch
  // that reads what they carried (quic::connection::send_ended).
  void sent(quic::connection& c) noexcept
    requires requires(Watch& w, const quic::connection& conn) { w.sent(conn); }
  {
    watch->sent(static_cast<const quic::connection&>(c));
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
      stats_(&stats), driver_(socket, timers, datagrams, driver_stats), frames_(frames) {
  VTR_ASSERT(cfg.valid()); // a contract: the composition's configuration
  stall_reg_.self = this;
  stop_reg_.self = this;
}

template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
server<Socket, Timers, Handler, Frames>::~server() {
  VTR_ASSERT(running_ == 0); // serve has returned
  while (sessions_ != nullptr)
    free_session(*sessions_);
}

template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
vtr::task<void> server<Socket, Timers, Handler, Frames>::serve(quic::endpoint& ep,
                                                               io::cancel_token stop) {
  watch_stop(ep, stop);
  turn t{this};
  co_await driver_.serve(ep, t, stop_);
  end_serve();
  co_await all_ended{this};
  while (sessions_ != nullptr)
    free_session(*sessions_);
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
  while (sessions_ != nullptr)
    free_session(*sessions_);
}

// serve's start: the drive_ source fresh, `stop` watched (begin_drain at once if it came).
template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
void server<Socket, Timers, Handler, Frames>::watch_stop(quic::endpoint& ep,
                                                         io::cancel_token stop) noexcept {
  ep_ = &ep;
  draining_ = false;
  if (drive_.requested())
    drive_.reset();
  stop_ = drive_.token();
  if (!stop.register_callback(stop_reg_, &stop_requested) && stop.requested())
    begin_drain();
}

// serve's end, the driver stopped: every handler's stop requested.
template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
void server<Socket, Timers, Handler, Frames>::end_serve() noexcept {
  stop_reg_.unregister(); // (fired already, unless the driver stopped otherwise)
  for (session* s = sessions_; s != nullptr; s = s->next)
    close_session(*s);
  ep_ = nullptr;
}

// --- The turns ---------------------------------------------------------------------------

template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
void server<Socket, Timers, Handler, Frames>::on_turn(quic::connection& c) noexcept {
  sweep();
  session* state = live_of(c);
  quic::event e;
  while (c.poll_event(e)) {
    if (e.kind == quic::event_kind::connected) {
      if (state != nullptr)
        close_session(*state);
      state = nullptr;
      if (draining_) [[unlikely]] { // the stop came first: no new connection is served
        c.close(code(error_code::no_error));
        continue;
      }
      if (cfg_->max_connections_per_address != 0 &&
          from_address(c) >= cfg_->max_connections_per_address) [[unlikely]] {
        ++stats_->address_refusals; // its address holds its share: refused at once
        c.close(code(error_code::excessive_load));
        continue;
      }
      state = open_session(c);
      if (state == nullptr) { // no memory for the connection's state: refused at once
        ++stats_->refused_connections;
        c.close(code(error_code::internal_error));
        continue;
      }
      ++stats_->connections;
    }
    if (state != nullptr)
      state->h3.on_quic_event(e);
  }
  if (state != nullptr) {
    // Before the events: a claimed request it resets is reported by poll below.
    if (state->live && cfg_->stall_timeout != time::duration{}) [[unlikely]]
      watch_stalls(*state);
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
    if (state->live)
      wake_writers(*state);
    if (state->live && cfg_->idle_timeout != time::duration{} && !draining_) [[unlikely]]
      watch_idle(*state);
    count_answers(*state);
  }
  if (draining_) [[unlikely]]
    drain(c, state);
  free_dead();
}

// --- The stop's drain --------------------------------------------------------------------

template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
void server<Socket, Timers, Handler, Frames>::stop_requested(io::cancel_registration* r) noexcept {
  static_cast<stop_alarm*>(r)->self->begin_drain();
}

// Every connection gets its GOAWAY at its next turn (the wake turns every open slot, and
// each turn arms the drain's end); with no slot open, the driver stops at once.
template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
void server<Socket, Timers, Handler, Frames>::begin_drain() noexcept {
  draining_ = true;
  drain_until_ = timers_->now() + cfg_->drain_timeout;
  if (slots_ended()) {
    drive_.request_cancel();
    return;
  }
  wake_all();
}

template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
void server<Socket, Timers, Handler, Frames>::wake(const session& s) noexcept {
  driver_.wake(*s.quic);
}

// A turn of `c` while draining (`s`, its live state or none): its GOAWAY, then its close once the
// client has acknowledged it and every answer, or else past the drain's end; once `c` has ended and
// so has every other slot, the driver stops (nothing is left to send: a closed slot sends nothing).
template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
void server<Socket, Timers, Handler, Frames>::drain(quic::connection& c, session* s) noexcept {
  const quic::conn_state st = c.state();
  if (st == quic::conn_state::idle || st == quic::conn_state::closed) {
    if (slots_ended())
      drive_.request_cancel();
    return;
  }
  if (st == quic::conn_state::closing || st == quic::conn_state::draining)
    return; // its CONNECTION_CLOSE went or came: it ends at its closing period's end
  const time::instant now = timers_->now();
  time::instant wake = drain_until_;
  if (s != nullptr && s->live) {
    s->h3.shutdown(); // once: it sends GOAWAY at most once
    // Every answer acknowledged: nothing the client has not received is dropped. A
    // closing period's grace lets a client stack that drops unread data at
    // CONNECTION_CLOSE hand its application the rest; a client that closes first ends it.
    if (!s->acked && s->h3.answers_acknowledged()) {
      s->acked = true;
      s->acked_close_at = now + c.closing_period();
    }
    if (s->acked) {
      if (now >= s->acked_close_at && now < drain_until_) {
        ++stats_->acknowledged_closes;
        c.close(code(error_code::no_error));
        return;
      }
      wake = std::min(wake, s->acked_close_at);
    }
  }
  if (now >= drain_until_) {
    ++stats_->drain_closes;
    c.close(code(error_code::no_error)); // its closing period starts at the next send
    return;
  }
  arm_stall(wake); // (kept for an earlier stall deadline; re-armed after it)
}

template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
bool server<Socket, Timers, Handler, Frames>::slots_ended() const noexcept {
  for (const quic::connection* c : ep_->slots())
    if (c->state() != quic::conn_state::idle && c->state() != quic::conn_state::closed)
      return false;
  return true;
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

// The live state of `c`, or nullptr.
template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
auto server<Socket, Timers, Handler, Frames>::live_of(const quic::connection& c) noexcept
    -> session* {
  for (session* s = sessions_; s != nullptr; s = s->next)
    if (s->live && s->quic == &c)
      return s;
  return nullptr;
}

template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
auto server<Socket, Timers, Handler, Frames>::open_session(quic::connection& c) noexcept
    -> session* {
  void* at = memory_->take(memory_->ctx, sizeof(session), alignof(session));
  if (at == nullptr)
    return nullptr;
  session* s = nullptr;
  if constexpr (pulled) {
    config protocol = cfg_->protocol;
    protocol.offer_heads = true;
    s = new (at) session(c, *memory_, protocol);
  } else {
    s = new (at) session(c, *memory_, cfg_->protocol);
  }
  s->next = sessions_;
  sessions_ = s;
  ++session_count_;
  return s;
}

// Its QUIC connection is no longer this one's: the server_connection is told it closed
// (so nothing touches the QUIC connection again), and every handler's stop is requested.
template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
void server<Socket, Timers, Handler, Frames>::close_session(session& s) noexcept {
  if (!s.live)
    return;
  s.live = false;
  s.h3.on_quic_event(quic::event{.kind = quic::event_kind::closed});
  for (run* r = s.runs; r != nullptr; r = r->next) {
    r->gone = true;
    if (r->stop != nullptr)
      r->stop->request_cancel();
    if (r->waiting != nullptr)
      r->waiting->request_cancel();
  }
}

// Ends the state of every connection that closed, or whose slot another took, without a
// turn of its own (the driver turns only connections that are open).
template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
void server<Socket, Timers, Handler, Frames>::sweep() noexcept {
  for (session* s = sessions_; s != nullptr; s = s->next)
    if (s->live && !s->serves(*s->quic))
      close_session(*s);
}

template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
void server<Socket, Timers, Handler, Frames>::free_dead() noexcept {
  for (session* s = sessions_; s != nullptr;) {
    session* next = s->next;
    if (!s->live && s->running == 0)
      free_session(*s);
    s = next;
  }
}

template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
void server<Socket, Timers, Handler, Frames>::free_session(session& s) noexcept {
  for (session** p = &sessions_; *p != nullptr; p = &(*p)->next)
    if (*p == &s) {
      *p = s.next;
      break;
    }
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

// Wakes the streaming writes whose streams' queues are within the window again.
template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
void server<Socket, Timers, Handler, Frames>::wake_writers(session& s) noexcept {
  if constexpr (streamed)
    for (run* r = s.runs; r != nullptr; r = r->next)
      if (r->waiting != nullptr && s.h3.pending_output(r->stream) <= cfg_->write_window)
        r->waiting->request_cancel();
}

// The pulled body on `id` has input: its waiting read, if any, tries again.
template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
void server<Socket, Timers, Handler, Frames>::wake_reader(session& s, quic::stream_id id) noexcept {
  if constexpr (pulled)
    for (run* r = s.runs; r != nullptr; r = r->next)
      if (r->stream == id && r->pull.reading != nullptr)
        r->pull.reading->request_cancel();
}

// Resets `s`'s stalled responses (stall_timeouts; a claimed one's handler is stopped when
// the turn's poll reports it, event_kind::stalled) and arms the timer for its next
// deadline.
template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
void server<Socket, Timers, Handler, Frames>::watch_stalls(session& s) noexcept {
  const stall_sweep sweep = s.h3.expire_stalled(timers_->now(), cfg_->stall_timeout);
  if (sweep.expired != 0) {
    stats_->stall_timeouts += sweep.expired;
    wake(s); // the resets go out
  }
  arm_stall(sweep.next);
}

// A turn of `s` with idle_timeout set: a turn that finds a request using it stops its idle
// clock, one that finds none starts it; at idle_timeout its GOAWAY, then, unless the client
// closes first, its close (H3_NO_ERROR) one idle_timeout later. Not at the GOAWAY's
// acknowledgment: what the client's QUIC acknowledged its application may still be reading
// (a slow download's end), and a close can drop it there. A request the client opened after
// the GOAWAY is refused (its ID is past the GOAWAY's), so none is cut.
template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
void server<Socket, Timers, Handler, Frames>::watch_idle(session& s) noexcept {
  const time::instant now = timers_->now();
  if (!s.idle_goaway) {
    if (!s.h3.idle()) { // (a running handler's request is claimed: its record is there)
      s.idle = false;
      return;
    }
    if (!s.idle) {
      s.idle = true;
      s.idle_since = now;
    }
    if (now < s.idle_since + cfg_->idle_timeout) {
      arm_stall(s.idle_since + cfg_->idle_timeout);
      return;
    }
    s.h3.shutdown();
    s.idle_goaway = true;
    s.idle_since = now;
    ++stats_->idle_closes;
  }
  if (now >= s.idle_since + cfg_->idle_timeout) {
    s.quic->close(code(error_code::no_error));
    return;
  }
  arm_stall(s.idle_since + cfg_->idle_timeout);
}

// The one timer: armed at `at` unless one runs for an earlier time. A timer that fired, or
// whose stall moved on, only wakes the driver once more (every connection's turn arms the
// next).
template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
void server<Socket, Timers, Handler, Frames>::arm_stall(time::instant at) noexcept {
  if (at == time::instant::max())
    return;
  const bool running = stall_timer_.has_value() && !stall_source_.requested();
  if (running && stall_at_ <= at)
    return;
  stall_timer_.reset();
  stall_reg_.unregister();
  if (stall_source_.requested())
    stall_source_.reset(); // (fired: its registration went with the call)
  (void)stall_source_.token().register_callback(stall_reg_, &stall_fired);
  stall_timer_.emplace(*timers_, stall_source_, at);
  stall_at_ = at;
}

template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
void server<Socket, Timers, Handler, Frames>::stall_fired(io::cancel_registration* r) noexcept {
  static_cast<stall_alarm*>(r)->self->wake_all(); // every connection turns, and sweeps
}

template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
std::size_t
server<Socket, Timers, Handler, Frames>::from_address(const quic::connection& c) const noexcept {
  const quic::path_address p = c.peer_address();
  std::size_t count = 0;
  for (const session* s = sessions_; s != nullptr; s = s->next)
    if (s->live && s->quic->peer_address().same_host(p))
      ++count;
  return count;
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
    if (s.h3.body_pulled(id) && !h_->streams(*head))
      return s.h3.gather(id);
  }
  const std::span<const std::byte> body = s.h3.request_body(id);
  ++stats_->requests;
  if constexpr (requires(const quic::connection& c) { h_->stream_started(c, id); })
    h_->stream_started(static_cast<const quic::connection&>(*s.quic), id);
  if constexpr (!tasked) {
    call_buffered(s, id, *head, body, *arena);
  } else {
    bool streams = streaming;
    if constexpr (mixed)
      streams = h_->streams(*head);
    run* r = add_run(s, id);
    if (r == nullptr) {
      ++stats_->refused_requests;
      return refuse_unserved(s, id, 503);
    }
    detail::request_run<Frames> task{};
    if (streams) {
      if constexpr (streamed)
        task = run_streamed(*this, *r, *head, body, *arena, stop_);
    } else if constexpr (awaited) {
      vtr::lease rb = responses_->try_acquire();
      if (rb.empty()) {
        drop_run(*r);
        ++stats_->no_response_buffer;
        return refuse_unserved(s, id, 503);
      }
      task = run_awaited(*this, *r, *head, body, *arena, std::move(rb), stop_);
    }
    if (!task.handle) { // no frame (the response buffer went back with the argument)
      drop_run(*r);
      ++stats_->no_frame;
      return refuse_unserved(s, id, 503);
    }
    r->task = task.handle;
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
  drop_run(r);
  task.destroy(); // the frame: its response and buffers go back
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
                                                            alloc::arena& arena) noexcept {
  vtr::lease rb = responses_->try_acquire();
  if (rb.empty()) {
    ++stats_->no_response_buffer;
    return refuse_unserved(s, id, 503);
  }
  response rs(rb, responses_, arena.memory());
  bool taken = false;
  try {
    const http::request rq(head, body, nullptr, arena, stop_, &taken);
    http::detail::call_handler(*h_, rq, rs, s);
  } catch (const std::exception& e) {
    handler_failed(taken ? http::request_head{} : head, &e, rs, rb);
  } catch (...) {
    handler_failed(taken ? http::request_head{} : head, nullptr, rs, rb);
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
      body_reader reader(self, r, arena, handler_stop.token());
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
      co_await http::detail::call_handler(*self.h_, rq, rs, *r.owner);
    } else {
      const http::request rq(head, body, nullptr, arena, handler_stop.token(), &r.taken);
      co_await http::detail::call_handler(*self.h_, rq, rs, *r.owner);
    }
  } catch (const std::exception& e) {
    self.handler_failed(r.taken ? http::request_head{} : head, &e, rs, rb);
  } catch (...) {
    self.handler_failed(r.taken ? http::request_head{} : head, nullptr, rs, rb);
  }
  r.stop = nullptr;
  if (!r.gone) {
    std::uint16_t refused = 0; // a pulled body's failure is answered instead
    if constexpr (pulled)
      refused = r.pull.failed_status;
    if (refused != 0)
      self.refuse(*r.owner, r.stream, refused);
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
void server<Socket, Timers, Handler, Frames>::handler_failed(const http::request_head& head,
                                                             const std::exception* what) noexcept {
  // Mirrored in libraries/net/http2/include/vtr/http2/detail/server_impl.hpp's
  // handler_failed: change both.
  ++stats_->handler_failures;
  if constexpr (requires { h_->on_failure(head, what); }) {
    static_assert(noexcept(h_->on_failure(head, what)),
                  "a handler's on_failure is noexcept (decision 0096 item 19)");
    h_->on_failure(head, what);
  }
}

template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
void server<Socket, Timers, Handler, Frames>::handler_failed(const http::request_head& head,
                                                             const std::exception* what,
                                                             response& rs,
                                                             vtr::lease& rb) noexcept {
  handler_failed(head, what);
  (void)rb;
  rs.discard(); // a bare 500, unless failure_response answers
  if constexpr (requires { h_->failure_response(head, what, rs); }) {
    static_assert(noexcept(h_->failure_response(head, what, rs)),
                  "a handler's failure_response is noexcept (decision 0105)");
    h_->failure_response(head, what, rs);
  }
}

} // namespace vtr::http3
