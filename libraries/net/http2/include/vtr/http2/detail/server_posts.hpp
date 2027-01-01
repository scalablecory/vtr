// How server.hpp's server_connection takes what its streaming handlers hand over
// (detail/server_stream.hpp's response_stream): their heads, their pieces, their ends. Part of
// server.hpp, which includes it; included first, it includes server.hpp.
#pragma once

#include <vtr/http2/server.hpp> // IWYU pragma: keep
// Its class first.
#include <vtr/http2/detail/server_stream.hpp>

namespace vtr::http2 {

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
void server_connection<Stream, Timers, Handler, Storage>::took(pulled_state& q,
                                                               bool refused) noexcept {
  q.posting = false;
  q.refused = refused;
  q.posted.reset();
  if (q.writer != nullptr)
    q.writer->request_cancel();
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

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
void server_connection<Stream, Timers, Handler, Storage>::take_posts() noexcept {
  for (auto& c : ctx_) {
    if (c.id == 0 || !c.run.task || c.run.ended)
      continue;
    pulled_state& q = c.body;
    if (q.reset && !c.sent)
      reset_response(c);
    if constexpr (roomy)
      if (take_slices(c))
        continue;
    if (!q.posting)
      continue;
    if (c.sent || c.answered || c.run.orphaned || q.out == nullptr) { // reset, or ended
      took(q, !(q.out != nullptr && q.out->dropped() && q.head_sent));
      continue;
    }
    if (!q.head_sent && !take_head(c))
      continue;
    if (c.resp.size() != 0)
      continue; // the piece before it is still being sent
    const std::size_t n = q.posted.size();
    if (n == 0 && !q.end) { // a flush: the head is out
      took(q, false);
      continue;
    }
    c.resp = std::move(q.posted);
    q.end_after = q.end;
    if (q.end)
      keep_trailers(c);
    c_->set_pending(c.id, n, q.end);
    took(q, false);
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
  pulled_state& q = c.body;
  if (out_.tailroom() < response_room + 64)
    return false; // after the flush
  // A response whose memory holds more (its trailers, or fields past inline_fields) ends in
  // fill_output (write_more), not with its head.
  bool end = q.out->dropped() || (q.end && q.posted.size() == 0 && !q.out->more().holds());
  if constexpr (roomy) {
    if (q.out->dropped())
      q.rooms.close(); // also what was written before the status said that there is no content
    end = end && q.rooms.empty();
  }
  const std::uint64_t* length =
      q.out->content_length != response_stream::unknown_length ? &q.out->content_length : nullptr;
  if (!q.out->valid_status()) {
    ++stats_->invalid_status;
    answer(c.id, 500, &c); // the stream ended: released when its task does
    took(q, true);
    return false;
  }
  if (!write_head(c.id, q.out->status, &c, q.out, length, end)) {
    took(q, true); // answered 500 instead, or reset
    return false;
  }
  q.head_sent = true;
  if (end) {
    response_done(c);
    took(q, false);
    return false;
  }
  return true;
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage>
bool server_connection<Stream, Timers, Handler, Storage>::ends_after(const stream_ctx& c) noexcept {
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
