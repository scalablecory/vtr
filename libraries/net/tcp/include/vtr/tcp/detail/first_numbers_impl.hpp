// The bodies of tcp.hpp's make_first_numbers, which declares them with their contract. Part of
// tcp.hpp, which includes it at its end.
#pragma once

#include <cstring>
#include <vtr/tcp/tcp.hpp> // IWYU pragma: keep

namespace vtr::tcp {
inline namespace VTR_TCP_ABI {

namespace detail {
// The low half of the hash is the sequence number's part, the high half the clock's offset.
constexpr first_numbers split_hash(std::uint64_t hash, time::instant now) noexcept {
  return {{static_cast<std::uint32_t>(hash) + static_cast<std::uint32_t>(now.ns / 4000)},
          static_cast<std::uint32_t>(hash >> 32)};
}
} // namespace detail

inline first_numbers make_first_numbers(const random::key& secret, io::ipv4_endpoint me,
                                        io::ipv4_endpoint peer, time::instant now) noexcept {
  const std::uint64_t both[2] = {std::uint64_t{me.address().value} << 32 | peer.address().value,
                                 std::uint64_t{me.port()} << 16 | peer.port()};
  return detail::split_hash(random::siphash24_words(secret, both), now);
}

inline first_numbers make_first_numbers(const random::key& secret, const io::ipv6_endpoint& me,
                                        const io::ipv6_endpoint& peer, time::instant now) noexcept {
  std::byte both[36];
  const io::ipv6_address mine = me.address(), theirs = peer.address();
  std::memcpy(both, mine.bytes.data(), 16);
  std::memcpy(both + 16, theirs.bytes.data(), 16);
  store_be16(both + 32, me.port());
  store_be16(both + 34, peer.port());
  return detail::split_hash(random::siphash24(secret, both), now);
}

} // namespace VTR_TCP_ABI
} // namespace vtr::tcp
