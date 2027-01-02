// How a connection sends what its handler writes in rooms (detail/server_rooms.hpp): one coroutine
// that starts the handler, sends, and waits for more. Part of server.hpp, which includes it.
//
// A send is one buffer from the response pool, its front, with the head (the first time), the
// chunk's size line, and the short slices copied behind it. Long slices go from where they lie,
// through a gather table in that buffer, which holds them until the stream is done with the send:
//
//   | table | the slices' leases | room for the head | size line | short slices ... | chunk's end |
//
// At most a buffer's worth goes at once, so a slow client has write_timeout for each, and for an
// answer to an earlier request that was held for this one.
//
// Nothing of a send is refused behind the head: the writes are this coroutine's own, without a
// frame for each, and when the pool has no buffer for a front, a slice goes without one, its size
// line from static text. So an answer that has begun needs no memory beside what its handler has.
// A stream whose writes have frames of their own (TLS) can refuse one: the answer is then a 503
// when nothing of it had gone, and is cut when something had, or when a held answer went with it.
#pragma once

#include <bit>
#include <optional>
#include <vtr/core/failure.hpp>
#include <vtr/http/server.hpp> // IWYU pragma: keep
// Its class first.
#include <vtr/http/detail/server_rooms.hpp>

namespace vtr::http {

// The long slices of one send, in the front's buffer behind the table. They and that buffer are
// let go together, when the table's lease goes: a send whose coroutine is destroyed keeps them
// for as long as the system reads them. (On a stream without a gathering write the slices are
// lent one by one, and such a send gives them back at once.)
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
  vtr::lease bytes; // the front; the table's lease when `table`; the slice when there is no front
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
  // While it goes. `by_range`: the ranges go in a write each, one without an address being the
  // first `size` bytes of `bytes`, a slice of which `left` more stay for the next send.
  enum class way : std::uint8_t { bytes, slice, owned, table };
  vtr::lease now; // what the stream has next, or has left of it
  io::write_mode now_mode = io::more;
  way how = way::bytes;
  bool by_range = false;
  bool begun = false;  // the front or the table has been given to `now`
  bool alone = false;  // `now` is a held answer to an earlier request, and nothing of this one
  bool renews = false; // `now` has a write_timeout of its own
  bool made = false;   // a write with bytes of this send was made, or a held answer is in it
  std::uint32_t at_range = 0;
  std::uint32_t left = 0;

  // Memory that is only read, as a stream's write takes it.
  static vtr::lease borrowed(const std::byte* data, std::size_t size) noexcept {
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
    vtr::lease of = vtr::lease::borrow({const_cast<std::byte*>(data), size});
    of.commit(size);
    return of;
  }
  void add(std::string_view text) noexcept {
    ranges[count++] = {reinterpret_cast<const std::byte*>(text.data()), text.size()};
  }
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
  // was given before; else a reset, as start() has said.
  if (!out.head_sent_)
    ending_.whole();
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
    sending_ = next.sends;
    if (next.sends) {
      std::optional<send_limit> limit;
      const under_way now(*c_);
      bool went = true, refused = false;
      try {
        while (went && next_write(next)) {
          if (!limit || std::exchange(next.renews, false))
            limit.emplace(*c_, next.alone ? io::more : next.mode);
          if constexpr (io::gather_write_stream<Stream>) {
            if (next.how == send_plan::way::table) {
              auto op = c_->s_->write_gather(std::move(next.now), limit->token(), next.now_mode);
              next.made = true;
              auto c = co_await std::move(op);
              went = took(next, c);
              continue;
            }
          }
          if constexpr (io::owned_write_stream<Stream>) {
            if (next.how == send_plan::way::owned) {
              auto op = c_->s_->write_owned(std::move(next.now), limit->token(), next.now_mode);
              next.made = true;
              auto c = co_await std::move(op);
              went = took(next, c);
              continue;
            }
          }
          auto op = c_->s_->write(std::move(next.now), limit->token(), next.now_mode);
          next.made = !next.alone;
          auto c = co_await std::move(op);
          went = took(next, c);
        }
      } catch (const vtr::out_of_space&) { // or a frame of the write's own was refused
        went = false;
        refused = !next.made && !next.alone && !head_gone_;
      } catch (...) { // the stream's failure
        went = false;
      }
      if (refused)
        head_sent_ = false; // nothing of the answer went
      if (!c_->ending_.sent(went))
        fail_all(refused ? trouble::memory : trouble::lost);
    }
    sending_ = false;
    if (!failed_)
      note_sent(next);
  }
  if (running) {
    if (call.handle().promise().failure)
      drop_list(); // its buffers can take the answer to the failure
    co_await finished{call};
  }
}

// The writes of a send, in order: an answer to an earlier request that was held for this one, and
// then the front, the table, or each range. What a write left is written first.
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
bool connection<Stream, Timers, Handler, Frames>::room_response::next_write(
    send_plan& next) noexcept {
  using way = typename send_plan::way;
  if (next.now.size() != 0)
    return true;
  next.now_mode = io::more;
  if (!c_->held_.empty()) {
    vtr::lease& held = c_->held_;
    if (next.table || next.by_range || held.tailroom() < next.bytes.size()) {
      next.now = std::move(held);
      next.how = way::bytes;
      return next.alone = true;
    }
    next.made = true;
    if (next.bytes.size() != 0)
      std::memcpy(held.append(next.bytes.size()).data(), next.bytes.bytes().data(),
                  next.bytes.size());
    next.bytes = std::move(held);
  }
  if (std::exchange(next.alone, false))
    next.renews = true;
  if (next.by_range) {
    const auto skip = [&] { // the front's own range is empty when it holds nothing
      while (next.at_range < next.count && next.ranges[next.at_range].size == 0)
        ++next.at_range;
    };
    skip();
    if (next.at_range == next.count)
      return false;
    const io::gather_range& range = next.ranges[next.at_range++];
    next.how = range.data == nullptr ? way::slice : way::bytes;
    if (next.how == way::slice) {
      next.now = std::move(next.bytes);
      next.now.trim_back(next.left);
    } else {
      next.now = send_plan::borrowed(range.data, range.size);
    }
    skip();
    if (next.at_range == next.count)
      next.now_mode = next.mode;
    return true;
  }
  if (next.begun)
    return false;
  next.begun = true;
  next.now = std::move(next.bytes);
  next.now_mode = next.mode;
  // A stream may keep an owned buffer until the client has acknowledged it: not the pool's last,
  // which the handler's next room needs sooner.
  next.how = next.table ? way::table : pool_is_empty() ? way::bytes : way::owned;
  return true;
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
bool connection<Stream, Timers, Handler, Frames>::room_response::took(
    send_plan& next, io::completion<std::size_t>& write) noexcept {
  using way = typename send_plan::way;
  if (!write.status.has_value())
    return false;
  const std::size_t size = *write.status;
  vtr::lease now = std::move(write.buffer);
  if (io::owned_write_stream<Stream> && next.how == way::owned)
    return true;
  if (now.size() == 0) // a mode alone
    return true;
  if (size == 0)
    return false;
  if (next.how == way::table) {
    io::gather::advance(now, size);
    if (io::gather::remaining(now) != 0)
      next.now = std::move(now);
    return true;
  }
  now.trim_front(size);
  if (now.size() != 0) {
    next.now = std::move(now);
  } else if (next.how == way::slice) {
    now.set_region(now.offset(), next.left);
    next.bytes = std::move(now);
  }
  return true;
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
bool connection<Stream, Timers, Handler, Frames>::room_response::plan(send_plan& next) noexcept {
  next.continues = owes_continue_;
  if (owes_continue_ && !head_sent_) {
    next.add("HTTP/1.1 100 Continue\r\n\r\n");
    return next.by_range = next.sends = true;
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
    if (!pool_is_empty())
      next.bytes = this->resp_pool().try_acquire();
    if (!next.bytes.empty()) {
      gather_pieces(next);
      if (!put_together(next))
        return false;
    } else if (!head_sent_ || !without_front(next)) {
      fail_all(trouble::memory);
      return false;
    }
    next.sends = true;
  }
  const bool left = next.left != 0 || !rest_.empty() || !rooms_.empty();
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
  const bool any = !rest_.empty() || !rooms_.empty(); // else trailers may have the whole buffer
  next.body_at = next.at = (gathers && any ? table_room : 0) +
                           (head_sent_ ? 0 : response::header_room) +
                           (any ? response_stream::chunk_head : 0);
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
  front.commit(next.at - front.size());             // the bytes stored behind the table
  next.by_range = !io::gather_write_stream<Stream>; // the lease keeps what the ranges name
  return next.table = true;
}

// A chunk's size line is one hex digit and zeros, both static text: the slice's first bytes, as
// many as the digit at the front of its size says, are a chunk, and the next send has the rest.
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
bool connection<Stream, Timers, Handler, Frames>::room_response::without_front(
    send_plan& next) noexcept {
  static constexpr std::string_view digits = "0123456789abcdef", zeros = "0000000\r\n";
  next.by_range = true;
  if (rest_.empty() && !rooms_.empty())
    rest_ = rooms_.take();
  if (rest_.empty()) { // the last chunk
    if (!this->trailers().empty())
      return false;
    next.add("0\r\n\r\n");
    return next.ends = true;
  }
  const std::uint32_t all = rest_.size();
  next.size = all;
  const bool chunked = this->kind_ == body_kind::chunked;
  if (chunked) {
    const int behind = (std::bit_width(all) - 1) / 4; // digits behind the first
    const std::uint32_t digit = all >> 4 * behind;
    next.size = digit << 4 * behind;
    next.add(digits.substr(digit, 1));
    next.add(zeros.substr(static_cast<std::size_t>(7 - behind)));
  }
  next.ranges[next.count++] = {nullptr, next.size};
  if (chunked)
    next.add("\r\n");
  next.left = all - next.size;
  next.bytes = std::move(rest_);
  this->written_ += next.size;
  return true;
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
void connection<Stream, Timers, Handler, Frames>::room_response::note_sent(
    send_plan& went) noexcept {
  if (rooms_.held() == 0) // who waits for this send's end has no buffer to wait for
    rooms_.call_next();   // (it looks when this coroutine waits again)
  if (went.continues) {
    owes_continue_ = false;
    rooms_.look_again(); // what is written stays as due as it was
    return;
  }
  if (!head_sent_)
    return; // a held answer alone
  head_gone_ = true;
  if (went.left != 0)
    rest_ = std::move(went.bytes);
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
    } else {
      c_->ending_.whole();
    }
  }
  if (this->head_only_)
    rooms_.close();
  rooms_.going();
}

} // namespace vtr::http
