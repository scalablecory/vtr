// The request side of a streaming connection (http::connection's read_phase and
// body_reader). Part of server.hpp, which includes it after the class; included first, it
// includes server.hpp, which then finishes this file's definitions.
#pragma once

#include <vtr/http/server.hpp> // IWYU pragma: keep

namespace vtr::http {

// One deadline for every read of a phase (the idle wait, a request head, a body, the
// lingering close): armed at the first read that needs it, so a head that arrives whole
// arms none, and one that arrives in many pieces arms one, not one per read.
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
class connection<Stream, Timers, Handler, Frames>::read_phase {
public:
  read_phase(Timers& t, time::instant at, io::cancel_token stop) noexcept
      : t_(&t), at_(at), stop_(stop) {}
  read_phase(const read_phase&) = delete;
  // Nothing is armed or registered with `stop` until the first call.
  void arm() noexcept {
    if (armed_)
      return;
    if constexpr (asks_stream)
      armed_.emplace(*t_, at_, stop_, asked_, idle_);
    else
      armed_.emplace(*t_, at_, stop_);
  }
  // This phase ends only if `stream` can rest then, and else at `idle`. Before arm().
  void asks(const Stream& stream, time::instant idle) noexcept
    requires(asks_stream)
  {
    asked_ = &stream;
    idle_ = idle;
  }
  void hear(io::cancel_token stop) noexcept { stop_ = stop; } // before arm()
  // When time ends it: `idle`, once the stream has said that it can't rest.
  [[nodiscard]] time::instant until() const noexcept {
    if constexpr (asks_stream)
      if (armed_ && armed_->later)
        return idle_;
    return at_;
  }
  // The token for a read; arm() first.
  io::cancel_token token() noexcept { return armed_->src.token(); }
  // Starts the next phase (one object serves the idle wait and then the head, which
  // keeps the coroutine frame small).
  void restart(time::instant at) noexcept {
    armed_.reset();
    at_ = at;
    if constexpr (asks_stream)
      asked_ = nullptr;
  }

private:
  struct armed {
    armed(Timers& t, time::instant at, io::cancel_token stop) noexcept
        : src(stop), dl(t, src.source(), at) {}
    io::linked_cancel_source src;
    typename Timers::deadline dl;
  };
  // The same for a stream that is asked first. A read of TLS may wait behind an answer that the
  // client takes slowly, and ending such a read would cut the answer.
  struct armed_and_asks : io::cancel_registration {
    armed_and_asks(Timers& t, time::instant at, io::cancel_token stop, const Stream* stream,
                   time::instant idle) noexcept
        : src(stop), timers(&t), asked(stream), until(idle), dl(t, over, at) {
      (void)over.token().register_callback(*this, &is_over);
    }
    ~armed_and_asks() { this->unregister(); }
    static void is_over(io::cancel_registration* self) noexcept {
      auto& it = *static_cast<armed_and_asks*>(self);
      if (it.asked == nullptr || it.asked->can_rest())
        it.src.source().request_cancel();
      else
        it.later.emplace(*it.timers, it.src.source(), it.until);
    }
    io::linked_cancel_source src;
    Timers* timers;
    const Stream* asked; // null: nobody
    time::instant until;
    io::cancel_source over; // the time is
    typename Timers::deadline dl;
    std::optional<typename Timers::deadline> later{};
  };
  struct nobody {};
  Timers* t_;
  time::instant at_;
  io::cancel_token stop_;
  [[no_unique_address]] std::conditional_t<asks_stream, const Stream*, nobody> asked_{};
  [[no_unique_address]] std::conditional_t<asks_stream, time::instant, lends_nothing> idle_{};
  std::optional<std::conditional_t<asks_stream, armed_and_asks, armed>> armed_;
};

// The request body, pulled by a streaming handler. Each piece is borrowed from the
// connection buffer until the next read(); an empty piece means the body ended (then
// trailers() holds a chunked body's trailer fields). An error ends the body for good:
// timed_out (408 is answered if the response has not started), invalid_argument
// (malformed framing, 400/413/431), no_buffer_space (the arena's memory refused the
// trailers: 503), connection_reset (the client closed its side before the body's end:
// 400; or the peer went away: no answer). After such an error a streaming handler's response is
// given up: what it writes is not sent. The server's stop is none: what was there is read as
// before, then each read is `canceled`, and the handler may still answer: what it writes after
// that, another status, or its finish() stands, with what it wrote before. One that returns with
// none of them is not answered for, since its answer is none to a body that was cut: what of it has
// gone is cut too, and before its head has gone the client gets a 503.
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
class connection<Stream, Timers, Handler, Frames>::body_reader {
public:
  vtr::task<io::result<std::span<const std::byte>>> read() {
    if constexpr (watches_peer)
      if (watch_ != nullptr && watch_->task.valid())
        co_await c_->pause_watch(*watch_);
    if (error_) {
      resume_watch_after_read();
      co_return std::unexpected(*error_);
    }
    compact();
    if (finished_) {
      resume_watch_after_read();
      co_return std::span<const std::byte>{};
    }
    if (!continued_) {
      continued_ = true;
      // 100-continue only once the handler wants the body, and only if the client is
      // still waiting for it (nothing beyond the head has arrived). Never behind the final
      // head, where its line would be a part of the answer's body: the body is waited for.
      const bool answered = out_ != nullptr && out_->head_sent_;
      if (head_->expect_continue && in_->size() == h_ && !answered && !stop_.requested()) {
        bool told = false;
        if constexpr (roomy)
          told = co_await send_continue();
        else
          told = co_await c_->send_raw("HTTP/1.1 100 Continue\r\n\r\n");
        if (!told) {
          note_peer_loss(peer_loss::failed);
          co_return fail(io::error::connection_reset, 0, "");
        }
      }
    }
    auto* base = in_->bytes().data();
    for (;;) {
      const std::size_t s = h_ + kept_;
      if (head_->body == framing::length) {
        if (remaining_ == 0) {
          finish();
          resume_watch_after_read();
          co_return std::span<const std::byte>{};
        }
        if (in_->size() > s) {
          const std::size_t n =
              static_cast<std::size_t>(std::min<std::uint64_t>(in_->size() - s, remaining_));
          remaining_ -= n;
          received_ += n;
          raw_ = s + n;
          resume_watch_after_read();
          co_return std::span<const std::byte>(base + s, n);
        }
      } else if (ended_) {
        // The last chunk and the trailer section are in (compacted behind the head): the
        // trailers go into the request's arena, as the head did.
        parse_error e;
        if (!c_->parse_trailers_into({reinterpret_cast<const char*>(base) + h_, kept_}, *head_,
                                     e)) {
          resume_watch_after_read();
          co_return fail(e.status == 503 ? io::error::no_buffer_space : io::error::invalid_argument,
                         e.status, e.reason);
        }
        finish();
        resume_watch_after_read();
        co_return std::span<const std::byte>{};
      } else if (in_->size() > s) {
        auto res =
            dec_.feed({reinterpret_cast<char*>(base) + s, in_->size() - s}, c_->cfg_->limits);
        if (res.failed) {
          resume_watch_after_read();
          co_return fail(io::error::invalid_argument, dec_.error().status, dec_.error().reason);
        }
        raw_ = s + res.consumed;
        if (res.trailer_size) {
          pend_from_ = s + res.trailer_from;
          pend_len_ = res.trailer_size;
        }
        ended_ = res.done;
        if (res.produced) {
          received_ += res.produced;
          resume_watch_after_read();
          co_return std::span<const std::byte>(base + s, res.produced);
        }
        compact();
        continue; // ended, or the input was a partial line: decide again
      }
      if (in_->tailroom() == 0) {
        resume_watch_after_read();
        co_return fail(io::error::invalid_argument, 431, "chunk line or trailers too large");
      }
      if constexpr (watches_peer) {
        if (watch_ != nullptr && watch_->lost != peer_loss::none) {
          if (watch_->lost == peer_loss::eof)
            co_return fail(io::error::connection_reset, 400, "request body incomplete");
          co_return fail(io::error::connection_reset, 0, "");
        }
      }
      const auto r = co_await c_->read_more(*in_, phase_, stop_);
      base = in_->bytes().data();
      if (r == read_result::timeout) {
        ++c_->stats_->timeouts;
        resume_watch_after_read();
        co_return fail(io::error::timed_out, 408, "request body timeout");
      }
      // The client closed its side before the body's end (RFC 9112 section 8: an
      // incomplete message): answered 400 if no response has started. A read that failed
      // (a reset) has no one to answer.
      if (r == read_result::eof) {
        note_peer_loss(peer_loss::eof);
        co_return fail(io::error::connection_reset, 400, "request body incomplete");
      }
      if (r != read_result::data) {
        if (stop_.requested()) {
          note_stop();
          resume_watch_after_read();
          co_return std::unexpected(io::error::canceled);
        }
        note_peer_loss(peer_loss::failed);
        co_return fail(io::error::connection_reset, 0, "");
      }
    }
  }
  // Reads the rest of the body and discards it, so the next request can be found. False
  // when the connection cannot go on: the body failed, or the client still waits for 100
  // Continue (so never sent it).
  vtr::task<bool> drain() {
    if (error_)
      co_return false;
    if (finished_)
      co_return true;
    if (head_->expect_continue && !continued_ && in_->size() == h_) // unasked()
      co_return false;
    continued_ = true;
    for (;;) {
      auto piece = co_await read();
      if (!piece)
        co_return false;
      if (piece->empty())
        co_return true;
    }
  }
  [[nodiscard]] bool done() const noexcept { return finished_; }
  // The client still waits for `100 Continue`, so it never sent the body.
  [[nodiscard]] bool unasked() const noexcept {
    return head_->expect_continue && !continued_ && in_->size() == h_;
  }
  // What `in` holds of the body without consuming it, for the peer watch: incomplete, all
  // of it with nothing after it, or all of it with bytes after it (a pipelined request).
  [[nodiscard]] body_buffered buffered_state() const noexcept {
    if (finished_)
      return raw_ < in_->size() ? body_buffered::more : body_buffered::complete;
    if (head_->body == framing::length) {
      const std::size_t avail = in_->size() - raw_;
      if (remaining_ > avail)
        return body_buffered::incomplete;
      return remaining_ < avail ? body_buffered::more : body_buffered::complete;
    }
    if (!ended_)
      return body_buffered::incomplete;
    return raw_ < in_->size() ? body_buffered::more : body_buffered::complete;
  }
  [[nodiscard]] std::uint64_t received() const noexcept { return received_; }
  [[nodiscard]] std::span<const field> trailers() const noexcept { return head_->trailers(); }
  // The request's arena (as http::request::arena()), for what the handler allocates for
  // this request: it lives, with the head, until the request ends, unless taken.
  [[nodiscard]] alloc::arena& arena() const noexcept { return c_->arena_; }
  // Makes `into` adopt the request's arena (as http::request::take_arena), with the head
  // and the handler's allocations in it, when the body ends: after a chunked body's
  // trailers were parsed into it, by the read() that returns the empty piece (at once when
  // the body has already ended or there is none). `into` draws from the request's memory,
  // holds no block until then, and must outlive the handler call. A body that fails, and a
  // handler that returns or throws before its end, take nothing: the arena goes back when
  // the request ends (decision 0100 item 7). What arena() allocates after the take goes
  // back when the request ends. An arena taken into a local of the handler is released
  // while an exception unwinds the handler, before the catch: an exception thrown then must
  // not point into it.
  void take_arena(alloc::arena& into) noexcept {
    if (finished_ && !error_) {
      into.adopt(c_->arena_);
      c_->arena_taken_ = true;
    } else {
      take_into_ = &into;
    }
  }

private:
  friend class connection;
  // Restarts the peer watch after handing a piece or the body's end back to the handler.
  void resume_watch_after_read() {
    if constexpr (watches_peer)
      if (watch_ != nullptr)
        c_->resume_watch(watch_);
  }
  // Records that the peer went and requests the handler's stop.
  void note_peer_loss(peer_loss loss) {
    if constexpr (watches_peer)
      if (watch_ != nullptr) {
        watch_->lost = loss;
        if (watch_->dropped != nullptr)
          watch_->dropped->request_cancel();
      }
  }
  body_reader(connection* c, vtr::lease* in, std::size_t head_size, request_head* head,
              time::instant deadline, io::cancel_token stop) noexcept
      : c_(c), in_(in), head_(head), h_(head_size), raw_(head_size), phase_(*c->t_, deadline, stop),
        stop_(stop), remaining_(head->body == framing::length ? head->content_length : 0),
        finished_(head->body == framing::none) {}

  // Beside a handler with rooms the connection alone writes to the stream: it is asked to.
  vtr::task<bool> send_continue() {
    if (out_ != nullptr)
      return out_->send_continue();
    return c_->send_raw("HTTP/1.1 100 Continue\r\n\r\n");
  }
  // For a handler with rooms, before the first read: a stop that the constructor's stop requests,
  // and the response too, which ends before this reader.
  io::linked_cancel_source* own_stop() noexcept {
    own_stop_.emplace(stop_);
    stop_ = own_stop_->token();
    phase_.hear(stop_);
    return &*own_stop_;
  }
  // The body ended whole: a take_arena() asked for takes effect now.
  void finish() noexcept {
    finished_ = true;
    if (take_into_) {
      take_into_->adopt(c_->arena_);
      c_->arena_taken_ = true;
      take_into_ = nullptr;
    }
  }
  // The body ends for good. A streaming handler's response is given up at once (abort():
  // nothing it writes afterwards goes out), so a body not received whole is never answered
  // with the handler's success: the connection answers the failure's status after the
  // handler if no response has started, else closes.
  io::result<std::span<const std::byte>> fail(io::error e, std::uint16_t status,
                                              const char* why) noexcept {
    error_ = e;
    status_ = status;
    why_ = why;
    if (out_ != nullptr)
      out_->abort();
    return std::unexpected(e);
  }
  // A read is canceled by the server's stop: notes what the handler had answered until then, the
  // first time (it may ask again after its last word).
  void note_stop() noexcept {
    if (stopped_)
      return;
    stopped_ = true;
    if (out_ != nullptr) {
      told_size_ = out_->accepted_;
      told_status_ = out_->status;
    } else if constexpr (pulling) {
      told_size_ = whole_->body_size();
      told_status_ = whole_->status;
    }
  }
  // Whether the handler, whose answer has `size` bytes of body now, heard of the stop from a read
  // and then neither wrote nor chose another status: what there is isn't a whole answer, and
  // nobody said that it is.
  [[nodiscard]] bool nothing_since_stop(std::uint64_t size, std::uint16_t status) const noexcept {
    return stopped_ && size == told_size_ && status == told_status_;
  }
  void give_up_stopped() noexcept {
    (void)fail(io::error::canceled, 503, "the server is stopping");
  }
  // The client went before the body's end: its status (400, or none) stands over a
  // handler's throw.
  [[nodiscard]] bool cut() const noexcept { return error_ == io::error::connection_reset; }
  // Drops the piece handed out last: kept trailer bytes move down behind the head, the
  // unprocessed rest behind them.
  void compact() noexcept {
    auto* base = in_->bytes().data();
    std::size_t dst = h_ + kept_;
    if (pend_len_) {
      std::memmove(base + dst, base + pend_from_, pend_len_);
      kept_ += pend_len_;
      dst += pend_len_;
      pend_len_ = 0;
    }
    const std::size_t rest = in_->size() - raw_;
    if (dst != raw_)
      std::memmove(base + dst, base + raw_, rest);
    in_->trim_back(static_cast<std::uint32_t>(in_->size() - (dst + rest)));
    raw_ = dst;
  }
  // The request is over: only the pipelined rest behind its head, body and trailers stays.
  void leave_rest() noexcept {
    compact();
    const std::size_t rest = in_->size() - raw_;
    if (rest)
      std::memmove(in_->bytes().data(), in_->bytes().data() + raw_, rest);
    in_->trim_back(static_cast<std::uint32_t>(raw_));
  }

public:
  [[nodiscard]] decltype(auto) coroutine_frame_allocator() const noexcept {
    return c_->coroutine_frame_allocator();
  }

private:
  connection* c_;
  vtr::lease* in_;
  request_head* head_;
  std::size_t h_;                            // head size: the head stays at the front
  std::size_t kept_ = 0;                     // trailer bytes kept behind the head
  std::size_t raw_;                          // first byte not yet processed
  std::size_t pend_from_ = 0, pend_len_ = 0; // trailer bytes from the last feed
  struct no_own_stop {};
  [[no_unique_address]] std::conditional_t<roomy, std::optional<io::linked_cancel_source>,
                                           no_own_stop> own_stop_{}; // outlives phase_
  read_phase phase_; // the body timeout, for every read of the body
  io::cancel_token stop_;
  // The request's peer watch, while the handler runs; empty for a streaming-only handler.
  [[no_unique_address]]
  std::conditional_t<watches_peer, peer_watch*, not_pulled> watch_{};
  std::uint64_t remaining_; // Content-Length bytes still to come
  std::uint64_t received_ = 0;
  chunked_decoder dec_;
  std::optional<io::error> error_;
  // Where take_arena() asked the arena to go at the body's end; cleared by the connection
  // once the handler call ends, since `into` may not outlive it.
  alloc::arena* take_into_ = nullptr;
  // A streaming handler's response (set by stream_request), aborted when the body fails.
  streamed_response* out_ = nullptr;
  // A pulling handler's (set by respond_awaited before the handler runs).
  struct not_whole {};
  [[no_unique_address]] std::conditional_t<pulling, const response*, not_whole> whole_{};
  std::uint64_t told_size_ = 0; // the answer's body when a read first told of the stop (note_stop)
  std::uint16_t told_status_ = 0; // and its status
  std::uint16_t status_ = 0;
  const char* why_ = "";
  bool finished_, ended_ = false, continued_ = false;
  bool stopped_ = false; // a read was canceled by the server's stop (note_stop)
};

} // namespace vtr::http
