// A listener for the HTTP server whose connections are io_uring sockets under decision
// 0054's stream contract (uring::tcp_exchange_stream, receiving through a buffer ring),
// seen by the server as byte streams through io::stream_as_byte_stream: the server on the
// new contract through the adapter, its code unchanged. Used by hello_exchange.cpp and the
// uring server benchmark. Hosted only.
#pragma once

#include <utility>
#include <vtr/coro/task.hpp>
#include <vtr/io/legacy.hpp>
#include <vtr/io/stream_adapters.hpp>
#include <vtr/uring/exchange.hpp>

namespace vtr::http::examples {

// An io::stream_listener: accepts on a uring::tcp_listener and makes each accepted socket a
// tcp_exchange_stream over `buffers`, adapted to a byte stream. The buffer ring must outlive
// every accepted stream.
class exchange_listener {
public:
  using stream_type = io::stream_as_byte_stream<uring::tcp_exchange_stream>;
  using endpoint_type = io::ipv4_endpoint;

  exchange_listener(uring::tcp_listener inner, uring::buffer_ring& buffers) noexcept
      : inner_(std::move(inner)), buffers_(&buffers) {}

  // The inner listener's accept, its stream made an exchange stream when it resumes.
  class accept_awaiter {
  public:
    accept_awaiter(uring::tcp_listener& inner, io::cancel_token token,
                   uring::buffer_ring& buffers) noexcept
        : inner_(inner.accept(token)), buffers_(&buffers) {}
    bool await_ready() noexcept { return inner_.await_ready(); }
    template <class H>
    auto await_suspend(H awaiting) noexcept {
      return inner_.await_suspend(awaiting);
    }
    // Throws: what the inner accept throws; std::bad_alloc for the stream's state.
    io::outcome<stream_type> await_resume() {
      io::outcome<uring::tcp_stream> got = inner_.await_resume();
      if (!got)
        return std::unexpected(got.error());
      return stream_type(uring::tcp_exchange_stream(std::move(*got), *buffers_));
    }

  private:
    decltype(std::declval<uring::tcp_listener&>().accept()) inner_;
    uring::buffer_ring* buffers_;
  };

  // accept's values are the inner listener's (io::is_accept_outcome).
  accept_awaiter accept(io::cancel_token token = {}) noexcept { return {inner_, token, *buffers_}; }
  [[nodiscard]] endpoint_type local_endpoint() const noexcept { return inner_.local_endpoint(); }
  void close() noexcept { inner_.close(); }

private:
  uring::tcp_listener inner_;
  uring::buffer_ring* buffers_; // where every accepted stream receives
};
static_assert(io::stream_listener<exchange_listener>);

// The same in the old form the server takes (io::legacy_listener).
using legacy_exchange_listener = io::legacy_listener<exchange_listener>;

} // namespace vtr::http::examples
