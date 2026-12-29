// What a connection without TLS begins with, on a server with web::h2 (vtr/web/h2.hpp): a client
// that knows that HTTP/2 is spoken here begins with that version's own 24 bytes (RFC 9113 3.3 and
// 3.4), every other one with a request of HTTP/1.1. The bytes that are read to see it are given to
// the connection that serves it as the first that it reads.
#pragma once

#include <algorithm>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <type_traits>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/http2/frame.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/web/detail/serving.hpp>

namespace vtr::web::detail {

// An operation of a stream that may have its result before it begins, and does not begin then.
// `Make` begins the stream's own, with a lease and a token.
template <class Make>
class maybe_begun {
  using below = std::invoke_result_t<Make&, vtr::lease, io::cancel_token>;

public:
  using result = decltype(std::declval<below&>().await_resume());

  maybe_begun() = default;
  maybe_begun(const maybe_begun&) = delete;
  maybe_begun& operator=(const maybe_begun&) = delete;

  // One of the two, once and before it is awaited.
  void begin(Make& make, vtr::lease&& bytes, io::cancel_token stop) {
    below_.emplace(begun{make, bytes, stop});
  }
  void is_done(result&& with) { done_.emplace(std::move(with)); }

  bool await_ready() { return !below_ || below_->await_ready(); }
  decltype(auto) await_suspend(std::coroutine_handle<> waiter) {
    return below_->await_suspend(waiter);
  }
  result await_resume() { return below_ ? below_->await_resume() : std::move(*done_); }

private:
  // Becomes the operation in its place: it need not move.
  struct begun {
    Make& make;
    vtr::lease& bytes;
    io::cancel_token stop;
    operator below() { return make(std::move(bytes), stop); }
  };
  std::optional<below> below_;
  std::optional<result> done_;
};

// A stream (`Below` in the form of io::legacy_stream) of which `first` has been read already.
template <class Below>
class begun_stream : public Below {
  template <class Make>
  struct first_or_next : maybe_begun<Make> {
    first_or_next(vtr::lease& first, vtr::lease room, io::cancel_token stop, Make make) {
      if (first.empty()) {
        this->begin(make, std::move(room), stop);
        return;
      }
      const std::uint32_t size = std::min(first.size(), room.tailroom());
      std::memcpy(room.append(size).data(), first.bytes().data(), size);
      first.trim_front(size);
      if (first.size() == 0)
        first.reset();
      this->is_done({std::size_t{size}, std::move(room)});
    }
  };

public:
  begun_stream(Below&& stream, vtr::lease first) noexcept
      : Below(std::move(stream)), first_(std::move(first)) {}

  auto read(vtr::lease room, io::cancel_token stop = {}) {
    auto make = [this](vtr::lease it, io::cancel_token end) {
      return this->Below::read(std::move(it), end);
    };
    return first_or_next<decltype(make)>(first_, std::move(room), stop, make);
  }

private:
  vtr::lease first_;
};

enum class begins_with : std::uint8_t {
  nothing, // it went, was too slow, or the server ends
  http1,
  http2,
};
struct first_bytes {
  begins_with what = begins_with::nothing;
  vtr::lease bytes{}; // empty also for http1 when there was no buffer: its connection says so
  [[nodiscard]] bool is_http1() const noexcept { return what == begins_with::http1; }
  [[nodiscard]] bool is_http2() const noexcept { return what == begins_with::http2; }
};

// Reads until it is known. A client has `times::silence` for the first byte, and the time of a
// request's head for the others.
template <class Stream>
vtr::task<first_bytes> look_at_first(Stream& stream, exec::executor& loop, serving& all) {
  vtr::lease got = all.requests.try_acquire();
  if (got.empty())
    co_return first_bytes{.what = begins_with::http1};
  time::instant until = loop.now() + all.config.idle_timeout;
  while (true) {
    const bool is_first = got.size() == 0;
    io::linked_cancel_source end(all.ending.token());
    const exec::executor::deadline limit(loop, end.source(), until);
    auto read = co_await stream.read(std::move(got), end.token());
    if (!read.status || *read.status == 0)
      co_return first_bytes{};
    got = std::move(read.buffer);
    if (is_first)
      until = loop.now() + all.config.head_timeout;
    const std::size_t size = std::min<std::size_t>(got.size(), http2::client_preface.size());
    if (std::memcmp(got.bytes().data(), http2::client_preface.data(), size) != 0)
      co_return first_bytes{.what = begins_with::http1, .bytes = std::move(got)};
    if (size == http2::client_preface.size())
      co_return first_bytes{.what = begins_with::http2, .bytes = std::move(got)};
  }
}

} // namespace vtr::web::detail
