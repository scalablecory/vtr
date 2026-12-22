// I/O error codes, the value form of an operation's outcome, and how an I/O failure is
// thrown (decision 0096: which codes stay values is its item 4; concepts.hpp says, concept
// by concept, which operation keeps which). The codes are core's `vtr::errc`
// (vtr/core/failure.hpp), so that a library that does not depend on async-io names and
// throws the same codes (decision 0096 item 9, R1).
#pragma once

#include <cstdint>
#include <expected>
#include <string_view>
#include <vtr/core/failure.hpp>

namespace vtr::io {

using error = vtr::errc;
using vtr::to_string;

// What an operation returns besides its result: only the codes that are values for it
// (decision 0096 item 12). Every operation keeps `canceled` and `no_buffer_space` (item
// 4.5 and 4.4); concepts.hpp names the codes each operation adds. Every other failure is
// thrown.
template <class T>
using outcome = std::expected<T, error>;

// The same type under its old name: an implementation or caller not yet converted to
// decision 0096 still returns its failures in it. Item 12 renames each use to `outcome` as
// its library converts, so a remaining `result` is a site not converted.
template <class T>
using result = std::expected<T, error>;

// Whether `code` stays a value in every operation's outcome: cancellation (item 4.5) and
// exhaustion (item 4.4 as decision 0124 amends it: out of memory, answered at once by the
// caller, never waited out).
constexpr bool is_outcome(error code) noexcept {
  return code == error::canceled || code == error::no_buffer_space;
}

// The codes a datagram socket's receive and send keep as values besides those: what ICMP
// reports for an earlier datagram, or a route that is missing now. An off-path sender can
// forge the ICMP error, so it is input a peer sends at line rate (item 4.3), and a
// datagram that found no route is one exchange of a retrying loop (item 4.2).
constexpr bool is_datagram_outcome(error code) noexcept {
  return is_outcome(code) || code == error::connection_refused || code == error::host_unreachable ||
         code == error::network_unreachable;
}

// The codes a listener's accept keeps as values besides those: the listener's end, which
// ends an accept loop as end of stream ends a read (item 4.2), and a connection the peer
// gave up before it was taken (decision 0096's reading R3: a refused accept is a value).
constexpr bool is_accept_outcome(error code) noexcept {
  return is_outcome(code) || code == error::closed || code == error::connection_aborted ||
         code == error::connection_reset;
}

// Throws the kind decision 0096 item 10 gives `code`, for an implementation that holds a code (from
// the kernel, a device or its own state) and found it is not a value for the operation. Out of line
// and cold, as `vtr::raise` is. Throws: `connection_failure` for connection_reset,
// connection_refused, connection_aborted, timed_out, network_unreachable and host_unreachable;
// `state_conflict` for closed, not_connected, already_connected, address_in_use, exists, not_empty,
// read_only, not_found and canceled (a coroutine that must produce a result and was canceled by
// someone else: item 16); `invalid_argument` for invalid_argument, unsupported, message_too_long,
// address_unavailable and out_of_range; `out_of_space` for no_space and no_buffer_space (exhaustion
// where the operation keeps no value for it); `malformed_data` for malformed; `protocol_failure`
// for protocol_violation; `authentication_failure` for authentication; `io_failure` for io_failure
// and any value outside the enum.
[[noreturn, gnu::cold, gnu::noinline]] inline void raise_failure(error code) {
  switch (code) {
  case error::connection_reset:
  case error::connection_refused:
  case error::connection_aborted:
  case error::timed_out:
  case error::network_unreachable:
  case error::host_unreachable:
    vtr::raise<vtr::connection_failure>(code);
  case error::canceled:
  case error::closed:
  case error::not_connected:
  case error::already_connected:
  case error::address_in_use:
  case error::exists:
  case error::not_empty:
  case error::read_only:
  case error::not_found:
    vtr::raise<vtr::state_conflict>(code);
  case error::invalid_argument:
  case error::unsupported:
  case error::message_too_long:
  case error::address_unavailable:
  case error::out_of_range:
    vtr::raise<vtr::invalid_argument>(code);
  case error::no_space:
  case error::no_buffer_space:
    vtr::raise<vtr::out_of_space>(code);
  case error::malformed:
    vtr::raise<vtr::malformed_data>(code);
  case error::protocol_violation:
    vtr::raise<vtr::protocol_failure>(code);
  case error::authentication:
    vtr::raise<vtr::authentication_failure>(code);
  case error::io_failure:
    break;
  }
  vtr::raise<vtr::io_failure>(code);
}

// What an accept loop does after an accept that returned no stream. A failure is not a
// timeout: retrying a resource failure at once spins a single core, so it backs off. That
// includes no_buffer_space: no request waits for a buffer (decision 0124 item 3), but an
// accept has no peer to answer yet, so the loop pauses rather than spin. What reaches it
// is a kernel's ENOMEM or ENOBUFS, a full submission queue that could not be drained, and
// (until io_uring's operation table grows) a table with no free slot; EMFILE and ENFILE
// back off as well. For a converted listener the codes are its values
// (is_accept_outcome); a thrown failure backs off, as `back_off` here does.
enum class accept_action : std::uint8_t {
  stop,      // stopping, or the listener is closed: every later accept fails too
  retry_now, // a peer aborted before its connection was taken; the next one may be fine
  back_off   // a resource (descriptors, slots, buffers) or the device failed: wait, retry
};
constexpr accept_action after_failed_accept(error code) noexcept {
  switch (code) {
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
