// How server.hpp's server_connection takes what its streaming handlers hand over
// (detail/server_stream.hpp's response_stream): their heads, their pieces, their ends. Part of
// server.hpp, which includes it; included first, it includes server.hpp.
#pragma once

#include <vtr/http2/server.hpp> // IWYU pragma: keep
// Its class first.
#include <vtr/http2/detail/server_stream.hpp>

namespace vtr::http2 {

// A writer's place in its stream's line, in the frame of its post(). The first posts, and is called
// when the loop has taken its piece; when it leaves, however that comes, the next is called.
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
struct server_connection<Stream, Timers, Handler, Storage>::post_place {
  explicit post_place(pulled_state& of) noexcept : stream(&of) {
    post_place** last = &of.line;
    while (*last != nullptr)
      last = &(*last)->next;
    *last = this;
  }
  post_place(const post_place&) = delete;
  post_place& operator=(const post_place&) = delete;
  ~post_place() {
    post_place** at = &stream->line;
    while (*at != this)
      at = &(*at)->next;
    *at = next;
    call_first(*stream);
  }
  [[nodiscard]] bool may_post() const noexcept { return stream->line == this && !stream->posting; }
  static void call_first(pulled_state& of) noexcept {
    if (of.line != nullptr && of.line->waits != nullptr)
      of.line->waits->request_cancel();
  }

  pulled_state* stream;
  post_place* next = nullptr;
  io::cancel_source* waits = nullptr; // its wait, while it waits
};

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
struct server_connection<Stream, Timers, Handler, Storage>::wire_wait {
  explicit wire_wait(told_slots& of) noexcept : told(&of), next(of.flushers) { of.flushers = this; }
  wire_wait(const wire_wait&) = delete;
  wire_wait& operator=(const wire_wait&) = delete;
  ~wire_wait() {
    if (reached)
      return;
    wire_wait** at = &told->flushers;
    while (*at != this)
      at = &(*at)->next;
    *at = next;
  }
  // A write with io::flush has completed: all go on, and none is in the list any more.
  static void call(told_slots& of) noexcept {
    for (wire_wait* each = std::exchange(of.flushers, nullptr); each != nullptr;) {
      wire_wait* const after = each->next; // before the call
      each->reached = true;
      each->waits.request_cancel();
      each = after;
    }
  }

  told_slots* told;
  wire_wait* next;
  io::cancel_source waits;
  bool reached = false;
};

// Whose bytes are in a write under way with io::flush needs no other: nothing is added to a write
// that has begun, so what the loop took by now is in it or before it.
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
vtr::task<bool> server_connection<Stream, Timers, Handler, Storage>::reach_the_wire() {
  if (wake_.over)
    co_return false;
  if (told_.below != told_slots::place::flushing) {
    to_the_wire();
    wake();
  }
  wire_wait place(told_);
  co_await io::pause_until(*t_, t_->now() + cfg_->write_timeout, place.waits.token());
  co_return place.reached;
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
void server_connection<Stream, Timers, Handler, Storage>::took(pulled_state& q,
                                                               bool refused) noexcept {
  q.posting = false;
  ++q.pieces;
  q.refused = refused;
  q.posted.reset();
  post_place::call_first(q);
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
void server_connection<Stream, Timers, Handler, Storage>::mark(stream_ctx& c) noexcept {
  if constexpr (streamed) {
    const auto at = static_cast<std::size_t>(&c - ctx_.begin());
    told_.bits[at / 64] |= std::uint64_t{1} << (at % 64);
  }
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
void server_connection<Stream, Timers, Handler, Storage>::tell(stream_ctx& c) noexcept {
  mark(c);
  wake();
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
void server_connection<Stream, Timers, Handler, Storage>::shut_writer(stream_ctx& c) noexcept {
  pulled_state& q = c.body;
  q.held = false;
  bool whole = false; // a response without a body, whose head has gone: nothing was lost
  if (q.out != nullptr) {
    whole = q.out->dropped() && q.head_sent;
    q.out->pending_.reset();
    q.out->text_ = {};
    if (!whole && !q.end_after)
      q.out->failed_ = true;
  }
  if constexpr (roomy)
    q.rooms.close();
  if (c.sent || c.run.orphaned)
    c.resp.reset(); // the rest of a piece that a reset cut: the slot may stay until the close
  if (q.posting)
    took(q, !whole);
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
void server_connection<Stream, Timers, Handler, Storage>::reset_response(stream_ctx& c) noexcept {
  c_->reset(c.id, error_code::internal_error);
  c_->set_pending(c.id, 0, false);
  c.resp.reset();
  if constexpr (roomy)
    c.body.rooms.close();
  c.request_done = true;
  c.sent = wake_.outlived = true;
}

// What handlers write with io::more goes together for as long as each round of the ready tasks
// brings more of it. The wait ends with the first round that brings nothing, with most_rounds, with
// a full buffer (left_), and at once when something else is to go (hurry). When no task is ready it
// does not begin: nobody is there to bring more before the core sleeps. What fills packets on its
// own (passed_on) goes before the round, and the layer below keeps its tail for what comes.
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
bool server_connection<Stream, Timers, Handler, Storage>::another_round() noexcept {
  if constexpr (takes_rounds) {
    if (left_ || told_.hurry || told_.rounds == most_rounds || !told_.gathers || !t_->has_ready())
      return false;
    told_.gathers = false;
    ++told_.rounds;
    return true;
  }
  return false;
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
void server_connection<Stream, Timers, Handler, Storage>::take_posts() noexcept {
  for (std::size_t word = 0; word < std::size(told_.bits); ++word)
    for (std::uint64_t bits = std::exchange(told_.bits[word], 0); bits != 0; bits &= bits - 1)
      take_post(ctx_.begin()[word * 64 + static_cast<std::size_t>(std::countr_zero(bits))]);
}

// The head first, then the piece that a writer waits for, then what is held; each of the last two
// only when `resp` is empty (fill_output marks the stream again when it has sent that).
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
void server_connection<Stream, Timers, Handler, Storage>::take_post(stream_ctx& c) noexcept {
  if (c.id == 0 || !c.run.task || c.run.ended)
    return;
  pulled_state& body = c.body;
  if (body.reset && !c.sent)
    reset_response(c);
  if (c.sent || c.answered || c.run.orphaned || body.out == nullptr || body.answer != 0) {
    shut_writer(c); // reset, ended, or to be answered otherwise when its handler has returned
    return;
  }
  if constexpr (roomy)
    if (take_slices(c))
      return;
  while (body.posting || body.held) {
    if (!body.head_sent && !take_head(c))
      return;
    if (c.resp.size() != 0)
      return; // the piece before it is still being sent
    if (body.posting && body.posted.size() == 0 && !body.end) { // a flush: the head is out
      took(body, false);
      continue;
    }
    if (body.posting) {
      // A full buffer is posted by a write, whatever its level; any other by a flush or the end.
      if (body.end || body.posted.tailroom() != 0)
        hurry();
      else
        told_.gathers = true;
      c.resp = std::move(body.posted);
      body.end_after = body.end;
      if (body.end)
        keep_trailers(c);
      c_->set_pending(c.id, c.resp.size(), body.end);
      took(body, false);
      return;
    }
    body.held = false;
    told_.gathers = true;
    if (body.out->pending_.size() != 0) {
      c.resp = std::move(body.out->pending_);
      c_->set_pending(c.id, c.resp.size(), false);
    }
  }
}

// Its body all posted, what the writer's memory holds (its trailers, the fields past
// inline_fields the head was written from) goes with the stream, for fill_output to send
// the trailers last (write_more) and release with it.
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
void server_connection<Stream, Timers, Handler, Storage>::keep_trailers(stream_ctx& c) noexcept {
  if (c.body.out->more().holds())
    c.more = std::move(c.body.out->more());
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
bool server_connection<Stream, Timers, Handler, Storage>::take_head(stream_ctx& c) noexcept {
  pulled_state& body = c.body;
  response_stream& out = *body.out;
  if (out_.tailroom() < response_room + 64) {
    left_ = true;
    mark(c); // after the flush
    return false;
  }
  // A response whose memory holds more (its trailers, or fields past inline_fields) ends in
  // fill_output (write_more), not with its head.
  const bool nothing = body.posting && body.end && body.posted.size() == 0 && !out.more().holds();
  const bool bodiless = out.dropped();
  bool end = bodiless || nothing;
  if constexpr (roomy) {
    if (bodiless)
      body.rooms.close(); // what was written goes nowhere (text: shut_writer, in the next turn)
    end = end && body.rooms.empty();
  }
  const std::uint64_t* length =
      out.content_length != response_stream::unknown_length ? &out.content_length : nullptr;
  if (!out.valid_status()) {
    ++stats_->invalid_status;
    answer(c.id, 500, &c); // the stream ended: released when its task does
    shut_writer(c);
    return false;
  }
  if (!write_head(c.id, out.status, &c, body.out, length, end)) {
    shut_writer(c); // answered 500 instead, or reset
    return false;
  }
  body.head_sent = true;
  out.bodiless_ = bodiless; // whatever `status` is set to now
  if (told_.ends != time::instant{}) [[unlikely]]
    told_.ends = t_->now() + cfg_->write_timeout;
  if (end) {
    response_done(c);
    body.held = false;
    if (body.posting)
      took(body, false);
    return false;
  }
  return true;
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
bool server_connection<Stream, Timers, Handler, Storage>::ends_after(const stream_ctx& c) noexcept {
  if constexpr (streamed)
    if (c.answered) // a refusal's page, whole in `resp` and `more`
      return true;
  if constexpr (roomy)
    if (!c.body.rooms.empty())
      return false;
  if constexpr (streaming)
    return c.body.end_after;
  else if constexpr (mixed)
    return !streams_out(c) || c.body.end_after;
  else
    return true;
}

} // namespace vtr::http2
