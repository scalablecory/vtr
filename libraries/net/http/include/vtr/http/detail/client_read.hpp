// The response side of http::client: receive(), the response head parsed into the
// caller's arena, and read(), one piece of a response body per call, for each framing
// (length, until close, chunked with its trailers). Part of client.hpp, which includes it
// after the class; included first, it includes client.hpp, which then finishes this
// file's definitions.
#pragma once

#include <vtr/http/client.hpp> // IWYU pragma: keep

namespace vtr::http {

template <io::byte_stream Stream, io::timer_service Timers, class Frames>
bool client<Stream, Timers, Frames>::parse_head() noexcept {
  const alloc::arena::position before = arena_->mark();
  const std::span<char> copy = copy_into(*arena_, chars().first(parser_.head_size()));
  if (parser_.parse_unfolding(copy, cfg_->lim, head_request_, head_, *arena_) !=
      head_state::complete)
    return false;
  // Nobody reads an interim head's fields, and a server may send one after another.
  if (head_.interim() && head_.status != 101)
    arena_->rewind(before);
  return true;
}

template <io::byte_stream Stream, io::timer_service Timers, class Frames>
vtr::task<io::result<const response_head*>>
client<Stream, Timers, Frames>::receive(alloc::arena& arena) {
  if (phase_ != phase::response)
    co_return std::unexpected(io::error::invalid_argument);
  arena_ = &arena;
  in_ = pool_->try_acquire();
  if (in_.empty()) {
    fail();
    co_return std::unexpected(io::error::no_buffer_space);
  }
  for (;;) {
    parser_.reset();
    for (;;) {
      auto st = parser_.locate(chars(), cfg_->lim);
      if (st == head_state::complete && !parse_head())
        st = head_state::failed;
      if (st == head_state::complete)
        break;
      if (st == head_state::failed) {
        ++stats_->bad_responses;
        fail();
        co_return std::unexpected(parser_.over_limit() ? io::error::message_too_long
                                                       : io::error::io_failure);
      }
      auto more = co_await read_more();
      if (!more || *more == 0) { // an error, or the stream ended inside the head
        if (more)
          ++stats_->bad_responses;
        fail();
        co_return std::unexpected(more ? io::error::connection_reset : more.error());
      }
    }
    if (head_.interim() && head_.status != 101) {
      ++stats_->interim;
      drop_front(parser_.head_size()); // nothing refers to an interim head
      continue;
    }
    body_from_ = parser_.head_size();
    break;
  }
  ++stats_->responses;
  if (head_.status == 101)
    head_.keep_alive = false; // the connection is no longer HTTP/1.1
  remaining_ = head_.content_length;
  dec_ = {};
  returned_ = 0;
  phase_ = head_.body == response_framing::none ? phase::done : phase::body;
  body_started_ = t_->now();
  co_return &head_;
}

template <io::byte_stream Stream, io::timer_service Timers, class Frames>
vtr::task<io::result<std::span<const std::byte>>> client<Stream, Timers, Frames>::read() {
  if (phase_ == phase::done)
    co_return std::span<const std::byte>{};
  if (phase_ != phase::body)
    co_return std::unexpected(io::error::invalid_argument);
  drop_returned();
  for (;;) {
    const std::size_t avail = in_.size() - body_from_;
    switch (head_.body) {
    case response_framing::length:
      if (avail > 0) {
        const std::size_t n = static_cast<std::size_t>(std::min<std::uint64_t>(avail, remaining_));
        remaining_ -= n;
        returned_ = n;
        if (remaining_ == 0)
          end_body(n);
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
        const auto fed = dec_.feed(buf, cfg_->lim);
        if (fed.failed) {
          ++stats_->bad_responses;
          fail();
          co_return std::unexpected(io::error::io_failure);
        }
        // Trailer bytes come in pieces over several calls: kept in a buffer of their own.
        if (fed.trailer_size) {
          if (trailers_.empty())
            trailers_ = pool_->try_acquire();
          if (trailers_.empty() || trailers_.tailroom() < fed.trailer_size) {
            ++stats_->bad_responses;
            fail();
            co_return std::unexpected(io::error::message_too_long);
          }
          std::memcpy(trailers_.append(static_cast<std::uint32_t>(fed.trailer_size)).data(),
                      buf.data() + fed.trailer_from, fed.trailer_size);
        }
        if (fed.done) {
          parse_error err;
          // Copied into the caller's arena, as the head was (obs-folds unfolded in the
          // copy, RFC 9112 5.2), then their entries.
          const std::span<char> tr =
              copy_into(*arena_, {reinterpret_cast<const char*>(trailers_.bytes().data()),
                                  trailers_.empty() ? 0 : trailers_.size()});
          trailers_ = {};
          if (!parse_response_trailers_unfolding(tr, cfg_->lim, head_, *arena_, err)) {
            ++stats_->bad_responses;
            fail();
            co_return std::unexpected(io::error::io_failure);
          }
          // Extra bytes after the message: the server sent something unasked.
          if (fed.consumed != avail)
            head_.keep_alive = false;
          phase_ = phase::done;
          co_return body_bytes(fed.produced);
        }
        chunk_consumed_ = fed.consumed;
        returned_ = fed.produced;
        if (fed.produced > 0)
          co_return body_bytes(fed.produced);
        drop_returned(); // all of it was framing
      }
      break;
    case response_framing::none:
      phase_ = phase::done;
      co_return std::span<const std::byte>{};
    }
    auto more = co_await read_more();
    if (!more) {
      fail();
      co_return std::unexpected(more.error());
    }
    if (*more == 0) { // end of stream
      if (head_.body == response_framing::until_close) {
        phase_ = phase::done;
        co_return std::span<const std::byte>{};
      }
      ++stats_->bad_responses;
      fail();
      co_return std::unexpected(io::error::connection_reset); // the body was cut short
    }
  }
}

} // namespace vtr::http
