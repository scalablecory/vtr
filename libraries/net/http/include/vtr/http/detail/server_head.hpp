// The request side of a connection (http::connection's reads, the request head, and the
// buffered and streamed requests). Part of server.hpp, which includes it after the class;
// included first, it includes server.hpp.
//
// Frames: what lives across a suspension is in the coroutine frame (GCC keeps every local
// there), so the work between suspensions is in plain functions (decode_chunks, respond,
// error_response) and each coroutine awaits send_error at one call site (`failure`).
#pragma once

#include <vtr/http/server.hpp> // IWYU pragma: keep

namespace vtr::http {

// Reads more of a body (appending, up to `in`'s capacity) until the phase's deadline.
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
auto connection<Stream, Timers, Handler, Frames>::read_more(vtr::lease& in, read_phase& ph,
                                                            io::cancel_token stop)
    -> vtr::task<read_result>
  requires(lends_room)
{
  if (in.tailroom() == 0)
    co_return read_result::failed;
  ph.arm();
  // A lease of the spare room alone: a failed read cannot take `in` (and the body borrowed from
  // it) away, and a converted stream's throw leaves `in` intact.
  room_->reserve();
  auto c = co_await s_->read(room_->lend(), ph.token());
  const std::size_t got = c.buffer.size();
  if (got != 0)
    in.commit(got);
  if (!c.status) {
    if (c.status.error() == io::error::canceled && !stop.requested())
      co_return read_result::timeout;
    co_return read_result::failed;
  }
  co_return *c.status == 0 ? read_result::eof : read_result::data;
}

// Reads more of a request, or what is discarded, while no handler has any of `in`: the lease, with
// what it already holds, goes to the stream, so a wrapper around it (`web-server`'s watched
// stream) sees bytes of a request already there and counts the request begun.
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
auto connection<Stream, Timers, Handler, Frames>::read_in(vtr::lease& in, read_phase& ph,
                                                          io::cancel_token stop)
    -> vtr::task<read_result> {
  if (in.tailroom() == 0)
    co_return read_result::failed;
  ph.arm();
  auto c = co_await s_->read(std::move(in), ph.token());
  in = std::move(c.buffer);
  if (!c.status) {
    if (c.status.error() == io::error::canceled && !stop.requested())
      co_return read_result::timeout;
    co_return read_result::failed;
  }
  co_return *c.status == 0 ? read_result::eof : read_result::data;
}

// Serves one request from `in` (which may already hold pipelined bytes). Returns whether
// the connection stays open. Its frame comes from run()'s single-instance pool.
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
vtr::task<bool>
connection<Stream, Timers, Handler, Frames>::one_request(std::allocator_arg_t, request_frames&,
                                                         vtr::lease& in, io::cancel_token stop) {
  head_parser parser;
  request_head head;
  failure error{};
  // Wait for the first byte under the idle timeout, the rest of the head under the head
  // timeout.
  read_phase head_phase = phase(t_->now() + cfg_->idle_timeout, stop);
  bool waiting = in.size() == 0; // for the first byte, under the idle timeout
  if (waiting) {
    in.clear();
  } else {
    ++stats_->pipelined;
    head_phase.restart(t_->now() + cfg_->head_timeout);
  }
  head_state hs = head_state::incomplete;
  for (;;) {
    if (!waiting && (hs = parser.locate(chars(in), cfg_->limits)) != head_state::incomplete)
      break;
    if (!waiting && in.tailroom() == 0) {
      error = {431, "request head too large"};
      break;
    }
    const auto r = co_await read_in(in, head_phase, stop);
    if (r == read_result::timeout && !waiting) {
      ++stats_->timeouts;
      error = {408, "request head timeout"};
      break;
    }
    if (r != read_result::data) {
      ending_.without_request(waiting);
      co_return false;
    }
    if (waiting)
      head_phase.restart(t_->now() + cfg_->head_timeout);
    waiting = false;
  }
  if (hs == head_state::complete) {
    error = parse_head(in, parser, head);
  } else if (hs == head_state::failed) {
    ++stats_->bad_requests;
    error = {parser.error().status, parser.error().reason};
  }
  if (error.status) {
    arena_.release();
    const std::span<const char> unread = chars(in);
    to_head_ = detail::asks_for_head({unread.data(), unread.size()});
    // The request is done with `in`: it may carry the answer (behind a held response, the
    // response pool may be empty).
    co_await send_error(error.status, error.why, &in);
    co_return false;
  }
  to_head_ = head.method == "HEAD";
  if constexpr (refusing_handler<Handler>)
    refused_ = &head;
  bool keep = false;
  if constexpr (streaming) {
    keep = co_await stream_request(in, parser.head_size(), head, stop);
  } else if constexpr (mixed) { // decision 0117 item 1: the kind chosen per request
    if (h_->streams(head))
      keep = co_await stream_request(in, parser.head_size(), head, stop);
    else if constexpr (pulling)
      keep = co_await pulled_request(in, parser.head_size(), head, stop);
    else
      keep = co_await buffered_request(in, parser.head_size(), head, stop);
  } else if constexpr (pulling)
    keep = co_await pulled_request(in, parser.head_size(), head, stop);
  else
    keep = co_await buffered_request(in, parser.head_size(), head, stop);
  arena_.release(); // the request ended: its arena goes back (unless the handler took it)
  arena_taken_ = false;
  if constexpr (refusing_handler<Handler>)
    refused_ = nullptr;
  co_return keep;
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
auto connection<Stream, Timers, Handler, Frames>::parse_head(const vtr::lease& in,
                                                             head_parser& parser,
                                                             request_head& head) noexcept
    -> failure {
  const std::size_t before = refusals();
  const std::span<char> copy = copy_into(arena_, chars(in).first(parser.head_size()));
  if (copy.empty() || parser.parse(copy, cfg_->limits, head, arena_) != head_state::complete) {
    if (refusals() != before) { // the arena's memory said no: not the client's fault
      ++stats_->arena_refusals;
      return {503, "no memory for the request"};
    }
    ++stats_->bad_requests;
    return {parser.error().status, parser.error().reason};
  }
  return {};
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
bool connection<Stream, Timers, Handler, Frames>::parse_trailers_into(std::string_view text,
                                                                      request_head& head,
                                                                      parse_error& err) noexcept {
  const std::size_t before = refusals();
  const std::span<char> copy = copy_into(arena_, {text.data(), text.size()});
  if ((copy.empty() && !text.empty()) ||
      !parse_trailers({copy.data(), copy.size()}, cfg_->limits, head, arena_, err)) {
    head.trailer_count = 0;
    if (refusals() != before) { // the arena's memory said no: counted here, not as bad
      ++stats_->arena_refusals;
      err = {503, "no memory for the request"};
    }
    return false;
  }
  return true;
}

// Reads a buffered request's body behind its head in `in` (Content-Length, or chunked
// decoded in place with the trailer section after it), answering 100 Continue first when
// the client waits for it. Under the body timeout, from the end of the head.
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
auto connection<Stream, Timers, Handler, Frames>::read_body(vtr::lease& in, std::size_t head_size,
                                                            request_head& head,
                                                            io::cancel_token stop)
    -> vtr::task<body_read> {
  const limits& lim = cfg_->limits;
  body_read b;
  b.consumed = head_size;
  read_phase body_phase = phase(t_->now() + cfg_->body_timeout, stop);
  if (head.body != framing::none && head.expect_continue && in.size() == head_size) {
    if (!co_await send_raw("HTTP/1.1 100 Continue\r\n\r\n"))
      co_return b;
  }
  // A declared length (at most limits.max_body: the parser refused more) that does not fit
  // behind the head is gathered into the request's arena.
  if (head.body == framing::length && head_size + head.content_length > in.capacity() - in.offset())
      [[unlikely]] {
    b.error = start_gather(in, head_size, head.content_length, b);
    if (b.error.status)
      co_return b;
  }
  chunk_state ck;
  ck.raw = head_size;
  while (head.body != framing::none) {
    if (head.body == framing::length) {
      if (b.gathered != nullptr
              ? gather_from(in, 0, static_cast<std::size_t>(head.content_length), b)
              : in.size() >= head_size + head.content_length)
        break;
    } else {
      const chunk_step step = decode_chunks(in, head_size, b.body_size, ck, lim);
      if (step == chunk_step::failed) {
        ++stats_->bad_requests;
        b.error = {ck.dec.error().status, ck.dec.error().reason};
        co_return b;
      }
      if (step == chunk_step::done)
        break;
      if (in.tailroom() == 0) [[unlikely]] {
        b.error = spill_chunks(in, head_size, b.body_size, ck);
        if (b.error.status)
          co_return b;
      }
    }
    const auto r = co_await read_in(in, body_phase, stop);
    if (r == read_result::timeout) {
      ++stats_->timeouts;
      b.error = {408, "request body timeout"};
      co_return b;
    }
    if (r == read_result::eof) { // closed before the body's end (RFC 9112 section 8)
      ++stats_->bad_requests;
      b.error = {400, "request body incomplete"};
      co_return b;
    }
    if (r != read_result::data)
      co_return b;
  }
  if (head.body == framing::length) {
    b.body_size = static_cast<std::size_t>(head.content_length);
    // A gathered body left only the bytes after it in `in`.
    b.consumed = b.gathered != nullptr ? 0 : head_size + b.body_size;
  } else if (head.body == framing::chunked) {
    // The trailers go into the request's arena, as the head did.
    parse_error e;
    const std::size_t in_buffer = b.body_size; // decoded bytes behind the head in `in`
    if (ck.body != nullptr) [[unlikely]] {     // spilled: the rest joins it, for one span
      if (!spill_room(ck, ck.spilled + in_buffer)) {
        ++stats_->arena_refusals;
        b.error = {503, "no memory for the request"};
        co_return b;
      }
      if (in_buffer != 0)
        std::memcpy(ck.body + ck.spilled, in.bytes().data() + head_size, in_buffer);
      b.gathered = ck.body;
      b.body_size = ck.spilled + in_buffer;
    }
    if (!parse_trailers_into(
            {reinterpret_cast<const char*>(in.bytes().data()) + head_size + in_buffer, ck.trailer},
            head, e)) {
      if (e.status != 503) // 503: counted in arena_refusals
        ++stats_->bad_requests;
      b.error = {e.status, e.reason};
      co_return b;
    }
    b.consumed = ck.raw;
  }
  b.ok = true;
  co_return b;
}

// Decodes what `in` holds of a chunked body: decoded bytes move down to follow the
// previous ones behind the head, trailer bytes behind them (trailers only follow the last
// data), and the consumed raw bytes are dropped from `in`.
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
auto connection<Stream, Timers, Handler, Frames>::decode_chunks(vtr::lease& in,
                                                                std::size_t head_size,
                                                                std::size_t& body_size,
                                                                chunk_state& ck,
                                                                const limits& lim) noexcept
    -> chunk_step {
  auto* base = reinterpret_cast<char*>(in.bytes().data());
  const auto res = ck.dec.feed({base + ck.raw, in.size() - ck.raw}, lim);
  std::memmove(base + head_size + body_size, base + ck.raw, res.produced);
  body_size += res.produced;
  if (res.trailer_size) {
    std::memmove(base + head_size + body_size + ck.trailer, base + ck.raw + res.trailer_from,
                 res.trailer_size);
    ck.trailer += res.trailer_size;
  }
  ck.raw += res.consumed;
  if (res.failed)
    return chunk_step::failed;
  const std::size_t keep_from = head_size + body_size + ck.trailer;
  const std::size_t rest = in.size() - ck.raw;
  std::memmove(base + keep_from, base + ck.raw, rest);
  in.trim_back(static_cast<std::uint32_t>(ck.raw - keep_from));
  ck.raw = keep_from;
  return res.done ? chunk_step::done : chunk_step::more;
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
auto connection<Stream, Timers, Handler, Frames>::start_gather(vtr::lease& in,
                                                               std::size_t head_size,
                                                               std::uint64_t length,
                                                               body_read& b) noexcept -> failure {
  // A run of exactly the body's size (arena.hpp: a request larger than a page's room).
  auto* at = static_cast<std::byte*>(arena_.allocate(static_cast<std::size_t>(length), 1));
  if (at == nullptr) {
    ++stats_->arena_refusals;
    return {503, "no memory for the request"};
  }
  b.gathered = at;
  b.body_size = 0;
  (void)gather_from(in, head_size, static_cast<std::size_t>(length), b);
  return {};
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
bool connection<Stream, Timers, Handler, Frames>::gather_from(vtr::lease& in, std::size_t from,
                                                              std::size_t length,
                                                              body_read& b) noexcept {
  std::byte* base = in.bytes().data();
  const std::size_t n = std::min<std::size_t>(in.size() - from, length - b.body_size);
  if (n != 0)
    std::memcpy(b.gathered + b.body_size, base + from, n);
  b.body_size += n;
  const std::size_t used = from + n, rest = in.size() - used;
  if (rest != 0)
    std::memmove(base, base + used, rest);
  in.trim_back(static_cast<std::uint32_t>(used));
  return b.body_size == length;
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
bool connection<Stream, Timers, Handler, Frames>::spill_room(chunk_state& ck,
                                                             std::size_t need) noexcept {
  if (need <= ck.room)
    return true;
  // Doubling, so a body spilled in many pieces is copied a bounded number of times; the
  // decoder holds the total to limits.max_body.
  const std::size_t room = std::max(need, 2 * ck.room);
  if (ck.body != nullptr && arena_.extend(ck.body, ck.room, room)) {
    ck.room = room;
    return true;
  }
  auto* at = static_cast<std::byte*>(arena_.allocate(room, 1));
  if (at == nullptr)
    return false;
  if (ck.spilled != 0)
    std::memcpy(at, ck.body, ck.spilled);
  ck.body = at;
  ck.room = room;
  return true;
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
auto connection<Stream, Timers, Handler, Frames>::spill_chunks(vtr::lease& in,
                                                               std::size_t head_size,
                                                               std::size_t& body_size,
                                                               chunk_state& ck) noexcept
    -> failure {
  if (body_size == 0) { // a chunk line or the trailers fill `in`: no body to move
    ++stats_->bad_requests;
    return {413, "content too large"};
  }
  if (!spill_room(ck, ck.spilled + body_size)) {
    ++stats_->arena_refusals;
    return {503, "no memory for the request"};
  }
  std::byte* base = in.bytes().data();
  std::memcpy(ck.body + ck.spilled, base + head_size, body_size);
  ck.spilled += body_size;
  // The trailer bytes kept and the undecoded rest move down behind the head.
  const std::size_t from = head_size + body_size;
  std::memmove(base + head_size, base + from, in.size() - from);
  in.trim_back(static_cast<std::uint32_t>(body_size));
  ck.raw -= body_size;
  body_size = 0;
  return {};
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
vtr::task<bool> connection<Stream, Timers, Handler, Frames>::buffered_request(
    vtr::lease& in, std::size_t head_size, request_head& head, io::cancel_token stop) {
  failure error{};
  {
    body_read body = co_await read_body(in, head_size, head, stop);
    error = body.error;
    if (body.ok) {
      ++stats_->requests;
      reply answer;
      if constexpr (awaited)
        answer = co_await respond_awaited(in, head_size, head, body, stop);
      else
        answer = respond(in, head_size, head, body, stop);
      error = answer.error;
      if (!error.status) {
        // One send call site for every piece (see `failure`).
        bool ok = true;
        while (ok && !answer.sent()) {
          const io::write_mode o = answer.last() ? last_write(answer.keep) : io::more;
          ok = co_await send(answer.next(), o);
        }
        detail::end_reply(answer.more, answer.refund);
        if (!ok)
          co_return false;
        drop_request(in, answer, body.consumed);
        co_return answer.keep;
      }
    }
  }
  if (error.status) // the request is done with `in`: it may carry the answer
    co_await send_error(error.status, error.why, &in);
  co_return false;
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
void connection<Stream, Timers, Handler, Frames>::drop_request(vtr::lease& in, const reply& r,
                                                               std::size_t consumed) noexcept {
  if (!r.keep || r.detached)
    return;
  const std::size_t rest = in.size() - consumed;
  if (rest)
    std::memmove(in.bytes().data(), in.bytes().data() + consumed, rest);
  in.trim_back(static_cast<std::uint32_t>(consumed));
}

// Calls the buffered handler and builds what goes out: the head in front of the body, or
// a forwarded body. What the connection needs from the head is read first: a detached
// buffer takes the head with it.
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
auto connection<Stream, Timers, Handler, Frames>::respond(vtr::lease& in, std::size_t head_size,
                                                          const request_head& head,
                                                          const body_read& b,
                                                          io::cancel_token stop) noexcept -> reply {
  vtr::lease out = resp_pool_->try_acquire(response::header_room);
  if (out.empty()) {
    reply r;
    r.error = {503, "no response buffer"};
    return r;
  }
  response rs(out, resp_pool_, arena_.memory());
  detail::detach_state ds{&in, conn_pool_, head_size, b.body_size, b.consumed};
  ds.gathered = b.gathered != nullptr;
  const bool is_head = to_head_, keep_alive = head.keep_alive;
  bool threw = false;
  try {
    const request rq{head, body_of(in, head_size, b), &ds, arena_, stop, &arena_taken_};
    detail::call_handler(*h_, rq, rs, *s_);
  } catch (const std::exception& e) {
    threw = handler_failed(head, &e, rs, out);
  } catch (...) {
    threw = handler_failed(head, nullptr, rs, out);
  }
  return finish_reply(in, out, rs, ds, threw, is_head, keep_alive, b, stop);
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
auto connection<Stream, Timers, Handler, Frames>::respond_awaited(vtr::lease& in,
                                                                  std::size_t head_size,
                                                                  const request_head& head,
                                                                  body_read& b,
                                                                  io::cancel_token stop)
    -> vtr::task<reply> {
  vtr::lease out = resp_pool_->try_acquire(response::header_room);
  if (out.empty()) {
    reply r;
    r.error = {503, "no response buffer"};
    co_return r;
  }
  response rs(out, resp_pool_, arena_.memory());
  detail::detach_state ds{&in, conn_pool_, head_size, b.body_size, b.consumed};
  ds.gathered = b.gathered != nullptr;
  if constexpr (pulling) {
    ds.stream = b.pulled.stream;
    ds.detached = unread(b); // the body's reader works in `in`: it cannot be given away
  }
  const bool is_head = to_head_, keep_alive = head.keep_alive;
  bool threw = false;
  // What became of an answer that was held: `cut`, the client has a part of it at most; `back`, it
  // is still held, for want of memory for its send.
  enum class earlier : std::uint8_t { gone, cut, back } held = earlier::gone;
  // The handler's stop: the server's, or the peer's drop while the handler waits. The
  // request is watched, body or not (watch_peer reads into `in`'s spare room; a failed
  // read no longer takes the buffer away, so a body the handler borrows stays valid).
  io::linked_cancel_source handler_stop(stop);
  peer_watch watch;
  watch.in = &in;
  watch.dropped = &handler_stop.source();
  watch.consumed = b.consumed;
  if constexpr (pulling) {
    if (b.pulled.reader != nullptr) {
      watch.reader = b.pulled.reader;
      b.pulled.reader->watch_ = &watch;
      b.pulled.reader->whole_ = &rs;
    }
  }
  ds.watching = &watch.reading;
  // The one place the handler is awaited, so the one catch (decision 0096 item 19). The
  // request and the response stay in this frame until the awaitable completes.
  try {
    const request rq{head,   body_of(in, head_size, b), &ds,
                     arena_, handler_stop.token(),      &arena_taken_};
    auto&& answer = detail::call_handler(*h_, rq, rs, *s_);
    bool at_once = false; // an awaiter that is ready needs no watch (a router's plain route)
    if constexpr (requires { answer.await_ready(); })
      at_once = answer.await_ready();
    if (!at_once) {
      watch.start_on_read = true;
      start_peer_watch(watch);
    }
    vtr::task<void> call; // the handler's, when it is started before it is awaited
    if (!at_once && !held_.empty()) [[unlikely]] {
      // An earlier answer is held (decision 0293, item 12). It stays held, for one send with
      // this one, only if the handler ends without waiting. One that waits, perhaps for what
      // the client does with that answer, writes nothing to the stream itself, so the held one
      // can go meanwhile. (Nor does its body's reader write: try_hold's caller holds nothing
      // for a request that waits for 100 Continue.)
      call = started(answer); // empty, without a frame for it: the held one goes first then
      if (!call.valid() || !call.done()) {
        // No exception may leave this block: `call` runs, and refers to this frame.
        try {
          auto leaving = send_held();
          held = earlier::cut; // until it has gone
          if (co_await std::move(leaving))
            held = earlier::gone;
        } catch (...) { // no frame for the send: it stays held; or the send threw
        }
        if (!held_.empty())
          held = earlier::back;
        // Cut, or still held behind a handler that may wait for what the client does with it:
        // the handler is asked to end.
        if (held != earlier::gone)
          handler_stop.source().request_cancel();
      }
    }
    if (call.valid()) [[unlikely]] {
      co_await finished{call};
    } else {
      co_await std::move(answer);
    }
  } catch (const std::exception& e) {
    threw = handler_failed(head, &e, rs, out);
  } catch (...) {
    threw = handler_failed(head, nullptr, rs, out);
  }
  watch.start_on_read = false;
  if (watch.task.valid())
    co_await pause_watch(watch);
  if (watch.lost == peer_loss::failed)
    last_ = true;
  // No answer may follow one that the client has a part of: the close. And what a handler left
  // that was stopped for want of memory, its client still there, may be half an answer: 503.
  if (held != earlier::gone)
    co_return reply::none(ds.detached, held == earlier::back);
  if constexpr (pulling) {
    if (unread(b)) {
      // What the handler left of the body is read and discarded, so the next request can be
      // found; a body that failed replaces the handler's response (a throw's 500 stands).
      body_reader& body = *b.pulled.reader;
      if (body.nothing_since_stop(rs.body_size(), rs.status)) // (a throw's 500 stands)
        body.give_up_stopped();
      const bool drained = co_await body.drain();
      if (body.error_ && (!threw || body.cut())) {
        // Answered by its status (400 for a client that closed before the body's end, over
        // a throw's 500 too); a peer gone (no status) gets nothing: an empty reply that
        // closes the connection.
        reply failed;
        if (body.status_ != 0) {
          if (body.status_ != 503) // 503: counted in arena_refusals
            ++stats_->bad_requests;
          failed.error = {body.status_, body.why_};
        }
        co_return failed;
      }
      if (!drained)
        last_ = true; // the response says Connection: close
      body.compact(); // only the pipelined rest remains behind the head and trailers
      b.consumed = body.raw_;
      ds.detached = false;
    }
  }
  co_return finish_reply(in, out, rs, ds, threw, is_head, keep_alive, b, stop);
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
vtr::task<bool> connection<Stream, Timers, Handler, Frames>::pulled_request(vtr::lease& in,
                                                                            std::size_t head_size,
                                                                            request_head& head,
                                                                            io::cancel_token stop) {
  ++stats_->requests;
  body_reader body(this, &in, head_size, &head, t_->now() + cfg_->body_timeout, stop);
  body_stream source(body);
  failure error{};
  {
    body_read b;
    b.ok = true;
    b.consumed = head_size;
    b.pulled.reader = &body;
    b.pulled.stream = head.body == framing::none ? nullptr : &source;
    reply r = co_await respond_awaited(in, head_size, head, b, stop);
    error = r.error;
    if (!error.status) {
      // One send call site for every piece (see `failure`), as buffered_request's.
      bool ok = true;
      while (ok && !r.sent()) {
        const io::write_mode o = r.last() ? last_write(r.keep) : io::more;
        ok = co_await send(r.next(), o);
      }
      detail::end_reply(r.more, r.refund);
      if (!ok)
        co_return false;
      drop_request(in, r, b.consumed);
      co_return r.keep;
    }
  }
  co_await send_error(error.status, error.why, &in);
  co_return false;
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
vtr::task<void> connection<Stream, Timers, Handler, Frames>::watch_peer(peer_watch& w) {
  struct reading_guard {
    bool& reading;
    ~reading_guard() { reading = false; }
  } guard{w.reading};
  peer_loss loss = peer_loss::none;
  for (;;) {
    if (w.quit.requested() || w.in->tailroom() == 0)
      break;
    if (w.reader == nullptr && w.in->size() > w.consumed)
      break; // a pipelined request is already buffered, not a drop
    const body_buffered before =
        w.reader != nullptr ? w.reader->buffered_state() : body_buffered::complete;
    if (w.reader != nullptr && before == body_buffered::more)
      break; // a pipelined request is already buffered, not a drop
    try {
      // A lease of the spare room alone: a failed read leaves `in`, and any body borrowed from
      // it, intact.
      auto c = co_await s_->read(room_->lend(), w.quit.token());
      const std::size_t got = c.buffer.size();
      if (got != 0)
        w.in->commit(got);
      if (!c.status) {
        if (c.status.error() != io::error::canceled)
          loss = peer_loss::failed;
        break;
      }
      if (*c.status == 0) {
        loss = peer_loss::eof;
        break;
      }
      if (got == 0)
        break; // no bytes to add: a stream that broke its contract
      if (w.reader == nullptr || before != body_buffered::incomplete)
        break; // a request without a body, or a complete one: the data is pipelined
    } catch (const vtr::failure&) { // a converted stream's failed read
      loss = peer_loss::failed;
      break;
    }
  }
  if (loss != peer_loss::none) {
    w.lost = loss;
    w.dropped->request_cancel();
  }
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
void connection<Stream, Timers, Handler, Frames>::start_peer_watch(peer_watch& w) {
  if (w.task.valid() || w.lost != peer_loss::none || w.in == nullptr || w.dropped == nullptr ||
      w.in->tailroom() == 0)
    return;
  w.quit.reset();
  room_->reserve();
  w.task = watch_peer(w);
  w.reading = true;
  w.task.handle().resume(); // runs to its read
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
void connection<Stream, Timers, Handler, Frames>::resume_watch(peer_watch* w) {
  if (w != nullptr && w->start_on_read)
    start_peer_watch(*w);
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
vtr::task<void> connection<Stream, Timers, Handler, Frames>::pause_watch(peer_watch& w) {
  if (!w.task.valid())
    co_return;
  w.quit.request_cancel();
  co_await finished{w.task};
  w.task = {};
  w.quit.reset();
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
void connection<Stream, Timers, Handler, Frames>::start_watch(vtr::lease& in, body_reader& body) {
  watch_.stop.emplace(stop_);
  peer_watch& w = watch_.peer;
  w.in = &in;
  w.dropped = &watch_.stop->source();
  w.reader = &body;
  body.watch_ = &w;
  w.lost = peer_loss::none;
  w.reading = false;
  w.start_on_read = true;
  start_peer_watch(w);
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
auto connection<Stream, Timers, Handler, Frames>::finish_reply(
    vtr::lease& in, vtr::lease& out, response& rs, const detail::detach_state& ds, bool threw,
    bool is_head, bool keep_alive, const body_read& b, io::cancel_token stop) noexcept -> reply {
  reply r;
  keep_alive = keep_alive && !last_ && !stop.requested(); // (so nothing is held after the stop)
  if (threw)
    discard_failed(rs, out); // decision 0096 item 19: 500, no body
  r.keep = keep_alive && !rs.close;
  r.detached = ds.detached;
  const std::uint64_t length = rs.body_size();
  const bool no_body = is_head || rs.empty_content();
  if (rs.forwarded_ || no_body) {
    out.clear(out.headroom()); // fields describe the body that GET would send
    rs.more().clear(response_more::part::body);
  }
  if (!rs.valid_status()) {
    // A status outside 200 to 599: say so rather than drop the connection without a word.
    // The response buffer goes back first, for the error.
    ++stats_->invalid_status;
    r.error = {500, "invalid response status"};
    return r;
  }
  if (!write_head(out, rs, body_kind::length, length, r.keep) &&
      !write_long_head(rs, body_kind::length, length, r.keep)) [[unlikely]] {
    // No memory for a head longer than the buffer's headroom (decision 0124 item 3).
    ++stats_->response_refusals;
    r.error = {503, "no response buffer"};
    return r;
  }
  if (rs.forwarded_ && !no_body && rs.forwarded_.size()) {
    // One send when the head fits in front of the forwarded body (its buffer's room
    // before the body: the request head it came with), or the body behind the head.
    vtr::lease body = std::move(rs.forwarded_.l_);
    if (body.headroom() >= out.size()) {
      std::memcpy(body.prepend(out.size()).data(), out.bytes().data(), out.size());
      r.first = std::move(body);
    } else if (out.tailroom() >= body.size()) {
      std::memcpy(out.append(body.size()).data(), body.bytes().data(), body.size());
      r.first = std::move(out);
    } else {
      r.first = std::move(out);
      r.second = std::move(body);
    }
  } else if (!(r.keep && !ds.detached && !rs.more().holds() &&
               next_request_complete({reinterpret_cast<const char*>(in.bytes().data()) + b.consumed,
                                      in.size() - b.consumed}) &&
               try_hold(out))) {
    r.first = std::move(out); // else held: it leaves with the next response
  }
  r.refund = std::move(rs.forwarded_);
  if (rs.more().holds()) [[unlikely]] {
    r.more = std::move(rs.more()); // its buffers go out around `first` (reply::next)
    if (r.first.size() == 0)
      r.first.reset(); // no piece: a write of nothing would leave the last io::more standing
  }
  return r;
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
vtr::task<bool> connection<Stream, Timers, Handler, Frames>::stream_request(vtr::lease& in,
                                                                            std::size_t head_size,
                                                                            request_head& head,
                                                                            io::cancel_token stop) {
  ++stats_->requests;
  ++stats_->streamed;
  if constexpr (mixed && !roomy) { // (with rooms the connection sends, what is held first)
    // What is held for this request goes before its handler runs, which may wait for the
    // client's next act, and which writes to the stream itself: two may not at once. (Without
    // memory for that send the connection ends, as for any other answer's.)
    if (!held_.empty()) [[unlikely]] {
      auto leaving = send_held();
      const bool went = co_await std::move(leaving);
      if (!went)
        co_return false;
    }
  }
  body_reader body(this, &in, head_size, &head, t_->now() + cfg_->body_timeout, stop);
  // `head`, and what the handler allocates from body.arena(), are in arena_ until this
  // request ends.
  streamed_response out(this, to_head_, head.version_minor == 0);
  body.out_ = &out;    // a failed body gives the response up (body_reader::fail)
  if constexpr (roomy) // also the failure of a send, which the handler sees in this stop alone
    out.quit_ = body.own_stop();
  out.keep_ = head.keep_alive && !last_;
  // The one place the handler is awaited, so the one catch (decision 0096 item 19). The
  // catch only records: the 500 or the reset comes after it.
  bool threw = false;
  try {
    if constexpr (mixed)
      start_watch(in, body);
    if constexpr (roomy) {
      if (auto serving = serve_rooms(head, body, out); serving.valid())
        co_await std::move(serving);
    } else {
      co_await detail::call_stream(*h_, head, body, out, *s_);
    }
  } catch (const std::exception& e) {
    threw = true;
    stream_threw(head, &e, out);
  } catch (...) {
    threw = true;
    stream_threw(head, nullptr, out);
  }
  if constexpr (mixed) {
    watch_.peer.start_on_read = false;
    if (watch_.peer.task.valid())
      co_await pause_watch(watch_.peer);
    if (watch_.peer.lost == peer_loss::failed) {
      last_ = true;
      out.keep_ = false;
    }
    watch_.peer.dropped = nullptr; // the handler's stop source goes with watch_.stop
    watch_.stop.reset();
    watch_.peer.quit.reset();
  }
  // A take_arena() still waiting for the body's end lapses: its target may be gone, and
  // the rest of the body is drained below with the arena still the connection's.
  body.take_into_ = nullptr;
  if constexpr (roomy)
    if (torn(out, threw))
      co_return false;
  if (threw) {
    // A status behind its head can't change. The answer's framing says that it isn't whole, or
    // start() has said that only a reset can.
    if (out.head_sent_)
      co_return false;
    // Then drained and kept by the usual rules, as below; a handler's failure_response
    // already made `out` its answer (stream_failed). A body that fails then doesn't give that up.
    if constexpr (!answers_failures)
      out.replace_with_error();
    body.out_ = nullptr;
  } else if (!out.finished_ &&
             body.nothing_since_stop(out.accepted_,
                                     out.head_sent_ ? body.told_status_ : out.status)) {
    body.give_up_stopped(); // (a status behind its head tells the client nothing)
  }
  failure error{};
  bool keep = !out.failed_;
  // A status outside 200 to 599 is found when the head is written; a handler that returned
  // without finish(), its head not yet out (and not abort()ed), is checked here instead, so
  // its 500 goes out rather than nothing (as for one a failed body gave up: the invalid
  // status outranks the body's).
  if (!out.head_sent_ && (!out.finished_ || body.error_) && !out.valid_status())
    out.invalid_status_ = true;
  if (out.invalid_status_ || out.head_failed_) {
    ++(out.invalid_status_ ? stats_->invalid_status : stats_->oversized_heads);
    error = {500, out.invalid_status_ ? "invalid response status" : "response head too large"};
  } else {
    if constexpr (roomy) {
      if (auto rest = rest_before_drain(out, body, threw); rest.valid())
        co_await std::move(rest);
      keep = !out.failed_;
    }
    if (!body.error_ && !body.done()) {
      // The handler stopped reading early: the rest of the body is read and discarded so
      // the next request can be found, unless the client still waits for 100 Continue (then
      // it never sent the body and the connection closes). A body that fails here is
      // answered as one that failed under the handler.
      keep = co_await body.drain();
    }
    if (body.error_) {
      // A failed body is answered here if the response has not started (by its own
      // status, unless the handler threw: then the 500 stands, but for a client gone before
      // the body's end), else the connection closes: its response was given up at the
      // failure (body_reader::fail), so it is never completed.
      keep = false;
      if (body.status_ && !out.started() && (!threw || body.cut())) {
        if (body.status_ != 503) // 503: counted in arena_refusals
          ++stats_->bad_requests;
        error = {body.status_, body.why_};
      }
    }
  }
  if constexpr (roomy) {
    if (!error.status) {
      if (auto rest = rest_after_drain(out, threw, keep); rest.valid())
        co_await std::move(rest);
      keep &= !out.failed_;
    }
    note_refusal(out, threw, error);
  }
  if (!error.status) {
    if (!keep)
      out.keep_ = false; // said in the head when it has not gone out yet
    if (!out.finished_)
      keep &= co_await out.response_stream::finish(); // (with rooms: an answer to a throw)
    keep &= out.keep();
    if (keep) {
      body.leave_rest();
      co_return true;
    }
    // Where only the close ends the body, the client takes one that was given up for a whole one,
    // unless a reset comes in its place; but not when it got nothing.
    if (!out.head_sent_)
      ending_.whole();
    if constexpr (mixed && roomy) { // an answer given up before its first send took nothing along
      if (!held_.empty()) {
        auto leaving = send_held(last_write(false));
        (void)co_await std::move(leaving);
      }
    }
    co_return false;
  }
  ending_.whole(); // nothing of the handler's answer has gone, and the other one has a length
  // The connection closes: `in` may carry the answer when the response pool is empty (what
  // the handler buffered has the last response buffer).
  co_await send_error(error.status, error.why, &in); // one call site (see `failure`)
  co_return false;
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
void connection<Stream, Timers, Handler, Frames>::handler_failed(
    const request_head& head, const std::exception* what) noexcept {
  ++stats_->handler_failures;
  if constexpr (requires { h_->on_failure(head, what); }) {
    static_assert(noexcept(h_->on_failure(head, what)),
                  "a handler's on_failure is noexcept (decision 0096 item 19)");
    h_->on_failure(failed_head(head), what);
  }
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
const request_head&
connection<Stream, Timers, Handler, Frames>::failed_head(const request_head& head) const noexcept {
  // A handler that took the arena took the head's bytes with it, perhaps into a local its
  // unwinding freed; what it allocated from the request's arena after the take is not the
  // head.
  static constexpr request_head taken{};
  return arena_taken_ ? taken : head;
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
bool connection<Stream, Timers, Handler, Frames>::handler_failed(const request_head& head,
                                                                 const std::exception* what,
                                                                 response& rs,
                                                                 vtr::lease& out) noexcept {
  handler_failed(head, what);
  if constexpr (requires { h_->failure_response(head, what, rs); }) {
    static_assert(noexcept(h_->failure_response(head, what, rs)),
                  "a handler's failure_response is noexcept (decision 0105)");
    discard_failed(rs, out);
    h_->failure_response(failed_head(head), what, rs);
    return false; // the response is the handler's answer to its failure
  } else {
    (void)rs;
    (void)out;
    return true;
  }
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
void connection<Stream, Timers, Handler, Frames>::discard_failed(response& rs,
                                                                 vtr::lease& out) noexcept {
  rs.reset_fields(); // the fields and body past the buffer go back too
  rs.status = 500;
  rs.forwarded_ = {};
  out.clear(out.headroom());
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
void connection<Stream, Timers, Handler, Frames>::stream_failed(const request_head& head,
                                                                const std::exception* what,
                                                                response_stream& out) noexcept {
  // Mirrored in libraries/net/http2/include/vtr/http2/detail/server_stream.hpp's
  // stream_failed: change both.
  handler_failed(head, what);
  if (out.head_sent_)
    return;
  // What the handler buffered goes back first, so its buffer can take the answer.
  out.replace_with_error(); // the bare 500, unless failure_response answers
  vtr::lease buf = resp_pool_->try_acquire(response::header_room);
  if (buf.empty())
    return;
  response rs(buf, resp_pool_, arena_.memory());
  rs.status = 500;
  static_assert(noexcept(h_->failure_response(head, what, rs)),
                "a handler's failure_response is noexcept (decision 0105)");
  h_->failure_response(failed_head(head), what, rs);
  if (rs.forwarded_) // not a stream's to send: the bare 500 stands
    return;
  out.answer_with(rs, std::move(buf));
}

} // namespace vtr::http
