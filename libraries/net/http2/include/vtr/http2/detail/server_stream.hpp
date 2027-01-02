// The pulled kinds of server.hpp's server_connection: a streaming handler's body_reader and
// response_stream, and a pulling handler's body, with the loop's side of the bodies (storing
// DATA for the reader, parking what does not fit; server_posts.hpp takes the writer's pieces).
// Part of
// server.hpp, which includes it after server_impl.hpp; included first, it includes
// server.hpp.
//
// How the two sides meet: a handler's task only stores into its stream's pulled_state and
// waits; the loop moves the bytes and writes the frames, then wakes the task by canceling
// its wait (a cancellation's waiter is posted, never resumed inline: io/concepts.hpp), and
// the task wakes the loop the same way (wake()). So neither runs inside the other.
#pragma once

#include <vtr/http2/server.hpp> // IWYU pragma: keep

namespace vtr::http2 {

// A request body a handler pulls (http::connection::body_reader's shape): each piece is
// borrowed until the next read(); an empty piece means the body ended (then trailers()
// holds its trailer fields). The stream's receive window reopens (WINDOW_UPDATE) only for
// what read() has taken, so a reader that stops holds the sender back and holds at most
// body_buffers connection buffers. An error ends the body for good: timed_out (nothing
// arrived for read_timeout: 408 is answered if the response has not started),
// invalid_argument (over limits.max_body: 413; trailers too large: 431), connection_reset
// (the stream was reset), canceled (the server stops). What the handler says after that stands: a
// byte, a slice, a trailer, a status, or finish(). One that returns without a word has its
// response given up, whatever it wrote before, which is a part: the error's status, 503 for
// canceled, or a reset when its head has gone.
template <io::byte_stream Stream, io::timer_service Timers, class Handler>
class server_connection<Stream, Timers, Handler>::body_reader {
public:
  vtr::task<io::result<std::span<const std::byte>>> read() {
    pulled_state& q = c_->body;
    if (q.handed != 0)
      give_back(q);
    for (;;) {
      if (q.failed)
        co_return tell();
      if (q.count != 0 && q.seg[0].size() != 0) {
        q.handed = q.seg[0].size();
        co_return std::span<const std::byte>(q.seg[0].bytes());
      }
      if (c_->request_done) {
        finish();
        co_return std::span<const std::byte>{};
      }
      const time::instant until = s_->t_->now() + s_->cfg_->read_timeout;
      {
        io::linked_cancel_source woken(stop_);
        q.reader = &woken.source();
        co_await io::pause_until(*s_->t_, until, woken.token());
        q.reader = nullptr;
      }
      if (q.failed || (q.count != 0 && q.seg[0].size() != 0) || c_->request_done)
        continue;
      if (stop_.requested())
        s_->fail_body(*c_, io::error::canceled, 0);
      else if (s_->t_->now() >= until) {
        ++s_->stats_->timeouts;
        s_->fail_body(*c_, io::error::timed_out, 408);
      }
    }
  }
  [[nodiscard]] bool done() const noexcept { return finished_; }
  // Body bytes taken by read() so far (the piece it last returned included).
  [[nodiscard]] std::uint64_t received() const noexcept {
    return c_->body.received - (queued() - c_->body.handed);
  }
  [[nodiscard]] std::span<const http::field> trailers() const noexcept {
    return c_->head->trailers();
  }
  // The request's arena (as http::request::arena()), for what the handler allocates for
  // this request: it lives, with the head, until the stream ends, unless taken.
  [[nodiscard]] alloc::arena& arena() const noexcept { return c_->arena; }
  // Takes the request's arena's blocks into `into` (an empty arena over the same memory)
  // when the body ends (at once if it has), as http::connection::body_reader::take_arena.
  // A take that has not taken effect lapses when the handler returns or throws. After one
  // that has, the connection reads nothing of the head (a throw gives on_failure an empty
  // head), so `into` may be a local released before the handler's end; trailers() then
  // reads the head in `into`.
  void take_arena(alloc::arena& into) noexcept {
    if (finished_ && !c_->body.failed) {
      into.adopt(c_->arena);
      c_->taken = true;
    } else {
      take_into_ = &into;
    }
  }

private:
  friend class server_connection;
  body_reader(server_connection& s, stream_ctx& c, io::cancel_token stop) noexcept
      : s_(&s), c_(&c), stop_(stop), finished_(c.request_done && c.body.count == 0) {}
  // The last piece is taken: its window reopens.
  void give_back(pulled_state& q) noexcept {
    q.seg[0].trim_front(static_cast<std::uint32_t>(q.handed));
    s_->c_->consume_stream(c_->id, q.handed);
    q.handed = 0;
    if (q.seg[0].size() == 0 && (q.count > 1 || q.seg[0].tailroom() == 0)) {
      for (std::uint32_t i = 1; i < q.count; ++i)
        q.seg[i - 1] = std::move(q.seg[i]);
      q.seg[--q.count].reset();
      --s_->pieces_held_;
    }
    s_->wake(); // a WINDOW_UPDATE may be due, and parked DATA may fit now
  }
  // Bytes stored and not yet trimmed (the piece handed out last included).
  [[nodiscard]] std::uint64_t queued() const noexcept {
    std::uint64_t n = 0;
    for (std::uint32_t i = 0; i < c_->body.count; ++i)
      n += c_->body.seg[i].size();
    return n;
  }
  void finish() noexcept {
    finished_ = true;
    if (take_into_) {
      take_into_->adopt(c_->arena);
      c_->taken = true;
      take_into_ = nullptr;
    }
  }
  // How much of its response a handler has said. Mirrored in http3's detail/server_stream.hpp:
  // change both.
  struct words {
    std::uint64_t bytes = 0;
    std::uint32_t trailers = 0;
    std::uint16_t status = 0;
    bool operator==(const words&) const = default;
  };
  [[nodiscard]] words said() const noexcept {
    if constexpr (streamed)
      if (const response_stream* const out = c_->body.out; out != nullptr)
        return {out->written_, out->trailers_held(), out->status};
    if constexpr (!streaming)
      return {c_->run.rs->body_size(), 0, c_->run.rs->status};
    return {};
  }
  // The failure, for the handler: what it has said so far, it said without knowing.
  [[nodiscard]] std::unexpected<io::error> tell() noexcept {
    if (!std::exchange(told_, true))
      before_ = said();
    return std::unexpected(c_->body.error);
  }
  // For the handler's return: it was told that the body failed, and has said nothing since.
  [[nodiscard]] bool left_silent() const noexcept { return told_ && said() == before_; }

  server_connection* s_;
  stream_ctx* c_; // valid while the stream's task runs (the record is held until it ends)
  io::cancel_token stop_;
  // Where take_arena() asked the arena to go at the body's end; cleared once the handler
  // call ends, since `out` may not outlive it.
  alloc::arena* take_into_ = nullptr;
  words before_{};    // what the handler had said when a read first told it of the failure
  bool told_ = false; // one has
  bool finished_;
};

// The response of a streaming handler (http::connection::response_stream's shape): set
// status, content_type, fields and optionally content_length before the first write; the
// head goes out with the first piece. Writes are copied into response buffers; each full
// one is handed to the connection, and write returns once the connection has taken it (the
// one before it sent: back-pressure at one buffer in flight). Without a declared length
// the response carries no content-length; one finished before anything was flushed gets
// one. A write returning false means the response failed (the stream reset, no response
// buffer, or no progress for write_timeout): stop writing. finish() is called for the
// handler if it returns without. Trailers (add_trailer) follow the body in a HEADERS frame
// that ends the stream. add_field has no count limit, as http::response's: the fields past
// inline_fields go to the response's memory.
template <io::byte_stream Stream, io::timer_service Timers, class Handler>
class server_connection<Stream, Timers, Handler>::response_stream : public http::response_fields {
public:
  static constexpr std::uint64_t unknown_length = ~std::uint64_t{0};
  std::uint64_t content_length = unknown_length;

  using http::response_fields::use;
  // A prepared HPACK set (prepared.hpp), as http2::response::use.
  bool use(prepared_view p) noexcept {
    if (p.use != http::prepared_for::response)
      return false;
    h2_ = p;
    if (p.status != 0)
      status = p.status;
    return true;
  }
  // A trailer field, sent after the body in a HEADERS frame of its own that ends the stream
  // (RFC 9113 8.1); dropped for a response without content (HEAD, 1xx, 204, 304). Refused as
  // add_field refuses, and when the response's memory refuses. Name and value are copied into
  // the response's own arena (http::response_more, over the stream's arena memory), so they
  // need not outlive the call. No count limit: the trailer section is bounded as a head is,
  // by response_room, and one over it (or holding a field HTTP/2 cannot carry) resets the
  // stream at its end instead (INTERNAL_ERROR, counted in oversized_heads).
  bool add_trailer(std::string_view name, std::string_view value) noexcept {
    if (!valid_field(name, value) ||
        http::detail::owned_by_connection(name, http::prepared_for::response, 0))
      return false;
    http::response_more& held = more();
    auto* at = static_cast<char*>(held.scratch(name.size() + value.size(), 1));
    if (at == nullptr)
      return false;
    std::memcpy(at, name.data(), name.size());
    if (!value.empty())
      std::memcpy(at + name.size(), value.data(), value.size());
    return held.add(http::response_more::list::trailers, {},
                    {{at, name.size()}, {at + name.size(), value.size()}});
  }
  vtr::task<bool> write(std::string_view s) {
    co_return co_await write(std::span(reinterpret_cast<const std::byte*>(s.data()), s.size()));
  }
  vtr::task<bool> write(std::span<const std::byte> data) {
    if (!admit(data.size()))
      co_return false;
    if constexpr (roomy)
      co_return co_await put_text(data);
    bool full = false;
    while (!data.empty() || full) {
      if (full) { // also of another writer's bytes
        full = !co_await post(false);
        if (full || (finished_ && !data.empty()))
          co_return false;
        continue;
      }
      if (dropped() && c_->body.head_sent)
        co_return false; // the response has ended with its head
      // Counted, not stored. With a status without content it is stored: another may come before
      // the head, which settles it (take_head).
      if (c_->head_request) {
        written_ += data.size();
        data = {};
        hold();
        full = written_ >= s_->resp_pool_->buffer_size(); // waits where its GET would
        continue;
      }
      if (pending_.empty() && (pending_ = s_->resp_pool_->try_acquire()).empty())
        co_return no_buffer();
      const std::size_t n = std::min<std::size_t>(pending_.tailroom(), data.size());
      std::memcpy(pending_.append(static_cast<std::uint32_t>(n)).data(), data.data(), n);
      data = data.subspan(n);
      written_ += n;
      hold();
      full = pending_.tailroom() == 0;
    }
    co_return !failed_;
  }
  // Any of the writes with a level of its own (the others are io::more: more of this response
  // comes). io::write hands all that is written to the connection, which passes it to the layer
  // below; io::flush does what flush() does. The end is finish(): `| io::end` does not compile.
  // Mirrored in http's detail/server_response.hpp and http3's detail/server_stream.hpp: change all
  // three.
  template <class Bytes>
  vtr::task<bool> write(Bytes bytes, io::write_level level) {
    if (!co_await write(std::move(bytes)))
      co_return false;
    if (level == io::more)
      co_return true;
    if constexpr (roomy)
      if (level == io::write) { // it is in the list, behind which nobody need wait
        text_ = {};
        ask_to_send();
        co_return true;
      }
    co_return co_await pass_on(level);
  }
  // For http::room_stream: whether this response gives rooms. Who asks without having said that
  // the handler takes them would hear "no" in silence, so the question doesn't compile then.
  static consteval bool gives_rooms() noexcept {
    static_assert(
        roomy || requires { one::takes_rooms; },
        "http::room_stream asked of a response whose handler doesn't say that it takes "
        "rooms: let the other stream() take `http::plain_stream auto& out`, or say "
        "`static constexpr bool takes_rooms = true;` in the handler (vtr/http/room.hpp)");
    return roomy;
  }
  // A buffer to fill, at once or when one of the four on their way is sent (write_timeout at
  // most without one sent: the stream is then reset). Empty when the response has ended or
  // failed, or has no body and its head has gone; refused memory fails it, as a write's does.
  // Any number of tasks may ask, and get theirs in turn.
  [[nodiscard]] auto send_room() noexcept {
    static_assert(roomy, "send_room(): the handler's stream() says that it takes rooms: "
                         "`http::room_stream auto& out` (vtr/http/room.hpp)");
    return room_awaiter(*this);
  }
  // Takes the slice and puts it at the end of the body, without waiting. It goes to the client
  // now with io::write or io::flush, and by itself when a buffer's worth is there. False when the
  // response has ended or failed. The awaited writes go in one order with these.
  bool write(http::slice&& piece, io::write_level level = io::more) noexcept
    requires(roomy);
  // As write(span): the bytes are copied (HTTP/2's DATA is written into the connection's
  // output buffer in any case).
  vtr::task<bool> write(vtr::lease piece) {
    co_return co_await write(std::span<const std::byte>(piece.bytes()));
  }
  vtr::task<bool> write_borrowed(std::span<const std::byte> data) {
    co_return co_await write(data);
  }
  // Hands what is buffered (and the head, the first time) to the connection. With rooms, any
  // number of tasks may flush at the same time. True: all that the client's windows let go is on
  // the wire, what went before the flush too, so the handler may compute for long now. For before
  // finish(), whose own answer says whether the response went: a flush after it may say false
  // though all arrived.
  vtr::task<bool> flush() { return pass_on(io::flush); }
  // Ends the response (END_STREAM). A declared length not met resets the stream instead,
  // as abort().
  vtr::task<bool> finish() {
    if (finished_)
      co_return !failed_;
    finished_ = true;
    if (failed_)
      co_return false;
    // An end without a word behind a body that failed with a status of its own, which answers it
    // (run_streaming). Behind the server's stop the handler's finish() stands.
    if (c_->body.status != 0 && written_ == 0 && status == 200 && trailers_held() == 0)
      co_return give_up(c_->body.status);
    if constexpr (roomy) {
      text_ = {};
      // A read still fills a part of it: not whole. Of a closed list nothing is sent (an answer
      // of failure_response has taken its place).
      if (rooms().reads() != 0 && !rooms().closed() && !dropped()) {
        abort();
        co_return false;
      }
    }
    // Nothing has gone, so all that was written is known: also what a HEAD dropped, whose
    // length is its GET's (RFC 9110 8.6), and the buffers of a failure's answer past pending_
    // (answer_with), which are posted after it, the last with the end.
    if (!c_->body.head_sent && content_length == unknown_length)
      content_length = written_;
    if (content_length != unknown_length && written_ != content_length && !dropped()) {
      abort();
      co_return false;
    }
    for (;;) {
      const bool last = more_.size(http::response_more::part::body) == 0;
      if (!co_await post(last))
        co_return false;
      if (last)
        co_return true;
      pending_ = more_.take(http::response_more::part::body);
    }
  }
  // Gives up on the response: nothing more is sent, and the stream is reset
  // (INTERNAL_ERROR), so the client never takes a cut body for a whole one.
  void abort() noexcept {
    finished_ = true;
    c_->body.reset = true;
    give_back();
    s_->tell(*c_);
  }
  [[nodiscard]] bool started() const noexcept { return c_->body.head_sent; }
  [[nodiscard]] std::uint64_t written() const noexcept { return written_; }
  // Requested at the stream's RST_STREAM, the connection's end and the server's stop (as
  // http's response_stream::stop()): a handler waiting on a source of its own awaits it
  // with this, so it ends when its client does.
  [[nodiscard]] io::cancel_token stop() const noexcept { return stop_; }

  // For the connection's head: the prepared sets (the fields added: added()).
  [[nodiscard]] const http::prepared_view& h1_prepared() const noexcept { return prepared_; }
  [[nodiscard]] const prepared_view& h2_prepared() const noexcept { return h2_; }
  // Whether the response carries no content (HEAD, or 1xx, 204, 304): the head ends the
  // stream and writes are dropped. Before the head it follows `status`; the head settles it.
  [[nodiscard]] bool dropped() const noexcept {
    return c_->head_request || (c_->body.head_sent ? bodiless_ : without_content());
  }

private:
  friend class server_connection;
  // Its memory (the fields past inline_fields, the trailers) is the response's own over the
  // stream's arena memory, with resp_pool's buffers, as http::response's.
  response_stream(server_connection& s, stream_ctx& c, io::cancel_token stop) noexcept
      : http::response_fields(s.resp_pool_, c.arena.memory()), s_(&s), c_(&c), stop_(stop) {}

  bool fail() noexcept {
    failed_ = true;
    return false;
  }
  [[nodiscard]] std::uint32_t trailers_held() const noexcept {
    return static_cast<std::uint32_t>(more_.fields(http::response_more::list::trailers).size());
  }
  // No response buffer: out of memory, answered at once (decision 0124), never left for the
  // client's read_timeout.
  bool no_buffer() noexcept {
    ++s_->stats_->no_response_buffer;
    return give_up(503);
  }
  // Before the head the stream is answered `instead` when the handler ends (run_streaming,
  // answer_ended); after it, reset (take_posts), as abort().
  bool give_up(std::uint16_t instead) noexcept {
    if (c_->body.head_sent)
      c_->body.reset = true;
    else
      c_->body.answer = instead;
    give_back();
    s_->tell(*c_);
    return false;
  }
  // The response has failed: what it holds goes back.
  void give_back() noexcept {
    failed_ = true;
    pending_.reset();
    c_->body.held = false;
    if constexpr (roomy)
      rooms().close();
  }
  // Something was written that nobody waits for: the loop takes it in its next turn.
  void hold() noexcept {
    if (!std::exchange(c_->body.held, true))
      s_->tell(*c_);
  }

  // The rooms of a handler that takes them (detail/server_rooms.hpp).
  class room_awaiter;
  friend class room_awaiter;
  auto& rooms() const noexcept { return c_->body.rooms; }
  [[nodiscard]] bool takes_no_more() const noexcept;
  // A room now; empty when the response takes no more or its memory refused (it then failed).
  [[nodiscard]] http::room next_room() noexcept;
  vtr::task<http::room> wait_for_room();
  [[nodiscard]] bool nobody_reads() const noexcept;
  vtr::task<bool> hand_over();
  void give_up() noexcept; // resets the stream: a wait ran out
  // What is written goes now, whatever its level said.
  void ask_to_send() noexcept;
  // Puts an admitted slice at the end; false when the response takes no more.
  bool put(http::slice piece, io::write_level level) noexcept;
  vtr::task<bool> put_text(std::span<const std::byte> data);
  // The handler threw before its head (stream_failed): what it set and wrote is replaced by
  // the answer its failure_response wrote into `rs`, the body in `rb`, as if written whole
  // and not yet finished (finish() declares its length).
  // The buffers past `rb` (rs.more(), moved here) are posted after it.
  void answer_with(response& rs, vtr::lease rb) noexcept {
    h2_ = rs.h2_prepared();
    content_length = unknown_length;
    accepted_ = written_ = rb.size() + rs.more().size(http::response_more::part::body);
    static_cast<http::response_fields&>(*this) = std::move(static_cast<http::response_fields&>(rs));
    pending_ = std::move(rb);
    finished_ = failed_ = false;
  }
  // Bytes beyond a declared length are refused before any of them is sent, failing the
  // response.
  bool admit(std::size_t n) noexcept {
    if (failed_ || finished_)
      return false;
    if (content_length != unknown_length &&
        (accepted_ > content_length || n > content_length - accepted_)) {
      abort();
      return false;
    }
    accepted_ += n;
    return true;
  }
  // Waits until the loop has taken all that is written, and with io::flush until it is on the wire.
  vtr::task<bool> pass_on(io::write_level level) {
    if (failed_)
      co_return false;
    bool taken = c_->body.head_sent;
    if constexpr (roomy) {
      text_ = {};
      taken = taken && rooms().empty();
    } else {
      taken = taken && pending_.size() == 0 && !c_->body.posting;
    }
    s_->hurry(); // also for what the loop has taken and not sent
    if (!taken) {
      if (level == io::flush)
        s_->to_the_wire(); // the write that has these bytes
      if constexpr (roomy)
        taken = co_await hand_over();
      else
        taken = co_await post(false);
      if (!taken)
        co_return false;
    }
    if (level != io::flush || s_->on_the_wire())
      co_return true;
    const bool reached = co_await s_->reach_the_wire();
    co_return reached && !failed_;
  }
  // Hands `pending_` (perhaps empty; `end`: the response's last) to the loop, and waits
  // until it is taken, up to write_timeout, anew with each piece of the response that is taken. Who
  // finds another writer's piece waiting stands in line behind it. It does not hear the stop: what
  // a handler writes before it returns is sent. What ends the stream or the connection refuses it
  // (take_post, stop_handlers), and so does stop_streams, a write_timeout after the stop.
  vtr::task<bool> post(bool end) {
    pulled_state& body = c_->body;
    std::uint32_t pieces = body.pieces;
    time::instant until = s_->t_->now() + s_->cfg_->write_timeout;
    post_place place(body);
    bool posted = false;
    for (;;) {
      if (posted && !body.posting) {
        if (body.refused)
          co_return fail();
        co_return true;
      }
      if (!posted && place.may_post()) {
        if (failed_ || s_->wake_.over)
          co_return fail();
        if (!end && pending_.size() == 0 && (body.head_sent || finished_))
          co_return true; // it went with another's, or the loop took it
        body.posted = std::move(pending_);
        body.held = false;
        body.end = end;
        body.posting = posted = true;
        body.refused = false;
        s_->tell(*c_);
      }
      {
        io::cancel_source woken;
        place.waits = &woken;
        co_await io::pause_until(*s_->t_, until, woken.token());
        place.waits = nullptr;
      }
      if (pieces != body.pieces) {
        pieces = body.pieces;
        until = s_->t_->now() + s_->cfg_->write_timeout;
      }
      if ((!posted || body.posting) && s_->t_->now() >= until) {
        if (posted) {
          body.posting = false;
          body.posted.reset();
        }
        body.reset = true; // a response that cannot go on is reset, not left cut short
        s_->tell(*c_);
        co_return fail();
      }
    }
  }

  server_connection* s_;
  stream_ctx* c_; // valid while the stream's task runs
  io::cancel_token stop_;
  vtr::lease pending_; // what is written and not yet handed to the loop
  // The room that text goes into, while it gathers.
  [[no_unique_address]] std::conditional_t<roomy, http::room, no_rooms> text_{};
  prepared_view h2_{};
  std::uint64_t accepted_ = 0, written_ = 0;
  bool finished_ = false, failed_ = false;
  bool bodiless_ = false; // the head has gone, and had a status without content (take_head)
};

// --- the loop's side ------------------------------------------------------------------

template <io::byte_stream Stream, io::timer_service Timers, class Handler>
bool server_connection<Stream, Timers, Handler>::store_data(std::uint32_t id,
                                                            std::span<const std::byte> data,
                                                            bool end) noexcept {
  stream_ctx* entry = ctx(id);
  if (entry == nullptr || entry->body.failed || !entry->run.task || entry->run.ended ||
      entry->sent) {
    // Nobody reads it (answered, refused, or the handler is done): dropped, its window
    // returned.
    c_->consume_stream(id, data.size());
    if (entry != nullptr && end)
      entry->request_done = true;
    return true;
  }
  pulled_state& body = entry->body;
  if (data.size() > cfg_->limits.max_body - std::min(body.received, cfg_->limits.max_body)) {
    ++stats_->body_too_large;
    c_->consume_stream(id, data.size());
    fail_body(*entry, io::error::invalid_argument, 413);
    if (end)
      entry->request_done = true;
    return true;
  }
  bool stored = false;
  while (!data.empty()) {
    vtr::lease* tail = body.count != 0 ? &body.seg[body.count - 1] : nullptr;
    if (tail == nullptr || tail->tailroom() == 0) {
      if (body.count == body.seg.size())
        break;
      vtr::lease fresh = conn_pool_->try_acquire();
      if (fresh.empty()) {
        // Out of memory: the body fails at once (503 when no head has gone out, else the
        // stream is reset), never parked to wait for a buffer (decision 0124).
        ++stats_->refused_no_buffer;
        c_->consume_stream(id, data.size());
        fail_body(*entry, io::error::no_buffer_space, 503);
        if (end)
          entry->request_done = true;
        return true;
      }
      body.seg[body.count++] = std::move(fresh);
      ++pieces_held_;
      note_buffers();
      continue;
    }
    const std::size_t n = std::min<std::size_t>(tail->tailroom(), data.size());
    std::memcpy(tail->append(static_cast<std::uint32_t>(n)).data(), data.data(), n);
    data = data.subspan(n);
    body.received += n;
    stored = true;
  }
  if (!data.empty()) {
    ++stats_->parked;
    parked_ = {id, data, end, t_->now()};
    if (stored)
      wake_reader(*entry);
    return false;
  }
  if (end)
    entry->request_done = true;
  if (stored || end)
    wake_reader(*entry);
  return true;
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler>
bool server_connection<Stream, Timers, Handler>::retry_parked() noexcept {
  const parked_data p = parked_;
  parked_ = {};
  if (store_data(p.stream, p.data, p.end))
    return true;
  parked_.since = p.since; // still parked: its wait runs from the first try
  --stats_->parked;
  return false;
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler>
bool server_connection<Stream, Timers, Handler>::still_parked() noexcept {
  if constexpr (pulled)
    return parked_.stream != 0 && !retry_parked();
  else
    return false;
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler>
vtr::task<void> server_connection<Stream, Timers, Handler>::wait_parked(io::cancel_token stop) {
  const time::instant give_up = parked_.since + cfg_->read_timeout;
  if (stop.requested() || t_->now() >= give_up) {
    // Back-pressure past its bound: the stream is given up, the connection goes on.
    ++stats_->parked_resets;
    const std::uint32_t id = parked_.stream;
    parked_ = {};
    abandon(id, error_code::cancel);
    co_return;
  }
  io::linked_cancel_source src(stop);
  wake_.reading = &src.source(); // a reader's take (wake) ends the wait
  co_await io::pause_until(*t_, std::min(t_->now() + cfg_->accept_backoff, give_up), src.token());
  wake_.reading = nullptr;
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler>
void server_connection<Stream, Timers, Handler>::fail_body(stream_ctx& c, io::error error,
                                                           std::uint16_t status) noexcept {
  pulled_state& q = c.body;
  if (!q.failed) {
    q.failed = true;
    q.error = error;
    q.status = status;
  }
  wake_reader(c);
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler>
void server_connection<Stream, Timers, Handler>::wake_reader(stream_ctx& c) noexcept {
  if (c.body.reader != nullptr)
    c.body.reader->request_cancel();
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler>
void server_connection<Stream, Timers, Handler>::abandon(std::uint32_t id,
                                                         error_code code) noexcept {
  c_->reset(id, code);
  stream_ctx* c = ctx(id);
  if (c == nullptr)
    return;
  c->request_done = true;
  if (c->run.task) {
    c->run.orphaned = true; // released when its task ends (answer_ended)
    outlives(*c);
    mark(*c);
    if (!c->run.ended)
      c->run.stop->request_cancel();
    fail_body(*c, io::error::connection_reset, 0);
    return;
  }
  release(id);
}

// A pulled request's head says how its body is framed: none (END_STREAM on HEADERS),
// length (content-length, which the connection holds DATA to), or chunked (a length not
// declared); then its handler's task starts.
template <io::byte_stream Stream, io::timer_service Timers, class Handler>
void server_connection<Stream, Timers, Handler>::start_pulled(stream_ctx& c) noexcept {
  if (c.request_done) {
    c.head->body = http::framing::none;
  } else if (const stream_record* s = c_->find(c.id); s != nullptr && s->has_content_length) {
    c.head->body = http::framing::length;
    c.head->content_length = s->content_length;
  } else {
    c.head->body = http::framing::chunked;
  }
  stream_started(c.id);
  detail::stream_run run;
  // A mixed handler that does not pull bodies pulls a streamed request's only (on_request).
  if constexpr (streaming || (mixed && !pulling)) {
    run = run_streaming(*this, c, wake_.stop);
  } else if constexpr (mixed) { // and pulling: the kind chosen per request
    if (streams_out(c)) {
      run = run_streaming(*this, c, wake_.stop);
    } else {
      vtr::lease rb = resp_pool_->try_acquire();
      if (rb.empty()) {
        ++stats_->no_response_buffer;
        refuse(c, 503);
        return;
      }
      run = run_pulled(*this, c, std::move(rb), wake_.stop);
    }
  } else {
    vtr::lease rb = resp_pool_->try_acquire();
    if (rb.empty()) {
      ++stats_->no_response_buffer;
      refuse(c, 503);
      return;
    }
    run = run_pulled(*this, c, std::move(rb), wake_.stop);
  }
  if (!run.handle) { // the pool had no frame
    ++stats_->no_frame;
    refuse(c, 503);
    return;
  }
  c.run.task = run.handle;
  ++wake_.running;
  run.handle.resume(); // to the handler's first suspension, or its end
}

// A pulling handler's task: run_handler's, with the body to pull instead of a buffered one.
template <io::byte_stream Stream, io::timer_service Timers, class Handler>
detail::stream_run
server_connection<Stream, Timers, Handler>::run_pulled(server_connection& self, stream_ctx& c,
                                                       vtr::lease rb, io::cancel_token stop) {
  response rs(rb, self.resp_pool_, c.arena.memory());
  io::linked_cancel_source handler_stop(stop); // the server's, or a reset of its stream
  c.run.stop = &handler_stop.source();
  c.run.rs = &rs;
  c.run.rb = &rb;
  body_reader reader(self, c, handler_stop.token());
  http::body_stream source(reader);
  vtr::lease none; // nothing to detach: request::detach refuses
  http::detail::detach_state lent{
      &none, nullptr, 0, 0, 0, true, c.head->body == http::framing::none ? nullptr : &source};
  // The one place the handler is awaited, so the one catch (decision 0096 item 19).
  try {
    const http::request rq(*c.head, {}, &lent, c.arena, handler_stop.token(), &c.taken);
    co_await http::detail::call_handler(self.handler_of(c), rq, rs, *self.s_);
    if (c.body.status == 0 && reader.left_silent())
      c.body.status = 503; // answers the cut body instead of the handler (answer_ended)
  } catch (const std::exception& e) {
    self.handler_failed(c, &e, rs, rb);
  } catch (...) {
    self.handler_failed(c, nullptr, rs, rb);
  }
  co_await end_of_run{&self, &c};
}

// A streaming handler's task: the handler awaited from its one call site, then what its end
// leaves for the loop (answer_ended): a failure before its head answered by
// failure_response's answer when stream_failed made one (finished as a response), else 500;
// a body that failed before the head 408 or 413; a failure after the head a reset; else the
// response finished.
template <io::byte_stream Stream, io::timer_service Timers, class Handler>
detail::stream_run
server_connection<Stream, Timers, Handler>::run_streaming(server_connection& self, stream_ctx& c,
                                                          io::cancel_token stop) {
  io::linked_cancel_source handler_stop(stop); // the server's, or a reset of its stream
  c.run.stop = &handler_stop.source();
  body_reader reader(self, c, handler_stop.token());
  if constexpr (roomy)
    c.body.rooms.open(c.arena.memory());
  response_stream out(self, c, handler_stop.token());
  c.body.out = &out;
  // threw: and not answered by failure_response (stream_failed), which goes on as a response
  // the handler returned unfinished.
  bool threw = false;
  try {
    co_await http::detail::call_stream(self.handler_of(c), *c.head, reader, out, *self.s_);
  } catch (const std::exception& e) {
    if constexpr (answers_failures)
      threw = !self.stream_failed(c, &e, out);
    else {
      threw = true;
      self.handler_failed(c, &e);
    }
  } catch (...) {
    if constexpr (answers_failures)
      threw = !self.stream_failed(c, nullptr, out);
    else {
      threw = true;
      self.handler_failed(c, nullptr);
    }
  }
  reader.take_into_ = nullptr;
  pulled_state& q = c.body;
  if (threw) {
    if (q.head_sent)
      q.reset = true;
    else
      q.answer = 500;
  } else if (q.failed && q.status != 0 && !q.head_sent) {
    q.answer = q.status;
  } else if (!out.finished_ && reader.left_silent()) {
    (void)out.give_up(503);
  } else if (!out.finished_) {
    bool refused = false;
    try {
      (void)co_await out.finish();
    } catch (const vtr::out_of_space&) {
      refused = true;
    } catch (const std::bad_alloc&) {
      refused = true;
    }
    if (refused) { // the response's end had no frame: as no_buffer()
      ++self.stats_->no_frame;
      if (q.head_sent)
        q.reset = true;
      else
        q.answer = 503;
    }
  }
  q.out = nullptr;
  out.pending_.reset(); // of a failed response: this frame may stay until the connection has closed
  if constexpr (roomy)
    out.text_ = {};
  co_await end_of_run{&self, &c};
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler>
bool server_connection<Stream, Timers, Handler>::stream_failed(stream_ctx& c,
                                                               const std::exception* what,
                                                               response_stream& out) noexcept {
  // Mirrored in libraries/net/http/include/vtr/http/detail/server_head.hpp's stream_failed:
  // change both.
  handler_failed(c, what);
  pulled_state& q = c.body;
  if (q.head_sent || q.reset)
    return false; // reset: after the head, or abort()ed
  // What the handler wrote and did not hand on goes back first, so its buffer can take
  // the answer.
  out.give_back();
  if constexpr (roomy)
    out.text_ = {};
  vtr::lease rb = resp_pool_->try_acquire();
  if (rb.empty()) {
    ++stats_->no_response_buffer;
    return false;
  }
  response rs(rb, resp_pool_, c.arena.memory());
  rs.discard(rb);
  static_assert(noexcept(handler_of(c).failure_response(failed_head(c), what, rs)),
                "a handler's failure_response is noexcept (decision 0105)");
  handler_of(c).failure_response(failed_head(c), what, rs);
  if (rs.take_forwarded()) // not a stream's to send: the bare 500 stands
    return false;
  out.answer_with(rs, std::move(rb));
  q.status = 0; // the answer stands over a failed body's status (run_streaming)
  q.answer = 0; // and over a refused buffer's 503 (no_buffer): one answer, not two
  return true;
}

} // namespace vtr::http2
