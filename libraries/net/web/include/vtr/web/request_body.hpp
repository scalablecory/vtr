// The handler parameters that ask for the request body: `body_bytes`, the whole body read
// into the request's arena before the handler is called, and `body_reader&`, for a
// coroutine handler that reads the body as it arrives. A route with either is a body
// route, so the table's router is http's pulling handler; a route with neither reads no
// body, and the `http::request` a handler binds has an empty body whichever routes stand
// beside it (bind.hpp).
#pragma once

#include <cstddef>
#include <span>
#include <vtr/coro/task.hpp>
#include <vtr/http/handler.hpp>
#include <vtr/io/error.hpp>

namespace vtr::web {

// The whole request body as a handler parameter (`web::body_bytes body`, or
// `const web::body_bytes&`): the bytes are in the request's arena and live as long as the
// request. The router reads the body before the handler is called; a body over the
// server's `max_body` or the route's `json_limit`, or one the arena cannot hold, is 413.
// A body parameter is for a POST, PUT or PATCH route; at most one per handler.
struct body_bytes {
  std::span<const std::byte> bytes{}; // the body; empty when the request has none
  [[nodiscard]] constexpr const std::byte* data() const noexcept { return bytes.data(); }
  [[nodiscard]] constexpr std::size_t size() const noexcept { return bytes.size(); }
  [[nodiscard]] constexpr bool empty() const noexcept { return bytes.empty(); }
};

// A coroutine handler's body parameter (`web::body_reader& body`): the request body as it
// arrives, read through `co_await body.read()`. Each read gives the next borrowed piece,
// an empty piece at the end of the body (or at once when the request has none), or a
// value error; an error ends the body for good, and the server answers it with its own
// status, whatever the handler wrote. `canceled` is the server's stop, and the one error that the
// handler answers itself: what it returns or writes after it is sent (a 503, say). The reader is
// made by the router for the request and must outlive the handler's reads.
class body_reader {
public:
  using for_one_core = void; // it reads from the connection
  using piece = vtr::io::result<std::span<const std::byte>>;

  // For the router only: reads from the server's body stream (`nullptr` when the request
  // has no body); the stream must outlive the reader and its reads.
  explicit body_reader(vtr::http::body_stream* stream) noexcept : stream_(stream) {}

  // The next piece (empty at the end), or the body's error.
  vtr::task<piece> read() {
    if (stream_ == nullptr)
      co_return std::span<const std::byte>{};
    auto got = co_await stream_->read();
    co_return got;
  }

private:
  vtr::http::body_stream* stream_; // the server's; null when the request has no body
};

} // namespace vtr::web
