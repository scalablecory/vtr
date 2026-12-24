// Why a packet was refused, or not written: one enumeration for ip, udp, tcp and ethernet
// (decision 0240), and the switches that their calls share. Refusals are values, never thrown
// (decision 0096 item 4): a peer sends bad packets as fast as it likes, and a buffer that is
// too small is exhaustion.
#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>

namespace vtr::ip {

// Why there is no packet.
enum class error : std::uint8_t {
  truncated,         // shorter than its header
  bad_version,       // not the version of IP that was asked for
  bad_header_length, // a header length that is too small, or past the end
  bad_length,        // a length that is too small, or past the end
  bad_checksum,      // or none where one is required (UDP over IPv6)
  bad_options,       // IPv4 options or IPv6 extension headers that cannot be followed
  source_route,      // an IPv4 source route, refused by policy (decision 0022)
  fragment,          // a piece of a packet: ip::reassembler makes it whole
  other_protocol,    // whole, but not of the protocol that was asked for
  not_an_echo,       // an ICMP message of another kind
  no_room,           // writing: the buffer is too small
  too_long,          // writing: more than an IP packet can say (65535 bytes)
};
// What happened, in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(error why) noexcept {
  switch (why) {
  case error::truncated:
    return "the packet is cut off before the end of its header";
  case error::bad_version:
    return "the packet is of another version of IP";
  case error::bad_header_length:
    return "the packet gives an impossible length for its header";
  case error::bad_length:
    return "the packet is shorter than it says, or says an impossible length";
  case error::bad_checksum:
    return "the packet was damaged on its way, or its sender made no checksum";
  case error::bad_options:
    return "the packet has options that cannot be read";
  case error::source_route:
    return "the packet prescribes its own way through the network, which is not accepted";
  case error::fragment:
    return "this is only a piece of a packet";
  case error::other_protocol:
    return "the packet belongs to another protocol";
  case error::not_an_echo:
    return "the message is neither a ping nor the answer to one";
  case error::no_room:
    return "the packet does not fit into its buffer: send less at once, or use a larger buffer";
  case error::too_long:
    return "the data is longer than any packet can be: send less at once";
  }
  return "unknown error";
}

// Whether a parser checks the sum: `no` where the device has checked it.
enum class verify : bool { no, yes };

// Whether the device completes the checksum of TCP or UDP: the writer then stores only the
// pseudo-header's sum.
enum class offload : bool { no, yes };

// What a writer of a whole packet or frame gives: the part of the room that it filled.
using written = std::expected<std::span<std::byte>, error>;

} // namespace vtr::ip
