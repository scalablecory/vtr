// Packet-device helpers shared by the packet_device concept (concepts.hpp) and its
// implementations: the frame length every implementation's try_transmit accepts, the codes
// a receive keeps as values, and how a packet device's failures throw (decision 0096).
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/io/completion.hpp>
#include <vtr/io/error.hpp>

namespace vtr::io {

inline constexpr std::size_t ethernet_header_bytes = 14; // destination, source, EtherType
inline constexpr std::size_t vlan_tag_bytes = 4;         // IEEE 802.1Q: TPID and TCI

// Whether `frame` carries a VLAN tag after its addresses: TPID 0x8100 (IEEE 802.1Q) or
// 0x88a8 (802.1ad, the outer tag of a stacked pair).
constexpr bool vlan_tagged(std::span<const std::byte> frame) noexcept {
  if (frame.size() < ethernet_header_bytes + vlan_tag_bytes)
    return false;
  const auto tpid = static_cast<std::uint16_t>((std::to_integer<unsigned>(frame[12]) << 8) |
                                               std::to_integer<unsigned>(frame[13]));
  return tpid == 0x8100 || tpid == 0x88a8;
}

// The longest frame (Ethernet header included, no FCS) a device of `mtu` payload bytes
// carries: the header and the MTU, and a VLAN tag besides when `frame` has one (IEEE 802.3
// 3.5: a tagged frame's payload is still at most the MTU).
constexpr std::size_t max_frame_bytes(std::uint16_t mtu,
                                      std::span<const std::byte> frame) noexcept {
  return std::size_t{mtu} + ethernet_header_bytes + (vlan_tagged(frame) ? vlan_tag_bytes : 0);
}

// Whether try_transmit takes `frame` by length: not empty, and at most max_frame_bytes. A
// device refuses one that fails it with invalid_argument (concepts.hpp's packet_device).
constexpr bool frame_fits(std::uint16_t mtu, std::span<const std::byte> frame) noexcept {
  return !frame.empty() && frame.size() <= max_frame_bytes(mtu, frame);
}

// The codes a packet device's receive keeps as values besides is_outcome's: a frame longer
// than the caller's lease, dropped and reported (message_too_long). The peer chooses the
// frame's length, so it is input a peer sends at line rate (item 4.3).
constexpr bool is_packet_outcome(error code) noexcept {
  return is_outcome(code) || code == error::message_too_long;
}

// Throws the kind a packet device's failure is (concepts.hpp's packet_device: item 10's
// kinds, read for a device). A device stopped by its owner (closed) and an operation
// canceled by someone else keep raise_failure's state_conflict; a frame the device cannot
// carry or segment is invalid_argument (R10), whatever code the driver held for it. Every
// other code is the device failing: a broken ring, a device that set its reset-needed
// status, link loss that ended a transfer, a USB function that went away
// (not_connected), a transfer that timed out (timed_out); each throws io_failure with its
// code, where raise_failure would give a connection's kinds.
// Throws: `state_conflict` (closed, canceled), `invalid_argument` with the code
// invalid_argument (for invalid_argument, message_too_long, unsupported), `out_of_space`
// (no_space, no_buffer_space), `io_failure` with the code for every other one.
[[noreturn, gnu::cold, gnu::noinline]] inline void raise_packet_failure(error code) {
  switch (code) {
  case error::closed:
  case error::canceled:
  case error::no_space:
  case error::no_buffer_space:
    raise_failure(code);
  case error::invalid_argument:
  case error::message_too_long:
  case error::unsupported:
    vtr::raise<vtr::invalid_argument>(error::invalid_argument);
  default:
    vtr::raise<vtr::io_failure>(code);
  }
}

// The part of a packet device's slot_awaiter policy (slot_awaiter.hpp) that makes its
// receive throw: message_too_long stays a value (is_packet_outcome), and the rest throw
// through raise_packet_failure. A device's receive policy derives from it.
struct packet_failures {
  static constexpr bool outcome(error code) noexcept { return code == error::message_too_long; }
  [[noreturn]] static void raise(error code) { raise_packet_failure(code); }
};

// A packet device's receive awaiter's last step, for one that holds its completion itself
// rather than in a slot_awaiter: `done` if its status is a result or a value
// (is_packet_outcome). Throws: what raise_packet_failure throws for any other code, the
// lease released first.
inline completion<std::size_t> packet_received(completion<std::size_t>&& done) {
  return raise_failures(std::move(done), &is_packet_outcome, &raise_packet_failure);
}

// try_transmit's refusal: `code` if it is a value (no_buffer_space). Throws: what
// raise_packet_failure throws for any other code. The caller released the lease.
inline outcome<void> transmit_failed(error code) {
  return raise_failures(outcome<void>{std::unexpected(code)}, &is_outcome, &raise_packet_failure);
}

} // namespace vtr::io
