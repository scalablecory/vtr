// Pings and their answers, and the answer to "who has this address?", as whole packets: IPv4
// (RFC 792) and IPv6 (RFC 4443 4) by the same names. The writers' contract is packet.hpp's. The
// checksum of these messages is always made here, whatever `carriage::offload` says.
#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <vtr/core/endian.hpp>
#include <vtr/io/address.hpp>
#include <vtr/ip/icmp6.hpp>
#include <vtr/ip/packet.hpp>

namespace vtr::ip {

// A ping, or the answer to one.
struct echo {
  bool request = true;
  std::uint16_t id = 0;       // which program asks
  std::uint16_t sequence = 0; // which of its pings
  std::span<const std::byte> data{};
};

// The answer to `asked`, with its numbers and its data (RFC 1122 3.2.2.6).
constexpr echo reply_to(const echo& asked) noexcept {
  return {false, asked.id, asked.sequence, asked.data};
}

namespace detail {

template <class Address>
struct echo_kind { // IPv4
  static constexpr std::uint8_t protocol = proto::icmp, request = icmp::echo_request,
                                reply = icmp::echo_reply;
  static std::uint32_t start(const Address&, const Address&, std::size_t) noexcept { return 0; }
};
template <>
struct echo_kind<io::ipv6_address> {
  static constexpr std::uint8_t protocol = v6::next::icmp6, request = icmp6::type::echo_request,
                                reply = icmp6::type::echo_reply;
  static std::uint32_t start(const io::ipv6_address& from, const io::ipv6_address& to,
                             std::size_t size) noexcept {
    return pseudo_sum(from, to, protocol, size);
  }
};

template <class Address>
std::expected<echo, error> read_echo(const std::expected<carried<Address>, error>& in,
                                     verify sums) noexcept {
  using kind = echo_kind<Address>;
  if (!in)
    return std::unexpected(in.error());
  const auto message = in->bytes;
  if (message.size() < icmp::header_size)
    return std::unexpected(error::truncated);
  if (sums == verify::yes &&
      checksum_fold(checksum_add(kind::start(in->from, in->to, message.size()), message)) != 0)
    return std::unexpected(error::bad_checksum);
  const auto type = std::to_integer<std::uint8_t>(message[0]);
  if (type != kind::request && type != kind::reply)
    return std::unexpected(error::not_an_echo);
  return echo{type == kind::request, load_be16(message.data() + 4), load_be16(message.data() + 6),
              message.subspan(icmp::header_size)};
}

template <class Address>
written put_echo(std::span<std::byte> room, const echo& what, const Address& from,
                 const Address& to, const carriage& how) noexcept {
  using kind = echo_kind<Address>;
  const std::size_t size = icmp::header_size + what.data.size();
  const auto packet = packet_room<Address>(room, size);
  if (!packet)
    return packet;
  std::byte* const message = packet->data() + header_size_for<Address>;
  const std::uint32_t data =
      checksum_copy(kind::start(from, to, size), message + icmp::header_size, what.data);
  message[0] = std::byte{what.request ? kind::request : kind::reply};
  message[1] = message[2] = message[3] = std::byte{0}; // the code, and the sum for now
  store_be16(message + 4, what.id);
  store_be16(message + 6, what.sequence);
  store_be16(message + 2, checksum_fold(checksum_add(data, {message, icmp::header_size})));
  write_header(*packet, kind::protocol, from, to, how);
  return packet;
}

} // namespace detail

// The ping or the answer in a whole packet. Its data is a view into the packet.
inline std::expected<echo, error> parse_echo(const parsed& outer, verify sums) noexcept {
  return detail::read_echo(carried_by(outer, proto::icmp), sums);
}
inline std::expected<echo, error> parse_echo(const v6::parsed& outer, verify sums) noexcept {
  return detail::read_echo(carried_by(outer, v6::next::icmp6), sums);
}

// The ping, or the answer, that an ICMP error is about; nothing if it is about another packet. Of
// the data, `what` quotes as much as whoever reports the error chose to, often none. It is
// for one whose packets go out uncut: of a later piece, data is read as if it were numbers.
inline std::optional<echo> quoted_echo(const icmp::error_info& what) noexcept {
  if (what.protocol != proto::icmp || what.transport.size() < icmp::header_size)
    return {};
  const auto type = std::to_integer<std::uint8_t>(what.transport[0]);
  if (type != icmp::echo_request && type != icmp::echo_reply)
    return {};
  return echo{type == icmp::echo_request, load_be16(what.transport.data() + 4),
              load_be16(what.transport.data() + 6), what.transport.subspan(icmp::header_size)};
}

// A whole packet with `what`.
inline written write_echo(std::span<std::byte> room, const echo& what, io::ipv4_address from,
                          io::ipv4_address to, const carriage& how = {}) noexcept {
  return detail::put_echo(room, what, from, to, how);
}
inline written write_echo(std::span<std::byte> room, const echo& what, const io::ipv6_address& from,
                          const io::ipv6_address& to, const carriage& how = {}) noexcept {
  return detail::put_echo(room, what, from, to, how);
}

namespace icmp6::nd {
// The whole packet that answers `asked`, for the address that it asks for, which the caller has
// found to be its own: `mac` has it. `from` is who asked: ipv6_address::any() is one who wants to
// take the address, and the answer then goes to everybody (RFC 4861 7.2.4). Its hop limit is 255,
// for a neighbour believes no other (7.1.2).
inline written write_reply(std::span<std::byte> room, const neighbor_solicitation& asked,
                           const io::ipv6_address& from, const io::mac_address& mac) noexcept {
  constexpr std::size_t size = 32; // the advertisement (4.4) and one option
  const auto packet = packet_room<io::ipv6_address>(room, size);
  if (!packet)
    return packet;
  const bool nobody = from.is_any();
  const io::ipv6_address me = asked.target; // copies: `room` may hold the question
  const io::ipv6_address to = nobody ? io::ipv6_address::all_nodes() : from;
  const auto message = packet->subspan(v6::header_size);
  (void)write_na(message, me, !nobody, true, mac);
  seal(me, to, message);
  write_header(*packet, v6::next::icmp6, me, to, {.ttl = 255});
  return packet;
}
} // namespace icmp6::nd

} // namespace vtr::ip
