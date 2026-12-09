// I/O objects whose every operation fails at once, for testing that a retry loop suspends
// on failure instead of spinning (a failure is not a timeout). Each counts its calls, so a
// test can bound the attempts made in a span of virtual time.
#pragma once

#include <coroutine>
#include <cstdint>
#include <utility>
#include <vtr/io/concepts.hpp>

namespace vtr::io::testing {

// An awaiter that is ready with `r`.
template <class R>
struct ready {
  R r;
  bool await_ready() const noexcept { return true; }
  void await_suspend(std::coroutine_handle<>) const noexcept {}
  R await_resume() noexcept { return std::move(r); }
};

// A datagram socket that is broken: every receive and send fails with `err`.
struct failing_datagram_socket {
  using endpoint_type = ipv4_endpoint;
  error err = error::io_failure;
  unsigned receives = 0, sends = 0;
  ready<completion<datagram_info<>>> receive_from(vtr::lease l, cancel_token = {}) {
    ++receives;
    return {{std::unexpected(err), std::move(l)}};
  }
  ready<completion<std::size_t>> send_to(vtr::lease l, ipv4_endpoint, cancel_token = {}) {
    ++sends;
    return {{std::unexpected(err), std::move(l)}};
  }
  ipv4_endpoint local_endpoint() const noexcept { return {}; }
};
static_assert(datagram_socket<failing_datagram_socket>);

// A stream that is broken: reads and writes fail with `err`.
struct failing_stream {
  error err = error::io_failure;
  ready<completion<std::size_t>> read(vtr::lease l, cancel_token = {}) {
    return {{std::unexpected(err), std::move(l)}};
  }
  ready<completion<std::size_t>> write(vtr::lease l, cancel_token = {},
                                       write_option = write_option::none) {
    return {{std::unexpected(err), std::move(l)}};
  }
  result<void> shutdown_write() noexcept { return std::unexpected(err); }
  void close() noexcept {}
};
static_assert(byte_stream<failing_stream>);

// A listener whose every accept fails with `err` (exhausted descriptors, no free slot).
struct failing_listener {
  using stream_type = failing_stream;
  using endpoint_type = ipv4_endpoint;
  error err = error::no_buffer_space;
  unsigned accepts = 0;
  ready<result<failing_stream>> accept(cancel_token = {}) {
    ++accepts;
    return {std::unexpected(err)};
  }
  ipv4_endpoint local_endpoint() const noexcept { return {}; }
};
static_assert(stream_listener<failing_listener>);

} // namespace vtr::io::testing
