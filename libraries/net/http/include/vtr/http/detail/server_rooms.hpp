// Rooms over HTTP/1.1 (vtr/http/room.hpp, decision 0294): the response that a handler with rooms
// writes. Part of server.hpp, which includes it; included first, it includes server.hpp. Nothing
// here is compiled into a server whose handler takes no rooms.
//
// The handler never writes to the stream. It puts slices into the response's list, and the
// connection's own coroutine sends them (detail/server_rooms_send.hpp): it starts the handler, has
// control again when the handler waits or has ended, and sends what is there. So a handler that
// ends without waiting has an answer of one send with its Content-Length.
//
// Who waits for what, and what else ends the wait. None has a time of its own: the connection
// sends whatever there is, and each send ends within write_timeout.
//   send_room()       a buffer that is sent; the list's end
//   flush()           the send that takes its last byte with io::flush; the response's failure
//   finish()          the last send; the response's failure
//   send_continue()   the send of `100 Continue`; the response's failure
//   the connection    a write, a flush, an end: whatever calls wake()
// None hears the server's stop: what a stopped handler writes is still sent, until all sends after
// the stop are over (connection_ending).
//
// Who stands in the line for a room, and who calls it. Standing there asks for nothing: what is
// waited for is on its way already, or was asked to go, so each of these comes.
//   four buffers are on their way                     a buffer's release (room_list::sent_one)
//   the pool is short, a buffer is on its way         the same
//   ... a send is under way, with no buffer or a      the send's end (note_sent), whatever it sent:
//       held answer's, or `100 Continue`              the head, a held answer alone, the 100
//   ... the head is asked for, and not gone           the end of the head's send
//   nobody reads the body, and the head is asked for  the same
//   somebody is in front                              that one, when it has its room or leaves
//   any of them, and the response ends or fails       room_list::close()
// One that is called and finds the pool short still goes back to the line's front.
#pragma once

#include <vtr/http/server.hpp> // IWYU pragma: keep
// Its base first.
#include <vtr/http/detail/server_response.hpp>

namespace vtr::http {

// The response of a handler that takes rooms. What response_stream's comment says holds here too,
// but for the writes: each puts its bytes at the end of one list and returns, text too, which is
// copied into a room. They go when the handler next waits, or has ended, whatever their level.
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
class connection<Stream, Timers, Handler, Frames>::room_response : public response_stream {
public:
  // A buffer to fill, at once or when one of the four on their way is sent. Empty when the
  // response has ended or failed, or has no body and its head has gone; refused memory fails it.
  // Any number of tasks may ask, and get theirs in turn.
  [[nodiscard]] auto send_room() noexcept { return room_awaiter(*this); }
  // Takes the slice and puts it at the end of the body, without waiting. False when the response
  // has ended or failed.
  bool write(http::slice&& piece, io::write_level level = io::more) noexcept {
    http::slice taken = std::move(piece); // gone, whatever comes of it
    return admit(taken.size()) && put(std::move(taken), level);
  }
  vtr::task<bool> write(std::span<const std::byte> data) {
    if (!admit(data.size()))
      co_return false;
    co_return co_await put_text(data);
  }
  vtr::task<bool> write(std::string_view s) {
    co_return co_await write(std::as_bytes(std::span<const char>(s.data(), s.size())));
  }
  vtr::task<bool> write(vtr::lease piece) {
    co_return co_await write(std::span<const std::byte>(piece.bytes()));
  }
  vtr::task<bool> write_borrowed(std::span<const std::byte> data) {
    co_return co_await write(data);
  }
  // Any of these with a level of its own. It waits for no send: `co_await flush()` does.
  template <class Bytes>
  vtr::task<bool> write(Bytes bytes, io::write_level level) {
    if (!co_await write(std::move(bytes)))
      co_return false;
    if (level != io::more) { // (with no bytes, the head)
      text_ = {};
      rooms_.ask();
      wake();
    }
    if (level == io::flush)
      ask_flush();
    co_return true;
  }
  // True: the stream below has taken all that was written before this call, with io::flush. It
  // says nothing of what others write meanwhile. Any number of tasks may wait here.
  vtr::task<bool> flush() {
    text_ = {};
    const std::uint64_t all = 1 + put_;
    while (!failed_ && flushed_ < all) {
      ask_flush();
      co_await next_send();
    }
    co_return !failed_;
  }
  // Ends the body, and waits until its last byte has gone. False when a declared length was not
  // met, or a read still fills a slice.
  vtr::task<bool> finish() {
    settle();
    wake();
    while (!failed_ && !over_)
      co_await next_send();
    co_return !failed_;
  }
  // response_stream's abort(). An answer that has gone whole stays whole.
  void abort() noexcept {
    if (!over_)
      fail_all(trouble::none);
  }
  // Requested when the server stops, when the response fails, and for a mixed handler's request
  // when the peer goes (response_stream::stop()).
  [[nodiscard]] io::cancel_token stop() const noexcept {
    if constexpr (mixed)
      if (c_->watch_.stop)
        return c_->watch_.stop->token();
    return quit_->token();
  }

private:
  friend class connection;
  using response_stream::c_;
  using response_stream::failed_;
  using response_stream::head_sent_;
  // Why the response failed, when it wasn't the handler's doing: `memory` is answered with a 503
  // while no head has gone, `lost` is a stream that takes nothing more.
  enum class trouble : std::uint8_t { none, memory, lost };
  class room_awaiter;
  class send_awaiter;
  struct send_plan; // one send (detail/server_rooms_send.hpp)
  struct gathered;  // the slices of one (likewise)
  // A wait here ends by being called; after this long its loop only looks again.
  static constexpr time::duration long_wait = time::seconds(3600);
  // A slice of fewer bytes is copied behind the head or the chunk's size line.
  static constexpr std::uint32_t copied_below = 1024;
  // A buffer of fewer has no place for a table beside them: there all is copied.
  static constexpr std::uint32_t least_gathering = 2048;

  room_response(connection* c, bool head_only, bool http10) noexcept
      : response_stream(c, head_only, http10) {
    rooms_.open(c->arena_.memory());
  }

  // Nobody reads the body: HEAD, or a status without content, set before the head was made.
  [[nodiscard]] bool dropped() const noexcept {
    return this->head_only_ || (!this->started_ && this->empty_content());
  }
  [[nodiscard]] bool takes_no_more() const noexcept {
    return failed_ || this->finished_ || rooms_.closed();
  }
  // A body that nobody reads gets no room behind what was asked to go: its head goes first.
  [[nodiscard]] bool nobody_reads() const noexcept { return dropped() && rooms_.due(); }
  // Whether who asks for a room waits for a send first, since the pool has one buffer at most. The
  // head needs one, so once it is asked for it goes before the response takes its second: not
  // sooner, for the handler may still choose its status. Behind it a send can do without, and gives
  // back what it has: then this is so while anything is on its way.
  [[nodiscard]] bool tight() const noexcept {
    if (rooms_.held() == 0 && !sending_ && (head_gone_ || !news_ || !rooms_.lends()))
      return false;
    if (pool_is_empty())
      return true;
    const vtr::lease one = this->resp_pool().try_acquire();
    return pool_is_empty();
  }
  // Never so for a pool that grows.
  [[nodiscard]] bool pool_is_empty() const noexcept { return !this->resp_pool().can_lend(); }
  // A room now; empty when the response takes no more or its memory refused (it then failed).
  [[nodiscard]] http::room next_room() noexcept;
  vtr::task<http::room> wait_for_room();

  // Bytes beyond a declared length fail the response, as response_stream's do.
  bool admit(std::size_t n) noexcept {
    if (this->finished_)
      return false;
    if (!response_stream::admit(n))
      abort();
    return !failed_;
  }
  bool put(http::slice piece, io::write_level level) noexcept;
  vtr::task<bool> put_text(std::span<const std::byte> data);
  // All that is written by now is to go with io::flush.
  void ask_flush() noexcept {
    const std::uint64_t all = 1 + put_;
    if (flush_to_ <= flushed_)
      flush_from_ = all;
    flush_to_ = all;
    wake();
  }
  // What finish() decides at once. A body whose slice somebody still fills isn't whole.
  void settle() noexcept {
    if (this->finished_)
      return;
    this->finished_ = true;
    text_ = {};
    if (rooms_.reads() != 0 && !dropped())
      fail_all(trouble::none);
    else if (!head_sent_ && this->content_length == response_stream::unknown_length &&
             this->trailers().empty()) // (which need the chunks)
      this->content_length = put_;
  }
  // The connection has something to send: it is looked at after the send that runs, or ends the
  // connection's wait.
  void wake() noexcept {
    news_ = true;
    post_wake();
  }
  void post_wake() noexcept {
    if (idle_ != nullptr)
      idle_->request_cancel(); // resumes nobody here: the wake is posted
  }
  // Waits for the end of the connection's next send, or the response's failure; perhaps for less:
  // who waits looks again.
  [[nodiscard]] auto next_send() noexcept { return send_awaiter(*this); }
  // For body_reader::read(): the connection sends `100 Continue`, unless the head has gone.
  vtr::task<bool> send_continue() {
    owes_continue_ = true;
    post_wake(); // (no news: nothing of the answer is asked for)
    while (owes_continue_ && !failed_)
      co_await next_send();
    co_return !failed_;
  }
  // The one end of a response that can't go on: nothing of the list is sent, who waits is called,
  // and the handler is asked to end.
  void fail_all(trouble why) noexcept;

  // --- the connection's side (detail/server_rooms_send.hpp) ---------------------------------
  // Whether there is something to send while the handler waits.
  [[nodiscard]] bool has_news() const noexcept {
    return news_ || owes_continue_ || !c_->held_.empty() || !rest_.empty() || !rooms_.empty() ||
           (this->finished_ && !over_); // a last chunk that had no place behind the body
  }
  // Whether a part of the answer has been asked to go, or has gone: it doesn't wait for the rest
  // of the request's body.
  [[nodiscard]] bool begun() const noexcept { return head_sent_ || rooms_.due(); }
  // Starts the handler and sends what it writes, until it ends; rethrows what it let escape.
  // Without one: ends the answer, and sends until its last byte has gone. Nothing of a send's
  // failure leaves it (failed_, trouble_).
  vtr::task<void> send_all(vtr::task<void> handler);
  // What the next send is; false when the response has failed.
  bool plan(send_plan& next) noexcept;
  // Puts as much of the list as one send takes behind (and beside) the room for the head.
  void gather_pieces(send_plan& next) noexcept;
  // The bytes of the send: head, size line, slices, the chunk's end, the body's end.
  bool put_together(send_plan& next) noexcept;
  // The same behind the head when the pool has no buffer for them: one slice, or a part of it.
  // False when that can't be: trailers need a buffer.
  bool without_front(send_plan& next) noexcept;
  // The plan's next write, and what came of it: false when the stream takes nothing more.
  bool next_write(send_plan& next) noexcept;
  static bool took(send_plan& next, io::completion<std::size_t>& write) noexcept;
  void note_sent(send_plan& went) noexcept;
  // No send is to follow a handler that threw.
  void drop_list() noexcept {
    text_ = {};
    rest_.reset();
    rooms_.close();
  }
  // Refused memory, and no head has gone: a 503 can still be the answer.
  [[nodiscard]] bool refused() const noexcept { return trouble_ == trouble::memory && !head_sent_; }

  http::detail::room_list rooms_;
  http::room text_; // the room that text goes into, while it gathers
  vtr::lease rest_; // the list's oldest slice, when a send had no place for all of it
  // The handler's stop, and its body reader's, which has it. Set with the reader's `out_`, through
  // which a body that fails reaches this response, whether its handler ever starts or not.
  io::linked_cancel_source* quit_ = nullptr;
  io::cancel_source* idle_ = nullptr; // ends the connection's wait, while it waits
  // Counts of the body's bytes: `put_` in all, `written_` (the base's) in a send that was begun.
  // A flush's count is one more, for the head: what has gone is then 1 + written_, or 0.
  std::uint64_t put_ = 0;
  std::uint64_t flushed_ = 0;                   // all up to here has gone with io::flush
  std::uint64_t flush_from_ = 0, flush_to_ = 0; // the first and last count asked for since
  bool news_ = false;          // something was written, flushed or ended since the last look
  bool owes_continue_ = false; // a reader waits for `100 Continue`
  bool sending_ = false;       // a send is under way, which has a buffer of the pool or a slice
  bool head_gone_ = false;     // the head's send has ended
  bool over_ = false;          // the answer's last byte has gone
  trouble trouble_ = trouble::none;
};

// What send_room() returns. It has a frame only when it waits. Its await throws out_of_space when
// that frame is refused, and the response has failed then, as with a refused buffer.
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
class connection<Stream, Timers, Handler, Frames>::room_response::room_awaiter {
public:
  static constexpr bool enters_async_frames = true; // the wait's task leaves and enters them
  explicit room_awaiter(room_response& out) noexcept : out_(&out) {}
  [[nodiscard]] bool await_ready() const noexcept {
    return out_->takes_no_more() ||
           (out_->rooms_.has_room() && !out_->nobody_reads() && !out_->tight());
  }
  template <class Promise>
  std::coroutine_handle<> await_suspend(std::coroutine_handle<Promise> caller) {
    struct fails_unless { // while it lives, a throw is a refused frame
      room_response* out;
      ~fails_unless() {
        if (out != nullptr)
          out->fail_all(trouble::memory);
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
  room_response* out_;
  waiting wait_;
  decltype(std::declval<waiting>().operator co_await()) waiter_{};
};

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
http::room connection<Stream, Timers, Handler, Frames>::room_response::next_room() noexcept {
  if (takes_no_more())
    return {};
  http::room lent;
  if (vtr::lease buffer = this->resp_pool().try_acquire(); !buffer.empty())
    lent = rooms_.lend(std::move(buffer));
  if (!lent)
    fail_all(trouble::memory); // refused memory never ends as a shorter answer that looks whole
  return lent;
}

// Waits in line (the table at the top of this file).
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
vtr::task<http::room> connection<Stream, Timers, Handler, Frames>::room_response::wait_for_room() {
  http::detail::room_waiter turn(rooms_);
  for (;;) {
    {
      io::cancel_source woken;
      turn.source = &woken;
      while (!turn.called())
        co_await io::pause_until(*c_->t_, c_->t_->now() + long_wait, woken.token());
      turn.source = nullptr;
    }
    if (takes_no_more() || !tight())
      break;
    turn.again(); // nobody behind it finds more
  }
  co_return next_room();
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
bool connection<Stream, Timers, Handler, Frames>::room_response::put(
    http::slice piece, io::write_level level) noexcept {
  const std::size_t size = piece.size();
  if (!rooms_.claim(piece))
    return false;
  // (A status without content doesn't drop it yet: the handler may still set another.)
  if (this->head_only_) {
    rooms_.pass_over(std::move(piece), level, put_ + size);
  } else if (!rooms_.add(std::move(piece), level)) {
    fail_all(trouble::memory);
    return false;
  }
  put_ += size;
  if (level == io::flush)
    ask_flush();
  else
    wake();
  return true;
}

// Text goes into a room of the response's own, so it has its place among the slices.
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
vtr::task<bool> connection<Stream, Timers, Handler, Frames>::room_response::put_text(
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

// What next_send() returns, in the frame of who waits.
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
class connection<Stream, Timers, Handler, Frames>::room_response::send_awaiter {
public:
  explicit send_awaiter(room_response& out) noexcept
      : told_(out.rooms_, http::detail::room_line::going),
        sleep_(io::pause_until(*out.c_->t_, out.c_->t_->now() + long_wait, woken_.token())) {
    told_.source = &woken_;
  }
  send_awaiter(const send_awaiter&) = delete;
  send_awaiter& operator=(const send_awaiter&) = delete;
  bool await_ready() noexcept { return sleep_.await_ready(); }
  template <class Promise>
  auto await_suspend(std::coroutine_handle<Promise> caller) noexcept {
    return sleep_.await_suspend(caller);
  }
  void await_resume() noexcept {
    told_.source = nullptr;
    sleep_.await_resume();
  }

private:
  http::detail::room_waiter told_;
  io::cancel_source woken_;
  decltype(io::pause_until(std::declval<Timers&>(), time::instant{}, io::cancel_token{})) sleep_;
};

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
void connection<Stream, Timers, Handler, Frames>::room_response::fail_all(trouble why) noexcept {
  if (trouble_ == trouble::none)
    trouble_ = why;
  this->finished_ = failed_ = true; // and the connection closes, but behind an answer to a throw
  drop_list();
  quit_->source().request_cancel();
  if constexpr (mixed)
    if (c_->watch_.stop)
      c_->watch_.stop->source().request_cancel();
}

} // namespace vtr::http
