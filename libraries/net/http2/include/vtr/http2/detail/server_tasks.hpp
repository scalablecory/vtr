// The handler kinds of server.hpp's server_connection that run as tasks (awaited, pulling
// and streaming: the header comment's second and third kinds): how a task ends, how the
// loop is woken, and how the loop answers for an ended one. Part of server.hpp, which
// includes it after server_impl.hpp; included first, it includes server.hpp.
#pragma once

#include <vtr/http2/server.hpp> // IWYU pragma: keep

namespace vtr::http2 {

// The awaiter a handler's task ends in: it marks the stream's handler ended and wakes the
// connection, which then answers for it and destroys the task (its frame, this awaiter's
// storage, may be gone as soon as handler_ended has been called).
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
struct server_connection<Stream, Timers, Handler, Storage>::end_of_run {
  server_connection* self;
  stream_ctx* stream;
  [[nodiscard]] bool await_ready() const noexcept { return false; }
  std::coroutine_handle<> await_suspend(std::coroutine_handle<>) const noexcept {
    server_connection* const conn = self;
    stream->run.ended = true;
    return conn->handler_ended();
  }
  void await_resume() const noexcept {}
};

// What run() awaits at the connection's end until every handler has ended.
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
struct server_connection<Stream, Timers, Handler, Storage>::handlers_done {
  server_connection* self;
  [[nodiscard]] bool await_ready() const noexcept { return self->wake_.running == 0; }
  void await_suspend(std::coroutine_handle<> loop) const noexcept { self->wake_.waiter = loop; }
  void await_resume() const noexcept {}
};

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
detail::stream_run server_connection<Stream, Timers, Handler, Storage>::run_handler(
    server_connection& self, stream_ctx& c, std::span<const std::byte> body, vtr::lease rb,
    io::cancel_token stop) {
  response rs(rb, self.resp_pool_, c.arena.memory());
  // The handler's stop: the server's, or a reset of its stream (on_event).
  io::linked_cancel_source handler_stop(stop);
  c.run.stop = &handler_stop.source();
  c.run.rs = &rs;
  c.run.rb = &rb;
  // The one place the handler is awaited, so the one catch (decision 0096 item 19). The
  // request and the response stay in this frame until the connection has answered.
  try {
    const http::request rq(*c.head, body, nullptr, c.arena, handler_stop.token(), &c.taken);
    co_await http::detail::call_handler(self.handler_of(c), rq, rs, *self.s_);
  } catch (const std::exception& e) {
    self.handler_failed(c, &e, rs, rb);
  } catch (...) {
    self.handler_failed(c, nullptr, rs, rb);
  }
  co_await end_of_run{&self, &c};
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
std::coroutine_handle<>
server_connection<Stream, Timers, Handler, Storage>::handler_ended() noexcept {
  --wake_.running;
  if (wake_.waiter) {
    wake_.woken = true;
    return std::exchange(wake_.waiter, {});
  }
  wake();
  return std::noop_coroutine();
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
void server_connection<Stream, Timers, Handler, Storage>::wake() noexcept {
  wake_.woken = true;
  // Its completion comes from the stream's poll (or the timer's), never from inside
  // request_cancel (io/concepts.hpp), so a task calling this is not destroyed under it.
  if (wake_.reading != nullptr)
    wake_.reading->request_cancel();
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
bool server_connection<Stream, Timers, Handler, Storage>::hold_for_room() noexcept {
  std::uint32_t held = 0;
  bool outlived = false, unwaited = false;
  time::instant last{};
  for (const auto& c : ctx_) {
    held += c.id != 0 ? 1 : 0;
    if (!c.run.orphaned && !c.sent)
      continue;
    outlived = true;
    unwaited |= c.run.room_until == time::instant{};
    last = std::max(last, c.run.room_until);
  }
  bool hold = false;
  if (held < c_->stream_limit())
    wake_.outlived = outlived;
  else // After the stop every new stream is refused.
    hold = !c_->shutting_down() && (unwaited || t_->now() < last);
  c_->hold_new_streams(hold);
  return hold;
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
vtr::task<void> server_connection<Stream, Timers, Handler, Storage>::wait_room() {
  const time::instant until = t_->now() + room_wait;
  time::instant last{};
  for (auto& c : ctx_) {
    if (!c.run.orphaned && !c.sent)
      continue;
    if (c.run.room_until == time::instant{})
      c.run.room_until = until;
    last = std::max(last, c.run.room_until);
  }
  io::cancel_source src;
  wake_.reading = &src; // a handler's end (wake) ends the wait
  co_await io::pause_until(*t_, last, src.token());
  wake_.reading = nullptr;
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
void server_connection<Stream, Timers, Handler, Storage>::answer_ended() noexcept {
  for (auto& c : ctx_) {
    if (!c.run.task || !c.run.ended)
      continue;
    if (c.run.orphaned) { // reset while it ran: nothing to answer
      c.run.task.destroy();
      if constexpr (tells_streams) {
        const std::uint32_t id = c.id;
        ctx_.free(c);
        stream_done(id); // its reset is the stream's last frame
      } else {
        ctx_.free(c);
      }
      continue;
    }
    if constexpr (streamed) {
      if (streams_out(c)) {
        // Its response went out through its writer (or is still going: fill_output's
        // response_done releases it); a failure before the head is answered here.
        if (c.body.answer != 0 && out_.tailroom() < response_room + 64) {
          left_ = true;
          continue; // after the flush
        }
        std::exchange(c.run.task, {}).destroy();
        c.body.posted.reset();
        if (c.body.reset && !c.sent)
          reset_response(c);
        if (c.body.answer != 0 && !c.sent)
          refuse(c, c.body.answer); // may release `c`
        else if (c.sent)
          release(c.id);
        continue;
      }
    }
    if constexpr (!streaming) { // an awaited (or pulling) handler's response
      if (out_.tailroom() < response_room + 64) {
        left_ = true;
        continue; // after the flush
      }
      const std::coroutine_handle<> task = std::exchange(c.run.task, {});
      if constexpr (pulling) {
        if (c.body.status != 0) { // its body failed: answered by the failure's status
          task.destroy();
          refuse(c, c.body.status);
          continue;
        }
        if (silent_on_cut(c, *c.run.rs, c.run.rs->body_size())) { // by the stop
          task.destroy();
          refuse(c, 503);
          continue;
        }
      }
      respond(c.id, c, *c.run.rs, *c.run.rb); // may release `c`
      task.destroy();
      c.req.reset(); // the body, when the stream is still sending (released: already empty)
    }
  }
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
void server_connection<Stream, Timers, Handler, Storage>::stop_handlers() noexcept {
  wake_.over = true;
  if constexpr (streamed)
    for (wire_wait* each = told_.flushers; each != nullptr; each = each->next)
      each->waits.request_cancel(); // and not reached: each leaves the list by itself
  for (auto& c : ctx_) {
    if constexpr (roomy)
      c.body.rooms.abandon();
    if constexpr (streamed) { // a flush and a finish wait for the loop, which has ended
      if (c.body.out != nullptr)
        c.body.out->failed_ = true;
      if (c.body.posting)
        took(c.body, true);
    }
    if (c.run.task && !c.run.ended)
      c.run.stop->request_cancel();
  }
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
void server_connection<Stream, Timers, Handler, Storage>::stop_streams() noexcept {
  const time::instant now = t_->now();
  const bool due = told_.ends != time::instant{} && now >= told_.ends;
  bool open = false;
  for (auto& c : ctx_) {
    if (c.id == 0 || !streams_out(c) || c.sent || c.run.orphaned)
      continue;
    if (c.run.task && !c.run.ended)
      c.run.stop->request_cancel();
    if (due && (c.body.head_sent || c.answered)) { // else its time begins when its head goes
      ++stats_->stop_timeouts;
      abandon(c.id, error_code::cancel);
    } else {
      open = true;
    }
  }
  if (!open)
    told_.ends = {};
  else if (due || told_.ends == time::instant{})
    told_.ends = now + cfg_->write_timeout;
  if (open && (next_request_until_ == time::instant{} || told_.ends < next_request_until_))
    next_request_until_ = told_.ends; // wakes the loop
}

} // namespace vtr::http2
