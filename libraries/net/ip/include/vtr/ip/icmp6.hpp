// ICMPv6 (RFC 4443), neighbor discovery (RFC 4861, with RDNSS from RFC 8106) and MLDv2
// (RFC 3810) messages: parsing with the validity checks each RFC lists, and building.
// Codecs only (decision 0043): the netstack keeps the caches and timers. The parsers' and
// builders' bodies are in detail/icmp6_impl.hpp, included at the end.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vtr/core/endian.hpp>
#include <vtr/io/address.hpp>
#include <vtr/ip/ipv6.hpp>

namespace vtr::ip::icmp6 {

namespace type {
inline constexpr std::uint8_t dest_unreachable = 1, packet_too_big = 2, time_exceeded = 3,
                              parameter_problem = 4, echo_request = 128, echo_reply = 129,
                              mld_query = 130, mld_v1_report = 131, mld_v1_done = 132,
                              router_solicitation = 133, router_advertisement = 134,
                              neighbor_solicitation = 135, neighbor_advertisement = 136,
                              redirect = 137, mld_v2_report = 143;
}
// Destination unreachable codes (RFC 4443 3.1).
namespace unreachable {
inline constexpr std::uint8_t no_route = 0, prohibited = 1, beyond_scope = 2, address = 3, port = 4;
}
inline constexpr std::uint8_t hop_limit_exceeded = 0, reassembly_time_exceeded = 1;
inline constexpr std::size_t header_size = 8;
// An error quotes as much of the offending packet as keeps it within the minimum MTU
// (RFC 4443 2.4 (c)).
inline constexpr std::size_t max_error_size = v6::minimum_mtu - v6::header_size - header_size;

[[nodiscard]] constexpr bool is_error(std::uint8_t t) noexcept { return t < 128; }

// The checksum over `msg` (the whole ICMPv6 message, its checksum field included) with the
// pseudo-header: 0 when it is valid.
inline std::uint16_t verify(const io::ipv6_address& src, const io::ipv6_address& dst,
                            std::span<const std::byte> msg) noexcept {
  return checksum_fold(checksum_add(
      v6::pseudo_header_sum(src, dst, v6::next::icmp6, static_cast<std::uint32_t>(msg.size())),
      msg));
}
// Fills in the checksum of `msg`, whose checksum field (bytes 2 and 3) is zero.
inline void seal(const io::ipv6_address& src, const io::ipv6_address& dst,
                 std::span<std::byte> msg) noexcept {
  store_be16(msg.data() + 2, verify(src, dst, msg));
}

// A received error, with the quoted packet's addressing parsed out.
struct error_info {
  std::uint8_t type = 0, code = 0;
  io::ipv6_address reporter{};
  io::ipv6_address original_source{}, original_destination{};
  // The quoted packet's upper layer and at least its first 8 bytes, when the quote reaches
  // them through its extension headers (0 and empty otherwise).
  std::uint8_t protocol = 0;
  std::span<const std::byte> transport{};
  std::uint32_t mtu = 0;     // packet too big
  std::uint32_t pointer = 0; // parameter problem
};

// Parses an error message `d` (ICMPv6 header and quote). nullopt if it is not an error or
// quotes less than an IPv6 header.
inline std::optional<error_info> parse_error(std::span<const std::byte> d,
                                             const io::ipv6_address& reporter) noexcept;

// Writes an error header (type, code, the 32-bit word: MTU, pointer or zero) and quotes
// `packet` (from its IPv6 header) up to max_error_size; returns the message length. The
// checksum is left for seal().
inline std::size_t write_error(std::span<std::byte> out, std::uint8_t t, std::uint8_t code,
                               std::uint32_t word, std::span<const std::byte> packet) noexcept;

// Echo request and reply (RFC 4443 4): identifier, sequence, data.
inline void write_echo(std::span<std::byte> out, std::uint8_t t, std::uint16_t id,
                       std::uint16_t seq) noexcept;

// --- neighbor discovery (RFC 4861) ------------------------------------------------------------
namespace nd {
namespace option {
inline constexpr std::uint8_t source_link_layer = 1, target_link_layer = 2, prefix_information = 3,
                              redirected_header = 4, mtu = 5, nonce = 14, rdns_servers = 25,
                              dns_search = 31;
}
inline constexpr std::size_t max_prefixes = 4, max_dns = 3;

struct prefix_info {
  std::uint8_t length = 0;
  bool on_link = false, autonomous = false;
  std::uint32_t valid_lifetime = 0, preferred_lifetime = 0; // seconds; 0xffffffff: forever
  io::ipv6_address prefix{};
};

// Options of any ND message, as far as a host uses them.
struct options {
  std::optional<io::mac_address> source_link_layer, target_link_layer;
  std::optional<std::uint32_t> mtu;
  // A Nonce option of six bytes (RFC 3971 5.3.2, as enhanced DAD sends it, RFC 7527 4.1),
  // big-endian in the low 48 bits; a longer nonce is not one this host sent.
  std::optional<std::uint64_t> nonce;
  prefix_info prefixes[max_prefixes]{};
  std::uint8_t prefix_count = 0, prefixes_dropped = 0;
  io::ipv6_address dns[max_dns]{};
  std::uint8_t dns_count = 0;
  std::uint32_t dns_lifetime = 0;
};

// A Prefix Information option's fields (4.6.2), from its first byte (32 bytes).
inline prefix_info read_prefix(const std::byte* b) noexcept;

// Calls f(prefix_info) for each Prefix Information option of an options area, all of them
// (not only the max_prefixes `options` keeps); stops at a malformed option, which
// parse_options refuses.
template <class F>
void for_each_prefix(std::span<const std::byte> o, F&& f) noexcept;

// Parses the options area. nullopt if an option has length 0 or runs past the end (RFC 4861
// 6.1.1, 7.1.1: the message is then invalid); unknown options are skipped (4.6).
inline std::optional<options> parse_options(std::span<const std::byte> o) noexcept;

struct router_advertisement {
  std::uint8_t hop_limit = 0; // 0: unspecified
  bool managed = false, other = false;
  std::uint16_t router_lifetime = 0;                   // seconds
  std::uint32_t reachable_time = 0, retrans_timer = 0; // milliseconds; 0: unspecified
  options opts;
};
struct neighbor_solicitation {
  io::ipv6_address target{};
  options opts;
};
struct neighbor_advertisement {
  bool router = false, solicited = false, override_flag = false;
  io::ipv6_address target{};
  options opts;
};
struct redirect_message {
  io::ipv6_address target{}, destination{};
  options opts;
};

// The checks common to every ND message (RFC 4861 6.1, 7.1, 8.1): hop limit 255 (it came
// from the link), code 0, a valid checksum and at least `min` bytes; and the type `wanted`,
// so that each parser below refuses every message but its own.
inline bool valid_nd(const v6::header& h, std::span<const std::byte> msg, std::uint8_t wanted,
                     std::size_t min) noexcept;

// Router advertisement (6.1.2): from a link-local source, at least 16 bytes.
inline std::optional<router_advertisement> parse_ra(const v6::header& h,
                                                    std::span<const std::byte> msg) noexcept;

// Neighbor solicitation (7.1.1): target not multicast; from the unspecified address only to
// a solicited-node group and without a source link-layer address option.
inline std::optional<neighbor_solicitation> parse_ns(const v6::header& h,
                                                     std::span<const std::byte> msg) noexcept;

// Neighbor advertisement (7.1.2): target not multicast; to a multicast address, not
// solicited.
inline std::optional<neighbor_advertisement> parse_na(const v6::header& h,
                                                      std::span<const std::byte> msg) noexcept;

// Redirect (8.1): from a link-local source, at least 40 bytes, the destination not
// multicast. Whether the source is the current first hop is the caller's check.
inline std::optional<redirect_message> parse_redirect(const v6::header& h,
                                                      std::span<const std::byte> msg) noexcept;

// Builders. Each returns the message length; the checksum is left for seal().
inline std::size_t write_link_layer_option(std::byte* out, std::uint8_t t,
                                           const io::mac_address& m) noexcept;
// A router solicitation, with our link-layer address unless the source is unspecified.
inline std::size_t write_rs(std::span<std::byte> out, const io::mac_address* mac) noexcept;
// A neighbor solicitation, with our link-layer address if given, and a six-byte Nonce
// option (the low 48 bits of `nonce`) if given: DAD's (RFC 7527 4.1). 32 bytes at most.
inline std::size_t write_ns(std::span<std::byte> out, const io::ipv6_address& target,
                            const io::mac_address* mac,
                            std::optional<std::uint64_t> nonce = std::nullopt) noexcept;
inline std::size_t write_na(std::span<std::byte> out, const io::ipv6_address& target,
                            bool solicited, bool override_flag,
                            const io::mac_address& mac) noexcept;
} // namespace nd

// --- MLD (RFC 3810, with RFC 2710 queries) ---------------------------------------------------
namespace mld {
inline constexpr io::ipv6_address all_mldv2_routers =
    io::ipv6_address::from_groups(0xff02, 0, 0, 0, 0, 0, 0, 0x16);
// Record types (RFC 3810 5.2.12).
inline constexpr std::uint8_t mode_is_include = 1, mode_is_exclude = 2, change_to_include = 3,
                              change_to_exclude = 4;

struct query {
  io::ipv6_address group{}; // any(): a general query
  std::uint32_t max_response_ms = 0;
  bool v1 = false; // a 24-byte MLDv1 query (RFC 2710)
  // MLDv2 (5.1.8, 5.1.9): the querier's Robustness Variable and Query Interval, 0 when the
  // query gives none; the queried sources (16 bytes each), for a source-specific query.
  std::uint8_t qrv = 0;
  std::uint32_t qqi_s = 0;
  std::span<const std::byte> sources{};
  [[nodiscard]] std::size_t source_count() const noexcept { return sources.size() / 16; }
  [[nodiscard]] io::ipv6_address source(std::size_t i) const noexcept {
    return v6::read_address(sources.data() + 16 * i);
  }
};

// Querier's Query Interval Code to seconds (RFC 3810 5.1.9).
constexpr std::uint32_t qqi_seconds(std::uint8_t code) noexcept {
  if (code < 128)
    return code;
  return static_cast<std::uint32_t>((code & 0x0fu) | 0x10u) << (((code >> 4) & 0x7u) + 3);
}

// Max Response Code to milliseconds (RFC 3810 5.1.3).
constexpr std::uint32_t max_response_ms(std::uint16_t code) noexcept {
  if (code < 32768)
    return code;
  const std::uint32_t mant = code & 0x0fffu, exp = (code >> 12) & 0x7u;
  return (mant | 0x1000u) << (exp + 3);
}

// A query (5.1): from a link-local source, hop limit 1, a valid checksum; 24 bytes (v1) or
// at least 28 (v2). The Router Alert option the packet must also carry (RFC 3810 6.2) is in
// its extension headers: the caller checks it (`v6::chain::router_alert`).
inline std::optional<query> parse_query(const v6::header& h,
                                        std::span<const std::byte> msg) noexcept;

// An MLDv2 report header for `records` records; each record (20 bytes, no sources) is then
// written with write_record. Returns the header length (8).
inline std::size_t write_report_header(std::span<std::byte> out, std::uint16_t records) noexcept;
inline constexpr std::size_t record_size = 20;
inline std::size_t write_record(std::byte* out, std::uint8_t record_type,
                                const io::ipv6_address& group) noexcept;
// A record with `sources`: 20 bytes and 16 per source.
inline std::size_t write_record(std::byte* out, std::uint8_t record_type,
                                const io::ipv6_address& group,
                                std::span<const io::ipv6_address> sources) noexcept;
} // namespace mld

} // namespace vtr::ip::icmp6

#include <vtr/ip/detail/icmp6_impl.hpp> // IWYU pragma: export
