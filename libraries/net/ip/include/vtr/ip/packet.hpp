// Whole packets, IPv4 and IPv6 by the same names (decision 0240): what a packet carries, for
// the parsers of the transports, and a header around what they write.
//
// The writers' contract, here and in udp, tcp and ethernet. `room` is the limit: pass
// `room.first(mtu)`. The result is the part of `room` that was filled, or why there is none, and
// then `room` is unchanged. The data may lie in `room` already, anywhere: it is moved before
// anything is written over it. So an answer can be written over its question, and views into
// the question are then no longer valid.
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <span>
#include <string_view>
#include <vtr/io/address.hpp>
#include <vtr/ip/error.hpp>
#include <vtr/ip/ipv4.hpp>
#include <vtr/ip/ipv6.hpp>

namespace vtr::ip {

// The data of a packet to write, made from bytes or from text. Borrowed until the call returns.
class content {
public:
  constexpr content() noexcept = default;
  template <class T>
    requires std::convertible_to<const T&, std::span<const std::byte>> ||
             std::convertible_to<const T&, std::string_view>
  content(const T& from) noexcept { // NOLINT(google-explicit-constructor)
    if constexpr (std::convertible_to<const T&, std::span<const std::byte>>)
      bytes_ = from;
    else
      bytes_ = std::as_bytes(std::span(std::string_view(from)));
  }
  [[nodiscard]] std::span<const std::byte> bytes() const noexcept { return bytes_; }

private:
  std::span<const std::byte> bytes_;
};

// What a writer would otherwise choose in silence. An IPv4 packet that may not be cut needs no
// identification of its own (RFC 6864 4.1); give one with `dont_fragment` false.
struct carriage {
  // IPv6: the traffic class. tcp::write_packet sets the two low bits, the marks by which routers
  // say that they are full (RFC 3168 5), from its segment, and keeps the upper six.
  std::uint8_t tos = 0;
  std::uint8_t ttl = 64;                 // IPv6: the hop limit
  std::uint16_t id = 0;                  // IPv4 only
  bool dont_fragment = true;             // IPv4 only; nobody but the sender cuts IPv6
  std::uint32_t flow_label = 0;          // IPv6 only, 20 bits; 0: none (RFC 6437 2)
  ip::offload offload = ip::offload::no; // for TCP and UDP
};

// --- for the parsers of the transports --------------------------------------------------------

// What a whole packet carries for one protocol.
template <class Address>
struct carried {
  Address from, to;
  std::span<const std::byte> bytes; // the transport's header and data
  std::uint8_t tos = 0;             // IPv6: the traffic class
};

// What `outer` carries for `protocol`; refuses a fragment, another protocol, and options that
// change the way of the packet or cannot be read.
inline std::expected<carried<io::ipv4_address>, error> carried_by(const parsed& outer,
                                                                  std::uint8_t protocol) noexcept {
  if (outer.h.is_fragment())
    return std::unexpected(error::fragment);
  if (outer.h.protocol != protocol)
    return std::unexpected(error::other_protocol);
  const options_verdict options = check_options(outer.options);
  if (options != options_verdict::ok)
    return std::unexpected(options == options_verdict::malformed ? error::bad_options
                                                                 : error::source_route);
  return carried<io::ipv4_address>{outer.h.source, outer.h.destination, outer.payload, outer.h.tos};
}
// The same for IPv6, behind the extension headers. One who has to report a header that is not
// understood (RFC 4443 3.4) calls v6::walk, which says where it is.
inline std::expected<carried<io::ipv6_address>, error> carried_by(const v6::parsed& outer,
                                                                  std::uint8_t protocol) noexcept {
  std::uint8_t found = outer.h.next_header;
  std::span<const std::byte> bytes = outer.payload;
  v6::chain_error stop;
  if (const auto inside = v6::walk(outer, &stop)) {
    if (inside->protocol == v6::next::fragment)
      return std::unexpected(error::fragment);
    found = inside->protocol;
    bytes = inside->upper;
  } else if (stop.code != v6::param::unrecognized_next_header) {
    return std::unexpected(error::bad_options);
  } else {
    // A protocol that walk does not know. The error points to its number, the first byte of the
    // last extension header, if there is one; walk has checked them all up to that one's end.
    while (stop.pointer >= v6::header_size + (outer.payload.size() - bytes.size())) {
      const bool piece = found == v6::next::fragment; // whose second byte is no length
      const std::size_t size = piece ? 8 : 8 + 8 * std::to_integer<std::size_t>(bytes[1]);
      found = std::to_integer<std::uint8_t>(bytes[0]);
      bytes = bytes.subspan(size);
    }
  }
  if (found == v6::next::hop_by_hop) // which stands first or nowhere
    return std::unexpected(error::bad_options);
  if (found != protocol)
    return std::unexpected(error::other_protocol);
  return carried<io::ipv6_address>{outer.h.source, outer.h.destination, bytes,
                                   outer.h.traffic_class};
}

// The sum over the addresses, the protocol and the length that TCP, UDP and ICMPv6 start with.
inline std::uint32_t pseudo_sum(io::ipv4_address from, io::ipv4_address to, std::uint8_t protocol,
                                std::size_t length) noexcept {
  return pseudo_header_sum(from, to, protocol, static_cast<std::uint16_t>(length));
}
inline std::uint32_t pseudo_sum(const io::ipv6_address& from, const io::ipv6_address& to,
                                std::uint8_t protocol, std::size_t length) noexcept {
  return v6::pseudo_header_sum(from, to, protocol, static_cast<std::uint32_t>(length));
}

// --- for the writers of the transports --------------------------------------------------------

template <class Address>
inline constexpr std::size_t header_size_for =
    std::same_as<Address, io::ipv4_address> ? header_size : v6::header_size;

// The packet in `room` that carries `size` bytes behind a header for `Address`. The caller puts
// them there, at header_size_for<Address>, and then calls write_header. With `apart`, the last so
// many of the bytes are kept elsewhere, and neither need room nor are in the result.
template <class Address>
written packet_room(std::span<std::byte> room, std::size_t size, std::size_t apart = 0) noexcept {
  constexpr std::size_t head = header_size_for<Address>;
  // The length field counts the header in IPv4, and only what follows it in IPv6.
  constexpr std::size_t most = 65535 - (std::same_as<Address, io::ipv4_address> ? head : 0);
  if (size > most)
    return std::unexpected(error::too_long);
  const std::size_t here = head + size - apart;
  if (room.size() < here)
    return std::unexpected(error::no_room);
  return room.first(here);
}

// The header at the start of `packet`, which packet_room gave, for `apart` bytes more than it has.
inline void write_header(std::span<std::byte> packet, std::uint8_t protocol, io::ipv4_address from,
                         io::ipv4_address to, const carriage& how, std::size_t apart = 0) noexcept {
  write(packet, {.tos = how.tos,
                 .total_length = static_cast<std::uint16_t>(packet.size() + apart),
                 .id = how.id,
                 .dont_fragment = how.dont_fragment,
                 .ttl = how.ttl,
                 .protocol = protocol,
                 .source = from,
                 .destination = to});
}
inline void write_header(std::span<std::byte> packet, std::uint8_t protocol,
                         const io::ipv6_address& from, const io::ipv6_address& to,
                         const carriage& how, std::size_t apart = 0) noexcept {
  const std::size_t size = packet.size() + apart - v6::header_size;
  v6::write(packet, {.traffic_class = how.tos,
                     .flow_label = how.flow_label,
                     .payload_length = static_cast<std::uint16_t>(size),
                     .next_header = protocol,
                     .hop_limit = how.ttl,
                     .source = from,
                     .destination = to});
}

// Copies `from` to `out`, which may overlap it.
inline void move_to(std::byte* out, std::span<const std::byte> from) noexcept {
  if (!from.empty() && out != from.data()) // memmove takes no null pointer
    std::memmove(out, from.data(), from.size());
}
// The same, and then checksum_add over the copy. One loop that does both is not clearly faster
// (decision 0240).
inline std::uint32_t checksum_copy(std::uint32_t sum, std::byte* out,
                                   std::span<const std::byte> from) noexcept {
  move_to(out, from);
  return checksum_add(sum, {out, from.size()});
}

// --- any protocol -----------------------------------------------------------------------------

// A whole packet around `message`, which has its own header and checksum.
inline written write_packet(std::span<std::byte> room, std::uint8_t protocol, content message,
                            io::ipv4_address from, io::ipv4_address to,
                            const carriage& how = {}) noexcept {
  const auto packet = packet_room<io::ipv4_address>(room, message.bytes().size());
  if (packet) {
    move_to(packet->data() + header_size, message.bytes());
    write_header(*packet, protocol, from, to, how);
  }
  return packet;
}
inline written write_packet(std::span<std::byte> room, std::uint8_t protocol, content message,
                            const io::ipv6_address& from, const io::ipv6_address& to,
                            const carriage& how = {}) noexcept {
  const auto packet = packet_room<io::ipv6_address>(room, message.bytes().size());
  if (packet) {
    move_to(packet->data() + v6::header_size, message.bytes());
    write_header(*packet, protocol, from, to, how);
  }
  return packet;
}

} // namespace vtr::ip
