// I/O error codes and result types (decision 0096: which codes stay values is its item 4).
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

// What an accept loop does after a failed accept. A failure is not a timeout: retrying a
// resource failure at once spins a single core, so it backs off.
enum class accept_action : std::uint8_t {
  stop,      // stopping, or the listener is closed: every later accept fails too
  retry_now, // a peer aborted before its connection was taken; the next one may be fine
  back_off   // a resource (descriptors, slots, buffers) or the device failed: wait, retry
};
constexpr accept_action after_failed_accept(error e) noexcept {
  switch (e) {
  case error::canceled:
  case error::closed:
    return accept_action::stop;
  case error::connection_aborted:
  case error::connection_reset:
    return accept_action::retry_now;
  default:
    return accept_action::back_off;
  }
}

} // namespace vtr::io
