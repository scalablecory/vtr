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

// A request body a handler pulls (http::connection::body_reader's shape): the whole body,
// which server_connection gathered before offering the request, as one piece; then an
// empty piece (the end). No trailers are given (HTTP/3's are dropped).
template <io::datagram_socket Socket, io::timer_service Timers, class Handler>
class server<Socket, Timers, Handler>::body_reader {
public:
  vtr::task<io::result<std::span<const std::byte>>> read() {
    if (handed_ || body_.empty()) {
      finish();
      co_return std::span<const std::byte>{};
    }
    handed_ = true;
    co_return body_;
  }
  [[nodiscard]] bool done() const noexcept { return finished_; }
  // Body bytes taken by read() so far.
  [[nodiscard]] std::uint64_t received() const noexcept { return handed_ ? body_.size() : 0; }
  [[nodiscard]] std::span<const http::field> trailers() const noexcept { return {}; }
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
  body_reader(run& r, std::span<const std::byte> body, alloc::arena& arena) noexcept
      : r_(&r), body_(body), arena_(&arena), finished_(body.empty()) {}
  void finish() noexcept {
    finished_ = true;
    if (take_into_ != nullptr) {
      take_into_->adopt(*arena_);
      r_->taken = true;
      take_into_ = nullptr;
    }
  }

  run* r_;
  std::span<const std::byte> body_; // in the request's arena
  alloc::arena* arena_;
  alloc::arena* take_into_ = nullptr; // where take_arena asked the blocks to go at the end
  bool handed_ = false;
  bool finished_;
};

// The response of a streaming handler (http::connection::response_stream's shape): set
// status, content_type, fields and optionally content_length before the first write; the
// head goes with the first write or flush. Each write is copied into a DATA frame of its
// own and waits while the stream's queue is past write_window (at most write_timeout:
// then the stream is reset and the write fails). Without a declared length the response
// carries no content-length; one finished before anything was written declares 0. A
// write returning false means the response failed (the stream reset, the heap refused, the
// connection ended): stop writing. finish() is called for the handler if it returns
// without. Not offered: trailers (add_trailer refuses each).
template <io::datagram_socket Socket, io::timer_service Timers, class Handler>
class server<Socket, Timers, Handler>::response_stream : public http::response_fields {
public:
  static constexpr std::uint64_t unknown_length = server_connection::unknown_length;
  std::uint64_t content_length = unknown_length;

  // HTTP/3 trailers are not sent: refused, so a handler written for every version sees it.
  bool add_trailer(std::string_view name, std::string_view value) noexcept {
    (void)name;
    (void)value;
    return false;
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
    if (s.h3.response_ended(r_->stream)) { // HEAD, or a status without content: dropped
      written_ += data.size();
      co_return true;
    }
    if (!s.h3.respond_data(r_->stream, data, false))
      co_return fail();
    written_ += data.size();
    self_->wake();
    while (s.h3.pending_output(r_->stream) > self_->cfg_->write_window) {
      const time::instant until = self_->timers_->now() + self_->cfg_->write_timeout;
      {
        io::linked_cancel_source woken(stop_);
        r_->waiting = &woken.source();
        co_await io::pause_until(*self_->timers_, until, woken.token());
        r_->waiting = nullptr;
      }
      if (r_->gone || stop_.requested())
        co_return fail();
      if (s.h3.pending_output(r_->stream) > self_->cfg_->write_window &&
          self_->timers_->now() >= until) {
        ++self_->stats_->write_timeouts;
        abort();
        co_return false;
      }
    }
    co_return true;
  }
  // As write(span): the bytes are copied.
  vtr::task<bool> write(vtr::lease piece) {
    co_return co_await write(std::span<const std::byte>(piece.bytes()));
  }
  vtr::task<bool> write_borrowed(std::span<const std::byte> data) {
    co_return co_await write(data);
  }
  // Sends the head, if it has not gone; what was written is with QUIC already.
  vtr::task<bool> flush() { co_return !failed_ && head(); }
  // Ends the response. A declared length not met resets the stream instead, as abort().
  vtr::task<bool> finish() { co_return end(); }
  // Gives up on the response: nothing more is sent, and the stream is reset
  // (H3_INTERNAL_ERROR), so the client never takes a cut body for a whole one.
  void abort() noexcept {
    finished_ = true;
    failed_ = true;
    r_->owner->h3.reset(r_->stream, error_code::internal_error);
    self_->wake();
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
      : self_(&s), r_(&r), stop_(stop) {}

  bool fail() noexcept {
    failed_ = true;
    return false;
  }
  // The head, the first time (false once the response failed).
  bool head() noexcept {
    if (head_sent_)
      return true;
    if (failed_ || r_->gone || !valid_status())
      return fail();
    head_sent_ = true;
    if (!self_->send_head(*r_->owner, r_->stream, *this, prepared_, content_length, false))
      return fail();
    return true;
  }
  // finish(): the end, or the head with it when nothing went.
  bool end() noexcept {
    if (finished_)
      return !failed_;
    if (failed_ || r_->gone)
      return fail();
    session& s = *r_->owner;
    if (head_sent_ && s.h3.response_ended(r_->stream)) { // the head ended it (no content)
      finished_ = true;
      return true;
    }
    if (content_length != unknown_length && written_ != content_length) {
      if (head_sent_) {
        abort();
        return false;
      }
      content_length = written_;
    }
    finished_ = true;
    if (!head_sent_) {
      head_sent_ = true;
      if (content_length == unknown_length)
        content_length = 0;
      return self_->send_head(s, r_->stream, *this, prepared_, content_length, true) || fail();
    }
    if (!s.h3.respond_data(r_->stream, {}, true))
      return fail();
    self_->wake();
    return true;
  }

  server* self_;
  run* r_; // valid while the task runs
  io::cancel_token stop_;
  std::uint64_t written_ = 0;
  bool head_sent_ = false;
  bool finished_ = false;
  bool failed_ = false;
};

template <io::datagram_socket Socket, io::timer_service Timers, class Handler>
detail::request_run
server<Socket, Timers, Handler>::run_streamed(server& self, run& r, const http::request_head& head,
                                              std::span<const std::byte> body, alloc::arena& arena,
                                              io::cancel_token stop) {
  io::linked_cancel_source handler_stop(stop);
  r.stop = &handler_stop.source();
  body_reader reader(r, body, arena);
  response_stream out(self, r, handler_stop.token());
  // The one place the handler is awaited, so the one catch (decision 0096 item 19).
  bool ended = false;
  try {
    co_await self.h_->stream(head, reader, out);
    ended = true;
  } catch (const std::exception& e) {
    self.stream_failed(r, r.taken ? http::request_head{} : head, &e, out);
  } catch (...) {
    self.stream_failed(r, r.taken ? http::request_head{} : head, nullptr, out);
  }
  if (ended)
    (void)out.end(); // a handler that returned without finish()
  r.stop = nullptr;
  co_await end_of_run{&self, &r};
}

// A streaming handler threw: before its head, its failure_response (or a bare 500) is sent
// as a buffered response in a response buffer taken now (none: the stream is reset); after
// it, the stream is reset.
template <io::datagram_socket Socket, io::timer_service Timers, class Handler>
void server<Socket, Timers, Handler>::stream_failed(run& r, const http::request_head& head,
                                                    const std::exception* what,
                                                    response_stream& out) noexcept {
  out.finished_ = true;
  out.failed_ = true;
  if (out.head_sent_ || r.gone) {
    handler_failed(head, what);
    r.owner->h3.reset(r.stream, error_code::internal_error);
    wake();
    return;
  }
  vtr::lease rb = responses_->try_acquire();
  if (rb.empty()) {
    handler_failed(head, what);
    ++stats_->no_response_buffer;
    r.owner->h3.reset(r.stream, error_code::internal_error);
    wake();
    return;
  }
  response rs(rb, responses_, memory_);
  handler_failed(head, what, rs, rb);
  answer(*r.owner, r.stream, rs, rb);
}

} // namespace vtr::http3
