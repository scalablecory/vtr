// IGMP codecs for a host (RFC 3376 4, with the IGMPv1 and IGMPv2 messages of RFC 1112 and
// RFC 2236 it must also speak, section 7): the query parser, which tells the three versions
// apart (7.1), the Version 1 and 2 messages, and the Version 3 report's header and group
// records. Codecs only: the host's state machine is the netstack's (stack_igmp.cpp).
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vtr/core/endian.hpp>
#include <vtr/io/address.hpp>
#include <vtr/ip/ipv4.hpp>

namespace vtr::ip::igmp {

// Message types (RFC 3376 4): unrecognized ones are ignored.
inline constexpr std::uint8_t membership_query = 0x11, v1_report = 0x12, v2_report = 0x16,
                              leave = 0x17, v3_report = 0x22;
// An IGMPv1 or IGMPv2 message, and an IGMPv3 query's fixed part (4.1).
inline constexpr std::size_t size = 8;
inline constexpr std::size_t v3_query_size = 12;
// Destinations: General Queries (4.1.12), IGMPv2 Leave Group (RFC 2236 9), IGMPv3 reports
// (4.2.14).
inline constexpr io::ipv4_address all_systems = io::ipv4_address::from_octets(224, 0, 0, 1);
inline constexpr io::ipv4_address all_routers = io::ipv4_address::from_octets(224, 0, 0, 2);
inline constexpr io::ipv4_address all_v3_routers = io::ipv4_address::from_octets(224, 0, 0, 22);
// The IP Type of Service of every IGMP message: Precedence Internetwork Control (4).
inline constexpr std::uint8_t tos = 0xc0;
// Group record types (4.2.12): current state, then filter mode change.
inline constexpr std::uint8_t mode_is_include = 1, mode_is_exclude = 2, change_to_include = 3,
                              change_to_exclude = 4;
// A group record without sources: type, Aux Data Len, Number of Sources, the group.
inline constexpr std::size_t record_size = 8;

// The version of a query (7.1): length 8 with Max Resp Code 0 is IGMPv1, length 8 with a
// nonzero one IGMPv2, length 12 or more IGMPv3.
enum class version : std::uint8_t { v1 = 1, v2 = 2, v3 = 3 };

// A Membership Query (4.1), as parse_query found it.
struct query {
  version ver = version::v3;
  io::ipv4_address group{}; // any(): a General Query (always, for an IGMPv1 query)
  // Max Resp Time in tenths of a second (4.1.1): IGMPv1's 0 is 100 (7.2.1), IGMPv2's code
  // is linear, IGMPv3's exponential from 128.
  std::uint32_t max_response_ds = 0;
  // IGMPv3 only (4.1.6, 4.1.7): the querier's Robustness Variable and Query Interval, 0
  // when the query gives none.
  std::uint8_t qrv = 0;
  std::uint32_t qqi_s = 0;
  // The queried sources, 4 bytes each, of a Group-and-Source-Specific Query (4.1.9); empty
  // otherwise.
  std::span<const std::byte> sources{};
  [[nodiscard]] std::size_t source_count() const noexcept { return sources.size() / 4; }
  [[nodiscard]] io::ipv4_address source(std::size_t index) const noexcept {
    return {load_be32(sources.data() + 4 * index)};
  }
};

// A Max Resp Code (4.1.1, in tenths of a second) or QQIC (4.1.7, in seconds) to its value:
// linear below 128, (mant | 0x10) << (exp + 3) from it.
constexpr std::uint32_t decode_time_code(std::uint8_t code) noexcept {
  if (code < 128)
    return code;
  return static_cast<std::uint32_t>((code & 0x0fu) | 0x10u) << (((code >> 4) & 0x7u) + 3);
}

// A Membership Query: `msg` is the whole IP payload. Nullopt for another type, a bad
// checksum over the whole message (4.1.2, 4.1.10), a length no version has (9 to 11 octets,
// 7.1), sources past the end (4.1.8), or a group that is neither zero nor multicast. Octets
// past the sources are ignored (4.1.10). A General Query's sources are ignored. Line-rate
// input: never throws.
inline std::optional<query> parse_query(std::span<const std::byte> msg) noexcept;

// An IGMPv1 or IGMPv2 message of `size` octets (a report or a Leave Group) with its
// checksum.
inline void write(std::span<std::byte> out, std::uint8_t type, io::ipv4_address group) noexcept;

// An IGMPv3 report's header (4.2) for `records` group records, without its checksum:
// returns its length (8). Each record is then written with write_record, and
// finish_report fills in the checksum over the whole report.
inline std::size_t write_report_header(std::span<std::byte> out, std::uint16_t records) noexcept;
// A group record (4.2.4) of `record_type` for `group` with `sources` (none by default):
// returns its length, record_size and 4 per source. No auxiliary data.
inline std::size_t write_record(std::byte* out, std::uint8_t record_type, io::ipv4_address group,
                                std::span<const io::ipv4_address> sources = {}) noexcept;
// The checksum over a report of `report.size()` octets (4.2.2).
inline void finish_report(std::span<std::byte> report) noexcept;

} // namespace vtr::ip::igmp

#include <vtr/ip/detail/igmp_impl.hpp> // IWYU pragma: export
