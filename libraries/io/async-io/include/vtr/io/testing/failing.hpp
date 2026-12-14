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

// An awaiter that is ready with `r`, and throws its code as concepts.hpp says (decision
// 0096) unless `Values` keeps it: the converted operations' form.
template <class R, bool (*Values)(error) noexcept = is_outcome>
struct ready_raising {
  R value;
  bool await_ready() const noexcept { return true; }
  void await_suspend(std::coroutine_handle<>) const noexcept {}
  // Throws: what raise_failure throws for a code `Values` refuses, the lease released.
  R await_resume() { return raise_failures(std::move(value), Values); }
};

// A datagram socket that is broken: every receive and send fails with `err`, thrown
// (io_failure by default) unless is_datagram_outcome keeps it a value (an ICMP-derived
// code, canceled, no_buffer_space). Counts its calls.
struct failing_datagram_socket {
  using endpoint_type = ipv4_endpoint;
  error err = error::io_failure;
  unsigned receives = 0, sends = 0;
  ready_raising<completion<datagram_info<>>, is_datagram_outcome> receive_from(vtr::lease buffer,
                                                                               cancel_token = {}) {
    ++receives;
    return {{std::unexpected(err), std::move(buffer)}};
  }
  ready_raising<completion<std::size_t>, is_datagram_outcome>
  send_to(vtr::lease buffer, ipv4_endpoint, cancel_token = {}) {
    ++sends;
    return {{std::unexpected(err), std::move(buffer)}};
  }
  // Throws: what raise_failure throws for `err` (the socket refuses every TTL).
  void set_ttl(std::uint8_t) { raise_failure(err); }
  ipv4_endpoint local_endpoint() const noexcept { return {}; }
};
static_assert(datagram_socket<failing_datagram_socket>);

// A stream that is broken: reads and writes fail with `err`, thrown (raise_failure's kind:
// io_failure by default) unless it is a value (canceled, no_buffer_space). Counts its calls.
struct failing_stream {
  error err = error::io_failure;
  unsigned reads = 0, writes = 0;
  ready_raising<completion<std::size_t>> read(vtr::lease l, cancel_token = {}) {
    ++reads;
    return {{std::unexpected(err), std::move(l)}};
  }
  ready_raising<completion<std::size_t>> write(vtr::lease l, cancel_token = {},
                                               write_option = write_option::none) {
    ++writes;
    return {{std::unexpected(err), std::move(l)}};
  }
  // Throws: what raise_failure throws for `err`.
  void shutdown_write() { raise_failure(err); }
  void close() noexcept {}
};
static_assert(converted_stream<failing_stream>);

// A listener whose every accept fails with `err` (exhausted descriptors, no free slot): a
// value when is_accept_outcome keeps it (no_buffer_space, the default), else thrown.
struct failing_listener {
  using stream_type = failing_stream;
  using endpoint_type = ipv4_endpoint;
  error err = error::no_buffer_space;
  unsigned accepts = 0;
  ready_raising<outcome<failing_stream>, is_accept_outcome> accept(cancel_token = {}) {
    ++accepts;
    return {std::unexpected(err)};
  }
  ipv4_endpoint local_endpoint() const noexcept { return {}; }
};
static_assert(stream_listener<failing_listener>);

} // namespace vtr::io::testing
