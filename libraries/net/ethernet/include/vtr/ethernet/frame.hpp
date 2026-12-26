// Whole Ethernet frames, by the writers' contract of vtr/ip/packet.hpp (decision 0240). A frame is
// filled up with zeros to the 60 bytes that the shortest one has (IEEE 802.3 3.2.8; the device
// adds the 4 bytes of the check sequence), so that nothing of the buffer's past goes out.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <optional>
#include <span>
#include <vtr/core/endian.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/ethernet/ethernet.hpp>
#include <vtr/ip/error.hpp>
#include <vtr/ip/packet.hpp>

namespace vtr::ethernet {

inline constexpr std::size_t min_frame = 60;
inline constexpr std::size_t tag_size = 4;

// The tag of a virtual LAN (IEEE 802.1Q), which says whose a frame is on a shared cable.
struct vlan_tag {
  std::uint16_t id = 0;       // 1 to 4094; 0: none, only the priority counts
  std::uint8_t priority = 0;  // 0 to 7, 7 the most urgent
  bool drop_eligible = false; // to be dropped first where there are too many
  friend bool operator==(const vlan_tag&, const vlan_tag&) = default;
};

// Where the packet of a frame in `room` goes. What is written there needs no copy.
inline std::span<std::byte> payload_of(std::span<std::byte> room) noexcept {
  return room.subspan(std::min(header_size, room.size()));
}

namespace detail {
inline ip::written put_frame(std::span<std::byte> room, const header& head, const vlan_tag* tag,
                             std::span<const std::byte> data) noexcept {
  const std::size_t front = header_size + (tag != nullptr ? tag_size : 0);
  if (data.size() > room.size())
    return std::unexpected(ip::error::no_room);
  const std::size_t used = front + data.size(), size = std::max(used, min_frame);
  if (size > room.size())
    return std::unexpected(ip::error::no_room);
  ip::move_to(room.data() + front, data);
  std::memset(room.data() + used, 0, size - used);
  if (tag != nullptr) {
    write(room, {head.destination, head.source, type_vlan});
    store_be16(room.data() + header_size,
               static_cast<std::uint16_t>(tag->priority << 13 | (tag->drop_eligible ? 0x1000 : 0) |
                                          tag->id));
    store_be16(room.data() + header_size + 2, head.type);
  } else {
    write(room, head);
  }
  return room.first(size);
}
} // namespace detail

// A frame around `data`. `room` is the limit: 1514 bytes for the usual packets of 1500.
inline ip::written write_frame(std::span<std::byte> room, const header& head,
                               ip::content data) noexcept {
  return detail::put_frame(room, head, nullptr, data.bytes());
}
// The same with a tag, for which 4 bytes more are needed. Panics on a tag out of range.
inline ip::written write_frame(std::span<std::byte> room, const header& head, const vlan_tag& tag,
                               ip::content data) noexcept {
  VTR_ASSERT(tag.id < 4095 && tag.priority < 8);
  return detail::put_frame(room, head, &tag, data.bytes());
}

// What a tagged frame carries.
struct tagged {
  vlan_tag tag;
  std::uint16_t type = 0; // of the payload; type_vlan if there is another tag
  std::span<const std::byte> payload;
};
// The tag of a whole frame whose header says type_vlan; nothing if it has none, or is cut off.
inline std::optional<tagged> parse_tag(std::span<const std::byte> frame) noexcept {
  if (frame.size() < header_size + tag_size || load_be16(frame.data() + 12) != type_vlan)
    return std::nullopt;
  const std::uint16_t control = load_be16(frame.data() + header_size);
  return tagged{{.id = static_cast<std::uint16_t>(control & 0xfff),
                 .priority = static_cast<std::uint8_t>(control >> 13),
                 .drop_eligible = (control & 0x1000) != 0},
                load_be16(frame.data() + header_size + 2),
                frame.subspan(header_size + tag_size)};
}

// A whole frame with an ARP packet to `to`.
inline ip::written write_arp_frame(std::span<std::byte> room, const io::mac_address& to,
                                   const arp_packet& arp) noexcept {
  if (room.size() < min_frame)
    return std::unexpected(ip::error::no_room);
  std::memset(room.data(), 0, min_frame);
  write(room, {to, arp.sender_mac, type_arp});
  write_arp(room.subspan(header_size), arp);
  return room.first(min_frame);
}
// The frame that answers the question `asked`, which was for an address of ours: it is at `mine`.
// To write it over the question, give the whole buffer as `room`: a TAP device or a driver may
// give out a question of 42 bytes, and the answer has min_frame.
inline ip::written write_arp_reply(std::span<std::byte> room, const arp_packet& asked,
                                   const io::mac_address& mine) noexcept {
  return write_arp_frame(room, asked.sender_mac,
                         {arp_op::reply, mine, asked.target_ip, asked.sender_mac, asked.sender_ip});
}

} // namespace vtr::ethernet
