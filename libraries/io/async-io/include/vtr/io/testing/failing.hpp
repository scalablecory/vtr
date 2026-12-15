// I/O objects whose every operation fails at once (streams, listeners, datagram sockets,
// block and packet devices), for testing that a retry loop suspends on failure instead of
// spinning (a failure is not a timeout), and that an adapter (legacy.hpp) gives the old
// form of what they throw. Each counts its calls, so a test can bound the attempts made in
// a span of virtual time.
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
template <class R, bool (*Values)(error) noexcept = is_outcome, raise_fn Raise = &raise_failure>
struct ready_raising {
  R value;
  bool await_ready() const noexcept { return true; }
  void await_suspend(std::coroutine_handle<>) const noexcept {}
  // Throws: what `Raise` throws for a code `Values` refuses, the lease released.
  R await_resume() { return raise_failures(std::move(value), Values, Raise); }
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

// A block device whose every request fails with `err`, thrown as a converted device throws
// it (raise_block_failure: io_failure by default) unless it is a value (canceled,
// no_buffer_space). 64 blocks of 512 bytes. Counts its calls.
struct failing_block_device {
  error err = error::io_failure;
  unsigned reads = 0, writes = 0, flushes = 0;
  block_geometry geometry() const noexcept {
    return {.block_size = 512, .block_count = 64, .max_transfer_blocks = 8};
  }
  ready_raising<completion<std::size_t>, is_outcome, &raise_block_failure>
  read_blocks(std::uint64_t, std::uint32_t, vtr::lease buffer, cancel_token = {}) {
    ++reads;
    return {{std::unexpected(err), std::move(buffer)}};
  }
  ready_raising<completion<std::size_t>, is_outcome, &raise_block_failure>
  write_blocks(std::uint64_t, vtr::lease buffer, cancel_token = {},
               block_write = block_write::none) {
    ++writes;
    return {{std::unexpected(err), std::move(buffer)}};
  }
  ready_raising<outcome<void>, is_outcome, &raise_block_failure> flush(cancel_token = {}) {
    ++flushes;
    return {std::unexpected(err)};
  }
};
static_assert(block_device<failing_block_device>);

// A packet device that is broken: every receive and try_transmit fails with `err`, thrown
// as a converted device throws it (raise_packet_failure: io_failure by default) unless it
// is a value (is_packet_outcome for a receive: canceled, no_buffer_space, message_too_long;
// is_outcome for try_transmit). Counts its calls.
struct failing_packet_device {
  error err = error::io_failure;
  unsigned receives = 0, transmits = 0;
  ready_raising<completion<std::size_t>, is_packet_outcome, &raise_packet_failure>
  receive(vtr::lease buffer, cancel_token = {}) {
    ++receives;
    return {{std::unexpected(err), std::move(buffer)}};
  }
  // Throws: what raise_packet_failure throws for `err`, unless it is no_buffer_space.
  outcome<void> try_transmit(vtr::lease frame) {
    ++transmits;
    frame.reset();
    return transmit_failed(err);
  }
  mac_address mac() const noexcept { return {{0x02, 0, 0, 0, 0, 0x0f}}; }
  packet_capabilities capabilities() const noexcept { return {}; }
};
static_assert(packet_device<failing_packet_device>);

} // namespace vtr::io::testing
