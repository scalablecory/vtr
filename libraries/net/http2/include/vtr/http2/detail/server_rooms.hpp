// Rooms over HTTP/2 (vtr/http/room.hpp, decision 0294): what a response_stream does for a handler
// that takes them, and how the loop sends what was written in slices. Part of server.hpp, which
// includes it; included first, it includes server.hpp. Nothing here is compiled into a server
// whose handler takes no rooms.
//
// The handler's side puts slices into the stream's list (pulled_state::rooms) and wakes the loop.
// The loop writes the head, makes the list known to the connection (take_slices), and sends it
// piece by piece with the other streams (fill_output), a DATA frame for each piece at least. A
// piece's buffer is held by its lease alone, so a reset lets go of all by dropping the list.
#pragma once

#include <vtr/http2/server.hpp> // IWYU pragma: keep
// Its class first.
#include <vtr/http2/detail/server_stream.hpp>

namespace vtr::http2 {

// What send_room() returns. It has a frame only when it waits. Its await throws out_of_space
// when that frame is refused.
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
class server_connection<Stream, Timers, Handler, Storage>::response_stream::room_awaiter {
public:
  static constexpr bool enters_async_frames = true; // the wait's task leaves and enters them
  explicit room_awaiter(response_stream& out) noexcept : out_(&out) {}
  [[nodiscard]] bool await_ready() const noexcept {
    return out_->takes_no_more() || out_->rooms().has_room();
  }
  template <class Promise>
  std::coroutine_handle<> await_suspend(std::coroutine_handle<Promise> caller) {
    wait_ = out_->wait_for_room();
    waiter_ = std::move(wait_).operator co_await();
    return waiter_.await_suspend(caller);
  }
  http::room await_resume() { return wait_.handle() ? waiter_.await_resume() : out_->next_room(); }

private:
  using waiting = vtr::task<http::room>;
  response_stream* out_;
  waiting wait_;
  decltype(std::declval<waiting>().operator co_await()) waiter_{};
};

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
bool server_connection<Stream, Timers, Handler, Storage>::response_stream::takes_no_more()
    const noexcept {
  return failed_ || finished_ || c_->body.rooms.closed();
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
http::room
server_connection<Stream, Timers, Handler, Storage>::response_stream::next_room() noexcept {
  if (takes_no_more())
    return {};
  http::room lent;
  if (vtr::lease buffer = s_->resp_pool_->try_acquire(); !buffer.empty())
    lent = rooms().lend(std::move(buffer));
  if (!lent)
    (void)no_buffer(); // refused memory never ends as a shorter answer that looks whole
  return lent;
}

// Four buffers are on their way: waits until one is sent. All that they hold is written, so it
// needs no act of a writer. The wait itself asks for what `more` held back.
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
vtr::task<http::room>
server_connection<Stream, Timers, Handler, Storage>::response_stream::wait_for_room() {
  ask_to_send();
  {
    http::detail::room_waiter turn(rooms());
    io::linked_cancel_source woken(stop_);
    turn.source = &woken.source();
    co_await io::pause_until(*s_->t_, s_->t_->now() + s_->cfg_->write_timeout, woken.token());
    turn.source = nullptr;
    if (!turn.called()) { // time ran out, or the client or the server ends
      c_->body.reset = true;
      s_->wake();
      (void)fail();
      co_return http::room{};
    }
  }
  rooms().call_next();
  co_return next_room();
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
void server_connection<Stream, Timers, Handler, Storage>::response_stream::ask_to_send() noexcept {
  rooms().ask();
  s_->wake();
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
bool server_connection<Stream, Timers, Handler, Storage>::response_stream::put(
    http::slice piece, io::write_level level) noexcept {
  const std::size_t size = piece.size();
  if (!rooms().claim(piece))
    return false;
  written_ += size;
  if (dropped())
    return true;
  const bool asked = rooms().due();
  if (!rooms().add(std::move(piece), level))
    return no_buffer();
  if (rooms().due() && !asked)
    s_->wake();
  return true;
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
bool server_connection<Stream, Timers, Handler, Storage>::response_stream::write(
    http::slice&& piece, io::write_level level) noexcept
  requires(roomy)
{
  http::slice taken = std::move(piece); // gone, whatever comes of it
  if (finished_ || !admit(taken.size()))
    return false;
  return put(std::move(taken), level);
}

// Text goes into a room of the response's own, so it has its place among the slices and waits as
// they do.
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
vtr::task<bool> server_connection<Stream, Timers, Handler, Storage>::response_stream::put_text(
    std::span<const std::byte> data) {
  while (!data.empty()) {
    if (text_.size() == 0) {
      text_ = co_await send_room();
      if (!text_)
        co_return false;
    }
    const std::size_t size = std::min(text_.size(), data.size());
    http::slice piece = text_.slice(0, size);
    std::memcpy(piece.bytes().data(), data.data(), size);
    text_.consume(size);
    data = data.subspan(size);
    if (!put(std::move(piece), io::more))
      co_return false;
  }
  co_return !failed_;
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
bool server_connection<Stream, Timers, Handler, Storage>::take_slices(stream_ctx& c) noexcept {
  pulled_state& q = c.body;
  if (c.sent || c.answered || c.run.orphaned || q.out == nullptr) {
    q.rooms.close();
    if (q.posting && q.end_after && !c.run.orphaned) { // the end went with the last piece
      took(q, false);
      return true;
    }
    return !q.posting;
  }
  if (!q.posting && !q.rooms.due())
    return true;
  if (!q.head_sent && !take_head(c)) {
    if (c.sent || c.answered) // refused: another answer goes in its place
      q.rooms.close();
    return true;
  }
  q.rooms.going();
  // Counted anew each time: a piece in the list may have grown since.
  const std::uint64_t left = c.resp.size() + q.rooms.bytes();
  if (left == 0)
    return !q.posting;
  if (q.posting && q.end && q.posted.size() == 0 && !q.end_after) {
    q.end_after = true; // finish(): the last piece ends the stream
    keep_trailers(c);
  }
  c_->set_pending(c.id, left, q.end_after);
  return true; // a post is done with when all in front of it has gone
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
void server_connection<Stream, Timers, Handler, Storage>::response_stream::more_time(
    time::instant& until) noexcept {
  if (!c_->body.posting || stop_.requested() || s_->t_->now() < until ||
      rooms().bytes() >= in_front_)
    return;
  in_front_ = rooms().bytes();
  until = s_->t_->now() + s_->cfg_->write_timeout;
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
void server_connection<Stream, Timers, Handler, Storage>::next_piece(stream_ctx& c) noexcept {
  if (c.resp.size() != 0)
    return;
  c.resp.reset();
  if (!c.body.rooms.empty())
    c.resp = c.body.rooms.take();
}

} // namespace vtr::http2
