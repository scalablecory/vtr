// The receive side of http::pipelined_client: read_more(), read_head(), the head slot's
// response head, and next_piece(), one piece of its body per call, for each framing
// (length, until close, chunked with its trailers). Part of pipeline.hpp, which includes
// it after the class; included first, it includes pipeline.hpp, which then finishes this
// file's definitions.
#pragma once

#include <vtr/http/pipeline.hpp> // IWYU pragma: keep

namespace vtr::http {

template <io::byte_stream Stream, io::timer_service Timers, wait_queue Waits,
          std::size_t MaxOutstanding, class Clock, class Frames>
auto pipelined_client<Stream, Timers, Waits, MaxOutstanding, Clock, Frames>::read_more(
    time::instant cap) -> vtr::task<io::result<std::size_t>> {
  if (in_.tailroom() == 0) {
    ++stats_->bad_responses;
    co_return std::unexpected(io::error::message_too_long);
  }
  io::cancel_source src;
  typename Timers::deadline dl(*t_, src, read_deadline(cap));
  auto c = co_await s_->read(std::move(in_), src.token());
  in_ = std::move(c.buffer);
  if (!c.status) {
    if (c.status.error() == io::error::canceled && t_->now() < cap)
      ++stats_->timeouts;
    co_return std::unexpected(c.status.error());
  }
  co_return *c.status;
}

template <io::byte_stream Stream, io::timer_service Timers, wait_queue Waits,
          std::size_t MaxOutstanding, class Clock, class Frames>
bool pipelined_client<Stream, Timers, Waits, MaxOutstanding, Clock, Frames>::parse_head(
    bool head_request) noexcept {
  const alloc::arena::position before = arena_->mark();
  const std::span<char> copy =
      copy_into(*arena_, {reinterpret_cast<const char*>(in_.bytes().data()), parser_.head_size()});
  if (parser_.parse_unfolding(copy, cfg_->lim, head_request, head_, *arena_) !=
      head_state::complete)
    return false;
  // Nobody reads an interim head's fields, and a server may send one after another.
  if (head_.interim() && head_.status != 101)
    arena_->rewind(before);
  return true;
}

template <io::byte_stream Stream, io::timer_service Timers, wait_queue Waits,
          std::size_t MaxOutstanding, class Clock, class Frames>
auto pipelined_client<Stream, Timers, Waits, MaxOutstanding, Clock, Frames>::read_head(
    bool until_continue, time::instant cap, alloc::arena& arena) -> vtr::task<head_result> {
  slot& s = slots_[first_];
  arena_ = &arena;
  if (next_from_) {
    drop_front(next_from_);
    next_from_ = 0;
  }
  trailers_ = {};
  if (in_.empty()) {
    in_ = pool_->try_acquire();
    if (in_.empty()) {
      retire(io::error::no_buffer_space);
      co_return head_result::failed;
    }
  }
  response_started_ = t_->now();
  for (;;) {
    parser_.reset();
    head_.clear();
    for (;;) {
      if (in_.size() > 0)
        stamp_one(s, &request_timing::first_response_byte);
      auto st =
          parser_.locate({reinterpret_cast<char*>(in_.bytes().data()), in_.size()}, cfg_->lim);
      if (st == head_state::complete && !parse_head(s.head_request))
        st = head_state::failed;
      if (st == head_state::complete)
        break;
      if (st == head_state::failed) {
        ++stats_->bad_responses;
        retire(io::error::io_failure);
        co_return head_result::failed;
      }
      auto more = co_await read_more(cap);
      if (!more && more.error() == io::error::canceled && cap != time::instant::max() &&
          t_->now() >= cap && !broken_)
        co_return head_result::timed_out; // the continue wait ran out (bytes kept)
      if (!more || *more == 0) {
        if (more)
          ++stats_->bad_responses;
        retire(more ? io::error::connection_reset : more.error());
        co_return head_result::failed;
      }
    }
    if (head_.interim() && head_.status != 101) {
      ++stats_->interim;
      drop_front(parser_.head_size());
      if (until_continue && head_.status == 100)
        co_return head_result::continued;
      continue;
    }
    body_from_ = parser_.head_size();
    break;
  }
  ++stats_->responses;
  if (head_.status == 101)
    head_.keep_alive = false; // the connection is no longer HTTP/1.1
  if (!head_.keep_alive)
    closing_ = true;
  if (!s.final_seen) {
    s.final_seen = true;
    if (!s.idempotent) {
      --unsafe_;
      notify(); // a writer waiting for this status may start
    }
  }
  if (s.stage == writing) {
    s.early = true;
    ++stats_->early_responses;
  }
  remaining_ = head_.content_length;
  dec_ = {};
  returned_ = chunk_consumed_ = 0;
  rstate_ = head_.body == response_framing::none ? rstate::done : rstate::body;
  if (rstate_ == rstate::done)
    next_from_ = body_from_;
  body_started_ = t_->now();
  co_return head_result::final;
}

template <io::byte_stream Stream, io::timer_service Timers, wait_queue Waits,
          std::size_t MaxOutstanding, class Clock, class Frames>
vtr::task<io::result<std::span<const std::byte>>>
pipelined_client<Stream, Timers, Waits, MaxOutstanding, Clock, Frames>::next_piece(
    time::instant cap) {
  if (rstate_ == rstate::done) {
    finish_response();
    co_return std::span<const std::byte>{};
  }
  if (rstate_ != rstate::body || broken_)
    co_return std::unexpected(broken_ ? err_ : io::error::invalid_argument);
  drop_returned();
  for (;;) {
    const std::size_t avail = in_.size() - body_from_;
    switch (head_.body) {
    case response_framing::length:
      if (avail > 0) {
        const std::size_t n = static_cast<std::size_t>(std::min<std::uint64_t>(avail, remaining_));
        remaining_ -= n;
        returned_ = n;
        if (remaining_ == 0) {
          rstate_ = rstate::done;
          next_from_ = body_from_ + n;
          stamp_one(slots_[first_], &request_timing::last_response_byte, false);
        }
        co_return body_bytes(n);
      }
      break;
    case response_framing::until_close:
      if (avail > 0) {
        returned_ = avail;
        co_return body_bytes(avail);
      }
      break;
    case response_framing::chunked:
      if (avail > 0) {
        auto buf = std::span(reinterpret_cast<char*>(in_.bytes().data()) + body_from_, avail);
        const auto res = dec_.feed(buf, cfg_->lim);
        if (res.failed) {
          ++stats_->bad_responses;
          retire(io::error::io_failure);
          co_return std::unexpected(io::error::io_failure);
        }
        if (res.trailer_size) {
          if (trailers_.empty())
            trailers_ = pool_->try_acquire();
          if (trailers_.empty() || trailers_.tailroom() < res.trailer_size) {
            ++stats_->bad_responses;
            retire(io::error::message_too_long);
            co_return std::unexpected(io::error::message_too_long);
          }
          std::memcpy(trailers_.append(static_cast<std::uint32_t>(res.trailer_size)).data(),
                      buf.data() + res.trailer_from, res.trailer_size);
        }
        if (res.done) {
          parse_error err;
          // Copied into the response's arena, as the head was, then their entries.
          const std::span<char> tr =
              copy_into(*arena_, {reinterpret_cast<const char*>(trailers_.bytes().data()),
                                  trailers_.empty() ? 0 : trailers_.size()});
          trailers_ = {};
          if (!parse_response_trailers_unfolding(tr, cfg_->lim, head_, *arena_, err)) {
            ++stats_->bad_responses;
            retire(io::error::io_failure);
            co_return std::unexpected(io::error::io_failure);
          }
          // The decoded bytes sit at body_from_; the next response starts after the
          // raw bytes consumed (the decoder moved data down within them).
          rstate_ = rstate::done;
          returned_ = 0;
          next_from_ = body_from_ + res.consumed;
          stamp_one(slots_[first_], &request_timing::last_response_byte, false);
          co_return body_bytes(res.produced);
        }
        chunk_consumed_ = res.consumed;
        returned_ = res.produced;
        if (res.produced > 0)
          co_return body_bytes(res.produced);
        drop_returned();
      }
      break;
    case response_framing::none:
      rstate_ = rstate::done;
      finish_response();
      co_return std::span<const std::byte>{};
    }
    auto more = co_await read_more(cap);
    if (!more) {
      retire(more.error());
      co_return std::unexpected(more.error());
    }
    if (*more == 0) {
      if (head_.body == response_framing::until_close) {
        closing_ = true;
        rstate_ = rstate::done;
        next_from_ = in_.size();
        stamp_one(slots_[first_], &request_timing::last_response_byte, false);
        finish_response();
        co_return std::span<const std::byte>{};
      }
      ++stats_->bad_responses;
      retire(io::error::connection_reset);
      co_return std::unexpected(io::error::connection_reset); // the body was cut short
    }
  }
}

} // namespace vtr::http
