// The dispatching side of server.hpp's server_connection: each event of the connection
// (a request's HEADERS, its DATA and trailers, a reset) taken to its stream, the request's
// head and body stored, its deadlines, and the handler called. Part of server.hpp, which
// includes it after server_impl.hpp; included first, it includes server.hpp.
#pragma once

#include <vtr/http2/server.hpp> // IWYU pragma: keep

#include <vtr/core/bad_alloc.hpp>

namespace vtr::http2 {

namespace detail {
// The server's own text for a refusing_handler, the words of HTTP/1.1's server.
constexpr std::string_view why_refused(std::uint16_t status) noexcept {
  switch (status) {
  case 408:
    return "request body timeout";
  case 413:
    return "content too large";
  case 431:
    return "request head too large";
  case 500:
    return "invalid response status";
  default: // 503
    return "no memory for the request";
  }
}
} // namespace detail

template <io::byte_stream Stream, io::timer_service Timers, class Handler>
bool server_connection<Stream, Timers, Handler>::on_event(const event& ev) noexcept {
  switch (ev.kind) {
  case event_kind::headers:
    if (ev.trailers)
      on_trailers(ev);
    else
      on_request(ev);
    c_->release_fields(); // of a head that was not stored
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
      // (answer_ended), its record held until then. A pulled body's reader and a streaming
      // response's writer see the reset at once.
      if (stream_ctx* c = ctx(ev.stream); c != nullptr && c->run.task) {
        c->run.orphaned = true;
        outlives(*c);
        mark(*c);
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

template <io::byte_stream Stream, io::timer_service Timers, class Handler>
void server_connection<Stream, Timers, Handler>::on_request(const event& ev) noexcept {
  if (c_->shutting_down()) [[unlikely]] { // opened after the server's stop
    ++stats_->refused_stopping;
    c_->reset(ev.stream, error_code::refused_stream); // not processed: the client may retry
    return;
  }
  ++stats_->requests;
  if constexpr (alt_svc_handler<Handler>)
    announce(ev.authority); // before the response's HEADERS

  stream_ctx* entry = new_ctx(ev.stream);
  if (!entry) { // only while handlers that outlived their streams still count to the limit
    ++stats_->refused_no_slot;
    c_->reset(ev.stream, error_code::refused_stream); // the client may retry it
    return;
  }
  entry->request_done = ev.end_stream;
  if (cfg_->request_timeout != time::duration{} && !ev.end_stream)
    start_deadline(*entry);
  if (ev.too_large) {
    ++stats_->too_large;
    if constexpr (http::refusing_handler<one>) {
      entry->head_request = ev.method == "HEAD";
      if (ev.method.empty()) { // unknown: a page would be wrong for HEAD, its size for the others
        answer(ev.stream, 431, entry);
        return;
      }
    }
    c_->release_fields();
    refuse(*entry, 431);
    return;
  }
  if (const std::uint16_t status = store_head(*entry, ev); status != 0) {
    refuse(*entry, status);
    return;
  }
  if constexpr (one_each)
    if (!make_one(*entry)) {
      refuse(*entry, 500);
      return;
    }
  if constexpr (mixed) // decision 0117 item 1: the kind chosen per request
    entry->streams = handler_of(*entry).streams(*entry->head);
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
    if (bodies_ >= cfg_->max_request_buffers) {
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
    ++bodies_;
    note_buffers();
  }
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler>
void server_connection<Stream, Timers, Handler>::note_buffers() noexcept {
  const std::uint64_t buffers =
      (in_.empty() ? 0 : 1) + (out_.empty() ? 0 : 1) + std::uint64_t{bodies_} + pieces_held_;
  stats_->buffers_peak = std::max(stats_->buffers_peak, buffers);
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler>
std::uint16_t server_connection<Stream, Timers, Handler>::store_head(stream_ctx& c,
                                                                     const event& ev) noexcept {
  static_assert(std::is_trivially_destructible_v<http::request_head>); // never destroyed
  c.head_request = ev.method == "HEAD"; // first: a refusal below has no content for one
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
  c_->release_fields(); // copied
  return 0;
}

// Answers `status` without calling the handler; the request's arena and body go back now
// (the rest of the request, if it is still arriving, is discarded).
template <io::byte_stream Stream, io::timer_service Timers, class Handler>
void server_connection<Stream, Timers, Handler>::refuse(stream_ctx& sc,
                                                        std::uint16_t status) noexcept {
  const std::uint32_t id = sc.id;
  if constexpr (http::refusing_handler<one>) {
    if (refuse_in_words(sc, status)) {
      if (stream_ctx* const still = ctx(id)) // its page is being sent
        drop_request(*still);
      return;
    }
  }
  drop_request(sc);
  answer(id, status, &sc);
}

// refuse()'s answer from a handler that writes the body of refusals (http::refusing_handler), as
// HTTP/1.1's server asks it (http's detail/server_response.hpp, error_response). False when there
// is no object for the request, or no buffer: the status alone is sent then.
template <io::byte_stream Stream, io::timer_service Timers, class Handler>
bool server_connection<Stream, Timers, Handler>::refuse_in_words(stream_ctx& sc,
                                                                 std::uint16_t status) noexcept {
  if constexpr (one_each) // a head that was too long has none yet; one that failed is not retried
    if (!sc.object && (status == 500 || !make_one(sc)))
      return false;
  vtr::lease page = resp_pool_->try_acquire();
  if (page.empty())
    return false;
  response rs(page, resp_pool_, sc.arena.memory());
  rs.status = status;
  std::string_view why = detail::why_refused(status);
  if constexpr (pulled)
    if (status == 503 && sc.body.failed && sc.body.error == io::error::canceled)
      why = "the server is stopping";
  handler_of(sc).refusal_response(sc.taken ? nullptr : sc.head, why, rs);
  if (rs.take_forwarded() || !http::detail::refuses(rs.status)) // neither is this answer's to send
    rs.status = status;
  answer(sc.id, rs.status, &sc, sc.head_request, &rs, &page);
  return true;
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler>
void server_connection<Stream, Timers, Handler>::start_deadline(stream_ctx& c) noexcept {
  c.request_until = t_->now() + cfg_->request_timeout;
  arriving_.push_back(c);
  if (next_request_until_ == time::instant{}) // else it is earlier: one timeout for all
    next_request_until_ = c.request_until;
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler>
bool server_connection<Stream, Timers, Handler>::requests_due() const noexcept {
  return next_request_until_ != time::instant{} && t_->now() >= next_request_until_;
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler>
time::instant server_connection<Stream, Timers, Handler>::next_deadline() noexcept {
  time::instant next{};
  if (!windows_.empty())
    next = windows_.front().window_until;
  if (!arriving_.empty())
    if (const time::instant until = arriving_.front().request_until;
        next == time::instant{} || until < next)
      next = until;
  return next;
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler>
void server_connection<Stream, Timers, Handler>::expire_requests() noexcept {
  const time::instant now = t_->now();
  if (now < next_request_until_)
    return;
  while (!windows_.empty() && windows_.front().window_until <= now)
    window_expired(windows_.front()); // the stream is gone: its request deadline with it
  while (!arriving_.empty()) {
    stream_ctx& c = arriving_.front();
    const bool over = c.request_done || c.answered; // ended in time, or already answered
    if (!over) {
      if (c.request_until > now)
        break;
      bool answers = true;
      if constexpr (pulled)
        answers = !pulls_body(c); // else its reader sees timed_out (408 before the head)
      if (answers && out_.tailroom() < response_room + 64)
        break; // its 408 after the flush
    }
    list_of<arriving_hook>::erase(c);
    if (over)
      continue;
    ++stats_->request_timeouts;
    if constexpr (pulled) {
      if (pulls_body(c)) {
        fail_body(c, io::error::timed_out, 408);
        continue;
      }
    }
    refuse(c, 408); // ends the stream: RST_STREAM(NO_ERROR) after the answer (response_done)
  }
  next_request_until_ = next_deadline();
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler>
void server_connection<Stream, Timers, Handler>::arm_windows(time::duration limit) noexcept {
  const time::instant now = t_->now();
  const bool connection_closed = c_->connection_send_window() <= 0;
  for (stream_ctx& c : unarmed_) {
    const stream_record* s = c_->find(c.id);
    if (s != nullptr && s->pending != 0 && s->send_window > 0 && !connection_closed)
      continue; // not held back by a window
    list_of<window_hook>::erase(c);
    if (s == nullptr || s->pending == 0)
      continue; // nothing to send (to_send brings it back)
    windows_.push_back(c);
    c.window_until = now + limit;
    if (next_request_until_ == time::instant{} || c.window_until < next_request_until_)
      next_request_until_ = c.window_until;
    if constexpr (tells_windows) {
      static_assert(noexcept(h_->window_waiting(c.id, window_wait{})),
                    "window_waiting is noexcept");
      const bool stream_open = s->send_window > 0;
      h_->window_waiting(
          c.id, window_wait{.connection = stream_open,
                            .window = stream_open ? c_->connection_send_window() : s->send_window,
                            .pending = static_cast<std::size_t>(s->pending),
                            .until = c.window_until});
    }
  }
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler>
void server_connection<Stream, Timers, Handler>::window_expired(stream_ctx& c) noexcept {
  leave_windows(c); // an orphaned stream keeps its record until its task ends
  ++stats_->window_timeouts;
  if constexpr (pulled) {
    abandon(c.id, error_code::cancel); // a running handler orphaned, else released
  } else {
    c_->reset(c.id, error_code::cancel);
    release(c.id);
  }
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler>
void server_connection<Stream, Timers, Handler>::on_data(const event& ev) noexcept {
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

template <io::byte_stream Stream, io::timer_service Timers, class Handler>
bool server_connection<Stream, Timers, Handler>::gather(stream_ctx& c,
                                                        std::span<const std::byte> data) noexcept {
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

template <io::byte_stream Stream, io::timer_service Timers, class Handler>
void server_connection<Stream, Timers, Handler>::on_trailers(const event& ev) noexcept {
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
template <io::byte_stream Stream, io::timer_service Timers, class Handler>
void server_connection<Stream, Timers, Handler>::buffered_trailers(stream_ctx* entry,
                                                                   const event& ev) noexcept {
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
  c_->release_fields();                                                     // copied
  complete(*entry);
}

// The request's END_STREAM after a body: the handler is called with the head from the
// request's arena and the body from its buffer, or from the arena when it was gathered.
template <io::byte_stream Stream, io::timer_service Timers, class Handler>
void server_connection<Stream, Timers, Handler>::complete(stream_ctx& sc) noexcept {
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
    --bodies_;
    call_handler(sc.id, body, &sc);
    keep.reset();
  }
}

// Calls the handler and answers with its response; the request's arena goes back after
// that, unless the handler took it (http::request::take_arena). An awaited handler's task
// is started instead, and answer_ended answers for it once it ends.
template <io::byte_stream Stream, io::timer_service Timers, class Handler>
void server_connection<Stream, Timers, Handler>::call_handler(std::uint32_t id,
                                                              std::span<const std::byte> body,
                                                              stream_ctx* c) noexcept {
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
      http::detail::call_handler(handler_of(*c), rq, rs, *s_);
    } catch (const std::exception& e) {
      handler_failed(*c, &e, rs, rb);
    } catch (...) {
      handler_failed(*c, nullptr, rs, rb);
    }
    respond(id, *c, rs, rb);
  }
}

// Answers with a handler's response: its HEADERS, and its body queued. The request's arena
// goes back after that (the response's fields may be in it), unless the handler took it.
// Reads nothing of the head, which a handler that took the arena may have freed.
template <io::byte_stream Stream, io::timer_service Timers, class Handler>
void server_connection<Stream, Timers, Handler>::respond(std::uint32_t id, stream_ctx& c,
                                                         response& rs, vtr::lease& rb) noexcept {
  if (!rs.valid_status()) {
    ++stats_->invalid_status;
    refuse(c, 500);
    return;
  }
  answer(id, rs.status, &c, c.head_request, &rs, &rb);
  if (stream_ctx* const still = ctx(id)) { // else the answer was its end
    still->head = nullptr;
    still->arena.release();
  }
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler>
void server_connection<Stream, Timers, Handler>::handler_failed(stream_ctx& c,
                                                                const std::exception* what,
                                                                response& rs,
                                                                vtr::lease& rb) noexcept {
  // Mirrored in libraries/net/http/include/vtr/http/detail/server_head.hpp's
  // handler_failed: change both.
  handler_failed(c, what);
  rs.discard(rb); // a bare 500, unless failure_response answers
  if constexpr (answers_failures) {
    one& h = handler_of(c);
    static_assert(noexcept(h.failure_response(failed_head(c), what, rs)),
                  "a handler's failure_response is noexcept (decision 0105)");
    h.failure_response(failed_head(c), what, rs);
  }
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler>
void server_connection<Stream, Timers, Handler>::handler_failed(
    stream_ctx& c, const std::exception* what) noexcept {
  vtr::end_on_bad_alloc(what);
  ++stats_->handler_failures;
  if constexpr (requires { handler_of(c).on_failure(failed_head(c), what); }) {
    static_assert(noexcept(handler_of(c).on_failure(failed_head(c), what)),
                  "a handler's on_failure is noexcept (decision 0096 item 19)");
    handler_of(c).on_failure(failed_head(c), what);
  }
}

} // namespace vtr::http2
