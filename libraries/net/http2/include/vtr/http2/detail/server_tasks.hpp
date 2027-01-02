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
template <io::byte_stream Stream, io::timer_service Timers, class Handler>
struct server_connection<Stream, Timers, Handler>::end_of_run {
  server_connection* self;
  stream_ctx* stream;
  [[nodiscard]] bool await_ready() const noexcept { return false; }
  std::coroutine_handle<> await_suspend(std::coroutine_handle<>) const noexcept {
    server_connection* const conn = self;
    stream->run.ended = true;
    conn->wake_.ended.push_back(*stream);
    return conn->handler_ended();
  }
  void await_resume() const noexcept {}
};

// What run() awaits at the connection's end until every handler has ended.
template <io::byte_stream Stream, io::timer_service Timers, class Handler>
struct server_connection<Stream, Timers, Handler>::handlers_done {
  server_connection* self;
  [[nodiscard]] bool await_ready() const noexcept { return self->wake_.running == 0; }
  void await_suspend(std::coroutine_handle<> loop) const noexcept { self->wake_.waiter = loop; }
  void await_resume() const noexcept {}
};

template <io::byte_stream Stream, io::timer_service Timers, class Handler>
detail::stream_run
server_connection<Stream, Timers, Handler>::run_handler(server_connection& self, stream_ctx& c,
                                                        std::span<const std::byte> body,
                                                        vtr::lease rb, io::cancel_token stop) {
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

template <io::byte_stream Stream, io::timer_service Timers, class Handler>
std::coroutine_handle<> server_connection<Stream, Timers, Handler>::handler_ended() noexcept {
  --wake_.running;
  if (wake_.waiter) {
    wake_.woken = true;
    return std::exchange(wake_.waiter, {});
  }
  wake();
  return std::noop_coroutine();
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler>
void server_connection<Stream, Timers, Handler>::wake() noexcept {
  wake_.woken = true;
  // Its completion comes from the stream's poll (or the timer's), never from inside
  // request_cancel (io/concepts.hpp), so a task calling this is not destroyed under it.
  if (wake_.reading != nullptr)
    wake_.reading->request_cancel();
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler>
void server_connection<Stream, Timers, Handler>::outlives(stream_ctx& c) noexcept {
  wake_.outlived = true;
  leave_windows(c); // nothing more of it is sent
  if (!is_in<outlived_hook>(c))
    wake_.lingering.push_back(c);
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler>
bool server_connection<Stream, Timers, Handler>::hold_for_room() noexcept {
  const bool unwaited = !wake_.lingering.empty();
  const bool outlived = unwaited || !wake_.waited.empty();
  bool hold = false;
  if (streams_.size() < c_->stream_limit())
    wake_.outlived = outlived;
  else if (!c_->shutting_down()) // after the stop every new stream is refused
    hold = unwaited || (outlived && t_->now() < wake_.waited.back().run.room_until);
  c_->hold_new_streams(hold);
  return hold;
}

// Called when hold_for_room() has said yes: one that outlived its stream is there.
template <io::byte_stream Stream, io::timer_service Timers, class Handler>
vtr::task<void> server_connection<Stream, Timers, Handler>::wait_room() {
  const time::instant until = t_->now() + room_wait;
  while (stream_ctx* const c = wake_.lingering.pop_front()) {
    c->run.room_until = until;
    wake_.waited.push_back(*c); // the last of them so far
  }
  const time::instant last = wake_.waited.back().run.room_until;
  io::cancel_source src;
  wake_.reading = &src; // a handler's end (wake) ends the wait
  co_await io::pause_until(*t_, last, src.token());
  wake_.reading = nullptr;
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler>
void server_connection<Stream, Timers, Handler>::answer_ended() noexcept {
  while (!wake_.ended.empty()) {
    stream_ctx& ended = wake_.ended.front();
    if (ended.run.orphaned) { // reset while it ran: nothing to answer
      ended.run.task.destroy();
      release(ended.id); // its reset is the stream's last frame
      continue;
    }
    bool answers = true; // here, with a head
    if constexpr (streamed)
      answers = !streams_out(ended) || ended.body.answer != 0;
    if (answers && out_.tailroom() < response_room + 64) {
      left_ = true;
      return; // this one and those after it: after the flush
    }
    wake_.ended.pop_front();
    if constexpr (streamed) {
      if (streams_out(ended)) {
        // Its response went out through its writer (or is still going: fill_output's
        // response_done releases it); a failure before the head is answered here.
        std::exchange(ended.run.task, {}).destroy();
        ended.body.posted.reset();
        if (ended.body.reset && !ended.sent)
          reset_response(ended);
        if (ended.body.answer != 0 && !ended.sent)
          refuse(ended, ended.body.answer); // may release it
        else if (ended.sent)
          release(ended.id);
        continue;
      }
    }
    if constexpr (!streaming) { // an awaited (or pulling) handler's response
      const std::uint32_t id = ended.id;
      const std::coroutine_handle<> task = std::exchange(ended.run.task, {});
      if constexpr (pulling) {
        if (ended.body.status != 0) { // its body failed: answered by the failure's status
          task.destroy();
          refuse(ended, ended.body.status);
          continue;
        }
      }
      respond(id, ended, *ended.run.rs, *ended.run.rb); // may release it
      task.destroy();
      if (stream_ctx* const still = ctx(id)) // still sending: its request's body goes back
        drop_body(*still);
    }
  }
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler>
void server_connection<Stream, Timers, Handler>::stop_handlers() noexcept {
  wake_.over = true;
  if constexpr (streamed)
    for (wire_wait* each = told_.flushers; each != nullptr; each = each->next)
      each->waits.request_cancel(); // and not reached: each leaves the list by itself
  streams_.for_each([](stream_ctx& c) noexcept {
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
  });
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler>
void server_connection<Stream, Timers, Handler>::stop_streams(bool first) noexcept {
  const time::instant now = t_->now();
  const bool due = told_.ends != time::instant{} && now >= told_.ends;
  if (first || due) {
    bool open = false;
    list_of<window_hook> over; // reset after the walk, which lets none go
    streams_.for_each([&](stream_ctx& c) noexcept {
      if (!streams_out(c) || c.sent || c.run.orphaned)
        return;
      if (c.run.task && !c.run.ended)
        c.run.stop->request_cancel();
      if (due && (c.body.head_sent || c.answered)) { // else its time begins when its head goes
        leave_windows(c);
        over.push_back(c);
      } else {
        open = true;
      }
    });
    while (stream_ctx* const c = over.pop_front()) {
      ++stats_->stop_timeouts;
      abandon(c->id, error_code::cancel);
    }
    told_.ends = open ? now + cfg_->write_timeout : time::instant{};
  }
  if (told_.ends != time::instant{} &&
      (next_request_until_ == time::instant{} || told_.ends < next_request_until_))
    next_request_until_ = told_.ends; // wakes the loop
}

} // namespace vtr::http2
