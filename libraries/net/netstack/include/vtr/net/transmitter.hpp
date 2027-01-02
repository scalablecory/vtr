// A stack's way to its network card: functions that take a `void*`, so that the stack is one type
// for every card. attach_device() (device.hpp) makes them for an io::packet_device; a composition
// root that puts something between its stack and its card writes its own.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vtr/buffer/lease.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/error.hpp>

namespace vtr::net {

// Transmits one frame (the lease's active region), taking ownership. `segment_size`, not 0 only
// for a device with segmentation offload (capabilities().tso_max_frame): the frame is a TCP
// segment to cut into segments of that many payload bytes (io::segmenting_packet_device).
// It gives the stack no frame before it returns, not even one that the machine sends to itself:
// the stack calls it in the middle of a connection's work. A device's driver delivers from its
// poll; what turns a frame round keeps it for the next one.
using transmit_fn = io::result<void> (*)(void* ctx, vtr::lease frame,
                                         std::uint32_t segment_size) noexcept;

// What a card can do besides taking a frame. A table, constant and with static lifetime: a card
// that can do none of it has none.
struct card_calls {
  // io::bounded_packet_device's. `to`: the IPv6 address that the frames are for, where it is known:
  // what never reaches the card (a machine's frames to itself) needs no place there. Else null.
  bool (*has_room)(void* ctx, std::size_t frames, const io::ipv6_address* to) noexcept;
};

// What became of a frame that the stack sent.
enum class handover : std::uint8_t {
  taken,      // with the card, or waiting for its neighbor's address; or dropped as on a cable
  full,       // dropped, for the card has no place: one comes back
  unresolved, // dropped, for too many wait for their neighbors' addresses; the card has places
  broken,     // dropped, for the card threw
};

// Whether the sender of a datagram or a ping hears that it was not sent. What a broken card got
// counts as lost on its way: to send it again is no help.
[[nodiscard]] constexpr bool told_no(handover frame) noexcept {
  return frame == handover::full || frame == handover::unresolved;
}
// What it hears then. Whoever holds all its output back at no_buffer_space (QUIC's driver) is not
// to do so for one neighbor: the card would take the datagrams to others.
[[nodiscard]] constexpr io::error why_not(handover frame) noexcept {
  return frame == handover::unresolved ? io::error::host_unreachable : io::error::no_buffer_space;
}

// Whether TCP takes the segment back and holds all its connections' output for a moment. Not for
// one whose neighbor isn't known: the card would take the others', which a machine that never
// answers must not delay. That segment is lost, and its connection's timer sends it again.
[[nodiscard]] constexpr bool holds_output(handover frame) noexcept {
  return frame == handover::full || frame == handover::broken;
}

// The functions and what they are called with.
struct transmitter {
  transmit_fn fn = nullptr;
  void* ctx = nullptr;
  const card_calls* calls = nullptr; // null: always room
};

} // namespace vtr::net
