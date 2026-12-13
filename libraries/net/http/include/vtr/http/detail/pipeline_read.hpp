// The body side of http::pipelined_client: next_piece(), one piece of the head slot's
// response body per call, for each framing (length, until close, chunked with its
// trailers). Part of pipeline.hpp, which includes it after the class; included first, it
// includes pipeline.hpp, which then finishes this file's definitions.
#pragma once

#include <vtr/http/pipeline.hpp> // IWYU pragma: keep

namespace vtr::http {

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
          const std::span<char> tr(reinterpret_cast<char*>(trailers_.bytes().data()),
                                   trailers_.empty() ? 0 : trailers_.size());
          if (!parse_response_trailers_unfolding(tr, cfg_->lim, head_, err)) {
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
