// I/O error codes and result types (decision 0004).
#pragma once

#include <cstdint>
#include <expected>
#include <string_view>

namespace vtr::io {

enum class error : std::uint8_t {
  canceled = 1,     // cancellation was requested and the operation stopped
  connection_reset, // peer aborted (RST, ECONNRESET, EPIPE)
  connection_refused,
  connection_aborted,
  timed_out,
  not_connected,
  already_connected,
  address_in_use,
  address_unavailable,
  network_unreachable,
  host_unreachable,
  no_buffer_space, // a bounded resource (slots, queue, pool) is exhausted
  message_too_long,
  invalid_argument,
  closed, // the object was closed locally
  unsupported,
  io_failure, // device or kernel failure without a more specific code
};

template <class T>
using result = std::expected<T, error>;

constexpr std::string_view to_string(error e) noexcept {
  switch (e) {
  case error::canceled:
    return "canceled";
  case error::connection_reset:
    return "connection reset";
  case error::connection_refused:
    return "connection refused";
  case error::connection_aborted:
    return "connection aborted";
  case error::timed_out:
    return "timed out";
  case error::not_connected:
    return "not connected";
  case error::already_connected:
    return "already connected";
  case error::address_in_use:
    return "address in use";
  case error::address_unavailable:
    return "address unavailable";
  case error::network_unreachable:
    return "network unreachable";
  case error::host_unreachable:
    return "host unreachable";
  case error::no_buffer_space:
    return "no buffer space";
  case error::message_too_long:
    return "message too long";
  case error::invalid_argument:
    return "invalid argument";
  case error::closed:
    return "closed";
  case error::unsupported:
    return "unsupported";
  case error::io_failure:
    return "I/O failure";
  }
  return "unknown";
}

} // namespace vtr::io
