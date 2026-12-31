// Rooms over HTTP/2 (vtr/http/room.hpp, decision 0294): what a response_stream does for a handler
// that takes them, and how the loop sends what was written in slices. Part of server.hpp, which
// includes it; included first, it includes server.hpp. Nothing here is compiled into a server
// whose handler takes no rooms.
//
// The handler's side puts slices into the stream's list (pulled_state::rooms) and wakes the loop.
// The loop writes the head, makes the list known to the connection (take_slices), and sends it
// piece by piece with the other streams (fill_output), a DATA frame for each piece at least. A
// piece's buffer is held by its lease alone, so a reset lets go of all by dropping the list and
// the piece in `resp`.
//
// Who waits for what, each for write_timeout at most, and what else ends the wait:
//   send_room()  a buffer that is sent (its time starts anew with each); the stop; the list's end
//   flush()      the loop's next turn with room for a head (take_slices); the list's end
//   finish()     the same; then the list goes on without the handler's task, as text's last
//                buffer does, and window_timeout alone bounds it
// The list ends (close) with the stream, when nobody reads the body, and with the connection
// (stop_handlers), so a flush and a finish need not hear the stop: what a stopped handler wrote
// is still sent.
#pragma once

#include <vtr/http2/server.hpp> // IWYU pragma: keep
// Its class first.
#include <vtr/http2/detail/server_stream.hpp>

namespace vtr::http2 {

// What send_room() returns. It has a frame only when it waits. Its await throws out_of_space
// when that frame is refused, and the response has failed then, as with a refused buffer.
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
class server_connection<Stream, Timers, Handler, Storage>::response_stream::room_awaiter {
public:
  static constexpr bool enters_async_frames = true; // the wait's task leaves and enters them
  explicit room_awaiter(response_stream& out) noexcept : out_(&out) {}
  [[nodiscard]] bool await_ready() const noexcept {
    return out_->takes_no_more() || (out_->rooms().has_room() && !out_->nobody_reads());
  }
  template <class Promise>
  std::coroutine_handle<> await_suspend(std::coroutine_handle<Promise> caller) {
    struct refusal { // while it lives, a throw is a refused frame
      response_stream* out;
      ~refusal() {
        if (out != nullptr)
          (void)out->no_buffer();
      }
    } fails{out_};
    wait_ = out_->wait_for_room();
    fails.out = nullptr;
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

// A response without a body whose head is about to go: the list ends with it.
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
bool server_connection<Stream, Timers, Handler, Storage>::response_stream::nobody_reads()
    const noexcept {
  return dropped() && c_->body.rooms.due();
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

// Four buffers are on their way: waits until one is sent. All that they hold is written, and a
// second buffer makes the list due, so it needs no act of a writer. Nobody reads the body: waits
// until the head has gone.
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
vtr::task<http::room>
server_connection<Stream, Timers, Handler, Storage>::response_stream::wait_for_room() {
  {
    http::detail::room_waiter turn(rooms());
    io::linked_cancel_source woken(stop_);
    turn.source = &woken.source();
    std::uint32_t before = 0;
    do {
      before = rooms().sent();
      co_await io::pause_until(*s_->t_, s_->t_->now() + s_->cfg_->write_timeout, woken.token());
    } while (!turn.called() && !stop_.requested() && rooms().sent() != before); // others' turns
    turn.source = nullptr;
    if (!turn.called()) { // time ran out, or the client or the server ends
      give_up();
      co_return http::room{};
    }
  }
  co_return next_room();
}

// flush(): asks, and waits until the loop has taken what is written (the head has gone, and the
// connection sends the slices as the client's windows let it).
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
vtr::task<bool> server_connection<Stream, Timers, Handler, Storage>::response_stream::hand_over() {
  if (!rooms().closed()) {
    ask_to_send();
    http::detail::room_waiter taken(rooms(), http::detail::room_line::going);
    io::cancel_source woken;
    taken.source = &woken;
    co_await io::pause_until(*s_->t_, s_->t_->now() + s_->cfg_->write_timeout, woken.token());
    taken.source = nullptr;
    if (!taken.called())
      give_up();
  }
  if (rooms().closed() && !(dropped() && c_->body.head_sent))
    failed_ = true;
  co_return !failed_;
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
void server_connection<Stream, Timers, Handler, Storage>::response_stream::give_up() noexcept {
  c_->body.reset = true; // a response that cannot go on is reset, not left cut short
  s_->wake();
  (void)fail();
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
  const bool asked = rooms().due();
  if (dropped())
    rooms().pass_over(std::move(piece), level, written_);
  else if (!rooms().add(std::move(piece), level))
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
    if (c.sent || c.run.orphaned)
      c.resp.reset(); // the rest of a piece that a reset cut
    return !q.posting;
  }
  if (!q.posting && !q.rooms.due())
    return true;
  if (!q.head_sent && !take_head(c))
    return true;     // refused: the next turn closes the list, another answer goes in its place
  q.out->text_ = {}; // its text goes too, and a quiet handler holds no buffer
  q.rooms.going();
  // Counted anew each time: a piece in the list may have grown since.
  const std::uint64_t left = c.resp.size() + q.rooms.bytes();
  if (left == 0)
    return !q.posting;
  // finish(): the last piece ends the stream, and the handler's task need not wait. A post with
  // bytes of its own (failure_response's, whose list is closed) waits until those in front of it
  // have gone.
  const bool ends = q.posting && q.end && q.posted.size() == 0;
  if (ends) {
    q.end_after = true;
    keep_trailers(c);
  }
  c_->set_pending(c.id, left, q.end_after);
  if (ends)
    took(q, false);
  return true;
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
