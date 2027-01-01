// How a connection sends what its handler writes in rooms (detail/server_rooms.hpp): one coroutine
// that starts the handler, sends, and waits for more. Part of server.hpp, which includes it.
//
// A send is one buffer from the response pool, its front, with the head (the first time), the
// chunk's size line, and the short slices copied behind it. Long slices go from where they lie,
// through a gather table in that buffer, which holds them until the stream is done with the send:
//
//   | table | the slices' leases | room for the head | size line | short slices ... | chunk's end |
//
// At most a buffer's worth goes at once, so a slow client has write_timeout for each.
#pragma once

#include <vtr/http/server.hpp> // IWYU pragma: keep
// Its class first.
#include <vtr/http/detail/server_rooms.hpp>

namespace vtr::http {

// The long slices of one send, in the front's buffer behind the table. They and that buffer are
// let go together, when the table's lease goes: a send whose coroutine is destroyed keeps them
// for as long as the system reads them.
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
struct connection<Stream, Timers, Handler, Frames>::room_response::gathered {
  // One range is the front's, and one is for what follows the last of them.
  static constexpr std::uint32_t most = io::gather::max_ranges - 2;
  vtr::lease::raw front{};
  std::uint32_t count = 0;
  vtr::lease slices[most];

  static void release(void* of, std::byte*) noexcept {
    auto* const all = static_cast<gathered*>(of);
    const vtr::lease::raw memory = all->front; // `all` lies in it
    all->~gathered();
    if (memory.release != nullptr)
      memory.release(memory.ctx, memory.storage);
  }
};

// One send, while it is made and until it has gone.
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
struct connection<Stream, Timers, Handler, Frames>::room_response::send_plan {
  vtr::lease bytes; // the front; the table's lease when `table`
  io::write_mode mode = io::write;
  bool sends = false; // false: nothing has to go for what was asked
  bool table = false;
  bool head = false;       // the response's head is in it
  bool ends = false;       // the body's last byte is in it
  bool continues = false;  // it is `100 Continue`, or what stands in its place
  bool last_chunk = false; // the chunked body ends with it, when that fits
  // While it is made, offsets in the front's buffer:
  std::uint32_t body_at = 0;     // where the first copied slice goes, behind head and size line
  std::uint32_t at = 0;          // behind the last copied byte
  std::uint32_t size = 0;        // bytes of the body in this send
  gathered* long_ones = nullptr; // set with the first long slice
  // What goes, in order; the first is the front's own, whose begin is known last. `open`: the last
  // range is of copied bytes and may grow.
  std::uint32_t count = 0;
  io::gather_range ranges[io::gather::max_ranges];
  bool open = false;
};

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
vtr::task<void>
connection<Stream, Timers, Handler, Frames>::run_with_rooms(const request_head& head,
                                                            body_reader& body, room_response& out) {
  const struct end {
    room_response& out;
    ~end() { out.post_wake(); }
  } at_end{out};
  co_await detail::call_stream(*h_, head, body, out, *s_);
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
vtr::task<void> connection<Stream, Timers, Handler, Frames>::serve_rooms(
    const request_head& head, body_reader& body, room_response& out) noexcept {
  // The handler's stop is also the failure of a send, which the handler doesn't see: its reads and
  // its waits end then.
  out.quit_.emplace(body.stop_);
  body.hear(out.quit_->token());
  try {
    return out.send_all(run_with_rooms(head, body, out));
  } catch (...) {
    out.fail_all(room_response::trouble::memory);
    return {};
  }
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
vtr::task<void> connection<Stream, Timers, Handler, Frames>::rest_of(room_response& out) noexcept {
  try {
    return out.send_all({});
  } catch (...) {
    out.fail_all(room_response::trouble::memory);
    return {};
  }
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
bool connection<Stream, Timers, Handler, Frames>::torn(const room_response& out,
                                                       bool threw) noexcept {
  if (!(threw && out.head_sent_) && out.trouble_ != room_response::trouble::lost)
    return false;
  // Where the framing shows that it isn't whole, an orderly close loses nothing of what the client
  // was given before; else a reset.
  if (out.head_sent_ && !out.over_ && out.kind_ == body_kind::until_close)
    ending_.cut_short();
  return true;
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
vtr::task<void> connection<Stream, Timers, Handler, Frames>::rest_before_drain(
    room_response& out, const body_reader& body, bool threw) noexcept {
  if (threw || out.failed_ || body.done() || !out.begun())
    return {};
  if (body.unasked())
    out.keep_ = false; // said in the head when it has not gone out yet
  return rest_of(out);
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
vtr::task<void> connection<Stream, Timers, Handler, Frames>::rest_after_drain(room_response& out,
                                                                              bool threw,
                                                                              bool keep) noexcept {
  if (threw || out.failed_ || out.over_)
    return {};
  if (!keep)
    out.keep_ = false; // likewise
  return rest_of(out);
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
void connection<Stream, Timers, Handler, Frames>::note_refusal(const room_response& out, bool threw,
                                                               failure& error) noexcept {
  if (threw && answers_failures) // failure_response's answer stands
    return;
  if (out.refused()) {
    ++stats_->response_refusals;
    error = {503, "no memory for the response"};
  } else if (error.status == 0 && (out.invalid_status_ || out.head_failed_)) {
    ++(out.invalid_status_ ? stats_->invalid_status : stats_->oversized_heads);
    error = {500, out.invalid_status_ ? "invalid response status" : "response head too large"};
  }
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
vtr::task<void>
connection<Stream, Timers, Handler, Frames>::room_response::send_all(vtr::task<void> handler) {
  const bool running = handler.valid();
  vtr::task<void> call;
  if (running)
    call = c_->started(handler); // to its first wait, or its end
  else
    settle();
  while (running ? !call.done() : !(over_ || failed_)) {
    if (failed_ || (running && !has_news())) {
      io::cancel_source woken;
      const struct idle {
        room_response& out;
        ~idle() { out.idle_ = nullptr; }
      } until_woken{*this};
      idle_ = &woken;
      co_await io::pause_until(*c_->t_, c_->t_->now() + long_wait, woken.token());
      continue;
    }
    send_plan next;
    if (!plan(next))
      continue;
    // A held answer to an earlier request goes in front: send() puts it there, and a table can't.
    for (bool held = next.table && !c_->held_.empty(); next.sends; held = false) {
      vtr::task<bool> sending;
      try {
        sending = held         ? c_->send_held(io::more)
                  : next.table ? c_->send_gather(std::move(next.bytes), next.mode)
                               : c_->send(std::move(next.bytes), next.mode);
      } catch (...) { // no frame for it, so nothing of this has gone
        if (next.head)
          head_sent_ = false;
        fail_all(trouble::memory);
        break;
      }
      bool went = false;
      try {
        went = co_await std::move(sending);
      } catch (...) { // the stream's failure, or no memory in the middle of the send
      }
      if (!went) {
        fail_all(trouble::lost);
        break;
      }
      if (!held)
        break;
    }
    if (!failed_)
      note_sent(next);
  }
  if (running) {
    if (call.handle().promise().failure)
      drop_list(); // its buffers can take the answer to the failure
    co_await finished{call};
  }
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
bool connection<Stream, Timers, Handler, Frames>::room_response::plan(send_plan& next) noexcept {
  next.continues = owes_continue_;
  if (owes_continue_ && !head_sent_) {
    static constexpr std::string_view line = "HTTP/1.1 100 Continue\r\n\r\n";
    next.bytes = this->resp_pool().try_acquire();
    if (next.bytes.tailroom() < line.size()) {
      fail_all(trouble::memory);
      return false;
    }
    std::memcpy(next.bytes.append(line.size()).data(), line.data(), line.size());
    return next.sends = true;
  }
  if (owes_continue_) // never behind the head: the reader waits for the body
    return true;
  if (!news_ && rest_.empty() && rooms_.empty() && !this->finished_)
    return next.sends = true; // a held answer alone: this one's handler has written nothing
  news_ = false;
  text_ = {}; // what it holds goes, and a quiet handler keeps no buffer
  if (!head_sent_ && !this->valid_status()) {
    this->invalid_status_ = true;
    fail_all(trouble::none);
    return false;
  }
  if (!this->started_)
    this->start();
  if (this->head_only_) {
    while (!rooms_.empty())
      (void)rooms_.take();
    rest_.reset();
    this->written_ = put_;
  }
  const bool ending = this->finished_ && !over_;
  next.last_chunk = ending && this->kind_ == body_kind::chunked && !this->head_only_;
  if (!head_sent_ || !rest_.empty() || !rooms_.empty() || next.last_chunk) {
    next.bytes = this->resp_pool().try_acquire();
    if (next.bytes.empty()) {
      fail_all(trouble::memory);
      return false;
    }
    gather_pieces(next);
    if (!put_together(next))
      return false;
    next.sends = true;
  }
  const bool left = !rest_.empty() || !rooms_.empty();
  if (!left && ending && !next.last_chunk)
    next.ends = true;
  const bool asked = flush_to_ > flushed_ && 1 + this->written_ >= flush_from_;
  const io::write_level level = asked                            ? io::flush
                                : left || (ending && !next.ends) ? io::more
                                                                 : io::write;
  next.mode = level;
  if (next.ends && !this->keep())
    next.mode = level | io::end;
  // All has gone already, but the stream may still keep some of it.
  if (!next.sends && (asked || next.mode.ends()) && c_->ending_.may_keep())
    next.sends = true;
  return true;
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
void connection<Stream, Timers, Handler, Frames>::room_response::gather_pieces(
    send_plan& next) noexcept {
  const vtr::lease& front = next.bytes;
  const std::uint32_t most = front.capacity();
  const bool gathers = most >= least_gathering;
  static constexpr std::uint32_t table_room =
      io::gather::header_size + alignof(gathered) + static_cast<std::uint32_t>(sizeof(gathered));
  static_assert(table_room + response::header_room + response_stream::chunk_head < least_gathering);
  next.body_at = next.at = (gathers ? table_room : 0) + (head_sent_ ? 0 : response::header_room) +
                           response_stream::chunk_head;
  next.count = 1;
  next.open = true;
  const std::uint32_t end = most - response_stream::chunk_tail;
  while (next.at < end && next.size < most) {
    if (rest_.empty()) {
      if (rooms_.empty())
        return;
      rest_ = rooms_.take();
    }
    const std::uint32_t size = rest_.size();
    if (gathers && size >= copied_below) {
      if ((next.size != 0 && next.size + size > most) || next.count + 2 > io::gather::max_ranges ||
          (next.long_ones != nullptr && next.long_ones->count == gathered::most))
        return;
      if (next.long_ones == nullptr) {
        std::byte* const behind = front.storage() + io::gather::header_size;
        const std::uintptr_t over = reinterpret_cast<std::uintptr_t>(behind) % alignof(gathered);
        next.long_ones = ::new (behind + (over == 0 ? 0 : alignof(gathered) - over)) gathered;
      }
      next.ranges[next.count++] = {rest_.bytes().data(), size};
      next.open = false;
      next.size += size;
      next.long_ones->slices[next.long_ones->count++] = std::move(rest_);
      continue;
    }
    const std::uint32_t part = std::min(size, std::min(end - next.at, most - next.size));
    if (!next.open) {
      next.ranges[next.count++] = {front.storage() + next.at, 0};
      next.open = true;
    }
    std::memcpy(front.storage() + next.at, rest_.bytes().data(), part);
    next.ranges[next.count - 1].size += part;
    next.at += part;
    next.size += part;
    if (part != size) {
      rest_.trim_front(part);
      return;
    }
    rest_.reset();
  }
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
bool connection<Stream, Timers, Handler, Frames>::room_response::put_together(
    send_plan& next) noexcept {
  vtr::lease& front = next.bytes;
  const auto fails = [&](trouble why) {
    if (next.long_ones != nullptr)
      next.long_ones->~gathered();
    fail_all(why);
    return false;
  };
  if (next.body_at + response_stream::chunk_tail >= front.capacity()) // no place for a byte
    return fails(trouble::memory);
  const auto append = [&](std::uint32_t from) { // what was written behind `at`, from there
    if (!next.open) {
      next.ranges[next.count++] = {front.storage() + from, 0};
      next.open = true;
    }
    next.ranges[next.count - 1].size += next.at - from;
  };
  this->written_ += next.size;
  std::uint32_t begin = next.body_at;
  const bool chunked = this->kind_ == body_kind::chunked && !this->head_only_;
  if (chunked && next.size != 0) {
    char line[response_stream::chunk_head];
    const auto size = static_cast<std::uint32_t>(response_stream::chunk_size_line(next.size, line));
    begin -= size;
    std::memcpy(front.storage() + begin, line, size);
    std::memcpy(front.storage() + next.at, "\r\n", 2);
    next.at += 2;
    append(next.at - 2);
  }
  if (next.last_chunk && rest_.empty() && rooms_.empty()) {
    // The last chunk and the trailers, in the same send when they fit.
    front.set_region(0, next.at);
    if (this->append_last(front)) {
      const std::uint32_t from = std::exchange(next.at, front.size());
      append(from);
      next.ends = true;
    } else if (head_sent_ && next.size == 0) { // longer than a buffer
      return fails(trouble::none);
    }
  }
  if (!head_sent_) {
    char head[response::header_room];
    const std::size_t size =
        c_->format_head_into(head, *this, this->kind_, this->content_length, this->keep());
    if (size > sizeof head) {
      this->head_failed_ = true;
      return fails(trouble::none);
    }
    begin -= static_cast<std::uint32_t>(size);
    std::memcpy(front.storage() + begin, head, size);
    next.head = head_sent_ = true;
  }
  next.ranges[0].data = front.storage() + begin;
  next.ranges[0].size += next.body_at - begin;
  if (next.long_ones == nullptr) {
    front.set_region(begin, next.at - begin);
    return true;
  }
  const std::uint32_t capacity = front.capacity();
  gathered* const all = next.long_ones;
  all->front = front.detach();
  front = vtr::lease(all->front.storage, capacity, &gathered::release, all);
  (void)io::gather::begin(front);
  for (std::uint32_t i = 0; i < next.count; ++i)
    (void)io::gather::add_borrowed(front, {next.ranges[i].data, next.ranges[i].size});
  front.commit(next.at - front.size()); // the bytes stored behind the table
  return next.table = true;
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
void connection<Stream, Timers, Handler, Frames>::room_response::note_sent(
    const send_plan& went) noexcept {
  if (went.continues) {
    owes_continue_ = false;
    rooms_.going();
    return;
  }
  if (!head_sent_)
    return; // a held answer alone
  const std::uint64_t all = 1 + this->written_;
  if (went.mode.level() == io::flush || went.mode.ends()) {
    flushed_ = all;
    flush_from_ = all + 1;
  }
  if (went.ends) {
    over_ = true;
    if (this->content_length != response_stream::unknown_length &&
        this->written_ != this->content_length && !this->head_only_) {
      failed_ = true; // shorter than declared: the connection closes
      this->keep_ = false;
    }
  }
  if (this->head_only_)
    rooms_.close();
  rooms_.going();
}

} // namespace vtr::http
