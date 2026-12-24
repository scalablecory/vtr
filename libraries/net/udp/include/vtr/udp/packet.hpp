// UDP datagrams between endpoints, for IPv4 (RFC 768) and IPv6 (RFC 8200 8.1) by the same names
// (decision 0240): a whole packet in one call each way, and the header alone for one who keeps
// the rest of the packet elsewhere. The writers' contract is vtr/ip/packet.hpp's.
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <vtr/core/endian.hpp>
#include <vtr/io/address.hpp>
#include <vtr/ip/packet.hpp>
#include <vtr/udp/udp.hpp>

namespace vtr::udp {

// A datagram that came in. The answer to it goes from `to` to `from`.
template <class Endpoint>
struct received {
  Endpoint from, to;
  std::span<const std::byte> payload; // a view into the packet
  // Whether a checksum says that the data is as it was sent. False when nobody checked it here,
  // and, even with verify::yes, when an IPv4 sender made none, which it may (RFC 768).
  bool checked = false;
};

namespace detail {

template <class Endpoint>
std::expected<received<Endpoint>, ip::error>
read(const std::expected<ip::carried<typename Endpoint::address_type>, ip::error>& in,
     ip::verify sums) noexcept {
  if (!in)
    return std::unexpected(in.error());
  const auto bytes = in->bytes;
  if (bytes.size() < header_size)
    return std::unexpected(ip::error::truncated);
  const std::size_t length = load_be16(bytes.data() + 4);
  if (length < header_size || length > bytes.size())
    return std::unexpected(ip::error::bad_length);
  const bool has_sum = load_be16(bytes.data() + 6) != 0;
  // IPv6 has no other sum over the addresses, so it requires this one (RFC 8200 8.1).
  if (!has_sum && std::same_as<Endpoint, io::ipv6_endpoint>)
    return std::unexpected(ip::error::bad_checksum);
  const bool checked = has_sum && sums == ip::verify::yes;
  if (checked &&
      ip::checksum_fold(ip::checksum_add(ip::pseudo_sum(in->from, in->to, ip::proto::udp, length),
                                         bytes.first(length))) != 0)
    return std::unexpected(ip::error::bad_checksum);
  return received<Endpoint>{{in->from, load_be16(bytes.data())},
                            {in->to, load_be16(bytes.data() + 2)},
                            bytes.subspan(header_size, length - header_size),
                            checked};
}

// The header of a datagram of `length` bytes whose data adds up to `data_sum`.
template <class Endpoint>
void put_header(std::byte* out, const Endpoint& from, const Endpoint& to, std::size_t length,
                std::uint32_t data_sum, ip::offload device) noexcept {
  store_be16(out, from.port());
  store_be16(out + 2, to.port());
  store_be16(out + 4, static_cast<std::uint16_t>(length));
  store_be16(out + 6, 0);
  const std::uint32_t pseudo = ip::pseudo_sum(from.address(), to.address(), ip::proto::udp, length);
  if (device == ip::offload::yes) { // it adds the rest and complements
    store_be16(out + 6, static_cast<std::uint16_t>(~ip::checksum_fold(pseudo)));
    return;
  }
  const std::uint32_t head = ip::checksum_add(pseudo, {out, header_size});
  const auto sum = ip::checksum_fold(head + (data_sum & 0xffff) + (data_sum >> 16));
  store_be16(out + 6, sum == 0 ? 0xffff : sum); // zero would say that there is none
}

template <class Endpoint>
void put_header(std::span<std::byte> header, const Endpoint& from, const Endpoint& to,
                std::span<const std::byte> payload, ip::offload device) noexcept {
  put_header(header.data(), from, to, header_size + payload.size(),
             device == ip::offload::yes ? 0 : ip::checksum_add(0, payload), device);
}

template <class Endpoint>
ip::written put_packet(std::span<std::byte> room, const Endpoint& from, const Endpoint& to,
                       std::span<const std::byte> payload, const ip::carriage& how) noexcept {
  using address = typename Endpoint::address_type;
  const auto packet = ip::packet_room<address>(room, header_size + payload.size());
  if (!packet)
    return packet;
  std::byte* const datagram = packet->data() + ip::header_size_for<address>;
  std::uint32_t sum = 0;
  if (how.offload == ip::offload::yes)
    ip::move_to(datagram + header_size, payload);
  else
    sum = ip::checksum_copy(0, datagram + header_size, payload);
  put_header(datagram, from, to, header_size + payload.size(), sum, how.offload);
  ip::write_header(*packet, ip::proto::udp, from.address(), to.address(), how);
  return packet;
}

template <class Endpoint>
ip::written put_headers(std::span<std::byte> room, const Endpoint& from, const Endpoint& to,
                        std::span<const std::byte> payload, const ip::carriage& how) noexcept {
  using address = typename Endpoint::address_type;
  const auto headers = ip::packet_room<address>(room, header_size + payload.size(), payload.size());
  if (!headers)
    return headers;
  put_header(headers->subspan(ip::header_size_for<address>), from, to, payload, how.offload);
  ip::write_header(*headers, ip::proto::udp, from.address(), to.address(), how, payload.size());
  return headers;
}

} // namespace detail

// The datagram in a whole packet. Beside what ip::carried_by refuses: a length that is wrong, a
// checksum that is wrong, and one that is missing over IPv6.
inline std::expected<received<io::ipv4_endpoint>, ip::error> parse(const ip::parsed& outer,
                                                                   ip::verify sums) noexcept {
  return detail::read<io::ipv4_endpoint>(ip::carried_by(outer, ip::proto::udp), sums);
}
inline std::expected<received<io::ipv6_endpoint>, ip::error> parse(const ip::v6::parsed& outer,
                                                                   ip::verify sums) noexcept {
  return detail::read<io::ipv6_endpoint>(ip::carried_by(outer, ip::v6::next::udp), sums);
}

// A whole packet with `payload`.
inline ip::written write_packet(std::span<std::byte> room, io::ipv4_endpoint from,
                                io::ipv4_endpoint to, ip::content payload,
                                const ip::carriage& how = {}) noexcept {
  return detail::put_packet(room, from, to, payload.bytes(), how);
}
inline ip::written write_packet(std::span<std::byte> room, const io::ipv6_endpoint& from,
                                const io::ipv6_endpoint& to, ip::content payload,
                                const ip::carriage& how = {}) noexcept {
  return detail::put_packet(room, from, to, payload.bytes(), how);
}

// What goes before `payload` in its packet, the IP header and the datagram's, 28 bytes or 48, for
// a device that takes a packet in two pieces. The payload is read for its checksum, not copied; it
// does not lie in the bytes that are written, and stays as it is until the packet has left.
inline ip::written write_headers(std::span<std::byte> room, io::ipv4_endpoint from,
                                 io::ipv4_endpoint to, ip::content payload,
                                 const ip::carriage& how = {}) noexcept {
  return detail::put_headers(room, from, to, payload.bytes(), how);
}
inline ip::written write_headers(std::span<std::byte> room, const io::ipv6_endpoint& from,
                                 const io::ipv6_endpoint& to, ip::content payload,
                                 const ip::carriage& how = {}) noexcept {
  return detail::put_headers(room, from, to, payload.bytes(), how);
}

// Writes the header over the first header_size bytes of `datagram`, whose payload is in place.
// `datagram` has at least those bytes, and at most 65535.
inline void finish(std::span<std::byte> datagram, io::ipv4_endpoint from, io::ipv4_endpoint to,
                   ip::offload device = ip::offload::no) noexcept {
  detail::put_header(datagram, from, to, datagram.subspan(header_size), device);
}
inline void finish(std::span<std::byte> datagram, const io::ipv6_endpoint& from,
                   const io::ipv6_endpoint& to, ip::offload device = ip::offload::no) noexcept {
  detail::put_header(datagram, from, to, datagram.subspan(header_size), device);
}

// Writes the header for a `payload` that is kept apart from it, into the first header_size bytes
// of `header`. The payload has at most 65527 bytes.
inline void write_header(std::span<std::byte> header, io::ipv4_endpoint from, io::ipv4_endpoint to,
                         std::span<const std::byte> payload,
                         ip::offload device = ip::offload::no) noexcept {
  detail::put_header(header, from, to, payload, device);
}
inline void write_header(std::span<std::byte> header, const io::ipv6_endpoint& from,
                         const io::ipv6_endpoint& to, std::span<const std::byte> payload,
                         ip::offload device = ip::offload::no) noexcept {
  detail::put_header(header, from, to, payload, device);
}

} // namespace vtr::udp
