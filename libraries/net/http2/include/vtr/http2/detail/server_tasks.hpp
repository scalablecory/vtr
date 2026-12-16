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
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage,
          alloc::arena_source Arenas>
struct server_connection<Stream, Timers, Handler, Storage, Arenas>::end_of_run {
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
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage,
          alloc::arena_source Arenas>
struct server_connection<Stream, Timers, Handler, Storage, Arenas>::handlers_done {
  server_connection* self;
  [[nodiscard]] bool await_ready() const noexcept { return self->wake_.running == 0; }
  void await_suspend(std::coroutine_handle<> loop) const noexcept { self->wake_.waiter = loop; }
  void await_resume() const noexcept {}
};

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage,
          alloc::arena_source Arenas>
detail::stream_run server_connection<Stream, Timers, Handler, Storage, Arenas>::run_handler(
    server_connection& self, stream_ctx& c, std::span<const std::byte> body, vtr::lease rb,
    io::cancel_token stop) {
  response rs(rb);
  // The handler's stop: the server's, or a reset of its stream (on_event).
  io::linked_cancel_source handler_stop(stop);
  c.run.stop = &handler_stop.source();
  c.run.rs = &rs;
  c.run.rb = &rb;
  // The one place the handler is awaited, so the one catch (decision 0096 item 19). The
  // request and the response stay in this frame until the connection has answered.
  try {
    const http::request rq(*c.head, body, nullptr, &c.arena, handler_stop.token());
    co_await http::detail::call_handler(*self.h_, rq, rs, *self.s_);
  } catch (const std::exception& e) {
    self.handler_failed(*c.head, &e, rs, rb);
  } catch (...) {
    self.handler_failed(*c.head, nullptr, rs, rb);
  }
  co_await end_of_run{&self, &c};
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage,
          alloc::arena_source Arenas>
std::coroutine_handle<>
server_connection<Stream, Timers, Handler, Storage, Arenas>::handler_ended() noexcept {
  --wake_.running;
  if (wake_.waiter) {
    wake_.woken = true;
    return std::exchange(wake_.waiter, {});
  }
  wake();
  return std::noop_coroutine();
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage,
          alloc::arena_source Arenas>
void server_connection<Stream, Timers, Handler, Storage, Arenas>::wake() noexcept {
  wake_.woken = true;
  // Its completion comes from the stream's poll (or the timer's), never from inside
  // request_cancel (io/concepts.hpp), so a task calling this is not destroyed under it.
  if (wake_.reading != nullptr)
    wake_.reading->request_cancel();
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage,
          alloc::arena_source Arenas>
void server_connection<Stream, Timers, Handler, Storage, Arenas>::answer_ended() noexcept {
  for (auto& c : ctx_) {
    if (!c.run.task || !c.run.ended)
      continue;
    if (c.run.orphaned) { // reset while it ran: nothing to answer
      c.run.task.destroy();
      c = {};
      continue;
    }
    if constexpr (streaming) {
      // Its response went out through its writer (or is still going: fill_output's
      // response_done releases it); a failure before the head is answered here.
      if (c.body.answer != 0 && out_.tailroom() < response_room + 64)
        continue; // after the flush
      std::exchange(c.run.task, {}).destroy();
      c.body.posted.reset();
      if (c.body.reset && !c.sent)
        reset_response(c);
      if (c.body.answer != 0 && !c.sent)
        refuse(c, c.body.answer); // may release `c`
      else if (c.sent)
        release(c.id);
    } else {
      if (out_.tailroom() < response_room + 64)
        continue; // after the flush
      const std::coroutine_handle<> task = std::exchange(c.run.task, {});
      if constexpr (pulling) {
        if (c.body.status != 0) { // its body failed: answered by the failure's status
          task.destroy();
          refuse(c, c.body.status);
          continue;
        }
      }
      respond(c.id, c, *c.run.rs, *c.run.rb); // may release `c`
      task.destroy();
      c.req.reset(); // the body, when the stream is still sending (released: already empty)
    }
  }
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage,
          alloc::arena_source Arenas>
void server_connection<Stream, Timers, Handler, Storage, Arenas>::stop_handlers() noexcept {
  for (auto& c : ctx_)
    if (c.run.task && !c.run.ended)
      c.run.stop->request_cancel();
}

} // namespace vtr::http2
