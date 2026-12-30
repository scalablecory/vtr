// What a frame from the cable says about which core of a machine is to have it (core_card.hpp),
// beside what vtr/net/steering.hpp reads of it: whether it is for all, whether somebody else claims
// the machine's address, and which UDP datagram it is a part of.
//
// A UDP datagram that is too long for a frame comes in several, and only the first says for which
// port it is. All of them are to go to one core, the one with the socket there: `datagram_ways`
// keeps which one the first went to. Anybody can send these, so what is kept has a fixed size, and
// too many at once lose datagrams, as they do in a stack with too few places to join them in.
//
// The bytes are a stranger's (fuzz/received_frame_fuzz.cpp).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vtr/core/endian.hpp>
#include <vtr/ethernet/ethernet.hpp>
#include <vtr/io/address.hpp>
#include <vtr/ip/ipv4.hpp>
#include <vtr/ip/ipv6.hpp>
#include <vtr/time/time.hpp>

namespace vtr::net::detail {

// Whether a frame from the cable is for a socket that any one of the cores may have, with nothing
// in it that says which: a datagram to a group or to all, a question or a report about groups, the
// answer to a ping. `steer` leaves these where they came.
[[nodiscard]] inline bool is_for_all(std::span<const std::byte> frame) noexcept {
  constexpr std::size_t ip = 14;
  const auto at = [&](std::size_t place) { return std::to_integer<unsigned>(frame[place]); };
  if (frame.size() < ip + 20)
    return false;
  const bool to_a_group = (at(0) & 1) != 0;
  const unsigned type = at(12) << 8 | at(13);
  if (type == 0x0800) {
    const unsigned protocol = at(ip + 9);
    const std::size_t icmp = ip + (at(ip) & 0xf) * 4u;
    return (to_a_group && (protocol == 17 || protocol == 2)) ||
           (protocol == 1 && frame.size() > icmp && at(icmp) == 0); // an echo reply
  }
  if (type == 0x86dd && frame.size() > ip + 40) {
    const unsigned next =
        at(ip + 6); // hop-by-hop options are what a question about groups begins with
    return (to_a_group && (next == 17 || next == 0 || next == 44)) ||
           (next == 58 && at(ip + 40) == 129);
  }
  return false;
}

// Whether it is ARP of somebody who says that `address` is theirs (RFC 5227 2.4).
[[nodiscard]] inline bool claims(std::span<const std::byte> frame,
                                 io::ipv4_address address) noexcept {
  const auto outer = ethernet::parse(frame);
  if (!outer || outer->type != ethernet::type_arp || address.is_any())
    return false;
  const auto said = ethernet::parse_arp(frame.subspan(ethernet::header_size));
  return said && said->sender_ip == address;
}

// Which UDP datagram a frame is a part of.
struct datagram_name {
  io::ipv6_address from, to; // IPv4's mapped
  std::uint32_t id = 0;
  friend bool operator==(const datagram_name&, const datagram_name&) = default;
};
struct datagram_part {
  datagram_name of;
  std::optional<std::uint16_t> port; // the first part's: whom it is for
};
// Empty for a frame that is no part of a UDP datagram, or one that no stack takes.
[[nodiscard]] inline std::optional<datagram_part>
part_of_datagram(std::span<const std::byte> frame) noexcept {
  constexpr std::size_t header = 8; // UDP's
  const auto outer = ethernet::parse(frame);
  if (!outer)
    return {};
  const auto inner = frame.subspan(ethernet::header_size);
  datagram_part part;
  std::span<const std::byte> data;
  bool first = false;
  if (outer->type == ethernet::type_ipv4) {
    const auto it = ip::parse(inner, false);
    if (!it || !it->h.is_fragment() || it->h.protocol != ip::proto::udp)
      return {};
    part.of = {io::ipv6_address::mapped(it->h.source), io::ipv6_address::mapped(it->h.destination),
               it->h.id};
    first = it->h.fragment_offset == 0;
    data = it->payload;
  } else if (outer->type == ethernet::type_ipv6) {
    const auto it = ip::v6::parse(inner, nullptr);
    const auto chain = it ? ip::v6::walk(*it, nullptr) : std::nullopt;
    if (!chain || !chain->fragment)
      return {};
    const ip::v6::fragment_info& here = *chain->fragment;
    if ((here.offset == 0 && !here.more) || here.next_header != ip::v6::next::udp)
      return {};
    part.of = {it->h.source, it->h.destination, here.id};
    first = here.offset == 0;
    data = it->payload.subspan(here.at + header); // a fragment header is as long
  } else {
    return {};
  }
  if (first) {
    if (data.size() < header)
      return {};
    part.port = load_be16(data.data() + 2);
  }
  return part;
}

// How long the parts of a datagram may take, as in a stack.
inline constexpr time::duration datagram_joined_within = time::seconds(30);

// Which core has the datagrams whose first part has come. The oldest makes room.
class datagram_ways {
public:
  void goes_to(const datagram_name& name, std::size_t core, time::instant now) noexcept {
    way* its = found(name);
    if (its == nullptr)
      its = &ways_[next_++ % ways_.size()];
    *its = {name, core, now + datagram_joined_within};
  }
  [[nodiscard]] std::optional<std::size_t> core_of(const datagram_name& name,
                                                   time::instant now) noexcept {
    const way* const its = found(name);
    if (its == nullptr || its->until <= now)
      return {};
    return its->core;
  }

private:
  struct way {
    datagram_name name;
    std::size_t core = 0;
    time::instant until{}; // the past for one that is not used
  };
  way* found(const datagram_name& name) noexcept {
    for (way& each : ways_)
      if (each.name == name)
        return &each;
    return nullptr;
  }
  std::array<way, 16> ways_{};
  std::size_t next_ = 0;
};

} // namespace vtr::net::detail
