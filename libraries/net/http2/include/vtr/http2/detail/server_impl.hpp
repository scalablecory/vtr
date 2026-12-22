// The bodies of server.hpp's functions. Their declarations and contracts are in
// `../server.hpp`, which includes this file at its end; included first, it includes
// server.hpp, which then finishes this file's definitions.
#pragma once

#include <vtr/http2/server.hpp> // IWYU pragma: keep

namespace vtr::http2 {

namespace detail {
// Appends the fields of `lines` (an HTTP/1.1 field block: "Name: value" lines, each ending
// CR LF, as a prepared set's image) to `out` from `count`; false when a line has no colon
// or `count` would pass `limit` (the fields up to there stay appended).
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

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
server_connection<Stream, Timers, Handler, Storage>::server_connection(
    Stream& stream, Timers& timers, buffer_pool& conn_pool, buffer_pool& resp_pool,
    Handler& handler, const server_config& cfg, server_stats& stats,
    alloc::arena_memory& memory) noexcept
    : s_(&stream), t_(&timers), conn_pool_(&conn_pool), resp_pool_(&resp_pool), h_(&handler),
      cfg_(&cfg), stats_(&stats), pcfg_(cfg.protocol), ctx_(memory) {
  pcfg_.side = role::server;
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
  if (stream_ctx* c = ctx(id))
    c->clear();
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
bool server_connection<Stream, Timers, Handler, Storage>::needs_room(const event& ev) noexcept {
  return (ev.kind == event_kind::headers || ev.kind == event_kind::data) && ev.end_stream;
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
      c.shutdown(); // GOAWAY: no new streams; the open ones finish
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

    out_.reset(); // nothing to write: the buffer goes back to the pool while the read waits
    const read_result rr = co_await read_more(stop, stopping);
    if (rr == read_result::data) {
      if (take_output())
        continue;
      goaway = false; // nothing to write it with
      break;
    }
    if (rr == read_result::timeout)
      ++stats_->timeouts;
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
  ++stats_->requests;
  stream_ctx* entry = new_ctx(ev.stream);
  if (!entry) { // only while reset streams' awaited handlers still hold slots
    ++stats_->refused_no_slot;
    c_->reset(ev.stream, error_code::refused_stream); // the client may retry it
    return;
  }
  entry->request_done = ev.end_stream;
  if (ev.too_large || ev.fields.size() > UINT16_MAX) {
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
  head->field_count = static_cast<std::uint16_t>(fields.size()); // at most UINT16_MAX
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
  answer(sc.id, status, &sc);
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
void server_connection<Stream, Timers, Handler, Storage>::on_data(const event& ev) noexcept {
  c_->consume(ev.stream, ev.data.size());
  stream_ctx* c = ctx(ev.stream);
  if (!c || c->answered || c->req.empty())
    return; // answered early (413, 431): the rest is discarded
  if (ev.data.size() > c->req.tailroom() ||
      c->req.size() + ev.data.size() > cfg_->limits.max_body) {
    ++stats_->body_too_large;
    c->request_done = ev.end_stream;
    refuse(*c, 413);
    return;
  }
  if (!ev.data.empty())
    std::memcpy(c->req.append(static_cast<std::uint32_t>(ev.data.size())).data(), ev.data.data(),
                ev.data.size());
  if (!ev.end_stream)
    return;
  c->request_done = true;
  complete(*c); // no trailers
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
    if (ev.too_large || ev.fields.size() > UINT16_MAX) {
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
    entry->head->trailer_count = static_cast<std::uint16_t>(trailers.size());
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
  if (ev.too_large || ev.fields.size() > UINT16_MAX) {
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
  entry->head->trailer_count = static_cast<std::uint16_t>(trailers.size());
  complete(*entry);
}

// The request's END_STREAM after a body: the handler is called with the head from the
// request's arena and the body from its buffer.
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
void server_connection<Stream, Timers, Handler, Storage>::complete(stream_ctx& sc) noexcept {
  const auto body = sc.req.bytes();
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
    response rs(rb);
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

// Writes a response's HEADERS and, when it has content, queues its body. Without `rs` it
// is an error answer: no content.
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
void server_connection<Stream, Timers, Handler, Storage>::answer(std::uint32_t id,
                                                                 std::uint16_t status,
                                                                 stream_ctx* c, bool head_request,
                                                                 response* rs,
                                                                 vtr::lease* body) noexcept {
  c->answered = true;
  http::retained fwd;
  std::span<const std::byte> content;
  const bool no_content = status < 200 || status == 204 || status == 304;
  if (rs) {
    fwd = rs->take_forwarded();
    content = fwd ? fwd.bytes() : body->bytes();
  }
  const std::uint64_t length = content.size();
  const bool end = no_content || content.empty() || head_request;
  if (!write_head(id, status, c, static_cast<const response*>(rs), &length, end))
    return;
  if (end) {
    response_done(*c);
    return;
  }
  if (fwd) {
    c->fwd = std::move(fwd);
  } else {
    c->resp = std::move(*body);
  }
  c_->set_pending(id, content.size(), true);
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
template <class R>
bool server_connection<Stream, Timers, Handler, Storage>::write_head(
    std::uint32_t id, std::uint16_t status, stream_ctx* c, const R* rs,
    const std::uint64_t* content_length, bool end) noexcept {
  const bool no_content = status < 200 || status == 204 || status == 304;
  // :status is exactly three digits (RFC 9113 8.3.2, RFC 9110 15): written in place.
  char digits[3] = {static_cast<char>('0' + status / 100),
                    static_cast<char>('0' + status / 10 % 10),
                    static_cast<char>('0' + status % 10)};
  char length[charconv::max_integer_chars<std::uint64_t>];
  const std::size_t length_size =
      content_length != nullptr ? charconv::format_integer(*content_length, length) : 0;
  // Fields: an HTTP/1.1 prepared set's lines, content-type, server, date, always_fields,
  // content-length, the added ones. (An HPACK prepared set goes as it is, before them.)
  http::field f[64];
  std::size_t count = 0;
  const http::field status_field{":status", std::string_view(digits, 3)};
  std::span<const http::field> pseudo(&status_field, 1);
  std::span<const std::byte> prepared;
  std::uint8_t has = 0;
  bool overflow = false;
  if (rs) {
    const http::prepared_view& h1p = rs->h1_prepared();
    // An HTTP/1.1 head the handler lists (http::head_list) goes as its HPACK image.
    prepared_view h2p = rs->h2_prepared();
    if constexpr (!std::is_same_v<http::heads_of_t<Handler>, http::head_list<>>)
      if (h2p.empty() && !h1p.empty())
        h2p = block_for(h1p, head_pairs<http::heads_of_t<Handler>>::table);
    if (!h2p.empty()) {
      has = h2p.flags;
      prepared = h2p.image;
      if (h2p.status != 0) {
        if (h2p.status == status)
          pseudo = {};
        else
          prepared = prepared.subspan(h2p.status_bytes);
      }
    } else if (!h1p.empty()) {
      has = h1p.flags;
      std::string_view lines = h1p.image;
      if (h1p.status != 0)
        lines = lines.substr(lines.find("\r\n") + 2); // the status line
      overflow = !detail::split_lines(lines, f, count, 32);
    }
  }
  if (!no_content && rs && !(has & http::has_content_type))
    f[count++] = {"content-type", rs->content_type};
  if (!(has & http::has_server) && !cfg_->server_name.empty())
    f[count++] = {"server", cfg_->server_name};
  char date[29];
  if constexpr (http::dated_handler<Handler>) {
    const std::string_view dated = http::date_field(*h_, date);
    if (!dated.empty())
      f[count++] = {"date", dated};
  }
  // The host's fields (decision 0108 item 17: http::fielded_handler), on error answers too;
  // at most 56 leaves room for content-length, and the added fields are checked against 64
  // below.
  if constexpr (http::fielded_handler<Handler>) {
    const http::prepared_view set = h_->always_fields();
    if (!set.empty() && !detail::split_lines(set.image, f, count, 56))
      overflow = true;
  }
  if (!no_content && content_length != nullptr)
    f[count++] = {"content-length", std::string_view(length, length_size)};
  if (rs)
    for (const auto& x : rs->added()) {
      if (count == 64) {
        overflow = true;
        break;
      }
      f[count++] = x;
    }
  header_list hl{pseudo, prepared, {f, count}};
  if (overflow || c_->headers_bound(hl) > response_room) {
    ++stats_->oversized_heads;
    answer(id, 500, c);
    return false;
  }
  auto w = c_->write_headers(id, hl, end, out_.spare());
  if (!w) {
    if (w.error() == send_error::invalid_field && rs) {
      // A field HTTP/2 cannot carry (a connection-specific one, a value with surrounding
      // whitespace): answered 500 instead, without the handler's fields.
      ++stats_->oversized_heads;
      answer(id, 500, c);
      return false;
    }
    c_->reset(id, error_code::internal_error);
    c->request_done = true; // reset: nothing more comes
    response_done(*c);
    return false;
  }
  out_.commit(static_cast<std::uint32_t>(*w));
  ++stats_->responses;
  return true;
}

// The response ended: a request still sending is told to stop (RFC 9113 8.1).
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
void server_connection<Stream, Timers, Handler, Storage>::response_done(stream_ctx& c) noexcept {
  const std::uint32_t id = c.id;
  if (!c.request_done && c_->find(id))
    c_->reset(id, error_code::no_error);
  if constexpr (tasked) {
    if (c.run.task) { // a streaming handler still running: released when it ends
      c.sent = true;
      c.request_done = true;
      return;
    }
  }
  release(id);
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
void server_connection<Stream, Timers, Handler, Storage>::fill_output() noexcept {
  out_.commit(static_cast<std::uint32_t>(c_->write_control(out_.spare())));
  for (;;) {
    const std::uint32_t id = c_->next_stream();
    if (id == 0)
      break;
    stream_ctx* c = ctx(id);
    if (!c) {
      c_->set_pending(id, 0, false);
      continue;
    }
    std::span<const std::byte> rest =
        c->fwd ? c->fwd.bytes().subspan(c->fwd_sent) : std::span<const std::byte>(c->resp.bytes());
    const data_written w = c_->write_data(id, rest, ends_after(*c), out_.spare());
    if (w.written == 0)
      break;
    out_.commit(static_cast<std::uint32_t>(w.written));
    if (c->fwd)
      c->fwd_sent += w.taken;
    else
      c->resp.trim_front(static_cast<std::uint32_t>(w.taken));
    if (w.ended)
      response_done(*c);
  }
  out_.commit(static_cast<std::uint32_t>(c_->write_control(out_.spare())));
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
  const time::duration limit = c_->active_streams() == 0 ? cfg_->idle_timeout : cfg_->read_timeout;
  // No deadline while an awaited handler runs: the peer waits for its answer.
  std::optional<typename Timers::deadline> dl;
  bool handlers_running = false;
  if constexpr (tasked) {
    handlers_running = wake_.running != 0;
    wake_.reading = &src.source(); // a handler's end, read or post cancels the read (wake)
  }
  if (!handlers_running)
    dl.emplace(*t_, src.source(), t_->now() + limit);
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
  if (goaway)
    c_->shutdown();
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
}

template <class Storage, io::stream_listener Listener, io::timer_service Timers, class Handler,
          http::spawner Spawner, class Memory, class Frames>
vtr::task<void> serve_with(Listener& listener, Timers& timers, Spawner& sp, buffer_pool& conn_pool,
                           buffer_pool& resp_pool, Handler& handler, const server_config& cfg,
                           server_stats& stats, unsigned max_connections, io::cancel_token stop,
                           Memory memory, Frames& frames) {
  if (!cfg.valid()) // nothing accepted: every connection would be closed at once
    co_return;
  while (!stop.requested()) {
    auto accepted = co_await listener.accept(stop);
    if (!accepted) {
      const auto action = io::after_failed_accept(accepted.error());
      if (action == io::accept_action::stop)
        co_return;
      ++stats.accept_errors;
      if (action == io::accept_action::back_off)
        co_await io::pause_until(timers, timers.now() + cfg.accept_backoff, stop);
      continue;
    }
    if (stats.active >= max_connections) {
      ++stats.rejected_connections;
      accepted->close();
      continue;
    }
    if constexpr (requires { accepted->set_nodelay(true); })
      accepted->set_nodelay(true);
    ++stats.active;
    alloc::arena_memory* shared = nullptr;
    if constexpr (std::is_same_v<Memory, own_memory>)
      (void)memory;
    else
      shared = memory;
    // A refused frame (the task's, which throws, or its starter's, which spawn reports)
    // leaves the stream here, closed at once and counted: no frame, no preface, no GOAWAY.
    bool started = false;
    try {
      started = http::spawn_started(
          sp, serve_accepted<Storage>(std::allocator_arg, frames, std::move(*accepted), timers,
                                      conn_pool, resp_pool, handler, cfg, stats, stop, shared));
    } catch (const vtr::out_of_space&) {
    }
    if (started)
      continue;
    --stats.active;
    ++stats.frame_refusals;
    accepted->close();
  }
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
