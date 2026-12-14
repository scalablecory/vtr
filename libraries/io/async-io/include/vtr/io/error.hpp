// I/O error codes and result types (decision 0096: which codes stay values is its item 4).
// The codes are core's `vtr::errc` (vtr/core/failure.hpp), so that a library that does not
// depend on async-io names and throws the same codes (decision 0096 item 9, R1).
#pragma once

#include <cstdint>
#include <expected>
#include <string_view>
#include <vtr/core/failure.hpp>

namespace vtr::io {

using error = vtr::errc;
using vtr::to_string;

template <class T>
using result = std::expected<T, error>;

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
