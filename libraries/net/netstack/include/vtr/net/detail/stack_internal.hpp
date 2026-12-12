// Constants shared by the stack's source files (stack.cpp and its sections in src/): an
// implementation detail, not part of the stack's interface.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vtr/net/stack.hpp>
#include <vtr/net/steering.hpp>

namespace vtr::net::internal {

inline constexpr std::uint32_t frame_headroom = 0;
inline constexpr std::size_t max_frame = 1514;

// Domain-separation constants for the subkeys derived from stack_config::secret.
inline constexpr std::uint64_t purpose_isn = 0x69736e, purpose_port = 0x706f7274,
                               purpose_rng = 0x726e67, purpose_index = 0x696478,
                               purpose_cookie = 0x636f6f6b6965;       // "cookie"
inline constexpr time::duration defend_interval = time::seconds(10);  // RFC 5227 DEFEND_INTERVAL
inline constexpr time::duration announce_interval = time::seconds(2); // RFC 5227 ANNOUNCE_INTERVAL
inline constexpr time::duration igmp_unsolicited = time::seconds(10); // RFC 2236 8.10
inline constexpr time::duration igmpv1_router_timeout = time::seconds(400); // RFC 2236 8.12
inline constexpr io::ipv4_address all_routers = io::ipv4_address::from_octets(224, 0, 0, 2);
inline constexpr io::ipv4_address all_systems = io::ipv4_address::from_octets(224, 0, 0, 1);
inline constexpr std::uint16_t ephemeral_min = 49152, ephemeral_count = 16384; // RFC 6335
// Flow steering gives an ephemeral port to port % cores from the same bound, through the
// top of the range (review P9D-7).
static_assert(ephemeral_min == steering_ephemeral_min && ephemeral_min + ephemeral_count == 65536);
// A SYN cookie: bits 31 to 27 count 64-second periods, 26 to 24 the MSS index, 23 to 0 a
// keyed hash of the four-tuple, the client's ISN, the period and the index (RFC 4987
// 3.6). A forgery succeeds once in 2^24 guesses at a listener. The hash's last word is
// cookie_word, which keeps it apart from the ISN's and the timestamp offset's.
inline constexpr std::uint32_t cookie_period_shift = 27, cookie_mss_shift = 24;
inline constexpr std::uint32_t cookie_mac_mask = (1u << cookie_mss_shift) - 1;
inline constexpr std::int64_t cookie_period_ns = 64'000'000'000;
constexpr std::uint64_t cookie_word(std::uint32_t period, std::uint8_t mss_index,
                                    std::uint32_t client_isn) noexcept {
  return std::uint64_t{0xc00c1e} << 40 | std::uint64_t{period} << 35 |
         std::uint64_t{mss_index & 7u} << 32 | client_isn;
}
constexpr std::uint32_t cookie_value(std::uint32_t period, std::uint8_t mss_index,
                                     std::uint64_t mac) noexcept {
  return period << cookie_period_shift | std::uint32_t{mss_index & 7u} << cookie_mss_shift |
         (static_cast<std::uint32_t>(mac) & cookie_mac_mask);
}
// The period a cookie names, if it is this one or the last (under two minutes old).
constexpr bool cookie_fresh(std::uint32_t cookie, std::int64_t now_ns) noexcept {
  const auto now = static_cast<std::uint32_t>(now_ns / cookie_period_ns) & 31;
  return ((now - (cookie >> cookie_period_shift)) & 31) <= 1;
}

// IPv6's, shared by its sections (stack_ipv6.cpp, stack_nd6.cpp, stack_mld6.cpp,
// stack_output6.cpp).
inline constexpr io::ipv6_address all_nodes6 = io::ipv6_address::all_nodes();
inline constexpr io::ipv6_address all_routers6 = io::ipv6_address::all_routers();

inline time::instant after_ms(time::instant now, std::uint32_t ms) noexcept {
  return now + time::milliseconds(ms);
}
inline bool reportable(const io::ipv6_address& g) noexcept {
  // RFC 3810 6: never all-nodes, nor interface-local or reserved scopes.
  return g != all_nodes6 && g.multicast_scope() > 1;
}

} // namespace vtr::net::internal
