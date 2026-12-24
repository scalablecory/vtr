// TCP segments in whole packets, for IPv4 and IPv6 by the same names (decision 0240). The
// writers' contract is vtr/ip/packet.hpp's. The two ECN bits of the IP header (RFC 3168 5) belong
// to the segment: parse fills `segment::ecn` from them and write_packet puts it there, so a
// connection's marks need nothing from the program.
#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <vtr/core/endian.hpp>
#include <vtr/io/address.hpp>
#include <vtr/ip/packet.hpp>
#include <vtr/tcp/tcp.hpp>

namespace vtr::tcp {
inline namespace VTR_TCP_ABI {

// A segment that came in. An answer to it goes from `to` to `from`.
template <class Endpoint>
struct received {
  Endpoint from, to;
  tcp::segment segment; // its payload is a view into the packet
};

namespace detail {

template <class Endpoint>
std::expected<received<Endpoint>, ip::error>
read(const std::expected<ip::carried<typename Endpoint::address_type>, ip::error>& in,
     ip::verify sums) noexcept {
  if (!in)
    return std::unexpected(in.error());
  if (in->bytes.size() < header_size)
    return std::unexpected(ip::error::truncated);
  if (sums == ip::verify::yes &&
      ip::checksum_fold(ip::checksum_add(
          ip::pseudo_sum(in->from, in->to, ip::proto::tcp, in->bytes.size()), in->bytes)) != 0)
    return std::unexpected(ip::error::bad_checksum);
  auto segment = parse(in->bytes, {}, {}, false);
  if (!segment)
    return std::unexpected(ip::error::bad_header_length);
#if VTR_TCP_ECN
  segment->ecn = in->tos & 3;
#endif
  return received<Endpoint>{
      {in->from, segment->source_port}, {in->to, segment->destination_port}, *segment};
}

// Everything but the data, which is in place in `packet` and adds up to `data_sum`.
template <class Endpoint>
void put_headers(std::span<std::byte> packet, segment out, std::uint32_t data_sum,
                 const Endpoint& from, const Endpoint& to, ip::carriage how) noexcept {
  const auto bytes = packet.subspan(ip::header_size_for<typename Endpoint::address_type>);
  const std::size_t head = header_length(out);
  out.source_port = from.port();
  out.destination_port = to.port();
  write(bytes.first(head), out, {}, {}, true); // the sum is made here, for either family
  store_be16(bytes.data() + 16, 0);
  const std::uint32_t pseudo =
      ip::pseudo_sum(from.address(), to.address(), ip::proto::tcp, bytes.size());
  if (how.offload == ip::offload::yes) // the device adds the rest and complements
    store_be16(bytes.data() + 16, static_cast<std::uint16_t>(~ip::checksum_fold(pseudo)));
  else
    store_be16(bytes.data() + 16, ip::checksum_fold(ip::checksum_add(pseudo, bytes.first(head)) +
                                                    (data_sum & 0xffff) + (data_sum >> 16)));
  how.tos &= 0xfc;
#if VTR_TCP_ECN
  how.tos |= out.ecn & 3;
#endif
  ip::write_header(packet, ip::proto::tcp, from.address(), to.address(), how);
}

template <class Endpoint>
ip::written put_segment(std::span<std::byte> room, const segment& out, const Endpoint& from,
                        const Endpoint& to, const ip::carriage& how) noexcept {
  using address = typename Endpoint::address_type;
  const std::size_t head = header_length(out);
  const auto packet = ip::packet_room<address>(room, head + out.payload.size());
  if (!packet)
    return packet;
  std::byte* const data = packet->data() + ip::header_size_for<address> + head;
  std::uint32_t sum = 0;
  if (how.offload == ip::offload::yes)
    ip::move_to(data, out.payload);
  else
    sum = ip::checksum_copy(0, data, out.payload);
  put_headers(*packet, out, sum, from, to, how);
  return packet;
}

template <class Endpoint>
ip::written put_output(std::span<std::byte> room, const connection& connection, const outgoing& out,
                       const Endpoint& from, const Endpoint& to, const ip::carriage& how) noexcept {
  using address = typename Endpoint::address_type;
  const std::size_t head = header_length(out.seg);
  const auto packet = ip::packet_room<address>(room, head + out.payload_length);
  if (!packet)
    return packet;
  const auto data = packet->subspan(ip::header_size_for<address> + head);
  connection.copy_payload(out, data);
  put_headers(*packet, out.seg, how.offload == ip::offload::yes ? 0 : ip::checksum_add(0, data),
              from, to, how);
  return packet;
}

} // namespace detail

// The segment in a whole packet.
inline std::expected<received<io::ipv4_endpoint>, ip::error> parse(const ip::parsed& outer,
                                                                   ip::verify sums) noexcept {
  return detail::read<io::ipv4_endpoint>(ip::carried_by(outer, ip::proto::tcp), sums);
}
inline std::expected<received<io::ipv6_endpoint>, ip::error> parse(const ip::v6::parsed& outer,
                                                                   ip::verify sums) noexcept {
  return detail::read<io::ipv6_endpoint>(ip::carried_by(outer, ip::v6::next::tcp), sums);
}

// A whole packet with `out` and its payload. The ports are those of `from` and `to`.
inline ip::written write_packet(std::span<std::byte> room, const segment& out,
                                io::ipv4_endpoint from, io::ipv4_endpoint to,
                                const ip::carriage& how = {}) noexcept {
  return detail::put_segment(room, out, from, to, how);
}
inline ip::written write_packet(std::span<std::byte> room, const segment& out,
                                const io::ipv6_endpoint& from, const io::ipv6_endpoint& to,
                                const ip::carriage& how = {}) noexcept {
  return detail::put_segment(room, out, from, to, how);
}
// A whole packet with what `connection` gave as `out`, before the next call to it. If there is no
// room for it, connection::not_sent takes it back.
inline ip::written write_packet(std::span<std::byte> room, const connection& connection,
                                const outgoing& out, io::ipv4_endpoint from, io::ipv4_endpoint to,
                                const ip::carriage& how = {}) noexcept {
  return detail::put_output(room, connection, out, from, to, how);
}
inline ip::written write_packet(std::span<std::byte> room, const connection& connection,
                                const outgoing& out, const io::ipv6_endpoint& from,
                                const io::ipv6_endpoint& to,
                                const ip::carriage& how = {}) noexcept {
  return detail::put_output(room, connection, out, from, to, how);
}

// The reset for a segment that belongs to no connection here, which tells its sender to stop
// (RFC 9293 3.10.7.1); nothing for a reset, which is never answered. Its ports are set.
[[nodiscard]] inline std::optional<segment> refusal(const segment& in) noexcept {
  if (in.has(flag::rst))
    return std::nullopt;
  segment no;
  no.source_port = in.destination_port;
  no.destination_port = in.source_port;
  no.flags = flag::rst;
  if (in.has(flag::ack)) {
    no.sequence = in.acknowledgment;
  } else {
    no.flags |= flag::ack;
    no.acknowledgment = in.sequence + in.length();
  }
  return no;
}

} // namespace VTR_TCP_ABI
} // namespace vtr::tcp
