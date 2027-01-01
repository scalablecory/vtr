// A stack's way to its network card: functions that take a `void*`, so that the stack is one type
// for every card. attach_device() (device.hpp) makes them for an io::packet_device; a composition
// root that puts something between its stack and its card writes its own.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vtr/buffer/lease.hpp>
#include <vtr/io/error.hpp>

namespace vtr::net {

// Transmits one frame (the lease's active region), taking ownership. `segment_size`, not 0 only
// for a device with segmentation offload (capabilities().tso_max_frame): the frame is a TCP
// segment to cut into segments of that many payload bytes (io::segmenting_packet_device).
using transmit_fn = io::result<void> (*)(void* ctx, vtr::lease frame,
                                         std::uint32_t segment_size) noexcept;

// What a card can do besides taking a frame. A table, constant and with static lifetime: a card
// that can do none of it has none.
struct card_calls {
  // io::bounded_packet_device's.
  bool (*has_room)(void* ctx, std::size_t frames) noexcept;
};

// The functions and what they are called with.
struct transmitter {
  transmit_fn fn = nullptr;
  void* ctx = nullptr;
  const card_calls* calls = nullptr; // null: always room
};

} // namespace vtr::net
