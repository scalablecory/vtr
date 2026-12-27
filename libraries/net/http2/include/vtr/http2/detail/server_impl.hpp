// The bodies of server.hpp's functions. Their declarations and contracts are in
// `../server.hpp`, which includes this file at its end; included first, it includes
// server.hpp, which then finishes this file's definitions.
#pragma once

#include <vtr/http2/server.hpp> // IWYU pragma: keep

namespace vtr::http2 {

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
server_connection<Stream, Timers, Handler, Storage>::server_connection(
    Stream& stream, Timers& timers, buffer_pool& conn_pool, buffer_pool& resp_pool,
    Handler& handler, const server_config& cfg, server_stats& stats,
    alloc::arena_memory& memory) noexcept
    : s_(&stream), t_(&timers), conn_pool_(&conn_pool), resp_pool_(&resp_pool), h_(&handler),
      cfg_(&cfg), stats_(&stats), pcfg_(cfg.protocol), ctx_(memory) {
  pcfg_.side = role::server;
  if constexpr (tells_streams)
    written_.memory = &memory;
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
auto server_connection<Stream, Timers, Handler, Storage>::ctx(std::uint32_t id) noexcept
    -> stream_ctx* {
  for (auto& c : ctx_)
    if (c.id == id)
      return &c;
  return nullptr;
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
auto server_connection<Stream, Timers, Handler, Storage>::new_ctx(std::uint32_t id) noexcept
    -> stream_ctx* {
  for (auto& c : ctx_)
    if (c.id == 0) {
      c.clear();
      c.id = id;
      return &c;
    }
  return nullptr;
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
void server_connection<Stream, Timers, Handler, Storage>::release(std::uint32_t id) noexcept {
  if (stream_ctx* c = ctx(id)) {
    c->clear();
    if constexpr (tells_streams)
      stream_done(id);
  }
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
void server_connection<Stream, Timers, Handler, Storage>::stream_started(
    std::uint32_t id) noexcept {
  if constexpr (requires { h_->stream_started(id); })
    h_->stream_started(id);
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
void server_connection<Stream, Timers, Handler, Storage>::stream_done(std::uint32_t id) noexcept {
  static_assert(noexcept(h_->response_written(id)), "response_written is noexcept");
  if (out_.size() == 0) { // nothing unflushed: what it wrote is with the stream already
    h_->response_written(id);
    return;
  }
  written_streams& held = written_;
  if (!held.make_room()) { // the memory refused: this one is told a flush early
    h_->response_written(id);
    return;
  }
  held.ids[held.count++] = id;
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
bool server_connection<Stream, Timers, Handler, Storage>::written_streams::make_room() noexcept {
  if (count < room)
    return true;
  const std::uint32_t grown = room == 0 ? 8 : room * 2;
  constexpr std::size_t align = alignof(std::uint32_t);
  void* at = memory->take(memory->ctx, grown * sizeof(std::uint32_t), align);
  if (at == nullptr)
    return false;
  auto* table = static_cast<std::uint32_t*>(at);
  for (std::uint32_t i = 0; i < count; ++i)
    table[i] = ids[i];
  if (ids != nullptr)
    memory->give(memory->ctx, ids, room * sizeof(std::uint32_t), align);
  ids = table;
  room = grown;
  return true;
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
void server_connection<Stream, Timers, Handler, Storage>::told_written() noexcept {
  written_streams& held = written_;
  for (std::uint32_t i = 0; i < held.count; ++i)
    h_->response_written(held.ids[i]);
  held.count = 0;
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
bool server_connection<Stream, Timers, Handler, Storage>::needs_room(const event& ev) noexcept {
  // Any may be answered: a handler's head at its END_STREAM, a 413, 431 or 503 before it.
  return ev.kind == event_kind::headers || ev.kind == event_kind::data;
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
vtr::task<void> server_connection<Stream, Timers, Handler, Storage>::run(io::cancel_token stop) {
  ++stats_->connections;
  if (!cfg_->valid() || !http::handler_fields_ok(*h_)) {
    ++stats_->invalid_config;
    s_->close();
    co_return;
  }
  // Its two buffers. A dry pool is out of memory, answered at once (decision 0124): the
  // connection closes (counted in no_buffer) without waiting for a buffer to come back.
  in_ = conn_pool_->try_acquire();
  out_ = conn_pool_->try_acquire();
  if (in_.empty() || out_.empty() || in_.capacity() < connection::min_full_input ||
      out_.capacity() < response_room + 64) {
    ++stats_->no_buffer;
    s_->close();
    co_return;
  }
  note_buffers();
  if constexpr (pulled) {
    // A pulled body holds at most body_buffers buffers: the stream window it is given.
    const std::uint64_t room = std::uint64_t{body_buffers} * in_.capacity();
    if (room < pcfg_.initial_window_size)
      pcfg_.initial_window_size = static_cast<std::uint32_t>(room);
  }
  connection c(pcfg_, storage_.view(), stats_->protocol);
  c_ = &c;
  if constexpr (tasked)
    wake_.stop = stop;
  bool stopping = false, goaway = true;
  for (;;) {
    // Every complete frame already received, and a frame longer than in_ in pieces once in_
    // is full (read_more moved its start to the front). Nothing while DATA is parked.
    bool broken = false;
    for (bool next = !still_parked(); next;) {
      const bool full = in_.headroom() == 0 && in_.tailroom() == 0;
      const receive_result r = c.receive(in_.bytes(), full);
      if (r.ev.kind == event_kind::none) {
        // Nothing complete, or owed answers at a bound (control_due): those are written and
        // flushed below, and the loop then reads on from in_.
        in_.trim_front(static_cast<std::uint32_t>(r.consumed));
        break;
      }
      // A handler's response head is written as soon as it returns (its fields are
      // borrowed until then): make room first. DATA borrowed from in_ stays valid.
      if (needs_room(r.ev) && out_.tailroom() < response_room + 64 && !co_await flush()) {
        broken = true;
        break;
      }
      next = on_event(r.ev); // false: DATA parked, nothing more until it is stored
      in_.trim_front(static_cast<std::uint32_t>(r.consumed));
      if (c.failed())
        break;
    }
    if (broken)
      break;
    if (next_request_until_ != time::instant{}) [[unlikely]]
      expire_requests(); // the deadlines passed, if any
    if constexpr (tasked) {
      wake_.woken = false;
      if constexpr (streamed)
        take_posts(); // what does not fit waits for the flush below
      answer_ended();
    }
    fill_output();
    if (out_.size() > 0) {
      if (!co_await flush())
        break;
      continue; // windows or room may allow more now
    }
    if constexpr (tasked)
      if (wake_.woken)
        continue; // a handler ended, posted or read while the loop was writing
    if (c.failed()) {
      goaway = false; // already written
      break;
    }
    if (stop.requested() && !stopping) {
      stopping = true;
      c.shutdown(); // GOAWAY of 2^31-1 and a PING; at its ACK the final one; open ones finish
      continue;
    }
    if (c.going_away() && c.active_streams() == 0) {
      goaway = false;
      break;
    }
    if (c.peer_going_away() && c.active_streams() == 0)
      break; // the client opens no more streams: our GOAWAY, then close
    if constexpr (pulled) {
      if (parked_.stream != 0) { // no read until the parked DATA is stored or dropped
        co_await wait_parked(stop);
        continue;
      }
    }

    // What is still to send waits for window: its deadline starts.
    if (cfg_->window_timeout != time::duration{}) [[unlikely]]
      arm_windows();

    out_.reset(); // nothing to write: the buffer goes back to the pool while the read waits
    const read_result rr = co_await read_more(stop, stopping);
    // Data, or a request's deadline (request_timeout) passed: the loop goes on.
    if (rr == read_result::data || (rr == read_result::timeout && requests_due())) {
      if (take_output())
        continue;
      goaway = false; // nothing to write it with
      break;
    }
    if (rr == read_result::timeout && !(stopping && c.active_streams() == 0))
      ++stats_->timeouts; // not the bounded wait for a stopping server's PING ACK
    goaway = rr != read_result::eof && rr != read_result::failed;
    break;
  }
  if constexpr (tasked)
    stop_handlers(); // their responses have nowhere to go
  co_await finish(goaway && !c.failed());
  if constexpr (tasked) {
    while (wake_.running != 0)
      co_await handlers_done{this};
  }
  for (auto& x : ctx_) {
    if constexpr (tasked)
      if (x.run.task)
        x.run.task.destroy(); // ended: its frame holds the response, the arena outlives it
    x.clear();
  }
  c_ = nullptr;
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
bool server_connection<Stream, Timers, Handler, Storage>::on_event(const event& ev) noexcept {
  switch (ev.kind) {
  case event_kind::headers:
    if (ev.trailers)
      on_trailers(ev);
    else
      on_request(ev);
    break;
  case event_kind::data:
    if constexpr (pulled) {
      if constexpr (mixed && !pulling) { // a request not streamed has its body buffered
        if (const stream_ctx* c = ctx(ev.stream); c == nullptr || !pulls_body(*c)) {
          on_data(ev);
          break;
        }
      }
      c_->consume_connection(ev.data.size()); // stored or dropped: the connection goes on
      return store_data(ev.stream, ev.data, ev.end_stream);
    } else {
      on_data(ev);
    }
    break;
  case event_kind::reset:
  case event_kind::stream_error:
    if constexpr (tasked) {
      // A handler still holding the stream: stopped, and its response dropped when it ends
      // (answer_ended), its slot held until then. A pulled body's reader and a streaming
      // response's writer see the reset at once.
      if (stream_ctx* c = ctx(ev.stream); c != nullptr && c->run.task) {
        c->run.orphaned = true;
        if (!c->run.ended)
          c->run.stop->request_cancel();
        if constexpr (pulled)
          fail_body(*c, io::error::connection_reset, 0);
        break;
      }
    }
    release(ev.stream);
    break;
  default:
    break;
  }
  return true;
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
void server_connection<Stream, Timers, Handler, Storage>::on_request(const event& ev) noexcept {
  if (c_->shutting_down()) [[unlikely]] { // opened after the stop: its handler would be too
    ++stats_->refused_stopping;
    c_->reset(ev.stream, error_code::refused_stream); // not processed: the client may retry
    return;
  }
  ++stats_->requests;
  if constexpr (alt_svc_handler<Handler>)
    announce(ev.authority); // before the response's HEADERS

  stream_ctx* entry = new_ctx(ev.stream);
  if (!entry) { // only while reset streams' awaited handlers still hold slots
    ++stats_->refused_no_slot;
    c_->reset(ev.stream, error_code::refused_stream); // the client may retry it
    return;
  }
  entry->request_done = ev.end_stream;
  if (cfg_->request_timeout != time::duration{} && !ev.end_stream)
    start_deadline(*entry);
  if (ev.too_large) {
    ++stats_->too_large;
    refuse(*entry, 431);
    return;
  }
  if (const std::uint16_t status = store_head(*entry, ev); status != 0) {
    refuse(*entry, status);
    return;
  }
  if constexpr (mixed) // decision 0117 item 1: the kind chosen per request
    entry->streams = h_->streams(*entry->head);
  if constexpr (pulled && !(mixed && !pulling)) { // the handler starts now, and pulls the body
    start_pulled(*entry);                         // as it arrives
  } else {
    if constexpr (pulled) { // mixed: a streamed request's handler starts now, as above
      if (pulls_body(*entry)) {
        start_pulled(*entry);
        return;
      }
    }
    if (ev.end_stream) { // no body
      call_handler(ev.stream, {}, entry);
      return;
    }
    std::uint32_t buffered = 0;
    for (const auto& x : ctx_)
      buffered += x.req.empty() ? 0 : 1;
    if (buffered >= cfg_->max_request_buffers) {
      ++stats_->refused_no_buffer;
      release(ev.stream);
      c_->reset(ev.stream, error_code::refused_stream); // the client may retry it
      return;
    }
    entry->req = conn_pool_->try_acquire();
    if (entry->req.empty()) { // out of memory: refused at once (decision 0124)
      ++stats_->refused_no_buffer;
      release(ev.stream);
      c_->reset(ev.stream, error_code::refused_stream); // the client may retry it
      return;
    }
    note_buffers();
  }
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
void server_connection<Stream, Timers, Handler, Storage>::note_buffers() noexcept {
  std::uint64_t buffers = (in_.empty() ? 0 : 1) + (out_.empty() ? 0 : 1);
  for (const auto& x : ctx_) {
    buffers += x.req.empty() ? 0 : 1;
    if constexpr (pulled)
      buffers += x.body.count;
  }
  stats_->buffers_peak = std::max(stats_->buffers_peak, buffers);
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
bool server_connection<Stream, Timers, Handler, Storage>::take_output() noexcept {
  out_ = conn_pool_->try_acquire();
  if (out_.empty()) {
    ++stats_->no_buffer;
    return false;
  }
  note_buffers();
  return true;
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
std::uint16_t
server_connection<Stream, Timers, Handler, Storage>::store_head(stream_ctx& c,
                                                                const event& ev) noexcept {
  static_assert(std::is_trivially_destructible_v<http::request_head>); // never destroyed
  // The arena has no ceiling (the decoder bounded the fields): a failed allocation is its
  // memory refusing, answered 503.
  alloc::arena& arena = c.arena;
  void* at = arena.allocate(sizeof(http::request_head), alignof(http::request_head));
  const auto copy = [&](std::string_view s) {
    const std::span<char> out = http::copy_into(arena, {s.data(), s.size()});
    return std::string_view(out.data(), out.size());
  };
  std::span<const http::field> fields;
  if (at == nullptr || !http::copy_fields(arena, ev.fields, fields)) {
    ++stats_->arena_refusals;
    return 503;
  }
  auto* head = ::new (at) http::request_head;
  head->version_major = 2;
  head->method = copy(ev.method);
  head->target = copy(ev.path);
  head->host = copy(ev.authority);
  if (head->method.size() != ev.method.size() || head->target.size() != ev.path.size() ||
      head->host.size() != ev.authority.size()) {
    ++stats_->arena_refusals;
    return 503;
  }
  head->fields = fields.data();
  // Fits: a field costs at least 32 octets of max_header_list_size, a 32-bit count of octets
  // (RFC 9113 6.5.2), and a list over it is too_large.
  head->field_count = static_cast<std::uint32_t>(fields.size());
  c.head = head;
  c.head_request = ev.method == "HEAD";
  return 0;
}

// Answers `status` without calling the handler; the request's arena and body go back now
// (the rest of the request, if it is still arriving, is discarded).
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
void server_connection<Stream, Timers, Handler, Storage>::refuse(stream_ctx& sc,
                                                                 std::uint16_t status) noexcept {
  sc.head = nullptr;
  sc.arena.release();
  sc.req.reset();
  sc.big = nullptr; // was in the arena
  sc.gathered = sc.big_room = 0;
  answer(sc.id, status, &sc);
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
void server_connection<Stream, Timers, Handler, Storage>::start_deadline(stream_ctx& c) noexcept {
  c.request_until = t_->now() + cfg_->request_timeout;
  if (next_request_until_ == time::instant{}) // else it is earlier: one timeout for all
    next_request_until_ = c.request_until;
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
bool server_connection<Stream, Timers, Handler, Storage>::requests_due() const noexcept {
  return next_request_until_ != time::instant{} && t_->now() >= next_request_until_;
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
void server_connection<Stream, Timers, Handler, Storage>::expire_requests() noexcept {
  const time::instant now = t_->now();
  if (now < next_request_until_)
    return;
  time::instant next{};
  for (auto& c : ctx_) {
    if (c.id != 0 && c.window_until != time::instant{}) {
      if (c.window_until <= now) {
        window_expired(c); // the stream is gone: its request deadline with it
        continue;
      }
      if (next == time::instant{} || c.window_until < next)
        next = c.window_until;
    }
    if (c.id == 0 || c.request_until == time::instant{})
      continue;
    if (c.request_done || c.answered) { // ended in time, or already answered
      c.request_until = {};
      continue;
    }
    bool wait = c.request_until > now;
    if constexpr (pulled) {
      if (!wait && pulls_body(c)) { // its reader sees timed_out (408 before the head)
        c.request_until = {};
        ++stats_->request_timeouts;
        fail_body(c, io::error::timed_out, 408);
        continue;
      }
    }
    wait = wait || out_.tailroom() < response_room + 64; // its 408 after the flush
    if (wait) {
      if (next == time::instant{} || c.request_until < next)
        next = c.request_until;
      continue;
    }
    c.request_until = {};
    ++stats_->request_timeouts;
    refuse(c, 408); // ends the stream: RST_STREAM(NO_ERROR) after the answer (response_done)
  }
  next_request_until_ = next;
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
void server_connection<Stream, Timers, Handler, Storage>::arm_windows() noexcept {
  const time::instant now = t_->now();
  const bool connection_closed = c_->connection_send_window() <= 0;
  for (auto& c : ctx_) {
    if (c.id == 0 || c.window_until != time::instant{})
      continue; // no stream, or its deadline already runs
    const stream_slot* s = c_->find(c.id);
    if (s == nullptr || s->pending == 0 || (s->send_window > 0 && !connection_closed))
      continue; // nothing held back by a window
    c.window_until = now + cfg_->window_timeout;
    if (next_request_until_ == time::instant{} || c.window_until < next_request_until_)
      next_request_until_ = c.window_until;
  }
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
void server_connection<Stream, Timers, Handler, Storage>::window_expired(stream_ctx& c) noexcept {
  c.window_until = {}; // an orphaned stream keeps its slot until its task ends
  ++stats_->window_timeouts;
  if constexpr (pulled) {
    abandon(c.id, error_code::cancel); // a running handler orphaned, else released
  } else {
    c_->reset(c.id, error_code::cancel);
    release(c.id);
  }
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
void server_connection<Stream, Timers, Handler, Storage>::on_data(const event& ev) noexcept {
  c_->consume(ev.stream, ev.data.size());
  stream_ctx* c = ctx(ev.stream);
  if (!c || c->answered || c->req.empty())
    return; // answered early (413, 431): the rest is discarded
  const std::size_t have = c->big != nullptr ? c->gathered : c->req.size();
  if (ev.data.size() >
      cfg_->limits.max_body - std::min<std::uint64_t>(have, cfg_->limits.max_body)) {
    ++stats_->body_too_large;
    c->request_done = ev.end_stream;
    refuse(*c, 413);
    return;
  }
  if (c->big == nullptr && ev.data.size() <= c->req.tailroom()) [[likely]] {
    if (!ev.data.empty())
      std::memcpy(c->req.append(static_cast<std::uint32_t>(ev.data.size())).data(), ev.data.data(),
                  ev.data.size());
  } else if (!gather(*c, ev.data)) {
    ++stats_->arena_refusals;
    c->request_done = ev.end_stream;
    refuse(*c, 503);
    return;
  }
  if (!ev.end_stream)
    return;
  c->request_done = true;
  complete(*c); // no trailers
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
bool server_connection<Stream, Timers, Handler, Storage>::gather(
    stream_ctx& c, std::span<const std::byte> data) noexcept {
  const std::size_t have = c.big != nullptr ? c.gathered : c.req.size();
  const std::size_t need = have + data.size();
  if (need > c.big_room) {
    // Doubling, so a body gathered in many DATA frames is copied a bounded number of times;
    // max_body bounds the total (on_data).
    const std::size_t room =
        std::max(need, 2 * std::max<std::size_t>(c.big_room, c.req.capacity()));
    if (c.big == nullptr || !c.arena.extend(c.big, c.big_room, room)) {
      auto* at = static_cast<std::byte*>(c.arena.allocate(room, 1));
      if (at == nullptr)
        return false;
      if (have != 0)
        std::memcpy(at, c.big != nullptr ? c.big : c.req.bytes().data(), have);
      c.big = at;
    }
    c.big_room = room;
    c.gathered = have;
    c.req.clear(); // its bytes moved: the lease stays, as the stream's body buffer
  }
  if (!data.empty())
    std::memcpy(c.big + c.gathered, data.data(), data.size());
  c.gathered += data.size();
  return true;
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
void server_connection<Stream, Timers, Handler, Storage>::on_trailers(const event& ev) noexcept {
  stream_ctx* entry = ctx(ev.stream);
  if constexpr (pulled) {
    if constexpr (mixed && !pulling) { // a request it does not stream has a buffered body
      if (entry != nullptr && !pulls_body(*entry)) {
        buffered_trailers(entry, ev);
        return;
      }
    }
    // The body's end: its trailers in the request's arena for the reader to see (the body
    // failed: 431 when they are over the limits, 503 when the arena's memory refuses).
    if (!entry)
      return;
    entry->request_done = true;
    std::span<const http::field> trailers;
    if (entry->body.failed || entry->head == nullptr)
      return;
    if (ev.too_large) {
      ++stats_->too_large;
      fail_body(*entry, io::error::invalid_argument, 431);
      return;
    }
    if (entry->taken) {
      // A handler that took the arena before the body's end (http::request::take_arena)
      // took the head with it: the trailers are not stored (body_reader::take_arena waits
      // for them).
      wake_reader(*entry);
      return;
    }
    if (!http::copy_fields(entry->arena, ev.fields, trailers)) {
      ++stats_->arena_refusals;
      fail_body(*entry, io::error::no_buffer_space, 503);
      return;
    }
    entry->head->trailer_fields = trailers.data();
    entry->head->trailer_count = static_cast<std::uint32_t>(trailers.size()); // as store_head's
    wake_reader(*entry);
  } else {
    buffered_trailers(entry, ev);
  }
}

// A buffered body's trailers: into the request's arena, then the handler called.
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
void server_connection<Stream, Timers, Handler, Storage>::buffered_trailers(
    stream_ctx* entry, const event& ev) noexcept {
  if (!entry || entry->answered || entry->req.empty())
    return;
  entry->request_done = true;
  std::span<const http::field> trailers;
  if (ev.too_large) {
    ++stats_->too_large;
    refuse(*entry, 431);
    return;
  }
  if (!http::copy_fields(entry->arena, ev.fields, trailers)) {
    ++stats_->arena_refusals;
    refuse(*entry, 503);
    return;
  }
  entry->head->trailer_fields = trailers.data();
  entry->head->trailer_count = static_cast<std::uint32_t>(trailers.size()); // as store_head's
  complete(*entry);
}

// The request's END_STREAM after a body: the handler is called with the head from the
// request's arena and the body from its buffer, or from the arena when it was gathered.
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
void server_connection<Stream, Timers, Handler, Storage>::complete(stream_ctx& sc) noexcept {
  const std::span<const std::byte> body = sc.big != nullptr
                                              ? std::span<const std::byte>(sc.big, sc.gathered)
                                              : std::span<const std::byte>(sc.req.bytes());
  sc.head->body = http::framing::length;
  sc.head->content_length = body.size();
  if constexpr (awaited) {
    call_handler(sc.id, body, &sc); // sc.req holds the body until the handler is answered
  } else {
    // The request buffer is kept until the handler returns (the body points into it).
    vtr::lease keep = std::move(sc.req);
    call_handler(sc.id, body, &sc);
    keep.reset();
  }
}

// Calls the handler and answers with its response; the request's arena goes back after
// that, unless the handler took it (http::request::take_arena). An awaited handler's task
// is started instead, and answer_ended answers for it once it ends.
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
void server_connection<Stream, Timers, Handler, Storage>::call_handler(
    std::uint32_t id, std::span<const std::byte> body, stream_ctx* c) noexcept {
  stream_started(id);
  vtr::lease rb = resp_pool_->try_acquire();
  if (rb.empty()) {
    ++stats_->no_response_buffer;
    refuse(*c, 503);
    return;
  }
  if constexpr (awaited) {
    const detail::stream_run run = run_handler(*this, *c, body, std::move(rb), wake_.stop);
    if (!run.handle) { // the pool had no frame; `rb` went back with the call's argument
      ++stats_->no_frame;
      refuse(*c, 503);
      return;
    }
    c->run.task = run.handle;
    ++wake_.running;
    run.handle.resume(); // to the handler's first suspension, or its end
  } else {
    response rs(rb, resp_pool_, c->arena.memory());
    try {
      const http::request rq(*c->head, body, nullptr, c->arena, {}, &c->taken);
      // An http::response& parameter binds to rs; a generic one sees response.
      http::detail::call_handler(*h_, rq, rs, *s_);
    } catch (const std::exception& e) {
      handler_failed(failed_head(*c), &e, rs, rb);
    } catch (...) {
      handler_failed(failed_head(*c), nullptr, rs, rb);
    }
    respond(id, *c, rs, rb);
  }
}

// Answers with a handler's response: its HEADERS, and its body queued. The request's arena
// goes back after that (the response's fields may be in it), unless the handler took it.
// Reads nothing of the head, which a handler that took the arena may have freed.
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
void server_connection<Stream, Timers, Handler, Storage>::respond(std::uint32_t id, stream_ctx& c,
                                                                  response& rs,
                                                                  vtr::lease& rb) noexcept {
  if (!rs.valid_status()) {
    ++stats_->invalid_status;
    refuse(c, 500);
    return;
  }
  answer(id, rs.status, &c, c.head_request, &rs, &rb);
  c.head = nullptr;
  c.arena.release();
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
void server_connection<Stream, Timers, Handler, Storage>::handler_failed(
    const http::request_head& head, const std::exception* what, response& rs,
    vtr::lease& rb) noexcept {
  // Mirrored in libraries/net/http/include/vtr/http/detail/server_head.hpp's
  // handler_failed: change both.
  handler_failed(head, what);
  rs.discard(rb); // a bare 500, unless failure_response answers
  if constexpr (requires { h_->failure_response(head, what, rs); }) {
    static_assert(noexcept(h_->failure_response(head, what, rs)),
                  "a handler's failure_response is noexcept (decision 0105)");
    h_->failure_response(head, what, rs);
  }
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
void server_connection<Stream, Timers, Handler, Storage>::handler_failed(
    const http::request_head& head, const std::exception* what) noexcept {
  ++stats_->handler_failures;
  if constexpr (requires { h_->on_failure(head, what); }) {
    static_assert(noexcept(h_->on_failure(head, what)),
                  "a handler's on_failure is noexcept (decision 0096 item 19)");
    h_->on_failure(head, what);
  }
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
vtr::task<bool> server_connection<Stream, Timers, Handler, Storage>::flush() {
  if (out_.size() == 0)
    co_return true;
  io::cancel_source src;
  typename Timers::deadline dl(*t_, src, t_->now() + cfg_->write_timeout);
  auto c = co_await io::write_all(*s_, std::move(out_), src.token());
  out_ = std::move(c.buffer);
  out_.clear();
  if constexpr (tells_streams) {
    if (c.status)
      told_written();
    else
      written_.count = 0; // the connection ends: nothing more is sent
  }
  co_return c.status.has_value();
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
auto server_connection<Stream, Timers, Handler, Storage>::read_more(io::cancel_token stop,
                                                                    bool stopping)
    -> vtr::task<read_result> {
  // The unread bytes move to the front, so a whole frame always fits.
  if (in_.size() == 0) {
    in_.clear();
  } else if (in_.headroom() > 0) {
    const std::uint32_t n = in_.size();
    std::memmove(in_.storage(), in_.bytes().data(), n);
    in_.set_region(0, n);
  }
  // Once stopping, `stop` no longer cancels reads (it already has been requested).
  io::linked_cancel_source src(stopping ? io::cancel_token{} : stop);
  // Stopping with no stream open, only the PING's ACK after the first GOAWAY is due (RFC
  // 9113 6.8): linger at most, then the final GOAWAY goes without it.
  const time::duration quiet = stopping ? cfg_->linger : cfg_->idle_timeout;
  const time::duration limit = c_->active_streams() == 0 ? quiet : cfg_->read_timeout;
  // No deadline while an awaited handler runs: the peer waits for its answer. A request's
  // deadline (request_timeout) bounds the read in any case.
  std::optional<typename Timers::deadline> dl;
  bool handlers_running = false;
  if constexpr (tasked) {
    handlers_running = wake_.running != 0;
    wake_.reading = &src.source(); // a handler's end, read or post cancels the read (wake)
  }
  time::instant until = next_request_until_;
  if (!handlers_running) {
    const time::instant idle = t_->now() + limit;
    if (until == time::instant{} || idle < until)
      until = idle;
  }
  if (until != time::instant{})
    dl.emplace(*t_, src.source(), until);
  auto r = co_await s_->read(std::move(in_), src.token());
  if constexpr (tasked)
    wake_.reading = nullptr;
  in_ = std::move(r.buffer);
  if (!r.status) {
    if (r.status.error() == io::error::canceled) {
      if constexpr (tasked)
        if (wake_.woken)
          co_return read_result::data; // woken by a handler's end: answer it
      co_return stop.requested() && !stopping ? read_result::data : read_result::timeout;
    }
    co_return read_result::failed;
  }
  co_return *r.status == 0 ? read_result::eof : read_result::data;
}

// GOAWAY (when the connection is still sound and has not sent one), then a graceful close:
// shut down writing, drain input briefly, close.
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
vtr::task<void> server_connection<Stream, Timers, Handler, Storage>::finish(bool goaway) {
  for (int i = 0; goaway && i < 2 && !c_->going_away(); ++i)
    c_->shutdown(); // closing now: the final GOAWAY at once, not the first of a server's two
  if (out_.empty())
    out_ = conn_pool_->try_acquire(); // given back while it read; without one, no GOAWAY
  if (!out_.empty()) {
    out_.commit(static_cast<std::uint32_t>(c_->write_control(out_.spare())));
    (void)co_await flush();
  }
  if (s_->shutdown_write() && !in_.empty()) {
    io::cancel_source src;
    typename Timers::deadline dl(*t_, src, t_->now() + cfg_->linger);
    while (!src.token().requested()) {
      in_.clear();
      auto r = co_await s_->read(std::move(in_), src.token());
      in_ = std::move(r.buffer);
      if (!r.status || *r.status == 0 || in_.empty())
        break;
    }
  }
  s_->close();
}

} // namespace vtr::http2

namespace vtr::http2 {

namespace detail {

template <class Storage, io::byte_stream Stream, io::timer_service Timers, class Handler>
vtr::task<void> serve_counted(Stream stream, Timers& timers, buffer_pool& conn_pool,
                              buffer_pool& resp_pool, Handler& handler, const server_config& cfg,
                              server_stats& stats, io::cancel_token stop,
                              alloc::arena_memory& memory) {
  {
    server_connection<Stream, Timers, Handler, Storage> c(stream, timers, conn_pool, resp_pool,
                                                          handler, cfg, stats, memory);
    co_await c.run(stop);
  }
  --stats.active;
  stats.accept_gate.connection_ended();
}

template <class Storage, io::byte_stream Stream, io::timer_service Timers, class Handler>
vtr::task<void> serve_counted_own(Stream stream, Timers& timers, buffer_pool& conn_pool,
                                  buffer_pool& resp_pool, Handler& handler,
                                  const server_config& cfg, server_stats& stats,
                                  io::cancel_token stop) {
  alloc::arena_memory memory{};
  co_await serve_counted<Storage>(std::move(stream), timers, conn_pool, resp_pool, handler, cfg,
                                  stats, stop, memory);
}

// serve_counted for serve_with: the accept loop's stream by reference, moved into the frame
// before the first suspension (http::spawner), so a refused frame leaves it with the loop.
// `memory` is the connection's own when null. Mirrors serve_counted: change both. `in` is
// always an rvalue (the loop moves its stream in), so the forward below is a move.
template <class Storage, class Frames, io::byte_stream Stream, io::timer_service Timers,
          class Handler>
vtr::task<void> serve_accepted(std::allocator_arg_t, Frames&, Stream&& in, Timers& timers,
                               buffer_pool& conn_pool, buffer_pool& resp_pool, Handler& handler,
                               const server_config& cfg, server_stats& stats, io::cancel_token stop,
                               alloc::arena_memory* memory) {
  Stream stream = std::forward<Stream>(in);
  bool refused = false;
  {
    alloc::arena_memory own{};
    server_connection<Stream, Timers, Handler, Storage> c(
        stream, timers, conn_pool, resp_pool, handler, cfg, stats, memory ? *memory : own);
    try {
      co_await c.run(stop);
    } catch (const vtr::out_of_space&) { // a frame the connection needed was refused
      refused = true;
    }
  }
  if (refused) [[unlikely]] {
    ++stats.frame_refusals;
    stream.close();
  }
  --stats.active;
  stats.accept_gate.connection_ended();
}

// serve()'s admission (io::accept_policy): up to max_connections served, each in a task;
// the rest closed at once and counted (rejected_connections), and one whose task's frame
// was refused too (frame_refusals): no frame, no preface, no GOAWAY. Every reference must
// outlive the loop and its tasks.
template <class Storage, io::byte_stream Stream, io::timer_service Timers, class Handler,
          http::spawner Spawner, class Memory, class Frames>
struct serve_policy {
  Timers& timers;
  Spawner& sp;
  buffer_pool& conn_pool;
  buffer_pool& resp_pool;
  Handler& handler;
  const server_config& cfg;
  server_stats& stats;
  unsigned max_connections;
  [[no_unique_address]] Memory memory; // alloc::arena_memory*, or own_memory
  Frames& frames;

  // Nothing accepted when false: every connection would be closed at once.
  bool valid() const noexcept { return cfg.valid(); }
  io::accept_gate& gate() noexcept { return stats.accept_gate; }
  std::uint64_t& accept_errors() noexcept { return stats.accept_errors; }
  std::uint64_t active() const noexcept { return stats.active; }
  time::duration backoff() const noexcept { return cfg.accept_backoff; }

  [[gnu::always_inline]] bool admit(Stream& s, io::cancel_token stop) {
    if (stats.active >= max_connections) {
      ++stats.rejected_connections;
      return false;
    }
    io::no_delay(s);
    ++stats.active;
    alloc::arena_memory* shared = nullptr;
    if constexpr (!std::is_same_v<Memory, own_memory>)
      shared = memory;
    // A refused frame (the task's, which throws, or its starter's, which spawn reports)
    // leaves the stream here, for the loop to close.
    bool started = false;
    try {
      started = http::spawn_started(
          sp, serve_accepted<Storage>(std::allocator_arg, frames, std::move(s), timers, conn_pool,
                                      resp_pool, handler, cfg, stats, stop, shared));
    } catch (const vtr::out_of_space&) {
    }
    if (started)
      return true;
    --stats.active;
    ++stats.frame_refusals;
    return false;
  }
};

template <class Storage, io::stream_listener Listener, io::timer_service Timers, class Handler,
          http::spawner Spawner, class Memory, class Frames>
vtr::task<void> serve_with(Listener& listener, Timers& timers, Spawner& sp, buffer_pool& conn_pool,
                           buffer_pool& resp_pool, Handler& handler, const server_config& cfg,
                           server_stats& stats, unsigned max_connections, io::cancel_token stop,
                           Memory memory, Frames& frames) {
  using policy = serve_policy<Storage, typename Listener::stream_type, Timers, Handler, Spawner,
                              Memory, Frames>;
  return io::accept_loop(listener, timers,
                         policy{timers, sp, conn_pool, resp_pool, handler, cfg, stats,
                                max_connections, memory, frames},
                         stop);
}

} // namespace detail

} // namespace vtr::http2

namespace vtr::http2 {

template <class Storage, io::byte_stream Stream, io::timer_service Timers, class Handler>
vtr::task<void> serve_connection(Stream stream, Timers& timers, buffer_pool& conn_pool,
                                 buffer_pool& resp_pool, Handler& handler, const server_config& cfg,
                                 server_stats& stats, io::cancel_token stop,
                                 alloc::arena_memory& memory) {
  ++stats.active;
  return detail::serve_counted<Storage>(std::move(stream), timers, conn_pool, resp_pool, handler,
                                        cfg, stats, stop, memory);
}

template <class Storage, io::byte_stream Stream, io::timer_service Timers, class Handler>
vtr::task<void> serve_connection(Stream s, Timers& t, buffer_pool& conn_pool,
                                 buffer_pool& resp_pool, Handler& h, const server_config& cfg,
                                 server_stats& stats, io::cancel_token stop) {
  ++stats.active;
  return detail::serve_counted_own<Storage>(std::move(s), t, conn_pool, resp_pool, h, cfg, stats,
                                            stop);
}

template <class Storage, io::stream_listener Listener, io::timer_service Timers, class Handler,
          http::spawner Spawner>
vtr::task<void> serve(Listener& listener, Timers& timers, Spawner& sp, buffer_pool& conn_pool,
                      buffer_pool& resp_pool, Handler& handler, const server_config& cfg,
                      server_stats& stats, unsigned max_connections, io::cancel_token stop,
                      alloc::arena_memory& memory) {
  return detail::serve_with<Storage>(listener, timers, sp, conn_pool, resp_pool, handler, cfg,
                                     stats, max_connections, stop, &memory, vtr::default_frames);
}

template <class Storage, io::stream_listener Listener, io::timer_service Timers, class Handler,
          http::spawner Spawner>
vtr::task<void> serve(Listener& listener, Timers& t, Spawner& sp, buffer_pool& conn_pool,
                      buffer_pool& resp_pool, Handler& h, const server_config& cfg,
                      server_stats& stats, unsigned max_connections, io::cancel_token stop) {
  return detail::serve_with<Storage>(listener, t, sp, conn_pool, resp_pool, h, cfg, stats,
                                     max_connections, stop, detail::own_memory{},
                                     vtr::default_frames);
}

template <class Storage, io::stream_listener Listener, io::timer_service Timers, class Handler,
          http::spawner Spawner, vtr::frame_allocator_source Frames>
vtr::task<void> serve(Listener& listener, Timers& timers, Spawner& sp, buffer_pool& conn_pool,
                      buffer_pool& resp_pool, Handler& handler, const server_config& cfg,
                      server_stats& stats, unsigned max_connections, io::cancel_token stop,
                      Frames& frames) {
  return detail::serve_with<Storage>(listener, timers, sp, conn_pool, resp_pool, handler, cfg,
                                     stats, max_connections, stop, detail::own_memory{}, frames);
}

} // namespace vtr::http2
