// server.hpp's pulled kinds: the body_reader a pulling or streaming handler reads the
// request's body through, the response_stream a streaming handler writes, and the
// streaming task. Part of server.hpp, which includes it at its end; included first, it
// includes server.hpp.
//
// A streaming handler's task writes into its stream's server_connection directly (sans-
// I/O, synchronous) and wakes the driver to send it; it waits only for room, on a cancel
// source the driver's turns request once the stream's queue is within write_window again
// (wake_writers), never inside a turn.
#pragma once

#include <vtr/http3/server.hpp> // IWYU pragma: keep

namespace vtr::http3 {

// A request body a handler pulls (http::connection::body_reader's shape), as it arrives:
// each piece is what server_connection::read_body moved from the stream into a buffer of
// chunk_bytes in the request's arena (taken at the first read), borrowed until the next
// read(); an empty piece means the body ended. The stream's credit grows only by what has
// been read. An error ends the body for good, as server.hpp's "Bodies" says. The request's
// trailers are given once the body has ended (trailers()).
template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
class server<Socket, Timers, Handler, Frames>::body_reader {
public:
  static constexpr std::size_t chunk_bytes = 4096;

  vtr::task<io::result<std::span<const std::byte>>> read() {
    for (;;) {
      if (finished_)
        co_return std::span<const std::byte>{};
      if (failed_)
        co_return tell();
      if (chunk_ == nullptr)
        chunk_ = static_cast<std::byte*>(arena_->allocate(chunk_bytes, 1));
      if (chunk_ == nullptr) {
        fail(io::error::no_buffer_space, 503);
        continue;
      }
      const body_piece got = r_->gone ? body_piece{.size = 0, .ended = false, .failed = true}
                                      : r_->owner->h3.read_body(r_->id, {chunk_, chunk_bytes});
      if (got.failed) {
        if (!r_->gone)
          self_->wake(*r_->owner); // the stream's reset goes, and a flush that waits hears of it
        fail(io::error::connection_reset, 0);
        continue;
      }
      if (got.size != 0 || got.ended)
        self_->wake(*r_->owner); // the stream's credit may be due (MAX_STREAM_DATA)
      if (got.size != 0) {
        received_ += got.size;
        if (received_ > self_->cfg_->protocol.max_body) {
          ++self_->stats_->oversized_bodies;
          fail(io::error::invalid_argument, 413);
          continue;
        }
        co_return std::span<const std::byte>(chunk_, got.size);
      }
      if (got.ended) {
        finish();
        continue;
      }
      // Nothing yet: the turn that brings input wakes the wait (wake_reader).
      const time::instant until = self_->timers_->now() + self_->cfg_->read_timeout;
      {
        io::linked_cancel_source woken(stop_);
        r_->pull.reading = &woken.source();
        co_await io::pause_until(*self_->timers_, until, woken.token());
        r_->pull.reading = nullptr;
      }
      if (r_->gone || stop_.requested()) {
        fail(r_->gone ? io::error::connection_reset : io::error::canceled, 0);
      } else if (self_->timers_->now() >= until) {
        ++self_->stats_->read_timeouts;
        fail(io::error::timed_out, 408);
      }
    }
  }
  [[nodiscard]] bool done() const noexcept { return finished_; }
  // Body bytes taken by read() so far (the piece it last returned included).
  [[nodiscard]] std::uint64_t received() const noexcept { return received_; }
  // The request's trailer fields, in its arena: empty until the body has ended (done()),
  // and when it had none.
  [[nodiscard]] std::span<const http::field> trailers() const noexcept {
    const http::request_head* head = finished_ ? r_->owner->h3.request_head(r_->id) : nullptr;
    return head != nullptr ? head->trailers() : std::span<const http::field>{};
  }
  // The request's arena (as http::request::arena()): it lives, with the head, until the
  // request ends, unless taken.
  [[nodiscard]] alloc::arena& arena() const noexcept { return *arena_; }
  // Takes the request's arena's blocks into `into` (an empty arena over the same memory)
  // once the body has ended (at once if it has), as http::connection::body_reader's. After
  // a take the server reads nothing of the head (on_failure gets an empty one).
  void take_arena(alloc::arena& into) noexcept {
    if (finished_) {
      into.adopt(*arena_);
      r_->taken = true;
    } else {
      take_into_ = &into;
    }
  }

private:
  friend class server;
  // `stop` is the handler's (its stream's reset, the connection's end, the server's stop). The
  // response is the handler's, of its kind, and outlives the reader's use.
  body_reader(server& self, run& r, alloc::arena& arena, io::cancel_token stop,
              const response_stream* out, const response* rs) noexcept
      : self_(&self), r_(&r), arena_(&arena), stop_(stop), out_(out), rs_(rs) {}
  // How much of its response a handler has said. Mirrored in http2's detail/server_stream.hpp:
  // change both.
  struct words {
    std::uint64_t bytes = 0;
    std::uint32_t trailers = 0;
    std::uint16_t status = 0;
    bool operator==(const words&) const = default;
  };
  [[nodiscard]] words said() const noexcept {
    if constexpr (streamed)
      if (out_ != nullptr)
        return {out_->written_, out_->trailer_count_, out_->status};
    return {rs_->body_size(), 0, rs_->status};
  }
  // The failure, for the handler: what it has said so far, it said without knowing.
  [[nodiscard]] std::unexpected<io::error> tell() noexcept {
    if (!std::exchange(told_, true))
      before_ = said();
    return std::unexpected(error_);
  }
  // For the handler's return: it was told that the body failed, and has said nothing since.
  [[nodiscard]] bool left_silent() const noexcept { return told_ && said() == before_; }
  // The body fails with `error`, answered `status` (0: not answered) unless a response has
  // begun.
  void fail(io::error error, std::uint16_t status) noexcept {
    failed_ = true;
    error_ = error;
    if (r_->pull.failed_status == 0) // else a refused head's, which is answered with that
      r_->pull.failed_status = status;
    r_->pull.stopped = error == io::error::canceled;
  }
  void finish() noexcept {
    finished_ = true;
    if (take_into_ != nullptr) {
      take_into_->adopt(*arena_);
      r_->taken = true;
      take_into_ = nullptr;
    }
  }

  server* self_;
  run* r_; // valid while the task runs
  alloc::arena* arena_;
  io::cancel_token stop_;
  alloc::arena* take_into_ = nullptr; // where take_arena asked the blocks to go at the end
  std::byte* chunk_ = nullptr;        // the pieces' buffer, in the request's arena
  std::uint64_t received_ = 0;
  const response_stream* out_; // the response of a streaming handler
  const response* rs_;         // of a pulling one
  words before_{};             // what it had said when a read first told it of the failure
  io::error error_{};
  bool told_ = false; // one has
  bool finished_ = false;
  bool failed_ = false;
};

// The response of a streaming handler (http::connection::response_stream's shape): set status,
// content_type, fields and optionally content_length before the first write; the head goes with the
// first write or flush. Each write is copied into a DATA frame of its own and waits while the
// stream's queue is past write_window (at most write_timeout: then the stream is reset and the
// write fails). Without a declared length the response carries no content-length; one finished
// before anything was written declares 0. A write returning false means the response failed (the
// stream reset, the heap refused, the connection ended, or the head can't go): stop writing. A head
// can't go with a status outside 200 to 599 (invalid_status) or more fields than send_head has
// places for (a bare 500), nor when the heap refuses or the client takes none of its size (503);
// the client has that answer once the handler has returned, whose request stays until then.
// finish() is called for the handler if it returns without. Trailers (add_trailer) go after the
// body, ending the stream.
template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
class server<Socket, Timers, Handler, Frames>::response_stream : public http::response_fields {
public:
  static constexpr std::uint64_t unknown_length = server_connection::unknown_length;
  std::uint64_t content_length = unknown_length;

  // Trailers held in the object itself: a fast-path size, not a limit (past it, all are in
  // the response's response_more).
  static constexpr unsigned inline_trailers = 4;

  // A trailer field, sent after the body in a HEADERS frame of its own that ends the
  // stream (RFC 9114 4.1), and dropped if the response has no content (HEAD, 1xx, 204,
  // 304); refused as add_field refuses (and when the memory past inline_trailers refuses).
  // Name and value are borrowed until finish() returns: a handler that does not call
  // finish() must pass storage that outlives it (literals). No count limit: the section
  // is bounded as a head is, by the heap.
  bool add_trailer(std::string_view name, std::string_view value) noexcept {
    if (!valid_field(name, value) ||
        http::detail::owned_by_connection(name, http::prepared_for::response, 0))
      return false;
    if (trailer_count_ < inline_trailers) [[likely]] {
      trailers_[trailer_count_++] = {name, value};
      return true;
    }
    if (!more_.add(http::response_more::list::trailers, {trailers_, trailer_count_}, {name, value}))
      return false;
    ++trailer_count_;
    return true;
  }
  // The trailers added, in order.
  [[nodiscard]] std::span<const http::field> trailers() const noexcept {
    if (trailer_count_ <= inline_trailers) [[likely]]
      return {trailers_, trailer_count_};
    return more_.fields(http::response_more::list::trailers);
  }
  // Rooms (vtr/http/room.hpp) are HTTP/2's for now: a handler of several versions has a stream()
  // for each.
  template <bool Given = false>
  http::room send_room() {
    static_assert(Given, "send_room(): HTTP/3 gives no rooms yet: call it in a stream() that "
                         "takes `http::room_stream auto& out`, and write text in another");
    return {};
  }
  vtr::task<bool> write(std::string_view s) {
    co_return co_await write(std::span(reinterpret_cast<const std::byte*>(s.data()), s.size()));
  }
  vtr::task<bool> write(std::span<const std::byte> data) {
    if (failed_ || finished_ || !head())
      co_return false;
    if (data.empty())
      co_return true;
    session& s = *r_->owner;
    if (s.h3.response_ended(r_->id)) { // HEAD, or a status without content: dropped
      written_ += data.size();
      co_return true;
    }
    if (!s.h3.respond_data(r_->id, data, false, more_follows))
      co_return fail();
    written_ += data.size();
    self_->wake(s);
    while (s.h3.pending_output(r_->id) > self_->cfg_->write_window) {
      const time::instant until = self_->timers_->now() + self_->cfg_->write_timeout;
      {
        io::linked_cancel_source woken(stop_);
        r_->waiting = &woken.source();
        co_await io::pause_until(*self_->timers_, until, woken.token());
        r_->waiting = nullptr;
      }
      if (lost() || stop_.requested())
        co_return fail();
      if (s.h3.pending_output(r_->id) > self_->cfg_->write_window &&
          self_->timers_->now() >= until) {
        ++self_->stats_->write_timeouts;
        abort();
        co_return false;
      }
    }
    co_return true;
  }
  // Any of the writes with a level of its own (the others are io::more: more of this response
  // comes). What is written goes to QUIC at once with every level. io::more may wait there, for
  // what makes its datagram full, for as long as the rounds of the ready tasks bring more of it
  // (server.hpp, "Rounds"); io::write has all that waits go in the connection's next turn, and
  // io::flush does what flush() does. The end is finish(): `| io::end` does not compile. Mirrored
  // in http's detail/server_response.hpp and http2's detail/server_stream.hpp: change all three.
  template <class Bytes>
  vtr::task<bool> write(Bytes bytes, io::write_level level) {
    const bool written = co_await write(std::move(bytes));
    if (!written || level == io::more)
      co_return written;
    if (level == io::flush)
      co_return co_await flush();
    send_now();
    co_return true;
  }
  // As write(span): the bytes are copied.
  vtr::task<bool> write(vtr::lease piece) {
    co_return co_await write(std::span<const std::byte>(piece.bytes()));
  }
  vtr::task<bool> write_borrowed(std::span<const std::byte> data) {
    co_return co_await write(data);
  }
  // Waits until all that is written, the head with what it needs of QPACK's table, and behind
  // finish() the end, has been in a packet that the socket took: true, so the handler may compute
  // for long now. A packet that is lost after that was sent, and QUIC sends its bytes again. While
  // the client's window or the congestion window holds them back, it waits: write_timeout for each
  // octet that goes at the most, then the stream is reset (false). False at once when the client
  // resets the stream, the rest of its request is malformed or the connection ends; the server's
  // stop does not end it. When the socket refused a packet of the connection, it waits until the
  // client has acknowledged all. One task at a time writes or flushes a response.
  vtr::task<bool> flush() {
    if (failed_ || !head())
      co_return false;
    session& s = *r_->owner;
    std::uint64_t left = owed(*r_);
    if (left != 0)
      send_now();
    time::instant until = self_->timers_->now() + self_->cfg_->write_timeout;
    while (!lost() && (s.in_turn || left != 0)) {
      {
        io::cancel_source turned;
        r_->waiting = &turned;
        r_->flushing = true;
        r_->flushed = false;
        if (!r_->linked())
          s.flushes.waiting.push_back(*r_);
        // What is still owed goes in a STREAM frame, or is acknowledged: no other turn wakes it.
        s.flushes.ends_turn |= left == 0;
        s.flushes.missed |= r_->missed;
        co_await io::pause_until(*self_->timers_, until, turned.token());
        r_->flushing = false;
        r_->waiting = nullptr;
        intrusive_list<run, auto_unlink_hook>::erase(*r_);
      }
      if (r_->flushed || lost())
        break;
      const std::uint64_t before = std::exchange(left, owed(*r_));
      const time::instant now = self_->timers_->now();
      if (left < before) {
        until = now + self_->cfg_->write_timeout;
      } else if (now >= until && (s.in_turn || left != 0)) {
        ++self_->stats_->write_timeouts;
        abort();
        co_return false;
      }
    }
    co_return !lost() || fail();
  }
  // Ends the response. A declared length not met resets the stream instead, as abort().
  vtr::task<bool> finish() { co_return end(); }
  // Gives up on the response: nothing more is sent, and the stream is reset
  // (H3_INTERNAL_ERROR), so the client never takes a cut body for a whole one.
  void abort() noexcept {
    finished_ = true;
    failed_ = true;
    r_->owner->h3.reset(r_->id, error_code::internal_error);
    self_->wake(*r_->owner);
  }
  [[nodiscard]] bool started() const noexcept { return head_sent_; }
  [[nodiscard]] std::uint64_t written() const noexcept { return written_; }
  // Requested at the stream's reset, the connection's end and the server's stop: a handler
  // waiting on a source of its own awaits it with this, so it ends when its client does.
  [[nodiscard]] io::cancel_token stop() const noexcept { return stop_; }
  // For the server's head: the prepared set.
  [[nodiscard]] const http::prepared_view& h1_prepared() const noexcept { return prepared_; }

private:
  friend class server;
  response_stream(server& s, run& r, io::cancel_token stop) noexcept
      : http::response_fields(s.responses_, s.memory_), self_(&s), r_(&r), stop_(stop) {}

  bool fail() noexcept {
    failed_ = true;
    return false;
  }
  // What the server writes to QUIC with while the response goes on.
  static constexpr io::write_level more_follows = takes_rounds ? io::more : io::flush;
  // What waits in QUIC for more, of this response and of the others, goes with the next turn.
  void send_now() noexcept {
    if constexpr (takes_rounds) {
      r_->owner->h3.send_now(r_->id);
      self_->wake(*r_->owner);
    }
  }
  // What was written and has not gone never will: the client's reset, an error in the rest of its
  // request, or the connection's end.
  [[nodiscard]] bool lost() const noexcept {
    return r_->gone || r_->owner->h3.response_lost(r_->id);
  }
  [[nodiscard]] bool said_nothing() const noexcept {
    return written_ == 0 && status == 200 && trailer_count_ == 0;
  }
  // The head can't go: the response's writes are refused, and run_streamed answers `instead`
  // when the handler has returned. Until then the handler has its request.
  bool refuse_head(std::uint16_t instead) noexcept {
    finished_ = false;
    r_->pull.failed_status = instead;
    return fail();
  }
  // A status outside 200 to 599 (invalid_status), which http's and http2's servers answer with
  // a 500 too.
  bool refuse_status() noexcept {
    ++self_->stats_->invalid_status;
    return refuse_head(500);
  }
  // The end of a response that says nothing of a body that was cut: the failure's status, 503 for
  // the server's end, or a reset when the head has gone.
  bool answer_for() noexcept {
    if (head_sent_) {
      abort();
      return false;
    }
    finished_ = true;
    failed_ = true;
    const std::uint16_t refused = r_->pull.failed_status;
    self_->refuse_run(*r_, refused != 0 ? refused : std::uint16_t{503});
    return false;
  }
  // The head, the first time (false once the response failed).
  bool head() noexcept {
    if (head_sent_)
      return true;
    if (failed_ || r_->gone)
      return fail();
    if (!valid_status())
      return refuse_status();
    return send_head(false);
  }
  bool send_head(bool whole) noexcept {
    const std::uint16_t refused =
        self_->send_head(*r_->owner, r_->id, *this, prepared_, content_length, whole, more_follows);
    head_sent_ = refused == 0;
    return head_sent_ || refuse_head(refused);
  }
  // finish(): the end, or the head with it when nothing went. A declared length stands, met or
  // not: it is right for a response without content, which its head ends (a HEAD's is its GET's,
  // RFC 9110 8.6), and any other was cut short. `silent`: the handler left without a word behind a
  // body that could not be read to its end, so what it wrote before is a part. One that called
  // finish() is answered for only if it has said nothing at all and the failure has a status.
  bool end(bool silent = false) noexcept {
    if (finished_)
      return !failed_;
    if (failed_ || r_->gone)
      return fail();
    session& s = *r_->owner;
    if (head_sent_ && s.h3.response_ended(r_->id)) { // the head ended it (no content)
      finished_ = true;
      return true;
    }
    if (!head_sent_ && !valid_status())
      return refuse_status();
    if (silent || (r_->pull.failed_status != 0 && said_nothing()))
      return answer_for();
    const bool unmet = content_length != unknown_length && written_ != content_length;
    finished_ = true;
    const bool trailing = trailer_count_ != 0;
    if (!head_sent_) {
      if (content_length == unknown_length)
        content_length = 0;
      const bool whole = !trailing && !unmet;
      if (!send_head(whole))
        return false;
      if (whole || s.h3.response_ended(r_->id)) // no content: trailers dropped
        return true;
    }
    if (unmet) {
      abort();
      return false;
    }
    const bool ended =
        trailing ? s.h3.respond_trailers(r_->id, trailers()) : s.h3.respond_data(r_->id, {}, true);
    if (!ended)
      return fail();
    self_->wake(s);
    return true;
  }

  server* self_;
  run* r_; // valid while the task runs
  io::cancel_token stop_;
  std::uint64_t written_ = 0;
  // The first trailers add_trailer took; past inline_trailers all are in more_.
  http::field trailers_[inline_trailers]{};
  std::uint32_t trailer_count_ = 0;
  bool head_sent_ = false;
  bool finished_ = false;
  bool failed_ = false;
};

// QUIC took some of the stream `id`'s queue, or it will take none any more: wakes its write, if the
// queue is within the window again, or its flush, if that waits for what will not go.
template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
void server<Socket, Timers, Handler, Frames>::wake_writer(session& s, quic::stream_id id) noexcept {
  if constexpr (streamed)
    if (run* const r = s.runs.find(id); r != nullptr && r->waiting != nullptr)
      if (r->flushing ? s.h3.response_lost(id) : s.h3.pending_output(id) <= cfg_->write_window)
        r->waiting->request_cancel();
}

// The pulled body on `id` has input: its waiting read, if any, tries again.
template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
void server<Socket, Timers, Handler, Frames>::wake_reader(session& s, quic::stream_id id) noexcept {
  if constexpr (pulled)
    if (run* const r = s.runs.find(id); r != nullptr && r->pull.reading != nullptr)
      r->pull.reading->request_cancel();
}

// What the client needs to read all that `r`'s response has said and that no packet has had yet:
// its octets, the QPACK inserts that its head refers to, and one for its end; after a refused
// packet, which may have had some of it, what the client has not acknowledged, until there is none.
template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
std::uint64_t server<Socket, Timers, Handler, Frames>::owed(run& r) noexcept {
  const session& s = *r.owner;
  if (s.quic == nullptr)
    return 0;
  const std::uint64_t queued = s.h3.pending_output(r.id) + s.h3.inserts_owed(r.id, r.missed);
  if (!r.missed)
    return queued + s.quic->unsent(r.id);
  const bool end = s.h3.response_ended(r.id) && !s.quic->send_acknowledged(r.id);
  const std::uint64_t left = queued + s.quic->unacknowledged(r.id) + (end ? 1 : 0);
  r.missed = left != 0;
  return left;
}

// After a turn's packets: each flush of the connection looks again, unless none of what they wait
// for can have happened: a client that sends packets without end and takes nothing makes nobody
// look. None is resumed here, so what is true now is noted: when it runs, the next turn may have
// begun.
template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
void server<Socket, Timers, Handler, Frames>::packets_sent(quic::connection& c) noexcept {
  auto* const s = static_cast<session*>(c.user());
  if (s == nullptr)
    return;
  s->in_turn = false;
  auto& flushes = s->flushes;
  const std::uint64_t frames = c.statistics().stream_frames;
  if (!flushes.ends_turn && !flushes.missed && frames == flushes.frames)
    return;
  flushes.frames = frames;
  flushes.ends_turn = flushes.missed = false;
  for (run& r : flushes.waiting) {
    r.flushed = owed(r) == 0;
    r.waiting->request_cancel();
  }
}

// The socket refused one of them, and nobody knows whose bytes it had.
template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
void server<Socket, Timers, Handler, Frames>::packets_missed(quic::connection& c) noexcept {
  if (auto* const s = static_cast<session*>(c.user()); s != nullptr) {
    s->flushes.missed = true;
    s->runs.for_each([](run& r) { r.missed = true; });
  }
}

template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
detail::request_run<Frames> server<Socket, Timers, Handler, Frames>::run_streamed(
    server& self, run& r, const http::request_head& head, std::span<const std::byte> body,
    alloc::arena& arena, io::cancel_token stop) {
  io::linked_cancel_source handler_stop(stop);
  r.stop = &handler_stop.source();
  (void)body; // pulled (body_reader)
  response_stream out(self, r, handler_stop.token());
  body_reader reader(self, r, arena, handler_stop.token(), &out, nullptr);
  // The one place the handler is awaited, so the one catch (decision 0096 item 19).
  bool ended = false;
  try {
    co_await http::detail::call_stream(self.handler_of(object_of(r)), head, reader, out, *r.owner);
    ended = true;
  } catch (const std::exception& e) {
    self.stream_failed(r, r.taken ? http::request_head{} : head, &e, out);
  } catch (...) {
    self.stream_failed(r, r.taken ? http::request_head{} : head, nullptr, out);
  }
  if (ended && !out.finished_ && r.pull.failed_status == 0)
    (void)out.end(reader.left_silent()); // a handler that returned without finish()
  // A pulled body's failure, or a head that could not go.
  if (const std::uint16_t refused = r.pull.failed_status; ended && !out.finished_ && refused != 0) {
    if (!out.started() && !r.gone) {
      out.finished_ = true;
      out.failed_ = true;
      self.refuse_run(r, refused);
    } else {
      out.abort();
    }
  }
  r.stop = nullptr;
  co_await end_of_run{&self, &r};
}

// A streaming handler threw: before its head, its failure_response (or a bare 500) is sent
// as a buffered response in a response buffer taken now (none: the stream is reset); after
// it, the stream is reset.
template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
void server<Socket, Timers, Handler, Frames>::stream_failed(run& r, const http::request_head& head,
                                                            const std::exception* what,
                                                            response_stream& out) noexcept {
  out.finished_ = true;
  out.failed_ = true;
  if (out.head_sent_ || r.gone) {
    handler_failed(object_of(r), head, what);
    r.owner->h3.reset(r.id, error_code::internal_error);
    wake(*r.owner);
    return;
  }
  vtr::lease rb = responses_->try_acquire();
  if (rb.empty()) {
    handler_failed(object_of(r), head, what);
    ++stats_->no_response_buffer;
    r.owner->h3.reset(r.id, error_code::internal_error);
    wake(*r.owner);
    return;
  }
  response rs(rb, responses_, memory_);
  handler_failed(object_of(r), head, what, rs, rb);
  answer(*r.owner, r.id, rs, rb);
}

} // namespace vtr::http3
